/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_mutability_frozen.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * frozen values, mutable self, interior mutability and borrowed returns.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/mutability_frozen.velo, frozen_keys.velo and
 * frozen_copy.velo, the shared helpers in lang_typecheck_harness.c.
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

/* gitea #68 (enum methods), DEC-68-1: self is a plain int64 VALUE, by copy —
 * there are no fields to mutate, so `mut self` is refused outright. */
static void
test_tc_enum_method_mut_self_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_enum_method_mut_self",
                                            "'self' may not be 'mut'"));
}

/* gitea #802 M3: `def m(self)` binds an immutable `self`. A method that
 * mutates its receiver (a field store, a container mutator on a field, a
 * `mut self` call through `self`) must declare `def m(mut self)` (door
 * D4d); a `mut self` method or protocol slot called on an immutable
 * receiver is refused (door D4); a `mut self` method does not satisfy a
 * `self` slot. */
static void
test_tc_mut_self(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"mut_self_field_store_rejected",
         "cannot mutate 'self': method 'bump' mutates its receiver, so "
         "declare it `def bump(mut self)`"},
        {"mut_self_container_field_rejected", "declare it `def add(mut self)`"},
        {"mut_self_calls_mut_method_rejected",
         "cannot call `mut self` method 'bump' on 'self': declare the method "
         "`def twice(mut self)`"},
        {"mut_self_immutable_receiver_rejected",
         "cannot call `mut self` method 'bump' on 'c': it is immutable"},
        {"mut_self_immutable_param_receiver_rejected",
         "cannot call `mut self` method 'bump' on 'h': it is immutable"},
        {"mut_self_for_var_receiver_rejected",
         "cannot call `mut self` method 'bump' on 'c': it is immutable"},
        {"mut_self_protocol_slot_receiver_rejected",
         "cannot call `mut self` method 'tick' on 'k': it is immutable"},
        {"mut_self_protocol_mismatch_rejected",
         "argument 'k' of 'run' expects Ticker, got Clock; 'Clock.tick' "
         "declares `mut self`, the slot `self`"},
        {"mut_self_protocol_mismatch_reverse_rejected",
         "cannot assign Clock to 'k' of type Ticker; 'Clock.tick' declares "
         "`self`, the slot `mut self`"},
        {"mut_self_explicit_setitem_rejected",
         "cannot call `mut self` method '__setitem__' on 'g': it is "
         "immutable"},
        {"mut_self_explicit_setitem_through_self_rejected",
         "cannot call `mut self` method '__setitem__' on 'self': declare the "
         "method `def put(mut self)`"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "mut_self_ok"));
}

/* gitea #802 M4: the `frozen` fact (owner-rooted, refused lazily at the
 * first mutation) and its doors -- D1/D2 through a `mut` alias (a local,
 * a parameter and a `self` origin; a for variable, a tuple position, a dict
 * value, a conditional, a match capture; a loop back edge, a join and a
 * defer body that rebinds), D4 through an alias, D3 (positional, keyword,
 * an element, a method, a protocol slot), D3f (a function value whose type
 * carries `mut`, the assignment it refuses, a conditional join, a lambda's
 * immutable parameter), D7 (append and field store into the caller's
 * object, and through a `mut` alias of a `for` variable); the review's
 * shapes: a destructuring's minted temporary, a defer body re-checked at
 * the block's exits, a nested match capture of a literal subject, a
 * mutation root that is not a name, an over-long message keeping its
 * advice. Every message names the origin and offers `mut` there first. */
