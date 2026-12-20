#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/latency_report.sh -- per-release LATENCY / scheduling-fairness report
# (gitea #389 pass 1, part of the release-report epic #390).
#
# Runs each program on BOTH backends (VM: `velo --quiet prog.velo`; native:
# `--emit-c` + tests/system/codegen_driver.c + cc, the tools/parity.sh recipe)
# with VELO_SCHEDSTATS=1 (include/velo/schedstats.h), parses the histogram
# lines the runtime prints to stderr at exit, aggregates the schedulers of a
# run, and reports per program and backend:
#   slice p50 / p99 / max, over-budget count   (the HOLDER's view)
#   ready-queue wait p50 / p99 / max           (the VICTIMS' view)
# A REPORT, not a gate: no thresholds, nothing here fails on a number.
# Percentiles come from log2 buckets and are the bucket's UPPER BOUND clamped
# to the exact max, so they overstate by under 2x; max is exact.
#
# DELTA (pass 2): --baseline <release-dir> compares against that directory's
# newest latency-*.tsv (tools/report_delta.sh tsv mode; base -> current, a
# percent, no judgement).
# NOT YET: the co-scheduled probe task's wake jitter and per-source-position
# attribution.
#
# The preamble is the shared tools/report_preamble.sh (gitea #390); the
# both-backend harness still mirrors memory_report.sh (#390 pass 2).
#
# Usage: tools/latency_report.sh [--build-dir <dir>] [--out <dir>] [--trial]
#                                [--limit <n>] [--programs "<f.velo> ..."]
#                                [--baseline <release-dir>]
#   --baseline   a previous release directory; adds a Delta section
#   --build-dir  default build-rel (Release); needs src/velo + libvelo_*.a
#   --out        default docs/reports/<version>
#   --trial      stamp the title TRIAL RUN (box not idle); trial output goes
#                in a scratch dir, never docs/reports/
#   --limit n    only the first n eligible programs (smoke runs)
#   --programs   explicit list, instead of examples/*.velo + tests/rss/*.velo
# Writes <out>/latency-<stamp>.md and .tsv.
#
# Skipped, with the reason in the report: programs touching the network, TLS,
# stdin or program arguments (not runnable unattended).
#
# Exit: 0 report written; 2 usage/environment problem. A program that fails or
# is killed is a ROW in the report, not a tool failure.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/report_preamble.sh"

usage() {
    echo "Usage: $0 [--build-dir <dir>] [--out <dir>] [--trial]" \
        "[--limit <n>] [--programs \"<f.velo> ...\"]" \
        "[--baseline <release-dir>]" >&2
    exit 2
}

build_dir=build-rel
out_dir=""
trial=0
limit=0
programs=""
baseline=""
while [ $# -gt 0 ]; do
    case "$1" in
    --build-dir) [ $# -ge 2 ] || usage; build_dir=$2; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out_dir=$2; shift 2 ;;
    --trial) trial=1; shift ;;
    --limit) [ $# -ge 2 ] || usage; limit=$2; shift 2 ;;
    --baseline) [ $# -ge 2 ] || usage; baseline=$2; shift 2 ;;
    --programs) [ $# -ge 2 ] || usage; programs=$2; shift 2 ;;
    *) usage ;;
    esac
