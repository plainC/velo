# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: the instrumented and cross builds (ASan/UBSan/TSan/Windows),
# their runtime tiers, give-up corpora, GPU gates, report-tool self-tests.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# THE ASan ARM for the emitted C, and it closes a gap that had real teeth: the
# codegen-parity suite above compiles WITHOUT a sanitizer, so a leak or
# use-after-free in generated C prints the right answer and passes. Backlog #60
# slice 3 shipped two such defects past a fully green ladder.
#
# Globs ALL of examples/ rather than a curated list, for the same reason
# examples_lower_natively does: a hand-picked set goes stale the moment somebody
# adds an example nobody wired in. Measured at 36s over 138 examples, so breadth
# is affordable.
#
# SKIPS (visibly) when there is no instrumented build — exit 77 — because the
# libs must be instrumented too: ASan-linking only the generated C against the
# normal libs reports nothing, since the allocations originate inside them. A
# suite that skips cannot fail, so the skip must be a SKIP in the ctest output
# and not a pass. Build them with:
#   cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \
#         -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
#         -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address
#
# PLUS the Socket-result crossings (gitea #238, `native_socket_result_*`):
# a moved handle that leaks (an unread result never closed) or is closed
# by two pools is an LSan/ASan REPORT here, which parity cannot see.
#
# PLUS the scoped-pools MUST-NOT-REWIND corpus (gitea #228 S3,
# docs/scoped-pools-design.md §5.3): every `scope_rewind_*` case of
# tests/lang_cases/codegen/, extracted to files (tools/extract_cases.sh
# — velo_case's own block boundaries) and run here instrumented, so a
# native rewind the escape predicate wrongly admits is a REPORTED
# use-after-free (the arena poisons a rewound range, S0) rather than a
# stale read that prints the right answer.
#
# PLUS the sync-call-to-async BORROW corpus (gitea #454): every `borrow_*`
# case — a hidden child that writes through, or passes a handle out of,
# a struct the caller lent it. A value the child stores there must live
# in the CALLER's arena; parity cannot see the difference (the freed
# bytes still read back right), ASan reports it.
#
# PLUS the SHARED-COLLECTION corpus (gitea #1195): every `shared_*` case
# (shared Dict / Set / List, their transaction blocks and snapshot
# reads): a handle crosses by SHARE and a ptrie node is freed by QSBR, so
# an early free is a use-after-free parity cannot see. A case that opens
# a file writes it into parity-asan.sh's per-run dir; the guard at the
# end of the chain fails if a file this run wrote lands in the source
# tree instead (newer than the run's stamp: an old leftover is not one).
#
# PLUS the SELF-TAIL-CALL corpus (gitea #1206): every `tail_call_*` case,
# whose parameters are rebound to fresh values once per round of the
# loop the front end made of the recursion; every `acc_rec_*` case, whose
# str prefix is appended once per round; and every `slice_rec_*` case,
# whose reads go through an offset into the caller's list or str.
#
# PLUS the HANDLE-MOVE corpus (gitea #473): every `handle_move_*` case —
# a Socket moved into a spawn from each origin the checker proves owns
# it; a move out from under a live alias was a native SIGSEGV.
#
# PLUS the DEFER-ON-CANCEL corpus (gitea #154 S2): every `defer_on_cancel_*`
# case, run instrumented with the TLS fixture pair as its arguments — the
# #154 leak (a handshake cancelled in flight: 118472 B in 392 allocations
# before S2) is an LSan REPORT here, and every cancel-time landing runs
# under ASan. Its own invocation because the arguments apply to every
# program in one; a case that needs none ignores them.
#
# The `tls_fault_*` cases (gitea #489) ride the same TLS-argument
# invocation: a TLS handler that FAULTS runs no `defer`, so its session
# is freed only by the Socket's pool -- a leak is an LSan REPORT here.
#
# PLUS the GIVE-UP corpus: every `tls_giveup_*` case again, under a 50 ms
# shutdown deadline (codegen_driver.c's VELO_SHUTDOWN_DEADLINE_MS), where
# an owner stops waiting with a child live and must release nothing the
# child reaches. Its deliberate leak is tolerated by lsan_giveup.supp, and
# every case must REPORT that suppression firing -- the proof the give-up
# edge was reached rather than an ordinary join. Without LeakSanitizer
# (macOS: parity-asan.sh says "no LeakSanitizer") nothing can report it,
# so there the give-up corpora prove ASan cleanliness only.
#
# PLUS the FRAME-BORROW GIVE-UP corpus (gitea #967): every
# `borrow_giveup_*` case under the same 50 ms deadline, where a frame
# borrower or its frame's owner gives up with the borrower still live;
# the owner (`giveup_root`) must leak the frame, and the suppression must
# fire once per case. No TLS needed.
#
# PLUS the SETTLE RELEASE (gitea #1025, docs/async-terminate.md 9.1):
# every `frame_giveup_*` case ends at the deadlock settle with the
# borrower gated for good, so once the settle has proved nothing runs
# again the owner's frame is FREED: LSan-clean with no suppression, both
# without a deadline (the owner parked in its cleanup join) and under the
# 50 ms one (the owner gave up, kept alive by the borrower's keepalive).
#
# PLUS the @EXTERN MARSHALLING corpus (gitea #569 S0): every agreeing
# `extern_abi_*` case, bound to the fixture library by bare soname
# through VELO_PARITY_LIB_PATH (its own invocation for that reason). The
# `extern_layout_*` cases are deliberately NOT here: their native C is
# refused by a layout _Static_assert by design (#569 S3), and D2's
# crashes the VM.
#
# PLUS the REQUEST-CHANNEL corpus (gitea #207 S1): every native_ask_* /
# native_reply_* / native_recv_twice_owed_* case — a cancelled asker's
# late reply and an undelivered call are UAF/leak shapes parity cannot
# see (docs/http-resources-design.md §6).
# The give-up invocation (described above). TLS-only: without the tls
# module the case returns before its owner exists, so no suppression can
# fire. Its own subshell keeps parity-asan.sh's status (77/4/5) intact.
set(_velo_giveup_run "")
if(VELO_HAVE_TLS)
    set(_velo_giveup_run
        "mkdir \"$d\"/gu && \
         sh tools/extract_cases.sh tests/lang_cases/codegen \
            tls_giveup_ \"$d\"/gu && \
         ( VELO_BIN=$<TARGET_FILE:velo> \
           VELO_SHUTDOWN_DEADLINE_MS=50 \
           LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan_giveup.supp \
           VELO_PARITY_ARGS='${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.cert.pem ${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.key.pem' \
           tools/parity-asan.sh \"$d\"/gu/*.velo >\"$d\"/gu.log || \
           ( rc=$? && cat \"$d\"/gu.log && exit $rc ) ) && \
         cat \"$d\"/gu.log && \
         ( grep -qx 'parity-asan: ASan clean (no LeakSanitizer on macOS: leaks unchecked)' \"$d\"/gu.log || \
           test $(grep -c 'LSan suppressed velo_user_giveup_holder___I___run' \"$d\"/gu.log) -eq $(ls \"$d\"/gu/*.velo | wc -l) || \
           ( echo 'codegen_parity_asan: a tls_giveup_ case never reached the give-up edge' && false ) ) &&")
