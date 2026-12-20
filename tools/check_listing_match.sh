#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE CLASSIFIER-APP EXIT CRITERION, MADE MECHANICAL (gitea #187, DEC-CLS-7).
#
# docs/classifier-app-design.md's own "exit criterion" (section 4) is exact:
# "the §1 listings compile unchanged" — not "an equivalent program compiles",
# these files, BYTE FOR BYTE. Before this gate that was a claim a reader had
# to verify by eye, diffing two files nobody was told to keep in sync; this
# script is that diff, made a ctest case so a future edit to either side
# cannot drift from the other silently.
#
# WHAT IT CHECKS: the fenced ```python block immediately under "### 1.4
# `examples/classifier_train.velo`" (and the same for 1.5 / classifier_serve)
# is extracted from the design doc and diffed against the real example file,
# in full — the design doc's own fenced block IS the whole file, header
# comment included, so there is nothing to normalise or strip on either side.
# A one-character edit to either the listing or the example is a mismatch.
#
# DISCOVERY IS A FIXED PAIR, NOT A SCAN, unlike tools/check_gen_fresh.sh's
# directory sweep: the design doc names exactly two example files by a
# section heading each, and a third pair would need its own heading added
# here explicitly — there is no filesystem convention (like check_gen_fresh's
# `*.gen.c`) this gate could scan for instead.
#
# Usage: check_listing_match.sh <repo-root>
set -eu

if [ $# -ne 1 ]; then
    echo "usage: check_listing_match.sh <repo-root>" >&2
    exit 2
fi

root=$1
doc="$root/docs/classifier-app-design.md"

[ -f "$doc" ] || {
    echo "check_listing_match: no such file: $doc" >&2
    exit 2
}

tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-listingmatch.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# extract <heading-regex> <doc> — print the ```python fenced block that
# follows the FIRST line matching <heading-regex>, exclusive of the fences.
# A doc with the section heading but no following ```python fence (or one
# that closes before opening) yields empty output, caught by the caller as a
# "listing not found" failure rather than an empty pass.
extract() {
    heading=$1
    file=$2
    awk -v heading="$heading" '
        found == 0 && $0 ~ heading { found = 1; next }
        found == 1 && /^```python$/ { infence = 1; found = 0; next }
        infence == 1 && /^```$/ { exit }
        infence == 1 { print }
    ' "$file"
}

checked=0
mismatched=0

check_one() {
    label=$1
    heading=$2
    example=$3
    n=$((checked + mismatched + 1))
    listing="$tmp/listing.$n"
    extract "$heading" "$doc" >"$listing"
    if [ ! -s "$listing" ]; then
        echo "check_listing_match: no fenced listing found for $label" \
            "(heading '$heading' in $doc) — has the section moved or lost" \
            "its \`\`\`python fence?" >&2
        exit 2
    fi
    [ -f "$root/$example" ] || {
        echo "check_listing_match: no such example: $root/$example" >&2
        exit 2
    }
    checked=$((checked + 1))
    if diff -u "$listing" "$root/$example" >"$tmp/diff.$n"; then
        return 0
    fi
    mismatched=$((mismatched + 1))
    echo "MISMATCH: $example is not $label's listing byte for byte" >&2
    sed 's/^/  /' "$tmp/diff.$n" >&2
}

check_one "section 1.4" \
    '^### 1\.4 `examples/classifier_train\.velo`$' \
    "examples/classifier_train.velo"
check_one "section 1.5" \
    '^### 1\.5 `examples/classifier_serve\.velo`$' \
    "examples/classifier_serve.velo"

echo "classifier example/listing pairs matching: $((checked - mismatched)) / $checked"
[ "$mismatched" -eq 0 ] || exit 1
exit 0
