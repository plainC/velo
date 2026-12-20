#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE bench_ptrie_writers EXECUTION GATE (gitea #1112), on the pattern of
# tools/bench_bulk_gate.sh: it gates the harness's EXIT STATUS and the
# TIMINGS NOT AT ALL. bench_ptrie_writers checks every key after its replace
# phase, and a heavy row its count against its present keys, and exits 1 on
# a wrong one. Never read a number out of this gate's log; numbers come from
# an idle box.
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_PTRIE_WRITERS:-"$root/build/bench/bench_ptrie_writers"}

# A VISIBLE 77 skip, never an exit 0 (see bench_lang_gate.sh for why).
if [ ! -x "$bench" ]; then
    echo "bench_ptrie_writers_gate: no bench_ptrie_writers at $bench --" \
         "skipping visibly (enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

"$bench" 1 20000 20000
"$bench" 4 20000 20000
"$bench" 4 20000 20000 shared
"$bench" 4 20000 20000 hot
"$bench" heavy int 20000 4 hot 0.5 1
"$bench" heavy str 20000 4 uniform 0.5 1

# --pin: the placement is recorded in the output and every writer checks that
# it is on its CPU (exit 1 otherwise). compact and spread need a readable
# topology and otherwise warn and run unpinned.
"$bench" 4 20000 20000 --pin compact
"$bench" 4 20000 20000 shared --pin spread
"$bench" heavy int 20000 4 hot 0.5 1 --pin compact
if [ -r /proc/self/status ]; then
    first=$(awk '/^Cpus_allowed_list/ { split($2, a, /[,-]/); print a[1] }' \
        /proc/self/status)
    out=$("$bench" 1 20000 20000 --pin "$first")
    printf '%s\n' "$out" | grep -q "^pin: writer 0 -> CPU $first\$" || {
        echo "bench_ptrie_writers_gate: --pin $first not recorded" >&2
        exit 1
    }
    rc=0
    "$bench" 1 20000 20000 --pin 1023 >/dev/null 2>&1 || rc=$?
    if [ "$rc" != 1 ]; then
        echo "bench_ptrie_writers_gate: --pin 1023 must exit 1, got $rc" >&2
        exit 1
    fi
    if "$bench" 2 20000 20000 --pin "$first,$first" >/dev/null 2>&1; then
        echo "bench_ptrie_writers_gate: a duplicate --pin must be refused" >&2
        exit 1
    fi
fi

# A writer that fails to start must fail the run, never hang its barriers:
# the seam makes writer 2's spawn fail. A hang is a timeout (124), not 1.
rc=0
out=$(VELO_BENCH_FAIL_SPAWN=2 timeout 60 "$bench" 4 2000 2000 2>&1) || rc=$?
if [ "$rc" != 1 ] ||
    ! printf '%s\n' "$out" | grep -q 'writer 2 failed to start'; then
    echo "bench_ptrie_writers_gate: a failed writer spawn must exit 1" \
         "naming the writer, got $rc" >&2
    exit 1
fi
