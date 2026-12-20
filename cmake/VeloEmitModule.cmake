# SPDX-License-Identifier: 0BSD
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Run `velo --emit-module` for one .velo source and land its single output.
#
# Usage (invoked by velo_add_module() / the VELO_MODULES loop, never by hand):
#   cmake -DVELO_EXE=<velo> -DVELO_SRC=<x.velo> -DVELO_OUT_C=<x.c> \
#         [-DVELO_STAMP=<x.stamp>] -P VeloEmitModule.cmake
#
# WITH VELO_STAMP the output is REPLACED ONLY WHEN ITS BYTES CHANGED and the
# stamp is touched on every successful emit, so the caller's custom command
# names the stamp as its OUTPUT and the .c as a BYPRODUCT: an emit whose C is
# unchanged leaves the .c's mtime alone and its object is not recompiled
# (Ninja restats the byproduct; Make's depend pass runs the emit and its build
# pass compares the .c against the object). Without the stamp the output is
# always rewritten: a kept .c named as an OUTPUT would stay older than the
# compiler, and Make would re-run the emit on every build.
#
# The sibling of VeloEmitLib.cmake, and the reasons are its reasons: a `-P`
# driver NEEDS NO SHELL (so the emit step cross-compiles, which a `> out.c`
# redirect does not), and it writes to a temporary and renames only on success,
# so "the emitter failed" and "no output moved" are the same event under every
# generator rather than under the Makefile generator's `.DELETE_ON_ERROR:`.
#
# ONE OUTPUT, unlike VeloEmitLib's two: a module has no generated header. Its
# whole ABI is the `velo_module_manifest_t` the loader already knows, reached by
# the symbol `velo_module_<name>` when linked statically or by the fixed
# `velo_module_entry` export when built as a plugin. So there is no basename the
# emitted unit must include, and none of VeloEmitLib's header-naming care
# applies here — the temporary may therefore be named freely. It is still kept
# in a scratch directory under the output's own, so the rename stays within one
# filesystem and is atomic.
#
# velo's stderr is deliberately NOT captured: it is the diagnostic the author
# has to read, and it must reach the build log unfiltered.

foreach(_var VELO_EXE VELO_SRC VELO_OUT_C)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "VeloEmitModule: ${_var} is required")
    endif()
endforeach()

get_filename_component(_c_dir "${VELO_OUT_C}" DIRECTORY)
get_filename_component(_c_name "${VELO_OUT_C}" NAME)
set(_tmp_c "${_c_dir}/.velo-emit-tmp/${_c_name}")
file(MAKE_DIRECTORY "${_c_dir}/.velo-emit-tmp")
file(REMOVE "${_tmp_c}")

execute_process(
    COMMAND "${VELO_EXE}" --emit-module "${VELO_SRC}"
    OUTPUT_FILE "${_tmp_c}"
    RESULT_VARIABLE _rc)

if(NOT _rc EQUAL 0)
    # The OUTPUT (and the stamp) too, not just the temporary: a previous good
    # build leaves a real file there, and an up-to-date check that called it
    # current would link the OLD module after a failed emit.
    file(REMOVE "${_tmp_c}" "${VELO_OUT_C}")
    if(DEFINED VELO_STAMP)
        file(REMOVE "${VELO_STAMP}")
    endif()
    # `execute_process` sets RESULT_VARIABLE to a MESSAGE, not a number, when
    # the child could not be launched at all — so an unguarded "(exit ${_rc})"
    # reads "(exit no such file or directory)".
    if(_rc MATCHES "^[0-9]+$")
        set(_why "exit ${_rc}")
    else()
        set(_why "could not be run: ${_rc}")
    endif()
    message(FATAL_ERROR
            "velo --emit-module failed on ${VELO_SRC} (${_why}) — see the "
            "diagnostic above")
endif()

set(_same FALSE)
if(DEFINED VELO_STAMP AND EXISTS "${VELO_OUT_C}")
    file(SHA256 "${_tmp_c}" _new_sum)
    file(SHA256 "${VELO_OUT_C}" _old_sum)
    if(_new_sum STREQUAL _old_sum)
        set(_same TRUE)
    endif()
endif()
if(NOT _same)
    file(RENAME "${_tmp_c}" "${VELO_OUT_C}")
endif()
file(REMOVE_RECURSE "${_c_dir}/.velo-emit-tmp")
if(DEFINED VELO_STAMP)
    file(TOUCH "${VELO_STAMP}")
endif()
