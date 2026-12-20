#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# src/velo/lib/term_width_ranges.inc is what tools/gen_term_width.py writes:
# regenerate and compare. The table is made from the Unicode version Python
# carries, so with no Python of the table's version it skips (77) rather than fail.
#
# Usage: check_term_width_fresh.sh <repo-root>
root=$1
[ $# -eq 1 ] || { echo "usage: check_term_width_fresh.sh <repo-root>" >&2; exit 2; }
table=$root/src/velo/lib/term_width_ranges.inc
want=$(sed -n 's/^#define VELO_TERM_WIDTH_UNICODE "\(.*\)"$/\1/p' "$table")
# python3 first, then any python3.<N> on the PATH whose Unicode is the table's
# (a box may carry several Pythons: Homebrew's newest can be past the table).
py='' have='' first=''
set -- python3
_ifs=$IFS
IFS=:
for _d in $PATH; do
    for _p in "${_d:-.}"/python3.[0-9]*; do
        case ${_p##*/} in python3.*[!0-9.]* | python3.*.*) continue ;; esac
        [ -x "$_p" ] && set -- "$@" "$_p"
    done
done
IFS=$_ifs
for _p in "$@"; do
    command -v "$_p" >/dev/null 2>&1 || continue
    _v=$("$_p" -I -c 'import unicodedata; print(unicodedata.unidata_version)' 2>/dev/null) || continue
    [ -n "$have" ] || { have=$_v; first=$_p; }
    if [ "$_v" = "$want" ]; then
        py=$_p have=$_v
        break
    fi
done
[ -n "$have" ] || { echo "term_width_fresh: no python3, skipping"; exit 77; }
if [ -z "$py" ]; then
    echo "term_width_fresh: table is Unicode $want, no python3 here has it ($first has $have): skipping"
    exit 77
fi
. "$root/tools/scratch_root.sh"
out=$(mktemp "$VELO_SCRATCH/velo_term_width_XXXXXX") || exit 2
trap 'rm -f "$out"' EXIT
"$py" -I "$root/tools/gen_term_width.py" >"$out" || { echo "term_width_fresh: generator failed" >&2; exit 1; }
if ! cmp -s "$out" "$table"; then
    echo "term_width_fresh: FAIL: $table is not what tools/gen_term_width.py writes" >&2
    diff "$table" "$out" | sed -n 1,10p >&2
    exit 1
fi
echo "term_width_fresh: ok (Unicode $have, $py)"
