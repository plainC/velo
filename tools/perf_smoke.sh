#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The ladder's PERF rung: a SMOKE, not a benchmark. bench_lang_eval is
# disabled (too slow for this box) and nothing else pins the compiler's own
# cost — the decl-spawn review hand-measured a 16.90 s emit sweep precisely
# because no gate does. This rung exists to catch the RUNAWAY class (a
# quadratic walker, an emitter that hangs or eats the box — the recorded
# 2026-08-14 OOM was 3.1 GB in 2.2 s, and `timeout` bounds TIME, not
# MEMORY), not 10 % regressions; the ceilings are ~10x the measured
# baseline so ladder contention cannot flake them, and the real bench stays
# a hand-run tool. Baselines measured 2026-08-17 (Debug, solo): 6.55 s for
# the raw 152-example sweep, 420 ms worst single file (examples/paths.velo);
# 18.1 s THROUGH THIS SCRIPT. RE-MEASURED 2026-08-18: the per-file wrapper
# cost is ~104 ms and it is almost entirely uutils timeout(1)'s OWN startup
# (noop direct 1 ms; noop via timeout 104 ms; the subshell + two ulimits
# add ~1 ms) — the earlier "~75 ms fork/exec" attribution was derived from
# a sweep delta and blamed the wrong component (its sibling
# perf_smoke_run.sh documents the same constant). So most of the script's
# total is the WRAPPER, not the emitter, and a genuine 2x emitter
# regression moves the total only modestly; read the per-file numbers, not
# the total, for emitter cost — and on a GNU-coreutils box expect the
# per-file figures to DROP by ~100 ms with no emitter change. The ceiling
# is set against the script's own figure
# under ladder contention (ctest -j2 with tidy behind: MEASURED 25.3 s,
# 2026-08-17), because that is the configuration it RUNS in — the 90 s
# default is 3.6x that. Measuring the wrong configuration is how the hook's
# first -j pick went wrong.
#
# GNU coreutils required (timeout(1)) — like its neighbours
# this gate is registered UNIX-only, and on a non-GNU UNIX it should be
# taught to skip (77), not left to go red for an environment reason.
#
# Three failure modes, kept apart because a caller reacts differently:
#   FILE OVER CEILING  — one program's emit exceeded VELO_PERF_FILE_MS.
#   EMITTER KILLED     — exit >= 128 (a signal) or 124 (timeout(1)'s own
#                        expiry code, which is NOT a signal exit — the
#                        explicit 124 test is not redundant): the per-file
#                        timeout fired or the VELO_PERF_MEM_KB cap killed a
#                        runaway allocation. NEVER ignorable. Under the
#                        cgroup cage those two statuses are SYNTHESISED by
#                        velo_memcap_run_capped from the cgroup's own
#                        oom_kill counter rather than observed, because a
#                        scope's raw status for an OOM kill is 137, 143 or a
#                        plain 15 depending on which process the kernel
#                        picked — see tools/memcap.sh.
#   TOTAL OVER CEILING — the whole sweep exceeded VELO_PERF_TOTAL_MS
#                        (checked inside the loop, so the report survives).
# (125/126/127 — the emitter never RAN — abort the sweep outright; see the
# arm below.)
# A clean nonzero exit below 128 is a DECLINE and is NOT this gate's
# business — examples_lower_natively owns that verdict; this rung only
# times.
#
# FAIL-FAST after three per-file failures, and this is load-bearing, not
# impatience: a runaway that hits the per-file timeout on EVERY program
# costs file_timeout_s x 154 — past the ctest TIMEOUT, which would kill the
# case with the named report never printed. Three offenders show the
# pattern; the sweep stops while the diagnosis still reaches the log.
#
# WHAT IS TIMED IS CPU TIME, NOT WALL TIME: a ceiling is the emitter's
# user+sys (the shell's `times` for its waited children, 10 ms ticks), so a
# busy box that only queues the emitter cannot cross it. Load still inflates
# CPU time too: once load passes the hardware thread count, SMT siblings and
# a lower clock about DOUBLE an emit's user time, so a ceiling must sit near
# 2x the worst loaded measurement. The emitter is single-threaded (loopboard: wall 4.23 s, user
# 4.26 s); a multi-threaded emit would count each thread's CPU, so a ceiling
# then bounds the sum, which can exceed wall. The cage's per-file timeout is
# the one wall clock left: a HANG GUARD, scaled by tools/load_scale.sh.
#
# Usage: perf_smoke.sh <velo-binary> <dir>...
# ENV:   VELO_PERF_FILE_MS  per-file CPU ceiling, ms   (default 5000)
#        VELO_PERF_TOTAL_MS whole-sweep CPU ceiling, ms (default 90000)
#        VELO_PERF_MEM_KB   memory cap per emit (default 2097152 = 2 GiB) —
#                           RSS under the cgroup cage, address space under
#                           the `ulimit -v` fallback
#        VELO_PERF_SCALE    a slower box's factor on every CPU ceiling (the
#                           file, total and slow-row ones; never the memory
#                           cap): a decimal in 1.0 .. 10.0, at most 3 places,
#                           default this platform's `perf` column of
#                           tools/box_clocks.tsv (tools/remote_boxes.tsv sets
#                           a slower Linux box's)
set -eu

