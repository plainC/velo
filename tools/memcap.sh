# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# Shared MEMORY-CAGE policy — SOURCE this, do not execute it.
#
#     . "$(dirname "$0")/memcap.sh"
#     velo_memcap_run_ulimit 2097152 60 "'$velo' --emit-c '$f'"
#
# WHY THIS FILE EXISTS. Every timeout in this repo's tooling bounds TIME, not
# MEMORY, and the failure that actually kills the box is an ALLOCATION
# runaway: measured 2026-08-14, an emitter bug reached 3.1 GB in 2.2 SECONDS
# and 13.3 GB before the kernel OOM-killed the session — the 60 s `timeout`
# guarding it was never consulted and could not have been. The host has been
# OOM-killed three times since (a full-parallelism build overlapping ctest's
# per-case compiles, and twice during teeth-check work, where a NEUTERED fix
# turns a swallowed failure into an unbounded loop in a generated program).
#
# So a cap is not optional hygiene here, and the rule lives in ONE file rather
# than being re-spelled per script: perf_smoke.sh, perf_smoke_run.sh and
# teeth_run.sh all source this. (tools/parity.sh keeps its own `run_capped`:
# it carries a clamp-to-the-shell's-hard-limit policy and a separate
# RLIMIT_FSIZE knob that only it needs, and it is documented at length in
# place. tools/parity-asan.sh deliberately caps only its PLAIN emit — see the
# ASan note below.)
#
# TWO CAGES, and they are NOT interchangeable:
#
#   ulimit -v (RLIMIT_AS) — cheap (no extra process), inherited through
#       `timeout`, available in dash and bash. But it bounds ADDRESS SPACE,
#       and **ASan reserves ~15 TB of shadow VAS at startup**: an
#       instrumented binary under `ulimit -v` dies with
#       "ReserveShadowMemoryRange failed ... Perhaps you're using ulimit -v".
#       NEVER put an instrumented process under this one.
#
#   systemd-run --user --scope -p MemoryMax=N — a cgroup RSS cap. Costs a
#       process and a session bus, but it bounds RESIDENT memory, which is
#       the thing the kernel OOM-kills on, and it is ASan-SAFE (a 15 TB
#       reservation is untouched address space, not resident pages).
#
# THE CGROUP ONE IS NOW THE DEFAULT FOR THE SWEEP GATES, through
# `velo_memcap_run_capped` — see its header for the measurement that moved
# them (an accel-linked `velo` needs > 4 GiB of address space to reach `main`
# and 85 MB of RSS to do its work, so RLIMIT_AS was bounding the wrong
# resource and had started passing gates vacuously). `ulimit -v` remains the
# fallback wherever there is no session bus, and remains the RIGHT cage for
# the one case that is ABOUT address space: tests/system/run_tests.py's
# arena-OOM fixtures, where the cap IS the test and a graceful malloc failure
# is the thing being asserted. A cgroup cap cannot produce that — it lets the
# allocation succeed and SIGKILLs on the touch.
#
# `velo_memcap_have_scope` probes for the second; a caller that MUST cage an
# instrumented process and finds it absent has to refuse rather than fall
# back — a silent fallback here is the "guard that cannot fire" shape this
# repo keeps paying for.

# Is `systemd-run --user --scope` usable in this session? Probed by actually
# running something under it: --user needs a session bus, which is absent
# under cron/CI/ssh-without-lingering, and the failure is a stderr message
# plus a nonzero exit rather than anything a `command -v` would see.
# Memoized — the probe costs a fork and callers ask per program.
#
# VELO_MEMCAP_NO_SCOPE=1 forces "absent". It exists because the
# no-cgroup-cage arms — the `ulimit` fallback, and the REFUSAL an
# instrumented run gets there — are otherwise unreachable on a box with a
# session bus, i.e. exactly the box the tooling is developed on. An
# unreachable arm is an untested arm; tools/teeth_run_selftest.sh replants
# both through this variable.
#
# THE PROBE ALSO DECIDES WHETHER `OOMPolicy=continue` CAN BE ASKED FOR, and
# sets `_velo_memcap_oom_policy` to the argument or to nothing. Why that
# property is load-bearing is in velo_memcap_run_scope's header; why it is
# PROBED rather than assumed is that a systemd too old to accept it on a
# SCOPE unit fails the whole `systemd-run` invocation, which would turn the
# cage off on exactly the boxes that still have one. So the probe asks for it
# first and falls back to a plain scope, and the classification belt in
# velo_memcap_run covers the fallback.
#
# VELO_MEMCAP_NO_OOM_POLICY=1 forces that fallback, for the same
# unreachable-arm-is-untested-arm reason as the knob above.
velo_memcap_have_scope() {
    if [ "${VELO_MEMCAP_NO_SCOPE:-0}" = 1 ]; then
        return 1
    fi
    if [ -z "${_velo_memcap_scope_ok:-}" ]; then
        _velo_memcap_scope_ok=no
        _velo_memcap_oom_policy=
        _velo_memcap_scope_expires=no
        if command -v systemd-run >/dev/null 2>&1; then
            if [ "${VELO_MEMCAP_NO_OOM_POLICY:-0}" != 1 ] &&
                systemd-run --user --scope --quiet -p MemoryMax=64M \
                    -p OOMPolicy=continue -- true >/dev/null 2>&1; then
                _velo_memcap_scope_ok=yes
                _velo_memcap_oom_policy="-p OOMPolicy=continue"
            elif systemd-run --user --scope --quiet -p MemoryMax=64M -- true \
                >/dev/null 2>&1; then
                _velo_memcap_scope_ok=yes
            fi
            # A scope that outlives whatever was to end it (velo_memcap_run_scope).
            if [ "$_velo_memcap_scope_ok" = yes ] &&
                systemd-run --user --scope --quiet -p MemoryMax=64M \
                    -p RuntimeMaxSec=60 -p TimeoutStopSec=1 \
                    -p CollectMode=inactive-or-failed -- true >/dev/null 2>&1; then
                _velo_memcap_scope_expires=yes
            fi
        fi
    fi
    [ "$_velo_memcap_scope_ok" = yes ]
}

# The footprint cage, where there is no cgroup: macOS (gitea #961). ulimit -v
# is refused there (EINVAL) and there is no timeout(1), so tools/macos_cage
# (built beside velo by CMake) bounds both: it SIGKILLs the command's process
# group at a physical-footprint limit, and at a clock. Prints its path and
# returns 0 when it is the cage here; VELO_MACOS_CAGE names it, else the first
# build*/macos_cage under the repo of the sourcing script, else under the git
# tree of the current directory. Memoized.
velo_memcap_have_footprint() {
    # VELO_MEMCAP_NO_FOOTPRINT=1 reaches the arms a box without the cage
    # takes (teeth_run_selftest.sh's refusal rows).
    if [ "${VELO_MEMCAP_NO_FOOTPRINT:-0}" = 1 ]; then
        return 1
    fi
    if [ -z "${_velo_memcap_fp_probed:-}" ]; then
        _velo_memcap_fp_probed=yes
        _velo_memcap_fp=
        if [ "$(uname -s)" = Darwin ]; then
            _mc_root=$(cd "$(dirname "$0")/.." 2>/dev/null && pwd) || _mc_root=.
            _mc_top=$(git rev-parse --show-toplevel 2>/dev/null) || _mc_top=.
            for _mc_c in "${VELO_MACOS_CAGE:-}" "$_mc_root"/build*/macos_cage \
                "$_mc_top"/build*/macos_cage; do
                if [ -n "$_mc_c" ] && [ -x "$_mc_c" ]; then
                    _velo_memcap_fp=$_mc_c
                    break
                fi
            done
        fi
    fi
    [ -n "$_velo_memcap_fp" ]
}

# velo_memcap_have_cage -- is there a cage an ASan-instrumented binary may sit
# in: the cgroup scope, or macOS's footprint cage? Never `ulimit -v`, which
# RLIMIT_AS makes malloc fail under ASan rather than kill. The footprint cage
# counts physical pages, so ASan's reserved shadow does not touch it.
velo_memcap_have_cage() {
    velo_memcap_have_scope || velo_memcap_have_footprint
}

