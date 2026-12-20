#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_comment_hygiene.sh (ctest `comment_hygiene_tooling`,
# gitea #836, #848). A gate nobody has watched go red is a claim, not a gate:
# every row builds a THROWAWAY git repo under mktemp (never the real tree), makes
# a base commit, applies a change and runs the gate. The gate's own output goes
# to a FILE and is read back under a byte bound.
set -u

# A hook may export these; the fixtures are their own repositories.
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE VELO_COMMENT_BASE VELO_LAND_BASE

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_comment_hygiene.sh
fails=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_comment_gate_XXXXXX")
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

# fixture <dir>: a git repo whose base commit holds one clean comment per file
# and ONE pre-existing issue reference (which must never be judged).
fixture() {
    rm -rf "$1"
    mkdir -p "$1/src/velo/core" "$1/include/velo" "$1/tests"
    cat >"$1/src/velo/core/a.c" <<'C'
/* The mailbox is owner-thread only. */
int a(void)
{
    return 0; // single owner, gitea #5
}
C
    cat >"$1/include/velo/a.h" <<'C'
/** Ring size; a power of two. */
#define A_RING 64
C
    (cd "$1" && g init -q . && g add -A && g commit -q -m base) >/dev/null 2>&1
    # A second, empty commit so HEAD~ exists; `fixture <dir> single` omits it.
    [ "${2:-}" = single ] ||
        (cd "$1" && g commit -q --allow-empty -m head) >/dev/null 2>&1
}

# commit <dir>: commit the working change as the second commit.
commit() {
    (cd "$1" && g add -A && g commit -q -m change) >/dev/null 2>&1
}

# run <dir> [gate args]: gate rc; output captured bounded in $sandbox/out.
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
check "base == HEAD, nothing added" "$(run "$fx")" 0

fixture "$fx"
echo '/* ring sizing, gitea #123 */' >>"$fx/include/velo/a.h"
commit "$fx"
check "added gitea #N fails (HEAD~ fallback, no origin)" "$(run "$fx")" 1
grep -q 'include/velo/a.h:3' "$sandbox/out"
check "the report names file:line" "$?" 0

fixture "$fx"
echo '/* ring sizing, gitea #123 */' >"$fx/src/velo/core/frag.inc"
commit "$fx"
check "added gitea #N in a .inc fragment fails" "$(run "$fx")" 1

fixture "$fx"
echo '// ring sizing, see #77' >>"$fx/include/velo/a.h"
commit "$fx"
check "added bare #N in a comment fails" "$(run "$fx")" 1

fixture "$fx"
printf '/* TODO(#12): shrink. FIXME(#13): grow. */\n' >>"$fx/include/velo/a.h"
commit "$fx"
check "TODO(#N) / FIXME(#N) pass" "$(run "$fx")" 0

fixture "$fx"
echo '/* shrink; TODO(#12) but also gitea #9 */' >>"$fx/include/velo/a.h"
commit "$fx"
check "a TODO(#N) does not excuse a second bare ref" "$(run "$fx")" 1

fixture "$fx"
sed 's/, gitea #5//' "$fx/src/velo/core/a.c" >"$fx/a.tmp" &&
    mv "$fx/a.tmp" "$fx/src/velo/core/a.c"
commit "$fx"
check "removed ref passes" "$(run "$fx")" 0

fixture "$fx"
printf 'int b(void)\n{\n    return 1;\n}\n' >>"$fx/src/velo/core/a.c"
commit "$fx"
check "unchanged existing ref passes" "$(run "$fx")" 0

fixture "$fx"
echo '/* This used to leak before the fix. */' >>"$fx/src/velo/core/a.c"
commit "$fx"
check "added history phrase fails" "$(run "$fx")" 1
grep -q 'src/velo/core/a.c:6' "$sandbox/out"
check "the report names the history line" "$?" 0

fixture "$fx"
echo '/* Fixed in the review Blocker round. */' >>"$fx/src/velo/core/a.c"
commit "$fx"
check "added review Blocker phrase fails" "$(run "$fx")" 1

fixture "$fx"
echo '/* The walker gained this in slice 4. */' >>"$fx/src/velo/core/a.c"
commit "$fx"
check "added slice N phrase fails" "$(run "$fx")" 1

fixture "$fx"
echo '/* Added in slice 2a. */' >>"$fx/src/velo/core/a.c"
commit "$fx"
check "added lettered slice tag fails" "$(run "$fx")" 1

fixture "$fx"
cat >>"$fx/src/velo/core/a.c" <<'C'
const char *s = "used to /* gitea #9 */ previously #4";
int regression_count = 0; int no_longer = 1;
/* The flag is used to select a ring; returns the old value. */
C
commit "$fx"
check "string literal, identifiers, is-used-to prose pass" "$(run "$fx")" 0

fixture "$fx"
cat >>"$fx/src/velo/core/a.c" <<'C'
/*
 * ordinary text
 * formerly the owner freed it
 */
