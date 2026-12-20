# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: examples and apps lower natively, the apps' and the
# supervise module's own test suites,
# httpbench.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

add_test(
    NAME examples_lower_natively
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/count_native.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}/examples
)
set_tests_properties(examples_lower_natively PROPERTIES TIMEOUT 600)

# The velo-written apps (apps-velo/) sit under the same over-decline gate:
# a real app boxing silently would defeat its purpose as the self-hosting
# rehearsal.
add_test(
    NAME apps_velo_lower_natively
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/count_native.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}/apps-velo
)
set_tests_properties(apps_velo_lower_natively PROPERTIES TIMEOUT 600)

# THE LOOP BOARD'S SELF-TEST (gitea #1350), its own program (#1411) so
# the board's emitted C does not carry it. apps-velo/loopboard_selftest.velo
# serves an in-memory database on an ephemeral
# 127.0.0.1 port over its own fixture texts and walks its routes with its
# own client, checking every answer against the answers it expects; it
# prints `selftest: ok` and exits 0 only when all match. The files it
# serves and lists come from tests/fixtures/loopboard (LOOPBOARD_FIXTURES),
# whose symlinks pin the file routes' refusals.
# apps_velo_codegen_parity runs the native build of the same program.
# Needs the optional sqlite3.
if(VELO_HAVE_SQLITE3)
 if(EXISTS ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_selftest.velo)
        add_test(
            NAME loopboard_smoke
            COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
                    "selftest: ok"
                    $<TARGET_FILE:velo> --quiet
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_selftest.velo
        )
        set_tests_properties(loopboard_smoke PROPERTIES TIMEOUT 300
            ENVIRONMENT "LOOPBOARD_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/loopboard")
 endif()
    # The board modules' own tests (their sibling *_test.velo modules,
    # gitea #13), on both backends: a test that fails or diverges fails.
 if(EXISTS ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_box.velo)
        add_test(
            NAME loopboard_tests
            COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
                    "ok 0 failed, 13 passed, 0 diverged \\(13 tests"
                    $<TARGET_FILE:velo> --quiet --test --both
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_lanes.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_page.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_box.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_plan.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_issue.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_scan.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_landq.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_stats.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_reports.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_trends.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_load.velo
                    ${CMAKE_SOURCE_DIR}/apps-velo/loopboard_hygiene.velo
        )
        set_tests_properties(loopboard_tests PROPERTIES TIMEOUT 600
            ENVIRONMENT "LOOPBOARD_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/loopboard")
 endif()
endif()

