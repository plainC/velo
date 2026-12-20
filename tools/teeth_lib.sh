# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# The teeth-check COPY/REVERT machinery — SOURCE this, do not execute it.
#
#     . "$root/tools/teeth_lib.sh"
#     copy=$(velo_teeth_copy teeth)
#     velo_teeth_revert_would_noop HEAD src/velo/lang/codegen.c || \
#         velo_teeth_revert "$copy" HEAD src/velo/lang/codegen.c
#
# ONE copy of the rule, sourced by both tools/teeth.sh (the original verdict
# tool) and tools/teeth_run.sh (the caged runner). Two spellings of "make a
# copy and revert files in it" would drift, and the drift is expensive in a
# specific way: this machinery decides WHAT the teeth-check actually tested,
# so a divergence produces a confident wrong answer rather than an error.
#
# The copy itself is delegated to tools/scratch_copy.sh — right volume,
# space-checked, uniquely named, build dir excluded by construction. See
# tools/scratch_root.sh for why a repo copy must never land on /tmp.
#
# <treeish> IS A CALLER-SUPPLIED PARAMETER, NOT ALWAYS "HEAD" — gitea #318.
# Both callers default to HEAD (`--from` is how each exposes an override),
# because the natural case a slice's own teeth-check runs against is "the fix
# I just committed", and HEAD is then the wrong target: the fix is already
# there, so a HEAD-revert is a no-op that builds an un-neutered binary and
# reports a confident-looking but meaningless "no teeth". `--from <a commit
# before the fix>` is how a teeth-check run AFTER the fix landed proves
# anything at all.

# velo_teeth_copy [label] -> prints the copy path
#
# NOTE: no trap. The caller owns the copy, because the two callers want
# opposite things — teeth.sh removes it when the verdict is in, teeth_run.sh
# can be told to keep it for a follow-up run.
velo_teeth_copy() {
    "$(git rev-parse --show-toplevel)/tools/scratch_copy.sh" \
        -p "${1:-teeth}" -q
}

# velo_teeth_revert <copy> <treeish> <path>... — revert each path to
# <treeish> *inside the copy*, removing paths that did not exist yet at
# <treeish> (whether that is a file new in the worktree relative to HEAD, or
# one that simply postdates an older commit passed via --from). Prints one
# line per path: what a teeth-check tested is the single most important
# thing to be able to read back out of its log.
#
# The real tree is never stashed, checked out, or modified. In-tree
# stash/restore during verification is this project's costliest recorded
# failure class (CLAUDE.md, "A reviewer must not modify the working tree" —
# the same applies to an author's teeth-check).
velo_teeth_revert() {
    _tl_copy=$1
    _tl_treeish=$2
    shift 2
    for _tl_f in "$@"; do
        if git cat-file -e "$_tl_treeish:$_tl_f" 2>/dev/null; then
            git -C "$_tl_copy" checkout "$_tl_treeish" -- "$_tl_f" || return 1
            echo "teeth: reverted to $_tl_treeish in copy: $_tl_f"
        else
            rm -f "$_tl_copy/$_tl_f" || return 1
            echo "teeth: removed (absent at $_tl_treeish) in copy: $_tl_f"
        fi
    done
}

# velo_teeth_revert_would_noop <treeish> <path>... — true (0) iff reverting
# every named path to <treeish> would change NOTHING relative to the AMBIENT
# WORKTREE (the real files in the current directory, of which
# velo_teeth_revert's copy is only a snapshot — so this needs no copy of its
# own and can be checked before one is made). gitea #318: a HEAD-revert of a
# file whose fix is already committed is exactly this — every named file
# already matches HEAD, so the "revert" changes nothing, the build produces
# a perfectly ordinary (never neutered) binary, and a run against it reports
# a confident but meaningless verdict either way. The caller is expected to
# refuse loudly on true rather than proceed.
#
# A path absent from <treeish> counts as unchanged only if it is ALSO absent
# from the worktree (both sides agree there is nothing there); present in one
# but not the other is a real difference the revert would enact.
#
# A DIRECTORY path always reads as "not a no-op" (safe, never a false
# no-op): `git cat-file -e` succeeds for a tree object same as a blob, but
# `[ -f "$_tn_f" ]` is false for a directory, so the branch falls through to
# "changed" and lets the real revert proceed. This function's practical
# scope is file paths; a directory argument is not compared for equality.
velo_teeth_revert_would_noop() {
    _tn_treeish=$1
    shift
    for _tn_f in "$@"; do
        if git cat-file -e "$_tn_treeish:$_tn_f" 2>/dev/null; then
            [ -f "$_tn_f" ] || return 1
            git show "$_tn_treeish:$_tn_f" 2>/dev/null | cmp -s - "$_tn_f" ||
                return 1
        else
            [ ! -e "$_tn_f" ] || return 1
        fi
    done
    return 0
}
