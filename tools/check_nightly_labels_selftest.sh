#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/check_nightly_labels.sh and tools/check_new_cases.sh
# (ctest `nightly_labels_tooling`): a fake CMake project (no compiler) in a
# git repo of its own, one arm per rule of the gate. The new-case arms set
# VELO_LAND_BASE to the repo's commit and register a case on top of it.
#
# Usage: check_nightly_labels_selftest.sh
set -u
self=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
# shellcheck source=tools/scratch_root.sh
. "$self/scratch_root.sh"
sb=$(mktemp -d "$VELO_SCRATCH/velo_nightly_labels_XXXXXX")
trap 'rm -rf "$sb"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
unset VELO_LAND_BASE
export VELO_NIGHTLY_NO_STATS=1
fails=0
repo=$sb/repo
mkdir -p "$repo/tools"
ln -s "$self/ladder_paths.sh" "$repo/tools/ladder_paths.sh"

# cmakelists <extra add_test names...>: the project registers a, b, n1, n2
# (n1, n2 labelled nightly) and the extra names, unlabelled.
cmakelists() {
    {
        echo 'cmake_minimum_required(VERSION 3.21)'
        echo 'project(fake NONE)'
        echo 'enable_testing()'
        for t in a b n1 n2 "$@"; do
            echo "add_test(NAME $t COMMAND true)"
        done
        echo 'set_tests_properties(n1 n2 PROPERTIES LABELS nightly)'
    } >"$repo/CMakeLists.txt"
}
commit() { # commit <message>: the fake repo's commit, never signed
    git -C "$repo" add -A
    git -C "$repo" -c commit.gpgsign=false commit -q -m "$1"
    base=$(git -C "$repo" rev-parse HEAD)
}
good_list='# a comment
# pin: n2
# base: a always on, for a reason
n1
n2
'
good_tsv=$(printf 'nightly-x\t^n[0-9]$\tsrc/x.c\t-\n')

git -C "$repo" init -q
git -C "$repo" config user.email selftest@example.invalid
git -C "$repo" config user.name selftest
cmakelists
printf '%s' "$good_list" >"$repo/tools/nightly_set.txt"
printf '%s\n' "$good_tsv" >"$repo/tools/ladder_paths.tsv"
commit base

# arm <what> <want-rc> <list text> [<expected output regex>]: the list
# replaces tools/nightly_set.txt; the project is configured afresh.
arm() {
    printf '%s' "$3" >"$repo/tools/nightly_set.txt"
    rm -rf "$sb/build"
    cmake -S "$repo" -B "$sb/build" >/dev/null 2>&1
    VELO_LAND_BASE=$base sh "$self/check_nightly_labels.sh" "$repo" "$sb/build" \
        >"$sb/out" 2>&1
    rc=$?
    if [ "$rc" -ne "$2" ]; then
        printf 'FAIL %s: got %s want %s\n' "$1" "$rc" "$2" >&2
        cat "$sb/out" >&2
        fails=$((fails + 1))
    elif [ -n "${4:-}" ] && ! grep -qE "$4" "$sb/out"; then
        printf 'FAIL %s: no /%s/ in:\n' "$1" "$4" >&2
        cat "$sb/out" >&2
        fails=$((fails + 1))
    else
        printf 'ok   %s (%s)\n' "$1" "$rc"
    fi
}

arm "the label is the list" 0 "$good_list" 'the nightly label is'
arm "a labelled case the list lacks fails" 1 '# base: a why
n1
' 'n2 is labelled nightly but not in'
arm "a listed case without the label fails" 1 "${good_list}b
" 'b is in tools/nightly_set.txt but not labelled'
arm "a pin the list lacks fails" 1 "${good_list}# pin: n3
" 'pin n3 is not a listed name'
arm "a mac line the list lacks fails" 1 "${good_list}# mac: n3
" 'mac n3 is not a listed name'
arm "a base that is also listed fails" 1 "${good_list}# base: n1 why
" 'base n1 is also a listed name'
arm "a base without a reason fails" 1 "${good_list}# base: b
" 'base b has no reason'
arm "a smoke with a reason passes" 0 "${good_list}# smoke: b a pin of this slice
"
arm "a smoke without a reason fails" 1 "${good_list}# smoke: b
" 'smoke b has no reason'
arm "a smoke that is also listed fails" 1 "${good_list}# smoke: n1 why
" 'smoke n1 is also a listed name'
if [ "$(uname -s)" = Linux ]; then
    arm "a stale smoke line fails" 1 "${good_list}# smoke: gone why
