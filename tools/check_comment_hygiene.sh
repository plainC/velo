#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# COMMENT-HYGIENE GATE (gitea #836, #848; the rule is CLAUDE.md "Comments are
# for a FUTURE reader", reviewer item 19; the sweep of the existing comments is
# gitea #837).
#
# THE RULE, for the C comments (/* ... */ and // ...) of the *.c, *.m, *.h and *.inc
# files under src/ and include/ (checked-in generated *.gen.c / *.gen.h / *.gen.inc and
# tests/vendor are excluded; tests/ is out of scope):
#   (a) NO ISSUE NUMBERS: `gitea #NNN` or a bare `#NNN`. Provenance belongs in
#       git blame / the commit message / NEWS; rationale goes in the comment or
#       a design doc it points to. The one exception is `TODO(#N)` /
#       `FIXME(#N)` pointing at an OPEN issue.
#   (b) NO HISTORY phrases, case-insensitive, whole-word, from this list:
#         used to | previously | no longer | formerly | the old (code|behaviour|
#         implementation|version|way|path) | it turned out | was a regression |
#         before the fix | before #N | was a bug | the review found |
#         (re-)review Blocker | slice N
#       ("is/are/be/was/gets used to <verb>" is contract prose, not history, and
#       is blanked before matching)
#
# THE GATE JUDGES ONLY THE COMMENT LINES A DIFF ADDS against a base, so there
# are no global pins: existing comments are never judged here (the sweep is
# #837). The base is, in order: $VELO_COMMENT_BASE (any rev), else
# the output of tools/upstream_base.sh (the one definition of the base), else
# HEAD~, else the empty tree. The
# diff is base -> WORKING TREE (committed, staged, unstaged and untracked
# files alike), so a tree with HEAD == base and no edits adds nothing and
# passes. A comment line is judged when the post-change file's comment text on
# an ADDED line matches (a) or (b); a comment that is merely moved or edited
# around an existing reference is judged only on the lines the diff touches.
#
# --report: whole-tree mode for the #837 sweep. Prints the two counts over
# every comment under src/ and include/ and exits 0 (VELO_COMMENT_HYGIENE_LIST=1
# lists every hit).
#
# SCOPE LIMITS. The comment scanner is a small awk state machine that honours
# string and character literals; it does not understand trigraphs or a "/*"
# produced by a macro. A history phrase split across two comment lines is not
# seen. Prose in docs/, tests/ and tools/ is out of scope.
#
# Usage: check_comment_hygiene.sh [--report] <repo-root>
# Exit: 0 clean (always in --report); 1 an added comment line violates the
# rule (file:line printed, bounded); 2 unusable root / base; 77 not a git work
# tree (ctest SKIP). A bare `#N` also catches prose like "slot #0": say "slot 0".
#
# Memory discipline: the scan reads source files only and writes its hits to a
# temp FILE; the shell reads back counts and a head -c bounded excerpt.
set -eu

report=0
if [ "${1:-}" = "--report" ]; then
    report=1
    shift
fi
root=${1:-}
[ -d "$root/src" ] || {
    echo "check_comment_hygiene: no src/ under $root" >&2
    exit 2
}

# The history phrases as one ERE alternation (the single copy of the list).
history_re='used to|previously|no longer|formerly|the old (code|behaviou?r|implementation|version|way|path)|it turned out|was a regression|before the fix|before #[0-9]+|was a bug|the review found|(re-)?review blocker|slice [0-9]+[a-z]*'
# An issue number: `gitea #N` and the bare `#N` both end in this. TODO(#N) and
# FIXME(#N) are blanked before matching.
issue_re='(^|[^a-z0-9_&])#[0-9]+'