endif()
add_test(
    NAME codegen_parity_asan
    COMMAND sh -c
            "cd ${CMAKE_SOURCE_DIR} && \
             d=$(mktemp -d) && trap 'rm -rf \"$d\"' EXIT && \
             touch \"$d\"/stamp && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                scope_rewind_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_list_growth_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_socket_result_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_ask_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_reply_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_recv_twice_owed_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                borrow_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_struct_with_chan_field_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                native_protocol_with_chan_field_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                chan_for_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                select_struct_capture \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                handle_move_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                shared_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                tail_call_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                slice_rec_ \"$d\" && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                acc_rec_ \"$d\" && \
             mkdir \"$d\"/dc && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                defer_on_cancel_ \"$d\"/dc && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                httpclient_session_ \"$d\"/dc && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                httpclient_handshake_ \"$d\"/dc && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                tls_fault_ \"$d\"/dc && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                tls_giveup_ \"$d\"/dc && \
             VELO_BIN=$<TARGET_FILE:velo> \
             tools/parity-asan.sh examples/*.velo \"$d\"/*.velo && \
             VELO_BIN=$<TARGET_FILE:velo> \
             VELO_PARITY_ARGS='${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.cert.pem ${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.key.pem' \
             tools/parity-asan.sh \"$d\"/dc/*.velo && \
             ${_velo_giveup_run} \
             mkdir \"$d\"/bg && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                borrow_giveup_ \"$d\"/bg && \
             ( VELO_BIN=$<TARGET_FILE:velo> \
               VELO_SHUTDOWN_DEADLINE_MS=50 \
               LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan_giveup.supp \
               tools/parity-asan.sh \"$d\"/bg/*.velo >\"$d\"/bg.log || \
               ( rc=$? && cat \"$d\"/bg.log && exit $rc ) ) && \
             cat \"$d\"/bg.log && \
             ( grep -qx 'parity-asan: ASan clean (no LeakSanitizer on macOS: leaks unchecked)' \"$d\"/bg.log || \
               test $(grep -c 'LSan suppressed velo_user_giveup_root___I___run' \"$d\"/bg.log) -eq $(ls \"$d\"/bg/*.velo | wc -l) || \
               ( echo 'codegen_parity_asan: a borrow_giveup_ case never reached the give-up edge' && false ) ) && \
             mkdir \"$d\"/fg && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                frame_giveup_ \"$d\"/fg && \
             VELO_BIN=$<TARGET_FILE:velo> \
             tools/parity-asan.sh \"$d\"/fg/*.velo && \
             VELO_BIN=$<TARGET_FILE:velo> \
             VELO_SHUTDOWN_DEADLINE_MS=50 \
             tools/parity-asan.sh \"$d\"/fg/*.velo && \
             mkdir \"$d\"/xa && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                extern_abi_ \"$d\"/xa && \
             VELO_BIN=$<TARGET_FILE:velo> \
             VELO_PARITY_LIB_PATH=$<TARGET_FILE_DIR:velo_extern_probe> \
             tools/parity-asan.sh \"$d\"/xa/*.velo && \
             ( test -z \"$(find . -maxdepth 1 -name 'velo_cg_*.tmp' -newer \"$d\"/stamp)\" || \
               ( echo 'codegen_parity_asan: a case wrote a file into the source tree' && false ) )"
)
# FIXTURES_REQUIRED: see apps_velo_parity_asan — the asan_build fixture
# rebuilt the dir this gate links against, strictly before it.
# RESOURCE_LOCK gpu (gitea #426): examples/cuda_hello.velo is in the glob
# and runs on the GPU when one is present; device memory is outside every
# cage, so no two GPU users run at once (cuda_gate, the UBSan arm).
set_tests_properties(codegen_parity_asan PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     FIXTURES_REQUIRED velo_asan_build
                     RESOURCE_LOCK gpu)

