#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/ladder_paths.sh + tools/ladder_paths.tsv (the --land
# path-rule table). Throwaway git repo in a mktemp sandbox under the scratch
# root; the real table is exercised against synthetic diffs:
#   - docs-only / mixed / empty tiers
#   - each deferred group wakes on its paths (tools, core, codegen, win) and
#     stays deferred for an unrelated diff
#   - the _WIN32 CONTENT rule: an added line, and an untouched-line edit in a
#     file that already mentions it
#   - --base REV, untracked files, a malformed table
#   - the docs tier (gitea #1253): the doc gates always, a read row wakes its
#     test, a `docs-bin-*` row asks for the build; a version bump or a NEWS +
#     code mix is a code diff; --cached sees only the staged diff
# With VELO_SELFTEST_BUILD_DIR=<built tree> it also checks the table against
# `ctest -N`: every regex matches a real case, and no case is in two groups;
# and tools/ctest_exclude.sh against a plan whose joined regex overflows
# CMake's regex engine.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/scratch_root.sh"
sandbox=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/ladder-paths-selftest.XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fail=0
table=$here/ladder_paths.tsv
script=$here/ladder_paths.sh

check() { # name test-command...
    name=$1
    shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fail=1; fi
}
plan() { (cd "$sandbox/r" && sh "$script" --table "$table" "$@"); }
has() { printf '%s\n' "$1" | grep -qx "$2"; }
lacks() { ! printf '%s\n' "$1" | grep -qx "$2"; }

mkdir -p "$sandbox/r"
cd "$sandbox/r"
git init -q .
git config user.email t@t
git config user.name t
mkdir -p docs src/velo/core src/velo/lang src/velo/lang/stdlib src/velo/lib tools tests tests/system/scripts include/velo/lang \
    docs/lang docs/reports tests/lang_cases/codegen tests/unit
for f in docs/a.md docs/lang/naming.md docs/lang/naming-rulings.md docs/lang/naming-rulings-2.md docs/reports/declines-baseline.json \
    docs/reports/0.1.3.txt include/velo/config.h src/velo/core/sync.c src/velo/lang/typecheck.c \
    src/velo/lang/codegen.c tools/winish.c src/velo/lang/lexer.c tools/x.sh tools/plain.c tests/t.c NEWS.md \
    tests/system/scripts/cores_x.velo tests/system/scripts/other.velo \
    src/velo/lang/parser.c src/velo/lang/parser_fstring.c src/velo/lang/meta.c \
    src/velo/lang/ast.c src/velo/lang/loader.c \
    src/velo/lang/typecheck_internal.h src/velo/lang/type.c src/velo/lang/diag.c \
    src/velo/lang/astvalue_reify.c include/velo/lang/ast.h \
    include/velo/lang/typecheck.h include/velo/lang/type.h \
    src/velo/core/x.c tests/x.c src/velo/lang/codegen_park_hoist.c \
    tests/lang_cases/codegen/42_park_hoist.velo \
    tests/lang_cases/codegen/94_lowering_rewrites.velo \
    tests/unit/test_lang_codegen_pysmall.c src/velo/lang/stdlib/model.velo; do
    printf '/* x */\n' >"$f"
done
printf '#ifdef _WIN32\n#endif\nint a;\n' >tools/winish.c
git add -A
git commit -q -m base

p=$(plan)
check "clean tree: tier empty" has "$p" "tier: empty"
check "clean tree: the landing-skip row is listed" has "$p" "landing-skip: landing-skip"
check "clean tree: win deferred" has "$p" "defer: win"
check "clean tree: exclude-regex non-empty" sh -c "printf '%s\n' '$p' | grep -q '^exclude-regex: (.'"

