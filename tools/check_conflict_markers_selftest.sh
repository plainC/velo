#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_conflict_markers.sh (ctest `conflict_markers_tooling`,
# gitea #1857): every row builds a THROWAWAY git repo, plants a marker (spelled
# by printf, so this file holds none at column 0) and runs the gate.
set -u

unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE VELO_CONFLICT_BASE VELO_LAND_BASE
self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_conflict_markers.sh
fails=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_conflict_gate_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT INT TERM

check() {
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (rc=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: rc=%s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

g() {
    git -c user.name=t -c user.email=t@t -c commit.gpgsign=false \
        -c core.hooksPath=/dev/null "$@"
}

fixture() {
    rm -rf "$1"
    mkdir -p "$1/docs"
    printf 'one\ntwo\n' >"$1/docs/a.md"
    (cd "$1" && g init -q . && g add -A && g commit -q -m base &&
        g commit -q --allow-empty -m head) >/dev/null 2>&1
}

# run <dir> [gate args]: gate rc, output kept in $sandbox/out.
run() {
    d=$1
    shift
    sh "$gate" "$@" "$d" >"$sandbox/outraw" 2>&1
    rc=$?
    head -c 100000 "$sandbox/outraw" >"$sandbox/out"
    echo "$rc"
}

open=$(printf '<<<<<<<')
mid=$(printf '=======')
close=$(printf '>>>>>>>')

fx=$sandbox/fx
fixture "$fx"
check "nothing added passes" "$(run "$fx")" 0

fixture "$fx"
printf '%s Updated upstream\nx\n%s\ny\n%s Stashed changes\n' "$open" "$mid" "$close" >>"$fx/docs/a.md"
check "an unstaged conflict block fails" "$(run "$fx")" 1
grep -q 'docs/a.md:3' "$sandbox/out"
check "the report names file:line" "$?" 0
grep -q 'docs/a.md:5' "$sandbox/out"
check "the mid marker is reported at its own line" "$?" 0
grep -q 'docs/a.md:7' "$sandbox/out"
check "the close marker is reported at its own line" "$?" 0

fixture "$fx"
printf '%s Updated upstream\n' "$open" >>"$fx/docs/a.md"
(cd "$fx" && g add -A && g commit -q -m c) >/dev/null 2>&1
check "a committed marker fails (HEAD~ fallback)" "$(run "$fx")" 1

fixture "$fx"
printf '%s\n' "$mid" >"$fx/new.txt"
check "a marker in an untracked file fails" "$(run "$fx")" 1

fixture "$fx"
printf 'a\n%s\nb\n' "$mid" >"$fx/new.txt"
check "an untracked file's mid marker is found" "$(run "$fx")" 1
grep -q 'new.txt:2' "$sandbox/out"
check "the untracked report names file:line" "$?" 0

fixture "$fx"
printf 'a\n   %s indented\n a %s mid-line\n=======x\n%s\n' "$mid" "$mid" "$mid$mid" >"$fx/ok.md"
check "an indented, trailing, mid-line or longer run of equals passes" "$(run "$fx")" 0

fixture "$fx"
printf 'Title\n%s\n' "$mid" >"$fx/h.md"
check "a seven-equals setext underline is refused (by decision)" "$(run "$fx")" 1

fixture "$fx"
printf '%s a\nx\n%s\n%s b\n' "$open" "$mid" "$close" >"$fx/u.txt"
check "an untracked open/close marker is found" "$(run "$fx")" 1
grep -q 'u.txt:1' "$sandbox/out" && grep -q 'u.txt:4' "$sandbox/out"
check "the untracked report names both lines" "$?" 0

fixture "$fx"
printf '++ x\n%s b\n' "$close" >>"$fx/docs/a.md"
check "an added line starting with ++ is not a header" "$(run "$fx")" 1
grep -q 'docs/a.md:4' "$sandbox/out"
check "the line after it keeps its file and number" "$?" 0

fixture "$fx"
printf '%s x\n' "$close" >>"$fx/docs/a.md"
(cd "$fx" && g add docs/a.md) >/dev/null 2>&1
check "--cached sees a staged marker" "$(run "$fx" --cached)" 1

fixture "$fx"
printf '%s x\n' "$close" >>"$fx/docs/a.md"
check "--cached ignores an unstaged marker" "$(run "$fx" --cached)" 0

fixture "$fx"
printf '%s Updated upstream\n' "$open" >>"$fx/docs/a.md"
(cd "$fx" && g commit -q -am c) >/dev/null 2>&1
printf 'three\n' >>"$fx/docs/a.md"
check "a pre-existing (base) marker is not re-judged" "$(VELO_CONFLICT_BASE=HEAD run "$fx")" 0

fixture "$fx"
printf '\000\n%s\n' "$mid" >"$fx/bin.dat"
check "a binary untracked file is skipped" "$(run "$fx")" 0

fixture "$fx"
printf '%s Updated upstream\n' "$open" >>"$fx/docs/a.md"
check "a bogus VELO_LAND_BASE with a planted marker still fails" "$(VELO_LAND_BASE=deadbeef run "$fx")" 1
check "a bogus VELO_CONFLICT_BASE with a planted marker still fails" "$(VELO_CONFLICT_BASE=deadbeef run "$fx")" 1
fixture "$fx"
check "a bogus VELO_LAND_BASE on a clean tree passes" "$(VELO_LAND_BASE=deadbeef run "$fx")" 0

fixture "$fx"
printf 'not an index' >"$fx/.git/index"
rc=$(run "$fx")
if [ "$rc" != 0 ] && [ "$rc" != 77 ]; then rc=nonzero; fi
check "a failing git (corrupt index) is a failure, never a pass" "$rc" nonzero

check "unusable root" "$(sh "$gate" "$sandbox/none" >/dev/null 2>&1; echo $?)" 2
mkdir "$sandbox/nogit"
check "not a git tree skips 77" "$(run "$sandbox/nogit")" 77

if [ "$fails" -ne 0 ]; then
    echo "check_conflict_markers_selftest: $fails FAILED" >&2
    exit 1
fi
echo "check_conflict_markers_selftest: all ok"
