#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The perf smoke's RUNTIME HALF: build and RUN a few representative native
# binaries under time + address-space ceilings. tools/perf_smoke.sh bounds
# what the EMITTER costs; nothing bounded what the emitted PROGRAM costs —
# a codegen change that turns a program quadratic, deadlocks its parks, or
# leaks its way to an OOM prints the right answer to every value gate and
# hangs only here. Like its sibling this is a SMOKE, not a benchmark: the
# ceilings are orders of magnitude over the measured baselines so ladder
# contention cannot flake them, and 10 % regressions stay the hand-run
# bench's business.
#
# THE PROGRAM LIST IS EXPLICIT (argv, chosen in the ctest registration),
# not a glob: the point is a FEW diverse shapes — recursion, allocation,
# channels, scheduler bands + timers, CPU loops, list mutation — each
# deterministic, stdin-free and sub-second. Baselines 2026-08-18 (Debug,
# solo): 5-12 ms RAW, ~107 ms THROUGH THE WRAPPER — on this box timeout(1)
# is uutils coreutils and costs a flat ~108 ms per invocation, so the
# per-program numbers are WRAPPER-DOMINATED: read them as a runaway
# detector only, never as program cost (the sibling's "read the per-file
# numbers" rule, one level worse). The 5 s default ceiling is ~47x the
# measured through-wrapper figure — still far outside contention flake
# range (the CPU-bound members are 5 ms raw; a 20x contended slowdown is
# ~200 ms against 5000).
#
# Pipeline per program, mirroring tools/parity.sh's native half exactly
# (the SAME cflags file, driver concat and --start-group link, so this can
# be neither laxer nor stricter than the parity gates):
#   emit (mem-capped) -> concat codegen_driver.c -> cc -> timed run
#
# Failure arms, kept apart like the sibling's:
#   DECLINE / NO-COMPILE / EMITTER DIED — a FIXTURE failure here, fatal:
#       the list names programs known to lower, so a decline means the
#       list rotted, not that "declines are another gate's business".
#   RUN OVER CEILING — the program exceeded VELO_PERF_RUN_MS.
#   RUN KILLED       — exit >= 128 or timeout(1)'s 124: the run timeout or
#                      the address-space cap fired. NEVER ignorable.
#   TOTAL OVER CEILING — the whole set exceeded VELO_PERF_RUN_TOTAL_MS.
#
# GNU or uutils coreutils required (date +%s%N, timeout(1)); registered
# UNIX-only. NOTE a real GNU box will report ~5-12 ms where this box shows
# ~107 ms — that is the wrapper constant differing, not a 20x speedup.
#
# Usage: perf_smoke_run.sh <velo-binary> <libdir> <prog.velo>...
# ENV:   VELO_PERF_RUN_MS        per-run ceiling, ms   (default 5000)
#        VELO_PERF_RUN_TOTAL_MS  whole-set ceiling, ms (default 30000)
#        VELO_PERF_MEM_KB        memory cap            (default 2097152) —
#                                RSS under the cgroup cage, address space
#                                under the `ulimit -v` fallback
set -eu

