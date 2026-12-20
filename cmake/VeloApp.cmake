# SPDX-License-Identifier: 0BSD
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velo_add_executable() — turn a .velo program into an ordinary executable
# target, installable and packageable like any other.
#
#   include(${VELO_ROOT}/cmake/VeloApp.cmake)
#   velo_add_executable(hello hello.velo)
#
#   velo_add_executable(<target> <main.velo> [LIBS <lib>...])
#
#   LIBS   libraries the program's `@extern` bindings need: the libraries
#          `velo --link-libs <main.velo>` names, as target_link_libraries
#          names (`LIBS sqlite3`); the Windows stack row is the helper's own.
#          Explicit, for VeloLibrary.cmake's reason: the compiler cannot run
#          at configure time in-tree.
#
# The target is the program's `velo --emit-c` output and the program entry
# (tests/system/codegen_driver.c: argv in, main's result as the exit status)
# in one unit, linked to the velo runtime. It behaves as `velo --quiet
# <main.velo>` and as `velo --emit-exe <main.velo>` builds it: the entry is
# the same file `velo --emit-exe` embeds.
#
# INSTALL AND PACKAGING. The function adds `install(TARGETS <target>)` to
# ${CMAKE_INSTALL_BINDIR} and nothing else: the project owns its package. A
# project that wants one sets its CPACK_* variables and includes CPack:
#
#   set(CPACK_PACKAGE_NAME hello)
#   set(CPACK_PACKAGE_VERSION 1.0.0)
#   set(CPACK_PACKAGE_CONTACT "you <you@example.org>")
#   include(CPack)                  # then: cpack -G TGZ, -G DEB, -G RPM, ...
#
# IMPORTED MODULES. Every module velo can import resolves below the program's
# directory, so the emit re-runs when any .velo there (symlinks followed) is
# edited, added or removed, when velo changes and when the program entry
# changes. A build directory below the program's is globbed too: a superset
# that re-emits more often, never a stale executable.
#
# WHAT IT NEEDS. Like velo_add_library() it consumes a velo BUILD TREE: the
# targets in scope, or the VELO_EXECUTABLE / VELO_INCLUDE_DIR /
# VELO_RUNTIME_LIBRARIES cache variables (cmake/VeloLibrary.cmake). It also
# reads the program entry from the velo SOURCE tree this file sits in
# (../tests/system/codegen_driver.c), so it needs a source checkout, not
# only an installed velo; an installed layout must ship that file too.

if(COMMAND velo_add_executable)
    return()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/VeloLibrary.cmake)
include(GNUInstallDirs)

