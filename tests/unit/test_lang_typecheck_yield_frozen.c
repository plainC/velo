/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_yield_frozen.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * what a generator's immutable local owns reaches its consumer frozen (door
 * D10, gitea #1338).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/yield_frozen.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>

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

/* The consumer runs while the generator is suspended still holding what it
 * yielded: when a `yield` may share an object an immutable local of the
 * generator owns, every element of a call of it is frozen, however the
 * result is consumed (a lazy pull, a comprehension, the collected list, a
 * value handed on). A generator owning nothing it yields is unaffected. */
static void
test_tc_yield_frozen(void)
{
#define SHARES(g, l)                                                           \
    "it shares a value '" g "' yields (line " #l "); mutate it in '" g         \
    "' before the yield, or "
#define HOLDS(g, l)                                                            \
    "it holds a value '" g "' yields (line " #l "); mutate it in '" g          \
    "' before the yield, or "
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"yield_frozen_alias_rejected",
         "cannot mutate 'm': " SHARES("gen", 10) "bind a `.copy()`"},
        {"yield_frozen_mut_self_rejected",
         "cannot call `mut self` method 'bump' on 'm': " SHARES(
             "gen", 10) "bind a `.copy()`"},
        {"yield_frozen_member_rejected",
         "cannot mutate 'm': " SHARES("gen", 14) "bind a `.copy()`"},
        {"yield_frozen_fallible_rejected",
         "cannot mutate 'm': " SHARES("gen", 14) "bind a `.copy()`"},
        {"yield_frozen_keyword_rejected",
         "cannot mutate 'm': " SHARES("gen", 10) "bind a `.copy()`"},
        {"yield_frozen_method_rejected",
         "cannot mutate 'm': " SHARES("items", 14) "bind a `.copy()`"},
        {"yield_frozen_iter_rejected",
         "cannot mutate 'm': " SHARES("__iter__", 14) "bind a `.copy()`"},
        {"yield_frozen_delegated_rejected",
         "cannot mutate 'm': " SHARES("outer", 16) "bind a `.copy()`"},
        {"yield_frozen_forward_chain_rejected",
         "cannot mutate 'm': " SHARES("outer", 13) "bind a `.copy()`"},
        {"yield_frozen_comprehension_rejected",
         "cannot pass 'x' to `mut` parameter 'p' of 'poke': " SHARES(
             "gen", 10) "pass a `.copy()`"},
        {"yield_frozen_collected_rejected",
         "cannot mutate a member of 'xs': " HOLDS(
             "gen", 10) "hold a `.deepcopy()` of it"},
        {"yield_frozen_pass_on_rejected",
         "cannot pass argument 1 to `mut` parameter 'xs' of 'grow': " HOLDS(
             "gen", 10) "pass a `.deepcopy()`"},
        {"yield_frozen_stored_rejected",
         "cannot mutate a member of 'zs': " HOLDS(
             "gen", 10) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mixed_cond_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_mixed_join_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_mixed_loop_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_mixed_depth_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_mixed_store_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_default_param_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_default_param_omitted_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_default_param_and_local_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_default_param_join_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_default_param_below_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_default_param_interior_rejected",
         "cannot mutate 'm': " SHARES("gen", 6) "bind a `.copy()`"},
        {"yield_frozen_dict_values_frozen_rejected",
         "cannot mutate 'm': it shares immutable 'd' (line 13); declare "
         "`mut d`, or bind a `.copy()`"},
        {"yield_frozen_mut_below_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 14) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_transitive_rejected",
         "cannot call 'go' on 'b': it mutates below `self`: " HOLDS(
             "gen", 22) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_order_rejected",
         "cannot call 'go' on 'b': it mutates below `self`: " HOLDS(
             "gen", 26) "hold a `.deepcopy()` of it"},
        {"yield_frozen_generic_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_generic_copy_rejected",
         "cannot mutate 'm': " SHARES("dup", 6) "bind a `.copy()`"},
        {"yield_frozen_generic_forward_rejected",
         "cannot mutate 'm': " SHARES("fwd", 11) "bind a `.copy()`"},
        {"yield_frozen_generic_method_rejected",
         "cannot mutate 'm': " SHARES("pairs", 10) "bind a `.copy()`"},
        {"yield_frozen_generic_meta_if_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_generic_macro_rejected",
         "cannot mutate 'm': " SHARES("wrap", 8) "bind a `.copy()`"},
        {"yield_frozen_generic_append_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_generic_iter_attr_rejected",
         "cannot mutate 'm': " SHARES("fwd", 19) "bind a `.copy()`"},
        {"yield_frozen_generic_iter_index_rejected",
         "cannot mutate 'm': " SHARES("fwd", 15) "bind a `.copy()`"},
        {"yield_frozen_generic_default_rejected",
         "cannot mutate 'm': " SHARES("gd", 6) "bind a `.copy()`"},
        {"yield_frozen_mut_below_generic_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 14) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_alias_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_protocol_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 18) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_literal_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_destructure_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_tuple_assign_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_del_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 19) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_member_method_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_borrowing_return_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_borrowing_return_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_generic_index_rejected",
         "cannot mutate 'm': " SHARES("first", 14) "bind a `.copy()`"},
        {"yield_frozen_generic_property_rejected",
         "cannot mutate 'm': " SHARES("first", 15) "bind a `.copy()`"},
        {"yield_frozen_generic_scalar_let_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_generic_condition_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_generic_lambda_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_generic_guard_rejected",
         "cannot mutate 'm': " SHARES("wrap", 2) "bind a `.copy()`"},
        {"yield_frozen_mut_below_alias_arg_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 19) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_container_self_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 6) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_copy_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 6) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_generic_copy_store_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 6) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_fresh_sorted_struct_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 20) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_fresh_values_struct_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 16) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_sorted_param_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 16) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_sorted_local_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 17) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_sorted_const_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 14) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_set_task_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 16) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_set_task_nongeneric_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 15) "hold a `.deepcopy()` of it"},
        {"yield_frozen_mut_below_len_task_rejected",
         "cannot call 'poke' on 'b': it mutates below `self`: " HOLDS(
             "gen", 16) "hold a `.deepcopy()` of it"},
        {"yield_frozen_generic_range_task_rejected",
         "cannot mutate 'm': " SHARES("fwd", 12) "bind a `.copy()`"},
        {"yield_frozen_mixed_depth_message",
         "cannot mutate 'r': it shares immutable parameter 'xs' (line 6); "
         "declare `mut xs: List[P]`, or bind a `.copy()`"},
    };
