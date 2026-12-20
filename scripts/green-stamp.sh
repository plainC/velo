#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The GREEN-TREE STAMP: one definition of "these exact bits, checked by these
# exact tools, in this build tree".
#
# tools/verify.sh writes it when the whole ladder passes; .githooks/pre-commit
# recomputes it and, on a match, SKIPS the rungs verify.sh already proved
# (build, ctest, clang-tidy) — saying so loudly. Both sides call THIS script, so
# the writer and the reader cannot drift apart; that is the whole reason it is a
# file rather than two inlined pipelines.
#
#     scripts/green-stamp.sh [--docs-only] [build-dir]   prints the stamp
#     scripts/green-stamp.sh --tree [build-dir]          prints the tree part
#
# --tree prints `files=... modes=... tools=...`, exactly the stamp's fields
# but the build tree's cache (the stamp less `velo-green-stamp/3 ` and
# ` cache=...`): what a remote lane ladder (tools/remote_ladder.sh, gitea
# #1818) binds its verdict to, since the box's own build tree differs.
#
# --docs-only appends ` docs-only-head=<HEAD commit>`: the stamp of the DOCS
# TIER (gitea #1253), which proved the doc gates and nothing about the code. It
# certifies only a commit on top of THAT head, whose diff is then docs alone;
# binding the head is what keeps a later code diff with the same bits (a
# `git reset --soft` past a code commit) from matching it.
#
# WHAT IT COVERS, and why each part:
#
#   - every file git would consider: tracked AND untracked-not-ignored, hashed
#     by CONTENT **and by MODE**. Content is what the compiler reads; the mode
#     matters because tests/system/system_*.cmake invoke tools/parity.sh and
#     tools/parity-asan.sh by bare path, so `chmod -x tools/parity.sh` is a real
#     ctest break — and one a content-only hash cannot see (nor can
#     `git diff --quiet`, which the hook also consults).
#     Hashing every file this way covers .clang-tidy, .clang-format,
#     CMakeLists.txt, the hook itself, verify.sh itself, and this script — all
#     tracked files, so editing any of them invalidates with no special case.
#   - the build tree's CMakeCache.txt: build type, flags, options, and the
#     resolved compiler PATH — with this clone's own absolute paths (repo root,
#     build dir) normalised to placeholders, so the stamp is PATH-INDEPENDENT:
#     identical content configured identically stamps the same in any clone
#     (gitea #401). Paths outside the tree stay verbatim.
#   - the toolchain's own versions: the compiler CMake actually configured (not
#     whatever `cc` happens to be), clang-format, and the clang-tidy-diff
#     spelling the hook resolves — the hook skips tidy when that tool is
#     missing, so gaining or losing it must invalidate.
#
# WHAT IT DELIBERATELY DOES NOT COVER: anything outside the repo and the build
# tree (system headers, an installed libffi). A stamp cannot be total; it is a
# strong statement about the inputs a commit can reasonably be held to, and the
# hook still runs the cheap rungs (format, header weight, mangle joint)
# unconditionally on top of it.
#
# ERRING TOWARD INVALIDATION — and the shape of the bug that taught it. This
# script used to end each hash in a PIPELINE. POSIX sh has no `pipefail`, so a
# pipeline's status is its LAST command's: when a stage failed, `sha256sum` read
# empty stdin and the hash became e3b0c442… — the SHA-256 of the empty string,
# **identical for every tree** — and the script still exited 0. A stamp like
# that MATCHES FOREVER, so the hook would skip build, ctest and tidy on every
# commit, silently and permanently. That is far worse than the failure it was
# meant to be. Several of the tools below are GNU-only (`sort -z`, `sha256sum`),
# so this is not hypothetical on a BSD or macOS box.
#
# The fix is structural rather than vigilant: capture each stage's status
# explicitly, refuse an empty file list, and embed the file COUNT in the stamp
# so a collapsed hash reads `files=0:e3b0…` and cannot equal a real
# `files=590:…`. Any failure here prints nothing, exits non-zero, and both
# callers treat that as "run the full ladder".
set -eu
# One byte order for every sort below: a remote box with another locale
# (C.UTF-8 against en_US.UTF-8 orders dotfiles apart) must hash the same
# tree the same.
LC_ALL=C
export LC_ALL

docs_only=0
tree_only=0
if [ "${1:-}" = "--docs-only" ]; then
    docs_only=1
    shift
elif [ "${1:-}" = "--tree" ]; then
    tree_only=1
    shift
fi
build=${1:-build}
root=$(git rev-parse --show-toplevel)
cd "$root"

