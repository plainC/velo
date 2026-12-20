# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: tooling self-tests (tidy, api docs, scratch, ladder, nightly,
# board, bindings).
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# tools/tidy_diff_filter.py: the diff-scoped tidy drops (and names) a
# changed .c absent from the compile database.
add_test(
    NAME tidy_diff_filter_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tidy_diff_filter_selftest.sh
)
set_tests_properties(tidy_diff_filter_tooling PROPERTIES
    TIMEOUT 600 SKIP_RETURN_CODE 77)

# EVERY PUBLIC DECLARATION IN THE STDLIB MUST CARRY A DOCSTRING (gitea
# #54 slice a). The checker's own docstring nag never fires for a
# body-less `@extern`/`@native` declaration — almost everything the
# stdlib exports is exactly that, and there is no syntax for one to
# carry a `"""..."""` in the first place (no body to lift one out of).
# This is the existing `#`-comment convention (debug.velo is the fullest
# example) made a hard ladder failure for the stdlib specifically, never
# for a user program: tools/check_api_documented.sh is a text scan, not
# a language change. A leading-`_` name is module-private (naming.md,
# #27, ENFORCED) and is exempt. Needs no compiler: awk, over
# src/velo/lang/stdlib/*.velo.
add_test(
    NAME api_documented
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_api_documented.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(api_documented PROPERTIES TIMEOUT 600)

# ...and its self-test, on the cases_gate_tooling pattern: a new gate is a
# claim until its bug is replanted. Runs entirely against throwaway
# corpora under mktemp, never the real stdlib.
add_test(
    NAME api_documented_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/api_documented_selftest.sh
)
set_tests_properties(api_documented_tooling PROPERTIES TIMEOUT 600)

# THE API DOCUMENT ITSELF (gitea #54 slice b): builds a browsable Doxygen
# tree over BOTH include/velo (the C runtime's own existing doxygen
# comments, parsed natively) and src/velo/lang/stdlib/*.velo (run through
# tools/velodoc_filter.sh, which makes doxygen's Python parser accept a
# velo file -- see the repo-root Doxyfile's header for the full
# argument). OPTIONAL like build-asan/build-tsan's compile gates, NEVER
# a hard ladder dependency (CLAUDE.md): skips loudly-but-harmlessly (77)
# without a `doxygen` binary, fails loudly (1) only when doxygen itself
# errors OR -- doxygen is lenient almost to a fault, and a missing/
# renamed INPUT is only a WARNING that still exits 0 with a valid empty
# doc, measured directly -- when the generated tree is missing a page
# from EITHER input set. Generated HTML goes under
# ${CMAKE_BINARY_DIR}/apidoc, never checked in (.gitignore's `build/`
# entry already covers every build dir this could run in).
add_test(
    NAME api_doc_build
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/gen_api_doc.sh
            ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}
)
set_tests_properties(api_doc_build PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# ...and its self-test: a doc pipeline that always "succeeds" proves
# nothing (api_documented_selftest.sh's own rule, restated here). Builds
# a throwaway corpus under mktemp and runs the REAL filter+doxygen
# pipeline over it, asserting the generated HTML contains a known
# docstring's text for one row per mechanism class the filter has to
# get right (an @extern row's hoisted comment, a bodied task's own
# docstring, a struct's docstring) -- then the mandatory teeth proof:
# drop the extern row's comment and the same text must vanish from a
# fresh run of the same pipeline. Skips 77 without doxygen, same as its
# sibling above.
add_test(
    NAME api_doc_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/api_doc_selftest.sh
)
set_tests_properties(api_doc_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# The scratch tooling guards the directory reviewers keep in-flight work
# in, and its first review found TWO argument-handling defects that were
# guards unable to fail: a typo'd age (`scratch_gc.sh 24h`) escalating to
# "delete everything, including copies in use", and a tmpfs warning that
# no caller ever invoked. Both replant into failures here. The suite runs
# entirely inside its own mktemp sandbox — it never touches the real
# VELO_SCRATCH, so it cannot eat somebody's review copy.
add_test(
    NAME scratch_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/scratch_selftest.sh
)
set_tests_properties(scratch_tooling PROPERTIES TIMEOUT 600
                     ENVIRONMENT "VELO_BUILD_DIR=${CMAKE_BINARY_DIR}")

# The caged teeth runner (tools/teeth_run.sh + tools/memcap.sh +
# tools/teeth_lib.sh). Its whole value is three REFUSALS — a stale binary,
# a memory runaway, a clock overrun — and a refusal that cannot fire is
# worth less than none, because the workflow then trusts it. The tool
# exists because two teeth-checks reported a CONFIDENT WRONG ANSWER while
# nothing errored (a preserved-mtime restore made the rebuild a silent
# no-op), and because the host was OOM-killed three times in a week by
# runs nothing bounded but a clock. Every guard replants into a failure
# here: neuter the binary-freshness check and the stale-binary cases go
# red, the cgroup verdict and the runaway cases, the ASan refusal and the
# instrumented-run case. (Named by title, not by number: the numbering
# has been restated wrongly twice as cases were inserted, and a stale map
# is worse than none.) Runs entirely inside
# its own mktemp sandbox against -d copies — it makes no repo copy and
# never touches the real VELO_SCRATCH.
add_test(
    NAME teeth_run_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/teeth_run_selftest.sh
)
set_tests_properties(teeth_run_tooling PROPERTIES TIMEOUT 600)

# scripts/green-stamp.sh (gitea #401 A): the stamp is PATH-INDEPENDENT
# (same content + options at two clone paths -> same stamp) yet STRICT (a
# changed option, compiler, build type, out-of-tree path or tracked file
# still moves it). Runs in its own mktemp sandbox; makes no repo copy.
add_test(
    NAME green_stamp_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/green_stamp_selftest.sh
)
set_tests_properties(green_stamp_tooling PROPERTIES TIMEOUT 120)

# The DOCS TIER (gitea #1253) end to end: verify.sh --fast/--land and the
# pre-commit hook in a throwaway repo with logging shims for cmake and
# ctest. A docs-only diff runs the doc gates and builds nothing, a doc a
# built test reads builds, the docs-only stamp is trusted only on the
# HEAD it was proved on, and a deferred test that CMake would still run
# stops verify before the suite.
# (Needs tools/ladder_stats.sh, which the public export leaves out.)
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/ladder_stats.sh)
    add_test(
        NAME docs_tier_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/docs_tier_selftest.sh
    )
    set_tests_properties(docs_tier_tooling PROPERTIES TIMEOUT 120)
endif()

# tools/fixture_fresh_selftest.sh (gitea #1672): tools/ctest_exclude.sh
# keeps a fixture setup a running test requires, and a build-asan stamped
# with another tree is refused by every case that skips the rebuild
# (asan_rebuild.sh --check, VELO_ASAN_NO_REBUILD=1).
add_test(
    NAME fixture_fresh_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/fixture_fresh_selftest.sh
)
set_tests_properties(fixture_fresh_tooling PROPERTIES
                     TIMEOUT 300 SKIP_RETURN_CODE 77)

# tools/ladder_paths.{sh,tsv} (`verify.sh --land`'s path-rule table): each
# deferred group wakes on its paths and only them, the docs tier's rows,
# the _WIN32 content rule, --base, --cached; and, given this build dir, every
# group's regex names a real case and no case sits in two groups (a renamed
# test would otherwise fall silently into the base set or out of its group),
# and tools/ctest_exclude.sh turns a joined regex CMake cannot compile into
# test names.
# (Needs tools/ladder_stats.sh, which the public export leaves out.)
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/ladder_stats.sh)
    add_test(
        NAME ladder_paths_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ladder_paths_selftest.sh
    )
    set_tests_properties(ladder_paths_tooling PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "VELO_SELFTEST_BUILD_DIR=${CMAKE_BINARY_DIR}")
