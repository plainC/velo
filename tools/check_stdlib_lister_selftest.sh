#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Selftest of tools/check_stdlib_lister.sh (gate stdlib_lister_only): each
# flat-listing shape it exists to refuse is planted in a throwaway checkout
# and must fail it; the shapes it must let through (a recursive GLOB, a
# comment, another directory's glob) must pass. Pins the gate's reach rather
# than claiming it.
#
# Usage: check_stdlib_lister_selftest.sh
# Exit: 0 every case behaves; 1 a case did not.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
gate=$here/check_stdlib_lister.sh
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
fails=0

# case <name> <want-rc> <path> <content>
case_() {
    name=$1 want=$2 path=$3 content=$4
    repo=$work/$name
    mkdir -p "$repo/tools" "$repo/cmake"
    printf '%s\n' "#!/bin/sh" "echo ok" >"$repo/tools/base.sh"
    mkdir -p "$(dirname "$repo/$path")"
    printf '%s\n' "$content" >"$repo/$path"
    (cd "$repo" && git init -q && git add -A) || exit 1
    rc=0
    sh "$gate" "$repo" >/dev/null 2>&1 || rc=$?
    if [ "$rc" = "$want" ]; then
        echo "ok   $name (rc $rc)"
    else
        echo "FAIL $name: rc $rc, want $want" >&2
        fails=$((fails + 1))
    fi
}

case_ shell_flat 1 tools/a.sh 'for f in "$root"/src/velo/lang/stdlib/*.velo; do :; done'
case_ shell_var 1 tools/b.sh 'for f in "$stdlib"/*.velo; do :; done'
case_ shell_find 1 tools/c.sh 'find "$root/src/velo/lang/stdlib" -maxdepth 1 -name "*.velo"'
case_ python_glob 1 tools/d.py 'd = root / "src" / "velo" / "lang" / "stdlib"
names = [p.stem for p in d.glob("*.velo")]'
case_ cmake_glob 1 cmake/e.cmake 'file(GLOB fs "${VELO_STDLIB_DIR}/*.velo")'
case_ cmake_glob_split 1 cmake/f.cmake 'file(GLOB fs
     "${VELO_STDLIB_DIR}/*.velo")'
case_ cmake_recurse 0 cmake/g.cmake 'file(GLOB_RECURSE fs "${VELO_STDLIB_DIR}/*.velo")'
case_ comment 0 tools/h.sh '# every src/velo/lang/stdlib/*.velo is embedded'
case_ other_dir 0 tools/i.py 'cases = [p for p in lang_cases_dir.glob("*.velo")]'
# Not a checkout: nothing to scan is a usage error, never "clean".
mkdir -p "$work/nogit/tools"
printf '%s\n' 'for f in stdlib/*.velo; do :; done' >"$work/nogit/tools/a.sh"
rc=0
sh "$gate" "$work/nogit" >/dev/null 2>&1 || rc=$?
if [ "$rc" = 2 ]; then
    echo "ok   not_a_checkout (rc 2)"
else
    echo "FAIL not_a_checkout: rc $rc, want 2" >&2
    fails=$((fails + 1))
fi

[ "$fails" -eq 0 ] || exit 1
echo "stdlib_lister selftest: all cases behave"