# Content of every file git would consider. `--others --exclude-standard` so a
# NEW source file (untracked until `git add`) counts: the stdlib is
# glob-embedded, so an unstaged .velo really does change the build. Sorted for a
# stable order regardless of git's listing order. A symlink is hashed by
# the text it holds, never followed: a link to a directory cannot be read as
# a file, and what a link points at is a file of its own in this list or
# outside the repo.
files=$(git ls-files -z --cached --others --exclude-standard | sort -z |
    xargs -0 sh -c 'n=$#
        while [ "$n" -gt 0 ]; do
            f=$1
            shift
            n=$((n - 1))
            if [ -L "$f" ]; then
                t=$(readlink "$f") || exit 1
                printf "link:%s  %s\n" "$t" "$f"
            else
                set -- "$@" "$f"
            fi
        done
        [ "$#" -eq 0 ] || sha256sum "$@"' sh) || exit 1
# An empty list (a failed `git ls-files` or `sort`, hidden by the pipeline)
# would hash the same for every tree.
[ -n "$files" ] || exit 1
count=$(printf '%s\n' "$files" | wc -l | tr -d ' ')
[ "${count:-0}" -gt 0 ] || exit 1
content_hash=$(printf '%s\n' "$files" | sha256sum | cut -d' ' -f1) || exit 1

# WORKTREE permission bits for the same file list. This is what makes a chmod
# visible — and it reads the WORKTREE, not the index, for two reasons: the
# worktree bit is the one the test suite actually executes, and an index-based
# hash would change when you `git add`, so the ordinary flow (verify.sh, then
# stage, then commit) would never match its own stamp. Staging must be
# invariant here; only the bits themselves may move it.
# GNU stat takes -c, BSD (macOS) stat -f; the probe picks one, and the listing
# is captured before it is hashed, so a failed stat fails the script rather
# than hashing empty input.
modes=$(git ls-files -z --cached --others --exclude-standard | sort -z |
    if stat -c %a / >/dev/null 2>&1; then
        xargs -0 stat -c '%a %n'
    else
        xargs -0 stat -f '%Lp %N'
    fi) || exit 1
[ -n "$modes" ] || exit 1
modes_hash=$(printf '%s\n' "$modes" | sha256sum | cut -d' ' -f1) || exit 1
[ -n "$modes_hash" ] || exit 1

# The cache text with THIS clone's absolute paths replaced by placeholders, so
# the same bits configured the same way hash the same in any directory (gitea
# #401: a lane clone's green stamp must certify the identical tree on master).
# ONLY the two path prefixes this tree owns are rewritten — the build dir
# (CMakeCache.txt records its own, which need not live under the root) and the
# repo root. Every option, build type, flag and the compiler/tool paths OUTSIDE
# the tree (/usr/bin/cc, ...) are kept verbatim, so a changed compiler or
# option still moves the hash. The caller captures this function's output in a
# variable BEFORE hashing it (no pipeline: POSIX sh has no pipefail, and a
# failed sed would otherwise hash to the empty-string constant), so a failure
# here exits non-zero. A symlinked checkout path is not normalised (git
# resolves the root, CMake records the path as given): that fails toward
# invalidation, the safe direction - do not loosen it.
cache_normalised() {
    cache_dir=$(sed -n 's/^CMAKE_CACHEFILE_DIR:[A-Z]*=//p' \
        "$build/CMakeCache.txt") || return 1
    cache_dir=$(printf '%s\n' "$cache_dir" | head -1)
    esc_root=$(printf '%s' "$root" | sed 's/[][\.*^$|/]/\\&/g')
    # The cache spells the root as CMake was given it: through a symlink
    # (macOS's /var -> /private/var) that is not git's physical toplevel.
    home=$(sed -n 's/^CMAKE_HOME_DIRECTORY:[A-Z]*=//p' "$build/CMakeCache.txt" |
        head -1)
    esc_home=$(printf '%s' "${home:-$root}" | sed 's/[][\.*^$|/]/\\&/g')
    if [ -n "$cache_dir" ]; then
        esc_dir=$(printf '%s' "$cache_dir" | sed 's/[][\.*^$|/]/\\&/g')
        sed -e "s|$esc_dir|@VELO_BUILD@|g" -e "s|$esc_root|@VELO_ROOT@|g" \
            -e "s|$esc_home|@VELO_ROOT@|g" "$build/CMakeCache.txt"
    else
        sed -e "s|$esc_root|@VELO_ROOT@|g" -e "s|$esc_home|@VELO_ROOT@|g" \
            "$build/CMakeCache.txt"
    fi
}

cache_hash="none"
if [ -f "$build/CMakeCache.txt" ]; then
    norm=$(cache_normalised) || exit 1
    [ -n "$norm" ] || exit 1
    cache_hash=$(printf '%s\n' "$norm" | sha256sum | cut -d' ' -f1) || exit 1
fi

# The COMPILER CMAKE CONFIGURED, not whichever `cc` is first on PATH — on a
# clang-configured tree a clang upgrade would otherwise change neither this nor
# the cache hash.
cc_path=""
if [ -f "$build/CMakeCache.txt" ]; then
    cc_path=$(sed -n 's/^CMAKE_C_COMPILER:[A-Z]*=//p' "$build/CMakeCache.txt" |
        head -1)
fi
[ -n "$cc_path" ] || cc_path=cc

# The clang-tidy-diff spelling the HOOK resolves, by the hook's own search
# order: the two must agree about whether tidy is available at all.
tidy_diff="none"
for c in clang-tidy-diff clang-tidy-diff.py \
    $(ls /usr/bin/clang-tidy-diff-*.py 2>/dev/null | sort -rV); do
    if command -v "$c" >/dev/null 2>&1; then
        tidy_diff=$c
        break
    fi
done

tools=$( {
    "$cc_path" --version 2>/dev/null || echo "no-cc"
    clang-format --version 2>/dev/null || echo "no-clang-format"
    printf 'tidy-diff=%s\n' "$tidy_diff"
    [ "$tidy_diff" = "none" ] || "$tidy_diff" --help 2>/dev/null | head -1 ||
        true
} ) || exit 1
tools_hash=$(printf '%s\n' "$tools" | sha256sum | cut -d' ' -f1) || exit 1

if [ "$tree_only" = "1" ]; then
    printf 'files=%s:%s modes=%s tools=%s\n' "$count" "$content_hash" \
        "$modes_hash" "$tools_hash"
    exit 0
fi

docs_head=""
if [ "$docs_only" = "1" ]; then
    head=$(git rev-parse --verify -q HEAD) || exit 1
    docs_head=" docs-only-head=$head"
fi
printf 'velo-green-stamp/3 files=%s:%s modes=%s cache=%s tools=%s%s\n' \
    "$count" "$content_hash" "$modes_hash" "$cache_hash" "$tools_hash" \
    "$docs_head"
