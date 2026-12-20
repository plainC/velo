# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Configure Unity test framework as a library
add_library(unity STATIC
    vendor/unity.c
    test_smoke.c
)
target_include_directories(unity PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/vendor
)
# Every RUN_TEST goes through the smoke filter (unity_config.h,
# test_smoke.c): VELO_TEST_SMOKE=1 runs only tools/smoke_cases.tsv's cases.
# INTERFACE: unity.c itself must not see the config's RUN_TEST, or it leaves
# out UnityDefaultTestRun, which the filter calls.
target_compile_definitions(unity INTERFACE UNITY_INCLUDE_CONFIG_H)
target_compile_definitions(unity PRIVATE
    VELO_SMOKE_LIST="${CMAKE_SOURCE_DIR}/tools/smoke_cases.tsv")

# A library a test loads and unloads (dlopen/dlclose, possibly many times in
# one process) builds without AddressSanitizer on macOS: there an unloaded
# image's global redzones stay poisoned in the shadow, the next load can place
# its Mach-O header on them, and ASan's own registration of the new image's
# globals (a strcmp in getsectiondata) then reports a global-buffer-overflow
# that is not the test's.
# The test libraries stay instrumented everywhere else; the
# test_fixture_dylibs_uninstrumented row holds the macOS side.
function(velo_test_dylib target)
    if(APPLE)
        target_compile_options(${target} PRIVATE -fno-sanitize=address)
        set_property(GLOBAL APPEND PROPERTY VELO_TEST_DYLIBS ${target})
    endif()
endfunction()

# The @extern marshalling test library (gitea #569 S0): before unit/, whose
# test_lang_codegen_extern_abi links and loads it.
add_subdirectory(fixtures/extern_abi)
if(NOT WIN32)
    add_subdirectory(fixtures/extern_clash)
endif()
# An LD_PRELOAD shim: macOS neither honours LD_PRELOAD nor lets an inserted
# library interpose read/write without a flat namespace, so its rows skip there.
if(NOT WIN32 AND NOT APPLE)
    add_subdirectory(fixtures/stream_fault)
endif()

# Descend into specific test suites
add_subdirectory(unit)
add_subdirectory(integration)
add_subdirectory(system)
add_subdirectory(bench)

# Every library velo_test_dylib built carries no AddressSanitizer reference
# (it runs in every build; in an ASan build it has teeth).
if(APPLE)
    get_property(_dylibs GLOBAL PROPERTY VELO_TEST_DYLIBS)
    set(_files "")
    foreach(t ${_dylibs})
        list(APPEND _files "$<TARGET_FILE:${t}>")
    endforeach()
    add_test(NAME test_fixture_dylibs_uninstrumented
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_dylibs_uninstrumented.sh ${_files})
endif()

# The executables THIS configure registers, one `<dir>/<file name>` per line
# (dir = tests/unit or tests/integration), for tools/win_unit_tests.sh: a
# stale .exe of a removed target stays in the build dir and must not run.
# Written for every build; only the cross build's gate reads it.
set(VELO_REGISTERED_EXES "")
foreach(d unit integration)
    get_property(_tgts DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/${d}
                 PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t ${_tgts})
        get_target_property(_ty ${t} TYPE)
        if(_ty STREQUAL "EXECUTABLE")
            string(APPEND VELO_REGISTERED_EXES
                   "${d}/$<TARGET_FILE_NAME:${t}>\n")
        endif()
    endforeach()
endforeach()
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/tests/registered_exes.txt
     CONTENT "${VELO_REGISTERED_EXES}")

