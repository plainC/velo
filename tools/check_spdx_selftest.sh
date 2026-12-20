#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_spdx.sh. Registered as the ctest case
# `spdx_headers_tooling`.
#
# A gate that has never been watched to FAIL is a claim, not a gate (the
# lesson tools/cases_gate_selftest.sh encodes). Each case builds a THROWAWAY
# fixture tree under mktemp, never the real tree (no git except in case 9,
# so the gate takes its find-based file set), and plants one defect: a file
# missing the line, a duplicate line, the wrong license for the directory,
# a line past line 5, a C line outside the first comment block, and the
# allow-list shapes (a listed file passes; a reasonless, a stale and a
# now-compliant entry each fail); case 9 pins the git file set (tracked
# files only). Every gate run's output goes to /dev/null or a capped read
# (head -c), never an unbounded capture.
set -u
# Case 9 runs git in a throwaway repo: an inherited GIT_INDEX_FILE / GIT_DIR
# (a hook's environment) would aim it at the CALLER's repository and the
# gate's other cases at the wrong file set. Scrub them, as
# tools/teeth_run_selftest.sh does.
unset GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_PREFIX GIT_OBJECT_DIRECTORY \
    GIT_COMMON_DIR

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_spdx.sh
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_spdx_gate_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

check() {
    cases=$((cases + 1))
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (rc=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: rc=%s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

gpl='# SPDX-License-Identifier: GPL-2.0-only'
bsd='# SPDX-License-Identifier: 0BSD'
cpy='# Copyright (c) 2026 Jukka-Pekka Iivonen'

# A clean fixture: one file of every source kind, every directory.
mkroot() {
    root=$sandbox/$1
    rm -rf "$root"
    mkdir -p "$root/examples" "$root/tools" "$root/apps-velo" \
        "$root/bench" "$root/cmake" "$root/tests/sub" "$root/tests/vendor"
    printf '%s\n' "$bsd" '"""m"""' >"$root/examples/a.velo"
    printf '%s\n' '#!/bin/sh' "$gpl" "$cpy" 'true' >"$root/tools/t.sh"
    printf '%s\n' '#!/usr/bin/env python3' "$gpl" "$cpy" 'pass' \
        >"$root/tools/t.py"
    printf '%s\n' "$gpl" '"""m"""' >"$root/apps-velo/app.velo"
    printf '%s\n' '/**' ' * Velo' ' * SPDX-License-Identifier: GPL-2.0-only' \
        ' */' 'int x;' >"$root/bench/b.c"
    printf '%s\n' '// SPDX-License-Identifier: GPL-2.0-only' 'int y;' \
        >"$root/bench/b.h"
    printf '%s\n' "$gpl" 'set(X 1)' >"$root/cmake/m.cmake"
    printf '%s\n' "$gpl" 'add_subdirectory(sub)' >"$root/tests/CMakeLists.txt"
    printf '%s\n' "$gpl" "$cpy" '"""m"""' >"$root/tests/sub/c.velo"
    # Data files and the vendored tree are never scanned.
    printf 'no header\n' >"$root/tests/sub/golden.txt"
    printf 'int vendored;\n' >"$root/tests/vendor/unity.c"
    : >"$root/allow"
    echo "$root"
}

run() {
    sh "$gate" "$1" "$1/allow" >/dev/null 2>&1
}

# 1. A clean fixture passes (every kind, both licenses, a shebang, a C
#    `/**` block and a `//` line; data and vendor files ignored).
root=$(mkroot clean)
run "$root"
check "clean fixture passes" "$?" 0

# 2. A file missing the line fails, and the gate names it.
root=$(mkroot missing)
printf '%s\n' '"""m"""' >"$root/tests/sub/c.velo"
out=$(sh "$gate" "$root" "$root/allow" 2>&1 | head -c 4096)
rc=1
case "$out" in *'tests/sub/c.velo: no SPDX'*) rc=0 ;; esac
check "missing line fails, naming the file" "$rc" 0

# 3. A duplicate line fails (even one far below the header).
root=$(mkroot duplicate)
printf '%s\n' "$gpl" "$cpy" 'x = 1' 'y = 2' 'z = 3' 'w = 4' "$gpl" \
    >"$root/tools/t.py"
run "$root"
check "duplicate line fails" "$?" 1

# 4. The wrong license for the directory fails, both ways.
root=$(mkroot wrong_gpl)
printf '%s\n' "$gpl" '"""m"""' >"$root/examples/a.velo"
run "$root"
check "GPL line under examples/ fails" "$?" 1
root=$(mkroot wrong_bsd)
printf '%s\n' "$bsd" 'set(X 1)' >"$root/cmake/m.cmake"
run "$root"
check "0BSD line under cmake/ fails" "$?" 1

# 5. A line ON line 5 passes; one past the first 5 lines fails.
root=$(mkroot line5)
printf '%s\n' '# 1' '# 2' '# 3' '# 4' "$gpl" >"$root/tests/sub/c.velo"
run "$root"
check "line on line 5 passes" "$?" 0
root=$(mkroot late)
printf '%s\n' '# 1' '# 2' '# 3' '# 4' '# 5' "$gpl" >"$root/tests/sub/c.velo"
run "$root"
check "line past line 5 fails" "$?" 1

# 6. A C line outside the first comment block fails.
root=$(mkroot c_outside)
printf '%s\n' '/* Velo */' '// SPDX-License-Identifier: GPL-2.0-only' \
    'int x;' >"$root/bench/b.c"
run "$root"
check "C line after the first comment closes fails" "$?" 1
root=$(mkroot c_code_first)
printf '%s\n' '#include <x.h>' '// SPDX-License-Identifier: GPL-2.0-only' \
    >"$root/bench/b.c"
run "$root"
check "C file not opening with a comment fails" "$?" 1

# 6b. A // block SPLIT before the SPDX line fails (a blank line, or code,
#     between two // lines); an unbroken // block passes (gitea #678).
root=$(mkroot c_split)
printf '%s\n' '// Velo' '' '// SPDX-License-Identifier: GPL-2.0-only' \
    'int x;' >"$root/bench/b.c"
run "$root"
check "a blank line splitting the // block fails" "$?" 1
root=$(mkroot c_split_code)
printf '%s\n' '// Velo' 'int z;' '// SPDX-License-Identifier: GPL-2.0-only' \
    >"$root/bench/b.c"
run "$root"
check "code splitting the // block fails" "$?" 1
root=$(mkroot c_slash_ok)
printf '%s\n' '// Velo' '// more' '// SPDX-License-Identifier: GPL-2.0-only' \
    'int x;' >"$root/bench/b.c"
run "$root"
check "an unbroken // block passes" "$?" 0

# 6c. .awk and .velosh files are scanned (gitea #678).
root=$(mkroot awk_missing)
printf '%s\n' 'BEGIN { }' >"$root/tools/x.awk"
run "$root"
check "an .awk file without the line fails" "$?" 1
root=$(mkroot velosh_missing)
printf '%s\n' '# comment' 'version' >"$root/tests/sub/s.velosh"
run "$root"
check "a .velosh file without the line fails" "$?" 1
root=$(mkroot awk_ok)
printf '%s\n' "$gpl" 'BEGIN { }' >"$root/tools/x.awk"
printf '%s\n' "$gpl" 'version' >"$root/tests/sub/s.velosh"
run "$root"
check ".awk and .velosh files with the line pass" "$?" 0

# 7. A string or pattern naming the identifier is not a header line.
root=$(mkroot not_comment)
printf '%s\n' '#!/bin/sh' "$gpl" "$cpy" \
    "grep 'SPDX-License-Identifier: GPL-2.0-only' x" >"$root/tools/t.sh"
run "$root"
check "a pattern line is not a duplicate" "$?" 0

# 8. THE ALLOW-LIST: a listed headerless file passes...
root=$(mkroot allowed)
printf '%s\n' '"""m"""' >"$root/tests/sub/c.velo"
printf '%s\n' '# comment' '' 'tests/sub/c.velo  bytes are the test' \
    >"$root/allow"
run "$root"
check "allow-listed file passes" "$?" 0
# ...an entry without a reason fails...
printf '%s\n' 'tests/sub/c.velo' >"$root/allow"
run "$root"
check "reasonless entry fails" "$?" 1
# ...an entry naming no scanned file fails...
printf '%s\n' 'tests/sub/c.velo  bytes are the test' \
    'tests/sub/gone.velo  removed long ago' >"$root/allow"
run "$root"
check "stale (absent) entry fails" "$?" 1
# ...and an entry whose file now passes fails (the list only shrinks).
root=$(mkroot now_ok)
printf '%s\n' 'tests/sub/c.velo  bytes are the test' >"$root/allow"
run "$root"
check "entry for a compliant file fails" "$?" 1

# 9. In a git work tree the file set is the TRACKED files: an untracked
#    headerless file (build output, a scratch probe) is not scanned, a
#    tracked one is. Skipped (not failed) on a box without git.
if command -v git >/dev/null 2>&1; then
    root=$(mkroot git_tree)
    git -C "$root" init -q && git -C "$root" add -A
    printf 'int scratch;\n' >"$root/tests/sub/untracked.c"
    run "$root"
    check "untracked headerless file is ignored in a git tree" "$?" 0
    git -C "$root" add tests/sub/untracked.c
    run "$root"
    check "tracked headerless file fails in a git tree" "$?" 1
fi

# 10. Every area is held to ITS license, the whole expression compared. The
#     table is the real one, so these paths are the real areas.
lgpl_x=' * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime'
gpl_x=' * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool'
cfile() {
    mkdir -p "$(dirname "$1")"
    printf '%s\n' '/**' ' * Velo' "$2" ' */' 'int x;' >"$1"
}
root=$(mkroot areas_ok)
cfile "$root/src/velo/core/x.c" "$lgpl_x"
cfile "$root/src/velo/lang/compiler.c" "$gpl_x"
cfile "$root/src/velo/lib/lisp.c" "$gpl_x"
cfile "$root/include/velo/task.h" "$lgpl_x"
cfile "$root/include/velo/lang/vm.h" "$gpl_x"
cfile "$root/modules/hello/hello.c" ' * SPDX-License-Identifier: 0BSD'
cfile "$root/modules/echo/echo.gen.c" "$gpl_x"
cfile "$root/tests/system/codegen_driver.c" ' * SPDX-License-Identifier: 0BSD'
mkdir -p "$root/include/vendor/argparse"
cfile "$root/include/vendor/argparse/v.c" ' * no notice of ours'
mkdir -p "$root/scripts" "$root/docs" "$root/src/velo/lang/stdlib"
printf '%s\n' '#!/bin/sh' "$gpl" >"$root/scripts/s.sh"
printf '%s\n' '# SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime' \
    '"""m"""' >"$root/src/velo/lang/stdlib/m.velo"
printf '%s\n' '<!-- SPDX-License-Identifier: CC-BY-4.0 -->' '# T' '```' \
    '# SPDX-License-Identifier: 0BSD' '```' >"$root/docs/d.md"
printf 'raw\n' >"$root/docs/raw.txt"
run "$root"
check "every area with its own license passes" "$?" 0

plant() {
    # plant <label> <file> <line>: a clean tree with one wrong file.
    root=$(mkroot "$1")
    cfile "$root/$2" "$3"
    run "$root"
    check "$1" "$?" 1
}
plant gpl_in_core src/velo/core/x.c "$gpl_x"
plant gpl_only_in_core src/velo/core/x.c ' * SPDX-License-Identifier: GPL-2.0-only'
plant bare_lgpl_in_core src/velo/core/x.c ' * SPDX-License-Identifier: LGPL-2.1-or-later'
plant gpl_in_runtime_object src/velo/lang/trap.c "$gpl_x"
plant gpl_in_runtime_header include/velo/task.h "$gpl_x"
plant lgpl_in_compiler src/velo/lang/compiler.c "$lgpl_x"
plant lgpl_in_lisp src/velo/lib/lisp.c "$lgpl_x"
plant lgpl_in_tool_header include/velo/lang/vm.h "$lgpl_x"
plant gpl_in_hello modules/hello/hello.c "$gpl_x"
plant gpl_only_in_module modules/echo/echo.gen.c ' * SPDX-License-Identifier: GPL-2.0-only'
plant bare_gpl_in_module modules/echo/echo.gen.c ' * SPDX-License-Identifier: GPL-2.0-or-later'
plant gpl_in_driver tests/system/codegen_driver.c ' * SPDX-License-Identifier: GPL-2.0-only'
root=$(mkroot gpl_only_in_module_velo)
mkdir -p "$root/modules/echo"
printf '%s\n' "$gpl" '"""m"""' >"$root/modules/echo/echo.velo"
run "$root"
check "gpl_only_in_module_velo" "$?" 1

root=$(mkroot new_runtime_file)
mkdir -p "$root/src/velo/core"
printf 'int x;\n' >"$root/src/velo/core/new.c"
run "$root"
check "a new runtime file with no header fails" "$?" 1
root=$(mkroot new_tool_inc)
mkdir -p "$root/src/velo/lang"
printf 'int x;\n' >"$root/src/velo/lang/new.inc"
run "$root"
check "a new .inc with no header fails" "$?" 1
root=$(mkroot new_spec)
mkdir -p "$root/include/velo/lang"
printf 'X(a)\n' >"$root/include/velo/lang/new.spec"
run "$root"
check "a new .spec with no header fails" "$?" 1
root=$(mkroot new_stdlib)
mkdir -p "$root/src/velo/lang/stdlib"
printf '%s\n' "$gpl" '"""m"""' >"$root/src/velo/lang/stdlib/new.velo"
run "$root"
check "a GPL line in a stdlib module fails" "$?" 1

root=$(mkroot md_missing)
mkdir -p "$root/docs"
printf '%s\n' '# T' '```' '# SPDX-License-Identifier: CC-BY-4.0' '```' \
    >"$root/docs/d.md"
run "$root"
check "a listing is not a document's header" "$?" 1
root=$(mkroot md_wrong)
mkdir -p "$root/docs"
printf '%s\n' '<!-- SPDX-License-Identifier: 0BSD -->' '# T' >"$root/docs/d.md"
run "$root"
check "a wrong license in docs/ fails" "$?" 1

# 11. THE BOUNDARY: a fixture with a src/CMakeLists.txt.
mkbound() {
    root=$(mkroot "$1")
    cfile "$root/src/velo/lang/trap.c" "$lgpl_x"
    cfile "$root/src/velo/lang/compiler.c" "$gpl_x"
    cfile "$root/src/velo/core/task.c" "$lgpl_x"
    cfile "$root/src/velo/lib/lisp.c" "$gpl_x"
    cfile "$root/src/velo/apps/a.c" "$gpl_x"
    cfile "$root/include/velo/task.h" "$lgpl_x"
    cfile "$root/include/velo/lang/vm.h" "$gpl_x"
    mkdir -p "$root/src/velo/lang/stdlib"
    {
        printf '%s\n' "$gpl_x" | sed 's/^ \*/#/'
        printf '%s\n' 'add_library(velo_core STATIC' '  velo/core/task.c)'
        printf '%s\n' 'add_library(velo_lib STATIC' '  velo/lib/lisp.c)'
        printf '%s\n' 'add_library(velo_lang_rt STATIC' '  velo/lang/trap.c)'
        printf '%s\n' 'add_library(velo_lang STATIC' '  velo/lang/compiler.c)'
        printf '%s\n' 'add_library(velo_apps_c OBJECT' '  velo/apps/a.c)'
        printf '%s\n' 'add_library(velo_apps STATIC' \
            '  $<TARGET_OBJECTS:velo_apps_c>' '  "${_velo_gen}")'
    } >"$root/src/CMakeLists.txt"
}
mkbound bound_ok
printf '%s\n' '#include "velo/task.h"' >>"$root/src/velo/lang/trap.c"
printf '%s\n' '#include "velo/lang/vm.h"' >>"$root/src/velo/lang/compiler.c"
printf '%s\n' 'cx_text(cg, "#include \"velo/task.h\"\n");' \
    >>"$root/src/velo/lang/compiler.c"
run "$root"
check "a coherent boundary passes" "$?" 0

mkbound bound_object
sed -i 's|velo/lang/trap.c)|velo/lang/trap.c velo/lang/compiler.c)|' \
    "$root/src/CMakeLists.txt"
run "$root"
check "a tool object in a runtime target fails" "$?" 1
mkbound bound_tool_target
sed -i 's|  velo/lang/compiler.c)|  velo/lang/compiler.c velo/lang/trap.c)|' \
    "$root/src/CMakeLists.txt"
run "$root"
check "a runtime object in a tool target fails" "$?" 1
mkbound bound_include
printf '%s\n' '#include "velo/lang/vm.h"' >>"$root/src/velo/lang/trap.c"
run "$root"
check "a runtime file including a tool header fails" "$?" 1
mkbound bound_emit
printf '%s\n' 'cx_text(cg, "#include \"velo/lang/vm.h\"\n");' \
    >>"$root/src/velo/lang/compiler.c"
run "$root"
check "generated C naming a tool header fails" "$?" 1
mkbound bound_native
printf '%s\n' '    {"x", "velo/lang/vm.h"},' >>"$root/src/velo/lang/compiler.c"
run "$root"
check "a native table naming a tool header fails" "$?" 1
mkbound bound_angle
printf '%s\n' '#include <velo/lang/vm.h>' >>"$root/src/velo/lang/trap.c"
run "$root"
check "an angle-bracket tool include fails" "$?" 1
mkbound bound_dotdot
printf '%s\n' '#include "../../../include/velo/lang/vm.h"' \
    >>"$root/src/velo/lang/trap.c"
run "$root"
check "a relative tool include fails" "$?" 1
mkbound bound_inc
cfile "$root/src/velo/core/x.inc" "$lgpl_x"
printf '%s\n' '#include "velo/lang/vm.h"' >>"$root/src/velo/core/x.inc"
run "$root"
check "a runtime .inc including a tool header fails" "$?" 1
mkbound bound_digit
cfile "$root/include/velo/lang/vm2.h" "$gpl_x"
printf '%s\n' 'cx_text(cg, "#include \"velo/lang/vm2.h\"\n");' \
    >>"$root/src/velo/lang/compiler.c"
run "$root"
check "a generated name with a digit fails" "$?" 1
mkbound bound_emit_inc
cfile "$root/src/velo/lang/x.inc" "$gpl_x"
printf '%s\n' 'cx_text(cg, "#include \"velo/lang/vm.h\"\n");' \
    >>"$root/src/velo/lang/x.inc"
run "$root"
check "a generated name in an .inc fails" "$?" 1
mkbound bound_space
sed -i 's|add_library(velo_lang_rt STATIC|add_library(velo_lang_rt  STATIC|; s|velo/lang/trap.c)|velo/lang/trap.c velo/lang/compiler.c)|' \
    "$root/src/CMakeLists.txt"
run "$root"
check "a second space does not hide a target" "$?" 1
mkbound bound_target_sources
printf '%s\n' 'target_sources(velo_core PRIVATE velo/lang/compiler.c)' \
    >>"$root/src/CMakeLists.txt"
run "$root"
check "target_sources on a checked target fails" "$?" 1
mkbound bound_system_sibling
mkdir -p "$root/src/velo/lang"
cfile "$root/src/velo/lang/string.h" "$gpl_x"
printf '%s\n' '#include <string.h>' >>"$root/src/velo/lang/trap.c"
run "$root"
check "<string.h> never resolves to a sibling" "$?" 0
mkbound bound_dotdot_runtime
printf '%s\n' '#include "../../../include/velo/task.h"' \
    >>"$root/src/velo/lang/trap.c"
run "$root"
check "a relative runtime include passes" "$?" 0
mkbound bound_angle_utils
cfile "$root/include/utils/tool.h" "$gpl_x"
printf '%s\n' '#include <utils/tool.h>' >>"$root/src/velo/lang/trap.c"
run "$root"
check "an angle tool include without velo/ fails" "$?" 1
mkbound bound_quoted_include_dir
printf '%s\n' '#include "include/velo/lang/vm.h"' \
    >>"$root/src/velo/lang/trap.c"
run "$root"
check "a quoted include through -I.. fails" "$?" 1
mkbound bound_nonsource_header
printf 'X\n' >"$root/include/velo/lang/x.def"
printf '%s\n' '#include "velo/lang/x.def"' >>"$root/src/velo/lang/trap.c"
run "$root"
check "an included non-source tool file fails" "$?" 1
mkbound bound_missing_source
sed -i 's|  velo/core/task.c)|  velo/core/task.c velo/core/gone.c)|' \
    "$root/src/CMakeLists.txt"
run "$root"
check "a listed source missing from disk fails" "$?" 1
mkbound bound_emit_angle
printf '%s\n' 'cx_text(cg, "#include <velo/lang/vm.h>\n");' \
    >>"$root/src/velo/lang/compiler.c"
run "$root"
check "an emitted angle include of a tool header fails" "$?" 1
mkbound bound_stdlib_angle
printf '%s\n' '# SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime' \
    '@extern[header="<velo/lang/vm.h>"]' >"$root/src/velo/lang/stdlib/m.velo"
run "$root"
check "a stdlib angle header naming a tool header fails" "$?" 1
mkbound bound_stdlib_spaced
printf '%s\n' '# SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime' \
    '@extern[header = "velo/lang/vm.h"]' >"$root/src/velo/lang/stdlib/m.velo"
run "$root"
check "a spaced stdlib header= fails" "$?" 1
mkbound bound_row_comment
printf '%s\n' '    /* x */ "velo/lang/vm.h",' >>"$root/src/velo/lang/compiler.c"
run "$root"
check "a commented table row is still read" "$?" 1
cmake_plant() {
    mkbound "$1"
    sed -i "$2" "$root/src/CMakeLists.txt"
    run "$root"
    check "$1" "$?" 1
}
cmake_plant cmake_static_next 's|add_library(velo_lang_rt STATIC|add_library(velo_lang_rt\n  STATIC velo/lang/compiler.c|'
cmake_plant cmake_paren_space 's|add_library(velo_lang_rt STATIC|add_library (velo_lang_rt STATIC velo/lang/compiler.c|'
cmake_plant cmake_upper 's|add_library(velo_lang_rt STATIC|ADD_LIBRARY(velo_lang_rt STATIC velo/lang/compiler.c|'
cmake_plant cmake_opener_line 's|add_library(velo_lang_rt STATIC|add_library(velo_lang_rt STATIC velo/lang/compiler.c|'
cmake_plant cmake_target_gone '/add_library(velo_lang_rt/,+1d'
cmake_plant cmake_comment_paren 's|  velo/lang/trap.c)|  velo/lang/trap.c # (x)\n  velo/lang/compiler.c)|'
cmake_plant cmake_var_in_runtime 's|  velo/lang/trap.c)|  velo/lang/trap.c ${EXTRA})|'
cmake_plant cmake_quoted_in_runtime 's|  velo/lang/trap.c)|  velo/lang/trap.c "velo/lang/compiler.c")|'
cmake_plant cmake_empty_target 's|  velo/core/task.c)|)|'
mkbound cmake_ts_split
printf '%s\n' 'target_sources(' 'velo_core PRIVATE velo/lang/compiler.c)' \
    >>"$root/src/CMakeLists.txt"
run "$root"
check "cmake_ts_split" "$?" 1
mkbound cmake_ts_elsewhere
printf '%s\n' "$gpl" 'target_sources (velo_core PRIVATE x.c)' \
    >"$root/cmake/m.cmake"
run "$root"
check "cmake_ts_elsewhere" "$?" 1
mkbound cmake_ts_comment
printf '%s\n' '# target_sources(velo_core PRIVATE x.c)' \
    >>"$root/src/CMakeLists.txt"
run "$root"
check "a commented target_sources passes" "$?" 0
if command -v git >/dev/null 2>&1; then
    mkbound bound_unstaged
    git -C "$root" init -q && git -C "$root" add -A
    cfile "$root/src/velo/core/new.c" "$lgpl_x"
    sed -i 's|  velo/core/task.c)|  velo/core/task.c velo/core/new.c)|' \
        "$root/src/CMakeLists.txt"
    run "$root"
    check "a listed source not yet staged passes" "$?" 0
fi
root=$(mkroot allow_string)
printf '%s\n' '"""m"""' 'x = "SPDX-License-Identifier: 0BSD"' \
    >"$root/tests/sub/c.velo"
printf '%s\n' 'tests/sub/c.velo  bytes are the test' >"$root/allow"
run "$root"
check "an allow row for a file naming the id in a string passes" "$?" 0
root=$(mkroot allow_wrong)
cfile "$root/src/velo/core/x.c" ' * SPDX-License-Identifier: GPL-2.0-only'
printf '%s\n' 'src/velo/core/x.c  a reason' >"$root/allow"
run "$root"
check "an allow row does not hide a wrong line" "$?" 1
root=$sandbox/empty
mkdir -p "$root"
: >"$root/allow"
sh "$gate" "$root" "$root/allow" >/dev/null 2>&1
check "an empty scan set is an error" "$?" 2
mkbound bound_stdlib
printf '%s\n' '# SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime' \
    '@extern[header="velo/lang/vm.h"]' >"$root/src/velo/lang/stdlib/m.velo"
run "$root"
check "a stdlib @extern naming a tool header fails" "$?" 1

# A `runtime AND <id>` row wants the runtime expression with `AND <id>`, and
# <id> must be a licence the gate allows there.
mkand() {
    root=$(mkroot "$1")
    printf '%s\n' 'examples/ 0BSD' 'tools/ GPL-2.0-only' \
        'apps-velo/ GPL-2.0-only' 'bench/ GPL-2.0-only' 'cmake/ GPL-2.0-only' \
        'tests/vendor/ skip' "tests/sub/c.velo runtime AND $2" \
        'tests/ GPL-2.0-only' >"$root/areas"
}
lgpl_hash='# SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime'
mkand and_ok Unicode-3.0
printf '%s\n' "$lgpl_hash AND Unicode-3.0" '"""m"""' >"$root/tests/sub/c.velo"
sh "$gate" "$root" "$root/allow" "$root/areas" >/dev/null 2>&1
check "a runtime AND row takes the compound line" "$?" 0
mkand and_bare Unicode-3.0
printf '%s\n' "$lgpl_hash" '"""m"""' >"$root/tests/sub/c.velo"
sh "$gate" "$root" "$root/allow" "$root/areas" >/dev/null 2>&1
check "a runtime AND row refuses the bare runtime line" "$?" 1
mkand and_gpl GPL-2.0-only
printf '%s\n' "$lgpl_hash AND GPL-2.0-only" '"""m"""' >"$root/tests/sub/c.velo"
sh "$gate" "$root" "$root/allow" "$root/areas" >/dev/null 2>&1
check "a runtime AND row refuses a copyleft licence" "$?" 1

# The vendor inventory: with a LICENSES/ directory (or a docs/vendor.md) every
# `skip` and `runtime AND` row, and every directory holding a VENDOR.txt, needs a
# `### ` heading in docs/vendor.md naming it in backticks.
mkvend() {
    root=$(mkroot "$1")
    mkdir -p "$root/LICENSES" "$root/docs" "$root/tests/vendor/sub"
    printf '%s\n' 'examples/ 0BSD' 'tools/ GPL-2.0-only' \
        'apps-velo/ GPL-2.0-only' 'bench/ GPL-2.0-only' 'cmake/ GPL-2.0-only' \
        'tests/vendor/ skip' 'tests/sub/c.velo runtime AND Unicode-3.0' \
        'tests/ GPL-2.0-only' >"$root/areas"
    printf '%s\n' "$lgpl_hash AND Unicode-3.0" '"""m"""' >"$root/tests/sub/c.velo"
    printf 'upstream\n' >"$root/tests/vendor/sub/VENDOR.txt"
    printf '%s\n' '<!-- SPDX-License-Identifier: CC-BY-4.0 -->' '# Vendor' \
        '### Unity (`tests/vendor/`)' '### Width (`tests/sub/c.velo`)' \
        >"$root/docs/vendor.md"
}
vrun() {
    sh "$gate" "$root" "$root/allow" "$root/areas" >/dev/null 2>&1
}
mkvend vend_ok
vrun
check "an inventory naming every vendored path passes" "$?" 0
mkvend vend_absent
rm "$root/docs/vendor.md"
vrun
check "a missing docs/vendor.md fails" "$?" 1
mkvend vend_skip
sed 's/^### Unity/## Unity/' "$root/docs/vendor.md" >"$root/v.tmp"
mv "$root/v.tmp" "$root/docs/vendor.md"
vrun
check "a skip row with no heading fails" "$?" 1
mkvend vend_and
sed '/^### Width/d' "$root/docs/vendor.md" >"$root/v.tmp"
mv "$root/v.tmp" "$root/docs/vendor.md"
vrun
check "a runtime AND row with no heading fails" "$?" 1
mkvend vend_txt
printf 'upstream\n' >"$root/tests/vendor/sub/VENDOR.txt"
mkdir -p "$root/tests/other"
printf 'upstream\n' >"$root/tests/other/VENDOR.txt"
vrun
check "a VENDOR.txt directory with no heading fails" "$?" 1

if [ "$fails" -ne 0 ]; then
    echo "spdx_headers_tooling: $fails of $cases case(s) FAILED" >&2
    exit 1
fi
echo "spdx_headers_tooling: all $cases cases passed"
