#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The AUTOMATIC BENCHMARK-REPORT TOOL (gitea #189 prep). Gathers the
# environment preamble the issue asks for (timestamp, CPU, memory/cache,
# Velo version, OS, compiler, libc linkage, git hash, load average), runs
# every `bench_*` binary in a build directory, and writes one report.md
# under a per-release directory (docs/reports/<version>/ by default) with
# the raw output of each bench rendered verbatim — no number massaging, no
# threshold, no pass/fail: this tool REPORTS, tools/bench_lang_gate.sh (a
# different tool, gated into the ladder) is what GATES the exit status of
# bench_lang_eval's embedded programs.
#
# WHY A SEPARATE TOOL FROM bench_lang_gate.sh: that ctest case runs INSIDE a
# parallel ctest, on purpose, and its own header says plainly "do not read a
# number out of this gate's log and believe it" — the numbers are contended.
# This tool is a BY-HAND, IDLE-BOX tool (like tools/perf_smoke.sh's own
# "trustworthy numbers are still a by-hand run on an idle box" note): it
# never runs as part of the ladder and asserts nothing.
#
# Usage: tools/bench_report.sh [--build-dir <dir>] [--out <dir>] [--trial]
#                              [--baseline <release-dir>] [--cpus <list>]
#   --build-dir <dir>  Build directory to run bench_* binaries from.
#                      Default: build-rel (a Release, -DVELO_BUILD_BENCH=ON
#                      configure — see docs/reports/README.md). Relative to
#                      the repo root unless absolute.
#   --out <dir>        Where to write the report. Default:
#                      docs/reports/<version>, <version> read from
#                      `<build-dir>/src/velo --version`. Relative to the
#                      repo root unless absolute.
#   --trial            Stamp the report's title "TRIAL RUN (box not idle:
#                      load N)". The user's own release report MUST be
#                      produced WITHOUT --trial, on an idle box — see
#                      docs/reports/README.md. This flag does not check
#                      idleness; it only labels the output honestly.
#   --baseline <dir>   A previous release's directory (docs/reports/0.1.0):
#                      adds a "Delta vs <dir>" section comparing each bench's
#                      raw output to <dir>/raw/ or <dir>/bench/raw/ through
#                      tools/report_delta.sh text mode (a line-shape
#                      heuristic; the raw files are the source of truth).
#                      A bench whose `bench method:` line differs from the
#                      baseline's (none = method 1) is named, not compared
#                      (docs/bench-method.md).
#   --cpus <list>      Run each bench binary under `taskset -c <list>` (a
#                      CPU list: digits, `,` and `-`; env VELO_BENCH_CPUS
#                      sets the default, empty = unpinned). Measured
#                      2026-11-15 on the 16-core desktop: unpinned rows
#                      spread 9% median run to run (41 of 92 over 10%),
#                      pinned 1-2%. Give at least two CPUs on distinct
#                      physical cores: bench_collections' spsc cross-thread
#                      row pinned to a single CPU read 2900 ns instead of 6.
#                      A threaded BLAS sizes its pool from the mask, so an
#                      accel build's tensor rows run with as many threads as
#                      the list holds. The benches that sweep their own
#                      thread or scheduler counts (k_bench_unpinned below)
#                      stay unpinned. The list is a preamble row and part of
#                      the reproduce block, and a Delta against a baseline
#                      pinned differently (no row = unpinned) says it
#                      compares unlike runs. Refused on macOS, which cannot
#                      pin a thread to a CPU: there every bench runs through
#                      tools/macos_qos (the build's macos_qos, or
#                      VELO_MACOS_QOS) as a foreground task when it is built.
#                      Measured 2026-11-20 on the M6 mini, 10 idle runs each,
#                      interleaved: bench_lang_eval's rows spread 5.5% median
#                      CV unwrapped (max 35%), 3.3% wrapped (max 17%); its
#                      in-process VM rows 4.8% -> 2.7% (max 5.7%). The
#                      programs a bench spawns do not inherit the role.
#
# The progress lines go to stderr and to a log under
# $VELO_SCRATCH/bench_report/, outside the tree. A release report needs a clean
# tree: redirect nothing into the checkout (the Git hash row names the paths
# that made it DIRTY, and the run warns before the benches start).
#
# Exit codes: 0 report written; 1 a bench binary the report needed is
# missing or a bench run failed (reported LOUDLY, matching the memcap
# doctrine below — a missing binary must never read as "0 benchmarks, all
# green"); 2 a usage/environment problem (bad flag, no velo binary to read
# the version from, no memcap declaration possible).
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

