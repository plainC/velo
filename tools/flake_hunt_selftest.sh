#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/flake_hunt.sh (ctest flake_hunt_tooling): the pass/fail
# count and exit status on stub commands, usage errors, the load asked of the
# box's governor (a stub: the factor, the hunt's pid as the owner, the
# release, a refusal), and the command's cage stopped with the hunt. On macOS
# the same rows run against the footprint cage. Skips (77) without a user
# systemd session or tools/macos_cage.

set -u
# A ladder run under a lease granted on another box carries that box's
# LANDQ_* variables; the --lease rows below must see the local box.
unset LANDQ_REACH LANDQ_BOX LANDQ_REQUEST FLAKE_HUNT_LEASED FLAKE_HUNT_STATUS \
    FLAKE_HUNT_LANDQ FLAKE_HUNT_WHO FLAKE_HUNT_LOAD FLAKE_HUNT_MAX_SECS \
    FLAKE_HUNT_MEM FLAKE_HUNT_SETTLE_SECS FLAKE_HUNT_VELO_LOAD \
    FLAKE_HUNT_LOADAVG FLAKE_HUNT_PLAN VELO_MEMCAP_UNIT_FILE \
    VELO_MEMCAP_PID_FILE
root=$(cd "$(dirname "$0")/.." && pwd)
hunt=$root/tools/flake_hunt.sh
fails=0

# THE BOUND: a selftest with no verdict after FLAKE_HUNT_SELFTEST_SECS (240,
# under ctest's 300 s clock) names the last row that passed and the hunt
# processes still alive, then ends itself, so a hang is a failure that says
# where, not a ctest timeout with an empty tail.
lastrow=$(mktemp)
echo "(none yet)" >"$lastrow"
bound=${FLAKE_HUNT_SELFTEST_SECS:-240}
self=$$
(
    trap 'kill "$nap" 2>/dev/null; exit 0' TERM
    sleep "$bound" &
    nap=$!
    wait "$nap"
    echo "flake_hunt_selftest: no verdict after ${bound}s; last row: $(cat "$lastrow" 2>/dev/null)" >&2
    ps -eo pid,ppid,stat,etime,args 2>/dev/null |
        grep -E 'flake_hunt|velo_load|systemd-run' | grep -v grep >&2
    kill -TERM "$self" 2>/dev/null
    sleep 3
    kill -KILL "$self" 2>/dev/null
) &
bound_pid=$!
cleanup() {
    kill "$bound_pid" 2>/dev/null
    rm -f "$lastrow"
}
trap cleanup EXIT
trap 'cleanup; exit 143' TERM

. "$root/tools/memcap.sh"
if velo_memcap_have_scope; then
    cage=scope
elif velo_memcap_have_footprint; then
    cage=footprint
else
    echo "flake_hunt_selftest: no user systemd session or macos_cage; skipping"
    exit 77
fi
# The hunted command's cage, from the hunt's state dir: its scope's name, or
# the footprint cage's pid.
cage_of() {
    if [ "$cage" = scope ]; then
        cat "$1/cmdunit" 2>/dev/null
    else
        cat "$1/cmdpid" 2>/dev/null
    fi
}
cage_live() {
    if [ "$cage" = scope ]; then
        systemctl --user is-active --quiet "$1"
    else
        kill -0 "$1" 2>/dev/null
    fi
}
cage_kill() {
    if [ "$cage" = scope ]; then
        systemctl --user kill --signal=SIGKILL "$1" >/dev/null 2>&1
    else
        kill -s TERM "$1" 2>/dev/null
    fi
}

check() {
    if [ "$2" = "$3" ]; then
        echo "ok   $1"
        echo "$1" >"$lastrow"
    else
        echo "FAIL $1: expected $2, got $3"
        fails=$((fails + 1))
    fi
}

# The probe: a copy of this script that hangs after the bound is armed.
if [ "${FLAKE_HUNT_SELFTEST_PROBE:-}" = hang ]; then
    sleep 60 &
    wait $!
fi
out=$(FLAKE_HUNT_LOAD=0 sh "$hunt" -c true pass 3 2>&1)
check "all pass exits 0" 0 $?
case $out in *"PASS 3/3 FAIL 0"*) r=yes ;; *) r=no ;; esac
check "all pass counted" yes "$r"

# Odd runs fail: a counter file outside the hunt's own state.
ctr=$(mktemp)
echo 0 >"$ctr"
out=$(FLAKE_HUNT_LOAD=0 sh "$hunt" \
    -c "n=\$((\$(cat '$ctr') + 1)); echo \$n > '$ctr'; [ \$((n % 2)) -eq 0 ]" \
    alt 4 2>&1)