echo '# n' >>docs/a.md
echo '- n' >>NEWS.md
p=$(plan)
check "docs + NEWS only: docs-only" has "$p" "tier: docs-only"
check "docs-only: the doc gates run" has "$p" "docs-run: docs-gates"
check "docs-only: NEWS.md wakes the naming reader (it checks NEWS)" has "$p" "docs-run: docs-read-naming"
check "docs-only: no build" has "$p" "docs-build: no"
check "docs-only: docs-regex names the doc gates" sh -c "printf '%s\n' '$p' | grep '^docs-regex: ' | grep -q 'comment_hygiene|spdx_headers|file_size'"
check "docs-only: the doc gates are not in either exclude regex" sh -c "! printf '%s\n' '$p' | grep -E '^exclude-(nightly-)?regex' | grep -q comment_hygiene"
echo '/* y */' >>tests/t.c
p=$(plan)
check "docs + test: code" has "$p" "tier: code"
check "test-only diff defers tsan" has "$p" "nightly-defer: nightly-tsan"
check "test-only diff defers sanitizers" has "$p" "defer: sanitizers"
check "test-only diff defers tooling" has "$p" "defer: tooling"
git checkout -q -- .

echo '# n' >>tools/x.sh
p=$(plan)
check "tools/ change runs tooling" has "$p" "run: tooling"
check "tools/ change defers tsan" has "$p" "nightly-defer: nightly-tsan"
git checkout -q -- .

echo '# n' >>src/velo/lang/stdlib/model.velo
p=$(plan)
check "a model.velo change runs the classifier NumPy cross-check" has "$p" "run: classifier-numpy"
git checkout -q -- .

echo '/* y */' >>src/velo/lang/lexer.c
p=$(plan)
check "an unrelated lang change defers the classifier NumPy cross-check" has "$p" "defer: classifier-numpy"
git checkout -q -- .

echo '# n' >>tests/system/scripts/cores_x.velo
p=$(plan)
check "a tsan_cores corpus program runs tsan" has "$p" "nightly-run: nightly-tsan"
git checkout -q -- .

echo '# n' >>tests/system/scripts/other.velo
p=$(plan)
check "another system script defers tsan" has "$p" "nightly-defer: nightly-tsan"
git checkout -q -- .

echo '/* y */' >>src/velo/core/sync.c
p=$(plan)
check "core change runs tsan" has "$p" "nightly-run: nightly-tsan"
check "core change runs sanitizers" has "$p" "run: sanitizers"
check "core change runs win" has "$p" "run: win"
check "core change defers tooling" has "$p" "defer: tooling"
git checkout -q -- .

echo '/* y */' >>src/velo/lang/codegen.c
p=$(plan)
check "codegen change runs sanitizers" has "$p" "run: sanitizers"
check "codegen change runs win" has "$p" "run: win"
check "codegen change defers tsan" has "$p" "nightly-defer: nightly-tsan"
git checkout -q -- .

# tsan wakes only for core, lib, their public headers and its own tests (user
# ruling 2026-11-19); the VM, the lang runtime, the shell, the lang headers
# and the CMake files leave it to --full's own wake and the nightly
for f in include/velo/arena.h include/velo/launcher.h include/velo/limits.h \
    include/velo/collections/x.h tests/integration/test_z.c src/velo/lib/y.c \
    tests/system/scripts/stop_cores.velo; do
    mkdir -p "$(dirname "$f")"
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f runs tsan" has "$p" "nightly-run: nightly-tsan"
    git checkout -q -- . 2>/dev/null
    git clean -qfd
done
for f in src/velo/lang/vm.c src/velo/lang/socket.c src/velo/lang/stdlib/http.velo \
    src/velo/apps/shell_host.c modules/shell/vsh.velo tests/system/CMakeLists.txt \
    src/velo/lang/extern_ffi.c src/velo/main_lang.c include/velo/lang/ast.h \
    include/velo/apps/x.h CMakeLists.txt; do
    mkdir -p "$(dirname "$f")"
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f defers tsan" has "$p" "nightly-defer: nightly-tsan"
    git checkout -q -- . 2>/dev/null
    git clean -qfd
done

