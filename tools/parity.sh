#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Run the codegen-parity check by hand over one or more .velo programs, exactly as
# the CI suite does it (tests/system/run_tests.py): emit C, CONCATENATE
# tests/system/codegen_driver.c, compile, run, and diff the output against
# `velo --quiet --print-result` on the same program. --print-result (gitea #271:
# not printing is the default now) restores the printed line the driver's own
# output is compared against; both sides also compare EXIT STATUS below, and
# since #271 that is main's own masked result on both sides (the driver derives
# it the same way src/velo/main_lang.c does), not always 0.
#
# WHY THIS EXISTS. A codegen-parity case cannot be written until a shape LOWERS, so
# every native slice starts with a stretch of "does this shape even emit, compile,
# run, and agree?" over programs that are not yet tests. Backlog #60 slice 3 was
# built on exactly this loop — the four-generation chain, the by-ref param/result
# shapes, both cancellation directions — and the loop was re-derived from scratch
# each time. It is one command now.
#
# The compile flags come from tools/codegen_parity.cflags, the SAME file the CI
# harness reads, so this tool can be neither laxer nor stricter than the suite it
# claims to mirror.
#
# Usage:
#     tools/parity.sh <prog.velo> [more.velo ...]
#
# Exit status: 0 if every program has parity, else the code of the FIRST failure —
# and the codes are distinct on purpose, because a DECLINE is safe while a
# divergence is not:
#     3  the C backend declined to emit (not a failure of the program)
#     4  the generated C did not compile (the first 15 compiler lines, then
#        EVERY `error:` line (<=50) after a `parity: every compile error:`
#        marker -- warnings can push the error out of the excerpt, #591)
#     5  native and the VM DISAGREE, or one of them faulted
#     5  also covers a run that TIMED OUT on either side — two identical hangs
#        are not agreement, and were reported as a pass until measured — and a
#        run that EXHAUSTED THE MEMORY CAP, for the same reason, and an OUTPUT
#        RUNAWAY: a side's stdout past VELO_PARITY_OUT_MB, left unread
#        A program that merely RETURNS a status above 128 (main returning 141)
#        is NOT a death (gitea #465): each run is timed by GNU time, whose wait
#        status says whether a signal really killed it (memcap.sh's
#        velo_memcap_signal_of). Without GNU time, or when time itself was
#        killed and wrote nothing, the old rc>128 guess stays for that side.
#     6  the EMITTER ITSELF crashed (a signal), or exhausted the MEMORY CAP —
#        a compiler bug, never safe; kept apart from 3 because a decline is the
#        one class a caller may ignore, and an aborted emitter reported as a
#        decline reads as safe. The cap arm is there for exactly that reason:
#        the emitter's own out-of-memory diagnostic exits 1, byte-for-byte the
#        status the DECLINE path uses, so an UNGUARDED runaway emitter reports
#        as the one class a caller is invited to ignore
#
# Codes 3/4/5 report the FIRST failure across the programs given; 6 OVERRIDES
# whatever was seen before it. That asymmetry is deliberate: the others are
# properties of a program, so which came first is the useful answer, while 6 is
# a property of the COMPILER and matters more than anything it happens to be
# reported alongside.
#
# VELO_PARITY_STDIN=<file> feeds BOTH runs, each opening it INDEPENDENTLY
# (default /dev/null). Never share one descriptor: the native run drains a
# finite fixture and the VM run then gets EOF — a phantom DIVERGE.
#
# VELO_CORES=<n> (gitea #447 S1n) reaches BOTH runs unchanged — the one env
# spelling of the core count: the VM reads it through the CLI's env alias for
# --cores, the native binary through velo_cg_run_task's boot. So
# `VELO_CORES=4 tools/parity.sh prog.velo` compares the two backends with
# their `parallel for` children placed over 4 cores. Not scrubbed and not
# defaulted here, deliberately: an unset VELO_CORES is the single-core run on
# both sides, which is what every other caller of this script means. A program
# whose OUTPUT ORDER depends on the cores (concurrent prints) cannot be
# compared line-for-line at N > 1 — the `cores` system group sorts those.
#
# VELO_PARITY_ORDER=sorted (gitea #372 slice 3; docs/lang/execution-order.md
# §3.1, DEC-570-7) is the comparison for a run at VELO_CORES=N > 1 whose
# tasks print concurrently: the SORTED stdout lines, the rc and the FIRST
# fault line are compared (a class-D/U order at N is not a finding), plus
# the G-subsequence check below on each side's raw stream. Default `exact`.
#
# VELO_PARITY_GCHECK=1 (implied by `sorted`) checks the TAGGED-LINE
# discipline on each side's raw stdout: within every key, the lines
# `@<key>.<step>[:<payload>]` carry strictly increasing integer steps (a
# task's own program order G1, its defers' LIFO G2, a sender's FIFO G6 --
# the generator numbers them so). A violation on either side is exit 5
# even when the two sides agree: a G order is promised, so a shared
# violation is still a bug. Lines without a leading `@` are ignored.
#
# VELO_PARITY_GEN_TRACE=1 (gitea #568 S0; docs/generators-design.md §3) runs
# BOTH sides with the generator trace on: the C is emitted with `--emit-c
# --trace-gen` and the VM runs with `--trace-gen`, so each side's stdout
# carries the `@g<inst>.<seq>:<ev>` lines interleaved with the program's own,
# and the comparison sees LAZINESS, resume order and every instance's end --
# which plain parity cannot. Implies the G-check (each instance's steps
# strictly increase). A `free ... why=task-end` line (the VM's fini reaper;
# native has none) is dropped from both sides before the compare: it is a
# leak report, not an order. Default 0. Exact at the default single core; at
# VELO_CORES=N > 1 pair it with VELO_PARITY_ORDER=sorted.
#
# VELO_PARITY_GEN_CHECK=1 (gitea #568 S7; docs/generators-design.md §7)
# implies VELO_PARITY_GEN_TRACE=1 and also checks the trace INVARIANTS on
# each side's raw stream (tools/gen_trace_invariants.awk, the one copy: seq
# order and nothing after a free, no leak in a run that did not fault, a
# marked lazy site really lazy and an eager one contiguous, a fault/fail
# last before its free). A violation is exit 5 even when the two sides
# agree -- a both-eager revert agrees with itself. Default 0.
#
# VELO_PARITY_ARGS="<words>" gives BOTH runs the same command-line arguments
# (default none), word-split by the shell. It is what pins `main(args: str)`
# and `sys.args()`, whose values the two sides build by genuinely different
# routes — the VM's driver records what follows the script, the native
# binary's records what follows argv[0] — so a join rule or an off-by-one that
# differed between them shows up as a DIVERGE rather than as two copies of one
# mistake. Argless is the default because it is what every existing fixture
# wants; a fixture that reads no arguments is unaffected either way.
#     2  usage / environment problem (no build, no compiler)
#
# VELO_PARITY_LIB_PATH=<dir>[:<dir>...] (gitea #569 S0) resolves a library an
# `@extern` binds by bare soname on BOTH sides: -I/-L/-rpath plus every
# lib*.so in each dir on the native link, the dirs on LD_LIBRARY_PATH for both
# runs. Contract and rationale: tools/parity_lib_path.sh. The fixture library
# is `VELO_PARITY_LIB_PATH=build/tests/fixtures/extern_abi`.
#
# VELO_PARITY_FILE_MB=<n> caps the SIZE OF ANY FILE those invocations write
# (default 2048; 0 disables) — this script's own captured output, and anything
# the program under test creates. See run_capped for why the default is not the
# 64 MB it started at.
#
# VELO_PARITY_OUT_MB=<n> bounds how much of each side's STDOUT this script
# reads back into its own memory (default 64; 0 disables). A side over it is
# an OUTPUT RUNAWAY, exit 5, its output left unread. See out_mb.
#
# VELO_PARITY_MEM_MB=<n> caps every velo/program invocation below (default 2048;
# 0 disables). THE `timeout` CALLS ARE NOT THIS BOUND: they bound TIME, and a
# runaway ALLOCATION takes the whole box long before a timeout can fire.
# Measured 2026-08-14 — an emitter bug (a defer body that re-emitted itself)
# reached 3.1 GB in 2.2 SECONDS and, unbounded, 13.3 GB before the kernel
# OOM-killed it; RAM and swap were both exhausted and the dev session died with
# the box. The 60s bound below was never consulted, and could not have been.
#
# 2048 MB is generous rather than tight, and the headroom is measured, not
# guessed: the WHOLE examples/ corpus (145 programs) emits under a 32 MB cap and
# runs under a 64 MB one, so the default sits 30–60x above real need. That is
# deliberate — the cap exists to stop a BUG from killing the machine, not to
# police a budget, so it must never be the thing a growing program trips over
# first. A runaway is nowhere near this line: the one that caused it was at
# 3.1 GB two seconds in.
#
# MEASURE THE CEILING BY LOWERING THE CAP, never with `/usr/bin/time -v`. Its
# %M on this box reports 65 MB for `--emit-c examples/ack.velo`, whose true peak
# RSS (VmHWM in /proc/<pid>/status) is 3.7 MB — a ~17x overstatement, and it put
# a bogus number in this very comment until a review re-derived it. Halving the
# cap until the program dies costs one loop and measures the thing the cap
# actually bounds. Note %M and the cap are not even the same quantity (RSS vs
# address space), so a ratio between them is doubly meaningless.
set -u

