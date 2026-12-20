# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: perf smokes, scoped-pool RSS, memory report.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# THE PERF SMOKE (tools/perf_smoke.sh): times every program's --emit-c
# in CPU time under a per-file ceiling, a whole-sweep ceiling and a 2 GiB
# address-space cap. It pins the RUNAWAY class only — a quadratic
# walker, a hung emitter, the 2026-08-14 3.1-GB-in-2.2-s OOM that
# `timeout` alone cannot bound — not 10 % regressions (bench_lang_eval
# stays the hand-run tool for those). Ceilings are ~10x the measured
# baseline so ladder contention cannot flake them; the script's header
# records the baselines and the contended-configuration rule.
# tests/compile_cost holds programs kept for their compile cost.
add_test(
    NAME perf_smoke
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/perf_smoke.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}/examples
            ${CMAKE_SOURCE_DIR}/apps-velo
            ${CMAKE_SOURCE_DIR}/tests/compile_cost
)
set_tests_properties(perf_smoke PROPERTIES TIMEOUT 900)
# ...and its slow rows' self-test (a fake emitter under a tiny ceiling).
add_test(
    NAME perf_smoke_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/perf_smoke_selftest.sh
)
set_tests_properties(perf_smoke_tooling PROPERTIES TIMEOUT 300)

# THE PERF SMOKE'S RUNTIME HALF (tools/perf_smoke_run.sh): builds and
# RUNS a few representative native binaries under time + address-space
# ceilings. perf_smoke above bounds the EMITTER's cost; nothing bounded
# the emitted PROGRAM's — a codegen change that turns a program
# quadratic or deadlocks its parks prints the right answer to every
# value gate and hangs only here. The list is EXPLICIT and diverse by
# design (recursion, allocation, channels, scheduler bands + timers,
# CPU loops, list mutation, a keyed drain, a keyed clear reused across
# many small groups (~140 ms raw; over 10 s when clear walked the grown
# index), a twice-run parse whose
# rewinds must skip the arena's spare chunks), each deterministic,
# stdin-free and measured 5-12 ms raw / ~107 ms through the wrapper
# (uutils timeout's flat per-invocation cost — the script header
# explains why the per-program numbers are wrapper-dominated), the
# keyed drain ~130 ms raw / ~230 ms through it, the twice-run parse
# ~80 ms raw (~20 s when a rewind walked the spares) — the 5 s default
# ceiling is ~22x the slowest through the wrapper, so ladder contention
# cannot flake it. A program on this list that stops lowering is
# FIXTURE ROT and fails loudly (the parity gates own decline verdicts;
# this list names known-lowering programs only).
add_test(
    NAME perf_smoke_run
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/perf_smoke_run.sh
            $<TARGET_FILE:velo> $<TARGET_FILE_DIR:velo_core>
            ${CMAKE_SOURCE_DIR}/examples/ack.velo
            ${CMAKE_SOURCE_DIR}/examples/binary_trees.velo
            ${CMAKE_SOURCE_DIR}/examples/channels.velo
            ${CMAKE_SOURCE_DIR}/examples/priority.velo
            ${CMAKE_SOURCE_DIR}/examples/nqueens.velo
            ${CMAKE_SOURCE_DIR}/examples/bubblesort.velo
            ${CMAKE_SOURCE_DIR}/tests/system/keyed_drain.velo
            ${CMAKE_SOURCE_DIR}/tests/system/keyed_clear_reuse.velo
            ${CMAKE_SOURCE_DIR}/tests/system/keyed_bulk_reuse.velo
            ${CMAKE_SOURCE_DIR}/tests/system/rewind_spares.velo
)
set_tests_properties(perf_smoke_run PROPERTIES TIMEOUT 600)

