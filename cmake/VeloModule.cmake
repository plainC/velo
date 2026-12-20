# SPDX-License-Identifier: 0BSD
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velo_add_module() — turn a .velo source into a velo MODULE a host registers
# and mints tasks from. EMB3 of the reverse-bridge track
# (docs/ai-language-design.md); EMB1 shipped `@export`/`--emit-lib`, EMB2
# shipped velo_add_library(), and this is their sibling for the OTHER
# packaging: a task for an engine to run, not a function for the host to call.
#
#   include(${VELO_ROOT}/cmake/VeloModule.cmake)
#   velo_add_module(vhello_velo path/to/vhello.velo)
#   target_link_libraries(app PRIVATE vhello_velo)
#
#   velo_add_module(<target> <source.velo> [NAME <module-name>] [LINK_LIBS <lib>...])
#
#   NAME        the module's registry name and manifest symbol suffix. Default:
#               the source's stem. It must be a valid C identifier — the
#               manifest is `velo_module_<name>` — and the emitter refuses a
#               stem that is not one, by name.
#   LINK_LIBS   extra libraries the source's `@extern` bindings need. Explicit
#               for the reason velo_add_library() records: reading them means
#               RUNNING velo at CONFIGURE time, and in-tree the compiler's path
#               is a build-time generator expression. `velo --link-libs <src>`
#               prints exactly what to write.
#
# WHAT THE TARGET IS: an ordinary STATIC library holding the generated unit,
# PUBLIC-linking the velo runtime. Registering it is the HOST's line — nothing
# here writes a registration table:
#
#   extern const velo_module_manifest_t velo_module_vhello;
#   velo_module_register(&velo_module_vhello);
#
# ...because a module that registered itself would have to run code before
# main, and because the in-tree `VELO_MODULES` option already generates exactly
# that table (src/CMakeLists.txt) for a module living at
# modules/<name>/<name>.velo. Use the option in-tree; use this function out of
# tree, or in-tree for a module a TEST owns rather than the binary.
#
# THE TWO DEPENDENCY EDGES are velo_add_library()'s, verbatim and for its
# reasons: DEPENDS on the SOURCE (editing the .velo re-emits) and on the
# COMPILER, spelled as the TARGET NAME `velo` in-tree so the DEPENDS carries
# both the ordering edge and the file edge. A codegen fix that nothing re-runs
# is a module still carrying the bug, under a green ladder.
#
# WHAT THIS DOES NOT DO (recorded, not smuggled in)
#   - THE PLUGIN (.so) ARM. Building the same unit with VELO_MODULE_SHARED is
#     one `add_library(... MODULE)` away and is what src/CMakeLists.txt's
#     `velo_add_plugin` does in-tree, but a loadable plugin must NOT link the
#     runtime (its velo_* resolve from the host, which needs ENABLE_EXPORTS) —
#     that is a property of the HOST's build, not of this function, and
#     guessing it here would produce a .so that links fine and cannot load.
#   - MORE THAN ONE SOURCE PER TARGET, for velo_add_library()'s reason: one
#     source is one module, and the stem is its identity.
#   - INSTALL / EXPORT PACKAGING. Build-tree-first, exactly as EMB2 left it.

if(COMMAND velo_add_module)
    return()
endif()

# The same out-of-tree seams velo_add_library() declares, and deliberately the
# SAME cache variables: a project using both functions configures one set.
set(VELO_EXECUTABLE "" CACHE FILEPATH
    "Path to the velo compiler. Ignored when the `velo` target is in scope, \
UNLESS cross-compiling — the emitter must run on the build host.")
set(VELO_INCLUDE_DIR "" CACHE PATH
    "velo's include/ directory. Ignored when the `velo_lang_rt` target is in scope.")
set(VELO_RUNTIME_LIBRARIES "" CACHE STRING
    "The velo runtime libraries to link (libvelo_lang_rt, libvelo_lib, libvelo_core \
and their system dependencies). Ignored when the `velo_lang_rt` target is in scope.")

