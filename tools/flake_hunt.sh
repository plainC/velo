#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Run a ctest case N times under a synthetic CPU load and count the passes.
#
#     tools/flake_hunt.sh [--lease] [-B <build-dir>] [-c '<command>'] <ctest-regex> [N]
#
# Landings run beside several lane ladders at load 15-20 and above, so a test
# must pass under load by construction. This is the proof for a flake fix:
# the case fails some runs here before the fix and passes N of N after it.
#
# The load: the box's load governor (tools/velo_load.sh, gitea #1713)
# holds the 1-minute load average near FLAKE_HUNT_LOAD (default 1 x nproc)
# for as long as the hunt runs: a request of FLAKE_HUNT_LOAD / nproc owned
# by the hunt's pid, released when it ends, and ended by the governor at
# its next tick when the hunt is killed outright. What the box already
# carries counts, the hunted command's own threads included (the governor
# adds burners only up to the target, never past nproc of them), and
# requests of other hunts combine with this one as their maximum, never
# their sum; the first run starts FLAKE_HUNT_SETTLE_SECS (default 12) after
# the request, once the burners run. A hunt longer than the governor's 12 h
# TTL renews its request before a run that could outlast it.
# FLAKE_HUNT_LOAD=0 asks for no load. FLAKE_HUNT_WHO names the request (and
# the lease); FLAKE_HUNT_VELO_LOAD names the governor's launcher (the
# self-test's seam). The hunted command's own cage (its scope, or macOS's
# footprint cage by its pid) is killed by a watchdog within a second of the
# hunt's death. The summary prints the load each run saw and the governor
# request.
#
# --lease runs the whole hunt inside a landq lane lease (tools/landq.sh of the
# clone's origin when that is a local repo, else this tree's;
# FLAKE_HUNT_LANDQ overrides; FLAKE_HUNT_WHO names the lane), so hunts count
# against the box's lane slots and cannot pile up; a lease that never runs the
# hunt, or one granted on another box, is no verdict. Each run is caged through
# tools/memcap.sh (FLAKE_HUNT_MEM, default 8G; FLAKE_HUNT_MAX_SECS clock,
# default 1800); a cage kill
# is reported apart from a failure. A skipped case (77) is no verdict.
#
# -c runs <command> (sh -c, cwd = the repo root) instead of ctest; the regex
# then only names the hunt.
# Failing runs' logs are kept under $VELO_SCRATCH/flake_hunt/<pid>/; the path
# is printed.
#
# Exit: 0 when every run passed, 1 when any failed or was cage-killed, 2 usage
# or no verdict (no such case, a skip, no cage, a load the governor did not
# take, a lease that did not run the hunt).

set -u

usage() {
    echo "usage: tools/flake_hunt.sh [--lease] [-B <build-dir>] [-c '<command>'] <ctest-regex> [N]" >&2
    exit 2
}

root=$(cd "$(dirname "$0")/.." && pwd)
build=$root/build
cmd=
lease=0
if [ "${1:-}" = --lease ]; then
    lease=1
    shift
