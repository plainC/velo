/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_dos.c
 * @brief The stdlib's network code against hostile loopback peers, on both
 *        backends: the docs/dos-census.md rows a fix pins
 *        (tests/lang_cases/codegen/164_dos_hostile_peers.velo, and the
 *        websocket rows in 188_ws_hostile_peers.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * result is an ABSOLUTE expectation, so both backends going wrong the same
 * way still fails. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include <stdio.h>  /* remove, snprintf */
#include <stdlib.h> /* free */
#include <string.h> /* strlen, strstr */

#include "velo/connect.h"        /* VELO_CONNECT_BUSY */
#include "velo/lang/ast.h"       /* velo_ast_node_t, velo_ast_free */
#include "velo/lang/bytecode.h"  /* VELO_OP_SOCK_CONNECT and its arg bits */
#include "velo/lang/lexer.h"     /* velo_lexer_run */
#include "velo/lang/native.h"    /* VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS */
#include "velo/lang/parser.h"    /* velo_parse */
#include "velo/lang/socket.h"    /* velo_lang_socket_connect_error */
#include "velo/lang/stdlib.h"    /* velo_lang_stdlib_source */
#include "velo/lang/typecheck.h" /* velo_lang_typecheck_types */
#include "velo/lang/value.h"     /* velo_lang_eval_diag_t */
#include "velo/lang/vm.h"        /* velo_lang_compile_program */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Row C2 (gitea #1948): sixteen interim replies are skipped, a seventeenth
 * and an endless stream are a protocol error, and a head in many small writes
 * still parses. */
void
test_httpclient_interim_flood(void)
{
    assert_codegen_tls_value("httpclient_interim_flood", 4);
}

/* Row S2 (gitea #1957): `max_open` holds the third client in the backlog
 * until a connection closes, and a faulting handler gives its slot back. */
void
test_http_max_open(void)
{
    assert_codegen_tls_value("http_max_open", 4);
}

/* Row S2: `os.fd_limit()` reads a usable limit on both backends. */
void
test_os_fd_limit(void)
{
    assert_codegen_loaded_pure_value("os_fd_limit", 1);
}

/* Rows H2, H3 (gitea #1958): a dripped request runs out of
 * `request_timeout` (408) and an idle kept-alive connection is closed at
 * `idle_timeout`. */
void
test_http_request_idle_timeout(void)
{
    assert_codegen_tls_value("http_request_idle_timeout", 3);
}

/* Rows H2, H11: each kept-alive request's deadline runs from its own first
 * byte (or from the end of the one pipelined before it), and the error
 * drain is bounded as a whole. */
void
test_http_deadline_resets_and_drain(void)
{
    assert_codegen_tls_value("http_deadline_resets_and_drain", 4);
}

/* Row H2 over TLS: `serve_ready_tls`'s own deadline, from accept. */
void
test_http_request_timeout_tls(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("http_request_timeout_tls",
                                  g_tls_fixture_words, 2, 2);
#endif
}

/* Row S2 over TLS: the same cap, hold-then-serve and fault rule through
 * `serve_ready_tls`'s own loop and guard. */
void
test_http_max_open_tls(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("http_max_open_tls", g_tls_fixture_words, 2,
                                  4);
#endif
}

/* Row S5 (gitea #1972): an untimed, a `timeout=0` and a short-timeout write
 * to a peer that never reads all park; a ticker on the one core keeps
 * running. */
void
test_sock_write_parks(void)
{
    assert_codegen_value("sock_write_parks", 53);
}

/* Row S5: a write's data operand runs before its own faults (a closed
 * Socket, a negative timeout), on both backends; a regression of
 * sock_write_parks above shows as a ctest timeout, not a failure. */
void
test_sock_write_operand_order(void)
{
    assert_fault_position("sock_write_closed_operand_order",
                          "return str(10 // n)");
    assert_fault_position("sock_write_timeout_operand_order",
                          "return str(10 // n)");
}

/* Row S5b (gitea #1972): an untimed, a `timeout=0` and a short-timeout
 * framed send to a peer that never reads all park; a ticker on the one core
 * keeps running, and every send failure faults. */
void
test_sock_send_parks(void)
{
    assert_codegen_out("sock_send_parks", "153\n");
}

/* Row S5b: a send's faults (its deadline, a closed Socket, a bad timeout)
 * carry the same text and site on both backends, after its operands ran. */
void
test_sock_send_faults(void)
{
    assert_fault_position("sock_send_timeout_fault",
                          "sock_send(c, frame, timeout=200ms)");
    assert_fault_position("sock_send_closed_operand_order",
                          "return str(10 // n)");
    assert_fault_position("sock_send_closed_fault", "sock_send(l, \"x\")");
    assert_fault_position("sock_send_bad_timeout_fault",
                          "sock_send(l, \"x\", timeout=-1ms)");
}

/* Rows S5b / T1, DEC-TIMEOUT-1 (a): a write_tls takes `timeout=None` and a
 * polling `timeout=0`, and an untimed one runs under the default, on both
 * backends. */
void
test_write_tls_timeout_none(void)
{
    assert_codegen_tls_value("write_tls_timeout_none", 3);
}

/* Rows S5b / T1 over a real TLS session: a polled write_tls times out after
 * sending a prefix the peer reads, and a `timeout=None` one completes. */
void
test_write_tls_poll_prefix(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("write_tls_poll_prefix", g_tls_fixture_words,
                                  2, 111);
#endif
}

/* DEC-TIMEOUT-1 (a): a write's `timeout=0` polls (sends what fits, never
 * parks): sock_write's is the timeout IoError, sock_send's a fault. */
void
test_write_timeout_zero_polls(void)
{
    assert_codegen_value("sock_write_poll", 1506);
    assert_fault_position("sock_send_poll_fault",
                          "sock_send(c, frame, timeout=0)");
}

/* DEC-TIMEOUT-1 (a) for the reads (gitea #2004): accept and sock_read poll at
 * 0 and wait with no deadline at None, given as a literal or an `int | None`;
 * a negative optional faults like a negative int, and INT64_MIN (the VM's None
 * operand) faults as a plain int and as an optional. */
void
test_read_timeout_rule(void)
{
    assert_codegen_value("read_timeout_rule", 111111);
    assert_fault_position("timeout_optional_negative_fault",
                          "got: str = sock_read(s, 5, timeout=pick(0)) !");
    assert_fault_position("timeout_int_min_fault",
                          "c: Socket = accept(l, timeout=m) !");
    assert_fault_position("timeout_optional_int_min_fault",
                          "c: Socket = accept(l, timeout=pick(0)) !");
}

/* DEC-TIMEOUT-1 (a) for connect (gitea #2004): a poll of an AF_UNIX connect
 * connects (0 faulted on both backends before), None waits. */
void
test_connect_timeout_rule(void)
{
#if !defined(_WIN32) /* AF_UNIX is POSIX-only (NEEDS_AF_UNIX) */
    (void)remove("connect_timeout_rule.sock");
    assert_codegen_value("connect_timeout_rule", 1111);
    (void)remove("connect_timeout_rule.sock");
#endif
}

/* DEC-TIMEOUT-1 (a) for read_tls / handshake_tls (gitea #2004): every form
 * compiles on both backends, and over a real session a poll times out while a
 * None read waits for the data. */
void
test_tls_read_timeout_rule(void)
{
    assert_codegen_tls_value("tls_read_timeout_rule", 6);
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("read_tls_poll", g_tls_fixture_words, 2, 11);
#endif
}

/* Rows C1 / C4 (gitea #1973): `total_timeout` ends a reply dripped inside
 * every per-step bound (None waits it out), and a chunked reply's wire bytes
 * are capped at twice `max_response_bytes`. */
void
test_httpclient_total_and_wire(void)
{
    assert_codegen_tls_value("httpclient_total_timeout", 11);
    assert_codegen_tls_value("httpclient_session_total_timeout", 11);
    assert_codegen_tls_value("httpclient_chunked_wire_cap", 7);
}

/* Row C4 (gitea #2010): 1-byte chunks under the wire cap still end at
 * the chunk-count cap, with its own text. */
void
test_httpclient_chunk_count_cap(void)
{
    assert_codegen_tls_value("httpclient_chunk_count_cap", 71);
}

/* Row C4 (gitea #2023): a trailer whose blank line is split after `\r`,
 * `\r\n` and `\r\n\r`, or split mid-field, still ends the body, and one
 * over 64 KiB is refused. */
void
test_httpclient_trailer_split(void)
{
    assert_codegen_tls_value("httpclient_trailer_split", 5004);
}

/* Row F11 (gitea #2017): a placeholder number past int64 is refused, not
 * wrapped. */
void
test_sqlparse_placeholder_overflow(void)
{
    assert_codegen_loaded_pure_value("sqlparse_placeholder_overflow", 1111);
}

/* DEC-TIMEOUT-1 (a) for `http`'s knobs (gitea #2004): None is no bound for
 * every one, and `idle_timeout=0` serves only a request already sent. */
void
test_http_knob_rule(void)
{
    assert_codegen_tls_value("http_knob_rule", 1111);
}

/* `max_conn_requests`: the cap's last response says `Connection: close`, the
 * server closes that connection, and a new one is served. */
void
test_http_max_conn_requests(void)
{
    assert_codegen_tls_value("http_max_conn_requests", 1111);
}

/* A client that pipelines past `max_conn_requests` gets the whole last
 * response and a clean end of stream: that close drains, never an RST. */
void
test_http_max_conn_requests_pipelined(void)
{
    assert_codegen_tls_value("http_max_conn_requests_pipelined", 11);
}

/* A fault @p msg inside stdlib @p module at @p needle, on both backends. */
static void
assert_stdlib_fault(const char *name, const char *module, const char *needle,
                    const char *msg)
{
    const char *src = velo_lang_stdlib_source(module, strlen(module));
    TEST_ASSERT_NOT_NULL_MESSAGE(src, module);
    char path[32];
    (void)snprintf(path, sizeof path, "<%s>", module);
    assert_fault_position_in(name, src, path, needle, "", true, msg);
}

/* DEC-TIMEOUT-3 / -5 (gitea #2004): the knobs whose 0 has no sensible
 * meaning fault on it in the call: http's request_timeout, httpclient's
 * io_timeout and ws_connect's; a negative read_timeout faults in serve. */
void
test_timeout_zero_faults(void)
{
    assert_stdlib_fault("http_request_timeout_zero_fault", "_httpwire",
                        "fault(\"http.serve(): request_timeout",
                        "http.serve(): request_timeout must be positive or "
                        "None");
    assert_stdlib_fault("http_read_timeout_negative_fault", "_httpwire",
                        "fault(name + \"(): read_timeout",
                        "http.serve(): read_timeout must be >= 0 or None");
    assert_stdlib_fault("http_max_conn_requests_negative_fault", "_httpwire",
                        "fault(\"http.serve(): max_conn_requests",
                        "http.serve(): max_conn_requests must be 0 (no cap) "
                        "or positive");
    assert_stdlib_fault("httpclient_timeout_zero_fault", "httpclient",
                        "fault(\"httpclient.\" + name + \"(): io_timeout",
                        "httpclient.request(): io_timeout must be positive or "
                        "None");
    assert_stdlib_fault("httpclient_total_timeout_zero_fault", "httpclient",
                        "fault(\"httpclient.\" + name + \"(): total",
                        "httpclient.request(): total_timeout must be "
                        "positive or None");
    assert_stdlib_fault("ws_connect_timeout_zero_fault", "websocket",
                        "fault(\"websocket.\" + name + \"(): io_timeout",
                        "websocket.ws_connect(): io_timeout must be positive "
                        "or None");
}

/* Rows W4 / W5, DEC-DOS-8 (a) (gitea #1974): a ping flood past
 * max_control_frames fails with 1008; a dripped message past message_timeout
 * fails with 1008 / 1504 though pings keep arriving; ws_recv(closing=True)
 * drops data and ends at the peer's Close or close_timeout (0 still reads
 * what is buffered); ws_connect's io_timeout bounds the whole 101 head; the
 * TLS reader does the same. */
void
test_ws_bounds(void)
{
    assert_codegen_tls_value("ws_control_frame_cap", 21);
    assert_codegen_tls_value("ws_message_and_close_timeout", 53);
    assert_codegen_tls_value("ws_handshake_head_deadline", 11);
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("ws_tls_bounds", g_tls_fixture_words, 2, 111);
#endif
    assert_stdlib_fault("ws_recv_message_timeout_zero_fault", "websocket",
                        "fault(\"websocket.\" + name + \"(): message",
                        "websocket.ws_recv(): message_timeout must be "
                        "positive or None");
    assert_stdlib_fault("ws_recv_control_frames_negative_fault", "websocket",
                        "fault(\"websocket.\" + name + \"(): max_control",
                        "websocket.ws_recv(): max_control_frames must be "
                        ">= 0");
}

/* Rows S5 / S5b: a write on a listening Socket fails at once (a listener
 * never polls writable), not at its deadline; and the frame cap is exact
 * (8192 sent, 8193 faults), on both backends. */
void
test_write_listener_and_frame_cap(void)
{
    assert_fault_position("sock_send_listener_fault",
                          "sock_send(l, \"x\", timeout=None)");
    assert_codegen_value("sock_write_listener_fails", 1);
    assert_fault_position("sock_send_frame_cap", "sock_send(c, \"z\" * 8193)");
}

/* Row S6 (gitea #1975): an untimed connect carries
 * VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS on both backends: the VM's SOCK_CONNECT
 * has its timeout bit over a CONST of it, and the emitted C declares it. Its
 * expiry would need a silent peer for 30 s; the deadline itself is
 * connect_timeout_rule's. */
void
test_connect_untimed_default(void)
{
    char *src = velo_case("codegen", "connect_untimed_default");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t vp = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &vp, &diag), diag.msg);
    int seen = 0;
    for (size_t f = 0; f < vp.count; f++) {
        const velo_chunk_t *ch = &vp.functions[f].chunk;
        for (size_t i = 1; i < ch->count; i++) {
            if (ch->code[i].op != VELO_OP_SOCK_CONNECT) {
                continue;
            }
            const velo_instr_t *k = &ch->code[i - 1];
            TEST_ASSERT_TRUE(((uint32_t)ch->code[i].arg &
                              VELO_SOCK_CONNECT_HAS_TIMEOUT_BIT) != 0);
            TEST_ASSERT_EQUAL_INT(VELO_OP_CONST, k->op);
            TEST_ASSERT_EQUAL_INT64(VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS,
                                    ch->consts[k->arg]);
            seen++;
        }
    }
    velo_lang_program_free(&vp);
    velo_lang_typeinfo_free(types);
    TEST_ASSERT_EQUAL_INT(1, seen);
    static char text[1 << 21];
    emit_c_text(prog, text, sizeof text);
    char want[64];
    (void)snprintf(want, sizeof want, "int64_t velo__ctimeout = %d;",
                   VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, want), want);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* Row F3 (gitea #2019): nine `fs.read_file` calls on a silent FIFO park on
 * its descriptor, so a ticker's twenty offloaded `fs.stat` calls run while
 * they wait (a read holding a helper would leave the ticker waiting until
 * the writer gave up: 100). POSIX only, as is its fifo_read_in_place twin:
 * Windows has no FIFO in the file system (and the case makes one with sh
 * and mkfifo). */
#if !defined(_WIN32)
void
test_fifo_read_parks(void)
{
    assert_codegen_loaded_pure_value("fifo_read_parks", 1);
}
#endif

/* Row H12 (gitea #2020): a mount answers the 1025th waiting call 503 +
 * Retry-After by default (no cap would deadlock this case), and
 * `max_queue=0` is no cap. */
void
test_mount_max_queue_default(void)
{
    assert_codegen_tls_value("mount_max_queue_default", 111);
    assert_stdlib_fault("mount_max_queue_negative_fault", "http",
                        "fault(\"http.mount(): max_queue",
                        "http.mount(): max_queue must be >= 0");
}

/* PT-S2b (DEC-PT-26 (b)): a mount answers 504 once `ask_timeout` passes
 * with no answer; None and the 30 s default let an answer through; 0 and a
 * negative one fault (a poll would 504 a call the resource still runs). */
void
test_mount_ask_timeout(void)
{
    assert_codegen_tls_value("mount_ask_timeout_504", 111);
    assert_stdlib_fault("mount_ask_timeout_negative_fault", "http",
                        "fault(\"http.mount(): ask_timeout",
                        "http.mount(): ask_timeout must be positive or None");
    assert_stdlib_fault("mount_ask_timeout_zero_fault", "http",
                        "fault(\"http.mount(): ask_timeout",
                        "http.mount(): ask_timeout must be positive or None");
}

/* Row F3: where the read is no park site it waits in place and reads to the
 * end, on both backends. POSIX only (a FIFO). */
#if !defined(_WIN32)
void
test_fifo_read_in_place(void)
{
    assert_codegen_loaded_pure_value("fifo_read_in_place", 1);
}
#endif

#endif

/* Row S7 (gitea #1975): a full name-lookup queue reaches a program as its
 * own IoError code, not a refused dial's 1500 (test_connect pins the BUSY
 * step itself). */
void
test_resolver_busy_code(void)
{
    TEST_ASSERT_EQUAL_INT(1510, (int)VELO_ERROR_SOCKET_RESOLVER_BUSY);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_RESOLVER_BUSY,
                          velo_lang_socket_connect_error(VELO_CONNECT_BUSY));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_CONNECT,
                          velo_lang_socket_connect_error(VELO_CONNECT_FAILED));
}

