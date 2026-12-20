#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# bench/sodium/run.sh -- the sodium benchmark runner (docs/sodium-design.md
# section 11, S9): velo's `sodium` natively and on the VM against PyNaCl,
# for X25519 (velo's vendored libsodium has no assembly), Argon2id and
# XChaCha20-Poly1305 throughput. README.md beside it describes the rows.
#
# Usage: run.sh [--build-dir DIR] [--out DIR] [--profile gate|report|full]
#               [--trials N]
#   --build-dir  the build whose velo and runtime archives are used (default
#                build-rel, a Release -DVELO_BUILD_BENCH=ON configure)
#   --out        results directory (default a fresh <scratch root>/
#                sodium-bench/<UTC>-XXXXXX)
#   --profile    gate: a few of each, for the bench_sodium_runs ctest case
#                (exit status only); report (default): sized for
#                tools/bench_report.sh's 600 s clock; full: five times
#                that, for tools/idle_bench.sh
#   --trials     runs per row (default 1, full 3)
#
# Writes <out>/rows.txt (one line per run, its context before a `|`),
# <out>/raw/ (every run's stdout and stderr) and <out>/report.md, and prints
# report.md on stdout.
#
# Exit: 0 every run exited 0 and printed its row, and every contender
# printed the same check value for an operation; 1 a run failed, a cage
# killed it, a row is missing or check values disagree; 2 usage or
# environment. Timings are never judged. PyNaCl not installed is a SKIP
# row, not a failure.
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

# Per operation, the count a run does: X25519 sessions, Argon2id
# derivations (2 passes over 64 MiB each), 64 KiB AEAD chunks.
case $profile in
gate) n_x25519=20 n_argon2=1 n_aead=16 ;;
report) n_x25519=4000 n_argon2=10 n_aead=4096 ;;
full) n_x25519=20000 n_argon2=50 n_aead=20480 ;;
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
    echo "sodium_bench: no velo at $velo (configure it with" \
        "-DVELO_BUILD_BENCH=ON and build)" >&2
    exit 2
}
command -v python3 >/dev/null 2>&1 || {
    echo "sodium_bench: python3 is required (the PyNaCl contender)" >&2
    exit 2
}

if [ -z "$out" ]; then
    mkdir -p "$VELO_SCRATCH/sodium-bench"
    out=$(mktemp -d "$VELO_SCRATCH/sodium-bench/$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX")
