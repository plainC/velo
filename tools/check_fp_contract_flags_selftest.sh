#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Selftest of tools/check_fp_contract_flags.sh (gate fp_contract_flags): a
# compile database each shape is planted in must give the exit status the
# gate promises, so a gate that passes everything cannot pass this.
#
# Usage: check_fp_contract_flags_selftest.sh
# Exit: 0 every case behaves; 1 a case did not.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
gate=$here/check_fp_contract_flags.sh
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
fails=0

# db <name> <flags-of-a.c> <flags-of-gen/b.c>: a two-entry database.
db() {
    cat >"$work/$1.json" <<JSON
[
{
  "directory": "/b",
  "command": "/usr/bin/cc $2 -o a.o -c /s/a.c",
  "file": "/s/a.c",
  "output": "a.o"
},
{
  "directory": "/b",
  "command": "/usr/bin/cc $3 -o b.o -c /b/gen/b.c",
  "file": "/b/gen/b.c"
}
]
JSON
}

# case_ <name> <want-rc> <db> [<substr>]
case_() {
    name=$1 want=$2 file=$work/$3.json
    shift 3
    rc=0
    sh "$gate" "$file" "$@" >/dev/null 2>&1 || rc=$?
    if [ "$rc" = "$want" ]; then
        echo "ok   $name (rc $rc)"
    else
        echo "FAIL $name: rc $rc, want $want" >&2
        fails=$((fails + 1))
    fi
}

db both "-O2 -ffp-contract=off" "-ffp-contract=off -g"
db one "-O2" "-ffp-contract=off"
db undone "-ffp-contract=off -ffp-contract=fast" "-ffp-contract=off"
db other "-ffp-contract=on" "-ffp-contract=off"
db last "-ffp-contract=fast -ffp-contract=off" "-ffp-contract=off"

case_ every_entry_flagged 0 both
case_ one_entry_unflagged 1 one
case_ a_later_fast_undoes_off 1 undone
case_ contract_on_is_not_off 1 other
case_ the_last_flag_wins 0 last
case_ substr_selects_the_flagged_unit 0 one /gen/
case_ substr_matching_nothing 2 both /nowhere/
case_ no_such_file 2 missing

[ "$fails" -eq 0 ] || exit 1
echo "check_fp_contract_flags_selftest: all cases behave"
