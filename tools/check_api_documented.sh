#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every PUBLIC top-level declaration in src/velo/lang/stdlib/*.velo must carry
# a docstring (gitea #54 slice a — NOT backlog #54, the unrelated Windows file
# layer; the Doxygen-generation slice (b) is separate, later work).
#
# WHY A GATE, NOT JUST THE CHECKER'S EXISTING NAG. The front end already nags
# about an undocumented declaration (parser.c's docstring_ok / typecheck_types_diag.c's
# tc_note), but only for a BODIED task or method — the missing docstring there
# is a NOTE, not a failure, by design (see CLAUDE.md's docstring seam table):
# a user's own program should not be forced to document every helper. That nag
# NEVER FIRES for a body-less `@extern`/`@native` declaration, though, and
# almost everything in this stdlib is exactly that: check_extern_task and
# check_native_task (typecheck.c) never read task->doc, and there is no
# SYNTAX for one to read — a body-less task has no ':' and no block, so there
# is nowhere for a `"""..."""` to lift out of (parser_decl.c's parse_fn_tail,
# allow_bodyless arm). The existing convention across the stdlib (debug.velo
# is the fullest example) is a plain `#` comment directly above the
# declaration (and its decorator, if any) instead — this gate is that
# convention made mechanical, for the STDLIB specifically. It changes no
# checker behaviour and asserts nothing about a user's own program.
#
# "DOCUMENTED" MEANS ONE OF TWO THINGS, matching the two shapes a stdlib
# declaration comes in:
#   - a BODIED declaration (an ordinary task, a struct/enum/type with a `:`
#     block) — the parser's own docstring, `"""..."""` as the first line of
#     the body;
#   - a BODY-LESS declaration (`@extern`/`@native` task, an `@extern` opaque
#     struct, a `const`) — a `#` comment on the line immediately above the
#     declaration (or above its decorator block, if it carries one — a
#     decorator may itself span several lines, as some `@extern[...]` rows
#     with many keys do; every line of it is skipped the same way).
# A declaration whose name starts with `_` is MODULE-PRIVATE (naming.md, #27,
# ENFORCED by the checker — `from mod import _x` is a compile error and
# `import *` never binds it) and is therefore not public API; this gate does
# not require a docstring for one; the underscore is grep can't be fooled by
# formatting, unlike an "is this exported" heuristic.
#
# TEXT-LEVEL, NOT A PARSE, on purpose and by the same argument
# check_cases_registered.sh already makes for its corpus: this needs no
# compiler, gives a file:line the moment something regresses, and reuses the
# one existing convention (a leading `#` comment) rather than inventing a new
# annotation syntax the language does not have. The alternative considered and
# rejected was a small C harness walking the parsed stdlib ASTs — heavier to
# build and to keep in the ladder for a question a dozen lines of awk answers
# exactly as well. `apps-velo/velodump.velo` was also considered (it already
# dumps the LEXER's token stream, comments included) — but it is a lexer-level
# dump with no notion of "this comment belongs to that declaration", so using
# it would mean re-deriving the same adjacency rule this script already
# encodes, in a second language, for no accuracy gained.
#
# Usage: check_api_documented.sh <repo-root>
set -eu

root=$1
stdlib=$root/src/velo/lang/stdlib

# FAIL LOUDLY WHEN THERE IS NOTHING TO CHECK — the cases_registered lesson: a
# moved/renamed directory must not silently report "0 undocumented" forever.
[ -d "$stdlib" ] || {
    echo "no stdlib directory: $stdlib" >&2
    exit 2
}

# The scan itself lives in two files, both loaded as awk PROGRAM text (not
# data): api_doc_adjacency.awk holds the walk-up-past-decorators rule shared
# with tools/velodoc_filter.awk (gitea #54 slice b) -- one copy, not a
# drifting second inline one -- and check_api_documented.awk is this gate's
# own scan built on top of it. Both are siblings of THIS script, not of the
# scanned <repo-root> -- the api_documented_selftest.sh corpora point $1 at a
# throwaway mktemp root with no tools/ dir at all.
self=$(cd "$(dirname "$0")" && pwd)
adjacency_awk="$self/api_doc_adjacency.awk"
scan_awk="$self/check_api_documented.awk"
[ -f "$adjacency_awk" ] || {
    echo "missing $adjacency_awk" >&2
    exit 2
}
[ -f "$scan_awk" ] || {
    echo "missing $scan_awk" >&2
    exit 2
}

missing=$(mktemp)
totals=$(mktemp)
trap 'rm -f "$missing" "$totals"' EXIT INT TERM
: >"$missing"
: >"$totals"

nfiles=0
stdlib_paths=$(sh "$self/stdlib_files.sh" "$root" 2>/dev/null | cut -f1 |
    sed "s|^|$root/|") || true
IFS='
'
for f in $stdlib_paths; do
    [ -f "$f" ] || continue
    nfiles=$((nfiles + 1))
    out=$(awk -f "$adjacency_awk" -f "$scan_awk" "$f")
    printf '%s\n' "$out" | LC_ALL=C grep '^MISS' >>"$missing" || true
    printf '%s\n' "$out" | LC_ALL=C grep '^TOTAL' >>"$totals" || true
done
unset IFS

if [ "$nfiles" -eq 0 ]; then
    echo "no *.velo files found under $stdlib — has the stdlib moved?" >&2
    exit 2
fi

total=0
documented=0
while IFS="$(printf '\t')" read -r _ _ t d; do
    total=$((total + t))
    documented=$((documented + d))
done <"$totals"

if [ "$total" -eq 0 ]; then
    echo "no public declarations found under $stdlib — has the scan regressed?" >&2
    exit 2
fi

echo "stdlib API documented: $documented / $total"

n_missing=$(wc -l <"$missing" | tr -d ' ')
if [ "$n_missing" -gt 0 ]; then
    echo "UNDOCUMENTED PUBLIC DECLARATIONS (add a docstring, or a '#' comment" \
        "directly above a body-less one):" >&2
    while IFS="$(printf '\t')" read -r _ file line kind name; do
        echo "  $file:$line: $kind $name" >&2
    done <"$missing"
    exit 1
fi

exit 0
