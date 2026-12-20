# SPDX-License-Identifier: 0BSD
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Run `velo --emit-lib` for one .velo source and land its two outputs.
#
# Usage (invoked by velo_add_library()'s custom command, never by hand):
#   cmake -DVELO_EXE=<velo> -DVELO_SRC=<x.velo> \
#         -DVELO_OUT_C=<x.c> -DVELO_OUT_H=<x.h> -P VeloEmitLib.cmake
#
# WHY A `-P` DRIVER RATHER THAN `sh -c '<velo> --emit-lib ... > out.c'`, which
# is what tests/integration/CMakeLists.txt hand-rolled for EMB1. Both reasons
# were MEASURED 2026-08-29, and the second is weaker than it first looks — it
# is recorded that way on purpose:
#
#   1. IT NEEDS NO SHELL, and that is the load-bearing one. The emitted C is
#      ISO C11 and cross-compiles; the only thing keeping the EMB1 recipe
#      UNIX-only was the redirect. Removing it is what let the integration
#      test's guard move from `if(UNIX)` to `if(NOT CMAKE_CROSSCOMPILING)`,
#      i.e. what makes velo_add_library() usable from a Windows host at all.
#
#   2. IT DOES NOT RELY ON THE GENERATOR CLEANING UP. A shell redirect
#      TRUNCATES ITS TARGET BEFORE THE COMPILER RUNS: `velo --emit-lib
#      broken.velo > broken.c` exits 1, prints its diagnostic, and leaves a
#      ZERO-BYTE broken.c NEWER than the source, which the next build would
#      compile into a library whose symbols do not exist — the author then
#      reads an undefined reference instead of the type error.
#      MEASURED HONESTLY: that does NOT happen under this project's Makefile
#      generator, which emits `.DELETE_ON_ERROR:` and removes the truncated
#      file, so tools/cmake_lib_gate.sh's failure cases pass with EITHER
#      spelling — the redirect was replanted and all seven stayed green. The
#      difference is therefore not a bug this fixes but a dependency it drops:
#      correctness here rests on the emitter, not on a property of one
#      generator's makefiles. Writing to a temporary and renaming only on
#      success makes "the emitter failed" and "no outputs moved" the same
#      event everywhere.
#
# velo's stderr is deliberately NOT captured: it is the diagnostic the author
# has to read, and it must reach the build log unfiltered.

foreach(_var VELO_EXE VELO_SRC VELO_OUT_C VELO_OUT_H)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "VeloEmitLib: ${_var} is required")
    endif()
endforeach()

# The temporaries keep their FINAL BASENAMES, in a scratch directory under the
# output's own — not `<out>.tmp` beside the output. The generated unit
# `#include`s the header by basename, so a header written as `mathkit.h.tmp`
# produces a unit that includes `mathkit.h.tmp`, and the rename then leaves an
# unresolvable include. (That is not hypothetical: it was the first thing this
# file got wrong.) Keeping it under the output directory keeps the rename
# within one filesystem, which is what makes it atomic.
get_filename_component(_c_dir "${VELO_OUT_C}" DIRECTORY)
get_filename_component(_c_name "${VELO_OUT_C}" NAME)
get_filename_component(_h_dir "${VELO_OUT_H}" DIRECTORY)
get_filename_component(_h_name "${VELO_OUT_H}" NAME)
set(_tmp_c "${_c_dir}/.velo-emit-tmp/${_c_name}")
set(_tmp_h "${_h_dir}/.velo-emit-tmp/${_h_name}")
file(MAKE_DIRECTORY "${_c_dir}/.velo-emit-tmp" "${_h_dir}/.velo-emit-tmp")
file(REMOVE "${_tmp_c}" "${_tmp_h}")

execute_process(
    COMMAND "${VELO_EXE}" --emit-lib --emit-lib-header "${_tmp_h}" "${VELO_SRC}"
    OUTPUT_FILE "${_tmp_c}"
    RESULT_VARIABLE _rc)

if(NOT _rc EQUAL 0)
    # Remove the OUTPUTS too, not just the temporaries. A previous good build
    # leaves real files there, and an up-to-date check that called them current
    # would link the OLD library after a failed emit.
    #
    # HONEST STATUS: this is DEFENCE, not a line anything can currently make
    # fail. Replanted both ways in a scratch copy — dropping it, and reverting
    # the whole file to EMB1's `sh -c ... > out.c` — and all eight gate cases
    # stayed green, for two different reasons that happen to agree here: on a
    # fresh tree the Makefile generator's `.DELETE_ON_ERROR:` removes a
    # truncated output, and on a built tree the edited source is NEWER than the
    # untouched outputs, so the command re-runs regardless. It is kept because
    # both of those are properties of one generator's mtime rules rather than of
    # this emitter, and it costs a `file(REMOVE)` on a path that has already
    # failed.
    file(REMOVE "${_tmp_c}" "${_tmp_h}" "${VELO_OUT_C}" "${VELO_OUT_H}")
    # `execute_process` sets RESULT_VARIABLE to a MESSAGE, not a number, when
    # the child could not be launched at all — so an unguarded "(exit ${_rc})"
    # reads "(exit no such file or directory)". The control flow is safe either
    # way (`NOT <string> EQUAL 0` is true); only the wording needs the test.
    if(_rc MATCHES "^[0-9]+$")
        set(_why "exit ${_rc}")
    else()
        set(_why "could not be run: ${_rc}")
    endif()
    message(FATAL_ERROR
            "velo --emit-lib failed on ${VELO_SRC} (${_why}) — see the "
            "diagnostic above")
endif()

if(NOT EXISTS "${_tmp_h}")
    # `--emit-lib` writes the header itself and skips it on any refusal, so an
    # exit 0 with no header would mean the emitter changed under us. Say so
    # rather than renaming a file that is not there.
    file(REMOVE "${_tmp_c}" "${VELO_OUT_C}" "${VELO_OUT_H}")
    message(FATAL_ERROR
            "velo --emit-lib on ${VELO_SRC} succeeded but wrote no header at "
            "${_tmp_h}")
endif()

file(RENAME "${_tmp_c}" "${VELO_OUT_C}")
file(RENAME "${_tmp_h}" "${VELO_OUT_H}")

# Take the scratch directories away again, so a build tree does not accumulate
# an empty `.velo-emit-tmp/` beside every generated unit and header.
file(REMOVE_RECURSE "${_c_dir}/.velo-emit-tmp" "${_h_dir}/.velo-emit-tmp")
