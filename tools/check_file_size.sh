#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# FILE-SIZE RATCHET GATE (gitea #856, token hygiene 3). A file too big to read
# in one pass costs every future session its tokens, so no NEW over-size file
# may appear and no file may newly cross the threshold; the over-size files
# that exist today are held to a per-file CEILING in tools/file_size_allow.txt
# until split.
#
# SCOPE: files the diff touches under src/ include/ tests/ docs/ tools/, minus
# *.gen.* (checked-in generated code), tests/vendor/, src/velo/lib/zlib/,
# src/velo/lib/stb/ and src/velo/lib/sodium/ (vendored zlib, stb_image and
# libsodium, upstream's files), docs/reports/ and
# docs/api/ (the generated API reference: a header's page follows its size).
# THRESHOLDS (lines): $VELO_FILE_SIZE_CODE (default 3000) for
# .c .h .inc .velo .py .sh; $VELO_FILE_SIZE_DOC (default 1500) for .md.
# FAIL when (a) a NEW file exceeds its threshold, or (b) an EXISTING file that
# is over its threshold has MORE lines now than at the base, unless
# tools/file_size_allow.txt has a row `<path> <ceiling> <reason>` for it. A row
# is a soft CEILING with a fixed SLACK ($VELO_FILE_SIZE_SLACK, default 100
# lines): a listed file at or under <ceiling> + SLACK passes (over the ceiling
# it prints a stderr note), so concurrent writers growing one file by under
# SLACK lines in total never edit the same row. The first writer to take the
# file past <ceiling> + SLACK fails and owns the fix: shrink the addition or
# split the file (a pure move). THE LIMIT IS HARD: the diff may not RAISE a
# row's ceiling or ADD a row to tools/file_size_allow.txt, judged against the
# base's copy (user 2026-12-04, gitea #1998); lowering or deleting a row is
# fine. A listed
# file that is below its ceiling passes and prints a hint to lower the ceiling (or to delete
# the row once the file is back under its threshold); a row for a file that no
# longer exists fails. The hints go to stderr, visible in `ctest -V`. A file that shrinks or
# stays equal passes. A rename counts as a new file. A malformed row (no
# integer ceiling, or no reason) is exit 2.
#
# The base is, in order: $VELO_FILE_SIZE_BASE (any rev), else the output of
# tools/upstream_base.sh (the one definition of the base), else HEAD~, else the empty tree. The
# diff is base -> WORKING TREE (committed, staged, unstaged, untracked alike).
#
# --report: whole-tree mode; lists every over-threshold file with its size and
# whether it is allow-listed (exit 0).
#
# Usage: check_file_size.sh [--report] <repo-root>
# Exit: 0 clean; 1 a violation (bounded output); 2 unusable root / base;
# 77 not a git work tree (ctest SKIP).
set -eu

report=0
if [ "${1:-}" = "--report" ]; then
    report=1
    shift
fi
root=${1:-}
[ -d "$root/src" ] || {
    echo "check_file_size: no src/ under $root" >&2
    exit 2
}
code_max=${VELO_FILE_SIZE_CODE:-3000}
doc_max=${VELO_FILE_SIZE_DOC:-1500}
slack=${VELO_FILE_SIZE_SLACK:-100}
case $code_max$doc_max$slack in
'' | *[!0-9]*)
    echo "check_file_size: thresholds and slack must be integers" >&2
    exit 2
    ;;
esac
allow=$root/tools/file_size_allow.txt

