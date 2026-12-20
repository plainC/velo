#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The gate `sodium_upstream` on Linux and macOS, and `sodium_upstream_win`
# (the MinGW cross build under wine): runs tools/sodium_upstream.cmake, which
# fetches the pinned libsodium release, holds the vendored files to it and
# runs upstream's tests against the archive the build made
# (docs/sodium-design.md section 9). MSVC runs the .cmake script directly.
#
#   sodium_upstream.sh <build-dir>          the build's own compiler
#   sodium_upstream.sh --win <build-win>    MinGW, the tests under wine64
#
# The whole run is caged (tools/memcap.sh: 4 GiB, 1800 s): upstream's tests
# run against our configuration, which is what is under test. The release
# is cached in $VELO_SCRATCH/sodium-upstream; each run builds in its own
# directory (under the wine prefix's drive_c for --win), removed after.
# Exit: 0 every test passed; 1 a failure; 2 usage; 77 skipped (offline, no
# cmake, or for --win no build-win archive or no wine64).
set -u

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

win=0
if [ "${1:-}" = --win ]; then
    win=1
    shift
fi
if [ $# -ne 1 ]; then
    echo "usage: sodium_upstream.sh [--win] <build-dir>" >&2
    exit 2
fi
skip() {
    echo "sodium_upstream: SKIP: $*"
    exit 77
}
[ -d "$1" ] || {
    [ "$win" = 1 ] && skip "no build directory $1"
    echo "sodium_upstream: no build directory '$1'" >&2
    exit 2
}
build=$(cd "$1" && pwd)
lib=$build/src/libvelo_lib.a
[ -f "$lib" ] || {
    [ "$win" = 1 ] && skip "no $lib (configure and build build-win)"
    echo "sodium_upstream: FAIL: no archive $lib" >&2
    exit 1
}
command -v cmake >/dev/null 2>&1 || skip "no cmake"
cache_get() {
    sed -n "s/^$1:[A-Z]*=//p" "$build/CMakeCache.txt" | head -n 1
}

. "$here/scratch_root.sh"
. "$here/memcap.sh"
velo_memcap_require_kb 4194304 sodium_upstream
# The children are upstream's test programs, linked with the sodium members
# of libvelo_lib only: no velo binary, nothing that reserves address space.
velo_memcap_guard_none

cache=$VELO_SCRATCH/sodium-upstream
mkdir -p "$cache" || exit 1
extra=
if [ "$win" = 1 ]; then
    command -v wine64 >/dev/null 2>&1 || skip "no wine64 on PATH"
    . "$here/wine_prefix.sh"
    velo_wine_prefix "$build"
    work=$prefix/drive_c/sodium-upstream-$$
    extra="-DTOOLCHAIN=$root/cmake/mingw-w64.cmake -DEMULATOR=wine64"
else
    work=$(mktemp -d "$cache/run_XXXXXX") || exit 1
    cc=$(cache_get CMAKE_C_COMPILER)
    [ -n "$cc" ] && extra="-DC_COMPILER=$cc"
fi
trap 'rm -rf "$work"' EXIT
trap 'rm -rf "$work"; exit 130' INT
trap 'rm -rf "$work"; exit 143' TERM
gen=$(cache_get CMAKE_GENERATOR)
cfg=$(cache_get CMAKE_BUILD_TYPE)

rc=0
velo_memcap_run_capped "$cache/rc.$$" 4194304 1800 \
    "cmake -DVELO_ROOT='$root' -DVELO_LIB='$lib' -DWORK='$work' -DFETCH_DIR='$cache' -DGENERATOR='$gen' -DCONFIG='${cfg:-Debug}' $extra -P '$here/sodium_upstream.cmake'" \
    65536 >"$cache/out.$$" 2>&1 || rc=$?
rm -f "$cache/rc.$$"
out=$(tail -c 1048576 "$cache/out.$$")
rm -f "$cache/out.$$"
printf '%s\n' "$out" | grep '^sodium_upstream: \|CMake Error' | head -n 80
case $out in
*"sodium_upstream: SKIP"*) exit 77 ;;
esac
if [ "$rc" -ne 0 ]; then
    echo "sodium_upstream: FAIL: exit $rc ($(velo_memcap_outcome "$rc"))"
    exit 1
fi
exit 0
