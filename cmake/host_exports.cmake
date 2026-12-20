# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Generate the Windows EXPORTS .def and the GNU ld keep-alive script for the
# HOST-symbol @extern surface.
#
# Usage (from a custom command):
#   cmake -DVELO_STDLIB_DIR=<dir> [-DVELO_MODULES_DIR=<dir>]
#         [-DVELO_HOST_EXPORTS_OUT=<.def file>]
#         [-DVELO_HOST_EXPORTS_LD_OUT=<ld script file>]
#         [-DVELO_HOST_EXPORTS_RSP_OUT=<clang response file>] -P host_exports.cmake
# (at least one of the outputs)
#
# A HOST @extern is a TASK binding with no `lib=` and no `module=`: the VM
# resolves its `name=` from the running image (velo_dynlib_open(NULL) +
# velo_dynlib_symbol in extern_ffi.c, i.e. dlopen(NULL)+dlsym on POSIX and
# GetModuleHandleEx(NULL)+GetProcAddress on Windows). GetProcAddress sees only
# what the image EXPORTS. MinGW exports everything with --export-all-symbols;
# MSVC has no such switch and needs an explicit .def — this file writes it.
#
# THE .velo SOURCES ARE THE ONE COPY OF THE TRUTH: the stdlib, and with
# VELO_MODULES_DIR every .velo under it, since a module's source runs on the VM
# too and its host @externs resolve the same way. Such a symbol must be in an
# always-linked layer (velo_apps): one defined in an optional module's own .c
# would be an undefined export, and the link refuses it. The list is
# re-derived from them on every build (the embed_velo.cmake rationale: the
# thing that goes stale is the SET), so a new host @extern in the standard
# library is exported the next build with no second list to remember. An
# EXPORTS entry also forces the defining object out of its static archive,
# which is the role the EXTERN script (VELO_HOST_EXPORTS_LD_OUT) plays on GNU
# ld — so neither linker needs a separate retention list.
#
# What is NOT a host task binding and is skipped:
#   - `lib="..."`: resolved from that library, not the image;
#   - `module="..."`: resolved through the module registry;
#   - an @extern on a `struct`: its `name=` spells a C TYPE ("velo_tls_ctx_t *").
# TOTAL OR LOUD, because a silently dropped binding is the exact missing-export
# failure this file exists to prevent: an @extern block that decorates neither
# a task nor a struct, a host task binding whose `name=` is not a C
# identifier, and a host binding with a `free=` releaser (which would need an
# export of its own) are all FATAL, never a skip.
#
# Pinned by tools/check_host_exports.sh (ctest `host_exports_complete`), which
# re-derives the set by an independent scan and diffs the two.

if(NOT DEFINED VELO_STDLIB_DIR OR
   (NOT DEFINED VELO_HOST_EXPORTS_OUT AND NOT DEFINED VELO_HOST_EXPORTS_LD_OUT
    AND NOT DEFINED VELO_HOST_EXPORTS_RSP_OUT))
    message(FATAL_ERROR
            "host_exports: VELO_STDLIB_DIR and VELO_HOST_EXPORTS_OUT (the "
            "EXPORTS .def) and/or VELO_HOST_EXPORTS_LD_OUT (the GNU ld "
            "keep-alive script) and/or VELO_HOST_EXPORTS_RSP_OUT (the ld64 "
            "one) required")
endif()

file(GLOB_RECURSE velo_files "${VELO_STDLIB_DIR}/*.velo") # packages too
if(DEFINED VELO_MODULES_DIR)
    file(GLOB_RECURSE module_files "${VELO_MODULES_DIR}/*.velo")
    list(APPEND velo_files ${module_files})
endif()
list(SORT velo_files)