# velo_memcap_run_footprint <mem_kb> <timeout_s> <cmd-string> <events-file>
#
# The macOS arm of velo_memcap_run_scope: <cmd-string> under tools/macos_cage.
# Its status is the command's, 137 for a memory kill (and `oom_kill 1` written
# to <events-file>, the key a cgroup's memory.events uses), 124 for the clock.
velo_memcap_run_footprint() {
    _mcf_mb=$(($1 / 1024))
    [ "$_mcf_mb" -gt 0 ] || _mcf_mb=1
    rm -f "$4"
    if [ -z "${VELO_MEMCAP_PID_FILE:-}" ]; then
        "$_velo_memcap_fp" -m "$_mcf_mb" -t "$2" -e "$4" -- sh -c "$3"
        return
    fi
    # A caller that must be able to stop the cage from OUTSIDE (a watchdog for
    # a killed harness: tools/flake_hunt.sh) names a file; the cage's pid is
    # written there, and a TERM to it kills the command's group. The cage runs
    # in the background so the pid is known; stdin stays this shell's own.
    # A shell's `&` leaves SIGINT and SIGQUIT ignored for the command; job
    # control (bash, macOS's sh) does not, so it is turned on for the launch
    # and restored. The cage then sits in a background process group: a
    # Ctrl-C no longer reaches it, so a caller that sets a PID file must TERM
    # that pid from its own INT/TERM trap.
    case $- in *m*) _mcf_m=1 ;; *) _mcf_m= ;; esac
    set -m 2>/dev/null || :
    "$_velo_memcap_fp" -m "$_mcf_mb" -t "$2" -e "$4" -- sh -c "$3" <&0 &
    _mcf_pid=$!
    # Off again once the job exists (its signals were set at the fork): left
    # on, bash writes "[1]+ Done ..." into the caller's output when it ends.
    [ -n "$_mcf_m" ] || set +m 2>/dev/null || :
    echo "$_mcf_pid" >"$VELO_MEMCAP_PID_FILE" 2>/dev/null || true
    wait "$_mcf_pid"
    _mcf_rc=$?
    # The pid is of no use once the cage is gone, and may be reused.
    rm -f "$VELO_MEMCAP_PID_FILE"
    return "$_mcf_rc"
}

# velo_memcap_require_kb <value> <knob-name>
#
# Validate a cap ONCE, LOUDLY, at a caller's startup — before the redirects
# its run sites carry. Every consumer takes its cap from an environment knob
# (VELO_PERF_MEM_KB and friends), and an unvalidated knob is how a cap gets
# silently skipped: see the defensive arm in velo_memcap_run_ulimit for the
# measurement. Exits 2 rather than returning, because a cap that cannot be
# set is an environment problem for the whole script, not one run's verdict.
velo_memcap_require_kb() {
    case $1 in
    '' | *[!0-9]* | 0)
        echo "${2:-memory cap}: must be a positive integer of KB, got '$1'" >&2
        echo "  (there is no opt-out spelling — a runaway here takes the" \
            "whole box; see tools/memcap.sh)" >&2
        exit 2
        ;;
    esac
}

# velo_memcap_run_ulimit <mem_kb> <timeout_s> <cmd-string> [file_kb]
#
# Run <cmd-string> (via `sh -c`) under an address-space cap and a wall clock.
# Redirect the caller's stdout/stderr as usual; the status comes back as this
# function's status.
#
# THE ulimit CALLS ARE SEPARATE, NEVER COMBINED. dash — this repo's /bin/sh,
# and the interpreter ctest hands its `sh <script>` gates — rejects
# `ulimit -v X -c 0` with "too many arguments", does NOT trip `set -e` on it,
# and a redirect eats the diagnostic: the one-call spelling once ran a whole
# ladder sweep UNCAPPED while green. Replant any change here through
# `sh <script>`, not bash.
#
# -c 0: a capped runaway dies by signal, and a core file per killed child in
# the ctest working directory (154 of them, for the sweep this came from) is
# not a diagnostic anybody asked for.
velo_memcap_run_ulimit() {
    _mc_mem_kb=$1
    _mc_secs=$2
    _mc_cmd=$3
    _mc_file_kb=${4:-0}
    # THE DEFENSIVE HALF of velo_memcap_require_kb, and it is here because a
    # review measured what happens without it: `[ notanumber -gt 0 ]` fails,
    # the `if` reads FALSE, the `ulimit` is skipped and the child runs
    # UNCAPPED — with the complaint going to a stderr every caller redirects
    # to /dev/null. Silently uncapped is the one outcome worse than no cap,
    # because everything downstream then believes memory is somebody else's
    # problem. `exit`, not `return`: an unsettable cap is an environment
    # problem for the whole script (the same posture tools/parity.sh and
    # tools/scratch_root.sh take), and a return code here would be scored by
    # the caller as the command's own verdict.
    case $_mc_mem_kb in
    '' | *[!0-9]*)
        echo "memcap: refusing to run UNCAPPED — the memory cap" \
            "'$_mc_mem_kb' is not a number of KB. Validate it at startup" \
            "with velo_memcap_require_kb." >&2
        exit 2
        ;;
    esac
    # macOS refuses RLIMIT_AS and has no timeout(1): this arm would run the
    # command UNCAPPED there, or not at all.
    if [ "$(uname -s)" = Darwin ]; then
        echo "memcap: refusing to run UNCAPPED — macOS has no 'ulimit -v';" \
            "build tools/macos_cage (CMake target macos_cage) or name it" \
            "with VELO_MACOS_CAGE." >&2
        exit 2
    fi
    (
        # EXPLICIT `if`, never `[ x ] && ulimit …`: under the `set -e` these
        # callers all run with, a false `&&` list IS a failing command and
        # exits the subshell before the exec — a cap-disabling knob that
        # silently disables the RUN instead.
        if [ "$_mc_mem_kb" -gt 0 ]; then
            # shellcheck disable=SC3045 # -v: outside POSIX; dash and bash both honour it (measured)
            ulimit -v "$_mc_mem_kb"
        fi
        ulimit -c 0
        # An output bound as well as a memory one, when the caller asks: the
        # memory cap does not bound what a runaway PRINTS, and filling the
        # volume is the other way this class ends a session. Blocks are 512 B.
        if [ "$_mc_file_kb" -gt 0 ]; then
            ulimit -f $((_mc_file_kb * 2))
        fi
        exec timeout -k 5 "$_mc_secs" sh -c "$_mc_cmd"
    )
}

