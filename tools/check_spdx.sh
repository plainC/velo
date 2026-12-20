#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every source file under the licensed directories carries ONE SPDX line
# naming that directory's license. Registered as the ctest case
# `spdx_headers`; its self-test is tools/check_spdx_selftest.sh
# (`spdx_headers_tooling`).
#
# Usage: check_spdx.sh <repo-root> [<allow-list> [<areas>]]
#   <allow-list> defaults to <repo-root>/tools/check_spdx.allow, <areas> to the
#   check_spdx.areas beside this script.
#
# THE RULE. A file of a source kind (*.c *.m *.h *.inc *.spec *.velo *.py *.sh
# *.cmake *.awk *.velosh, CMakeLists.txt; *.md under docs/) in a directory
# tools/check_spdx.areas names has EXACTLY ONE comment-shaped
# SPDX-License-Identifier line in the whole file; that line is within the first
# 5 lines and states the license the table gives the file, the whole expression
# compared. The table's FIRST matching row decides; a `skip` row is third-party
# code, never scanned, and a row's `runtime` or `tool` stands for the two
# expressions below. `runtime AND <id>` is runtime code carrying
# third-party data under <id> too (<id> one of $runtime_and_ok); the boundary
# reads it as `runtime`. A C file's line must sit INSIDE its first comment
# block: line 1 opens a comment (`/*` or `//`) and no `*/` closes it before the SPDX
# line; when it opens with `//`, every line up to the SPDX line is itself a `//`
# line (a blank or code line splits the block). The texts are in LICENSES/ and
# LICENSE is the guide.
#
# "Comment-shaped" = the line starts (after blanks) with `#`, `//`, `/*` or
# `*`; in a .md file it is exactly `<!-- SPDX-License-Identifier: <x> -->`, so a
# code listing in a document is not a header. A string literal or a grep pattern
# holding the identifier is not a header line, so a tool that talks about the
# header (this one) is not counted twice.
#
# THE BOUNDARY, checked when <repo-root>/src/CMakeLists.txt exists. A license
# line can be right for the table while the table is wrong for the code, so:
#   - every source of velo_core, velo_lib and velo_lang_rt is `runtime` (lisp*
#     excepted, the one tool group in velo_lib, and the vendored zlib under
#     src/velo/lib/zlib/ and libsodium under src/velo/lib/sodium/, `skip`:
#     upstream's files, unchanged, under their own licences, docs/vendor.md
#     says what each asks of a binary), and every source of velo_lang,
#     velo_apps_c and velo_apps named by path is `tool`. Each target must read
#     non-empty, a runtime target must list nothing but paths, and no CMake
#     file may add to a checked target with target_sources();
#   - every project header a runtime file includes is `runtime`;
#   - every velo/ header generated C can name is `runtime`: a quoted name in a
#     hand-written file under src/velo/ outside an #include line, and a
#     `header="velo/..."` in the stdlib.
#
# THE ALLOW-LIST (tools/check_spdx.allow) names a file that carries NO line,
# never one with a wrong line, one `<path> <reason>` per line (`#` starts a comment). An entry
# without a reason fails; an entry naming a file outside the scan set fails
# (stale); an entry whose file has any SPDX line fails too, right or wrong (the
# list only shrinks, and it never hides a wrong license). A fixture whose BYTES are the test (a formatter input
# compared byte-for-byte) is the only kind of entry expected there.
#
# FILE SET. Tracked files (`git ls-files`) when <repo-root> is a git work
# tree, so build output and scratch files never count; otherwise every file
# under the directories (the self-test's throwaway fixtures). It runs no
# program under test: the only text it captures is grep's SPDX-matching
# lines of a source file, so there is no program output to bound.
set -u

root=${1:?usage: check_spdx.sh <repo-root> [<allow-list> [<areas>]]}
allow=${2:-$root/tools/check_spdx.allow}
areas=${3:-$(dirname "$0")/check_spdx.areas}

