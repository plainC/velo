#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# bench/http_stats/run.sh -- what the shared counters of examples/http_stats.
# velo cost an HTTP server (gitea #1052): requests/s and p50/p99 latency of
# apps-velo/httpbench.velo against the server WITH the shared Dict counters
# (every request does two `+=` from its handler, on whatever core it was
# placed) and WITHOUT (`--plain`: the same routes, no counters), natively, at
# several core counts.
#
# Usage: run.sh [--build-dir DIR] [--out DIR] [--cores "1 8 16"]
#               [--trials N] [--ms MS] [--clients N] [--modes "close ka"]
#               [--smoke]
#   --build-dir  a Release -DVELO_BUILD_BENCH=ON build (default build-rel)
#   --cores      server core counts; the load generator runs with the same
#   --trials     runs per row; the report keeps the best and the spread (3)
#   --ms         length of one run, via httpbench --duration (3000)
#   --clients    concurrent httpbench clients (32)
#   --modes      close: a connection per request (the handler spawn per
#                request); ka: keep-alive (isolates the request cost)
#   --smoke      one 300 ms run per variant at one core, exit status only
#
# The server and the load generator are two processes sharing the box, so the
# numbers are for a loopback box with cores to spare; the report records the
# 1-minute load at the start and end of every row. Only an IDLE box gives
# numbers worth quoting. The `ka` rows are CLIENT-bound: httpbench's
# keep-alive clients receive from their session's channels, so the checker
# pins all of them to one core (`velo --why-pinned`: body-chan-recv), and the
# rate stays at that one core's ceiling at every --cores (gitea #1057; a
# channel-free C client drives the same server at several times the rate).
# Writes <out>/rows.tsv, <out>/raw/ and <out>/report.md
# (printed on stdout). Exit: 0 every run exited 0 with no failed request, 1 a
# run failed or a row is missing, 2 usage. Timings are never judged.
#
# Every velo and generated program runs in the memory cage (tools/memcap.sh,
# the clock outside); the server is stopped by the PID this script started.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/scratch_root.sh"
. "$root/tools/load_scale.sh"

usage() {
    sed -n '/^# Usage:/,/^#   --smoke/p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

build_dir=build-rel
out=
cores="1 8 16"
trials=3
ms=3000
clients=32
modes="close ka"
smoke=0
while [ $# -gt 0 ]; do
    case $1 in
    --smoke) smoke=1; shift ;;
    --build-dir | --out | --cores | --trials | --ms | --clients | --modes)
        [ $# -ge 2 ] || usage
        case $1 in
        --build-dir) build_dir=$2 ;;
        --out) out=$2 ;;
        --cores) cores=$2 ;;
        --trials) trials=$2 ;;
        --ms) ms=$2 ;;
        --clients) clients=$2 ;;
        --modes) modes=$2 ;;
        esac
        shift 2
        ;;
    *) usage ;;
    esac
done
if [ "$smoke" = 1 ]; then
    cores=1 trials=1 ms=300 clients=4
fi
for n in "$trials" "$ms" "$clients" $cores; do
    case $n in '' | *[!0-9]* | 0) usage ;; esac
done
for m in $modes; do
    case $m in close | ka) ;; *) usage ;; esac
done

