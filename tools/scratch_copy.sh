#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Make a review/experiment copy of the working tree on the scratch volume.
#
# Usage:
#     tools/scratch_copy.sh              # -> /var/tmp/velo-scratch/velo_review_XXXXXX
#     tools/scratch_copy.sh -p fence     # -> .../velo_fence_XXXXXX  (label the purpose)
#     tools/scratch_copy.sh -q           # print ONLY the path (for $(...) capture)
#
# WHY: CLAUDE.md requires a reviewer to work on a COPY (the tree itself is
# read-only during review), and requires a gate-widening to be prototyped on a
# throwaway copy. Those copies were being made by hand with `cp -r ... /tmp/`,
# which is what actually filled the 7.5 GB tmpfs — 15 of them, 2.3 GB, up to
# three days old. teeth.sh was never the leak; it has always had an EXIT trap.
# So the HAND-MADE copy is the one that needed a command, and this is it:
# right volume, space checked up front, uniquely named, no clobbering.
#
# The copy is YOURS to delete — this script installs no trap, because the
# whole point is a copy that outlives the command that made it. Delete it when
# your slice ends, or let `tools/scratch_gc.sh` reclaim it by age.
set -eu

purpose=review
quiet=0
while getopts p:q opt; do
    case $opt in
    p) purpose=$OPTARG ;;
    q) quiet=1 ;;
    *) exit 2 ;;
    esac
done
case $purpose in
'' | *[!a-zA-Z0-9_-]*)
    echo "scratch_copy: -p label must be alphanumeric/_/- (got '$purpose')" >&2
    exit 2
    ;;
esac

root=$(git rev-parse --show-toplevel)
cd "$root"

. "$root/tools/scratch_root.sh"
velo_scratch_require_space

copy=$(mktemp -d "$VELO_SCRATCH/velo_${purpose}_XXXXXX")
# A copy that fails half way is removed: no caller ever learns its path.
trap 'rm -rf "$copy"' EXIT

# Copy the WORKING TREE (tracked + modified + untracked sources) — that is
# what a review is about. The build dir is EXCLUDED by construction (it is
# gitignored, so ls-files never lists it): its CMake paths are baked to the
# original tree, and a copied build/ has produced a false "no teeth" reading
# before. Configure a fresh one inside the copy instead.
git ls-files --cached --others --exclude-standard -z |
    rsync -a --files-from=- --from0 . "$copy/"

# The copy's git state must be ITS OWN. A plain clone's .git is a directory
# and copies whole. A worktree's or a submodule's .git is a FILE naming a git
# dir the source owns: copied, it would hand the copy the source's own index,
# HEAD and refs, so `git checkout <rev> -- f` in the copy (teeth_run's revert)
# would rewrite the SOURCE's index. Such a copy gets a repo of its own, in the
# source's object and ref formats, with the source's config (less the keys
# that place a work tree: core.worktree, core.bare), refs, HEAD and index. It
# borrows the objects through an alternate, so it is valid only while the
# source repo keeps them. Per-worktree state (config.worktree, refs/bisect,
# sparse-checkout) is not carried.
if [ -d .git ]; then
    cp -r .git "$copy/.git"
else
    common=$(git rev-parse --path-format=absolute --git-common-dir)
    git init -q --object-format="$(git rev-parse --show-object-format)" \
        --ref-format="$(git rev-parse --show-ref-format)" "$copy"
    cp "$common/config" "$copy/.git/config"
    git config --file "$copy/.git/config" --unset-all core.worktree || :
    git config --file "$copy/.git/config" core.bare false
    printf '%s\n' "$common/objects" >"$copy/.git/objects/info/alternates"
    git -C "$copy" fetch -q --no-tags --no-write-fetch-head --update-head-ok \
        "$root" '+refs/heads/*:refs/heads/*' '+refs/remotes/*:refs/remotes/*' \
        '+refs/tags/*:refs/tags/*'
    if branch=$(git symbolic-ref -q HEAD); then
        git -C "$copy" symbolic-ref HEAD "$branch"
    else
        git -C "$copy" update-ref --no-deref HEAD "$(git rev-parse HEAD)"
    fi
    index=$(git rev-parse --path-format=absolute --git-path index)
    if [ -f "$index" ]; then
        cp "$index" "$copy/.git/index"
    fi
fi
trap - EXIT

if [ "$quiet" -eq 1 ]; then
    echo "$copy"
else
    echo "scratch_copy: $copy"
    echo "scratch_copy: build there with:"
    echo "    cmake -S $copy -B $copy/build -DCMAKE_BUILD_TYPE=Debug"
    echo "scratch_copy: delete it when done (or run tools/scratch_gc.sh)"
fi
