#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE C EMITTER'S OUTPUT IS BYTE-DETERMINISTIC BY CONSTRUCTION (gitea #233):
# `velo_lang_codegen_c`/`_lib`/`_module` run nothing through clang-format (or
# any external tool): the C-AST printer's own text is the generated C,
# unconditionally, on every platform, so the output cannot depend on which dev
# tools are installed.
#
# THIS GATE PROVES THE CLAIM STRUCTURALLY rather than trusting the absence of an external-tool call:
# it emits a handful of representative programs TWICE — once with the
# environment's own PATH, once with PATH scrubbed to somewhere the emitter
# cannot resolve ANYTHING from — and byte-compares. `--emit-c`/`--emit-lib`/
# `--emit-module` call no external tool and read no env var that shapes their
# output (VERIFIED: `env -i PATH=/nonexistent` reproduces byte-identical
# output to a normal invocation on this box, both with and without
# clang-format installed), so scrubbing PATH is a real test of "nothing here
# still secretly depends on what is installed", not a vacuous one — a
# regression that reintroduced a `system("clang-format ...")` call would make
# the SCRUBBED run either fail outright or emit un-formatted (raw) text while
# the NORMAL run emits formatted text, and this gate would catch either
# outcome as a byte mismatch.
#
# THE THREE PROGRAMS in the first assertion were picked to cover the shapes
# the removed pass most plausibly could have still touched: one with
# `@extern[header=...]` (so the generated `#include` list is exercised), one
# with generator/`yield` lowering (a distinct emitter path with its own
# local temps), and one `--emit-module` unit (the module entry point, a
# different codegen_emit caller from `--emit-c`).
#
# A SECOND, INDEPENDENT ASSERTION
# sweeps every example and module for a duplicate `#include` line — a
# defect the byte-determinism pairs above cannot see, because it is not
# formatter-conditioned: two independent emit sites (a built-in feature's
# own fixed header push, and a user's `@extern[header="<...>"]` row) can
# both reach for the same standard header. See that assertion's own
# comment below for the full mechanism.
#
# Usage: check_emit_deterministic.sh <velo-binary> <repo-root>
set -eu

