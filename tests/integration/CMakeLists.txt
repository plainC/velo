# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "test_*.c")

# test_lang_emit_lib is registered by hand below: it links a GENERATED
# translation unit alongside its own source, which the uniform one-source
# add_velo_test cannot express. test_lang_astexport (gitea #350 S5) links the
# same astpass unit for its shape tables.
list(REMOVE_ITEM TEST_SOURCES
     ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_emit_lib.c
     ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_astexport.c
     ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_opaque_census_pass.c)

# test_shell_velo_command is registered by hand for the same reason (it links a
# GENERATED module unit); it uses open_memstream, POSIX only.
# test_shell_command_oom links a generated module unit too
# (emit_module/voom.velo) and caps its address space with setrlimit.
list(REMOVE_ITEM TEST_SOURCES
     ${CMAKE_CURRENT_SOURCE_DIR}/test_shell_velo_command.c
     ${CMAKE_CURRENT_SOURCE_DIR}/test_shell_pipeline.c
     ${CMAKE_CURRENT_SOURCE_DIR}/test_shell_command_oom.c
     ${CMAKE_CURRENT_SOURCE_DIR}/test_module_park.c
     ${CMAKE_CURRENT_SOURCE_DIR}/test_module_stage.c)

if(WIN32)
    # test_shell uses pipe/dup2/STDIN_FILENO to redirect stdio — POSIX only.
    list(REMOVE_ITEM TEST_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/test_shell.c)
endif()

# Integration tests grouped by the highest layer they exercise. The shell test
# drives the REPL task and runs the builtin commands, so it needs the apps
# layer; the ptrie/hashmap/json tests need the
# collections/formats layer; the rest run against the core runtime alone.
set(VELO_SHELL_TESTS
    test_eval_command
    test_shell
    test_shell_kill
    test_shell_nursery_kill
    test_shell_ps_velo
    test_shell_top
    test_module_stage_echo)

set(VELO_LIB_TESTS
    test_hashmap_resize
    test_lisp_job
    test_ptrie_gc
    test_ptrie_writer
    test_ptrie_writer_xthread
    test_task_mailbox)

# The served Dict's runtime (velo_lang_rt) on a multi-core cluster.
set(VELO_LANG_RT_TESTS
    test_lang_served_xcore
    test_par_fill)

if(NOT WIN32)
    add_velo_test(test_shell_pipeline
                  ${CMAKE_CURRENT_SOURCE_DIR}/test_shell_pipeline.c
                  TRUE velo_apps)
endif()

foreach(SOURCE_FILE ${TEST_SOURCES})
    get_filename_component(TEST_NAME ${SOURCE_FILE} NAME_WE)

    if(TEST_NAME IN_LIST VELO_SHELL_TESTS)
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} TRUE velo_apps)
    elseif(TEST_NAME IN_LIST VELO_LIB_TESTS)
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} TRUE velo_lib)
    elseif(TEST_NAME IN_LIST VELO_LANG_RT_TESTS)
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} TRUE velo_lang_rt)
    else()
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} TRUE velo_core)
    endif()
endforeach()
# 20000 cross-core round trips each: a loaded box takes minutes over them, and
# the tests' own no-progress guards are what catch a lost wake.
set_tests_properties(test_work_stealing_backoff test_future_system
                     test_lang_served_xcore PROPERTIES TIMEOUT 900)
# test_io_multiplexing reads the TCP table (GetTcpTable) on Windows: its
# wakeup-pair teardown must leave no TIME_WAIT port.
if(WIN32)
    target_link_libraries(test_io_multiplexing PRIVATE iphlpapi)
endif()

