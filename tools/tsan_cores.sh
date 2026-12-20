#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE MULTI-CORE TSAN RUNG (gitea #447 S1): the `--cores N` system rows run
# again with the SanitizeThread `velo` (build-tsan/, the dir tools/tsan_build.sh
# compiles), and the gate fails on ANY ThreadSanitizer report, a wrong
# checksum or a nonzero exit. What it covers is exactly the shape S1 places
# across cores — `parallel for` children (tests/system/scripts/cores_pfor*.velo)
# at 4 and 8 cores, the 3000-child burst, 64 children printing 50 long lines
# each, 64 children setting and reading the session cwd (the process global
# the review measured racing; locked since) — plus the single-core run of the
# same program as the control, and the cluster beside the extern tier
# (--extern-schedulers 2). Since S1n the NATIVE twin runs too: the same
# programs emitted by the TSan velo, linked with tests/system/codegen_driver.c
# against build-tsan's instrumented libvelo_*.a under -fsanitize=thread
# (flags: tools/codegen_parity.cflags), and run with VELO_CORES (pfor at 4
# and 8, the burst at 8, the print and cwd rows at 4) — the emitted spawn
# names velo_cg_place() exactly where the VM's SPAWN arm places. A build dir
# with no instrumented libs (the selftest's stubs) skips the native rows
# visibly. Since S2 the PARKING children are here too, VM and native: the
# stdlib HTTP server's per-connection handlers placed across 4 cores under
# checksumming clients (tests/system/scripts/cores_http.velo — a moved
# Socket, a copied protocol value, IO parks on the handler's own core, a
# faulting handler contained, a stop drained), and a Domain deadline plus
# a `d.cancel()` reaching sixteen placed sleepers on other cores
# (cores_deadline.velo — the cross-core signal path and its bus-refused
# retry). Since S3 the CHANNEL itself crosses cores (tests/system/scripts/
# cores_chan.velo, VM and native at 4 cores): 500 placed senders into one
# channel the owner drains (the spinlocked ring, the remote wake), struct-
# with-str elements through the envelope path, eight feeders parked on a
# bounded channel's per-home send waiters, a close from another core, a
# contained fault, a deadline + a `d.cancel()` reaching senders parked on a
# full channel, a receiver and a sender woken by a remote close — and
# cores_chan_race.velo at 8 cores: a Chan(cap=2) under eight placed feeders
# for 200 rounds, the shape that raced before the wake claim and the slot
# reservation landed — and cores_chan_ask.velo at 8 cores: #207's request
# channels with sixteen placed askers against one pinned resource — and
# cores_chan_ask_close.velo at 8 cores (gitea #479): a close failing the
# queued calls while placed askers race it from other cores — and
# cores_chan_ask_return.velo at 8 cores (gitea #479 DEC-479-1 (c)): the
# termination group's quiescence hook failing the calls a returned resource
# left queued, then a successor draining a queue that must survive. Since
# gitea #880 a SIGTERM lands on stop_cores.velo, VM and native at 4 cores: the
# watcher thread's stop racing tasks parked on every scheduler; and a SIGINT on
# stop_int_cores.velo and a SIGTERM on stop_term_cores.velo, the watcher's
# sends to listeners on several schedulers.
# Since gitea #1000 cores_borrow_frame.velo runs at 8 cores, VM and native; the
# native row puts the frame-borrow keepalive list under contention.
# Since gitea #68 S1 cores_shared.velo runs at 8 cores, VM and native: placed
# children's atomic read-modify-writes on one shared Dict, an exact sum; since
# S2 cores_shared_str.velo, the same on str keys with removed keys released
# under concurrent readers. S3 cores_shared_txn.velo races transaction blocks
# (a conserved sum, single ops against blocks, check-then-insert, write skew,
# wide and long blocks under the commit gate); cores_shared_pfor.velo puts the
# blocks in a `parallel for` body, and cores_pfor_chan.velo receives on a
# captured Chan in one; since #1064 L3a cores_shared_bulk.velo
# races bulk ops (`|=`, `-=`, `&=`, `update`, one commit each) against
# readers checking one snapshot per block, and since L3c
# cores_shared_snapshot.velo races them against copy-outs (`copy()`, `|`,
# a shared source) that must each read one snapshot; since #1056
# cores_shared_setdefault.velo races the counter idiom (`setdefault` then
# `+=`) and lone `setdefault`s on fresh keys; since S5 cores_shared_list.velo
# appends to one shared List singly, in blocks and by extend runs, and since
# #1175 cores_shared_len.velo reads len() under racing writers. The
# SmallBank bench row (bench/shared_coll/bench_smallbank.velo) runs here too:
# eight terminals of the OLTP-Bench mix on one shared Dict, its exact
# invariants the verdict.
# Last, the ptrie's multi-writer paths in C (test_ptrie_multiwriter: eight
# writer threads racing root CASes with rebase, readers beside them; again
# with commit combining, engaging and forced).
#
# This is the first TSan rung that RUNS something: tools/tsan_build.sh is
# compile-only because the full TSan ctest suite is red on pre-existing
# task-header races (its header lists them); the lang runtime under placement
# measured clean (docs/multicore-runtime-design.md §3, re-measured at S1), so
# the rows here are gated for real. A new report here is a real race on the
# placed path — fix it, never exclude the row.
#
# CAGE: the cgroup scope when a session bus exists (tools/memcap.sh), else
# UNCAGED with the clock only — `ulimit -v` is illegal for an instrumented
# binary (TSan reserves terabytes of shadow address space; CLAUDE.md memory
# caps), the same posture tools/asan_runtime_tier.sh takes.
#
# A row still running 60 s before its 600 s clock has every thread of its
# process tree backtraced by gdb into the rows file (`bt|` lines); a missing
# gdb or a refused ptrace (kernel.yama.ptrace_scope 1 lets only an ancestor
# attach) leaves a `note:` line there instead and fails nothing.
#
# Usage: tsan_cores.sh <repo-root> [build-tsan-dir]   (VELO_TSAN_BUILD also)
# Exit: 0 ok; 1 a report / wrong answer / nonzero run; 77 no SanitizeThread
# build (bootstrap: cmake -B build-tsan -DCMAKE_BUILD_TYPE=SanitizeThread,
# then tools/tsan_build.sh); 2 usage.
set -eu