static void
test_tc_frozen(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"frozen_d1_conditional_rejected",
         "cannot mutate 'a7': it shares immutable 'y7' (line 4); declare "
         "`mut y7`, or bind a `.copy()`"},
        {"frozen_d1_defer_body_mutation_rejected",
         "cannot mutate 'm': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_defer_body_del_rejected",
         "cannot mutate 'm': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_defer_body_rebind_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_dict_value_rejected",
         "cannot mutate 'a6': it shares immutable 'd' (line 4); declare "
         "`mut d`, or bind a `.copy()`"},
        {"frozen_d1_for_var_rejected",
         "cannot mutate 'r': it shares immutable 'yss' (line 4); declare "
         "`mut yss`, or bind a `.copy()`"},
        {"frozen_d1_join_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_let_mut_alias_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_loop_back_edge_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_match_capture_rejected",
         "cannot mutate 'm': it shares immutable 'b' (line 8); declare `mut "
         "b`, or bind a `.copy()`"},
        {"frozen_d1_match_literal_rejected",
         "cannot mutate 'm': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_nested_deepcopy_rejected",
         "cannot mutate 'a': it shares immutable 'yss' (line 4); declare "
         "`mut yss`, or bind a `.deepcopy()`"},
        {"frozen_d1_non_name_root_rejected",
         "cannot mutate this value: it shares immutable 'ys' (line 4); "
         "declare `mut ys`, or mutate a `.copy()`"},
        {"frozen_d1_param_origin_rejected",
         "cannot mutate 'a': it shares immutable parameter 'ys' (line 2); "
         "declare `mut ys: List[int]`, or bind a `.copy()`"},
        {"frozen_d1_self_origin_rejected",
         "cannot mutate 'v': it shares the immutable `self` of 'peek'; "
         "declare `def peek(mut self)`, or bind a `.copy()`"},
        {"frozen_d1_tuple_position_rejected",
         "cannot mutate 'a5': it shares immutable 't' (line 5); declare "
         "`mut t`, or bind a `.copy()`"},
        {"frozen_d1_unpack_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"frozen_d1_unpack_fresh_rejected",
         "cannot mutate 'pw': it shares immutable 'pa' (line 8); declare "
         "`mut pa`, or bind a `.copy()`"},
        {"frozen_d1_capture_shadows_subject_rejected",
         "cannot mutate 'm': it shares immutable parameter 'ys' (line "
         "2); declare `mut ys: List[int]`, or bind a `.copy()`"},
        {"frozen_d1_for_var_shadows_iterable_rejected",
         "cannot mutate 'r': it shares immutable parameter 'yss' "
         "(line 2); declare `mut yss: List[List[int]]`, or bind a "
         "`.copy()`"},
        {"frozen_d1_protocol_match_rejected",
         "cannot mutate 'm': it shares immutable parameter 'p' (line "
         "14); declare `mut p: Shape`, or bind a `.copy()`"},
        {"frozen_d1_protocol_for_match_rejected",
         "cannot mutate 'm': it shares immutable parameter 'ps' (line "
         "14); declare `mut ps: List[Shape]`, or bind a `.copy()`"},
        {"frozen_d3f_nested_join_rejected",
         "'fs' has no single type here: different paths reach this "
         "use with different types (bind it again before use)"},
        {"frozen_d3f_nested_join_mirror_rejected",
         "'fs' has no single type here: different paths reach this "
         "use with different types (bind it again before use)"},
        {"frozen_d3_defer_method_arg_rejected",
         "cannot pass 'm' to `mut` parameter 'out' of 'fill': it "
         "shares immutable parameter 'ys' (line 10); declare `mut ys: "
         "List[int]`, or pass a `.copy()`"},
        {"frozen_d3f_defer_func_value_rejected",
         "cannot pass 'm' to a `mut` parameter of a function value: "
         "it shares immutable parameter 'ys' (line 6); declare `mut "
         "ys: List[int]`, or pass a `.copy()`"},
        {"frozen_d1_unpack_mixed_rejected",
         "cannot mutate 'w': it shares immutable 'b' (line 5); "
         "declare `mut b`, or bind a `.copy()`"},
        {"frozen_d1_unpack_mixed_view_rejected",
         "cannot mutate 'w': it shares immutable parameter 'ys' (line "
         "2); declare `mut ys: List[int]`, or bind a `.copy()`"},
        {"frozen_d3_protocol_mut_param_rejected",
         "cannot pass 'b' to `mut` parameter 'p' of 'f': 'b' is "
         "immutable (line 25); declare `mut b`, or pass a "
         "`.deepcopy()`"},
        {"frozen_d7_protocol_store_rejected",
         "cannot store 's' into the caller's 'ss': 's' is an "
         "immutable parameter (line 14); declare `mut s: Shape`, or "
         "store a `.deepcopy()`"},
        {"frozen_d3f_generic_clone_mut_rejected",
         "an earlier call instantiated generic 'apply' with fewer "
         "`mut` parameters; this function does not fit it (call the "
         "mutating one first)"},
        {"frozen_d2_rebind_into_mut_rejected",
         "cannot mutate 'b': it shares immutable 'zs' (line 4); declare "
         "`mut zs`, or bind a `.copy()`"},
        {"frozen_d3_arg_rejected",
         "cannot pass 'ws' to `mut` parameter 'xs' of 'grow': 'ws' is "
         "immutable (line 8); declare `mut ws`, or pass a `.copy()`"},
        {"frozen_d3_element_arg_rejected",
         "cannot pass argument 1 to `mut` parameter 'xs' of 'take': it "
         "shares immutable 'lst' (line 8); declare `mut lst`, or pass a "
         "`.copy()`"},
        {"frozen_d3f_assign_mut_task_rejected",
         "cannot assign (mut List[int]) -> None to 'f' of type (List[int]) "
         "-> None"},
        {"frozen_d3f_function_value_rejected",
         "cannot pass 'ws' to a `mut` parameter of a function value: 'ws' "
         "is immutable (line 9); declare `mut ws`, or pass a `.copy()`"},
        {"frozen_d3f_join_keeps_mut_rejected",
         "cannot pass 'ws' to a `mut` parameter of a function value: 'ws' "
         "is immutable (line 12); declare `mut ws`, or pass a `.copy()`"},
        {"frozen_d3f_lambda_param_rejected",
         "cannot pass 'xs' to `mut` parameter 'xs' of 'grow': 'xs' is an "
         "immutable lambda parameter (line 8); type the lambda `(mut T) -> "
         "R`, or pass a `.copy()`"},
        {"frozen_d3_keyword_arg_rejected",
         "cannot pass 'lst' to `mut` parameter 'xs' of 'take': 'lst' is "
         "immutable (line 8); declare `mut lst`, or pass a `.copy()`"},
        {"frozen_d3_long_name_rejected",
         "cannot pass 'configuration_parameters_table' to `mut` parameter "
         "'xs' of 'grow': it is immutable; declare it `mut`, or pass a "
         "`.deepcopy()`"},
        {"frozen_d3_method_arg_rejected",
         "cannot pass 'lst' to `mut` parameter 'out' of 'fill': 'lst' is "
         "immutable (line 13); declare `mut lst`, or pass a `.copy()`"},
        {"frozen_d3_param_arg_rejected",
         "cannot pass 'ys' to `mut` parameter 'xs' of 'grow': 'ys' is an "
         "immutable parameter (line 6); declare `mut ys: List[int]`, or "
         "pass a `.copy()`"},
        {"frozen_d3_protocol_mut_mismatch_rejected",
         "argument 'f' of 'go' expects Filler, got S"},
        {"frozen_d3_protocol_slot_arg_rejected",
         "cannot pass 'lst' to `mut` parameter 'out' of 'fill': 'lst' is "
         "immutable (line 16); declare `mut lst`, or pass a `.copy()`"},
        {"frozen_d4_receiver_alias_rejected",
         "cannot call `mut self` method 'bump' on 'd': it shares immutable "
         "'c' (line 12); declare `mut c`, or bind a `.copy()`"},
        {"frozen_d7_append_param_rejected",
         "cannot store 'x' into the caller's 'self': 'x' is an immutable "
         "parameter (line 6); declare `mut x: List[int]`, or store a "
         "`.copy()`"},
        {"frozen_d7_field_store_rejected",
         "cannot store 'ys' into the caller's 'b': 'ys' is an immutable "
         "parameter (line 6); declare `mut ys: List[int]`, or store a "
         "`.copy()`"},
        {"frozen_d7_for_alias_rejected",
         "cannot store 'zs' into the caller's 'r': 'zs' is an immutable "
         "parameter (line 2); declare `mut zs: List[int]`, or store a "
         "`.copy()`"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "frozen_ok"));
    /* Both checker entries agree (the rule reads no recorded stamp). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "frozen_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "frozen_d1_dict_value_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "frozen_d1_match_capture_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "frozen_d3f_generic_clone_mut_rejected"));
}

/* docs/mutability-design.md M5: the `interior_frozen` fact (a value holding
 * a frozen member) and its doors -- the holes 5, 6, 7 and 14, D5 (a shallow
 * copy, a member's `mut self` call, a comprehension, a binder, an alias
 * bound after the store), D6 through a loop back edge, a join, a match arm,
 * a fallible match, nested blocks, a lambda body, a defer body and a dict
 * store, D3 / D7 of a value holding one, and DEC-802-9 (b) (an alias, the
 * original, a chain view, a `for` variable kept, a lambda capture, a local
 * stored into another). interior_ok holds every accepted twin. */