runtime_expr="LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime"
tool_expr="GPL-2.0-or-later WITH AdditionRef-Velo-Tool"
# The licences a `runtime AND <id>` row may add, permissive only: Unicode-3.0
# for data, MIT-CMU for code that follows Pillow (src/velo/lib/imageops.c).
runtime_and_ok="Unicode-3.0 MIT-CMU"

[ -f "$areas" ] || {
    echo "spdx_headers: no area table at $areas" >&2
    exit 2
}
# The top-level directories the table names.
dirs=$(grep -v '^#' "$areas" | awk 'NF {sub(/\/.*/, "", $1); print $1}' | sort -u)

tmp=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_spdx_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT

# The scan set, one repo-relative path per line.
if git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1 &&
    [ "$(cd "$root" && git rev-parse --show-prefix 2>/dev/null)" = "" ]; then
    # shellcheck disable=SC2086 # $dirs is a word list on purpose
    (cd "$root" && git ls-files -- $dirs) >"$tmp/all" || exit 2
else
    for d in $dirs; do
        [ -d "$root/$d" ] || continue
        (cd "$root" && find "$d" -type f) >>"$tmp/all"
    done
fi
# <path> TAB <license word>, in scan order: the table's first matching row.
LC_ALL=C sort -u "$tmp/all" |
    awk -v table="$areas" '
    BEGIN {
        while ((getline line <table) > 0) {
            if (line ~ /^#/ || line !~ /[^ ]/) continue
            split(line, f, " ")
            n++; pat[n] = f[1]
            lic[n] = substr(line, index(line, " ") + 1)
        }
    }
    {
        w = ""
        for (i = 1; i <= n; i++) {
            if (index($0, pat[i]) == 1) { w = lic[i]; break }
        }
        if (w == "" || w == "skip") next
        if ($0 ~ /\.(c|m|h|inc|spec|velo|py|sh|cmake|awk|velosh)$/ ||
            $0 ~ /(^|\/)CMakeLists\.txt$/ ||
            ($0 ~ /^docs\// && $0 ~ /\.md$/)) {
            print $0 "\t" w
        }
    }' >"$tmp/classed"
if [ "$(wc -l <"$tmp/classed")" -eq 0 ]; then
    echo "spdx_headers: the scan set is empty" >&2
    exit 2
fi
cut -f1 "$tmp/classed" >"$tmp/scan"

# spdx_hits <path>: the file's header-shaped SPDX lines, grep -n form.
spdx_hits() {
    case "$1" in
    *.md)
        grep -nE '^<!-- SPDX-License-Identifier: .* -->$' "$root/$1" 2>/dev/null
        ;;
    *)
        grep -nE '^[[:space:]]*(#+|//+|/\*+!?|\*)[[:space:]]*SPDX-License-Identifier:' \
            "$root/$1" 2>/dev/null
        ;;
    esac
}

# The allow-list: path set + malformed-entry check.
: >"$tmp/allowed"
bad=0
if [ -f "$allow" ]; then
    n=0
    while IFS= read -r line || [ -n "$line" ]; do
        n=$((n + 1))
        case "$line" in
        '' | '#'*) continue ;;
        esac
        path=$(printf '%s\n' "$line" | awk '{print $1}')
        reason=$(printf '%s\n' "$line" | awk '{$1=""; sub(/^ +/, ""); print}')
        if [ -z "$reason" ]; then
            echo "spdx_headers: $allow:$n: entry '$path' has no reason" >&2
            bad=$((bad + 1))
            continue
        fi
        if [ -f "$root/$path" ] && [ -n "$(spdx_hits "$path")" ]; then
            echo "spdx_headers: $allow:$n: '$path' has an SPDX line;" \
                "the list is for a file that carries none" >&2
            bad=$((bad + 1))
            continue
        fi
        if ! grep -qxF "$path" "$tmp/scan"; then
            echo "spdx_headers: $allow:$n: stale entry '$path'" \
                "(not a scanned source file)" >&2
            bad=$((bad + 1))
            continue
        fi
        printf '%s\n' "$path" >>"$tmp/allowed"
    done <"$allow"