fi
if [ "$lease" = 1 ] && [ -z "${FLAKE_HUNT_LEASED:-}" ]; then
    landq=${FLAKE_HUNT_LANDQ:-}
    if [ -z "$landq" ]; then
        origin=$(git -C "$root" config remote.origin.url 2>/dev/null)
        landq=$root/tools/landq.sh
        case $origin in
        /*) [ -f "$origin/tools/landq.sh" ] && landq=$origin/tools/landq.sh ;;
        esac
    fi
    . "$root/tools/scratch_root.sh"
    mkdir -p "$VELO_SCRATCH/flake_hunt" || exit 2
    st=$VELO_SCRATCH/flake_hunt/lease.$$
    rm -f "$st"
    sh "$landq" lease run --kind lane --who "${FLAKE_HUNT_WHO:-flake_hunt}" \
        --needs linux -- env FLAKE_HUNT_LEASED=1 FLAKE_HUNT_STATUS="$st" \
        sh "$0" "$@"
    lrc=$?
    if [ ! -s "$st" ]; then
        echo "flake_hunt: the lease did not run the hunt (landq exit $lrc)" >&2
        exit 2
    fi
    rc=$(cat "$st")
    rm -f "$st"
    exit "$rc"
fi
if [ -n "${FLAKE_HUNT_LEASED:-}" ] && [ "${LANDQ_REACH:-local}" != local ]; then
    echo "flake_hunt: the lease is on another box; this hunt burns this one" >&2
    exit 2
fi
while [ $# -gt 0 ]; do
    case $1 in
    -B) [ $# -ge 2 ] || usage; build=$2; shift 2 ;;
    -c) [ $# -ge 2 ] && [ -n "$2" ] || usage; cmd=$2; shift 2 ;;
    -h | --help) usage ;;
    -*) usage ;;
    *) break ;;
    esac
done
[ $# -ge 1 ] && [ $# -le 2 ] || usage
regex=$1
runs=${2:-20}
case $runs in '' | *[!0-9]*) usage ;; esac
[ "$runs" -ge 1 ] || usage

ncpu=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
target=${FLAKE_HUNT_LOAD:-$ncpu}
max_secs=${FLAKE_HUNT_MAX_SECS:-1800}
mem=${FLAKE_HUNT_MEM:-8G}
vload=${FLAKE_HUNT_VELO_LOAD:-$root/tools/velo_load.sh}
settle=${FLAKE_HUNT_SETTLE_SECS:-12}
case $target$max_secs$settle in *[!0-9]*) usage ;; esac
case $mem in '' | *[!0-9KMGT]*) usage ;; esac
# timeout(1) reads 0 as no clock at all.
[ "$max_secs" -ge 1 ] || usage
# The governor's factor (two decimals, 0.01 to 4) and the request's TTL:
# every run at its clock plus a minute, the settle and a minute's slack, at
# most the governor's 12 h (then renewed).
factor=$(awk -v t="$target" -v n="$ncpu" 'BEGIN {
    f = t / n; if (f > 4) f = 4; if (t > 0 && f < 0.01) f = 0.01
    printf "%.2f", (t > 0 ? f : 0) }')
ttl=$((runs * (max_secs + 60) + settle + 60))
renew=0
if [ "$ttl" -gt 43200 ]; then
    ttl=43200
    renew=1
fi

# The 1-minute load average; FLAKE_HUNT_LOADAVG names a file to read it from
# instead (the selftest's seam).
loadavg() {
    if [ -n "${FLAKE_HUNT_LOADAVG:-}" ]; then
        cut -d' ' -f1 "$FLAKE_HUNT_LOADAVG"
    elif [ -r /proc/loadavg ]; then
        cut -d' ' -f1 /proc/loadavg
    else
        uptime | sed 's/.*load averages*: *//; s/[, ].*//'
    fi
}
. "$root/tools/scratch_root.sh"
. "$root/tools/memcap.sh"
# The cage: the systemd user scope, else macOS's footprint cage.
if ! velo_memcap_have_cage; then
    echo "flake_hunt: needs a systemd user scope or tools/macos_cage (and perl)" >&2
    exit 2
fi
if velo_memcap_have_scope; then
    cage=scope
else
    cage=footprint
fi
mem_kb=0
if [ "$cage" = footprint ]; then
    mem_kb=$(velo_memcap_size_to_kb "$mem") || usage
fi
velo_memcap_guard_none
# A shell's `&` leaves SIGINT and SIGQUIT ignored, and the hunted command
# would inherit that: run_default_sigs execs its arguments with both at their
# defaults (GNU env, else perl: BSD env has no --default-signal).
if env --default-signal=INT,QUIT true >/dev/null 2>&1; then
    sigs_env=yes
else
    sigs_env=no
