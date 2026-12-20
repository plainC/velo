/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_connect.c
 * @brief `connect` as a park on both backends
 *        (tests/lang_cases/codegen/45_connect_park.velo), each case an ABSOLUTE
 *        expectation. The state machine under it is pinned by test_connect;
 *        the silent-peer, flood and cancel shapes by the cores_connect_* rows.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_connect_park_expected_halves(void)
{
    assert_codegen_out("connect_park_expected_halves", "yes\n127.0.0.1 1500\n");
    assert_codegen_out("connect_park_failed_lookup",
                       "no-such-host.invalid 1500\n");
}

void
test_connect_park_unix(void)
{
    assert_codegen_out("connect_park_unix",
                       "yes\nyes\nconnect_park_absent.sock 1500\n");
}

void
test_connect_park_faults(void)
{
    assert_codegen("connect_park_bad_timeout_faults");
    assert_codegen("connect_park_port_faults_before_timeout");
    assert_codegen("connect_park_negative_port_faults");
}

/* gitea #1354: listen(host, port) / listen_shared(host, port). That the
 * bind holds ONE address is test_ipc_listen_tcp_host_binds_one_address's. */
void
test_listen_host(void)
{
#if defined(__linux__)
    assert_codegen_out("listen_host_loopback", "yes\nTrue\nTrue\n");
#else
    assert_codegen_out("listen_host_loopback", "yes\nTrue\nrefused True\n");
#endif
    assert_codegen_out("listen_host_failures",
                       "no-such-host.invalid 1501\n192.0.2.1 1501\n");
    assert_codegen("listen_host_port_faults");
    assert_codegen("listen_host_too_long_faults");
    assert_codegen_out("serve_ready_host", "HTTP/1.1 200 OK hi\n1\n");
}

void
test_connect_park_failure_loop(void)
{
#if defined(_WIN32)
    assert_codegen_loaded_pure_out("connect_park_failure_loop", "5\n");
#else
    assert_codegen_loaded_pure_out("connect_park_failure_loop", "20000\n");
#endif
}

void
test_connect_in_every_block_context(void)
{
    assert_codegen_out("connect_in_every_block_context",
                       "1\n10\n11\n12\n4\n2\n6\n7\n1\nTrue\n0\n");
    assert_codegen_out("connect_park_defer_runs_after",
                       "deferred\n127.0.0.1 1500\n");
    assert_codegen_value("connect_park_with_file_block", 0);
    assert_codegen_out("connect_park_struct_with_socket", "ping\n\n5\n");
    assert_codegen_out("connect_park_return_and_bare",
                       "1\n1\n2\n127.0.0.1 1500\nlocalhost 1500\n");
}

void
test_struct_with_handles_moves_across_a_parking_call(void)
{
    assert_codegen_out("struct_handle_moves_plain_return", "7 hello\n\n");
    assert_codegen_out("struct_handle_moves_nested_through_two_hops",
                       "ping\n 5 w\n");
    assert_codegen_out("struct_handle_moves_files", "one\ntwo\n");
    assert_codegen_out(
        "struct_handle_moves_keeps_aliases",
        "True nm [1, 2] 1 [7, \"t\"]\n3 1 [[1], [2]]\n9 9\ntg\n");
    assert_codegen_out("struct_handle_moves_a_cycle", "1 2 1 True\n");
    assert_codegen_out("struct_handle_moves_borrowed_stays_the_callers",
                       "2 True\n");
    assert_codegen_out("struct_handle_moves_callee_closed_it", "1\n");
    assert_codegen("eu_handle_in_main_error_half_stays_native");
    assert_codegen_out("struct_handle_moves_unread", "dropped\n");
    assert_codegen_out("struct_handle_moves_every_block_context",
                       "Conn(1)\n2\n3\nConn(10)\nConn(11)\nConn(3)\n"
                       "Conn(40)\nConn(30)\n"
                       "Conn(1)\n2\n3\nConn(10)\nConn(11)\nConn(3)\n"
                       "Conn(40)\nConn(31)\n0 0\n100\n0\n");
}

/* gitea #933: a method-free generic moves its handles under each of its
 * instantiations, as a plain struct does (one velo_cguser_move_ per
 * instantiation). These cases also run under ASan (codegen_parity_asan's
 * `handle_move_` corpus). */
void
test_generic_struct_with_handles_moves_across_a_parking_call(void)
{
    assert_codegen_out("handle_move_generic_box", "7 hello\n 5 ping\n\n");
    assert_codegen_out("handle_move_generic_instantiations",
                       "two\n three\n four\n 9 c 4 w 3\nfile\n");
    assert_codegen_out("handle_move_generic_cycle", "1 2 1 True\n");
    assert_codegen_out("handle_move_generic_borrowed_and_closed",
                       "2 True\n1\n");
}

void
test_struct_with_handles_declines_where_nothing_moves(void)
{
    assert_codegen_declines("struct_handle_generic_with_chan_declines", 0);
    assert_codegen_declines("struct_handle_in_a_container_declines", 0);
    assert_codegen_declines("struct_handle_with_chan_declines", 0);
    assert_codegen_declines("struct_handle_returned_argument_declines", 0);
    assert_codegen_declines("struct_handle_self_list_declines", 0);
    assert_codegen_declines("struct_handle_in_the_error_half_declines", 0);
    assert_codegen_declines("struct_handle_spawned_union_declines", 0);
    assert_codegen_declines("eu_chan_in_the_error_half_declines", 0);
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_connect_park_expected_halves);
#if !defined(_WIN32) /* AF_UNIX is POSIX-only (NEEDS_AF_UNIX) */
    RUN_TEST(test_connect_park_unix);
#endif
    RUN_TEST(test_connect_park_faults);
    RUN_TEST(test_connect_park_failure_loop);
    RUN_TEST(test_listen_host);
    RUN_TEST(test_connect_in_every_block_context);
    RUN_TEST(test_struct_with_handles_moves_across_a_parking_call);
    RUN_TEST(test_generic_struct_with_handles_moves_across_a_parking_call);
    RUN_TEST(test_struct_with_handles_declines_where_nothing_moves);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
