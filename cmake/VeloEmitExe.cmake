# SPDX-License-Identifier: 0BSD
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Write the ONE translation unit of a velo application: `velo --emit-c` over
# the source, then the program entry (the driver `velo --emit-exe` embeds and
# every parity harness links), its result line off.
#
# Usage (invoked by velo_add_executable()'s custom command, never by hand):
#   cmake -DVELO_EXE=<velo> -DVELO_SRC=<x.velo> -DVELO_DRIVER=<driver.c> \
#         -DVELO_OUT_C=<x.c> -P VeloEmitExe.cmake
#
# The sibling of VeloEmitLib.cmake and VeloEmitModule.cmake, for their
# reasons: a `-P` driver needs no shell, and the unit is written to a
# temporary and renamed only on success, so a failed emit leaves no output
# for the next build to find up to date.

foreach(_var VELO_EXE VELO_SRC VELO_DRIVER VELO_OUT_C)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "VeloEmitExe: ${_var} is required")
    endif()
endforeach()

get_filename_component(_c_dir "${VELO_OUT_C}" DIRECTORY)
get_filename_component(_c_name "${VELO_OUT_C}" NAME)
set(_tmp_c "${_c_dir}/.velo-emit-tmp/${_c_name}")
file(MAKE_DIRECTORY "${_c_dir}/.velo-emit-tmp")
file(REMOVE "${_tmp_c}")

execute_process(
    COMMAND "${VELO_EXE}" --emit-c "${VELO_SRC}"
    OUTPUT_FILE "${_tmp_c}"
    RESULT_VARIABLE _rc)

if(NOT _rc EQUAL 0)
    file(REMOVE "${_tmp_c}" "${VELO_OUT_C}")
    if(_rc MATCHES "^[0-9]+$")
        set(_why "exit ${_rc}")
    else()
        set(_why "could not be run: ${_rc}")
    endif()
    message(FATAL_ERROR
            "velo --emit-c failed on ${VELO_SRC} (${_why}) — see the "
            "diagnostic above")
endif()

# An application prints only what the program prints: the result line is
# `velo --print-result`'s, which the parity harnesses keep on.
file(READ "${VELO_DRIVER}" _driver)
file(APPEND "${_tmp_c}" "\n#define VELO_CG_MAIN_PRINT_RESULT 0\n${_driver}")

file(RENAME "${_tmp_c}" "${VELO_OUT_C}")
file(REMOVE_RECURSE "${_c_dir}/.velo-emit-tmp")
