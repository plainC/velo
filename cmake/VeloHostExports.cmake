# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Windows export tables and the GNU ld keep-alive script for executables that
# HOST the VM's @extern calls.
#
# A host-symbol @extern (no `lib=`) is resolved by the VM from the RUNNING
# IMAGE: dlopen(NULL)+dlsym on POSIX, GetModuleHandleEx(NULL)+GetProcAddress on
# Windows (src/velo/core/dynlib.c). GetProcAddress finds only what the image
# EXPORTS, and a Windows executable exports nothing by default:
#
#   - MinGW: LINKER:--export-all-symbols (every global of the image).
#   - MSVC:  no equivalent switch. It links the generated EXPORTS .def below
#            (/DEF:), whose list cmake/host_exports.cmake re-derives from the
#            stdlib's .velo sources, and for velo.exe the modules' too, on
#            every build — ONE COPY of the truth. An
#            EXPORTS entry is also an undefined reference the linker resolves
#            by pulling the member out of its static archive, so it doubles as
#            the archive-member retention.
#   - GNU ld (incl. MinGW): the same list as a script of EXTERN(sym) lines,
#            linked as an input, retains the archive member defining each
#            host @extern (nothing references them statically). Generated, so
#            no hand-kept `--undefined=` list can drift.
#
# VELO_WIN_EXPORTS_DEF makes a MinGW build link that SAME .def instead of
# --export-all-symbols — the MSVC configuration, reproducible on Linux. It is
# how the list is proven complete without an MSVC box: configure a build-win
# with it ON and run the wine gates (win_unit_tests, win_system_tests); a
# missing entry fails them exactly as it fails MSVC ("symbol '...' not found in
# the host process"). GNU ld accepts a .def as a link input, and any explicit
# export turns its auto-export off, so the image exports the list and nothing
# else. OFF by default: export-all stays the ordinary MinGW build.

option(VELO_WIN_EXPORTS_DEF
       "MinGW: export only the generated host-@extern .def (the MSVC configuration) instead of --export-all-symbols"
       OFF)

# A fixed path under the top-level binary dir, re-spelled inside the function
# rather than read from a variable: a directory variable set where this file is
# included (src/) is not visible to the sibling tests/ and bench/ trees.
set(VELO_HOST_EXPORTS_DEF "${CMAKE_BINARY_DIR}/velo_host_exports.def")
# What the executable also exports: a module's host @externs are in velo_apps,
# which a target linking only velo_lang lacks.
set(VELO_HOST_EXPORTS_ALL_DEF "${CMAKE_BINARY_DIR}/velo_host_exports_all.def")

# Re-run on EVERY build, for the reason embed_velo.cmake's target gives: what
# goes stale is the SET of declarations, which no mtime rule tracks. The script
# writes only on a real change, so a no-op build does not relink. The same list
# is written twice per set: as the Windows EXPORTS .def and as the linker's
# keep-alive (GNU ld: a script of EXTERN lines; ld64: a clang response file of
# `-u` options), so the two cannot drift.
if(APPLE)
    set(VELO_HOST_KEEP_LD "${CMAKE_BINARY_DIR}/velo_host_keep.rsp")
    set(VELO_HOST_KEEP_ALL_LD "${CMAKE_BINARY_DIR}/velo_host_keep_all.rsp")
    set(_velo_keep_out VELO_HOST_EXPORTS_RSP_OUT)
else()
    set(VELO_HOST_KEEP_LD "${CMAKE_BINARY_DIR}/velo_host_keep.ld")
    set(VELO_HOST_KEEP_ALL_LD "${CMAKE_BINARY_DIR}/velo_host_keep_all.ld")
    set(_velo_keep_out VELO_HOST_EXPORTS_LD_OUT)