static void
test_tc_interior_frozen(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"interior_h5_element_insert_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_h6_constructor_rejected",
         "cannot mutate a member of 'b': it holds immutable 'ys' (line 8); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_h7_field_store_rejected",
         "cannot mutate a member of 'mb': it holds immutable 'ys' (line 8); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_h14_pop_rejected",
         "cannot mutate 'e': it shares immutable 'ys' (line 4); declare `mut "
         "ys`, or bind a `.copy()`"},
        {"interior_d5_shallow_copy_rejected",
         "cannot mutate a member of 'a': it holds immutable 'yss' (line 4); "
         "declare `mut yss`, or hold a `.deepcopy()` of it"},
        {"interior_d5_member_receiver_rejected",
         "cannot call `mut self` method 'bump' on a member of 'cs': it holds "
         "immutable 'c' (line 12); declare `mut c`, or hold a `.deepcopy()` of "
         "it"},
        {"interior_d5_comprehension_rejected",
         "cannot mutate a member of 'a': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d5_list_repeat_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_list_repeat_deep_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_list_repeat_left_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_list_concat_deep_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_list_concat_alias_rejected",
         "cannot mutate a member of 'r': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_comprehension_deep_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_comprehension_literal_deep_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d3_list_concat_arg_rejected",
         "cannot pass argument 1 to `mut` parameter 'p' of 'grow': it holds "
         "immutable 'zs' (line 9); declare `mut zs`, or pass a `.deepcopy()`"},
        {"interior_dec9_list_repeat_rejected",
         "cannot store 'zs' below 'b', whose members another binding may "
         "share: 'zs' is immutable (line 4); declare `mut zs`, or store a "
         "`.copy()`"},
        {"interior_dec9_list_repeat_left_rejected",
         "cannot store 'zs' below 'b', whose members another binding may "
         "share: 'zs' is immutable (line 4); declare `mut zs`, or store a "
         "`.copy()`"},
        {"interior_dec9_list_concat_rejected",
         "cannot store 'zs' below 'b', whose members another binding may "
         "share: 'zs' is immutable (line 4); declare `mut zs`, or store a "
         "`.copy()`"},
        {"interior_d6_append_list_repeat_rejected",
         "cannot mutate a member of 'acc': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d6_extend_list_repeat_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_comprehension_unused_binder_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"interior_d5_alias_after_store_rejected",
         "cannot mutate a member of 'ws': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d5_for_var_rejected",
         "cannot mutate 'm': it shares immutable 'ys' (line 4); declare `mut "
         "ys`, or bind a `.copy()`"},
        {"interior_d5_literal_for_var_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_loop_back_edge_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_join_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_match_arm_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_fallible_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 14); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_nested_block_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_lambda_body_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_rejected",
         "cannot mutate a member of 'zs': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_branch_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_match_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_loop_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_break_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_while_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_label_break_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_lifo_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_lifo_chain_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_extend_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_extend_literal_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_extend_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_for_alias_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_for_elem_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_for_shadow_zero_trip_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_unpack_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_local_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_local_shadow_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_local_later_mut_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_defer_store_local_earlier_mut_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_for_alias_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_extend_alias_rejected",
         "cannot store a value into 'ws', whose object another binding "
         "shares: it holds immutable 'ys' (line 4); declare `mut ys`, or "
         "store a `.deepcopy()`"},
        {"interior_d7_extend_param_copy_rejected",
         "cannot store a value into the caller's 'xs': it holds immutable "
         "parameter 'zs' (line 2); declare `mut zs: List[List[int]]`, or "
         "store a `.deepcopy()`"},
        {"interior_d6_extend_members_shared_rejected",
         "cannot store 'ys' below 'zs', whose members another binding may "
         "share: 'ys' is immutable (line 4); declare `mut ys`, or store a "
         "`.copy()`"},
        {"interior_d6_errdefer_lifo_rejected",
         "cannot mutate a member of 'm': it holds immutable 'ys' (line 7); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d6_dict_store_rejected",
         "cannot mutate a member of 'd': it holds immutable 'ys' (line 4); "
         "declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"interior_d3_arg_rejected",
         "cannot pass 'zs' to `mut` parameter 'xss' of 'grow': it holds "
         "immutable 'ys' (line 8); declare `mut ys`, or pass a `.deepcopy()`"},
        {"interior_d7_store_rejected",
         "cannot store 'zs' into the caller's 'out': it holds immutable "
         "parameter 'ys' (line 2); declare `mut ys: List[int]`, or store a "
         "`.deepcopy()`"},
        {"interior_dec9_alias_rejected",
         "cannot store 'ys' into 'ws', whose object another binding shares: "
         "'ys' is immutable (line 4); declare `mut ys`, or store a `.copy()`"},
        {"interior_dec9_original_rejected",
         "cannot store 'ys' into 'zs', whose object another binding shares: "
         "'ys' is immutable (line 4); declare `mut ys`, or store a `.copy()`"},
        {"interior_dec9_member_view_rejected",
         "cannot store 'ys' into 'l', whose object another binding shares: "
         "'ys' is immutable (line 8); declare `mut ys`, or store a `.copy()`"},
        {"interior_dec9_members_rejected",
         "cannot store 'ys' below 'grid', whose members another binding may "
         "share: 'ys' is immutable (line 4); declare `mut ys`, or store a "
         "`.copy()`"},
        {"interior_dec9_lambda_capture_rejected",
         "cannot store 'ys' into 'zs', whose object another binding shares: "
         "'ys' is immutable (line 4); declare `mut ys`, or store a `.copy()`"},
        {"interior_dec9_stored_view_rejected",
         "cannot store 'ys' into 'inner', whose object another binding shares: "
         "'ys' is immutable (line 4); declare `mut ys`, or store a `.copy()`"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "interior_ok"));
    static const char *const accepted[] = {
        "interior_d6_defer_store_ok",
        "interior_d6_defer_store_branch_ok",
        "interior_d6_defer_store_match_ok",
        "interior_d6_defer_store_straight_ok",
        "interior_d6_defer_store_break_ok",
        "interior_d6_defer_store_rebind_ok",
        "interior_d6_defer_store_loop_ok",
        "interior_d6_defer_store_label_break_ok",
        "interior_d6_defer_lifo_ok",
        "interior_d6_defer_lifo_kill_ok",
        "interior_d6_defer_store_for_fresh_ok",
        "interior_d6_defer_store_unpack_fresh_ok",
        "interior_d6_defer_store_local_mut_ok",
        "interior_d6_defer_store_two_defers_ok",
        "interior_d6_extend_ok",
        "interior_d6_extend_source_ok",
        "interior_d6_set_update_source_ok",
        "interior_d6_set_update_alias_ok",
        "interior_list_ops_fresh_ok",
    };
    for (size_t a = 0; a < sizeof accepted / sizeof accepted[0]; a++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[a]), accepted[a]);
    }
}

