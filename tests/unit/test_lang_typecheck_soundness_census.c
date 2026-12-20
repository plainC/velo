/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_soundness_census.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the soundness census pins (docs/soundness-census.md).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/soundness_census.velo, the shared helpers in
 * lang_typecheck_harness.c. Each case is one probe of the census that the
 * checker refused, kept so a regression of any carrier fails here; the
 * substring is the head of the diagnostic the probe got.
 */

#include <stddef.h>

#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "unity.h"

typedef struct {
    const char *name;
    const char *want;
} census_row_t;

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void
assert_refused(const census_row_t *rows, size_t n)
{
    for (size_t r = 0; r < n; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[r].name, rows[r].want),
            rows[r].name);
    }
}

/* A mutation of an immutable value through every carrier the census probed
 * (in-place methods, iteration helpers, container reads, joins, copies,
 * constructors, stores, a borrowing return). */
static void
test_census_frozen(void)
{
    static const census_row_t rows[] = {
        {"sc_frozen_sort_inplace_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"sc_frozen_reverse_inplace_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"sc_frozen_aug_list_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"sc_frozen_slice_assign_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"sc_frozen_del_index_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"sc_frozen_clear_rejected",
         "cannot mutate 'd': it is immutable (declare it `mut`)"},
        {"sc_frozen_chain_assign_rejected",
         "cannot mutate 'ys': it shares immutable 'xs'"},
        {"sc_frozen_tuple_elem_rejected",
         "cannot mutate 'a': it shares immutable 't'"},
        {"sc_frozen_zip_elem_rejected",
         "cannot mutate 'a': it is immutable (declare it `mut`)"},
        {"sc_frozen_enumerate_elem_rejected",
         "cannot mutate 'a': it is immutable (declare it `mut`)"},
        {"sc_frozen_reversed_elem_rejected",
         "cannot mutate 'a': it is immutable (declare it `mut`)"},
        {"sc_frozen_dict_values_elem_rejected",
         "cannot mutate 'v': it is immutable (declare it `mut`)"},
        {"sc_frozen_dict_items_elem_rejected",
         "cannot mutate 'v': it is immutable (declare it `mut`)"},
        {"sc_frozen_max_key_rejected",
         "cannot mutate 'm': it shares immutable 'xs'"},
        {"sc_frozen_min_elem_rejected",
         "cannot mutate 'm': it shares immutable 'xs'"},
        {"sc_frozen_list_pop_frozen_rejected",
         "cannot mutate 'b': it shares immutable 'a'"},
        {"sc_frozen_dict_pop_frozen_rejected",
         "cannot mutate 'b': it shares immutable 'a'"},
        {"sc_frozen_setdefault_frozen_rejected",
         "cannot mutate 'b': it shares immutable 'a'"},
        {"sc_frozen_dict_index_rejected",
         "cannot mutate 'b': it shares immutable 'd'"},
        {"sc_frozen_ternary_alias_rejected",
         "cannot mutate 'b': it shares immutable 'a'"},
        {"sc_frozen_struct_field_list_rejected",
         "cannot mutate 'b': it is immutable (declare it `mut`)"},
        {"sc_frozen_nested_comprehension_rejected",
         "cannot mutate a member of 'ys': it holds immutable 'a'"},
        {"sc_frozen_dict_comprehension_rejected",
         "cannot mutate a member of 'd': it holds immutable 'a'"},
        {"sc_frozen_list_copy_shallow_rejected",
         "cannot mutate a member of 'ys': it holds immutable 'a'"},
        {"sc_frozen_sorted_shallow_rejected",
         "cannot mutate 'ys': it shares immutable 'a'"},
        {"sc_frozen_slice_shallow_rejected",
         "cannot mutate a member of 'ys': it holds immutable 'a'"},
        {"sc_frozen_extend_alias_rejected",
         "cannot mutate a member of 'ys': it holds immutable 'a'"},
        {"sc_frozen_insert_alias_rejected",
         "cannot mutate a member of 'ys': it holds immutable 'a'"},
        {"sc_frozen_dict_update_alias_rejected",
         "cannot mutate a member of 'd': it holds immutable 'a'"},
        {"sc_frozen_struct_ctor_alias_rejected",
         "cannot mutate a member of 'b': it holds immutable 'a'"},
        {"sc_frozen_mut_struct_then_alias_rejected",
         "cannot mutate a member of 'b': it holds immutable 'a'"},
        {"sc_frozen_list_index_store_alias_rejected",
         "cannot mutate a member of 'ys': it holds immutable 'a'"},
        {"sc_frozen_dict_store_alias_rejected",
         "cannot mutate a member of 'd': it holds immutable 'a'"},
        {"sc_frozen_return_through_helper_rejected",
         "cannot mutate 'b': it shares immutable 'a'"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A struct copy that still holds an immutable member. */
static void
test_census_aliasing(void)
{
    static const census_row_t rows[] = {
        {"sc_aliasing_str_field_alias_struct_copy_rejected",
         "cannot mutate a member of 'b': it holds immutable 'a'"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A write through an Array or Tensor view (row index, row range, reshape,
 * transpose, slice) of an immutable base, through a call, a binding, a
 * container, a return, self, a lambda and a join. */
static void
test_census_array_views(void)
{
    static const census_row_t rows[] = {
        {"sc_array_views_row_index_view_mut_arg_rejected",
         "cannot pass argument 1 to `mut` parameter 'xs' of 'fill': it shares "
         "immutable 'a"},
        {"sc_array_views_row_index_mut_bind_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
        {"sc_array_views_reshape_mut_bind_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
        {"sc_array_views_transpose_mut_bind_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
        {"sc_array_views_slice_mut_bind_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
        {"sc_array_views_reshape_mut_arg_rejected",
         "cannot pass argument 1 to `mut` parameter 't' of 'fillt': it shares "
         "immutable 'a"},
        {"sc_array_views_row_index_store_rejected",
         "cannot mutate 'a': it is immutable (declare it `mut`)"},
        {"sc_array_views_view_of_param_rejected",
         "cannot mutate 'r': it shares immutable parameter 'a'"},
        {"sc_array_views_view_returned_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
        {"sc_array_views_view_in_list_rejected",
         "cannot mutate a member of 'xs': it holds immutable 'a'"},
        {"sc_array_views_view_self_member_rejected",
         "cannot mutate 'r': it shares the immutable `self` of 'poke'"},
        {"sc_array_views_view_lambda_rejected",
         "cannot pass argument 1 to `mut` parameter 't' of 'fillt': it shares "
         "immutable 'a"},
        {"sc_array_views_row_index_of_array2_rejected",
         "cannot mutate a member of 'xs': it holds immutable 'a'"},
        {"sc_array_views_view_frozen_key_dict_rejected",
         "cannot mutate a member of 'd': it holds immutable 'a'"},
        {"sc_array_views_view_of_view_chain_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
        {"sc_array_views_view_conditional_rejected",
         "cannot mutate 'r': it shares immutable 'a'"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A function value whose effect (mutates, parks) is hidden by a container, a
 * return, a tuple, a sum variant, a protocol slot or a field default. */
static void
test_census_effects(void)
{
    static const census_row_t rows[] = {
        {"sc_effects_mut_lambda_in_dict_rejected",
         "field 'd' of 'S' expects Dict[str, (int) -> int], got Dict[str, "
         "(int) mutates ->"},
        {"sc_effects_mut_lambda_returned_rejected",
         "field 'f' of 'S' expects (int) -> int, got (int) mutates -> int"},
        {"sc_effects_mut_lambda_tuple_rejected",
         "field 't' of 'S' expects Tuple[int, (int) -> int], got Tuple[int, "
         "(int) mutates"},
        {"sc_effects_mut_lambda_sum_variant_rejected",
         "field 'f' of 'A' expects (int) -> int, got (int) mutates -> int"},
        /* refused by the slot's `mut self` mismatch, not an effect */
        {"sc_effects_mut_protocol_method_in_str_rejected",
         "field 'c' of 'S' expects C, got K"},
        {"sc_effects_mut_lambda_list_elem_str_rejected",
         "field 'fs' of 'S' expects List[(int) -> int], got List[(int) mutates "
         "-> int]"},
        {"sc_effects_parks_lambda_in_eq_rejected",
         "field 'f' of 'S' expects (int) -> int, got (int) parks -> int"},
        {"sc_effects_mut_field_default_fn_rejected",
         "field 'f' of 'S' expects (int) -> int, got (int) mutates -> int"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A parking function value called from a generator body. */
static void
test_census_parks(void)
{
    static const census_row_t rows[] = {
        {"sc_parks_generator_calls_value_rejected",
         "a generator body cannot suspend (calls 'f', a function value that "
         "parks)"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A File moved by a spawn through an alias, a container, a loop, a tuple, a
 * call result, a field or a generic box, or sent on a channel. */
static void
test_census_handles(void)
{
    static const census_row_t rows[] = {
        {"sc_handles_spawn_two_tasks_same_file_rejected",
         "'g' may share its File with another name, so a spawn cannot move it "
         "(bind it str"},
        {"sc_handles_file_in_list_spawn_rejected",
         "a spawned task cannot take List[File] as an argument: it holds a "
         "File"},
        {"sc_handles_file_spawn_in_loop_rejected",
         "'f' was moved into a spawned task at line 16 and cannot be used "
         "again here (bind"},
        /* refused as a channel element, before any move rule */
        {"sc_handles_file_chan_send_then_use_rejected",
         "File is not supported as a channel element (int, float, bool, char, "
         "an enum, str"},
        {"sc_handles_file_tuple_spawn_rejected",
         "a spawned task cannot take Tuple[File, File] as an argument: it "
         "holds a File"},
        {"sc_handles_file_returned_twice_rejected",
         "'a' may share its File with another name, so a spawn cannot move it "
         "(bind it str"},
        {"sc_handles_file_struct_spawn_and_use_rejected",
         "a File spawn argument must be a plain variable"},
        {"sc_handles_file_generic_box_spawn_rejected",
         "a spawned task cannot take Box[File] as an argument: it holds a "
         "File"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* An optional scalar read before it is proven present. */
static void
test_census_optional(void)
{
    static const census_row_t rows[] = {
        {"sc_optional_narrow_field_alias_rejected",
         "arithmetic requires numbers, got int | None and int"},
        {"sc_optional_opt_scalar_unproven_rejected",
         "arithmetic requires numbers, got int | None and int"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A generic instantiation that breaks what its body assumes (eq/hash,
 * ordering, str, keys), a frozen value through a generic mut parameter, a
 * partial match. */
static void
test_census_generics_sums(void)
{
    static const census_row_t rows[] = {
        {"sc_generics_sums_partial_match_def_assign_rejected",
         "'k' may be used before it is assigned: it is assigned on only some "
         "of the paths"},
        {"sc_generics_sums_generic_hash_struct_rejected",
         "a struct set element ('P') needs both __eq__ and __hash__ so it can "
         "be compared"},
        {"sc_generics_sums_generic_lt_rejected",
         "ordering comparison requires two numbers, two strings, two bytes, "
         "two chars, two"},
        {"sc_generics_sums_generic_str_of_fn_rejected",
         "str() cannot take (int) -> int"},
        {"sc_generics_sums_generic_sorted_sum_rejected",
         "sorted() cannot order a List[U]: its elements must order (a number, "
         "str, char, b"},
        {"sc_generics_sums_generic_hash_of_list_rejected",
         "a dict key must be int, str, bytes, bool, enum, char, a tuple of "
         "them, `T | None` over one of them, or a struct with __eq__ an"},
        {"sc_generics_sums_generic_mutate_param_rejected",
         "cannot pass 'ys' to `mut` parameter 'xs' of 'push': it holds "
         "immutable 'a'"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A literal conversion that can never succeed. */
static void
test_census_numeric(void)
{
    static const census_row_t rows[] = {
        {"sc_numeric_int_parse_overflow_rejected",
         "int(\"99999999999999999999\") can never parse"},
        {"sc_numeric_round_big_rejected",
         "round() of a constant: float does not fit an int (nan, inf or out of "
         "range)"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* A language limit (polymorphic recursion, format width, parameter counts,
 * function-type arity, tuple width). */
static void
test_census_limits(void)
{
    static const census_row_t rows[] = {
        {"sc_limits_poly_recursion_rejected",
         "generic task 'f' keeps re-instantiating itself at a strictly BIGGER "
         "type (8 grow"},
        {"sc_limits_fmt_width_rejected",
         "format(): width is too large (the spec \"100000\" is a literal, so "
         "it is checked a"},
        {"sc_limits_33_params_rejected", "task 'f' has too many parameters"},
        {"sc_limits_33_lambda_params_rejected",
         "a function type takes at most 16 parameters"},
        {"sc_limits_33_tuple_rejected", "a tuple is limited to 16 elements"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
}

/* The pre-expansion ordering class: a rule that runs before the body is
 * checked must also see what a statement macro expands to (nested loop
 * targets, the parallel for synchronous body), and a parallel for's result
 * name is a write of that name. */
static void
test_census_pre_expansion(void)
{
    static const census_row_t rows[] = {
        {"sc_preexp_nested_target_macro_rejected",
         "cannot change the loop variable 'a' inside the loop"},
        {"sc_preexp_nested_deep_target_macro_rejected",
         "cannot change the loop variable 'z' inside the loop"},
        {"sc_preexp_nested_second_target_macro_rejected",
         "cannot change the loop variable 'b' inside the loop"},
        {"sc_preexp_pfor_macro_sleep_rejected",
         "'sleep' is not allowed in a parallel for body"},
        {"sc_preexp_pfor_macro_coop_rejected",
         "a 'coop' loop is not allowed in a parallel for body"},
        {"sc_preexp_pfor_result_rebinds_loop_var_rejected",
         "cannot change the loop variable 'out' inside the loop"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, tc_case_loaded("typecheck", "sc_preexp_legal_ok"),
        "sc_preexp_legal_ok");
}

/* A match arm that silently matches everything: a type name read as a
 * capture, or an unguarded capture / `_` before the last arm. */
static void
test_census_match_capture(void)
{
    static const census_row_t rows[] = {
        {"sc_match_struct_name_capture_rejected",
         "write `case A():` to test the struct; a bare pattern name 'A' "
         "captures"},
        {"sc_match_struct_name_capture_last_rejected",
         "write `case B():` to test the struct; a bare pattern name 'B' "
         "captures"},
        {"sc_match_enum_name_capture_rejected",
         "name a member, `case Color.<MEMBER>:`; a bare pattern name 'Color'"},
        {"sc_match_sum_name_capture_rejected",
         "test each variant, `case V():`; a bare pattern name 'S' captures"},
        {"sc_match_early_wildcard_rejected",
         "`case _:` matches every value, so the arms after it never run"},
        {"sc_match_eu_capture_hides_ok_arm_rejected",
         "`case k:` captures every value, so the arms after it never run"},
        {"sc_match_eu_capture_before_wildcard_rejected",
         "`case k:` captures every value, so the arms after it never run"},
        {"sc_match_refinement_name_capture_rejected",
         "write `case Pos as <name>:` to test the type"},
        {"sc_match_eu_error_name_capture_rejected",
         "write `case Bad():` to test the struct"},
        {"sc_match_early_capture_rejected",
         "`case k:` captures every value, so the arms after it never run"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, tc_case_loaded("typecheck", "sc_match_capture_order_ok"),
        "sc_match_capture_order_ok");
}

/* The E1 member column asked of the `*args` List and the `**kwargs` Dict a
 * spawn's extra arguments cross in. */
static void
test_census_spawn_varargs(void)
{
    static const census_row_t rows[] = {
        {"sc_spawn_varargs_list_file_rejected",
         "a spawned task cannot take List[File] through *args"},
        {"sc_spawn_kwargs_list_file_rejected",
         "a spawned task cannot take List[File] through **kwargs"},
        {"sc_spawn_varargs_bare_file_rejected",
         "a spawned task cannot take File through *args"},
        {"sc_spawn_varargs_generic_file_rejected",
         "a spawned task cannot take File through *args"},
        {"sc_spawn_varargs_socket_rejected",
         "a spawned task cannot take Socket through *args"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, tc_case_loaded("typecheck", "sc_spawn_varargs_ok"),
        "sc_spawn_varargs_ok");
}

/* A bare enum member name over an enum subject, and an irrefutable tuple
 * pattern ahead of another arm: each matches every value. */
static void
test_census_match_member_tuple(void)
{
    static const census_row_t rows[] = {
        {"sc_match_enum_member_capture_rejected",
         "write `case Color.RED:` to compare; a bare pattern name 'RED'"},
        {"sc_match_enum_member_capture_last_rejected",
         "write `case Color.GREEN:` to compare"},
        {"sc_match_enum_member_in_struct_rejected",
         "write `case Color.RED:` to compare"},
        {"sc_match_enum_member_optional_rejected",
         "write `case Color.RED:` to compare"},
        {"sc_match_module_enum_member_capture_rejected",
         "write `case <Enum>.ADD:` to compare"},
        {"sc_match_tuple_enum_member_capture_rejected",
         "write `case Color.RED:` to compare"},
        {"sc_match_irrefutable_tuple_first_rejected",
         "this tuple pattern matches every value, so the arms after it never "
         "run"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "sc_match_member_and_tuple_ok"),
        "sc_match_member_and_tuple_ok");
}

/* An or-pattern one of whose alternatives takes every value hides the arms
 * after it; a struct pattern never does (a struct-typed value may be None). */
static void
test_census_match_or_pattern(void)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "sc_match_or_pattern_irrefutable_first_rejected",
            "this alternative of the or-pattern matches every value"),
        "sc_match_or_pattern_irrefutable_first_rejected");
    /* the or-pattern's own error comes first */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "sc_match_or_pattern_own_error_first",
                           "does not bind 'a'"),
        "sc_match_or_pattern_own_error_first");
    static const char *const ok[] = {
        "sc_match_struct_pattern_then_wildcard_ok",
        "sc_match_or_pattern_refutable_ok",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_loaded("typecheck", ok[i]), ok[i]);
    }
}

/* F18 (gitea #2108): a protocol slot compares its annotations through their
 * whole shape: an optional's inner type, a named type's arguments, a
 * function type's parameters, `mut` positions and effects, `shared`, an
 * Array extent by its value. Compared by the top lexeme alone, these were
 * accepted and ran wrong on the VM. A module qualifier is not compared. */
static void
test_census_protocol_slots(void)
{
    static const census_row_t rows[] = {
        {"sc_proto_slot_shared_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_effects_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_generic_clone_rejected",
         "argument 'p' of 'use' expects P, got W[str]"},
        {"sc_proto_slot_array_extent_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_optional_inner_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_type_arg_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_nested_arg_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_func_type_rejected",
         "argument 'p' of 'use' expects P, got S"},
        {"sc_proto_slot_func_mut_rejected",
         "argument 'p' of 'use' expects P, got S"},
    };
    assert_refused(rows, sizeof rows / sizeof rows[0]);
    static const char *const ok[] = {
        "sc_proto_slot_same_types_ok",
        "sc_proto_slot_extent_value_ok",
        "sc_proto_slot_module_qualifier_ok",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_loaded("typecheck", ok[i]), ok[i]);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_census_frozen);
    RUN_TEST(test_census_aliasing);
    RUN_TEST(test_census_array_views);
    RUN_TEST(test_census_effects);
    RUN_TEST(test_census_parks);
    RUN_TEST(test_census_handles);
    RUN_TEST(test_census_optional);
    RUN_TEST(test_census_generics_sums);
    RUN_TEST(test_census_numeric);
    RUN_TEST(test_census_limits);
    RUN_TEST(test_census_match_capture);
    RUN_TEST(test_census_spawn_varargs);
    RUN_TEST(test_census_match_member_tuple);
    RUN_TEST(test_census_match_or_pattern);
    RUN_TEST(test_census_protocol_slots);
    RUN_TEST(test_census_pre_expansion);
    return UNITY_END();
}
