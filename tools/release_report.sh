#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/release_report.sh -- THE PER-RELEASE REPORT DRIVER (gitea #390 pass 1).
#
# Runs every per-release reporter with ONE shared preamble
# (tools/report_preamble.sh) and writes one combined report,
# docs/reports/<version>/report.md: a top-line summary table, then a section
# per reporter. Each reporter keeps writing its own full output beside the
# report (bench in <out>/bench/, memory/latency as <out>/<name>-<stamp>.md +
# .tsv, the decline census as <out>/declines.md), and the section embeds it
# (its title and the SHARED preamble rows stripped, headings demoted two levels
# outside code fences only, any reporter-specific preamble rows re-emitted as
# a small table) and links the file.
#
# A REPORT DRIVER, NOT A GATE: no thresholds, nothing fails on a number. It
# fails only when a reporter itself fails to run (exit 1, the other sections
# are still written and the failed one says so).
#
# Reporters (names for --only / --skip):
#   bench     tools/bench_report.sh     bench_* binaries (needs a build with
#                                       -DVELO_BUILD_BENCH=ON)
#   memory    tools/memory_report.sh    peak RSS + arena/pool high-water (#388)
#   latency   tools/latency_report.sh   slice length / ready-queue wait (#389)
#   declines  tools/decline_census.sh   how native the language is: native vs
#                                       declined programs by rule (#326)
#   compiler  tools/compiler_report.sh  check/emit time, generated-C size, C
#                                       compile time, binary size (#390 s.1)
#   static    tools/static_report.sh    Opaque census, rewind eligibility, VM
#                                       tag-read sites, velo-written passes
#                                       (#390 s.2; the census sweep takes
#                                       minutes, --no-census skips it)
#   binsize   tools/check_bin_size.sh   a trivial program's loadable bytes
#                                       against tools/bin_size_allow.txt for
#                                       this build's type (#526; the ladder
#                                       checks only the Debug row)
# NOT YET (listed in #390): throughput, server, correctness health, footprint,
# test-suite health.
#
# DELTA: the summary's "Delta vs previous" column says what each section
# compares against. --baseline <release-dir> (default: the highest earlier
# docs/reports/<version>) is handed to bench (raw-output line pairing,
# tools/report_delta.sh text), latency / compiler / static (their newest
# .tsv, report_delta.sh tsv); memory reads the previous release's newest
# memory-*.tsv itself unless --baseline is given; declines diffs against the
# checked-in docs/reports/declines-baseline.json (inside the census output).
# A section whose baseline has no matching file says so in its Delta heading;
# nothing fails on it. THE 0.1.0 BASELINE is produced, not fabricated: see
# docs/reports/README.md "Producing a baseline from an old release".
#
# Usage: tools/release_report.sh [--build-dir <dir>] [--out <dir>] [--trial]
#                                [--only <name>]... [--skip <name>]...
#                                [--max-load <n>] [--programs "<f.velo> ..."]
#                                [--baseline <release-dir>] [--no-census]
#                                [--static-corpus <repo-root>] [--cpus <list>]
#   --cpus       pin the bench section's binaries: handed to
#                tools/bench_report.sh --cpus (env VELO_BENCH_CPUS also works)
#   --baseline   the release directory every Delta compares against (default
#                the highest earlier docs/reports/<version>)
#   --no-census  the static section skips the Opaque census sweep
#   --static-corpus  the static section counts/sweeps another tree (the
#                self-test's miniature)
#   --build-dir  default build-rel (a Release build; -DVELO_BUILD_BENCH=ON for
#                the bench section)
#   --out        default docs/reports/<version>. REQUIRED with --trial, and a
#                trial report may not go under docs/reports/.
#   --trial      run on a box that is not idle: the title says TRIAL RUN. A
#                trial report is a scratch artefact, never checked in.
#   --only/--skip  select reporters (repeatable); --only wins over --skip
#   --max-load   1-minute load average above which the box is not idle
#                (default 2.0; env VELO_RELEASE_REPORT_MAX_LOAD). Over it
#                WITHOUT --trial the driver REFUSES (exit 3); with --trial it
#                runs and stamps the report LOADED.
#   --programs   an explicit program list for the memory, latency and compiler
#                sections (a smoke run); bench, declines and static ignore it
# Exit: 0 report written; 1 a reporter failed to run; 2 usage/environment;
# 3 refused, the box is loaded and --trial was not given.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$root/tools/report_preamble.sh"
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"

all_reporters="bench memory latency declines compiler static binsize"

usage() {
    echo "Usage: $0 [--build-dir <dir>] [--out <dir>] [--trial]" \
        "[--only <name>]... [--skip <name>]... [--max-load <n>]" \
        "[--programs \"<f.velo> ...\"] [--baseline <release-dir>]" \
        "[--no-census] [--static-corpus <repo-root>] [--cpus <list>]" >&2
    echo "  reporters: $all_reporters" >&2
    exit 2
}

