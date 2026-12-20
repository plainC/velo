#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Prints the box clock factor in effect for one timed rung (tools/box_clocks.tsv,
# docs/dev/verify-ladder.md "Box clocks"): its environment variable when set
# and non-empty, else this platform's row (`uname -s`: Linux, Darwin, or a
# MINGW/MSYS/CYGWIN/Windows_NT shell for windows), else 1.
#
# Usage: box_clock.sh ctest|system|perf
#   ctest   VELO_TEST_TIMEOUT_SCALE    system  VELO_SYSTEM_TIMEOUT_SCALE
#   perf    VELO_PERF_SCALE
# Exit: 0 and the factor; 2 usage.
set -u
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
case ${1:-} in
ctest) var=VELO_TEST_TIMEOUT_SCALE col=2 ;;
system) var=VELO_SYSTEM_TIMEOUT_SCALE col=3 ;;
perf) var=VELO_PERF_SCALE col=4 ;;
*) echo "usage: box_clock.sh ctest|system|perf" >&2; exit 2 ;;
esac
eval "v=\${$var:-}"
if [ -n "$v" ]; then
    printf '%s\n' "$v"
    exit 0
fi
case $(uname -s) in
Linux) p=linux ;;
Darwin) p=darwin ;;
MINGW* | MSYS* | CYGWIN* | Windows_NT) p=windows ;;
*) p=unknown ;;
esac
f=$(awk -F'\t' -v p="$p" -v c="$col" '$1 == p { print $c; exit }' \
    "${VELO_BOX_CLOCKS:-$here/box_clocks.tsv}" 2>/dev/null)
printf '%s\n' "${f:-1}"