if [ $# -lt 2 ]; then
    echo "usage: check_emit_deterministic.sh <velo-binary> <repo-root>" >&2
    exit 2
fi

velo=$1
root=$2

[ -x "$velo" ] || {
    echo "check_emit_deterministic: no such executable: $velo" >&2
    exit 2
}
[ -d "$root" ] || {
    echo "check_emit_deterministic: no such directory: $root" >&2
    exit 2
}

tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-emitdet.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT INT TERM

fail=0
n=0

# $1 = the --emit-* flag, $2 = source .velo (absolute), $3 = short label.
emit_pair() {
    flag=$1
    src=$2
    label=$3
    n=$((n + 1))
    normal=$tmp/$label.normal.c
    scrub=$tmp/$label.scrub.c

    "$velo" "$flag" "$src" >"$normal" 2>"$tmp/$label.normal.err"
    normal_rc=$?

    # PATH=/nonexistent, not merely a directory with a subset of tools: the
    # whole point is that emission must resolve NOTHING through PATH, so the
    # strongest test is a PATH that resolves NOTHING at all. `env -i` also
    # drops every other inherited env var (HOME included) — the emitter must
    # not read any of them either.
    env -i PATH=/nonexistent "$velo" "$flag" "$src" >"$scrub" \
        2>"$tmp/$label.scrub.err"
    scrub_rc=$?

    # EMPTY == EMPTY IS NOT DETERMINISM (gitea #532): a velo that emits
    # nothing on both runs byte-compares equal. Both runs must have produced
    # output before the comparison means anything.
    if [ ! -s "$normal" ] || [ ! -s "$scrub" ]; then
        echo "check_emit_deterministic: $label ($flag $src): EMPTY emit" \
            "(normal $(wc -c <"$normal") B, scrubbed $(wc -c <"$scrub") B)" \
            "-- nothing to compare" >&2
        fail=1
        return
    fi
    if [ "$normal_rc" -ne "$scrub_rc" ]; then
        echo "check_emit_deterministic: $label ($flag $src): exit status" \
            "differs — normal=$normal_rc scrubbed=$scrub_rc" >&2
        sed 's/^/  scrubbed stderr: /' "$tmp/$label.scrub.err" >&2
        fail=1
        return
    fi
    if ! diff -q "$normal" "$scrub" >/dev/null 2>&1; then
        echo "check_emit_deterministic: $label ($flag $src): emitted bytes" \
            "differ between a normal PATH and a scrubbed one — the emitter" \
            "is not byte-deterministic by construction" >&2
        diff -u "$normal" "$scrub" 2>&1 | head -60 | sed 's/^/  /' >&2
        fail=1
        return
    fi
    echo "check_emit_deterministic: $label ok ($(wc -c <"$normal") bytes)"
}

emit_pair --emit-c "$root/examples/extern_bool.velo" extern
emit_pair --emit-c "$root/examples/generator_tasks.velo" generator
emit_pair --emit-module "$root/modules/echo/echo.velo" module

[ "$n" -gt 0 ] || {
    echo "check_emit_deterministic: no programs were checked — a stale" \
        "path in this script?" >&2
    exit 2
}

# SECOND ASSERTION (gitea #233 review round 1 Should-fix 1): no emitted
# example or module may contain a DUPLICATE `#include` line. Distinct from
# the byte-determinism pairs above — this failed on its own even once those
# were green, because a duplicate `#include <stdlib.h>`/`<ctype.h>`/
# `<string.h>` line is EQUALLY present in both the normal and the
# PATH-scrubbed emit (never formatter-conditioned). Sweeps ALL of
# examples/ and modules/ — every `.velo` this repo ships with a `main` task,
# plus every checked-in module unit — not just the three programs above,
# because the defect class (two independent emit sites both reaching for
# the same standard header) is a property of WHICH FEATURES a program
# combines, not of any one hand-picked program.
dupfail=0
duptotal=0
for f in "$root"/examples/*.velo; do
    grep -qE '^task main[[:space:]]*\(' "$f" || continue
    duptotal=$((duptotal + 1))
    out=$tmp/dupscan.$duptotal.c
    "$velo" --emit-c "$f" >"$out" 2>/dev/null || continue
    dup=$(awk '/^#include/ { n[$0]++ }
               END { for (line in n) if (n[line] > 1) print line }' "$out")
    if [ -n "$dup" ]; then
        dupfail=1
        echo "check_emit_deterministic: DUPLICATE #include in $f:" >&2
        echo "$dup" | sed 's/^/  /' >&2
    fi
done
for f in "$root"/modules/*/*.velo; do
    duptotal=$((duptotal + 1))
    out=$tmp/dupscan.$duptotal.c
    "$velo" --emit-module "$f" >"$out" 2>/dev/null || continue
    dup=$(awk '/^#include/ { n[$0]++ }
               END { for (line in n) if (n[line] > 1) print line }' "$out")
    if [ -n "$dup" ]; then
        dupfail=1
        echo "check_emit_deterministic: DUPLICATE #include in $f:" >&2
        echo "$dup" | sed 's/^/  /' >&2
    fi
done
[ "$duptotal" -gt 0 ] || {
    echo "check_emit_deterministic: the duplicate-include sweep checked" \
        "zero files — a stale path in this script?" >&2
    exit 2
}
if [ "$dupfail" -ne 0 ]; then
    fail=1
else
    echo "check_emit_deterministic: no duplicate #include line in any of" \
        "$duptotal emits (examples/ + modules/)"
fi

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "emit determinism: $n/$n identical (PATH scrubbed vs normal)"
exit 0
