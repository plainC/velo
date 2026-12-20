# SPDX-License-Identifier: 0BSD
# @NAME@: run, test, build and package the program with CMake.
#
#   cmake -S . -B build [-DVELO=/path/to/velo]
#   cmake --build build --target run     # velo main.velo
#   ctest --test-dir build               # runs main.velo; exit 0 passes
#
# The native executable needs a Velo source checkout with its build tree
# (cmake/VeloApp.cmake's velo_add_executable):
#
#   cmake -S . -B build -DVELO_ROOT=/path/to/velo
#   cmake --build build                  # build/@NAME@, the native program
#   cd build && cpack -G TGZ             # a package; -G DEB, RPM, ZIP, ...
#
# The defaults read velo and the runtime libraries from <VELO_ROOT>/build and
# the headers from <VELO_ROOT>/include; VELO_EXECUTABLE, VELO_INCLUDE_DIR and
# VELO_RUNTIME_LIBRARIES name others. They are cached: another VELO_ROOT
# needs a fresh build directory. A program whose `@extern` bindings (or a
# TLS or tensor runtime path) need libraries lists them in LIBS: the
# libraries `velo --link-libs main.velo` names.
cmake_minimum_required(VERSION 3.21)
project(@NAME@ VERSION 0.1.0 LANGUAGES NONE)

set(VELO_ROOT "" CACHE PATH
    "A Velo source checkout with its build tree, to build the native program")

set(_velo_hints)
if(VELO_ROOT)
    set(_velo_hints "${VELO_ROOT}/build/src" "${VELO_ROOT}/build/src/Debug"
                    "${VELO_ROOT}/build/src/Release")
endif()
find_program(VELO velo HINTS ENV VELO_BIN ${_velo_hints})
if(NOT VELO)
    message(FATAL_ERROR "velo not found: put it on PATH or pass -DVELO=<path>")
endif()

set(main "${CMAKE_CURRENT_SOURCE_DIR}/main.velo")
add_custom_target(run COMMAND "${VELO}" --quiet "${main}"
                  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                  USES_TERMINAL VERBATIM)
enable_testing()
add_test(NAME main COMMAND "${VELO}" --quiet "${main}"
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

if(NOT VELO_ROOT)
    message(STATUS "@NAME@: pass -DVELO_ROOT=<a Velo checkout> to build the "
                   "native program")
    return()
endif()

enable_language(C)
# cmake/VeloApp.cmake's out-of-tree settings, defaulted from VELO_ROOT.
set(_velo_lib "${VELO_ROOT}/build/src")
if(NOT VELO_EXECUTABLE)
    set(VELO_EXECUTABLE "${VELO}" CACHE FILEPATH "the velo compiler")
endif()
if(NOT VELO_INCLUDE_DIR)
    set(VELO_INCLUDE_DIR "${VELO_ROOT}/include" CACHE PATH
        "velo's include directory")
endif()
if(NOT VELO_RUNTIME_LIBRARIES)
    if(MSVC)
        set(_velo_rt "${_velo_lib}/$<CONFIG>/velo_lang_rt.lib"
                     "${_velo_lib}/$<CONFIG>/velo_lib.lib"
                     "${_velo_lib}/$<CONFIG>/velo_core.lib" ws2_32)
    else()
        set(_velo_rt "${_velo_lib}/libvelo_lang_rt.a"
                     "${_velo_lib}/libvelo_lib.a" "${_velo_lib}/libvelo_core.a"
                     m pthread ${CMAKE_DL_LIBS})
        if(WIN32)
            list(APPEND _velo_rt ws2_32)
        endif()
    endif()
    if(NOT MSVC AND NOT EXISTS "${_velo_lib}/libvelo_core.a")
        message(FATAL_ERROR "VELO_ROOT has no build: no ${_velo_lib}/"
                "libvelo_core.a (build velo, or set VELO_RUNTIME_LIBRARIES)")
    endif()
    set(VELO_RUNTIME_LIBRARIES "${_velo_rt}" CACHE STRING
        "the velo runtime libraries to link")
endif()

include("${VELO_ROOT}/cmake/VeloApp.cmake")
# The target is @NAME@_exe so no application name (`run`, `test`, `all`)
# collides with a target CMake or this file defines; the file is @NAME@.
velo_add_executable(@NAME@_exe "${main}")   # LIBS <lib>... for @extern
set_target_properties(@NAME@_exe PROPERTIES OUTPUT_NAME @NAME@)
add_test(NAME main_native COMMAND @NAME@_exe
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

set(CPACK_PACKAGE_CONTACT "@NAME@ <nobody@example.org>")
include(CPack)