" 'gone .* is no registered case'
    arm "a stale base line fails" 1 "${good_list}# base: gone why
" 'gone .* is no registered case'
else
    arm "a stale smoke line is a note off Linux" 0 "${good_list}# smoke: gone why
" 'note: gone'
fi

# The weekly set: each name must be a listed one.
printf 'n1\n' >"$repo/tools/weekly_set.txt"
arm "a weekly name the list has passes" 0 "$good_list"
printf 'b\n' >"$repo/tools/weekly_set.txt"
arm "a weekly name the list lacks fails" 1 "$good_list" 'weekly b is not a listed name'
rm -f "$repo/tools/weekly_set.txt"

# The path table: a listed case no row wakes, a row that wakes an unlisted one.
printf 'nightly-x\t^n1$\tsrc/x.c\t-\n' >"$repo/tools/ladder_paths.tsv"
arm "a listed case no nightly-* row names fails" 1 "$good_list" \
    'n2 has no nightly-\* row'
printf 'nightly-x\t^(n[0-9]|b)$\tsrc/x.c\t-\n' >"$repo/tools/ladder_paths.tsv"
arm "a nightly-* row naming an unlisted case fails" 1 "$good_list" \
    'matches b, which is not in'
printf '%s\n' "$good_tsv" >"$repo/tools/ladder_paths.tsv"

# NEW cases against the committed base.
cmakelists fresh
arm "a new case outside the list fails" 1 "$good_list" \
    'fresh is a NEW ctest case'
cmakelists fresh n3
sed 's/n1 n2 PROPERTIES/n1 n2 n3 PROPERTIES/' "$repo/CMakeLists.txt" >"$sb/c" &&
    cp "$sb/c" "$repo/CMakeLists.txt"
arm "a new nightly case and a new smoke pin pass" 0 "${good_list}# pin: n3
n3
# smoke: fresh a pin of this slice
" '2 new ctest case'
arm "a new always-on base with a reason passes" 0 "${good_list}# pin: n3
n3
# base: fresh ruled always-on
" '2 new ctest case'
arm "a smoke line for another name does not place it" 1 "${good_list}# pin: n3
n3
# smoke: freshness why
" 'fresh is a NEW ctest case'

# An untracked file counts: a case registered only in an untracked include.
cmakelists
echo 'include(${CMAKE_SOURCE_DIR}/extra.cmake OPTIONAL)' >>"$repo/CMakeLists.txt"
printf '%s' "$good_list" >"$repo/tools/nightly_set.txt"
commit optional-include
echo 'add_test(NAME fresh2 COMMAND true)' >"$repo/extra.cmake"
arm "a case only an untracked file registers is new" 1 "$good_list" \
    'fresh2 is a NEW ctest case'
rm -f "$repo/extra.cmake"

cmakelists fresh
commit fresh
arm "a case the base has is not new" 0 "$good_list" 'no new (ctest )?case'
VELO_LAND_BASE=$base sh "$self/check_new_cases.sh" "$repo" "$sb/none" \
    >"$sb/out" 2>&1
rc=$?
if [ "$rc" -eq 1 ] && grep -q 'no .*none' "$sb/out"; then
    printf 'ok   a missing list fails (1)\n'
else
    printf 'FAIL a missing list: got %s\n' "$rc" >&2
    cat "$sb/out" >&2
    fails=$((fails + 1))
fi

if [ "$fails" -ne 0 ]; then
    echo "nightly_labels_tooling: $fails failed" >&2
    exit 1
fi
echo "nightly_labels_tooling: all arms ok"