[ $# -ge 1 ] || { echo "usage: tsan_cores.sh <repo-root> [build-tsan-dir]" >&2; exit 2; }
root=$(cd "$1" && pwd) || exit 2
tsan=${2:-${VELO_TSAN_BUILD:-$root/build-tsan}}
velo=$tsan/src/velo
scripts=$root/tests/system/scripts

if [ ! -f "$tsan/CMakeCache.txt" ]; then
    echo "tsan_cores: no SanitizeThread build at $tsan -- skipping visibly" \
        "(bootstrap: cmake -B build-tsan -DCMAKE_BUILD_TYPE=SanitizeThread)"
    exit 77
fi
# Present-but-wrong is a misconfiguration, not an absence (tsan_build's rule).
if ! grep -q '^CMAKE_BUILD_TYPE:STRING=SanitizeThread$' "$tsan/CMakeCache.txt"; then
    echo "tsan_cores: $tsan is not a SanitizeThread configure -- a Debug" \
        "velo here would sanitize nothing and pass" >&2
    exit 1
fi
if [ ! -x "$velo" ]; then
    echo "tsan_cores: $velo is not built (tools/tsan_build.sh builds it)" \
        "-- skipping visibly"
    exit 77
fi

# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"
mem_kb=4194304 # 4 GiB RSS: TSan's shadow is address space, its RSS is modest
velo_memcap_require_kb "$mem_kb" tsan_cores
velo_memcap_guard_binary "$velo" "$tsan/CMakeCache.txt"
caged=yes
velo_memcap_have_scope || caged=no
[ "$caged" = yes ] || echo "tsan_cores: NOTE: no session scope -- running" \
    "UNCAGED (clock only); an instrumented binary cannot live under ulimit -v"

# Compiled artifacts live here, so the dir goes on the scratch root, never
# /tmp (tmpfs = RAM; CLAUDE.md, gitea #475).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_tsan_cores_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
# tools/tsan.supp: libcrypto's own libc calls only (its header says why and
# what that hides). Appended even to an inherited TSAN_OPTIONS, so a
# hand-exported option cannot silently drop it.
export TSAN_OPTIONS="${TSAN_OPTIONS:-halt_on_error=0 report_signal_unsafe=0} suppressions=$root/tools/tsan.supp"
fail=0
# Every row's start, wall time and verdict, kept after the run (a ctest run
# without --output-on-failure shows only "Failed"; a row the clock killed
# leaves its "start" line last): one file per tree on the scratch root,
# rewritten by each run. Never fails the gate itself.
rows=$VELO_SCRATCH/tsan_cores.$(printf '%s' "$root" | cksum | cut -d' ' -f1).rows
{ echo "tsan_cores rows of $root, $(date)"; } 2>/dev/null >"$rows" ||
    rows=/dev/null
row_note() {
    { echo "$*"; } 2>/dev/null >>"$rows" || :
}
# fail_row <what>: a failure the rows file names too.
fail_row() {
    fail=1
    row_note "FAIL $*"
}
# A failing row's own output, kept after the run: the rows file and ctest's
# LastTest.log are both rewritten by the next run, so without this a failure
# leaves no trace. One dir per failing run under $VELO_SCRATCH/tsan_cores-fail
# (the newest 20 are kept), made only when a row fails, named on stderr.
keep_root=$VELO_SCRATCH/tsan_cores-fail
keep=
kept=0
# keep_failure <label> <file>...: copy <file>s (absent ones skipped) into this
# run's keep dir, prefixed by the row's order and label. Never fails the gate.
keep_failure() {
    _kl=$1; shift
    if [ -z "$keep" ]; then
        if ! mkdir -p "$keep_root" 2>/dev/null ||
            ! keep=$(mktemp -d "$keep_root/$(date +%Y%m%d-%H%M%S)-XXXXXX" \
                2>/dev/null); then
            keep=/dev/null
            return 0
        fi
        # shellcheck disable=SC2012
        ls -1dt "$keep_root"/*/ 2>/dev/null | sed 1,20d |
            while IFS= read -r _old; do rm -rf "$_old" 2>/dev/null || :; done
    fi
    [ "$keep" != /dev/null ] || return 0
    kept=$((kept + 1))
    _kn=$(printf '%02d-%s' "$kept" "$_kl" | tr -c 'A-Za-z0-9._=-' '_')
    for _kf in "$@"; do
        [ -f "$_kf" ] || continue
        cp "$_kf" "$keep/$_kn.${_kf##*/}" 2>/dev/null || :
    done
}

# A row's clock, and how long before it a still-running row's threads are
# backtraced into the rows file (a hung row otherwise leaves only its "start"
# line). VELO_TSAN_ROW_SECS / VELO_TSAN_BT_SECS / VELO_TSAN_GDB exist for the
# self-test's short clock and fake debugger.
row_secs=${VELO_TSAN_ROW_SECS:-600}
bt_lead=${VELO_TSAN_BT_SECS:-60}
gdb=${VELO_TSAN_GDB:-gdb}
case $row_secs:$bt_lead in
0* | *:0?* | *[!0-9:]* | :* | *:)
    echo "tsan_cores: VELO_TSAN_ROW_SECS/VELO_TSAN_BT_SECS must be" \
        "whole seconds" >&2
    exit 2
    ;;
