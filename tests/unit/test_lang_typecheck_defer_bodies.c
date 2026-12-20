/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_defer_bodies.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * defer bodies, exit/cancel/fault edges and cooperative-wait refusals.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/defer_bodies.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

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

/* gitea #740: the defer-nesting rule is the checker's alone -- hand-written
 * and macro-spliced follow it: a defer at a defer body's own top level is
 * refused, one in a nested block is legal, an errdefer can never fire there. */
void
test_typecheck_defer_in_defer_rule(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_types_msg("typecheck", "defer_in_defer_top_level",
                          "'defer' inside a defer body is not supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_types_msg("typecheck", "defer_in_defer_after_nested_block",
                          "'defer' inside a defer body is not supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "defer_in_defer_nested_block_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_types_msg("typecheck", "errdefer_in_defer_body",
                          "'errdefer' inside a defer body can never run"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_types_msg("typecheck", "errdefer_in_errdefer_body",
                          "'errdefer' inside a defer body can never run"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_loaded_msg("typecheck", "macro_item_reified_defer_in_defer",
                           "'defer' inside a defer body is not supported"));
}

void
test_tc_defer_pins_the_type_of_a_local_it_reads(void)
{
    /* gitea #690: a defer body is compiled at the type its locals have where
     * it is DECLARED; a later retype would make a cancel / unwind run it over
     * the new type's bits. Refused, naming the local and the defer's line. */
    static const char *const rejected[] = {
        "defer_retype_rejected",
        "errdefer_retype_rejected",
        "defer_retype_in_block_rejected",
        "defer_retype_in_loop_rejected",
        "defer_retype_in_domain_rejected",
        "defer_declared_in_loop_retype_rejected",
        "defer_retype_by_loop_var_rejected",
        "defer_retype_by_pair_loop_rejected",
        "defer_retype_by_match_capture_rejected",
        "defer_retype_by_redeclaration_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i],
                              "cannot retype 'x' from int to "));
    }
    /* The negative half: a retype BEFORE the declaration, an annotated
     * local, a local the defer does not read, and a same-type write. */
    static const char *const accepted[] = {
        "defer_retype_before_ok",         "defer_annotated_float_ok",
        "defer_unread_retype_ok",         "defer_same_type_reassign_ok",
        "defer_in_block_retype_after_ok", "defer_in_loop_retype_after_ok",
        "defer_retype_before_in_loop_ok", "defer_own_local_reuse_ok",
    };
    /* The message names the defer's line (line 5 of the case). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "defer_retype_rejected",
                          "the defer at line 5 reads it and was checked as "
                          "int"));
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", accepted[i]));
    }
}

void
test_tc_defer_body_cannot_retype_an_outer_local(void)
{
    /* gitea #695: a defer body runs at scope exit, after the code that
     * follows it, so a retype of an OUTER local inside it would leak its new
     * type into that code. Refused, naming the local and the defer's line. */
    static const char *const rejected[] = {
        "defer_body_retypes_outer_rejected",
        "errdefer_body_retypes_outer_rejected",
        "defer_body_retypes_outer_by_loop_var_rejected",
        "defer_body_retypes_outer_by_pair_loop_rejected",
        "defer_body_retypes_outer_by_match_capture_rejected",
        "defer_body_retypes_outer_by_redeclaration_rejected",
        "defer_body_retypes_outer_in_block_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i],
                              "cannot retype 'x' from int to "));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "defer_body_retypes_outer_rejected",
            "inside the defer at line 6 (it runs at scope exit; later code "
            "still sees int): use a new name"));
    static const char *const accepted[] = {
        "defer_body_same_type_write_ok",
        "defer_body_own_local_free_ok",
        "errdefer_body_same_type_and_own_local_ok",
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", accepted[i]));
    }
}

void
test_tc_defer_body_local_is_not_readable_after_the_defer(void)
{
    /* gitea #697: a local first bound inside a defer body is the body's own;
     * the code after the defer runs before it, so reading it there was a
     * VM fault / native divergence. */
    static const char *const rejected[] = {
        "defer_body_local_read_after_rejected",
        "errdefer_body_local_read_after_rejected",
        "defer_body_local_read_after_nested_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_NAME,
            tc_case_types_msg("typecheck", rejected[i], "unbound name 'z'"));
    }
    static const char *const accepted[] = {
        "defer_body_local_read_inside_ok",
        "defer_body_local_rebound_after_ok",
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", accepted[i]));
    }
}