velo=$1
shift

# The memory cage is SHARED, not re-spelled: tools/memcap.sh carries the one
# copy of it (and of the dash "two ulimit calls, never one" lesson below),
# sourced by this script, its runtime sibling and tools/teeth_run.sh.
#
# IT IS THE CGROUP'S RSS CAP WHERE A SESSION BUS EXISTS, `ulimit -v` where
# none does. That stopped being a stylistic preference when
# -DVELO_TENSOR_ACCEL=ON landed: an OpenBLAS-linked `velo` reserves > 4 GiB of
# ADDRESS SPACE in an ELF constructor and dies under RLIMIT_AS with
# "OpenBLAS error: Memory allocation still failed after 10 retries" — exit 1,
# which this sweep's own arms read as A DECLINE and pass through. MEASURED
# 2026-09-03: under the old cage this gate went GREEN over 154 programs whose
# emitter never reached `main`. A gate that cannot fail is the defect this
# tree keeps paying for, and here it was the CAGE that made it one.
. "$(dirname "$0")/memcap.sh"
. "$(dirname "$0")/load_scale.sh"

# VELO_PERF_SCALE in thousandths, refused loudly unless it is a decimal in
# 1.0 .. 10.0: a scale below 1 would tighten a ceiling no box measured.
perf_scale=$(sh "$(dirname "$0")/box_clock.sh" perf)
case $perf_scale in
'' | *[!0-9.]* | .* | *. | *.*.* | *.????*)
    echo "perf_smoke: VELO_PERF_SCALE=$perf_scale is not a decimal" \
        "with at most 3 places" >&2
    exit 2
    ;;
esac
case $perf_scale in
*.*) scale_int=${perf_scale%.*} scale_frac=${perf_scale#*.}000 ;;
*) scale_int=$perf_scale scale_frac=000 ;;
esac
scale_frac=$(printf '%.3s' "$scale_frac")
scale_permille=$(( $(echo "$scale_int" | sed 's/^0*//; s/^$/0/') * 1000 +
    $(echo "$scale_frac" | sed 's/^0*//; s/^$/0/') ))
if [ "$scale_permille" -lt 1000 ] || [ "$scale_permille" -gt 10000 ]; then
    echo "perf_smoke: VELO_PERF_SCALE=$perf_scale is not in 1.0 .. 10.0" >&2
    exit 2
fi
scaled_ms() { # scaled_ms <ceiling-ms>: the ceiling times VELO_PERF_SCALE
    echo $(( ${1} * scale_permille / 1000 ))
}

file_ms=$(scaled_ms "${VELO_PERF_FILE_MS:-5000}")
total_ms=$(scaled_ms "${VELO_PERF_TOTAL_MS:-90000}")
mem_kb=${VELO_PERF_MEM_KB:-2097152}
# Validated ONCE, before the run sites' >/dev/null 2>&1 can eat the
# complaint: an unvalidated knob is how a cap gets silently skipped.
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
# ...and the cage must be a LEGAL one for this binary. This gate is the reason
# the guard exists: its arms pass a sub-128 exit through as a decline, so an
# accel-linked velo under the `ulimit` fallback would die before main on all
# 168 programs and this sweep would exit 0. Silent on a default build and on
# any box with a session bus; see tools/memcap.sh.
velo_memcap_guard_binary "$velo"

