#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A CHECKED-IN GENERATED CODEGEN TABLE MUST MATCH ITS SPEC (gitea #324).
# Re-run each spec's velo program with the just-built velo and diff the
# result against its generated file. Sibling to tools/check_gen_fresh.sh
# (passes_generated_fresh) on the exact same shape, with one difference
# that earns this its own script instead of an extra arm on that one: a
# `*.gen.c` there is always found BESIDE its `<x>.velo` (a pure path-suffix
# swap discovered by scanning a directory), while a codegen table's spec
# lives under tools/tables/ and its generated output lives wherever the C
# that `#include`s it lives (src/velo/lang/ for the first one) -- there is no
# path transform from one to the other, so the pairing is read from a small
# MANIFEST (tools/tables/manifest.txt) instead of discovered by a glob.
#
# WHY A CHECKED-IN TABLE EXISTS AT ALL: docs/codegen-tables.md. In short, a
# spec is a velo PROGRAM, which needs a built `velo` to run -- so "regenerate
# at build time" would need the very binary this table is compiled into
# (src/velo/lang/codegen_seq.c, which `velo` links): the compiler needs it,
# the compiler-pass case of docs/two-stage-build.md ("Stays checked in").
#
# WHAT MAKES A DIFF MEANINGFUL: the spec is an ordinary velo program with no
# source of nondeterminism (no time/random/env read), so two runs of the same
# binary over the same spec produce byte-identical output -- the same
# property check_gen_fresh.sh relies on for `--emit-module`, just produced by
# running the program (VM or native, whichever the spec lowers as) rather
# than by `--emit-module`'s own emission. If a future spec ever needs
# something nondeterministic, THIS GATE IS THE DETECTOR -- it will fail on an
# untouched tree, which is the correct way to learn that, not a reason to
# loosen the comparison.
#
# --fix (mirroring check_gen_fresh.sh's) regenerates every stale table found,
# in place, with the exact command the gate itself runs.
#
# THE REPO ROOT IS DERIVED FROM THE MANIFEST'S OWN LOCATION, not passed
# separately or found via `git rev-parse`: the manifest's own doc already
# promises its entries are repo-root-relative, and the manifest itself is
# always at <root>/tools/tables/manifest.txt (this script's one assumption,
# matching where tools/tables/manifest.txt actually lives) -- so two
# directories up from the manifest IS the root. A `git`-based lookup would
# add a dependency this script otherwise has none of (check_gen_fresh.sh
# has none either) and would not work from a plain extracted tree with no
# `.git` at all, which a repo copy sometimes is.
#
# Usage: check_table_gen_fresh.sh [--fix] <velo-binary> <manifest-file>
set -eu

fix=0
if [ "${1:-}" = "--fix" ]; then
    fix=1
    shift
fi

if [ $# -ne 2 ]; then
    echo "usage: check_table_gen_fresh.sh [--fix] <velo-binary> <manifest-file>" >&2
    exit 2
fi

velo=$1
manifest=$2

[ -x "$velo" ] || {
    echo "check_table_gen_fresh: not an executable velo: $velo" >&2
    exit 2
}
[ -f "$manifest" ] || {
    echo "check_table_gen_fresh: no such manifest: $manifest" >&2
    exit 2
}

# Entries are repo-root-relative (manifest.txt's own doc), and the manifest
# itself may be handed by a relative path from any cwd -- resolve the root
# from the manifest's own location, the same way the manifest's comment
# promises "relative to the repo root" without requiring the CALLER to be
# running from there.
manifest_dir=$(cd "$(dirname "$manifest")" && pwd)
root=$manifest_dir/../..
root=$(cd "$root" && pwd)

tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-tablefresh.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# FAIL LOUDLY WHEN THERE IS NOTHING TO CHECK -- the cases_registered lesson:
# a gate that silently passes forever is the class these gates exist to
# close. A manifest with no live entries (every line blank/comment, or the
# file emptied by a bad edit) is exit 2, never a quiet "0 / 0".
pairs=$tmp/pairs
: >"$pairs"
while IFS= read -r line; do
    case $line in
    '' | '#'*) continue ;;
    esac
    echo "$line" >>"$pairs"