void
test_tc_defer_body_assignment_does_not_define_outer_local(void)
{
    /* gitea #700: the defer body runs at scope exit, after the code that
     * follows it, so its assignment of a declared-unset outer local must not
     * make that local definitely assigned for the following code. */
    static const char *const rejected[] = {
        "defer_assigns_unset_outer_read_after_rejected",
        "errdefer_assigns_unset_outer_read_after_rejected",
        "defer_assigns_unset_outer_read_after_nested_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i],
                              "'x' may be used before it is assigned"));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "defer_assigns_outer_assigned_before_ok"));
}

void
test_tc_defer_body_alias_in_inner_block_still_blocks_spawn(void)
{
    /* gitea #724 review: owns_handle merges conservatively across the defer
     * body; a plain restore admitted a spawn move of an aliased handle. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck",
            "defer_aliasing_handle_in_inner_block_spawn_after_rejected",
            "'f' may share its File with another name"));
    /* gitea #743 S1: the body's re-proof of ownership does not reach the
     * code after the defer (owns_handle's defer_exit rule is AND: planted as
     * `keep`, the spawn is accepted and only the defer re-check objects). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "defer_rebinding_alias_to_owner_spawn_after_rejected",
                          "'f' may share its File with another name"));
}

/* gitea #758 (#743 S4, DEC-743-2): a defer body runs on EVERY exit edge that
 * leaves its block after it is armed, so its moved-handle re-check reads the
 * join of the states at all of them (the exit accumulator, flow_exit), not
 * the fall-through alone. PLANTS: drop the flow_exit call at an edge (return,
 * fail, `!`, break/continue) -> its rows below are accepted; let a `return`
 * run an errdefer -> errdefer_move_return_edge_ok is refused; let a jump run
 * a defer outside its target loop (`>=` in flow_exit_runs) ->
 * defer_break_inside_block_ok is refused; let a jump run an errdefer ->
 * errdefer_move_break_edge_ok is refused. */
static void
test_tc_defer_exit_accumulator(void)
{
    static const char *const rejected[] = {
        "defer_move_return_edge_rejected",
        "defer_move_break_edge_rejected",
        "errdefer_move_fail_edge_rejected",
        /* the early return leaves BEFORE the revive the fall-through sees */
        "defer_move_revive_before_return_rejected",
        "defer_move_fallthrough_rejected",
        "defer_move_labelled_break_rejected",
        "defer_move_continue_edge_rejected",
        "defer_move_tryprop_rejected",
        "errdefer_move_tryprop_rejected",
        "defer_move_nested_block_return_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r],
                              "'g' was moved into a spawned task at line"),
            rejected[r]);
    }
    static const char *const accepted[] = {
        /* an exit before the defer is declared never runs it */
        "defer_exit_before_arming_ok",
        "errdefer_move_return_edge_ok",
        /* #758's move-revive-exit row, revived before the Domain's join
         * since #799 (its old shape is defer_move_cancel_scope_join_rejected)
         */
        "defer_move_revived_in_domain_ok",
        "defer_tryprop_before_move_ok",
        "defer_break_inside_block_ok",
        "errdefer_move_break_edge_ok",
    };
    for (size_t a = 0; a < sizeof accepted / sizeof accepted[0]; a++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[a]), accepted[a]);
    }
}

/* gitea #799: a CANCEL observed at a park runs every armed defer and
 * errdefer its chain still owes (README, "A cancelled task runs its
 * cleanup"), so each park position is an exit edge for the moved-handle
 * re-check: a move revived only AFTER a park still runs the defer on the
 * moved handle when the task is cancelled there. One row per park kind of
 * the shared cancel plan (cancel_plan.h), each naming the park that
 * refuses it. PLANTS (each goes red): drop one flow_park site (the call
 * wrapper, the await, sleep, select, the Domain join, a loop's head, a
 * loop's pass end, a loop's head on a later pass, flow_exit's escape
 * joins); make TC_EXIT_CANCEL run no
 * errdefer; skip the plan's chain test (cancel_chain_runs answers true) --
 * that one turns test_tc_defer_exit_accumulator's
 * errdefer_move_return_edge_ok red (the errdefer is armed inside the Domain
 * its return joins, so the escape-join chain never runs it). */
