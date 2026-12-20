# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "test_*.c")

if(WIN32)
    # test_log captures log output through POSIX fmemopen into a memory buffer
    # it reads back; there is no minimal Windows equivalent, so skip it there.
    list(REMOVE_ITEM TEST_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/test_log.c)
    # test_file_readdir's escape fixtures plant real symlink(2)s, which have
    # no portable equivalent to build here (backlog #80 slice 80-3). This
    # excludes the TEST, not the code under test: velo_file_readdir_rooted's
    # Windows arm still compiles unconditionally and is covered by
    # tools/win_build.sh (compile-only, the tsan_build precedent).
    list(REMOVE_ITEM TEST_SOURCES
         ${CMAKE_CURRENT_SOURCE_DIR}/test_file_readdir.c)
endif()

# test_sqlite3_codes pins the `sqlite3` module's mirrored result codes against
# the REAL sqlite3.h with _Static_asserts, so it needs that header. sqlite3 is
# an OPTIONAL system library — velo never links it — so on a machine without it
# the test is dropped rather than failing the build. Dropping it is safe in the
# direction that matters: the pin can only go missing where the module cannot
# be exercised at all.
# test_sqlite3lang drives the runtime's bind_text glue against a real SQLite,
# so it needs the header AND the library; dropped without them likewise.
if(NOT VELO_HAVE_SQLITE3)
    list(REMOVE_ITEM TEST_SOURCES
         ${CMAKE_CURRENT_SOURCE_DIR}/test_sqlite3_codes.c
         ${CMAKE_CURRENT_SOURCE_DIR}/test_sqlite3lang.c)
endif()
# test_pq_codes: the same pin for the `pq` module against libpq-fe.h
# (gitea #41) — header-only, dropped without libpq for the same reason
# (review Blocker: without this guard the glob compiles the pin
# unconditionally and the MinGW cross build — and any runtime-only
# libpq5 box — fails on the missing header).
if(NOT VELO_HAVE_LIBPQ)
    list(REMOVE_ITEM TEST_SOURCES
         ${CMAKE_CURRENT_SOURCE_DIR}/test_pq_codes.c)
endif()
# test_cuda_codes: the same pin for the `cuda` module against <cuda.h> /
# <nvrtc.h> (gitea #426) -- header-only, dropped without the CUDA toolkit for
# the same reason (the travel box and the MinGW cross build have none).
if(NOT VELO_HAVE_CUDA)
    list(REMOVE_ITEM TEST_SOURCES
         ${CMAKE_CURRENT_SOURCE_DIR}/test_cuda_codes.c)
endif()
# test_opencl_codes: the same pin for `gpu.opencl` against <CL/cl.h> (gitea
# #1698), dropped where CMake found no OpenCL headers.
if(NOT VELO_HAVE_OPENCL)
    list(REMOVE_ITEM TEST_SOURCES
         ${CMAKE_CURRENT_SOURCE_DIR}/test_opencl_codes.c)
endif()
# test_tls_shim runs a REAL handshake against the checked-in fixture pair, so
# it needs a TLS backend to exist. Without one, velo/tls.h's not-supported arm
# is what compiled and there is nothing to shake hands with — drop the test
# rather than fail the build, exactly as the two pins above are dropped.
# Built on Windows too since gitea #129 S3: its fixtures are velo_ipc_pair +
# velo_ipc_poll_in/out, and win_unit_tests runs it under wine.
if(NOT VELO_HAVE_TLS)
    list(REMOVE_ITEM TEST_SOURCES
         ${CMAKE_CURRENT_SOURCE_DIR}/test_tls_shim.c)
endif()
# It needs only the HEADER: every assertion is compile-time, so there is
# nothing to link against.
if(VELO_HAVE_SQLITE3 AND SQLITE3_INCLUDE_DIR)
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_sqlite3_codes.c
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_sqlite3lang.c
                 APPEND PROPERTY INCLUDE_DIRECTORIES ${SQLITE3_INCLUDE_DIR})
endif()
if(VELO_HAVE_CUDA AND CUDA_INCLUDE_DIR)
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cuda_codes.c
                 APPEND PROPERTY INCLUDE_DIRECTORIES ${CUDA_INCLUDE_DIR})
endif()
if(VELO_HAVE_OPENCL AND OPENCL_INCLUDE_DIR)
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_opencl_codes.c
                 APPEND PROPERTY INCLUDE_DIRECTORIES ${OPENCL_INCLUDE_DIR})
endif()
if(VELO_HAVE_LIBPQ AND LIBPQ_INCLUDE_DIR)
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_pq_codes.c
                 APPEND PROPERTY INCLUDE_DIRECTORIES ${LIBPQ_INCLUDE_DIR})
endif()
# The fixture pair's directory, so the pin needs no assumption about ctest's
# working directory (which is not the repo root).
if(VELO_HAVE_TLS)
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_tls_shim.c
                 APPEND PROPERTY COMPILE_DEFINITIONS
                 "VELO_TLS_FIXTURE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/tls\"")
endif()

# The checked-in safetensors fixtures (gitea #1707), passed to the cases as
# an argument: ctest's working directory is not the source tree.
set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_codegen_safetensors.c
             APPEND PROPERTY COMPILE_DEFINITIONS
             "VELO_SAFETENSORS_FIXTURE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/safetensors\"")

# The checked-in PNG fixtures (gitea #1653), read by the C core's test and
# passed to the image cases as an argument.
set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_imagepng.c
                    ${CMAKE_CURRENT_SOURCE_DIR}/test_lang_codegen_image_png.c
             APPEND PROPERTY COMPILE_DEFINITIONS
             "VELO_PNG_FIXTURE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/png\"")

# The generated CLI page its unit case reads (the Environment column is pinned
# against cli_env_exempt).
set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/test_cli.c
             APPEND PROPERTY COMPILE_DEFINITIONS
             "VELO_CLI_DOC_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/../../docs/cli.md\"")

# test_module_dynamic dlopens plugins built as loadable .so's; it is POSIX-only
# (a MODULE .so + ENABLE_EXPORTS on the test exe) and needs special target
# properties, so it is handled explicitly below rather than by the generic loop.
list(REMOVE_ITEM TEST_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/test_module_dynamic.c)
# test_ptrie_heap_env is built once per case (PH_ENV_CASE), below.
list(REMOVE_ITEM TEST_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_heap_env.c)

# Unit tests that exercise the collections/formats layer (ptrie, hashmap, json,
# regex). Everything else needs only the core runtime.
set(VELO_LIB_TESTS
    test_cli
    test_subprocess_no_launcher
    test_subprocess_table
    test_term
    test_csprng
    test_hashkey
    test_profile
    test_cuda_args
    test_cuda_codes
    test_opencl_codes
    test_tls_shim
    test_hashmap
    test_json_parser
    test_lisp_eval
    test_lisp_session
    test_lisp_stream
    test_lisp_value
    test_ptrie
    test_ptrie_node_release
    test_ptrie_own_domain
    test_ptrie_pool
    test_ptrie_heap
    test_ptrie_value_model
    test_ptrie_remove
    test_ptrie_model
    test_ptrie_multiwriter
    test_ptrie_update
    test_ptrie_attempt
    test_ptrie_keyed
    test_ptrie_lost_cas
    test_ptrie_combine
    test_ptrie_dense
    test_ptrie_value_refs
    test_regex
    test_regex_run
    test_zlibcore
    test_sodiumcore
    test_imagecore
    test_imagepng)

