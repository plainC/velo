#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The tools/parity.sh pipeline, run under AddressSanitizer + LeakSanitizer: emit C,
# concatenate tests/system/codegen_driver.c, compile with -fsanitize=address
# against an INSTRUMENTED set of velo libs, run, and report any sanitizer finding.
# A sanitizer-clean run is then DIFFED against `velo --quiet --print-result`
# like tools/parity.sh (stdout, exit status, the `runtime error` fault lines):
# one run proves memory safety and parity. Apple's ASan has no LeakSanitizer
# (velo_memcap_have_lsan): on macOS the run is detect_leaks=0 and a green run
# ends "ASan clean (no LeakSanitizer on macOS: leaks unchecked)".
#
# WHY A SECOND SCRIPT, AND WHY INSTRUMENTED LIBS. The CI codegen-parity suite
# compiles without a sanitizer, so a LEAK or USE-AFTER-FREE in the emitted C cannot
# fail it — such a program prints the right answer and passes. Backlog #60 slice 3
# shipped two such defects past a fully green ladder (a leaked by-ref param region,
# and an adoption pool freed before the copy that read it); both were found by
# doing exactly what this script does.
#
# And it must be the LIBS, not just the generated C: ASan-linking only the emitted
# C against the NORMAL libs reports nothing, because the allocations originate
# inside them (measured — that was the first thing tried).
#
# THIS IS NOT THE CI ARM. It makes the manual rule one command; it does not make a
# defect of this class fail CI. The arm is described in docs/backlog-done.md (#60, complete), and
# registering this script as a ctest case with a build-asan fixture is its likely
# implementation.
#
# Build the instrumented libs once (the recipe is also in docs/backlog-done.md #60):
#
#     cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \
#           -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
#           -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address
#     cmake --build build-asan -j"$(nproc)"
#
# Usage:
#     tools/parity-asan.sh <prog.velo> [more.velo ...]
#
# VELO_CORES=<n> reaches the instrumented native run unchanged (gitea #447
# S1n), exactly as in tools/parity.sh: `VELO_CORES=8 tools/parity-asan.sh
# prog.velo` sanitizes the run with its `parallel for` children placed over 8
# cores — the cross-core shape a UAF or leak on the placed path would show in.
#
# VELO_PARITY_LIB_PATH (gitea #569 S0): the same bare-soname library search
# path as tools/parity.sh; tools/parity_lib_path.sh is the one copy.
#
# VELO_ASAN_VM_BIN names the VM reference run's binary (default
# $VELO_ASAN_BUILD/src/velo, else VELO_BIN); a test stub plants through it.
# VELO_PARITY_ASAN_DIFF=0 skips the native-vs-VM comparison; VELO_PARITY_ORDER=
# sorted compares stdout as a multiset (for VELO_CORES=N > 1); a native run
# that exits 77 (an environment skip), or a run under VELO_SHUTDOWN_DEADLINE_MS
# (the native owner gives up, the VM does not), is not compared.
#
# VELO_PARITY_OUT_MB=<n> (default 64): how much of a run's merged output is
# read back; past it the run is an OUTPUT RUNAWAY, exit 5 (see out_mb).
#
# A build-asan whose stamp is missing or names another tree is REFUSED (exit 2,
# naming tools/asan_rebuild.sh, which writes the stamp: tools/build_stamp.sh).
#
# Exit status: 0 if every program is sanitizer-clean AND agrees with the VM, else the FIRST failure code:
#     3  the C backend declined to emit
#     4  the instrumented build failed
#     5  native and the VM DISAGREE (a clean-sanitizer run whose stdout, exit
#        status or fault line differs), a sanitizer finding (leak, use-after-free, …), or a run that exhausted
#        the MEMORY CAP — which ASan reports in a line the finding-grep does NOT
#        match, so an unguarded runaway is announced as "ASan clean" (measured)
#        — or an OUTPUT RUNAWAY: the run's merged output past
#        VELO_PARITY_OUT_MB (default 64; 0 restores the old unbounded read),
#        left unread
#     6  the EMITTER exhausted the memory cap — a runaway emitter is a compiler
#        bug, never safe, and is kept out of 3 for the reason tools/parity.sh
#        spells out: the out-of-memory path exits 1, exactly like a decline
#    77  NO INSTRUMENTED BUILD — distinct from a usage error on purpose, because
#        ctest maps it to SKIPPED (SKIP_RETURN_CODE). A suite that skips cannot
#        fail, so the skip has to be VISIBLE rather than a silent pass.
#     2  usage problem (bad arguments, no velo binary, missing flag file)
set -u

# Both runs hash under one key, so a program that prints hash() agrees; a
# caller's VELO_HASH_SEED wins (docs/hash-flooding-design.md).
VELO_HASH_SEED=${VELO_HASH_SEED:-0}
export VELO_HASH_SEED