esac
rown=0
gate_pid=$$
# bt_watch, row_backtrace and $pidexec: tools/tsan_bt.sh (needs tmp, gdb,
# bt_lead, row_secs, row_note and gate_pid, all defined above).
. "$root/tools/tsan_bt.sh"
# run_row <label> <want-stdout-last-line|-> <args...>: a `velo` run.
run_row() {
    label=$1; want=$2; shift 2
    run_cmd "$label" "$want" 1 "$velo" "$@"
}

# run_cmd <label> <want> <want-line-from-end> <command...>: the gate proper.
# The native driver prints main's result after the program's own output, so
# its checksum is the SECOND line from the end (<want-line-from-end> 2). A
# <want> of the form `@<file>` compares the WHOLE stdout against that file
# (minus the native driver's trailing result line when <from-end> is 2) —
# the S2 server/cancel programs print several lines and every one is the
# verdict.
run_cmd() {
    label=$1; want=$2; from_end=$3; shift 3
    rc=0
    t0=$(date +%s)
    row_note "start $label"
    rown=$((rown + 1))
    rowf=$tmp/row$rown
    if [ "$bt_lead" -gt 0 ] && [ "$bt_lead" -lt "$row_secs" ]; then
        bt_watch "$label" "$rowf" &
    fi
    # The row runs through $pidexec (its pid and ptracer, then an exec).
    if [ "$caged" = yes ]; then
        # Each word single-quoted: the cage takes ONE shell string.
        q=""
        for w in "$@"; do q="$q '$w'"; done
        q="exec sh '$pidexec' '$rowf.pid' $gate_pid $q"
        velo_memcap_run_capped "$tmp/rc" "$mem_kb" "$row_secs" \
            "$q >'$tmp/out' 2>'$tmp/err'" || rc=$?
    else
        timeout "$row_secs" sh "$pidexec" "$rowf.pid" "$gate_pid" "$@" \
            >"$tmp/out" 2>"$tmp/err" || rc=$?
    fi
    : >"$rowf.done"
    reports=$(grep -c 'WARNING: ThreadSanitizer' "$tmp/err" || true)
    got=$(tail -n "$from_end" "$tmp/out" 2>/dev/null | head -n 1 || true)
    case $want in
    @*)
        wantfile=${want#@}
        if [ "$from_end" = 2 ]; then
            sed '$d' "$tmp/out" >"$tmp/out.body" 2>/dev/null || :
        else
            cp "$tmp/out" "$tmp/out.body"
        fi
        if cmp -s "$tmp/out.body" "$wantfile"; then
            got=$(cat "$wantfile")
            want=$got
        else
            got=$(cat "$tmp/out.body")
            want=$(cat "$wantfile")
        fi
        ;;
    esac
    secs=$(($(date +%s) - t0))
    if [ "$reports" != 0 ]; then
        echo "tsan_cores: FAIL: $label: $reports ThreadSanitizer report(s)" >&2
        grep -A 12 'WARNING: ThreadSanitizer' "$tmp/err" | head -60 | sed 's/^/  | /' >&2
        verdict=FAIL-report
    elif [ "$rc" != 0 ]; then
        echo "tsan_cores: FAIL: $label: exit $rc" >&2
        tail -5 "$tmp/err" | sed 's/^/  | /' >&2
        verdict=FAIL-exit
    elif [ "$want" != - ] && [ "$got" != "$want" ]; then
        echo "tsan_cores: FAIL: $label: want '$want', got '$got'" >&2
        verdict=FAIL-answer
    else
        echo "tsan_cores: ok: $label"
        verdict=ok
    fi
    if [ "$verdict" != ok ]; then
        fail=1
        keep_failure "$label" "$tmp/out" "$tmp/err"
    fi
    # A caller that judges the row itself (sig_row) writes its line.
    [ "${row_defer:-0}" = 1 ] ||
        row_note "${secs}s rc=$rc reports=$reports $verdict $label"
}

# sig_row <label> <sig> <status> <lines> <command...>: one signal to a program
# parked on four cores, which must end with <status> having printed <lines>
# lines. The row script's run_cmd passes on its own exit; the verdict is in its
# files.
sig_row() {
    label=$1; sig=$2; want_st=$3; want_n=$4; shift 4
    mkdir -p "$tmp/stoprow"
    row_defer=1
    run_cmd "$label" - 1 sh "$root/tools/stop_signal_row.sh" "$tmp/stoprow" \
        plain "$sig" - "$@"
    row_defer=0
    st=$(cat "$tmp/stoprow/st" 2>/dev/null)
    n=$(grep -c . "$tmp/stoprow/out" 2>/dev/null || true)
    if grep -q 'WARNING: ThreadSanitizer' "$tmp/stoprow/err"; then
        echo "tsan_cores: FAIL: $label: a ThreadSanitizer report" >&2
        grep -A 12 'WARNING: ThreadSanitizer' "$tmp/stoprow/err" |
            head -60 | sed 's/^/  | /' >&2
        verdict=FAIL-report
        fail=1
    elif [ "$st" != "$want_st" ] || [ "$n" != "$want_n" ]; then
        echo "tsan_cores: FAIL: $label: status '$st', $n lines" >&2
        sed -n 1,5p "$tmp/stoprow/err" | sed 's/^/  | /' >&2
        verdict=FAIL-signal
        fail=1
    fi
    [ "$verdict" = ok ] ||
        keep_failure "$label" "$tmp/stoprow/out" "$tmp/stoprow/err" \
            "$tmp/stoprow/st"
    row_note "${secs}s rc=$rc st=$st lines=$n $verdict $label"
}
# SIGTERM to stop_cores.velo: 143 and its nine defer lines.
stop_row() {
    label=$1; shift
    sig_row "$label" TERM 143 9 "$@"
}
# SIGINT to stop_int_cores.velo: eight listeners on several schedulers hear
# it on channels of their own, and main ends by choice, status 4. <lines> is
# their eight and main's one, plus the value the native driver prints.
int_row() {
    label=$1; lines=$2; shift 2
    sig_row "$label" INT 4 "$lines" "$@"
}
# SIGTERM to stop_term_cores.velo: the same, on channels that each take INT and
# TERM, so the listener table holds two entries per channel.
term_row() {
    label=$1; lines=$2; shift 2
    sig_row "$label" TERM 4 "$lines" "$@"
}