static void
test_tc_defer_cancel_edge(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rejected[] = {
        {"defer_move_cancel_scope_join_rejected", "a cancel at the scope-join"},
        {"defer_move_cancel_sleep_rejected", "a cancel at the sleep"},
        {"defer_move_cancel_await_rejected", "a cancel at the await"},
        {"defer_move_cancel_select_rejected", "a cancel at the select"},
        {"defer_move_cancel_recv_rejected", "a cancel at the parking-call"},
        {"defer_move_cancel_bounded_send_rejected",
         "a cancel at the parking-call"},
        {"defer_move_cancel_call_rejected", "a cancel at the call"},
        {"defer_move_cancel_chan_for_rejected", "a cancel at the chan-for"},
        {"defer_move_cancel_chan_for_back_edge_rejected",
         "a cancel at the chan-for"},
        {"defer_move_cancel_coop_yield_rejected", "a cancel at the coop-yield"},
        {"defer_move_cancel_file_io_rejected", "a cancel at the parking-call"},
        {"defer_move_cancel_file_for_rejected", "a cancel at the file-io"},
        /* No pipe() latch: a File read is no cancel position, so only the
         * fault rule refuses it (not "a cancel at the"). */
        {"defer_move_cancel_file_io_nolatch", "a fault on line"},
        /* A stdin read beside a spawn is under the latch (gitea #1297). */
        {"defer_move_cancel_stdin_read_latched",
         "a cancel at the parking-call on line 14"},
        {"errdefer_move_cancel_sleep_rejected",
         "a cancel at the sleep on line 13 runs this errdefer"},
        {"errdefer_move_cancel_scope_join_rejected",
         "a cancel at the scope-join on line 22 runs this errdefer"},
        {"errdefer_move_cancel_escape_join_rejected",
         "a cancel at the escape-join on line 14 runs this errdefer"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].msg),
            rejected[r].name);
    }
    static const char *const accepted[] = {
        "defer_move_revived_in_domain_ok",
        "defer_cancel_handle_not_moved_ok",
        "defer_move_cancel_armed_after_ok",
        "defer_cancel_child_closes_own_handle_ok",
    };
    for (size_t a = 0; a < sizeof accepted / sizeof accepted[0]; a++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[a]), accepted[a]);
    }
}

/* gitea #806: the moved-handle re-check resolves a read by BINDING, not
 * spelling -- a name the defer body binds itself (lambda parameter,
 * comprehension variable) is not the moved outer handle;
 * a read of the outer name beside the shadow is still refused. Both the
 * ordinary-exit walker and the cancel edge share flow_defer_moved_read. */
static void
test_tc_defer_moved_shadow(void)
{
    static const char *const accepted[] = {
        "defer_shadow_lambda_param_ok",
        "defer_shadow_lambda_param_park_ok",
        "defer_shadow_comprehension_var_ok",
    };
    for (size_t a = 0; a < sizeof accepted / sizeof accepted[0]; a++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[a]), accepted[a]);
    }
    static const char *const rejected[] = {
        "defer_shadow_then_outer_read_rejected",
        "defer_shadow_then_outer_read_park_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r],
                              "'g' was moved into a spawned task at line"),
            rejected[r]);
    }
}

/* Every WAIT kind in a defer body is a compile error, directly or through a
 * call (a task, a method, an operator dunder, protocol dispatch, a function
 * value, a lambda — recursion included); the message names the wait and the
 * chain. One checker, so both backends reject the same programs. */
