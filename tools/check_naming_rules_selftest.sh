#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_naming_rules.sh (ctest naming_rules_tooling), on
# throwaway doc trees: unique numbers across naming.md and every
# naming-rulings*.md, a duplicate across two files, a garbled row head, a
# conflict marker and a bullet repeated in NEWS.md, and the real
# `merge=union` path through git (the repo's .gitattributes line): two
# branches appending different rows merge into a green tree, two branches
# editing one row head merge into a RED one, never a silent landing.

set -u
root=$(cd "$(dirname "$0")/.." && pwd)
chk=$root/tools/check_naming_rules.sh
fails=0

check() {
    if [ "$2" = "$3" ]; then
        echo "ok   $1"
    else
        echo "FAIL $1: expected $2, got $3"
        fails=$((fails + 1))
    fi
}

sb=$(mktemp -d "${TMPDIR:-/var/tmp}/velo_naming_selftest_XXXXXX")
trap 'rm -rf "$sb"' EXIT INT TERM

# fresh <dir>: a tree with one row per file.
fresh() {
    rm -rf "$1"
    mkdir -p "$1/docs/lang"
    printf -- '- **R1 — a** x\n- **R2 - b** y\n' >"$1/docs/lang/naming.md"
    printf -- '- **R100 — c** x\n' >"$1/docs/lang/naming-rulings.md"
    printf -- '- **R200 — d** x\n' >"$1/docs/lang/naming-rulings-2.md"
    printf '# NEWS\n\n* one\n* two\n' >"$1/NEWS.md"
}
run() {
    sh "$chk" "$1" >"$sb/out" 2>&1
    echo $?
}

t=$sb/t
fresh "$t"
check "a clean tree passes" 0 "$(run "$t")"
check "it counts every file" yes \
    "$(grep -q 'unique: 4 (R1..R200)' "$sb/out" && echo yes || echo no)"

printf -- '- **R201 — e** x\n' >>"$t/docs/lang/naming-rulings-2.md"
check "a row appended to the last file passes" 0 "$(run "$t")"
printf -- '- **R100 — again** x\n' >>"$t/docs/lang/naming-rulings-2.md"
check "a number repeated across two files fails" 1 "$(run "$t")"
check "and names it" yes "$(grep -q 'R100 appears 2 times' "$sb/out" && echo yes || echo no)"

fresh "$t"
printf -- '- **R3** — x\n' >>"$t/docs/lang/naming-rulings.md"
check "a garbled row head fails" 1 "$(run "$t")"
check "and says garbled" yes "$(grep -q garbled "$sb/out" && echo yes || echo no)"

fresh "$t"
printf '<<<<<<< HEAD\n' >>"$t/docs/lang/naming-rulings-2.md"
check "a conflict marker in a ruling file fails" 1 "$(run "$t")"
fresh "$t"
printf '=======\n' >>"$t/NEWS.md"
check "a conflict marker in NEWS.md fails" 1 "$(run "$t")"
fresh "$t"
printf '* one\n' >>"$t/NEWS.md"
check "a bullet repeated in NEWS.md fails" 1 "$(run "$t")"

# The real merge: the repo's own .gitattributes line, git's union driver.
g=$sb/g
fresh "$g"
grep -E '^docs/lang/naming-rulings\*\.md ' "$root/.gitattributes" \
    >"$g/.gitattributes"
check "the repo's .gitattributes unions the rulings ledger" 1 \
    "$(grep -c 'merge=union' "$g/.gitattributes")"
(
    cd "$g" &&
        git init -q . &&
        git config user.email t@example.invalid && git config user.name t &&
        git add -A && git commit -q -m base &&
        git branch -q base
) >/dev/null 2>&1
gm() { # gm <branch> <file> <text>: a commit appending on a branch off base
    (
        cd "$g" && git checkout -q base && git checkout -q -b "$1" &&
            printf '%s\n' "$3" >>"$2" && git add -A && git commit -q -m "$1"
    ) >/dev/null 2>&1
}
gm a docs/lang/naming-rulings-2.md '- **R201 — e** x'
gm b docs/lang/naming-rulings-2.md '- **R202 — f** x'
(cd "$g" && git checkout -q a && git merge -q --no-edit b) >/dev/null 2>&1
check "two branches appending different rows merge" 0 $?
check "and the union tree passes" 0 "$(run "$g")"
check "with both rows" 2 \
    "$(grep -cE '^- \*\*R20[12] ' "$g/docs/lang/naming-rulings-2.md")"

# Two branches editing one row head: union keeps both versions of the line.
(
    cd "$g" && git checkout -q base && git checkout -q -b c &&
        sed 's/^- \*\*R100 — c\*\* x$/- **R100 — c** edited by c/' \
            docs/lang/naming-rulings.md >x && mv x docs/lang/naming-rulings.md &&
        git add -A && git commit -q -m c &&
        git checkout -q base && git checkout -q -b d &&
        sed 's/^- \*\*R100 — c\*\* x$/- **R100 — c** edited by d/' \
            docs/lang/naming-rulings.md >x && mv x docs/lang/naming-rulings.md &&
        git add -A && git commit -q -m d &&
        git merge -q --no-edit c
) >/dev/null 2>&1
check "two edits to one row head merge without a conflict" 0 \
    "$(cd "$g" && git ls-files -u | grep -c . ; true)"
check "but the union tree FAILS the gate" 1 "$(run "$g")"
check "on the duplicate number" yes \
    "$(grep -q 'R100 appears 2 times' "$sb/out" && echo yes || echo no)"

[ "$fails" -eq 0 ] || exit 1
echo "check_naming_rules_selftest: all ok"
