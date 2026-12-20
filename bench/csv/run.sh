#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# bench/csv/run.sh -- the csv benchmark runner (docs/csv-design.md section
# 7): velo's csv reader, natively and on the VM, against Python's csv module
# and pandas, over narrow, quoted-heavy and wide files. README.md beside it
# describes the files, the contenders and how to read the rows.
#
# Usage: run.sh [--build-dir DIR] [--out DIR] [--profile gate|report|full]
#               [--trials N]
#   --build-dir  the build whose velo and runtime archives are used (default
#                build-rel, a Release -DVELO_BUILD_BENCH=ON configure)
#   --out        results directory (default a fresh <scratch root>/
#                csv-bench/<UTC>-XXXXXX)
#   --profile    gate: 256 KiB files, every contender, for the bench_csv_runs
#                ctest case (exit status only); report (default): 64 MiB
#                files (the VM 8 MiB), sized for tools/bench_report.sh's
#                600 s clock; full: 256 MiB (the VM 32 MiB), for
#                tools/idle_bench.sh
#   --trials     runs per row (default 1, full 3)
#
# Writes <out>/rows.txt (one line per run, its context before a `|`),
# <out>/raw/ (every run's stdout and stderr) and <out>/report.md, and prints
# report.md on stdout.
#
# Exit: 0 every run exited 0 and printed its row, and every contender read
# the same counts from a file (rows, fields and the cell-length sum, per
# mode); 1 a run failed, a cage killed it, a row is missing or counts
# disagree; 2 usage or environment. Timings are never judged. A contender
# that is not installed (pandas) is a SKIP row, not a failure.
#
# Every velo and generated program runs in the memory cage (tools/memcap.sh,
# the clock outside), its output to a file read back under a bound.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/scratch_root.sh"
. "$root/tools/report_preamble.sh"
. "$root/tools/load_scale.sh"

usage() {
    echo "usage: $0 [--build-dir DIR] [--out DIR] [--profile gate|report|full]" \
        "[--trials N]" >&2
    exit 2
}

build_dir=build-rel
out=
profile=report
trials=
while [ $# -gt 0 ]; do
    case $1 in
    --build-dir | --out | --profile | --trials)
        [ $# -ge 2 ] || usage
        case $1 in
        --build-dir) build_dir=$2 ;;
        --out) out=$2 ;;
        --profile) profile=$2 ;;
        --trials) trials=$2 ;;
        esac
        shift 2
        ;;
    *) usage ;;
    esac
done

case $profile in
gate) big=262144 small=262144 ;;
report) big=67108864 small=8388608 ;;
full) big=268435456 small=33554432 ;;
*) usage ;;
esac
if [ "$profile" = full ]; then
    : "${trials:=3}"
else
    : "${trials:=1}"
fi
case $trials in '' | *[!0-9]* | 0) usage ;; esac