# Both runs hash under one key, so a program that prints hash() agrees; a
# caller's VELO_HASH_SEED wins (docs/hash-flooding-design.md).
VELO_HASH_SEED=${VELO_HASH_SEED:-0}
export VELO_HASH_SEED

# The repo THIS script lives in (a build dir outside the tree has no git).
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." 2>/dev/null && pwd) || {
    echo "parity.sh: cannot locate the repo root" >&2
    exit 2
}
# The build tree whose velo and runtime archives are used; CMake passes the
# real one (VELO_BUILD_DIR=${CMAKE_BINARY_DIR}), by hand it is <repo>/build.
build=${VELO_BUILD_DIR:-$root/build}
# Overridable so the arm does not care what the build dir is called;
# CMake passes $<TARGET_FILE:velo>.
velo=${VELO_BIN:-$build/src/velo}
# The VM side runs after a cd into the scratch dir: a relative path (VELO_BIN,
# or a relative VELO_BUILD_DIR) must be made absolute here.
case $velo in
/*) ;;
*) velo=$(CDPATH= cd -- "$(dirname -- "$velo")" 2>/dev/null && pwd)/$(basename -- "$velo") ;;
esac

# Compile dirs go under the scratch root, never a bare `mktemp -d` (that is
# /tmp, a tmpfs = RAM; CLAUDE.md: build dirs on disk). The trap removes the
# current dir on EVERY exit path, incl. a signal or an early `exit`.
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
# VELO_PARITY_LIB_PATH (gitea #569 S0): a bare-soname `lib=` resolved by
# both runs; the whole contract is in the helper.
# shellcheck disable=SC1091
. "$root/tools/parity_lib_path.sh"
tmp=
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
driver=$root/tests/system/codegen_driver.c
cflags_file=$root/tools/codegen_parity.cflags
cc=${CC:-cc}
libdir=${VELO_PARITY_LIBDIR:-$(dirname -- "$velo")}

[ $# -ge 1 ] || {
    echo "usage: tools/parity.sh <prog.velo> [more.velo ...]" >&2
    exit 2
}
[ -x "$velo" ] || {
    echo "parity.sh: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}
[ -f "$cflags_file" ] || {
    echo "parity.sh: missing $cflags_file" >&2
    exit 2
}

# One flag per line, `#` comments and blanks skipped. Word-split deliberately.
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$libdir")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$libdir")
[ -n "$libs" ] || {
    echo "parity.sh: no libvelo_*.a under $libdir" >&2
    exit 2
}

# The memory cap (rationale in the header). Validated ONCE, loudly: a cap the
# shell silently refused to set is worse than no cap at all, because the whole
# point is that nothing downstream has to think about memory again — so an
# unsettable limit is an environment problem (2), not a warning to scroll past.
mem_mb=${VELO_PARITY_MEM_MB:-2048}
case $mem_mb in
'' | *[!0-9]*)
    echo "parity.sh: VELO_PARITY_MEM_MB must be a non-negative integer: $mem_mb" >&2
    exit 2
    ;;
esac
# WHICH CAGE. Decided ONCE, here, so that every run in a sweep is bounded the
# same way and a diagnostic can name the resource that was actually bounded.
# The PROBE is not re-spelled: tools/memcap.sh owns the one copy of "is
# `systemd-run --user --scope` usable here, and will it accept
# OOMPolicy=continue" — including the measured reason the policy is asked for
# first and fallen back from rather than assumed. That is the only thing this
# script takes from memcap.sh; run_capped stays local, because it carries the
# clamp-to-the-hard-limit policy and the RLIMIT_FSIZE knob that only it needs
# (the header says so, and still does).
#
# VELO_PARITY_NO_SCOPE=1 forces the `ulimit` arm — the arm a box with a
# session bus would otherwise never reach, which is exactly the box this is
# developed on. An unreachable arm is an untested arm.
. "$root/tools/memcap.sh"
# VELO_PARITY_NO_SCOPE=1 is an ALIAS for memcap's own knob, not a second
# opinion, and that is a correctness requirement rather than tidiness: the
# refusal below asks `velo_memcap_have_scope` whether the fallback is in use,
# so a script-local "no scope" that memcap.sh could not see would choose the
# `ulimit` cage AND be told the scope was available — the guard would go
# silent on exactly the configuration it exists for. One knob, one probe, one
# answer.
if [ "${VELO_PARITY_NO_SCOPE:-0}" = 1 ]; then
    VELO_MEMCAP_NO_SCOPE=1
    export VELO_MEMCAP_NO_SCOPE
fi
parity_cage=ulimit
parity_oom_policy=
if [ "$mem_mb" -ne 0 ] && velo_memcap_have_scope; then
    parity_cage=scope
    parity_oom_policy=${_velo_memcap_oom_policy:-}
elif velo_memcap_have_footprint; then
    # macOS: no RLIMIT_AS and no timeout(1); tools/macos_cage bounds both,
    # the clock even with the cap off.
    parity_cage=footprint
fi
# AND THE CAGE MUST BE A LEGAL ONE FOR THIS BINARY. Same refusal as the sweep
# gates, same copy of it, and this script needs it for a sharper reason than
# most: under the `ulimit` fallback an accel-linked velo dies before `main`
# with rc=1, and rc=1 from the emitter is EMIT DECLINED — exit 3, the one
# class this tool's own header calls ignorable. A review reproduced exactly
# that. Skipped when the cap is off, because then there is no cage to be
# illegal.
if [ "$mem_mb" -ne 0 ] && [ "$parity_cage" = ulimit ]; then
    velo_memcap_guard_binary "$velo"
fi

# A HARD LIMIT BELOW THE REQUEST IS NOT AN ERROR — it is a STRICTER cap, which
# is the thing being asked for. Treating it as fatal made the tool refuse to run
# in a container/CI with a modest RLIMIT_AS, and the only escape offered was
# `VELO_PARITY_MEM_MB=0`: run UNCAPPED, in the one environment that was already
# capping you. So clamp to the hard limit and say so; only a shell that cannot
# do `ulimit -v` at all is fatal, because there the sweep would be silently
# unbounded.
#
# SC3045: `ulimit -v` is outside POSIX, which is precisely what this checks —
# dash (this box's /bin/sh) and bash both honour it, measured.
if [ "$mem_mb" -ne 0 ] && [ "$parity_cage" = ulimit ]; then
    # shellcheck disable=SC3045
    hard_kb=$(ulimit -H -v 2>/dev/null) || hard_kb=''
    case $hard_kb in
    '')
        echo "parity.sh: this shell has no 'ulimit -v', so the cap cannot be set" >&2
        echo "  run under a shell that has it, or VELO_PARITY_MEM_MB=0 to opt out" >&2
        exit 2
        ;;
    unlimited | *[!0-9]*) ;;
    *)
        if [ "$hard_kb" -lt $((mem_mb * 1024)) ]; then
            # Never clamp to 0 — that is the spelling for "no cap", and
            # arriving there by rounding would disable the cap silently.
            mem_mb=$((hard_kb / 1024))
            [ "$mem_mb" -lt 1 ] && mem_mb=1
            echo "parity.sh: clamped to the shell's hard limit: ${mem_mb}MB" >&2
        fi
        ;;
    esac
    # shellcheck disable=SC3045
    if ! (ulimit -v $((mem_mb * 1024))) 2>/dev/null; then
        echo "parity.sh: cannot set a ${mem_mb}MB address-space cap" >&2
        echo "  VELO_PARITY_MEM_MB=0 runs uncapped — read the header first" >&2
        exit 2
    fi
fi

# The FILE bound, same shape as the memory one: an integer number of MB, 0 to
# opt out. Kept a separate knob because the two bound different things and a
# caller may well want one tight and the other loose — see run_capped's comment
# for why the default moved off 64 MB.
file_mb=${VELO_PARITY_FILE_MB:-2048}
case $file_mb in
'' | *[!0-9]*)
    echo "parity.sh: VELO_PARITY_FILE_MB must be a non-negative integer: $file_mb" >&2
    exit 2
    ;;
esac

# The STDOUT bound (MB; 0 opts out). Each side's stdout lands in a file in the
# compile dir and is read back into this shell only when it is at most this
# big. It is never command-substituted into a variable: the memory cap bounds
# the PROGRAM, the file cap bounds files the program writes, but `$(...)`
# grows THIS SHELL (a runaway printing native program reached 12 GB
# resident). A side over the bound is a runaway,
# reported like a timeout: no answer to compare, exit 5.
# The per-side CLOCK (seconds): a HANG GUARD, never a cost measure. A program
# that waits on real time says so with VELO_PARITY_RUN_SECS (the base, default
# 60); the clock used is that base scaled by the host's load and speed
# (tools/load_scale.sh, at most 8x; a caller under a ctest TIMEOUT lowers
# that with VELO_SCALE_TOTAL_CAP), so a busy box slows a run without timing
# it out. VELO_LOAD1=0 pins the scale to 1 (the selftest).
run_secs=${VELO_PARITY_RUN_SECS:-60}
# An all-zero value (0, 00) would mean no clock at all: refused with the rest.
case $run_secs in
'' | *[!0-9]*)
    run_secs=0
    ;;
esac
case $run_secs in
*[!0]*) ;;
*)
    echo "parity.sh: VELO_PARITY_RUN_SECS must be a positive integer (at least 1): ${VELO_PARITY_RUN_SECS:-}" >&2
    exit 2
    ;;
esac
. "$root/tools/load_scale.sh"
run_secs=$(velo_load_scale "$run_secs") || exit 2
out_mb=${VELO_PARITY_OUT_MB:-64}
case $out_mb in
'' | *[!0-9]*)
    echo "parity.sh: VELO_PARITY_OUT_MB must be a non-negative integer: $out_mb" >&2
    exit 2
    ;;
esac

# run_capped <secs-or-0> <argv...>
#
# Run a command under the cap and, when <secs> is nonzero, under a clock.
#
# THE CLOCK IS AN ARGUMENT NOW RATHER THAN PART OF THE COMMAND, and that is
# forced by the cgroup arm below, not by taste: a `timeout` placed INSIDE a
# systemd scope was measured returning a plain exit status for an OOM kill,
# which is exactly the signal the cage exists to produce (tools/memcap.sh's
# velo_memcap_run_scope carries the measurement). So the clock is hoisted
# OUTSIDE the scope here, the way every other caged runner in this tree
# hoists it. `0` means "no clock", which is what the emit site had and keeps.
#
# TWO ARMS, and which one runs is decided ONCE at startup (see $parity_cage).
#
#   scope  — the cgroup's MemoryMax, an RSS cap. PREFERRED, because RSS is the
#            resource a runaway actually consumes and address space is merely
#            what tends to correlate with it. MEASURED 2026-09-03: under
#            -DVELO_TENSOR_ACCEL=ON an OpenBLAS-linked `velo` reserves its
#            buffer pool in an ELF CONSTRUCTOR and needs > 4 GiB of ADDRESS
#            SPACE to reach `main` (ok at 6144 MB, fails at 4096) while its
#            peak RSS is unchanged at ~85 MB — so under the RLIMIT_AS arm
#            every invocation of this script died before main and the T6-2
#            note had to record `VELO_PARITY_MEM_MB=8192` as a by-hand
#            workaround. The RSS cap admits the reservation and still stops
#            the 2026-08-14 runaway at the same 2048 MB.
#   ulimit — RLIMIT_AS, exactly as before, wherever there is no systemd user
#            session. On such a box an accel-linked build fails loudly at the
#            cap; that is the honest outcome and this script cannot paper
#            over it.
#
# THE FILE BOUND RIDES BOTH ARMS: `ulimit -f` is not a memory limit and the
# cgroup does not replace it, so under the scope it is set by the shell
# INSIDE the scope. Its rationale is unchanged and stated below.
#
# A CAGE KILL IS NOT DISTINGUISHED FROM AN ORDINARY NONZERO here, under
# either arm, and that is not a regression: RLIMIT_AS made `malloc` fail and
# the program die however it liked, so this script has never been able to
# tell. It compares the two sides' output and status, and two sides that
# both died are a DIVERGE unless they died identically — the property the
# header's timeout paragraph already states.
run_capped() {
    _rc_secs=$1
    shift
    if [ "$parity_cage" = footprint ]; then
        _rc_inner='exec "$0" "$@"'
        if [ -n "${VELO_PARITY_DYLD_PATH:-}" ]; then
            # parity_lib_path.sh: SIP dropped it on the way into this shell.
            _rc_inner='DYLD_LIBRARY_PATH=$VELO_PARITY_DYLD_PATH; export DYLD_LIBRARY_PATH; '$_rc_inner
        fi
        if [ "$file_mb" -ne 0 ]; then
            _rc_inner="ulimit -f $((file_mb * 2048)); $_rc_inner"
        fi
        _rc_inner="ulimit -c 0; $_rc_inner"
        # Off is "far past anything": the cage takes no zero for either.
        _rc_mb=$mem_mb
        [ "$_rc_mb" -ne 0 ] || _rc_mb=1048576
        [ "$_rc_secs" -ne 0 ] || _rc_secs=86400
        "$_velo_memcap_fp" -m "$_rc_mb" -t "$_rc_secs" -- \
            /bin/sh -c "$_rc_inner" "$@"
        return $?
    fi
    if [ "$parity_cage" = scope ]; then
        # `sh -c '<script>' <argv0> <args...>`: $0 is the program and "$@"
        # its arguments, so nothing is re-quoted and a path with a space
        # survives. The `ulimit -f` is a LITERAL number spliced from a
        # validated integer knob, never from a filename.
        _rc_inner='exec "$0" "$@"'
        if [ "$file_mb" -ne 0 ]; then
            _rc_inner="ulimit -f $((file_mb * 2048)); $_rc_inner"
        fi
        _rc_inner="ulimit -c 0; $_rc_inner"
        if [ "$_rc_secs" -ne 0 ]; then
            # shellcheck disable=SC2086 # $parity_oom_policy: a FILE-LITERAL 0-or-2-word argument
            timeout "$_rc_secs" systemd-run --user --scope --quiet \
                -p MemoryMax="${mem_mb}M" -p MemorySwapMax=0 \
                $parity_oom_policy -- /bin/sh -c "$_rc_inner" "$@"
        else
            # shellcheck disable=SC2086 # see above
            systemd-run --user --scope --quiet \
                -p MemoryMax="${mem_mb}M" -p MemorySwapMax=0 \
                $parity_oom_policy -- /bin/sh -c "$_rc_inner" "$@"
        fi
        return $?
    fi
    (
        # A FILE bound as well as a memory one. The memory cap does not bound
        # OUTPUT, and this script writes the emitted C and each run's stderr
        # into the scratch-root compile dir (it WAS `mktemp -d` on /tmp, a tmpfs
        # = RAM, until gitea #475). A runaway that
        # PRINTS rather than allocates would fill the RAM disk that the
        # scratch-root rule in CLAUDE.md exists to protect, and that failure has
        # already ended a session once. Blocks are 512 B.
        #
        # THE NUMBER MOVED FROM 64 MB TO $file_mb, and the reason is the one
        # the memory cap's own header already states about itself: the cap
        # exists to stop a BUG from killing the machine, not to police a
        # budget, so it must never be the thing a legitimate program trips
        # over first. 64 MB became exactly that. RLIMIT_FSIZE is not a bound
        # on this script's temp files — it is a bound on every file the
        # PROGRAM UNDER TEST writes, `ftruncate` included, and a GUI program
        # legitimately makes an enormous one: GTK4-NATIVE measured Mesa
        # ftruncate'ing a SPARSE 1 GiB memfd for its renderer (strace:
        # `ftruncate(17, 1073741824) = -1 EFBIG`, then SIGXFSZ, rc 153 on
        # BOTH sides — which parity.sh correctly refused to call agreement).
        # Sparse: the 1 GiB is address space the driver reserves, not bytes
        # it writes, so the tmpfs was never at risk and the cap was
        # protecting nothing that run. The default matches VELO_PARITY_MEM_MB
        # deliberately — one number to reason about, and both are "far below
        # a machine-killer, far above real need". Raising the GLOBAL default
        # (rather than exporting VELO_PARITY_FILE_MB=2048 for the GUI rows
        # alone in run_tests.py) was a CHOICE, not the only option: the
        # narrower fix was on the table, and the global one won because
        # RLIMIT_FSIZE cannot tell a sparse ftruncate from real bytes on any
        # fixture, and command-substituted stdout — the runaway-LOG class the
        # old 64 MB was aimed at — was never bounded by this limit anyway.
        if [ "$file_mb" -ne 0 ]; then
            # shellcheck disable=SC3045 # `ulimit -f` is POSIX; -v below is not
            ulimit -f $((file_mb * 2048))
        fi
        if [ "$mem_mb" -ne 0 ]; then
            # shellcheck disable=SC3045 # see the note at the validation above
            ulimit -v $((mem_mb * 1024))
        fi
        if [ "$_rc_secs" -ne 0 ]; then
            exec timeout "$_rc_secs" "$@"
        fi
        exec "$@"
    )
}

# How the cap is NAMED in a diagnostic. With the cap disabled a run can still
# exhaust the environment's own limit, and "EXHAUSTED THE 0MB CAP" would send
# the reader looking for a cap this script did not set.
if [ "$mem_mb" -eq 0 ]; then
    cap_note="no cap set by this script — an environment limit"
elif [ "$parity_cage" = scope ]; then
    cap_note="${mem_mb}MB RSS cap (cgroup MemoryMax)"
elif [ "$parity_cage" = footprint ]; then
    cap_note="${mem_mb}MB physical-footprint cap (macos_cage)"
else
    cap_note="${mem_mb}MB cap"
fi

# Can each run be timed for its real wait status (gitea #465)? Probed by
# behaviour in memcap.sh; absent GNU time the rc>128 heuristic stays.
if velo_memcap_have_gnu_time; then
    have_time=true
else
    have_time=false
fi

first_rc=0
pass=0
skipped=0

# The stdin fixture, resolved ABSOLUTE and validated ONCE. Both are learned the
# hard way in one run: the programs execute after `cd "$tmp"`, so a relative
# path silently missed — and an unopenable fixture made both runs read nothing,
# produce identical empty output, and report `PARITY ok`. A gate that passes
# because its input vanished is the failure mode this whole tool exists to
# prevent, so it is fatal here rather than quiet.
pstdin=${VELO_PARITY_STDIN:-/dev/null}

# The shared argument words. No validation to do — any string is a legal
# argument list, including none — but it is resolved here beside the stdin
# fixture so both run-shaping inputs are read in one place.
pargs=${VELO_PARITY_ARGS:-}
case $pstdin in
/*) ;;
*) pstdin=$PWD/$pstdin ;;
esac
if [ ! -r "$pstdin" ] || [ -d "$pstdin" ]; then
    # A DIRECTORY is `-r` but read() on it is EISDIR, and the two runtimes
    # report that differently — so an environment mistake surfaced as
    # `DIVERGE … rc=5`, the tool's never-safe class and one worse than the
    # empty-fixture case this guard was added for. Not `-f`: the default
    # /dev/null is a character device. A FIFO is also wrong here (each run
    # opens the fixture independently, so the second blocks forever) but is
    # left to the caller — naming it costs a stat and the failure is loud.
    echo "parity: stdin fixture not usable: $pstdin" >&2
    exit 2
fi

porder=${VELO_PARITY_ORDER:-exact}
pgcheck=${VELO_PARITY_GCHECK:-0}
pgentrace=${VELO_PARITY_GEN_TRACE:-0}
pgencheck=${VELO_PARITY_GEN_CHECK:-0}
case $pgencheck in
0) ;;
1) pgentrace=1 ;;
*)
    echo "parity.sh: VELO_PARITY_GEN_CHECK must be 0 or 1: $pgencheck" >&2
    exit 2
    ;;
esac
trace_flag=''
case $pgentrace in
0) ;;
1)
    trace_flag=--trace-gen
    pgcheck=1
    ;;
*)
    echo "parity.sh: VELO_PARITY_GEN_TRACE must be 0 or 1: $pgentrace" >&2
    exit 2
    ;;
esac
case $porder in
exact) ;;
sorted) pgcheck=1 ;;
*)
    echo "parity.sh: VELO_PARITY_ORDER must be 'exact' or 'sorted': $porder" >&2
    exit 2
    ;;
esac

# The G-subsequence check (VELO_PARITY_GCHECK, see the header): prints the
# first violation in a stream and exits 1, else exits 0.
gcheck() {
    printf '%s\n' "$1" | awk '
        substr($0, 1, 1) == "@" {
            s = $0
            i = index(s, ":")
            if (i > 0) s = substr(s, 1, i - 1)
            n = split(s, a, ".")
            if (n < 2 || a[n] !~ /^[0-9]+$/) next
            k = substr(s, 1, length(s) - length(a[n]) - 1)
            if ((k in last) && a[n] + 0 <= last[k]) {
                print k " step " a[n] " after step " last[k]
                exit 1
            }
            last[k] = a[n] + 0
        }'
}
total=0

# Checked here, after usage / binary / lib validation and the 77 skip, so a
# full disk cannot mask those exit codes (2 / 77) with a bare 1.
velo_scratch_require_space 256
for f in "$@"; do
    total=$((total + 1))
    base=$(basename "$f" .velo)

    # A missing path is a USAGE problem (2), not a decline (3): the codes mean
    # "the backend refused this program" vs "you pointed me at nothing", and a
    # typo'd filename reporting DECLINED would read as a fact about the compiler.
    if [ ! -f "$f" ]; then
        echo "$base: NO SUCH FILE — $f" >&2
        [ "$first_rc" -eq 0 ] && first_rc=2
        continue
    fi
    # RESOLVE ONCE, and use the same absolute path on both sides. The two sides run
    # in different directories (the compiled program runs in $tmp so a
    # relative-path program sees its own scratch files), so a cwd-relative $f
    # reaches the emitter and the VM as two DIFFERENT files — which reports a
    # phantom DIVERGENCE, i.e. exactly the false signal this tool exists to avoid.
    case $f in
    /*) prog=$f ;;
    *) prog=$PWD/$f ;;
    esac
    tmp=$(mktemp -d "$VELO_SCRATCH/velo_parity_XXXXXX")

    # Status captured BEFORE any test: inside `if ! cmd; then`, `$?` is the
    # status of the NEGATED pipeline (0), not the emitter's — so the signal
    # check below would never fire. Written the obvious way once and caught by
    # planting a crash.
    # A main-less .velo is a MODULE, not a program: --emit-c refuses it by
    # design ("needs a `main` task"), and its nativeness is enforced through
    # every app that imports it — the merged program must lower whole. Skipping
    # it here is what lets this script be pointed at a DIRECTORY (apps-velo/
    # holds two programs and one module) instead of a hand-picked list, which is
    # the same reason count_native.sh has this rule and the same anti-pattern a
    # curated list would reintroduce: it goes stale the moment somebody adds a
    # file.
    if ! grep -qE "^task main[[:space:]]*\(" "$prog"; then
        echo "$base: SKIPPED (a module, not a program)"
        skipped=$((skipped + 1))
        rm -rf "$tmp"
        continue
    fi
    # shellcheck disable=SC2086 # $trace_flag is one word or none
    run_capped 0 "$velo" --emit-c $trace_flag "$prog" >"$tmp/prog.c" 2>"$tmp/emit.err"
    emit_rc=$?
    if [ "$emit_rc" -ne 0 ]; then
        # A CRASHED emitter is not a decline, and conflating them defeats the
        # point of having distinct codes: 3 is the SAFE class, the one a caller
        # may ignore. A SIGABRT (the park-count assert) or a SIGSEGV reported as
        # "EMIT DECLINED" reads as safe when it is a compiler bug on a legal
        # program — which is exactly how a `fail` in a select arm sat looking
        # benign until a review ran it. Shell reports a signal death as
        # 128+signo.
        if [ "$emit_rc" -gt 128 ]; then
            echo "$base: EMIT CRASHED (signal $((emit_rc - 128))) — $(head -1 "$tmp/emit.err")"
            first_rc=6 # deliberate override, not a missing guard — see above
            rm -rf "$tmp"
            continue
        fi
        # A RUNAWAY EMITTER IS NOT A DECLINE EITHER, and it hides better than a
        # crash does: cg_fail's out-of-memory path (codegen_alloc.c, codegen_cx.c)
        # exits 1 — the SAME status the decline path uses — so without this arm
        # the emitter that OOM-killed the box on 2026-08-14 reports as
        # "EMIT DECLINED", i.e. the one class the exit codes invite a caller to
        # ignore. Matching the diagnostic is safe: a decline never says this.
        if grep -q 'error: out of memory' "$tmp/emit.err"; then
            echo "$base: EMIT EXHAUSTED MEMORY ($cap_note) — runaway emitter, not a decline"
            first_rc=6 # deliberate override, same as the signal arm above
            rm -rf "$tmp"
            continue
        fi
        echo "$base: EMIT DECLINED — $(head -1 "$tmp/emit.err")"
        [ "$first_rc" -eq 0 ] && first_rc=3
        rm -rf "$tmp"
        continue
    fi
    printf '\n' >>"$tmp/prog.c"
    cat "$driver" >>"$tmp/prog.c"

    # The libraries THIS program's `@extern` bindings need, asked of the program
    # itself (`--link-libs` prints one -l per library ALIAS it uses). The
    # emitted C includes each header and calls the symbol directly, leaving the
    # library to the linker — so without this a binding to anything but libm
    # fails to link here while compiling perfectly. Derived, never listed: a
    # hardcoded list in this script and another in the CI harness would drift,
    # which is the twin this file's own cflags comment warns about.
    extra_libs=$("$velo" --link-libs "$prog" 2>/dev/null | tr '\n' ' ')
    # The -isystem sibling (T-INCLUDE): headers off the default path
    # (libpq-fe.h, girepository.h) made emitted C uncompilable HERE with
    # no tool to ask — the flag existed for the -l half only.
    extra_inc=$("$velo" --include-flags "$prog" 2>/dev/null | tr '\n' ' ')

    # …and whether this system HAS them. An `@extern` may name an optional
    # system library (sqlite3), so "cannot link it here" is a SKIP, not a
    # failure — the same posture the FFI-dependent cases already take, and the
    # same reason: a machine without the library is a supported configuration,
    # not a broken one. Probed by linking a trivial program, which is the only
    # answer that matches what the real link will do.
    # shellcheck disable=SC2086
    missing=$(parity_missing_libs "$cc" $extra_libs)
    if [ -n "$missing" ]; then
        echo "$base: SKIP (no$missing on this system)"
        # COUNTED as a skip, not dropped: the summary divides by the programs
        # it actually ran, and a skip that bypasses this made a fully clean run
        # print `0/3 ok` — which reads as a total failure. The same trap this
        # counter already exists for (see the module skip above).
        skipped=$((skipped + 1))
        rm -rf "$tmp"
        continue
    fi

    # The velo libs are mutually referencing: runtime_archives.sh --link groups
    # them where the linker needs it. CMake hands the CI harness a
    # correctly-ordered list instead.
    # shellcheck disable=SC2086
    if ! $cc $cflags -I "$root/include" $extra_inc "$tmp/prog.c" \
        $link_libs -lm -lpthread $extra_libs $parity_lib_path_flags \
        -o "$tmp/prog" 2>"$tmp/cc.err"; then
        # An `@extern` header this box does not have is a SKIP, like a
        # missing library above (gitea #665; parity_lib_path.sh says why
        # only a header the program itself binds can qualify).
        # shellcheck disable=SC2086
        absent=$(parity_absent_extern_header "$cc" "$prog" "$tmp/prog.c" \
            "$extra_inc" -I "$root/include" $parity_lib_path_flags)
        if [ -n "$absent" ]; then
            echo "$base: SKIP (no $absent header on this system — an @extern binding's own)"
            skipped=$((skipped + 1))
            rm -rf "$tmp"
            continue
        fi
        echo "$base: GENERATED C DID NOT COMPILE"
        head -15 "$tmp/cc.err"
        # The excerpt above is the FIRST 15 lines, and the warnings gcc
        # prints first can push every `error:` line out of it (gitea #591:
        # a known class-4 finding read as NEW). So print EVERY error line
        # after a marker, whatever came before it: tools/fuzz_smoke.sh
        # keys on the marker, and the log is a file so the read is bounded
        # by the head -50 (~one screen of errors, far past any real count).
        # The link step's generic `collect2: error: ld returned` line is
        # not a compile error (the `undefined reference` lines carry no
        # `error:`), so it is left out; a count past 50 is said, not hidden.
        echo "parity: every compile error:"
        grep 'error:' "$tmp/cc.err" | grep -v 'collect2: error: ld returned' \
            >"$tmp/cc.errs" || :
        head -50 "$tmp/cc.errs"
        nerr=$(wc -l <"$tmp/cc.errs")
        [ "$nerr" -le 50 ] || echo "parity: ($((nerr - 50)) more error lines not shown)"
        [ "$first_rc" -eq 0 ] && first_rc=4
        rm -rf "$tmp"
        continue
    fi

    # Run BOTH in the temp dir: a program that opens a file or an AF_UNIX socket
    # uses a RELATIVE path (the project's rule for portability), so the two sides
    # must share a cwd or they do not see the same filesystem.
    # EACH RUN REDIRECTS FROM THE FIXTURE ITSELF (resolved above). Sharing one
    # descriptor was a documented trap rather than a fixed one: the NATIVE run
    # drains a finite stdin and the VM run then gets EOF — a phantom DIVERGE,
    # the exact false signal this tool exists to prevent. It also kept the run
    # half of the apps-velo gate near-vacuous, since the only safe fixture was
    # /dev/null.
    # stderr goes to a FILE rather than /dev/null so the cap arm below can
    # read it, AND (gitea #361) so the PARITY arm further down can compare
    # the fault line each side printed to it.
    # UNQUOTED $pargs on purpose (and only here): the words are the program's
    # ARGUMENTS, so the shell's own splitting is the mechanism, not an
    # accident. Empty by default, in which case both lines are exactly what
    # they were. Note the expansion is also subject to PATHNAME EXPANSION —
    # VELO_PARITY_ARGS='*' becomes the temp dir's contents — which is harmless
    # here only because both runs glob in the SAME cwd and so still receive
    # identical words. A fixture that needs a literal glob character is the
    # case this cannot serve.
    # shellcheck disable=SC2086
    # EACH SIDE IS TIMED (gitea #465) so a signal death can be told from a
    # returned status above 128: GNU time reads the real wait status and
    # writes "Command terminated by signal N" to its -o file, which
    # velo_memcap_signal_of (memcap.sh, the one copy) parses. time passes the
    # program's status through, so rc is unchanged.
    nsigf=$tmp/native.time
    vsigf=$tmp/vm.time
    ntimer=''
    vtimer=''
    if $have_time; then
        ntimer="env LC_ALL=C $VELO_MEMCAP_GNU_TIME -o $nsigf"
        vtimer="env LC_ALL=C $VELO_MEMCAP_GNU_TIME -o $vsigf"
    fi
    # shellcheck disable=SC2086
    (cd "$tmp" && run_capped $run_secs $ntimer ./prog $pargs <"$pstdin" >"$tmp/native.out" 2>"$tmp/native.err")
    nrc=$?
    # shellcheck disable=SC2086
    (cd "$tmp" && run_capped $run_secs $vtimer "$velo" --quiet --print-result $trace_flag "$prog" $pargs <"$pstdin" >"$tmp/vm.out" 2>"$tmp/vm.err")
    vrc=$?
    # Read each side back only under the stdout bound (see out_mb): a side
    # over it stays on disk, unread, and the runaway arm below reports it.
    nbytes=$(wc -c <"$tmp/native.out")
    vbytes=$(wc -c <"$tmp/vm.out")
    runaway=false
    if [ "$out_mb" -ne 0 ] && {
        [ "$nbytes" -gt $((out_mb * 1048576)) ] ||
            [ "$vbytes" -gt $((out_mb * 1048576)) ]
    }; then
        runaway=true
        native=''
        vm=''
    else
        native=$(cat "$tmp/native.out")
        vm=$(cat "$tmp/vm.out")
    fi
    # The trace invariants (VELO_PARITY_GEN_CHECK) read each side's RAW
    # stream: the reaper's task-end frees below are a leak only here.
    ginv=''
    if [ "$pgencheck" = 1 ] && ! $runaway; then
        nflt=0
        vflt=0
        grep -q '^velo: .*runtime error' "$tmp/native.err" 2>/dev/null && nflt=1
        grep -q '^velo: .*runtime error' "$tmp/vm.err" 2>/dev/null && vflt=1
        # Read off each side's FILE (already under the stdout bound: this
        # block is skipped on a runaway); awk's status is checked, so a
        # missing or broken checker is a harness error, never a silent pass.
        ninv=$(awk -v faulted=$nflt -f "$root/tools/gen_trace_invariants.awk" "$tmp/native.out")
        nirc=$?
        vinv=$(awk -v faulted=$vflt -f "$root/tools/gen_trace_invariants.awk" "$tmp/vm.out")
        virc=$?
        if [ "$nirc" -gt 1 ] || [ "$virc" -gt 1 ]; then
            echo "parity.sh: tools/gen_trace_invariants.awk failed (native rc=$nirc, vm rc=$virc)" >&2
            exit 2
        fi
        if [ -n "$ninv$vinv" ]; then
            ginv="native='$ninv' vm='$vinv'"
        fi
    fi
    if [ "$pgentrace" = 1 ]; then
        # The reaper's task-end frees are a leak report, not an order (see
        # the header); `|| true`: a stream of nothing else is still valid.
        native=$(printf '%s\n' "$native" | grep -v '^@g[0-9]*\.[0-9]*:free .* why=task-end$' || true)
        vm=$(printf '%s\n' "$vm" | grep -v '^@g[0-9]*\.[0-9]*:free .* why=task-end$' || true)
    fi
    nsig=$(velo_memcap_signal_of "$nsigf")
    vsig=$(velo_memcap_signal_of "$vsigf")
    # "died" per side: the real signal when time recorded a status (its -o
    # file is non-empty); when time wrote nothing (absent, or itself killed,
    # e.g. a whole-scope cage kill) the rc>128 guess for THAT side -- two
    # non-answers are never agreement.
    ndied=false
    vdied=false
    if [ -s "$nsigf" ]; then
        [ -n "$nsig" ] && ndied=true
    elif [ "$nrc" -gt 128 ]; then
        ndied=true
    fi
    if [ -s "$vsigf" ]; then
        [ -n "$vsig" ] && vdied=true
    elif [ "$vrc" -gt 128 ]; then
        vdied=true
    fi
    # A LAUNCH FAILURE is 126 (not executable) / 127 (not found) from the
    # shell or from GNU time itself, but a program may also RETURN those
    # numbers (gitea #543: a main returning 127 on both sides is agreement).
    # With GNU time the evidence is time's own "cannot run" line on the
    # side's stderr, or an EMPTY time file (time itself never ran: a cage
    # kill); a status time passed through from a program that ran leaves
    # neither. Without GNU time the rc guess stays.
    nlaunch=false
    vlaunch=false
    if [ "$nrc" -eq 126 ] || [ "$nrc" -eq 127 ]; then
        if ! $have_time || [ ! -s "$nsigf" ] ||
            grep -q '^\([^ ]*/\)\{0,1\}g\{0,1\}time: cannot run ' "$tmp/native.err" 2>/dev/null; then
            nlaunch=true
        fi
    fi
    if [ "$vrc" -eq 126 ] || [ "$vrc" -eq 127 ]; then
        if ! $have_time || [ ! -s "$vsigf" ] ||
            grep -q '^\([^ ]*/\)\{0,1\}g\{0,1\}time: cannot run ' "$tmp/vm.err" 2>/dev/null; then
            vlaunch=true
        fi
    fi

    # A TIMEOUT ON BOTH SIDES IS NOT AGREEMENT. `timeout` exits 124, so two
    # programs that hang identically satisfy the equality below and were
    # reported as "PARITY ok (both '', rc=124)" — a green line for a program
    # that never produced an answer. Found pointing this at apps-velo/, whose
    # programs read stdin: with no redirect both sides blocked forever and the
    # run passed. Same class as reporting a crashed emitter as a decline: the
    # comparison is only meaningful over runs that FINISHED.
    # A RUN THAT HIT THE CAP IS THE SAME SHAPE AS A TIMEOUT: it produced no
    # answer, so there is nothing to compare, and the two sides do not even fail
    # alike. Measured under a deliberate cap: the VM exits 1 with
    # `velo: error: out of memory`, while the NATIVE program takes SIGSEGV with
    # an EMPTY stderr — an allocation OUTSIDE velo_cgalloc's own arena path
    # (an oversized malloc/mmap the cap kills directly) does not check its
    # result and never reaches the graceful, now-MESSAGED arena-exhaustion
    # fault gitea #361 covers (`velo: runtime error: out of memory`, cgobj.h's
    # velo_cgalloc_die). So this arm catches the VM side by its diagnostic,
    # and the native side surfaces through the DIVERGE arm below (139 vs 1),
    # which is already the never-safe class. Both land on 5; only the message
    # differs.
    if $runaway; then
        echo "$base: OUTPUT RUNAWAY (stdout over ${out_mb} MB: native ${nbytes} B rc=$nrc, vm ${vbytes} B rc=$vrc) — no answer to compare"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif grep -q 'error: out of memory' "$tmp/native.err" "$tmp/vm.err" 2>/dev/null; then
        echo "$base: RAN OUT OF MEMORY ($cap_note) (native rc=$nrc, vm rc=$vrc) — no answer to compare"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif [ "$nrc" -eq 124 ] || [ "$vrc" -eq 124 ]; then
        echo "$base: TIMED OUT (native rc=$nrc, vm rc=$vrc; clock ${run_secs} s) — no answer to compare"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif {
        $ndied && $vdied
    } || {
        $nlaunch && $vlaunch
    }; then
        # TWO DEATHS ARE NOT AN ANSWER, the same rule the timeout arm above
        # states, on the abnormal-exit axis. Both sides dying produces identical
        # EMPTY output and identical rc, which satisfies the equality test below
        # — `PARITY ok (both '', rc=139)`, exit 0. Reported by a review against
        # this file's own advice: the header tells you to find the ceiling by
        # halving the cap, and at 8 MB that loop returns a green line for a
        # program that never ran, i.e. a false floor from the prescribed
        # instrument. 126/127 is the shell's exec failure, which a cap can also
        # cause (told from a RETURNED 126/127 by the evidence above, gitea
        # #543). Note this is deliberately NOT "empty output and non-zero rc":
        # a program may legitimately exit non-zero and print nothing on both
        # backends, and that IS agreement.
        echo "$base: BOTH SIDES DIED ABNORMALLY (native rc=$nrc, vm rc=$vrc) — no answer to compare"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif [ -s "$nsigf" ] && [ -s "$vsigf" ] && { $ndied || $vdied; }; then
        # ONE SIDE DIED OF A SIGNAL (real wait status, gitea #465) and the
        # other did not: never agreement, even when the returned status
        # happens to equal 128+signal on the other side.
        echo "$base: DIVERGE one side died of a signal (native rc=$nrc sig=${nsig:-none}, vm rc=$vrc sig=${vsig:-none})"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif [ "$porder" = sorted ] &&
        [ "$(printf '%s\n' "$native" | LC_ALL=C sort)" = "$(printf '%s\n' "$vm" | LC_ALL=C sort)" ] &&
        [ "$nrc" = "$vrc" ]; then
        # VELO_PARITY_ORDER=sorted (DEC-570-7): the lines agree as a
        # multiset; compare the FIRST fault line, then the G orders.
        nfault=$(sed -n '/^velo: .*runtime error/{p;q;}' "$tmp/native.err" 2>/dev/null || true)
        vfault=$(sed -n '/^velo: .*runtime error/{p;q;}' "$tmp/vm.err" 2>/dev/null || true)
        ngv=$(gcheck "$native")
        vgv=$(gcheck "$vm")
        if [ "$nfault" != "$vfault" ]; then
            echo "$base: DIVERGE first fault line native='$nfault' vm='$vfault' (sorted stdout agreed, rc=$vrc)"
            [ "$first_rc" -eq 0 ] && first_rc=5
        elif [ -n "$ginv" ]; then
            echo "$base: DIVERGE gen-trace invariant violated: $ginv (sorted stdout agreed, rc=$vrc)"
            [ "$first_rc" -eq 0 ] && first_rc=5
        elif [ -n "$ngv$vgv" ]; then
            echo "$base: DIVERGE G-order violated: native='$ngv' vm='$vgv' (sorted stdout agreed, rc=$vrc)"
            [ "$first_rc" -eq 0 ] && first_rc=5
        else
            echo "$base: PARITY ok sorted (rc=$vrc; native '$native'; vm '$vm')"
            pass=$((pass + 1))
        fi
    elif [ "$porder" = exact ] && [ "$native" = "$vm" ] && [ "$nrc" = "$vrc" ]; then
        # THE STDERR FAULT LINE (gitea #361), compared only when stdout/rc
        # already agree: `<pos>: runtime error` (native) and `<pos>: runtime error: <msg>`
        # (VM) would otherwise pass as long as stdout stays empty on both
        # sides, which it always is for a fault. Anchored at the START of the
        # line and matched on the fixed `runtime error` LABEL (never on
        # severity or content) so this stays blind to everything else a run
        # can print to stderr — ASan's own diagnostics, a compiler warning
        # relayed from an earlier step, `--why-not-native` chatter. EVERY such
        # line is compared, in order: since gitea #544 S5 (DEC-544-5) an
        # explicit await of a faulted child prints the CHILD's own line
        # before the await's, so a run prints one line per observed fault in
        # the chain, and comparing only the first would see the innermost
        # child and be blind to every await above it. Empty-vs-empty (no
        # fault on either side) compares equal and changes nothing for the
        # common case.
        nfault=$(grep '^velo: .*runtime error' "$tmp/native.err" 2>/dev/null || true)
        vfault=$(grep '^velo: .*runtime error' "$tmp/vm.err" 2>/dev/null || true)
        gv=''
        if [ "$pgcheck" = 1 ]; then
            gv=$(gcheck "$vm")
        fi
        if [ "$nfault" = "$vfault" ] && [ -n "$ginv" ]; then
            echo "$base: DIVERGE gen-trace invariant violated: $ginv (stdout agreed: both '$vm', rc=$vrc)"
            [ "$first_rc" -eq 0 ] && first_rc=5
        elif [ "$nfault" = "$vfault" ] && [ -z "$gv" ]; then
            echo "$base: PARITY ok (both '$vm', rc=$vrc)"
            pass=$((pass + 1))
        elif [ "$nfault" = "$vfault" ]; then
            echo "$base: DIVERGE G-order violated on BOTH sides: '$gv' (stdout agreed: both '$vm', rc=$vrc)"
            [ "$first_rc" -eq 0 ] && first_rc=5
        else
            echo "$base: DIVERGE fault line native='$nfault' vm='$vfault' (stdout agreed: both '$vm', rc=$vrc)"
            [ "$first_rc" -eq 0 ] && first_rc=5
        fi
    else
        echo "$base: DIVERGE native='$native'(rc=$nrc) vm='$vm'(rc=$vrc)"
        [ "$first_rc" -eq 0 ] && first_rc=5
    fi
    rm -rf "$tmp"
done

# Skips are reported apart from the pass count: counting a module as a
# non-passing program made a fully clean apps-velo/ run print "2/3 ok", which
# reads as a failure.
if [ "$total" -gt 1 ]; then
    if [ "$skipped" -gt 0 ]; then
        echo "parity: $pass/$((total - skipped)) ok, $skipped module(s) skipped"
    else
        echo "parity: $pass/$total ok"
    fi
fi
exit "$first_rc"