# --- test_lang_emit_lib: `velo --emit-lib` end to end -------------------------
#
# The only test that COMPILES generated C into itself. `velo --emit-lib` runs at
# BUILD time over emit_lib/mathkit.velo, writing the unit and its generated
# header into the build directory; both are then inputs to the test binary, so
# a header that disagrees with its unit fails the build instead of miscalling
# at run time. That coupling is the point — see the file's own doc comment.
#
# The two commands that produce them are NOT hand-rolled here any more:
# velo_add_library() (cmake/VeloLibrary.cmake, EMB2) is the shipped spelling,
# so this test is also the IN-TREE arm's pin — every ladder run exercises the
# `TARGET velo` branch, its dependency edges and its link set. What the test
# links changes shape but not content: `mathkit_velo` PUBLIC-links velo_lang_rt
# and PUBLIC-exports the generated header's directory, which is exactly the set
# this block used to spell by hand.
#
# The guard is CROSS-COMPILING, not UNIX. It used to be UNIX because the emit
# step redirected stdout through a shell; VeloEmitLib.cmake removed the shell,
# and what is left is the real constraint — the emitter has to RUN on the build
# host, which a velo.exe produced by the MinGW toolchain cannot. (A cross build
# CAN use velo_add_library: point VELO_EXECUTABLE at a native velo. That is the
# out-of-tree seam, and tools/cmake_lib_gate.sh exercises it.)
# A STRICT generated unit: compiled with tools/codegen_parity.cflags plus
# -Werror=unused-function, where the compiler takes them. An --emit-lib or
# --emit-module unit drops every helper nothing calls (the helper GC,
# src/velo/lang/codegen_gc.c) and carries no suppression, so a helper the GC
# kept unused fails the build. Only the units named: the other fixtures' bodies
# trip classes the flags file demotes (unused-but-set-variable), which say
# nothing about the helpers.
function(velo_strict_unit target)
    if(NOT MSVC)
        file(STRINGS ${CMAKE_SOURCE_DIR}/tools/codegen_parity.cflags
             _strict_cflags REGEX "^-")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     ${CMAKE_SOURCE_DIR}/tools/codegen_parity.cflags)
        target_compile_options(${target} PRIVATE ${_strict_cflags}
                               -Werror=unused-function)
    endif()
endfunction()

if(NOT CMAKE_CROSSCOMPILING)
    velo_add_library(mathkit_velo
                     ${CMAKE_CURRENT_SOURCE_DIR}/emit_lib/mathkit.velo)
    # mathkit.velo reaches ONE host symbol through `@extern[header=
    # "mathkit_host.h"]` (the re-entrancy pin, gitea #350 S1), so the generated
    # unit `#include`s that header: it lives beside the fixture, and this is
    # the path that resolves it. PRIVATE — the host test includes it by its
    # own path, and nothing else should see it.
    target_include_directories(mathkit_velo PRIVATE
                               ${CMAKE_CURRENT_SOURCE_DIR}/emit_lib)

    # The infallible twin (emit_lib/strkit.velo): its unit has no fault-site
    # table, so its by-reference wrappers take the position-less latch arm no
    # other fixture emits. Linked into the same test binary.
    velo_add_library(strkit_velo
                     ${CMAKE_CURRENT_SOURCE_DIR}/emit_lib/strkit.velo)
    target_include_directories(strkit_velo PRIVATE
                               ${CMAKE_CURRENT_SOURCE_DIR}/emit_lib)

    # The SUM fixture (emit_lib/astpass.velo, gitea #350 S4): a velo pass over
    # the curated `ast` module — every ast field shape crosses, the two sums
    # (Expr/Stmt) and List[sum] included. Its VM twin (astpass_main.velo) is
    # run by tests/system/run_tests.py against emit_lib/astpass.expected; the
    # host test diffs its own printout against the SAME file, which is the
    # VM/native agreement pin — hence the file's path is handed to the test.
    velo_add_library(astpass_velo
                     ${CMAKE_CURRENT_SOURCE_DIR}/emit_lib/astpass.velo)

    # The NAMES fixture (emit_lib/namekit.velo, gitea #1051): exports named
    # like the unit's private helpers.
    velo_add_library(namekit_velo
                     ${CMAKE_CURRENT_SOURCE_DIR}/emit_lib/namekit.velo)

    # namekit is compiled strict (velo_strict_unit below): an --emit-lib unit
    # promises no unused-function warning, so a redefined helper, an unused
    # table or a helper the GC failed to drop fails the build.
    velo_strict_unit(namekit_velo)

    add_executable(test_lang_emit_lib
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_emit_lib.c)
    target_compile_definitions(test_lang_emit_lib PRIVATE
        VELO_ASTPASS_EXPECTED="${CMAKE_CURRENT_SOURCE_DIR}/emit_lib/astpass.expected")
    target_link_libraries(test_lang_emit_lib
                          PRIVATE mathkit_velo strkit_velo astpass_velo
                                  namekit_velo unity)
    add_test(NAME test_lang_emit_lib COMMAND test_lang_emit_lib)
    set_tests_properties(test_lang_emit_lib PROPERTIES TIMEOUT 120)

    # The astvalue BRIDGE (gitea #350 S5): astpass's generated SHAPE TABLES
    # drive velo/lang/exportvalue.c's generic VM-value <-> mirror converter,
    # and the `velo_astexport_*` wrappers compose it with astvalue.c. Links the
    # same astpass unit (its header carries the tables under test) and sweeps
    # the examples/ + apps-velo/ corpus through ast_roundtrip.c's bridge leg —
    # hence the repo root. Its own binary, so a shape-table defect is named by
    # this test and not buried among the S1-S4 host cases.
    add_executable(test_lang_astexport
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_astexport.c)
    target_compile_definitions(test_lang_astexport PRIVATE
        VELO_REPO_ROOT="${PROJECT_SOURCE_DIR}")
    target_link_libraries(test_lang_astexport PRIVATE astpass_velo velo_lang unity)
    add_test(NAME test_lang_astexport COMMAND test_lang_astexport)
    # The corpus leg loads ~200 programs through the real loader (an engine
    # per load) and runs the checker on each: measured well inside this on an
    # idle box, with ASan-tier headroom (the loader's engines are the cost,
    # not the bridge).
    set_tests_properties(test_lang_astexport PROPERTIES TIMEOUT 600)
