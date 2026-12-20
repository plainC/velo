#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE ONE COPY of the sanitizer build stamp: which source tree an instrumented
# build dir (build-asan/, build-ubsan/) was built from. A stale instrumented
# binary certifies old code (the recorded stale-binary trap), so the writer
# stamps the tree it built and every reader that does not rebuild first asks
# whether the stamp still names this tree.
#
#   build_stamp.sh key   <asan|ubsan>        print this tree's key
#   build_stamp.sh write <asan|ubsan> <key>  record <key> in the build dir
#   build_stamp.sh clear <asan|ubsan>        drop the stamp (a rebuild begins)
#   build_stamp.sh check <asan|ubsan>        0 fresh; 1 REFUSED (missing or
#                                            other-tree stamp, message on
#                                            stderr naming the rebuild
#                                            command); 77 no cmake build dir
#                                            there (nothing a stamp describes)
#
# Writers: tools/asan_rebuild.sh, tools/ubsan_rebuild.sh (key taken BEFORE the
# build, so an edit during it reads as stale; a failed build leaves no stamp).
# Readers: tools/parity-asan.sh, parity-ubsan.sh, small_stack_asan.sh,
# cuda_gate.sh, memory_report.sh, asan_runtime_tier.sh (VELO_ASAN_NO_REBUILD).
# The build dir is $VELO_ASAN_BUILD / $VELO_UBSAN_BUILD, else <repo>/build-<san>.
#
# The key: HEAD's entries for the build's input paths, the tracked diff
# against HEAD (staged and unstaged) and the untracked files where sources
# live, hashed by git itself (no sha256sum on macOS). Outside a git checkout
# there is no key to compare, so every tree reads as the same. The inputs
# outside the source dirs are files CMake reads into a build (the embedded
# templates and agent guide, the generated-C flags the test binaries carry,
# the prelude token generator).
set -eu

root=$(dirname "$0")/..
mode=${1:-}
san=${2:-}
case $san in
asan)
    dir=${VELO_ASAN_BUILD:-"$root/build-asan"}
    ;;
ubsan)
    dir=${VELO_UBSAN_BUILD:-"$root/build-ubsan"}
    ;;
*)
    echo "build_stamp: usage: build_stamp.sh key|check|write|clear asan|ubsan" \
        "[<key>]" >&2
    exit 2
    ;;
esac
stamp=$dir/.velo-$san-tree

inputs="src include modules cmake bench tests templates CMakeLists.txt
CMakeMacros.cmake docs/velo-for-agents.md tools/codegen_parity.cflags
tools/codegen_parity_msvc.cflags tools/prelude_tokens_gen.c"
tree_key() {
    (
        cd "$root" || exit 1
        top=$(git rev-parse --show-toplevel 2>/dev/null) || {
            echo no-git
            exit 0
        }
        cd "$top" || exit 1
        {
            git ls-tree HEAD -- $inputs 2>/dev/null || echo no-head
            git --no-optional-locks -c core.quotepath=off diff --no-color \
                --no-ext-diff --no-textconv --binary HEAD -- $inputs \
                2>/dev/null || echo no-diff
            git --no-optional-locks -c core.quotepath=off ls-files -o \
                --exclude-standard -- src include modules cmake bench \
                templates tests/unit tests/integration 2>/dev/null |
                while IFS= read -r f; do
                    printf '%s\n' "$f"
                    cat -- "$f" 2>/dev/null || true
                done
        } | git hash-object --stdin
    )
}

case $mode in
key)
    tree_key
    ;;
write)
    [ -n "${3:-}" ] || {
        echo "build_stamp: write needs a key" >&2
        exit 2
    }
    printf '%s\n' "$3" >"$stamp"
    ;;
clear)
    rm -f "$stamp"
    ;;
check)
    [ -f "$dir/CTestTestfile.cmake" ] || exit 77
    want=$(tree_key)
    have=$(cat "$stamp" 2>/dev/null || true)
    if [ -z "$have" ]; then
        echo "$san: REFUSED: $dir has no build stamp, so nothing proves it" \
            "was built from this tree; run tools/${san}_rebuild.sh" >&2
        exit 1
    fi
    if [ "$have" != "$want" ]; then
        echo "$san: REFUSED: $dir is STALE: built from tree $have, this" \
            "tree is $want; run tools/${san}_rebuild.sh" >&2
        exit 1
    fi
    ;;
*)
    echo "build_stamp: usage: build_stamp.sh key|check|write|clear asan|ubsan" \
        "[<key>]" >&2
    exit 2
    ;;
esac
