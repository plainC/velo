#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_served_dict EXECUTION GATE (gitea #1189), on the pattern of
# tools/bench_ptrie_writers_gate.sh: it gates the harness's EXIT STATUS and
# the TIMINGS NOT AT ALL. bench_served_dict checks every key after each round
# and exits 1 on a wrong one; a lost cross-scheduler wake hangs a round (the
# ctest timeout). Never read a number out of this gate's log; numbers come
# from an idle box.
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_SERVED_DICT:-"$root/build/bench/bench_served_dict"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$bench" ]; then
    echo "bench_served_dict_gate: no bench_served_dict at $bench --" \
         "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

"$bench" shared 20000 2 50 uniform 0.2 1
"$bench" served 20000 1 50 uniform 0.2 1
"$bench" served 20000 3 0 hot 0.2 2
SERVED_TPS=8 "$bench" served 20000 3 50 uniform 0.2 1
SERVED_TPS=4 SERVED_INBOX=stack "$bench" served 20000 2 99 uniform 0.2 1
