#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The launcher of the loop's merge queue, apps-velo/landq.velo (gitea
# #1569, docs/landq-design.md): builds the native binary when a source or
# the velo binary is newer, then runs it with the arguments given.
#
#   landq.sh submit [--state DIR] [--tier land|full] <tag> <clone> <sha,...> [issue]
#   landq.sh status [--state DIR] <number|tag>
#   landq.sh list   [--state DIR] [--all]
#   landq.sh cancel [--state DIR] <number|tag>
#   landq.sh capacity [--state DIR] [--executor ID]
#   landq.sh measure  [--state DIR] [--stats TSV] [--repo R] [--executor ID]
#   landq.sh report   [--state DIR] [--reports DIR] [--week YYYY-Www] [--repo R]
#   landq.sh daemon [--state DIR] --worktree WT [--remote R] [--mirror M]
#                   [--ladder CMD] [--ctest-j N] [--poll S] [--executor ID] [--once]
#                   [--stats TSV] [--reports DIR]
#   landq.sh lease request|wait|beat|release|cancel|status|list|run ...
#
# LANDQ_BUILD names the build directory (default <repo>/build), LANDQ_BIN
# where the binary goes (default $VELO_SCRATCH/landq/bin). The binary is
# replaced by a rename, so a run already started keeps the code it began
# with and the next run takes the new one.
#
# A build with a velo older than the front end it was built from (a
# src/velo/lang .c/.h/.inc newer than the binary, or a stdlib .velo newer
# than the build's src/velo_stdlib.stamp, else than the binary) is refused:
# that velo does not know a stdlib API landq uses. Rebuild the velo (cmake
# --build <build>), or LANDQ_ALLOW_STALE=1 to build anyway.
#
# Exit: the program's; 1 when it cannot be built.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
# shellcheck source=tools/scratch_root.sh
. "$root/tools/scratch_root.sh"
build=${LANDQ_BUILD:-$root/build}
velo=$build/src/velo
bindir=${LANDQ_BIN:-$VELO_SCRATCH/landq/bin}
bin=$bindir/landq

die() {
    echo "landq: $*" >&2
    exit 1
}

fresh=1
[ -x "$bin" ] && [ "$bin" -nt "$velo" ] || fresh=0
for f in "$root"/apps-velo/landq*.velo; do
    case $f in *_selftest.velo) continue ;; esac # not part of the queue
    [ "$fresh" -eq 1 ] && [ "$bin" -nt "$f" ] || fresh=0
done
if [ "$fresh" -eq 0 ]; then
    [ -x "$velo" ] || die "no velo binary at $velo (cmake --build build)"
    if [ "${LANDQ_ALLOW_STALE:-0}" != 1 ]; then
        newer=$(find "$root/src/velo/lang" -type f \
            \( -name '*.c' -o -name '*.h' -o -name '*.inc' \) \
            -newer "$velo" 2>/dev/null | sed -n 1p)
        stamp=$build/src/velo_stdlib.stamp
        [ -e "$stamp" ] || stamp=$velo
        [ -n "$newer" ] || newer=$(find "$root/src/velo/lang/stdlib" -type f \
            -name '*.velo' -newer "$stamp" 2>/dev/null | sed -n 1p)
        [ -z "$newer" ] ||
            die "$velo is older than $newer: rebuild it (cmake --build $build) or set LANDQ_ALLOW_STALE=1"
    fi
    mkdir -p "$bindir"
    "$velo" --emit-exe -o "$bin.$$" "$root/apps-velo/landq.velo" >&2 ||
        { rm -f "$bin.$$"; die "cannot build landq"; }
    mv -f "$bin.$$" "$bin"
fi
# The daemon compares its binary's time with this file's each idle poll and
# stops (exit 75, its service restarts it) once a newer build replaced it.
# Only the daemon watches it: a lease run's command and its children must
# not inherit it.
if [ "${1:-}" = daemon ]; then
    LANDQ_SELF=$bin
    export LANDQ_SELF
fi
exec "$bin" "$@"