# The repo THIS script lives in (a build dir outside the tree has no git).
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." 2>/dev/null && pwd) || {
    echo "parity-asan.sh: cannot locate the repo root" >&2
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
# Overridable, but the default matches the documented recipe (and build-asan/ is
# already gitignored).
asan_dir=${VELO_ASAN_BUILD:-$root/build-asan}

[ $# -ge 1 ] || {
    echo "usage: tools/parity-asan.sh <prog.velo> [more.velo ...]" >&2
    exit 2
}
[ -x "$velo" ] || {
    echo "parity-asan.sh: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$asan_dir/src")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$asan_dir/src")
[ -n "$libs" ] || {
    # Say exactly what is missing and how to get it — an unhelpful link error here
    # is what makes people give up and skip the ASan run.
    echo "parity-asan.sh: no instrumented libs under $asan_dir/src." >&2
    echo "  cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \\" >&2
    echo "        -DCMAKE_C_FLAGS=\"-fsanitize=address -fno-omit-frame-pointer -g\" \\" >&2
    echo "        -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address" >&2
    echo "  cmake --build build-asan -j\"\$(nproc)\"" >&2
    # 77, not 2: ctest turns this into a visible SKIP rather than a pass.
    exit 77
}
# An instrumented tree built from another source tree links old libs against
# this tree's emitted C and certifies old code: refuse it (tools/build_stamp.sh).
rc=0
sh "$root/tools/build_stamp.sh" check asan || rc=$?
[ "$rc" -eq 0 ] || [ "$rc" -eq 77 ] || exit 2

[ -f "$cflags_file" ] || {
    echo "parity-asan.sh: missing $cflags_file" >&2
    exit 2
}

# The SAME flags the suite and tools/parity.sh use, so a shape that passes there
# is compiled the same way here — plus the sanitizer.
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')

# THE SAME cap tools/parity.sh takes, with the same default and the same
# rationale (a runaway allocation OOM-killed the box on 2026-08-14 while the
# `timeout` bound sat unconsulted) — but it CANNOT be applied the same way on
# both halves of this script, which is the one thing to know before touching it:
#
#   * `ulimit -v` (RLIMIT_AS) and ASan are INCOMPATIBLE. ASan reserves ~15 TB of
#     address space for shadow memory at startup, so ANY address-space cap makes
#     an instrumented binary die before `main` — it even names the cause:
#     "ReserveShadowMemoryRange failed ... Perhaps you're using ulimit -v".
#   * So the instrumented RUN is capped by ASan's own `hard_rss_limit_mb`, which
#     bounds RSS instead and kills the process cleanly when it is exceeded.
#
# THE TWO BOUNDS ARE NOT EQUALLY STRICT, and the difference is worth knowing
# before trusting this half as a limit. RLIMIT_AS is enforced by the kernel at
# the allocating call; `hard_rss_limit_mb` is POLLED by an ASan background
# thread (~100 ms), so it is best-effort — a program that finishes inside one
# interval is never checked (measured: at hard_rss_limit_mb=8, ack.velo still
# reported ASan clean), and a killed one overshoots slightly (2048Mb vs 2110Mb).
# Harmless for the runaway class this exists for, which allocates for seconds.
#
# The EMIT step normally runs the PLAIN velo, which takes `ulimit -v` happily —
# but VELO_BIN can point at an instrumented one, and then the cap would kill the
# emitter at startup and the failure would be read as a DECLINE. So sniff the
# binary once and pick the mechanism, rather than assuming which build this is.
#
# NO FILE CAP here, deliberately — the plain twin's `ulimit -f`
# (VELO_PARITY_FILE_MB in parity.sh) has never had a sibling in this script,
# and a leak/UAF hunt gains nothing from SIGXFSZ-killing a fixture that
# writes a big file. The run's OUTPUT is still bounded, by a pipe (see
# out_mb below and the run itself).
mem_mb=${VELO_PARITY_MEM_MB:-2048}
case $mem_mb in
'' | *[!0-9]*)
    echo "parity-asan.sh: VELO_PARITY_MEM_MB must be a non-negative integer: $mem_mb" >&2
    exit 2
    ;;
esac

# VELO_PARITY_OUT_MB (default 64): how much of a run's merged output this
# script reads back; past it the run is an OUTPUT RUNAWAY, exit 5. Same knob
# and meaning as parity.sh's; 0 restores the old unbounded read (on disk too,
# since this script sets no `ulimit -f`).
out_mb=${VELO_PARITY_OUT_MB:-64}
case $out_mb in
'' | *[!0-9]*)
    echo "parity-asan.sh: VELO_PARITY_OUT_MB must be a non-negative integer: $out_mb" >&2
    exit 2
    ;;
