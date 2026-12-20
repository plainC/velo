#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE NO-libffi BUILD GATE (gitea #1469). Every other ladder configuration
# (Linux, Mac, mingw, wine) has libffi, so nothing else compiles the branch
# VELO_LANG_HAVE_FFI leaves out: a symbol defined only under it links
# everywhere and fails on a host without libffi. This gate configures build-noffi/ with -DVELO_EXTERN=OFF,
# builds it through tools/capped_build.sh and runs the extern-touching unit
# tests there, so such a symbol is caught on Linux.
#
# Self-bootstrapping (no 77 skip): a gate that skipped without a hand-made
# build-noffi/ would gate nothing. The configure repeats every run (a -D
# always overwrites the cache; a warm re-run is seconds). Override the dir
# with VELO_NOFFI_BUILD.
set -eu

root=$(dirname "$0")/..
dir=${VELO_NOFFI_BUILD:-"$root/build-noffi"}

cmake -S "$root" -B "$dir" -DCMAKE_BUILD_TYPE=Debug -DVELO_EXTERN=OFF

# The configure must really have dropped libffi: a cache that still says
# VELO_HAVE_FFI=1 would certify the branch this gate exists to build.
if ! grep -q '^VELO_HAVE_FFI:INTERNAL=0$' "$dir/CMakeCache.txt" 2>/dev/null; then
    echo "noffi_build: $dir still has libffi (VELO_HAVE_FFI is not 0)" >&2
    exit 1
fi

sh "$root/tools/capped_build.sh" "$dir" "${VELO_NOFFI_BUILD_J:-}"

# CLOCK OUTSIDE THE SCOPE, MemorySwapMax=0 (CLAUDE.md memory caps).
. "$(dirname "$0")/memcap.sh"
# Whole families, shards included (a family that gains a shard is covered
# without an edit here). A case whose oracle needs a working @extern guards
# itself with VELO_LANG_HAVE_FFI and skips.
tests='^(test_lang_vm|test_lang_vm_noreturn_retain|test_lang_parity|test_lang_loader|test_lang_debug|test_lang_extern_abi|test_lang_typecheck_extern_export|test_extern_tier|test_extern_pool|test_lang_codegen_(set_algebra|extern_abi|entry_extern_eval|extern_runs|sums_generators|gen_trace|bytes_async_tls|sync_calls_http|subprocess)(_[0-9]+of[0-9]+)?)$'
if velo_memcap_have_scope; then
    exec timeout "${VELO_NOFFI_TEST_SECS:-1800}" systemd-run --user --scope \
        --quiet -p MemoryMax=8G -p MemorySwapMax=0 -p OOMPolicy=continue -- \
        ctest --test-dir "$dir" -R "$tests" --no-tests=error --output-on-failure -j2
fi
exec timeout "${VELO_NOFFI_TEST_SECS:-1800}" \
    ctest --test-dir "$dir" -R "$tests" --no-tests=error --output-on-failure -j2
