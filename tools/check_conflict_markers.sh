#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# CONFLICT-MARKER GATE (gitea #1857): refuses an ADDED line that is a git
# conflict marker (`<<<<<<< `, a bare `=======`, `>>>>>>> `, at column 0) in
# any text file (a conflict block left by an autostash pop or a hand merge).
#
# Judges only lines a diff adds, so a file that holds a marker legitimately in
# existing text is never judged. Without --cached the diff is base -> WORKING
# TREE (committed, staged, unstaged and untracked files alike); the base is, in
# order, $VELO_CONFLICT_BASE, tools/upstream_base.sh, HEAD~, the empty tree;
# a base that does not resolve falls back to HEAD (never to a pass).
# --cached judges the staged diff only (the pre-commit hook).
# Binary files add no text lines to a diff and are never read.
#
# Usage: check_conflict_markers.sh [--cached] <repo-root>
# Exit: 0 clean; 1 a marker was added (file:line printed, bounded); 2 unusable
# root or a failed git diff (a caller treats ANY exit but 0 as a failure of the
# commit, never a pass); 77 not a git work tree (ctest SKIP).
set -u

cached=0
if [ "${1:-}" = "--cached" ]; then
    cached=1
    shift
fi
root=${1:-}
[ -d "$root" ] || {
    echo "check_conflict_markers: no repo root '$root'" >&2
    exit 2
}
(cd "$root" && git rev-parse --is-inside-work-tree) >/dev/null 2>&1 || {
    echo "check_conflict_markers: $root is not a git work tree" >&2
    exit 77
}

work=$(mktemp -d "${TMPDIR:-/var/tmp}/velo_conflict_markers_XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM

# One awk program reads a -U0 diff (added lines carry a file and a line number).
scan_diff() {
    awk '
/^--- / { hdr = 1; next }
hdr && /^\+\+\+ / { f = substr($0, 7); hdr = 0; next }
/^@@ / {
    s = $3
    sub(/^\+/, "", s)
    n = split(s, p, ",")
    ln = p[1] + 0
    hdr = 0
    next
}
/^\+/ {
    t = substr($0, 2)
    if (t ~ /^<<<<<<< / || t ~ /^=======$/ || t ~ /^>>>>>>> /) {
        print f ":" ln ": " t
    }
    ln++
}'
}

if [ "$cached" -eq 1 ]; then
    (cd "$root" && git diff --cached -U0 --no-color --no-ext-diff --relative \
        --src-prefix=a/ --dst-prefix=b/) >"$work/diff" || {
        echo "check_conflict_markers: git diff failed" >&2
        exit 2
    }
else
    base=${VELO_CONFLICT_BASE:-}
    if [ -z "$base" ]; then
        if base=$(sh "$(dirname "$0")/upstream_base.sh" "$root"); then
            :
        elif base=$(cd "$root" && git rev-parse --verify -q HEAD~ 2>/dev/null); then
            :
        else
            base=4b825dc642cb6eb9a060e54bf8d69288fbee4904
        fi
    fi
    # An unusable base (a stale $VELO_LAND_BASE, a ref this clone lacks) never
    # turns the gate off: judge against HEAD, then the empty tree.
    if ! (cd "$root" && git rev-parse --verify -q "$base^{tree}") >/dev/null 2>&1; then
        echo "check_conflict_markers: base '$base' unusable, judging against HEAD" >&2
        if (cd "$root" && git rev-parse --verify -q "HEAD^{tree}") >/dev/null 2>&1; then
            base=HEAD
        else
            base=4b825dc642cb6eb9a060e54bf8d69288fbee4904
        fi
    fi
    (cd "$root" && git diff -U0 --no-color --no-ext-diff --relative \
        --src-prefix=a/ --dst-prefix=b/ "$base") >"$work/diff" || {
        echo "check_conflict_markers: git diff failed" >&2
        exit 2
    }
fi
scan_diff <"$work/diff" >"$work/hits"

if [ "$cached" -eq 0 ]; then
    # Untracked files: every line is an added line; a binary file is skipped.
    (cd "$root" && git ls-files --others --exclude-standard) |
        while IFS= read -r f; do
            [ -f "$root/$f" ] || continue
            grep -Iq . "$root/$f" 2>/dev/null || continue
            awk -v f="$f" '/^(<<<<<<< |=======$|>>>>>>> )/ { print f ":" FNR ": " $0 }' "$root/$f"
        done >>"$work/hits"
fi

if [ -s "$work/hits" ]; then
    echo "check_conflict_markers: an added line is a git conflict marker:" >&2
    head -n 20 "$work/hits" | head -c 4000 >&2
    total=$(wc -l <"$work/hits" | tr -d ' ')
    [ "$total" -le 20 ] || echo "($((total - 20)) more)" >&2
    echo "(resolve the conflict; a markdown setext underline of exactly seven = counts too: use a # heading or another length)" >&2
    exit 1
fi
exit 0
