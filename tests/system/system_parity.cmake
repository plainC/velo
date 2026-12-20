# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: parity tooling, apps codegen parity, stream/stop/terminal rows,
# apps ASan parity.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# tools/parity.sh tells a SIGNAL death from a returned status above 128
# (gitea #465, via GNU time's wait status): a program returning 141 on
# both backends is parity ok; a real signal on one side is exit 5.
add_test(
    NAME parity_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/parity_selftest.sh
            ${CMAKE_BINARY_DIR}
)
# Its parity-asan and parity-ubsan rows compile emitted C against
# build-asan/'s and build-ubsan/'s libs: FIXTURES_REQUIRED so the one
# writer of each has refreshed them (a stale tree links old libs against
# new emitted C; gitea #1552).
set_tests_properties(parity_tooling PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77
                     FIXTURES_REQUIRED "velo_asan_build;velo_ubsan_build"
                     ENVIRONMENT "VELO_BUILD_DIR=${CMAKE_BINARY_DIR}")

# THE VELO-WRITTEN APPS, COMPILED AND RUN. apps_velo_lower_natively above
# only checks that C came OUT of the emitter; nothing compiled it. That is
# the gap this pair closes, and it is not theoretical — `--emit-c` exits 0
# on C that does not compile, so uncompilable output passes an emission
# check by construction, and two such Blockers reached review that way.
# examples/ were already covered twice over (codegen_parity_asan below, and
# the parity suite above); apps-velo/ was covered by neither, and these are
# the biggest real programs the project has.
#
# stdin from /dev/null — NOT closed, and the difference matters. velofmt and
# velodump are filters: left attached to a terminal both backends block
# forever, and the run reports two identical hangs, which parity.sh called
# agreement until this gate was pointed at them. /dev/null is inexhaustible,
# so BOTH runs see EOF.
#
# stdin must never be a terminal here — velofmt and velodump are filters,
# and both backends would block forever. /dev/null is the DEFAULT; this gate
# passes a REAL fixture, which is safe because parity.sh opens it
# independently per run (an empty stdin would make the run half
# near-vacuous: velofmt on empty input prints 0).
# parity.sh's per-side clock scales with load; VELO_SCALE_TOTAL_CAP=3 keeps
# it at most 720 s, inside the TIMEOUT, so parity.sh names a hang.
# Three shards, so ctest runs them side by side: the two slow apps (measured
# 44 s and 20 s of the 75 s the lot takes) each alone, and every other app
# (a new one lands here) in the original case. The landq self-test has its
# own case below.
set(_apps_all "ls apps-velo/*.velo apps-velo/bible/bible.velo apps-velo/site/site.velo | grep -v '/landq_selftest\\.velo$'")
foreach(_shard "" 2of3 3of3)
    set(_needs "")
    if(_shard STREQUAL "")
        set(_name apps_velo_codegen_parity)
        set(_pick "${_apps_all} | grep -v '/loopboard_selftest\\.velo$' | grep -v '/loopboard\\.velo$'")
    elseif(_shard STREQUAL "2of3")
        set(_name apps_velo_codegen_parity_2of3)
        set(_pick "ls apps-velo/loopboard_selftest.velo")
        set(_needs apps-velo/loopboard_selftest.velo)
    else()
        set(_name apps_velo_codegen_parity_3of3)
        set(_pick "ls apps-velo/loopboard.velo")
        set(_needs apps-velo/loopboard.velo)
    endif()
    if(_needs AND NOT EXISTS ${CMAKE_SOURCE_DIR}/${_needs})
        continue()
    endif()
    add_test(
        NAME ${_name}
        COMMAND sh -c
                "cd ${CMAKE_SOURCE_DIR} && VELO_BIN=$<TARGET_FILE:velo> \\
                 VELO_PARITY_LIBDIR=$<TARGET_FILE_DIR:velo_core> \\
                 VELO_PARITY_STDIN=${CMAKE_SOURCE_DIR}/tests/system/fixtures/fmt_input.velo \\
                 LOOPBOARD_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/loopboard \\
                 VELO_PARITY_RUN_SECS=240 VELO_SCALE_TOTAL_CAP=3 \\
                 tools/parity.sh $(${_pick}) </dev/null"
    )
    set_tests_properties(${_name} PROPERTIES TIMEOUT 1800)
endforeach()

# The merge queue's self-test through the native build, a case of its own
# (the `nightly-landq` row wakes it, and landq_selftest, for landq's code).
# The same 3x cap on parity.sh's load-scaled clock as the case above.
if(EXISTS ${CMAKE_SOURCE_DIR}/apps-velo/landq.velo)
    add_test(
        NAME apps_velo_codegen_parity_landq
        COMMAND sh -c
                "cd ${CMAKE_SOURCE_DIR} && VELO_BIN=$<TARGET_FILE:velo> \
                 VELO_PARITY_LIBDIR=$<TARGET_FILE_DIR:velo_core> \
                 VELO_PARITY_RUN_SECS=240 VELO_SCALE_TOTAL_CAP=3 \
                 LANDQ_TEST_DIR=${CMAKE_BINARY_DIR}/landq-parity \
                 LANDQ_REPO=${CMAKE_SOURCE_DIR} \
                 LANDQ_CLI='$<TARGET_FILE:velo> --quiet ${CMAKE_SOURCE_DIR}/apps-velo/landq.velo' \
                 tools/parity.sh apps-velo/landq_selftest.velo </dev/null"
    )
    set_tests_properties(apps_velo_codegen_parity_landq PROPERTIES TIMEOUT 1800)
