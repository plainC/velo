# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# Shared scratch-root policy — SOURCE this, do not execute it.
#
#     . "$(git rev-parse --show-toplevel)/tools/scratch_root.sh"
#     velo_scratch_require_space
#     copy=$(mktemp -d "$VELO_SCRATCH/velo_teeth_XXXXXX")
#
# NOTE the failure paths here `exit`, which is right for the script callers
# (teeth.sh, verify.sh, scratch_gc.sh, scratch_copy.sh) but would kill an
# INTERACTIVE shell that sourced this by hand. At a prompt, run it in a
# subshell or just `export VELO_SCRATCH=/var/tmp/velo-scratch` yourself.
#
# WHY THIS FILE EXISTS: this project's verification workflow makes whole
# COPIES OF THE REPO, each with its own build dir — a reviewer's read-only
# copy (CLAUDE.md: "a reviewer must not modify the working tree"), teeth.sh's
# reverted copy, a gate-lifting throwaway, a neutered build to prove a test
# has teeth. Each one is 90-400 MB, and a review-heavy session makes a dozen.
#
# On this box /tmp is a **tmpfs**: those copies were being held in RAM, not on
# disk. Fifteen stale copies plus one session's scratch reached 5.6 GB of a
# 7.5 GB tmpfs and killed the session. systemd-tmpfiles ages /tmp at 10 days,
# far too slow to matter. So the copies go on DISK, and the rule lives in one
# place rather than being re-decided per script.
#
# Override with VELO_SCRATCH=<dir> for a one-off (a bigger volume, a
# ramdisk you actually want). Keep small text files — logs, diffs, a probe
# program — wherever you like; it is REPO COPIES AND BUILD DIRS that must
# never land on a tmpfs.

VELO_SCRATCH=${VELO_SCRATCH:-/var/tmp/velo-scratch}

mkdir -p "$VELO_SCRATCH" || {
    echo "scratch: cannot create $VELO_SCRATCH" >&2
    exit 1
}

# Refuse to start a copy that cannot finish. Filling the scratch volume
# mid-build is the failure this file exists to prevent, and it does not fail
# cleanly: a truncated copy or a half-written object file reads downstream as
# a COMPILE ERROR, which teeth.sh scores as "the test has teeth" and a
# reviewer reads as a real defect. Better to stop before the copy than to
# hand back a confident wrong answer. One copy+build is ~400 MB; the default
# floor is set well above that so several can coexist.
velo_scratch_require_space() {
    _need_mb=${1:-4096}
    _free_mb=$(df -Pk "$VELO_SCRATCH" 2>/dev/null | awk 'NR==2 {print int($4/1024)}')
    # -P guarantees the one-line format, and mkdir -p above guarantees the
    # path exists, so this should be unreachable. Fail OPEN (work is more
    # valuable than the guard) but SAY SO — a silent fail-open is how a guard
    # becomes a claim.
    if [ -z "$_free_mb" ]; then
        echo "scratch: could not read free space on $VELO_SCRATCH" \
            "— proceeding without the space check" >&2
        return 0
    fi
    if [ "$_free_mb" -lt "$_need_mb" ]; then
        echo "scratch: only ${_free_mb} MB free on $VELO_SCRATCH" \
            "(need ${_need_mb} MB)" >&2
        echo "scratch: prune old copies with tools/scratch_gc.sh" >&2
        exit 1
    fi
}

# Is the scratch root RAM-backed? Called unconditionally at source time
# below, so every consumer inherits it: this is the guard against the exact
# regression the whole change exists to prevent — somebody pointing
# VELO_SCRATCH back at a tmpfs. A warning nothing calls is not a guard.
velo_scratch_warn_if_tmpfs() {
    _fstype=$(df -PT "$VELO_SCRATCH" 2>/dev/null | awk 'NR==2 {print $2}')
    case $_fstype in
    tmpfs | ramfs)
        echo "scratch: WARNING $VELO_SCRATCH is $_fstype (RAM-backed)." \
            "Repo copies belong on disk — see tools/scratch_root.sh." >&2
        ;;
    esac
}

velo_scratch_warn_if_tmpfs