/* docs/mutability-design.md hole 15 (door D9): a callee may store one `mut`
 * argument (or a closure over one) into another, a task's, keyword
 * arguments, a generic at its instance, a nested generic struct, a `mut
 * self` receiver, a protocol slot's receiver, or into a capture of a
 * function value: called directly, handed to a task, returned by one,
 * taking a closure, or reachable from a protocol satisfier (through a slot
 * or a `match`). The call marks those arguments' roots shared. A member of
 * an interior-frozen value is reported as HOLDING the frozen one. hole15_ok
 * holds every accepted twin. */
static void
test_tc_cross_call_alias(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"hole15_task_args_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 8); declare `mut ys`, or store a `.copy()`"},
        {"hole15_holder_members_rejected",
         "cannot store 'ys' below 'grid', whose members another binding may "
         "share: 'ys' is immutable (line 8); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_keyword_args_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 8); declare `mut ys`, or store a `.copy()`"},
        {"hole15_generic_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 8); declare `mut ys`, or store a `.copy()`"},
        {"hole15_nested_rejected",
         "cannot store 'yss' into 'row', whose object another binding shares: "
         "'yss' is immutable (line 8); declare `mut yss`, or store a "
         "`.deepcopy()`"},
        {"hole15_mut_self_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 12); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_protocol_slot_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 16); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_func_value_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 4); declare `mut ys`, or store a `.copy()`"},
        {"hole15_passed_func_value_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 8); declare `mut ys`, or store a `.copy()`"},
        {"hole15_protocol_sink_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 16); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_callee_closure_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 8); declare `mut ys`, or store a `.copy()`"},
        {"hole15_mut_self_closure_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 12); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_returned_sink_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 13); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_higher_order_rejected",
         "cannot store 'ys' below 'out', whose members another binding may "
         "share: 'ys' is immutable (line 9); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_nested_generic_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 12); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole15_satisfier_match_rejected",
         "cannot store 'ys' into 'row', whose object another binding shares: "
         "'ys' is immutable (line 25); declare `mut ys`, or store a "
         "`.copy()`"},
        {"holds_member_arg_rejected",
         "cannot pass argument 1 to `mut` parameter 'xss' of 'grow': it holds "
         "immutable 'ys' (line 8); declare `mut ys`, or pass a `.deepcopy()`"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "hole15_ok"));
}

/* docs/mutability-design.md DEC-802-4 (b), holes 8, 12 and 11's yield: a
 * call's result borrows what its callee may return of its arguments, its
 * receiver or a lambda's captures -- by `return`, `yield`, `fail` or a
 * propagated `!`; through a member, a fresh container, a store, a loop, a
 * match arm, (mutual) recursion, a generic at its instance, a method, a
 * protocol slot, `*args`, an operator dunder, a lambda, and a function value
 * whose callable is unknown -- and the caller binding it `mut` mutates the
 * argument's origin. borrow_return_ok holds every accepted twin. */