# Tests for the domain.velo front-end link velo_lang (pulls lib + core).
# test_dtype is here for ONE symbol — velo_lang_dtype_compute_kind, the
# checker's half of the dtype table (type.c). The conversions themselves are
# header-only and need nothing linked. test_tensorkern is here for ONE symbol
# too — `velo_lang_trap_numeric_on`, the numerical guard's flag (trap.c), which
# is the one thing trap.h deliberately does NOT define in the header so that
# every translation unit agrees on one gate.
set(VELO_LANG_TESTS
    test_dtype
    test_bytesconv
    test_csvscan
    test_oslang
    test_mathlang
    test_print_text
    test_tensorkern
    test_tensoraccel
    test_tensoraccel_cblas
    test_debug_session
    test_handle_move
    test_lang_file_latch
    test_sqlite3lang
    test_lang_future_pool
    test_lang_shared_coll
    test_lang_served
    test_lang_cgrt_fault
    test_lang_coop_tick
    test_lang_cgcarry
    test_lang_cgstruct
    test_lang_render
    test_lang_pool_rewind
    test_lang_keyed_counts
    test_lang_keyed_counts_native
    test_lang_diag
    test_lang_checkstats
    test_lang_meta
    test_lang_param
    test_lang_lexer
    test_lang_lexer_line
    test_lang_parser
    test_lang_error_name
    test_lang_astvalue
    test_lang_eval
    test_lang_vm
    test_lang_vm_kinds
    test_lang_vm_arrays
    test_lang_vm_noreturn_retain
    test_lang_vm_complex_load
    test_lang_debug
    test_bytecode_ops
    test_lang_parity
    test_lang_typecheck_containers_structs_loops
    test_lang_typecheck_crossings_spawn
    test_lang_typecheck_defer_bodies
    test_lang_typecheck_del
    test_lang_typecheck_limits
    test_lang_typecheck_logging
    test_lang_typecheck_facts
    test_lang_typecheck_stored_results
    test_lang_typecheck_mocks
    test_lang_typecheck_discard
    test_lang_typecheck_tensor_nn
    test_lang_typecheck_tensor_conv
    test_lang_typecheck_tensor_libm
    test_lang_typecheck_tensor_binary
    test_lang_typecheck_shared
    test_lang_typecheck_defer_faults
    test_lang_typecheck_diagnostics_entry
    test_lang_typecheck_extern_export
    test_lang_typecheck_flow_merges
    test_lang_typecheck_function_effects
    test_lang_typecheck_generics_inference
    test_lang_typecheck_io_handles
    test_lang_typecheck_json_derive
    test_lang_typecheck_toml_derive
    test_lang_typecheck_csv_derive
    test_lang_typecheck_macros
    test_lang_typecheck_mutability_frozen
    test_lang_typecheck_nocopy
    test_lang_typecheck_operators_dunders
    test_lang_typecheck_optional
    test_lang_typecheck_patterns_sums
    test_lang_typecheck_pysmall
    test_lang_typecheck_pymeth
    test_lang_typecheck_refinements
    test_lang_typecheck_scaling
    test_lang_typecheck_strings_scalars_consts
    test_lang_typecheck_task_fault
    test_lang_typecheck_tensors_arrays
    test_lang_typecheck_variant_patterns
    test_lang_typecheck_yield_frozen
    test_lang_typecheck_soundness_census
    test_lang_escape
    test_lang_placement
    test_lang_section_gc
    test_lang_rx_summary
    test_lang_cancel_plan
    test_lang_exit_plan
    test_lang_gen_plan
    test_lang_codegen_memo
    test_lang_fault_plan
    test_lang_capture_plan
    test_lang_chan_bind_plan
    test_lang_recursion_plan
    test_lang_extern_abi
    test_lang_codegen_entry_extern_eval
    test_lang_codegen_extern_runs
    test_lang_codegen_copy
    test_lang_codegen_macros_refine
    test_lang_codegen_autograd_rows
    test_lang_codegen_bytes_async_tls
    test_lang_codegen_sums_generators
    test_lang_codegen_gen_trace
    test_lang_codegen_sync_calls_http
    test_lang_codegen_chan_domain
    test_lang_codegen_domain_arrays
    test_lang_codegen_emit_stdlib
    test_lang_codegen_emit_coop
    test_lang_codegen_read_chunk
    test_lang_codegen_file_api
    test_lang_codegen_bytesconv
    test_lang_codegen_safetensors
    test_lang_codegen_pfor_chunks
    test_lang_codegen_file_park
    test_lang_codegen_os
    test_lang_codegen_sim
    test_lang_codegen_str_append
    test_lang_codegen_long_lived
    test_lang_codegen_del
    test_lang_codegen_served
    test_lang_codegen_error_name
    test_lang_codegen_logging
    test_lang_codegen_discard
    test_lang_codegen_nested_places
    test_lang_codegen_dos
    test_lang_codegen_async_match_arg
    test_lang_codegen_proto_void
    test_lang_codegen_supervise
    test_lang_codegen_time
    test_lang_codegen_periodic
    test_lang_codegen_cancel
    test_lang_codegen_gen_carry
    test_lang_codegen_pipe_write
    test_lang_codegen_str_render
    test_lang_codegen_param
    test_lang_codegen_limits
    test_lang_codegen_keyed_eq
    test_lang_codegen_domain_loop
    test_lang_codegen_sum_eq
    test_lang_codegen_iter_mutation
    test_lang_codegen_list_insert
    test_lang_codegen_list_extend
    test_lang_codegen_method_defaults
    test_lang_codegen_default_scope
    test_lang_codegen_comment_text
    test_lang_codegen_reserved_names
    test_lang_codegen_sum
    test_lang_codegen_enum_iter
    test_lang_codegen_random_choices
    test_lang_codegen_chan_operand
    test_lang_codegen_chan_elem
    test_lang_codegen_tensor_nn
    test_lang_codegen_tensor_conv
    test_lang_codegen_tensor_libm
    test_lang_codegen_tensor_binary
    test_lang_codegen_bit_aug_ops
    test_lang_codegen_prelude
    test_lang_codegen_task_fault
    test_lang_codegen_pysmall
    test_lang_codegen_pymeth
    test_lang_codegen_fault_msg
    test_lang_codegen_call_depth
    test_lang_codegen_json_paths
    test_lang_codegen_regex_api
    test_lang_codegen_json_derive
    test_lang_codegen_html
    test_lang_codegen_xml
    test_lang_codegen_toml
    test_lang_codegen_markdown
    test_lang_codegen_csv
    test_lang_codegen_image
    test_lang_codegen_image_png
    test_lang_codegen_derive_iter_sum
    test_lang_codegen_chart
    test_lang_codegen_color
    test_lang_codegen_css
    test_lang_codegen_zlib
    test_lang_codegen_sodium
    test_lang_codegen_svg
    test_lang_codegen_optional
    test_lang_codegen_set_algebra
    test_lang_codegen_dict_merge
    test_lang_codegen_match
    test_lang_codegen_heads
    test_lang_codegen_shared
    test_lang_codegen_subprocess
    test_lang_codegen_term
    test_lang_codegen_stdio
    test_lang_codegen_connect
    test_lang_codegen_peer
    test_lang_codegen_extern_abi
    test_lang_codegen_shell_gaps
    test_lang_codegen_convergence
    test_lang_loader
    test_lang_native_privacy
    test_lang_packages
    test_lang_prelude
    test_lang_uses
    test_pathlang_dir
    test_pathlang_cwd
    test_velo_case)

# THE CHECKER's unit tests are several binaries split by feature
# (test_lang_typecheck_<feature>.c, cases in
# tests/lang_cases/typecheck/<feature>.velo); each is its own ctest case and
# links the shared helpers lang_typecheck_harness.c.
set(VELO_LANG_TYPECHECK_TESTS
    test_lang_typecheck_containers_structs_loops
    test_lang_typecheck_crossings_spawn
    test_lang_typecheck_defer_bodies
    test_lang_typecheck_del
    test_lang_typecheck_limits
    test_lang_typecheck_logging
    test_lang_typecheck_facts
    test_lang_typecheck_stored_results
    test_lang_typecheck_mocks
    test_lang_typecheck_discard
    test_lang_typecheck_tensor_nn
    test_lang_typecheck_tensor_conv
    test_lang_typecheck_tensor_libm
    test_lang_typecheck_tensor_binary
    test_lang_typecheck_shared
    test_lang_typecheck_defer_faults
    test_lang_typecheck_diagnostics_entry
    test_lang_typecheck_extern_export
    test_lang_typecheck_flow_merges
    test_lang_typecheck_function_effects
    test_lang_typecheck_generics_inference
    test_lang_typecheck_io_handles
    test_lang_typecheck_json_derive
    test_lang_typecheck_toml_derive
    test_lang_typecheck_csv_derive
    test_lang_typecheck_macros
    test_lang_typecheck_mutability_frozen
    test_lang_typecheck_nocopy
    test_lang_typecheck_operators_dunders
    test_lang_typecheck_optional
    test_lang_typecheck_patterns_sums
    test_lang_typecheck_pysmall
    test_lang_typecheck_pymeth
    test_lang_typecheck_refinements
    test_lang_typecheck_scaling
    test_lang_typecheck_strings_scalars_consts
    test_lang_typecheck_task_fault
    test_lang_typecheck_tensors_arrays
    test_lang_typecheck_variant_patterns
    test_lang_typecheck_yield_frozen
    test_lang_typecheck_soundness_census
)

