/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_defer_faults.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the FAULT edge of the defer moved-handle check.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/defer_faults.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>

#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* DEC-99-3: a built-in FAULT runs every armed defer and errdefer its chain
 * still owes, so each statement between a `spawn` move and the revive (the
 * revive included: its value is evaluated first) that MAY fault (the shared
 * rule, velo_lang_fault_stmt_may_fault) is an exit edge for the moved-handle
 * re-check, and so is an exit whose edge runs a defer body or a generator's
 * close (velo_lang_exit_plan_runs_code). PLANTS (each goes red): drop the
 * flow_fault_at call in check_stmt; make fault_check_decl's chain test
 * answer false; make velo_lang_fault_stmt_may_fault answer false for a
 * shape it refuses (a CALL, a `//`, an `elif` / `return` value, a `stdin()`
 * revive); make velo_lang_exit_plan_runs_code answer false -> the
 * break-defer / gen-close rows are accepted; make
 * velo_lang_fault_stmt_may_fault always true -> the accepted row here and
 * the restored rows of test_lang_typecheck_defer_bodies.c's
 * test_tc_defer_exit_accumulator / _cancel_edge are refused. */
void
test_tc_defer_fault_edge(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rejected[] = {
        {"defer_move_fault_rejected",
         "'g' was moved into a spawned task at line 17; a fault on line 18 "
         "would run this defer on it (do not read a spawn-moved handle in a "
         "defer)"},
        /* `stdin()` allocates: the revive itself may fault */
        {"defer_move_fault_at_revive_rejected",
         "a fault on line 16 would run this defer"},
        /* a call into a task may fault; it is still no cancel park */
        {"defer_move_fault_at_call_rejected",
         "a fault on line 20 would run this defer"},
        {"defer_move_fault_at_div_rejected",
         "a fault on line 16 would run this defer"},
        {"defer_move_fault_at_elif_rejected",
         "a fault on line 18 would run this defer"},
        {"errdefer_move_fault_at_return_value_rejected",
         "a fault on line 20 would run this errdefer"},
        {"defer_move_fault_at_break_defer_rejected",
         "a fault on line 19 would run this defer"},
        {"defer_move_fault_at_gen_close_rejected",
         "a fault on line 23 would run this defer"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].msg),
            rejected[r].name);
    }
    /* scalar bindings and arithmetic, name / comparison heads, `pass`, a
     * handle-name revive: nothing in the window can fault */
    const char *window_ok = "defer_move_scalar_window_ok";
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, tc_case_types("typecheck", window_ok), window_ok);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_defer_fault_edge);
    return UNITY_END();
}
