/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_io_handles.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * sockets, files, TLS, bytes and handle moves.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/io_handles.velo (the select recv arm's in
 * select_recv.velo), the shared helpers in lang_typecheck_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/native.h" /* velo_lang_native_find: the retired sock_fd row */
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* `sock_fd` IS RETIRED, and this is what replaced C15's pin on it (gitea #127 /
 * C16). The RULING is that the Socket's fd stays HIDDEN: the operations that
 * need a descriptor read it inside C (the `tls` module's `@native` parking
 * rows), and velo has no way to name one. So the accessor is not merely unused
 * -- it must be UNKNOWN, which is the only version of "hidden" a program cannot
 * work around.
 *
 * INLINE source rather than a .velo fixture, for the reason test_tc_chars_join
 * above uses one: a fixture that does not compile has no business in the
 * corpus the velofmt lexer-parity sweep and the case-registration gate walk.
 *
 * Opening the fd later stays an additive change; this case is what would have
 * to be deleted to do it, which is the right amount of friction. */
void
test_tc_sock_fd_is_retired(void)
{
    static const char *src = "\"\"\"m\"\"\"\n"
                             "task probe(s: Socket) -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    return sock_fd(s)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    /* VELO_ERROR_LANG_NAME, not _TYPE: the name is genuinely UNBOUND now -- the
     * strongest form of "hidden", since there is no signature to argue with. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_typecheck_types(prog, &diag, &types));
    /* The ordinary unknown-name diagnostic, not a bespoke "removed" message:
     * there is nothing special about this name any more. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "sock_fd"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    /* And the registry row is gone too, so nothing can reach it by any other
     * spelling (a `@native` declaration included). */
    TEST_ASSERT_EQUAL_INT(-1, velo_lang_native_find("sock_fd", 7));
}

void
test_tc_file(void)
{
    /* open -> File; read/readline -> str; lines -> List[str]; close -> None. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "file_1"));
    /* stdin() -> File. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "file_2"));
    /* read requires a File. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "file_3"));
    /* close requires a File. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "file_4"));
    /* open requires a string path. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "file_5"));
    /* a File is not an int. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "file_6",
                          "cannot assign File ! IoError to 'f' of type "
                          "File"));
    /* gitea #298: read(f, n) -> str; a non-File, a non-int size and a third
     * argument are each a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "read_chunk_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "read_chunk_not_a_file",
                                            "read() requires a File, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "read_chunk_size_not_int",
                          "read() size must be an int, got str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "read_chunk_three_args",
                          "read() takes a File and an optional size"));
    /* File output: open(path, "w") + print(…, file=f). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "file_7"));
    /* write(f, s) -> int (byte count). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "file_8"));
    /* write() requires a str value (not any). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "file_9"));
    /* write() requires a File. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "file_10"));
    /* print(file=) requires a File. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "file_11"));
    /* print only accepts the 'sep', 'end', 'file' and 'flush' keywords. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "file_12",
                          "only accepts the 'sep', 'end', 'file' and 'flush'"));
    /* print(…, flush=<bool>) (gitea #1055): any bool, once, after the
     * positionals. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "print_flush_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "print_flush_not_bool",
                          "print(flush=) requires a bool, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "print_flush_twice",
                          "print() got the 'flush' keyword twice"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "print_arg_after_flush",
                          "print() argument after a keyword argument"));
    /* print still returns None (its result is not an int). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "file_13"));
    /* `with open(...) as f:` binds f as a File in the block (auto-close). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "file_14"));
    /* The bound resource has its inferred type: writing an int to it errors. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "file_15"));
}

void
test_tc_socket(void)
{
    /* connect/listen/accept -> Socket ! IoError (handled by `!` in a
     * fallible helper, the file_* pattern); sock_recv -> str;
     * sock_send -> None; close accepts a Socket. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "socket_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "socket_2"));
    /* TCP: listen(port) and connect(host, port). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "socket_3"));
    /* connect(host, port): the port must be an int. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "socket_4"));
    /* accept/sock_recv/sock_send require a Socket. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "socket_5"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "socket_6"));
    /* sock_send's message must be a str. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "socket_7"));
    /* the union does not narrow: `Socket ! IoError` is not an int. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "socket_8"));
}

/* gitea #207 S1: the request channel's checker surface — the well-typed
 * round trip, and every refusal with its own message (the message is the pin:
 * a refusal reached for the WRONG reason would pass a code-only check). */
static void
test_typecheck_request_chan(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "reqchan_ok"));
    struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"reqchan_send_refused", "send() on a request channel"},
        {"reqchan_ask_plain_refused", "ask() requires a request channel"},
        {"reqchan_ask_wrong_type", "cannot ask str on a request channel"},
        {"reqchan_reply_wrong_type", "cannot reply int on a request channel"},
        {"reqchan_not_a_plain_chan",
         "cannot assign Chan[int, str] to 'b' of type Chan[int]"},
        {"reqchan_for_refused", "a request channel does not iterate"},
        {"reqchan_arity", "or a request and a reply type"},
        {"reqchan_reply_type_crosses",
         "File is not supported as a channel element"},
        {"reqchan_generator_reply", "a generator body cannot reply()"},
        {"reqchan_generator_ask", "cannot block on ask()"},
        {"connect_generator_refused", "cannot block on connect()"},
        {"reqchan_generator_user_reply_waits",
         "a generator body cannot suspend (sleep via 'reply')"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[r].name, rows[r].want),
            rows[r].name);
    }
    /* A body-less user `reply` is an ordinary call, not the builtin. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "reqchan_generator_user_reply_ok"));
}

/* gitea #24 PT-S1: `recv(ch, timeout=d)` is `T ! TimeoutError` (the timeout
 * also None or an `int | None`, PT-S1b), as is `ask(ch, v, timeout=d)`
 * (PT-S2), and each refusal carries its own message. */