# THE MEMORY CAGE, mandatory per CLAUDE.md's memory-bullet doctrine: every
# binary this tool runs is velo_lang-linked (bench_lang_eval compiles and
# RUNS generated C, on top of running the VM over the same programs — the
# exact "runs generated or known-broken code" class the cage rules exist
# for), so a runaway there is the recorded 2026-08-14 OOM class, and
# `timeout` alone bounds time, not memory. See tools/memcap.sh's own header
# for the full argument; velo_memcap_run_capped REFUSES an undeclared
# caller, so this sourcing + guard call is not optional bookkeeping.
. "$root/tools/memcap.sh"
. "$root/tools/report_preamble.sh"
# The rc scratch file goes on the scratch root, never /tmp (tmpfs = RAM).
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"

usage() {
    echo "Usage: $0 [--build-dir <dir>] [--out <dir>] [--trial]" \
        "[--baseline <release-dir>] [--cpus <list>]" >&2
    exit 2
}

build_dir="build-rel"
out_dir=""
trial=0
baseline=""
cpus=${VELO_BENCH_CPUS:-}

# Benches that spawn a sweep of threads or schedulers (1..16 schedulers or
# writers, `velo --cores N`): a fixed two-CPU mask would measure the mask, so
# --cpus leaves them alone.
k_bench_unpinned="bench_multicore bench_ptrie_writers bench_ptrie_attempts bench_shared_coll"
# Spike benches that take their sizes as arguments and are driven by their own
# gate (tools/bench_ptrie_append_gate.sh); with no arguments they print a
# usage line and exit 2, so the report names them instead of running them.
k_bench_needs_args="bench_ptrie_append_on bench_ptrie_append_off"

while [ $# -gt 0 ]; do
    case "$1" in
    --build-dir)
        [ $# -ge 2 ] || usage
        build_dir=$2
        shift 2
        ;;
    --out)
        [ $# -ge 2 ] || usage
        out_dir=$2
        shift 2
        ;;
    --trial)
        trial=1
        shift
        ;;
    --baseline)
        [ $# -ge 2 ] || usage
        baseline=$2
        shift 2
        ;;
    --cpus)
        [ $# -ge 2 ] || usage
        cpus=$2
        shift 2
        ;;
    -h | --help)
        usage
        ;;
    *)
        usage
        ;;
    esac
done

