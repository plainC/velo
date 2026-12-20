# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: out-of-tree CMake helpers, unit linking, the runtime boundary,
# query goldens.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# velo_add_library() END TO END (EMB2). A STANDALONE CMake project under
# tests/cmake_lib/ — its own project() call, configured on its own — is
# configured, BUILT and RUN against this build tree, and its stdout diffed
# exactly. That is the only thing that proves what the function claims: a
# stranger's CMakeLists can consume a .velo file. Emission checks cannot
# stand in for it (`--emit-c` exits 0 on C that does not compile), and
# tests/integration's test_lang_emit_lib covers the IN-TREE arm — the
# branch where velo's own targets are in scope — while this one covers the
# out-of-tree seam a real consumer uses.
#
# It also pins the two dependency edges the generated code hangs off (edit
# the .velo -> the host's output changes; touch the compiler -> the emit
# re-runs), which is this project's named stale-generation trap, and that a
# .velo which does not compile FAILS the host's build with velo's own
# diagnostic rather than shipping an empty library.
#
# The runtime libraries are named here rather than discovered: v1 consumes
# a velo BUILD TREE and there is no installed export set yet — see the
# "WHAT THIS DOES NOT DO" section of cmake/VeloLibrary.cmake. This is also
# the one place the censused link set is spelled for an out-of-tree
# consumer, so it is the same three libraries the parity suite above hands
# its compiler, in the same order.
#
# LEAVE ${CMAKE_DL_LIBS} UNQUOTED. It is empty on some UNIXes (FreeBSD),
# which leaves a trailing $<SEMICOLON> — harmless, because CMake's unquoted
# expansion drops the empty element. Quoting the whole argument to "tidy
# that up" would keep it and hand the sample project an empty library name.
#
# ${VELO_CBLAS_LINK} is the RUNTIME's own optional dependency (T6-2): the
# tensor kernels' delegate lives in velo_lang_rt, so a generated unit that
# pulls that object needs the library on its link line. Every other harness
# learns this from `velo --link-libs` (DEC-T6-5(a)); these two gates build
# their list here instead, so the row is spelled here — beside the
# m/pthread/dl it already carries, which are the same class of thing. Empty
# and harmless on a box with no CBLAS, which is why it is not
# ${CBLAS_LIBRARY} (find_library leaves that at `…-NOTFOUND`).
add_test(
    NAME velo_cmake_library
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/cmake_lib_gate.sh
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}
            ${CMAKE_SOURCE_DIR}/include
            "${VELO_RUNTIME_ARCHIVES_LIST}$<SEMICOLON>m$<SEMICOLON>pthread$<SEMICOLON>${CMAKE_DL_LIBS}$<SEMICOLON>${VELO_CBLAS_LINK}"
)
# Six nested cmake steps (two configures, four builds) over a two-file
# project; MEASURED 2.24 s idle, and every step runs inside
# tools/memcap.sh's address-space cage. The ceiling is the house default
# rather than a tight fit — the steps fork a compiler, so a contended
# ladder is the configuration that matters, not this number.
set_tests_properties(velo_cmake_library PROPERTIES TIMEOUT 900)

# velo_add_executable() END TO END: tests/cmake_app/, a standalone project,
# configured, built, run (as `velo --emit-exe` and the VM run it) and
# packaged with CPack (TGZ; DEB where dpkg-deb exists). Same link set and
# spelling as velo_cmake_library above, for its reasons.
add_test(
    NAME velo_cmake_app
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/cmake_app_gate.sh
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}
            ${CMAKE_SOURCE_DIR}/include
            "${VELO_RUNTIME_ARCHIVES_LIST}$<SEMICOLON>m$<SEMICOLON>pthread$<SEMICOLON>${CMAKE_DL_LIBS}$<SEMICOLON>${VELO_CBLAS_LINK}"
)
set_tests_properties(velo_cmake_app PROPERTIES TIMEOUT 900)