static void
test_typecheck_timed_recv(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "timed_recv_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "timed_recv_none_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "timed_ask_ok"));
    struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"timed_recv_unwrapped",
         "cannot assign int ! TimeoutError to 'x' of type int"},
        {"timed_recv_positional",
         "recv() only accepts the 'timeout' keyword argument"},
        {"timed_recv_float_timeout",
         "recv() timeout requires a duration, an int | None or the literal "
         "None, got float"},
        {"timed_recv_optional_str_timeout",
         "recv() timeout requires a duration, an int | None or the literal "
         "None, got str | None"},
        {"timed_recv_request_chan",
         "a request channel's recv() takes no 'timeout' yet"},
        {"timed_recv_chan_of_chan",
         "a channel of channels' recv() takes no 'timeout' yet"},
        {"timed_recv_generator", "a generator body cannot block on recv()"},
        {"timed_recv_defer", "a defer body cannot wait (recv)"},
        {"timed_ask_unwrapped",
         "cannot assign str ! TimeoutError to 's' of type str"},
        {"timed_ask_positional",
         "ask() only accepts the 'timeout' keyword argument"},
        {"timed_ask_float_timeout",
         "ask() timeout requires a duration, an int | None or the literal "
         "None, got float"},
        {"timed_reply", "reply() takes a request channel and a value"},
        {"timed_ask_kw_value",
         "ask() takes its channel and value positionally"},
        {"timed_ask_generator", "a generator body cannot block on ask()"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[r].name, rows[r].want),
            rows[r].name);
    }
}

/* Macro hardening MHF-S5 (gitea #39 dogfood closer): `@query_as`'s
 * compile-time SQL parse (step 1) rejects a mistyped `SELECTi` keyword
 * through the macro's OWN message -- `sqlparse.SqlParseError` caught and
 * re-raised as `MacroError` inside query_as's body. */
static void
test_typecheck_select_readable(void)
{
    /* gitea #461: the readable arm's handle is a Socket or a TlsConn NAME. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "select_readable_socket_and_tls_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_select_readable_not_a_handle",
                          "a select readable arm takes a Socket or a TlsConn, "
                          "got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_select_readable_not_a_name",
                          "a select readable arm takes a variable name"));
}

/* Parse case @p name of the typecheck group: the parser's code, its message
 * holding @p want when it refuses (NULL: it must not), and on success the
 * kind of the first arm of the first declaration's first statement (a
 * `select`) in @p *first_arm_kind. */
static velo_error_code_t
parse_case_msg(const char *name, const char *want, int *first_arm_kind)
{
    char *src = velo_case("typecheck", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    velo_error_code_t rc = velo_parse(&toks, &prog, &diag);
    if (want != NULL) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, want),
                                     diag.error_msg);
    }
    if (prog != NULL && first_arm_kind != NULL) {
        const velo_ast_node_t *sel = prog->items.items[0]->b->items.items[0];
        TEST_ASSERT_EQUAL_INT(VELO_AST_SELECT, sel->kind);
        *first_arm_kind = (int)sel->items.items[0]->kind;
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* PT-S6: `case v = recv(ch):` parses to its own arm and binds the element
 * type; one recv arm per select, never beside a readable arm (the parser);
 * the channel is a plain channel name, not a request channel, not a channel
 * of channels (the checker). */
static void
test_typecheck_select_recv(void)
{
    int kind = -1;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          parse_case_msg("select_recv_arm_ok", NULL, &kind));
    TEST_ASSERT_EQUAL_INT(VELO_AST_RECV_ARM, kind);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED,
                          parse_case_msg("error_select_two_recv_arms",
                                         "at most one recv arm", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED,
                          parse_case_msg("error_select_recv_and_readable",
                                         "both a recv arm and a readable arm",
                                         NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "select_recv_arm_ok"));
    static const struct {
        const char *name;
        const char *msg;
    } bad[] = {
        {"error_select_recv_bind_typed",
         "cannot assign int to 's' of type str"},
        {"error_select_recv_not_a_channel",
         "a select recv arm takes a channel, got int"},
        {"error_select_recv_not_a_name",
         "a select recv arm takes a variable name"},
        {"error_select_recv_request_channel",
         "a select recv arm cannot take a request channel"},
        {"error_select_recv_chan_of_chans",
         "a select recv arm cannot take a channel of channels yet"},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", bad[i].name, bad[i].msg),
            bad[i].name);
    }
}

/* gitea #710, DEC-546-1: a select CASE awaits a future NAME (the readable
 * arm's rule, one predicate). An inline spawn / a call / an await expression
 * is refused; a bound name is accepted. */
static void
test_typecheck_select_case_name(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "select_case_bound_name_ok"));
    static const char *const bad[] = {
        "error_select_case_inline_spawn",
        "error_select_case_call_future",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg(
                "typecheck", bad[i],
                "a select case awaits a future NAME (bind it first)"));
    }
    /* An `await` yielding a future needs a spawned task that RETURNS one,
     * which gitea #713 refuses at the spawn (the E5 future cell) -- so the
     * operand shape is unreachable and the earlier rule names the case. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_select_case_await_expr",
                          "a spawned task cannot return future"));
}

/* gitea #460, DEC-460-1 (b): a TlsContext passed to a parameter that frees
 * it (close_context, directly or onward) is MOVED. */
static void
test_typecheck_tls_ctx_moves(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_tls_ctx_moved_then_closed",
                           "'ctx' was moved into 'owner' at line"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_tls_ctx_field_to_owner",
                           "a TlsContext passed to 'owner' must be a plain "
                           "variable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "tls_ctx_rebound_after_move_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_tls_ctx_moved_by_keyword",
                           "'ctx' was moved into 'owner' at line"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_tls_ctx_moved_into_method",
                           "'ctx' was moved into 'take' at line"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_tls_ctx_moved_in_loop",
                           "inside a loop that does not bind it again"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "tls_ctx_move_and_close_in_branches_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_tls_ctx_moved_while_lent",
                                             "may still be running"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_tls_ctx_moved_in_loop_rebound_conditionally",
                           "inside a loop that does not bind it again"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "tls_ctx_moved_in_loop_rebound_ok"));
    /* gitea #507: a spawn in an already-JOINED nested block does not lend; one
     * that names the outer domain still does. */
    /* (The RECORDING checker, through tc_case_loaded_msg with an empty
     * needle: the move pass returns early without recorded types, so the
     * plain tc_case_loaded would accept the over-refused shape too.) */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "tls_ctx_moved_after_nested_join_ok",
                           ""));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_tls_ctx_moved_while_lent_nested_open",
                           "may still be running"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_tls_ctx_moved_while_lent_in_branch",
                           "may still be running"));
}