work=$(mktemp -d "${TMPDIR:-/var/tmp}/velo_comment_hygiene_XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM

# 1. List the files (relative paths, sorted for a stable report).
(
    cd "$root"
    find src include -type f \( -name '*.c' -o -name '*.m' -o -name '*.h' -o -name '*.inc' \) \
        ! -name '*.gen.c' ! -name '*.gen.h' ! -name '*.gen.inc' ! -path '*/vendor/*' \
        ! -path 'src/velo/lib/zlib/*' ! -path 'src/velo/lib/stb/*' \
        ! -path 'src/velo/lib/sodium/*' 2>/dev/null |
        LC_ALL=C sort
) >"$work/files"

# 2. Extract comment text as `path:line:text`, one record per comment line.
(
    cd "$root"
    xargs awk '
function emit(txt) {
    if (txt != "") {
        print FILENAME ":" FNR ":" txt
    }
}
FNR == 1 { inblock = 0 }
{
    line = $0
    n = length(line)
    i = 1
    cur = ""
    while (i <= n) {
        c = substr(line, i, 1)
        d = substr(line, i + 1, 1)
        if (inblock) {
            if (c == "*" && d == "/") {
                inblock = 0
                i += 2
                emit(cur)
                cur = ""
                continue
            }
            cur = cur c
            i++
            continue
        }
        if (c == "\"" || c == "\047") {
            q = c
            i++
            while (i <= n) {
                c = substr(line, i, 1)
                if (c == "\\") {
                    i += 2
                    continue
                }
                if (c == q) {
                    break
                }
                i++
            }
            i++
            continue
        }
        if (c == "/" && d == "*") {
            inblock = 1
            i += 2
            continue
        }
        if (c == "/" && d == "/") {
            emit(substr(line, i + 2))
            i = n + 1
            continue
        }
        i++
    }
    if (inblock) {
        emit(cur)
    }
}' <"$work/files"
) >"$work/comments"

# 3. The ADDED lines (`path:line`), unless --report.
if [ "$report" -eq 0 ]; then
    (cd "$root" && git rev-parse --is-inside-work-tree) >/dev/null 2>&1 || {
        echo "check_comment_hygiene: $root is not a git work tree" >&2
        exit 77
    }
    base=${VELO_COMMENT_BASE:-}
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
        echo "check_comment_hygiene: unusable base '$base'" >&2
        exit 2
    }
    (cd "$root" &&
        git diff -U0 --no-color --no-ext-diff --relative --src-prefix=a/ \
            --dst-prefix=b/ "$base" -- src include) >"$work/diff" || {
        echo "check_comment_hygiene: git diff failed" >&2
        exit 2
    }
    (
        cd "$root"
        awk '
/^\+\+\+ / { f = substr($0, 7); next }
/^@@ / {
    s = $3
    sub(/^\+/, "", s)
    n = split(s, p, ",")
    start = p[1] + 0
    cnt = (n > 1) ? p[2] + 0 : 1
    for (k = 0; k < cnt; k++) {
        print f ":" (start + k)
    }
}' "$work/diff"
        git ls-files --others --exclude-standard -- src include 2>/dev/null |
            while IFS= read -r f; do
                [ -f "$f" ] || continue
                awk -v f="$f" '{ print f ":" FNR }' "$f"
            done
    ) >"$work/added"
fi

# 4. Hits, one per OCCURRENCE, as `kind<TAB>path:line<TAB>comment text`.
awk -v hre="$history_re" -v ire="$issue_re" -v report="$report" \
    -v addedf="$work/added" '
BEGIN {
    if (!report) {
        while ((getline ln < addedf) > 0) {
            add[ln] = 1
        }
    }
}
{
    pos = index($0, ":")
    rest = substr($0, pos + 1)
    pos2 = index(rest, ":")
    loc = substr($0, 1, pos + pos2 - 1)
    if (!report && !(loc in add)) {
        next
    }
    text = substr(rest, pos2 + 1)
    low = " " tolower(text)
    gsub(/(todo|fixme)\(#[0-9]+\)/, "@@", low)
    gsub(/[ (](is|are|be|been|was|were|being|gets?) used to /, " @@ ", low)
    t = low
    while (match(t, "(^|[^a-z0-9_])(" hre ")([^a-z0-9_]|$)")) {
        print "H\t" loc "\t" text
        t = substr(t, RSTART + RLENGTH - 1)
    }
    t = low
    while (match(t, ire)) {
        print "G\t" loc "\t" text
        t = substr(t, RSTART + RLENGTH)
    }
}' "$work/comments" >"$work/hits"

history_n=$(grep -c '^H' "$work/hits" || true)
issue_n=$(grep -c '^G' "$work/hits" || true)

if [ "$report" -eq 1 ]; then
    echo "check_comment_hygiene --report: history phrases $history_n," \
        "issue-number references $issue_n (whole tree, report only)"
    if [ "${VELO_COMMENT_HYGIENE_LIST:-0}" = 1 ]; then
        head -c 4000000 "$work/hits" | cut -c1-240
    fi
    exit 0
fi

short=$(printf '%.8s' "$base")
if [ "$history_n" -eq 0 ] && [ "$issue_n" -eq 0 ]; then
    echo "check_comment_hygiene: no added comment line violates the rule" \
        "(base $short)"
    exit 0
fi

echo "check_comment_hygiene: the diff adds $history_n history phrase(s) and" \
    "$issue_n issue-number reference(s) to src/ + include/ comments (base" \
    "$short). No issue numbers (only TODO(#N) / FIXME(#N)" \
    "for an OPEN issue) and no history: put provenance in the commit message" \
    "/ NEWS, rationale in the comment (CLAUDE.md)." >&2
head -n 40 "$work/hits" | cut -c1-240 | tr '\t' ' ' | head -c 20000 >&2
exit 1