case $build_dir in /*) ;; *) build_dir=$root/$build_dir ;; esac
velo=$build_dir/src/velo
[ -x "$velo" ] || {
    echo "http_stats: no velo at $velo (configure a Release build with" \
        "-DVELO_BUILD_BENCH=ON)" >&2
    exit 2
}
if [ -z "$out" ]; then
    mkdir -p "$VELO_SCRATCH/http-stats"
    out=$(mktemp -d "$VELO_SCRATCH/http-stats/$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX")
fi
case $out in /*) ;; *) out=$(pwd)/$out ;; esac
for p in "$out" "$root" "$build_dir"; do
    case $p in *"'"* | *'"'* | *'\'* | *'$'* | *'`'* | *' '*)
        echo "http_stats: a quote, space, backslash or \$ in a path is" \
            "refused: $p" >&2
        exit 2 ;;
    esac
done
raw=$out/raw
work=$out/work
mkdir -p "$raw" "$work"
rows=$out/rows.tsv
: >"$rows"

MEM_KB=${HTTP_STATS_MEM_KB:-8388608}
SECS=${HTTP_STATS_SECS:-120}
OUT_KB=${HTTP_STATS_OUT_KB:-16384}
velo_memcap_require_kb "$MEM_KB" HTTP_STATS_MEM_KB
velo_memcap_guard_binary "$velo"

failed=0
fail() {
    echo "http_stats: FAIL: $*" >&2
    failed=1
}
load1() {
    l=$(velo_load1 2>/dev/null) || l=
    echo "${l:-unknown}"
}

# ------------------------------------------------------------ native builds
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
    "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
archives=$(sh "$root/tools/runtime_archives.sh" --link "$build_dir/src")
cc=${CC:-cc}
cp "$root/examples/http_stats.velo" "$root/apps-velo/httpbench.velo" "$work/"
for prog in http_stats httpbench; do
    if ! velo_memcap_run_capped "$work/.rc" 2097152 120 \
        "cd '$work' && exec '$velo' --quiet --emit-c $prog.velo >$prog.c 2>$prog.emit.err" \
        "$OUT_KB"; then
        fail "emit-c $prog (rc=$VELO_MEMCAP_RC, see $work/$prog.emit.err)"
        continue
    fi
    cat "$root/tests/system/codegen_driver.c" >>"$work/$prog.c"
    velo_memcap_run_capped "$work/.rc" 2097152 60 \
        "cd '$work' && exec '$velo' --link-libs $prog.velo >$prog.libs 2>/dev/null" \
        "$OUT_KB" || true
    extra=$(head -c 4096 "$work/$prog.libs" | tr '\n' ' ')
    # shellcheck disable=SC2086 # flag lists split on purpose
    $cc $cflags -O2 -I "$root/include" "$work/$prog.c" \
        $archives $extra -lm -lpthread \
        -o "$work/$prog.bin" 2>"$work/$prog.cc.err" ||
        fail "cc $prog (see $work/$prog.cc.err)"
done
[ "$failed" = 0 ] || exit 1

# One row: start the server (PID kept), wait for its `port N` line, run
# httpbench against /hello, stop the server by that PID. Run caged as one
# script; prints the httpbench report on stdout.
cat >"$work/row.sh" <<'ROW'
#!/bin/sh
# row.sh <cores> <variant: counted|plain> <mode: close|ka> <clients> <ms>
cores=$1 variant=$2 mode=$3 clients=$4 ms=$5
flag=
[ "$variant" = plain ] && flag=--plain
loops=$cores
export VELO_CORES=$cores
./http_stats.bin --serve $flag --loops "$loops" >srv.out 2>srv.err &
spid=$!
port=
i=0
while [ $i -lt 100 ]; do
    port=$(sed -n 's/^port //p' srv.out | head -n 1)
    [ -n "$port" ] && break
    sleep 0.1
    i=$((i + 1))
done
if [ -z "$port" ]; then
    kill "$spid" 2>/dev/null
    wait "$spid" 2>/dev/null
    echo "no port from the server" >&2
    exit 1
fi
kaflag=
[ "$mode" = ka ] && kaflag=--ka
./httpbench.bin $kaflag --duration "$ms" "http://127.0.0.1:$port/hello" "$clients" 1
rc=$?
kill "$spid" 2>/dev/null
wait "$spid" 2>/dev/null
exit "$rc"
ROW

echo "http_stats: cores='$cores' modes='$modes' trials=$trials ms=$ms" \
    "clients=$clients out=$out load1=$(load1)" >&2

for mode in $modes; do
    for c in $cores; do
        t=1
        while [ "$t" -le "$trials" ]; do
            # Alternate the variant order per trial so a drifting load does
            # not always favour the same one.
            if [ $((t % 2)) = 1 ]; then vs="plain counted"; else vs="counted plain"; fi
            for v in $vs; do
                tag=$mode-$c-$v-$t
                l0=$(load1)
                rc=0
                velo_memcap_run_capped "$work/.rc" "$MEM_KB" "$SECS" \
                    "cd '$work' && exec sh ./row.sh $c $v $mode $clients $ms >'$raw/$tag.out' 2>'$raw/$tag.err'" \
                    "$OUT_KB" || rc=$?
                l1=$(load1)
                if [ "$rc" != 0 ]; then
                    fail "$tag exited $rc"
                    continue
                fi
                # httpbench prints: req/s N, p50 N us, p99 N us, failed N
                awk -v m="$mode" -v c="$c" -v v="$v" -v t="$t" -v l0="$l0" -v l1="$l1" '
                    $1 == "req/s" { rps = $2 }
                    $1 == "p50" { p50 = $2 }
                    $1 == "p99" { p99 = $2 }
                    $1 == "failed" { bad = $2 }
                    END {
                        if (rps == "" || p50 == "") exit 1
                        printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", m, c, v, t, rps, p50, p99, bad + 0, l0 "/" l1
                    }' "$raw/$tag.out" >>"$rows" || fail "$tag: no result rows"
            done
            t=$((t + 1))
        done
    done
done

# ----------------------------------------------------------------- report
{
    echo "# HTTP server with shared counters (gitea #1052)"
    echo
    echo "examples/http_stats.velo served natively, driven by apps-velo/httpbench.velo"
    echo "(\`$clients\` clients, $ms ms per run, best of $trials by req/s; spread is"
    echo "worst-to-best req/s of the trials; a run with any failed request drops out"
    echo "and fails the script). Load1 is the 1-minute load average at"
    echo "the start/end of the best run. \`counted\` keeps two shared Dict counters"
    echo "per request; \`plain\` serves the same routes with none."
    echo "The \`ka\` rows are bounded by the load generator: httpbench's keep-alive"
    echo "clients all run on one core (gitea #1057), so they do not measure the server."
    echo
    echo "| mode | cores | variant | req/s | spread | p50 us | p99 us | load1 |"
    echo "|---|---|---|---|---|---|---|---|"
    sort -t "$(printf '\t')" -k1,1 -k2,2n -k3,3 -k5,5nr "$rows" | awk -F '\t' '
        { key = $1 SUBSEP $2 SUBSEP $3
          if (!(key in best)) { best[key] = $0; order[++n] = key; hi[key] = $5 }
          lo[key] = $5; bad[key] += $8 }
        END {
            for (i = 1; i <= n; i++) {
                k = order[i]; split(best[k], f, "\t")
                sp = (hi[k] > 0) ? sprintf("%.0f%%", (hi[k] - lo[k]) * 100 / hi[k]) : "-"
                printf "| %s | %s | %s | %s | %s | %s | %s | %s |\n", f[1], f[2], f[3], f[5], sp, f[6], f[7], f[9]
            }
        }'
    echo
    echo "Overhead of the counters (counted vs plain, best req/s):"
    echo
    echo "| mode | cores | req/s change |"
    echo "|---|---|---|"
    sort -t "$(printf '\t')" -k1,1 -k2,2n -k3,3 -k5,5nr "$rows" | awk -F '\t' '
        { key = $1 SUBSEP $2
          if (!(($1 SUBSEP $2 SUBSEP $3) in seen)) { seen[$1 SUBSEP $2 SUBSEP $3] = 1; v[key, $3] = $5
            if (!(key in ord)) { ord[key] = ++n; keys[n] = key; mm[n] = $1; cc[n] = $2 } } }
        END {
            for (i = 1; i <= n; i++) {
                k = keys[i]
                if (v[k, "plain"] > 0 && v[k, "counted"] > 0)
                    printf "| %s | %s | %+.1f%% |\n", mm[i], cc[i], (v[k, "counted"] - v[k, "plain"]) * 100 / v[k, "plain"]
            }
        }'
} >"$out/report.md"
cat "$out/report.md"
[ "$(grep -c '' "$rows")" -ge 1 ] || fail "no rows"
exit "$failed"