endif()

# tools/tidy_affected.py (the full ladder's affected-TU tidy): a finding
# planted only in a header is reached through its includer, a .c change
# tidies its own TU, a config change never widens the plan (only the
# nightly tidies the whole tree), a missing depfile makes that TU affected,
# only an uncomputable diff answers mode=full, a docs-only diff tidies
# nothing.
add_test(
    NAME tidy_affected_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tidy_affected_selftest.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(tidy_affected_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# tools/upstream_base.sh (the base every diff-scoped gate measures a lane
# against): the pushed gitea/master wins over a cherry-picked local master
# when it is nearer HEAD, never past the lane's own fork point.
add_test(
    NAME upstream_base_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/upstream_base_selftest.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(upstream_base_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# tools/ctest_floor.sh (the ladder refuses a ctest below 3.21 in one line)
# against a stub ctest on PATH for each version (gitea #883).
add_test(
    NAME ctest_floor_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ctest_floor_selftest.sh
)
set_tests_properties(ctest_floor_tooling PROPERTIES TIMEOUT 60)

# tools/nightly_set.txt is exactly the cases labelled `nightly`, and the
# `nightly-*` rows of tools/ladder_paths.tsv wake exactly those (gitea
# #962); drift against `ladder_stats.sh nightly-set` is printed, not failed.
# A ctest case new against the upstream base must be placed in the list
# (tools/check_new_cases.sh: a fresh configure of each side, about 2 s).
add_test(
    NAME nightly_labels
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_nightly_labels.sh
            ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}
)
set_tests_properties(nightly_labels PROPERTIES TIMEOUT 120)

# tools/smoke_cases.tsv names only real cases, each with a reason, and the
# Unity smoke filter (tests/test_smoke.c) and run_tests.py's --smoke run
# exactly a binary's or a group's listed cases under VELO_TEST_SMOKE
# (gitea #1951).
add_test(
    NAME smoke_cases
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_smoke_cases.sh ${CMAKE_SOURCE_DIR}
)
set_tests_properties(smoke_cases PROPERTIES TIMEOUT 120)
add_test(
    NAME smoke_cases_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_smoke_cases_selftest.sh
            $<TARGET_FILE:test_arena> $<TARGET_FILE:velo> ${Python3_EXECUTABLE}
)
set_tests_properties(smoke_cases_tooling PROPERTIES TIMEOUT 120)

# Every rule of that gate and of the new-case check, on a compiler-less fake
# project in a git repo of its own (about 2 s).
add_test(
    NAME nightly_labels_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_nightly_labels_selftest.sh
)
set_tests_properties(nightly_labels_tooling PROPERTIES TIMEOUT 120)

# The box clocks (tools/box_clocks.tsv): tools/box_clock.sh's factor, the
# configure-time scaling of every case's TIMEOUT and run_tests.py's system
# default, on fresh configures of this tree (about 4 s).
add_test(
    NAME box_clocks_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/box_clocks_selftest.sh
            ${Python3_EXECUTABLE}
)
set_tests_properties(box_clocks_tooling PROPERTIES TIMEOUT 120)

# tools/nightly.sh: a green ladder files nothing, a red one under --dry-run
# prints the issue it would file, no token is read or printed, no curl call;
# tools/nightly_reports.sh keeps each run (this box's and the Mac's it
# pulls), never overwriting one, the newest N per platform.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/nightly_selftest.sh)
    add_test(
        NAME nightly_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/nightly_selftest.sh
    )
    set_tests_properties(nightly_tooling PROPERTIES TIMEOUT 120)
endif()

# tools/windows_nightly.sh, ssh and scp stubbed: the verdict of a green, a
# red, an unsynced, an unbuilt, an unpushed and a busy-box run; a red one
# filed once, its token on curl's stdin only; the run lock.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/windows_nightly_selftest.sh)
    add_test(
        NAME windows_nightly_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/windows_nightly_selftest.sh
    )
    set_tests_properties(windows_nightly_tooling PROPERTIES TIMEOUT 120)
endif()

# tools/transcript_stats.py over fixture transcripts: the rows per week,
# lane and kind (a reviewer counted for its lane), and no transcript text
# in the TSV.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/transcript_stats_selftest.sh)
    add_test(
        NAME transcript_stats_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/transcript_stats_selftest.sh
    )
    set_tests_properties(transcript_stats_tooling PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# tools/board_scan.sh's lqdiff rows over a sandbox repo and landq dir:
# a ticket's net diff, a lone commit, a commit not in the repo.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/board_scan_selftest.sh)
    add_test(
        NAME board_scan_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/board_scan_selftest.sh
    )
    set_tests_properties(board_scan_tooling PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# tools/linux/box_report.sh: the readings over the board's fixture /proc,
# the pressure levels, a VM's platform text and its refusals.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/linux_box_report_selftest.sh)
    add_test(
        NAME linux_box_report_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/linux_box_report_selftest.sh
    )
    set_tests_properties(linux_box_report_tooling PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# tools/board.sh's stop, start and status against a stand-in server
# started by hand: the listener on the port is the board, not the pid
# file's record; start refuses a served port.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/board_selftest.sh)
    add_test(
        NAME board_sh_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/board_selftest.sh
    )
    set_tests_properties(board_sh_tooling PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# tools/landq.sh refuses to build landq with a velo older than the front
# end's sources (a stub velo in a sandbox tree; LANDQ_ALLOW_STALE=1 opts out).
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/landq_launcher_selftest.sh)
    add_test(
        NAME landq_launcher_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/landq_launcher_selftest.sh
    )
    set_tests_properties(landq_launcher_tooling PROPERTIES TIMEOUT 120)
endif()

# tools/winpy.sh, ssh stubbed: the build's CMakeCache Python runs a
# script on the Windows box; a NOTFOUND, a missing entry and the
# WindowsApps Store stub are refused (exit 3) and run nothing.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/winpy_selftest.sh)
    add_test(
        NAME winpy_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/winpy_selftest.sh
    )
    set_tests_properties(winpy_tooling PROPERTIES TIMEOUT 120)
endif()

# tools/bench_report.py over stub benches: tools/bench_report.sh's
# report.md shape and preamble fields; skips 77 with no systemd scope.
add_test(
    NAME bench_report_py_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_report_py_selftest.sh
)
set_tests_properties(bench_report_py_tooling PROPERTIES TIMEOUT 120
                                          SKIP_RETURN_CODE 77)

# tools/bench_summary.py over three fixture platform reports: every cell
# a verbatim piece of its report, rows paired by label, MIXED COMMITS,
# --strict and a missing report.
add_test(
    NAME bench_summary_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_summary_selftest.sh
)
set_tests_properties(bench_summary_tooling PROPERTIES TIMEOUT 120
                                       SKIP_RETURN_CODE 77)

# tools/ladder_stats.sh: the junit row writer, the clean/dirty commit id,
# the CATCH / FLAKE / OPEN classifier over a fixed-date fixture, and the
# FLAKE-row reader of a LastTest.log; both readers under bytes that are not
# UTF-8.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/ladder_stats_selftest.sh)
    add_test(
        NAME ladder_stats_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ladder_stats_selftest.sh
    )
    set_tests_properties(ladder_stats_tooling PROPERTIES TIMEOUT 120)
endif()

# tools/extern_ticks.sh (scheduler-scale S8): the ticks-measuring
# tool's ARMS — suggestion, the long-running redirect to
# runtime="complex" (exit 3), the broken-expression fatal, usage.
# Deliberately NOT a timing assertion (that would be the flaky-gate
# class perf_smoke avoids); the selftest skips 77 without a built
# velo, like every binary-dependent gate, or when the box's own
# usleep(500) overshoots the redirect.
add_test(
    NAME extern_ticks_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/extern_ticks_selftest.sh
)
set_tests_properties(extern_ticks_tooling PROPERTIES
    TIMEOUT 600
    ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
    SKIP_RETURN_CODE 77)

# tools/gi_bind.sh (gitea #35 slice 2): the GI binding generator's
# arms — generation, the generate->import->call round trip against
# the REAL GLib typelib (version-stable assertions only), the
# decline-don't-misbind skip reasons, the loud missing-typelib
# fatal. Skips 77 without a built velo OR without libgirepository
# (a GI-less box is a supported configuration).
add_test(
    NAME gi_bind_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/gi_bind_selftest.sh
)
set_tests_properties(gi_bind_tooling PROPERTIES
    TIMEOUT 600
    ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
    SKIP_RETURN_CODE 77)

