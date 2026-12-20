#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/fuzz_min.sh -- shrink a tools/fuzz.sh finding before filing it
# (gitea #322 v1), on the tools/decline_census.sh pattern: a thin shell
# wrapper (argument/environment checks, the scratch-root work file) around
# tools/fuzz_min.py, which owns the actual greedy-deletion algorithm (see
# that file's own header).
#
# Usage: tools/fuzz_min.sh <prog.velo> [-o out.velo] [--velo PATH]
#                           [--must-contain STRING]
#
# --must-contain pins the minimizer to one ROOT CAUSE when a program fails
# for more than one independent reason that happen to share the same
# parity.sh exit class -- without it, a greedy deletion pass is free to
# "minimize" straight through the original finding into a different,
# unrelated one that reports the same class (observed live while writing
# this tool: a class-4 compile failure from an unused generated helper
# function minimized into an unrelated class-4 tautological-comparison
# failure once the first trigger was deleted). Pass a substring unique to
# the one diagnostic line you are chasing (e.g. a function name from a
# compiler warning, or the DIVERGE values themselves).
#
# Re-runs tools/parity.sh on every candidate (caged, same as any other
# parity.sh invocation -- see that script's own memcap use), so a
# minimization run is itself safe to run on an UNTRUSTED/unknown-behavior
# generated program. Exits 2 (and prints why) if the input does not
# currently reproduce a finding (parity.sh rc=0) -- there is nothing to
# shrink.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"

if [ $# -lt 1 ]; then
    echo "usage: fuzz_min.sh <prog.velo> [-o out.velo] [--velo PATH]" >&2
    exit 2
fi
prog=$1
shift

out=""
velo="$root/build/src/velo"
must_contain=""
while [ $# -gt 0 ]; do
    flag=$1
    case "$flag" in
    -o | --velo | --must-contain)
        if [ $# -lt 2 ]; then
            echo "fuzz_min.sh: $flag requires a value" >&2
            exit 2
        fi
        ;;
    esac
    case "$flag" in
    -o)
        out=$2
        shift 2
        ;;
    --velo)
        velo=$2
        shift 2
        ;;
    --must-contain)
        must_contain=$2
        shift 2
        ;;
    *)
        echo "fuzz_min.sh: unknown argument: $flag" >&2
        exit 2
        ;;
    esac
done

if [ ! -f "$prog" ]; then
    echo "fuzz_min.sh: no such file: $prog" >&2
    exit 2
fi
if [ ! -x "$velo" ]; then
    echo "fuzz_min.sh: no velo binary at $velo (build first)" >&2
    exit 2
fi
# ABSOLUTIZE: parity.sh cd's into a scratch build directory before
# its own VM-comparison run, so a RELATIVE --velo/$1 (e.g. plain
# "build/src/velo", exactly what a caller at the repo root naturally
# types) resolves against the WRONG directory there and the VM side
# fails with a bare "command not found" (rc=127) that looks exactly
# like a VM/native divergence finding until read closely -- found live
# while building this tool (gitea #322) by this script.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")

velo_scratch_require_space 512
work=$(mktemp "$VELO_SCRATCH/fuzz_min_work_XXXXXX.velo")
# `exec` would replace this shell and skip the trap below (found in
# review: three stray fuzz_min_work_*.velo files from earlier runs were
# still on disk) -- run python3 as an ordinary foreground child instead and
# propagate its exit status explicitly.
trap 'rm -f "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

export VELO_BIN=$velo
python3 "$root/tools/fuzz_min.py" "$prog" \
    --parity-sh "$root/tools/parity.sh" --work "$work" ${out:+-o "$out"} \
    ${must_contain:+--must-contain "$must_contain"}
# `set -e` above already exits with python3's own status on failure; this
# line is the explicit success-path exit (and documents that nothing after
# it is dead code to add to).
exit 0
