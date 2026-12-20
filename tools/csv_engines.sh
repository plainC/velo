#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/csv_engines.sh -- the csv module's C scanner against its velo
# reference engine (gitea #1348, C5c; docs/csv-design.md sections 7.2, 10).
#
#   csv_engines.sh [--vm-only] [--cases N] <build-dir>
#
# WHY. Both backends call the one C scanner (velo/lang/csvscan.h), so
# parity cannot see a scanner bug: the VM and the native run agree on it.
# The velo loops of CsvReader._scan and _find_end stay in csv.velo as the
# reference, chosen by its constant `_REFERENCE`. This gate copies the
# module as csvref.velo with that constant True and runs
# tools/csv_engines.velo, which reads N seeded byte strings through both
# (every dialect knob, small and default bounds, a BOM, `sep=`, bytes that
# are no UTF-8, each encoding mode; whole and fed in pieces of 1 to 9
# bytes) and requires equal transcripts: rows, lines, and each error's
# message and place. Python's csv judges the C engine in csv_oracle.
#
# The same program also runs natively through tools/parity.sh (--vm-only
# skips it): both backends must print the same lines.
#
# Knobs: VELO_CSV_ENGINES_MEM_KB (2097152), VELO_BIN (default
# <build-dir>/src/velo).
# Exit: 0 the engines agree; 1 a mismatch or a failed run; 2 usage.
set -u

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

vm_only=0
cases=1500
while [ $# -gt 0 ]; do
    case $1 in
    --vm-only) vm_only=1 ;;
    --cases)
        [ $# -ge 2 ] || {
            echo "csv_engines: --cases needs a count" >&2
            exit 2
        }
        cases=$2
        shift
        ;;
    -*)
        echo "csv_engines: unknown option '$1'" >&2
        exit 2
        ;;
    *) break ;;
    esac
    shift
done
case $cases in
'' | *[!0-9]* | 0 | 00*)
    echo "csv_engines: --cases takes a count (got '$cases')" >&2
    exit 2
    ;;
esac
if [ $# -ne 1 ]; then
    echo "usage: csv_engines.sh [--vm-only] [--cases N] <build-dir>" >&2
    exit 2
fi
build=$(cd "$1" 2>/dev/null && pwd) || {
    echo "csv_engines: no build directory '$1'" >&2
    exit 2
}
velo=${VELO_BIN:-$build/src/velo}
if [ ! -x "$velo" ]; then
    echo "csv_engines: '$velo' is not an executable file" >&2
    exit 2
fi
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")
mem_kb=${VELO_CSV_ENGINES_MEM_KB:-2097152}

. "$here/memcap.sh"
velo_memcap_require_kb "$mem_kb" VELO_CSV_ENGINES_MEM_KB
velo_memcap_guard_binary "$velo"
. "$here/scratch_root.sh"

mkdir -p "$VELO_SCRATCH" || exit 1
work=$(mktemp -d "$VELO_SCRATCH/csv_engines_XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
trap 'rm -rf "$work"; exit 130' INT
trap 'rm -rf "$work"; exit 143' TERM

# The reference: csv.velo with `_REFERENCE` set, and the side module
# reading through it. Only a standard module may declare `@native`, so the
# copy's two scanner declarations become tasks with bodies (never called
# while `_REFERENCE` is True; the calls still type-check). Each rewrite
# must change exactly the lines counted below (`<` removed, `>` added).
src="$root/src/velo/lang/stdlib/csv.velo"
side="$here/csv_engines_side.velo"
sed 's/^const _REFERENCE: bool = False$/const _REFERENCE: bool = True/' \
    "$src" | awk '
/^@native\[module="csv"/ { skip = 1; next }
skip && /\) -> (str|int)$/ {
    print $0 ":"
    print "    \"\"\"Unused by the reference.\"\"\""
    if ($0 ~ /str$/) print "    return \"\""; else print "    return 0"
    skip = 0; next
}
{ print }' >"$work/csvref.velo" || exit 1
sed 's/^import csv$/import csvref as csv/' "$side" >"$work/side_ref.velo" ||
    exit 1
cp "$side" "$work/side_c.velo" || exit 1
cp "$here/csv_engines.velo" "$work/csv_engines.velo" || exit 1
for spec in "$src:$work/csvref.velo:5:7" "$side:$work/side_ref.velo:1:1"; do
    from=${spec%%:*}
    rest=${spec#*:}
    to=${rest%%:*}
    rest=${rest#*:}
    want_del=${rest%%:*}
    want_add=${rest#*:}
    del=$(diff "$from" "$to" | grep -c '^<')
    add=$(diff "$from" "$to" | grep -c '^>')
    if [ "$del" -ne "$want_del" ] || [ "$add" -ne "$want_add" ]; then
        echo "csv_engines: FAIL: rewriting $from removed $del and added" \
            "$add line(s), not $want_del and $want_add (a marker moved?)" >&2
        exit 1
    fi
done

prog="$work/csv_engines.velo"
rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 900 \
    "cd '$work' && '$velo' --quiet '$prog' $cases" 4096 \
    >"$work/velo.out" 2>"$work/velo.err" || rc=$?
cat "$work/velo.out"
if [ "$rc" -ne 0 ]; then
    echo "csv_engines: FAIL: the engines disagree or the VM run failed" \
        "(exit $rc, $(velo_memcap_outcome "$rc"))" >&2
    tail -n 20 "$work/velo.err" >&2
    exit 1
fi
if ! grep -q '^csv_engines: 0 mismatch(es) in [1-9]' "$work/velo.out"; then
    echo "csv_engines: FAIL: the VM run printed no verdict" >&2
    exit 1
fi

if [ "$vm_only" -eq 0 ]; then
    rc=0
    (cd "$work" && env VELO_BUILD_DIR="$build" VELO_BIN="$velo" \
        VELO_PARITY_ARGS="$cases" sh "$here/parity.sh" "$prog") \
        >"$work/parity.log" 2>&1 || rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "csv_engines: FAIL: the native run differs from the VM's" \
            "(tools/parity.sh exit $rc)" >&2
        tail -n 30 "$work/parity.log" >&2
        exit 1
    fi
fi
echo "csv_engines: the C scanner agrees with the velo reference"
exit 0