/* gitea #507: the keep-alive walk is memoized per (task, parameter). 14
 * doubly-called levels finish at once; unmemoized it is 4^14 repeats (n = 12
 * measured 80 s), so a regression is a test TIMEOUT, not a wrong answer. */
static void
test_typecheck_tls_ctx_keep_alive_memoized(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "tls_ctx_keep_alive_chain_memoized_ok",
                           ""));
}

/* gitea #489: a TlsConn is freed with the Socket it rides when the task
 * owning that Socket ends, so it may not leave that task as a spawned
 * result or a channel element; it still crosses DOWN as a spawn argument. */
static void
test_typecheck_tls_conn_crossings(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_spawn_result_tls_conn",
                           "a spawned task cannot return TlsConn ! IoError"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_spawn_result_error_half_tls_conn",
                           "a spawned task cannot return int ! SessErr"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_chan_tls_conn",
                           "List[TlsConn] cannot be a channel element"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "spawn_tls_conn_arg_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_spawn_result_struct_tls_conn",
                           "a spawned task cannot return Holder"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_chan_generic_struct_tls_conn",
                           "cannot be a channel element: a TlsConn"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "chan_recursive_struct_without_tls_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_chan_protocol_tls_conn",
                           "Sess cannot be a channel element: a TlsConn"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_spawn_result_protocol_tls_conn",
                           "a spawned task cannot return Sess"));
    /* A generic implementor's type parameter alone refuses nothing; an
     * INSTANCE that reaches the leaf does, and a real field keeps the
     * channel / TlsConn message. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck",
                       "spawn_result_generic_implementor_var_only_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded(
            "typecheck",
            "spawn_result_generic_implementor_other_instance_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck",
                       "spawn_result_generic_sum_variant_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "chan_generic_implementor_elem_accepted"));
    static const char *const inst_rejected[] = {
        "spawn_result_generic_implementor_tls_instance_rejected",
        "spawn_result_generic_implementor_chan_instance_rejected",
        "spawn_result_generic_implementor_nested_rejected",
        "spawn_result_generic_implementor_list_rejected",
        "spawn_result_generic_implementor_arg_protocol_rejected",
        "spawn_result_generic_sum_variant_tls_rejected",
    };
    for (size_t i = 0; i < sizeof inst_rejected / sizeof inst_rejected[0];
         i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg(
                "typecheck", inst_rejected[i],
                "holds a channel or TlsConn -- return a concrete type"));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_chan_generic_implementor_elem_tls_instance",
                           "cannot be a channel element: a TlsConn"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_await_generic_sum_variant_file_instance",
                           "cannot await X: a File is a single-owner handle"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_chan_generic_sum_variant_file_instance",
                           "X is not supported as a channel element: it holds "
                           "a File"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_spawn_arg_generic_sum_variant_file_instance",
                           "cannot take X as an argument: it holds a File"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_deepcopy_generic_sum_variant_file_instance",
                           "X cannot be deep-copied: it holds a File"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "await_generic_sum_variant_int_accepted"));
    {
        /* Reported at the spawn, as the first check reported it (line 22 of
         * the case's own source). */
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_diags(
                "typecheck",
                "spawn_result_generic_implementor_tls_instance_rejected",
                &diags));
        TEST_ASSERT_EQUAL_UINT32(22, diags.items[0].line);
        velo_lang_diag_list_destroy(&diags);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "spawn_result_generic_implementor_chan_rejected",
                           "it carries a channel"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "spawn_result_generic_implementor_tls_conn_rejected",
            "a TlsConn dies with its Socket's task (gitea #489) -- call "
            "without `spawn`, or return the Socket"));
}

void
test_tc_defer_body_rebinding_moved_handle_does_not_revive_it(void)
{
    /* gitea #724: the defer body's rebinding of a moved handle runs at scope
     * exit, so the code after the spawn still sees the name as moved. */
    static const char *const rejected[] = {
        "defer_rebinding_moved_handle_use_after_move_rejected",
        "errdefer_rebinding_moved_handle_use_after_move_rejected",
        "defer_not_touching_moved_handle_still_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i],
                              "'f' was moved into a spawned task at line"));
    }
}

/* gitea #193: sock_read's `timeout=` keyword requires a duration (a plain
 * int of ms, or a duration literal which folds to one) -- a `str` is
 * refused the same way sleep/Domain/select's own duration arguments are. */
static void
test_tc_sock_read_timeout_requires_duration(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_sock_read_timeout_requires_duration",
                          "sock_read() timeout requires a duration"));
}

/* gitea #306: sock_write's `timeout=` keyword requires a duration -- the
 * write twin of test_tc_sock_read_timeout_requires_duration just above,
 * sharing the identical checker arm. Superseded here: before gitea #306
 * (`test_tc_sock_write_rejects_timeout_keyword`, now gone) sock_write never
 * admitted the keyword at all, because it never parked. */
static void
test_tc_sock_write_timeout_requires_duration(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_sock_write_timeout_requires_duration",
                          "sock_write() timeout requires a duration"));
}

/* gitea #307: accept's `timeout=` keyword requires a duration -- the accept
 * twin of test_tc_sock_read_timeout_requires_duration above, sharing the
 * identical "duration or plain int" shape via its own checker arm. */
static void
test_tc_accept_timeout_requires_duration(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_accept_timeout_requires_duration",
                          "accept() timeout requires a duration"));
}

/* gitea #2004: `timeout=` takes a duration, an `int | None` or None; an
 * optional of another payload is refused. */
static void
test_tc_timeout_optional_of_another_type(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_timeout_optional_of_another_type",
                          "accept() timeout requires a duration, an int | "
                          "None or the literal None, got float | None"));
}

/* gitea #240: sock_port's two checker diagnostics -- arity and the Socket
 * argument type. */
static void
test_typecheck_sock_port_arity(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types("typecheck", "error_sock_port_arity"));
}

