# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The bench_*_runs harness execution gates (UNIX, include()d from
# tests/system/CMakeLists.txt at the point they are registered).
#
# The bench harness EXECUTION gate. Not a ladder rung — CLAUDE.md explains
# why the ladder has none, and this does not reintroduce one: it gates the
# harness's EXIT STATUS (an embedded .velo that stops parsing, compiling or
# lowering — the drift class the bench programs are exposed to by being
# kept in lockstep with examples/*.velo) and gates the TIMINGS not at all.
# tools/bench_lang_gate.sh carries the full statement of what is and is not
# checked; read it before trusting a number from this case's output.
#
# Skips 77 when VELO_BUILD_BENCH is OFF (its default — the harnesses cost
# minutes on a slow box and the 4-core travel machine must not pay for
# them). Registered UNCONDITIONALLY so that absence is VISIBLE: a case
# registered only when the option is on would make "not built" and "not
# registered" indistinguishable, which is the invisible-hole shape this
# suite's gates exist to avoid.
#
# PROCESSORS 2: it shells out to a C compiler per program and is otherwise
# serial. MEASURED 16.7s idle on the 32-thread box, entirely inside the
# suite's ~54s floor, so it costs the run nothing at nproc/2.
add_test(
    NAME bench_lang_eval_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_lang_gate.sh
)
set_tests_properties(bench_lang_eval_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 2)

# The C-collections twin (gitea #415): bench_collections self-verifies
# every row (checksum / exact count) and exits 1 on a wrong answer; this
# gates that EXIT STATUS only, never a timing. Same unconditional
# registration and visible 77 skip as above. PROCESSORS 2: its
# cross-thread SPSC row runs two OS threads.
add_test(
    NAME bench_collections_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_collections_gate.sh
)
set_tests_properties(bench_collections_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 2)

# The shared-collection twin (gitea #1031): bench/shared_coll/run.sh at
# its gate profile, every velo program and contender on the VM and
# natively; its exit status covers a program that stops running, a
# missing row and the floor checksum cross-checks, never a timing
# (tools/bench_shared_coll_gate.sh). Same unconditional registration and
# visible 77 skip as above. PROCESSORS 2: its rows run two schedulers.
add_test(
    NAME bench_shared_coll_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_shared_coll_gate.sh
)
set_tests_properties(bench_shared_coll_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 2)

# The csv twin (docs/csv-design.md C5a): bench/csv/run.sh at its gate
# profile, every contender over small files on the VM and natively; its
# exit status covers a program that stops running, a missing row and
# contenders reading different counts from one file, never a timing
# (tools/bench_csv_gate.sh). Same unconditional registration and visible 77
# skip as above.
add_test(
    NAME bench_csv_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_csv_gate.sh
)
set_tests_properties(bench_csv_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900)

# The sodium benchmark's runner at its gate profile (bench/sodium/run.sh,
# docs/sodium-design.md S9): a program that stops lowering or running, a
# missing row, or contenders printing different check values; never a
# timing (tools/bench_sodium_gate.sh). Same registration and 77 skip.
add_test(
    NAME bench_sodium_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_sodium_gate.sh
)
set_tests_properties(bench_sodium_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900)

# The scheduler-scaling twin (gitea #336): bench_multicore self-verifies
# every row and exits 1 on a wrong answer or a hung cluster; this gates
# that EXIT STATUS only. Run at 2% scale, up to 4 schedulers (the gate
# script). PROCESSORS 4: the top row runs four scheduler threads.
add_test(
    NAME bench_multicore_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_multicore_gate.sh
)
set_tests_properties(bench_multicore_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# The ptrie attempt/commit-gate rows (gitea #68 4.5): self-verifying (the
# counter equals the commits); this gates that EXIT STATUS only, at 2%
# scale and up to 4 writers (the gate script), never a timing.
add_test(
    NAME bench_ptrie_attempts_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_ptrie_attempts_gate.sh
)
set_tests_properties(bench_ptrie_attempts_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# The ptrie writers bench (gitea #1112): bench_ptrie_writers checks every
# key after the replace phase and exits 1 on a wrong one; this gates that
# EXIT STATUS only, at small sizes and up to 4 writers, never a timing.
add_test(
    NAME bench_ptrie_writers_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_ptrie_writers_gate.sh
)
set_tests_properties(bench_ptrie_writers_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# The served Dict spike (gitea #1189): bench_served_dict parks client
# tasks on a future per op against an owner task on other schedulers,
# checks every key after each round and exits 1 on a wrong one; this
# gates that EXIT STATUS only (a lost remote wake hangs a round), never
# a timing.
add_test(
    NAME bench_served_dict_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_served_dict_gate.sh
)
set_tests_properties(bench_served_dict_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# The shared List spike row (gitea #68 S5): bench_ptrie_append checks
# that every append landed once, in its client's order, and exits 1
# otherwise; this gates that EXIT STATUS only, at small sizes and up to
# 4 clients, never a timing.
add_test(
    NAME bench_ptrie_append_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_ptrie_append_gate.sh
)
set_tests_properties(bench_ptrie_append_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# The ptrie bulk operations (gitea #1064): bench_bulk checks every row's
# key count and exits 1 on a wrong one; this gates that EXIT STATUS only,
# at its small default sizes, never a timing.
add_test(
    NAME bench_bulk_runs
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_bulk_gate.sh
)
set_tests_properties(bench_bulk_runs PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900)