# anything the cross-build compiles wakes win_build (gitea #1008)
for f in tests/unit/test_x.c tests/integration/test_y.c include/velo/lang/z.h \
    include/velo/lang/vm_ops_x.spec src/velo/lang/typecheck.c \
    src/velo/lang/stdlib/x.velo bench/bench_x.c tests/bench/b.c \
    tests/unit/CMakeLists.txt bench/CMakeLists.txt CMakeMacros.cmake; do
    mkdir -p "$(dirname "$f")"
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f runs win" has "$p" "run: win"
    git checkout -q -- . 2>/dev/null
    git clean -qfd
done

echo '/* y */' >>src/velo/lang/typecheck.c
p=$(plan)
check "checker change defers sanitizers (base set only)" has "$p" "defer: sanitizers"
check "checker change defers tsan" has "$p" "nightly-defer: nightly-tsan"
check "checker change wakes the nightly asan_checker row" has "$p" "nightly-run: nightly-asan-checker"
git checkout -q -- .
for f in src/velo/lang/parser.c src/velo/lang/parser_fstring.c \
         src/velo/lang/meta.c src/velo/lang/ast.c src/velo/lang/loader.c \
         src/velo/lang/typecheck_internal.h src/velo/lang/type.c src/velo/lang/diag.c \
         src/velo/lang/astvalue_reify.c include/velo/lang/ast.h \
         include/velo/lang/typecheck.h include/velo/lang/type.h; do
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f wakes nightly-asan-checker" has "$p" "nightly-run: nightly-asan-checker"
    git checkout -q -- .
done
for f in src/velo/lang/codegen.c src/velo/core/x.c tests/x.c; do
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f leaves nightly-asan-checker deferred" has "$p" "nightly-defer: nightly-asan-checker"
    git checkout -q -- .
done
# The native park hoist's ASan case wakes for the hoist and its cases only.
for f in src/velo/lang/codegen_park_hoist.c tests/lang_cases/codegen/42_park_hoist.velo \
         tests/lang_cases/codegen/94_lowering_rewrites.velo \
         tests/unit/test_lang_codegen_pysmall.c; do
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f wakes nightly-asan-hoist" has "$p" "nightly-run: nightly-asan-hoist"
    git checkout -q -- .
done
for f in src/velo/lang/codegen.c src/velo/lang/typecheck.c src/velo/core/x.c; do
    echo '/* y */' >>"$f"
    p=$(plan)
    check "$f leaves nightly-asan-hoist deferred" has "$p" "nightly-defer: nightly-asan-hoist"
    git checkout -q -- .
done

printf '#ifdef _WIN32\n#endif\n' >>tools/plain.c
p=$(plan)
check "added _WIN32 line runs win" has "$p" "run: win"
git checkout -q -- .
echo '/* y */' >>tools/plain.c
p=$(plan)
check "a plain edit of a file outside the win globs defers win" has "$p" "defer: win"
git checkout -q -- .

printf '/* z */\n' >>tools/winish.c
p=$(plan)
check "edit in a file that mentions _WIN32 runs win" has "$p" "run: win"
git checkout -q -- .

printf 'int b;\n' >tools/newfile.c
p=$(plan)
check "untracked file counts (files: 1)" has "$p" "files: 1"
check "untracked plain file defers win" has "$p" "defer: win"
rm -f tools/newfile.c

# A `+` content regex (nightly-noffi) counts the diff's own lines only: an
# edit elsewhere in a file that mentions the guard does not wake the row.
printf '#if VELO_LANG_HAVE_FFI\nint f;\n#endif\nint g;\n' >src/velo/lang/vm.c
git add src/velo/lang/vm.c
git commit -q -m ffi
printf 'int h;\n' >>src/velo/lang/vm.c
p=$(plan)
check "an edit beside the FFI guard defers nightly-noffi" has "$p" "nightly-defer: nightly-noffi"
git checkout -q -- .
printf '#if VELO_LANG_HAVE_FFI\n' >>src/velo/lang/vm.c
p=$(plan)
check "an added FFI guard line wakes nightly-noffi" has "$p" "nightly-run: nightly-noffi"
git checkout -q -- .
printf '#ifdef VELO_LANG_HAVE_FFI\n#endif\n' >src/velo/lang/newffi.c
p=$(plan)
check "an untracked file naming the FFI guard wakes nightly-noffi" has "$p" "nightly-run: nightly-noffi"
rm -f src/velo/lang/newffi.c
printf 'x\n' >>CMakeLists.txt
git add CMakeLists.txt; git commit -q -m cm
printf 'add_definitions(-DVELO_EXTERN=0)\n' >>CMakeLists.txt
p=$(plan)
check "an added CMake line naming VELO_EXTERN wakes nightly-noffi" has "$p" "nightly-run: nightly-noffi"
git checkout -q -- .