endif()

# --- test_lang_opaque_census_pass: the first velo-written pass (gitea #351) --
#
# The agreement gate for src/velo/lang/passes/opaque_census.velo: its
# CHECKED-IN generated unit is part of velo_lang, so — unlike the two tests
# above — nothing is emitted at build time and no CROSSCOMPILING guard is
# needed (the corpus listing is POSIX, and the test IGNOREs itself on Windows).
# Sweeps the whole corpus (examples/, apps-velo/, modules/, bench/, the
# stdlib, and every tests/lang_cases block) through BOTH census
# implementations and requires identical output per program; see the file's
# own header and docs/lang/passes.md. ~4300 lang_cases blocks each go through
# the real loader (an engine per load) and the checker — that, not the pass,
# is the cost; measured well inside this timeout idle, with ASan-tier room.
add_executable(test_lang_opaque_census_pass
               ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_opaque_census_pass.c)
target_compile_definitions(test_lang_opaque_census_pass PRIVATE
    VELO_REPO_ROOT="${PROJECT_SOURCE_DIR}")
target_link_libraries(test_lang_opaque_census_pass PRIVATE velo_lang unity)
add_test(NAME test_lang_opaque_census_pass
         COMMAND test_lang_opaque_census_pass)
set_tests_properties(test_lang_opaque_census_pass PROPERTIES TIMEOUT 900)
# Under TSan the same sweep took 696 s alone and caged (2026-12-01), so the 900 s
# clock fails it whenever it shares the box.
if(CMAKE_BUILD_TYPE STREQUAL "SanitizeThread")
    set_tests_properties(test_lang_opaque_census_pass PROPERTIES TIMEOUT 1800)
endif()