work=$(mktemp -d "${TMPDIR:-/var/tmp}/velo_file_size_XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM

# limit_of <path>: the threshold, or empty when the file is out of scope.
limit_of() {
    case $1 in
    *.gen.* | tests/vendor/* | src/velo/lib/zlib/* | src/velo/lib/stb/* | \
        src/velo/lib/sodium/* | \
        docs/reports/* | \
        docs/api/*) return 0 ;;
    src/* | include/* | tests/* | docs/* | tools/*) ;;
    *) return 0 ;;
    esac
    case $1 in
    *.c | *.h | *.inc | *.velo | *.py | *.sh) echo "$code_max" ;;
    *.md) echo "$doc_max" ;;
    esac
}

# Every row must read `<path> <integer ceiling> <reason...>`; comments (#) and
# blank lines are skipped.
if [ -f "$allow" ]; then
    bad_rows=$(awk '/^[ \t]*#/ || NF == 0 { next }
        $2 !~ /^[0-9]+$/ || NF < 3 { print FILENAME ":" NR ": " $0; next }
        seen[$1]++ { print FILENAME ":" NR ": duplicate row for " $1 }' \
        "$allow" | head -n 5)
    if [ -n "$bad_rows" ]; then
        echo "check_file_size: malformed allow row (want '<path> <ceiling>" \
            "<reason>', one row per path):" >&2
        echo "$bad_rows" >&2
        exit 2
    fi
fi

# A row for a file that no longer exists (deleted or renamed) is stale.
if [ -f "$allow" ]; then
    : >"$work/stale"
    awk '/^[ \t]*#/ || NF == 0 { next } { print $1 }' "$allow" |
        while IFS= read -r rp; do
            [ -f "$root/$rp" ] ||
                echo "$rp: allow row for a file that does not exist" \
                    "(delete the row in tools/file_size_allow.txt)" \
                    >>"$work/stale"
        done
fi

# ceiling_of <path>: the recorded ceiling, or empty when not listed.
ceiling_of() {
    [ -f "$allow" ] || return 0
    awk -v p="$1" '$1 == p { print $2; exit }' "$allow"
}


if [ "$report" -eq 1 ]; then
    (
        cd "$root"
        find src include tests docs tools -type f 2>/dev/null | LC_ALL=C sort
    ) >"$work/files"
    : >"$work/rep"
    while IFS= read -r f; do
        lim=$(limit_of "$f")
        [ -n "$lim" ] || continue
        n=$(wc -l <"$root/$f")
        [ "$n" -gt "$lim" ] || continue
        ce=$(ceiling_of "$f")
        if [ -n "$ce" ]; then tag="allow-listed (ceiling $ce)"; else tag=NOT-allow-listed; fi
        echo "$f $n (limit $lim) $tag" >>"$work/rep"
    done <"$work/files"
    echo "check_file_size --report: $(wc -l <"$work/rep") file(s) over threshold"
    head -c 200000 "$work/rep"
    exit 0
fi

(cd "$root" && git rev-parse --is-inside-work-tree) >/dev/null 2>&1 || {
    echo "check_file_size: $root is not a git work tree" >&2
    exit 77
}
base=${VELO_FILE_SIZE_BASE:-}
if [ -z "$base" ]; then
    if base=$(sh "$(dirname "$0")/upstream_base.sh" "$root"); then
        :
    elif base=$(cd "$root" && git rev-parse --verify -q HEAD~ 2>/dev/null); then
        :
    else
        base=4b825dc642cb6eb9a060e54bf8d69288fbee4904
    fi
fi
(cd "$root" && git rev-parse --verify -q "$base^{tree}") >/dev/null 2>&1 || {
    echo "check_file_size: unusable base '$base'" >&2
    exit 2
}

# THE HARD LIMIT: no raised ceiling and no new row against the base's copy of
# the allow file. A base without the file (or with no rows) compares nothing.
: >"$work/bad"
if [ -f "$allow" ]; then
    : >"$work/base_allow"
    if (cd "$root" && git cat-file -e "$base:tools/file_size_allow.txt") \
        2>/dev/null; then
        (cd "$root" && git show "$base:tools/file_size_allow.txt") \
            >"$work/base_allow" 2>/dev/null || true
    fi
    [ ! -s "$work/base_allow" ] || awk 'FILENAME == ARGV[1] { if ($0 !~ /^[ \t]*#/ && NF > 0) b[$1] = $2; next }
        /^[ \t]*#/ || NF == 0 { next }
        !($1 in b) { print $1 ": a NEW allow row (ceiling " $2 \
            "); a file over its limit is shrunk or split, never listed"; next }
        $2 + 0 > b[$1] + 0 { print $1 ": the allow row RAISED from " b[$1] \
            " to " $2 "; shrink the addition or split the file (a pure move)" }' \
        "$work/base_allow" "$allow" >>"$work/bad"
fi

# Touched files (added or modified; deletions judge nothing). quotePath off so
# a non-ASCII name is not C-quoted (and then silently skipped).
(
    cd "$root"
    git -c core.quotePath=false diff --name-only --no-renames \
        --diff-filter=AM "$base" -- src include tests docs tools
) >"$work/diffnames" 2>/dev/null || {
    echo "check_file_size: git diff failed" >&2
    exit 2
}
(
    cd "$root"
    git -c core.quotePath=false ls-files --others --exclude-standard -- \
        src include tests docs tools
) >"$work/untracked" 2>/dev/null || true
cat "$work/diffnames" "$work/untracked" | LC_ALL=C sort -u >"$work/touched"

[ ! -f "$work/stale" ] || cat "$work/stale" >>"$work/bad"
while IFS= read -r f; do
    [ -f "$root/$f" ] || continue
    lim=$(limit_of "$f")
    [ -n "$lim" ] || continue
    now=$(wc -l <"$root/$f")
    ce=$(ceiling_of "$f")
    if [ "$now" -le "$lim" ]; then
        if [ -n "$ce" ]; then
            echo "check_file_size: hint: $f is $now lines, at or under its" \
                "threshold $lim; delete its row in" \
                "tools/file_size_allow.txt" >&2
        fi
        continue
    fi
    if [ -n "$ce" ]; then
        if [ "$now" -gt $((ce + slack)) ]; then
            echo "$f: $now lines is past its ceiling $ce + slack $slack" \
                "(shrink the addition or split the file; the allow row cannot be" \
                "raised)" >>"$work/bad"
        elif [ "$now" -gt "$ce" ]; then
            echo "check_file_size: note: $f is $now lines, over its ceiling" \
                "$ce by $((now - ce)); the next writer past +$slack must shrink" \
                "or split" >&2
        elif [ "$now" -lt "$ce" ]; then
            echo "check_file_size: hint: $f is $now lines, below its ceiling" \
                "$ce; lower the row in tools/file_size_allow.txt" >&2
        fi
        continue
    fi
    if (cd "$root" && git cat-file -e "$base:$f") 2>/dev/null; then
        was=$(cd "$root" && git show "$base:$f" | wc -l)
        [ "$now" -gt "$was" ] || continue
        echo "$f: over $lim lines and grew ($was -> $now)" >>"$work/bad"
    else
        echo "$f: new file of $now lines exceeds $lim" >>"$work/bad"
    fi
done <"$work/touched"

short=$(printf '%.8s' "$base")
if [ ! -s "$work/bad" ]; then
    echo "check_file_size: no touched file breaks the size ratchet" \
        "(base $short)"
    exit 0
fi
echo "check_file_size: the diff grows an over-size file or adds one (base" \
    "$short). Split it (new file, or move the growth elsewhere) or shrink" \
    "the addition; tools/file_size_allow.txt takes no new or raised row:" >&2
head -n 40 "$work/bad" | cut -c1-240 | head -c 20000 >&2
total=$(wc -l <"$work/bad")
[ "$total" -le 40 ] || echo "(... $((total - 40)) more)" >&2
exit 1