case "$build_dir" in
/*) ;;
*) build_dir="$root/$build_dir" ;;
esac

is_darwin=0
[ "$(uname -s)" != Darwin ] || is_darwin=1
if [ -n "$cpus" ] && [ "$is_darwin" -eq 1 ]; then
    echo "bench_report: --cpus / VELO_BENCH_CPUS cannot be honoured on" \
        "macOS: it has no CPU affinity (affinity tags are hints). The benches" \
        "run through tools/macos_qos as a foreground task instead; drop" \
        "--cpus." >&2
    exit 2
fi
if [ -n "$cpus" ]; then
    case "$cpus" in
    *[!0-9,-]* | [,-]* | *[,-])
        echo "bench_report: --cpus / VELO_BENCH_CPUS must be a CPU list" \
            "(digits, ',' and '-', e.g. 2,4 or 0-3): '$cpus'" >&2
        exit 2
        ;;
    esac
    if ! command -v taskset >/dev/null 2>&1; then
        echo "bench_report: --cpus needs taskset (util-linux)" >&2
        exit 2
    fi
    if ! taskset -c "$cpus" true 2>/dev/null; then
        echo "bench_report: taskset refuses CPU list '$cpus' on this box" \
            "(offline, or outside this process's affinity mask)" >&2
        exit 2
    fi
fi

velo_bin="$build_dir/src/velo"
if [ ! -x "$velo_bin" ]; then
    echo "bench_report: no velo binary at $velo_bin — configure and build" \
        "it first (cmake -B $build_dir -DCMAKE_BUILD_TYPE=Release" \
        "-DVELO_BUILD_BENCH=ON && cmake --build $build_dir)" >&2
    exit 2
fi

bench_dir="$build_dir/bench"
if [ ! -d "$bench_dir" ]; then
    echo "bench_report: no $bench_dir — configure with" \
        "-DVELO_BUILD_BENCH=ON" >&2
    exit 2
fi

# shellcheck disable=SC2010 # ls|grep is fine here: a fixed, small, glob-safe
# set of executable names, no filenames from untrusted input.
bench_bins=$(find "$bench_dir" -maxdepth 1 -type f -name 'bench_*' \
    ! -name '*.o' -perm -u+x 2>/dev/null | sort)
if [ -z "$bench_bins" ]; then
    echo "bench_report: no bench_* executables under $bench_dir" >&2
    exit 2
fi

# Declared ONCE for the whole script, matching every other memcap caller: at
# least one binary run below (bench_lang_eval) links velo_lang, so under
# -DVELO_TENSOR_ACCEL=ON it carries OpenBLAS's pre-`main` address-space
# reservation and the `ulimit -v` fallback cage could not even start it (see
# tools/memcap.sh). velo_memcap_guard_binary reads that off $velo_bin, which
# is built from the SAME CMake configuration as every bench_* binary beside
# it.
mem_kb=${VELO_BENCH_REPORT_MEM_KB:-8388608} # 8 GiB
run_timeout_s=${VELO_BENCH_REPORT_TIMEOUT_S:-600}
velo_memcap_require_kb "$mem_kb" VELO_BENCH_REPORT_MEM_KB
velo_memcap_guard_binary "$velo_bin"
# macOS has no cage but tools/macos_cage: without it every run below would be
# refused inside velo_memcap_run_capped, its message in a bench's stderr file.
if [ "$is_darwin" -eq 1 ] && ! velo_memcap_have_footprint; then
    echo "bench_report: no tools/macos_cage for this tree: build it (CMake" \
        "target macos_cage) or name it with VELO_MACOS_CAGE" >&2
    exit 2
fi

# macOS: every bench through the foreground-role wrapper when it is built
# (tools/macos_qos.c); without it the runs are left to the scheduler, and the
# preamble says which.
qos=""
if [ "$is_darwin" -eq 1 ]; then
    if [ -n "${VELO_MACOS_QOS:-}" ] && [ ! -x "$VELO_MACOS_QOS" ]; then
        echo "bench_report: VELO_MACOS_QOS names '$VELO_MACOS_QOS', which" \
            "is not an executable" >&2
        exit 2
    fi
    for cand in "${VELO_MACOS_QOS:-}" "$build_dir/macos_qos"; do
        if [ -n "$cand" ] && [ -x "$cand" ]; then
            qos=$cand
            break
        fi
    done
    [ -n "$qos" ] || echo "bench_report: no macos_qos in $build_dir: the" \
        "benches run without a foreground role (build target macos_qos)" >&2
fi
# The preamble's Bench CPUs row, also what a --baseline Delta compares.
if [ -n "$cpus" ]; then
    this_cpus="\`taskset -c $cpus\`"
elif [ -n "$qos" ]; then
    this_cpus="unpinned (macOS: foreground role, macos_qos)"
else
    this_cpus="unpinned"
fi

version=$("$velo_bin" --version 2>/dev/null | awk '{print $NF}')
if [ -z "$version" ]; then
    echo "bench_report: could not read a version from '$velo_bin --version'" >&2
    exit 2
fi

if [ -z "$out_dir" ]; then
    out_dir="$root/docs/reports/$version"
fi
case "$out_dir" in
/*) ;;
*) out_dir="$root/$out_dir" ;;
esac
raw_dir="$out_dir/raw"
mkdir -p "$raw_dir"

# ---------------------------------------------------------------------------
# Preamble: gathered automatically, compact, never hand-typed at report time.
# ---------------------------------------------------------------------------

report_preamble_gather "$build_dir" "$velo_bin" "$out_dir"
echo "$rp_ldd_out" >"$raw_dir/ldd.txt"
title=$(report_title "benchmark report" "$trial")

# The run's own log goes to the scratch root, outside the tree: a log the
# caller redirects into the checkout makes the Git hash row read DIRTY.
log_dir="$VELO_SCRATCH/bench_report"
case $log_dir in
"$root"/*) log_dir="${TMPDIR:-/tmp}/bench_report" ;;
esac
mkdir -p "$log_dir"
log_file="$log_dir/$version-$(date -u +%Y%m%dT%H%M%SZ)-$$.log"
say() {
    echo "bench_report: $*" >&2
    echo "bench_report: $*" >>"$log_file"
}
say "log: $log_file"
case $rp_git_dirty in
DIRTY*)
    say "the tree is $rp_git_dirty: a release report needs a clean tree" \
        "(keep logs and build directories outside the checkout)"
    ;;
esac

# ---------------------------------------------------------------------------
# Run every bench_* binary, capture raw stdout, under the memory cage.
# ---------------------------------------------------------------------------

bench_sections=""
any_failed=0
for bin in $bench_bins; do
    name=$(basename "$bin")
    case " $k_bench_needs_args " in
    *" $name "*)
        say "skipped $name (takes arguments; its own gate runs it)"
        bench_sections="$bench_sections
## $name -- not run (takes its sizes as arguments; its own gate runs it)
"
        continue
        ;;
    esac
    raw_file="$raw_dir/$name.txt"
    rc_file=$(mktemp "$VELO_SCRATCH/velo_benchrc_XXXXXX")
    rc=0
    pin=""
    pin_note=""
    [ -z "$qos" ] || pin="'$qos' -- "
    if [ -n "$cpus" ]; then
        case " $k_bench_unpinned " in
        *" $name "*) pin_note=" (unpinned: sweeps its own thread count)" ;;
        *) pin="taskset -c '$cpus' " ;;
        esac
    fi
    velo_memcap_run_capped "$rc_file" "$mem_kb" "$run_timeout_s" \
        "cd '$bench_dir' && exec $pin'./$name'" \
        >"$raw_file" 2>"$raw_file.stderr" || rc=$?
    rm -f "$rc_file"
    # An empty stderr capture is clutter in a committed report; keep the file
    # only when it says something (a cage kill or a bench's own complaint).
    [ -s "$raw_file.stderr" ] || rm -f "$raw_file.stderr"
    status_note=""
    if [ "$rc" -eq 124 ] || [ "$rc" -ge 128 ]; then
        status_note=" -- KILLED (exit $rc: $(velo_memcap_cause "$rc" \
            "$run_timeout_s" "$mem_kb") -- see raw/$name.txt.stderr)"
        any_failed=1
    elif [ "$rc" -ne 0 ]; then
        status_note=" -- exited $rc (see raw/$name.txt.stderr)"
        any_failed=1
    fi
    say "ran $name (rc=$rc)$status_note"
    bench_sections="$bench_sections
## $name$pin_note$status_note

\`\`\`
$(sed -E '/^<!-- (SPDX-License-Identifier|Copyright)[: ].* -->$/d' "$raw_file")
\`\`\`
"
done

# ---------------------------------------------------------------------------
# Write report.md.
# ---------------------------------------------------------------------------

# DELTA (gitea #390 pass 2): against a baseline release dir's raw/<bench>.txt
# (either its own layout, raw/, or the driver's, bench/raw/). The comparison is
# tools/report_delta.sh text mode -- a line-shape heuristic over free-form
# bench output, so the raw files stay the source of truth. Never a gate.
delta_section=""
if [ -n "$baseline" ]; then
    case "$baseline" in
    /*) ;;
    *) baseline="$root/$baseline" ;;
    esac
    delta_section="## Delta vs $(basename "$baseline")
"
    base_report=""
    for cand in "$baseline/bench/report.md" "$baseline/report.md"; do
        [ -f "$cand" ] && { base_report=$cand; break; }
    done
    base_cpus=""
    [ -z "$base_report" ] ||
        base_cpus=$(sed -n 's/^| Bench CPUs | \(.*\) |$/\1/p' "$base_report" | head -n 1)
    [ -n "$base_cpus" ] || base_cpus="unpinned"
    # A taskset row carries a "(not: ...)" suffix: a prefix match there; the
    # unpinned rows (with or without macos_qos) must match exactly.
    unlike=0
    case "$this_cpus" in
    unpinned*) [ "$base_cpus" = "$this_cpus" ] || unlike=1 ;;
    *)
        case "$base_cpus" in
        "$this_cpus"*) ;;
        *) unlike=1 ;;
        esac
        ;;
    esac
    if [ "$unlike" -eq 1 ]; then
        delta_section="${delta_section}
UNLIKE RUNS: this report's bench CPUs are $this_cpus, the baseline's are
$base_cpus. Unpinned rows spread up to about 10% run to run; read a small
delta as noise.
"
    fi
    for bin in $bench_bins; do
        name=$(basename "$bin")
        case " $k_bench_needs_args " in
        *" $name "*) continue ;;
        esac
        base_raw=""
        for cand in "$baseline/bench/raw/$name.txt" "$baseline/raw/$name.txt"; do
            [ -f "$cand" ] && { base_raw=$cand; break; }
        done
        if [ -z "$base_raw" ] || [ ! -f "$raw_dir/$name.txt" ]; then
            delta_section="$delta_section
### $name

(no baseline raw output in $(basename "$baseline"))
"
            continue
        fi
        # A bench that changed its method (docs/bench-method.md) prints a
        # `bench method: N` line; no line is method 1. Numbers taken under
        # different methods are never compared.
        m_this=$(head -c 65536 "$raw_dir/$name.txt" | grep -m 1 '^bench method:' || true)
        m_base=$(head -c 65536 "$base_raw" | grep -m 1 '^bench method:' || true)
        if [ "$m_this" != "$m_base" ]; then
            delta_section="$delta_section
### $name

(not compared: this run is ${m_this:-bench method: 1}, the baseline
${m_base:-bench method: 1}; docs/bench-method.md: a new method is a new
baseline)
"
            continue
        fi
        delta_section="$delta_section
### $name

$(sh "$root/tools/report_delta.sh" text "$base_raw" "$raw_dir/$name.txt" || echo "(no delta: unreadable or empty baseline output)")
"
    done
fi

report="$out_dir/report.md"
{
    echo "<!-- SPDX-License-Identifier: CC-BY-4.0 -->"
    echo "<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->"
    echo "# $title"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    if [ -n "$cpus" ]; then
        echo "| Bench CPUs | $this_cpus (not: $k_bench_unpinned) |"
    else
        echo "| Bench CPUs | $this_cpus |"
    fi
    echo
    echo "$bench_sections"
    [ -z "$delta_section" ] || printf '%s\n' "$delta_section"
    echo "## How to reproduce"
    echo
    echo '```sh'
    # Repo-relative spellings, so the block reproduces on any checkout —
    # an absolute /home/<user>/... path is a fact about the box that wrote
    # the report, not a command a reader can run.
    build_rel=${build_dir#"$root/"}
    out_rel=${out_dir#"$root/"}
    echo "cmake -B $build_rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON"
    echo "cmake --build $build_rel -j8"
    echo "tools/bench_report.sh --build-dir $build_rel --out $out_rel$([ "$trial" -eq 1 ] && echo ' --trial')$([ -n "$cpus" ] && echo " --cpus $cpus")"
    echo '```'
    echo
    echo "Every bench binary above was run under \`tools/memcap.sh\`'s cage" \
        "(8 GiB / ${run_timeout_s}s by default -- VELO_BENCH_REPORT_MEM_KB /" \
        "VELO_BENCH_REPORT_TIMEOUT_S override it), matching this repo's" \
        "\"cage anything that runs generated or known-broken code\" rule" \
        "(bench_lang_eval compiles AND runs ~23 embedded domain.velo" \
        "programs, both interpreted and natively-compiled)."
} >"$report"

say "wrote $report"
if [ "$any_failed" -ne 0 ]; then
    say "at least one bench binary did not exit 0 -- see the notes in $report"
    exit 1
fi
exit 0
