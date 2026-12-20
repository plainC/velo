# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE LINK-LINE QUOTING PIN (ctest `link_path_space`, gitea #2353). Configured
# by tools/check_link_path_space.sh into a build directory whose path holds
# a space: an archive there reaches a compile definition through
# velo_c_quoted_args, exactly as the runtime archives reach tests/unit's
# VELO_CG_LIBS, and link_driver pastes it into a shell command the way the
# codegen harness's cg_compile_cmd does.
cmake_minimum_required(VERSION 3.16)
project(velo_link_space C)
include("${VELO_SOURCE_DIR}/cmake/velo_quoted_args.cmake")
add_library(space_probe STATIC probe.c)
velo_c_quoted_args(_libs "$<TARGET_FILE:space_probe>")
add_executable(link_driver driver.c)
target_compile_definitions(link_driver PRIVATE
    VELO_CC="${CMAKE_C_COMPILER}"
    VELO_CG_LIBS="${_libs}"
    LINK_MAIN_C="${CMAKE_CURRENT_SOURCE_DIR}/main.c"
    LINK_OUT="${CMAKE_BINARY_DIR}/linked"
    "LINK_ARG=\"an argument/with spaces\"")
