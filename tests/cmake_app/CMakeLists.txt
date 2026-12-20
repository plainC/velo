# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A STRANGER'S CMakeLists for an application: a standalone project that builds
# hello.velo into an executable with velo_add_executable() and packages it
# with CPack. Driven by tools/cmake_app_gate.sh (ctest `velo_cmake_app`).
#
#   cmake -S tests/cmake_app -B <build> \
#         -DVELO_ROOT=<velo source tree> \
#         -DVELO_EXECUTABLE=<velo source tree>/build/src/velo \
#         -DVELO_INCLUDE_DIR=<velo source tree>/include \
#         -DVELO_RUNTIME_LIBRARIES="<...>/libvelo_lang_rt.a;<...>/libvelo_lib.a;<...>/libvelo_core.a;m;pthread;dl"
#   cmake --build <build>
#   <build>/hello a b          # prints two greetings, exits 42
#   cd <build> && cpack -G TGZ

cmake_minimum_required(VERSION 3.21)
project(velo_cmake_app_sample VERSION 1.2.3 LANGUAGES C)

if(NOT DEFINED VELO_ROOT)
    message(FATAL_ERROR "set -DVELO_ROOT=<the velo source tree>")
endif()

include(${VELO_ROOT}/cmake/VeloApp.cmake)

velo_add_executable(hello ${CMAKE_CURRENT_SOURCE_DIR}/hello.velo)

# The package is the project's: CPack metadata, then include(CPack).
set(CPACK_PACKAGE_NAME velo-hello)
set(CPACK_PACKAGE_CONTACT "velo sample <nobody@example.org>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "A velo program packaged by CPack")
include(CPack)
