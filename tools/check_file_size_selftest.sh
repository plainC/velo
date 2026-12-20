#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_file_size.sh (ctest `file_size_tooling`, gitea
# #856). Every row builds a THROWAWAY git repo under mktemp with tiny
# thresholds (code 10, doc 5 lines, slack 2), applies a change and runs the gate.
set -u

unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE VELO_FILE_SIZE_BASE VELO_LAND_BASE
VELO_FILE_SIZE_CODE=10
VELO_FILE_SIZE_DOC=5
VELO_FILE_SIZE_SLACK=2
export VELO_FILE_SIZE_CODE VELO_FILE_SIZE_DOC VELO_FILE_SIZE_SLACK

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_file_size.sh
fails=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_file_size_gate_XXXXXX")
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

# lines <file> <n>: write n lines.
lines() {
    awk -v n="$2" 'BEGIN { for (i = 1; i <= n; i++) print "x" i }' >"$1"
}

# fixture <dir>: base commit with small.c (3), big.c (12, over), big.md (8),
# allowed.c (12, allow-listed), then an empty HEAD commit so HEAD~ exists.
fixture() {
    rm -rf "$1"
    mkdir -p "$1/src" "$1/tools" "$1/tests/vendor" "$1/docs"
    lines "$1/src/small.c" 3
    lines "$1/src/big.c" 12
    lines "$1/src/allowed.c" 12
    lines "$1/docs/big.md" 8
    printf '# header\n\n%s\n' "src/allowed.c 14 reason for the test" \
        >"$1/tools/file_size_allow.txt"
    (cd "$1" && g init -q . && g add -A && g commit -q -m base &&
        g commit -q --allow-empty -m head) >/dev/null 2>&1
}

commit() {
    (cd "$1" && g add -A && g commit -q -m change) >/dev/null 2>&1
}

run() {
    d=$1
    shift
    sh "$gate" "$@" "$d" >"$sandbox/outraw" 2>&1
    rc=$?
    head -c 100000 "$sandbox/outraw" >"$sandbox/out"
    echo "$rc"
}

fx=$sandbox/fx

fixture "$fx"
check "nothing changed passes" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/new_small.c" 5
commit "$fx"
check "new small file passes" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/new_big.c" 11
commit "$fx"
check "new big file fails" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/new_big.inc" 11
commit "$fx"
check "new big .inc fragment fails" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/exactly.c" 10
check "new file at the threshold passes (untracked)" "$(run "$fx")" 0

fixture "$fx"
echo more >>"$fx/src/big.c"
check "big existing file growing fails (uncommitted)" "$(run "$fx")" 1

fixture "$fx"
echo more >>"$fx/src/big.c"
commit "$fx"
check "big existing file growing fails (committed)" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/big.c" 11
commit "$fx"
check "big existing file shrinking passes" "$(run "$fx")" 0

fixture "$fx"
sed 's/^x1$/y1/' "$fx/src/big.c" >"$fx/src/big.tmp" &&
    mv "$fx/src/big.tmp" "$fx/src/big.c"
check "big existing file equal size passes" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/u.c" 11
check "new big file fails (untracked)" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/$(printf 'caf\303\251').c" 50
check "non-ASCII name still judged (untracked)" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/$(printf 'caf\303\251').c" 50
commit "$fx"
check "non-ASCII name still judged (committed)" "$(run "$fx")" 1

fixture "$fx" single
lines "$fx/src/new_big.c" 11
commit "$fx"
check "single-commit repo: empty-tree base catches new big file" \
    "$(run "$fx")" 1

check "non-integer threshold fails loudly" \
    "$(VELO_FILE_SIZE_CODE=abc run "$fx")" 2

fixture "$fx"
echo more >>"$fx/src/allowed.c"
commit "$fx"
check "allow-listed big file growing within its ceiling passes" \
    "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/allowed.c" 15
commit "$fx"
check "allow-listed file within the slack passes" "$(run "$fx")" 0
if grep -q 'note: src/allowed.c is 15 lines, over its ceiling 14 by 1' \
    "$sandbox/out"; then
    echo "ok   a listed file within the slack prints the note"
else
    echo "FAIL slack note" >&2
    fails=$((fails + 1))
fi

fixture "$fx"
lines "$fx/src/allowed.c" 16
commit "$fx"
check "allow-listed file at ceiling + slack passes" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/allowed.c" 17
commit "$fx"
check "allow-listed file past ceiling + slack fails" "$(run "$fx")" 1
if grep -q 'allow row cannot be raised' "$sandbox/out"; then
    echo "ok   the slack failure says the row cannot be raised"
else
    echo "FAIL slack failure message" >&2
    fails=$((fails + 1))
fi

fixture "$fx"
lines "$fx/src/allowed.c" 15
commit "$fx"
check "slack 0 restores the hard ceiling" \
    "$(VELO_FILE_SIZE_SLACK=0 run "$fx")" 1

fixture "$fx"
lines "$fx/src/new_big.c" 12
commit "$fx"
check "slack does not excuse a new unlisted file" "$(run "$fx")" 1

fixture "$fx"
echo more >>"$fx/src/big.c"
commit "$fx"
check "slack does not excuse an unlisted file growing" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/allowed.c" 14
commit "$fx"
check "allow-listed file at its ceiling passes" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/allowed.c" 20
echo "src/allowed.c 20 raised with a reason" >"$fx/tools/file_size_allow.txt"
commit "$fx"
check "raising the ceiling in the same change FAILS (hard limit)" \
    "$(run "$fx")" 1