echo '/* y */' >>src/velo/core/sync.c
git commit -q -am core
p=$(plan)
check "committed change, base HEAD: empty" has "$p" "tier: empty"
p=$(plan --base HEAD~1)
check "--base HEAD~1 sees the commit: runs tsan" has "$p" "nightly-run: nightly-tsan"

# The exclude regex must be EXACTLY the join of the deferred rows' regexes.
exact() { # exact <plan>: exclude-regex == join of (re) over the defer: rows
    want=""
    for g in $(printf '%s\n' "$1" | sed -n 's/^defer: //p'); do
        re=$(sh "$script" --table "$table" --list-regexes | sed -n "s/^$g //p")
        want="${want:+$want|}($re)"
    done
    [ "$(printf '%s\n' "$1" | sed -n 's/^exclude-regex: //p')" = "$want" ]
}
check "exclude-regex exact (committed core diff vs HEAD~1)" exact "$(plan --base HEAD~1)"
check "exclude-regex exact (empty diff)" exact "$(plan)"
echo '# n' >>tools/x.sh
check "exclude-regex exact (tools diff)" exact "$(plan)"
p=$(plan)
check "tools diff: exclude lacks the tooling group" sh -c "! printf '%s' '$p' | grep '^exclude-regex' | grep -q '_tooling'"
git checkout -q -- .
p=$(plan --base HEAD~1)
check "core diff: exclude lacks tsan_ asan_ win_" sh -c "! printf '%s' '$p' | grep '^exclude-regex' | grep -qE 'tsan_|asan_build|parity_asan|win_'"
check "core diff wakes nightly-tsan, yet tsan_build is a landing skip" sh -c "printf '%s\n' '$p' | grep -qx 'nightly-run: nightly-tsan' && printf '%s\n' '$p' | grep '^exclude-landing-regex' | grep -q 'tsan_build'"
check "core diff: the landing skips are not in exclude-regex" sh -c "! printf '%s\n' '$p' | grep '^exclude-regex' | grep -q 'tsan_build'"
check "core diff: asan_checker_units is in the nightly exclude, not --land's" sh -c "printf '%s\n' '$p' | grep '^exclude-nightly-regex' | grep -q 'asan_checker_units' && ! printf '%s\n' '$p' | grep '^exclude-regex' | grep -q 'asan_checker_units'"

# A removed-only _WIN32 line wakes win (the diff-line arm, not the file scan).
printf 'int a;\n' >tools/winish.c
p=$(plan)
check "removing the only _WIN32 lines runs win" has "$p" "run: win"
git checkout -q -- .
printf '#include <unistd.h>\n' >tools/plain.c
p=$(plan)
check "POSIX-only include runs win" has "$p" "run: win"
git checkout -q -- .

# THE SEVENTH REFRESH (gitea #1606): a stdlib module's shard wakes only for that
# module's own code and tests; an unrelated stdlib module or core file does not.
mkdir -p src/velo/lang/stdlib tests/lang_cases/codegen tests/integration tools
for pair in xml.velo:nightly-xml svg.velo:nightly-svg subprocess.velo:nightly-subprocess; do
    f=src/velo/lang/stdlib/${pair%%:*}
    echo '# y' >>"$f"
    p=$(plan)
    check "$f wakes ${pair##*:}" has "$p" "nightly-run: ${pair##*:}"
    check "$f leaves nightly-os deferred" has "$p" "nightly-defer: nightly-os"
    git checkout -q -- . 2>/dev/null
    git clean -qfd