# THE UBSan ARM (DEC-548-5, gitea #548): tools/parity-ubsan.sh over
# examples/ and the `numeric_` corpus of tests/lang_cases/codegen/ --
# emitted C compiled with -fsanitize=undefined,float-cast-overflow
# against the instrumented libs of build-ubsan/, run, AND the same
# program run on build-ubsan/'s velo (the VM side). A signed overflow, a
# negated INT64_MIN or an out-of-range float-to-int cast prints the right
# answer under parity and leaks nothing under ASan; the #548 hunt found
# seven such sites (N1, N4, N6, N7) only this way, on BOTH backends. The
# `numeric_` cases are its first plants: abs(INT64_MIN) and the
# INT64_MAX-step slice walk were UB in the VM, the range count in the
# emitted C. Skips visibly (77) without build-ubsan/, like its ASan
# sibling; the ubsan_build fixture below rebuilds the tree first.
add_test(
    NAME codegen_parity_ubsan
    COMMAND sh -c
            "cd ${CMAKE_SOURCE_DIR} && \
             d=$(mktemp -d) && trap 'rm -rf \"$d\"' EXIT && \
             sh tools/extract_cases.sh tests/lang_cases/codegen \
                numeric_ \"$d\" && \
             VELO_BIN=$<TARGET_FILE:velo> \
             tools/parity-ubsan.sh examples/*.velo \"$d\"/*.velo"
)
set_tests_properties(codegen_parity_ubsan PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 1800
                     FIXTURES_REQUIRED velo_ubsan_build
                     RESOURCE_LOCK gpu)

# THE CUDA GATE (gitea #426): examples/cuda_hello.velo and the NVRTC
# compile-error row through tools/parity.sh on BOTH backends, plus the
# ABSOLUTE expected lines (parity cannot see a GPU bug both backends
# share). Skips 77 when CMake found no CUDA (DEC-CUDA-6 (a), the sqlite3
# pattern) and when the programs' own probe finds no usable GPU.
add_test(
    NAME cuda_gate
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/cuda_gate.sh
            $<TARGET_FILE:velo> ${VELO_HAVE_CUDA}
)
# FIXTURES_REQUIRED velo_asan_build: the gate's ASan leg links
# build-asan/ when it exists, so it must run after the one writer.
set_tests_properties(cuda_gate PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     RESOURCE_LOCK gpu
                     FIXTURES_REQUIRED velo_asan_build)

# THE METAL GATE (gitea #1429), the CUDA gate's twin:
# examples/metal_hello.velo and the Metal compile-error row through
# tools/parity.sh on BOTH backends plus the ABSOLUTE expected lines.
# Skips 77 off macOS (the no-device stub; lang_example_metal_hello_no_gpu
# pins that skip) and when the programs' own probe finds no Metal device.
add_test(
    NAME metal_gate
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/metal_gate.sh $<TARGET_FILE:velo>
)
set_tests_properties(metal_gate PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     RESOURCE_LOCK gpu
                     FIXTURES_REQUIRED velo_asan_build)