static void
test_tc_borrow_return(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"hole8_task_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 8); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_forward_rejected",
         "cannot mutate 'a': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_member_rejected",
         "cannot mutate 'r': it shares immutable 'yss' (line 8); declare "
         "`mut yss`, or bind a `.copy()`"},
        {"hole8_wrapped_rejected",
         "cannot mutate a member of 'w': it holds immutable 'ys' (line "
         "8); declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"hole8_store_rejected",
         "cannot mutate a member of 'w': it holds immutable 'ys' (line "
         "10); declare `mut ys`, or hold a `.deepcopy()` of it"},
        {"hole8_branch_loop_rejected",
         "cannot mutate 'r': it shares immutable 'yss' (line 11); declare "
         "`mut yss`, or bind a `.copy()`"},
        {"hole8_match_arm_rejected",
         "cannot mutate 'r': it shares immutable 'ys' (line 12); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_recursive_rejected",
         "cannot mutate 'r': it shares immutable 'ys' (line 16); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_generic_rejected",
         "cannot mutate 'r': it shares immutable 'yss' (line 8); declare "
         "`mut yss`, or bind a `.copy()`"},
        {"hole8_method_rejected",
         "cannot mutate 'l': it shares immutable 'b' (line 12); declare "
         "`mut b`, or bind a `.copy()`"},
        {"hole8_mut_self_shared_rejected",
         "cannot store 'ys' into 'l', whose object another binding "
         "shares: 'ys' is immutable (line 13); declare `mut ys`, or store "
         "a `.copy()`"},
        {"hole8_protocol_rejected",
         "cannot mutate 'l': it shares immutable 'b' (line 20); declare "
         "`mut b`, or bind a `.copy()`"},
        {"hole8_varargs_rejected",
         "cannot mutate 'r': it shares immutable 'ys' (line 8); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_fail_rejected",
         "cannot mutate 'l': it shares immutable 'ys' (line 14); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_propagate_rejected",
         "cannot mutate 'l': it shares immutable 'ys' (line 19); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole8_dunder_rejected",
         "cannot mutate 'w': it shares immutable 'v' (line 5); declare "
         "`mut v`, or bind a `.deepcopy()`"},
        {"hole12_lambda_rejected",
         "cannot mutate 'h': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole12_lambda_deep_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"hole12_lambda_deeper_rejected",
         "cannot mutate a member of 'x': it holds immutable 'zs' (line 4); "
         "declare `mut zs`, or hold a `.deepcopy()` of it"},
        {"hole12_lambda_param_rejected",
         "cannot mutate 'h': it shares immutable 'ys' (line 4); declare "
         "`mut ys`, or bind a `.copy()`"},
        {"hole12_func_value_rejected",
         "cannot mutate 'h': the call on line 10 may return a value it "
         "captured or was handed; call a task that returns a fresh value, "
         "or bind a `.copy()`"},
        {"hole11_yield_rejected",
         "cannot mutate 'q': it shares immutable 'yss' (line 9); declare "
         "`mut yss`, or bind a `.copy()`"},
        {"hole12_capture_store_rejected",
         "cannot store 'ys' into a value a call returns from outside its "
         "callee: 'ys' is immutable (line 7); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole12_capture_grown_rejected",
         "cannot store 'ys' below 'r', whose members another binding may "
         "share: 'ys' is immutable (line 13); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole8_alias_store_rejected",
         "cannot store 'ys' below 'r', whose members another binding may "
         "share: 'ys' is immutable (line 12); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole12_capture_rebound_store_rejected",
         "cannot store 'ys' into a value a call returns from outside its "
         "callee: 'ys' is immutable (line 5); declare `mut ys`, or store a "
         "`.copy()`"},
        {"hole12_capture_rebound_alias_rejected",
         "cannot store 'ys' into a value a call returns from outside its "
         "callee: 'ys' is immutable (line 4); declare `mut ys`, or store a "
         "`.copy()`"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "borrow_return_ok"));
    /* A chain and a nest of borrowing calls: each call asked once per
     * depth (the case times out if it is asked once per path). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "borrow_return_chain_ok"));
}

/* gitea #1385: an optional over a mutable payload carries its payload's
 * frozen and borrow facts: a task or method returning such a parameter
 * shares the caller's argument, and a member read of one off a frozen root
 * is frozen (tests/lang_cases/typecheck/optional_frozen.velo). */
static void
test_tc_optional_frozen(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"optional_param_borrow_task_rejected",
         "cannot mutate 'r': it shares immutable parameter 'xs' (line 8)"},
        {"optional_param_borrow_method_rejected",
         "cannot mutate 'r': it shares immutable parameter 'xs' (line 12)"},
        {"optional_field_of_frozen_rejected",
         "cannot mutate 'w': it shares immutable parameter 'ps' (line 6)"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
}

/* gitea #402: DUNDERS ARE READ-ONLY (ruled 2026-10-10). Every implicitly-run
 * dunder rejects `mut self` and every mutation shape through `self` — field,
 * augmented and element assignment (list, dict, Array, a `__setitem__`
 * dispatch), the four container mutators, a self field passed to a `mut`
 * parameter — a `mut` operand, and a call on `self`, the operand or a field
 * of either whose callee mutates ITS receiver (a chain, `mut self`, protocol
 * dispatch). Before the rule the VM's dunder sub-VM privatised the
 * write while native stored it: a silent divergence. One row per dunder at
 * least; the exact message and line. (tc_defer_wait_case is the shared
 * harness: any case's message and line.) */