esac
# VELO_PARITY_ASAN_DIFF=0 turns the native-vs-VM comparison off (a memory
# measurement wants the sanitizer verdict alone: tools/memory_report.sh).
# VELO_PARITY_ORDER=sorted compares stdout as a multiset of lines, as in
# parity.sh, for a VELO_CORES=N > 1 run whose prints interleave.
asan_diff=${VELO_PARITY_ASAN_DIFF:-1}
porder=${VELO_PARITY_ORDER:-exact}
case $porder in
exact | sorted) ;;
*)
    echo "parity-asan.sh: VELO_PARITY_ORDER must be 'exact' or 'sorted': $porder" >&2
    exit 2
    ;;
esac
# One byte past the bound, so "over" is visible; 0 = no bound (head never cuts).
out_lim=9223372036854775807
[ "$out_mb" -ne 0 ] && out_lim=$((out_mb * 1048576 + 1))
# BOTH markers, because one of them misses. `__asan_init` is absent from a
# binary built with `-static-libasan` and then stripped, which is still fully
# instrumented — measured: plain velo has neither string, the recipe's
# build-asan velo has both, the static+stripped one has only `libasan`. Missing
# it is not a harmless mis-sniff: `ulimit -v` on an instrumented emitter kills
# it at startup with rc=1 and a message matching neither out-of-memory arm, so
# it lands on EMIT DECLINED — the ignorable class, the exact outcome this sniff
# exists to prevent. No false positive is possible from the tree: nothing in the
# repo, and not the plain binary, contains either string.
velo_is_asan=no
grep -qaE '__asan_init|libasan' "$velo" 2>/dev/null && velo_is_asan=yes
# THE PLAIN EMITTER'S CAGE IS THE CGROUP'S WHERE ONE EXISTS, `ulimit -v` where
# it does not — the same migration tools/parity.sh made, and for the same
# measured reason: under -DVELO_TENSOR_ACCEL=ON a plain `velo` links OpenBLAS,
# which reserves its buffer pool in an ELF CONSTRUCTOR and needs > 4 GiB of
# ADDRESS SPACE to reach `main` while using ~85 MB of RSS. Under RLIMIT_AS it
# died at startup with rc=1, and rc=1 from the emitter is EMIT DECLINED — the
# ignorable class, which is exactly the outcome the `velo_is_asan` sniff below
# already exists to prevent from the other direction. The probe is
# tools/memcap.sh's one copy. VELO_PARITY_NO_SCOPE=1 forces the `ulimit` arm
# so it stays reachable on a box that has a session bus.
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
    # macOS: no RLIMIT_AS and no timeout(1); tools/macos_cage counts dirty
    # pages, so it is legal for an instrumented or BLAS-linked binary alike,
    # and it keeps the clock even with the cap off.
    parity_cage=footprint
fi
# AND THE CAGE MUST BE A LEGAL ONE FOR THIS BINARY — the plain arm's twin of
# the ASan rule two paragraphs down, and the same shared refusal the sweep
# gates use. Only the PLAIN arm can be caught by it: an instrumented $velo is
# capped by ASan's own hard_rss_limit_mb, which bounds RSS and is therefore
# already legal for a CBLAS-linked binary.
if [ "$mem_mb" -ne 0 ] && [ "$velo_is_asan" = no ] &&
    [ "$parity_cage" = ulimit ]; then
    velo_memcap_guard_binary "$velo"
fi
# SC3045: `ulimit -v` is outside POSIX, which is what this check is for — dash
# and bash both honour it (measured); a shell that does not says so here rather
# than running an uncapped sweep.
# shellcheck disable=SC3045
if [ "$mem_mb" -ne 0 ] && [ "$velo_is_asan" = no ] &&
    [ "$parity_cage" = ulimit ] &&
    ! (ulimit -v $((mem_mb * 1024))) 2>/dev/null; then
    echo "parity-asan.sh: cannot set a ${mem_mb}MB address-space cap" >&2
    echo "  VELO_PARITY_MEM_MB=0 runs uncapped — read the header first" >&2
    exit 2
fi

# The clock for a run_capped_emit call: empty for the emit step (unclocked),
# `timeout 120` for the VM reference run, set around that one call. It sits
# OUTSIDE the cgroup scope, as the cap rules require.
cap_clock=

