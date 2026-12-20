#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# bench/shared_coll/run.sh -- the shared-collection benchmark runner (gitea
# #1031): shared Dict / shared Set against an owner-task Dict, a batching owner
# and a single-task floor, through the language, on the VM and natively.
# README.md beside it describes the programs, the rows and how to read them.
#
# Usage: run.sh [--build-dir DIR] [--out DIR] [--profile gate|report|full]
#               [--backend vm|native|both] [--trials N]
#               [--parts speed,mem,gc,txn,smallbank]
#   --build-dir  the build whose velo and runtime archives are used (default
#                build-rel, a Release -DVELO_BUILD_BENCH=ON configure)
#   --out        results directory (default a fresh <scratch root>/
#                shared-coll/<UTC>-XXXXXX)
#   --profile    gate: a few small runs of every program and contender, for
#                the bench_shared_coll_runs ctest case (exit status only);
#                report (default): key sets rand/dense/enum/str, S 1/8/32,
#                mixes 99/90/50, sized for tools/bench_report.sh's
#                per-binary clock (600 s; measured 198 s on the 32-thread
#                desktop at load 2-23, 2026-11-07); full: every key set, S
#                1/2/8/16/32, mixes 100/99/90/50, for tools/idle_bench.sh
#   --trials     runs per row; the report keeps the best and the spread
#                (default 1, full 3)
#
# Writes <out>/rows.txt (one line per program row, the run's context as
# key=value fields before a `|`), <out>/raw/ (every run's stdout and stderr)
# and <out>/report.md (the tables, bench/shared_coll/report.py), and prints
# report.md on stdout.
#
# Exit: 0 every run exited 0 and printed its rows, and the cross-checks
# held; 1 a run failed, a cage killed it, a row is missing or a cross-check
# failed (the floor_shared contender must answer exactly as the floor Dict;
# under the gate profile the VM and native floors must agree too); 2 usage or
# environment. Timings are never judged: this is a measurement, not a gate.
#
# Every velo and generated program runs in the memory cage (tools/memcap.sh,
# 8 GiB, the clock outside), its output to a file read back under a bound.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/scratch_root.sh"
. "$root/tools/report_preamble.sh"
. "$root/tools/load_scale.sh"

usage() {
    echo "usage: $0 [--build-dir DIR] [--out DIR] [--profile gate|report|full]" \
        "[--backend vm|native|both] [--trials N]" \
        "[--parts speed,mem,gc,txn,smallbank]" >&2
    exit 2
}

build_dir=build-rel
out=
profile=report
backends="vm native"
trials=
parts=speed,mem,gc,txn,smallbank
while [ $# -gt 0 ]; do
    case $1 in
    --build-dir | --out | --profile | --backend | --trials | --parts)
        [ $# -ge 2 ] || usage
        case $1 in
        --build-dir) build_dir=$2 ;;
        --out) out=$2 ;;
        --profile) profile=$2 ;;
        --backend)
            case $2 in
            vm | native) backends=$2 ;;
            both) backends="vm native" ;;
            *) usage ;;
            esac
            ;;
        --trials) trials=$2 ;;
        --parts) parts=$2 ;;
        esac
        shift 2
        ;;
    *) usage ;;
    esac
done