static void
test_tc_defer_body_cannot_wait(void)
{
    static const struct {
        const char *name;
        const char *want;
        int line;
    } rows[] = {
        {"defer_wait_sleep",
         "a defer body cannot wait (sleep); defers must "
         "not suspend",
         6},
        {"defer_wait_errdefer_sleep", "cannot wait (sleep)", 9},
        {"defer_wait_await", "cannot wait (await)", 11},
        {"defer_wait_select", "cannot wait (select)", 12},
        {"defer_wait_spawn_domain", "cannot wait (with Domain)", 9},
        {"defer_wait_spawn", "cannot wait (spawn)", 10},
        {"defer_wait_complex_extern", "cannot wait (slow_c)", 8},
        {"defer_wait_cancel", "cannot wait (cancel)", 12},
        {"defer_wait_coop_loop", "cannot wait (a coop loop)", 6},
        {"defer_wait_recv", "cannot wait (recv)", 7},
        {"defer_wait_for_over_channel", "cannot wait (for over a channel)", 8},
        {"defer_wait_bounded_send", "cannot wait (send on a bounded channel)",
         6},
        {"defer_wait_accept", "cannot wait (accept)", 6},
        {"defer_wait_sock_recv", "cannot wait (sock_recv)", 7},
        {"defer_wait_sock_write", "cannot wait (sock_write)", 6},
        {"defer_wait_connect", "cannot wait (connect)", 5},
        {"defer_wait_tls_read", "cannot wait (read_tls)", 8},
        {"defer_wait_transitive",
         "cannot wait (recv via 'flush' -> 'drain'); defers must not suspend",
         16},
        {"defer_wait_recursive", "cannot wait (sleep via 'tick')", 12},
        {"defer_wait_method", "cannot wait (sleep via 'P.slow')", 14},
        {"defer_wait_eq_dunder", "cannot wait (sleep via 'P.__eq__')", 15},
        {"defer_wait_protocol", "cannot wait (sleep via 'Slow.handle')", 26},
        /* A function value's TYPE answers (its inferred `parks`). */
        {"defer_wait_func_value",
         "cannot wait (calls 'f', a function value that parks)", 11},
        {"defer_wait_lambda",
         "cannot wait (calls 'g', a function value that parks)", 11},
        {"defer_wait_in_method_nested", "cannot wait (sleep)", 12},
        {"defer_wait_ctor_field_default",
         "cannot wait (sleep via 'P' -> 'slow')", 14},
        {"defer_wait_generic_transitive",
         "cannot wait (sleep via 'use[int]' -> 'waiter')", 15},
        /* The elision keeps the fixed tail inside the 160-byte message. */
        {"defer_wait_long_chain", " -> ...); defers must not suspend", 23},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, rows[i].want, rows[i].line),
            rows[i].name);
    }
}

/* The NEGATIVE half: file I/O in a defer (DEC-DC-1's carve-out), a pure
 * computation, a wait-free call chain (recursion included), an unbounded
 * send, wait-free function values and lambdas, a synchronous TLS close (the
 * #154 motivating defer) — and waits OUTSIDE the defer body — all stay legal.
 * A rule that rejected every call in a defer would fail here. */
static void
test_tc_defer_body_nowait_ok(void)
{
    static const char *const ok[] = {
        "defer_nowait_file_io_ok",
        "defer_nowait_calls_ok",
        "defer_nowait_tls_close_ok",
        "defer_nowait_protocol_unrelated_ok",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_defer_wait_case(ok[i], NULL, 0), ok[i]);
    }
}

/* gitea #411: a generator body cannot suspend THROUGH A CALL either — the
 * defer rule's transitive walk, run over each generator body. Every row was
 * accepted before the fix (the VM faulted at run time; `_call_bind`,
 * `_call_stmt` and `_bounded_send` ABORTED the C emitter). The message names
 * the wait and the chain; a transitive one lands on the CALL in the body.
 * (tc_defer_wait_case is the shared wait-rule harness: it checks any case's
 * message and line, not only a defer's.) */
