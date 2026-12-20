#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE PRINT LEG'S OWN SMOKE TEST (gitea #323 S2): proves "parse -> reflect ->
# print -> parse -> compare" actually works -- `--ast-print-roundtrip` prints
# every reflected TASK_DECL through the `ast` stdlib module's own printer
# (task_to_source, ast.velo) via a real `velo_lang_macro_run` call and
# re-parses the result, comparing it against the reified tree (ast_roundtrip.c
# / ast_roundtrip.h have the full mechanism).
#
# WHY THE FLAG IS OPT-IN ON THE CLI (off by default, unlike the primary
# `--ast-roundtrip` leg): it compiles a SECOND, throwaway copy of the `ast`
# module to run the printer on, which costs real time a plain
# `--ast-roundtrip` run should not always pay. `tools/ast_census.sh`'s
# mandatory sweep enables it anyway (the whole corpus, every run); THIS
# script is the cheap, standalone way to re-check just the mechanism
# without paying that sweep's cost.
#
# A SMALL, CURATED set, not the whole corpus: this script exists as a FAST
# (well under a second), narrowly-scoped sanity check of the mechanism
# itself, not as the leg's real coverage -- that is tools/ast_census.sh's
# job, which enables `--ast-print-roundtrip` over the whole corpus
# (examples/, apps-velo/, modules/, bench/, the stdlib) and is the
# MANDATORY gate (`ast_roundtrip_census`). During development, scaling the
# print leg to the full corpus found and fixed three real bugs: a
# use-after-free in main.c (the compiled printer program's typeinfo was
# freed before the VM stopped reading it -- not a VM bug, see git history
# for the fix), a printer bug (a doc-less task's missing docstring was
# printed as a fabricated placeholder instead of omitted), and a documented
# printer limitation now explicitly skipped rather than reported as a
# mismatch (a body-less `@extern` task, and a CHECKED task's mangled
# monomorphized callee name, neither of which the printer can faithfully
# reproduce as re-parseable source). The whole corpus is clean as of this
# writing (1455 ok, 0 mismatch, 0 error, 575 skipped) -- this script's own
# small set (a plain recursive task, a `coop for` loop, a fallible return,
# a function-typed closure parameter, a one-liner-heavy task, and ordinary
# arithmetic) is a fast, standalone way to re-check the mechanism without
# paying the full sweep's cost.
#
# Usage: ast_print_roundtrip_smoke.sh <velo-binary> <repo-root>
set -eu

velo=$1
root=$2
here=$(dirname "$0")

if [ ! -x "$velo" ]; then
    echo "ast_print_roundtrip_smoke: '$velo' is not an executable file" >&2
    exit 2
fi

. "$here/memcap.sh"
mem_kb=${VELO_PERF_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
velo_memcap_guard_binary "$velo"

file_ms=${VELO_PERF_FILE_MS:-5000}
file_timeout_s=$(( (file_ms * 2 + 999) / 1000 ))
# A SAFETY bound (stops a runaway), so it scales with host load; see
# tools/load_scale.sh. The cap bounds the scale, a real runaway still dies.
. "$here/load_scale.sh"
file_timeout_s=$(velo_load_scale "$file_timeout_s")

tmpdir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_ast_print_rt_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmpdir"' EXIT
trap 'rm -rf "$tmpdir"; exit 130' INT
trap 'rm -rf "$tmpdir"; exit 143' TERM
rcdir="$tmpdir/rc"
mkdir -p "$rcdir"

# The curated set: six small programs, chosen for shape variety (plain
# recursion, a `coop for` loop, a fallible return, a function-typed
# parameter, a one-liner-heavy task, ordinary arithmetic) and verified by
# hand to round-trip through the print leg with zero mismatches and at
# least one printed/re-parsed declaration apiece.
set -- \
    "examples/ack.velo" \
    "examples/coop_for.velo" \
    "examples/fallible_tuple.velo" \
    "examples/closures.velo" \
    "examples/one_liners.velo" \
    "examples/arithmetic.velo"

total=0
failed=""
for rel; do
    f="$root/$rel"
    if [ ! -e "$f" ]; then
        echo "ast_print_roundtrip_smoke: '$f' does not exist -- the curated" \
            "set has drifted from the corpus" >&2
        exit 1
    fi
    total=$((total + 1))
    log="$tmpdir/$(printf '%s' "$rel" | tr '/' '_').log"
    rc=0
    velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$file_timeout_s" \
        "'$velo' --ast-roundtrip --ast-print-roundtrip '$f'" >"$log" 2>&1 ||
        rc=$?
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        echo "ast_print_roundtrip_smoke: EMITTER KILLED on $rel (exit $rc)" \
            "— $(velo_memcap_cause "$rc" "$file_timeout_s" "$mem_kb"). A" \
            "runaway, never a verdict." >&2
        exit 1
    fi
    if [ "$rc" -ge 128 ]; then
        echo "ast_print_roundtrip_smoke: CRASHED on $rel (exit $rc) --" \
            "see $log" >&2
        failed="$failed $rel"
        continue
    fi
    if ! grep -q '^ast-roundtrip-print: ' "$log"; then
        echo "ast_print_roundtrip_smoke: $rel never ran the print leg --" \
            "see $log" >&2
        failed="$failed $rel"
        continue
    fi
    summary=$(grep '^ast-roundtrip-print: ' "$log" | tail -1)
    mism=$(printf '%s\n' "$summary" |
        sed -n 's/.*, \([0-9][0-9]*\) mismatch.*/\1/p')
    err=$(printf '%s\n' "$summary" |
        sed -n 's/.*, \([0-9][0-9]*\) error$/\1/p')
    ok=$(printf '%s\n' "$summary" | sed -n 's/^ast-roundtrip-print: \([0-9][0-9]*\) ok.*/\1/p')
    if [ "${mism:-0}" -gt 0 ] || [ "${err:-0}" -gt 0 ] || [ "${ok:-0}" -eq 0 ]
    then
        echo "ast_print_roundtrip_smoke: $rel: $summary" >&2
        grep '^ast-roundtrip: PRINT-' "$log" >&2 || true
        failed="$failed $rel"
    fi
done

if [ -n "$failed" ]; then
    echo "ast_print_roundtrip_smoke: the print leg failed on:" >&2
    for f in $failed; do
        echo "  $f" >&2
    done
    exit 1
fi

echo "ast_print_roundtrip_smoke: $total/$total curated program(s) printed" \
    "and re-parsed clean"
exit 0