static void
test_typecheck_sock_port_requires_socket(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "error_sock_port_requires_socket"));
}

/* gitea #2215: sock_peer's Socket argument and its str answer. */
static void
test_typecheck_sock_peer(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sock_peer_requires_socket",
                          "sock_peer() requires a Socket, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sock_peer_is_a_str",
                          "cannot assign str to 'p' of type int"));
}

/* gitea #110: a Socket spawn argument is MOVED -- reading the variable again
 * after the spawn statement is a checker error naming the variable and the
 * spawn's own line. tc_case_types (not _loaded) is enough: nothing here
 * imports a module. */
static void
test_tc_socket_move_use_after_spawn_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_socket_move_use_after_spawn",
                          "'c' was moved into a spawned task at line"));
}

/* gitea #110: passing the same Socket-typed variable to two params of ONE
 * spawn call is a use-after-move WITHIN the statement that moves it. */
static void
test_tc_socket_move_pass_twice_same_spawn_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_pass_twice_same_spawn",
                          "'c' was moved into a spawned task at line"));
}

/* gitea #473: a Socket that may ALIAS another live name cannot be moved by
 * a spawn — laundered through an identity call, re-bound out of a struct or
 * a list a callee stored it in, or owning on only one path. Each segfaulted
 * natively before the checker refused it on both backends. */
static void
test_tc_socket_spawn_alias_rejected(void)
{
    static const char *const cases[] = {
        "error_socket_spawn_ident_alias",
        "error_socket_spawn_struct_store",
        "error_socket_spawn_list_store",
        "error_socket_spawn_alias_one_branch",
        "error_socket_spawn_dict_get_alias",
        "error_socket_spawn_list_pop_alias",
        "error_socket_spawn_loop_rebind_alias",
        "error_socket_spawn_task_with_handle_param"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", cases[i],
                              "may share its Socket with another name"),
            cases[i]);
    }
}

/* gitea #473 review: a loop that spawns the same bound name every iteration
 * moves it twice — the back-edge re-check now reports the use-after-move. */
static void
test_tc_socket_spawn_loop_double_move_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_socket_spawn_loop_double_move",
                          "'c' was moved into a spawned task at line"));
}

/* gitea #473 OK case: every owning origin still spawns. */
static void
test_tc_socket_spawn_owned_origins_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "socket_spawn_owned_origins_ok"));
}

/* gitea #913: listen_shared is the TCP half of listen, and an owner. */
static void
test_tc_listen_shared(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_listen_shared_path",
                          "listen_shared() takes a port (int)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_listen_shared_bool",
                          "listen_shared() takes a port (int)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_listen_shared_arity",
                          "listen_shared() takes 1 or 2 arguments"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "listen_shared_owns_its_socket"));
}

/* gitea #1354: the (host, port) forms of listen and listen_shared. */
static void
test_tc_listen_host(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "listen_host_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_listen_host_int",
                          "listen(host, port) host must be a str, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_listen_host_port_str",
                          "listen(host, port) port must be an int, got str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_listen_host_kwarg",
                          "listen() takes no keyword arguments; the host "
                          "form is listen(host, port)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "error_listen_shared_host_port_str",
            "listen_shared(host, port) port must be an int, got str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_listen_arity",
                                            "listen() takes 1 or 2 arguments"));
}

/* gitea #110: the symmetric File rule. */
static void
test_tc_file_move_use_after_spawn_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_file_move_use_after_spawn",
                          "'f' was moved into a spawned task at line"));
}

/* gitea #110 OK case: a rebinding revives a moved name, so a SECOND spawn of
 * the freshly-bound variable type-checks clean. */
static void
test_tc_socket_move_rebind_then_use_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "socket_move_rebind_then_use_ok"));
}

/* gitea #110 review Blocker: a rebind on only ONE of two mutually-exclusive
 * `if` paths must not revive the name past the `if` -- sym_merge's moved-OR
 * keeps it moved unless EVERY arm rebinds. */
static void
test_tc_socket_move_rebind_conditional_no_revive_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_rebind_conditional_no_revive",
                          "'c' was moved into a spawned task at line"));
}

/* gitea #110 review Blocker, the `match`-arm shape of the same rule. */
static void
test_tc_socket_move_rebind_match_arm_no_revive_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_rebind_match_arm_no_revive",
                          "'c' was moved into a spawned task at line"));
}

/* gitea #110 review Blocker: a defer body reads a name a LATER statement in
 * the same block moves -- check_block's end-of-block re-check catches it
 * against the block's final moved state. */
static void
test_tc_socket_move_defer_reads_after_later_move_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_defer_reads_after_later_move",
                          "'c' was moved into a spawned task at line"));
}

/* gitea #110 OK case: the ordinary "acquire; defer close; work" idiom (no
 * spawn at all) must stay legal. */
static void
test_tc_socket_move_defer_reads_unmoved_name_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "socket_move_defer_reads_unmoved_name_ok"));
}

/* gitea #110 OK case: the defer reads the LISTENER while the ACCEPTED
 * socket is the one moved -- two different names. */
static void
test_tc_socket_move_defer_reads_listener_while_accepted_moved_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types(
            "typecheck",
            "socket_move_defer_reads_listener_while_accepted_moved_ok"));
}

/* gitea #262: a struct FIELD read (`h.conn`) handed to a spawned Socket
 * parameter is refused -- it aliases `h` after the spawn exactly as a plain
 * variable does, so moving it silently (the pre-fix behaviour: mark_moved_
 * spawn_args skipped any non-IDENT arg) would leave `h.conn` a dangling
 * handle. */
static void
test_tc_socket_move_field_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_socket_move_field_arg_rejected",
                          "another name may reach 'h' or its Socket"));
}

/* gitea #262: the LIST-ELEMENT twin (`xs[0]`). */
static void
test_tc_socket_move_index_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_socket_move_index_arg_rejected",
                          "a Socket spawn argument must be a plain "
                          "variable"));
}

/* gitea #262: a CALL RESULT (`pick(h)`) is refused too -- the checker cannot
 * tell a genuinely fresh handle apart from a getter that hands back an alias
 * still reachable elsewhere (this case's own `pick` returns `h.conn`, the
 * SAME object `h.conn` still names). */