function(velo_add_executable _target _source)
    cmake_parse_arguments(VAE "" "" "LIBS" ${ARGN})
    if(VAE_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR
                "velo_add_executable(${_target}): unexpected argument(s) "
                "'${VAE_UNPARSED_ARGUMENTS}'. One .velo program per target — "
                "see cmake/VeloApp.cmake.")
    endif()
    if(VAE_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR
                "velo_add_executable(${_target}): "
                "'${VAE_KEYWORDS_MISSING_VALUES}' given with no value")
    endif()

    get_filename_component(_src "${_source}" ABSOLUTE)
    if(NOT EXISTS "${_src}")
        message(FATAL_ERROR
                "velo_add_executable(${_target}): no such source '${_src}'")
    endif()
    get_filename_component(_stem "${_src}" NAME_WE)
    get_filename_component(_src_dir "${_src}" DIRECTORY)
    get_filename_component(_velo_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.."
                           ABSOLUTE)
    set(_driver "${_velo_root}/tests/system/codegen_driver.c")
    if(NOT EXISTS "${_driver}")
        message(FATAL_ERROR
                "velo_add_executable(${_target}): no program entry at "
                "'${_driver}'. VeloApp.cmake needs the velo source tree it "
                "came from.")
    endif()

    _velo_resolve_compiler("velo_add_executable(${_target})"
                           _velo_cmd _velo_dep)

    set(_gendir "${CMAKE_CURRENT_BINARY_DIR}/${_target}.velo.dir")
    set(_gen_c "${_gendir}/${_stem}.c")
    file(MAKE_DIRECTORY "${_gendir}")
    # The edges: the program and every .velo below its directory (a module it
    # imports resolves there; a superset re-emits more often, never stale),
    # the compiler (a backend fix re-emits) and the program entry.
    file(GLOB_RECURSE _modules FOLLOW_SYMLINKS CONFIGURE_DEPENDS
         "${_src_dir}/*.velo")
    # The list itself is an edge (rewritten only when it changes), so a
    # removed or renamed module re-emits too.
    file(CONFIGURE OUTPUT "${_gendir}/modules.list" CONTENT "${_modules}\n"
         @ONLY)
    add_custom_command(
        OUTPUT "${_gen_c}"
        COMMAND ${CMAKE_COMMAND}
                -DVELO_EXE=${_velo_cmd}
                -DVELO_SRC=${_src}
                -DVELO_DRIVER=${_driver}
                -DVELO_OUT_C=${_gen_c}
                -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/VeloEmitExe.cmake"
        DEPENDS "${_velo_dep}" "${_src}" ${_modules} "${_gendir}/modules.list"
                "${_driver}"
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/VeloEmitExe.cmake"
        VERBATIM
        COMMENT "velo --emit-c ${_stem}.velo (executable ${_target})")

    add_executable(${_target} "${_gen_c}")
    set_target_properties(${_target} PROPERTIES
                          C_STANDARD 11
                          C_STANDARD_REQUIRED ON)
    if(MSVC)
        # The runtime's atomics (tools/codegen_parity_msvc.cflags).
        target_compile_options(${_target} PRIVATE /experimental:c11atomics)
    else()
        # A belt, as in velo_add_library(): domain ints wrap through
        # int_ops.h, not through this flag.
        target_compile_options(${_target} PRIVATE -fwrapv)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
        # No fused multiply-add (it rounds once where the VM rounds twice);
        # gcc in GNU mode ignores velo/lang/fp_contract.h's pragma.
        target_compile_options(${_target} PRIVATE -ffp-contract=off)
    endif()
    # Keep only what the program reaches (the runtime archives are built a
    # section per function and object; velo --emit-exe links the same way).
    if(MSVC)
        # /OPT:REF is link.exe's default without /DEBUG.
        target_compile_options(${_target} PRIVATE /Gy /Gw)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${_target} PRIVATE
                               -ffunction-sections -fdata-sections)
        if(APPLE)
            target_link_options(${_target} PRIVATE -Wl,-dead_strip)
        else()
            target_link_options(${_target} PRIVATE -Wl,--gc-sections)
        endif()
    endif()
    if(WIN32)
        # The main thread runs scheduler 0, so it gets every scheduler's stack
        # (VELO_CONFIG_SCHEDULER_STACK_BYTES; `velo --link-libs` prints the
        # same row) where Windows' default is 1-2 MiB. The source default: a
        # runtime built with that constant overridden needs the project to set
        # its own stack.
        file(STRINGS "${_velo_root}/include/velo/config.h" _stack_line
             REGEX "^#define VELO_CONFIG_SCHEDULER_STACK_BYTES [0-9]+u")
        string(REGEX REPLACE ".* ([0-9]+)u.*" "\\1" _stack "${_stack_line}")
        if(NOT _stack MATCHES "^[0-9]+$")
            message(FATAL_ERROR
                    "velo_add_executable(${_target}): cannot read "
                    "VELO_CONFIG_SCHEDULER_STACK_BYTES from velo/config.h")
        endif()
        if(MSVC)
            target_link_options(${_target} PRIVATE "/STACK:${_stack}")
        else()
            target_link_options(${_target} PRIVATE "-Wl,--stack,${_stack}")
        endif()
    endif()

    _velo_link_runtime("velo_add_executable(${_target})" ${_target})
    if(VAE_LIBS)
        target_link_libraries(${_target} PRIVATE ${VAE_LIBS})
    endif()

    install(TARGETS ${_target} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endfunction()
