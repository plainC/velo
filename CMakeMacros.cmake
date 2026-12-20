# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# CMakeMacros.cmake

# add_velo_test(<name> <source> <is_integration> [<layer-libs>...])
#
# Each test links only the layers it exercises (passed after IS_INTEGRATION,
# e.g. velo_core, velo_lib, or "velo_shell velo_apps"); each layer transitively
# pulls the ones below it. IS_INTEGRATION is accepted for call-site clarity but
# is not used by the macro.
macro(add_velo_test TEST_NAME FILE_PATH IS_INTEGRATION)
    # 1. Create the executable binary target
    add_executable(${TEST_NAME} ${FILE_PATH})

    # 2. Configure the required compiler header search paths
    target_include_directories(${TEST_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/tests
    )

    # 3. Link the requested layer libraries and the test framework
    target_link_libraries(${TEST_NAME} PRIVATE ${ARGN} unity)

    # 4. Register the test runner executable with the global CTest driver
    # engine. The TIMEOUT is a hang backstop, not a performance bound: a
    # wedged suite (a test inheriting a never-EOF stdin once cost three runs)
    # fails in minutes instead of holding the ladder forever. Suites that
    # legitimately run long (codegen compiles+runs every generated program)
    # override it at their registration site.
    add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
    set_tests_properties(${TEST_NAME} PROPERTIES TIMEOUT 120)
endmacro()

# velo_label_nightly(): label every case named in tools/nightly_set.txt that is
# registered in the CURRENT directory `nightly` (gitea #962). Called at the end
# of each tests/ directory that registers cases; a name registered elsewhere is
# skipped here and labelled there. tools/check_nightly_labels.sh checks the
# result (ctest case `nightly_labels`).
function(velo_label_nightly)
    if(NOT EXISTS ${CMAKE_SOURCE_DIR}/tools/nightly_set.txt)
        return()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 ${CMAKE_SOURCE_DIR}/tools/nightly_set.txt)
    file(STRINGS ${CMAKE_SOURCE_DIR}/tools/nightly_set.txt _velo_nightly_lines)
    foreach(_l IN LISTS _velo_nightly_lines)
        string(STRIP "${_l}" _n)
        if(_n STREQUAL "" OR _n MATCHES "^#")
            continue()
        endif()
        if(TEST ${_n})
            set_property(TEST ${_n} APPEND PROPERTY LABELS nightly)
        endif()
    endforeach()
endfunction()
