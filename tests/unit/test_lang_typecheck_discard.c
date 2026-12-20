/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_discard.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * a fallible result thrown away as a bare statement is refused, and
 * `_ = e` is the explicit discard (gitea #1453).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/discard.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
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

/* Every block context and every expression shape of a bare fallible
 * statement is refused, each with the hint naming the three ways out. */
void
test_tc_silentdrop_rejected(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"silentdrop_task_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_if_arm_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_elif_arm_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_else_arm_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_while_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_for_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_method_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_match_arm_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_defer_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_errdefer_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_domain_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_select_arm_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_with_file_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_generator_body_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_fallible_task_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_value_union_rejected",
         "throws away its result (int ! ConfErr)"},
        {"silentdrop_method_call_rejected",
         "throws away its result (int ! ConfErr)"},
        {"silentdrop_await_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_generator_call_rejected",
         "throws away its result (List[int] ! ConfErr)"},
        {"silentdrop_conditional_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_comprehension_rejected",
         "throws away its result (List[None ! ConfErr])"},
        {"silentdrop_lambda_call_rejected",
         "throws away its result (None ! ConfErr)"},
        {"silentdrop_builtin_rejected",
         "throws away its result (Socket ! IoError)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "silentdrop_task_body_rejected",
                          "use `!` to propagate it, `match` to handle it, "
                          "or `_ = ...` to discard it"));
}

/* A fallible spawn whose handle nothing reads drops its `fail` on both
 * backends: refused as a bare statement and as a name never read, in every
 * block context (gitea #1456). `_ = spawn ...` and any read pass. */
void
test_tc_spawn_handle_read(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"spawnfail_task_body_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_task_body_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_if_arm_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_if_arm_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_while_body_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_while_body_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_for_body_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_for_body_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_method_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_method_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_match_arm_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_match_arm_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_select_arm_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_select_arm_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_isolate_true_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_isolate_true_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_isolate_false_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_isolate_false_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_nested_domain_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_nested_domain_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_with_file_bare_rejected",
         "this spawn throws away its task's result (None ! ConfErr)"},
        {"spawnfail_with_file_unread_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_meta_read_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_bare_handle_rejected",
         "this statement throws away a fallible task's handle"},
        {"spawnfail_pin_typed_fail_unawaited_rejected",
         "is never read, so any failure in the task is thrown away"},
        {"spawnfail_pin_match_await_fail_arm_rejected",
         "this spawn throws away its task's result (int ! MyErr)"},
        {"spawnfail_pin_match_await_tryprop_arm_rejected",
         "this spawn throws away its task's result (int ! MyErr)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "spawnfail_task_body_bare_rejected",
                          "or write `_ = spawn ...` to discard it"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "spawnfail_ok"));
}

/* `_` is the discard: `_ = e` drops a value or a failure, any type,
 * repeated; it binds nothing, so it cannot be read, annotated, made `mut`
 * or updated, and it fills no parallel-for slot. */
void
test_tc_discard(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "discard_ok"));
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"discard_read_rejected", "'_' is the discard: it binds nothing"},
        {"discard_annotated_rejected",
         "so it takes no annotation and no 'mut'"},
        {"discard_mut_rejected", "so it takes no annotation and no 'mut'"},
        {"silentdrop_setitem_rejected",
         "this element store calls a __setitem__ that can fail (None ! "
         "ConfErr)"},
        {"discard_parallel_tail_rejected",
         "a parallel for body must end in a value expression"},
        {"discard_augmented_rejected",
         "an augmented assignment to it has nothing to update"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* `_ = e` parses as the expression statement `e` with `flag` set
 * (velo_ast_assign_to_discard); in first position it is not taken for a
 * docstring. A parallel for result cannot be discarded. */
void
test_parse_discard(void)
{
    char *src = velo_case("typecheck", "discard_parses_as_flagged_statement");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    const velo_ast_node_t *task = NULL;
    for (size_t i = 0; i < prog->items.count; i++) {
        if (prog->items.items[i]->kind == VELO_AST_TASK_DECL) {
            task = prog->items.items[i];
        }
    }
    TEST_ASSERT_NOT_NULL(task);
    TEST_ASSERT_NULL(task->doc);
    const velo_ast_node_t *st = task->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_EXPR_STMT, st->kind);
    TEST_ASSERT_TRUE(st->flag);
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, st->a->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);

    src = velo_case("typecheck", "discard_parallel_for_rejected");
    TEST_ASSERT_NOT_NULL(src);
    velo_parse_diag_t diag = {0};
    prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, &diag));
    TEST_ASSERT_NULL(prog);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.error_msg, "a parallel for result cannot be discarded"),
        diag.error_msg);
    velo_token_list_destroy(&toks);
    free(src);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_silentdrop_rejected);
    RUN_TEST(test_tc_discard);
    RUN_TEST(test_tc_spawn_handle_read);
    RUN_TEST(test_parse_discard);
    return UNITY_END();
}
