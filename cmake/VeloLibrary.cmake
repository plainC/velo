# SPDX-License-Identifier: 0BSD
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velo_add_library() — turn a .velo source into an ordinary static-library
# target a C host links and calls. EMB2 of the reverse-bridge track
# (docs/ai-language-design.md); EMB1 shipped the `@export` + `--emit-lib`
# surface this builds on (docs/lang/README.md, "@export — velo code callable
# FROM C").
#
#   include(${VELO_ROOT}/cmake/VeloLibrary.cmake)
#   velo_add_library(mathkit path/to/mathkit.velo)
#   add_executable(app host.c)
#   target_link_libraries(app PRIVATE mathkit)   # and #include "mathkit.h"
#
#   velo_add_library(<target> <source.velo> [HEADER <path>] [LINK_LIBS <lib>...])
#
#   HEADER      where to write the generated header. Default:
#               <target-binary-dir>/<target>.velo.dir/<stem>.h. The emitted
#               unit #includes the header's BASENAME, so whatever this names is
#               also what the host writes in its own #include.
#   LINK_LIBS   extra libraries the sources' `@extern` bindings need (see
#               "What this does NOT do" below).
#
# WHAT THE TARGET CARRIES, so a host writes nothing but the two lines above:
#   - the generated header's directory, PUBLIC — the host's #include resolves;
#   - the velo runtime, PUBLIC — which also brings velo's own include
#     directory, so the generated unit's `#include "velo/arena.h"` resolves in
#     the host's build with no path for the host to know.
#
# ---------------------------------------------------------------------------
# THE TWO DEPENDENCY EDGES
# ---------------------------------------------------------------------------
# Stale generated code is this project's named trap class, so both edges the
# emitter's output depends on are declared, not assumed:
#
#   the SOURCE   — DEPENDS ${source}. Editing the .velo re-emits.
#   the COMPILER — DEPENDS on the `velo` executable. A change to the BACKEND
#                  must re-emit too: a codegen fix that nothing re-runs is a
#                  library still carrying the bug, and the ladder would be
#                  green because every .velo in the tree is "up to date".
#
# In-tree the compiler edge is spelled as the TARGET name `velo`, and that
# spelling is the point: CMake documents a target name in DEPENDS as both a
# target-level ORDERING edge and, for an executable, a file-level one that
# re-runs the command whenever the executable is relinked. `$<TARGET_FILE:velo>`
# would be an absolute path, which carries the file edge but NO ordering — so
# the emit could run before velo had relinked. Out of tree the compiler is a
# plain path, which is a file dependency and nothing to order against.
#
# ---------------------------------------------------------------------------
# WHAT THIS DOES NOT DO (recorded, not smuggled in)
# ---------------------------------------------------------------------------
#   - MORE THAN ONE SOURCE PER TARGET. `--emit-lib` compiles one module: the
#     file's stem is the C symbol prefix and the generated header's identity.
#     Several .velo files per target means several units and several headers,
#     with a rule for which prefix wins — a decision EMB1 did not make. Call
#     velo_add_library() once per source and link them all.
#
#   - AUTOMATIC `--link-libs`. The pending issue wants the `@extern` libraries
#     picked up from the source so a consumer need not know them. It cannot be
#     done here in one shape: reading them means RUNNING velo at CONFIGURE
#     time, and in-tree the compiler's path is `$<TARGET_FILE:velo>`, a
#     build-time generator expression that no configure-time
#     `execute_process` can resolve — the binary need not even exist yet. The
#     only way to have it is a second, out-of-tree-only code path, i.e. one
#     behaviour in two spellings, which is this repo's costliest defect shape.
#     So it is EXPLICIT: `LINK_LIBS sqlite3` next to the source that binds it.
#     `velo --link-libs <source>` prints exactly what to write there.
#
#   - INSTALL / EXPORT PACKAGING. v1 is build-tree-first: it consumes a velo
#     BUILD TREE, either as the enclosing project (targets in scope) or
#     through the VELO_* cache variables below. A `find_package(velo)` with an
#     installed export set, so a host needs no build tree at all, is the
#     follow-up — and it is a decision about what velo INSTALLS (which of the
#     three static libraries, which headers, an ABI promise), not about this
#     function. Building it speculatively would fix those answers before
#     anything asked the question.

if(COMMAND velo_add_library)
    return()
endif()