# Cap the EMIT step and the VM reference run. An instrumented $velo gets
# ASan's RSS limit instead of a kernel one, for the reason above, and no leak
# check (the reference run judges output, not memory); 0 means the caller opted
# out.
run_capped_emit() {
    if [ "$mem_mb" -eq 0 ] && [ "$parity_cage" != footprint ]; then
        $cap_clock "$@"
    elif [ "$parity_cage" = footprint ]; then
        # macOS has no timeout(1): the cage keeps the clock, `timeout <s>` in
        # cap_clock becomes -t, and off is "far past anything" (it takes no
        # zero for either).
        _ce_secs=86400
        case $cap_clock in
        timeout\ *) _ce_secs=${cap_clock#timeout } ;;
        esac
        _ce_mb=$mem_mb
        [ "$_ce_mb" -ne 0 ] || _ce_mb=1048576
        # SIP drops DYLD_LIBRARY_PATH on its way through /bin/sh: put it back
        # from parity_lib_path.sh's copy, so the VM's @extern dlopen finds
        # a VELO_PARITY_LIB_PATH library.
        _ce_sh='ulimit -c 0; exec "$0" "$@"'
        if [ -n "${VELO_PARITY_DYLD_PATH:-}" ]; then
            _ce_sh='DYLD_LIBRARY_PATH=$VELO_PARITY_DYLD_PATH; export DYLD_LIBRARY_PATH; '$_ce_sh
        fi
        if [ "$velo_is_asan" = yes ]; then
            ASAN_OPTIONS=${ASAN_OPTIONS:+$ASAN_OPTIONS:}detect_leaks=0 \
                "$_velo_memcap_fp" -m "$_ce_mb" -t "$_ce_secs" -- \
                /bin/sh -c "$_ce_sh" "$@"
        else
            "$_velo_memcap_fp" -m "$_ce_mb" -t "$_ce_secs" -- \
                /bin/sh -c "$_ce_sh" "$@"
        fi
    elif [ "$velo_is_asan" = yes ]; then
        ASAN_OPTIONS=${ASAN_OPTIONS:+$ASAN_OPTIONS:}detect_leaks=0:hard_rss_limit_mb=$mem_mb $cap_clock "$@"
    elif [ "$parity_cage" = scope ]; then
        # `sh -c '<script>' <argv0> <args...>`: $0 is the program and "$@" its
        # arguments, so nothing is re-quoted.
        # shellcheck disable=SC2086 # $parity_oom_policy: a FILE-LITERAL 0-or-2-word argument
        $cap_clock systemd-run --user --scope --quiet \
            -p MemoryMax="${mem_mb}M" -p MemorySwapMax=0 \
            $parity_oom_policy -- /bin/sh -c 'ulimit -c 0; exec "$0" "$@"' "$@"
    else
        (
            # shellcheck disable=SC3045 # see the note at the validation above
            ulimit -v $((mem_mb * 1024))
            exec $cap_clock "$@"
        )
    fi
}

# How the cap is NAMED in a diagnostic; see tools/parity.sh — with the cap off,
# "EXHAUSTED THE 0MB CAP" would send the reader hunting for a cap nobody set.
if [ "$mem_mb" -eq 0 ]; then
    cap_note="no cap set by this script — an environment limit"
elif [ "$velo_is_asan" = no ] && [ "$parity_cage" = scope ]; then
    cap_note="${mem_mb}MB RSS cap (cgroup MemoryMax)"
elif [ "$velo_is_asan" = no ] && [ "$parity_cage" = footprint ]; then
    cap_note="${mem_mb}MB physical-footprint cap (macos_cage)"
else
    cap_note="${mem_mb}MB cap"
fi

# bounded_run <tag> <argv...>: run argv in $tmp (stdin from the fixture) and
# leave its stdout in $tmp/<tag>.sout, stderr in $tmp/<tag>.err (each read
# through `head -c "$out_lim"`, the harness's own bound; stderr rides a fifo
# so the same bound applies) and its status in $tmp/<tag>.rc. A pipe, not a
# file cap, because this script deliberately sets no `ulimit -f`: past the
# bound `head` exits; the driver ignores SIGPIPE
# (tests/system/codegen_driver.c), so the program sees EPIPE and normally runs
# on to its clock, rc 124, but the runaway arm is checked first, so the
# report is still exit 5. The status rides out through a file, the pipe's
# being head's.
bounded_run() {
    _br_tag=$1
    shift
    mkfifo "$tmp/$_br_tag.errpipe"
    head -c "$out_lim" <"$tmp/$_br_tag.errpipe" >"$tmp/$_br_tag.err" &
    _br_job=$!
    (
        # The writer end opens FIRST: any early exit below closes it, so the
        # reader above sees EOF instead of waiting for a writer forever.
        exec 3>"$tmp/$_br_tag.errpipe"
        cd "$tmp" || exit 2
        {
            "$@" <"$pstdin" 2>&3 3>&-
            echo $? >"$tmp/$_br_tag.rc"
        } | head -c "$out_lim" >"$tmp/$_br_tag.sout" 3>&-
    )
    wait "$_br_job"
}

first_rc=0
clean=0
total=0
# Leaks are checked wherever ASan has LeakSanitizer; without it (macOS) the
# run checks memory errors and parity only, and its last lines say so.
if velo_memcap_have_lsan; then
    detect_leaks=1
    leak_note=
else
    detect_leaks=0
    leak_note=", leaks unchecked"
fi
# Programs this run did not judge (a MODULE, or one naming a library this
# system lacks). Counted so the summary can divide by what was actually run —
# without it a fully clean run over skipped programs prints `0/N clean`, which
# reads as a total failure. parity.sh carries the same counter for the same
# reason.
skipped=0