done
echo '/* y */' >>src/velo/lang/typecheck.c
p=$(plan)
check "a checker edit leaves nightly-xml deferred" has "$p" "nightly-defer: nightly-xml"
check "a checker edit leaves nightly-astexport deferred" has "$p" "nightly-defer: nightly-astexport"
git checkout -q -- .
echo '#!/bin/sh' >>tools/tsan_cores_selftest.sh
p=$(plan)
check "tools/tsan_cores_selftest.sh wakes nightly-tsan-tooling" has "$p" "nightly-run: nightly-tsan-tooling"
git clean -qfd
echo '#!/bin/sh' >>tools/x.sh
p=$(plan)
check "tools/x.sh leaves nightly-tsan-tooling deferred" has "$p" "nightly-defer: nightly-tsan-tooling"
git checkout -q -- .
git clean -qfd

# THE NIGHTLY AXIS (gitea #962): a velofmt check is woken by a lexer path and
# deferred otherwise; the separate exclude regex never mixes with --land's.
p=$(plan)
check "clean tree: velofmt nightly row deferred" has "$p" "nightly-defer: nightly-fmt"
check "clean tree: nightly regex names shell_session" sh -c "printf '%s\n' '$p' | grep '^exclude-nightly-regex' | grep -q 'shell_session'"
check "clean tree: nightly regex names the velofmt checks" sh -c "printf '%s\n' '$p' | grep '^exclude-nightly-regex' | grep -q 'velofmt_(preserve|roundtrip|lexer_parity)'"
echo '/* y */' >>src/velo/lang/lexer.c
p=$(plan)
check "lexer change wakes the velofmt checks" has "$p" "nightly-run: nightly-fmt"
check "lexer change: nightly regex lacks velofmt" sh -c "! printf '%s\n' '$p' | grep '^exclude-nightly-regex' | grep -q velofmt"
check "lexer change leaves the nightly asan row deferred" has "$p" "nightly-defer: nightly-parity-san"
check "nightly rows are not in exclude-regex" sh -c "! printf '%s\n' '$p' | grep '^exclude-regex' | grep -q 'velofmt_'"
git checkout -q -- .
echo '/* y */' >>src/velo/lang/typecheck.c
p=$(plan)
check "checker change leaves velofmt deferred" has "$p" "nightly-defer: nightly-fmt"
git checkout -q -- .
echo '# n' >>tools/x.sh
p=$(plan)
check "an unrelated tools change leaves the *_tooling checks deferred" has "$p" "nightly-defer: nightly-tooling-release_report"
check "and the other *_tooling checks too" has "$p" "nightly-defer: nightly-tooling-orch_backup"
git checkout -q -- .
git clean -qfd

# THE DOCS TIER (gitea #1253): docs a test reads wake that test.
echo '# n' >>docs/lang/naming.md
p=$(plan)
check "naming.md: still docs-only" has "$p" "tier: docs-only"
check "naming.md wakes its reader" has "$p" "docs-run: docs-read-naming"
check "naming.md: a script reader needs no build" has "$p" "docs-build: no"
check "naming.md: docs-regex names naming_rules_unique" sh -c "printf '%s\n' '$p' | grep '^docs-regex: ' | grep -q naming_rules_unique"
git checkout -q -- .
echo '# n' >>docs/lang/naming-rulings.md
p=$(plan)
check "naming-rulings.md wakes its reader" has "$p" "docs-run: docs-read-naming"
git checkout -q -- .
echo '# n' >>docs/lang/naming-rulings-2.md
p=$(plan)
check "naming-rulings-2.md wakes its reader" has "$p" "docs-run: docs-read-naming"
git checkout -q -- .
echo '{}' >>docs/reports/declines-baseline.json
p=$(plan)
check "a census baseline: docs-only" has "$p" "tier: docs-only"
check "a census baseline wakes the census" has "$p" "docs-run: docs-bin-baselines"
check "a census baseline asks for the build" has "$p" "docs-build: yes"
git checkout -q -- .
echo 'x' >>docs/reports/0.1.3.txt
p=$(plan)
check "a report under docs/reports wakes no reader" has "$p" "docs-build: no"
git checkout -q -- .
echo '#define VELO_VERSION_PATCH 4' >>include/velo/config.h
echo '- n' >>NEWS.md
p=$(plan)
check "a version bump + NEWS is a code diff" has "$p" "tier: code"
git checkout -q -- .
echo '- n' >>NEWS.md
echo '/* y */' >>src/velo/lang/typecheck.c
p=$(plan)
check "NEWS + code is a code diff" has "$p" "tier: code"
git checkout -q -- .
# --cached: the staged diff alone (the hook's view)
echo '- n' >>NEWS.md
git add NEWS.md
echo '/* y */' >>src/velo/lang/typecheck.c
printf 'int b;\n' >tools/untracked.c
p=$(plan --cached)
check "--cached: staged docs + unstaged code + untracked C: docs-only" has "$p" "tier: docs-only"
check "--cached: one file" has "$p" "files: 1"
p=$(plan)
check "without --cached the same tree is a code diff" has "$p" "tier: code"
git add src/velo/lang/typecheck.c
p=$(plan --cached)
check "--cached: staged code is a code diff" has "$p" "tier: code"
git reset -q --hard
rm -f tools/untracked.c

