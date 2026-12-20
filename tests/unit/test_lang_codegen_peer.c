/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_peer.c
 * @brief A connection's peer address on both backends (gitea #2215):
 *        `sock_peer` (tests/lang_cases/codegen/197_sock_peer.velo) and the
 *        `http` client address, `Request.client` and `truncate_ip`
 *        (198_http_client.velo), each case an ABSOLUTE expectation. The
 *        address text itself is pinned by test_ipc.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* sock_peer on IPv4, an IPv4 dial to a dual-stack listener (IPv4-mapped,
 * read as IPv4) and IPv6; a listener has no peer (`-`); a closed Socket
 * faults as sock_port does. */
void
test_sock_peer(void)
{
    assert_codegen_out("sock_peer_families", "127.0.0.1 - 127.0.0.1\n"
                                             "127.0.0.1 - 127.0.0.1\n"
                                             "::1 - ::1\n");
    assert_codegen("sock_peer_closed_faults");
#if !defined(_WIN32) /* AF_UNIX is POSIX-only */
    assert_codegen_value("sock_peer_unix_is_empty", 11);
#endif
}

/* truncate_ip: IPv4 to /24, IPv6 to /48, IPv4-mapped as IPv4, and "" for
 * everything that is not a numeric address. */
void
test_http_truncate_ip(void)
{
    assert_codegen_out("http_truncate_ip",
                       "[203.0.113.7] -> [203.0.113.0]\n"
                       "[127.0.0.1] -> [127.0.0.0]\n"
                       "[255.255.255.255] -> [255.255.255.0]\n"
                       "[0.0.0.0] -> [0.0.0.0]\n"
                       "[2001:db8:1:2::5] -> [2001:db8:1::]\n"
                       "[::1] -> [::]\n"
                       "[::] -> [::]\n"
                       "[2001:db8::1] -> [2001:db8::]\n"
                       "[2001:0db8:00a1:ffff:1:2:3:4] -> [2001:db8:a1::]\n"
                       "[2001:0:0:1::] -> [2001::]\n"
                       "[::ffff:192.0.2.77] -> [192.0.2.0]\n"
                       "[::FFFF:C000:024D] -> [192.0.2.0]\n"
                       "[fe80::1] -> [fe80::]\n"
                       "[1:2:3:4:5:6:7:8] -> [1:2:3::]\n"
                       "[] -> []\n"
                       "[1.2.3] -> []\n"
                       "[1.2.3.4.5] -> []\n"
                       "[256.1.1.1] -> []\n"
                       "[01.2.3.4] -> []\n"
                       "[1.2.3.4:80] -> []\n"
                       "[[::1]] -> []\n"
                       "[[::1]:443] -> []\n"
                       "[fe80::1%eth0] -> []\n"
                       "[1::2::3] -> []\n"
                       "[1:2:3:4:5:6:7:8:9] -> []\n"
                       "[1:2:3:4:5:6:7] -> []\n"
                       "[:1::] -> []\n"
                       "[1:::2] -> []\n"
                       "[12345::] -> []\n"
                       "[g::1] -> []\n"
                       "[::1.2.3.4] -> [::]\n"
                       "[1.2.3.4::] -> []\n"
                       "[::ffff:1.2.3] -> []\n"
                       "[a b] -> []\n"
                       "[example.org] -> []\n"
                       "[1.2.3.4\\n] -> []\n"
                       "[0000000000000000000000000000000000000000000000] -> "
                       "[]\n"
                       "[1:2:3:4:5:6:1.2.3.4] -> [1:2:3::]\n"
                       "[::ffff:1.2.3.4:5] -> []\n");
}

/* Request.client reaches the handler under serve_ready and serve_ready_tls;
 * a Request built with the five fields has none. */
void
test_http_request_client(void)
{
    assert_codegen_out("http_client_serve", "[127.0.0.1]\n[]\n");
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("http_client_serve_tls", g_tls_fixture_words,
                                  2, 1);
#endif
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_sock_peer);
    RUN_TEST(test_http_truncate_ip);
    RUN_TEST(test_http_request_client);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
