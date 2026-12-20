#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE ONE WRITER of build-ubsan/ during a test run — tools/asan_rebuild.sh's
# twin for the UndefinedBehaviorSanitizer tree (DEC-548-5). The ctest FIXTURE
# ubsan_build (FIXTURES_SETUP velo_ubsan_build) runs it strictly BEFORE
# codegen_parity_ubsan, so that gate links and runs a FRESH instrumented
# tree (a stale instrumented binary certifies old code: the recorded
# stale-binary trap) and is itself read-only.
#
# No build-ubsan/ exits 77 — a visible SKIP, like the gate's own; exit 0
# here would be a case that cannot fail in this configuration reporting
# success. A dir that EXISTS but was configured without the sanitizer flag
# fails LOUDLY (1): present-but-wrong is a misconfiguration, not an absence,
# and uninstrumented binaries certified as "UBSan clean" would be the exact
# silent pass this tier exists to close (the same distinction
# tools/asan_rebuild.sh and tools/tsan_build.sh make).
#
# THE BUILD STAMP, as the asan twin's (one copy: tools/build_stamp.sh): a
# rebuild records the tree it built in $ubsan/.velo-ubsan-tree;
# `ubsan_rebuild.sh --check` exits 1 for a missing or other-tree stamp, and
# tools/parity-ubsan.sh asks the same before it links the libs.
#
# Root resolution: dirname-relative, like the asan twin's.
set -eu

check=0
if [ "${1:-}" = "--check" ]; then
    check=1
fi
root=$(dirname "$0")/..
ubsan=${VELO_UBSAN_BUILD:-"$root/build-ubsan"}

if [ ! -f "$ubsan/CTestTestfile.cmake" ]; then
    echo "ubsan_rebuild: no instrumented build at $ubsan — nothing to do" \
        "(the gate will skip visibly)"
    exit 77
fi

if ! grep -q 'fsanitize=undefined' "$ubsan/CMakeCache.txt" 2>/dev/null; then
    echo "ubsan_rebuild: $ubsan is not a UBSan configure (no" \
        "-fsanitize=undefined in its CMakeCache) — re-bootstrap per" \
        "docs/dev/teeth-and-parity.md's build-ubsan recipe"
    exit 1
fi

if [ "$check" = "1" ]; then
    exec sh "$root/tools/build_stamp.sh" check ubsan
fi

key=$(sh "$root/tools/build_stamp.sh" key ubsan)
sh "$root/tools/build_stamp.sh" clear ubsan
sh "$root/tools/capped_build.sh" "$ubsan" "${VELO_UBSAN_BUILD_J:-}" || exit $?
sh "$root/tools/build_stamp.sh" write ubsan "$key"