# THE LONG CHECKS MOVED NIGHTLY (gitea #1253): each row wakes on its area only.
nwake() { # nwake <path> <row>...: a diff to <path> wakes every <row>
    f=$1
    shift
    mkdir -p "$(dirname "$f")"
    echo '/* y */' >>"$f"
    p=$(plan)
    for r in "$@"; do check "$f wakes $r" has "$p" "nightly-run: $r"; done
    git checkout -q -- . 2>/dev/null
    git clean -qfd
}
nsleep() { # nsleep <path> <row>...: a diff to <path> leaves every <row> deferred
    f=$1
    shift
    mkdir -p "$(dirname "$f")"
    echo '/* y */' >>"$f"
    p=$(plan)
    for r in "$@"; do check "$f leaves $r deferred" has "$p" "nightly-defer: $r"; done
    git checkout -q -- . 2>/dev/null
    git clean -qfd
}
nwake modules/shell/vsh.velo nightly-shell nightly-two-stage
nwake tests/unit/test_lang_codegen_macros_refine.c nightly-codegen-macros_refine
nsleep tests/unit/test_lang_codegen_macros_refine.c nightly-codegen-extern_runs nightly-codegen-pymeth
nwake tests/unit/test_lang_codegen_extern_runs.c nightly-codegen-extern_runs
nwake tools/codegen_parity.cflags nightly-codegen-macros_refine nightly-codegen-pymeth nightly-codegen-chan_domain
nwake tests/lang_cases/codegen/166_timed_recv.velo nightly-codegen-chan_domain
nwake tools/release_report.sh nightly-tooling-release_report
nsleep tools/release_report.sh nightly-tooling-orch_backup nightly-tooling-stop_row
nwake tools/gitea_dump.sh nightly-tooling-orch_backup
nwake apps-velo/loopboard.velo nightly-tooling-orch_backup
nwake tools/decline_census.sh nightly-tooling-load_scale
nwake tools/runtime_archives.sh nightly-tooling-release_report
nwake tools/scratch_copy.sh nightly-tooling-idle_bench
nwake src/velo/core/stop_signal.c nightly-stop
nwake src/velo/lib/cuda_args.c nightly-cuda
nwake apps-velo/landq.velo nightly-apps-asan
nwake src/velo/lang/lexer.c nightly-fmt
nwake src/velo/lang/shared_coll.c nightly-shared-coll
nsleep src/velo/lang/codegen.c nightly-codegen-copy nightly-stop nightly-cuda
nsleep src/velo/lang/vm.c nightly-codegen-copy nightly-apps-asan
nwake tools/shell_session.sh nightly-shell
nwake tools/shell_session.py nightly-shell
nwake src/velo/lib/term.c nightly-shell
nwake src/velo/lang/stdlib/term.velo nightly-shell
nwake src/velo/lang/stdlib/tui.velo nightly-shell
nwake apps-velo/velofmt.velo nightly-fmt
nwake apps-velo/veloscan.velo nightly-fmt
nwake tools/velofmt_roundtrip.sh nightly-fmt
nsleep examples/x.velo nightly-fmt nightly-shell
nsleep tests/lang_cases/x.velo nightly-fmt nightly-shell
nwake apps-velo/landq_lease.velo nightly-landq
nwake apps-velo/loopboard_landq.velo nightly-landq
nwake tools/board_scan.sh nightly-landq
nwake tools/landq.sh nightly-landq
nwake tools/velo_load.sh nightly-velo-load
nwake apps-velo/velo_load_ctl.velo nightly-velo-load
nwake tools/finish_slice.sh nightly-landq
nwake tests/system/scripts/x.velosh nightly-shell
nsleep src/velo/core/sync.c nightly-pools nightly-codegen-copy nightly-shell
nsleep src/velo/lang/parser.c nightly-fmt nightly-codegen-copy
nsleep src/velo/lang/typecheck.c nightly-shell
nsleep tests/x.c nightly-shell nightly-codegen-copy
nsleep apps-velo/loopboard.velo nightly-landq
nsleep src/velo/lang/vm.c nightly-landq
nsleep src/velo/lang/vm.c nightly-shell
nsleep src/velo/main.c nightly-shell
nsleep tests/system/run_tests.py nightly-shell
# THE NIGHTLY-ONLY SWEEPS (user ruling 2026-11-19): no diff wakes them, not
# even the code each one sweeps
for f in src/velo/core/sync.c src/velo/core/arena.c src/velo/lang/codegen.c \
    src/velo/lang/typecheck.c src/velo/lang/parser.c src/velo/lang/vm_frame.c \
    src/velo/lang/escape.c src/velo/lang/query.c examples/x.velo bench/x.c \
    tools/fuzz_x.sh tools/parity.sh; do
    nsleep "$f" nightly-parity-san nightly-bench nightly-pools nightly-rewind \
        nightly-cores nightly-fuzz nightly-ast-census nightly-query nightly-landq