check "a failing run exits 1" 1 $?
case $out in *"PASS 2/4 FAIL 2"*) r=yes ;; *) r=no ;; esac
check "failures counted" yes "$r"
logs=$(printf '%s\n' "$out" | sed -n 's/.* log \(.*\)$/\1/p')
for l in $logs; do
    [ -f "$l" ] || check "failing log kept" yes no
    # The log is the command's own output (none here), nothing of the cage's.
    check "a failing log holds the command's output alone" "" "$(cat "$l" 2>/dev/null)"
    rm -f "$l"
    rmdir "$(dirname "$l")" 2>/dev/null
done
rm -f "$ctr"

sh "$hunt" >/dev/null 2>&1
check "no regex is usage" 2 $?
sh "$hunt" x notanumber >/dev/null 2>&1
check "bad N is usage" 2 $?

# The ctest arm on a hand-written build dir: a pass, no match, a skip.
sb=$(mktemp -d)
cat >"$sb/CTestTestfile.cmake" <<'CT'
add_test(ok "true")
add_test(skip "sh" "-c" "exit 77")
set_tests_properties(skip PROPERTIES SKIP_RETURN_CODE 77)
CT
FLAKE_HUNT_LOAD=0 sh "$hunt" -B "$sb" '^ok$' 2 >/dev/null 2>&1
check "ctest pass exits 0" 0 $?
FLAKE_HUNT_LOAD=0 sh "$hunt" -B "$sb" '^nomatch$' 1 >/dev/null 2>&1
check "ctest no match is no verdict" 2 $?
out=$(FLAKE_HUNT_LOAD=0 sh "$hunt" -B "$sb" '^skip$' 1 2>&1)
check "ctest skip is no verdict" 2 $?
for l in $(printf '%s\n' "$out" | sed -n 's/.*(nothing ran; log \(.*\))$/\1/p'); do
    rm -f "$l"
    rmdir "$(dirname "$l")" 2>/dev/null
done
FLAKE_HUNT_LOAD=0 sh "$hunt" -B "$sb/none" '^ok$' 1 >/dev/null 2>&1
check "unconfigured build dir is usage" 2 $?
rm -rf "$sb"

# The load is a request to the box's governor (a stub here, logging its
# calls): the factor is the target over nproc, the hunt's own pid owns the
# request, and the hunt releases it when it ends.
. "$root/tools/scratch_root.sh"
ncpu=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
vstub=$(mktemp)
vlog=$(mktemp)
cat >"$vstub" <<STUB
echo "\$*" >> '$vlog'
[ "\$1" = request ] && echo 7
exit 0
STUB
: >"$vlog"
FLAKE_HUNT_VELO_LOAD=$vstub FLAKE_HUNT_SETTLE_SECS=0 FLAKE_HUNT_WHO=selftest \
    FLAKE_HUNT_LOAD=$ncpu sh "$hunt" -c true held 1 >/dev/null 2>&1 &
hp=$!
wait "$hp"
check "a hunt under load exits 0" 0 $?
check "the governor is asked for 1.00 x nproc, owned by the hunt" 1 \
    "$(grep -c "^request 1.00 --ttl [0-9]*s --who selftest --pid $hp\$" "$vlog")"
check "and the request is released at the end" 1 "$(grep -c '^release 7$' "$vlog")"
# Time passing before the first run (the settle; any load does the same)
# is no reason to renew a request whose TTL covers the hunt: one request,
# one release.
: >"$vlog"
FLAKE_HUNT_VELO_LOAD=$vstub FLAKE_HUNT_SETTLE_SECS=2 FLAKE_HUNT_LOAD=$ncpu \
    sh "$hunt" -c true settled 1 >/dev/null 2>&1
check "a hunt makes one request" "1 1" \
    "$(grep -c '^request' "$vlog") $(grep -c '^release 7$' "$vlog")"
: >"$vlog"
FLAKE_HUNT_VELO_LOAD=$vstub FLAKE_HUNT_LOAD=0 sh "$hunt" -c true idle 1 \
    >/dev/null 2>&1
check "no load asks the governor nothing" 0 "$(grep -c . "$vlog")"
FLAKE_HUNT_VELO_LOAD=$vstub FLAKE_HUNT_SETTLE_SECS=0 FLAKE_HUNT_LOAD=$ncpu \
    sh "$hunt" -c "sleep 120" termheld 1 >/dev/null 2>&1 &
hp=$!
# The run's log exists only once the request is held and the run started.
w=0
until [ -f "$VELO_SCRATCH/flake_hunt/$hp/run1.log" ] || [ "$w" -ge 60 ]; do
    w=$((w + 1))
    sleep 1
done
kill -TERM "$hp" 2>/dev/null
wait "$hp" 2>/dev/null
check "a hunt ended by TERM releases its one request" "1 1" \
    "$(grep -c '^request' "$vlog") $(grep -c '^release 7$' "$vlog")"
