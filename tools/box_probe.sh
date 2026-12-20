#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The readings of this Linux box the loop board cannot take from a file
# itself (apps-velo/loopboard_box.velo, gitea #1350): its directory listing
# stops at 128 entries and it has no readlink or statvfs.
#
#   box_probe.sh [--proc DIR] [--main DIR] <scratch-dir>
#
# Prints three lines:
#   ladders=N   lane ladders running: a process whose argv is
#               `sh tools/verify.sh ...` (or `/bin/sh ...`) and whose cwd is
#               not the main repo, notes/ladder_wait.sh's rule
#   waiting=N   ladder_wait.sh runs waiting for a slot
#   disk_gb=X   free space on the volume of <scratch-dir>, GB (df -Pk)
# --proc replaces /proc (the board's self-test fixture), --main the main repo
# whose ladders are landings, not lanes (default: the repo holding this
# script). Reads only
# cmdline and the cwd link: never environ, never a signal.
#
# Exit: 0; 2 usage.
set -u

proc=/proc
main=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
while [ $# -gt 1 ]; do
    case $1 in
    --proc) proc=$2; shift 2 ;;
    --main) main=$2; shift 2 ;;
    *) break ;;
    esac
done
[ $# -eq 1 ] || {
    echo "usage: box_probe.sh [--proc DIR] [--main DIR] <scratch-dir>" >&2
    exit 2
}
scratch=$1

ladders=0
waiting=0
for d in "$proc"/[0-9]*; do
    a=$({ tr '\0' ' ' <"$d/cmdline"; } 2>/dev/null) || continue
    case $a in
    "sh tools/verify.sh"* | "/bin/sh tools/verify.sh"*)
        [ "$(readlink "$d/cwd" 2>/dev/null)" = "$main" ] || ladders=$((ladders + 1))
        ;;
    "sh "*/ladder_wait.sh" " | "/bin/sh "*/ladder_wait.sh" ")
        waiting=$((waiting + 1))
        ;;
    esac
done
echo "ladders=$ladders"
echo "waiting=$waiting"
df -Pk "$scratch" 2>/dev/null |
    awk 'NR == 2 { printf "disk_gb=%.1f\n", $4 / 1048576; found = 1 }
        END { if (!found) print "disk_gb=" }'
