#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every group of tests/system/run_tests.py is a ctest case `system_<group>`,
# registered exactly once (ctest case `system_groups_registered`).
#
# The native system suite is one ctest case per `--groups` group, so a slow or
# flaky group costs its own clock and the ladder can wake groups by path. The
# registration reads the group names out of run_tests.py's table at configure
# time and writes what it registered to <build>/system_groups_registered.txt;
# this check compares that file with `run_tests.py --list-groups` (the table
# itself), so a group the CMake reader missed, a name registered twice, or one
# registered that the table no longer has fails here instead of going unrun.
#
# Usage: check_system_groups.sh <repo-root> <build-dir>
set -eu
[ $# -eq 2 ] || { echo "usage: check_system_groups.sh <repo-root> <build-dir>" >&2; exit 2; }
root=$1
build=$2
listed=${VELO_SYSTEM_GROUPS_LISTED:-}
registered_file=$build/system_groups_registered.txt
[ -f "$registered_file" ] || { echo "check_system_groups: no $registered_file" >&2; exit 1; }
if [ -z "$listed" ]; then
    listed=$(python3 "$root/tests/system/run_tests.py" /bin/true --list-groups) ||
        { echo "check_system_groups: run_tests.py --list-groups failed" >&2; exit 1; }
fi
[ -n "$listed" ] || { echo "check_system_groups: the table lists no group" >&2; exit 1; }
status=0
dups=$(sort "$registered_file" | uniq -d)
if [ -n "$dups" ]; then
    echo "check_system_groups: registered twice: $dups" >&2
    status=1
fi
for g in $listed; do
    if ! grep -qx "$g" "$registered_file"; then
        echo "check_system_groups: group '$g' has no ctest case system_$g" >&2
        status=1
    fi
done
for g in $(cat "$registered_file"); do
    if ! printf '%s\n' "$listed" | grep -qx "$g"; then
        echo "check_system_groups: system_$g is registered, the table has no group '$g'" >&2
        status=1
    fi
done
[ "$status" -eq 0 ] && echo "check_system_groups: $(printf '%s\n' "$listed" | wc -l) groups, each registered once"
exit "$status"