#undef SHARES
#undef HOLDS
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* Loaded: the case calls the prelude's `enumerate`. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "yield_frozen_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "yield_frozen_generic_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_generic_default_passed_ok"));
    /* A generic generator's answer is stamped on its original, so every
     * later check of the same tree (a backend's re-check of the clones, whose
     * bodies the checker rewrote) gives the same answer. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_generic_rewrite_ok"));
    static const char *const generic[] = {
        "yield_frozen_generic_rewrite_ok",
        "yield_frozen_generic_rejected",
        "yield_frozen_generic_copy_rejected",
        "yield_frozen_generic_forward_rejected",
        "yield_frozen_generic_method_rejected",
        "yield_frozen_generic_append_rejected",
        "yield_frozen_generic_iter_attr_rejected",
        "yield_frozen_generic_default_rejected",
        "yield_frozen_generic_default_passed_ok",
        "yield_frozen_generic_index_rejected",
        "yield_frozen_generic_property_rejected",
        "yield_frozen_generic_scalar_let_rejected",
        "yield_frozen_generic_condition_rejected",
        "yield_frozen_generic_lambda_rejected",
        "yield_frozen_generic_guard_rejected",
    };
    for (size_t i = 0; i < sizeof generic / sizeof generic[0]; i++) {
        assert_check_is_idempotent("typecheck", generic[i]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_dict_values_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_default_param_passed_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_mut_self_own_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_mut_below_generic_ok"));
    /* gitea #1671: `sorted` over mutable struct members (loaded: a
     * non-generic method calls the prelude's `_sorted_lt`) holds them. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck",
            "yield_frozen_mut_below_fresh_sorted_struct_nongeneric_rejected",
            "cannot call 'poke' on 'b': it mutates below `self`: it holds a "
            "value 'gen' yields (line 19); mutate it in 'gen' before the "
            "yield, or hold a `.deepcopy()` of it"));
    /* gitea #1671: a fresh builtin result over scalar members is no alias. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_mut_below_fresh_builtin_ok"));
    assert_check_is_idempotent("typecheck",
                               "yield_frozen_mut_below_fresh_builtin_ok");
    /* A generic struct's method reads the stamp on its original, so the
     * loader's check and a re-check of the clones agree. */
    assert_check_is_idempotent("typecheck",
                               "yield_frozen_mut_below_generic_ok");
    static const char *const mut_below[] = {
        "yield_frozen_mut_below_generic_rejected",
        "yield_frozen_mut_below_alias_rejected",
        "yield_frozen_mut_below_alias_arg_rejected",
        "yield_frozen_mut_below_container_self_rejected",
        "yield_frozen_mut_below_generic_copy_rejected",
        "yield_frozen_mut_below_generic_copy_store_rejected",
        "yield_frozen_mut_below_protocol_rejected",
        "yield_frozen_mut_below_generic_literal_rejected",
        "yield_frozen_mut_below_generic_destructure_rejected",
        "yield_frozen_mut_below_generic_tuple_assign_rejected",
        "yield_frozen_mut_below_generic_del_rejected",
        "yield_frozen_mut_below_generic_member_method_rejected",
        "yield_frozen_mut_below_generic_borrowing_return_rejected",
        "yield_frozen_mut_below_borrowing_return_rejected",
        "yield_frozen_mut_below_fresh_sorted_struct_rejected",
        "yield_frozen_mut_below_fresh_sorted_struct_nongeneric_rejected",
        "yield_frozen_mut_below_fresh_values_struct_rejected",
        "yield_frozen_mut_below_sorted_param_rejected",
        "yield_frozen_mut_below_sorted_local_rejected",
        "yield_frozen_mut_below_sorted_const_rejected",
        "yield_frozen_mut_below_set_task_rejected",
        "yield_frozen_mut_below_set_task_nongeneric_rejected",
        "yield_frozen_mut_below_len_task_rejected",
        "yield_frozen_generic_range_task_rejected",
    };
    for (size_t i = 0; i < sizeof mut_below / sizeof mut_below[0]; i++) {
        assert_check_is_idempotent("typecheck", mut_below[i]);
    }
    /* gitea #1679: a builtin nothing shadows stays a read in both generic
     * walks (loaded: the prelude declares `enumerate` and `reversed`). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "yield_frozen_shadow_builtins_ok"));
    assert_check_is_idempotent("typecheck", "yield_frozen_shadow_builtins_ok");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_yield_frozen);
    return UNITY_END();
}