# velo_memcap_run_scope <mem_bytes-or-suffixed> <timeout_s> <cmd-string> <unit>
#
# The cgroup cage. <mem> is passed to systemd's MemoryMax verbatim, so
# "8G"/"512M"/a byte count all work.
#
# `MemorySwapMax=0` IS NOT OPTIONAL, and it is the difference between a cage
# and a slow death. MEASURED here: with MemoryMax=256M alone, a program that
# mallocs and TOUCHES 64 MB in a loop was not killed — the cgroup pushed its
# anonymous pages to swap and thrashed, still alive when a 60 s clock expired.
# `memory.max` throttles reclaim; it only OOM-kills when reclaim CANNOT free
# anything, and on a swap-enabled box it usually can. Swapping the machine to
# a standstill is the very outcome this cage exists to prevent, so the swap
# allowance is zero and the kill is prompt.
#
# `OOMPolicy=continue` IS THE THIRD LOAD-BEARING PROPERTY, and it is what
# makes the cgroup's own verdict READABLE at all. systemd's default for a
# transient scope is `OOMPolicy=stop` — MEASURED here, systemd 259:
# `systemctl --user show -p OOMPolicy` on a live scope says `stop`, and
# `DefaultOOMPolicy=stop` both system- and user-wide. Under that policy,
# when the kernel OOM-kills ANY process in the unit systemd reacts by
# STOPPING THE WHOLE UNIT: SIGTERM/SIGKILL to every process still inside it,
# INCLUDING the shell that velo_memcap_run relies on to record the verdict.
# That teardown is a RACE against the wrapper's last few instructions, and it
# is the `teeth_run_tooling` flake this property fixes. MEASURED over 80 runs
# of a GRANDCHILD runaway, default policy: 25 lost the status file outright
# (still classified as a kill, because "no status file" is a kill in its own
# right) and 3 more lost ONLY the oom_kill read, after the status file was
# already written — which downgrades to the exit-status test and scores a
# CAGE KILL AS AN ANSWER. With `-p OOMPolicy=continue`: 0 of 80 lost either,
# and the counter decided every run.
#
# NOTE WHAT THIS IS *NOT*: the kernel's accounting is not late. A fork-free
# read taken immediately after the command finished already showed
# `oom_kill=1`, with `memory.current` back down to ~1.4 MB of the 256 MB cap,
# in every run that got to take it — so no settle loop is needed here and
# none is added. The verdict was not arriving late; the reader was being
# killed. `OOMPolicy=continue` does not weaken the cage either: the KERNEL
# still OOM-kills the runaway at MemoryMax. What it DOES change is more than
# "systemd stops tearing the unit down": under `stop`, systemd killed the
# rest of the cgroup at the first OOM event; under `continue` the survivors
# keep running — capped in space by MemoryMax, and bounded in time only by
# the outer clock, which is what bounds them. That is the point: the reader
# is one of those survivors.
#
# The clock lives OUTSIDE this call (see velo_memcap_run): a `timeout` placed
# INSIDE the scope was measured returning 15 for an OOM kill on this box's
# uutils timeout, which is a plain exit status and therefore indistinguishable
# from a command's own verdict.
#
# <unit> (gitea #152) NAMES the transient scope explicitly rather than
# leaving it to systemd-run's auto-generated `run-r<N>.scope`: a process the
# kernel kills (an OOM kill, or the outer `timeout -k`'s SIGKILL) exits the
# unit abnormally, which systemd can record as the UNIT itself having
# FAILED, and a failed transient unit is not garbage-collected on its own —
# it sits in `systemctl --user list-units --type=scope --state=failed`
# until something calls `reset-failed`. MEASURED: 2,322 such units were
# found accumulated on a box where `OOMPolicy=continue` was NOT accepted (a
# systemd too old for it, `velo_memcap_have_scope`'s fallback arm) — that is
# the arm `-p OOMPolicy=stop` (systemd's own default) actually marks
# failed; a scope run under `OOMPolicy=continue` was NOT observed to reach
# a failed state in this tooling's own selftest, so the reset below is
# cheap insurance on that arm and the real fix on the `stop` one.
# velo_memcap_run reset-failed's exactly this name once the run is over, and
# needs the name in hand to do it — hence the explicit `--unit=`.
#
# THE CLOCK ENDS ONLY THE PROCESS GROUP IT STARTED. A command that left it (a
# setsid, a harness's session leader) stays in the cgroup and runs on. So
# velo_memcap_run kills the scope once the command is over: a command that must
# judge what it left behind does so inside the cage (tools/stop_signal_row.sh).
# The scope itself carries RuntimeMaxSec, past the
# clock and its -k, for the run whose harness and `timeout` both died. Where the
# systemd will not take that, the kill is what is left.
#
# OUT OF SCOPE: this file's OWN scope calls are the only ones named and
# reset. `tests/unit/lang_codegen_harness.c`, `tests/system/run_tests.py` and
# `bench/bench_lang_eval.c` each cap their own spawned children with an
# UNNAMED `systemd-run --user --scope` (their own RSS-cage code, not this
# file), so a failed unit from one of those — on a systemd that marks
# `OOMPolicy=continue` failed, or under their own OOMPolicy — is not named
# or reset by this fix. Routing them through this same mechanism is
# unbuilt follow-up work, not silently covered here.
velo_memcap_run_scope() {
    _mc_mem=$1
    _mc_secs=$2
    _mc_cmd=$3
    _mc_unit=$4
    # An EXPLICIT `if`, and a variable rather than a second copy of the
    # command line. `velo_memcap_have_scope && _mc_pol=…` would be a failing
    # command for any DIRECT caller under `set -e`; today's only caller sits
    # on the LEFT of a `||` (velo_memcap_run), which suspends errexit through
    # the call — so the hazard is real but currently masked, and the spelling
    # must not depend on that staying true. A duplicated systemd-run line is
    # the other shape available here, and it is the shape that drifts.
    _mc_pol=
    if velo_memcap_have_scope; then
        _mc_pol=${_velo_memcap_oom_policy:-}
    fi
    case ${_velo_memcap_scope_expires:-no}:$_mc_secs in
    yes:*[!0-9]* | yes:) ;;
    yes:*)
        _mc_pol="$_mc_pol -p RuntimeMaxSec=$((_mc_secs + 10)) -p TimeoutStopSec=1"
        _mc_pol="$_mc_pol -p CollectMode=inactive-or-failed"
        ;;
    esac
    # shellcheck disable=SC2086 # file-literal words and a number; never caller-supplied
    timeout -k 5 "$_mc_secs" \
        systemd-run --user --scope --quiet --unit="$_mc_unit" \
        -p MemoryMax="$_mc_mem" -p MemorySwapMax=0 $_mc_pol \
        -- sh -c "$_mc_cmd"
}