static void
test_tc_dunder_readonly(void)
{
#define RO_HINT                                                                \
    " mutates 'self' (keep mutable state, such as a cache, outside the "       \
    "dunder)"
    static const struct {
        const char *name;
        const char *want;
        int line;
    } rows[] = {
        {"dunder_ro_mut_self",
         "dunder '__hash__' is read-only: 'self' may not be 'mut'", 19},
        /* gitea #412 S1's repro (moved from codegen.velo). */
        {"dunder_ro_keyed_grows_self_field",
         "dunder '__hash__' is read-only: 'self' may not be 'mut'", 10},
        {"dunder_ro_field_assign",
         "dunder '__str__' is read-only: a field assignment" RO_HINT, 21},
        {"dunder_ro_aug_assign",
         "dunder '__eq__' is read-only: an augmented assignment" RO_HINT, 21},
        {"dunder_ro_nested_field",
         "dunder '__hash__' is read-only: an augmented assignment" RO_HINT, 21},
        {"dunder_ro_append", "dunder '__len__' is read-only: append()" RO_HINT,
         21},
        {"dunder_ro_pop", "dunder '__contains__' is read-only: pop()" RO_HINT,
         21},
        {"dunder_ro_set_add", "dunder '__lt__' is read-only: add()" RO_HINT,
         21},
        {"dunder_ro_set_remove",
         "dunder '__le__' is read-only: remove()" RO_HINT, 21},
        {"dunder_ro_del", "dunder '__le__' is read-only: a del" RO_HINT, 21},
        {"dunder_ro_list_elem",
         "dunder '__getitem__' is read-only: an element assignment" RO_HINT,
         21},
        {"dunder_ro_dict_memo",
         "dunder '__add__' is read-only: an element assignment" RO_HINT, 21},
        {"dunder_ro_setdefault",
         "dunder '__add__' is read-only: setdefault()" RO_HINT, 21},
        {"dunder_ro_floordiv",
         "dunder '__floordiv__' is read-only: a field assignment" RO_HINT, 21},
        {"dunder_ro_pow",
         "dunder '__pow__' is read-only: an augmented assignment" RO_HINT, 21},
        {"dunder_ro_mod",
         "dunder '__mod__' is read-only: an augmented assignment" RO_HINT, 21},
        {"dunder_ro_neg", "dunder '__neg__' is read-only: append()" RO_HINT,
         21},
        {"dunder_ro_iter", "dunder '__iter__' is read-only: append()" RO_HINT,
         21},
        {"dunder_ro_array_elem",
         "dunder '__len__' is read-only: an element assignment" RO_HINT, 7},
        {"dunder_ro_setitem_dispatch",
         "dunder '__neg__' is read-only: an element assignment" RO_HINT, 17},
        {"dunder_ro_generic",
         "dunder '__eq__' is read-only: an augmented assignment" RO_HINT, 12},
        {"dunder_ro_call_self_method",
         "dunder '__sub__' is read-only: it calls 'C.helper', which mutates "
         "its receiver ('mut self')",
         24},
        {"dunder_ro_call_field_method",
         "dunder '__mul__' is read-only: it calls 'Log.bump', which mutates "
         "its receiver ('mut self')",
         21},
        {"dunder_ro_call_mut_self_method",
         "dunder '__truediv__' is read-only: it calls 'C.touch', which "
         "mutates its receiver ('mut self')",
         24},
        {"dunder_ro_call_chain",
         "dunder '__str__' is read-only: it calls 'C.mid', which mutates its "
         "receiver ('mut self')",
         20},
        {"dunder_ro_mut_other",
         "dunder '__eq__' is read-only: 'other' may not be 'mut'", 5},
        /* gitea #1436: a `mut` scalar `other` is allowed by the dunder rule,
         * so the `==` dispatch still reaches the argument mismatch. */
        {"dunder_eq_mut_scalar_other", "argument 1 of '__eq__' expects int",
         13},
        /* gitea #802 M3: a `mut self` call on the immutable operand is
         * door D4's refusal, reached before the dunder pass. */
        {"dunder_ro_other_method",
         "cannot call `mut self` method 'poke' on 'other': it is a parameter "
         "of read-only dunder '__eq__'; keep mutable state outside the "
         "dunder",
         10},
        /* gitea #1197: a direct mutation through a non-self parameter must
         * not advise the `mut` the dunder refuses. */
        {"dunder_ro_other_direct",
         "cannot mutate 'other': it is a parameter of read-only dunder "
         "'__eq__'; keep mutable state outside the dunder",
         7},
        {"dunder_ro_mut_arg_task",
         "dunder '__str__' is read-only: an argument to a 'mut' "
         "parameter" RO_HINT,
         11},
        {"dunder_ro_mut_arg_method",
         "dunder '__hash__' is read-only: an argument to a 'mut' "
         "parameter" RO_HINT,
         15},
        /* A CLEAN call before a direct mutation must not take the blame. */
        {"dunder_ro_pure_then_direct",
         "dunder '__str__' is read-only: an augmented assignment" RO_HINT, 16},
        {"dunder_ro_protocol_field",
         "dunder '__hash__' is read-only: it calls 'Up.tick', which mutates "
         "its receiver ('mut self')",
         25},
        /* gitea #1169: a `mut` alias of an operand (dunder_alias.velo). The
         * VM's sub-VM privatised the write through it, native stored it. */
        {"dunder_ro_alias_append",
         "cannot mutate 'xs': it shares 'self', a parameter of read-only "
         "dunder '__str__'; keep mutable state outside the dunder",
         8},
        {"dunder_ro_alias_whole_self",
         "cannot mutate 'me': it shares 'self', a parameter of read-only "
         "dunder '__len__'",
         8},
        {"dunder_ro_alias_loop_element",
         "cannot mutate 'q': it shares 'self', a parameter of read-only "
         "dunder '__hash__'",
         9},
        {"dunder_ro_alias_mut_arg",
         "cannot pass 'xs' to `mut` parameter 'xs' of 'grow': it shares "
         "'self' of read-only '__str__'; keep state outside the dunder",
         12},
        {"dunder_ro_alias_mut_self_call",
         "cannot call `mut self` method 'bump' on 'l': it shares 'self' of "
         "read-only '__str__'",
         15},
        {"dunder_ro_alias_match_element",
         "cannot mutate 'q': it shares 'self', a parameter of read-only "
         "dunder '__str__'",
         14},
        {"dunder_ro_alias_other",
         "cannot mutate 'ys': it shares 'other', a parameter of read-only "
         "dunder '__eq__'",
         8},
    };
#undef RO_HINT
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, rows[i].want, rows[i].line),
            rows[i].name);
    }
    /* The accepting half: local mutation inside a dunder, a read-only
     * method call on a self field, @derive-synthesised dunders, and a
     * `__setitem__` (the write half of the index protocol) mutating self. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("dunder_ro_pure_ok", NULL, 0));
    /* A copy of a field is the dunder's own; an immutable alias reads. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_defer_wait_case("dunder_ro_alias_copy_ok", NULL, 0));
}

/* gitea #808 (DEC-802-5): `.copy()` is the builtin SHALLOW copy of a List /
 * Dict / Set / struct / sum / protocol / Array. A tuple, a str and every
 * other kind are refused WITH the reason, `.copy()` takes no arguments, the
 * free form `copy(xs)` is refused like `append(xs, 1)`, and a struct method
 * or protocol slot named `copy` is refused (the builtin would shadow it, so
 * the checker's own advice would be wrong). A free TASK named copy is
 * untouched. */