# --- test_shell_velo_command: `velo --emit-module` end to end (EMB3) ----------
#
# The second test that COMPILES generated C into itself, and the first that
# runs it as a TASK. velo_add_module() (cmake/VeloModule.cmake) emits
# modules/vhello/vhello.velo at BUILD time and wraps the unit in a static
# library; the test links it and registers the manifest by name. So this is
# also the in-tree pin for that function — every ladder run exercises its
# `TARGET velo` branch, its two dependency edges (a codegen change re-emits)
# and its link set.
#
# The fixture is modules/vhello/vhello.velo, the SHIPPED example module, not a
# private copy: `-DVELO_MODULES=vhello` and this test then package the same
# source through the same emitter, so a break in one is a break in both.
#
# Two guards, and they are different rules:
#   CROSS-COMPILING — the emitter has to RUN on the build host, exactly as
#     test_lang_emit_lib records. (A cross build CAN use velo_add_module: point
#     VELO_EXECUTABLE at a native velo.)
#   WIN32 — the test drives the REPL through pipe/dup2/STDIN_FILENO, which is
#     what excludes test_shell on Windows too.
#
# EMB4 adds ONE more module: emit_module/vprobe.velo, a private fixture rather
# than a shipped example because it faults by design. It carries all three
# output-contract probes (a plain print, a `file=` print, and a fault) in one
# program.
#
# THE ONE-FALLIBLE-UNIT CEILING IS GONE (H2), and what replaced it is worth
# stating precisely because the constraint shaped the fixtures above. Every
# fallible unit used to emit an EXTERNAL velo_cg_fault_site() — the seam the
# `--emit-c` driver reads a fault's POSITION through — so a second one was a
# duplicate definition and `ld` refused; vprobe is one module carrying three
# probes because of it. `--emit-module` and `--emit-lib` emit that accessor
# `static`. So:
#
#   ALLOWED NOW — any number of generated MODULE units in one binary, fallible
#     or not, PROVIDED their programs share no top-level task NAME **or carry
#     distinct `@abi[prefix=...]` prefixes**.
#     emit_module/vfault.velo is the explicit pin: it and vprobe are both
#     fallible and both link into test_shell_velo_command below. Note that
#     since H3 an arena-using module unit is fallible ANYWAY, so vhello and
#     vargs are too — vfault exists so the property keeps a NAMED pin rather
#     than an incidental one.
#   THE NAME COLLISION WAS THE `velo_user_` PREFIX, and it governed module
#     units too — measured, not assumed: an emitted module's ENTRY task is
#     `static velo_user_main___I___run`, but its other top-level tasks are NOT, so two
#     modules each declaring `task helper(...)` failed with `multiple
#     definition of velo_user_helper`. `@abi[prefix="myns"]` (the other gitea #6
#     leftover, and its naming round is R13 in docs/lang/naming.md) makes the
#     prefix per-unit, so a colliding pair now links. The four fixtures here
#     still happen not to collide (only vhello has a helper, named `total`),
#     and they are deliberately left UNPREFIXED so this binary keeps exercising
#     the DEFAULT namespace; the prefixed pair is pinned where it can also be
#     RUN, in tools/emit_link_gate.sh arm 2 — which carries its own negative
#     control (the same two programs without the attribute must still fail to
#     link, or arm 2 proves nothing).
#   STILL NOT ALLOWED — two `--emit-c` PROGRAM units: each keeps the external
#     accessor for its driver, and each has a `main`, so one per binary is the
#     shape by construction. That one is not a naming problem and no prefix
#     touches it. Two `--emit-lib` units are now allowed on the same terms as
#     modules.
#
# EMB5 adds the third: emit_module/vargs.velo, whose `main` declares the
# `args: str` parameter. It is a separate fixture rather than a change to
# vhello because vhello is simultaneously the COMPATIBILITY pin — a `main()`
# module keeps working, and keeps ignoring a line the shell hands it — and one
# file cannot demonstrate both halves of that.
if(NOT CMAKE_CROSSCOMPILING AND NOT WIN32)
    velo_add_module(vhello_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/../../modules/vhello/vhello.velo)
    velo_add_module(vprobe_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vprobe.velo)
    velo_add_module(vargs_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vargs.velo)
    # H2's pin: a SECOND explicitly-fallible module unit beside vprobe.
    velo_add_module(vfault_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vfault.velo)
    # H3's fixture: a command that allocates without bound.
    velo_add_module(voom_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/voom.velo)
    # Module tasks that suspend, run on a host engine (gitea #338).
    velo_add_module(vpark_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vpark.velo)

    add_executable(test_shell_velo_command
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_shell_velo_command.c)
    # tests/ for test_helpers.h (the stdout-capture seam). include/ and the
    # unity headers arrive as usage requirements of the linked targets; this is
    # the one path add_velo_test would have supplied and a hand-registered
    # target does not.
    target_include_directories(test_shell_velo_command PRIVATE
                               ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(test_shell_velo_command
                          PRIVATE vhello_velo vprobe_velo vargs_velo vfault_velo
                                  velo_apps unity)
    add_test(NAME test_shell_velo_command COMMAND test_shell_velo_command)
    set_tests_properties(test_shell_velo_command PROPERTIES TIMEOUT 120)

    # H3: its own binary because it lowers RLIMIT_AS process-wide and
    # permanently — a case in the binary above would starve every case after
    # it. POSIX-only like its neighbour (a native emitter, and setrlimit).
    add_executable(test_shell_command_oom
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_shell_command_oom.c)
    target_link_libraries(test_shell_command_oom
                          PRIVATE voom_velo vhello_velo vpark_velo velo_apps
                                  unity)
    add_test(NAME test_shell_command_oom COMMAND test_shell_command_oom)
    set_tests_properties(test_shell_command_oom PROPERTIES TIMEOUT 120
                         SKIP_RETURN_CODE 77)

    # A stage's thread, descriptors and broken pipe. POSIX like its neighbours:
    # the module is emitted at build time.
    velo_add_module(vrelay_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vrelay.velo)
    velo_add_module(vyes_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vyes.velo)
    velo_add_module(vyesfile_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vyesfile.velo)
    # An `@extern` handle's type guard in a strict unit: it must add no
    # unused-function warning (clang flags an uncalled `static inline` too).
    velo_add_module(vhandle_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vhandle.velo)
    velo_strict_unit(vhandle_velo)
    # gcc never warned about an uncalled `static inline`; clang does, so the
    # unit is also syntax-checked with clang when one is installed (skip 77
    # otherwise).
    find_program(VELO_CLANG NAMES clang clang-21 clang-20 clang-19 clang-18)
    file(STRINGS ${CMAKE_SOURCE_DIR}/tools/codegen_parity.cflags
         _clang_cflags REGEX "^-")
    if(VELO_CLANG AND NOT MSVC)
        add_test(NAME handle_pin_clang
                 COMMAND ${VELO_CLANG} ${_clang_cflags} -Werror=unused-function
                         -I${CMAKE_SOURCE_DIR}/include
                         -I${CMAKE_BINARY_DIR}/include -fsyntax-only
                         ${CMAKE_CURRENT_BINARY_DIR}/vhandle_velo.velo.dir/vhandle.c)
    else()
        add_test(NAME handle_pin_clang COMMAND sh -c "exit 77")
    endif()
    set_tests_properties(handle_pin_clang PROPERTIES SKIP_RETURN_CODE 77
                         TIMEOUT 120)
    add_executable(test_module_stage
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_module_stage.c)
    target_include_directories(test_module_stage PRIVATE
                               ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(test_module_stage
                          PRIVATE vrelay_velo vyes_velo vyesfile_velo vpark_velo vhandle_velo
                                  velo_apps
                                  unity)
    add_test(NAME test_module_stage COMMAND test_module_stage)
    set_tests_properties(test_module_stage PROPERTIES TIMEOUT 120)

    velo_add_module(vparklist_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vparklist.velo)
    velo_add_module(vparkdom_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vparkdom.velo)
    velo_add_module(vparkdomarg_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vparkdomarg.velo)
    velo_add_module(vparkcancel_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vparkcancel.velo)
    velo_add_module(vparkfault_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vparkfault.velo)
    velo_add_module(vparkerror_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vparkerror.velo)
    velo_add_module(vmulti_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vmulti.velo)
    # The strict --emit-module unit: its error struct's copy and the sum-slot
    # helpers are written and never called, so the helper GC must drop them.
    velo_strict_unit(vmulti_velo)
    velo_add_module(vmultiabi_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vmultiabi.velo)
    velo_add_module(vresstatus_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vresstatus.velo)
    velo_add_module(vresfault_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vresfault.velo)
    velo_add_module(vreserror_velo
                    ${CMAKE_CURRENT_SOURCE_DIR}/emit_module/vreserror.velo)
    add_executable(test_module_park
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_module_park.c)
    target_include_directories(test_module_park PRIVATE
                               ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(test_module_park
                          PRIVATE vpark_velo vparklist_velo vparkdom_velo
                                  vparkdomarg_velo vparkcancel_velo
                                  vparkfault_velo vparkerror_velo vmulti_velo
                                  vmultiabi_velo vresstatus_velo
                                  vresfault_velo vreserror_velo velo_apps unity)
    add_test(NAME test_module_park COMMAND test_module_park)
    set_tests_properties(test_module_park PROPERTIES TIMEOUT 120)
endif()

# The nightly label (gitea #962): tools/nightly_set.txt.
velo_label_nightly()