# THE SAME stdin fixture parity.sh takes, resolved and validated identically —
# the two scripts must not disagree about what a run is fed, for the same reason
# they share tools/codegen_parity.cflags: a hand run can be neither laxer nor
# stricter than the suite. A directory is `-r` but read()s EISDIR; /dev/null (the
# default) is a character device, so `-f` would be wrong.
pstdin=${VELO_PARITY_STDIN:-/dev/null}
case $pstdin in
/*) ;;
*) pstdin=$PWD/$pstdin ;;
esac
if [ ! -r "$pstdin" ] || [ -d "$pstdin" ]; then
    echo "parity-asan: stdin fixture not usable: $pstdin" >&2
    exit 2
fi

# THE SAME argument words parity.sh takes, for the same "must not disagree"
# reason: a shape whose behaviour depends on its arguments must be instrumented
# under the arguments the plain run used, or the ASan arm is checking a
# different program. Empty by default; no validation, since any string is a
# legal argument list.
pargs=${VELO_PARITY_ARGS:-}

# Checked here, after usage / binary / lib validation and the 77 skip, so a
# full disk cannot mask those exit codes (2 / 77) with a bare 1.
velo_scratch_require_space 256
# An OpenCL program adds protect_shadow_gap=0 to ASAN_OPTIONS for its own
# runs only: each iteration starts from the caller's value.
caller_asan_set=${ASAN_OPTIONS+set}
caller_asan=${ASAN_OPTIONS-}
for f in "$@"; do
    if [ -n "$caller_asan_set" ]; then
        ASAN_OPTIONS=$caller_asan
    else
        unset ASAN_OPTIONS
    fi
    total=$((total + 1))
    base=$(basename "$f" .velo)

    if [ ! -f "$f" ]; then
        echo "$base: NO SUCH FILE — $f" >&2
        [ "$first_rc" -eq 0 ] && first_rc=2
        continue
    fi
    # Resolved once; see the note in tools/parity.sh (the program runs in $tmp, so a
    # cwd-relative path would name two different files).
    case $f in
    /*) prog=$f ;;
    *) prog=$PWD/$f ;;
    esac
    tmp=$(mktemp -d "$VELO_SCRATCH/velo_parity_asan_XXXXXX")

    # A main-less .velo is a MODULE, not a program — the same rule parity.sh and
    # count_native.sh apply, mirrored here so the two pipelines cannot disagree
    # about what a directory contains. examples/ has no such file today; the day
    # somebody adds a shared module there, this script would have reported a
    # DECLINE for it while parity.sh skipped it.
    if ! grep -qE "^task main[[:space:]]*\(" "$prog"; then
        echo "$base: SKIPPED (a module, not a program)"
        rm -rf "$tmp"
        continue
    fi
    run_capped_emit "$velo" --emit-c "$prog" >"$tmp/prog.c" 2>"$tmp/emit.err"
    emit_rc=$?
    if [ "$emit_rc" -ne 0 ]; then
        # A CRASHED emitter is not a decline — the arm tools/parity.sh has had
        # all along, mirrored here because this script's comments now claim the
        # two behave alike and its header documents 6. Shell reports a signal
        # death as 128+signo.
        if [ "$emit_rc" -gt 128 ]; then
            echo "$base: EMIT CRASHED (signal $((emit_rc - 128))) — $(head -1 "$tmp/emit.err")"
            first_rc=6
            rm -rf "$tmp"
            continue
        fi
        # AN ASAN BINARY UNDER AN ADDRESS-SPACE CAP is an environment fault, not
        # a decline: it dies at startup with rc=1 and names the cause itself.
        # Reachable only if the sniff above missed (a stripped -static-libasan
        # build), and without this arm it reports as the ignorable class.
        if grep -qE 'ReserveShadowMemoryRange|Perhaps you.re using ulimit' \
            "$tmp/emit.err"; then
            echo "$base: INSTRUMENTED EMITTER KILLED BY THE ADDRESS-SPACE CAP" >&2
            echo "  \$VELO_BIN looks ASan-built but was not detected; set VELO_PARITY_MEM_MB=0" >&2
            [ "$first_rc" -eq 0 ] && first_rc=2
            rm -rf "$tmp"
            continue
        fi
        # Same arm, same reason, as tools/parity.sh: the emitter's out-of-memory
        # path exits 1, byte-for-byte a decline, so a runaway emitter reports as
        # the one class a caller may ignore unless it is told apart by hand.
        if grep -qE 'error: out of memory|hard rss limit exhausted' "$tmp/emit.err"; then
            echo "$base: EMIT EXHAUSTED MEMORY ($cap_note) — runaway emitter, not a decline"
            first_rc=6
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

    # The libraries THIS program's `@extern` bindings need, and whether this
    # system has them — the SAME seam tools/parity.sh uses, and it has to be
    # here for the same reason: the emitted C calls the symbol directly and
    # leaves the library to the linker. This file was the one that got missed,
    # and the gate said so (`sqlite3: INSTRUMENTED BUILD FAILED`) — worth
    # remembering that "add the seam to the harnesses" means ALL of them.
    extra_libs=$("$velo" --link-libs "$prog" 2>/dev/null | tr '\n' ' ')
    # The -isystem sibling (T-INCLUDE): headers off the default path
    # (libpq-fe.h, girepository.h) made emitted C uncompilable HERE with
    # no tool to ask — the flag existed for the -l half only.
    extra_inc=$("$velo" --include-flags "$prog" 2>/dev/null | tr '\n' ' ')
    # shellcheck disable=SC2086
    missing=$(parity_missing_libs "$cc" $extra_libs)
    if [ -n "$missing" ]; then
        echo "$base: SKIP (no$missing on this system)"
        skipped=$((skipped + 1))
        rm -rf "$tmp"
        continue
    fi

    # shellcheck disable=SC2086
    if ! $cc $cflags -g -fsanitize=address -fno-omit-frame-pointer \
        -I "$root/include" $extra_inc "$tmp/prog.c" \
        $link_libs -lm -lpthread $extra_libs $parity_lib_path_flags \
        -o "$tmp/prog" 2>"$tmp/cc.err"; then
        # An absent `@extern` header is a SKIP, as in tools/parity.sh
        # (gitea #665).
        # shellcheck disable=SC2086
        absent=$(parity_absent_extern_header "$cc" "$prog" "$tmp/prog.c" \
            "$extra_inc" -I "$root/include" $parity_lib_path_flags)
        if [ -n "$absent" ]; then
            echo "$base: SKIP (no $absent header on this system — an @extern binding's own)"
            skipped=$((skipped + 1))
            rm -rf "$tmp"
            continue
        fi
        echo "$base: INSTRUMENTED BUILD FAILED"
        head -15 "$tmp/cc.err"
        [ "$first_rc" -eq 0 ] && first_rc=4
        rm -rf "$tmp"
        continue
    fi

    # detect_leaks explicitly: LeakSanitizer is on by default on Linux but not
    # everywhere, and a silent no-leak-checking run is the worst outcome here —
    # it looks exactly like a clean one.
    # hard_rss_limit_mb is the cap for this half (see the header): an
    # address-space limit would kill an instrumented binary before main.
    # Prefix any caller-exported ASAN_OPTIONS rather than replacing it: a plain
    # assignment silently dropped whatever the caller had set.
    asan_opts=${ASAN_OPTIONS:+$ASAN_OPTIONS:}detect_leaks=$detect_leaks
    [ "$mem_mb" -ne 0 ] && asan_opts=$asan_opts:hard_rss_limit_mb=$mem_mb
    # UNQUOTED $pargs on purpose: the words are the program's ARGUMENTS, so
    # the shell's own splitting is the mechanism. Empty by default, in which
    # case this line is exactly what it was. It is subject to PATHNAME
    # EXPANSION too — see parity.sh's copy of this note, which the two must
    # keep agreeing with.
    # shellcheck disable=SC2086
    # The run's merged output goes through `head -c` into a file, never
    # straight into `$(...)`: command substitution grows THIS shell, which no
    # cap covers, and a runaway printing for its 120 s took a session down
    # through parity.sh's twin of this line (2026-10-16). A pipe, not a file
    # cap, because this script deliberately sets no `ulimit -f` (see above):
    # past the bound `head` exits; the driver ignores SIGPIPE
    # (tests/system/codegen_driver.c), so the program sees EPIPE and normally
    # runs on to the 120 s clock. Its rc is then 124, but the runaway arm is
    # checked first, so the report is still exit 5. The status rides out
    # through a file, the pipe's being head's.
    # stdout and stderr are kept APART (see bounded_run): the parity compare
    # below reads stdout alone, the sanitizer checks the two merged.
    # shellcheck disable=SC2086
    # A program that binds OpenCL gets the driver suppressions
    # (tests/system/scripts/opencl_lsan.supp, the one list tools/opencl_gate.sh
    # shares): a leak is suppressed when ANY frame is in libOpenCL, so a velo
    # HOST-heap leak is still reported but a driver object velo forgot to
    # release (a missed clRelease*) is not seen here. Detected by the program
    # file's own text: a program reaching gpu.opencl through another module is
    # not.
    lsan_opts=${LSAN_OPTIONS:-}
    opencl_supp=$root/tests/system/scripts/opencl_lsan.supp
    if grep -qE 'gpu\.opencl|gpu import opencl' "$f" 2>/dev/null; then
        case $lsan_opts in
        *"$opencl_supp"*) ;;
        *) lsan_opts=${lsan_opts:+$lsan_opts:}suppressions=$opencl_supp ;;
        esac
        # NVIDIA's ICD maps into ASan's shadow gap (as in tools/cuda_gate.sh).
        asan_opts=$asan_opts:protect_shadow_gap=0
        ASAN_OPTIONS=${ASAN_OPTIONS:+$ASAN_OPTIONS:}protect_shadow_gap=0
        export ASAN_OPTIONS
    fi
    bounded_run run env ASAN_OPTIONS=$asan_opts LSAN_OPTIONS=$lsan_opts timeout 120 ./prog $pargs
    # No run.rc means the `cd` failed before the run: status lost, not a
    # SIGPIPE, so not 141.
    run_rc=$(cat "$tmp/run.rc" 2>/dev/null || echo 2)
    sout_bytes=$(wc -c <"$tmp/run.sout")
    serr_bytes=$(wc -c <"$tmp/run.err")
    if [ "$out_mb" -ne 0 ] && { [ "$sout_bytes" -gt $((out_mb * 1048576)) ] ||
        [ "$serr_bytes" -gt $((out_mb * 1048576)) ]; }; then
        echo "$base: OUTPUT RUNAWAY (over ${out_mb} MB, rc=$run_rc) — not a clean run"
        [ "$first_rc" -eq 0 ] && first_rc=5
        rm -rf "$tmp"
        continue
    fi
    cat "$tmp/run.sout" "$tmp/run.err" >"$tmp/run.out"
    out=$(cat "$tmp/run.out")
    # THE CAP LINE IS NOT AN `ERROR:` LINE. ASan announces it as
    # "AddressSanitizer: hard rss limit exhausted (2048Mb vs 2059Mb)", which the
    # finding-grep below does not match — so a program that ate the cap fell
    # straight through to "ASan clean". Measured, not predicted, and it is the
    # same silent-pass shape this script exists to close: checked FIRST, so a
    # runaway can never be reported as the clean case.
    # A run the 120 s clock killed (124) printed nothing the grep below knows,
    # so it fell through to "ASan clean": checked first, like the cap line.
    if [ "$run_rc" -eq 124 ]; then
        echo "$base: ASAN RUN TIMED OUT (120 s) — not a clean run"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif printf '%s' "$out" | grep -q 'hard rss limit exhausted'; then
        echo "$base: EXHAUSTED MEMORY ($cap_note) — runaway allocation, not a clean run"
        printf '%s\n' "$out" | grep -i 'hard rss limit' | head -2
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif printf '%s' "$out" | grep -q 'LeakSanitizer has encountered a fatal error'; then
        echo "$base: LSAN UNAVAILABLE — not a clean run"
        [ "$first_rc" -eq 0 ] && first_rc=5
    elif printf '%s' "$out" | grep -qE 'ERROR: (Address|Leak)'; then
        echo "$base: SANITIZER FINDING"
        # The SUMMARY line is printed on its OWN, after the frames: a leak
        # report's stacks are long enough that the cut below dropped it, and
        # tools/memory_report.sh reads the leaked-byte count from that line.
        printf '%s\n' "$out" | grep -E 'ERROR:|#[0-9]+ 0x' | head -13
        printf '%s\n' "$out" | grep -E 'SUMMARY:' | head -1
        [ "$first_rc" -eq 0 ] && first_rc=5
    else
        # CLEAN OF FINDINGS IS HALF THE CLAIM. The run's stdout, exit status and
        # runtime-error lines must also equal `velo --quiet --print-result`'s,
        # tools/parity.sh's contract: a native run that silently DIVERGES
        # prints the right shape and trips no sanitizer. The VM side is the
        # instrumented velo (see below), caged and clocked; a side that cannot answer is exit 5
        # like parity.sh's.
        verdict=ok
        not_compared=
        if [ "$asan_diff" = 0 ]; then
            not_compared="VELO_PARITY_ASAN_DIFF=0"
        elif [ -n "${VELO_SHUTDOWN_DEADLINE_MS:-}" ]; then
            # The native owner GIVES UP at the deadline (the driver reads it);
            # the VM run has no such deadline, so the orders differ by design.
            not_compared="shutdown-deadline run"
        elif [ "$run_rc" -eq 77 ]; then
            # An environment skip (cuda_hello without a usable GPU under ASan,
            # tools/cuda_gate.sh): the native run answered nothing.
            not_compared="native run skipped itself, rc 77"
        else
            # THE VM RUNS FROM THE INSTRUMENTED TREE when it has a velo: the
            # two sides must share a build configuration, or an accelerated
            # (BLAS) plain VM and the unaccelerated instrumented libs differ in
            # the last float digits (grad_descent). Its ASan options are the
            # cap arm's: no leak check, an RSS limit.
            vm_bin=$velo
            vm_was_asan=$velo_is_asan
            vm_cand=${VELO_ASAN_VM_BIN:-$asan_dir/src/velo}
            if [ -x "$vm_cand" ]; then
                vm_bin=$vm_cand
                # Sniffed like $velo: a plain binary keeps the cgroup cage.
                velo_is_asan=no
                grep -qaE '__asan_init|libasan' "$vm_cand" 2>/dev/null &&
                    velo_is_asan=yes
            fi
            cap_clock='timeout 120'
            # shellcheck disable=SC2086
            bounded_run vm run_capped_emit "$vm_bin" --quiet --print-result "$prog" $pargs
            cap_clock=
            velo_is_asan=$vm_was_asan
            vm_rc=$(cat "$tmp/vm.rc" 2>/dev/null || echo 2)
            lim=$((out_mb * 1048576))
            if [ "$out_mb" -ne 0 ] &&
                { [ "$(wc -c <"$tmp/vm.sout")" -gt "$lim" ] ||
                    [ "$(wc -c <"$tmp/vm.err")" -gt "$lim" ]; }; then
                echo "$base: OUTPUT RUNAWAY on the VM side (over ${out_mb} MB) — no answer to compare"
                verdict=bad
            elif [ "$vm_rc" -eq 124 ]; then
                echo "$base: VM RUN TIMED OUT (120 s) — no answer to compare"
                verdict=bad
            elif grep -qE 'error: out of memory|hard rss limit exhausted' "$tmp/vm.err" 2>/dev/null; then
                echo "$base: VM RAN OUT OF MEMORY ($cap_note) — no answer to compare"
                verdict=bad
            elif grep -qE 'ERROR: (Address|Leak)Sanitizer' "$tmp/vm.err" 2>/dev/null; then
                echo "$base: VM SIDE SANITIZER FINDING (not the native run) — no answer to compare"
                grep -E 'ERROR:|SUMMARY:' "$tmp/vm.err" | head -2
                verdict=bad
            else
                # An HTTP `Date:` header is wall-clock, and the two runs are
                # seconds apart under ASan: masked on both sides.
                vm_out=$(sed 's/^Date: .*/Date: -/' "$tmp/vm.sout")
                native_out=$(sed 's/^Date: .*/Date: -/' "$tmp/run.sout")
                nfault=$(grep '^velo: .*runtime error' "$tmp/run.err" 2>/dev/null || true)
                vfault=$(grep '^velo: .*runtime error' "$tmp/vm.err" 2>/dev/null || true)
                same_out=no
                if [ "$porder" = sorted ]; then
                    [ "$(printf '%s\n' "$native_out" | LC_ALL=C sort)" = "$(printf '%s\n' "$vm_out" | LC_ALL=C sort)" ] && same_out=yes
                else
                    [ "$native_out" = "$vm_out" ] && same_out=yes
                fi
                if [ "$same_out" = no ] || [ "$run_rc" != "$vm_rc" ]; then
                    echo "$base: DIVERGE native='$native_out'(rc=$run_rc) vm='$vm_out'(rc=$vm_rc)"
                    verdict=bad
                elif [ "$nfault" != "$vfault" ]; then
                    echo "$base: DIVERGE fault line native='$nfault' vm='$vfault' (stdout agreed: both '$vm_out', rc=$vm_rc)"
                    verdict=bad
                fi
            fi
        fi
        if [ "$verdict" = bad ]; then
            [ "$first_rc" -eq 0 ] && first_rc=5
            rm -rf "$tmp"
            continue
        fi
        if [ -n "$not_compared" ]; then
            echo "$base: ASan clean, parity NOT compared ($not_compared) (result '$(printf '%s' "$out" | head -1)')"
        else
            echo "$base: ASan clean, PARITY ok (result '$(printf '%s' "$out" | head -1)')"
        fi
        # A caller's LSAN_OPTIONS=suppressions=<file> can make a DELIBERATE
        # leak pass; say which templates fired, so a caller can require that
        # the edge it suppresses was actually reached. One line per template:
        #     <prog>: LSan suppressed <template> (<count> allocations)
        printf '%s\n' "$out" | awk -v b="$base" '
            /^Suppressions used:/ { on = 1; next }
            on && /^-+$/ { on = 0; next }
            on && $1 ~ /^[0-9]+$/ && NF >= 3 {
                print b ": LSan suppressed " $3 " (" $1 " allocations)"
            }'
        clean=$((clean + 1))
    fi
    rm -rf "$tmp"
done

judged=$((total - skipped))
if [ "$total" -gt 1 ]; then
    if [ "$skipped" -gt 0 ]; then
        echo "parity-asan: $clean/$judged clean ($skipped skipped$leak_note)"
    else
        echo "parity-asan: $clean/$total clean${leak_note:+ (${leak_note#, })}"
    fi
fi
# Once per run: a green run on a platform without LeakSanitizer names it.
if [ -n "$leak_note" ] && [ "$first_rc" -eq 0 ] && [ "$clean" -gt 0 ]; then
    echo "parity-asan: ASan clean (no LeakSanitizer on macOS: leaks unchecked)"
fi
exit "$first_rc"
