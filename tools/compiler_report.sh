#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/compiler_report.sh -- per-release COMPILER SPEED and GENERATED-CODE
# SIZE report (gitea #390 pass 2, section 1). perf_smoke catches only
# runaways (ceilings ~10x the baseline); this is the ABSOLUTE number, so slow
# creep across releases is visible, and it matters more as passes move into
# velo (#377).
#
# Per program (default: every examples/*.velo), on the Release build:
#   check_ms   wall time of `velo --quiet --why-not-rewind prog.velo`: the
#              front end (load, lex, parse, `@` expansion) plus the recording
#              type check and the scope trace, with NO backend. It is the
#              only check-only verb the CLI has; the trace itself is a few
#              AST walks, small next to the check. Median of --reps runs.
#   emit_ms    wall time of `velo --quiet --emit-c prog.velo` (the same front
#              end + check, plus the C backend; median of --reps runs), so
#              emit_ms - check_ms is the backend's share, roughly.
#   c_lines / c_bytes   size of the emitted C (before the driver is appended)
#   cc_ms      one compile+link of the emitted C with tests/system/
#              codegen_driver.c, the tools/codegen_parity.cflags flags, -O2
#              and the section gc velo --emit-exe links with,
#              run inside the cgroup cage: it INCLUDES the cage's scope
#              startup (~100 ms, load-dependent), a constant offset across
#              releases on one box, so read it as a trend, not an absolute
#   bin_bytes  size of the resulting native binary (unstripped)
# FRONT-END PASSES (gitea #525): when the velo binary has the VELO_CHECK_STATS
# hook, each program's --why-not-rewind run is repeated --reps times with
# VELO_CHECK_STATS=1 and the fastest run's per-phase self times (lex, parse,
# load, each recording-check pass; the verb runs no bytecode compile) go to
# frontend-<stamp>.tsv (program, phase, n, us); the report adds a per-pass
# sum / p50 / p99 table. The first lex of a run includes the lexer's scanner
# setup, so a lex row is not a per-file cost alone.
# A BUDGET, flagged not failed: with --baseline, a front-end total (or, for a
# baseline without the hook, a check_ms total over the common programs) that
# grew more than VELO_COMPILER_REPORT_FE_BUDGET_PCT (default 25) percent is
# printed as a FLAG line, so the next 2x slowdown is seen at release time.
# A program the C backend declines is a row (status `declined`), not an error.
#
# THE CAGE: the FIRST emit of every program runs under the cgroup memory cage
# (tools/memcap.sh) and classifies the outcome; the timed repeats then run
# uncaged (the cage's own scope startup is ~100 ms per call and would drown a
# 20 ms emit), which is safe for --emit-c because the identical, deterministic
# command has just completed inside the cap; the --why-not-rewind repeats run
# that same front end and checker (a strict subset of the emit's work). The
# compile runs under the same cap.
#
# A REPORT, not a gate: no thresholds. --baseline <release-dir> adds a Delta
# section against that directory's newest compiler-*.tsv (tools/
# report_delta.sh tsv mode). Run it on an IDLE box in a Release build; a
# loaded box makes every column meaningless (docs/reports/README.md).
#
# Usage: tools/compiler_report.sh [--build-dir <dir>] [--out <dir>] [--trial]
#                                 [--reps <n>] [--limit <n>]
#                                 [--programs "<f.velo> ..."]
#                                 [--baseline <release-dir>]
#   --build-dir  default build-rel; needs src/velo + libvelo_*.a
#   --out        default docs/reports/<version>
#   --reps       timed emit repeats (default 3, the median is reported)
#   --limit n    only the first n programs (smoke runs)
# Writes <out>/compiler-<stamp>.md and .tsv, and frontend-<stamp>.tsv (always
# written; data rows only when the hook exists). Needs GNU date (%N).
# Exit: 0 report written; 2 usage/environment problem.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/report_preamble.sh"
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"

