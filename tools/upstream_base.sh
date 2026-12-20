#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE ONE BASE REFRESH (gitea #1004): prints the base a diff-scoped gate
# measures a work tree against. $VELO_LAND_BASE wins; else the merge base of
# HEAD with origin/master or with gitea/master (the pushed master), whichever
# is nearer HEAD, after refreshing both from a LOCAL-DIRECTORY origin (a lane
# clone rebases through FETCH_HEAD, which never moves it, so every commit
# landed since the clone would count as the lane's own).
# A server origin is never fetched. FETCH_HEAD is left untouched: it is a
# lane's rebase / cherry-pick handle.
#
# Usage: upstream_base.sh [<repo-root>]   (default: the current directory)
# A clone with neither origin/master nor gitea/master falls back to origin/HEAD.
# Exit: 0 and the base on stdout; 1 no merge base (callers keep their own
# fallback).
# Callers: tools/tidy_affected.py, check_comment_hygiene.sh, check_file_size.sh,
# verify.sh (the nightly-wake plan).
set -u

root=${1:-.}
if [ -n "${VELO_LAND_BASE:-}" ]; then
    printf '%s\n' "$VELO_LAND_BASE"
    exit 0
fi
url=$(git -C "$root" config --get remote.origin.url 2>/dev/null || true)
case $url in
file://*) url=${url#file://} ;;
esac
case $url in
/*) dir=$url ;;
*) dir=$root/$url ;;
esac
if [ -n "$url" ] && [ -d "$dir" ]; then
    GIT_TERMINAL_PROMPT=0 timeout 60 git -C "$root" fetch -q \
        --no-write-fetch-head --no-auto-maintenance --no-tags origin \
        +refs/heads/master:refs/remotes/origin/master >/dev/null 2>&1 || true
fi
# The pushed master (`gitea/master`, which a lane rebases onto): the main
# repo's origin/master is what the git host holds. A local master that took
# the landings as cherry-picks shares no recent history with a lane rebased
# on the pushed one, so its merge base falls back to an old common ancestor
# and the diff would hold everything landed since. The same refresh as
# tools/lane_fetch.sh (keep the two in step); a clone with a real `gitea`
# remote keeps its own ref.
if [ -n "$url" ] && [ -d "$dir" ] &&
    ! git -C "$root" config --get remote.gitea.url >/dev/null 2>&1; then
    GIT_TERMINAL_PROMPT=0 timeout 60 git -C "$root" fetch -q \
        --no-write-fetch-head --no-auto-maintenance --no-tags origin \
        +refs/remotes/origin/master:refs/remotes/gitea/master >/dev/null 2>&1 ||
        true
fi
# The merge base nearest HEAD: a merge base is an ancestor of HEAD, so the
# nearest never skips a commit the lane made (a lane on an older gitea/master
# gets its own fork point, not the tip).
best=""
bestn=""
for ref in origin/master gitea/master; do
    mb=$(git -C "$root" merge-base HEAD "$ref" 2>/dev/null) || continue
    n=$(git -C "$root" rev-list --count "$mb..HEAD" 2>/dev/null) || continue
    if [ -z "$best" ] || [ "$n" -lt "$bestn" ]; then
        best=$mb
        bestn=$n
    fi
done
# A repository whose default branch is not `master` (a fork or a public clone
# on `main`) has neither ref: fall back to the branch origin's HEAD names.
if [ -z "$best" ]; then
    mb=$(git -C "$root" merge-base HEAD origin/HEAD 2>/dev/null) && best=$mb
fi
[ -n "$best" ] || exit 1
printf '%s\n' "$best"
