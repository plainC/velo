#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# landq_regen.sh <seconds> <command> -- runs one row of the landing queue's
# REGENERATE table (tools/landq_regen.tsv, docs/landq-design.md section 5).
# landq calls it in its landing worktree after the build: <command> runs
# with `sh -c` in the current directory, inside the memory cage
# (tools/memcap.sh; LANDQ_REGEN_MEM, default 8G) with a clock of <seconds>.
# A generator runs the tree's freshly built velo, so it is caged like any
# run of built code.
#
# Exit: the command's own status (1 for its own 124 or 137); 137 the cage
# stopped it for memory, 124 its clock ran out (each said on stderr); 2
# usage.
set -u

usage() {
    echo "usage: landq_regen.sh <seconds> <command>" >&2
    exit 2
}
[ $# -eq 2 ] || usage
secs=$1
cmd=$2
case $secs in
'' | *[!0-9]* | 0) usage ;;
esac

here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=memcap.sh
. "$here/memcap.sh"
mem=${LANDQ_REGEN_MEM:-8G}
kb=$(velo_memcap_size_to_kb "$mem") || {
    echo "landq_regen: LANDQ_REGEN_MEM '$mem' is not a size" >&2
    exit 2
}
velo_memcap_require_kb "$kb" LANDQ_REGEN_MEM
# The generators run the worktree's build of velo.
velo_memcap_guard_binary build/src/velo build/CMakeCache.txt

tmp=$(mktemp -d "${TMPDIR:-/tmp}/landq_regen.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
rc=0
velo_memcap_run_capped "$tmp/rc" "$kb" "$secs" "$cmd" || rc=$?
case $(velo_memcap_outcome "$rc") in
memory)
    echo "landq_regen: the memory cage ($mem) stopped: $cmd" >&2
    rc=137
    ;;
clock)
    echo "landq_regen: out of its $secs s: $cmd" >&2
    rc=124
    ;;
*)
    # A generator's own 124 or 137 must not read as a cage kill.
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        echo "landq_regen: the generator itself returned $rc: $cmd" >&2
        rc=1
    fi
    ;;
esac
exit "$rc"