static void
test_tc_copy_method(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "copy_ok_every_kind"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "copy_user_task_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "copy_tuple_rejected",
                          "a tuple is immutable; .copy() would return the "
                          "same value (use .deepcopy()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "copy_str_rejected",
                                            "str has no method 'copy'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "copy_args_rejected",
                                            "copy() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "copy_free_form_rejected",
                          "'copy' is a method; call it as <value>.copy()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "copy_struct_method_rejected",
                                            "a method cannot be named 'copy'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "copy_protocol_slot_rejected",
                                            "a method cannot be named 'copy'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "copy_function_field_rejected",
                          "a function-typed field cannot be named 'copy'"));
}

/* gitea #1654: a `.copy()` of a List, Set or Dict whose members are values
 * (str, int, float, bool, a tuple of them) shares nothing with its receiver,
 * so a struct storing it holds no immutable parameter and goes to a `mut`
 * parameter; a copy of mutable-struct or nested-List members still shares
 * them and is refused (tests/lang_cases/typecheck/frozen_copy.velo). */
static void
test_tc_copy_value_members(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "copy_value_members_stored_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "copy_struct_members_stored_rejected",
                          "cannot pass 'h' to `mut` parameter 'h' of 'grow': "
                          "it holds immutable 'ps'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "copy_nested_members_stored_rejected",
                          "cannot pass 'g' to `mut` parameter 'g' of 'grow': "
                          "it holds immutable 'rows'"));
}

/* gitea #1660: a `.keys()` or `.values()` of a Dict whose keys and values
 * are values shares nothing with it, like a `.copy()` (copy_shares_nothing):
 * stored in a struct, it goes to a `mut` parameter; one of mutable-struct
 * members still shares them and is refused. `.items()` (a prelude task, so
 * loaded) answers the same through its borrow summary. */
static void
test_tc_dict_views_value_members(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "dict_keys_value_members_stored_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "dict_values_value_members_stored_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "dict_items_value_members_stored_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "dict_values_struct_members_stored_rejected",
                          "cannot pass 'h' to `mut` parameter 'h' of 'grow': "
                          "it holds immutable 'd'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "dict_items_struct_members_stored_rejected",
                           "cannot pass 'h' to `mut` parameter 'h' of 'grow': "
                           "it holds immutable 'd'"));
}

/* gitea #809 (DEC-802-5/-6): `.deepcopy()` is the builtin DEEP copy of a
 * List / Dict / Set / tuple / struct / sum / protocol / Array (a nested
 * container and a Chan member included -- the Chan is shared). A str and
 * every other kind are refused with the reason, as are arguments and the free
 * form; a struct method, protocol slot or function-typed field named
 * `deepcopy` is refused; a File / Socket member at any depth is refused by
 * the DEEPCOPY crossing edge's reach walk (a list of structs, a tuple
 * position); an @extern handle has no deep copy. */
static void
test_tc_deepcopy_method(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "deepcopy_ok_every_kind"));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        tc_case_types("typecheck", "deepcopy_walk_within_depth_ok"),
        "deepcopy_walk_within_depth_ok");
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"deepcopy_str_rejected", "str has no method 'deepcopy'"},
        {"deepcopy_args_rejected", "deepcopy() takes no arguments"},
        {"deepcopy_free_form_rejected",
         "'deepcopy' is a method; call it as <value>.deepcopy()"},
        {"deepcopy_struct_method_rejected",
         "a method cannot be named 'deepcopy'"},
        {"deepcopy_protocol_slot_rejected",
         "a method cannot be named 'deepcopy'"},
        {"deepcopy_function_field_rejected",
         "a function-typed field cannot be named 'deepcopy'"},
        {"deepcopy_file_member_rejected",
         "List[Hf809] cannot be deep-copied: it holds a File"},
        {"deepcopy_socket_member_rejected",
         "Tuple[int, Socket] cannot be deep-copied: it holds a Socket"},
        {"deepcopy_walk_depth_bound_rejected",
         "W0 cannot be deep-copied: it nests structs, sums or protocols "
         "deeper than the checker's walk bound, so it is refused rather "
         "than admitted unchecked"},
        {"spawn_arg_walk_depth_bound_rejected",
         "a spawned task cannot take W0 as an argument: it nests structs, "
         "sums or protocols deeper than the checker's walk bound"},
        {"deepcopy_extern_handle_rejected",
         "is a foreign handle: the C library owns the object, so it has no "
         ".deepcopy()"},
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i].name, rejected[i].want),
            rejected[i].name);
    }
}

/* gitea #1405 (DEC-1405 b): a Dict key or Set element is FROZEN BY ITS TYPE.
 * An insertion (an index store, `add`, `setdefault`, a literal, a
 * comprehension, `set(xs)`, `update`) is refused unless every binding the
 * key may share is frozen by an owner of this task (not a parameter, not a
 * Dict value read beside its key, not a local holding what a `mut` binding
 * can change); a key read out (iteration, `keys()`,
 * `items()`, `pop()`, `popitem()`, a callee returning one, a collecting
 * comprehension) is frozen. frozen_keys_ok holds the frozen and fresh
 * insertions and the read-outs used without changing them. Loaded: `items()` is
 * the prelude's.
 */