run_row "pfor --cores 1 (control)" 705894 --quiet --cores 1 "$scripts/cores_pfor.velo"
run_row "pfor --cores 4" 705894 --quiet --cores 4 "$scripts/cores_pfor.velo"
run_row "pfor --cores 8" 705894 --quiet --cores 8 "$scripts/cores_pfor.velo"
run_row "burst --cores 8" 1498500 --quiet --cores 8 "$scripts/cores_pfor_burst.velo"
run_row "print --cores 4" 64 --quiet --cores 4 "$scripts/cores_pfor_print.velo"
stop_row "SIGTERM --cores 4" "$velo" --quiet --cores 4 "$scripts/stop_cores.velo"
int_row "SIGINT listeners --cores 4" 9 "$velo" --quiet --cores 4 \
    "$scripts/stop_int_cores.velo"
term_row "SIGTERM listeners --cores 4" 9 "$velo" --quiet --cores 4 \
    "$scripts/stop_term_cores.velo"
run_row "pfor --cores 4 + extern tier" 705894 --quiet --cores 4 \
    --extern-schedulers 2 "$scripts/cores_pfor.velo"
run_row "cwd --cores 4" 64 --quiet --cores 4 "$scripts/cores_pfor_cwd.velo"
# math.lgamma in an auto-parallel comprehension (gitea #2067): the runtime's
# lgamma keeps no global (libm's writes signgam, unseen here: libm is not
# instrumented; tests/unit/test_mathlang.c holds that).
run_row "par lgamma --cores 8" -21760800 --quiet --cores 8 \
    "$scripts/cores_par_lgamma.velo"
# Log lines under 8 cores (gitea #469): 64 faulting children, one CRIT frame
# each, written whole by the log module (the stdout verdict is `done`).
run_row "log fault --cores 8" done --quiet --cores 8 "$scripts/cores_log_fault.velo"
# Pipelines of tasks and a command, two writers sharing one stream.
# 4 x 2 x 2000 x 40 bytes.
run_row "stages --cores 8" 640000 --quiet --cores 8 "$scripts/cores_stages.velo"
# Module stages on their own threads, beside each other's pipes.
stage_test=$tsan/tests/integration/test_module_stage
if [ -x "$stage_test" ]; then
    run_cmd "module stages" - 1 "$stage_test"
else
    echo "tsan_cores: NOTE: $stage_test is not built; its row did not run" >&2
fi
# The shell's pipelines: two jobs at once with their own redirects, beside the
# stages' threads and the launcher's commands.
run_row "shell line --cores 8" n --quiet --cores 8 --shell-cmd \
    "yes | head -n 200000 | tr y n | tail -n 1"
# C rows run on a line's task, one at a time, whichever scheduler each is on.
run_row "shell C rows --cores 8" 3 --quiet --cores 8 --shell-cmd \
    'eval 1 | top | proc 0 | eval 2 | stats | kill 0 | eval 3 | cat'
shell_test=$tsan/tests/integration/test_shell_pipeline
if [ -x "$shell_test" ]; then
    run_cmd "shell pipelines" - 1 "$shell_test"
else
    echo "tsan_cores: NOTE: $shell_test is not built; its row did not run" >&2
fi
# THE S2 ROWS (gitea #447 S2): the stdlib HTTP server's handlers placed
# across 4 cores — 8 one-shot + 8 keep-alive clients, checksummed bodies, a
# contained fault, a drained stop (the program's last line is `drained 1`) —
# and the cancellation program (a Domain deadline, then a `d.cancel()`, each
# reaching sixteen placed sleepers on other cores; last line `deadline values 8`).
printf 'oneshot ok 200 bad 0\nkeepalive ok 400 bad 0\ncontained 1\ndrained 1\n' \
    >"$tmp/want.http"
printf 'deadline cut\ncancel cut\ndeadline values 8\n' >"$tmp/want.deadline"
run_row "http server --cores 4" "@$tmp/want.http" --quiet --cores 4 \
    "$scripts/cores_http.velo"
run_row "deadline/cancel --cores 4" "@$tmp/want.deadline" --quiet --cores 4 \
    "$scripts/cores_deadline.velo"
# THE HTTPS ROW (gitea #460): `http.serve_ready_tls` (its handlers PLACED,
# each borrowing the TlsContext the server loop owns -- DEC-460-1 (b))
# against HTTPS clients placed across 4 cores, each with
# its own client context and sessions -- checksummed bodies over a TLS
# session each, a contained fault, a silent client dropped by the handshake
# deadline, the accepted count. It proves the velo side clean; TSan cannot
# see inside the uninstrumented system libssl. TLS-gated on the build's own
# VELO_HAVE_TLS, like the extern row's FFI gate below.
printf 'oneshot ok 200 bad 0\ncontained 1\nsilent 1\naccepted 203\n' \
    >"$tmp/want.https"