# timeout(1) wants seconds; give the signal arm headroom over the measured
# ceiling so the FILE OVER CEILING report (with its measured number) wins the
# race against SIGTERM whenever the emitter does finish. This clock is a hang
# guard, so it scales with load (tools/load_scale.sh, measured once); the
# PERFORMANCE claim is the CPU ceiling, which never scales with load (only a
# box's VELO_PERF_SCALE moves it).
clock_scale=$(velo_load_scale 1000) || exit 2
scaled_s() { # scaled_s <ceiling-ms>: the hang guard's seconds for it
    echo $(( (${1} * 2 * clock_scale / 1000 + 999) / 1000 ))
}
file_timeout_s=$(scaled_s "$file_ms")

# SLOW ROWS: a program that is large on purpose keeps being timed, under its
# own per-file ceiling (ms; the larger of it and VELO_PERF_FILE_MS applies),
# so a regression in it still trips a gate and the ordinary ceiling keeps its
# headroom for everything else. Each row records its CPU measurement (user,
# Debug, 2026-11-30): at load 17 and at load ~89 on 32 threads; each ceiling
# is about 2x the loaded figure.
#   loopboard_selftest.velo: the loop board's self-test, a program of its
#     own that imports the whole board: 5.2 s at load 17, 9.1-9.8 s at
#     load 89. 20000.
#   loopboard.velo: the board itself: 4.3 s at load 17, 7.7 s at load 89.
#     16000.
#   landq_selftest.velo: the merge queue's self-test, which imports the whole
#     queue: 4.6 s at load 17, 9.1 s at load 89. 20000.
slow_row_ms() { # slow_row_ms <file>: its row's ceiling, or nothing
    case $1 in
    *apps-velo/loopboard_selftest.velo) echo 20000 ;;
    *apps-velo/loopboard.velo) echo 16000 ;;
    *apps-velo/landq_selftest.velo) echo 20000 ;;
    esac
}

# The cage's status file. Its own directory, because the scope arm writes
# three files beside it and this sweep has no sandbox of its own; the `times`
# snapshots live there too.
rcdir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_perf_smoke_XXXXXX") ||
    exit 2
trap 'rm -rf "$rcdir"' EXIT
trap 'rm -rf "$rcdir"; exit 130' INT
trap 'rm -rf "$rcdir"; exit 143' TERM

# snap_cpu <file>: the user+sys of every child this shell has waited for, as
# `times` prints it, into <file>. Run in THIS shell, never in a command
# substitution: a forked shell's child counters start at zero.
snap_cpu() {
    times >"$1"
}
# cpu_ms <file>: that snapshot in ms. `times`' second line reads
# `<m>m<s>.<frac>s <m>m<s>.<frac>s` (dash six fraction digits, bash three).
cpu_ms() {
    awk 'NR == 2 {
        ms = 0
        for (i = 1; i <= 2; i++) {
            f = $i
            sub(/s$/, "", f)
            split(f, p, "m")
            ms += p[1] * 60000 + p[2] * 1000
        }
        printf "%d\n", ms + 0.5
    }' "$1"
}

total=0
count=0
fail=0
file_fails=0
worst1=0 worst1f=""
worst2=0 worst2f=""
worst3=0 worst3f=""

