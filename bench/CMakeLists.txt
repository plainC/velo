# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Benchmarks link only the layers they exercise. Not registered as ctest tests;
# run the executables directly (e.g. ./build/bench/bench_ptrie).
#
# Both this one and bench_lang_eval below pull in tests/test_helpers.h for its
# two portable timing/memory seams (velo_get_monotonic_time,
# velo_get_peak_rss_kb -- gitea #245, replacing a raw clock_gettime and an
# unconditional <sys/resource.h>/getrusage that did not cross-compile for
# Windows). Both include dirs below are needed: test_helpers.h unconditionally
# includes "unity.h" (tests/vendor/), even though neither bench links Unity or
# invokes a TEST_ASSERT_* macro.
add_executable(bench_ptrie bench_ptrie.c bench_ptrie_keys.c)
# Its report's WIDTH label: the configured width, default included.
target_compile_definitions(bench_ptrie PRIVATE
                           VELO_PTRIE_WIDTH=${VELO_PTRIE_WIDTH})
target_include_directories(bench_ptrie PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor)
target_link_libraries(bench_ptrie PRIVATE velo_lib)

# Compares the domain.velo backends (bytecode VM vs native C).
# The daemon section (bench_daemon.c) times requests to a daemon of the velo
# binary built beside it, through the daemon's client half, compiled in here
# on its own: a client needs the wire code and nothing of the compiler.
add_executable(bench_lang_eval bench_lang_eval.c bench_daemon.c
               ${CMAKE_SOURCE_DIR}/src/velo/apps/daemon_client.c
               ${CMAKE_SOURCE_DIR}/src/velo/apps/daemon_wire.c)
target_include_directories(bench_lang_eval PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor)
target_link_libraries(bench_lang_eval PRIVATE velo_lang)
target_compile_definitions(bench_lang_eval PRIVATE
    VELO_BENCH_VELO_PATH="$<TARGET_FILE:velo>")
add_dependencies(bench_lang_eval velo)
if(TARGET veloattach)
    add_dependencies(bench_lang_eval veloattach)
endif()

# The native-C column codegen's each program, shells out a C compiler to build
# it, and times the compiled binary — so it needs the compiler, the public
# include dir, the runtime archives to link (same as test_lang_codegen), and
# this directory for the bench_batch.h its self-timing driver includes.
# POSIX-only; on Windows the C column is compiled out.
#
# ${VELO_CBLAS_LINK} for the reason tests/unit/CMakeLists.txt states at
# length: the archives are handed to the generated program's link by PATH, so
# CMake's usage requirements do not travel with them and the runtime's own
# PUBLIC system dependencies have to be repeated.
#
# PRECAUTIONARY WHEN WRITTEN, LOAD-BEARING SINCE gitea #189 PREP: MEASURED
# 2026-09-03 under -DVELO_TENSOR_ACCEL=ON, none of this bench's embedded
# programs pulled tensoraccel.o into its link, so all sixteen reported a
# native-C column without this. #189's added "matmul (accelerated)" benchmark
# (below, guarded on VELO_LANG_HAVE_CBLAS) is the first one that actually
# calls `.matmul_accel()`, so the undefined-`cblas_*` failure mode this
# existed to guard against is now a real path, not a hypothetical one — if
# ${VELO_CBLAS_LINK} is ever dropped, that benchmark's native column silently
# reads "n/a" (time_c_backend returns "not natively compilable") while
# `bench_lang_eval_runs` stays green, exactly the hole this comment
# originally warned about. The sibling harness has already met exactly that
# (two debug-module rows).
#
# ${VELO_TLS_LINK} joins the same list for the same reason, ALSO now
# load-bearing rather than precautionary (gitea #189 prep): the `tls` module's
# shim lives in velo_lib and calls OpenSSL (tests/unit/CMakeLists.txt's own
# comment carries the full argument), and benchmark 18 below binds
# `tls.TlsContext` and friends, pulling tls.o into the generated program's
# link. Without it, benchmark 18's native column read "n/a" -- MEASURED, the
# first symptom, before ${VELO_TLS_LINK} was added here.
# Empty on a build with no OpenSSL, which stays a supported configuration.
if(NOT WIN32)
    target_compile_definitions(bench_lang_eval PRIVATE
        VELO_CC="${CMAKE_C_COMPILER}"
        VELO_CG_INCLUDE="${CMAKE_SOURCE_DIR}/include"
        VELO_BENCH_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        VELO_CG_LIBS="${VELO_RUNTIME_ARCHIVES_ARGS} ${VELO_CBLAS_LINK_ARGS} ${VELO_TLS_LINK} ${VELO_METAL_LINK}")