fi

# check_one <path> <expected-license>: prints the defect, returns 1 on one.
check_one() {
    f=$root/$1
    hits=$(spdx_hits "$1")
    count=$(printf '%s' "$hits" | grep -c '^')
    if [ "$count" -eq 0 ]; then
        echo "$1: no SPDX-License-Identifier line"
        return 1
    fi
    if [ "$count" -gt 1 ]; then
        echo "$1: $count SPDX-License-Identifier lines (lines" \
            "$(printf '%s\n' "$hits" | cut -d: -f1 | tr '\n' ' ')), want one"
        return 1
    fi
    lineno=${hits%%:*}
    if [ "$lineno" -gt 5 ]; then
        echo "$1:$lineno: SPDX line not within the first 5 lines"
        return 1
    fi
    lic=$(printf '%s\n' "$hits" |
        sed -E 's/.*SPDX-License-Identifier:[[:space:]]*//;
                s/[[:space:]]*(\*\/|-->)?[[:space:]]*$//')
    if [ "$lic" != "$2" ]; then
        echo "$1:$lineno: license '$lic', want '$2'"
        return 1
    fi
    case "$1" in
    *.c | *.m | *.h | *.inc | *.spec)
        head -n "$lineno" "$f" | awk -v n="$lineno" -v p="$1" '
            NR == 1 && $0 !~ /^[[:space:]]*\/[*\/]/ {
                print p ": line 1 does not open a comment"; bad = 1; exit
            }
            NR == 1 && /^[[:space:]]*\/\// { slash = 1 }
            NR < n && slash && $0 !~ /^[[:space:]]*\/\// {
                print p ":" NR ": the first // block is split before the SPDX line"
                bad = 1; exit
            }
            NR < n && /\*\// {
                print p ":" NR ": first comment block closes before the SPDX line"
                bad = 1; exit
            }
            END { exit bad }' || return 1
        ;;
    esac
    return 0
}

fails=0
checked=0
allowed=0
while IFS=$(printf '\t') read -r p word; do
    case "$word" in
    runtime) want=$runtime_expr ;;
    tool) want=$tool_expr ;;
    "runtime AND "*)
        id=${word#runtime AND }
        case " $runtime_and_ok " in
        *" $id "*) want="$runtime_expr AND $id" ;;
        *)
            echo "spdx_headers: $p: 'runtime AND $id' adds a licence" \
                "outside '$runtime_and_ok'" >&2
            fails=$((fails + 1))
            continue
            ;;
        esac
        ;;
    *) want=$word ;;
    esac
    if grep -qxF "$p" "$tmp/allowed"; then
        allowed=$((allowed + 1))
        continue
    fi
    checked=$((checked + 1))
    msg=$(check_one "$p" "$want") || {
        echo "spdx_headers: $msg" >&2
        fails=$((fails + 1))
    }
done <"$tmp/classed"

# word_of <path>: the table's word for a path, tracked or not; empty when no
# row names it. Only the first word on purpose: a `runtime AND <id>` row is
# `runtime` to the boundary.
word_of() {
    awk -v p="$1" '/^#/ || !NF { next } index(p, $1) == 1 { print $2; exit }' \
        "$areas"
}