int
main(void)
{
    /* The VM oracle runs in this process, and a hostile peer's closed
     * socket must not end it: the compiled side's driver ignores SIGPIPE
     * too (velo_test_ignore_sigpipe). */
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_httpclient_interim_flood);
    RUN_TEST(test_http_max_open);
    RUN_TEST(test_http_max_open_tls);
    RUN_TEST(test_os_fd_limit);
    RUN_TEST(test_http_request_idle_timeout);
    RUN_TEST(test_http_request_timeout_tls);
    RUN_TEST(test_http_deadline_resets_and_drain);
    RUN_TEST(test_sock_write_parks);
    RUN_TEST(test_sock_write_operand_order);
    RUN_TEST(test_sock_send_parks);
    RUN_TEST(test_sock_send_faults);
    RUN_TEST(test_write_tls_timeout_none);
    RUN_TEST(test_write_timeout_zero_polls);
    RUN_TEST(test_write_tls_poll_prefix);
    RUN_TEST(test_write_listener_and_frame_cap);
    RUN_TEST(test_read_timeout_rule);
    RUN_TEST(test_connect_timeout_rule);
    RUN_TEST(test_tls_read_timeout_rule);
    RUN_TEST(test_http_knob_rule);
    RUN_TEST(test_http_max_conn_requests);
    RUN_TEST(test_http_max_conn_requests_pipelined);
    RUN_TEST(test_timeout_zero_faults);
    RUN_TEST(test_httpclient_total_and_wire);
    RUN_TEST(test_httpclient_chunk_count_cap);
    RUN_TEST(test_httpclient_trailer_split);
    RUN_TEST(test_ws_bounds);
    RUN_TEST(test_connect_untimed_default);
    RUN_TEST(test_sqlparse_placeholder_overflow);
#if !defined(_WIN32)
    RUN_TEST(test_fifo_read_parks);
    RUN_TEST(test_fifo_read_in_place);
#endif
    RUN_TEST(test_mount_max_queue_default);
    RUN_TEST(test_mount_ask_timeout);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    RUN_TEST(test_resolver_busy_code);
    return UNITY_END();
}
