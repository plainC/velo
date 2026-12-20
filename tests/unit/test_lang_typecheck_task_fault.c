/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_task_fault.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * `await h ! TaskFault`, a child's fault as a value (gitea #1318).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/task_fault.velo, the shared helpers in
 * lang_typecheck_harness.c. Every case loads (the prelude declares
 * TaskFault).
 */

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

/* The view's type: `T ! TaskFault`, `T ! E | TaskFault`, through a list. */
void
test_tc_task_fault_view_types(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "task_fault_view_types_ok"));
}

/* `!` on the view propagates the TaskFault half. */
void
test_tc_task_fault_propagates(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "task_fault_propagates_ok"));
}

/* Only a contained future (spawned into Domain(isolate=True)) takes the view,
 * and a join with a plain future is not contained. */
void
test_tc_task_fault_needs_isolate(void)
{
    const char *want = "`await h ! TaskFault` needs h spawned into "
                       "`Domain(isolate=True)`";
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "task_fault_plain_domain_refused",
                                             want));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "task_fault_mixed_futures_refused",
                                             want));
}

/* A module's own TaskFault shadows the prelude's: the view says so. */
void
test_tc_task_fault_shadowed(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "task_fault_shadowed_refused",
                           "'TaskFault' here names a declaration other than "
                           "the prelude's"));
}

/* The view's result is the union, not the child's plain result. */
void
test_tc_task_fault_union_not_plain(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "task_fault_unhandled_match_refused",
                           "cannot assign int ! TaskFault to 'r' of type int"));
}

/* A `mut` slot may take a plain Domain's future (an append, an index or dict
 * store, a loop's rebind), and a plain future rebound on a loop's back edge
 * reaches the await at its head: none of them is contained. */
void
test_tc_task_fault_no_forged_containment(void)
{
    static const char *const cases[] = {
        "task_fault_mut_append_refused",
        "task_fault_mut_index_store_refused",
        "task_fault_mut_dict_store_refused",
        "task_fault_mut_loop_rebind_refused",
        "task_fault_loop_rebind_refused",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", cases[i],
                               "`await h ! TaskFault` needs h spawned into "
                               "`Domain(isolate=True)`"),
            cases[i]);
    }
}

/* `case r = await h ! TaskFault:` binds the widened union, and only over a
 * contained future. */
void
test_tc_task_fault_select_arm(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "task_fault_select_types_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "task_fault_select_plain_refused",
                           "`await h ! TaskFault` needs h spawned into "
                           "`Domain(isolate=True)`"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_task_fault_view_types);
    RUN_TEST(test_tc_task_fault_propagates);
    RUN_TEST(test_tc_task_fault_needs_isolate);
    RUN_TEST(test_tc_task_fault_shadowed);
    RUN_TEST(test_tc_task_fault_union_not_plain);
    RUN_TEST(test_tc_task_fault_no_forged_containment);
    RUN_TEST(test_tc_task_fault_select_arm);
    return UNITY_END();
}
