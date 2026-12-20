#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Run a command; pass only if it exits 0 AND its output matches a regex.
#
# Usage: tools/run_expect.sh '<ERE, `.` spans lines>' <cmd> [args...]
#
# WHY: ctest's PASS_REGULAR_EXPRESSION REPLACES the exit status (a crash after
# the last line printed still passes) and logs "Test Pass Reason" instead of
# "Test Passed.". This gates both. Output is bounded to 1 MiB.
set -u
if [ $# -lt 2 ]; then
    echo "usage: run_expect.sh <regex> <cmd> [args...]" >&2
    exit 2
fi
re=$1
shift
out=$(mktemp "${TMPDIR:-/var/tmp}/run_expect.XXXXXX") || exit 2
trap 'rm -f "$out"' EXIT
"$@" >"$out" 2>&1
rc=$?
head -c 1048576 "$out"
if [ "$rc" -ne 0 ]; then
    echo "run_expect: command exited $rc" >&2
    exit 1
fi
if ! head -c 1048576 "$out" | tr '\n' ' ' | grep -Eq -- "$re"; then
    echo "run_expect: output does not match: $re" >&2
    exit 1
fi