# velo_memcap_run <cage> <mem> <mem_kb> <secs> <rcfile> <cmd-string>
#
# THE ONE ENTRY POINT for a caged run that must be able to tell "the command
# answered" from "the cage killed it". Sets VELO_MEMCAP_RC to the command's
# own status and returns 0; returns 1 for a cage kill, with VELO_MEMCAP_KILL
# set to `clock` or `memory`.
#
# THE STATUS IS READ FROM A FILE THE COMMAND ITSELF WRITES, not from the
# pipeline's exit code, and that is a measured necessity rather than
# defensiveness. Under `systemd-run --scope` an OOM kill on this box came back
# as 137, 143 or 15 across otherwise identical runs — it depends on which
# process in the cgroup the kernel picks and how systemd-run reports the
# scope's failure — and 15 is a PLAIN EXIT STATUS, so no code-set test can
# separate it from a command that simply exited 15. A caller that guesses
# wrong in that direction scores a run the box killed as an ANSWER, which for
# a teeth-check means "the test has teeth" on the strength of an OOM.
#
# AND THE STATUS FILE ALONE IS STILL NOT ENOUGH, which a review caught by
# measurement: the kernel's cgroup OOM killer picks the HIGHEST-RSS process in
# the cgroup, which for every case this tooling exists for is a GRANDCHILD —
# the generated program a harness spawned, not the harness and not the
# recording shell. The harness survives, scores its case as failed, and the
# status file holds an ordinary `1`. MEASURED over five identical runs of a
# grandchild runaway: 3 classified as an ANSWER, 2 as a memory kill. A
# nondeterministic wrong answer in the dangerous direction.
#
# So under the scope cage the verdict comes FROM THE CGROUP: the wrapper reads
# its own `memory.events` `oom_kill` counter after the command finishes (that
# counter covers the cgroup AND its descendants), and any nonzero value is a
# memory kill whatever the command reported. Cgroup v1 has no such file; there
# the read comes back EMPTY and classification degrades to the code-set test
# below, which is why that test stays.
#
# AND THE RECORDING SHELL CAN BE KILLED AFTER THE COMMAND FINISHES, which is
# the race `OOMPolicy=continue` (velo_memcap_run_scope) removes at the source
# and this belt classifies on a systemd that will not accept that property.
# The wrapper therefore writes THREE files, not one, and they answer three
# different questions:
#
#   <rcf>       the command's own status. Absent => the cage took the whole
#               cgroup, the recording shell included.
#   <rcf>.oom   the cgroup's `oom_kill` counter, written only once the read
#               has FINISHED (a substitution, then an echo — never a redirect
#               wrapped around the reader, which would leave a half-done read
#               as an empty file that reads as zero). Empty => no such
#               counter here (cgroup v1), degrade to the code-set test below.
#   <rcf>.end   a sentinel written LAST. Absent beside a present <rcf> => the
#               command finished and the shell that was to report the
#               cgroup's answer did not survive to do it. Nothing but the
#               cage ends that shell there, so that is a kill, not an answer.
#
# The sentinel is a SEPARATE file from the counter on purpose. Folded into
# one, "the probe was never run" and "the probe was interrupted" would be the
# same observation, and deleting the counter read — the replant that proves
# the grandchild verdict comes from the cgroup at all — would silently be
# absorbed by the belt instead of reddening that case.
#
# Under the `ulimit` cage none of the three extra writes happen, so the belt
# is scope-only: an unconditional version would call every fallback run a
# memory kill.
#
# Summary: no status file means the cage took the whole cgroup; no sentinel
# beside a status file means it took the recording shell; a nonzero
# `oom_kill` means it took something inside the cgroup; a status file holding
# 137/143 means it took the command but spared the recording shell -- unless
# the cgroup counter was READ and is zero, when it is a returned status, an
# answer (gitea #531); the outer clock reports itself as timeout(1)'s 124.
# Only a status file with a
# sentinel, and an `oom_kill` of zero, is an answer.
#
# UNDER THE `ulimit` FALLBACK THERE IS NO SUCH COUNTER, and none of this
# applies: RLIMIT_AS makes malloc FAIL rather than killing anything, so a
# descendant that handles the failure exits gracefully and is — correctly —
# an answer, while one that does not usually dies on SIGSEGV. Callers say so
# in their diagnostics; this function cannot tell.
velo_memcap_run() {
    _mc_cage=$1
    _mc_mem=$2
    _mc_kb=$3
    _mc_secs=$4
    _mc_rcf=$5
    _mc_cmd=$6
    _mc_oomf=$_mc_rcf.oom
    _mc_endf=$_mc_rcf.end
    rm -f "$_mc_rcf" "$_mc_oomf" "$_mc_endf"
    VELO_MEMCAP_RC=0
    VELO_MEMCAP_KILL=""
    # Name the cage that ran, so velo_memcap_outcome / velo_memcap_cause after
    # a plain call trust the evidence below and not the 137/124 code-set guess
    # that only the `ulimit` cage needs.
    VELO_MEMCAP_CAGE=$_mc_cage
    # A SUBSHELL, not `{ …; }`: a command that ends in `exit` (or `exec`s)
    # would otherwise leave the recording shell before it writes the status,
    # and "no status file" is this function's spelling for a memory kill — so
    # `-r 'exit 42'` came back as CAGE KILL until this was a subshell.
    _mc_wrapped="( $_mc_cmd ); echo \$? > '$_mc_rcf'"
    _mc_outer=0
    if [ "$_mc_cage" = scope ]; then
        # A NAMED unit (gitea #152), so the reset-failed call below the `if`
        # knows what to clean up: an unnamed `systemd-run --scope` gets an
        # auto-generated `run-r<N>.scope` name this function never sees.
        # `$$` + a per-process call counter is unique enough for every
        # caller today (both — tools/teeth.sh and tools/teeth_run.sh — call
        # this at most once per process). A NAME COLLISION IS NOT COSMETIC,
        # unlike an earlier draft of this comment claimed: `systemd-run
        # --unit=X` against an ALREADY-LOADED `X.scope` fails outright
        # (MEASURED: "Unit X.scope was already loaded or has a fragment
        # file", rc=1) with the wrapped command never running at all, and
        # `velo_memcap_run` then reads no status file and reports
        # `VELO_MEMCAP_KILL=memory` — a cage-kill verdict for a command
        # that never executed. `$$` inside a subshell is the PARENT's pid in
        # dash, and a `&` subshell inherits the call counter too, so
        # concurrent callers in one script collided on one name -- REACHED
        # 2026-10-02 by tools/win_system_tests.sh's parallel shards (four of
        # five came back as cage kills, exit 137, having never run). So the
        # name uses the CURRENT shell's own pid: `$(exec sh -c 'echo
        # $PPID')` -- the command substitution's subshell execs `sh`, whose
        # parent is therefore the shell running this line, background
        # subshell or not. A stray same-named failed unit from a PRIOR run
        # is the other reason the reset below runs unconditionally rather
        # than only after a kill.
        _mc_unit_seq=$((${_mc_unit_seq:-0} + 1))
        _mc_self=$(exec sh -c 'echo $PPID')
        _mc_unit="velo-memcap-${_mc_self}-${_mc_unit_seq}.scope"
        # A caller that must be able to kill the scope from OUTSIDE (a watcher
        # aborting a run: tools/idle_bench.sh) names a file; the unit name is
        # written there before the command starts.
        if [ -n "${VELO_MEMCAP_UNIT_FILE:-}" ]; then
            echo "$_mc_unit" >"$VELO_MEMCAP_UNIT_FILE" 2>/dev/null || true
        fi
        # VELO_MEMCAP_TEST_LOSE_VERDICT=1 drops the reporting step, which is
        # the ONLY deterministic way to reach the belt arm below: the race it
        # covers is too rare to hit by luck, and a guard that can only be
        # exercised by luck is an untested guard. tools/teeth_run_selftest.sh replants through it.
        if [ "${VELO_MEMCAP_TEST_LOSE_VERDICT:-0}" = 1 ]; then
            # LOUD, unlike the two knobs above: those degrade to a weaker but
            # VALID path, while this one makes every scope run report a cage
            # kill it did not necessarily suffer. A wrong verdict in the safe
            # direction is still a wrong verdict, and this file's posture is
            # that the silent version of that is the worse outcome.
            echo "memcap: VELO_MEMCAP_TEST_LOSE_VERDICT=1 — the cgroup" \
                "verdict is being DROPPED on purpose; every caged run will" \
                "report a memory kill. This is a replant seam, not a knob." >&2
        else
            _mc_wrapped="$_mc_wrapped; _mc_cg=\$(awk -F: '/^0::/{print \$3}' \
/proc/self/cgroup 2>/dev/null); _mc_ev=\$(awk '/^oom_kill /{print \$2}' \
\"/sys/fs/cgroup\$_mc_cg/memory.events\" 2>/dev/null); \
echo \"\$_mc_ev\" >'$_mc_oomf'; echo done >'$_mc_endf'"
        fi
        velo_memcap_run_scope "$_mc_mem" "$_mc_secs" "$_mc_wrapped" "$_mc_unit" ||
            _mc_outer=$?
        # RESET-FAILED, UNCONDITIONALLY, right after the run: an OOM-killed
        # scope is left FAILED by systemd (see velo_memcap_run_scope's own
        # header) whether this run answered, timed out, or was itself the
        # kill, so there is no narrower condition worth branching on — a
        # scope that never failed makes this a silent no-op. Best-effort
        # only: `systemctl` absent or the reset itself failing must never
        # affect this function's OWN verdict, which is why its status is
        # thrown away rather than folded into `_mc_outer`.
        if command -v systemctl >/dev/null 2>&1; then
            # What left the command's process group: a no-op on an empty scope.
            systemctl --user kill --signal=SIGKILL "$_mc_unit" \
                >/dev/null 2>&1 || :
            systemctl --user reset-failed "$_mc_unit" >/dev/null 2>&1 || :
        fi
    elif [ "$_mc_cage" = footprint ]; then
        velo_memcap_have_footprint || {
            echo "memcap: the footprint cage was asked for, and there is no" \
                "tools/macos_cage here (VELO_MACOS_CAGE)" >&2
            exit 2
        }
        velo_memcap_run_footprint "$_mc_kb" "$_mc_secs" \
            "$_mc_wrapped; echo done >'$_mc_endf'" "$_mc_oomf.ev" ||
            _mc_outer=$?
        # The cage's own evidence, in the shape the scope arm reads.
        _mc_ev=$(awk '/^oom_kill /{print $2}' "$_mc_oomf.ev" 2>/dev/null)
        rm -f "$_mc_oomf.ev"
        echo "${_mc_ev:-0}" >"$_mc_oomf"
    else
        velo_memcap_run_ulimit "$_mc_kb" "$_mc_secs" "$_mc_wrapped" ||
            _mc_outer=$?
    fi
    # The footprint cage's 124 is the clock only when the wrapper never ended:
    # a command that returns 124 itself still records its status.
    _mc_clock=false
    if [ "$_mc_outer" -eq 124 ]; then
        if [ "$_mc_cage" != footprint ] || [ ! -f "$_mc_endf" ]; then
            _mc_clock=true
        fi
    fi
    if $_mc_clock; then
        rm -f "$_mc_rcf" "$_mc_oomf" "$_mc_endf"
        VELO_MEMCAP_KILL=clock
        return 1
    fi
    if [ ! -f "$_mc_rcf" ]; then
        VELO_MEMCAP_KILL=memory
        return 1
    fi
    if [ "$_mc_cage" != ulimit ] && [ ! -f "$_mc_endf" ]; then
        # The command finished — there is a status file — but the shell that
        # was to report the cgroup's verdict never reached its sentinel. See
        # the header: under this cage nothing else ends that shell, so this
        # is a kill and the status it left behind is not an answer.
        rm -f "$_mc_rcf" "$_mc_oomf"
        VELO_MEMCAP_KILL=memory
        return 1
    fi
    _mc_oom=$(cat "$_mc_oomf" 2>/dev/null || echo 0)
    rm -f "$_mc_oomf" "$_mc_endf"
    # Was the cgroup's own counter actually READ (a number, possibly 0)? Only
    # then is its zero evidence that the cage killed nothing (gitea #531): a
    # command that merely RETURNED 137/143 is then an answer, not a kill.
    _mc_oom_read=false
    case $_mc_oom in
    '' | *[!0-9]*) _mc_oom=0 ;;
    *) [ "$_mc_cage" != ulimit ] && _mc_oom_read=true ;;
    esac
    VELO_MEMCAP_RC=$(cat "$_mc_rcf")
    rm -f "$_mc_rcf"
    if [ "$_mc_oom" -gt 0 ]; then
        # The cgroup killed something. Whatever the command managed to
        # report, this run produced no trustworthy answer.
        VELO_MEMCAP_KILL=memory
        return 1
    fi
    case $VELO_MEMCAP_RC in
    '' | *[!0-9]*)
        # A truncated write is itself evidence the cage fired mid-echo.
        VELO_MEMCAP_KILL=memory
        return 1
        ;;
    137 | 143)
        # THE CGROUP'S OWN EVIDENCE decides when it was read: a zero
        # `oom_kill` with the sentinel present means nothing was OOM-killed,
        # so a RETURNED 137/143 (a program that exits with that status, or
        # was signalled by something other than the cage) is the command's
        # answer. Without the counter (cgroup v1, the ulimit cage) the
        # code-set guess stays.
        if ! $_mc_oom_read; then
            VELO_MEMCAP_KILL=memory
            return 1
        fi
        ;;
    esac
    return 0
}