elseif(MSVC)
    # cl builds the column (gitea #1501): the runtime libraries' CRT, and the
    # import libraries `velo --link-libs` names (Winsock always, crypt32 for
    # OpenSSL). It runs in cl's environment, which ctest's launcher
    # (systest/msvc.py) or tools/bench_report.py provides.
    set(_velo_bench_libs
        "${VELO_RUNTIME_ARCHIVES_ARGS} ${VELO_CBLAS_LINK_ARGS} ${VELO_TLS_LINK} ws2_32.lib")
    if(VELO_HAVE_TLS)
        string(APPEND _velo_bench_libs " crypt32.lib")
    endif()
    target_compile_definitions(bench_lang_eval PRIVATE
        VELO_CG_MSVC=1
        "VELO_CG_CRT=\"$<IF:$<CONFIG:Debug>,/MDd,/MD>\""
        VELO_CC="${CMAKE_C_COMPILER}"
        VELO_CG_INCLUDE="${CMAKE_SOURCE_DIR}/include"
        VELO_BENCH_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        VELO_CG_LIBS="${_velo_bench_libs}")
endif()

# gitea #189 prep: feature-coverage benchmarks added for the 0.1.0 release
# (HTTP/HTTPS server throughput, the text classifier). HTTP/TLS need real
# loopback sockets — POSIX-only, matching the VELO_CC block above and
# examples/http_hello.velo + tls_echo.velo, whose shape these follow — so
# their path macros are guarded the same way. The classifier reads the
# vendored corpus through the ordinary (cross-platform) file layer, so its
# path macro is defined unconditionally.
target_compile_definitions(bench_lang_eval PRIVATE
    VELO_BENCH_CORPUS="${CMAKE_SOURCE_DIR}/examples/data/sms_sample.tsv"
    VELO_BENCH_PROGRAMS="${CMAKE_SOURCE_DIR}/bench/programs")
if(NOT WIN32)
    target_compile_definitions(bench_lang_eval PRIVATE
        VELO_TLS_CERT="${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.cert.pem"
        VELO_TLS_KEY="${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.key.pem")
endif()

# The TLS (and, in principle, any future datetime/secrets-using) benchmark's
# VM COLUMN needs the SAME two things the `velo` executable has, for the same
# reason:
# a host-symbol `@extern` (no `lib=`) is resolved by the VM via dlopen(NULL) +
# dlsym against the RUNNING PROCESS, never by a direct call — the native-C
# column's generated program calls the function directly instead, which is
# why the native column needs neither of these. Two failure modes, two fixes:
#   1. ENABLE_EXPORTS (-rdynamic on GNU/Linux) so dlsym can see this
#      executable's OWN global symbols at all -- without it a retained
#      symbol is present in the binary's REGULAR symbol table but
#      absent from the DYNAMIC one dlsym reads, which is exactly as
#      unresolvable to dlsym as if it had never been linked in.
#   2. a keep-alive for the archive members that define the host symbols
#      (velo/tls.h's among them), which nothing in this executable references
#      statically, so the linker would otherwise drop them. It is generated
#      from the host @extern scan by velo_export_host_externs below.
# MEASURED: benchmark 18 below failed with "symbol 'velo_tls_available' not
# found in the host process" (VELO_ERROR_LANG_RUNTIME, 1304) on every
# iteration with only one of the two fixes applied; both are needed.
set_target_properties(bench_lang_eval PROPERTIES ENABLE_EXPORTS ON)
# Windows: the export table (MinGW --export-all-symbols, MSVC the generated
# host @extern .def) — see cmake/VeloHostExports.cmake.
velo_export_host_externs(bench_lang_eval)

# Prices the mailbox park/wake cycle, to decide whether a per-scheduler list of
# mailbox-parked tasks (the one hole in a scheduler's view of its own tasks) is
# affordable. Core-only; run directly, not a ctest case.
add_executable(bench_task_park bench_task_park.c)
target_link_libraries(bench_task_park PRIVATE velo_core)

# Prices the regex buffer matcher per subject byte (gitea #220: per-thread
# capture slots must not slow the capture-free paths). Lib-only; run directly,
# not a ctest case.
add_executable(bench_regex bench_regex.c)
target_include_directories(bench_regex PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor)
target_link_libraries(bench_regex PRIVATE velo_lib)

# C collections (gitea #415): string-keyed hashmap at 10^3..10^6, the SPSC
# ring single- and cross-thread, the per-task mailbox ring. Every row checks
# its own checksum and exits non-zero on a wrong answer; the ctest case
# bench_collections_runs gates that EXIT STATUS only. The src/ include dir is for the private velo/core/thread.h.
add_executable(bench_collections bench_collections.c)
target_include_directories(bench_collections PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor)
target_link_libraries(bench_collections PRIVATE velo_lib)