velo=$1
libdir=$2
shift 2
[ $# -ge 1 ] || {
    echo "perf_smoke_run: NOTHING RUN — no programs given" >&2
    exit 2
}
[ -x "$velo" ] || {
    echo "perf_smoke_run: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}

# The memory cage is SHARED with tools/perf_smoke.sh and tools/teeth_run.sh —
# tools/memcap.sh holds the one copy, including the dash "two ulimit calls,
# never one" lesson both siblings learned the hard way. It is the cgroup's RSS
# cap where a session bus exists: this gate both EMITS and RUNS binaries
# linked against velo_lang_rt, so under -DVELO_TENSOR_ACCEL=ON every one of them
# carries OpenBLAS's > 4 GiB pre-`main` address-space reservation and none of
# them could start under RLIMIT_AS (measured; tools/memcap.sh).
. "$(dirname "$0")/memcap.sh"

root=$(dirname "$0")/..
run_ms=${VELO_PERF_RUN_MS:-5000}
total_ms=${VELO_PERF_RUN_TOTAL_MS:-30000}
mem_kb=${VELO_PERF_MEM_KB:-2097152}
# Validated ONCE, loudly — see the sibling and tools/memcap.sh.
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
# ...and the cage must be LEGAL for this binary — see tools/memcap.sh. This
# gate both emits and RUNS velo_lang_rt-linked binaries, so an accel build under
# the `ulimit` fallback could not start either of them.
velo_memcap_guard_binary "$velo"

cflags_file=$root/tools/codegen_parity.cflags
driver=$root/tests/system/codegen_driver.c
[ -f "$cflags_file" ] || {
    echo "perf_smoke_run: missing $cflags_file" >&2
    exit 2
}
[ -f "$driver" ] || {
    echo "perf_smoke_run: missing $driver" >&2
    exit 2
}
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$libdir")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$libdir")
[ -n "$libs" ] || {
    echo "perf_smoke_run: no libvelo_*.a under $libdir" >&2
    exit 2
}
cc=${CC:-cc}

run_timeout_s=$(( (run_ms * 2 + 999) / 1000 ))

# Compiled artifacts live here, so the dir goes on the scratch root, never
# /tmp (tmpfs = RAM; CLAUDE.md, gitea #475).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_perf_smoke_run_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