tls_fx="$root/tests/fixtures/tls"
have_tls=0
if grep -q '^VELO_HAVE_TLS:[A-Z]*=1$' "$tsan/CMakeCache.txt"; then
    have_tls=1
    run_row "https server --cores 4" "@$tmp/want.https" --quiet --cores 4 \
        "$scripts/cores_https.velo" "$tls_fx/localhost.cert.pem" \
        "$tls_fx/localhost.key.pem"
else
    echo "tsan_cores: https rows skipped: $tsan was built without TLS" \
        "(VELO_HAVE_TLS unset)"
fi
# THE S3 ROW (gitea #447 S3): the channel across cores — every line of
# cores_chan.velo is a checksum or a clock verdict (the program's header
# names each); the last is `cancel cut`.
printf 'fanout 251390\nbyref 31577 182\nbounded 1409800\nclosed 4950 0\ncontained 28\ndeadline cut\ncancel cut\nclosewake cut\n' \
    >"$tmp/want.chan"
run_row "chan --cores 4" "@$tmp/want.chan" --quiet --cores 4 \
    "$scripts/cores_chan.velo"
# Pipelines across schedulers (gitea #909): slot tables, stream references, IO
# parks and the last writer's exit on threads of their own.
run_row "stdio --cores 4" "stdio 1040000" --quiet --cores 4 \
    "$scripts/cores_stdio.velo"
# The bounded channel under contention from several cores (the S3 review's
# probe: a Chan(cap=2) under eight placed feeders, 200 rounds — the shape
# that raced two fulfils of one wake future and overfilled the cap).
run_row "chan race --cores 8" "race 11504000 0" --quiet --cores 8 \
    "$scripts/cores_chan_race.velo"
# Request channels across cores (#447 S3 x #207 S1): sixteen placed askers
# on a bounded Chan[int, int] against one pinned resource — the reserved
# ask post, the reply future's cross-core fulfil.
run_row "chan ask --cores 8" "ask 217353 0" --quiet --cores 8 \
    "$scripts/cores_chan_ask.velo"
# A close failing the queued calls (gitea #479): the close's queue drop
# and a racing ask's dropped push, both failing reply futures remote askers
# park on.
run_row "chan ask close --cores 8" "ask-close 8 True" --quiet --cores 8 \
    "$scripts/cores_chan_ask_close.velo"
# A returned resource's queue failed at quiescence (gitea #479 (c)): the
# detector's hook pops every queued call and fails the reply futures remote
# askers park on; the successor half must keep its queue.
printf 'ask-return 8 True\nsuccessor 60\n' >"$tmp/want.ask_return"
run_row "chan ask return --cores 8" "@$tmp/want.ask_return" --quiet \
    --cores 8 "$scripts/cores_chan_ask_return.velo"
# Frame borrows across cores (gitea #1000): sixty-four placed children each
# call a parking callee that writes a struct they own. The VM row is the same
# shape on the VM's path; the native row below is the one that takes and drops
# velo_task_keepalive.
run_row "borrow frame --cores 8" 16800 --quiet --cores 8 \
    "$scripts/cores_borrow_frame.velo"
# A shared collection across cores (gitea #68 S1): sixteen placed children
# race atomic `+=` on a shared Dict with reads and shared Set adds, then 32 race
# one hot key; an exact sum per phase (cores_shared.velo's header).
run_row "shared collections --cores 8" "32000 1600 32000 16000" --quiet \
    --cores 8 "$scripts/cores_shared.velo"
# str keys and values (gitea #68 S2): the same race on keys each child
# builds, plus a store-then-delete per round, so key copies are released while
# others read; then str values rewritten under readers.
printf '32000 1600 32000 16000 6\n32000 64 374\n' >"$tmp/want.shared_str"
run_row "shared str keys and values --cores 8" "@$tmp/want.shared_str" --quiet \
    --cores 8 "$scripts/cores_shared_str.velo"
# Transaction blocks (gitea #68 S3): a bank's sum, single ops against blocks,
# check-then-insert, the write-skew pair, and wide and long blocks among
# narrow ones; an exact invariant per phase (cores_shared_txn.velo's header).
run_row "shared transactions --cores 8" "8000 16000 200 200 0 40 4 5644" \
    --quiet --cores 8 "$scripts/cores_shared_txn.velo"
# A transaction block in a `parallel for` body (gitea #68 S3, §4.4): the body
# captures the shared Dict by reference; an exact sum (cores_shared_pfor.velo).
run_row "shared pfor transactions --cores 8" "1000 2000 True 999" \
    --quiet --cores 8 "$scripts/cores_shared_pfor.velo"
# A `parallel for` body receiving on a captured Chan (DEC-79-14 amended): a
# receiving child stays on the spawner's core; an exact sum
# (cores_pfor_chan.velo).
run_row "pfor chan receivers --cores 8" "409600" \
    --quiet --cores 8 "$scripts/cores_pfor_chan.velo"
# Bulk ops (gitea #1064 L3a): one writer's `|=` / `-=` / `&=` / `update`
# batches against single-op noise; readers count the snapshots that held part
# of a batch (0) and the final sizes (cores_shared_bulk.velo's header).
run_row "shared bulk ops --cores 8" "0 0 1032 64 0" --quiet \
    --cores 8 "$scripts/cores_shared_bulk.velo"
# Copy-outs (gitea #1064 L3c): readers take `copy()`, `{-1} | s`, `p |= s`,
# `d | {}` and `w |= s` while a writer commits 64-key batches; the copies
# that held part of a batch (0) and the final sizes
# (cores_shared_snapshot.velo's header).
run_row "shared snapshot copy-outs --cores 8" "0 64 1024 64" --quiet \
    --cores 8 "$scripts/cores_shared_snapshot.velo"