# perf_smoke_run.sh and rss_pin.sh must hand the program's
# `--include-flags` to the C compiler (gitea #531).
add_test(
    NAME include_flags_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/include_flags_selftest.sh
            $<TARGET_FILE:velo> $<TARGET_FILE_DIR:velo_core>
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(include_flags_tooling PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# THE ABSOLUTE PEAK-RSS PIN for scoped pools (gitea #228, DEC-SP-7 (a),
# tools/rss_pin.sh): residue programs that grew LINEARLY per loop pass
# before their loop became a rewinding scope, each run under its OWN cap
# (a `# rss-cap-kb:` header line, ~4x the flat post-fix figure and ~10x
# under the pre-fix one). Separate from perf_smoke_run on purpose: that
# gate is a runaway detector with one 2 GiB cap. VM arm since S2, the
# native arm (emit + compile + run) since S3, the generator-INSTANCE
# fixtures (gen_instance_*) since S4, keyed_loop since gitea #412 S1
# (a keyed container's OWN growth arena must die with the pool rewind),
# and dict_cell_loop since #412 S2b (so must a dict's value CELLS);
# list_slots_1m / list_cell_replace_loop / list_cell_append_1m /
# tuple_pairs since #412 S3c-2
# (a list body is 8-byte slots grown by realloc, its cells replaced in
# place, a tuple's positions bare by their descriptor); struct_slots_1m /
# struct_cells_1m since gitea #560 S3 (a struct body is ONE block of
# native's 8-byte slots, a sum field a 16-byte cell INLINE in it),
# re-pinned at S4 (the block is bump-minted in the pool's arena);
# struct_chan_inflight_1m since S6 (an in-flight envelope's struct pool
# starts at a 128-byte chunk, not 1 KiB); frame_depth / fan_out since
# gitea #72 S4d (the VM's operand stack and locals are 8-byte slots:
# §R4's d_900k / f_10000 probes at the flip's ceilings).
# nested_str_calls / nested_index_callee pin the checker, not a pool: a
# peek arm that re-walks its operand doubles per nesting level.
# served_* (gitea #1189 S1) pin a served Dict's owned entries: an
# overwrite and a delete free their str copies, and an emptied table
# gives its memory back.
# Skips 77 without the cgroup scope cage.
add_test(
    NAME scoped_pools_rss
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/rss_pin.sh $<TARGET_FILE:velo>
            $<TARGET_FILE_DIR:velo_core>
            ${CMAKE_SOURCE_DIR}/tests/rss/spawn_await_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/spawn_await_str_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/select_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/str_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/dunder_unrelated_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/str_append_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_instances.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_instance_only.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_instance_break.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_instance_return.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_instance_propagate.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_fallible_pull.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/nested_str_calls.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/nested_index_callee.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_body_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_carry_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/gen_instance_carry.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/recv_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/keyed_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/dict_cell_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/dict_counting_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/list_slots_1m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/list_grow_turns.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/list_slice_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/list_cell_replace_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/list_cell_append_1m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/tuple_pairs.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/struct_slots_1m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/struct_cells_1m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/struct_chan_inflight_1m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/frame_depth.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/fan_out.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/read_chunk_stdin.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/macro_arg_stdin_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/shared_dict_str_keys.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/header_range_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/header_range_break_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/header_range_return_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/header_range_fail_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/coop_for_fstring_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/http_keepalive.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/http_keepalive_parking.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/http_gzip_stream_keepalive.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/carry_inner_kept.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/call_scope_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/nested_inner_rewind.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_dict_str_keys.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_list_append.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_set_add.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_stack_pop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_struct_restore.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_sum_restore.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_struct_append.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_struct_nested.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_struct_index_ring.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_lexer_tokens.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_callee_param.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_callee_chain.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_callee_build.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_scan_call.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_frame_twin_reuse.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/carried_field.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_call_list.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_method_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_receiver_dest.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_field_path.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_recv_carry_feed.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_recv_carry_events.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_recv_carry_factory.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_recv_carry_parking.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_recv_carry_parking_chan.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_recv_parking_mint.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_factory_local.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_returned_param.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_none_test.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_path_carry.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_carry_cap_parking.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_park_dest.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_parking_callee.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_dest_append_no_region.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_call_scope.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_call_fall_off.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_param_list.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_index_ring.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_accumulator.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/ll_accumulator_param.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/self_call_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/cycle_widen_trees.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/exit_edge_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/carry_64k.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/accept_spawn_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/stdout_slot_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/stdout_redirect_fds.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/served_overwrite_10m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/served_churn.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/served_grow_1m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/stdin_redirect.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/stdin_read_twice.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/extern_borrow_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/interleaved_appends.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/field_append.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/deepcopy_loop.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/spawn_copy_mut_call.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/xml_parse_10m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/xml_parse_10m_vm.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/xml_stream_10m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/xml_stream_2m_vm.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/xml_stream_100m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/xml_write_100m.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/awaited_spawn_local.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/awaited_spawn_carried.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/awaited_spawn_rebound.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/svg_render_10k.velo
            ${CMAKE_SOURCE_DIR}/tests/rss/svg_render_10k_vm.velo
)
set_tests_properties(scoped_pools_rss PROPERTIES TIMEOUT 900
                     PROCESSORS 2 SKIP_RETURN_CODE 77)
# The http server's per-request reclaim under velolang.org's handler shape
# (a fallible call's ok capture rendered with `str()`): a regression pin, so
# it runs in the base set, unlike scoped_pools_rss.
add_test(
    NAME scoped_pools_rss_http
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/rss_pin.sh $<TARGET_FILE:velo>
            $<TARGET_FILE_DIR:velo_core>
            ${CMAKE_SOURCE_DIR}/tests/rss/http_keepalive_site.velo
)
set_tests_properties(scoped_pools_rss_http PROPERTIES TIMEOUT 600
                     PROCESSORS 2 SKIP_RETURN_CODE 77)
# velolang.org's own handler, at its own scale: the stdlib server's
# per-connection request loop (`while conn_open:` in _handle_conn) must be
# among the loops `--facts` says rewind when the site is the program; the
# walk's budget and return-class memo must stay large enough for it.
add_test(
    NAME site_handler_rewinds
    COMMAND sh -c "line=$(grep -n '^    while conn_open:' \"$1\" | head -n 1 | cut -d: -f1) && test -n \"$line\" && out=$(\"$0\" --facts http._handle_conn --from \"$2\" 2>&1) && printf '%s\\n' \"$out\" | grep -Eq \"^ *rewinds: (.*; )?$line while iteration\" || { printf '%s\\n' \"$out\"; echo \"site_handler_rewinds: loop $line does not rewind\" >&2; exit 1; }"
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}/src/velo/lang/stdlib/http.velo
            ${CMAKE_SOURCE_DIR}/apps-velo/site/site.velo
)
set_tests_properties(site_handler_rewinds PROPERTIES TIMEOUT 120)
# velolang.org's access logger: the per-line loop (`for line in lines:` in
# append_until_reopen) must rewind, or every logged request is held until the
# process ends; the logger's reopen loop rebinds `f` and cannot.
add_test(
    NAME site_logger_rewinds
    COMMAND sh -c "line=$(awk '/^task append_until_reopen/{t=1} t \&\& /^    for line in lines:/{print NR; exit}' \"$1\") && test -n \"$line\" && out=$(\"$0\" --facts \"$1.append_until_reopen\" 2>&1) && printf '%s\\n' \"$out\" | grep -Eq \"^ *rewinds: (.*; )?$line for iteration\" || { printf '%s\\n' \"$out\"; echo \"site_logger_rewinds: loop $line does not rewind\" >&2; exit 1; }"
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}/apps-velo/site/site.velo
)
set_tests_properties(site_logger_rewinds PROPERTIES TIMEOUT 120)
# The logger's shape at volume: 200000 lines through a reopening logger stay
# flat on both arms (nightly).
add_test(
    NAME scoped_pools_rss_logger
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/rss_pin.sh $<TARGET_FILE:velo>
            $<TARGET_FILE_DIR:velo_core>
            ${CMAKE_SOURCE_DIR}/tests/rss/access_logger_loop.velo
)
set_tests_properties(scoped_pools_rss_logger PROPERTIES TIMEOUT 600
                     PROCESSORS 2 SKIP_RETURN_CODE 77)