usage() {
    echo "Usage: $0 [--build-dir <dir>] [--out <dir>] [--trial]" \
        "[--reps <n>] [--limit <n>] [--programs \"<f.velo> ...\"]" \
        "[--baseline <release-dir>]" >&2
    exit 2
}

build_dir=build-rel
out_dir=""
trial=0
reps=3
limit=0
programs=""
baseline=""
while [ $# -gt 0 ]; do
    case "$1" in
    --build-dir) [ $# -ge 2 ] || usage; build_dir=$2; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out_dir=$2; shift 2 ;;
    --trial) trial=1; shift ;;
    --reps) [ $# -ge 2 ] || usage; reps=$2; shift 2 ;;
    --limit) [ $# -ge 2 ] || usage; limit=$2; shift 2 ;;
    --programs) [ $# -ge 2 ] || usage; programs=$2; shift 2 ;;
    --baseline) [ $# -ge 2 ] || usage; baseline=$2; shift 2 ;;
    *) usage ;;
    esac
done
case "$limit$reps" in '' | *[!0-9]*) usage ;; esac
[ "$reps" -ge 1 ] || usage
case "$build_dir" in /*) ;; *) build_dir="$root/$build_dir" ;; esac

velo="$build_dir/src/velo"
[ -x "$velo" ] || {
    echo "compiler_report: no velo binary at $velo (build it first)" >&2
    exit 2
}
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$build_dir/src")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$build_dir/src")
[ -n "$libs" ] || {
    echo "compiler_report: no libvelo_*.a under $build_dir/src" >&2
    exit 2
}
driver="$root/tests/system/codegen_driver.c"
cflags_file="$root/tools/codegen_parity.cflags"
[ -f "$driver" ] && [ -f "$cflags_file" ] || {
    echo "compiler_report: missing codegen driver or cflags" >&2
    exit 2
}
[ "$(date +%N 2>/dev/null)" != N ] && [ -n "$(date +%N 2>/dev/null)" ] || {
    echo "compiler_report: needs GNU date (%N)" >&2
    exit 2
}
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
cc=${CC:-cc}
# The link velo --emit-exe makes: only the sections the program reaches.
case $(uname -s) in
Darwin) gc_flags="-ffunction-sections -fdata-sections -Wl,-dead_strip" ;;
*) gc_flags="-ffunction-sections -fdata-sections -Wl,--gc-sections" ;;
esac

mem_kb=${VELO_COMPILER_REPORT_MEM_KB:-2097152}
run_s=${VELO_COMPILER_REPORT_TIMEOUT_S:-120}
velo_memcap_require_kb "$mem_kb" VELO_COMPILER_REPORT_MEM_KB
velo_memcap_guard_binary "$velo"

version=$("$velo" --version 2>/dev/null | awk '{print $NF}')
[ -n "$version" ] || { echo "compiler_report: no version from velo" >&2; exit 2; }
[ -n "$out_dir" ] || out_dir="$root/docs/reports/$version"
case "$out_dir" in /*) ;; *) out_dir="$root/$out_dir" ;; esac
mkdir -p "$out_dir"
stamp=$(date -u +'%Y%m%dT%H%M%SZ')
md="$out_dir/compiler-$stamp.md"
tsv="$out_dir/compiler-$stamp.tsv"
fetsv="$out_dir/frontend-$stamp.tsv"
fe_budget=${VELO_COMPILER_REPORT_FE_BUDGET_PCT:-25}
case "$fe_budget" in '' | *[!0-9]*) usage ;; esac

if [ -z "$programs" ]; then
    programs=$(ls "$root"/examples/*.velo 2>/dev/null)
fi

tmp=$(mktemp -d "$VELO_SCRATCH/velo_compreport_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

now_ms() { # GNU date: epoch milliseconds
    _ns=$(date +%s%N)
    echo $((_ns / 1000000))
}

# median_ms <flag> <program>: the median wall ms of $reps runs of velo.
# A first run that exits nonzero (the verb does not exist in an older velo, or
# the program does not check) reads "-": a failed run's time is not a time.
median_ms() {
    : >"$tmp/times"
    _i=0
    while [ "$_i" -lt "$reps" ]; do
        _t0=$(now_ms)
        _rc=0
        "$velo" --quiet "$1" "$2" </dev/null >/dev/null 2>&1 || _rc=$?
        _t1=$(now_ms)
        if [ "$_rc" -ne 0 ]; then
            echo -
            return 0
        fi
        echo $((_t1 - _t0)) >>"$tmp/times"
        _i=$((_i + 1))
    done
    sort -n "$tmp/times" | awk '{a[NR] = $1} END {print a[int((NR + 1) / 2)]}'
}

# fe_stats <program> <rel>: the VELO_CHECK_STATS phase lines of the fastest
# of $reps --why-not-rewind runs, appended to $fetsv as (program, phase, n,
# us). Nothing for a velo without the hook (no lines) or a failing run.
fe_stats() {
    _best=""
    _i=0
    while [ "$_i" -lt "$reps" ]; do
        _i=$((_i + 1))
        VELO_CHECK_STATS=1 "$velo" --quiet --why-not-rewind "$1" \
            </dev/null >/dev/null 2>"$tmp/fe.err" || return 0
        _tot=$(awk '$1 == "VELO_CHECK_STATS" && $2 == "phase=total" {
                sub(/^ns=/, "", $4); print $4 }' "$tmp/fe.err")
        [ -n "$_tot" ] || return 0
        if [ -z "$_best" ] || [ "$_tot" -lt "$_best" ]; then
            _best=$_tot
            cp "$tmp/fe.err" "$tmp/fe.best"
        fi
    done
    awk -v p="$2" '$1 == "VELO_CHECK_STATS" {
            ph = $2; n = $3; ns = $4
            sub(/^phase=/, "", ph); sub(/^n=/, "", n); sub(/^ns=/, "", ns)
            printf "%s\t%s\t%s\t%.1f\n", p, ph, n, ns / 1000.0
        }' "$tmp/fe.best" >>"$fetsv"
}

printf 'program\tphase\tn\tus\n' >"$fetsv"
printf 'program\tstatus\tcheck_ms\temit_ms\tc_lines\tc_bytes\tcc_ms\tbin_bytes\n' >"$tsv"
count=0
for f in $programs; do
    [ -f "$f" ] || { echo "compiler_report: no such program $f" >&2; exit 2; }
    if [ "$limit" -gt 0 ] && [ "$count" -ge "$limit" ]; then
        break
    fi
    count=$((count + 1))
    case "$f" in "$root"/*) rel=${f#"$root"/} ;; *) rel=$f ;; esac
    rm -f "$tmp/prog.c" "$tmp/prog"

    # Classifying emit, inside the cage.
    erc=0
    velo_memcap_run_capped "$tmp/.rc" "$mem_kb" "$run_s" \
        "exec '$velo' --quiet --emit-c '$f' </dev/null" \
        >"$tmp/prog.c" 2>"$tmp/emit.err" || erc=$?
    if [ "$erc" -ge 124 ]; then
        printf '%s\temitter-died\t-\t-\t-\t-\t-\t-\n' "$rel" >>"$tsv"
        echo "compiler_report: $rel (emitter died, exit $erc)" >&2
        continue
    elif [ "$erc" -ne 0 ]; then
        printf '%s\tdeclined\t-\t-\t-\t-\t-\t-\n' "$rel" >>"$tsv"
        echo "compiler_report: $rel (declined)" >&2
        continue
    fi
    c_lines=$(wc -l <"$tmp/prog.c" | tr -d ' ')
    c_bytes=$(wc -c <"$tmp/prog.c" | tr -d ' ')

    # Timed repeats, uncaged (see the header), median reported.
    emit_ms=$(median_ms --emit-c "$f")
    check_ms=$(median_ms --why-not-rewind "$f")
    [ "$check_ms" = - ] || fe_stats "$f" "$rel"

    # Compile + link, caged.
    printf '\n' >>"$tmp/prog.c"
    cat "$driver" >>"$tmp/prog.c"
    extra=$("$velo" --link-libs "$f" 2>/dev/null | tr '\n' ' ')
    # The program's own header search path (an @extern's include=, e.g.
    # libpq-fe.h), as parity.sh and the memory/latency reports pass it.
    extra_inc=$("$velo" --include-flags "$f" 2>/dev/null | tr '\n' ' ')
    t0=$(now_ms)
    crc=0
    velo_memcap_run_capped "$tmp/.rc" "$mem_kb" "$run_s" \
        "exec $cc $cflags -O2 $gc_flags -I '$root/include' $extra_inc '$tmp/prog.c' $link_libs -lm -lpthread $extra -o '$tmp/prog'" \
        >/dev/null 2>"$tmp/cc.err" || crc=$?
    t1=$(now_ms)
    if [ "$crc" -ne 0 ]; then
        printf '%s\tcc-failed\t%s\t%s\t%s\t%s\t-\t-\n' "$rel" "$check_ms" "$emit_ms" \
            "$c_lines" "$c_bytes" >>"$tsv"
    else
        bin_bytes=$(wc -c <"$tmp/prog" | tr -d ' ')
        printf '%s\tok\t%s\t%s\t%s\t%s\t%s\t%s\n' "$rel" "$check_ms" "$emit_ms" "$c_lines" \
            "$c_bytes" "$((t1 - t0))" "$bin_bytes" >>"$tsv"
    fi
    echo "compiler_report: $rel" >&2
done

report_preamble_gather "$build_dir" "$velo" "$out_dir"
title=$(report_title "compiler speed and generated-code size report" "$trial")
{
    echo "# $title"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo "| Timed emit repeats | $reps (median) |"
    echo "| C compile | $cc, tools/codegen_parity.cflags + -O2, compile+link |"
    echo
    echo "check_ms is the front end plus the recording check (\`--why-not-rewind\`," \
        "no backend); emit_ms adds the C backend; cc_ms is one" \
        "caged compile+link of the emitted C plus the codegen driver (it" \
        "includes the cage's ~100 ms scope startup). A report," \
        "not a gate. Raw numbers: \`$(basename "$tsv")\`."
    echo
    awk -F'\t' '
        NR == 1 { next }
        $2 == "ok" { ok++; k += $3; e += $4; l += $5; b += $6; c += $7; s += $8 }
        $2 == "declined" { d++ }
        $2 != "ok" && $2 != "declined" { o++ }
        END {
            printf "Totals over %d compiled program(s): check %d ms, emit %d ms, C %d lines / %d bytes, cc %d ms, binaries %d bytes. %d declined, %d other non-ok.\n",
                ok, k, e, l, b, c, s, d, o
        }' "$tsv"
    echo
    echo "| Program | Status | Check ms | Emit ms | C lines | C bytes | cc ms | Binary bytes |"
    echo "|---|---|---|---|---|---|---|---|"
    tail -n +2 "$tsv" | while IFS='	' read -r p s k e l b c bb; do
        printf '| %s | %s | %s | %s | %s | %s | %s | %s |\n' "$p" "$s" "$k" "$e" "$l" "$b" "$c" "$bb"
    done
    if [ "$(wc -l <"$fetsv")" -gt 1 ]; then
        echo
        echo "## Front-end time per pass"
        echo
        echo "Self time of each front-end phase (\`VELO_CHECK_STATS=1\`, the" \
            "fastest of $reps \`--why-not-rewind\` runs per program), in us," \
            "over the programs that checked; a nested phase (a macro's" \
            "sub-check, an f-string's sub-lex) is counted in its own row, never" \
            "twice. Raw numbers: \`$(basename "$fetsv")\`."
        echo
        echo "| Pass | Programs | Sum us | p50 us | p99 us |"
        echo "|---|---|---|---|---|"
        # Per phase, in first-seen order (total last): sum and nearest-rank
        # p50/p99.
        tail -n +2 "$fetsv" | awk -F'\t' '
            !($2 in seen) && $2 != "total" { seen[$2] = 1; order[++np] = $2 }
            { k = $2; c[k]++; v[k, c[k]] = $4 + 0; s[k] += $4 }
            END {
                order[++np] = "total" # always the last row
                for (i = 1; i <= np; i++) {
                    k = order[i]; n = c[k]
                    for (a = 1; a <= n; a++) w[a] = v[k, a]
                    for (a = 2; a <= n; a++) {
                        x = w[a]
                        for (b = a - 1; b >= 1 && w[b] > x; b--) w[b + 1] = w[b]
                        w[b + 1] = x
                    }
                    r50 = int(0.50 * n + 0.999999); if (r50 < 1) r50 = 1
                    r99 = int(0.99 * n + 0.999999); if (r99 < 1) r99 = 1
                    printf "| %s | %d | %.1f | %.1f | %.1f |\n", k, n, s[k], w[r50], w[r99]
                }
            }'
    fi
    if [ -n "$baseline" ]; then
        case "$baseline" in /*) ;; *) baseline="$root/$baseline" ;; esac
        # The budget (gitea #525): a FLAG, never a failure.
        base_fe=$(ls "$baseline"/frontend-*.tsv 2>/dev/null | grep -v -x -F "$fetsv" | sort | tail -1 || true)
        base_ck=$(ls "$baseline"/compiler-*.tsv 2>/dev/null | grep -v -x -F "$tsv" | sort | tail -1 || true)
        echo
        echo "## Front-end budget vs $(basename "$baseline")"
        echo
        # fe_growth <label> <base-tsv> <cur-tsv> <awk-filter> <value-col>:
        # totals over the programs present in BOTH, and the verdict line.
        fe_growth() {
            awk -F'\t' -v label="$1" -v pct="$fe_budget" -v col="$5" '
                FNR == 1 { f++; next }
                '"$4"' {
                    if ($(col) == "-") next
                    if (f == 1) base[$1] = $(col) + 0
                    else cur[$1] = $(col) + 0
                }
                END {
                    for (p in cur) if (p in base) { b += base[p]; c += cur[p]; n++ }
                    if (n == 0 || b <= 0) {
                        printf "%s: no common programs with a baseline value; no budget verdict.\n", label
                        exit 0
                    }
                    g = (c - b) * 100.0 / b
                    if (g > pct)
                        printf "**FLAG: %s grew %+.1f%% vs the baseline (%.1f -> %.1f over %d programs; budget %d%%).** A flag, not a failure.\n", label, g, b, c, n, pct
                    else
                        printf "%s: %+.1f%% vs the baseline (%.1f -> %.1f over %d programs), within the %d%% budget.\n", label, g, b, c, n, pct
                }' "$2" "$3"
        }
        if [ -n "$base_fe" ] && [ "$(wc -l <"$fetsv")" -gt 1 ]; then
            fe_growth "front-end total (us)" "$base_fe" "$fetsv" '$2 == "total"' 4
        elif [ -n "$base_ck" ]; then
            fe_growth "check_ms total" "$base_ck" "$tsv" '$2 == "ok"' 3
        else
            echo "(no frontend-*.tsv or compiler-*.tsv in $(basename "$baseline"); no budget verdict)"
        fi
        base_tsv=$(ls "$baseline"/compiler-*.tsv 2>/dev/null | grep -v -x -F "$tsv" | sort | tail -1 || true)
        echo
        echo "## Delta vs $(basename "$baseline")"
        echo
        if [ -n "$base_tsv" ]; then
            echo "Baseline: \`$(basename "$base_tsv")\`. Cells are baseline ->" \
                "current. A report, not a gate."
            echo
            sh "$root/tools/report_delta.sh" tsv "$base_tsv" "$tsv" \
                program check_ms,emit_ms,c_bytes,cc_ms,bin_bytes ||
                echo "(the baseline's schema differs; no delta table)"
        else
            echo "(no compiler-*.tsv in $(basename "$baseline"))"
        fi
    fi
} >"$md"

echo "compiler_report: wrote $md and $tsv" >&2
exit 0