# TWO GENERATED UNITS IN ONE BINARY (H2). velo_cg_fault_site()'s linkage is
# per emit mode — external for `--emit-c` (the appended driver reads it),
# `static` for `--emit-lib` (its `@export` wrapper does), not emitted for
# `--emit-module` (nobody does) — and before that split any two fallible
# generated units were a duplicate definition `ld` refused.
#
# THE MODULE ARM NEEDS NO GATE: tests/integration/test_shell_velo_command
# links vprobe and vfault, so a regression there does not build. THE LIBRARY
# ARM HAD NO PIN AT ALL — measured, reverting its `static` left the whole
# suite green, because nothing else in the tree links an `--emit-lib` unit
# beside another accessor-carrying unit. This case builds exactly that pair
# and RUNS it. Same link set and the same ;-separated spelling as
# velo_cmake_library above; same reason ${CMAKE_DL_LIBS} stays unquoted,
# and the same reason it carries ${VELO_CBLAS_LINK}.
add_test(
    NAME emit_units_link_together
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/emit_link_gate.sh
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}
            ${CMAKE_SOURCE_DIR}/include
            "${VELO_RUNTIME_ARCHIVES_LIST}$<SEMICOLON>m$<SEMICOLON>pthread$<SEMICOLON>${CMAKE_DL_LIBS}$<SEMICOLON>${VELO_CBLAS_LINK}"
)
# Two emits, three compiler invocations and one run over two tiny programs;
# MEASURED under a second idle. Each step runs inside tools/memcap.sh's
# address-space cage; the ceiling is the house default rather than a tight
# fit, because the steps fork a compiler and a contended ladder is the
# configuration that matters.
set_tests_properties(emit_units_link_together PROPERTIES TIMEOUT 900)

# THE RUNTIME/TOOL BOUNDARY (docs/dev/architecture-layers.md). The runtime
# archives link alone, a program sample links on them, and that sample
# pulls every member of velo_lang_rt. Same list spelling as the two above.
# System libraries here are the runtime's own, for the whole-archive link.
add_test(
    NAME runtime_link_boundary
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/runtime_link_gate.sh
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}
            ${CMAKE_SOURCE_DIR}/include
            "${VELO_RUNTIME_ARCHIVES_LIST}$<SEMICOLON>m$<SEMICOLON>pthread$<SEMICOLON>${CMAKE_DL_LIBS}$<SEMICOLON>${VELO_CBLAS_LINK}$<SEMICOLON>${VELO_TLS_LINK_LIST}$<SEMICOLON>${VELO_METAL_LINK_LIST}"
            $<TARGET_FILE:velo_lang>
)
set_tests_properties(runtime_link_boundary PROPERTIES TIMEOUT 900
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "VELO_RUNTIME_GATE_SQLITE3=${VELO_HAVE_SQLITE3}")

# A library list a harness pastes into a link line keeps a path with a space
# one word (gitea #2353; cmake/velo_quoted_args.cmake): a fixture archive in a
# build directory named with spaces, linked through the quoted list.
add_test(
    NAME link_path_space
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_link_path_space.sh
            ${CMAKE_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}
            "${CMAKE_GENERATOR}" "${CMAKE_C_COMPILER}"
)
set_tests_properties(link_path_space PROPERTIES TIMEOUT 300
                     SKIP_RETURN_CODE 77)

# THE COMPILER QUERIES (docs/compiler-queries.md): byte goldens from two
# cwds, then a caged sweep of every stdlib module and example.
add_test(
    NAME query_goldens
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/query_gate.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR} golden
)
set_tests_properties(query_goldens PROPERTIES TIMEOUT 900)
add_test(
    NAME query_gate_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/query_gate.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR} selftest
)
set_tests_properties(query_gate_tooling PROPERTIES TIMEOUT 120)
add_test(
    NAME query_sweep
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/query_gate.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR} sweep
)
set_tests_properties(query_sweep PROPERTIES TIMEOUT 1200)

# tools/c_query.py (docs/dev/c-query.md): goldens on a fixture, then a sweep
# of the real tree against its own source. An optional tool: 77 without gcc.
add_test(
    NAME c_query_goldens
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/c_query_gate.sh
            ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR} golden
)
set_tests_properties(c_query_goldens PROPERTIES
                     TIMEOUT 300 SKIP_RETURN_CODE 77)
add_test(
    NAME c_query_sweep
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/c_query_gate.sh
            ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR} sweep
)
set_tests_properties(c_query_sweep PROPERTIES
                     TIMEOUT 600 SKIP_RETURN_CODE 77)

