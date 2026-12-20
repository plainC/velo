#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/check_system_groups.sh (ctest case `system_groups_tooling`):
# the table's group list is injected (VELO_SYSTEM_GROUPS_LISTED) against a
# registered file. Rows: the clean case passes; a group with no case, a case
# with no group, and a name registered twice each fail and are named.
set -u
self=$(cd "$(dirname "$0")" && pwd)
gate=${VELO_CHECK_SYSTEM_GROUPS:-$self/check_system_groups.sh}
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_sysgroups_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2' want '$3'" >&2; fails=$((fails + 1)); fi
}
run() { # run <listed groups> <registered file content>
    printf '%s' "$2" >"$sandbox/system_groups_registered.txt"
    VELO_SYSTEM_GROUPS_LISTED=$1 sh "$gate" "$self/.." "$sandbox" >"$sandbox/out" 2>&1
    rc=$?
}
run "a
b" "a
b
"
check "clean: passes" "$rc" 0
run "a
b
c" "a
b
"
check "a group with no case: fails" "$rc" 1
check "a group with no case: named" "$(grep -c "group 'c' has no ctest case" "$sandbox/out")" 1
run "a" "a
zz
"
check "a case with no group: fails" "$rc" 1
check "a case with no group: named" "$(grep -c 'system_zz is registered' "$sandbox/out")" 1
run "a" "a
a
"
check "registered twice: fails" "$rc" 1
check "registered twice: named" "$(grep -c 'registered twice: a' "$sandbox/out")" 1
[ "$fails" -eq 0 ] || exit 1
echo "check_system_groups_selftest: all rows passed"