# velo_memcap_run_capped <rcfile> <mem_kb> <secs> <cmd-string> [file_kb]
#
# THE CAGE FOR A GATE WHOSE VERDICT *IS* THE COMMAND'S EXIT STATUS — the
# scope-first sibling of velo_memcap_run_ulimit, and the one every sweep gate
# in this tree now calls (perf_smoke.sh, perf_smoke_run.sh, count_native.sh,
# cmake_lib_gate.sh, emit_link_gate.sh). It returns the command's own status,
# so a caller migrating from velo_memcap_run_ulimit changes the function name
# and the leading <rcfile> and nothing else.
#
# WHY IT PREFERS THE CGROUP, and why that is not an ideological purge of
# `ulimit -v`. RLIMIT_AS bounds ADDRESS SPACE, and address space is not the
# resource these gates need bounded — it is merely the one that tends to
# correlate with it. MEASURED 2026-09-03 on the 32-thread box, with
# -DVELO_TENSOR_ACCEL=ON: a threaded OpenBLAS reserves its buffer pool in an
# ELF CONSTRUCTOR, before `main`, so a `velo` linked against Debian's
# libopenblas needs MORE THAN 4 GiB of address space to start (ok at 6144 MB,
# fails at 4096) while its peak RSS is unchanged at ~85 MB. Under the 2 GiB
# `ulimit -v` these gates carried, EVERY velo invocation died before main with
# "OpenBLAS error: Memory allocation still failed after 10 retries" — 11 of
# 138 ctest cases red, and, worse, perf_smoke GREEN while measuring 154 emits
# that never ran (its own arms read that exit 1 as the emitter's verdict, the
# one class it is documented to pass through). The cgroup's MemoryMax counts
# RESIDENT memory, which is what the kernel OOM-kills on and what the
# 2026-08-14 runaway actually consumed, so it admits the reservation and still
# stops the runaway at the same 2 GiB.
#
# RLIMIT_DATA WAS THE OTHER CANDIDATE AND IT IS MEASURED OUT, not assumed out.
# Linux >= 4.7 counts private anonymous mmap against it, so it looked like a
# cheap RSS-shaped RLIMIT; but OpenBLAS's pool is private, writable and
# anonymous, so it is counted: MEASURED, the same binary needs `ulimit -d`
# above 4 GiB too (fails at 4096 MB, ok at 8192) while the default build runs
# happily at 128 MB. It buys exactly nothing here.
#
# THE FALLBACK STAYS, and it is the same `ulimit -v` cage as before — a box
# with no systemd user session (cron, CI, ssh without lingering) is still
# capped, just on the coarser resource. What such a box may NOT do is run an
# accel-linked binary under it: there the child dies before `main` with rc=1,
# which three of these callers read as a DECLINE and pass (reproduced by
# review: perf_smoke EXITED 0 over 168 dead emits). That combination is
# REFUSED at startup by velo_memcap_guard_binary rather than left to fail
# loudly-but-wrongly, and the declaration it makes is mandatory — see the
# first arm of this function.
#
# THE CAGE KILL IS TRANSLATED TO THE STATUS THE `ulimit` PATH WOULD HAVE
# PRODUCED — 137 for memory, 124 for the clock — rather than being reported
# through a new channel. Callers already classify those two (perf_smoke.sh
# tests `>= 128` and `== 124` explicitly, with the reasoning in place), and a
# scope's raw status is exactly the thing that cannot be classified: MEASURED
# in velo_memcap_run's header, an OOM kill under a scope came back as 137, 143
# or a plain 15 across otherwise identical runs. The real verdict comes from
# velo_memcap_run's cgroup reader; this function only re-spells it in the
# vocabulary the call sites were written against. VELO_MEMCAP_KILL and
# VELO_MEMCAP_RC are set as velo_memcap_run sets them, and VELO_MEMCAP_CAGE
# names which cage ran, for a diagnostic that must not claim the wrong one.
velo_memcap_run_capped() {
    _mcc_rcf=$1
    _mcc_kb=$2
    _mcc_secs=$3
    _mcc_cmd=$4
    _mcc_file_kb=${5:-0}
    # THE DECLARATION IS MANDATORY, and that is what makes the
    # reserves-address-space refusal impossible to forget rather than merely
    # available. A caller must have called velo_memcap_guard_binary (or
    # velo_memcap_guard_none, for a gate that runs no velo-linked child) at
    # startup; without it this function cannot know whether the `ulimit`
    # fallback it is about to use is a legal cage for the child, and "cannot
    # know" must not silently read as "safe" — that is the exact shape the
    # review found in three callers that had been patched one at a time.
    # A NEW caller therefore fails here immediately and says what to add,
    # rather than shipping a sweep that passes green over dead runs.
    if [ "${_velo_memcap_guard_done:-no}" != yes ]; then
        echo "memcap: velo_memcap_run_capped called without a startup" \
            "declaration. Call velo_memcap_guard_binary <the-velo-binary>" \
            "beside velo_memcap_require_kb (or velo_memcap_guard_none if" \
            "this gate runs no velo-linked child) — the cage cannot be" \
            "chosen safely without it." >&2
        exit 2
    fi
    # The defensive half of velo_memcap_require_kb, for the same measured
    # reason velo_memcap_run_ulimit carries it: a non-numeric cap must never
    # degrade to an UNCAPPED run behind a redirected stderr.
    case $_mcc_kb in
    '' | *[!0-9]*)
        echo "memcap: refusing to run UNCAPPED — the memory cap" \
            "'$_mcc_kb' is not a number of KB. Validate it at startup" \
            "with velo_memcap_require_kb." >&2
        exit 2
        ;;
    esac
    if velo_memcap_have_scope; then
        VELO_MEMCAP_CAGE=scope
        # `ulimit -c 0` and the optional `ulimit -f` ride INSIDE the scope's
        # shell: the cgroup bounds memory, and neither core files nor output
        # volume is memory. Separate `ulimit` calls, never combined — the
        # dash lesson in velo_memcap_run_ulimit applies to this shell too.
        _mcc_pre="ulimit -c 0; "
        if [ "$_mcc_file_kb" -gt 0 ]; then
            _mcc_pre="$_mcc_pre ulimit -f $((_mcc_file_kb * 2)); "
        fi
        if velo_memcap_run scope "${_mcc_kb}K" "$_mcc_kb" "$_mcc_secs" \
            "$_mcc_rcf" "$_mcc_pre$_mcc_cmd"; then
            return "$VELO_MEMCAP_RC"
        fi
        case ${VELO_MEMCAP_KILL:-memory} in
        clock) VELO_MEMCAP_RC=124 ;;
        *) VELO_MEMCAP_RC=137 ;;
        esac
        return "$VELO_MEMCAP_RC"
    fi
    if velo_memcap_have_footprint; then
        VELO_MEMCAP_CAGE=footprint
        _mcc_pre="ulimit -c 0; "
        if [ "$_mcc_file_kb" -gt 0 ]; then
            _mcc_pre="$_mcc_pre ulimit -f $((_mcc_file_kb * 2)); "
        fi
        if velo_memcap_run footprint "" "$_mcc_kb" "$_mcc_secs" \
            "$_mcc_rcf" "$_mcc_pre$_mcc_cmd"; then
            return "$VELO_MEMCAP_RC"
        fi
        case ${VELO_MEMCAP_KILL:-memory} in
        clock) VELO_MEMCAP_RC=124 ;;
        *) VELO_MEMCAP_RC=137 ;;
        esac
        return "$VELO_MEMCAP_RC"
    fi
    VELO_MEMCAP_CAGE=ulimit
    VELO_MEMCAP_KILL=""
    _mcc_rc=0
    velo_memcap_run_ulimit "$_mcc_kb" "$_mcc_secs" "$_mcc_cmd" \
        "$_mcc_file_kb" || _mcc_rc=$?
    VELO_MEMCAP_RC=$_mcc_rc
    return "$_mcc_rc"
}