# Resolve the compiler and its dependency edge. Shared by velo_add_module() and
# by src/CMakeLists.txt's VELO_MODULES/VELO_PLUGINS loops, so a .velo module
# built through the option and one built through the function cannot disagree
# about which velo compiled it. Sets <out_cmd> and <out_dep> in the CALLER.
#
# COMPILER_TARGET <name> is how a caller says "the in-tree `velo` target
# exists, but NOT YET": src/CMakeLists.txt builds its module library ~120 lines
# ABOVE `add_executable(velo ...)`, so `if(TARGET velo)` is false there and the
# function would fall through to the no-compiler refusal. Both edges the
# command actually needs — the `$<TARGET_FILE:...>` genex and the target-name
# DEPENDS — resolve at GENERATE time, so a target defined later in the same
# file is a perfectly good dependency; only the configure-time EXISTENCE TEST
# is early, and this keyword is what replaces it.
#
# AN ARGUMENT, not a variable read through the call stack. The first version
# was the latter, and it needed a second trick on top — un-setting the variable
# inside one frame to cut the in-tree edge for the module-into-velo case. Two
# pieces of dynamic scoping to say one thing that a caller can simply pass or
# not pass.
function(velo_module_compiler _label _out_cmd _out_dep)
    cmake_parse_arguments(VMC "" "COMPILER_TARGET" "" ${ARGN})
    if(VMC_COMPILER_TARGET)
        set(_intree "${VMC_COMPILER_TARGET}")
    elseif(TARGET velo)
        set(_intree velo)
    else()
        set(_intree "")
    endif()
    if(CMAKE_CROSSCOMPILING AND NOT VELO_EXECUTABLE)
        message(FATAL_ERROR
                "${_label}: cross-compiling, so the velo compiler cannot be "
                "the one this project builds — the emitter runs on the BUILD "
                "host. Set -DVELO_EXECUTABLE=<a native velo>.")
    endif()
    if(VELO_EXECUTABLE AND (CMAKE_CROSSCOMPILING OR NOT _intree))
        # ABSOLUTE, and not for tidiness: DEPENDS resolves a relative path
        # against the current source or binary dir while COMMAND resolves it
        # against the build dir, so a relative spelling can make the dependency
        # and the command name two different files.
        get_filename_component(_cmd "${VELO_EXECUTABLE}" ABSOLUTE)
        if(NOT EXISTS "${_cmd}")
            message(FATAL_ERROR
                    "${_label}: VELO_EXECUTABLE names no such file: '${_cmd}'")
        endif()
        set(${_out_cmd} "${_cmd}" PARENT_SCOPE)
        set(${_out_dep} "${_cmd}" PARENT_SCOPE)
    elseif(_intree)
        set(${_out_cmd} "$<TARGET_FILE:${_intree}>" PARENT_SCOPE)
        # The TARGET NAME, not the genex: CMake's DEPENDS rule for a target
        # name gives BOTH a target-level ordering edge and, for an executable,
        # a file-level one; a path gives only the file edge, so the emit could
        # run before velo had relinked.
        set(${_out_dep} "${_intree}" PARENT_SCOPE)
    else()
        message(FATAL_ERROR
                "${_label}: no velo compiler. Either build velo in this "
                "project, or set -DVELO_EXECUTABLE=<path to velo>.")
    endif()
endfunction()

# Add the custom command that emits <source> to <out_c>. Shared for the reason
# above; the caller owns the target that consumes <out_c>. Trailing arguments
# are forwarded to velo_module_compiler() — today that is COMPILER_TARGET.
function(velo_module_emit_command _label _source _out_c)
    velo_module_compiler("${_label}" _velo_cmd _velo_dep ${ARGN})
    get_filename_component(_out_dir "${_out_c}" DIRECTORY)
    file(MAKE_DIRECTORY "${_out_dir}")
    get_filename_component(_stem "${_source}" NAME)
    add_custom_command(
        OUTPUT "${_out_c}"
        COMMAND ${CMAKE_COMMAND}
                -DVELO_EXE=${_velo_cmd}
                -DVELO_SRC=${_source}
                -DVELO_OUT_C=${_out_c}
                -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/VeloEmitModule.cmake"
        DEPENDS "${_velo_dep}" "${_source}"
        VERBATIM
        COMMENT "velo --emit-module ${_stem}")
endfunction()

function(velo_add_module _target _source)
    cmake_parse_arguments(VAM "" "NAME" "LINK_LIBS" ${ARGN})
    if(VAM_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR
                "velo_add_module(${_target}): unexpected argument(s) "
                "'${VAM_UNPARSED_ARGUMENTS}'. One .velo source per target — "
                "see cmake/VeloModule.cmake.")
    endif()
    # A keyword written with no value. Without this it is SILENT — `NAME` alone
    # would fall through to the default — while a stray positional errors, the
    # two-shapes-of-one-mistake asymmetry that makes a typo hard to find.
    if(VAM_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR
                "velo_add_module(${_target}): "
                "'${VAM_KEYWORDS_MISSING_VALUES}' given with no value")
    endif()

    get_filename_component(_src "${_source}" ABSOLUTE)
    if(NOT EXISTS "${_src}")
        message(FATAL_ERROR
                "velo_add_module(${_target}): no such source '${_src}'")
    endif()
    get_filename_component(_stem "${_src}" NAME_WE)
    if(VAM_NAME)
        set(_name "${VAM_NAME}")
    else()
        set(_name "${_stem}")
    endif()

    # A per-target directory: two modules whose sources share a stem must not
    # write the same generated file.
    set(_gen_c "${CMAKE_CURRENT_BINARY_DIR}/${_target}.velo.dir/${_name}.c")
    velo_module_emit_command("velo_add_module(${_target})" "${_src}" "${_gen_c}")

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

    if(TARGET velo_lang_rt)
        # velo_lang_rt PUBLIC-links velo_lib which PUBLIC-links velo_core, so
        # naming the top of the stack names all three — the same set
        # velo_add_library() censused for EMB2 and the same one every emitted
        # unit has needed since.
        target_link_libraries(${_target} PUBLIC velo_lang_rt)
    elseif(VELO_INCLUDE_DIR AND VELO_RUNTIME_LIBRARIES)
        target_include_directories(${_target} PUBLIC "${VELO_INCLUDE_DIR}")
        target_link_libraries(${_target} PUBLIC ${VELO_RUNTIME_LIBRARIES})
    else()
        message(FATAL_ERROR
                "velo_add_module(${_target}): no velo runtime. Either build "
                "velo in this project, or set both -DVELO_INCLUDE_DIR=<velo>/"
                "include and -DVELO_RUNTIME_LIBRARIES=<the libvelo_*.a to link>.")
    endif()

    if(VAM_LINK_LIBS)
        target_link_libraries(${_target} PUBLIC ${VAM_LINK_LIBS})
    endif()
endfunction()