case $build_dir in /*) ;; *) build_dir=$root/$build_dir ;; esac
velo=$build_dir/src/velo
[ -x "$velo" ] || {
    echo "shared_coll: no velo at $velo (configure it with" \
        "-DVELO_BUILD_BENCH=ON and build)" >&2
    exit 2
}

# The matrix. Ops are TOTALS per run, split over the W client tasks (W = S,
# one client per scheduler), so a row's wall time does not grow with S;
# owner-task rows get fewer because one owner serves them all.
case $profile in
gate)
    sets="seq rand dense enum str"
    scheds="1 2"
    mixes="90"
    nkeys=1000
    mem_n=2000
    drain_n=1000
    gc_args="rand 2000 2 1 30"
    gc_scheds=6
    t_shared=4096 t_owner=2048 t_batch=4096 t_floor=4096 t_lat=1024
    vt_shared=4096 vt_owner=2048 vt_batch=4096 vt_floor=4096 vt_lat=1024
    txn_scheds="2"
    t_txn=512 vt_txn=256
    smb_scheds="1 4"
    t_smb=2000 vt_smb=1000
    : "${trials:=1}"
    ;;
report | full)
    sets="rand dense enum str"
    if [ "$profile" = full ]; then
        sets="seq rand dense enum str"
        scheds="1 2 8 16 32"
        txn_scheds="2 8 16 32"
        smb_scheds="1 8 16"
        mixes="100 99 90 50"
        : "${trials:=3}"
    else
        scheds="1 8 32"
        txn_scheds="2 8 32"
        smb_scheds="1 8 16"
        mixes="99 90 50"
        : "${trials:=1}"
    fi
    nkeys=1000
    mem_n=1000000
    drain_n=20000
    gc_args="rand 100000 4 2 100"
    gc_scheds=10
    t_shared=16000000 t_owner=200000 t_batch=4000000 t_floor=8000000
    t_lat=400000
    vt_shared=2000000 vt_owner=50000 vt_batch=400000 vt_floor=1000000
    vt_lat=100000
    t_txn=400000 vt_txn=40000
    t_smb=800000 vt_smb=80000
    ;;
*) usage ;;
esac
case $trials in '' | *[!0-9]* | 0) usage ;; esac

if [ -z "$out" ]; then
    mkdir -p "$VELO_SCRATCH/shared-coll"
    out=$(mktemp -d "$VELO_SCRATCH/shared-coll/$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX")
fi
case $out in /*) ;; *) out=$(pwd)/$out ;; esac
for p in "$out" "$root" "$build_dir"; do
    case $p in *"'"* | *'"'* | *'\'* | *'$'* | *'`'* | *' '*)
        echo "shared_coll: a quote, space, backslash or \$ in a path is" \
            "refused: $p" >&2
        exit 2 ;;
    esac
done
raw=$out/raw
work=$out/work
mkdir -p "$raw" "$work"
rows=$out/rows.txt
: >"$rows"

MEM_KB=${SHARED_COLL_MEM_KB:-8388608}
SECS=${SHARED_COLL_SECS:-300}
OUT_KB=${SHARED_COLL_OUT_KB:-16384}
GC_MEM_KB=${SHARED_COLL_GC_MEM_KB:-4194304}
velo_memcap_require_kb "$MEM_KB" SHARED_COLL_MEM_KB
velo_memcap_require_kb "$GC_MEM_KB" SHARED_COLL_GC_MEM_KB
velo_memcap_guard_binary "$velo"

failed=0
fail() {
    echo "shared_coll: FAIL: $*" >&2
    echo "FAIL $*" >>"$rows"
    failed=1
}

load1() {
    l=$(velo_load1 2>/dev/null) || l=
    echo "${l:-unknown}"
}

# ------------------------------------------------------------ native builds
# tools/rss_pin.sh's recipe: --emit-c (caged), the driver appended, the
# parity cflags at -O2, the runtime archives and `velo --link-libs`.
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
    "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
archives=$(sh "$root/tools/runtime_archives.sh" --link "$build_dir/src")
cc=${CC:-cc}
for prog in bench_dict bench_enum bench_str bench_gc bench_txn bench_smallbank; do
    cp "$here/$prog.velo" "$work/"
done
cp "$here/bench_common.velo" "$work/"
native_ok=1
case $backends in *native*)
    for prog in bench_dict bench_enum bench_str bench_gc bench_txn bench_smallbank; do
        rcf=$work/.rc
        if ! velo_memcap_run_capped "$rcf" 2097152 120 \
            "cd '$work' && exec '$velo' --quiet --emit-c $prog.velo >$prog.c 2>$prog.emit.err" \
            "$OUT_KB"; then
            fail "emit-c $prog (rc=$VELO_MEMCAP_RC, see $work/$prog.emit.err)"
            native_ok=0
            continue
        fi
        cat "$root/tests/system/codegen_driver.c" >>"$work/$prog.c"
        if ! velo_memcap_run_capped "$rcf" 2097152 60 \
            "cd '$work' && exec '$velo' --link-libs $prog.velo >$prog.libs 2>/dev/null" \
            "$OUT_KB"; then
            fail "link-libs $prog (rc=$VELO_MEMCAP_RC)"
            native_ok=0
            continue
        fi
        extra=$(head -c 4096 "$work/$prog.libs" | tr '\n' ' ')
        # shellcheck disable=SC2086 # flag lists split on purpose
        if ! $cc $cflags -O2 -I "$root/include" "$work/$prog.c" \
            $archives $extra -lm -lpthread \
            -o "$work/$prog.bin" 2>"$work/$prog.cc.err"; then
            fail "cc $prog (see $work/$prog.cc.err)"
            native_ok=0
        fi
    done
    ;;
esac

# ---------------------------------------------------------------- one run
# run_one <tag> <backend> <S> <ctx> <prog> <args...>: runs it caged
# (RUN_MEM_KB, default MEM_KB) with VELO_SCHEDSTATS on, appends "<ctx> rc=..
# active=.. load1=.. | <row>" for each row it printed. Sets rc to the run's
# status and returns it. Its own variables are r_-prefixed: the callers'
# loop variables share the shell's one namespace.
run_one() {
    r_tag=$1 r_be=$2 r_s=$3 r_ctx=$4 r_prog=$5
    shift 5
    r_o=$raw/$r_tag.out
    r_e=$raw/$r_tag.err
    rc=1
    if [ "$r_be" = vm ]; then
        r_cmd="'$velo' --quiet --cores $r_s $r_prog.velo $*"
    else
        [ "$native_ok" = 1 ] || return 1
        r_cmd="env VELO_CORES=$r_s ./$r_prog.bin $*"
    fi
    r_l=$(load1)
    rc=0
    velo_memcap_run_capped "$work/.rc" "${RUN_MEM_KB:-$MEM_KB}" "$SECS" \
        "cd '$work' && VELO_SCHEDSTATS=1 exec $r_cmd >'$r_o' 2>'$r_e'" \
        "$OUT_KB" || rc=$?
    # Every scheduler shown doing work: a scheduler counts as active when
    # its slice time (VELO_SCHEDSTATS' log2 buckets, at the bucket's middle)
    # is at least a tenth of the busiest one's.
    r_act=$(head -c 1048576 "$r_e" | awk -v s="$r_s" '
        /^VELO_SCHEDSTATS / && / kind=slice / {
            id = ""; t = 0
            for (i = 2; i <= NF; i++) {
                if ($i ~ /^sched=/) id = substr($i, 7)
                else if ($i ~ /^b[0-9]+=/) {
                    split(substr($i, 2), kv, "=")
                    t += kv[2] * 1.5 * 2 ^ kv[1]
                }
            }
            busy[id] = t; if (t > max) max = t
        }
        END {
            a = 0
            for (k in busy) if (max > 0 && busy[k] >= max / 10) a++
            printf "%d/%d", a, s
        }')
    head -c 1048576 "$r_o" | grep -E '^(TPUT|LAT|MEM|GCPHASE|GCRSS|GCCHURN|TXN|SMB|CHECK|CLOCK) ' |
        sed "s#^#$r_ctx rc=$rc active=$r_act load1=$r_l | #" >>"$rows"
    return "$rc"
}

expect_rows() { # expect_rows <tag> <ERE> <min-count>
    n=$(head -c 1048576 "$raw/$1.out" 2>/dev/null | grep -cE "$2" || true)
    [ "$n" -ge "$3" ] || fail "$1: $n rows matching '$2', expected $3"
}

per_task() { # per_task <total> <W>
    v=$(($1 / $2))
    [ "$v" -ge 1 ] || v=1
    echo "$v"
}

# The floor and floor_shared checksums of one (backend, set, mix, trial): a
# single task runs the same op sequence on a Dict and on a shared Dict, so
# the two must agree exactly.
check_floor() { # check_floor <tag-floor> <tag-floor_shared> <label>
    a=$(head -c 1048576 "$raw/$1.out" | grep '^CHECK ' | head -n 1)
    b=$(head -c 1048576 "$raw/$2.out" | grep '^CHECK ' | head -n 1)
    [ -n "$a" ] && [ "$a" = "$b" ] ||
        fail "$3: floor '$a' and floor_shared '$b' disagree"
}

has_part() {
    case ",$parts," in *",$1,"*) return 0 ;; esac
    return 1
}

echo "shared_coll: profile=$profile backends='$backends' trials=$trials" \
    "out=$out load1=$(load1)" >&2

# ------------------------------------------------------------------ speed
if has_part speed; then
    for be in $backends; do
        if [ "$be" = vm ]; then
            ts=$vt_shared to=$vt_owner tb=$vt_batch tf=$vt_floor tl=$vt_lat
        else
            ts=$t_shared to=$t_owner tb=$t_batch tf=$t_floor tl=$t_lat
        fi
        for set in $sets; do
            if [ "$set" = enum ]; then
                prog=bench_enum ks=seq
            elif [ "$set" = str ]; then
                prog=bench_str ks=rand
            else
                prog=bench_dict ks=$set
            fi
            for mix in $mixes; do
                trial=1
                while [ "$trial" -le "$trials" ]; do
                    ctx="part=speed backend=$be set=$set mix=$mix trial=$trial"
                    for c in floor floor_shared; do
                        tag=$be-$set-$mix-$c-$trial
                        if run_one "$tag" "$be" 1 "$ctx S=1 contender=$c" \
                            "$prog" "$c" "$ks" "$nkeys" 1 "$mix" "$tf" "$tl" 64; then
                            expect_rows "$tag" '^TPUT ' 1
                            expect_rows "$tag" '^LAT ' 1
                        else
                            fail "$tag exited $rc"
                        fi
                    done
                    check_floor "$be-$set-$mix-floor-$trial" \
                        "$be-$set-$mix-floor_shared-$trial" "$be $set mix $mix"
                    # The served Dict (gitea #1189) rides the int-key
                    # program only.
                    cs="shared owner batch"
                    [ "$prog" = bench_dict ] && cs="shared served owner batch"
                    for s in $scheds; do
                        for c in $cs; do
                            case $c in
                            shared) tot=$ts ;;
                            served | owner) tot=$to ;;
                            *) tot=$tb ;;
                            esac
                            tag=$be-$set-$mix-$c-S$s-$trial
                            if run_one "$tag" "$be" "$s" "$ctx S=$s contender=$c" \
                                "$prog" "$c" "$ks" "$nkeys" "$s" "$mix" \
                                "$(per_task "$tot" "$s")" "$(per_task "$tl" "$s")" 64; then
                                expect_rows "$tag" '^TPUT ' 1
                                expect_rows "$tag" '^LAT ' 1
                            else
                                fail "$tag exited $rc"
                            fi
                        done
                    done
                    trial=$((trial + 1))
                done
            done
        done
    done
    # The VM and native floors run the same sequence with the same counts
    # only under the gate profile; there they must agree.
    if [ "$profile" = gate ] && [ "$backends" = "vm native" ]; then
        for set in $sets; do
            for mix in $mixes; do
                check_floor "vm-$set-$mix-floor-1" "native-$set-$mix-floor-1" \
                    "VM vs native $set mix $mix"
            done
        done
    fi
fi

# ----------------------------------------------------------------- memory
# Two sizes, each built and drained for all four: mem_n keys and drain_n
# keys. The drain deletes in insertion order, O(1) per key on every
# collection.
if has_part mem; then
    for be in $backends; do
        for set in seq rand; do
            for c in mem_dict mem_shared mem_set mem_sharedset; do
                for size in big small; do
                    dr=1
                    if [ "$size" = big ]; then
                        mn=$mem_n
                    else
                        mn=$drain_n
                    fi
                    trial=1
                    while [ "$trial" -le "$trials" ]; do
                        tag=$be-$set-$c-$mn-$trial
                        if run_one "$tag" "$be" 1 \
                            "part=mem backend=$be set=$set trial=$trial S=1 contender=$c drain=$dr" \
                            bench_dict "$c" "$set" "$mn" 1 "$dr" 1 1 1; then
                            expect_rows "$tag" '^MEM ' 1
                        else
                            fail "$tag exited $rc"
                        fi
                        trial=$((trial + 1))
                    done
                done
            done
        done
    done
fi

# --------------------------------------------------------------------- gc
if has_part gc; then
    RUN_MEM_KB=$GC_MEM_KB
    for be in $backends; do
        for churn in replace delins; do
            for y in 1 0; do
                # S exceeds the task count (readers + churners + main +
                # sampler), so no task is stranded behind one that never
                # yields; the no-yield rows' limbo is their whole churn,
                # hence the smaller cage.
                trial=1
                while [ "$trial" -le "$trials" ]; do
                    tag=$be-gc-$churn-y$y-$trial
                    # shellcheck disable=SC2086 # gc_args splits on purpose
                    if run_one "$tag" "$be" "$gc_scheds" \
                        "part=gc backend=$be churn=$churn yield=$y trial=$trial S=$gc_scheds" \
                        bench_gc $gc_args "$churn" "$y"; then
                        expect_rows "$tag" '^GCPHASE ' 5
                        expect_rows "$tag" '^GCCHURN ' 1
                        # A row whose churners never got a scheduler
                        # measured readers alone: missing, not a result.
                        if head -c 1048576 "$raw/$tag.out" |
                            grep -q '^GCCHURN .* ops=0 '; then
                            fail "$tag: no churn ran"
                        fi
                    else
                        fail "$tag exited $rc"
                    fi
                    trial=$((trial + 1))
                done
            done
        done
    done
fi

# -------------------------------------------------------------------- txn
# Transaction blocks (bench_txn.velo): the hot-key 8r8w against both owner
# controls, and the fairness and long-body shapes. Blocks are TOTALS split
# over the W = S tasks; each run checks its own counters (exit 1).
if has_part txn; then
    for be in $backends; do
        if [ "$be" = vm ]; then
            tt=$vt_txn
        else
            tt=$t_txn
        fi
        for s in $txn_scheds; do
            trial=1
            while [ "$trial" -le "$trials" ]; do
                for cs in txn:hot owner:hot batch:hot txn:fair txn:long; do
                    c=${cs%%:*} shape=${cs#*:}
                    tag=$be-txn-$shape-$c-S$s-$trial
                    if run_one "$tag" "$be" "$s" \
                        "part=txn backend=$be shape=$shape trial=$trial S=$s contender=$c" \
                        bench_txn "$c" "$shape" "$s" "$(per_task "$tt" "$s")" 64; then
                        expect_rows "$tag" '^TXN ' 1
                    else
                        fail "$tag exited $rc"
                    fi
                done
                trial=$((trial + 1))
            done
        done
    done
fi

# --------------------------------------------------------------- smallbank
# bench_smallbank.velo: the OLTP-Bench mix on one shared Dict, T terminals on
# S = T schedulers; transactions are TOTALS split over the terminals. The
# program checks its own invariants and exits 1 on a violation.
if has_part smallbank; then
    for be in $backends; do
        if [ "$be" = vm ]; then
            tt=$vt_smb
        else
            tt=$t_smb
        fi
        for s in $smb_scheds; do
            trial=1
            while [ "$trial" -le "$trials" ]; do
                tag=$be-smallbank-S$s-$trial
                if run_one "$tag" "$be" "$s" \
                    "part=smallbank backend=$be trial=$trial S=$s" \
                    bench_smallbank "$s" "$(per_task "$tt" "$s")" 1000 10 90; then
                    expect_rows "$tag" '^SMB ' 7
                    expect_rows "$tag" '^smallbank ok$' 1
                else
                    fail "$tag exited $rc"
                fi
                trial=$((trial + 1))
            done
        done
    done
fi

RUN_MEM_KB=
echo "shared_coll: done, load1=$(load1)" >&2
report_preamble_gather "$build_dir" "$velo" "$out"
{
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo
} >"$out/preamble.md"
python3 -I "$here/report.py" --rows "$rows" --profile "$profile" \
    --build-dir "${build_dir#"$root/"}" --load-end "$(load1)" \
    --preamble "$out/preamble.md" >"$out/report.md" || {
    echo "shared_coll: report.py failed" >&2
    failed=1
}
head -c 4194304 "$out/report.md"
echo "shared_coll: wrote $out/report.md" >&2
[ "$failed" = 0 ] || exit 1
exit 0