# Scheduler-count scaling (gitea #336, pass 1): yielding tasks, a spawn tree
# that forces work stealing, cross-scheduler ping-pong over the inbound bus,
# and an imbalanced workload, each swept over 1/2/4/8/16 schedulers. Every row
# verifies its own result and exits non-zero on a wrong answer or a hang; the
# ctest case bench_multicore_runs gates that EXIT STATUS only. The src/ include
# dir is for the private velo/core/{sync,thread}.h.
add_executable(bench_multicore bench_multicore.c)
target_include_directories(bench_multicore PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bench_multicore PRIVATE velo_core)

# The attempt/commit-gate numbers behind the long-body rule (gitea #68,
# docs/shared-collections-transactions.md 4.5): body length x writers ->
# gate holds, hold ns, re-runs per commit, limbo peak. ctest case
# bench_ptrie_attempts_runs gates the EXIT STATUS only. The src/ include dir
# is for the private velo/core/thread.h.
add_executable(bench_ptrie_attempts bench_ptrie_attempts.c)
target_include_directories(bench_ptrie_attempts PRIVATE
    ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bench_ptrie_attempts PRIVATE velo_lib)

# Write throughput with S schedulers writing at once (gitea #1112; the region
# heap's per-scheduler shards against malloc in a -DVELO_PTRIE_HEAP=OFF
# build), and on one shared trie what a lost root CAS costs (gitea #1103).
# Self-verifying; ctest case bench_ptrie_writers_runs gates its EXIT STATUS
# only. The src/ include dir is for the private velo/core/thread.h;
# src/velo/lib for ptrie.c, which it UNITY-INCLUDES to read a prefilled
# trie's depth (its heavy rows).
add_executable(bench_ptrie_writers bench_ptrie_writers.c)
target_include_directories(bench_ptrie_writers PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/velo/lib
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/tests/vendor)
target_link_libraries(bench_ptrie_writers PRIVATE velo_lib)

# A `served Dict` on the real runtime (gitea #1189, docs/owner-dict-design.md):
# client tasks that park on a future per op against an owner task, beside the
# shared ptrie's client tasks on the same engines. A study, run by hand; the
# src/ include dir is for the private velo/core/sync.h and thread.h.
add_executable(bench_served_dict bench_served_dict.c)
target_include_directories(bench_served_dict PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bench_served_dict PRIVATE velo_lib)

