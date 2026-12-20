#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# ptrie_width_bench.sh: bench_ptrie at WIDTH 5 and 6, each with and without
# -DVELO_ARCH_POPCNT=ON, best of R runs with the spread (docs/ptrie/README.md,
# "WIDTH 5 vs 6"). A BY-HAND, IDLE-BOX tool: it asserts nothing and never runs
# in the ladder; it prints the load average before and after so a table built
# from it can quote the load.
#
# Builds four Release trees (only the bench_ptrie target, -j4) under the
# scratch root, then runs the four binaries round-robin, R rounds, each run
# caged (2 GiB, no swap) and its output read through velo_memcap_capture.
#
# Usage: tools/ptrie_width_bench.sh [-r runs] [-n keys] [-m churn] [-k]
#            [-x mode] [label=binary ...]
#   -r runs   rounds per configuration (default 5)
#   -n keys   N, keys inserted (default 1000000)
#   -m churn  M, replace operations (default 1000000)
#   -k        keep the build trees (default: delete them at the end)
#   -x mode   bench_ptrie's third argument: `keyed` (str keys on a keyed
#             trie, the unseeded str hash), `dict` (the same on a shared
#             Dict's seeded path) or `sched` (default: none, a plain trie
#             on a bare thread)
#   label=binary ...  skip the builds and compare these prebuilt bench_ptrie
#             binaries instead (e.g. before=... after=... for a no-change
#             refactor's A/B)
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/tools/scratch_root.sh"
. "$root/tools/memcap.sh"

runs=5
n=1000000
m=1000000
keep=no
mode=
while getopts r:n:m:kx: opt; do
    case $opt in
    r) runs=$OPTARG ;;
    n) n=$OPTARG ;;
    m) m=$OPTARG ;;
    k) keep=yes ;;
    x)
        case $OPTARG in
        keyed | dict | sched) mode=$OPTARG ;;
        *)
            echo "-x takes keyed, dict or sched (the modes whose rows" \
                "parse)" >&2
            exit 2
            ;;
        esac
        ;;
    *)
        echo "usage: $0 [-r runs] [-n keys] [-m churn] [-k] [-x mode]" \
            "[label=binary ...]" >&2
        exit 2
        ;;
    esac
done

work=$(mktemp -d "$VELO_SCRATCH/ptrie_width_bench_XXXXXX")
cleanup() {
    [ "$keep" = yes ] || rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

if ! velo_memcap_have_scope; then
    echo "ptrie_width_bench: needs a systemd user scope for the memory cage" \
        "(no session bus here)" >&2
    exit 2
fi

shift $((OPTIND - 1))
configs="w5 w5-popcnt w6 w6-popcnt"
prebuilt=no
if [ $# -gt 0 ]; then
    prebuilt=yes
    configs=
    for a in "$@"; do
        label=${a%%=*}
        bin=${a#*=}
        case $label in
        '' | */*)
            echo "bad label (empty or with a /): $label" >&2
            exit 2
            ;;
        esac
        [ -x "$bin" ] || {
            echo "not an executable: $bin" >&2
            exit 2
        }
        mkdir -p "$work/$label/bench"
        ln -s "$(cd "$(dirname "$bin")" && pwd)/$(basename "$bin")" \
            "$work/$label/bench/bench_ptrie"
        configs="$configs $label"
    done
fi
[ "$prebuilt" = yes ] || velo_scratch_require_space 8192
for c in $configs; do
    [ "$prebuilt" = no ] || continue
    case $c in
    w5*) width=5 ;;
    *) width=6 ;;
    esac
    case $c in
    *-popcnt) popcnt=ON ;;
    *) popcnt=OFF ;;
    esac
    echo "build $c (VELO_PTRIE_WIDTH=$width, VELO_ARCH_POPCNT=$popcnt)" >&2
    cmake -S "$root" -B "$work/$c" -DCMAKE_BUILD_TYPE=Release \
        -DVELO_BUILD_BENCH=ON -DVELO_TENSOR_ACCEL=OFF \
        -DVELO_ARCH_POPCNT=$popcnt \
        -DVELO_PTRIE_WIDTH=$width >"$work/$c.cfg.log" 2>&1 ||
        {
            echo "configure $c failed: $work/$c.cfg.log" >&2
            keep=yes
            exit 1
        }
    cmake --build "$work/$c" -j4 --target bench_ptrie \
        >"$work/$c.build.log" 2>&1 || {
        echo "build $c failed: $work/$c.build.log" >&2
        keep=yes
        exit 1
    }
done

echo "load before: $(cat /proc/loadavg)"
r=1
while [ "$r" -le "$runs" ]; do
    for c in $configs; do
        out=$(velo_memcap_capture timeout 600 systemd-run --user --scope \
            -p MemoryMax=2G -p MemorySwapMax=0 -p OOMPolicy=continue \
            --quiet -- "$work/$c/bench/bench_ptrie" "$n" "$m" ${mode:+"$mode"}) || {
            echo "run $c round $r failed (status $?)" >&2
            exit 1
        }
        # One row per metric: config, metric, value.
        printf '%s\n' "$out" | awk -v c="$c" '
            /^insert .*\(with GC\)/ {
                print c, "bytes_per_key", substr($9, 2)
                print c, "insert_gc", $3
            }
            /^insert .*compute only/ { print c, "insert", $3 }
            /^find hit/  { print c, "find_hit", $4 }
            /^find miss/ { print c, "find_miss", $3 }
            /^replace /  { print c, "replace_gc", $3 }
        ' >>"$work/rows"
    done
    r=$((r + 1))
done
echo "load after: $(cat /proc/loadavg)"
echo "N=$n M=$m rounds=$runs${mode:+ mode=$mode}; best (min) and spread" \
    "(max - min); ns/op," \
    "bytes/key from peak RSS"

awk -v configs="$configs" '
    {
        k = $1 SUBSEP $2
        if (!(k in lo) || $3 < lo[k]) lo[k] = $3
        if (!(k in hi) || $3 > hi[k]) hi[k] = $3
        cfg[$1] = 1
        met[$2] = 1
    }
    END {
        split("find_hit find_miss insert insert_gc replace_gc bytes_per_key", ms, " ")
        nc = split(configs, cs, " ")
        printf "| %-14s", "metric"
        for (j = 1; j <= nc; j++) printf " | %-16s", cs[j]
        printf " |\n|%s", "----------------"
        for (j = 1; j <= nc; j++) printf "|%s", "------------------"
        printf "|\n"
        for (i = 1; i <= 6; i++) {
            printf "| %-14s", ms[i]
            for (j = 1; j <= nc; j++) {
                k = cs[j] SUBSEP ms[i]
                printf " | %7.1f (+%5.1f)", lo[k], hi[k] - lo[k]
            }
            printf " |\n"
        }
    }
' "$work/rows"