done
p=$(plan)
check "clean tree: the shell VM shards are in the nightly exclude" sh -c "printf '%s\n' '$p' | grep '^exclude-nightly-regex' | grep -q 'system_shell_pipes_vm_'"

git mv src/velo/core/sync.c tests/moved.c
p=$(plan)
check "rename out of core still wakes tsan (no rename detection)" has "$p" "nightly-run: nightly-tsan"
git reset -q --hard

check "bad --base refused" sh -c "cd '$sandbox/r' && ! sh '$script' --table '$table' --base nosuchrev >/dev/null 2>&1"

printf 'bad\trow\n' >"$sandbox/bad.tsv"
check "malformed table refused (exit 2)" sh -c \
    "cd '$sandbox/r' && ! sh '$script' --table '$sandbox/bad.tsv' >/dev/null 2>&1"

if [ -n "${VELO_SELFTEST_BUILD_DIR:-}" ] &&
    ctest --test-dir "$VELO_SELFTEST_BUILD_DIR" -N >"$sandbox/n.txt" 2>/dev/null; then
    sed -n 's/^ *Test *#[0-9]*: //p' "$sandbox/n.txt" >"$sandbox/names.txt"
    sh "$script" --table "$table" --list-regexes >"$sandbox/re.txt"
    while read -r g re; do
        n=$(grep -cE "$re" "$sandbox/names.txt" || true)
        check "group $g: regex matches >=1 real case" [ "$n" -ge 1 ]
        # nightly-*, docs-* and landing-skip* rows are separate axes and may
        # overlap the others (a docs-* case stays in the base set)
        case $g in nightly-* | docs-* | landing-skip*) continue ;; esac
        grep -E "$re" "$sandbox/names.txt" >>"$sandbox/all.txt" || true
    done <"$sandbox/re.txt"
    dups=$(sort "$sandbox/all.txt" | uniq -d)
    check "no case belongs to two groups" [ -z "$dups" ]
    # THE JOINED EXCLUDE REGEX OVERFLOWS CMAKE (2026-11-19): a clean tree
    # defers every row, so --land's and the nightly regex joined carry more
    # than CMake's 31 groups, ctest silently drops the filter, and
    # tools/ctest_exclude.sh must refuse that regex and expand it instead.
    p=$(plan)
    joined="$(printf '%s\n' "$p" | sed -n 's/^exclude-regex: //p')|$(printf '%s\n' "$p" | sed -n 's/^exclude-nightly-regex: //p')"
    groups=$(printf '%s' "$joined" | tr -cd '(' | wc -c)
    check "the clean-tree joined regex has more than 31 groups ($groups)" [ "$groups" -gt 31 ]
    bd=$VELO_SELFTEST_BUILD_DIR
    check "ctest_exclude --as-is refuses the joined regex" sh -c \
        "! sh '$here/ctest_exclude.sh' --as-is '$bd' '$joined' >/dev/null 2>&1"
    if E=$(sh "$here/ctest_exclude.sh" "$bd" "$joined"); then rc=0; else rc=1; fi
    check "ctest_exclude expands the joined regex" [ "$rc" -eq 0 ]
    want=$(grep -vcE "$joined" "$sandbox/names.txt" || true)
    got=$(ctest --test-dir "$bd" -N -E "$E" | sed -n 's/^ *Test *#[0-9]*: //p' | grep -c . || true)
    check "the expanded -E leaves exactly the base set ($got of want $want)" [ "$got" -eq "$want" ]