fi
run_default_sigs() {
    if [ "$sigs_env" = yes ]; then
        exec env --default-signal=INT,QUIT "$@"
    fi
    exec perl -e '$SIG{INT} = $SIG{QUIT} = "DEFAULT";
        exec { $ARGV[0] } @ARGV or die "flake_hunt: exec $ARGV[0]: $!\n"' "$@"
}
if [ -z "$cmd" ]; then
    if [ ! -f "$build/CTestTestfile.cmake" ]; then
        echo "flake_hunt: $build is not a configured build dir" >&2
        exit 2
    fi
    case $regex in *"'"*)
        echo "flake_hunt: a ctest regex with a single quote is refused" >&2
        exit 2
        ;;
    esac
    cmd="cd '$build' && ctest --output-on-failure -R '$regex'"
else
    cmd="cd '$root' && $cmd"
fi

base=$(loadavg)
if [ -n "${FLAKE_HUNT_PLAN:-}" ]; then
    # The plan only (the selftest's seam): no request, no runs.
    echo "flake_hunt: $regex x$runs, load $base -> target $target (governor factor $factor, ttl ${ttl}s)"
    exit 0
fi

logdir=$VELO_SCRATCH/flake_hunt/$$
mkdir -p "$logdir" || exit 2

# THE WATCHDOG: the hunted command's own cage scope (named in $cmdunitf by
# velo_memcap_run) lives only as long as the hunt. A hunt killed with -9 runs
# no trap, so this process, polling the hunt's pid every second, kills the
# scope the moment the hunt is gone.
cmdunitf=$logdir/cmdunit
VELO_MEMCAP_UNIT_FILE=$cmdunitf
export VELO_MEMCAP_UNIT_FILE
# A footprint cage (no cgroup scope) has no unit: memcap.sh writes the cage's
# pid here while it runs, and a TERM to it kills the command's group. The scope
# arm below never writes it.
cmdpidf=$logdir/cmdpid
VELO_MEMCAP_PID_FILE=$cmdpidf
export VELO_MEMCAP_PID_FILE
kill_cmd_scope() {
    cu=$(cat "$cmdunitf" 2>/dev/null)
    if [ -n "$cu" ]; then
        systemctl --user kill --signal=SIGKILL "$cu" >/dev/null 2>&1
        systemctl --user reset-failed "$cu" >/dev/null 2>&1
    fi
    cp=$(cat "$cmdpidf" 2>/dev/null)
    [ -z "$cp" ] || kill -TERM "$cp" 2>/dev/null
}
watchdog() {
    while kill -0 "$hunt_pid" 2>/dev/null; do
        sleep 1
    done
    kill_cmd_scope
    # The unit name is written just before the scope exists: once more.
    sleep 1
    kill_cmd_scope
}

req=
wd=
runpid=
stop_hunt() {
    # The command's own cage first: while a run is in flight the shell sits in
    # `wait`, so this runs from the TERM/INT trap at once.
    if [ -n "$runpid" ]; then
        kill_cmd_scope
        kill "$runpid" 2>/dev/null
        wait "$runpid" 2>/dev/null
        runpid=
        # A scope that was still starting when the first kill looked.
        sleep 1
        kill_cmd_scope
    fi
    if [ -n "$wd" ]; then
        kill "$wd" 2>/dev/null
        wait "$wd" 2>/dev/null
        wd=
    fi
    if [ -n "$req" ]; then
        sh "$vload" release "$req" >/dev/null 2>&1
        req=
    fi
    rm -f "$cmdunitf" "$cmdpidf" "$logdir/rc" "$logdir/rc.oom" "$logdir/rc.end" \
        "$logdir/verdict" "$logdir/request.err"
    rmdir "$logdir" 2>/dev/null
}
trap 'rc=$?; stop_hunt; [ -n "${FLAKE_HUNT_STATUS:-}" ] && echo "$rc" >"$FLAKE_HUNT_STATUS"' EXIT
trap 'stop_hunt; exit 130' INT
trap 'stop_hunt; exit 143' TERM