# The counter idiom (gitea #1056): sixteen children count eight words into an
# empty shared Dict with `setdefault(w, 0)` then `+= 1`, and eight race
# `setdefault` on 32 fresh keys; exact counts and one winner per key
# (cores_shared_setdefault.velo's header).
run_row "shared setdefault counters --cores 8" "128 128 1024 8 32 32" \
    --quiet --cores 8 "$scripts/cores_shared_setdefault.velo"
# len() of one snapshot (gitea #1175): adders and removers race single and
# 16-key batch commits over 256 base keys while readers read len(); no len()
# below the base or off a whole batch, and every count back at 256
# (cores_shared_len.velo's header).
run_row "shared len --cores 8" "0 256 256" --quiet --cores 8 \
    "$scripts/cores_shared_len.velo"
# A shared List (gitea #68 S5): eight placed children append singly, in
# transaction blocks (two side-by-side appends and a validated `xs[0] += 1`
# each) and by `extend` runs of three (each with an atomic `xs[0] += 2`); every
# index holds one element, the counter and the sum are exact, each child's order
# holds and every run lands whole; a ninth child's `copy()` and iteration each
# read one snapshot (cores_shared_list.velo's header). Small: gitea #1173.
run_row "shared List appends --cores 8" "961 256 4601120 True True" \
    --quiet --cores 8 "$scripts/cores_shared_list.velo"
# SmallBank (the bench row's program, small): eight terminals, 500 mixed
# transactions each, 200 customers with 90% of the picks on 10 of them; the
# program checks its invariants exactly and prints `smallbank ok`.
run_row "smallbank transactions --cores 8" "smallbank ok" --quiet \
    --cores 8 "$root/bench/shared_coll/bench_smallbank.velo" 8 500 200 10 90
# The lazy `@extern` cache under placed first-callers (review-found, gitea
# #447 S2): sixteen placed children each first-calling one libc binding at
# once — the publish is a release CAS since S2 (extern_ffi.h). VM-only (the
# native backend calls the C function directly) and FFI-gated on the BUILD's
# own flag (VELO_HAVE_FFI in its CMakeCache, as run_tests.py's --have-ffi is
# read), so a velo that merely fails to run the program is a FAIL, never a
# skip; a build without libffi skips visibly.
if grep -q '^VELO_HAVE_FFI:[A-Z]*=1$' "$tsan/CMakeCache.txt"; then
    run_row "extern first-call --cores 4" 64 --quiet --cores 4 \
        "$scripts/cores_extern.velo"
else
    echo "tsan_cores: extern row skipped: $tsan was built without libffi" \
        "(VELO_HAVE_FFI unset)"
fi

# THE NATIVE ROWS (gitea #447 S1n). Compiled once per program; a compile
# failure is a FAIL (the cores programs lower natively — parity pins that),
# an absent instrumented lib set a visible skip.
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$tsan/src")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$tsan/src")
if [ -z "$libs" ]; then
    echo "tsan_cores: native rows skipped: no instrumented libvelo_*.a" \
        "under $tsan/src"