if grep -q 'allow row RAISED from 14 to 20' "$sandbox/out"; then
    echo "ok   the raised row is named"
else
    echo "FAIL raised-row message" >&2
    fails=$((fails + 1))
fi

fixture "$fx"
echo "src/allowed.c 13 lowered" >"$fx/tools/file_size_allow.txt"
commit "$fx"
check "lowering a ceiling passes" "$(run "$fx")" 0

fixture "$fx"
: >"$fx/tools/file_size_allow.txt"
lines "$fx/src/allowed.c" 5
commit "$fx"
check "deleting a row (file back under the limit) passes" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/src/allowed.c" 11
commit "$fx"
check "allow-listed file below its ceiling passes" "$(run "$fx")" 0
if grep -q 'src/allowed.c is 11 lines, below its ceiling 14' "$sandbox/out"; then
    echo "ok   a shrunk listed file prints the lower-the-ceiling hint"
else
    echo "FAIL shrink hint" >&2
    fails=$((fails + 1))
fi

fixture "$fx"
echo "src/allowed.c fourteen" >"$fx/tools/file_size_allow.txt"
check "allow row without an integer ceiling fails loudly" "$(run "$fx")" 2

fixture "$fx"
echo "src/allowed.c 14" >"$fx/tools/file_size_allow.txt"
check "allow row without a reason fails loudly" "$(run "$fx")" 2

fixture "$fx"
rm "$fx/src/allowed.c"
commit "$fx"
check "allow row for a deleted file fails" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/allowed.c" 5
commit "$fx"
check "listed file shrunk under its threshold passes" "$(run "$fx")" 0
if grep -q 'src/allowed.c is 5 lines, at or under its threshold 10' \
    "$sandbox/out"; then
    echo "ok   a listed file under its threshold prints the delete-row hint"
else
    echo "FAIL delete-row hint" >&2
    fails=$((fails + 1))
fi

fixture "$fx"
printf '%s\n%s\n' "src/allowed.c 14 a reason" "src/allowed.c 20 again" \
    >"$fx/tools/file_size_allow.txt"
check "duplicate allow rows fail loudly" "$(run "$fx")" 2

fixture "$fx"
lines "$fx/src/new_listed.c" 20
echo "src/new_listed.c 20 new but ceilinged" >>"$fx/tools/file_size_allow.txt"
commit "$fx"
check "a NEW allow row fails (hard limit)" "$(run "$fx")" 1
if grep -q 'src/new_listed.c: a NEW allow row' "$sandbox/out"; then
    echo "ok   the new row is named"
else
    echo "FAIL new-row message" >&2
    fails=$((fails + 1))
fi

fixture "$fx"
lines "$fx/src/huge.gen.c" 50
commit "$fx"
check ".gen.c ignored" "$(run "$fx")" 0

fixture "$fx"
lines "$fx/tests/vendor/unity.c" 50
commit "$fx"
check "tests/vendor ignored" "$(run "$fx")" 0

fixture "$fx"
echo more >>"$fx/docs/big.md"
commit "$fx"
check ".md threshold applies (grows over 5)" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/docs/new.md" 8
commit "$fx"
check "new .md over doc threshold fails" "$(run "$fx")" 1

fixture "$fx"
lines "$fx/src/note.txt" 50
commit "$fx"
check "other extension ignored" "$(run "$fx")" 0

fixture "$fx"
echo more >>"$fx/src/big.c"
commit "$fx"
base=$(cd "$fx" && git rev-parse HEAD)
check "base override: HEAD as base sees no growth" \
    "$(VELO_FILE_SIZE_BASE=$base run "$fx")" 0

fixture "$fx"
check "unusable base fails loudly" \
    "$(VELO_FILE_SIZE_BASE=nonesuch run "$fx")" 2

fixture "$fx"
check "--report exits 0" "$(run "$fx" --report)" 0
if grep -q 'src/big.c 12 .*NOT-allow-listed' "$sandbox/out" &&
    grep -q 'src/allowed.c 12 .* allow-listed' "$sandbox/out"; then
    echo "ok   --report lists both files with their allow state"
else
    echo "FAIL --report content" >&2
    fails=$((fails + 1))
fi

mkdir -p "$sandbox/nogit/src"
check "no git work tree gives 77" "$(run "$sandbox/nogit")" 77

mkdir -p "$sandbox/empty"
check "root without src/ fails loudly" "$(run "$sandbox/empty")" 2

# A lane copy (origin = a LOCAL directory) whose origin/master is stale: what
# the upstream landed since the clone is not the lane's diff (gitea #1004).
up=$sandbox/up
fixture "$up"
rm -rf "$sandbox/lane"
git clone -q "$up" "$sandbox/lane" >/dev/null 2>&1
lines "$up/src/landed.c" 50
commit "$up"
(cd "$sandbox/lane" && g fetch -q "$up" master && g merge -q --ff-only FETCH_HEAD) >/dev/null 2>&1
check "lane copy: a landed big file is not the lane's diff" \
    "$(run "$sandbox/lane")" 0

if [ "$fails" -ne 0 ]; then
    echo "check_file_size_selftest: $fails failure(s)" >&2
    exit 1
fi
echo "check_file_size_selftest: all rows pass"
