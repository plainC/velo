#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE CROSS-COMPILE GATE (queue W-XBUILD). The MinGW cross build is in NO
# ladder, and it ROTTED exactly as the SanitizeThread build did before
# tsan_build existed: test_lang_codegen's #endif /* !_WIN32 */ drifted
# above ~200 lines of later-appended test functions, each referencing
# POSIX-only helpers that do not exist on Windows — undefined
# assert_codegen refs at link, unnoticed for 31 COMMITS / TWO DAYS
# because nothing built the cross target (introduced by 8427955
# 2026-08-19, found 2026-08-21 by the pq module's review — an unbuilt
# target rots in DAYS, which is the stronger argument for this gate).
# COMPILATION is what this gates; RUNNING the
# Windows binaries stays the by-hand wine recipe in CLAUDE.md (the unit
# suite under wine, the system suite against velo.exe from drive_c).
#
# Incremental like tools/tsan_build.sh: a warm no-op build is seconds; a
# missing build-win/ is a VISIBLE 77 skip (an exit 0 there would be a
# case that cannot fail reporting success — the bench-rung lesson).
# Bootstrap once per clone (needs gcc-mingw-w64-x86-64):
#     cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake \
#           -DCMAKE_BUILD_TYPE=Debug
set -eu

root=$(dirname "$0")/..
win=${VELO_WIN_BUILD:-"$root/build-win"}

if [ ! -f "$win/CTestTestfile.cmake" ]; then
    echo "win_build: no MinGW cross build at $win — skipping visibly" \
         "(bootstrap: cmake -B build-win" \
         "-DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake" \
         "-DCMAKE_BUILD_TYPE=Debug; needs gcc-mingw-w64-x86-64)"
    exit 77
fi

# Present-but-wrong is a misconfiguration, not an absence (the tsan_build
# lesson, review-measured there: a native dir compiled the rot clean and
# the gate gated nothing). The cache pins the CROSS toolchain — ANCHORED
# (a cache help comment can never match) and satisfied by any of four
# cross-specific spellings, because a toolchain-file compiler is not
# itself cached as bare CMAKE_C_COMPILER (measured: the strict spelling
# failed on a genuine cross dir) and the gcc-flavoured _AR/_RANLIB rows
# alone would loudly reject an llvm-mingw dir that is already correct
# (review) — CMAKE_AR and CMAKE_TOOLCHAIN_FILE cover that flavour.
if ! grep -qE '^CMAKE_(C_COMPILER[A-Z_]*|AR|LINKER|TOOLCHAIN_FILE):[^=]*=.*mingw' \
        "$win/CMakeCache.txt" 2>/dev/null; then
    echo "win_build: $win is not a MinGW cross configure —" \
         "re-bootstrap: cmake -B build-win" \
         "-DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake" \
         "-DCMAKE_BUILD_TYPE=Debug"
    exit 1
fi

# gitea #245: force VELO_BUILD_BENCH=ON on every run, even on a clone whose
# build-win/ predates this, so bench/ compiles for Windows on every ladder.
# It is the only rung that would have caught #245's two cross-build bugs
# (bench_ptrie.c's unconditional <sys/resource.h>; bench_lang_eval.c's raw
# clock_gettime dragging libwinpthread-1.dll into the .exe at run time,
# which velo.exe itself does not need) before they shipped. A command-line
# -D always overwrites the cached value regardless of option()'s set-once
# semantics, so repeating this every run is safe and idempotent; CMake's own
# dependency check then skips regenerating anything that did not change.
# MEASURED on a warm build-win/: the reconfigure this adds is well under a
# second, and the first build after it additionally compiles bench/'s three
# binaries (compile-only, the same posture as the rest of this gate) — see
# the ctest `win_build` case for the measured total.
cmake -S "$root" -B "$win" -DVELO_BUILD_BENCH=ON

exec sh "$root/tools/capped_build.sh" "$win" "${VELO_WIN_BUILD_J:-}"
