# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A STRANGER'S CMakeLists — the end-to-end proof that a project outside this
# repo can consume a .velo file. It is a standalone CMake project (its own
# `project()` call, configured on its own, never `add_subdirectory`'d), driven
# by tools/cmake_lib_gate.sh and registered as the ctest case
# `velo_cmake_library`.
#
# Configure it exactly as the gate does — the four -D's are the whole
# build-tree-first seam:
#
#   cmake -S tests/cmake_lib -B <build> \
#         -DVELO_ROOT=<velo source tree> \
#         -DVELO_EXECUTABLE=<velo source tree>/build/src/velo \
#         -DVELO_INCLUDE_DIR=<velo source tree>/include \
#         -DVELO_RUNTIME_LIBRARIES="<...>/libvelo_lang_rt.a;<...>/libvelo_lib.a;<...>/libvelo_core.a;m;pthread;dl"
#   cmake --build <build>
#   <build>/host
#
# Those last three exist because v1 consumes a velo BUILD TREE rather than an
# installed package: there is no `find_package(velo)` yet, and inventing one
# would decide what velo installs before anything asked. See the "WHAT THIS
# DOES NOT DO" section of cmake/VeloLibrary.cmake. A project that builds velo
# itself needs none of them — the targets are already in scope, and
# tests/integration/CMakeLists.txt is that arm.

cmake_minimum_required(VERSION 3.21)
project(velo_cmake_lib_sample LANGUAGES C)

if(NOT DEFINED VELO_ROOT)
    message(FATAL_ERROR "set -DVELO_ROOT=<the velo source tree>")
endif()

# The one line that brings velo_add_library() into scope.
include(${VELO_ROOT}/cmake/VeloLibrary.cmake)

# Compile greeter.velo into an ordinary static library target.
velo_add_library(greeter ${CMAKE_CURRENT_SOURCE_DIR}/greeter.velo)

# …and link it like any other. `greeter` carries the generated header's
# directory and the velo runtime as usage requirements, so this is genuinely
# the whole of it: host.c writes `#include "greeter.h"` and nothing else.
add_executable(host host.c)
target_link_libraries(host PRIVATE greeter)
