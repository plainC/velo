#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/csv_oracle.sh -- Python's csv module as the oracle for velo's csv
# module (gitea #1348, C1b; docs/csv-design.md section 10).
#
#   csv_oracle.sh [--vm-only] [--seeds N] <build-dir>
#
# WHAT. tools/csv_oracle.py writes N seeded nasty files per reader dialect
# and N seeded row sets per writer dialect into a scratch directory, with
# Python's answer for each; tools/csv_oracle.velo reads each file with
# csv.file_reader (and again whole and fed in 1-, 3- and 7-byte chunks,
# which must answer the same) and writes each row set with
# csv.format_row; csv_oracle.py compares. A case agrees, or is one of the
# KNOWN departures of tools/csv_oracle_known.tsv (each stated in
# docs/csv-design.md section 2), or FAILS the run (exit 1) with the first
# mismatches and their inputs printed. Nothing is fetched and nothing is
# kept: the files are generated each run (the seeds make them the same).
# The writer half needs Python 3.12.3 or later (an older writer quotes and
# escapes otherwise); an older python3 judges the reader alone, and says so
# (Python 3.9's reader answers every generated case as 3.14's does).
#
# The same program also runs natively through tools/parity.sh (--vm-only
# skips it): both backends must print the same lines.
#
# Knobs (the selftest's seams, not for everyday use): VELO_CSV_ORACLE_KNOWN
# (default tools/csv_oracle_known.tsv), VELO_CSV_ORACLE_MEM_KB (2097152),
# VELO_CSV_ORACLE_SHOW (8, the mismatches printed), VELO_BIN (default
# <build-dir>/src/velo).
# Exit: 0 every case agrees or is known; 1 a mismatch or a failed run;
# 2 usage; 77 skipped (no python3).
set -u

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

vm_only=0
seeds=300
while [ $# -gt 0 ]; do
    case $1 in
    --vm-only) vm_only=1 ;;
    --seeds)
        [ $# -ge 2 ] || {
            echo "csv_oracle: --seeds needs a count" >&2
            exit 2
        }
        seeds=$2
        shift
        ;;
    -*)
        echo "csv_oracle: unknown option '$1'" >&2
        exit 2
        ;;
    *) break ;;
    esac
    shift
done
case $seeds in
'' | *[!0-9]* | 0 | 00*)
    echo "csv_oracle: --seeds takes a count (got '$seeds')" >&2
    exit 2
    ;;
esac
if [ $# -ne 1 ]; then
    echo "usage: csv_oracle.sh [--vm-only] [--seeds N] <build-dir>" >&2
    exit 2
fi
build=$(cd "$1" 2>/dev/null && pwd) || {
    echo "csv_oracle: no build directory '$1'" >&2
    exit 2
}
velo=${VELO_BIN:-$build/src/velo}
if [ ! -x "$velo" ]; then
    echo "csv_oracle: '$velo' is not an executable file" >&2
    exit 2
fi
# The run is from a scratch directory: the binary's path must not be
# relative to the caller's.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")

known=${VELO_CSV_ORACLE_KNOWN:-$root/tools/csv_oracle_known.tsv}
mem_kb=${VELO_CSV_ORACLE_MEM_KB:-2097152}

if ! command -v python3 >/dev/null 2>&1; then
    echo "csv_oracle: SKIP: no python3 to ask" >&2
    exit 77
fi

. "$here/memcap.sh"
velo_memcap_require_kb "$mem_kb" VELO_CSV_ORACLE_MEM_KB
velo_memcap_guard_binary "$velo"
. "$here/scratch_root.sh"

mkdir -p "$VELO_SCRATCH" || exit 1
work=$(mktemp -d "$VELO_SCRATCH/csv_oracle_XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
trap 'rm -rf "$work"; exit 130' INT
trap 'rm -rf "$work"; exit 143' TERM

oracle="$here/csv_oracle.py"
rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 300 \
    "cd '$work' && python3 -I '$oracle' gen '$work/cases' $seeds" 4096 \
    >"$work/gen.log" 2>&1 || rc=$?
if [ "$rc" -ne 0 ]; then
    echo "csv_oracle: FAIL: generating the cases exited $rc" \
        "($(velo_memcap_outcome "$rc"))" >&2
    tail -n 20 "$work/gen.log" >&2
    exit 1
fi
cat "$work/gen.log"

prog="$here/csv_oracle.velo"
rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 600 \
    "cd '$work' && '$velo' --quiet '$prog' '$work/cases'" 65536 \
    >"$work/velo.out" 2>"$work/velo.err" || rc=$?
if [ "$rc" -ne 0 ]; then
    echo "csv_oracle: FAIL: the velo run exited $rc" \
        "($(velo_memcap_outcome "$rc"))" >&2
    tail -n 20 "$work/velo.err" >&2
    tail -n 5 "$work/velo.out" >&2
    exit 1
fi

if [ "$vm_only" -eq 0 ]; then
    rc=0
    env VELO_BUILD_DIR="$build" VELO_BIN="$velo" \
        VELO_PARITY_ARGS="$work/cases" \
        sh "$here/parity.sh" "$prog" >"$work/parity.log" 2>&1 || rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "csv_oracle: FAIL: the native run differs from the VM's" \
            "(tools/parity.sh exit $rc)" >&2
        tail -n 30 "$work/parity.log" >&2
        exit 1
    fi
fi

rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 300 \
    "cd '$work' && python3 -I '$oracle' compare '$work/cases' '$work/velo.out' '$known'" \
    4096 >"$work/compare.log" 2>&1 || rc=$?
cat "$work/compare.log"
if [ "$rc" -ne 0 ]; then
    echo "csv_oracle: FAIL: velo's csv disagrees with Python's (exit $rc)" >&2
    exit 1
fi
echo "csv_oracle: velo's csv agrees with Python's"
exit 0