# velo_memcap_outcome <rc> -- print HOW the last velo_memcap_run_capped /
# velo_memcap_measure call ended, for a REPORTER that classifies the run
# (gitea #679): `memory` (the cage killed it for memory), `clock` (the cage
# killed it at the time limit), `signal` (the measured program died of a
# signal: VELO_MEMCAP_SIGNAL, set only by velo_memcap_measure from GNU time's
# wait status), else `exited` (the program RETURNED <rc>, whatever its value).
# Under the scope cage the verdict is velo_memcap_run's own cgroup evidence
# (VELO_MEMCAP_KILL) and the status is NOT consulted: run_capped re-spells every
# cage kill as 137/124, so a main that simply RETURNS 137 or 124 must not read
# as a kill. The `ulimit` fallback has no such evidence and keeps the code-set
# guess (137 memory / 124 clock), as velo_memcap_run does. Call it in the
# same shell (or subshell) that ran the command: it reads that call's globals.
velo_memcap_outcome() {
    case ${VELO_MEMCAP_KILL:-} in
    memory | clock)
        echo "$VELO_MEMCAP_KILL"
        return 0
        ;;
    esac
    if [ "${VELO_MEMCAP_CAGE:-}" = ulimit ] || [ -z "${VELO_MEMCAP_CAGE:-}" ]; then
        case $1 in
        137)
            echo memory
            return 0
            ;;
        124)
            echo clock
            return 0
            ;;
        esac
    fi
    if [ -n "${VELO_MEMCAP_SIGNAL:-}" ]; then
        echo signal
    else
        echo exited
    fi
}

# velo_memcap_capture [--merge] <cmd> [args...]
#
# THE BOUNDED `$(...)` (gitea #656). Use it as `out=$(velo_memcap_capture cmd
# args)` wherever a harness command-substitutes a PROGRAM's output. A cage
# bounds the child, `ulimit -f` bounds files — and `$(...)` grows THE SHELL,
# which nothing bounds: on 2026-10-16 parity.sh's `native=$(./prog)` grew to
# 12 GB over a runaway native printer and the kernel's global OOM killer took
# the session's terminal scope. So the command writes to a temp FILE on the
# scratch volume (never /tmp: a tmpfs is RAM) under `ulimit -f`, and the file
# is printed back only when it is under the bound.
#
# stdout only by default; the command's stderr passes through untouched. With
# --merge both streams go to the file in their real interleaving (the
# `2>&1` form: write `$(velo_memcap_capture --merge cmd)`, not `cmd 2>&1`,
# or the stderr half would reach the substitution unbounded).
#
# Returns the command's own status, or 125 past the bound — with the output
# LEFT UNREAD and `OUTPUT RUNAWAY: ...` in its place: on stdout under --merge
# (the stream the caller captures both into, so its failure message names
# it), on stderr otherwise. The bound is
# VELO_HARNESS_OUT_MB (default 64; the run_tests.py knob too). `ulimit -f` is
# set from it as well, so a runaway stops at the bound rather than filling the
# volume; it also bounds any file the command writes itself, which no caller
# of this has any need to make that large. An env assignment for the command
# goes through `env` (`velo_memcap_capture env K=V cmd`): a prefix assignment
# on a shell FUNCTION call is not portable.
velo_memcap_capture() {
    _vcc_merge=no
    if [ "${1:-}" = --merge ]; then
        _vcc_merge=yes
        shift
    fi
    _vcc_mb=${VELO_HARNESS_OUT_MB:-64}
    case $_vcc_mb in
    '' | *[!0-9]* | 0)
        echo "memcap: VELO_HARNESS_OUT_MB must be a positive integer of" \
            "MB: '$_vcc_mb'" >&2
        return 2
        ;;
    esac
    # A MIRROR of tools/scratch_root.sh's default (the one copy of the rule;
    # not sourced here because it `exit`s on failure, which would end the
    # caller's `$(...)` with no message). An interrupted capture leaves its
    # velo_capture_* file behind; tools/scratch_gc.sh reaps repo copies only.
    _vcc_dir=${VELO_SCRATCH:-/var/tmp/velo-scratch}
    mkdir -p "$_vcc_dir" 2>/dev/null || _vcc_dir=/var/tmp
    _vcc_f=$(mktemp "$_vcc_dir/velo_capture_XXXXXX") || {
        echo "memcap: velo_memcap_capture cannot make a temp file in" \
            "$_vcc_dir" >&2
        return 2
    }
    _vcc_rc=0
    # `ulimit -f` counts 512-byte blocks (dash, and bash in POSIX mode; plain
    # bash counts KB, which only doubles the disk bound — the size test below
    # is in bytes and holds either way). A separate subshell so the limit
    # never reaches the caller; `ulimit -c 0` because the SIGXFSZ that stops a
    # runaway would otherwise dump core.
    _vcc_blocks=$((_vcc_mb * 2048))
    if [ "$_vcc_merge" = yes ]; then
        (ulimit -c 0 && ulimit -f "$_vcc_blocks" && exec "$@") \
            >"$_vcc_f" 2>&1 || _vcc_rc=$?
    else
        (ulimit -c 0 && ulimit -f "$_vcc_blocks" && exec "$@") \
            >"$_vcc_f" || _vcc_rc=$?
    fi
    _vcc_size=$(wc -c <"$_vcc_f" | tr -d ' ')
    if [ "$_vcc_size" -ge $((_vcc_mb * 1048576)) ]; then
        rm -f "$_vcc_f"
        # Name the program, not `env` or its K=V assignments.
        _vcc_name=$1
        for _vcc_w in "$@"; do
            case $_vcc_w in
            env | *=*) ;;
            *)
                _vcc_name=$_vcc_w
                break
                ;;
            esac
        done
        _vcc_note="OUTPUT RUNAWAY: $_vcc_name wrote ${_vcc_size}+ bytes, past"
        _vcc_note="$_vcc_note VELO_HARNESS_OUT_MB=$_vcc_mb; killed, output"
        _vcc_note="$_vcc_note left unread"
        if [ "$_vcc_merge" = yes ]; then
            echo "$_vcc_note"
        else
            echo "$_vcc_note" >&2
        fi
        return 125
    fi
    cat "$_vcc_f"
    rm -f "$_vcc_f"
    return "$_vcc_rc"
}

# velo_memcap_cause <rc> <secs> <mem_kb> -- print WHO ended the last caged run,
# for a diagnostic that must not call a status the cage did not cause a cage
# kill (gitea #1635): "the <secs>s clock", the cage note (a memory kill), or,
# for any other status, what it was. Reads velo_memcap_outcome's evidence, so
# call it in the shell that ran the command. A caller keeps its OWN failure
# rule (a 137 is still no verdict); only the attribution comes from here.
velo_memcap_cause() {
    case $(velo_memcap_outcome "$1") in
    memory) printf 'the %s\n' "$(velo_memcap_cage_note "$3")" ;;
    clock) printf 'the %ss clock\n' "$2" ;;
    *)
        if [ "$1" -ge 128 ] && [ "${VELO_MEMCAP_CAGE:-ulimit}" = ulimit ]; then
            # No cgroup counter here: a failed allocation under the cap can
            # end a program this way.
            printf 'signal %s (under the address-space cap a failed allocation can end a run so)\n' "$(($1 - 128))"
        elif [ "$1" -ge 128 ]; then
            printf 'signal %s, which the cage did not send\n' "$(($1 - 128))"
        else
            printf 'exit %s, which the cage did not cause\n' "$1"
        fi
        ;;
    esac
}

# How to NAME the cage in a diagnostic — the resource it actually bounds, so a
# reader sent looking for "the address-space cap" is not looking for a limit
# that was never set. Prints e.g. "2097152 KB RSS cap (cgroup)".
velo_memcap_cage_note() {
    if [ "${VELO_MEMCAP_CAGE:-ulimit}" = scope ]; then
        printf '%s KB RSS cap (cgroup MemoryMax)\n' "$1"
    elif [ "${VELO_MEMCAP_CAGE:-ulimit}" = footprint ]; then
        printf '%s KB physical-footprint cap (macos_cage)\n' "$1"
    else
        printf '%s KB address-space cap (RLIMIT_AS)\n' "$1"
    fi
}