else
    echo "skip table-vs-ctest checks (no VELO_SELFTEST_BUILD_DIR)"
fi

# nightly-tsan's header globs: every tracked public header outside
# include/velo/{lang,apps}/ wakes it, and none inside does (`*` crosses `/`).
tglobs=$(grep -vE '^[[:space:]]*(#|$)' "$table" | awk -F'\t' '$1 == "nightly-tsan" { print $3 }')
bad=""
set -f
for f in $(git -C "$here/.." ls-files 'include/velo/*.h' 2>/dev/null); do
    hit=0
    for g in $tglobs; do
        # shellcheck disable=SC2254
        case $f in $g) hit=1; break ;; esac
    done
    case $f in
    include/velo/lang/* | include/velo/apps/*) [ "$hit" = "0" ] || bad="$bad $f" ;;
    *) [ "$hit" = "1" ] || bad="$bad $f" ;;
    esac
done
set +f
check "nightly-tsan header globs: core headers wake it, lang/apps ones do not${bad:+ (wrong:$bad)}" [ -z "$bad" ]

# Every path glob of the table matches at least one tracked file: a dead glob
# is a group that can never wake (the reviewer of the nightly rows found four).
# The exceptions are a `nightly-*` row whose globs are `-` (declared never to
# wake: its cases run only in the nightly), a `landing-skip*` row (globs `-`:
# no diff wakes it in --land) and `docs-gates` (globs `-`: it runs in every
# docs-only diff); `-` elsewhere stays dead.
git -C "$here/.." ls-files >"$sandbox/tracked.txt" 2>/dev/null || : >"$sandbox/tracked.txt"
if [ -s "$sandbox/tracked.txt" ]; then
    dead=""
    set -f
    for g in $(grep -vE '^[[:space:]]*(#|$)' "$table" |
        awk -F'\t' '!(($1 ~ /^nightly-/ || $1 ~ /^landing-skip/ || $1 == "docs-gates") && $3 == "-") { print $3 }'); do
        hit=0
        while IFS= read -r f; do
            # shellcheck disable=SC2254
            case $f in $g) hit=1; break ;; esac
        done <"$sandbox/tracked.txt"
        [ "$hit" = "1" ] || dead="$dead $g"
    done
    set +f
    check "no dead path glob in the table${dead:+ (dead:$dead)}" [ -z "$dead" ]
fi

if [ "$fail" -ne 0 ]; then
    echo "ladder_paths_selftest: FAILED"
    exit 1
fi
echo "ladder_paths_selftest: all ok"
