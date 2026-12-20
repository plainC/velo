#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_bulk EXECUTION GATE (gitea #1064), on the pattern of
# tools/bench_ptrie_attempts_gate.sh: it gates the harness's EXIT STATUS and
# the TIMINGS NOT AT ALL. bench_bulk checks every row's key count (each bulk
# op, every build way, against single ops) and exits 1 on a wrong one. Never
# read a number out of this gate's log; numbers come from an idle box.
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_BULK:-"$root/build/bench/bench_bulk"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$bench" ]; then
    echo "bench_bulk_gate: no bench_bulk at $bench --" \
         "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

exec "$bench"
