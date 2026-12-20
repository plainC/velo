/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_stored_results.c
 * @brief `T ! E` as a value type (gitea #13 S2, DEC-TEST-30): a List element,
 * a Dict value, a field and a parameter hold a stored result; a `return` of
 * an error, an error outside the set and a fallible function type are
 * refused; a generic fallible task instantiated with an ok half that can hold
 * one of its errors is refused at the call.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/stored_results.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/types.h"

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

void
test_tc_stored_results(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "stored_results_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "stored_result_return_error_rejected",
            "returning the error Sr30Down from a task or method declared "
            "to return int ! Sr30Down: it fails with "
            "`fail`, not `return`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "stored_result_foreign_error_rejected",
                          "element 0 of this literal is Sr30Gone, which is "
                          "not an int ! Sr30Down"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "stored_result_ambiguous_ok_rejected",
                          "the ok half Sr30Named can hold the error "
                          "'Sr30Down', so a result could not tell them "
                          "apart"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "stored_result_vararg_rejected",
                          "a variadic '*args' element cannot be fallible"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "stored_result_generic_field_ok_half_rejected",
                          "a field's error union cannot have the type "
                          "parameter 'T' as its ok half yet"));
}

/* `first[T](...) -> T ! E` bound at T = E (or a sum naming E) is refused at
 * the call or spawn that binds it, naming the instantiation (gitea #1284). */
void
test_tc_generic_fallible_ok_half_holds_error(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generic_fallible_ok_half_error_rejected",
                          "generic task 'first' cannot be instantiated with "
                          "the ok half Sr30Down: it can hold the error "
                          "'Sr30Down', so a result could not tell them "
                          "apart"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_fallible_ok_half_sum_rejected",
                          "generic task 'first' cannot be instantiated with "
                          "the ok half Sr30State: it can hold the error "
                          "'Sr30Gone'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generic_fallible_spawn_ok_half_rejected",
                          "generic task 'first' cannot be instantiated with "
                          "the ok half Sr30Down"));
}

/* A type parameter bound to an error union, through a list element or a bare
 * stored result, is refused at the call naming it; a parameter left unbound
 * by a mismatched error set is named, never `any` (gitea #1629). */
void
test_tc_generic_tparam_errunion(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_tparam_errunion_rejected",
                          "generic task 'count' cannot be instantiated with "
                          "'T' = int ! Sr30Down: a type parameter cannot hold "
                          "an error union"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_tparam_errunion_bare_rejected",
                          "generic task 'ident' cannot be instantiated with "
                          "'T' = int ! Sr30Down: a type parameter cannot hold "
                          "an error union"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_unbound_tparam_named",
                          "argument 'r' of 'show' expects T ! Sr30Down, got "
                          "int ! Sr30Gone"));
}

/* The `*args` / `**kwargs` element diagnostics name a type parameter left
 * unbound, never `any`, and a bound one by its binding (gitea #1643). */
void
test_tc_generic_unbound_tparam_named_variadic(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_unbound_tparam_named_args",
                          "*args element expects List[T], got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_unbound_tparam_named_kwargs",
                          "**kwargs value expects List[T], got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_bound_tparam_args_mismatch",
                          "*args element expects List[int], got List[str]"));
}

/* A function type's return is not fallible yet (its call ABI carries no
 * latch): a parse error naming it. */
void
test_tc_stored_result_fallible_fn_type(void)
{
    char *src =
        velo_case("typecheck", "stored_result_fallible_fn_type_rejected");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t pd = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, &pd));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(pd.error_msg, "a function type cannot be fallible"),
        pd.error_msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_stored_results);
    RUN_TEST(test_tc_generic_fallible_ok_half_holds_error);
    RUN_TEST(test_tc_generic_tparam_errunion);
    RUN_TEST(test_tc_generic_unbound_tparam_named_variadic);
    RUN_TEST(test_tc_stored_result_fallible_fn_type);
    return UNITY_END();
}
