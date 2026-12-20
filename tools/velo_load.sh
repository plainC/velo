#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The launcher of the box's load governor, apps-velo/velo_load.velo (gitea
# #1713): builds the native binary when a source or the velo binary is
# newer, then runs it with the arguments given.
#
#   velo_load.sh request <factor> [--ttl DUR] [--who NAME] [--pid PID] [--state DIR]
#   velo_load.sh release <number> | --who NAME [--state DIR]
#   velo_load.sh status [--state DIR]
#
# A request asks the box to be held near <factor> x nproc of 1-minute load
# (requests combine as their maximum); it prints its number. Its owner is
# this script's caller unless --pid names one (0: none, only the TTL ends
# it): a request made from a shell that exits at once needs --pid 0 or the
# pid of a process that lives as long as the load is wanted.
#
# After a request this script starts the governor when none runs for the
# state directory: `velo-load daemon` as a transient systemd user service
# named after the directory (`velo-load-<cksum>`), capped at VELO_LOAD_MEM
# (default 512M) with no swap, and with VELO_LOAD_MAX set at most that many
# burners (the self-test's one). It stands its burners down while a landing
# holds a landq lease on this box (landq's state: VELO_LOAD_LANDQ, default
# $VELO_SCRATCH/landq). Its burners are its children in that
# cgroup, so the service's end, a crash included, stops them all; the
# governor exits by itself once no request is left.
#
# VELO_LOAD_BUILD names the build directory (default <repo>/build),
# VELO_LOAD_BIN where the binary goes (default $VELO_SCRATCH/loadgov/bin;
# `velo-load-<checksum of its sources>`, so clones at different code never
# run each other's).
#
# Exit: the program's; 1 when it cannot be built or the governor does not
# start; 2 usage, or no systemd user session for a request.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
# shellcheck source=tools/scratch_root.sh
. "$root/tools/scratch_root.sh"
build=${VELO_LOAD_BUILD:-$root/build}
velo=$build/src/velo
bindir=${VELO_LOAD_BIN:-$VELO_SCRATCH/loadgov/bin}
# The binary is named by its sources' checksum: every clone shares the
# directory, and a clone with other sources builds (and runs) its own,
# never one whose options differ from what this launcher passes.
sum=$(cat "$root"/apps-velo/velo_load.velo "$root"/apps-velo/velo_load_ctl.velo |
    cksum | cut -d' ' -f1)
bin=$bindir/velo-load-$sum

die() {
    echo "velo_load: $*" >&2
    exit 1
}

if [ ! -x "$bin" ] || [ "$velo" -nt "$bin" ]; then
    [ -x "$velo" ] || die "no velo binary at $velo (cmake --build build)"
    mkdir -p "$bindir"
    "$velo" --emit-exe -o "$bin.$$" "$root/apps-velo/velo_load.velo" >&2 ||
        { rm -f "$bin.$$"; die "cannot build velo-load"; }
    mv -f "$bin.$$" "$bin"
fi

[ "${1:-}" = request ] || exec "$bin" "$@"

# The state directory and whether the caller named an owner.
state=$VELO_SCRATCH/loadgov
owned=0
prev=
for a in "$@"; do
    case $prev in
    --state) state=$a ;;
    --pid) owned=1 ;;
    esac
    prev=$a
done
case $state in /*) ;; *) state=$(pwd)/$state ;; esac
if ! systemctl --user show-environment >/dev/null 2>&1; then
    echo "velo_load: a request needs a systemd user session (the governor is a user service)" >&2
    exit 2
fi
if [ "$owned" -eq 0 ]; then
    "$bin" "$@" --state "$state" --pid "$PPID"
else
    "$bin" "$@" --state "$state"
fi

unit=velo-load-$(printf '%s' "$state" | cksum | cut -d' ' -f1)
# A governor that is giving up (no request was left) gives the unit back
# only as it exits: try again until one runs.
tries=0
until "$bin" live --state "$state" >/dev/null; do
    tries=$((tries + 1))
    [ "$tries" -le 20 ] || die "the governor ($unit.service) does not start"
    systemctl --user reset-failed "$unit.service" >/dev/null 2>&1 || :
    systemd-run --user --unit="$unit" --quiet --collect \
        -p MemoryMax="${VELO_LOAD_MEM:-512M}" -p MemorySwapMax=0 \
        -- "$bin" daemon --state "$state" ${VELO_LOAD_MAX:+--max "$VELO_LOAD_MAX"} \
        --landq "${VELO_LOAD_LANDQ:-$VELO_SCRATCH/landq}" \
        >/dev/null 2>&1 || :
    sleep 1
done