build_dir=build-rel
out_dir=""
trial=0
only=""
skip=""
programs=""
baseline=""
no_census=0
static_corpus=""
cpus=${VELO_BENCH_CPUS:-}
max_load=${VELO_RELEASE_REPORT_MAX_LOAD:-2.0}

valid_name() {
    case " $all_reporters " in *" $1 "*) return 0 ;; esac
    echo "release_report: unknown reporter '$1' (one of: $all_reporters)" >&2
    exit 2
}

while [ $# -gt 0 ]; do
    case $1 in
    --build-dir) [ $# -ge 2 ] || usage; build_dir=$2; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out_dir=$2; shift 2 ;;
    --trial) trial=1; shift ;;
    --only) [ $# -ge 2 ] || usage; valid_name "$2"; only="$only $2"; shift 2 ;;
    --skip) [ $# -ge 2 ] || usage; valid_name "$2"; skip="$skip $2"; shift 2 ;;
    --max-load) [ $# -ge 2 ] || usage; max_load=$2; shift 2 ;;
    --programs) [ $# -ge 2 ] || usage; programs=$2; shift 2 ;;
    --baseline) [ $# -ge 2 ] || usage; baseline=$2; shift 2 ;;
    --no-census) no_census=1; shift ;;
    --static-corpus) [ $# -ge 2 ] || usage; static_corpus=$2; shift 2 ;;
    --cpus) [ $# -ge 2 ] || usage; cpus=$2; shift 2 ;;
    *) usage ;;
    esac
done
case $cpus in
*[!0-9,-]* | [,-]* | *[,-])
    echo "release_report: --cpus / VELO_BENCH_CPUS must be a CPU list" \
        "(digits, ',' and '-', e.g. 2,4): '$cpus'" >&2
    exit 2
    ;;
esac
case $max_load in '' | *[!0-9.]*) usage ;; esac

selected() { # selected <name>
    if [ -n "$only" ]; then
        case " $only " in *" $1 "*) return 0 ;; *) return 1 ;; esac
    fi
    case " $skip " in *" $1 "*) return 1 ;; esac
    return 0
}