else
    cc=${CC:-cc}
    cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
        "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
    # native_build <program>: $tmp/<program>.native, or a FAIL.
    native_build() {
        if ! "$velo" --emit-c "${2:-$scripts}/$1.velo" >"$tmp/$1.c" \
            2>"$tmp/$1.emit.err"; then
            echo "tsan_cores: FAIL: native $1: emit failed" >&2
            head -5 "$tmp/$1.emit.err" | sed 's/^/  | /' >&2
            fail_row "native $1: emit failed"
            keep_failure "native $1 emit" "$tmp/$1.emit.err"
            return 1
        fi
        cat "$root/tests/system/codegen_driver.c" >>"$tmp/$1.c"
        # The libraries THIS program needs (OpenSSL with its -L, the CBLAS
        # row), from velo itself as tools/parity.sh asks: velo knows the -L
        # for an OpenSSL off the linker's default path (Homebrew).
        rt=$("$velo" --link-libs "${2:-$scripts}/$1.velo" 2>/dev/null |
            tr '\n' ' ')
        # shellcheck disable=SC2086
        if ! $cc $cflags -fsanitize=thread -g -I "$root/include" \
            "$tmp/$1.c" $link_libs \
            -lm -lpthread $rt -o "$tmp/$1.native" 2>"$tmp/$1.cc.err"; then
            echo "tsan_cores: FAIL: native $1: generated C did not compile" >&2
            head -8 "$tmp/$1.cc.err" | sed 's/^/  | /' >&2
            fail_row "native $1: generated C did not compile"
            keep_failure "native $1 cc" "$tmp/$1.cc.err" "$tmp/$1.c"
            return 1
        fi
    }
    if native_build stop_cores; then
        stop_row "native SIGTERM VELO_CORES=4" \
            env VELO_CORES=4 "$tmp/stop_cores.native"
    fi
    if native_build stop_int_cores; then
        int_row "native SIGINT listeners VELO_CORES=4" 10 \
            env VELO_CORES=4 "$tmp/stop_int_cores.native"
    fi
    if native_build stop_term_cores; then
        term_row "native SIGTERM listeners VELO_CORES=4" 10 \
            env VELO_CORES=4 "$tmp/stop_term_cores.native"
    fi
    if native_build cores_pfor; then
        run_cmd "native pfor VELO_CORES=1 (control)" 705894 2 \
            env VELO_CORES=1 "$tmp/cores_pfor.native"
        run_cmd "native pfor VELO_CORES=4" 705894 2 \
            env VELO_CORES=4 "$tmp/cores_pfor.native"
        run_cmd "native pfor VELO_CORES=8" 705894 2 \
            env VELO_CORES=8 "$tmp/cores_pfor.native"
        run_cmd "native pfor VELO_CORES=4 + extern tier" 705894 2 \
            env VELO_CORES=4 VELO_EXTERN_SCHEDULERS=2 \
            "$tmp/cores_pfor.native"
    fi
    if native_build cores_pfor_burst; then
        run_cmd "native burst VELO_CORES=8" 1498500 2 \
            env VELO_CORES=8 "$tmp/cores_pfor_burst.native"
    fi
    if native_build cores_pfor_print; then
        run_cmd "native print VELO_CORES=4" 64 2 \
            env VELO_CORES=4 "$tmp/cores_pfor_print.native"
    fi
    if native_build cores_pfor_cwd; then
        run_cmd "native cwd VELO_CORES=4" 64 2 \
            env VELO_CORES=4 "$tmp/cores_pfor_cwd.native"
    fi
    if native_build cores_par_lgamma; then
        run_cmd "native par lgamma VELO_CORES=8" -21760800 2 \
            env VELO_CORES=8 "$tmp/cores_par_lgamma.native"
    fi
    # The S2 rows natively: the server program's LAST line is `drained 1`
    # (the driver's "0" follows it), the cancellation program's `cancel cut`.
    if native_build cores_http; then
        run_cmd "native http server VELO_CORES=4" "@$tmp/want.http" 2 \
            env VELO_CORES=4 "$tmp/cores_http.native"
    fi
    if [ "$have_tls" = 1 ] && native_build cores_https; then
        run_cmd "native https server VELO_CORES=4" "@$tmp/want.https" 2 \
            env VELO_CORES=4 "$tmp/cores_https.native" \
            "$tls_fx/localhost.cert.pem" "$tls_fx/localhost.key.pem"
    fi
    if native_build cores_deadline; then
        run_cmd "native deadline/cancel VELO_CORES=4" "@$tmp/want.deadline" 2 \
            env VELO_CORES=4 "$tmp/cores_deadline.native"
    fi
    if native_build cores_chan; then
        run_cmd "native chan VELO_CORES=4" "@$tmp/want.chan" 2 \
            env VELO_CORES=4 "$tmp/cores_chan.native"
    fi
    if native_build cores_chan_race; then
        run_cmd "native chan race VELO_CORES=8" "race 11504000 0" 2 \
            env VELO_CORES=8 "$tmp/cores_chan_race.native"
    fi
    # Emitted C holds a keepalive per borrowing call (the process-wide list and
    # its lock); the drop runs on whichever scheduler wakes the callee last.
    if native_build cores_borrow_frame; then
        run_cmd "native borrow frame VELO_CORES=8" 16800 2 \
            env VELO_CORES=8 "$tmp/cores_borrow_frame.native"
    fi
    # One shared_coll.c under emitted C: the same trie, the same CAS commits.
    if native_build cores_shared; then
        run_cmd "native shared collections VELO_CORES=8" \
            "32000 1600 32000 16000" 2 \
            env VELO_CORES=8 "$tmp/cores_shared.native"
    fi
    if native_build cores_shared_str; then
        run_cmd "native shared str keys and values VELO_CORES=8" \
            "@$tmp/want.shared_str" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_str.native"
    fi
    if native_build cores_shared_txn; then
        run_cmd "native shared transactions VELO_CORES=8" \
            "8000 16000 200 200 0 40 4 5644" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_txn.native"
    fi
    if native_build cores_shared_pfor; then
        run_cmd "native shared pfor transactions VELO_CORES=8" \
            "1000 2000 True 999" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_pfor.native"
    fi
    if native_build cores_pfor_chan; then
        run_cmd "native pfor chan receivers VELO_CORES=8" "409600" 2 \
            env VELO_CORES=8 "$tmp/cores_pfor_chan.native"
    fi
    if native_build cores_shared_bulk; then
        run_cmd "native shared bulk ops VELO_CORES=8" "0 0 1032 64 0" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_bulk.native"
    fi
    if native_build cores_shared_snapshot; then
        run_cmd "native shared snapshot copy-outs VELO_CORES=8" \
            "0 64 1024 64" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_snapshot.native"
    fi
    if native_build cores_shared_setdefault; then
        run_cmd "native shared setdefault counters VELO_CORES=8" \
            "128 128 1024 8 32 32" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_setdefault.native"
    fi
    if native_build cores_shared_list; then
        run_cmd "native shared List appends VELO_CORES=8" \
            "961 256 4601120 True True" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_list.native"
    fi
    if native_build cores_shared_len; then
        run_cmd "native shared len VELO_CORES=8" "0 256 256" 2 \
            env VELO_CORES=8 "$tmp/cores_shared_len.native"
    fi
    if native_build bench_smallbank "$root/bench/shared_coll"; then
        run_cmd "native smallbank VELO_CORES=8" "smallbank ok" 2 \
            env VELO_CORES=8 "$tmp/bench_smallbank.native" 8 500 200 10 90
    fi
    if native_build cores_chan_ask; then
        run_cmd "native chan ask VELO_CORES=8" "ask 217353 0" 2 \
            env VELO_CORES=8 "$tmp/cores_chan_ask.native"
    fi
    if native_build cores_chan_ask_close; then
        run_cmd "native chan ask close VELO_CORES=8" "ask-close 8 True" 2 \
            env VELO_CORES=8 "$tmp/cores_chan_ask_close.native"
    fi
    if native_build cores_chan_ask_return; then
        run_cmd "native chan ask return VELO_CORES=8" \
            "@$tmp/want.ask_return" 2 \
            env VELO_CORES=8 "$tmp/cores_chan_ask_return.native"
    fi
