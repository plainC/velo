#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_collections EXECUTION GATE (gitea #415), on the pattern of
# tools/bench_lang_gate.sh and with the same split: it gates the harness's EXIT
# STATUS and the TIMINGS NOT AT ALL. bench_collections verifies its own result
# on every row (an exact count or a checksum over the hashmap, the SPSC ring
# single- and cross-thread, and the mailbox ring) and exits 1 on a wrong
# answer, so a broken collection cannot report a fast number and still pass.
# Never read a number out of this gate's log: inside a parallel ctest they are
# contended (the cross-thread SPSC row in particular). Numbers come from
# tools/bench_report.sh on an idle box.
#
# Runs at hashmap sizes up to 10^5 (argv[1]) to stay cheap in the ladder; a
# by-hand or report run uses the default 10^6.
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_COLLECTIONS:-"$root/build/bench/bench_collections"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$bench" ]; then
    echo "bench_collections_gate: no bench_collections at $bench — skipping" \
         "visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

exec "$bench" 100000