for dir in "$@"; do
    for f in "$dir"/*.velo; do
        # Same MODULE rule as count_native.sh: a main-less .velo only emits
        # through the programs that import it, so it is timed there.
        if ! grep -qE "^task main[[:space:]]*\(" "$f"; then
            continue
        fi
        count=$((count + 1))
        # The helper runs it in a SUBSHELL, so the ulimit cannot cap this
        # script or later files, and it holds the dash "TWO ulimit calls,
        # never one" lesson that once ran this whole sweep UNCAPPED while
        # green. Replant any change to it through `sh <script>`, the ctest
        # COMMAND — a bash replant certifies a configuration the ladder
        # never runs.
        f_ms=$(slow_row_ms "$f")
        [ -z "$f_ms" ] || f_ms=$(scaled_ms "$f_ms")
        f_timeout_s=$file_timeout_s
        if [ -n "$f_ms" ] && [ "$f_ms" -gt "$file_ms" ]; then
            f_timeout_s=$(scaled_s "$f_ms")
        else
            f_ms=$file_ms
        fi
        rc=0
        snap_cpu "$rcdir/cpu0"
        velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$f_timeout_s" \
            "'$velo' --emit-c '$f'" >/dev/null 2>&1 || rc=$?
        snap_cpu "$rcdir/cpu1"
        ms=$(( $(cpu_ms "$rcdir/cpu1") - $(cpu_ms "$rcdir/cpu0") ))
        total=$((total + ms))

        # 124 is timeout(1)'s own expiry code (not a signal exit, hence the
        # explicit test beside >= 128); 125/126/127 mean the emitter never
        # RAN (timeout itself failed / not executable / not found) — scored
        # fatal too, because "declines are another gate's business" must not
        # cover a sweep that ran the emitter zero times and stayed green
        # (measured: a nonexistent binary swept 154 files at exit 127 each
        # and this gate passed before this arm existed).
        if [ "$rc" -ge 128 ] || [ "$rc" -eq 124 ]; then
            echo "perf_smoke: EMITTER KILLED on $f (exit $rc after ${ms} ms" \
                 "CPU, which misses a child the clock orphaned) —" \
                 "$(velo_memcap_cause "$rc" "$f_timeout_s" "$mem_kb"). A" \
                 "runaway, never a" \
                 "decline." >&2
            fail=1
            file_fails=$((file_fails + 1))
        elif [ "$rc" -ge 125 ]; then
            echo "perf_smoke: CANNOT RUN EMITTER on $f (exit $rc):" \
                 "timeout/exec failure, not the emitter's verdict — the" \
                 "sweep is not measuring anything" >&2
            exit 1
        elif [ "$ms" -gt "$f_ms" ]; then
            echo "perf_smoke: FILE OVER CEILING: $f took ${ms} ms CPU" \
                 "(ceiling ${f_ms} ms)" >&2
            fail=1
            file_fails=$((file_fails + 1))
        fi
        if [ "$file_fails" -ge 3 ]; then
            echo "perf_smoke: three per-file failures — stopping the sweep" \
                 "(a full runaway sweep would outlive the ctest TIMEOUT" \
                 "and lose this report)" >&2
            echo "perf_smoke: attempted $count programs in ${total} ms" \
                 "before stopping"
            exit 1
        fi
        # The same bail for the TOTAL ceiling, and it closes a hole the
        # per-file fail-fast cannot: a slowdown just UNDER the per-file
        # ceiling never trips it, and 154 x 5000 ms = 770 s against the
        # 900 s ctest TIMEOUT leaves ~13% margin under contention — the
        # named report would be eaten by exactly the timeout it warns about.
        if [ "$total" -gt "$total_ms" ]; then
            echo "perf_smoke: TOTAL OVER CEILING mid-sweep: ${total} ms >" \
                 "${total_ms} ms after $count of the programs — stopping" >&2
            exit 1
        fi

        if [ "$ms" -gt "$worst1" ]; then
            worst3=$worst2 worst3f=$worst2f
            worst2=$worst1 worst2f=$worst1f
            worst1=$ms worst1f=$f
        elif [ "$ms" -gt "$worst2" ]; then
            worst3=$worst2 worst3f=$worst2f
            worst2=$ms worst2f=$f
        elif [ "$ms" -gt "$worst3" ]; then
            worst3=$ms worst3f=$f
        fi
    done
done

# An EMPTY sweep is a failure, not a pass — pointed at a wrong or vanished
# directory this gate would otherwise print "0 programs" and stay green,
# the silent-skip class every script in tools/ exists to prevent.
if [ "$count" -eq 0 ]; then
    echo "perf_smoke: NOTHING SWEPT — no main-bearing .velo under: $*" >&2
    exit 1
fi

echo "perf_smoke: emitted $count programs in ${total} ms CPU" \
     "(ceiling ${total_ms} ms)"
echo "perf_smoke: slowest: $worst1f ${worst1} ms, $worst2f ${worst2} ms," \
     "$worst3f ${worst3} ms"

exit "$fail"