# velo_memcap_looks_instrumented <cmd-string> [cmake-cache]
#
# Does this run involve a SANITIZED binary? Returns 0 if so. ONE spelling,
# because two sniffs drift and the STRICTER one is the safe one: an
# instrumented run under `ulimit -v` dies before main, so a sniff that misses
# turns every such run into a phantom failure. (teeth.sh and teeth_run.sh had
# two different lists until a review pointed out one of them had to be
# wrong.) The CMakeCache argument is optional — a caller that knows which
# build dir the command will use should pass it, since a command like
# `./build-asan/tests/unit/x` names no sanitizer flag at all.
velo_memcap_looks_instrumented() {
    # One arm per pattern rather than an alternation split over two lines:
    # dash rejects a newline after `|` inside a case pattern list, and the
    # whole file then fails to SOURCE — every caller exits 2 for a reason
    # that has nothing to do with memory.
    case $1 in
    *asan* | *ASAN* | *build-asan*) return 0 ;;
    *tsan* | *build-tsan*) return 0 ;;
    *sanitize=address* | *sanitize=thread*) return 0 ;;
    esac
    if [ -n "${2:-}" ] && [ -f "$2" ] &&
        grep -q 'fsanitize=\(address\|thread\)' "$2" 2>/dev/null; then
        return 0
    fi
    return 1
}

# velo_memcap_reserves_address_space <binary> [cmake-cache]
#
# Does this binary RESERVE address space it never makes resident? Returns 0 if
# so, and the answer means one thing: `ulimit -v` is not a legal cage for it.
#
# THE SECOND MEMBER OF THE CLASS velo_memcap_looks_instrumented NAMES, and a
# SEPARATE predicate on purpose — the two share a consequence, not a reason.
# ASan reserves ~15 TB of SHADOW map; a `-DVELO_TENSOR_ACCEL=ON` build links a
# threaded OpenBLAS that reserves its buffer pool in an ELF CONSTRUCTOR, sized
# to the machine's core count. MEASURED 2026-09-03 on the 32-thread box: such a
# `velo` needs more than 4 GiB of address space to reach `main` (ok at 6144 MB,
# fails at 4096) with peak RSS unchanged at ~85 MB, and dies with "OpenBLAS
# error: Memory allocation still failed after 10 retries" below that. Folding
# the two into one sniff would put an ASan diagnostic in front of a reader whose
# problem is a BLAS, which is how a guard stops being read.
#
# TWO ARMS, and the BINARY one is the load-bearing half. A gate is handed a
# `velo` path, not a build directory, and `VELO_BIN` can point anywhere — so a
# cache-only sniff would answer "not known to reserve" for exactly the hand
# runs that most need the answer. The binary arm greps the DT_NEEDED strings
# (`libopenblas.so` / `libcblas.so` / `libblas.so`), which is the same shape
# tools/parity-asan.sh already uses to recognise an instrumented binary.
# MEASURED: 1 hit on an accel `velo`, 0 on the default `velo` and on the
# default test binaries — the `.so` in the pattern is what keeps it off a
# stray mention of the word. The cache arm stays for a caller that has a build
# dir and no binary yet (tools/teeth_run.sh reverts and builds a COPY, and
# names no binary at the point it must choose a cage).
velo_memcap_reserves_address_space() {
    if [ -n "${1:-}" ] && [ -f "$1" ] &&
        grep -qaE 'lib(openblas|cblas|blas)\.so' "$1" 2>/dev/null; then
        return 0
    fi
    [ -n "${2:-}" ] && [ -f "$2" ] &&
        grep -q '^VELO_HAVE_CBLAS:INTERNAL=1' "$2" 2>/dev/null
}

# velo_memcap_guard_binary <binary> [cmake-cache]
#
# THE REFUSAL, IN ONE PLACE. Call it once at startup, right after the cap knob
# is validated, with the binary the gate is about to run. It records the answer
# for velo_memcap_run_capped and, on the ONE dangerous combination, exits 2.
#
# THE DANGEROUS COMBINATION IS "FALLBACK CAGE" AND "RESERVES", and nothing
# else. On a box with a session bus the scope arm bounds RSS and an accel
# binary is perfectly cageable, so this must stay silent there; on a default
# build nothing reserves, so it must stay silent under BOTH arms. It fires only
# where `ulimit -v` is the cage AND the binary cannot live under it.
#
# WHY IT IS A REFUSAL AND NOT A WARNING. Under RLIMIT_AS an accel binary dies
# BEFORE `main` with rc=1 and no output, and rc=1 from an emitter is the
# IGNORABLE class in every sweep gate here — "a decline, another gate's
# business". A review reproduced exactly that: with the real accel binary and
# VELO_MEMCAP_NO_SCOPE=1, tools/perf_smoke.sh EXITED 0 over 168 programs whose
# emitter never ran, and tools/parity.sh reported EMIT DECLINED (exit 3, its
# "safe" class) for the same pre-`main` death. The four strict gates
# (count_native, perf_smoke_run, cmake_lib_gate, emit_link_gate) fail loudly
# there, but they fail with the WRONG DIAGNOSIS. So the honest outcome is not
# "fail loudly at the cap" — it is to refuse to run a sweep that cannot mean
# anything, and to say which combination made it so.
#
# `exit`, not `return`: this is an environment problem for the whole script,
# the same posture velo_memcap_require_kb and tools/scratch_root.sh take, and
# a returned status here would be scored by the caller as a run's verdict —
# which is the very confusion being closed. 2 is "usage / environment
# problem" in every caller's documented exit table, and is a decline in none.
velo_memcap_guard_binary() {
    _velo_memcap_guard_done=yes
    _velo_memcap_reserving=no
    if velo_memcap_reserves_address_space "${1:-}" "${2:-}"; then
        _velo_memcap_reserving=yes
    fi
    if [ "$_velo_memcap_reserving" = no ] || velo_memcap_have_cage; then
        return 0
    fi
    echo "memcap: REFUSING TO RUN — '${1:-the binary}' links a CBLAS whose" \
        "threaded OpenBLAS reserves more than 4 GiB of ADDRESS SPACE in an" \
        "ELF constructor (measured), and there is no" \
        "'systemd-run --user --scope' here to cage it by RSS instead." >&2
    echo "  Under the 'ulimit -v' fallback every run would die before main" \
        "with rc=1 — which this gate would read as a DECLINE and pass." \
        "A sweep that measures nothing while reporting success is the one" \
        "outcome worse than a red one." >&2
    echo "  Run where a systemd user session exists, or build without" \
        "-DVELO_TENSOR_ACCEL=ON." >&2
    exit 2
}

# velo_memcap_guard_none
#
# The declaration for a caller that runs no velo-linked binary at all. It
# exists so that "this gate thought about it" and "this gate forgot" are
# different states — see the refusal at the top of velo_memcap_run_capped.
velo_memcap_guard_none() {
    _velo_memcap_guard_done=yes
    _velo_memcap_reserving=no
}

# "8G" / "512M" / "2048K" / a bare byte count -> kibibytes, for `ulimit -v`.
# Prints nothing and returns 1 on a malformed size, so a caller can be loud
# about it: a cap the shell silently refused to set is worse than no cap,
# because everything downstream then believes memory is somebody else's
# problem.
velo_memcap_size_to_kb() {
    _mc_n=$1
    _mc_mul=0
    case $_mc_n in
    *[Gg]) _mc_n=${_mc_n%?} _mc_mul=1048576 ;;
    *[Mm]) _mc_n=${_mc_n%?} _mc_mul=1024 ;;
    *[Kk]) _mc_n=${_mc_n%?} _mc_mul=1 ;;
    esac
    case $_mc_n in
    '' | *[!0-9]*) return 1 ;;
    esac
    if [ "$_mc_mul" -eq 0 ]; then
        printf '%s\n' $((_mc_n / 1024)) # a bare BYTE count
    else
        printf '%s\n' $((_mc_n * _mc_mul))
    fi
}

# velo_memcap_signal_of <time-output-file> -- the ONE reader of GNU time's
# "Command terminated by signal N" line (gitea #517, #465): prints N when the
# timed program DIED of a signal, nothing when it exited (whatever its status,
# so a returned 141 prints nothing). Used by velo_memcap_measure and by
# tools/parity.sh, which times each side with GNU `time -o <file>`.
velo_memcap_signal_of() {
    sed -n 's/^Command terminated by signal \([0-9][0-9]*\)$/\1/p' "$1" 2>/dev/null | head -n 1
}