case $build_dir in /*) ;; *) build_dir=$root/$build_dir ;; esac
velo=$build_dir/src/velo
[ -x "$velo" ] || {
    echo "csv_bench: no velo at $velo (configure it with" \
        "-DVELO_BUILD_BENCH=ON and build)" >&2
    exit 2
}
command -v python3 >/dev/null 2>&1 || {
    echo "csv_bench: python3 is required (the generator and contenders)" >&2
    exit 2
}

if [ -z "$out" ]; then
    mkdir -p "$VELO_SCRATCH/csv-bench"
    out=$(mktemp -d "$VELO_SCRATCH/csv-bench/$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX")
fi
case $out in /*) ;; *) out=$(pwd)/$out ;; esac
for p in "$out" "$root" "$build_dir"; do
    case $p in *"'"* | *'"'* | *'\'* | *'$'* | *'`'* | *' '*)
        echo "csv_bench: a quote, space, backslash or \$ in a path is" \
            "refused: $p" >&2
        exit 2 ;;
    esac
done
raw=$out/raw
work=$out/work
mkdir -p "$raw" "$work"
rows=$out/rows.txt
: >"$rows"

MEM_KB=${CSV_BENCH_MEM_KB:-4194304}
SECS=${CSV_BENCH_SECS:-300}
OUT_KB=${CSV_BENCH_OUT_KB:-16384}
velo_memcap_require_kb "$MEM_KB" CSV_BENCH_MEM_KB
velo_memcap_guard_binary "$velo"

failed=0
fail() {
    echo "csv_bench: FAIL: $*" >&2
    echo "FAIL $*" >>"$rows"
    failed=1
}

load1() {
    l=$(velo_load1 2>/dev/null) || l=
    echo "${l:-unknown}"
}

# ------------------------------------------------------------------ files
# One file per (shape, size): `big` for the native and Python contenders,
# `small` for the VM (about 10 MB/s, section 7.1).
for shape in narrow quoted wide; do
    for size in $big $small; do
        f=$work/$shape-$size.csv
        [ -f "$f" ] && continue
        python3 -I "$here/gen.py" "$shape" "$size" "$f" ||
            fail "gen.py $shape $size"
    done
done

# --------------------------------------------------------- the native build
# tools/rss_pin.sh's recipe: --emit-c (caged), the driver appended, the
# parity cflags at -O2, the runtime archives and `velo --link-libs`.
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
    "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
archives=$(sh "$root/tools/runtime_archives.sh" --link "$build_dir/src")
cc=${CC:-cc}
cp "$here/bench_csv.velo" "$work/"
native_ok=1
rcf=$work/.rc
if ! velo_memcap_run_capped "$rcf" 2097152 120 \
    "cd '$work' && exec '$velo' --quiet --emit-c bench_csv.velo >bench_csv.c 2>bench_csv.emit.err" \
    "$OUT_KB"; then
    fail "emit-c bench_csv (rc=$VELO_MEMCAP_RC, see $work/bench_csv.emit.err)"
    native_ok=0
fi
if [ "$native_ok" = 1 ]; then
    cat "$root/tests/system/codegen_driver.c" >>"$work/bench_csv.c"
    if ! velo_memcap_run_capped "$rcf" 2097152 60 \
        "cd '$work' && exec '$velo' --link-libs bench_csv.velo >bench_csv.libs 2>/dev/null" \
        "$OUT_KB"; then
        fail "link-libs bench_csv (rc=$VELO_MEMCAP_RC)"
        native_ok=0
    fi
fi
if [ "$native_ok" = 1 ]; then
    extra=$(head -c 4096 "$work/bench_csv.libs" | tr '\n' ' ')
    # shellcheck disable=SC2086 # flag lists split on purpose
    if ! $cc $cflags -O2 -I "$root/include" "$work/bench_csv.c" \
        $archives $extra -lm -lpthread \
        -o "$work/bench_csv.bin" 2>"$work/bench_csv.cc.err"; then
        fail "cc bench_csv (see $work/bench_csv.cc.err)"
        native_ok=0
    fi
fi

# ---------------------------------------------------------------- one run
# run_one <tag> <ctx> <cmd>: runs <cmd> caged in $work and appends
# "<ctx> trial=.. rc=.. load1=.. | <row>" for its CSVBENCH row. Sets rc.
# A pandas run that exits 3 (pandas not installed) appends a SKIP row.
run_one() {
    r_tag=$1 r_ctx=$2 r_cmd=$3
    r_o=$raw/$r_tag.out
    r_e=$raw/$r_tag.err
    r_l=$(load1)
    rc=0
    velo_memcap_run_capped "$rcf" "$MEM_KB" "$SECS" \
        "cd '$work' && exec $r_cmd >'$r_o' 2>'$r_e'" "$OUT_KB" || rc=$?
    if [ "$rc" = 3 ] && case $r_tag in py-pandas-*) true ;; *) false ;; esac; then
        echo "SKIP $r_ctx | $(head -c 4096 "$r_o" | head -n 1)" >>"$rows"
        return 0
    fi
    r_row=$(head -c 4096 "$r_o" | grep '^CSVBENCH ' | head -n 1 || true)
    if [ "$rc" != 0 ] || [ -z "$r_row" ]; then
        fail "$r_tag exited $rc (see $r_o, $r_e)"
        return 0
    fi
    echo "$r_ctx load1=$r_l | $r_row" >>"$rows"
}

echo "csv_bench: profile=$profile trials=$trials out=$out load1=$(load1)" >&2

trial=1
while [ "$trial" -le "$trials" ]; do
    for shape in narrow quoted wide; do
        modes="rows typed"
        [ "$shape" = wide ] && modes=rows
        for mode in $modes; do
            if [ "$mode" = rows ]; then
                pys="reader"
            else
                pys="typed dictreader pandas"
            fi
            # file=<name> groups the runs whose counts must agree.
            for be in native vm; do
                size=$big
                [ "$be" = vm ] && size=$small
                file=$shape-$size.csv
                ctx="contender=velo-$be shape=$shape mode=$mode file=$file bytes=$size trial=$trial"
                if [ "$be" = native ]; then
                    [ "$native_ok" = 1 ] || continue
                    cmd="./bench_csv.bin $file $mode"
                else
                    cmd="'$velo' --quiet bench_csv.velo $file $mode"
                fi
                run_one "velo-$be-$shape-$mode-$trial" "$ctx" "$cmd"
            done
            # Python reads the VM's smaller file too, as its cross-check.
            sizes=$big
            [ "$small" = "$big" ] || sizes="$big $small"
            for py in $pys; do
                for size in $sizes; do
                    file=$shape-$size.csv
                    ctx="contender=py-$py shape=$shape mode=$mode file=$file bytes=$size trial=$trial"
                    run_one "py-$py-$shape-$mode-$size-$trial" "$ctx" \
                        "python3 -I '$here/py_contender.py' $file $py"
                done
            done
        done
    done
    trial=$((trial + 1))
done

# ------------------------------------------------------------ cross-check
# Per (file, mode), every contender's rows, fields and sum are one value.
disagree=$(awk -F' [|] ' '
    /^(FAIL|SKIP) / { next }
    {
        file = ""; mode = ""
        n = split($1, c, " ")
        for (i = 1; i <= n; i++) {
            if (c[i] ~ /^file=/) file = substr(c[i], 6)
            if (c[i] ~ /^mode=/) mode = substr(c[i], 6)
        }
        n = split($2, v, " ")
        got = ""
        for (i = 1; i <= n; i++)
            if (v[i] ~ /^(rows|fields|sum)=/) got = got " " v[i]
        k = file " " mode
        if (!(k in want)) { want[k] = got; who[k] = $1 }
        else if (want[k] != got)
            printf "%s:%s (%s) vs%s (%s)\n", k, got, $1, want[k], who[k]
    }' "$rows")
if [ -n "$disagree" ]; then
    echo "$disagree" | while IFS= read -r line; do
        fail "counts disagree: $line"
    done
    failed=1
fi
n_rows=$(grep -c ' | CSVBENCH ' "$rows" || true)
[ "$n_rows" -gt 0 ] || fail "no CSVBENCH row was written"

# ----------------------------------------------------------------- report
echo "csv_bench: done, load1=$(load1)" >&2
report_preamble_gather "$build_dir" "$velo" "$out"
{
    echo "# csv benchmark ($profile)"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo
    echo "Each row is one run's read of one file: wall time of the read"
    echo "alone (process start excluded), MB/s over the file's bytes, and"
    echo "the process's peak resident size."
    echo
    echo "| Contender | Shape | Mode | MB | Trial | s | MB/s | rows/s | Peak MB |"
    echo "|---|---|---|---|---|---|---|---|---|"
    awk -F' [|] ' '
        /^FAIL / { next }
        /^SKIP / {
            delete a
            n = split($1, c, " ")
            for (i = 2; i <= n; i++) { split(c[i], kv, "="); a[kv[1]] = kv[2] }
            printf "| %s | %s | %s | | | skipped | | | |\n", a["contender"], a["shape"], a["mode"]
            next
        }
        {
            delete a
            n = split($1 " " $2, c, " ")
            for (i = 1; i <= n; i++)
                if (index(c[i], "=")) { split(c[i], kv, "="); a[kv[1]] = kv[2] }
            ms = a["ms"] + 0; mb = a["bytes"] / 1048576
            s = ms / 1000
            rate = (ms > 0) ? sprintf("%.1f", mb / s) : "-"
            rps = (ms > 0) ? sprintf("%.0f", a["rows"] / s) : "-"
            pk = (a["peak_kb"] >= 0) ? sprintf("%.1f", a["peak_kb"] / 1024) : "-"
            printf "| %s | %s | %s | %.1f | %s | %.3f | %s | %s | %s |\n", a["contender"], a["shape"], a["mode"], mb, a["trial"], s, rate, rps, pk
        }' "$rows"
} >"$out/report.md"
head -c 1048576 "$out/report.md"
echo "csv_bench: wrote $out/report.md" >&2
[ "$failed" = 0 ] || exit 1
exit 0