fi

# The ptrie's multi-writer paths, in C (no language surface reaches them
# yet): eight threads, each owning a scheduler, racing root CASes with rebase
# on one trie (updates with an exact sum, removers racing for each key, with
# inserts beside them), plus readers. build-tsan builds the unit test with
# everything else; a build dir without it (the selftest's stubs) skips it
# visibly.
mw=$tsan/tests/unit/test_ptrie_multiwriter
if [ -x "$mw" ]; then
    run_cmd "ptrie multi-writer, 8 writers" OK 1 "$mw"
    # The same with commit combining (ptrie_combine.inc): engaging and
    # disengaging throughout (any measured loss engages), forced, forced
    # with 12 writers (every case, fewer ops) and forced with 30 (more
    # waiters than cores: a waiter that starves its combiner or the gate's
    # holder shows here as a stall). A torn batch (one published while the
    # combiner still builds in place) is a race here.
    for v in engage combining combining12 combining30; do
        if [ -x "${mw}_$v" ]; then
            run_cmd "ptrie multi-writer, combining ($v)" OK 1 "${mw}_$v"
        else
            echo "tsan_cores: FAIL: a real TSan build without ${mw}_$v" >&2
            fail_row "a real TSan build without ${mw}_$v"
        fi
    done
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $mw (rebuild it)" >&2
    fail_row "a real TSan build without $mw"
else
    echo "tsan_cores: skip: no $mw"
fi

# Core's VELO_LOCK with 16 threads wanting it (the TSan build's crowd),
# unpinned: spread over many cores on a busy box, a waiter that only spins
# starves the holder for minutes here (pinned to 4 CPUs it does not).
sl=$tsan/tests/unit/test_spin_lock
if [ -x "$sl" ]; then
    run_cmd "VELO_LOCK, 16 waiters" OK 1 "$sl"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $sl (rebuild it)" >&2
    fail_row "a real TSan build without $sl"
else
    echo "tsan_cores: skip: no $sl"
fi

# The `logging` channel: 8 threads writing records while the main thread
# forces reconfigurations (the lock that keeps a record's tokens and FILE
# alive). Run from the scratch dir: the test writes a relative log file.
lg=$tsan/tests/unit/test_logging
if [ -x "$lg" ]; then
    run_cmd "logging channel, 8 writers + force" OK 1 sh -c "cd $tmp && exec $lg"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $lg (rebuild it)" >&2
    fail_row "a real TSan build without $lg"
else
    echo "tsan_cores: skip: no $lg"
fi

# The `os` module's session registry: makers, takers and a closer on live
# ids, a take's reference made under the registry's lock.
ol=$tsan/tests/unit/test_oslang
if [ -x "$ol" ]; then
    run_cmd "os session registry, make/take/close" OK 1 "$ol"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $ol (rebuild it)" >&2
    fail_row "a real TSan build without $ol"
else
    echo "tsan_cores: skip: no $ol"
fi

# Sessions (S6a-1): two sessions each opening relative names while a third
# chdirs, and a spawn copying its spawner's binding. Run from the scratch dir:
# the test makes its directories under the cwd.
ss=$tsan/tests/unit/test_session
if [ -x "$ss" ]; then
    run_cmd "sessions, two cwds + a chdir" OK 1 sh -c "cd $tmp && exec $ss"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $ss (rebuild it)" >&2
    fail_row "a real TSan build without $ss"
else
    echo "tsan_cores: skip: no $ss"
fi

# Worlds (#13 S6.1): four threads refusing into one World while a fifth reads
# its journal, then a discard racing them; an offload job in its submitter's
# World. Run from the scratch dir: a refusal that slipped would write there.
sw=$tsan/tests/unit/test_world
if [ -x "$sw" ]; then
    run_cmd "worlds, four refusers + a reader + a discard" OK 1 sh -c "cd $tmp && exec $sw"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $sw (rebuild it)" >&2
    fail_row "a real TSan build without $sw"
else
    echo "tsan_cores: skip: no $sw"
fi

# The overlay (#13 S6.2): four threads writing their own files into one
# World while a fifth lists it. Run from the scratch dir, where it makes its
# directory.
swf=$tsan/tests/unit/test_world_fs
if [ -x "$swf" ]; then
    run_cmd "world overlay, four writers + a lister" OK 1 sh -c "cd $tmp && exec $swf"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $swf (rebuild it)" >&2
    fail_row "a real TSan build without $swf"
else
    echo "tsan_cores: skip: no $swf"
fi

# The environment table (S6): eight threads changing one session's table
# beside getaddrinfo, every write landing.
se=$tsan/tests/unit/test_session_env
if [ -x "$se" ]; then
    run_cmd "session environment, a change storm" OK 1 sh -c "cd $tmp && exec $se"
elif [ -f "$tsan/tests/unit/CTestTestfile.cmake" ]; then
    echo "tsan_cores: FAIL: a real TSan build without $se (rebuild it)" >&2
    fail_row "a real TSan build without $se"
else
    echo "tsan_cores: skip: no $se"
fi

# Every row's backtrace watcher, each done within a second of its row.
wait
if [ "$fail" != 0 ]; then
    if [ "$rows" = /dev/null ]; then
        echo "tsan_cores: (rows log not written)" >&2
    else
        echo "tsan_cores: every row's time and verdict: $rows" >&2
    fi
    if [ -n "$keep" ] && [ "$keep" != /dev/null ]; then
        [ "$rows" = /dev/null ] || cp "$rows" "$keep/rows" 2>/dev/null || :
        echo "tsan_cores: the failing rows' output is kept in $keep" >&2
    fi
    exit 1
fi
echo "tsan_cores: ok"