# Every test runs under one fixed hash key (docs/hash-flooding-design.md):
# a case that prints `hash()` then reads the same value from the VM, its
# compiled twin and every child process. Program output never depends on the
# key otherwise (keyed containers iterate in insertion order).
function(velo_tests_fix_hash_seed _dir)
    get_property(_tests DIRECTORY ${_dir} PROPERTY TESTS)
    if(_tests)
        set_property(TEST ${_tests} DIRECTORY ${_dir} APPEND
                     PROPERTY ENVIRONMENT "VELO_HASH_SEED=0")
        # No developer's velo.toml reaches a test (DEC-IDE-11): the shell's
        # prompt and every velo.conf reader see the defaults.
        set_property(TEST ${_tests} DIRECTORY ${_dir} APPEND
                     PROPERTY ENVIRONMENT "VELO_CONFIG=none")
        # A whole case stays whole whatever VELO_TEST_SMOKE the shell
        # exports; only a `<name>_smoke` case runs the smoke tier (gitea
        # #1951).
        set(_whole ${_tests})
        list(FILTER _whole EXCLUDE REGEX "_smoke$")
        if(_whole)
            set_property(TEST ${_whole} DIRECTORY ${_dir} APPEND
                         PROPERTY ENVIRONMENT "VELO_TEST_SMOKE=0")
        endif()
    endif()
    get_property(_subs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
    foreach(_sub ${_subs})
        velo_tests_fix_hash_seed(${_sub})
    endforeach()
endfunction()
velo_tests_fix_hash_seed(${CMAKE_CURRENT_SOURCE_DIR})

# THE BOX CLOCK (tools/box_clocks.tsv, docs/dev/verify-ladder.md "Box
# clocks"): every case's TIMEOUT times VELO_TEST_TIMEOUT_SCALE (a case with no
# TIMEOUT has no clock here, no include(CTest), and keeps none), the environment's at configure time or else
# this host platform's row; ctest has no multiplier of its own. Deferred to
# the end of the top-level directory, so a case any later directory adds is
# scaled too; the result is ${CMAKE_BINARY_DIR}/tests/box_clock.txt
# (`scale=<f> scaled=<cases>`), which verify.sh and box_clocks_tooling read.
function(velo_tests_box_clock_scale)
    string(TOLOWER "${CMAKE_HOST_SYSTEM_NAME}" _host)
    set(_scale 1)
    set(_clocks ${CMAKE_SOURCE_DIR}/tools/box_clocks.tsv)
    if(DEFINED ENV{VELO_BOX_CLOCKS} AND NOT "$ENV{VELO_BOX_CLOCKS}" STREQUAL "")
        set(_clocks "$ENV{VELO_BOX_CLOCKS}") # box_clocks_tooling's seam
    endif()
    file(STRINGS ${_clocks} _rows REGEX "^${_host}\t")
    set_property(DIRECTORY ${CMAKE_SOURCE_DIR} APPEND PROPERTY
                 CMAKE_CONFIGURE_DEPENDS ${_clocks})
    set(_from "${_clocks}")
    foreach(_r ${_rows})
        string(REGEX MATCH "^${_host}\t([^\t]+)\t" _m "${_r}")
        set(_scale ${CMAKE_MATCH_1})
    endforeach()
    if(DEFINED ENV{VELO_TEST_TIMEOUT_SCALE} AND
       NOT "$ENV{VELO_TEST_TIMEOUT_SCALE}" STREQUAL "")
        set(_scale "$ENV{VELO_TEST_TIMEOUT_SCALE}")
        set(_from "VELO_TEST_TIMEOUT_SCALE")
    endif()
    if(NOT _scale MATCHES "^([0-9]+)(\\.([0-9]?[0-9]?[0-9]?))?$")
        message(FATAL_ERROR "box clock ${_scale} (from ${_from}): not a "
                            "decimal with at most 3 places")
    endif()
    set(_frac "${CMAKE_MATCH_3}000")
    string(SUBSTRING "${_frac}" 0 3 _frac)
    math(EXPR _permille "${CMAKE_MATCH_1} * 1000 + 1${_frac} - 1000")
    if(_permille LESS 1000 OR _permille GREATER 10000)
        message(FATAL_ERROR "box clock ${_scale} (from ${_from}): outside 1-10")
    endif()
    set(_n 0)
    if(NOT _permille EQUAL 1000)
        if(CMAKE_VERSION VERSION_LESS 3.28)
            message(FATAL_ERROR "box clock: scaling TIMEOUTs needs CMake >= "
                                "3.28 (TEST ... DIRECTORY), have ${CMAKE_VERSION}")
        endif()
        set(_dirs ${CMAKE_SOURCE_DIR})
        while(_dirs)
            list(POP_FRONT _dirs _d)
            get_property(_subs DIRECTORY ${_d} PROPERTY SUBDIRECTORIES)
            list(APPEND _dirs ${_subs})
            get_property(_tests DIRECTORY ${_d} PROPERTY TESTS)
            foreach(_t ${_tests})
                get_property(_old TEST ${_t} DIRECTORY ${_d} PROPERTY TIMEOUT)
                if(NOT "${_old}" STREQUAL "")
                    string(REGEX REPLACE "\\..*" "" _old "${_old}")
                    math(EXPR _new "(${_old} * ${_permille} + 999) / 1000")
                    set_property(TEST ${_t} DIRECTORY ${_d} PROPERTY
                                 TIMEOUT ${_new})
                endif()
                math(EXPR _n "${_n} + 1")
            endforeach()
        endwhile()
    endif()
    file(WRITE ${CMAKE_BINARY_DIR}/tests/box_clock.txt
         "scale=${_scale} scaled=${_n}\n")
endfunction()
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR}
               CALL velo_tests_box_clock_scale)