static void
test_tc_socket_move_call_result_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_call_result_arg_rejected",
                          "a Socket spawn argument must be a plain "
                          "variable"));
}

/* gitea #262: the File twin of test_tc_socket_move_field_arg_rejected. */
static void
test_tc_file_move_field_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_file_move_field_arg_rejected",
                          "a File spawn argument must be a plain "
                          "variable"));
}

/* gitea #262: the File twin of test_tc_socket_move_index_arg_rejected. */
static void
test_tc_file_move_index_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_file_move_index_arg_rejected",
                          "a File spawn argument must be a plain "
                          "variable"));
}

/* gitea #262: the File twin of test_tc_socket_move_call_result_arg_rejected. */
static void
test_tc_file_move_call_result_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_file_move_call_result_arg_rejected",
                          "a File spawn argument must be a plain "
                          "variable"));
}

/* gitea #262 review round 2: a KEYWORD-spelled field-alias argument used to
 * bypass mark_moved_spawn_args entirely (the earlier fix keyed positionally
 * on call->items[i], so a VELO_AST_KWARG there was skipped regardless of
 * which parameter it targets). Must be refused identically to the
 * positional field-alias case. */
static void
test_tc_socket_move_kwarg_field_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_kwarg_field_arg_rejected",
                          "another name may reach 'h' or its Socket"));
}

/* gitea #262 review round 2: a bare plain-variable keyword argument used to
 * dodge the ORIGINAL gitea #110 moved-tracking too -- `spawn f(conn=s)
 * inside d` never set `sym->moved` under the old positional-index loop, so
 * the same `s` could move into two different children's pools (a
 * double-close/double-free, verified live before this fix). */
static void
test_tc_socket_move_kwarg_pass_twice_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_socket_move_kwarg_pass_twice_rejected",
                          "'s' was moved into a spawned task at line"));
}

/* gitea #262 review round 2 OK case: a keyword argument written out of
 * declaration order must resolve to the PARAMETER it names (via
 * velo_ast_bind_call), not to whatever parameter sits at its own syntactic
 * position. */
static void
test_tc_socket_move_kwarg_reordered_resolves_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types(
            "typecheck",
            "socket_move_kwarg_reordered_resolves_to_declared_param_ok"));
}

/* gitea #262 review round 2: the File twin of
 * test_tc_socket_move_kwarg_field_arg_rejected. */
static void
test_tc_file_move_kwarg_field_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_file_move_kwarg_field_arg_rejected",
                          "a File spawn argument must be a plain "
                          "variable"));
}

/* gitea #134 CF-S2 pin (h), DEC-CF-2: `Domain(isolate=<expr>)` takes a
 * LITERAL True/False, checked -- a runtime bool is refused with a
 * positioned diagnostic rather than silently accepted as a branch the
 * fault-crediting path has no use for. */
static void
test_tc_with_isolate_non_literal(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "with_isolate_non_literal",
                          "Domain's 'isolate' takes a literal True or False"));
}

/* gitea #356 S1 (docs/bytes-design.md §3): str and bytes NEVER convert
 * implicitly, in either direction — every mixing is a compile-time type
 * error, and every operation slice 1 does not ship (index, slice, iteration,
 * `in`, ordering, hash, container keys, channel elements, I/O, the extern
 * boundary) is a clean checker error rather than a lowering the backends
 * could disagree on. One file-backed case per rule, each pinned on the
 * message that names the rule, so a sibling backstop cannot mask it. */