# The TLS loop pin (MM v3 §2.5) needs a TLS build: its fixture serves a
# loopback session with tests/fixtures/tls (rss-args). Cheap (~3 s), so
# it runs in the base set, unlike scoped_pools_rss.
if(VELO_HAVE_TLS)
    add_test(
        NAME scoped_pools_rss_tls
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/rss_pin.sh $<TARGET_FILE:velo>
                $<TARGET_FILE_DIR:velo_core>
                ${CMAKE_SOURCE_DIR}/tests/rss/tls_write_loop.velo
    )
    set_tests_properties(scoped_pools_rss_tls PROPERTIES TIMEOUT 600
                         PROCESSORS 2 SKIP_RETURN_CODE 77)
endif()

# The smoke for tools/memory_report.sh and the VELO_MEMSTATS hook (gitea
# #388): runs the real report over two tiny programs (plus one that must
# be skipped for reading stdin) into a throwaway directory and gates EXIT
# STATUS and SHAPE only -- numeric peaks present on both backends, the
# arena line printed by BOTH backends with the env var set and by neither
# without it, a planted retention REPORTED; pass 2: the stdin fixtures and
# the socket-CALL skip heuristic, and the LIVE-AT-EXIT column with teeth
# (a planted never-freed allocation reads > 0, a clean twin 0). Never a
# measured value. Skips 77 without the cgroup scope cage, GNU time (probed
# by behaviour), a compiler or libs; the ASan-dependent checks announce
# their own SKIP line without build-asan/.
add_test(
    NAME memory_report_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/memory_report_selftest.sh
            ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/build-asan
)
# Reads build-asan/ (libs and velo): FIXTURES_REQUIRED so asan_build, the
# one writer, is never rebuilding them underneath it.
set_tests_properties(memory_report_tooling PROPERTIES TIMEOUT 600
                     PROCESSORS 2 SKIP_RETURN_CODE 77
                     FIXTURES_REQUIRED velo_asan_build)