fi
case $out in /*) ;; *) out=$(pwd)/$out ;; esac
for p in "$out" "$root" "$build_dir"; do
    case $p in *"'"* | *'"'* | *'\'* | *'$'* | *'`'* | *' '*)
        echo "sodium_bench: a quote, space, backslash or \$ in a path is" \
            "refused: $p" >&2
        exit 2 ;;
    esac
done
raw=$out/raw
work=$out/work
mkdir -p "$raw" "$work"
rows=$out/rows.txt
: >"$rows"

MEM_KB=${SODIUM_BENCH_MEM_KB:-2097152}
SECS=${SODIUM_BENCH_SECS:-300}
OUT_KB=${SODIUM_BENCH_OUT_KB:-1024}
velo_memcap_require_kb "$MEM_KB" SODIUM_BENCH_MEM_KB
velo_memcap_guard_binary "$velo"

failed=0
fail() {
    echo "sodium_bench: FAIL: $*" >&2
    echo "FAIL $*" >>"$rows"
    failed=1
}

load1() {
    l=$(velo_load1 2>/dev/null) || l=
    echo "${l:-unknown}"
}

# --------------------------------------------------------- the native build
# tools/rss_pin.sh's recipe: --emit-c (caged), the driver appended, the
# parity cflags at -O2, the runtime archives and `velo --link-libs`.
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
    "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
archives=$(sh "$root/tools/runtime_archives.sh" --link "$build_dir/src")
cc=${CC:-cc}
cp "$here/bench_sodium.velo" "$work/"
native_ok=1
rcf=$work/.rc
if ! velo_memcap_run_capped "$rcf" 2097152 120 \
    "cd '$work' && exec '$velo' --quiet --emit-c bench_sodium.velo >bench_sodium.c 2>bench_sodium.emit.err" \
    "$OUT_KB"; then
    fail "emit-c bench_sodium (rc=$VELO_MEMCAP_RC, see $work/bench_sodium.emit.err)"
    native_ok=0
fi
if [ "$native_ok" = 1 ]; then
    cat "$root/tests/system/codegen_driver.c" >>"$work/bench_sodium.c"
    if ! velo_memcap_run_capped "$rcf" 2097152 60 \
        "cd '$work' && exec '$velo' --link-libs bench_sodium.velo >bench_sodium.libs 2>/dev/null" \
        "$OUT_KB"; then
        fail "link-libs bench_sodium (rc=$VELO_MEMCAP_RC)"
        native_ok=0
    fi
fi
if [ "$native_ok" = 1 ]; then
    extra=$(head -c 4096 "$work/bench_sodium.libs" | tr '\n' ' ')
    # shellcheck disable=SC2086 # flag lists split on purpose
    if ! $cc $cflags -O2 -I "$root/include" "$work/bench_sodium.c" \
        $archives $extra -lm -lpthread \
        -o "$work/bench_sodium.bin" 2>"$work/bench_sodium.cc.err"; then
        fail "cc bench_sodium (see $work/bench_sodium.cc.err)"
        native_ok=0
    fi
fi

# ---------------------------------------------------------------- one run
# run_one <tag> <ctx> <cmd>: runs <cmd> caged in $work and appends
# "<ctx> load1=.. | <row>" for its SODIUMBENCH row. A PyNaCl run that
# exits 3 (not installed) appends a SKIP row.
run_one() {
    r_tag=$1 r_ctx=$2 r_cmd=$3
    r_o=$raw/$r_tag.out
    r_e=$raw/$r_tag.err
    r_l=$(load1)
    rc=0
    velo_memcap_run_capped "$rcf" "$MEM_KB" "$SECS" \
        "cd '$work' && exec $r_cmd >'$r_o' 2>'$r_e'" "$OUT_KB" || rc=$?
    if [ "$rc" = 3 ] && case $r_tag in py-*) true ;; *) false ;; esac; then
        echo "SKIP $r_ctx | $(head -c 4096 "$r_o" | head -n 1)" >>"$rows"
        return 0
    fi
    r_row=$(head -c 4096 "$r_o" | grep '^SODIUMBENCH ' | head -n 1 || true)
    if [ "$rc" != 0 ] || [ -z "$r_row" ]; then
        fail "$r_tag exited $rc (see $r_o, $r_e)"
        return 0
    fi
    echo "$r_ctx load1=$r_l | $r_row" >>"$rows"
}

echo "sodium_bench: profile=$profile trials=$trials out=$out load1=$(load1)" >&2

trial=1
while [ "$trial" -le "$trials" ]; do
    for op in x25519 argon2 aead; do
        eval "n=\$n_$op"
        for who in velo-native velo-vm py-pynacl; do
            ctx="contender=$who op=$op n=$n trial=$trial"
            case $who in
            velo-native)
                [ "$native_ok" = 1 ] || continue
                cmd="./bench_sodium.bin $op $n" ;;
            velo-vm) cmd="'$velo' --quiet bench_sodium.velo $op $n" ;;
            py-pynacl) cmd="python3 -I '$here/py_contender.py' $op $n" ;;
            esac
            run_one "$who-$op-$trial" "$ctx" "$cmd"
        done
    done
    trial=$((trial + 1))
done

# ------------------------------------------------------------ cross-check
# Per operation, every contender's check value is one value.
disagree=$(awk -F' [|] ' '
    /^(FAIL|SKIP) / { next }
    {
        op = ""; got = ""
        n = split($1 " " $2, c, " ")
        for (i = 1; i <= n; i++) {
            if (c[i] ~ /^op=/) op = substr(c[i], 4)
            if (c[i] ~ /^check=/) got = substr(c[i], 7)
        }
        if (!(op in want)) { want[op] = got; who[op] = $1 }
        else if (want[op] != got)
            printf "%s: %s (%s) vs %s (%s)\n", op, got, $1, want[op], who[op]
    }' "$rows")
if [ -n "$disagree" ]; then
    echo "$disagree" | while IFS= read -r line; do
        fail "check values disagree: $line"
    done
    failed=1
fi
n_rows=$(grep -c ' | SODIUMBENCH ' "$rows" || true)
[ "$n_rows" -gt 0 ] || fail "no SODIUMBENCH row was written"

# ----------------------------------------------------------------- report
echo "sodium_bench: done, load1=$(load1)" >&2
report_preamble_gather "$build_dir" "$velo" "$out"
{
    echo "# sodium benchmark ($profile)"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo
    echo "Each row is one run of one operation's loop: its wall time alone"
    echo "(process start excluded), the rate, and the process's peak"
    echo "resident size. x25519: client sessions (one X25519 and one"
    echo "BLAKE2b each); argon2: Argon2id derivations, 2 passes over 64 MiB;"
    echo "aead: XChaCha20-Poly1305 over 64 KiB chunks, as MB/s."
    echo
    echo "| Contender | Operation | n | Trial | s | Rate | Peak MB |"
    echo "|---|---|---|---|---|---|---|"
    awk -F' [|] ' '
        /^FAIL / { next }
        /^SKIP / {
            delete a
            n = split($1, c, " ")
            for (i = 2; i <= n; i++) { split(c[i], kv, "="); a[kv[1]] = kv[2] }
            printf "| %s | %s | | | skipped | | |\n", a["contender"], a["op"]
            next
        }
        {
            delete a
            n = split($1 " " $2, c, " ")
            for (i = 1; i <= n; i++)
                if (index(c[i], "=")) { split(c[i], kv, "="); a[kv[1]] = kv[2] }
            ms = a["ms"] + 0; s = ms / 1000
            if (ms <= 0) rate = "-"
            else if (a["op"] == "aead")
                rate = sprintf("%.1f MB/s", a["n"] * 65536 / 1048576 / s)
            else rate = sprintf("%.1f /s", a["n"] / s)
            pk = (a["peak_kb"] >= 0) ? sprintf("%.1f", a["peak_kb"] / 1024) : "-"
            printf "| %s | %s | %s | %s | %.3f | %s | %s |\n", a["contender"], a["op"], a["n"], a["trial"], s, rate, pk
        }' "$rows"
} >"$out/report.md"
head -c 1048576 "$out/report.md"
echo "sodium_bench: wrote $out/report.md" >&2
[ "$failed" = 0 ] || exit 1
exit 0