foreach(SOURCE_FILE ${TEST_SOURCES})
    # Strip paths and extensions to isolate the base name (e.g., "test_ref")
    get_filename_component(TEST_NAME ${SOURCE_FILE} NAME_WE)

    if(TEST_NAME IN_LIST VELO_LANG_TESTS)
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} FALSE velo_lang)
        # domain.velo test source lives in tests/lang_cases/<group>.velo, loaded
        # at runtime (test_velo_case.h) so the C stays small.
        target_compile_definitions(${TEST_NAME} PRIVATE
            VELO_LANG_CASE_DIR="${CMAKE_SOURCE_DIR}/tests/lang_cases")
    elseif(TEST_NAME IN_LIST VELO_LIB_TESTS)
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} FALSE velo_lib)
    else()
        add_velo_test(${TEST_NAME} ${SOURCE_FILE} FALSE velo_core)
    endif()
endforeach()

if(VELO_HAVE_SQLITE3)
    target_link_libraries(test_sqlite3lang PRIVATE ${SQLITE3_LIBRARY})
endif()

# test_ptrie again at WIDTH 5 (the VELO_PTRIE_WIDTH=5 compile definition; 6
# is the default), so both widths' node packing is pinned in every build:
# ptrie.c is compiled into the test itself with the width defined, and its
# velo_ptrie_* definitions are the ones the link uses (velo_lib's ptrie object
# is never pulled in). Every *_w5 below is its test at the other width; in a
# tree configured with VELO_PTRIE_WIDTH=5 they repeat the default.
add_velo_test(test_ptrie_w5 ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie.c FALSE
              velo_lib)