# target_tokens <target>: what add_library(<target> ...) lists, one per line,
# the keywords and comments gone.
target_tokens() {
    awk -v t="$1" '
        {
            line = $0
            sub(/#.*/, "", line)
            if (!on) {
                low = tolower(line)
                if (low !~ /^[[:space:]]*add_library[[:space:]]*\(/) next
                sub(/^[^(]*\([[:space:]]*/, "", line)
                n = split(line, f, /[[:space:]]+/)
                if (f[1] != t && f[1] != t ")") next
                on = 1
                line = substr(line, length(t) + 1)
            }
            done = index(line, ")") > 0
            gsub(/\)/, " ", line)
            n = split(line, f, /[[:space:]]+/)
            for (i = 1; i <= n; i++) {
                if (f[i] != "" && f[i] !~ /^(STATIC|SHARED|OBJECT|MODULE)$/) {
                    print f[i]
                }
            }
            if (done) exit
        }' "$root/src/CMakeLists.txt"
}

# normpath <path>: <path> with its `.` and `..` segments folded.
normpath() {
    printf '%s\n' "$1" | awk -F/ '{
        n = 0
        for (i = 1; i <= NF; i++) {
            if ($i == "." || $i == "") continue
            if ($i == ".." && n > 0) { n--; continue }
            s[++n] = $i
        }
        out = s[1]
        for (i = 2; i <= n; i++) out = out "/" s[i]
        print out
    }'
}

# boundary <message>: count a boundary defect.
boundary() {
    echo "spdx_headers: boundary: $1" >&2
    fails=$((fails + 1))
}

if [ -f "$root/src/CMakeLists.txt" ]; then
    # Every CMake file, comments gone, on one line: a target_sources() on a
    # checked target hides sources from target_tokens, however it is spelled.
    grep -E '(^|/)CMakeLists\.txt$|\.cmake$' "$tmp/all" |
        while IFS= read -r c; do
            sed 's/#.*//' "$root/$c"
        done | tr '\n' ' ' >"$tmp/cmake_flat"
    for t in velo_core velo_lib velo_lang_rt velo_lang velo_apps_c velo_apps; do
        target_tokens "$t" >"$tmp/tokens"
        [ -s "$tmp/tokens" ] || boundary "$t lists no sources the gate can read"
        if grep -qiE "target_sources[[:space:]]*\([[:space:]]*$t[[:space:]]" \
            "$tmp/cmake_flat"; then
            boundary "target_sources($t) is invisible to this gate"
        fi
        while IFS= read -r tok; do
            case "$tok" in
            velo/*.c | velo/*.m) s=src/$tok ;;
            *)
                # A tool target may list a generated unit through a variable;
                # a runtime target's list must be readable to the last token.
                case "$t" in
                velo_core | velo_lib | velo_lang_rt)
                    boundary "$t lists '$tok', which the gate cannot classify"
                    ;;
                esac
                continue
                ;;
            esac
            [ -f "$root/$s" ] || boundary "$s of $t is not on disk"
            w=$(word_of "$s")
            case "$t:$s" in
            velo_lib:src/velo/lib/lisp*) need=tool ;;
            velo_lib:src/velo/lib/zlib/*) need=skip ;;
            velo_lib:src/velo/lib/sodium/*) need=skip ;;
            velo_core:* | velo_lib:* | velo_lang_rt:*) need=runtime ;;
            *) need=tool ;;
            esac
            [ "$w" = "$need" ] ||
                boundary "$s of $t is '${w:-unclassed}', want '$need'"
        done <"$tmp/tokens"
    done

    # The project headers runtime files include: <from> TAB q|a TAB <name>. A
    # quoted name resolves through the includer's directory, then the build's
    # -I directories (src/CMakeLists.txt); an angle name through those alone,
    # so <string.h> never meets a sibling string.h.
    awk -F'\t' '$2 == "runtime" || $1 == "tests/system/codegen_driver.c" {
        print $1
    }' "$tmp/classed" | grep -E '\.(c|h|inc|spec)$' >"$tmp/runtime_c"
    while IFS= read -r f; do
        sed -n -e 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/q\t\1/p' \
            -e 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*<\([^>]*\)>.*/a\t\1/p' \
            "$root/$f" | awk -v f="$f" '{print f "\t" $0}'
    done <"$tmp/runtime_c" >"$tmp/includes"
    while IFS=$(printf '\t') read -r f form name; do
        dirs_i="include . src"
        [ "$form" = a ] || dirs_i="$(dirname "$f") $dirs_i"
        hit=
        for d in $dirs_i; do
            if [ -f "$root/$d/$name" ]; then
                hit=$(normpath "$d/$name")
                break
            fi
        done
        [ -n "$hit" ] || continue
        w=$(word_of "$hit")
        [ "$w" = runtime ] || [ "$w" = skip ] ||
            boundary "$f includes $hit, which is '${w:-unclassed}', want 'runtime'"
    done <"$tmp/includes"

    # The headers generated C can name.
    grep -E '^src/velo/.*\.(c|h|inc)$' "$tmp/all" | grep -v '\.gen\.' |
        while IFS= read -r c; do
            cat "$root/$c"
        done | sed 's#/\*[^*]*\*/##g' >"$tmp/emitter_text"
    {
        grep -vE '^[[:space:]]*(#[[:space:]]*include|/?\*)' "$tmp/emitter_text" |
            grep -oE '"<?velo/[^"\\<> ]+\.h>?\\?"' | tr -d '"\\<>'
        grep -E '#include (\\"|<)velo/' "$tmp/emitter_text" |
            grep -v '^[[:space:]]*#[[:space:]]*include' |
            grep -oE 'velo/[^"\\<> ]+\.h'
        sh "$(dirname "$0")/stdlib_files.sh" "$root" 2>/dev/null | cut -f1 |
            sed "s|^|$root/|" | xargs cat 2>/dev/null |
            grep -oE 'header[[:space:]]*=[[:space:]]*"<?velo/[^"<> ]+\.h>?"' |
            sed 's/.*"<\{0,1\}\(velo[^">]*\)>\{0,1\}"$/\1/'
    } | LC_ALL=C sort -u >"$tmp/emitted"
    while IFS= read -r name; do
        h=include/$name
        [ -f "$root/$h" ] || continue
        w=$(word_of "$h")
        [ "$w" = runtime ] ||
            boundary "generated C can include $h, which is '${w:-unclassed}'"
    done <"$tmp/emitted"
fi

# THE VENDOR INVENTORY, checked when <repo-root>/LICENSES or docs/vendor.md
# exists. Every `skip` row and every `runtime AND <id>` row of the table, and
# every directory holding a VENDOR.txt, is third-party code or data, so
# docs/vendor.md needs a `### ` heading naming it in backticks (a heading's
# path may extend the row's, or be its parent's: `include/vendor/argparse/`
# answers the row `include/vendor/`). A new vendoring cannot skip the inventory.
if [ -f "$root/docs/vendor.md" ] || [ -d "$root/LICENSES" ]; then
    {
        awk '!/^#/ && NF && ($2 == "skip" || ($2 == "runtime" && $3 == "AND")) {
            print $1
        }' "$areas"
        if git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
            (cd "$root" && git ls-files -- '*/VENDOR.txt')
        else
            (cd "$root" && find . -name VENDOR.txt | sed 's|^\./||')
        fi | sed 's|/VENDOR\.txt$||'
    } | sed 's|/$||' | LC_ALL=C sort -u >"$tmp/vendor_need"
    if [ -f "$root/docs/vendor.md" ]; then
        grep '^### ' "$root/docs/vendor.md" | grep -o '`[^`]*`' | tr -d '`' \
            >"$tmp/vendor_have"
    else
        : >"$tmp/vendor_have"
        boundary "docs/vendor.md is missing: it inventories the vendored code"
    fi
    while IFS= read -r p; do
        [ -n "$p" ] || continue
        if ! awk -v p="${p%/}" '{ t = $0; sub(/\/$/, "", t) }
                t == p || index(t, p "/") == 1 || index(p, t "/") == 1 { f = 1 }
                END { exit !f }' "$tmp/vendor_have"; then
            boundary "vendored $p has no '### ... \`$p\`' heading in docs/vendor.md"
        fi
    done <"$tmp/vendor_need"
fi

echo "spdx_headers: $checked file(s) checked, $allowed allow-listed," \
    "$fails missing/wrong, $bad allow-list problem(s)"
[ "$fails" -eq 0 ] && [ "$bad" -eq 0 ]
