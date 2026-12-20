# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# CMake toolchain file: cross-compile Velo to Windows x64 with MinGW-w64.
#
# Usage:
#   cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake \
#         -DCMAKE_BUILD_TYPE=Debug
#   cmake --build build-win
#
# Optional target libraries (OpenSSL, libffi) are built by tools/mingw_deps.sh
# into $VELO_MINGW_PREFIX (default ~/.local/x86_64-w64-mingw32; no sudo).
#
# Requires the gcc-mingw-w64-x86-64 package. The POSIX threading variant of the
# compiler (winpthreads) is needed so pthread_create/join/sched_yield/nanosleep
# resolve; on Debian/Ubuntu the default x86_64-w64-mingw32-gcc usually points at
# it via update-alternatives. If find_package(Threads) fails to locate pthreads,
# switch the compilers below to the explicit *-posix variants.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(TOOLCHAIN_PREFIX x86_64-w64-mingw32)
set(CMAKE_C_COMPILER ${TOOLCHAIN_PREFIX}-gcc)
set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PREFIX}-g++)
set(CMAKE_RC_COMPILER ${TOOLCHAIN_PREFIX}-windres)

# Target sysroot: headers and import libraries live under this prefix.
set(CMAKE_FIND_ROOT_PATH /usr/${TOOLCHAIN_PREFIX})

# User prefix from tools/mingw_deps.sh (OpenSSL, libffi); the system sysroot
# above stays the fallback. Both are find roots AND prefix paths so
# find_library / find_path / find_package see <prefix>/{lib,include}.
if(DEFINED ENV{VELO_MINGW_PREFIX} AND NOT "$ENV{VELO_MINGW_PREFIX}" STREQUAL "")
    set(VELO_MINGW_PREFIX "$ENV{VELO_MINGW_PREFIX}")
else()
    set(VELO_MINGW_PREFIX "$ENV{HOME}/.local/${TOOLCHAIN_PREFIX}")
endif()
if(IS_DIRECTORY "${VELO_MINGW_PREFIX}")
    list(PREPEND CMAKE_FIND_ROOT_PATH "${VELO_MINGW_PREFIX}")
    list(PREPEND CMAKE_PREFIX_PATH "${VELO_MINGW_PREFIX}")
endif()

# Resolve programs from the host, but libraries/headers from the target only.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
