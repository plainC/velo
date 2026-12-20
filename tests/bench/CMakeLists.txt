# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Heavy-load Lisp benchmark. Built as a normal executable so it can be run
# manually for real load measurement (./bench_lisp_load [jobs] [cores] [iters]),
# but only a small, fast invocation is registered with CTest — the full heavy
# run is deliberately kept out of the automatic suite (see tests/bench/README).
add_executable(bench_lisp_load bench_lisp_load.c)

target_include_directories(bench_lisp_load PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor
)

# velo_lib for the session/job API; velo_core (pulled transitively) for the
# engine, scheduler and sync primitives.
target_link_libraries(bench_lisp_load PRIVATE velo_lib)

# Fast smoke: enough jobs and cores to actually exercise stealing, small enough
# to finish in a fraction of a second. The heavy run is invoked by hand.
add_test(NAME bench_lisp_load_smoke
         COMMAND bench_lisp_load 64 4 200)
set_tests_properties(bench_lisp_load_smoke PROPERTIES TIMEOUT 60)

# Arena allocator microbenchmark (malloc vs checked vs checkless bump). Run by
# hand for real numbers (./bench_arena [records] [rounds]); a tiny invocation is
# registered as a smoke so the path stays exercised under CTest. Links velo_core.
add_executable(bench_arena bench_arena.c)
target_include_directories(bench_arena PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor
)
target_link_libraries(bench_arena PRIVATE velo_core)
add_test(NAME bench_arena_smoke
         COMMAND bench_arena 1000 5)
set_tests_properties(bench_arena_smoke PROPERTIES TIMEOUT 60)
