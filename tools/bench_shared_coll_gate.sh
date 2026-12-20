#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The ctest case bench_shared_coll_runs (gitea #1031): the shared-collection
# benchmark's runner at its `gate` profile (bench/shared_coll/run.sh): every
# program and contender, small, on the VM and natively. It gates the
# runner's EXIT STATUS only -- a program that stops parsing, lowering or
# running, a missing row, a floor_shared checksum that differs from the
# Dict floor's, or VM and native floors that disagree. No timing is read
# (CLAUDE.md: the ladder has no bench rung).
#
# Skips 77 without a bench build (the build's bench/bench_shared_coll
# launcher exists only under -DVELO_BUILD_BENCH=ON). The results go to a
# fresh directory on the scratch root, deleted when the run passes and kept
# (its path printed) when it fails.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${VELO_BENCH_SHARED_COLL_BUILD:-"$root/build"}
. "$root/tools/scratch_root.sh"

if [ ! -x "$build/bench/bench_shared_coll" ]; then
    echo "bench_shared_coll_gate: no $build/bench/bench_shared_coll --" \
        "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

out=$(mktemp -d "$VELO_SCRATCH/velo_shared_coll_gate_XXXXXX")
rc=0
sh "$root/bench/shared_coll/run.sh" --build-dir "$build" --profile gate \
    --out "$out" >"$out/run.log" 2>&1 || rc=$?
if [ "$rc" -ne 0 ]; then
    head -c 65536 "$out/run.log"
    echo "bench_shared_coll_gate: FAILED (rc=$rc); results kept in $out"
    exit 1
fi
grep -c '' "$out/rows.txt" | sed 's/^/bench_shared_coll_gate: rows: /'
rm -rf "$out"
echo "bench_shared_coll_gate: OK"