rm -rf "$VELO_SCRATCH/flake_hunt/$hp"
out=$(FLAKE_HUNT_PLAN=1 FLAKE_HUNT_LOAD=100000 sh "$hunt" -c true cap 1 2>&1)
case $out in *"governor factor 4.00"*) r=yes ;; *) r=no ;; esac
check "the factor is capped at the governor's 4" yes "$r"
printf 'echo "no session" >&2\nexit 2\n' >"$vstub"
FLAKE_HUNT_VELO_LOAD=$vstub FLAKE_HUNT_LOAD=$ncpu sh "$hunt" -c true refused 1 \
    >/dev/null 2>&1
check "a load the governor did not take is no verdict" 2 $?
# A number but a failure: the request was written, the governor never
# started. Released again, and no verdict.
printf 'echo "$*" >> %s\n[ "$1" = request ] && echo 7 && exit 1\nexit 0\n' "'$vlog'" >"$vstub"
: >"$vlog"
FLAKE_HUNT_VELO_LOAD=$vstub FLAKE_HUNT_LOAD=$ncpu sh "$hunt" -c true nogov 1 \
    >/dev/null 2>&1
check "a request with no governor behind it is no verdict" 2 $?
check "and is released" 1 "$(grep -c '^release 7$' "$vlog")"
rm -f "$vstub" "$vlog"

# A hunt killed outright also takes its COMMAND's cage scope with it (the
# watchdog), not only the burners: within a few seconds, not at the clock.
FLAKE_HUNT_LOAD=0 sh "$hunt" -c "sleep 120" cmdscope 1 >/dev/null 2>&1 &
hp=$!
w=0
until [ -n "$(cage_of "$VELO_SCRATCH/flake_hunt/$hp")" ] || [ "$w" -ge 20 ]; do
    w=$((w + 1))
    sleep 1
done
cu=$(cage_of "$VELO_SCRATCH/flake_hunt/$hp")
if [ -n "$cu" ] && cage_live "$cu"; then r=started; else r="not started ($cu)"; fi
check "the command's scope is live while the hunt runs" started "$r"
kill -9 "$hp" 2>/dev/null
w=0
while [ -n "$cu" ] && cage_live "$cu" && [ "$w" -lt 10 ]; do
    w=$((w + 1))
    sleep 1
done
if [ -n "$cu" ] && ! cage_live "$cu"; then r=gone; else r="live ($cu)"; fi
check "a hunt killed outright leaves no command scope" gone "$r"
[ -z "$cu" ] || cage_kill "$cu"
rm -rf "$VELO_SCRATCH/flake_hunt/$hp"

# A hunt ended by TERM stops its command's cage scope too: the shell waits on
# the command in the background, so the trap runs at once, not after the run.
FLAKE_HUNT_LOAD=0 sh "$hunt" -c "sleep 120" termscope 1 >/dev/null 2>&1 &
hp=$!
w=0
until [ -n "$(cage_of "$VELO_SCRATCH/flake_hunt/$hp")" ] || [ "$w" -ge 20 ]; do
    w=$((w + 1))
    sleep 1
done
cu=$(cage_of "$VELO_SCRATCH/flake_hunt/$hp")
if [ -n "$cu" ] && cage_live "$cu"; then r=started; else r="not started ($cu)"; fi
check "the command's scope is live before the TERM" started "$r"
kill -TERM "$hp" 2>/dev/null
w=0
while [ -n "$cu" ] && cage_live "$cu" && [ "$w" -lt 10 ]; do
    w=$((w + 1))
    sleep 1
done
if [ -n "$cu" ] && ! cage_live "$cu"; then r=gone; else r="live ($cu)"; fi
check "a hunt ended by TERM leaves no command scope" gone "$r"
wait "$hp" 2>/dev/null
check "a TERM'd hunt exits 143" 143 $?
[ -z "$cu" ] || cage_kill "$cu"
rm -rf "$VELO_SCRATCH/flake_hunt/$hp"


# The footprint cage (macOS) has no scope: memcap.sh writes the cage's pid to
# VELO_MEMCAP_PID_FILE, and a TERM to it ends the command. Forced on Linux with
# a stub cage that honours the macos_cage interface; the real one needs a Mac.
stub=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_fh_fp_XXXXXX")
cat >"$stub/cage" <<'EOF'
#!/bin/sh
# macos_cage -m <MiB> -t <s> -e <file> -- cmd...: run cmd, TERM kills it.
while [ "$1" != -- ]; do shift; done
shift
"$@" &
c=$!
trap 'kill -9 $c 2>/dev/null; exit 143' TERM
wait $c
EOF
chmod +x "$stub/cage"
(
    . "$root/tools/memcap.sh"
    _velo_memcap_fp_probed=yes
    _velo_memcap_fp=$stub/cage
    VELO_MEMCAP_PID_FILE=$stub/pid
    velo_memcap_run footprint "" 1048576 60 "$stub/rc" "echo \$\$ >'$stub/cmdpid'; sleep 60"
) >/dev/null 2>&1 &
sp=$!
w=0
until [ -s "$stub/pid" ] && [ -s "$stub/cmdpid" ] || [ "$w" -ge 10 ]; do
    w=$((w + 1))
    sleep 1
