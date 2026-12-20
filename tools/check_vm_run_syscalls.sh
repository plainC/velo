#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A VM RUN'S SETUP SYSCALLS (gitea #937): the scheduler's wakeup pipe is made
# with ONE pipe2(O_NONBLOCK|O_CLOEXEC), never a plain pipe plus
# a F_GETFL/F_SETFL/F_GETFD/F_SETFD round per end.
# Runs a trivial program under strace -f and counts SYSCALLS, never time:
# no pipe/pipe2 with flags 0 and no F_GETFL/F_SETFL anywhere in the run.
# Skips (77) off Linux, without strace, or when ptrace is refused.
#
# Usage: check_vm_run_syscalls.sh <velo-binary>
set -u

velo=${1:?usage: check_vm_run_syscalls.sh <velo-binary>}
case $velo in /*) ;; *) velo=$PWD/$velo ;; esac
self=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/memcap.sh
. "$self/memcap.sh"
velo_memcap_guard_binary "$velo"

[ "$(uname -s)" = Linux ] || { echo "vm_run_syscalls: not Linux - skip"; exit 77; }
command -v strace >/dev/null 2>&1 ||
    { echo "vm_run_syscalls: no strace - skip"; exit 77; }
strace -f -o /dev/null true >/dev/null 2>&1 ||
    { echo "vm_run_syscalls: ptrace refused - skip"; exit 77; }

tmp=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_vm_syscalls_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmp"' EXIT
cd "$tmp" || exit 2

cat >t.velo <<'VELO'
"""A VM run that does nothing."""


task main() -> int:
    """Returns at once."""
    return 0
VELO

rc=0
velo_memcap_run_capped "$tmp/rc" 2097152 120 \
    "strace -f -o '$tmp/trace' '$velo' --quiet t.velo >'$tmp/out' 2>&1" ||
    rc=$?
if [ "$rc" -ne 0 ]; then
    echo "vm_run_syscalls: traced run exited $rc: $(head -c 400 "$tmp/out")"
    exit 1
fi

pipes=$(grep -cE ' (pipe\(|pipe2\(\[[0-9, ]*\], 0\))' "$tmp/trace")
made=$(grep -cE '(^| )pipe2\(' "$tmp/trace")
flcalls=$(grep -cE 'fcntl\([0-9]+, F_(GET|SET)FL' "$tmp/trace")
echo "vm_run_syscalls: pipe2 calls $made, flagless pipes $pipes," \
    "F_GETFL/F_SETFL $flcalls"
if [ "$made" -eq 0 ]; then
    echo "vm_run_syscalls: no pipe2 seen: the trace is not reading the run"
    exit 1
fi
if [ "$pipes" -ne 0 ] || [ "$flcalls" -ne 0 ]; then
    grep -E 'pipe|F_(GET|SET)FL' "$tmp/trace" | head -20
    echo "vm_run_syscalls: FAIL: a flagless pipe or an F_GETFL/F_SETFL" \
        "appeared in a trivial VM run (the wakeup pipe, or a new caller:" \
        "see the lines above)"
    exit 1
fi
exit 0