endif()

# examples/model_roundtrip.velo run to completion on both backends, with
# its ABSOLUTE expected line and exit 0: parity alone passes when both
# sides fail the same way (a refused load exits 2 on both).
add_test(
    NAME example_model_roundtrip
    COMMAND sh -c
            "cd ${CMAKE_SOURCE_DIR} && VELO_BIN=$<TARGET_FILE:velo> \
             VELO_PARITY_LIBDIR=$<TARGET_FILE_DIR:velo_core> \
             tools/parity.sh examples/model_roundtrip.velo </dev/null"
)
set_tests_properties(example_model_roundtrip PROPERTIES TIMEOUT 300
    PASS_REGULAR_EXPRESSION
    "PARITY ok \\(both 'round trip ok: 3 terms, 0\\.41999998688697815\n0', rc=0\\)")

# How a program ends when its streams do: exit 141 and a quiet stderr on
# both backends, and a fault's end reaching what a command started.
add_test(
    NAME stream_exits
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/stream_exits.sh ${CMAKE_SOURCE_DIR}
            $<TARGET_FILE:velo> $<TARGET_FILE_DIR:velo_core>
)
set_tests_properties(stream_exits PROPERTIES TIMEOUT 300)

# A signal is a graceful stop: defers, statuses, the second signal, the
# deadline and a subprocess's tree, on both backends.
add_test(
    NAME stop_signals
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/stop_signals.sh ${CMAKE_SOURCE_DIR}
            $<TARGET_FILE:velo> $<TARGET_FILE_DIR:velo_core>
)
set_tests_properties(stop_signals PROPERTIES TIMEOUT 600)
# A terminal left raw and on the alternate screen is sane again however the
# program ends: a return, a fault, a stop, a second signal, the deadline.
add_test(
    NAME term_restore
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/term_restore.sh ${CMAKE_SOURCE_DIR}
            $<TARGET_FILE:velo> $<TARGET_FILE_DIR:velo_core>
)
set_tests_properties(term_restore PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77)

# tools/term_restore_retry.sh: a failed row runs once more on a loaded host
# only (gitea #949); a fake row, no pty or velo needed.
add_test(
    NAME term_restore_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/term_restore_selftest.sh
)
set_tests_properties(term_restore_tooling PROPERTIES TIMEOUT 120)

# tools/load_scale.sh: census-style per-file clocks scale with host load,
# perf_smoke's ceiling does not (gitea #1041); a stub emitter, no velo.
add_test(
    NAME load_scale_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/load_scale_selftest.sh
)
set_tests_properties(load_scale_tooling PROPERTIES TIMEOUT 120)

# `velo --shell` at a terminal: a whole session replayed on a pty, row by
# row (the Windows twin is test_shell_console, on a real console).
add_test(
    NAME shell_session
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/shell_session.sh ${CMAKE_SOURCE_DIR}
            $<TARGET_FILE:velo>
)
set_tests_properties(shell_session PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77)
# A hanging row's processes end however the harness does.
add_test(
    NAME stop_row_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/stop_row_selftest.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(stop_row_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# THE ASan ARM FOR apps-velo. Until this slice these apps ran on EMPTY
# stdin, so natively PARSING a real file is a path that had never executed
# under a sanitizer — and codegen_parity_asan globs examples/ only. That is
# exactly CLAUDE.md's rule ("use the ASan one on every shape a gate-widening
# newly admits"); two such defects shipped past a green ladder in #60 slice
# 3. Skips visibly (77) without build-asan, like its sibling.
add_test(
    NAME apps_velo_parity_asan
    COMMAND sh -c
            "cd ${CMAKE_SOURCE_DIR} && VELO_BIN=$<TARGET_FILE:velo> \
             VELO_PARITY_STDIN=${CMAKE_SOURCE_DIR}/tests/system/fixtures/fmt_input.velo \
             tools/parity-asan.sh apps-velo/*.velo </dev/null"
)
# SKIP_RETURN_CODE, like its sibling below: parity-asan.sh exits 77 when
# there is no build-asan/, and without this that visible skip was scored as
# a FAILURE — a fresh clone's ctest went red for an environment reason, and
# a gate red for the wrong reason is one nobody reads. The comment above
# already claimed this behaviour; it was not true until here.
# FIXTURES_REQUIRED velo_asan_build: the asan_build fixture below is the
# ONE writer of build-asan/ and runs strictly before every requirer, so
# this gate is READ-ONLY: no writer is left during the test phase, so no
# RESOURCE_LOCK is needed against a parity gate linking build-asan/
# mid-rebuild.
set_tests_properties(apps_velo_parity_asan PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 1800
                     FIXTURES_REQUIRED velo_asan_build)