hunt_pid=$$
watchdog >/dev/null 2>&1 &
wd=$!
# The load: a governor request this hunt owns (its pid), so it ends with
# the hunt however the hunt ends.
# ask_load: a new request in $req (the old one, if any, released after),
# or exit 2: a request the launcher did not finish (no governor started)
# holds no load, and a hunt without it is no verdict.
ask_load() {
    old=$req
    new=$(sh "$vload" request "$factor" --ttl "${ttl}s" \
        --who "${FLAKE_HUNT_WHO:-flake_hunt}" --pid "$$" 2>"$logdir/request.err")
    vrc=$?
    case $new in '' | *[!0-9]*) [ "$vrc" -ne 0 ] || vrc=1 ;; esac
    if [ "$vrc" -ne 0 ]; then
        case $new in '' | *[!0-9]*) ;; *) sh "$vload" release "$new" >/dev/null 2>&1 ;; esac
        echo "flake_hunt: the load governor did not take the request:" \
            "$(cat "$logdir/request.err")" >&2
        exit 2
    fi
    req=$new
    asked=$(date +%s)
    [ -z "$old" ] || sh "$vload" release "$old" >/dev/null 2>&1
    rm -f "$logdir/request.err"
}
held=none
if [ "$target" -gt 0 ]; then
    ask_load
    held="request $req at $factor x $ncpu"
    # Two governor ticks: its first burners start on the second. In the
    # background, so a TERM's trap runs at once.
    sleep "$settle" &
    wait $!
fi
echo "flake_hunt: $regex x$runs, load $base -> target $target (governor: $held)"

exec 3<&0
pass=0
fail=0
kills=0
loads=
i=1
while [ "$i" -le "$runs" ]; do
    # Past the governor's TTL cap, a run that could outlast the request
    # renews it first; an uncapped TTL covers every run and the settle.
    if [ "$renew" = 1 ] && [ -n "$req" ] &&
        [ $(($(date +%s) - asked + max_secs + 60)) -gt "$ttl" ]; then
        ask_load
    fi
    log=$logdir/run$i.log
    # In the BACKGROUND, waited on: a shell defers a trapped TERM while a
    # foreground command runs, so a hunt ended by TERM would leave the
    # command's cage running to its clock. The verdict comes back through a
    # file (a background subshell's variables are lost). run_default_sigs
    # undoes the `&`'s ignored SIGINT and SIGQUIT, and stdin stays the hunt's
    # own (fd 3).
    rm -f "$logdir/verdict"
    (
        run_default_sigs sh -c '
            . "$1/tools/memcap.sh"
            velo_memcap_run "$7" "$2" "$8" "$3" "$4/rc" "$5" >"$6" 2>&1
            echo "$VELO_MEMCAP_RC ${VELO_MEMCAP_KILL:-exited}" >"$4/verdict"
        ' sh "$root" "$mem" "$max_secs" "$logdir" "$cmd" "$log" "$cage" "$mem_kb"
    ) <&3 &
    runpid=$!
    wait "$runpid"
    runpid=
    # velo_memcap_run's own verdict (the cgroup's): a 137 it did not call a
    # kill is the command's answer, not a cage kill.
    if ! read -r rc how <"$logdir/verdict" 2>/dev/null; then
        echo "flake_hunt: run $i left no verdict (so far PASS $pass FAIL $fail)" >&2
        exit 2
    fi
    now=$(loadavg)
    loads="$loads $now"
    if grep -q 'No tests were found' "$log"; then
        rm -f "$log"
        echo "flake_hunt: no ctest case matches '$regex' in $build" >&2
        exit 2
    fi
    if grep -Eq '\*\*\*Skipped|Not Run' "$log"; then
        echo "flake_hunt: '$regex' SKIPPED (nothing ran; log $log)" >&2
        exit 2
    fi
    if [ "$how" = memory ] || [ "$how" = clock ]; then
        kills=$((kills + 1))
        echo "  run $i: CAGE KILL ($how, load $now) log $log"
    elif [ "$rc" -eq 0 ]; then
        pass=$((pass + 1))
        rm -f "$log"
    else
        fail=$((fail + 1))
        echo "  run $i: FAIL (exit $rc, load $now) log $log"
    fi
    i=$((i + 1))
done
stop_hunt
echo "flake_hunt: $regex PASS $pass/$runs FAIL $fail CAGE KILL $kills (load per run:$loads; governor: $held)"
[ "$fail" -eq 0 ] && [ "$kills" -eq 0 ]