static void
test_tc_bytes_mixing_and_unshipped_ops_rejected(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"bytes_plus_mix", "'+' cannot mix bytes and str"},
        {"bytes_plus_mix_rev", "'+' cannot mix str and bytes"},
        {"bytes_eq_mix", "'==' is not defined for bytes and str"},
        {"bytes_ne_mix", "'!=' is not defined for str and bytes"},
        {"bytes_eq_none", "'==' is not defined for bytes and None"},
        {"bytes_assign_from_str", "cannot assign str to 'a' of type bytes"},
        {"bytes_assign_to_str", "cannot assign bytes to 's' of type str"},
        {"bytes_str_conv", "str() cannot take bytes — use b.decode()"},
        {"bytes_int_conv", "int() cannot take bytes"},
        {"bytes_ctor_str", "bytes() cannot take str — use s.encode()"},
        {"bytes_ctor_other", "bytes() takes a List[int] or an Array[U8]"},
        {"bytes_method", "bytes has no method upper() — decode() first"},
        {"bytes_fstring", "str() cannot take bytes"},
        /* S2 made index / slice / iteration / `in` / ordering / hash / Set
         * and Dict keys / Chan elements LEGAL (their rows moved to the
         * codegen pins); what remains refused is every str/bytes MIX on
         * those operations, and the shapes bytes shares with str. */
        {"bytes_ordering_mix", "ordering comparison requires"},
        {"bytes_in_str_key", "'in' on bytes tests an int (a byte value) or a "
                             "bytes (a subsequence), got str"},
        {"bytes_in_char_key", "'in' on bytes tests an int (a byte value) or "
                              "a bytes (a subsequence), got char"},
        {"bytes_in_float_key", "'in' on bytes tests an int (a byte value) or "
                               "a bytes (a subsequence), got float"},
        {"bytes_in_str_container",
         "'in' tests a str against this str, but the left operand is bytes"},
        {"bytes_in_list_mix", "'in' tests a bytes against this List[bytes], "
                              "but the left operand is str"},
        {"bytes_index_float", "an index must be an integer, got float"},
        {"bytes_index_assign",
         "index assignment requires a list or dict, got bytes"},
        {"bytes_slice_float", "a slice bound must be an integer, got float"},
        {"bytes_dict_key_mix", "dict key expects bytes, got str"},
        {"bytes_set_literal_mix",
         "the elements of this literal have no common type"},
        {"bytes_list_eq_mix",
         "'==' is not defined for List[bytes] and List[str]"},
        {"bytes_chan_send_mix", "cannot send str on a channel of bytes"},
        {"bytes_parallel_for", "a parallel for needs a sized iterable"},
        {"bytes_min", "min() cannot take bytes"},
        {"bytes_mul", "arithmetic requires numbers, got bytes and int"},
        {"str_mul_bool", "arithmetic requires numbers, got str and bool"},
        {"str_mul_float", "arithmetic requires numbers, got str and float"},
        {"chan_const_capacity_zero", "Chan's capacity must be positive"},
        {"bytes_truthiness", "len(x) > 0"},
        {"char_truthiness_hint", "int(x) != 0"},
        {"bytes_match_str_literal",
         "a literal pattern cannot mix str and bytes"},
        {"bytes_match_on_str_subject",
         "a literal pattern cannot mix bytes and str"},
        {"bytes_param_mix",
         "argument 's' of 'takes_str' expects str, got bytes"},
        /* S3 (docs/bytes-design.md §5): the conversions' own refusals — the
         * constructor's forms and the compile-time literal checks (an
         * out-of-range constant in a literal list, an invalid literal
         * decode()), the arity rows, the wrong-receiver rows, the bare free
         * calls, and a runtime decode() assigned without a match. */
        {"bytes_ctor_no_args",
         "bytes() takes one argument: a List[int] or an Array[U8]"},
        {"bytes_ctor_list_str",
         "bytes() takes a List[int] or an Array[U8], got List[str]"},
        {"bytes_ctor_literal_oob",
         "bytes() needs byte values 0..255, got 256 in this literal list"},
        {"bytes_ctor_literal_neg",
         "bytes() needs byte values 0..255, got -1 in this literal list"},
        {"bytes_ctor_array_f32",
         "got Array[F32, 2] — only a rank-1 Array[U8] is a byte buffer"},
        {"bytes_ctor_array_rank2", "only a rank-1 Array[U8] is a byte buffer"},
        {"bytes_ctor_bytes",
         "bytes() takes a List[int] or an Array[U8], got bytes"},
        {"bytes_decode_args", "decode() takes no arguments"},
        {"bytes_hex_args", "hex() takes no arguments"},
        {"bytes_encode_args", "encode() takes no arguments"},
        {"bytes_decode_literal_invalid",
         "decode() on this literal can never decode — the literal is not "
         "valid UTF-8 at byte 2, checkable at compile time"},
        {"bytes_decode_literal_invalid_mid",
         "not valid UTF-8 at byte 2, checkable at compile time"},
        {"bytes_decode_on_str",
         "str has no method decode() — it is already a str; encode() is "
         "the way to bytes"},
        {"bytes_len_method",
         "bytes has no method len() — len(b) is the length"},
        {"bytes_encode_on_bytes",
         "bytes has no method encode() — it is already bytes; decode() is "
         "the way to a str"},
        {"bytes_free_decode",
         "'decode' is a method; call it as <bytes>.decode()"},
        {"bytes_free_encode",
         "'encode' is a method; call it as <str>.encode()"},
        {"bytes_free_hex", "a bytes uses <bytes>.hex()"},
        {"bytes_decode_runtime_plain_assign",
         "cannot assign str ! ValueError to 's' of type str"},
        {"bytes_list_mix",
         "cannot assign List[bytes] to 'xs' of type List[str]"},
        {"bytes_sock_write", "sock_write() requires a str, got bytes"},
        {"write_file_int_rejected", "write() requires a str or bytes, got int"},
        {"bytes_augassign", "augmented assignment requires numbers"},
        {"str_augassign_field_target_rejected",
         "augmented assignment requires numbers"},
        {"str_augassign_element_target_rejected",
         "augmented assignment requires numbers"},
        {"str_augassign_needs_a_str_rejected",
         "augmented assignment requires numbers"},
        {"bytes_tparam_shadow",
         "type parameter 'bytes' shadows a built-in type"},
        {"bytes_type_decl_shadow", "'bytes' shadows a built-in type name"},
        {"bytes_main_result",
         "a 'bytes' result cannot escape the top-level task"},
        {"bytes_extern_param", "is not an '@extern' boundary type"},
        /* S4 (DEC-B-7): the byte-typed I/O twins' refusals -- a str into a
         * `_bytes` write (each naming the type the call it was spelled as
         * requires; the existing bytes_sock_write row above is the mirror,
         * a bytes into the str write), a `_bytes` read result bound as a
         * str, and `timeout=` requiring a duration on all four. */
        {"bytes_sock_write_bytes_str",
         "sock_write_bytes() requires a bytes, got str"},
        {"bytes_sock_read_bytes_to_str",
         "cannot assign bytes to 'r' of type str"},
        {"bytes_sock_read_bytes_timeout_requires_duration",
         "sock_read_bytes() timeout requires a duration"},
        {"bytes_sock_write_bytes_timeout_requires_duration",
         "sock_write_bytes() timeout requires a duration"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* The TLS twins are DECLARED rows of the `tls` stdlib module, so their
     * cases import it and must go through the real loader (tc_case_loaded_
     * msg), unlike the ambient socket forms above. */
    static const struct {
        const char *name;
        const char *want;
    } tls_rows[] = {
        {"bytes_write_tls_bytes_str",
         "argument 'data' of 'write_tls_bytes' expects bytes, got str"},
        {"bytes_read_tls_bytes_to_str",
         "cannot assign bytes to 's' of type str"},
        {"bytes_read_tls_bytes_timeout_requires_duration",
         "read_tls_bytes() timeout requires a duration"},
        {"bytes_write_tls_bytes_timeout_requires_duration",
         "write_tls_bytes() timeout requires a duration"},
        /* gitea #432: the same refusal on a renamed and a dotted spelling */
        {"tls_alias_timeout_requires_duration",
         "rb() timeout requires a duration"},
        {"tls_dotted_timeout_requires_duration",
         "write_tls_bytes() timeout requires a duration"},
        /* gitea #369: a user task named like the op is NOT sugared */
        {"tls_user_shadow_timeout_not_sugared",
         "unexpected keyword argument 'timeout'"},
        /* gitea #481: the handshake's own timeout= keyword */
        {"tls_handshake_timeout_requires_duration",
         "handshake_tls() timeout requires a duration"},
        {"tls_user_shadow_handshake_timeout_not_sugared",
         "unexpected keyword argument 'timeout'"},
    };
    for (size_t i = 0; i < sizeof tls_rows / sizeof tls_rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", tls_rows[i].name, tls_rows[i].want),
            tls_rows[i].name);
    }
}