# THE OPENCL GATE (gitea #1698): examples/opencl_hello.velo and the
# build-log row through tools/parity.sh on BOTH backends, once per OpenCL
# device the environment shows, plus the ABSOLUTE expected lines; skips 77
# when CMake found no OpenCL or no device is visible.
add_test(
    NAME opencl_gate
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/opencl_gate.sh
            $<TARGET_FILE:velo> ${VELO_HAVE_OPENCL}
)
set_tests_properties(opencl_gate PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 1800
                     RESOURCE_LOCK gpu
                     FIXTURES_REQUIRED velo_asan_build)
# THE ONE WRITER of build-ubsan/ during a test run (tools/ubsan_rebuild.sh;
# asan_build's twin, same 77-absent / 1-misconfigured rule).
add_test(
    NAME ubsan_build
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ubsan_rebuild.sh
)
set_tests_properties(ubsan_build PROPERTIES
                     FIXTURES_SETUP velo_ubsan_build
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# THE ONE WRITER of build-asan/ during a test run (tools/asan_rebuild.sh,
# FIXTURES_SETUP): the incremental rebuild every ASan gate needs to have
# happened first — a stale instrumented binary certifies old code. As a
# fixture it runs strictly BEFORE every FIXTURES_REQUIRED gate, which
# makes all three gates read-only and deletes the RESOURCE_LOCK that
# merely serialized the race. A missing build-asan/ is a VISIBLE 77
# skip (measured: a skipped setup still lets its requirers run, and
# each reports its own 77 — four skips, never one fake pass or three
# reds).
add_test(
    NAME asan_build
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/asan_rebuild.sh
)
# Like its tsan_build sibling: absent build-asan/ skips visibly (77);
# a dir that EXISTS but has no -fsanitize=address in its CMakeCache
# fails LOUDLY (1) — uninstrumented binaries certified as "the ASan
# tier" would surface as leaks nobody reports.
set_tests_properties(asan_build PROPERTIES
                     FIXTURES_SETUP velo_asan_build
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     PROCESSORS 4)

# THE NO-libffi BUILD GATE (gitea #1469; tools/noffi_build.sh): builds
# build-noffi/ with -DVELO_EXTERN=OFF and runs the extern-touching unit
# tests there, because every other configuration has libffi and nothing else
# compiles the !VELO_LANG_HAVE_FFI branch. It bootstraps its own directory (no 77 skip: a
# gate that skipped without a hand-made dir gates nothing). Not
# registered in a VELO_EXTERN=OFF tree: it would rebuild the directory
# whose binaries that ctest run is executing. Nightly set, woken by the
# `nightly-noffi` row of tools/ladder_paths.tsv.
if(VELO_EXTERN)
    add_test(
        NAME noffi_build
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/noffi_build.sh
    )
    set_tests_properties(noffi_build PROPERTIES
                         TIMEOUT 3600
                         PROCESSORS 4)
endif()

# THE ASan ARM FOR THE RUNTIME TEST BINARIES (tools/asan_runtime_tier.sh):
# runs the unit/integration suite from build-asan, because a leak in the
# RUNTIME is invisible to every uninstrumented gate by construction — the
# must-check velo_ref_dec slice leaked ring/storage/arena across six
# binaries under a fully green 108/108 ladder, and only a review's
# hand-run ASan tier saw it. Skips visibly (77) without build-asan, like
# its sibling above; the script's debt ledger is PAID (2026-08-17) and
# nothing is excluded.
# SHARDED (K/N, tools/asan_runtime_tier.sh): three cases of about 550-650
# cpu-s each, so the outer ctest backfills idle slots with them
# (measurements: docs/dev/verify-ladder.md). Each part is every 3rd name of
# the sorted test list, so the three partition it exactly.
set(velo_asan_tier_shards 3)
# PROCESSORS = what a shard's inner ctest actually runs at once: the script
# uses -j4 on 8+ cores and -j2 below, so the reservation follows the SAME
# threshold, read at configure time -- a flat 4 would exceed the 4-core
# travel box's whole ctest width (2). It reserves CPU, not memory: three
# shards at -j4 are up to 12 ASan processes (~3x memory each) on a wide box.
cmake_host_system_information(RESULT velo_ncpu
                              QUERY NUMBER_OF_LOGICAL_CORES)
if(velo_ncpu GREATER_EQUAL 8)
    set(velo_asan_tier_procs 4)
else()
    set(velo_asan_tier_procs 2)
endif()
# VELO_ASAN_NO_REBUILD=1: the asan_build fixture already rebuilt, and the
# script refuses a build-asan whose stamp names another tree
# (asan_rebuild.sh --check); it keeps its own rebuild for HAND runs (a
# hand-run tool that skips it certifies stale bits).
foreach(_k RANGE 1 ${velo_asan_tier_shards})
    add_test(
        NAME asan_runtime_tier_${_k}of${velo_asan_tier_shards}
        COMMAND sh -c
                "VELO_ASAN_NO_REBUILD=1 \
                 sh ${CMAKE_SOURCE_DIR}/tools/asan_runtime_tier.sh \
                 ${_k}/${velo_asan_tier_shards}"
    )
    set_tests_properties(asan_runtime_tier_${_k}of${velo_asan_tier_shards}
                         PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 1800
                         FIXTURES_REQUIRED velo_asan_build
                         PROCESSORS ${velo_asan_tier_procs})
endforeach()

# THE CHECKER'S UNIT BINARIES UNDER ASan, WOKEN AT LANDING: a diff to the
# checker, parser, meta pass, AST or loader runs this narrow case (the
# `asan_checker` row of tools/ladder_paths.tsv) although the whole
# asan_runtime_tier is nightly-only, because a use-after-free there passes
# every uninstrumented gate. Same script, `checker` selection.
add_test(
    NAME asan_checker_units
    COMMAND sh -c
            "VELO_ASAN_NO_REBUILD=1 \
             sh ${CMAKE_SOURCE_DIR}/tools/asan_runtime_tier.sh checker"
)
set_tests_properties(asan_checker_units PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 1800
                     FIXTURES_REQUIRED velo_asan_build
                     PROCESSORS ${velo_asan_tier_procs})

# The native ANF park hoist (codegen_park_hoist.c) under ASan, woken by a
# diff to it (the `nightly-asan-hoist` row): its rewrites run inside the
# emitter, which no uninstrumented gate checks for a use-after-free.
add_test(
    NAME asan_park_hoist
    COMMAND sh -c
            "VELO_ASAN_NO_REBUILD=1 \
             sh ${CMAKE_SOURCE_DIR}/tools/asan_runtime_tier.sh hoist"
)
set_tests_properties(asan_park_hoist PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 1800
                     FIXTURES_REQUIRED velo_asan_build
                     PROCESSORS 1)

# The nests at the budget on a 1 MB stack under ASan's frames.
add_test(NAME small_stack_asan
         COMMAND sh ${CMAKE_SOURCE_DIR}/tools/small_stack_asan.sh)
set_tests_properties(small_stack_asan PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 1200
                     FIXTURES_REQUIRED velo_asan_build)

# THE TSAN COMPILE GATE (queue Q1a): the SanitizeThread build had
# failed to COMPILE for days unnoticed, because no ladder builds it —
# the rot class this closes. Compile-only on purpose: the TSan SUITES
# are red on pre-existing races (Q1b owns them; count and sites in
# tools/tsan_build.sh's header), so a test rung today would be
# permanently red; this gate grows into one when Q1b lands. Skips
# visibly (77) without a bootstrapped build-tsan/; fails LOUDLY (1) on
# a present-but-not-SanitizeThread dir (a Debug build-tsan compiled
# the replanted rot clean — a permanently green gate). No
# FIXTURES_SETUP: nothing consumes the binaries yet. NOT registered in
# a SanitizeThread-configured tree: the gate would rebuild the very
# directory whose binaries that ctest run is executing (the mid-run
# relink class the ASan fixture history closed).
if(NOT CMAKE_BUILD_TYPE STREQUAL "SanitizeThread")
    add_test(
        NAME tsan_build
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tsan_build.sh
    )
    # A FIXTURES_SETUP since gitea #447 S1: tsan_cores below RUNS the
    # binaries it builds, so it must run strictly after (the asan_build
    # pattern — never a rebuild inside the consuming gate).
    set_tests_properties(tsan_build PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 900
                         FIXTURES_SETUP velo_tsan_build
                         PROCESSORS 4)

    # THE FIRST TSAN RUNG THAT RUNS SOMETHING (gitea #447 S1): the
    # `--cores N` system rows — `parallel for` children placed across 4
    # and 8 cores, the 3000-child burst, 64 children printing 50 long
    # lines each, the
    # cluster beside the extern tier — under the SanitizeThread velo,
    # failing on ANY ThreadSanitizer report, a wrong checksum or a
    # nonzero exit. The placed path measured TSan-clean (the design
    # doc's §3, re-measured at S1); a report here is a real race. Skips
    # visibly (77) without the TSan build; read-only on build-tsan/.
    # PROCESSORS 8: the 8-core rows really use eight threads.
    add_test(
        NAME tsan_cores
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tsan_cores.sh
                ${CMAKE_SOURCE_DIR}
    )
    set_tests_properties(tsan_cores PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 1800
                         FIXTURES_REQUIRED velo_tsan_build
                         PROCESSORS 8)

    # THE TSAN LANG SHARDS (nightly only: `nightly-tsan-lang`, no globs):
    # the test_lang_* binaries of build-tsan, each run alone, failing on
    # any ThreadSanitizer report or a nonzero exit (tools/tsan_lang.sh).
    # Five shards of about 20 min each: the whole set is ~100 CPU-minutes
    # under TSan, its longest binary (test_lang_exit_plan) past 30 min whole,
    # so it runs as four corpus shards (tests/unit/CMakeLists.txt).
    set(velo_tsan_lang_shards 5)
    foreach(_k RANGE 1 ${velo_tsan_lang_shards})
        add_test(
            NAME tsan_lang_${_k}of${velo_tsan_lang_shards}
            COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tsan_lang.sh
                    ${CMAKE_SOURCE_DIR} ${_k}/${velo_tsan_lang_shards}
        )
        set_tests_properties(tsan_lang_${_k}of${velo_tsan_lang_shards}
                             PROPERTIES
                             SKIP_RETURN_CODE 77 TIMEOUT 7200
                             FIXTURES_REQUIRED velo_tsan_build
                             PROCESSORS 2)
    endforeach()
endif()

# The self-test for tools/tsan_cores.sh: the gate's arms against a FAKE
# SanitizeThread dir whose velo is a stub (a report MUST fail it, a wrong
# checksum and a nonzero run too; the environment exit codes). Never
# touches the real build-tsan/, so it runs in every configure.
add_test(
    NAME tsan_cores_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tsan_cores_selftest.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(tsan_cores_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# The self-test for tools/tsan_lang.sh: a FAKE SanitizeThread dir whose
# tests are shell stubs (a clean one passes, a ThreadSanitizer report, a
# nonzero exit and a hang each FAIL it, the hang with a backtrace row; the
# shards partition the list). Never touches the real build-tsan/.
add_test(
    NAME tsan_lang_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/tsan_lang_selftest.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(tsan_lang_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# The MinGW CROSS build, same rot class and same shape (W-XBUILD):
# it broke at HEAD — test_lang_codegen's !_WIN32 guard drifted above
# ~200 lines of later test functions, undefined assert_codegen refs
# at link — unnoticed for 31 commits / two days because nothing
# built it (an unbuilt target rots in DAYS). COMPILE-only itself —
# RUNNING the .exes is `win_system_tests` (the system suite, over
# tests/system/run_tests.py's black-box corpus) and `win_unit_tests`
# (every unit .exe) below; the 38 integration binaries still have no
# gate and stay the by-hand wine recipe in CLAUDE.md. Skips 77 without
# a bootstrapped build-win/; loud 1 on a present-but-not-cross dir.
# No CMAKE_BUILD_TYPE-style self-guard
# needed (unlike tsan_build's): UNIX is FALSE under the MinGW
# toolchain file, so the whole enclosing if(UNIX) block — this gate
# included — is absent from a cross configure (verified: build-win's
# CTestTestfile registers only the system_<group> cases).
#
# FIXTURES_SETUP velo_win_build: `win_system_tests` below REQUIRES this
# fixture, the same DEPENDS-through-ctest-FIXTURES shape asan_build /
# codegen_parity_asan use — a fixture setup runs strictly BEFORE every
# test that requires it, so the cross build is always fresh before wine
# runs it. `win_system_tests` also checks for the binary directly (the
# asan_build posture: "each requirer reports its own 77").
add_test(
    NAME win_build
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/win_build.sh
)
set_tests_properties(win_build PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     FIXTURES_SETUP velo_win_build
                     PROCESSORS 4)

# THE WINDOWS-TARGET SYSTEM-SUITE GATE (gitea #244): runs the SAME
# black-box suite the `system_<group>` cases run, against build-win/src/velo.exe
# UNDER WINE, with the runner told the binary's TARGET is Windows
# (`--target=windows --host-wine`) — see tools/win_system_tests.sh's own
# header and systest/common.py's TARGET_WINDOWS/HOST_WINE comments for why
# that flag is the whole point: without it, a wine run's HOST is Linux,
# every POSIX-only-on-Windows row attempts to run against a binary that
# refuses it, and the resulting pile of artifact failures buries the
# one real Windows-only regression this gate exists to catch (twice in
# one week on the maintainer's own Visual Studio ctest: #190, then the
# `--check` row from #108). Skips 77 without a built build-win/src/
# velo.exe or without wine64 on PATH; VELO_WIN_SYSTEM_TESTS=0 opts out
# (documented in CLAUDE.md, alongside the wall-clock cost it adds —
# measured idle at ~5m45s standalone, under the 6-minute line that
# keeps it an ordinary ladder rung rather than RUN_SERIAL/nightly).
#
# gitea #247: TIMEOUT 1200 is KEPT, not raised, even though
# run_tests.py's own per-row timeouts now scale x4 under --host-wine —
# the scale only raises the CEILING a slow row may wait against, it does
# not slow down a PASSING row, so the whole-suite wall clock is
# unaffected in the ordinary case. MEASURED: three green
# `tools/verify.sh` runs at this ladder's standard ctest -j16 (beside
# test_lang_codegen, the contention that fails this gate when the
# ceiling is too low): 351.9s / 187.2s / 241.9s, all comfortably under 1200s
# and close to the ~345s idle-standalone figure above — so 1200s stays
# an honest ceiling for the loaded case, not a number inflated to paper
# over a still-flaky row. PROCESSORS 4 was reassessed at the same time
# and kept unchanged: it was already enough to make those three runs
# green (the timeout scale, not a PROCESSORS increase, is what fixed the
# #242 slice's flake), and ctest's PROCESSORS weighting cannot by itself
# keep this off the same core group as test_lang_codegen (which sets no
# PROCESSORS of its own) — the two really do run concurrently in the
# measurements above. PROCESSORS went 4 -> 5 on 2026-10-02 for a
# different reason: the gate now runs FIVE concurrent shards
# (tools/win_system_tests.sh's own header), one ctest slot each.
add_test(
    NAME win_system_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/win_system_tests.sh
)
# RUN_SERIAL on the three wine gates (win_system_tests, win_exports_def,
# win_unit_tests): they share one wineserver, which wedges when they run
# beside each other inside a wide parallel ctest (the nightly's three
# reds together, each green alone). A serial test runs with nothing else
# in flight.
set_tests_properties(win_system_tests PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 3000
                     FIXTURES_REQUIRED velo_win_build
                     RUN_SERIAL TRUE
                     PROCESSORS 5)
# TIMEOUT 1200 -> 3000: each shard's clock is 900 s scaled by the host's
# load factor (up to 3x, tools/win_system_tests.sh) so it holds the two
# passes a loaded-host retry can take (the lang shard is 211 s idle).

# MSVC's export table, by a relink of build-win's objects: a host @extern
# missing from the .def fails only there (tools/win_exports_def.sh).
add_test(
    NAME win_exports_def
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/win_exports_def.sh
)
set_tests_properties(win_exports_def PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300
                     FIXTURES_REQUIRED velo_win_build
                     RUN_SERIAL TRUE)

# THE WINDOWS-TARGET UNIT-SUITE GATE, the cheap optional follow-on
# (gitea #244 step 6): every unit .exe from the cross build, run under
# wine, ctest-less (see tools/win_unit_tests.sh). Measured idle: all 63
# binaries in ~11-19s, wine-startup-dominated — comfortably under the
# 3-minute line that made this worth an ordinary rung rather than a
# by-hand-only recipe. Same skip/opt-out posture as its siblings.
add_test(
    NAME win_unit_tests
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/win_unit_tests.sh
)
set_tests_properties(win_unit_tests PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900
                     FIXTURES_REQUIRED velo_win_build
                     RUN_SERIAL TRUE
                     PROCESSORS 4)

include(${CMAKE_CURRENT_SOURCE_DIR}/bench_gates.cmake)

# The self-test for tools/cores_sweep.sh (gitea #336 pass 2): the
# program-level `velo --cores N` sweep (parallel for, Domain fan-out,
# stdlib web server under httpbench). Shape and exit status on a stub
# velo, a failing run failing the script, usage / missing-binary codes,
# the real binary at --scale small, and a TEETH case (a copy with a wrong
# expected checksum must make the real compute program fail). Never a
# timing. Skips only its real-binary cases when there is no build.
add_test(
    NAME cores_sweep_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/cores_sweep_selftest.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(cores_sweep_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# The self-test for tools/flake_hunt.sh: pass/fail counting and exit
# status on stub commands, usage errors, the ctest arm, the load asked of
# the box's governor through a stub tools/velo_load.sh (the factor, the
# hunt's pid as the owner, the release, a refusal), the command's cage
# stopped with a killed hunt, and --lease through a stub landq.
# Skips without a user systemd session.
add_test(
    NAME flake_hunt_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/flake_hunt_selftest.sh
)
set_tests_properties(flake_hunt_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# The self-test for tools/velo_load.sh (gitea #1713): a real governor of
# its own state directory capped at one burner: the burner runs for a
# request, ends with the owner, dies with a governor killed by -9, comes
# back with a new governor, stops on a release, and the idle governor
# exits; a request without --pid is owned by the caller. Nightly (it
# burns a CPU): the `nightly-velo-load` row wakes it for the governor's
# code. Skips without a user systemd session.
add_test(
    NAME velo_load_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velo_load_selftest.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(velo_load_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# The self-test for tools/stress_nightly.sh (gitea #1622) on stub build
# dirs at load 0: the rotation, a flaky case against one found under
# load, a cage-killed slice, filing only under --file (a stub curl must
# see no other call), the stress lease through a stub landq. Skips
# without a user systemd session.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/stress_nightly_selftest.sh)
    add_test(
        NAME stress_nightly_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/stress_nightly_selftest.sh
    )
    set_tests_properties(stress_nightly_tooling PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()

# The self-test for tools/bench_report.sh (gitea #189 prep), on the
# cases_gate_tooling / scratch_selftest.sh pattern: every case runs
# entirely inside its own mktemp sandbox against FAKE fixtures (a
# throwaway build dir with a stub `velo` + stub `bench_*` scripts), so it
# never touches a real build, runs no real benchmark, and makes no repo
# copy. Checks the preamble fields are present and non-empty, `--trial`
# stamps the title, a missing bench dir / velo binary fails loudly rather
# than writing a silent empty report, and a TEETH case: a neutered copy of
# the script with its CPU-model line forced empty is caught by the same
# empty-field check the first case used, proving that check can fail.
# Skips 77 on the same default-path probe bench_lang_gate.sh uses
# (VELO_BUILD_BENCH is OFF by default), registered unconditionally for
# the same visibility reason as bench_lang_eval_runs above.
add_test(
    NAME bench_report_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/bench_report_selftest.sh
)
set_tests_properties(bench_report_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# The self-test for tools/idle_bench.sh (gitea #811), the unattended
# idle-box benchmark runner. STUB steps against a fixture /proc, loadavg
# and landing lock in one sandbox on the scratch root: it never runs a
# real benchmark, builds nothing and never reads the real /proc (this very
# ctest runs under tools/verify.sh, which the tool would call busy). Pins
# the wait-idle gate (live lock pid / verify.sh process / high load1 hold
# it; a stale lock does not), the load abort (mid-step and between steps,
# the aborted step's process gone, the rest NOT RUN), the NAMED RUNAWAY /
# CRASH / FAIL rows (time, output, memory), min-of-trials row comparison
# with regression flagging, bounded reads, and two neutered-copy teeth.
# ~30 s; skips only if the scratch root is unusable.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/idle_bench_selftest.sh)
    add_test(
        NAME idle_bench_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/idle_bench_selftest.sh
    )
    set_tests_properties(idle_bench_tooling PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()

# The self-test for tools/latency_report.sh (gitea #389): exit status and
# shape of the report, the hook being OFF by default, a network program
# skipped with a reason, and the planted-busy-loop teeth (a no-yield loop
# reports a longer VM slice and an over-budget count that its `coop` twin
# does not) read as reported values. Skips 77 without a built velo.
add_test(
    NAME latency_report_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/latency_report_selftest.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(latency_report_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# The self-test for tools/release_report.sh and the shared
# tools/report_preamble.sh (gitea #390): a busy box is refused, a trial
# run over two tiny programs writes a report with the shared preamble, a
# summary row and a section per reporter, --only/--skip select, and a
# reporter that cannot run fails the driver. Pass 2: the compiler and
# static sections over a miniature corpus (counters, rewind verdicts, the
# Opaque census, a regressed census recorded not fatal), fence-aware
# heading demotion, and --baseline: a planted baseline change reported as
# a Delta value. Exit status and shape only, never a measured number.
# Skips 77 without a built velo, GNU time, a compiler or the cgroup scope
# cage.
add_test(
    NAME release_report_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/release_report_selftest.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(release_report_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# A velo-trained classifier (hidden 0 and 6) replayed in NumPy through
# struct + json: file format, tokenizer, vocabulary mapping and forward
# pass, probabilities within 1e-5 of velo's own. Skips 77 without python3,
# NumPy or a memory cage.
add_test(
    NAME classifier_numpy_crosscheck
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/classifier_numpy_check.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(classifier_numpy_crosscheck PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