# velo_memcap_measure <rc-file> <mem_kb> <timeout_s> <cmd-string> [file_kb]
#
# THE ONE PEAK-RSS READER (gitea #388, DEC-SP-7): velo_memcap_run_capped with
# the command's resident high-water and wall clock MEASURED, not merely bounded.
# tools/memory_report.sh reads peak memory through this and tools/rss_pin.sh
# prints it beside its verdict, so the tree has a single way of reading peak
# RSS (GNU `time -f %M`, the child's ru_maxrss).
#
# Same contract as velo_memcap_run_capped (the startup declaration is still
# mandatory; the status is VELO_MEMCAP_RC / this function's status; 137/124 on
# a cage kill). On return:
#   VELO_MEMCAP_PEAK_KB  peak resident KB of the command, or EMPTY when there
#                        is no GNU time or the run was killed
#                        before it could report
#   VELO_MEMCAP_WALL_S   wall seconds (two decimals), same emptiness rule
#
# The command is written to a temp script and run as `time ... sh <script>`
# inside the cage, so <cmd-string> keeps its exact quoting (no re-quoting
# through a second `sh -c`). The measured process is the shell and what it
# execs or forks: ru_maxrss of a waited child covers its descendants. After
# the call VELO_MEMCAP_SIGNAL is the signal number when the measured program
# DIED of a signal (real wait status, below), else empty -- a program that
# merely returned 129..159 leaves it empty. It is ALSO empty without GNU time
# (the fallback below, a busybox/BSD time): a crash then looks like no signal,
# so a caller that classifies must require velo_memcap_have_gnu_time.
# The peak is the process's, INCLUDING the runtime's startup floor — a caller
# comparing two runs compares like with like.
velo_memcap_measure() {
    _mcm_rcf=$1
    VELO_MEMCAP_PEAK_KB=
    VELO_MEMCAP_WALL_S=
    VELO_MEMCAP_SIGNAL=
    if ! velo_memcap_have_gnu_time; then
        velo_memcap_run_capped "$@"
        return $?
    fi
    _mcm_script="$_mcm_rcf.measure.sh"
    _mcm_out="$_mcm_rcf.measure.out"
    printf '%s\n' "$4" >"$_mcm_script"
    rm -f "$_mcm_out"
    _mcm_rc=0
    velo_memcap_run_capped "$_mcm_rcf" "$2" "$3" \
        "'$VELO_MEMCAP_GNU_TIME' -f '%M %e' -o '$_mcm_out' sh '$_mcm_script'" "${5:-0}" ||
        _mcm_rc=$?
    # The LAST line: GNU time puts a "Command exited with non-zero status"
    # line first when the program fails.
    if [ -s "$_mcm_out" ]; then
        # THE REAL WAIT STATUS (gitea #517): a shell's `$?` of 128+N is
        # ambiguous -- a program whose main RETURNS 141 looks exactly like a
        # SIGPIPE death. GNU time reads wait4()'s status, so its "Command
        # terminated by signal N" line is the only unambiguous signal marker.
        # The program must be the thing time waits for (`exec` it in the
        # command string); a signal in a forked grandchild is not seen.
        VELO_MEMCAP_SIGNAL=$(velo_memcap_signal_of "$_mcm_out")
        _mcm_last=$(tail -n 1 "$_mcm_out")
        case $_mcm_last in
        [0-9]*" "[0-9]*)
            VELO_MEMCAP_PEAK_KB=${_mcm_last%% *}
            VELO_MEMCAP_WALL_S=${_mcm_last#* }
            ;;
        esac
    fi
    rm -f "$_mcm_script" "$_mcm_out"
    VELO_MEMCAP_RC=$_mcm_rc
    return "$_mcm_rc"
}

# velo_memcap_have_lsan -- does this platform's ASan carry LeakSanitizer?
# Apple's does not: ASAN_OPTIONS=detect_leaks=1 aborts the program there. The
# one platform test; VELO_MEMCAP_UNAME stands in for `uname -s` (a test seam).
velo_memcap_have_lsan() {
    [ "${VELO_MEMCAP_UNAME:-$(uname -s)}" != Darwin ]
}

# velo_memcap_have_gnu_time -- is there a GNU time: /usr/bin/time, else
# `gtime` on the PATH (Homebrew's gnu-time, where /usr/bin/time is BSD's)?
# "Present" is not enough: busybox's and BSD's `time` lack `-f`/`-o`, so
# velo_memcap_measure would silently report no peak. Probed by BEHAVIOUR (the
# one `-f '%M %e' -o <file>` form velo_memcap_measure uses must write two
# numbers), not by a `--version` string a vendor can rephrase. Returns 0/1;
# on 0, VELO_MEMCAP_GNU_TIME is the path of the one found.
velo_memcap_have_gnu_time() {
    for _hgt_t in /usr/bin/time gtime; do
        _hgt_t=$(command -v "$_hgt_t" 2>/dev/null) || continue
        [ -x "$_hgt_t" ] || continue
        _hgt_f=$(mktemp "${TMPDIR:-/tmp}/velo_gnutime_XXXXXX") || return 1
        "$_hgt_t" -f '%M %e' -o "$_hgt_f" true >/dev/null 2>&1 || :
        _hgt_l=$(tail -n 1 "$_hgt_f" 2>/dev/null)
        rm -f "$_hgt_f"
        case $_hgt_l in
        [0-9]*" "[0-9]*)
            VELO_MEMCAP_GNU_TIME=$_hgt_t
            return 0
            ;;
        esac
    done
    return 1
}

# velo_memcap_lsan_run <rcfile> <kb> <secs> <cmd-string> <outfile> [file-kb]
#   -- run <cmd-string> in the cgroup cage with LeakSanitizer on, stdout and
# stderr MERGED into <outfile>, then read the verdict with
# velo_memcap_lsan_parse. The CAGE is the cgroup's, or macOS's footprint cage:
# `ulimit -v` is illegal for an instrumented binary (ASan reserves ~15 TB of
# shadow), so this REFUSES (returns 2, says why) when there is neither, or
# when this platform's ASan has no LeakSanitizer (velo_memcap_have_lsan).
# The command must be an ASan-instrumented program (or a script that runs
# one); the caller has declared velo_memcap_guard_binary/_none as for
# velo_memcap_run_capped. Returns the command's rc (137 memory / 124 clock).
velo_memcap_lsan_run() {
    if ! velo_memcap_have_cage; then
        echo "memcap: velo_memcap_lsan_run needs the cgroup scope cage or" \
            "the footprint cage (ulimit -v is illegal for an ASan binary)" >&2
        echo "LeakSanitizer has encountered a fatal error: no cage" >"$5"
        return 2
    fi
    if ! velo_memcap_have_lsan; then
        echo "memcap: velo_memcap_lsan_run: this ASan has no LeakSanitizer" >&2
        echo "LeakSanitizer has encountered a fatal error: unavailable" >"$5"
        return 2
    fi
    _lr_rc=0
    velo_memcap_run_capped "$1" "$2" "$3" \
        "export ASAN_OPTIONS=\"\${ASAN_OPTIONS:+\$ASAN_OPTIONS:}detect_leaks=1\"; $4" \
        "${6:-0}" >"$5" 2>&1 || _lr_rc=$?
    return "$_lr_rc"
}

# velo_memcap_lsan_parse <outfile> -- print the live-at-exit verdict read from
# the merged output of an ASan/LSan run: the byte count from
# `SUMMARY: AddressSanitizer: N byte(s) leaked in M allocation(s)` (summed if
# several), `0` when no such line and no sanitizer complaint, `asan-error`
# when ASan reported a NON-leak finding (the number would be meaningless), and
# `lsan-unavailable` when LeakSanitizer could not run at all (ptrace
# forbidden): never a silent 0 for a run that did not look.
velo_memcap_lsan_parse() {
    if grep -q 'LeakSanitizer has encountered a fatal error' "$1" 2>/dev/null; then
        echo lsan-unavailable
        return 0
    fi
    if grep -E '^(==[0-9]+==)?ERROR: AddressSanitizer' "$1" >/dev/null 2>&1; then
        echo asan-error
        return 0
    fi
    _lp_sum=$(sed -n 's/^SUMMARY: AddressSanitizer: \([0-9][0-9]*\) byte(s) leaked in.*/\1/p' "$1" 2>/dev/null |
        awk '{ s += $1; n++ } END { if (n > 0) print s + 0 }')
    if [ -z "$_lp_sum" ]; then
        # No SUMMARY: a LeakSanitizer ERROR line without one is a leak report
        # we failed to size, never a 0.
        if grep -q 'ERROR: LeakSanitizer' "$1" 2>/dev/null; then
            echo leak-unparsed
        else
            echo 0
        fi
    else
        echo "$_lp_sum"
    fi
}