/* gitea #432: `timeout=` on a TLS read/write is decided by the OPERATION, so
 * a renamed binding and a dotted module call are accepted exactly as the
 * canonical spelling is (the two refusal rows above bound it). */
static void
test_tc_tls_timeout_every_spelling_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "tls_timeout_every_spelling_ok"));
}

/* gitea #369: the sugar follows the resolved declaration, not the name: a
 * user `write_tls` is ordinary while the real one (dotted) keeps `timeout=`.
 * The refusal half is the `tls_user_shadow_timeout_not_sugared` row above. */
static void
test_tc_tls_user_shadow_beside_real_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "tls_user_shadow_beside_real_ok"));
}

/* DEC-B-14: `bytes` is reserved in TYPE positions only (the two shadow rows
 * above); a LOCAL named `bytes` stays a usable value because the call
 * `bytes(...)` is resolved at the call site after the shadow test, unlike
 * `str`. The codegen twin (native_bytes_local_name) runs it on both backends.
 */
static void
test_tc_bytes_local_name_usable(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "bytes_local_name_ok"));
}

/* gitea #356 S3, DEC-B-6's literal decidability: a VALID b"…" literal's
 * decode() is a plain infallible str (assignable without a match), as are
 * hex() and encode(); the invalid-literal and runtime-receiver rows above are
 * the two refusals that bound it. */
static void
test_tc_bytes_literal_decode_is_plain_str(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "bytes_decode_literal_ok"));
}

/* gitea #356 S4 (DEC-B-7): the positive row -- every form of the four
 * byte-typed I/O twins (timed and plain, read result as bytes, write data a
 * bytes or an encode()) type-checks; the eight refusal rows above bound it. */
static void
test_tc_bytes_io_twins_typed_ok(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "bytes_io_twins_typed_ok"));
}

/* gitea #480: a task that moves its own Socket/File parameter into a spawn
 * cannot be called without `spawn`; spawned, or merely using the handle, it
 * is fine. */
static void
test_tc_sync_call_moving_handle_param(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "sync_call_moving_socket_param_rejected",
                           "'relay' moves its Socket parameter 's' into a "
                           "spawned task: call it with `spawn`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "sync_call_moving_file_param_rejected",
                           "'relay' moves its File parameter 'f' into a "
                           "spawned task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_moving_socket_param_task_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "sync_call_using_socket_param_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "sync_call_moving_param_via_function_value_rejected",
                           "a call through a function value hands it a "
                           "Socket/File"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "sync_call_via_function_value_param_rejected",
                           "a call through a function value hands it a "
                           "Socket/File"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck",
                       "sync_call_using_param_via_function_value_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "sync_call_moving_param_renamed_rejected",
                           "'t' may share its Socket with another name"));
}

/* gitea #1573 (DEC-1573-1 (b)): a Socket FIELD lent to a spawned task inside
 * its Domain block (tests/lang_cases/typecheck/spawn_borrow.velo). Each
 * refusal names its rule; the shapes the rules leave alone check clean. */
static void
test_tc_spawn_borrow_refusals(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"spawn_borrow_use_whole_inside_rejected",
         "'p' lends 'p.stdout' to the task spawned at line 13"},
        {"spawn_borrow_use_field_inside_rejected",
         "'p.stdout' is lent to the task spawned at line 13"},
        {"spawn_borrow_twice_rejected",
         "'p.stdout' is lent to the task spawned at line 13"},
        {"spawn_borrow_rebind_inside_rejected",
         "'p' lends 'p.stdout' to the task spawned at line 13"},
        {"spawn_borrow_bound_inside_rejected",
         "only when 'p' is bound before its `with Domain()` block"},
        {"spawn_borrow_in_loop_rejected",
         "cannot be lent in a loop inside its `with Domain()` block"},
        {"spawn_borrow_two_domains_rejected",
         "'p' already lends a field to a task of an enclosing Domain"},
        {"spawn_borrow_alias_of_field_rejected",
         "'s' may share its Socket with another name"},
        {"spawn_borrow_field_aliased_rejected",
         "line 12 may keep it under another name"},
        {"spawn_borrow_call_returns_handle_struct_rejected",
         "line 21 may keep it under another name"},
        {"spawn_borrow_call_returns_handle_sum_rejected",
         "line 26 may keep it under another name"},
        {"spawn_borrow_call_returns_recursive_struct_rejected",
         "line 22 may keep it under another name"},
        {"spawn_borrow_owner_aliased_rejected",
         "another name may reach 'p' or its Socket"},
        {"spawn_borrow_defer_in_block_rejected",
         "a `defer` in its `with Domain()` block names 'p'"},
        {"spawn_borrow_errdefer_in_block_rejected",
         "a `defer` in its `with Domain()` block names 'p'"},
        {"spawn_borrow_getter_alias_rejected",
         "line 16 may keep it under another name"},
        {"spawn_borrow_sibling_param_rejected",
         "'self' is a parameter, and another parameter may hold the same "
         "Socket"},
        {"spawn_borrow_in_comprehension_rejected",
         "'p.stdout' cannot be lent in a comprehension"},
        {"spawn_borrow_producer_stores_twice_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_match_capture_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_rename_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_field_read_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_fallible_call_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_mut_setter_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_two_setters_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_fallible_holder_twice_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_producer_store_in_loop_rejected",
         "may store one Socket into two holders"},
        {"spawn_borrow_callee_moves_rejected",
         "'relay' moves its Socket parameter 's' into a spawned task, so it "
         "cannot borrow 'p.stdout'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        tc_case_loaded_msg("typecheck", "spawn_borrow_outside_domain_rejected",
                           "spawn is only allowed inside a Domain block"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_borrow_other_fields_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_borrow_producer_stores_once_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_borrow_producer_reads_in_loop_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_borrow_producer_struct_reader_ok"));
}