done
case "$limit" in '' | *[!0-9]*) usage ;; esac
case "$build_dir" in /*) ;; *) build_dir="$root/$build_dir" ;; esac

velo="$build_dir/src/velo"
[ -x "$velo" ] || {
    echo "latency_report: no velo binary at $velo (build it first)" >&2
    exit 2
}
libdir="$build_dir/src"
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$libdir")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$libdir")
[ -n "$libs" ] || {
    echo "latency_report: no libvelo_*.a under $libdir" >&2
    exit 2
}
driver="$root/tests/system/codegen_driver.c"
cflags_file="$root/tools/codegen_parity.cflags"
[ -f "$driver" ] && [ -f "$cflags_file" ] || {
    echo "latency_report: missing codegen driver or cflags" >&2
    exit 2
}
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
cc=${CC:-cc}

mem_kb=${VELO_LATENCY_MEM_KB:-2097152}
run_s=${VELO_LATENCY_TIMEOUT_S:-60}
velo_memcap_require_kb "$mem_kb" VELO_LATENCY_MEM_KB
velo_memcap_guard_binary "$velo"
# The signal-vs-returned-status split reads GNU time's wait status (#517).
if ! velo_memcap_have_gnu_time; then
    echo "latency_report: needs GNU time (/usr/bin/time or gtime, -f/-o) to" \
        "tell a signal death from a returned status; install the 'time'" \
        "package (Homebrew: gnu-time)" >&2
    exit 2
fi

version=$("$velo" --version 2>/dev/null | awk '{print $NF}')
[ -n "$version" ] || { echo "latency_report: no version from velo" >&2; exit 2; }
[ -n "$out_dir" ] || out_dir="$root/docs/reports/$version"
case "$out_dir" in /*) ;; *) out_dir="$root/$out_dir" ;; esac
mkdir -p "$out_dir"
stamp=$(date -u +'%Y%m%dT%H%M%SZ')
md="$out_dir/latency-$stamp.md"
tsv="$out_dir/latency-$stamp.tsv"

# Program list.
if [ -z "$programs" ]; then
    programs=$(ls "$root"/examples/*.velo "$root"/tests/rss/*.velo 2>/dev/null)
fi

# Compiled artifacts live here, so the dir goes on the scratch root, never
# /tmp (tmpfs = RAM; CLAUDE.md, gitea #475).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_latency_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

# why_skip <file>: print a reason and return 0 when the program cannot run
# unattended.
why_skip() {
    if grep -qE '^[[:space:]]*(import|from)[[:space:]]+(net|http|tls|socket)|socket|listen\(|tls\.|http\.' "$1"; then
        echo "network"
    elif grep -qE 'stdin\(|input\(|readline\(' "$1"; then
        echo "stdin"
    elif grep -qE 'task[[:space:]]+main\([^)]*(args|argv)' "$1"; then
        echo "args"
    else
        return 1
    fi
}

# run_status <rc>: a velo program exits with its own result (gitea #271), so
# ANY returned status is ok -- 127, 137 and 141 included. Only a cage kill or a
# real signal death (VELO_MEMCAP_SIGNAL, read from the wait status by
# velo_memcap_measure, gitea #517) is not. The kill is read from the cage's
# own evidence (velo_memcap_outcome, gitea #679), not from a 137/124 status a
# program can return.
run_status() {
    case $(velo_memcap_outcome "$1") in
    clock) echo timeout ;;
    memory) echo killed-memory ;;
    signal) echo "crashed$VELO_MEMCAP_SIGNAL" ;;
    *) echo ok ;;
    esac
}

# summarize <stderr-file>: print one TSV tail
#   slice_n p50 p99 max overruns wait_n p50 p99 max   (ns, "-" when absent)
summarize() {
    awk '
    /^VELO_SCHEDSTATS / {
        kind = ""; mx = 0; ov = 0
        for (i = 2; i <= NF; i++) {
            split($i, kv, "=")
            if (kv[1] == "kind") kind = kv[2]
            else if (kv[1] == "max_ns") mx = kv[2] + 0
            else if (kv[1] == "overruns") ov = kv[2] + 0
        }
        if (kind == "") next
        if (mx > MAX[kind]) MAX[kind] = mx
        OV[kind] += ov
        for (i = 2; i <= NF; i++) {
            if ($i ~ /^b[0-9]+=/) {
                split(substr($i, 2), kv, "=")
                H[kind, kv[1]] += kv[2]; N[kind] += kv[2]
            }
        }
    }
    function pct(kind, q,   need, cum, b, v) {
        need = N[kind] * q; if (need < 1) need = 1
        cum = 0
        for (b = 0; b < 64; b++) {
            cum += H[kind, b]
            if (cum >= need) {
                v = 2 ^ (b + 1)
                return v > MAX[kind] ? MAX[kind] : v
            }
        }
        return MAX[kind]
    }
    function row(kind) {
        if (N[kind] == 0) return "-\t-\t-\t-"
        return sprintf("%d\t%.0f\t%.0f\t%d", N[kind], pct(kind, 0.50), pct(kind, 0.99), MAX[kind])
    }
    END { printf "%s\t%d\t%s\n", row("slice"), OV["slice"], row("wait") }
    ' "$1"
}

printf 'program\tbackend\tstatus\tslice_n\tslice_p50_ns\tslice_p99_ns\tslice_max_ns\toverruns\twait_n\twait_p50_ns\twait_p99_ns\twait_max_ns\n' >"$tsv"
skipped=""
count=0
for f in $programs; do
    case "$f" in /*) ;; *) f="$root/$f" ;; esac
    rel=${f#"$root/"}
    if reason=$(why_skip "$f"); then
        skipped="$skipped
- \`$rel\`: $reason"
        continue
    fi
    if [ "$limit" -gt 0 ] && [ "$count" -ge "$limit" ]; then
        break
    fi
    count=$((count + 1))
    rm -rf "${tmp:?}"/run
    mkdir "$tmp/run"

    # --- VM ---
    rc=0
    velo_memcap_measure "$tmp/.rc" "$mem_kb" "$run_s" \
        "cd '$tmp/run' && exec env VELO_SCHEDSTATS=1 '$velo' --quiet '$f' </dev/null" \
        >/dev/null 2>"$tmp/vm.err" || rc=$?
    st=$(run_status "$rc")
    printf '%s\tvm\t%s\t%s\n' "$rel" "$st" "$(summarize "$tmp/vm.err")" >>"$tsv"

    # --- native ---
    st=ok
    sumrow="-	-	-	-	-	-	-	-	-"
    erc=0
    "$velo" --quiet --emit-c "$f" >"$tmp/prog.c" 2>"$tmp/emit.err" || erc=$?
    if [ "$erc" -ne 0 ]; then
        st=declined
    else
        printf '\n' >>"$tmp/prog.c"
        cat "$driver" >>"$tmp/prog.c"
        extra=$("$velo" --link-libs "$f" 2>/dev/null | tr '\n' ' ')
        # Include dirs asked of the program, as parity.sh does (libpq-fe.h lives off
        # the default path; gitea #517).
        extra_inc=$("$velo" --include-flags "$f" 2>/dev/null | tr '\n' ' ')
        if $cc $cflags -I "$root/include" $extra_inc "$tmp/prog.c" \
            $link_libs -lm -lpthread \
            $extra -o "$tmp/prog" 2>"$tmp/cc.err"; then
            rc=0
            velo_memcap_measure "$tmp/.rc" "$mem_kb" "$run_s" \
                "cd '$tmp/run' && exec env VELO_SCHEDSTATS=1 '$tmp/prog' </dev/null" \
                >/dev/null 2>"$tmp/nat.err" || rc=$?
            st=$(run_status "$rc")
            sumrow=$(summarize "$tmp/nat.err")
        else
            st=cc-failed
        fi
    fi
    printf '%s\tnative\t%s\t%s\n' "$rel" "$st" "$sumrow" >>"$tsv"
    rm -f "$tmp/prog.c" "$tmp/prog"
    echo "latency_report: $rel" >&2
done

# ---------------------------------------------------------------------------
# Markdown.
# ---------------------------------------------------------------------------
report_preamble_gather "$build_dir" "$velo" "$out_dir"
title=$(report_title "latency report" "$trial")

human() {
    awk -v n="$1" 'BEGIN {
        if (n == "-") { print "-"; exit }
        if (n >= 1e6) printf "%.1f ms", n / 1e6
        else if (n >= 1e3) printf "%.1f us", n / 1e3
        else printf "%d ns", n }'
}

{
    echo "# $title"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo "| Slice budget | 50 ms (VELO_CONFIG_SLICE_BUDGET_NS) |"
    echo
    echo "Percentiles are log2-bucket upper bounds clamped to the exact max"
    echo "(overstate by under 2x). Slice = one \`run_fn\` call; wait = enqueue to"
    echo "dispatch. A report, not a gate. Probe jitter and the delta column are"
    echo "pass 2. Raw numbers: \`$(basename "$tsv")\`."
    echo
    echo "| Program | Backend | Status | Slice p50 | p99 | max | Over budget | Wait p50 | p99 | max |"
    echo "|---|---|---|---|---|---|---|---|---|---|"
    tail -n +2 "$tsv" | while IFS='	' read -r p b s _n a b99 c ov _wn w w99 wm; do
        printf '| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |\n' \
            "$p" "$b" "$s" "$(human "$a")" "$(human "$b99")" "$(human "$c")" \
            "$ov" "$(human "$w")" "$(human "$w99")" "$(human "$wm")"
    done
    echo
    echo "## Skipped"
    echo
    if [ -n "$skipped" ]; then
        printf '%s\n' "$skipped" | sed '1{/^$/d}'
    else
        echo "(none)"
    fi
    if [ -n "$baseline" ]; then
        case "$baseline" in /*) ;; *) baseline="$root/$baseline" ;; esac
        base_tsv=$(ls "$baseline"/latency-*.tsv 2>/dev/null | grep -v -x -F "$tsv" | sort | tail -1 || true)
        echo
        echo "## Delta vs $(basename "$baseline")"
        echo
        if [ -n "$base_tsv" ]; then
            echo "Baseline: \`$(basename "$base_tsv")\`. Cells are baseline -> current" \
                "in ns (overruns: a count). A report, not a gate."
            echo
            sh "$root/tools/report_delta.sh" tsv "$base_tsv" "$tsv" \
                program,backend slice_p99_ns,slice_max_ns,overruns,wait_p99_ns ||
                echo "(the baseline's schema differs; no delta table)"
        else
            echo "(no latency-*.tsv in $(basename "$baseline"))"
        fi
    fi
} >"$md"

echo "latency_report: wrote $md and $tsv" >&2
