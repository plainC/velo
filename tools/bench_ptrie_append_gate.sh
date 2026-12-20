#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_ptrie_append EXECUTION GATE (gitea #68 S5), on the pattern of
# tools/bench_bulk_gate.sh: it gates the harness's EXIT STATUS and the
# TIMINGS NOT AT ALL. Each run checks that the list holds the prefill and
# every append exactly once, each client's in its order, and exits 1
# otherwise; both builds (commit combining on and off), every contender, at
# small sizes and up to 4 clients. Never read a number out of this gate's
# log; numbers come from an idle box.
set -eu

root=$(dirname "$0")/..
dir=${VELO_BENCH_DIR:-"$root/build/bench"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$dir/bench_ptrie_append_on" ] ||
   [ ! -x "$dir/bench_ptrie_append_off" ]; then
    echo "bench_ptrie_append_gate: no bench_ptrie_append_{on,off} in $dir --" \
         "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

for v in on off; do
    for mode in shared mutex owner; do
        for r in 0 50; do
            "$dir/bench_ptrie_append_$v" "$mode" 4 2000 "$r" 4096
        done
    done
done
