#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The ctest case bench_sodium_runs (docs/sodium-design.md S9): the sodium
# benchmark's runner at its `gate` profile (bench/sodium/run.sh): each
# operation a few times on the VM, natively and through PyNaCl. It gates
# the runner's EXIT STATUS only -- a program that stops lowering or
# running, a missing row, or contenders printing different check values.
# No timing is read (CLAUDE.md: the ladder has no bench rung).
#
# Skips 77 without a bench build (the build's bench/bench_sodium launcher
# exists only under -DVELO_BUILD_BENCH=ON). The results go to a fresh
# directory on the scratch root, deleted when the run passes and kept (its
# path printed) when it fails.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${VELO_BENCH_SODIUM_BUILD:-"$root/build"}
. "$root/tools/scratch_root.sh"

if [ ! -x "$build/bench/bench_sodium" ]; then
    echo "bench_sodium_gate: no $build/bench/bench_sodium --" \
        "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

mkdir -p "$VELO_SCRATCH"
out=$(mktemp -d "$VELO_SCRATCH/velo_sodium_bench_gate_XXXXXX")
rc=0
sh "$root/bench/sodium/run.sh" --build-dir "$build" --profile gate \
    --out "$out" >"$out/run.log" 2>&1 || rc=$?
if [ "$rc" -ne 0 ]; then
    head -c 65536 "$out/run.log"
    echo "bench_sodium_gate: FAILED (rc=$rc); results kept in $out"
    exit 1
fi
grep -c ' | SODIUMBENCH ' "$out/rows.txt" | sed 's/^/bench_sodium_gate: rows: /'
rm -rf "$out"
echo "bench_sodium_gate: OK"
