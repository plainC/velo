#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every `R<n>` rule entry in docs/lang/naming.md and every
# docs/lang/naming-rulings*.md (one numbering across all of them) must have a
# UNIQUE number (gitea #150), and no naming file or NEWS.md may hold a
# conflict marker, a garbled row head or (NEWS) a repeated bullet or heading:
# what a keep-both merge of two edits to one line leaves behind (gitea #1998).
# docs/lang/naming-rulings*.md merge with `merge=union` (.gitattributes): two
# edits to one row HEAD leave a repeated number, caught here; two edits to
# one CONTINUATION line keep both versions and NOTHING detects it (review).
#
# The naming census is an append-only numbered list, hand-maintained across
# many independently-landed slices — every entry looks like
# `- **R35 — <name> ...` at the top level of the "Inventories" section. Two
# entries picked up the SAME number twice already (R35: HTTP S5's
# `Handler`/`serve` and C2's dynamic `_` extent; R38: the macro bracket/call
# keyword-name ruling and the `model` module; R39: the `datasets` module and
# the `tls` module), each pair landed by parallel slices that both read the
# file's tail before the other's number had been committed. A silent
# collision like that reads as documentation until someone cites "R35" and
# gets the wrong rule — which happened: docs/http-server-design.md cited R35
# meaning the HTTP entry while docs/tensor-design.md cited R35 meaning the
# dynamic-extent entry, at the same time.
#
# NOT HYPOTHETICAL, and not merely aesthetic: a mechanical uniqueness check is
# what would have caught the collision at the erring commit instead of at
# the next person who typed "R35" and had to guess which rule they meant.
#
# Usage: check_naming_rules.sh <repo-root>
set -eu

root=$1
naming=$root/docs/lang/naming.md

[ -f "$naming" ] || {
    echo "no naming census: $naming" >&2
    exit 1
}

# naming.md, then every naming-rulings*.md in name order.
files=$naming
for f in "$root"/docs/lang/naming-rulings*.md; do
    [ ! -f "$f" ] || files="$files $f"
done

# A conflict marker (a merge left in the tree) in any ledger.
news=$root/NEWS.md
ledgers=$files
[ ! -f "$news" ] || ledgers="$ledgers $news"
marks=$(grep -nE '^(<<<<<<<|=======$|>>>>>>>)' $ledgers 2>/dev/null | head -n 5 || true)
if [ -n "$marks" ]; then
    echo "conflict marker(s) in a naming ledger or NEWS.md:" >&2
    printf '%s\n' "$marks" | sed 's/^/    /' >&2
    exit 1
fi

# A row head is `- **R<n> — ` (an em dash; one older row has a hyphen). A line
# that starts like a row and does not read so is garbled (a union merge of two
# edits to one head line, a truncated paste).
garbled=$(grep -nE '^- \*\*R' $files | grep -vE ':- \*\*R[0-9]+ (—|-) ' | head -n 5 || true)
if [ -n "$garbled" ]; then
    echo "garbled naming-rule row head(s) (want '- **R<n> — <name>'):" >&2
    printf '%s\n' "$garbled" | cut -c1-160 | sed 's/^/    /' >&2
    exit 1
fi

# A bullet or release heading repeated verbatim in NEWS.md: the shape of a
# union merge of two edits to one line (a tag renaming `## Unreleased` while
# a lane prepended under it).
if [ -f "$news" ]; then
    rep=$(grep -E '^(\* |## )' "$news" | sort | uniq -d | head -n 3 | cut -c1-120 || true)
    if [ -n "$rep" ]; then
        echo "NEWS.md repeats a bullet or heading verbatim (a bad union merge?):" >&2
        printf '%s\n' "$rep" | sed 's/^/    /' >&2
        exit 1
    fi
fi

# Extract every top-level rule header's number: a line starting with
# "- **R<digits> " (the ` — ` em-dash separator that follows is not ASCII, so
# match only up to the number itself).
numbers=$(grep -hoE '^- \*\*R[0-9]+ ' $files | grep -oE '[0-9]+')

count=$(printf '%s\n' "$numbers" | grep -c .)
[ "$count" -gt 0 ] || {
    echo "no R<n> rule headers found in $naming — the extraction pattern" \
         "probably drifted from the file's format" >&2
    exit 1
}

dupes=$(printf '%s\n' "$numbers" | sort -n | uniq -d)
if [ -n "$dupes" ]; then
    echo "duplicate naming-rule number(s) in the naming files:" >&2
    for n in $dupes; do
        echo "  R$n appears $(printf '%s\n' "$numbers" | grep -c "^$n\$") times:" >&2
        grep -nE "^- \*\*R$n " $files | cut -c1-160 | sed 's/^/    /' >&2
    done
    exit 1
fi

echo "naming rules unique: $count (R1..R$(printf '%s\n' "$numbers" | sort -n | tail -1))"
