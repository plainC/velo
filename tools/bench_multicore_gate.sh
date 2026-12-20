#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_multicore EXECUTION GATE (gitea #336), on the pattern of
# tools/bench_collections_gate.sh and with the same split: it gates the
# harness's EXIT STATUS and the TIMINGS NOT AT ALL. bench_multicore verifies
# its own result on every row (exact slice / message counts, a fan-in
# accumulator checked against its closed form) and exits 1 on a wrong answer
# or a hung cluster. Never read a number out of this gate's log: inside a
# parallel ctest the scaling rows measure the contention, not the scheduler.
# Numbers come from tools/bench_report.sh on an idle box.
#
# Runs at 2% scale, at most 4 schedulers, paired AND unpaired (argv), to stay
# cheap in the ladder; a by-hand or report run uses the defaults (100%, up to
# 16).
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_MULTICORE:-"$root/build/bench/bench_multicore"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$bench" ]; then
    echo "bench_multicore_gate: no bench_multicore at $bench — skipping" \
         "visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

exec "$bench" 2 4