C
commit "$fx"
check "multi-line block comment scanned" "$(run "$fx")" 1

fixture "$fx"
echo '/* Previously fine. */' >>"$fx/src/velo/core/a.c"
commit "$fx"
check "history is case-insensitive" "$(run "$fx")" 1

fixture "$fx"
echo '/* used to; gitea #5; previously */' >"$fx/src/velo/core/b.gen.c"
echo '/* no longer; gitea #6 */' >"$fx/include/velo/b.gen.h"
commit "$fx"
check ".gen.c / .gen.h ignored" "$(run "$fx")" 0

fixture "$fx"
echo '/* regression for gitea #99; used to leak */' >"$fx/tests/t.c"
commit "$fx"
check "a comment under tests/ is out of scope" "$(run "$fx")" 0

# The diff is base -> WORKING TREE: an uncommitted and an untracked file count.
fixture "$fx"
echo '/* gitea #8 */' >>"$fx/include/velo/a.h"
check "uncommitted added ref fails" "$(run "$fx")" 1
fixture "$fx"
echo '/* gitea #8 */' >"$fx/src/velo/core/new.c"
check "untracked new file with a ref fails" "$(run "$fx")" 1

# VELO_COMMENT_BASE overrides the base.
fixture "$fx"
echo '/* gitea #8 */' >>"$fx/include/velo/a.h"
commit "$fx"
echo '/* clean */' >>"$fx/include/velo/a.h"
commit "$fx"
check "default base HEAD~ misses the older ref" "$(run "$fx")" 0
first=$(cd "$fx" && git rev-list --max-parents=0 HEAD)
check "VELO_COMMENT_BASE=<root> sees it" \
    "$(VELO_COMMENT_BASE=$first run "$fx")" 1

# A single-commit repo with no HEAD~ falls back to the empty tree.
fixture "$fx" single
check "single commit: empty-tree base judges the whole tree" "$(run "$fx")" 1

# origin/master is the preferred base.
fixture "$sandbox/up"
rm -rf "$fx"
git clone -q "$sandbox/up" "$fx" >/dev/null 2>&1
(cd "$fx" && git branch -m master 2>/dev/null; git branch -q -u origin/master 2>/dev/null) >/dev/null 2>&1
(cd "$fx" && g update-ref refs/remotes/origin/master HEAD) >/dev/null 2>&1
echo '/* gitea #8 */' >>"$fx/include/velo/a.h"
commit "$fx"
echo '/* clean */' >>"$fx/include/velo/a.h"
commit "$fx"
check "origin/master merge-base sees both unpushed commits" "$(run "$fx")" 1

# --report: whole-tree counts, exit 0 even over violations.
fixture "$fx"
check "--report exits 0 and counts the existing ref" "$(run "$fx" --report)" 0
grep -q 'issue-number references 1' "$sandbox/out"
check "--report counts" "$?" 0

# A git config without diff prefixes must not blind the gate.
fixture "$fx"
echo '/* gitea #8 */' >>"$fx/include/velo/a.h"
commit "$fx"
(cd "$fx" && git config diff.noprefix true)
check "diff.noprefix=true still sees an added ref" "$(run "$fx")" 1

# A bogus base is an error, not a pass.
fixture "$fx"
check "bogus VELO_COMMENT_BASE gives rc 2" \
    "$(VELO_COMMENT_BASE=nosuchref run "$fx")" 2

# A deleted file adds nothing.
fixture "$fx"
rm "$fx/include/velo/a.h"
commit "$fx"
check "deleted file passes" "$(run "$fx")" 0

# A tree without .git is a skip (77), not a pass or a failure.
mkdir -p "$sandbox/nogit/src"
check "no git work tree gives 77" "$(run "$sandbox/nogit")" 77

# A missing src/ is unusable input, not a pass.
mkdir -p "$sandbox/empty"
check "root without src/ fails loudly" "$(run "$sandbox/empty")" 2

# A lane copy (origin = a LOCAL directory) whose origin/master is stale: what
# the upstream landed since the clone is not the lane's diff (gitea #1004).
up=$sandbox/up
fixture "$up"
rm -rf "$sandbox/lane"
git clone -q "$up" "$sandbox/lane" >/dev/null 2>&1
printf '/* history: used to be gitea #9 */\nint landed;\n' >"$up/src/velo/core/landed.c"
commit "$up"
(cd "$sandbox/lane" && g fetch -q "$up" master && g merge -q --ff-only FETCH_HEAD) >/dev/null 2>&1
check "lane copy: a landed comment is not the lane's diff" \
    "$(run "$sandbox/lane")" 0

if [ "$fails" -ne 0 ]; then
    echo "check_comment_hygiene_selftest: $fails failure(s)" >&2
    exit 1
fi
echo "check_comment_hygiene_selftest: all rows pass"