case $build_dir in /*) ;; *) build_dir=$root/$build_dir ;; esac
velo=$build_dir/src/velo
if [ ! -x "$velo" ]; then
    echo "release_report: no velo binary at $velo -- build it first" \
        "(cmake -B $build_dir -DCMAKE_BUILD_TYPE=Release" \
        "-DVELO_BUILD_BENCH=ON && cmake --build $build_dir)" >&2
    exit 2
fi
version=$("$velo" --version 2>/dev/null | awk '{print $NF}')
[ -n "$version" ] || { echo "release_report: no version from $velo" >&2; exit 2; }

if [ -z "$out_dir" ]; then
    if [ "$trial" -eq 1 ]; then
        echo "release_report: --trial needs an explicit --out in a scratch" \
            "directory (a trial report never goes under docs/reports/)" >&2
        exit 2
    fi
    out_dir=$root/docs/reports/$version
fi
case $out_dir in /*) ;; *) out_dir=$root/$out_dir ;; esac
if [ "$trial" -eq 1 ]; then
    case $out_dir in
    "$root"/docs/reports | "$root"/docs/reports/*)
        echo "release_report: a --trial report may not be written under" \
            "docs/reports/ ($out_dir)" >&2
        exit 2
        ;;
    esac
fi

report_preamble_gather "$build_dir" "$velo" "$out_dir"

# THE IDLE-BOX RULE (docs/reports/README.md): numbers from a loaded box are not
# comparable release to release.
loaded=0
if [ "$rp_loadavg" = unknown ] || report_load_over "$max_load"; then
    loaded=1
    if [ "$trial" -eq 0 ]; then
        echo "release_report: REFUSING -- the 1-minute load average is" \
            "${rp_loadavg%% *} (above $max_load, or unreadable), so this box is" \
            "not known to be idle." \
            "Wait for it to settle, or pass --trial for a sanity run" \
            "(never checked in); --max-load / VELO_RELEASE_REPORT_MAX_LOAD" \
            "moves the threshold." >&2
        exit 3
    fi
    echo "release_report: WARNING -- load ${rp_loadavg%% *} is above" \
        "$max_load; the report is stamped LOADED" >&2
fi

mkdir -p "$out_dir"
stamp=$(date -u +'%Y%m%dT%H%M%SZ')
tmp=$(mktemp -d "$VELO_SCRATCH/velo_release_report_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

trial_flag=""
[ "$trial" -eq 0 ] || trial_flag=--trial

summary="$tmp/summary.tsv" # name, status, delta, seconds, output
: >"$summary"
sections="$tmp/sections.md"
: >"$sections"
any_failed=0

# Embedding: report_embed_md (tools/report_preamble.sh) against the shared
# preamble's field names, so a reporter's OWN preamble rows survive.
report_preamble_fields >"$tmp/shared-fields"
embed() {
    report_embed_md "$1" "$tmp/shared-fields"
}

# run_section <name> <delta-note> <md-file-or-""> <cmd...>
# The command runs with stderr appended to the section log; its exit status
# decides the section status, never its numbers.
run_section() {
    name=$1
    delta=$2
    mdfile=$3
    shift 3
    t0=$(date +%s)
    rc=0
    echo "release_report: running $name" >&2
    "$@" >"$tmp/$name.out" 2>"$tmp/$name.err" || rc=$?
    t1=$(date +%s)
    secs=$((t1 - t0))
    cat "$tmp/$name.err" >&2
    if [ "$rc" -eq 0 ]; then
        status=ok
    else
        status="FAILED (exit $rc)"
        any_failed=1
    fi
    {
        echo
        echo "## $name"
        echo
        echo "Status: $status, ${secs}s."
        echo
    } >>"$sections"
    produced=""
    if [ "$name" = declines ]; then
        cp "$tmp/declines.out" "$out_dir/declines-$stamp.md"
        produced="declines-$stamp.md"
        embed_src="$out_dir/$produced"
    elif [ -n "$mdfile" ] && [ "$rc" -eq 0 ]; then
        produced=$(cd "$out_dir" && ls -t $mdfile 2>/dev/null | head -1 || true)
        embed_src="$out_dir/$produced"
    fi
    if [ "$rc" -ne 0 ]; then
        {
            echo "The reporter failed to run; its stderr:"
            echo
            echo '```'
            tail -n 20 "$tmp/$name.err"
            echo '```'
        } >>"$sections"
    fi
    if [ -n "$produced" ] && [ -f "$embed_src" ]; then
        echo "Full output: [\`$produced\`]($produced)" >>"$sections"
        echo >>"$sections"
        if [ "$name" = declines ]; then
            # The census output has no preamble table: embed it whole.
            awk '/^(```|~~~)/ { f = !f } !f && /^#/ { print "##" $0; next } { print }' \
                "$embed_src" >>"$sections"
        else
            embed "$embed_src" >>"$sections"
        fi
    fi
    printf '%s\t%s\t%s\t%s\t%s\n' "$name" "$status" "$delta" "$secs" \
        "${produced:--}" >>"$summary"
}

prev_ver=""
for d in $(ls -d "$root"/docs/reports/*/ 2>/dev/null | sed 's|/$||' | sort -V); do
    v=$(basename "$d")
    [ "$v" = "$version" ] && continue
    first=$(printf '%s\n%s\n' "$v" "$version" | sort -V | head -1)
    [ "$first" = "$v" ] && prev_ver=$v