done
cg=$(cat "$stub/pid" 2>/dev/null)
cc=$(cat "$stub/cmdpid" 2>/dev/null)
if [ -n "$cg" ] && kill -0 "$cg" 2>/dev/null; then r=live; else r="no cage pid ($cg)"; fi
check "the footprint cage's pid is recorded" live "$r"
[ -z "$cg" ] || kill -TERM "$cg" 2>/dev/null
w=0
while [ -n "$cc" ] && kill -0 "$cc" 2>/dev/null && [ "$w" -lt 10 ]; do
    w=$((w + 1))
    sleep 1
done
if [ -n "$cc" ] && ! kill -0 "$cc" 2>/dev/null; then r=gone; else r="live ($cc)"; fi
check "a TERM to the recorded cage pid ends its command" gone "$r"
wait "$sp" 2>/dev/null
check "the cage pid file is gone after the run" gone "$([ -e "$stub/pid" ] && echo kept || echo gone)"
[ -z "$cc" ] || kill -9 "$cc" 2>/dev/null
rm -rf "$stub"

# The hunted command starts with SIGINT and SIGQUIT at their defaults, as in
# the ladder (a shell's `&` would leave them ignored).
if [ -r /proc/self/status ]; then
    sigprobe='grep -q "SigIgn:.*0000000000000000$" /proc/self/status'
else
    sigprobe='perl -e "exit((\$SIG{INT} || q()) eq q(IGNORE) || (\$SIG{QUIT} || q()) eq q(IGNORE))"'
fi
FLAKE_HUNT_LOAD=0 sh "$hunt" -c "$sigprobe" sigdisp 1 >/dev/null 2>&1
check "the command's signals are not ignored" 0 $?

# --lease runs the hunt through landq's lease (a stub that runs what follows
# its `--`).
stub=$(mktemp)
log=$(mktemp)
cat >"$stub" <<STUB
echo "\$@" > '$log'
while [ "\$1" != -- ]; do shift; done
shift
exec "\$@"
STUB
FLAKE_HUNT_LANDQ=$stub FLAKE_HUNT_WHO=selftest FLAKE_HUNT_LOAD=0 \
    sh "$hunt" --lease -c 'test "a b" = "a b"' leased 1 >/dev/null 2>&1
check "--lease runs the hunt, quoting intact" 0 $?
case $(cat "$log") in "lease run --kind lane --who selftest --needs linux -- "*) r=yes ;; *) r=no ;; esac
check "--lease asks landq for a lane lease" yes "$r"
FLAKE_HUNT_LANDQ=$stub FLAKE_HUNT_LOAD=0 sh "$hunt" --lease -c false leased 1 \
    >/dev/null 2>&1
check "--lease passes a failure through" 1 $?
printf 'exit 1\n' >"$stub"
FLAKE_HUNT_LANDQ=$stub FLAKE_HUNT_LOAD=0 sh "$hunt" --lease -c true leased 1 \
    >/dev/null 2>&1
check "a lease that never ran the hunt is no verdict" 2 $?
# A lease granted on another box would burn that box's load here: refused.
cat >"$stub" <<STUB
while [ "\$1" != -- ]; do shift; done
shift
exec env FLAKE_HUNT_LEASED=1 "\$@"
STUB
out=$(LANDQ_REACH=otherbox FLAKE_HUNT_LANDQ=$stub FLAKE_HUNT_LOAD=0 \
    sh "$hunt" --lease -c true remote 1 2>&1)
check "a lease on another box is refused" 2 $?
case $out in *"the lease is on another box"*) r=yes ;; *) r=no ;; esac
check "and says why" yes "$r"
rm -f "$stub" "$log"

# The bound ends a hung selftest and names its last row.
out=$(FLAKE_HUNT_SELFTEST_PROBE=hang FLAKE_HUNT_SELFTEST_SECS=2 sh "$0" 2>&1)
check "a hung selftest ends at its bound" 143 $?
case $out in *"no verdict after 2s; last row: (none yet)"*) r=yes ;; *) r=no ;; esac
check "and names its last row" yes "$r"

[ "$fails" -eq 0 ] || exit 1
echo "flake_hunt_selftest: all ok"
