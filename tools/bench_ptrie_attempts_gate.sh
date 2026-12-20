#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_ptrie_attempts EXECUTION GATE (gitea #68 4.5), on the pattern of
# tools/bench_multicore_gate.sh: it gates the harness's EXIT STATUS and the
# TIMINGS NOT AT ALL. bench_ptrie_attempts verifies its own counter on every
# row and exits 1 on a wrong answer. Never read a number out of this gate's log:
# inside a parallel ctest the rows measure the contention. Numbers come from
# tools/bench_report.sh on an idle box.
#
# Runs at 2% scale and at most 4 writers; a by-hand or report run uses the
# defaults (100%, up to 8).
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_PTRIE_ATTEMPTS:-"$root/build/bench/bench_ptrie_attempts"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$bench" ]; then
    echo "bench_ptrie_attempts_gate: no bench_ptrie_attempts at $bench --" \
         "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

exec "$bench" 2 4