done
prev_note="${prev_ver:-no earlier release}"
# The baseline every Delta compares against: --baseline, else the previous
# release's directory under docs/reports/.
base_arg=""
base_note="$prev_note"
if [ -n "$baseline" ]; then
    case $baseline in /*) ;; *) baseline=$root/$baseline ;; esac
    base_arg=$baseline
    base_note=$(basename "$baseline")
elif [ -n "$prev_ver" ]; then
    base_arg=$root/docs/reports/$prev_ver
fi

# The baseline as reporter arguments (empty when there is none). A path with
# spaces is not supported (release directories never have any).
bl_arg=""
[ -z "$base_arg" ] || bl_arg="--baseline $base_arg"
mem_bl_arg=""
mem_note=$prev_note
if [ -n "$baseline" ]; then
    mem_bl_arg="--baseline $base_arg"
    mem_note=$base_note
fi

# shellcheck disable=SC2086 # $bl_arg / $trial_flag / $programs are word lists
if selected bench; then
    run_section bench "raw-output line pairing vs $base_note" "bench/report.md" \
        sh "$root/tools/bench_report.sh" --build-dir "$build_dir" \
        --out "$out_dir/bench" $trial_flag $bl_arg ${cpus:+--cpus "$cpus"}
fi
if selected memory; then
    # shellcheck disable=SC2086
    run_section memory "per-program KB vs $mem_note" "memory-*.md" \
        sh "$root/tools/memory_report.sh" --build-dir "$build_dir" \
        --out "$out_dir" $trial_flag $mem_bl_arg $programs
fi
if selected latency; then
    # shellcheck disable=SC2086
    if [ -n "$programs" ]; then
        run_section latency "tsv vs $base_note" "latency-*.md" \
            sh "$root/tools/latency_report.sh" --build-dir "$build_dir" \
            --out "$out_dir" $trial_flag $bl_arg --programs "$programs"
    else
        run_section latency "tsv vs $base_note" "latency-*.md" \
            sh "$root/tools/latency_report.sh" --build-dir "$build_dir" \
            --out "$out_dir" $trial_flag $bl_arg
    fi
fi
if selected declines; then
    run_section declines "vs docs/reports/declines-baseline.json" "" \
        sh "$root/tools/decline_census.sh" "$velo" "$root"
fi
if selected compiler; then
    # shellcheck disable=SC2086
    if [ -n "$programs" ]; then
        run_section compiler "tsv vs $base_note" "compiler-*.md" \
            sh "$root/tools/compiler_report.sh" --build-dir "$build_dir" \
            --out "$out_dir" $trial_flag $bl_arg --programs "$programs"
    else
        run_section compiler "tsv vs $base_note" "compiler-*.md" \
            sh "$root/tools/compiler_report.sh" --build-dir "$build_dir" \
            --out "$out_dir" $trial_flag $bl_arg
    fi
fi
if selected static; then
    static_args=""
    [ "$no_census" -eq 0 ] || static_args="--no-census"
    [ -z "$static_corpus" ] || static_args="$static_args --corpus-root $static_corpus"
    # shellcheck disable=SC2086
    run_section static "tsv vs $base_note" "static-*.md" \
        sh "$root/tools/static_report.sh" --build-dir "$build_dir" \
        --out "$out_dir" $trial_flag $bl_arg $static_args
fi

if selected binsize; then
    btype=$(sed -n 's/^CMAKE_BUILD_TYPE:[A-Z]*=//p' "$build_dir/CMakeCache.txt" \
        2>/dev/null || true)
    # The gate's lines land in binsize-<stamp>.md under a verdict row. A skip
    # (77: no row for this build type, another platform) is not a failure,
    # and the row says nothing was measured.
    bin_size_section() {
        bs_rc=0
        sh "$root/tools/check_bin_size.sh" "$velo" "$root" "$btype" \
            >"$tmp/binsize.gate" 2>&1 || bs_rc=$?
        case $bs_rc in
        0) bs_verdict="within the ceiling" ;;
        77) bs_verdict="skipped, nothing measured" ;;
        *) bs_verdict="FAILED (exit $bs_rc)" ;;
        esac
        {
            echo "| Field | Value |"
            echo "|---|---|"
            echo "| binsize verdict | $bs_verdict |"
            echo
            echo '```'
            cat "$tmp/binsize.gate"
            echo '```'
        } >"$out_dir/binsize-$stamp.md"
        if [ "$bs_rc" -ne 0 ] && [ "$bs_rc" -ne 77 ]; then
            cat "$tmp/binsize.gate" >&2
            return "$bs_rc"
        fi
    }
    run_section binsize "ceiling in tools/bin_size_allow.txt" "binsize-*.md" \
        bin_size_section
fi

# --- write report.md --------------------------------------------------------

report=$out_dir/report.md
title=$(report_title "release report" "$trial")
[ "$loaded" -eq 0 ] || title="$title [LOADED: load ${rp_loadavg%% *} > $max_load]"
{
    echo "# $title"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo "| Previous release | $prev_note |"
    echo "| Idle-box threshold (1m load) | $max_load |"
    echo
    echo "## Summary"
    echo
    echo "| Section | Status | Delta vs previous | Seconds | Output |"
    echo "|---|---|---|---|---|"
    while IFS='	' read -r n s dl sec o; do
        printf '| %s | %s | %s | %s | %s |\n' "$n" "$s" "$dl" "$sec" "$o"
    done <"$summary"
    echo
    echo "A report, not a gate: nothing here is a threshold. Not yet covered" \
        "(gitea #390): throughput, server, correctness health, footprint," \
        "test-suite health."
    cat "$sections"
    echo
    echo "## How to reproduce"
    echo
    echo '```sh'
    echo "cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON"
    echo "cmake --build build-rel -j8"
    echo "tools/release_report.sh --build-dir build-rel${cpus:+ --cpus $cpus}"
    echo '```'
} >"$report"

# Everything a release writes lands under docs/, so spdx_headers holds each
# report to the docs license. bench_report stamps its own (it is run alone into
# docs/reports); the other reporters do not, so the driver stamps every report
# it finds, once. Baselines read .tsv and raw .txt only.
find "$out_dir" -type f -name '*.md' | while IFS= read -r md; do
    head -n 5 "$md" | grep -q '^<!-- SPDX-License-Identifier: ' && continue
    {
        echo "<!-- SPDX-License-Identifier: CC-BY-4.0 -->"
        echo "<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->"
        cat "$md"
    } >"$md.tmp" && mv "$md.tmp" "$md" || exit 2
done

echo "release_report: wrote $report" >&2
[ "$any_failed" -eq 0 ] || {
    echo "release_report: at least one reporter failed to run -- see $report" >&2
    exit 1
}
exit 0