# ---------------------------------------------------------------------------
# Out-of-tree seams. Each is consulted ONLY when the matching in-tree target is
# absent, so a project that builds velo itself configures nothing — except
# VELO_EXECUTABLE when cross-compiling, which wins even then (see below).
# ---------------------------------------------------------------------------
set(VELO_EXECUTABLE "" CACHE FILEPATH
    "Path to the velo compiler. Ignored when the `velo` target is in scope, \
UNLESS cross-compiling — the emitter must run on the build host.")
set(VELO_INCLUDE_DIR "" CACHE PATH
    "velo's include/ directory. Ignored when the `velo_lang_rt` target is in scope.")
set(VELO_RUNTIME_LIBRARIES "" CACHE STRING
    "The velo runtime libraries to link (libvelo_lang_rt, libvelo_lib, libvelo_core \
and their system dependencies). Ignored when the `velo_lang_rt` target is in scope.")

# The velo compiler a helper's emit step runs (@p _cmd_var, for COMMAND) and
# its dependency edge (@p _dep_var, for DEPENDS); @p _who names the caller in
# a refusal. Shared by velo_add_library() and cmake/VeloApp.cmake's
# velo_add_executable().
function(_velo_resolve_compiler _who _cmd_var _dep_var)
    # THE EMITTER RUNS ON THE BUILD HOST, so cross-compiling takes an
    # explicitly-named native binary FIRST — even with a `velo` target in
    # scope, because that target's file is a velo for the TARGET platform and
    # this machine cannot execute it. Left to `if(TARGET velo)` the build
    # fails with an exec error nobody reads as "wrong compiler", so it is a
    # refusal here instead. (tests/integration's `if(NOT CMAKE_CROSSCOMPILING)`
    # guard was this same rule papered over in one caller; this is the rule.)
    if(CMAKE_CROSSCOMPILING AND NOT VELO_EXECUTABLE)
        message(FATAL_ERROR
                "${_who}: cross-compiling, so the velo "
                "compiler cannot be the one this project builds — the emitter "
                "runs on the BUILD host. Set -DVELO_EXECUTABLE=<a native velo>.")
    endif()
    if(VELO_EXECUTABLE AND (CMAKE_CROSSCOMPILING OR NOT TARGET velo))
        # ABSOLUTE, and it is not tidiness: DEPENDS resolves a relative path
        # against the current source or binary dir while COMMAND resolves it
        # against the build dir, so a relative spelling can make the dependency
        # and the command name two different files.
        get_filename_component(_velo_cmd "${VELO_EXECUTABLE}" ABSOLUTE)
        if(NOT EXISTS "${_velo_cmd}")
            # Without this the mistake surfaces at BUILD time as
            # "No rule to make target '<typo>'", which names the path but not
            # the variable that carries it.
            message(FATAL_ERROR
                    "${_who}: VELO_EXECUTABLE names no "
                    "such file: '${_velo_cmd}'")
        endif()
        set(${_dep_var} "${_velo_cmd}" PARENT_SCOPE)
    elseif(TARGET velo)
        set(_velo_cmd "$<TARGET_FILE:velo>")
        # The TARGET NAME, not $<TARGET_FILE:velo>. CMake's DEPENDS rule for a
        # target name gives BOTH a target-level ordering edge and, for an
        # executable, a file-level one; an absolute path (which a genex is)
        # gives only the file edge, so the emit could run before velo relinks.
        set(${_dep_var} velo PARENT_SCOPE)
    else()
        message(FATAL_ERROR
                "${_who}: no velo compiler. Either build "
                "velo in this project, or set -DVELO_EXECUTABLE=<path to velo>.")
    endif()
    set(${_cmd_var} "${_velo_cmd}" PARENT_SCOPE)
endfunction()

# Link @p _target to the velo runtime (PUBLIC), in-tree or through the
# out-of-tree seams; @p _who names the caller in a refusal.
function(_velo_link_runtime _who _target)
    if(TARGET velo_lang_rt)
        # The link set, CENSUSED rather than guessed (2026-08-29): every
        # examples/*.velo emitted with --emit-c and compiled to an object leaves
        # 95 undefined velo_* symbols, of which 25 are defined only in
        # velo_lang_rt (the file/socket/future/region pools, the numeric-trap
        # latch, the Domain deadline, pathlang), 12 only in velo_lib (regex,
        # os_env, tz, csprng) and the rest in velo_core. velo_lang_rt PUBLIC-links
        # velo_lib which PUBLIC-links velo_core, so naming the top of the stack
        # names all three — and it is the same set
        # tests/integration/test_lang_emit_lib.c has linked since EMB1.
        target_link_libraries(${_target} PUBLIC velo_lang_rt)
    elseif(VELO_INCLUDE_DIR AND VELO_RUNTIME_LIBRARIES)
        target_include_directories(${_target} PUBLIC "${VELO_INCLUDE_DIR}")
        target_link_libraries(${_target} PUBLIC ${VELO_RUNTIME_LIBRARIES})
    else()
        message(FATAL_ERROR
                "${_who}: no velo runtime. Either build "
                "velo in this project, or set both -DVELO_INCLUDE_DIR=<velo>/"
                "include and -DVELO_RUNTIME_LIBRARIES=<the libvelo_*.a to link>.")
    endif()
