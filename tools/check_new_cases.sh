#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# SMOKE-1's gate (DEC-SMOKE-1, gitea #1950, #1956): a ctest case the work
# tree registers that its base does not is NEW, and a new case must be
#   - a plain line of tools/nightly_set.txt (the nightly at birth, behind a
#     `nightly-*` row naming the code it tests), or
#   - a `# smoke: <name> <reason>` line (a regression pin of this slice), or
#   - a `# base: <name> <reason>` line (always-on by a user ruling).
# The base is tools/upstream_base.sh's ($VELO_LAND_BASE wins). Both sides are
# configured afresh from git trees (the work tree's: HEAD plus every tracked
# and untracked, not ignored, file) with the same options, so a build dir's
# own options or a stray build-*/ dir in the source tree changes neither list.
# A rename or shard of an always-on case is new by name: it keeps its place
# with a `# base: <new> <rename|shard> of <old>` line.
# Run by check_nightly_labels.sh (ctest nightly_labels); a work tree with no
# merge base, or a base that does not configure, is skipped with a note. A
# case this host's configure does not register (an optional dependency it
# lacks: CUDA, OpenCL, libpq, ...) is not seen.
#
# Usage: check_new_cases.sh <repo-root> [<nightly_set.txt>]
# Env: VELO_NEW_CASES_CMAKE_ARGS (default: Debug, VELO_BUILD_BENCH=ON).
# Exit: 0 every new case is placed (or skipped); 1 a new case is not; 2 usage.
set -eu
[ $# -ge 1 ] && [ $# -le 2 ] || {
    echo "usage: check_new_cases.sh <repo-root> [<nightly_set.txt>]" >&2
    exit 2
}
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$1
list=${2:-$root/tools/nightly_set.txt}
[ -f "$list" ] || { echo "check_new_cases: no $list" >&2; exit 1; }
cmake_args=${VELO_NEW_CASES_CMAKE_ARGS:--DCMAKE_BUILD_TYPE=Debug -DVELO_BUILD_BENCH=ON}

base=$(sh "$here/upstream_base.sh" "$root" 2>/dev/null) || {
    echo "check_new_cases: note: no merge base with the upstream: skipped"
    exit 0
}
base_tree=$(git -C "$root" rev-parse --verify -q "$base^{tree}") || {
    echo "check_new_cases: note: base $base is not a commit here: skipped"
    exit 0
}

# shellcheck source=tools/scratch_root.sh
. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_new_cases_XXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# The work tree as a git tree, through a copy of the index (its stat cache
# keeps `add -A` from hashing every file); the real index is left alone, but
# the blobs of changed and untracked files land in the object store (loose
# objects gc prunes).
idx=$(git -C "$root" rev-parse --git-path index)
case $idx in
/*) ;;
*) idx=$root/$idx ;;
esac
if [ -f "$idx" ]; then
    cp "$idx" "$tmp/index"
else
    GIT_INDEX_FILE=$tmp/index git -C "$root" read-tree HEAD
fi
GIT_INDEX_FILE=$tmp/index git -C "$root" add -A
head_tree=$(GIT_INDEX_FILE=$tmp/index git -C "$root" write-tree)
if [ "$head_tree" = "$base_tree" ]; then
    echo "check_new_cases: the work tree is its base: no new case"
    exit 0
fi

# cases <tree> <dir>: the ctest names a fresh configure of <tree> registers.
cases() {
    mkdir -p "$2/src"
    git -C "$root" archive "$1" | tar -xf - -C "$2/src"
    # shellcheck disable=SC2086 # the options are words
    cmake -S "$2/src" -B "$2/build" $cmake_args >"$2/configure.log" 2>&1 ||
        return 1
    ctest --test-dir "$2/build" -N | sed -n 's/^ *Test *#[0-9]*: //p' |
        LC_ALL=C sort -u >"$2/cases"
}
if ! cases "$base_tree" "$tmp/base"; then
    echo "check_new_cases: note: the base $base does not configure: skipped"
    exit 0
fi
if ! cases "$head_tree" "$tmp/head"; then
    echo "check_new_cases: the work tree does not configure afresh:" >&2
    tail -20 "$tmp/head/configure.log" >&2
    exit 1
fi

new=$(LC_ALL=C comm -13 "$tmp/base/cases" "$tmp/head/cases")
if [ -z "$new" ]; then
    echo "check_new_cases: no new ctest case against $base"
    exit 0
fi
listed=$(grep -vE '^[[:space:]]*(#|$)' "$list" | LC_ALL=C sort -u)
status=0
n=0
set -f
for c in $new; do
    n=$((n + 1))
    if printf '%s\n' "$listed" | grep -qxF -- "$c" ||
        grep -qE "^# (smoke|base): *$c +[^ ]" "$list"; then
        continue
    fi
    echo "check_new_cases: $c is a NEW ctest case (not at $base): list it in" \
        "tools/nightly_set.txt behind a nightly-* row of tools/ladder_paths.tsv," \
        "or, for a regression pin of this slice, a '# smoke: $c <reason>' line;" \
        "a rename or shard of an always-on case stays always-on with a" \
        "'# base: $c <rename|shard> of <old name>' line" \
        "(CLAUDE.md: a NEW test joins the nightly set at birth)" >&2
    status=1
done
[ "$status" -eq 0 ] && echo "check_new_cases: $n new ctest case(s) against $base, each placed"
exit "$status"