target_sources(test_ptrie_w5 PRIVATE ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
target_compile_definitions(test_ptrie_w5 PRIVATE VELO_PTRIE_WIDTH=5)
add_velo_test(test_ptrie_dense_w5 ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_dense.c
              FALSE velo_lib)
target_sources(test_ptrie_dense_w5 PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
target_compile_definitions(test_ptrie_dense_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# Every ptrie node is released through the node-access seam: ptrie.c is
# unity-included with a counting node allocator (PT_NODE_ALLOC /
# PT_NODE_RELEASE), so a release that bypasses pt_block_destroy shows. The
# generic loop registers it against velo_lib (the pool); velo_lib's own ptrie
# object is never pulled in. It needs ptrie.c's dir.
target_include_directories(test_ptrie_node_release PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)

# A trie's own QSBR domain (lazy creation, the trim after a draining
# reclaim, a failed creation): ptrie.c unity-included with a failing
# PT_DOMAIN_CREATE seam. It needs ptrie.c's dir.
target_include_directories(test_ptrie_own_domain PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)

# What a ptrie stores per key (map, set; list, random and high-bit keys),
# exactly: ptrie.c unity-included with a node allocator that counts live
# nodes and bytes.
target_include_directories(test_ptrie_value_model PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_value_model_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_value_model.c FALSE
              velo_lib)
target_include_directories(test_ptrie_value_model_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_value_model_w5 PRIVATE
                           VELO_PTRIE_WIDTH=5)

# velo_ptrie_remove and the shape a removal leaves (nodes and bytes equal to a
# fresh build), at both widths: ptrie.c unity-included with a counting node
# allocator.
target_include_directories(test_ptrie_remove PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_remove_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_remove.c FALSE velo_lib)
target_include_directories(test_ptrie_remove_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_remove_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# Random operations against a model, the trie's blocks and bytes checked
# against a fresh build of the model's keys, at both widths: ptrie.c
# unity-included with a counting node allocator.
target_include_directories(test_ptrie_model PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_model_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_model.c FALSE velo_lib)
target_include_directories(test_ptrie_model_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_model_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# velo_ptrie_update's contract, and a writer without a scheduler stalled in
# its callback while another such writer displaces and reclaims (ASan sees a
# freed node read if the own-domain lock does not span the whole write).
target_include_directories(test_ptrie_update PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)

# The attempt API (read set incl. absent keys, write set, rebase, the commit
# gate, the own-domain lock), deterministic; ptrie.c unity-included to read
# the root word's gate bit.
target_include_directories(test_ptrie_attempt PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_attempt_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_attempt.c FALSE velo_lib)
target_include_directories(test_ptrie_attempt_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_attempt_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# A keyed trie (hashed keys, stored key words, collision buckets): every op on
# a map and a set under a colliding hash, storage exactly (no collision costs
# one key word), bucket fold-back, key references; at both widths.
target_include_directories(test_ptrie_keyed PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_keyed_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_keyed.c FALSE velo_lib)
target_include_directories(test_ptrie_keyed_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_keyed_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# A single op's lost root CAS, forced through ptrie_commit.inc's PT_BEFORE_PUBLISH
# seam (a rival write published between build and publish): the commit
# statistics, both writes landing, and random rivals against a model; at
# both widths.
target_include_directories(test_ptrie_lost_cas PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_lost_cas_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_lost_cas.c FALSE velo_lib)
target_include_directories(test_ptrie_lost_cas_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_lost_cas_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# The memoized emitter predicates read the private cg_t (src/velo/lang).
target_include_directories(test_lang_codegen_memo PRIVATE
                           ${CMAKE_SOURCE_DIR}/src
                           ${CMAKE_SOURCE_DIR}/src/velo/lang)

# A shared List's whole reads (walk, slice, `in`) are ONE snapshot: a rival
# write committed by the SHARED_AFTER_ELEMENT seam between two element reads
# of one read (shared_coll.c compiled in).
target_include_directories(test_lang_shared_snapshot PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lang)
target_link_libraries(test_lang_shared_snapshot PRIVATE velo_lib velo_core
                      $<$<NOT:$<C_COMPILER_ID:MSVC>>:m>)

# The opt-out arm (no commit combining, -DVELO_PTRIE_COMBINE=OFF's ptrie),
# whatever the build's option: the lost-CAS cases, and the multi-writer
# suite racing root CASes with rebase alone.
add_velo_test(test_ptrie_lost_cas_alone
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_lost_cas.c FALSE velo_lib)
target_include_directories(test_ptrie_lost_cas_alone PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_lost_cas_alone PRIVATE
                           VELO_PTRIE_COMBINE_OFF=1)
add_velo_test(test_ptrie_multiwriter_alone
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_multiwriter.c FALSE
              velo_lib)
target_sources(test_ptrie_multiwriter_alone PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
target_compile_definitions(test_ptrie_multiwriter_alone PRIVATE
                           VELO_PTRIE_COMBINE_OFF=1)

# Commit combining (ptrie_combine.inc), deterministically: published ops
# pushed by the test, one combiner run, every op's result and the trie
# against a model, the snapshot untouched while a batch builds, a lost batch
# CAS merging at the root or building again; at both widths.
target_include_directories(test_ptrie_combine PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
add_velo_test(test_ptrie_combine_w5
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_combine.c FALSE velo_lib)
target_include_directories(test_ptrie_combine_w5 PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib)
target_compile_definitions(test_ptrie_combine_w5 PRIVATE VELO_PTRIE_WIDTH=5)

# The ptrie suites again with combining FORCED (every single op publishes
# and is applied by a lane's combiner; VELO_PTRIE_COMBINE_FORCE), at both
# widths where the suite has a WIDTH 5 twin: ptrie.c is compiled into each
# (or unity-included, with its dir), so the build's own VELO_PTRIE_COMBINE
# does not matter. test_ptrie_multiwriter_engage runs combining as it
# engages and disengages for real (a writer's first measured loss engages
# the trie; lone tenures vote it out), and
# test_ptrie_multiwriter_combining30 forced with 30 writers (the update sum,
# the removers and the transfers, fewer ops); tools/tsan_cores.sh runs
# _engage, _combining, _combining12 and _combining30.
foreach(_base test_ptrie test_ptrie_model test_ptrie_keyed test_ptrie_remove
        test_ptrie_update test_ptrie_attempt test_ptrie_value_refs
        test_ptrie_node_release test_ptrie_multiwriter test_ptrie_dense)
    foreach(_w 6 5)
        if(_w EQUAL 5 AND NOT _base MATCHES
           "^test_ptrie(_model|_keyed|_remove|_attempt|_dense)?$")
            continue()
        endif()
        set(_t ${_base}_combining)
        if(_w EQUAL 5)
            set(_t ${_base}_w5_combining)
        endif()
        add_velo_test(${_t} ${CMAKE_CURRENT_SOURCE_DIR}/${_base}.c FALSE
                      velo_lib)
        target_include_directories(${_t} PRIVATE
                                   ${CMAKE_SOURCE_DIR}/src/velo/lib)
        target_compile_definitions(${_t} PRIVATE VELO_PTRIE_COMBINE=1
                                   VELO_PTRIE_COMBINE_FORCE=1)
        if(_w EQUAL 5)
            target_compile_definitions(${_t} PRIVATE VELO_PTRIE_WIDTH=5)
        endif()
        if(_base MATCHES "^test_ptrie(_value_refs|_multiwriter|_dense)?$")
            target_sources(${_t} PRIVATE
                           ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
        endif()
    endforeach()
endforeach()
# The multi-writer suite with combining as it engages (not forced: any
# measured loss engages the trie, and its tenures disengage it), and forced
# with 30 writers.
add_velo_test(test_ptrie_multiwriter_engage
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_multiwriter.c FALSE
              velo_lib)
target_sources(test_ptrie_multiwriter_engage PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
target_compile_definitions(test_ptrie_multiwriter_engage PRIVATE
                           VELO_PTRIE_COMBINE=1 PT_COMBINE_ENGAGE_LOST=1u
                           PT_SENSE_WARM=1u)
add_velo_test(test_ptrie_multiwriter_combining30
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_multiwriter.c FALSE
              velo_lib)
target_sources(test_ptrie_multiwriter_combining30 PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
target_compile_definitions(test_ptrie_multiwriter_combining30 PRIVATE
                           VELO_PTRIE_COMBINE=1 VELO_PTRIE_COMBINE_FORCE=1
                           MW_WRITERS=30 MW_OPS_DIV=64
                           MW_SINGLE_OPS_ONLY)
# Forced with 12 writers, every case, a sixteenth of the ops (more waiters
# than lanes on every case; tools/tsan_cores.sh runs it).
add_velo_test(test_ptrie_multiwriter_combining12
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_multiwriter.c FALSE
              velo_lib)
target_sources(test_ptrie_multiwriter_combining12 PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c)
target_compile_definitions(test_ptrie_multiwriter_combining12 PRIVATE
                           VELO_PTRIE_COMBINE=1 VELO_PTRIE_COMBINE_FORCE=1
                           MW_WRITERS=12 MW_OPS_DIV=16)

# The region heap with 2 MiB chunks (64 MiB is the default), so its cases,
# the trie ones included, cross chunk ends every few thousand blocks:
# ptrie_heap.c is compiled into the test with the small chunk, and its
# definitions are the ones the link uses (velo_lib's heap object is never
# pulled in), as ptrie.c is for the *_w5 variants.
add_velo_test(test_ptrie_heap_chunk2m
              ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_heap.c FALSE velo_lib)
target_sources(test_ptrie_heap_chunk2m PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie_heap.c)
target_compile_definitions(test_ptrie_heap_chunk2m PRIVATE
                           VELO_PTRIE_HEAP_CHUNK_LOG=21)

# VELO_PTRIE_RESERVE_GB is read once, at the heap's first chunk, so each case
# is a process of its own: one executable per PH_ENV_CASE, with the heap
# compiled in at 2 MiB chunks as above.
set(_ph_env_cases set explicit once)
foreach(_i RANGE 1 3)
    math(EXPR _k "${_i} - 1")
    list(GET _ph_env_cases ${_k} _case)
    set(_t test_ptrie_heap_env_${_case})
    add_velo_test(${_t} ${CMAKE_CURRENT_SOURCE_DIR}/test_ptrie_heap_env.c
                  FALSE velo_lib)
    target_sources(${_t} PRIVATE ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie_heap.c)
    target_compile_definitions(${_t} PRIVATE VELO_PTRIE_HEAP_CHUNK_LOG=21
                               PH_ENV_CASE=${_i})
endforeach()

# Run the velo binary on a console of their own (Windows; the VT cases skip
# under wine, and so do test_shell_console's Ctrl-C rows).
foreach(t test_console_render test_console_render_lf_residue
          test_shell_console)
    if(TARGET velo)
        target_compile_definitions(${t} PRIVATE
                                   VELO_EXE="$<TARGET_FILE:velo>")
        add_dependencies(${t} velo)
    else()
        target_compile_definitions(${t} PRIVATE VELO_EXE="velo")
    endif()
endforeach()

# test_tz proves tz.c's ICU arm (Windows' named-zone source, gitea #129) on a
# POSIX host against the TZif arm, through the host's libicu: the library path
# and its symbol-version suffix (Linux libicu exports `ucal_open_78`, Windows'
# icu.dll the bare name) are handed to the test, which dlopens it at run time —
# nothing links ICU. Without libicu the two ICU tests IGNORE. The header pin
# needs only the include dir. On Windows the test drives the real system
# icu.dll loader instead, so none of this applies.
if(NOT WIN32)
    find_package(ICU COMPONENTS i18n uc QUIET)
    # The RELEASE path, not ICU_I18N_LIBRARY: with both debug and release
    # found, FindICU makes that an `optimized;…;debug;…` list.
    set(VELO_ICU_I18N_PATH "${ICU_I18N_LIBRARY_RELEASE}")
    if(NOT VELO_ICU_I18N_PATH)
        set(VELO_ICU_I18N_PATH "${ICU_I18N_LIBRARY}")
    endif()
    if(ICU_FOUND AND VELO_ICU_I18N_PATH AND ICU_VERSION)
        string(REGEX MATCH "^[0-9]+" VELO_ICU_MAJOR "${ICU_VERSION}")
        target_compile_definitions(test_tz PRIVATE
            VELO_TZ_TEST_ICU_LIB="${VELO_ICU_I18N_PATH}"
            VELO_TZ_TEST_ICU_SUFFIX="_${VELO_ICU_MAJOR}"
            VELO_TZ_TEST_HAVE_ICU_H=1)
        target_include_directories(test_tz SYSTEM PRIVATE ${ICU_INCLUDE_DIRS})
    endif()
endif()

# THE C-BACKEND DIFFERENTIAL is several binaries split by concern
# (test_lang_codegen_<concern>.c, 2026-10-13), each its own ctest case so ctest
# runs them side by side; every one links the shared harness
# lang_codegen_harness.c (private header lang_codegen_harness.h), and every
# setting below applies to each part alike.
set(VELO_LANG_CODEGEN_TESTS
    test_lang_codegen_entry_extern_eval
    test_lang_codegen_extern_runs
    test_lang_codegen_copy
    test_lang_codegen_macros_refine
    test_lang_codegen_autograd_rows
    test_lang_codegen_bytes_async_tls
    test_lang_codegen_sums_generators
    test_lang_codegen_gen_trace
    test_lang_codegen_sync_calls_http
    test_lang_codegen_chan_domain
    test_lang_codegen_domain_arrays
    test_lang_codegen_emit_stdlib
    test_lang_codegen_emit_coop
    test_lang_codegen_read_chunk
    test_lang_codegen_file_api
    test_lang_codegen_bytesconv
    test_lang_codegen_safetensors
    test_lang_codegen_pfor_chunks
    test_lang_codegen_file_park
    test_lang_codegen_os
    test_lang_codegen_sim
    test_lang_codegen_str_append
    test_lang_codegen_long_lived
    test_lang_codegen_del
    test_lang_codegen_served
    test_lang_codegen_error_name
    test_lang_codegen_logging
    test_lang_codegen_discard
    test_lang_codegen_nested_places
    test_lang_codegen_dos
    test_lang_codegen_async_match_arg
    test_lang_codegen_proto_void
    test_lang_codegen_supervise
    test_lang_codegen_time
    test_lang_codegen_periodic
    test_lang_codegen_cancel
    test_lang_codegen_gen_carry
    test_lang_codegen_pipe_write
    test_lang_codegen_str_render
    test_lang_codegen_param
    test_lang_codegen_limits
    test_lang_codegen_keyed_eq
    test_lang_codegen_domain_loop
    test_lang_codegen_sum_eq
    test_lang_codegen_iter_mutation
    test_lang_codegen_list_insert
    test_lang_codegen_list_extend
    test_lang_codegen_method_defaults
    test_lang_codegen_default_scope
    test_lang_codegen_comment_text
    test_lang_codegen_reserved_names
    test_lang_codegen_sum
    test_lang_codegen_enum_iter
    test_lang_codegen_random_choices
    test_lang_codegen_chan_operand
    test_lang_codegen_chan_elem
    test_lang_codegen_tensor_nn
    test_lang_codegen_tensor_conv
    test_lang_codegen_tensor_libm
    test_lang_codegen_tensor_binary
    test_lang_codegen_bit_aug_ops
    test_lang_codegen_prelude
    test_lang_codegen_task_fault
    test_lang_codegen_pysmall
    test_lang_codegen_pymeth
    test_lang_codegen_fault_msg
    test_lang_codegen_call_depth
    test_lang_codegen_json_paths
    test_lang_codegen_regex_api
    test_lang_codegen_json_derive
    test_lang_codegen_html
    test_lang_codegen_xml
    test_lang_codegen_toml
    test_lang_codegen_markdown
    test_lang_codegen_csv
    test_lang_codegen_image
    test_lang_codegen_image_png
    test_lang_codegen_derive_iter_sum
    test_lang_codegen_chart
    test_lang_codegen_color
    test_lang_codegen_css
    test_lang_codegen_zlib
    test_lang_codegen_sodium
    test_lang_codegen_svg
    test_lang_codegen_optional
    test_lang_codegen_set_algebra
    test_lang_codegen_dict_merge
    test_lang_codegen_match
    test_lang_codegen_heads
    test_lang_codegen_shared
    test_lang_codegen_subprocess
    test_lang_codegen_term
    test_lang_codegen_stdio
    test_lang_codegen_connect
    test_lang_codegen_peer
    test_lang_codegen_extern_abi
    test_lang_codegen_shell_gaps
    test_lang_codegen_convergence)
foreach(t ${VELO_LANG_CODEGEN_TESTS})
    target_sources(${t} PRIVATE lang_codegen_harness.c)
endforeach()

foreach(t ${VELO_LANG_TYPECHECK_TESTS})
    target_sources(${t} PRIVATE lang_typecheck_harness.c)
endforeach()

# The generator plan's cross-check (gitea #568 S1) rides the exit plan's
# corpus harness: one compile of every program under both recorders.
target_sources(test_lang_exit_plan PRIVATE gen_plan_xcheck.c
                                          extern_plan_xcheck.c)
# ... and so does the recorded @extern plan's (gitea #569 S2), which leg 3
# of test_lang_extern_abi also runs over its shape table.
target_sources(test_lang_extern_abi PRIVATE extern_plan_xcheck.c)

# test_lang_codegen_* shell out to a C compiler to build + run each generated
# program, so they need the compiler, the public include dir, and the archives
# to link (the same runtime the interpreters use). POSIX, and Windows under
# MSVC, whose cl compiles the generated C (VELO_CG_MSVC); on a MinGW build the
# test bodies are compiled out.
# (No `TARGET` guard: the glob above creates a target for every test_*.c and
# drops only test_log on WIN32, so every named target here always exists — a
# guard would read as if one might not.)
#
# Under MSVC ctest starts each one through the launcher in
# tests/system/systest/msvc.py (DEC-MSVC-5): it gives the harness cl's
# environment (DEC-MSVC-1) and the Job-object cage. That takes the
# TEST_LAUNCHER property (CMake 3.29) and Python; without either the bodies
# are compiled out as under MinGW.
set(VELO_CG_ON_MSVC FALSE)
if(MSVC AND NOT CMAKE_VERSION VERSION_LESS 3.29)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        set(VELO_CG_ON_MSVC TRUE)
    endif()
endif()
if(NOT WIN32 OR VELO_CG_ON_MSVC)
    # The COMPILE FLAGS are a path, not a value (H1). Baking the flags in here
    # with file(STRINGS) would copy them into the binary at configure time, and
    # a copy is the one thing tools/codegen_parity.cflags exists to prevent:
    # editing the file — or deleting it — would leave a green build compiling
    # generated C with yesterday's set. tests/test_cflags.h reads the path when
    # the harness runs, so a missing or gutted file is loud at the moment it
    # matters. Same posture as `velo --emit-c --check`
    # (VELO_CHECK_CFLAGS_FILE_DEFAULT in src/CMakeLists.txt). cl reads its
    # twin, tools/codegen_parity_msvc.cflags.
    set(_velo_cg_cflags "${CMAKE_SOURCE_DIR}/tools/codegen_parity.cflags")
    if(MSVC)
        set(_velo_cg_cflags
            "${CMAKE_SOURCE_DIR}/tools/codegen_parity_msvc.cflags")
    endif()
    set(VELO_LANG_CODEGEN_DEFS
        VELO_CC="${CMAKE_C_COMPILER}"
        VELO_CG_INCLUDE="${CMAKE_SOURCE_DIR}/include"
        VELO_CG_CFLAGS_FILE="${_velo_cg_cflags}"
        # The CHECKED-IN certificate/key pair, for the parking-TLS cases (gitea
        # #127 / C16). They take it as ARGUMENTS (DEC-CLS-4(b)) and a relative
        # path would depend on ctest's working directory, which is not the
        # source tree -- the same reason test_tls_shim.c is given this define.
        "VELO_TLS_FIXTURE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/tls\"")
    # VELO_CG_LIBS is set PER TARGET below (the fixture-library binary
    # extends it).
    #
    # Only the runtime archives: a generated program never links the compiler
    # (docs/dev/architecture-layers.md). They are handed to its link by PATH,
    # so CMake's usage requirements do not travel with them and the runtime's
    # system dependencies are repeated here.
    #
    # Each path is QUOTED inside the string (velo_c_quoted_args,
    # src/CMakeLists.txt): a build directory or a library under a path with a
    # space stays one word on the shell or cmd.exe line the harness pastes it
    # into; the `link_path_space` ctest case pins it.
    #
    # ${VELO_CBLAS_LINK_ARGS} is one (T6-2): the tensor kernels' delegate lives in
    # velo_lang_rt. Empty on a default build, where the delegate is not
    # compiled at all.
    #
    # ${VELO_TLS_LINK} is the other (gitea #126): the
    # `tls` module's shim lives in velo_lib and calls OpenSSL, so any case
    # binding something from velo/tls.h pulls tls.o into the generated
    # program's link. Empty on a build with no OpenSSL, where the shim's
    # not-supported arm calls nothing. Never `;`-joined: a `;` here is
    # CMake's list separator and would split this define.
    # ${VELO_METAL_LINK} is velo/metal.h's: the Metal and Foundation
    # frameworks on macOS (src/velo/lib/metal.m), empty elsewhere.
    set(VELO_CG_LIBS_BASE
        "${VELO_RUNTIME_ARCHIVES_ARGS} ${VELO_CBLAS_LINK_ARGS} ${VELO_TLS_LINK} ${VELO_METAL_LINK}")
    # Held at configure time (the FIRST item of each part only): an unquoted
    # list links on a box whose paths hold no space and fails on every other,
    # so no build here would see it.
    foreach(_v VELO_RUNTIME_ARCHIVES_ARGS VELO_CBLAS_LINK_ARGS VELO_TLS_LINK
            VELO_METAL_LINK)
        if(NOT "${${_v}}" STREQUAL "" AND NOT "${${_v}}" MATCHES "^\\\\\"")
            message(FATAL_ERROR "${_v} must quote each item "
                                "(velo_c_quoted_args)")
        endif()
    endforeach()
    # Under MSVC the harness builds with cl (DEC-MSVC-1..4): the CRT is the one
    # the runtime libraries were built with, and the system rows are the
    # import libraries `velo --link-libs` names (Winsock for every program,
    # crypt32 for OpenSSL's certificate store).
    if(MSVC)
        list(APPEND VELO_LANG_CODEGEN_DEFS VELO_CG_MSVC=1
             "VELO_CG_CRT=\"$<IF:$<CONFIG:Debug>,/MDd,/MD>\"")
        string(APPEND VELO_CG_LIBS_BASE " ws2_32.lib")
        if(VELO_HAVE_TLS)
            string(APPEND VELO_CG_LIBS_BASE " crypt32.lib")
        endif()
    endif()
    foreach(t ${VELO_LANG_CODEGEN_TESTS})
        target_compile_definitions(${t} PRIVATE ${VELO_LANG_CODEGEN_DEFS})
        if(WIN32 OR NOT t STREQUAL "test_lang_codegen_extern_abi")
            target_compile_definitions(${t} PRIVATE
                                       VELO_CG_LIBS="${VELO_CG_LIBS_BASE}")
        endif()
    endforeach()
    # The command the subprocess cases run (44_subprocess.velo, and the csv
    # cases' 179_csv_sources.velo): one program on POSIX and on Windows, named
    # to them by $VELO_TEST_CHILD.
    add_executable(velo_test_child
                   ${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/subprocess/child.c)
    if(WIN32)
        # CommandLineToArgvW: its arguments as UTF-8, not the ANSI code page.
        target_link_libraries(velo_test_child PRIVATE shell32)
    endif()
    add_dependencies(test_lang_codegen_subprocess velo_test_child)
    target_compile_definitions(test_lang_codegen_subprocess PRIVATE
        "VELO_TEST_CHILD=\"$<TARGET_FILE:velo_test_child>\"")
    add_dependencies(test_lang_codegen_csv velo_test_child)
    target_compile_definitions(test_lang_codegen_csv PRIVATE
        "VELO_TEST_CHILD=\"$<TARGET_FILE:velo_test_child>\"")
endif()
if(VELO_CG_ON_MSVC)
    # The DLLs a compiled program loads (vcpkg's OpenSSL and OpenBLAS) go
    # ahead on its PATH, as run_tests.py's --msvc-path gives them.
    set(_velo_cg_dllpath "")
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        set(_vp "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        set(_velo_cg_dllpath
            "$<IF:$<CONFIG:Debug>,${_vp}/debug/bin,${_vp}/bin>")
    endif()
    foreach(t ${VELO_LANG_CODEGEN_TESTS})
        set_target_properties(${t} PROPERTIES TEST_LAUNCHER
            "${Python3_EXECUTABLE};-m;systest.msvc;--path=${_velo_cg_dllpath};--exec")
        set_tests_properties(${t} PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT_MODIFICATION
            "PYTHONPATH=path_list_prepend:${CMAKE_SOURCE_DIR}/tests/system")
    endforeach()
endif()
# The extern_abi cases bind the fixture by its POSIX name
# (libvelo_extern_probe.so), so they stay off Windows.
if(NOT WIN32)
    # THE @extern MARSHALLING CASES (gitea #569 S0) bind the fixture library
    # tests/fixtures/extern_abi/ by bare soname. Both backends resolve it
    # through a SEARCH PATH, never an absolute lib= (a case must not name a
    # build directory): the generated program's link gets -I/-L/-rpath plus
    # the library itself, and the in-process VM oracle's dlopen finds it
    # through the test binary's own RUNPATH (BUILD_RPATH below), so the
    # binary runs standalone as well as under ctest -- except an ASan build,
    # which needs the LD_LIBRARY_PATH below by hand too (gitea #650: the
    # binary's first case, test_extern_abi_fixture_loadable, names it).
    set(VELO_EXTERN_PROBE_DIR "$<TARGET_FILE_DIR:velo_extern_probe>")
    # ld64's -l finds only .dylib/.tbd/.a, and macOS names the fixture .so
    # (tests/fixtures/extern_abi), so there the link names the file itself.
    set(_velo_probe_link "-lvelo_extern_probe")
    if(APPLE)
        set(_velo_probe_link "$<TARGET_FILE:velo_extern_probe>")
    endif()
    velo_c_quoted_args(_velo_probe_args
        "-I${CMAKE_SOURCE_DIR}/tests/fixtures/extern_abi"
        "-L${VELO_EXTERN_PROBE_DIR}" "-Wl,-rpath,${VELO_EXTERN_PROBE_DIR}"
        "${_velo_probe_link}")
    target_compile_definitions(test_lang_codegen_extern_abi PRIVATE
        VELO_CG_LIBS="${VELO_CG_LIBS_BASE} ${_velo_probe_args}")
    add_dependencies(test_lang_codegen_extern_abi velo_extern_probe)
    set_target_properties(test_lang_codegen_extern_abi PROPERTIES
        BUILD_RPATH "${VELO_EXTERN_PROBE_DIR}")
    # ...and the same directory PREPENDED to LD_LIBRARY_PATH on the ctest
    # case, a belt the ASan build needs: libasan intercepts dlopen, so the
    # "calling object" whose RUNPATH glibc consults is libasan.so, not this
    # binary -- measured, every VM half failed to bind under
    # asan_runtime_tier with the RUNPATH alone.
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
        set_tests_properties(test_lang_codegen_extern_abi PROPERTIES
            ENVIRONMENT_MODIFICATION
            "LD_LIBRARY_PATH=path_list_prepend:${VELO_EXTERN_PROBE_DIR}")
    else()
        set_tests_properties(test_lang_codegen_extern_abi PROPERTIES
            ENVIRONMENT "LD_LIBRARY_PATH=${VELO_EXTERN_PROBE_DIR}")
    endif()
endif()

# test_bitops64 compiles velo/bitops.h TWICE — normally here, and with its
# intrinsics disabled in bitops_software.c — so the portable fallbacks are
# executed and differentially compared against the intrinsics. Without the
# second TU those arms are dead code on every machine that has a compiler
# builtin, i.e. every machine this project builds on.
target_sources(test_bitops64 PRIVATE bitops_software.c)
# test_dtype compiles velo/lang/dtype.h TWICE for the same reason — normally
# here, and with VELO_DTYPE_FORCE_SOFTWARE in dtype_software.c — so the
# portable F32 arm is executed and differentially compared against the
# compiler's own (correctly-rounded) conversion. That arm is the SAME kernel
# F16 and BF16 run with different (exp_bits, mant_bits), so the sweep is the
# strongest evidence the software rounding has; without the second TU it is
# dead code on every machine this project builds on.
target_sources(test_dtype PRIVATE dtype_software.c)
# test_tensoraccel compiles src/velo/lang/tensoraccel.c a SECOND time, into its
# own translation unit, with the test hook switched on — the same arrangement
# and the same reason as the two above. Without it the delegation seam is dead
# code on every box that has no CBLAS, which is a supported configuration and
# may well be the maintainer's, so the one branch a seam exists to have would
# be the one branch nothing ever executes (DEC-T6-10(b)).
#
# NO DUPLICATE SYMBOL, and it is archive semantics rather than luck: this
# object defines every symbol libvelo_lang_rt's own tensoraccel.o does, so by the
# time the linker reaches the archive there is nothing left undefined for it to
# extract that member on. velo_lang's array.o still calls the dispatch, and
# resolves to THIS copy — which is what lets the test prove the VM's caller
# path reaches the seam too, not just the kernel in isolation.
target_sources(test_tensoraccel PRIVATE
               ${CMAKE_SOURCE_DIR}/src/velo/lang/tensoraccel.c)
target_compile_definitions(test_tensoraccel PRIVATE
                           VELO_TENSOR_ACCEL_TEST_HOOK=1)
if(VELO_HAVE_CBLAS AND CBLAS_INCLUDE_DIR)
    # velo_lang_rt keeps its <cblas.h> path PRIVATE (only tensoraccel.c may
    # include it), so this second copy of that file needs it named again here.
    target_include_directories(test_tensoraccel PRIVATE ${CBLAS_INCLUDE_DIR})
    # test_tensoraccel_cblas reads openblas_get_num_threads() directly (the
    # pool-pinning constructor's one unit-testable observable, T6-4-2), so it
    # needs the same header path.
    target_include_directories(test_tensoraccel_cblas PRIVATE
                               ${CBLAS_INCLUDE_DIR})
endif()
# The DELEGATED arm's numerical claim, on a box that actually has the library.
# 77 without it (the asan_build/tsan_build posture): "no CBLAS here" says
# nothing about the code, while "CBLAS is here and disagrees with the pure
# core" is a build whose tensor answers depend on the environment.
set_tests_properties(test_tensoraccel_cblas PROPERTIES SKIP_RETURN_CODE 77)

# THE POOL-PINNING CONSTRUCTOR'S TWO DIRECTIONS (T6-4-2), each a SEPARATE
# ctest run of the SAME binary under a different starting environment: the
# constructor fires in an ELF init, before `main`, so nothing a running test
# body does can put the process into the "was unset at entry" state after the
# fact — only a fresh exec can. VELO_ACCEL_PIN_EXPECT is this seam's own
# variable (test_tensoraccel_cblas.c reads it back), kept separate from
# OPENBLAS_NUM_THREADS itself so each registration can say what it expects
# without that expectation colliding with the variable under test.
add_test(NAME tensoraccel_pin_default COMMAND test_tensoraccel_cblas)
add_test(NAME tensoraccel_pin_explicit COMMAND test_tensoraccel_cblas)
set_tests_properties(tensoraccel_pin_default tensoraccel_pin_explicit
                     PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
    # ENVIRONMENT_MODIFICATION can UNSET a variable, which ENVIRONMENT alone
    # cannot — needed here so an OPENBLAS_NUM_THREADS exported by whoever
    # runs ctest cannot masquerade as "unset at entry".
    set_tests_properties(tensoraccel_pin_default PROPERTIES
        ENVIRONMENT_MODIFICATION
        "OPENBLAS_NUM_THREADS=unset:;VELO_ACCEL_PIN_EXPECT=set:1")
else()
    # Older CMake: no unset primitive, so this degrades to "assumes the
    # ambient environment does not already export OPENBLAS_NUM_THREADS" —
    # true of every box this project builds on today.
    set_tests_properties(tensoraccel_pin_default PROPERTIES
        ENVIRONMENT "VELO_ACCEL_PIN_EXPECT=1")
endif()
set_tests_properties(tensoraccel_pin_explicit PROPERTIES
    ENVIRONMENT "OPENBLAS_NUM_THREADS=4;VELO_ACCEL_PIN_EXPECT=4")
# -DVELO_ARCH_POPCNT=ON would otherwise DE-TEETH the popcount differential: gcc
# recognises the SWAR idiom and compiles it to `popcntq` under -mpopcnt, so the
# "software" arm would BE the intrinsic and the sweep would compare popcnt with
# popcnt. Pin this TU to no-popcnt so the comparison stays real. (clz/ctz/bswap
# /rotate are unaffected — no idiom recognition applies to them.)
# x86 only: popcnt is an x86 extension, and Arm's clang refuses the flag.
if((NOT MSVC OR CMAKE_C_COMPILER_ID MATCHES "Clang")
   AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i.86)$")
    set_source_files_properties(bitops_software.c PROPERTIES
                                COMPILE_OPTIONS "-mno-popcnt")
endif()
# MinGW ships <intrin.h> without being MSVC, so the arm the maintainer's build
# uses can be compiled AND RUN here (under wine). Elsewhere the case IGNOREs
# rather than silently vanishing.
if(MINGW)
    target_sources(test_bitops64 PRIVATE bitops_msvc.c)
    target_compile_definitions(test_bitops64 PRIVATE VELO_BITOPS_HAVE_MSVC_ARM=1)
endif()

# The VM oracle in these two runs stdlib modules whose @extern binds HOST
# symbols (no lib=; the tls module's velo_tls_*). The VM resolves them by
# dlopen(NULL) + dlsym against the running test executable, so it must export
# its dynamic symbols — the same ENABLE_EXPORTS the plugin tests use.
#
# NOT POSIX-ONLY ANY MORE (backlog #3): with a libffi for the Windows target the
# VM resolves host symbols there too, and the HOST is this TEST EXECUTABLE, not
# velo.exe — so the same retention applies, plus MinGW's --export-all-symbols,
# since GetProcAddress reads an export table a MinGW exe does not otherwise
# have. Without it these three cases failed under wine with "cannot open
# library"/"symbol not found" the moment the FFI became reachable.
# test_dynlib opens the HOST process (velo_dynlib_open(NULL)) and resolves a
# symbol of the running image through it — the contract every host-symbol
# @extern rests on. That needs the same exports the two FFI tests need, and it
# is the only pin either half of that contract has.
#
# The export table itself comes from velo_export_host_externs
# (cmake/VeloHostExports.cmake): MinGW's --export-all-symbols, or on MSVC an
# EXPORTS .def — the stdlib host @extern list for the two VM hosts, and for
# test_dynlib (which links only velo_core) the one symbol it resolves.
set_target_properties(test_dynlib PROPERTIES ENABLE_EXPORTS ON)
velo_export_host_externs(test_dynlib SYMBOLS velo_dynlib_lib_candidates)

foreach(t test_lang_parity ${VELO_LANG_CODEGEN_TESTS})
    set_target_properties(${t} PROPERTIES ENABLE_EXPORTS ON)
    velo_export_host_externs(${t})
    # Cold-ccache runs compile every generated program from scratch — measured
    # minutes, not the warm ~30s. Still finite: the hang backstop stays, just
    # wider.
    set_tests_properties(${t} PROPERTIES TIMEOUT 1800)
endforeach()

# The lang PLAN / CHECKER binaries get the same generous ceiling (gitea #755).
# MEASURED 2026-10-23 one at a time under build-asan at load ~24:
# test_lang_exit_plan 79 s (its corpus harness compiles every lang program
# under both recorders, ~3x slower instrumented) against ctest's default 120 s -- a 1.5x
# margin that a loaded ladder (load ~30) crossed once, failing the whole
# asan_runtime_tier on a Timeout, not a defect. Every other lang non-codegen
# binary measured <= 8 s. The slow one plus the plan and checker binaries that
# walk the whole lang corpus are widened together, because a sibling that grows
# will hit the same default. A ctest Timeout is a contention signal first
# (the standing rule: raise generously, permanently).
foreach(t test_lang_exit_plan test_lang_gen_plan test_lang_fault_plan
          test_lang_capture_plan test_lang_cancel_plan test_lang_escape
          test_lang_placement test_lang_meta test_lang_vm
          ${VELO_LANG_TYPECHECK_TESTS})
    set_tests_properties(${t} PROPERTIES TIMEOUT 1800)
endforeach()

# test_lang_exit_plan's corpus half is SHARDED four ways (VELO_EP_SHARD=K/N,
# every Nth corpus program; the original case is shard 1). MEASURED 2026-12-04
# whole: 589 s Debug at load 24-64 over 6,777 programs (about twice the corpus
# of the 79 s above), and past tsan_lang's 1800 s per-binary clock under TSan
# (gitea #1866). The time is linear in the corpus (each program's load, check
# and both compiles), so each shard holds about a quarter of it: measured
# 54-90 s Debug (four at once, load ~30) and 393-603 s under TSan (two at
# once, load ~40).
if(NOT WIN32)
    set_tests_properties(test_lang_exit_plan PROPERTIES
                         ENVIRONMENT "VELO_EP_SHARD=1/4")
    foreach(k RANGE 2 4)
        add_test(NAME test_lang_exit_plan_${k}of4 COMMAND test_lang_exit_plan)
        set_tests_properties(test_lang_exit_plan_${k}of4 PROPERTIES
                             TIMEOUT 1800 ENVIRONMENT "VELO_EP_SHARD=${k}/4")
    endforeach()
endif()
# Its smoke tier (gitea #1951, DEC-SMOKE-6 (a) item 3): unsharded, the shape
# table's 23 cases of tools/smoke_cases.tsv (0.3 s together); the two corpus
# cases (122 s and 272 s) run only whole. A directory of its own: the cases
# load under fixed temp-file names in their cwd, and the whole binary may run
# beside it.
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/smoke/test_lang_exit_plan)
add_test(NAME test_lang_exit_plan_smoke COMMAND test_lang_exit_plan
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/smoke/test_lang_exit_plan)
set_tests_properties(test_lang_exit_plan_smoke PROPERTIES TIMEOUT 600
                     ENVIRONMENT "VELO_TEST_SMOKE=1")

# test_lang_codegen was SHARDED four ways (2026-10-02, VELO_CG_SHARD=K/N) when
# it was one binary and the verify ladder's wall-clock floor. The concern split
# above replaced that: each part is its own ctest case (registered by
# add_velo_test, TIMEOUT from the loop above), so ctest runs them in parallel.
# The two parts whose loopback/TLS cases SLEEP on deadlines and stalled peers
# are still sharded with the same knob (lang_codegen_harness.h), the original
# case being shard 1 and the rest `<part>_<k>of<n>`: MEASURED 2026-10-13
# standalone, sync_calls_http 148 s and bytes_async_tls 113 s against 18-40 s
# for every other part. emit_stdlib (a compile-and-run per case, no sleeps)
# runs as two halves so a landing ladder holds it for half the wall. Any part
# that grows into the floor joins this list.
if(NOT WIN32 OR VELO_CG_ON_MSVC)
    foreach(spec "test_lang_codegen_sync_calls_http:3"
                 "test_lang_codegen_bytes_async_tls:2"
                 "test_lang_codegen_emit_stdlib:2")
        string(REPLACE ":" ";" spec "${spec}")
        list(GET spec 0 t)
        list(GET spec 1 n)
        set_tests_properties(${t} PROPERTIES ENVIRONMENT "VELO_CG_SHARD=1/${n}")
        foreach(k RANGE 2 ${n})
            add_test(NAME ${t}_${k}of${n} COMMAND ${t})
            set_tests_properties(${t}_${k}of${n} PROPERTIES TIMEOUT 1800
                                 ENVIRONMENT "VELO_CG_SHARD=${k}/${n}")
            if(VELO_CG_ON_MSVC)
                set_tests_properties(${t}_${k}of${n} PROPERTIES
                    SKIP_RETURN_CODE 77
                    ENVIRONMENT_MODIFICATION
                    "PYTHONPATH=path_list_prepend:${CMAKE_SOURCE_DIR}/tests/system")
            endif()
        endforeach()
    endforeach()
endif()

# THE SMOKE TIER (gitea #1951, DEC-SMOKE-5): each binary named here gets a
# second case <name>_smoke, unsharded, that runs only its rows of
# tools/smoke_cases.tsv; the lane and landing ladders run the smoke case and
# the nightly (or a diff that wakes the binary's whole row:
# `nightly-smoke-whole`, or `nightly-call-depth` for call_depth, whose smoke
# is itself a nightly pin behind `nightly-codegen-misc`, or `nightly-csv`
# for csv, `nightly-zlib` for zlib) the whole binary.
if(NOT WIN32 OR VELO_CG_ON_MSVC)
    foreach(t test_lang_codegen_emit_stdlib test_lang_codegen_error_name
              test_lang_codegen_csv test_lang_codegen_zlib
              test_lang_codegen_long_lived test_lang_codegen_shared
              test_lang_codegen_stdio test_lang_codegen_file_api
              test_lang_codegen_optional test_lang_codegen_call_depth
              test_lang_codegen_tensor_binary)
        # A directory of its own: the cases write fixed file names into
        # their cwd, and the whole binary may run beside its smoke case.
        file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/smoke/${t})
        add_test(NAME ${t}_smoke COMMAND ${t}
                 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/smoke/${t})
        set_tests_properties(${t}_smoke PROPERTIES TIMEOUT 1800
                             ENVIRONMENT "VELO_TEST_SMOKE=1")
        if(VELO_CG_ON_MSVC)
            set_tests_properties(${t}_smoke PROPERTIES
                SKIP_RETURN_CODE 77
                ENVIRONMENT_MODIFICATION
                "PYTHONPATH=path_list_prepend:${CMAKE_SOURCE_DIR}/tests/system")
        endif()
    endforeach()
endif()

# Fixture: a library that records which thread loaded it, for
# test_lang_vm_complex_load's pin that a runtime="complex" @extern loads its
# library on the tier thread, never on the calling scheduler (every platform:
# dlopen and LoadLibrary both run the initialiser on the loading thread).
add_library(velo_extern_load_thread_fixture MODULE
            extern_load_thread_fixture.c)
velo_test_dylib(velo_extern_load_thread_fixture)
add_dependencies(test_lang_vm_complex_load velo_extern_load_thread_fixture)
target_compile_definitions(test_lang_vm_complex_load PRIVATE
    VELO_TEST_LOAD_THREAD_LIB="$<TARGET_FILE:velo_extern_load_thread_fixture>")

# --- Dynamic module loading test (POSIX only) -------------------------------
if(NOT WIN32)
    # Fixture: the stock hello module compiled as a loadable .so. Its velo_*
    # references resolve against the test executable at dlopen (ENABLE_EXPORTS).
    add_library(velo_plugin_hello_fixture MODULE
                ${CMAKE_SOURCE_DIR}/modules/hello/hello.c)
    target_include_directories(velo_plugin_hello_fixture PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR})
    target_compile_definitions(velo_plugin_hello_fixture PRIVATE VELO_MODULE_SHARED)
    velo_plugin_link_options(velo_plugin_hello_fixture)
    velo_test_dylib(velo_plugin_hello_fixture)

    # Fixture: a valid .so with no velo_module_entry, for the skip path.
    add_library(velo_plugin_no_entry MODULE plugin_no_entry.c)
    velo_test_dylib(velo_plugin_no_entry)

    add_velo_test(test_module_dynamic
        ${CMAKE_CURRENT_SOURCE_DIR}/test_module_dynamic.c FALSE velo_core)
    # Export the test exe's velo_* so the dlopen'd fixture resolves them.
    set_target_properties(test_module_dynamic PROPERTIES ENABLE_EXPORTS ON)
    add_dependencies(test_module_dynamic
        velo_plugin_hello_fixture velo_plugin_no_entry)
    target_compile_definitions(test_module_dynamic PRIVATE
        VELO_TEST_PLUGIN_PATH="$<TARGET_FILE:velo_plugin_hello_fixture>"
        VELO_TEST_PLUGIN_DIR="$<TARGET_FILE_DIR:velo_plugin_hello_fixture>"
        VELO_TEST_NO_ENTRY_PATH="$<TARGET_FILE:velo_plugin_no_entry>")
    # test_dynlib's never-loads row: a loadable library nothing links.
    add_dependencies(test_dynlib velo_plugin_no_entry)
    target_compile_definitions(test_dynlib PRIVATE
        VELO_TEST_UNLOADED_SO="$<TARGET_FILE:velo_plugin_no_entry>")
endif()

# The nightly label (gitea #962): tools/nightly_set.txt.
velo_label_nightly()