# THE LOAD GOVERNOR'S RULES (gitea #1713): apps-velo/velo_load_ctl_test.velo
# on both backends, with a fake clock, a model of the kernel's load
# average and the fixture /proc tests/fixtures/velo_load/proc: TTL
# expiry, owner death by pid and start time, max-not-sum, the nproc cap,
# holding a target without oscillating, and shrinking at once.
add_test(
    NAME velo_load_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 14 passed, 0 diverged \\(14 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/apps-velo/velo_load_ctl.velo
)
set_tests_properties(velo_load_tests PROPERTIES TIMEOUT 600
    ENVIRONMENT "VELO_LOAD_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/velo_load")

# THE IDE (gitea #1362): apps-velo/ide_test.velo on both backends, the
# layout and the editor pane driven by scripted events on a
# tui.test_terminal, compared by the screen's lines.
add_test(
    NAME ide_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 22 passed, 0 diverged \\(22 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/apps-velo/ide.velo
)
# The shell-task test runs velo itself on the stand-in shells of
# tests/fixtures/ide.
set_tests_properties(ide_tests PROPERTIES TIMEOUT 600)
set_property(TEST ide_tests APPEND PROPERTY ENVIRONMENT
    "VELO_IDE_TEST_VELO=$<TARGET_FILE:velo>"
    "VELO_IDE_TEST_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/ide")

# THE BIBLE SEARCH (gitea #956): apps-velo/bible/search_test.velo on both
# backends: the prototype's own top k on the tiny fixture index for 26
# queries (every adjustment and filter), written by
# tools/bible_make_goldens.py, plus the lexical terms, emotion aliases,
# top-k order and loader.
add_test(
    NAME bible_search_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 7 passed, 0 diverged \\(7 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/apps-velo/bible/search.velo
)
set_tests_properties(bible_search_tests PROPERTIES TIMEOUT 600
    ENVIRONMENT "BIBLE_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/bible")

# THE BIBLE SEARCH SERVER (gitea #956, B3): apps-velo/bible/bible_test.velo
# on both backends: the server on an ephemeral 127.0.0.1 port over the tiny
# fixture index and its demo vectors, a client walking every route (the
# pages, each filter, the chapter view's ends, /keys.js, the JSON API, the
# 400, 404 and 405 answers, the escaping of a query and of a verse), plus
# the parameter decoding and the vectors file. The routes run natively
# here (--both); apps_velo_codegen_parity only compiles bible.velo and
# compares its usage line.
add_test(
    NAME bible_web_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 3 passed, 0 diverged \\(3 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/apps-velo/bible/bible.velo
)
set_tests_properties(bible_web_tests PROPERTIES TIMEOUT 600
    ENVIRONMENT "BIBLE_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/bible")

# VELOLANG.ORG'S SERVER (gitea #2189): apps-velo/site/site_test.velo on both
# backends: the server's answers (files, media types, caching, ETag and 304,
# gzip, the https and www redirects, the ACME challenge, health, 405), the
# path checks, the access log's lines (format, escaping, caps) and its
# logger (append, reopen, a file that cannot be opened or written), called directly
# over a tree under fs.temp_dir(); and the plain listener's keep-alive cap
# (the 10th response closes) and timeouts over a loopback port.
add_test(
    NAME site_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 15 passed, 0 diverged \\(15 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/apps-velo/site/site.velo
)
set_tests_properties(site_tests PROPERTIES TIMEOUT 600)

# VELOLANG.ORG'S ACCESS STATISTICS: apps-velo/site/sitestats_test.velo on both
# backends over the fixture log tests/fixtures/sitestats (every agent class
# and source group, a 404, an unparsed line): the golden summary, a gzip
# rotation made from it, the date range, the line parser's refusals, and the
# HTML report's escaping of what a client wrote.
add_test(
    NAME sitestats_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 11 passed, 0 diverged \\(11 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/apps-velo/site/sitestats.velo
)
set_tests_properties(sitestats_tests PROPERTIES TIMEOUT 600
    ENVIRONMENT "SITESTATS_FIXTURES=${CMAKE_SOURCE_DIR}/tests/fixtures/sitestats")

# THE MERGE QUEUE'S SELF-TEST (gitea #1569): apps-velo/landq_selftest.velo
# empties and works in LANDQ_TEST_DIR, a directory of the build tree, and
# checks the ticket store through landq's own CLI dispatch (numbering,
# idempotent resubmit, supersede, refusals, cancel, positions, the ETA,
# numbering, and LANDQ_CLI's processes racing on one tag), then the
# daemon against a fake git repository it builds there (green, red,
# conflicts, empty picks, master moving, crash and signal resumes, the
# archive; it needs git, else says it skipped them),
# the capacity model, the growth detector and the weekly report, and
# LANDQ_SCAN's landq rows (tools/board_scan.sh --landq). LANDQ_REPO
# names the repository whose tools/landq_regen.sh runs the fake repo's
# regenerations and whose tools/landq_regen.tsv is checked.
# apps_velo_codegen_parity runs the native build of the same program in a
# directory of its own.
if(EXISTS ${CMAKE_SOURCE_DIR}/apps-velo/landq_selftest.velo)
    add_test(
        NAME landq_selftest
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
                "selftest: ok"
                $<TARGET_FILE:velo> --quiet
                ${CMAKE_SOURCE_DIR}/apps-velo/landq_selftest.velo
    )
    set_tests_properties(landq_selftest PROPERTIES TIMEOUT 900
        ENVIRONMENT "LANDQ_TEST_DIR=${CMAKE_BINARY_DIR}/landq-selftest;LANDQ_CLI=$<TARGET_FILE:velo> --quiet ${CMAKE_SOURCE_DIR}/apps-velo/landq.velo;LANDQ_SCAN=${CMAKE_SOURCE_DIR}/tools/board_scan.sh;LANDQ_REPO=${CMAKE_SOURCE_DIR}")
endif()

# THE FIXED-DURATION MODE (gitea #914): `--duration MS` runs the clients
# for a time instead of a request count. tools/run_expect.sh gates the
# exit status AND a regex over the output (ctest's own regex would replace
# the status): the duration header, at least ten requests and none failed,
# then the spread line. N is 1, so only the deadline can produce ten
# requests; a run that ignores it makes four.
add_test(
    NAME httpbench_duration_smoke
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "clients +4 for 500 ms.*ok +[1-9][0-9]+ +failed +0[^0-9].*spread +[0-9]+ to [0-9]+ requests per client"
            $<TARGET_FILE:velo> --quiet ${CMAKE_SOURCE_DIR}/apps-velo/httpbench.velo
            --duration 500 --self 4 1
)
set_tests_properties(httpbench_duration_smoke PROPERTIES TIMEOUT 300)


# THE SUPERVISE MODULE UNDER VIRTUAL TIME (gitea #74): its @test module on
# both backends; the restart window slides (a window that resets would not
# give up) and a supervisor returns once no child is live.
add_test(
    NAME supervise_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "ok 0 failed, 2 passed, 0 diverged \\(2 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/tests/fixtures/supervise/supervise_window_test.velo
)
set_tests_properties(supervise_tests PROPERTIES TIMEOUT 600)

# THE TIME MODULE UNDER VIRTUAL TIME (gitea #1984): `time.sleep(d)`, lowered
# or run as the module's task, takes exactly its time on both backends, and
# a Domain deadline or a cancel cuts it at that instant.
add_test(
    NAME time_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "[.][.][.] ok [(]native: declined[)].*0 failed, 5 passed, 0 diverged, 1 declined \\(5 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/tests/fixtures/time/time_sleep_test.velo
)
set_tests_properties(time_tests PROPERTIES TIMEOUT 600)

# THE PERIODIC MODULE UNDER VIRTUAL TIME (gitea #24, PT-S3b): fixed rate and
# fixed delay, COLLAPSE and CATCH_UP, the missed counts, the first tick at
# once; datetime's wait_until and next_daily (PT-S4); periodic.ticker over
# Every, Daily and a finite schedule (PT-S5); on both backends.
add_test(
    NAME periodic_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/run_expect.sh
            "0 failed, 15 passed, 0 diverged \\(15 tests"
            $<TARGET_FILE:velo> --quiet --test --both
            ${CMAKE_SOURCE_DIR}/tests/fixtures/periodic/periodic_test.velo
)
set_tests_properties(periodic_tests PROPERTIES TIMEOUT 600)