# The ptrie BULK OPERATIONS (gitea #1064; docs/ptrie/README.md "Bulk
# operations"): each op against single ops and every build way it could take.
# It UNITY-INCLUDES ptrie.c (the src/velo/lib include dir) to force a way,
# and links velo_lib for the node pool and QSBR. ctest case bench_bulk_runs
# gates its EXIT STATUS only (every row checks its own key count).
add_executable(bench_bulk bench_bulk.c)
target_include_directories(bench_bulk PRIVATE
    ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_link_libraries(bench_bulk PRIVATE velo_lib)

# The ptrie CLUSTER CENSUS (gitea #29; docs/ptrie/README.md "Cluster
# census"): which node shapes Velo's key sets build, and what each candidate
# node encoding would save. A study, run by hand; it UNITY-INCLUDES ptrie.c
# (the src/velo/lib include dir) to reach the node walk and the node-access
# seam, and links velo_lib for the node pool and QSBR. Built at the trie's
# width: configure -DVELO_PTRIE_WIDTH=5 for the other one.
add_executable(bench_ptrie_census bench_ptrie_census.c)
target_include_directories(bench_ptrie_census PRIVATE
    ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_link_libraries(bench_ptrie_census PRIVATE velo_lib)

# The shared-collection benchmark (gitea #1031; bench/shared_coll/README.md):
# velo programs, not a C binary, so the build carries only a `bench_shared_coll`
# launcher that runs bench/shared_coll/run.sh against THIS build. Being a
# `bench_*` executable here is what puts it in tools/bench_report.sh's run
# (its default profile is sized for that tool's 600 s clock: 198 s measured,
# run.sh's header); the ctest case
# bench_shared_coll_runs probes for it to tell a bench build from one
# without. POSIX only: the runner is sh. Its RSS rows read /proc and print
# -1 without it (macOS).
if(NOT WIN32)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/bench_shared_coll
        "#!/bin/sh\n"
        "# Generated by bench/CMakeLists.txt: bench/shared_coll/run.sh on this build.\n"
        "exec sh '${CMAKE_SOURCE_DIR}/bench/shared_coll/run.sh' --build-dir '${CMAKE_BINARY_DIR}' \"$@\"\n")
    file(COPY ${CMAKE_CURRENT_BINARY_DIR}/gen/bench_shared_coll
        DESTINATION ${CMAKE_CURRENT_BINARY_DIR}
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ
                         GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
endif()

# The csv benchmark (bench/csv/README.md, docs/csv-design.md section 7):
# velo's csv reader against Python's csv and pandas, launched the same way
# (a `bench_csv` script running bench/csv/run.sh against THIS build, so
# tools/bench_report.sh runs it); the ctest case bench_csv_runs probes for
# it. POSIX only: the runner is sh.
if(NOT WIN32)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/bench_csv
        "#!/bin/sh\n"
        "# Generated by bench/CMakeLists.txt: bench/csv/run.sh on this build.\n"
        "exec sh '${CMAKE_SOURCE_DIR}/bench/csv/run.sh' --build-dir '${CMAKE_BINARY_DIR}' \"$@\"\n")
    file(COPY ${CMAKE_CURRENT_BINARY_DIR}/gen/bench_csv
        DESTINATION ${CMAKE_CURRENT_BINARY_DIR}
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ
                         GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
endif()

# The sodium benchmark (bench/sodium/README.md, docs/sodium-design.md
# section 11, S9): velo's `sodium` natively and on the VM against PyNaCl,
# launched the same way (a `bench_sodium` script running bench/sodium/run.sh
# against THIS build, so tools/bench_report.sh runs it); the ctest case
# bench_sodium_runs probes for it. POSIX only: the runner is sh.
if(NOT WIN32)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/gen/bench_sodium
        "#!/bin/sh\n"
        "# Generated by bench/CMakeLists.txt: bench/sodium/run.sh on this build.\n"
        "exec sh '${CMAKE_SOURCE_DIR}/bench/sodium/run.sh' --build-dir '${CMAKE_BINARY_DIR}' \"$@\"\n")
    file(COPY ${CMAKE_CURRENT_BINARY_DIR}/gen/bench_sodium
        DESTINATION ${CMAKE_CURRENT_BINARY_DIR}
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ
                         GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
endif()

# The peak-RSS accounting of ptrie workloads: built only in the pool
# accounting build (-DVELO_PTRIE_POOL_STATS in CMAKE_C_FLAGS), run by hand:
# VELO_PTRIE_POOL_STATS=<file> bench_ptrie_rss <workload> <N> appends its
# snapshots to <file> (docs/ptrie/README.md, "Where peak RSS goes").
if(CMAKE_C_FLAGS MATCHES "VELO_PTRIE_POOL_STATS")
    add_executable(bench_ptrie_rss bench_ptrie_rss.c)
    target_include_directories(bench_ptrie_rss PRIVATE
        ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(bench_ptrie_rss PRIVATE velo_lib)
endif()

# The `shared List` spike row (gitea #68 S5): append is a hot key. The dense
# ops (velo_ptrie_append) against a mutex List and a polling owner thread,
# built twice: commit combining on (the default) and off
# (VELO_PTRIE_COMBINE_OFF). Self-verifying; ctest case
# bench_ptrie_append_runs gates its EXIT STATUS only. It UNITY-INCLUDES
# ptrie.c (the src/velo/lib include dir) for the combining switch.
foreach(_v on off)
    add_executable(bench_ptrie_append_${_v} bench_ptrie_append.c)
    target_include_directories(bench_ptrie_append_${_v} PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src/velo/lib
        ${CMAKE_SOURCE_DIR}/tests
        ${CMAKE_SOURCE_DIR}/tests/vendor)
    target_link_libraries(bench_ptrie_append_${_v} PRIVATE velo_lib)
endforeach()
target_compile_definitions(bench_ptrie_append_off PRIVATE
                           VELO_PTRIE_COMBINE_OFF)

# Str key shapes for the trie epic (gitea #1464, #1182;
# docs/ptrie/shapes-bench.md): today's hashed-str ptrie, an unhashed radix
# trie prototype, a sorted array, a B+-tree and hash+sort, on generated key
# sets. Self-verifying against a sorted oracle; ctest case
# bench_ptrie_shapes_runs gates its EXIT STATUS only (and --teeth, a planted
# wrong value every shape must catch). It UNITY-INCLUDES ptrie.c (the
# src/velo/lib include dir) to count the ptrie's node bytes; the src/ include
# dir is for the private headers ptrie.c includes.
add_executable(bench_ptrie_shapes bench_ptrie_shapes.c
               bench_ptrie_shapes_proto.c bench_ptrie_keys.c)
target_include_directories(bench_ptrie_shapes PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_link_libraries(bench_ptrie_shapes PRIVATE velo_lib)