endif()
if(NOT TARGET velo_host_exports)
    add_custom_target(velo_host_exports
        COMMAND ${CMAKE_COMMAND}
                -DVELO_STDLIB_DIR=${CMAKE_SOURCE_DIR}/src/velo/lang/stdlib
                -DVELO_HOST_EXPORTS_OUT=${VELO_HOST_EXPORTS_DEF}
                -D${_velo_keep_out}=${VELO_HOST_KEEP_LD}
                -P ${CMAKE_SOURCE_DIR}/cmake/host_exports.cmake
        COMMAND ${CMAKE_COMMAND}
                -DVELO_STDLIB_DIR=${CMAKE_SOURCE_DIR}/src/velo/lang/stdlib
                -DVELO_MODULES_DIR=${CMAKE_SOURCE_DIR}/modules
                -DVELO_HOST_EXPORTS_OUT=${VELO_HOST_EXPORTS_ALL_DEF}
                -D${_velo_keep_out}=${VELO_HOST_KEEP_ALL_LD}
                -P ${CMAKE_SOURCE_DIR}/cmake/host_exports.cmake
        BYPRODUCTS ${VELO_HOST_EXPORTS_DEF} ${VELO_HOST_EXPORTS_ALL_DEF}
                    ${VELO_HOST_KEEP_LD} ${VELO_HOST_KEEP_ALL_LD}
        COMMENT "Deriving the host @extern export lists from the .velo sources"
        VERBATIM)
endif()

# velo_export_host_externs(<target> [MODULES] [SYMBOLS <sym>...])
#
# Give <target> (an executable that hosts the VM, with ENABLE_EXPORTS set by
# the caller) a Windows export table, and on any non-MSVC linker the generated
# keep-alive list (without SYMBOLS only). Without SYMBOLS it exports the stdlib's
# host @extern surface (the target must link velo_lang); MODULES adds every
# module's (the target must link velo_apps too). With SYMBOLS it
# exports exactly those (a test that resolves one of its own symbols through
# the host handle and links only a lower layer). No export table off Windows, where
# ENABLE_EXPORTS alone publishes every default-visibility global: the runtime
# targets, not the hidden tool targets (src/CMakeLists.txt).
function(velo_export_host_externs target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "MODULES" "" "SYMBOLS")
    # The linker keeps the archive member defining each host @extern alive
    # (the VM resolves them by dlsym, which nothing references statically).
    # GNU ld reads the EXTERN script as an input; Apple's ld64 rejects a script
    # and takes the `-u` list as a clang response file; MSVC takes the .def
    # below.
    if(NOT MSVC AND NOT arg_SYMBOLS)
        set(ext ld)
        set(prefix "")
        if(APPLE)
            set(ext rsp)
            set(prefix "@")
        endif()
        set(keep "${CMAKE_BINARY_DIR}/velo_host_keep.${ext}")
        if(arg_MODULES)
            set(keep "${CMAKE_BINARY_DIR}/velo_host_keep_all.${ext}")
        endif()
        add_dependencies(${target} velo_host_exports)
        target_link_options(${target} PRIVATE "${prefix}${keep}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${keep}")
    endif()
    if(NOT WIN32)
        return()
    endif()
    if(MINGW AND NOT VELO_WIN_EXPORTS_DEF)
        target_link_options(${target} PRIVATE LINKER:--export-all-symbols)
        return()
    endif()
    if(arg_SYMBOLS)
        set(def "${CMAKE_CURRENT_BINARY_DIR}/${target}_exports.def")
        set(text "; GENERATED by cmake/VeloHostExports.cmake -- do not edit.\n")
        string(APPEND text "EXPORTS\n")
        foreach(sym IN LISTS arg_SYMBOLS)
            string(APPEND text "    ${sym}\n")
        endforeach()
        # file(GENERATE) writes only on a change: no relink per configure.
        file(GENERATE OUTPUT "${def}" CONTENT "${text}")
    else()
        # Spelled here: the variables above exist in src/ alone, and this
        # runs in tests/ and bench/ too.
        set(def "${CMAKE_BINARY_DIR}/velo_host_exports.def")
        if(arg_MODULES)
            set(def "${CMAKE_BINARY_DIR}/velo_host_exports_all.def")
        endif()
        add_dependencies(${target} velo_host_exports)
    endif()
    if(MSVC)
        target_link_options(${target} PRIVATE "/DEF:${def}")
    else()
        target_link_options(${target} PRIVATE "${def}")
    endif()
    # LINK_DEPENDS relinks on a .def change under Makefile/Ninja only; the
    # Visual Studio generators ignore it. Harmless: the stdlib .def changes
    # only with a stdlib .velo, which re-embeds into velo_lang and relinks, and
    # the modules' .def only with a module's .velo, whose build-time emit
    # (docs/two-stage-build.md) changes with it and relinks velo_apps
    # anyway, and a SYMBOLS .def changes only with a CMake edit. Do not rely
    # on LINK_DEPENDS alone for anything else.
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${def}")
endfunction()