static void
test_tc_frozen_keys(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"frozen_key_dict_mut_rejected",
         "cannot insert 'k' as a Dict key: it is `mut`; insert a "
         "`.copy()`, or declare 'k' without `mut`"},
        {"frozen_key_set_add_mut_rejected",
         "cannot insert 'k' as a Set element: it is `mut`; insert a "
         "`.copy()`, or declare 'k' without `mut`"},
        {"frozen_key_list_element_rejected",
         "cannot insert this value as a Set element: 'ks' is `mut`; "
         "insert a `.copy()`, or declare 'ks' without `mut`"},
        {"frozen_key_field_rejected",
         "cannot insert this value as a Set element: 'b' is `mut`; "
         "insert a `.copy()`, or declare 'b' without `mut`"},
        {"frozen_key_view_rejected",
         "cannot insert 'j' as a Dict key: it views a `mut` value; "
         "insert a `.copy()`"},
        {"frozen_key_set_literal_rejected",
         "cannot insert 'k' as a Set element: it is `mut`; insert a "
         "`.copy()`, or declare 'k' without `mut`"},
        {"frozen_key_dict_literal_rejected",
         "cannot insert 'k' as a Dict key: it is `mut`; insert a "
         "`.copy()`, or declare 'k' without `mut`"},
        {"frozen_key_set_from_list_rejected",
         "cannot insert an element of 'ks' as a Set element: 'ks' is "
         "`mut`; insert a `.copy()`, or declare 'ks' without `mut`"},
        {"frozen_key_set_update_rejected",
         "cannot insert an element of 'ks' as a Set element: 'ks' is "
         "`mut`; insert a `.copy()`, or declare 'ks' without `mut`"},
        {"frozen_key_dict_update_rejected",
         "cannot insert an element as a Dict key: 'k' is `mut`; "
         "insert a `.copy()`, or declare 'k' without `mut`"},
        {"frozen_key_setdefault_rejected",
         "cannot insert 'k' as a Dict key: it is `mut`; insert a "
         "`.copy()`, or declare 'k' without `mut`"},
        {"frozen_key_comprehension_rejected",
         "cannot insert 'x' as a Set element: it views a `mut` "
         "value; insert a `.copy()`"},
        {"frozen_key_shallow_copy_rejected",
         "cannot insert this value as a Set element: 'k' is `mut`; "
         "insert a `.deepcopy()`, or declare 'k' without `mut`"},
        {"frozen_key_mut_param_rejected",
         "cannot insert 'k' as a Set element: it is `mut`; insert a "
         "`.copy()`"},
        {"frozen_key_for_rejected",
         "cannot mutate 'kk': it shares a Dict key or Set element "
         "(line 10); bind a `.copy()`"},
        {"frozen_key_set_for_rejected",
         "cannot pass 'x' to `mut` parameter 'k' of 'poke': it "
         "shares a Dict key or Set element (line 14); pass a "
         "`.copy()`"},
        {"frozen_key_keys_rejected",
         "cannot mutate a member of 'ks': it holds a Dict key or Set "
         "element (line 10); hold a `.deepcopy()` of it"},
        {"frozen_key_items_rejected",
         "cannot mutate 'kk': it may share a Dict key or Set element "
         "(line 10); bind a `.copy()`"},
        {"frozen_key_set_pop_rejected",
         "cannot mutate 'p': it shares a Dict key or Set element "
         "(line 10); bind a `.copy()`"},
        {"frozen_key_popitem_rejected",
         "cannot mutate 'k': it may share a Dict key or Set element "
         "(line 10); bind a `.copy()`"},
        {"frozen_key_callee_rejected",
         "cannot mutate 'k': it shares a Dict key or Set element "
         "(line 14); bind a `.copy()`"},
        {"frozen_key_generic_callee_rejected",
         "cannot mutate 'k': it shares a Dict key or Set element "
         "(line 14); bind a `.copy()`"},
        {"frozen_key_collected_rejected",
         "cannot mutate a member of 'xs': it holds a Dict key or Set "
         "element (line 10); hold a `.deepcopy()` of it"},
        {"frozen_key_param_rejected",
         "cannot insert 'x' as a Set element: it is the caller's "
         "object; insert a `.copy()`"},
        {"frozen_key_param_element_rejected",
         "cannot insert 'k' as a Dict key: it is the caller's "
         "object; insert a `.copy()`"},
        {"frozen_key_method_param_rejected",
         "cannot insert 'k' as a Set element: it is the caller's "
         "object; insert a `.copy()`"},
        {"frozen_key_items_value_rejected",
         "cannot insert this value as a Set element: it may share a "
         "Dict value; insert a `.copy()`"},
        {"frozen_key_pair_comprehension_rejected",
         "cannot insert this value as a Set element: it may share a "
         "Dict value; insert a `.copy()`"},
        {"frozen_key_callee_value_rejected",
         "cannot insert this value as a Set element: 'd' is `mut`; "
         "insert a `.copy()`, or declare 'd' without `mut`"},
        {"frozen_key_long_name_rejected",
         "cannot insert 'configuration_key' as a Set element: it is "
         "`mut`; insert a `.copy()`, or declare 'configuration_key' "
         "without `mut`"},
        {"frozen_key_holder_box_rejected",
         "cannot insert this value as a Set element: 'b' may share a "
         "value a `mut` binding can change; insert a `.copy()`"},
        {"frozen_key_holder_list_rejected",
         "cannot insert an element of 'xs' as a Set element: 'xs' "
         "may share a value a `mut` binding can change; insert a "
         "`.copy()`"},
        {"frozen_key_holder_tuple_rejected",
         "cannot insert this value as a Set element: 't' may share a "
         "value a `mut` binding can change; insert a `.copy()`"},
        {"frozen_key_holder_comprehension_rejected",
         "cannot insert 'x' as a Set element: it may share a value a "
         "`mut` binding can change; insert a `.copy()`"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "frozen_keys_ok"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_enum_method_mut_self_rejected);
    RUN_TEST(test_tc_mut_self);
    RUN_TEST(test_tc_frozen);
    RUN_TEST(test_tc_interior_frozen);
    RUN_TEST(test_tc_cross_call_alias);
    RUN_TEST(test_tc_borrow_return);
    RUN_TEST(test_tc_optional_frozen);
    RUN_TEST(test_tc_dunder_readonly);
    RUN_TEST(test_tc_copy_method);
    RUN_TEST(test_tc_copy_value_members);
    RUN_TEST(test_tc_dict_views_value_members);
    RUN_TEST(test_tc_deepcopy_method);
    RUN_TEST(test_tc_frozen_keys);
    return UNITY_END();
}
