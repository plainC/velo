#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/velo_load.sh (ctest velo_load_tooling, gitea #1713)
# against a real governor of a state directory of its own, capped at ONE
# burner (VELO_LOAD_MAX=1), so it burns one CPU for seconds at a time:
# a request starts the governor and gets its burner; the owner's death ends
# the request and the burner; a governor killed with -9 takes its burner
# with it (the service's cgroup empties); the next request starts a new
# one; a landing's landq lease stands it down; a release stops the burner
# and the idle governor exits. A request
# without --pid is owned by the launcher's caller. Usage errors are
# refused. Skips (77) without a user systemd session.
#
#     tools/velo_load_selftest.sh <build-dir>

set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
. "$root/tools/scratch_root.sh"
if ! systemctl --user show-environment >/dev/null 2>&1; then
    echo "velo_load_selftest: no user systemd session; skipping"
    exit 77
fi
[ -x "$build/src/velo" ] || {
    echo "velo_load_selftest: no velo binary in $build" >&2
    exit 2
}
dir=$(mktemp -d "$VELO_SCRATCH/velo_load_selftest.XXXXXX") || exit 2
state=$dir/state
unit=velo-load-$(printf '%s' "$state" | cksum | cut -d' ' -f1).service
VELO_LOAD_BUILD=$build VELO_LOAD_BIN=$dir/bin VELO_LOAD_MAX=1
VELO_LOAD_LANDQ=$dir/landq
export VELO_LOAD_BUILD VELO_LOAD_BIN VELO_LOAD_MAX VELO_LOAD_LANDQ
vl() {
    sh "$root/tools/velo_load.sh" "$@" --state "$state"
}
owner=
dflt=
cleanup() {
    [ -z "$owner" ] || kill "$owner" 2>/dev/null
    [ -z "$dflt" ] || kill "$dflt" 2>/dev/null
    systemctl --user stop "$unit" >/dev/null 2>&1
    systemctl --user reset-failed "$unit" >/dev/null 2>&1
    rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

fails=0
check() {
    if [ "$2" = "$3" ]; then
        echo "ok   $1"
    else
        echo "FAIL $1: expected $2, got $3"
        fails=$((fails + 1))
    fi
}
# The processes in the governor's cgroup (0 once it is gone).
procs() {
    cg=$(systemctl --user show -p ControlGroup --value "$unit" 2>/dev/null)
    if [ -n "$cg" ] && [ -r "/sys/fs/cgroup$cg/cgroup.procs" ]; then
        wc -l <"/sys/fs/cgroup$cg/cgroup.procs"
    else
        echo 0
    fi
}
burners() {
    sed -n 's/^burners=//p' "$state/status" 2>/dev/null
}
# until_true <seconds> <command...>: 0 once the command holds.
until_true() {
    n=$1
    shift
    while [ "$n" -gt 0 ]; do
        "$@" && return 0
        n=$((n - 1))
        sleep 1
    done
    return 1
}
burning() {
    [ "$(burners)" = 1 ] && [ "$(procs)" -ge 3 ]
}
idle() {
    [ "$(burners)" = 0 ]
}
no_requests() {
    vl status | grep -q '^requests: 0$'
}
owned_by() {
    vl status | grep -q "owner pid $1,"
}
gone() {
    ! systemctl --user is-active --quiet "$unit" && [ "$(procs)" = 0 ]
}

vl request 9 >/dev/null 2>&1
check "a factor past 4 is refused" 2 $?
vl request 1 --ttl 13h >/dev/null 2>&1
check "a TTL past 12h is refused" 2 $?
vl release >/dev/null 2>&1
check "a release names a request" 2 $?

sleep 600 &
owner=$!
n=$(vl request 4 --ttl 5m --who selftest --pid "$owner")
check "a request is numbered" 1 "$n"
until_true 40 burning
check "the governor runs one burner (the cap)" 0 $?
kill "$owner"
wait "$owner" 2>/dev/null
owner=
until_true 15 idle
check "the owner's death stops the burner" 0 $?
check "and ends its request" "requests: 0" "$(vl status | grep '^requests:')"

# Without --pid the owner is the launcher's caller: here a shell that then
# becomes `sleep`, so its pid is $!.
sh -c 'sh "$1" request 4 --ttl 5m --who default --state "$2" >/dev/null 2>&1
    exec sleep 600' sh "$root/tools/velo_load.sh" "$state" &
dflt=$!
until_true 20 owned_by "$dflt"
check "the default owner is the caller" 0 $?
kill "$dflt"
wait "$dflt" 2>/dev/null
dflt=
until_true 15 no_requests
check "and its death ends the request" 0 $?

sleep 600 &
owner=$!
vl request 4 --ttl 5m --who selftest --pid "$owner" >/dev/null
until_true 40 burning
check "a second request burns again" 0 $?
# The governor this test started (its state's own governor file).
gov=$(sh "$root/tools/velo_load.sh" live --state "$state")
case $gov in '' | *[!0-9]*) gov= ;; esac
if [ -n "$gov" ]; then
    kill -KILL "$gov"
fi
until_true 15 gone
check "a governor killed with -9 leaves no burner" 0 $?

vl request 4 --ttl 5m --who selftest --pid "$owner" >/dev/null
until_true 40 burning
check "the next request starts a new governor" 0 $?

# A landing's landq lease granted on this box stands the burner down; the
# request stays, and the burner comes back once the lease is gone.
box=$(cat /proc/sys/kernel/hostname)
before=$(vl status | grep '^requests:')
mkdir -p "$dir/landq/requests/9"
printf 'number 9\nkind landing\n' >"$dir/landq/requests/9/request"
printf 'state granted\nbox %s\n' "$box" >"$dir/landq/requests/9/state"
until_true 15 idle
check "a landing lease stands the burner down" 0 $?
check "and keeps the requests" "$before" "$(vl status | grep '^requests:')"
printf 'state released\nbox %s\n' "$box" >"$dir/landq/requests/9/state"
until_true 40 burning
check "the burner comes back after the landing" 0 $?
vl release --who selftest >/dev/null
until_true 15 idle
check "a release stops the burner" 0 $?
until_true 40 gone
check "the idle governor exits" 0 $?

if [ "$fails" -ne 0 ]; then
    echo "velo_load_selftest: $fails failed"
    exit 1
fi
echo "velo_load_selftest: ok"
