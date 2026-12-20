#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE LINK-LINE QUOTING PIN (ctest `link_path_space`, gitea #2353): the
# harnesses that link a generated unit paste a CMake-built library list into
# a shell (or cmd.exe) line, so each path in it is quoted
# (cmake/velo_quoted_args.cmake). This configures tests/fixtures/link_space
# into a build directory whose path holds a space, builds an archive there
# and links a program against it through the quoted list, in the shape of
# the codegen harness's link line: the compiler is reached through a path
# with a space too (a link to the main build's), and the program is run with
# an argument holding a space, as the harness passes a fixture directory.
# It pins the helper and that shape, not each variable built with it (a
# whole tree under a spaced path costs too much for the ladder).
#
# Usage: check_link_path_space.sh <repo-root> <work-dir> [<generator> <cc>]
#   (the main build's CMake generator and C compiler, so the definition takes
#   the same escaping path as the harness's)
# Exit: 0 linked and ran; 1 the configure, the build, the link or the run
# failed; 2 unusable input; 77 no cmake.
set -u
root=${1:?usage: check_link_path_space.sh <repo-root> <work-dir>}
work=${2:?missing work dir}
gen=${3:-}
cc=${4:-}
. "$root/tools/memcap.sh"
command -v cmake >/dev/null 2>&1 || {
    echo "link_path_space: no cmake (skip)"
    exit 77
}
dir="$work/link path space"
rm -rf "$dir"
mkdir -p "$dir/cc dir" || exit 2
real_cc=${cc:-$(command -v cc)}
[ -n "$real_cc" ] && [ -x "$real_cc" ] || {
    echo "link_path_space: no C compiler"
    exit 2
}
ln -s "$real_cc" "$dir/cc dir/cc" || exit 2
log="$work/link_path_space.log"
if ! cmake -S "$root/tests/fixtures/link_space" -B "$dir" \
    ${gen:+-G "$gen"} -DCMAKE_C_COMPILER="$dir/cc dir/cc" \
    -DVELO_SOURCE_DIR="$root" >"$log" 2>&1; then
    cat "$log"
    echo "link_path_space: FAIL: the fixture did not configure"
    exit 1
fi
if ! cmake --build "$dir" -j 2 >>"$log" 2>&1; then
    cat "$log"
    echo "link_path_space: FAIL: the fixture did not build"
    exit 1
fi
out=$(velo_memcap_capture --merge timeout 120 "$dir/link_driver")
rc=$?
printf '%s\n' "$out"
if [ "$rc" -ne 0 ] || ! printf '%s\n' "$out" | grep -qx 'probe 42'; then
    echo "link_path_space: FAIL: a spaced compiler, archive or argument" \
        "broke the link or the run (status $rc)"
    exit 1
fi
echo "link_path_space: ok"