/* gitea #1278: print() of a `T ! E` value, bare or inside a container, is
 * refused as str() of one is, on both entry points (the recording checker and
 * the loader's). */
static void
test_tc_print_errunion_rejected(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"print_errunion_rejected", "print() cannot take int ! ValueError; "
                                    "handle the error first"},
        {"print_errunion_kwargs_rejected",
         "print() cannot take int ! ValueError"},
        {"print_errunion_in_list_rejected", "print() cannot take List["},
        {"print_errunion_in_tuple_rejected", "print() cannot take Tuple["},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* open()'s modes and perm= (gitea #1358): a literal mode is read at compile
 * time, perm= is an int keyword after a mode that creates. */
static void
test_tc_open_mode_and_perm(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "open_x_perm_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "open_literal_bad_mode",
                          "open() mode must be \"r\", \"w\", \"a\", \"x\", "
                          "\"r+\", \"w+\", \"a+\" or \"x+\", got \"rx\""));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "open_perm_on_read",
                                            "mode \"r\" creates none"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "open_plus_modes_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "open_perm_on_read_plus",
                                            "mode \"r+\" creates none"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "open_perm_without_mode",
                          "open(perm=) follows a path and a mode"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "open_perm_positional",
                          "open()'s permission is the perm= keyword"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "open_perm_not_int",
                          "open(perm=) requires an int, got str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "open_perm_literal_out_of_range",
                          "open(perm=) must be within 0o0..0o777, got 0o4755"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "open_unknown_keyword",
                          "open() only accepts the 'perm' keyword argument"));
}

/* An `fs` row takes a File first and then its own kinds: a `@native`
 * declaration over it is held to both (gitea #1356). One that matches is
 * still refused in a user module: only a standard module binds a row (gitea
 * #2136). */
static void
test_tc_native_file_first(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "native_file_first_user_refused",
                          "only a standard module may declare '@native'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "native_file_first_int_mismatch",
                          "parameter 2 does not match what the builtin "
                          "'seek' accepts"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "native_file_first_file_mismatch",
                          "parameter 1 does not match what the builtin "
                          "'tell' accepts"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_sock_fd_is_retired);
    RUN_TEST(test_tc_file);
    RUN_TEST(test_tc_socket);
    RUN_TEST(test_tc_defer_body_rebinding_moved_handle_does_not_revive_it);
    RUN_TEST(test_typecheck_request_chan);
    RUN_TEST(test_typecheck_timed_recv);
    RUN_TEST(test_typecheck_select_readable);
    RUN_TEST(test_typecheck_select_case_name);
    RUN_TEST(test_typecheck_select_recv);
    RUN_TEST(test_typecheck_tls_conn_crossings);
    RUN_TEST(test_typecheck_tls_ctx_moves);
    RUN_TEST(test_typecheck_tls_ctx_keep_alive_memoized);
    RUN_TEST(test_tc_sock_read_timeout_requires_duration);
    RUN_TEST(test_tc_sock_write_timeout_requires_duration);
    RUN_TEST(test_tc_accept_timeout_requires_duration);
    RUN_TEST(test_tc_timeout_optional_of_another_type);
    RUN_TEST(test_typecheck_sock_port_arity);
    RUN_TEST(test_typecheck_sock_port_requires_socket);
    RUN_TEST(test_typecheck_sock_peer);
    RUN_TEST(test_tc_socket_move_use_after_spawn_rejected);
    RUN_TEST(test_tc_socket_spawn_alias_rejected);
    RUN_TEST(test_tc_socket_spawn_owned_origins_ok);
    RUN_TEST(test_tc_listen_shared);
    RUN_TEST(test_tc_listen_host);
    RUN_TEST(test_tc_socket_spawn_loop_double_move_rejected);
    RUN_TEST(test_tc_socket_move_pass_twice_same_spawn_rejected);
    RUN_TEST(test_tc_file_move_use_after_spawn_rejected);
    RUN_TEST(test_tc_socket_move_rebind_then_use_ok);
    RUN_TEST(test_tc_socket_move_rebind_conditional_no_revive_rejected);
    RUN_TEST(test_tc_socket_move_rebind_match_arm_no_revive_rejected);
    RUN_TEST(test_tc_socket_move_defer_reads_after_later_move_rejected);
    RUN_TEST(test_tc_socket_move_defer_reads_unmoved_name_ok);
    RUN_TEST(test_tc_socket_move_defer_reads_listener_while_accepted_moved_ok);
    RUN_TEST(test_tc_socket_move_field_arg_rejected);
    RUN_TEST(test_tc_socket_move_index_arg_rejected);
    RUN_TEST(test_tc_socket_move_call_result_arg_rejected);
    RUN_TEST(test_tc_file_move_field_arg_rejected);
    RUN_TEST(test_tc_file_move_index_arg_rejected);
    RUN_TEST(test_tc_file_move_call_result_arg_rejected);
    RUN_TEST(test_tc_socket_move_kwarg_field_arg_rejected);
    RUN_TEST(test_tc_socket_move_kwarg_pass_twice_rejected);
    RUN_TEST(test_tc_socket_move_kwarg_reordered_resolves_ok);
    RUN_TEST(test_tc_file_move_kwarg_field_arg_rejected);
    RUN_TEST(test_tc_with_isolate_non_literal);
    RUN_TEST(test_tc_bytes_mixing_and_unshipped_ops_rejected);
    RUN_TEST(test_tc_bytes_local_name_usable);
    RUN_TEST(test_tc_bytes_literal_decode_is_plain_str);
    RUN_TEST(test_tc_bytes_io_twins_typed_ok);
    RUN_TEST(test_tc_tls_timeout_every_spelling_ok);
    RUN_TEST(test_tc_tls_user_shadow_beside_real_ok);
    RUN_TEST(test_tc_sync_call_moving_handle_param);
    RUN_TEST(test_tc_print_errunion_rejected);
    RUN_TEST(test_tc_spawn_borrow_refusals);
    RUN_TEST(test_tc_open_mode_and_perm);
    RUN_TEST(test_tc_native_file_first);
    return UNITY_END();
}