static void
test_tc_generator_body_cannot_wait(void)
{
    static const struct {
        const char *name;
        const char *want;
        int line;
    } rows[] = {
        {"gen_wait_call_bind",
         "a generator body cannot suspend (sleep via 'helper') \xe2\x80\x94 "
         "it is driven by its consumer",
         9},
        {"gen_wait_call_stmt", "cannot suspend (sleep via 'helper')", 9},
        {"gen_wait_chain_nested", "cannot suspend (sleep via 'mid' -> 'leaf')",
         16},
        {"gen_wait_recv_helper", "cannot suspend (recv via 'helper')", 9},
        {"gen_wait_domain_helper", "cannot suspend (with Domain via 'helper')",
         14},
        {"gen_wait_method", "cannot suspend (sleep via 'P.slow')", 12},
        {"gen_wait_generator_method", "cannot suspend (sleep via 'P.slow')",
         12},
        {"gen_wait_func_value",
         "cannot suspend (calls 'f', a function value that parks)", 10},
        {"gen_wait_for_over_channel", "cannot suspend (for over a channel)", 4},
        {"gen_wait_bounded_send", "cannot suspend (send on a bounded channel)",
         4},
        {"gen_wait_generic", "cannot suspend (sleep via 'helper')", 9},
        {"gen_wait_tls", "cannot suspend (accept_tls via 'wrap')", 11},
        {"gen_wait_generic_method",
         "cannot suspend (sleep via 'Box[int].slow')", 12},
        {"gen_reply_helper", "cannot reply() (reply via 'rep')", 9},
        /* gitea #1972: every write parks, timed or not. */
        {"gen_wait_sock_write",
         "a generator body cannot suspend (sock_write) \xe2\x80\x94 it is "
         "driven by its consumer",
         10},
        {"gen_wait_sock_write_helper",
         "cannot suspend (sock_write_bytes via 'put')", 10},
        {"gen_reply_helper_two_deep",
         "cannot reply() (reply via 'mid' -> 'leaf')", 13},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, rows[i].want, rows[i].line),
            rows[i].name);
    }
    /* The NEGATIVE half: wait-free calls, a nested generator, an unbounded
     * send, wait-free function values — and a sleeping helper called
     * OUTSIDE the generator. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("gen_nowait_calls_ok", NULL, 0));
    /* gitea #718: a replying helper no generator calls is fine. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("gen_reply_helper_uncalled_ok", NULL, 0));
}

/* gitea #472: `__str__`/`__eq__`/`__hash__` cannot suspend, directly or
 * through a call — the generator rule's walk over each no-wait dunder's body
 * (tc_check_dunder_waits). The VM faulted at run time and the C backend
 * emitted uncompilable C; now both reject the program. */
static void
test_tc_nowait_dunder_cannot_wait(void)
{
    static const struct {
        const char *name;
        const char *want;
        int line;
    } rows[] = {
        {"dunder_wait_str_sleep",
         "'__str__' cannot suspend (sleep) \xe2\x80\x94 it runs where "
         "nothing can resume it",
         8},
        {"dunder_wait_eq_via_method",
         "'__eq__' cannot suspend (sleep via 'P.slow')", 13},
        {"dunder_wait_hash_via_task",
         "'__hash__' cannot suspend (recv via 'helper')", 13},
        {"dunder_wait_str_coop", "'__str__' cannot suspend (a coop loop)", 9},
        /* gitea #1972: a write parks even with `timeout=0`. */
        {"dunder_wait_str_sock_write",
         "'__str__' cannot suspend (sock_write) \xe2\x80\x94 it runs where "
         "nothing can resume it",
         8},
        /* A realistic hop name keeps its place in the message (review: a
         * long tail once left the chain no room at all). */
        {"dunder_wait_eq_long_hop",
         "'__eq__' cannot suspend (sleep via 'Point.compute_slowly')", 13},
        /* gitea #427: an enum method is synchronous, transitively. */
        {"enum_method_wait_via_task",
         "enum method 'code' cannot suspend (sleep via 'helper')", 13},
        {"enum_method_wait_via_method",
         "enum method 'code' cannot suspend (sleep via 'S.slow')", 17},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, rows[i].want, rows[i].line),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("dunder_nowait_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("enum_method_calls_waitfree_ok", NULL, 0));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_defer_body_cannot_retype_an_outer_local);
    RUN_TEST(test_tc_defer_body_local_is_not_readable_after_the_defer);
    RUN_TEST(test_tc_defer_body_assignment_does_not_define_outer_local);
    RUN_TEST(test_tc_defer_body_alias_in_inner_block_still_blocks_spawn);
    RUN_TEST(test_typecheck_defer_in_defer_rule);
    RUN_TEST(test_tc_defer_exit_accumulator);
    RUN_TEST(test_tc_defer_cancel_edge);
    RUN_TEST(test_tc_defer_moved_shadow);
    RUN_TEST(test_tc_defer_body_cannot_wait);
    RUN_TEST(test_tc_defer_body_nowait_ok);
    RUN_TEST(test_tc_defer_pins_the_type_of_a_local_it_reads);
    RUN_TEST(test_tc_generator_body_cannot_wait);
    RUN_TEST(test_tc_nowait_dunder_cannot_wait);
    return UNITY_END();
}
