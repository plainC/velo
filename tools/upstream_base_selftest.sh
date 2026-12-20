#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/upstream_base.sh (ctest case `upstream_base_tooling`).
# A throwaway "main repo" whose local master took the landings as
# cherry-picks (new hashes) beside its origin/master, the pushed history, and
# lane clones of it:
#   - a lane based on the pushed master gets the pushed tip as its base, not
#     the old ancestor the cherry-picked master shares with it
#   - a lane based on an OLDER pushed master gets its own fork point, never the
#     tip (the lane's own commits stay in its diff)
#   - a lane forked from the main repo's own master keeps that merge base
#   - a server origin is never fetched and a clone with no origin still
#     answers from its own origin/master
#   - a clone whose default branch is main falls back to origin/HEAD
#   - $VELO_LAND_BASE wins
# Teeth: drop the gitea/master fetch, pick the farthest merge base, or take
# the first candidate that has one.
#
# Usage: upstream_base_selftest.sh <repo-root>
[ $# -eq 1 ] || { echo "usage: upstream_base_selftest.sh <repo-root>" >&2; exit 2; }
tool=$1/tools/upstream_base.sh
command -v git >/dev/null 2>&1 || {
    echo "upstream_base_selftest: SKIP: no git" >&2
    exit 77
}
. "$1/tools/scratch_root.sh"
sb=$(mktemp -d "$VELO_SCRATCH/velo_upstream_base_XXXXXX") || exit 2
trap 'rm -rf "$sb"' EXIT
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1" >&2; fails=$((fails + 1)); }
same() { # name got want
    if [ "$2" = "$3" ]; then ok "$1"; else bad "$1: got '$2', want '$3'"; fi
}
g() { git -c user.email=t@t -c user.name=t "$@"; }
commit() { # dir file text
    printf '%s\n' "$3" >"$1/$2"
    g -C "$1" add "$2"
    g -C "$1" commit -q -m "$3"
}

# The pushed history p1..p4, and the main repo's local master: p1 then the
# same changes cherry-picked (different hashes).
main=$sb/main
git init -q -b master "$main" || exit 2
commit "$main" a p1
p1=$(git -C "$main" rev-parse HEAD)
commit "$main" b p2
p2=$(git -C "$main" rev-parse HEAD)
commit "$main" c p3
commit "$main" d p4
p4=$(git -C "$main" rev-parse HEAD)
git -C "$main" update-ref refs/remotes/origin/master "$p4"
git -C "$main" reset -q --hard "$p1"
for f in b c d; do
    commit "$main" "$f" "cherry-pick $f"
done

# lane on the pushed tip: fetch the pushed objects, branch from p4
lane() { # name base-sha
    git clone -q "$main" "$sb/$1" || exit 2
    # the pushed objects come in through a scratch ref the tool does not read
    git -C "$sb/$1" fetch -q origin +refs/remotes/origin/master:refs/tmp/base
    g -C "$sb/$1" checkout -q -b work "$2"
    git -C "$sb/$1" update-ref -d refs/tmp/base
    commit "$sb/$1" "own-$1" "lane commit $1"
}
base() { (cd "$sb/$1" && env -u VELO_LAND_BASE sh "$tool" "$sb/$1"); }

lane fresh "$p4"
same "a lane on the pushed tip: its base is the tip" "$(base fresh)" "$p4"
n=$(git -C "$sb/fresh" diff --name-only "$(base fresh)" | tr '\n' ' ')
same "its diff holds its own file only" "$n" "own-fresh "

lane old "$p2"
same "a lane on an older pushed master: its fork point, not the tip" \
    "$(base old)" "$p2"
n=$(git -C "$sb/old" diff --name-only "$(base old)" | tr '\n' ' ')
same "its diff keeps its own file" "$n" "own-old "

# a lane forked from the main repo's local master: its merge base with
# origin/master is nearer than the pushed master's
git clone -q "$main" "$sb/plain" || exit 2
g -C "$sb/plain" checkout -q -b work
commit "$sb/plain" own-plain "lane commit plain"
want=$(git -C "$sb/plain" merge-base HEAD origin/master)
same "a lane on the local master: the merge base with origin/master" "$(base plain)" "$want"

# a server origin is never fetched (a URL no host answers) and the clone
# answers from the refs it already holds
git -C "$sb/fresh" remote set-url origin https://example.invalid/none.git
want=$(git -C "$sb/fresh" merge-base HEAD gitea/master)
got=$(cd "$sb/fresh" && env -u VELO_LAND_BASE timeout 20 sh "$tool" "$sb/fresh")
same "a server origin: no fetch, the refs held" "$got" "$want"

# no origin at all
git -C "$sb/fresh" remote remove origin
git -C "$sb/fresh" update-ref refs/remotes/origin/master "$p4"
got=$(cd "$sb/fresh" && env -u VELO_LAND_BASE timeout 20 sh "$tool" "$sb/fresh")
same "no origin: answers from its own origin/master" "$got" "$p4"

# a repository whose default branch is `main`: no origin/master, so the base
# is the merge base with origin/HEAD
git init -q -b main "$sb/up" || exit 2
commit "$sb/up" a m1
m1=$(git -C "$sb/up" rev-parse HEAD)
git clone -q "$sb/up" "$sb/downmain" || exit 2
commit "$sb/downmain" own-main "lane commit main"
got=$(cd "$sb/downmain" && env -u VELO_LAND_BASE sh "$tool" "$sb/downmain")
same "a clone on main: the merge base with origin/HEAD" "$got" "$m1"

got=$(cd "$sb/old" && VELO_LAND_BASE=deadbeef sh "$tool" "$sb/old")
same "VELO_LAND_BASE wins" "$got" "deadbeef"

[ "$fails" = 0 ] || { echo "upstream_base_selftest: $fails FAILED" >&2; exit 1; }
echo "upstream_base_selftest: all ok"