set(symbols "")
foreach(f ${velo_files})
    file(READ "${f}" src)
    # A leading newline lets the line-start anchor below match line 1 too.
    string(REPLACE "\r" "" src "\n${src}")
    # An attribute block at the start of a line (a docstring or comment that
    # merely MENTIONS `@extern[...]` is indented prose after `#` or inside
    # quotes and never sits alone at a line start), which may span lines,
    # followed by what it decorates. Blank lines, `#` comments and further
    # `@decorator` lines may sit in between (velo accepts all three), so the
    # follower pattern skips them before deciding `task` or `struct`.
    set(attr "\n[ \t]*@extern\\[[^]]*\\][ \t]*")
    set(gap "(\n[ \t]*(#[^\n]*|@[^\n]*)?)*\n[ \t]*")
    string(REGEX MATCHALL "${attr}" all_blocks "${src}")
    string(REGEX MATCHALL "${attr}${gap}task[ \t]" blocks "${src}")
    string(REGEX MATCHALL "${attr}${gap}struct[ \t]" struct_blocks "${src}")
    # TOTAL OR LOUD: every @extern block must be classified as a task binding
    # or a struct handle. One that is neither is a shape this scan does not
    # understand, and dropping it silently would be a missing MSVC export
    # that no Linux build can see.
    list(LENGTH all_blocks n_all)
    list(LENGTH blocks n_task)
    list(LENGTH struct_blocks n_struct)
    math(EXPR n_known "${n_task} + ${n_struct}")
    if(NOT n_all EQUAL n_known)
        message(FATAL_ERROR "host_exports: ${f}: ${n_all} @extern blocks but "
                            "${n_task} task + ${n_struct} struct bindings were "
                            "recognised -- teach cmake/host_exports.cmake the "
                            "new shape")
    endif()
    foreach(b IN LISTS blocks)
        if(b MATCHES "[ \t\n,\\[](lib|module)[ \t]*=")
            continue()
        endif()
        # A HOST binding's `free=` releaser is resolved from the image too
        # (extern_ffi.c), so it would need its own export -- and a CRT `free`
        # cannot come from velo.exe's table at all. None exists today; make
        # the first one a decision, not a silent MSVC failure.
        if(b MATCHES "[ \t\n,\\[]free[ \t]*=")
            message(FATAL_ERROR "host_exports: ${f}: a host @extern carries "
                                "free= -- decide how its releaser is exported "
                                "on MSVC: ${b}")
        endif()
        if(NOT b MATCHES "name[ \t]*=[ \t]*\"([^\"]*)\"")
            message(FATAL_ERROR "host_exports: ${f}: a host @extern task "
                                "binding has no name=: ${b}")
        endif()
        set(sym "${CMAKE_MATCH_1}")
        if(NOT sym MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
            message(FATAL_ERROR "host_exports: ${f}: host @extern task name "
                                "'${sym}' is not a C identifier")
        endif()
        list(APPEND symbols "${sym}")
    endforeach()
endforeach()

list(REMOVE_DUPLICATES symbols)
list(SORT symbols)
list(LENGTH symbols n)
if(n EQUAL 0)
    message(FATAL_ERROR "host_exports: found no host @extern in "
                        "${VELO_STDLIB_DIR} -- the scan is broken")
endif()

# Write only on a real change, so a no-op build does not relink.
function(write_if_changed path content)
    if(EXISTS "${path}")
        file(READ "${path}" existing)
        if(existing STREQUAL content)
            return()
        endif()
    endif()
    file(WRITE "${path}" "${content}")
endfunction()

if(DEFINED VELO_HOST_EXPORTS_OUT)
    set(out "; GENERATED by cmake/host_exports.cmake -- do not edit.\n")
    string(APPEND out "; The host-symbol @extern surface of the .velo the VM runs.\n")
    string(APPEND out "EXPORTS\n")
    foreach(sym IN LISTS symbols)
        string(APPEND out "    ${sym}\n")
    endforeach()
    write_if_changed("${VELO_HOST_EXPORTS_OUT}" "${out}")
endif()

# The GNU ld keep-alive: `EXTERN(sym)` makes the symbol undefined from the
# start of the link, which pulls its archive member out of a static library
# exactly as `--undefined=sym` does. Passed as a link input (a linker script
# that only names symbols), so no per-symbol option list is kept by hand.
if(DEFINED VELO_HOST_EXPORTS_LD_OUT)
    set(ld "/* GENERATED by cmake/host_exports.cmake -- do not edit. */\n")
    foreach(sym IN LISTS symbols)
        string(APPEND ld "EXTERN(${sym})\n")
    endforeach()
    write_if_changed("${VELO_HOST_EXPORTS_LD_OUT}" "${ld}")
endif()

# The ld64 keep-alive (macOS): ld64 takes no linker script, so the same list is
# a clang response file of `-u _sym` options (Mach-O prefixes C names with `_`).
if(DEFINED VELO_HOST_EXPORTS_RSP_OUT)
    set(rsp "")
    foreach(sym IN LISTS symbols)
        string(APPEND rsp "-Wl,-u,_${sym}\n")
    endforeach()
    write_if_changed("${VELO_HOST_EXPORTS_RSP_OUT}" "${rsp}")
endif()