done <"$manifest"

if [ ! -s "$pairs" ]; then
    echo "check_table_gen_fresh: no entries in $manifest — has it been" \
        "emptied?" >&2
    exit 2
fi

# A *.gen.inc NOT NAMED IN THE MANIFEST IS NEVER CHECKED, while looking
# exactly like coverage -- the same hole tools/check_cases_registered.sh
# exists to close for an unregistered `@case`, and the one
# passes_generated_fresh's directory-scan design avoids by construction
# (every `*.gen.c` it finds IS what it checks). This manifest-driven gate
# cannot get that for free, so it earns it here instead: find every
# `*.gen.inc` under the repo root (skipping build dirs and .git, which hold
# no checked-in source) and fail loudly if one exists that no manifest line
# names, rather than silently leaving it unchecked forever.
registered=$tmp/registered
: >"$registered"
while IFS=' ' read -r spec gen; do
    [ -n "$spec" ] || continue
    printf '%s\n' "$gen" >>"$registered"
done <"$pairs"
LC_ALL=C sort -o "$registered" "$registered"

discovered_raw=$tmp/discovered.raw
find "$root" \( -name build -o -name 'build-*' -o -name .git \) -prune -o \
    -name '*.gen.inc' -type f -print >"$discovered_raw"
discovered=$tmp/discovered
: >"$discovered"
while IFS= read -r f; do
    [ -n "$f" ] || continue
    printf '%s\n' "${f#"$root"/}" >>"$discovered"
done <"$discovered_raw"
LC_ALL=C sort -o "$discovered" "$discovered"

unregistered=$tmp/unregistered
comm -23 "$discovered" "$registered" >"$unregistered"
if [ -s "$unregistered" ]; then
    echo "check_table_gen_fresh: found *.gen.inc not named in $manifest:" >&2
    sed 's/^/  /' "$unregistered" >&2
    echo "  a checked-in generated table that nothing names is never" \
        "checked — add a manifest line for it" >&2
    exit 2
fi

checked=0
stale=0
n=0
while IFS=' ' read -r spec gen; do
    [ -n "$spec" ] || continue
    n=$((n + 1))
    specpath=$root/$spec
    genpath=$root/$gen
    [ -f "$specpath" ] || {
        echo "check_table_gen_fresh: $manifest names $spec, which does not" \
            "exist — a table nothing can regenerate is stale by" \
            "construction" >&2
        exit 2
    }
    [ -f "$genpath" ] || {
        echo "check_table_gen_fresh: $manifest names $gen, which does not" \
            "exist — regenerate it first" >&2
        exit 2
    }
    fresh=$tmp/fresh.$n
    # The spec's stderr IS captured (unlike check_gen_fresh.sh's
    # --emit-module, which never writes anything there on success): an
    # ordinary velo run logs engine init/shutdown INFO lines to stderr even
    # when it succeeds, which would otherwise interleave with this script's
    # own output. It is only ever printed back out on a FAILED run, so a
    # diagnostic about the spec still reaches the author exactly once.
    if ! "$velo" "$specpath" >"$fresh" 2>"$tmp/err.$n"; then
        echo "check_table_gen_fresh: $velo $spec failed — see the" \
            "diagnostic below" >&2
        cat "$tmp/err.$n" >&2
        exit 1
    fi
    checked=$((checked + 1))
    if diff -u "$genpath" "$fresh" >"$tmp/diff.$n"; then
        continue
    fi
    stale=$((stale + 1))
    if [ "$fix" -eq 1 ]; then
        cp "$fresh" "$genpath"
        echo "REGENERATED: $gen (from $spec)"
    else
        echo "STALE: $gen no longer matches $spec" >&2
        sed 's|^|  |' "$tmp/diff.$n" >&2
        echo "  fix: $velo $specpath > $genpath" >&2
    fi
done <"$pairs"

if [ "$fix" -eq 1 ]; then
    echo "codegen tables regenerated: $stale / $checked"
    exit 0
fi

echo "codegen tables fresh: $((checked - stale)) / $checked"
if [ "$stale" -ne 0 ]; then
    echo "  fix all: sh $0 --fix $velo $manifest" >&2
    exit 1
fi
exit 0
