#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# capped_build.sh <build-dir> [<jobs>] [-- <extra cmake --build args>...]
#
# THE ONE WAY a ladder script runs a full-width `cmake --build`: a bounded -j
# in its own memory-capped cgroup scope. Several lane ladders build at once on
# one box, and a full rebuild's compilers are 0.5-0.8 GB each (MinGW cc1 on the
# big TUs), so -j$(nproc) per lane exhausts RAM; under that pressure
# systemd-oomd kills the LARGEST cgroup, which is the terminal's scope with
# every agent in it, unless the build has a scope of its own to be killed
# instead (docs/dev/scratch-and-memory-caps.md).
#
# <jobs> empty or absent = min(nproc, 8), the ceiling CLAUDE.md sets; an
# explicit <jobs> is the caller's override and is not clamped.
# VELO_BUILD_MEM (default 12G) is the scope's MemoryMax. No session bus
# (cron without lingering, macOS): the build runs uncaged at the capped -j,
# and says so. Under OOMPolicy=continue a cage kill exits 137 with a message
# naming the knobs; without it systemd may stop the whole scope (143, silent).
set -eu

[ $# -ge 1 ] || {
    echo "usage: capped_build.sh <build-dir> [<jobs>] [-- <args>...]" >&2
    exit 2
}
dir=$1
shift
jobs=
if [ $# -ge 1 ] && [ "$1" != -- ]; then
    jobs=$1
    shift
fi
[ $# -ge 1 ] && [ "$1" = -- ] && shift

if [ -z "$jobs" ]; then
    jobs=$(nproc 2>/dev/null || echo 4)
    [ "$jobs" -gt 8 ] && jobs=8
fi
case $jobs in
'' | *[!0-9]* | 0)
    echo "capped_build: jobs '$jobs' is not a positive integer" >&2
    exit 2
    ;;
esac
mem=${VELO_BUILD_MEM:-12G}

# shellcheck source=memcap.sh
. "$(dirname "$0")/memcap.sh"

if ! velo_memcap_have_scope; then
    echo "capped_build: no systemd user scope here; building $dir" \
        "UNCAGED at -j$jobs" >&2
    exec cmake --build "$dir" -j"$jobs" "$@"
fi

# The oom_kill counter is read INSIDE the scope, from the scope's own
# memory.events, because the scope is gone once the command returns. A
# killed compiler surfaces as an ordinary make failure, so the counter is
# the only thing that tells a cage kill from a compile error.
# shellcheck disable=SC2016 # expanded by the inner shell
inner='j=$1; shift
cmake --build "$0" -j"$j" "$@"; rc=$?
cg=$(sed -n "s/^0:://p" /proc/self/cgroup 2>/dev/null)
n=$(sed -n "s/^oom_kill //p" "/sys/fs/cgroup$cg/memory.events" 2>/dev/null)
if [ "${n:-0}" -gt 0 ]; then
    echo "capped_build: the MemoryMax cage killed $n process(es) building" \
        "$0 at -j$j; lower the jobs or raise VELO_BUILD_MEM" >&2
    exit 137
fi
exit $rc'
# A failed scope is collected rather than left as a unit (memcap.sh's probe).
pol=${_velo_memcap_oom_policy:-}
if [ "${_velo_memcap_scope_expires:-no}" = yes ]; then
    pol="$pol -p CollectMode=inactive-or-failed"
fi
# shellcheck disable=SC2086 # the probed property words, never caller-supplied
exec systemd-run --user --scope --quiet -p MemoryMax="$mem" \
    -p MemorySwapMax=0 $pol \
    -- sh -c "$inner" "$dir" "$jobs" "$@"
