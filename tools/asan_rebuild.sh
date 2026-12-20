#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE ONE WRITER of build-asan/ during a test run. Incrementally rebuilds
# the instrumented tree — a stale instrumented binary certifies old code
# (the recorded stale-binary trap), so every consumer of build-asan/ needs
# a rebuild to have happened FIRST; this script is where it happens.
#
# Two callers, one rebuild:
#   - the ctest FIXTURE asan_build (FIXTURES_SETUP velo_asan_build): runs
#     strictly BEFORE the three ASan gates, which makes those gates
#     READ-ONLY, so no RESOURCE_LOCK is needed against a parity gate linking
#     mid-write;
#   - tools/asan_runtime_tier.sh when run BY HAND (its ladder registration
#     sets VELO_ASAN_NO_REBUILD=1 because the fixture already ran) — a
#     hand-run tool must stay self-sufficient or it certifies stale bits.
#
# No build-asan/ exits 77 — a visible SKIP, like the three gates' own
# (asan_build carries SKIP_RETURN_CODE 77; measured: a skipped SETUP still
# lets its requirers run, and each then reports its own 77). Exit 0 here
# would be a case that cannot fail in this configuration reporting
# success. The tier's hand path never sees the 77: its own build-asan
# check runs before it calls this script.
#
# THE BUILD STAMP: a rebuild records which source tree it built
# ($asan/.velo-asan-tree, a key over the build's inputs, taken BEFORE the
# build so an edit during it reads as stale; the one copy is
# tools/build_stamp.sh, shared with ubsan_rebuild.sh). `asan_rebuild.sh
# --check` compares that key with the tree's and exits 1 when they differ or
# no stamp exists: a consumer that skips the rebuild (VELO_ASAN_NO_REBUILD=1, the
# fixture's requirers) asks it first, so an instrumented binary built from
# another tree is refused, never run.
#
# Root resolution: dirname-relative, like the tier's — the parity readers
# resolve via `git rev-parse --show-toplevel`, so "the fixture rebuilt the
# dir this gate links against" holds while CMAKE_SOURCE_DIR is the git
# toplevel (true for this repo's layout).
set -eu

check=0
if [ "${1:-}" = "--check" ]; then
    check=1
fi
root=$(dirname "$0")/..
asan=${VELO_ASAN_BUILD:-"$root/build-asan"}

if [ ! -f "$asan/CTestTestfile.cmake" ]; then
    echo "asan_rebuild: no instrumented build at $asan — nothing to do" \
         "(the gates will skip visibly)"
    exit 77
fi

# A dir that EXISTS but was configured without the sanitizer flags would
# certify uninstrumented binaries as "the ASan tier" — the
# present-but-wrong-config hole tools/tsan_build.sh closed for its gate
# (a Debug build-tsan compiled the replanted rot clean and exited 0).
# Here the consumers at least EXECUTE the binaries, so a wrong config
# surfaces as leaks nobody reports rather than a hard red — worse, not
# better. Loud failure (1), not 77: present-but-wrong is a
# misconfiguration, not an absence. The probe is the flag, not the build
# type: the documented bootstrap uses Debug + explicit -fsanitize flags.
if ! grep -q 'fsanitize=address' "$asan/CMakeCache.txt" 2>/dev/null; then
    echo "asan_rebuild: $asan is not an ASan configure (no" \
         "-fsanitize=address in its CMakeCache) — re-bootstrap per" \
         "CLAUDE.md's build-asan recipe"
    exit 1
fi

if [ "$check" = "1" ]; then
    exec sh "$root/tools/build_stamp.sh" check asan
fi

key=$(sh "$root/tools/build_stamp.sh" key asan)
sh "$root/tools/build_stamp.sh" clear asan
sh "$root/tools/capped_build.sh" "$asan" "${VELO_ASAN_BUILD_J:-}" || exit $?
sh "$root/tools/build_stamp.sh" write asan "$key"