total=0
fail=0
for f in "$@"; do
    base=$(basename "$f" .velo)
    # Fresh workspace per program: a stale ./prog or leftover output from
    # iteration N-1 must never be visible to (or runnable as) program N.
    rm -f "$tmp"/*
    # The emit is capped exactly like the run — the header promises
    # "mem-capped", and the recorded 2026-08-14 lesson is that timeout
    # bounds TIME, not MEMORY.
    rc=0
    velo_memcap_run_capped "$tmp/.rc" "$mem_kb" "$run_timeout_s" \
        "'$velo' --quiet --emit-c '$f'" \
        >"$tmp/prog.c" 2>"$tmp/emit.err" || rc=$?
    if [ "$rc" -eq 124 ] || [ "$rc" -ge 128 ]; then
        # NOT fixture rot: the emit was KILLED. Named apart from the arm
        # below for the reason its siblings name it (perf_smoke.sh,
        # count_native.sh) — "the emitter refused this program" and "the box
        # stopped the emitter" send a reader to different places, and only
        # the second is a runaway.
        echo "perf_smoke_run: $base: EMIT KILLED (exit $rc) —"
        echo "  $(velo_memcap_cause "$rc" "$run_timeout_s" "$mem_kb")." \
            "A runaway, never a fixture problem:"
        head -5 "$tmp/emit.err"
        exit 1
    fi
    if [ "$rc" -ne 0 ]; then
        echo "perf_smoke_run: $base: FIXTURE ROT — the emit failed (this"
        echo "  list names programs known to lower; fix the list or the"
        echo "  regression):"
        head -5 "$tmp/emit.err"
        exit 1
    fi
    printf '\n' >>"$tmp/prog.c"
    cat "$driver" >>"$tmp/prog.c"
    # The libraries this program's `@extern` bindings need — the same seam
    # tools/parity.sh and tools/parity-asan.sh use. NOT needed by the curated
    # list this gate is given today (none of those six names a library beyond
    # libm), and here anyway so that adding one later is not a puzzle: the
    # failure would be a "FIXTURE ROT — the emitted C did not compile" naming a
    # missing symbol, which reads like an emitter regression and is not one.
    extra_libs=$("$velo" --link-libs "$f" 2>/dev/null | tr '\n' ' ')
    # The program's own header search path (an @extern's include=), as
    # compiler_report.sh and parity.sh pass it (gitea #531).
    extra_inc=$("$velo" --include-flags "$f" 2>/dev/null | tr '\n' ' ')
    # shellcheck disable=SC2086
    if ! $cc $cflags -I "$root/include" $extra_inc "$tmp/prog.c" \
        $link_libs -lm -lpthread $extra_libs \
        -o "$tmp/prog" 2>"$tmp/cc.err"; then
        echo "perf_smoke_run: $base: FIXTURE ROT — the emitted C did not"
        echo "  compile:"
        head -10 "$tmp/cc.err"
        exit 1
    fi

    start=$(date +%s%N)
    rc=0
    # The 4th argument is the FILE bound in KB (the helper doubles it into
    # 512-B blocks): a runaway that PRINTS must not fill the volume before
    # the time cap fires. 65536 KB = 131072 blocks.
    # stdout goes to a FILE, not /dev/null (gitea #271): the driver's exit
    # status is now main's own masked result (tests/system/codegen_driver.c),
    # not always 0 -- ack.velo's compiled run legitimately exits 61 -- so
    # "did the driver fail" can no longer be read off `rc`. Whether it
    # PRINTED is the real signal: the driver's own failure arms (calloc, a
    # runtime fault, a fallible main's error half) write nothing to stdout
    # and exit before ever reaching the print step, exactly like
    # tests/system/run_tests.py's `result_only(ref.stdout)` check for the
    # same reason.
    velo_memcap_run_capped "$tmp/.rc" "$mem_kb" "$run_timeout_s" \
        "cd '$tmp' && exec ./prog </dev/null" 65536 \
        >"$tmp/run.out" 2>"$tmp/run.err" || rc=$?
    end=$(date +%s%N)
    ms=$(( (end - start) / 1000000 ))
    total=$((total + ms))

    # 124/137 are velo_memcap_run_capped's OWN translated kill codes (the
    # clock / the cgroup MemoryMax, tools/memcap.sh) under the cgroup scope
    # cage -- not a range test any more, since a masked main result can
    # legitimately BE any byte 0-255 now and a `>= 128` test would
    # misclassify one exactly the way binary_trees.velo (255) did the first
    # time this ran under the new default. None of this script's fixed
    # program list masks to 124, 125, 126, 127 or 137 either (the residual
    # ambiguity the `ulimit` fallback still carries, documented in
    # tools/memcap.sh) -- if a future addition to the list ever does, this
    # comment is where to widen the check.
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        echo "perf_smoke_run: $base: RUN KILLED (exit $rc after ${ms} ms —"
        echo "  $(velo_memcap_cause "$rc" "$run_timeout_s" "$mem_kb"))"
        head -5 "$tmp/run.err"
        fail=1
    elif [ "$rc" -ge 125 ] && [ "$rc" -le 127 ]; then
        # 125/126/127: timeout itself failed / prog not executable / not
        # found — the run never happened; kept apart from a real verdict
        # like the sibling's CANNOT-RUN arm.
        echo "perf_smoke_run: $base: CANNOT RUN (exit $rc — environment,"
        echo "  not a program verdict)"
        fail=1
    elif [ ! -s "$tmp/run.out" ]; then
        # Empty stdout is the driver's OWN failure signal (see the note
        # above `velo_memcap_run_capped`) — none of the listed programs is
        # fallible, so this is fixture rot or a runtime regression, not an
        # expected shape; the parity suite pins their actual values.
        echo "perf_smoke_run: $base: RUN FAILED (exit $rc after ${ms} ms," \
            "no output)"
        head -5 "$tmp/run.err"
        fail=1
    elif [ "$ms" -gt "$run_ms" ]; then
        echo "perf_smoke_run: $base: RUN OVER CEILING (${ms} ms > ${run_ms} ms)"
        fail=1
    else
        echo "perf_smoke_run: $base: ${ms} ms"
    fi
done

if [ "$total" -gt "$total_ms" ]; then
    echo "perf_smoke_run: TOTAL OVER CEILING (${total} ms > ${total_ms} ms)"
    fail=1
fi

echo "perf_smoke_run: ran $# programs in ${total} ms (ceiling ${total_ms} ms)"
exit "$fail"