endfunction()

function(velo_add_library _target _source)
    cmake_parse_arguments(VAL "" "HEADER" "LINK_LIBS" ${ARGN})
    if(VAL_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR
                "velo_add_library(${_target}): unexpected argument(s) "
                "'${VAL_UNPARSED_ARGUMENTS}'. One .velo source per target — see "
                "cmake/VeloLibrary.cmake.")
    endif()
    # A keyword written with no value. Without this it is SILENT — `HEADER`
    # alone would fall through to the default path — while a stray positional
    # errors, which is the two-shapes-of-one-mistake asymmetry that makes a
    # typo hard to find.
    if(VAL_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR
                "velo_add_library(${_target}): "
                "'${VAL_KEYWORDS_MISSING_VALUES}' given with no value")
    endif()

    get_filename_component(_src "${_source}" ABSOLUTE)
    if(NOT EXISTS "${_src}")
        message(FATAL_ERROR
                "velo_add_library(${_target}): no such source '${_src}'")
    endif()
    get_filename_component(_stem "${_src}" NAME_WE)

    # --- the compiler, and its dependency edge ------------------------------
    _velo_resolve_compiler("velo_add_library(${_target})" _velo_cmd _velo_dep)

    # --- where the two generated files land ---------------------------------
    # A per-target directory, because the header's directory becomes a PUBLIC
    # include path: a shared one would put every velo library's header on every
    # consumer's search path, so two targets whose sources happened to share a
    # stem would resolve to each other.
    set(_gendir "${CMAKE_CURRENT_BINARY_DIR}/${_target}.velo.dir")
    set(_gen_c "${_gendir}/${_stem}.c")
    if(VAL_HEADER)
        get_filename_component(_gen_h "${VAL_HEADER}" ABSOLUTE
                               BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        set(_gen_h "${_gendir}/${_stem}.h")
    endif()
    get_filename_component(_gen_h_dir "${_gen_h}" DIRECTORY)
    file(MAKE_DIRECTORY "${_gendir}" "${_gen_h_dir}")

    add_custom_command(
        OUTPUT "${_gen_c}" "${_gen_h}"
        COMMAND ${CMAKE_COMMAND}
                -DVELO_EXE=${_velo_cmd}
                -DVELO_SRC=${_src}
                -DVELO_OUT_C=${_gen_c}
                -DVELO_OUT_H=${_gen_h}
                -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/VeloEmitLib.cmake"
        DEPENDS "${_velo_dep}" "${_src}"
        VERBATIM
        COMMENT "velo --emit-lib ${_stem}.velo")

    add_library(${_target} STATIC "${_gen_c}")
    # The generated unit is machine output compiled by whatever the host
    # brings, so its two language requirements are stated on the target rather
    # than inherited from a project that may not set them. `-fwrapv` is kept
    # as a BELT, not load-bearing since gitea #789: a domain `int` is 64-bit
    # WRAPPING, and the emitted C wraps through the int_ops.h helpers, so
    # tools/codegen_parity.cflags (the one copy of "how emitted C is compiled")
    # no longer carries the flag and the parity builds run without it.
    set_target_properties(${_target} PROPERTIES
                          C_STANDARD 11
                          C_STANDARD_REQUIRED ON)
    if(NOT MSVC)
        # MSVC has no -fwrapv and no documented equivalent; its signed
        # arithmetic wraps in practice on the targets velo supports.
        target_compile_options(${_target} PRIVATE -fwrapv)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
        # No fused multiply-add (it rounds once where the VM rounds twice);
        # gcc in GNU mode ignores velo/lang/fp_contract.h's pragma.
        target_compile_options(${_target} PRIVATE -ffp-contract=off)
    endif()

    # PUBLIC: the host writes `#include "<stem>.h"` and needs this too.
    target_include_directories(${_target} PUBLIC "${_gen_h_dir}")

    _velo_link_runtime("velo_add_library(${_target})" ${_target})

    if(VAL_LINK_LIBS)
        target_link_libraries(${_target} PUBLIC ${VAL_LINK_LIBS})
    endif()
endfunction()
