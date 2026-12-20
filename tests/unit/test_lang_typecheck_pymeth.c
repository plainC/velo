/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_pymeth.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the Python str, list, dict and set methods (gitea #1270, #1271).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/pymeth.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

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

/* The new str methods type as their Python result; a wrong argument is
 * refused; a name that is a method is still free for a user task. */
void
test_tc_str_methods(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "str_methods_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_strip_int_chars",
                                            "strip() cannot take int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_count_no_arg",
                                            "count() takes 2..2 argument(s)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_rfind_int",
                                            "rfind() cannot take int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_title_arg",
                                            "title() takes 1..1 argument(s)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_free_count",
                                            "is a string method"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "str_method_names_stay_user_names"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "str_methods_b_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "str_split_n_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_rsplit_empty_sep",
                          "rsplit()'s separator must not be empty"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_rsplit_maxsplit_str",
                          "rsplit()'s maxsplit must be an int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_rsplit_no_sep",
                                            "rsplit() takes a str separator"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_find_start_str",
                                            "find() cannot take str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_ljust_width_str",
                                            "ljust() cannot take str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_zfill_fill",
                                            "zfill() takes 2..2 argument(s)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_int_times_float_str",
                                            "arithmetic requires numbers"));
}

/* reverse, clear, sort and pop(i): typed as Python's, refused on a wrong
 * argument or an element with no built-in order, and refused through an
 * immutable name or a read-only dunder as every other mutator is. */
void
test_tc_list_inplace(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "list_inplace_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "list_inplace_names_stay_user_names"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_struct_elem",
                          "sort() cannot order a List[P]: its elements must "
                          "order"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_positional",
                          "sort() takes only the keyword arguments key= and "
                          "reverse="));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_key", "each once"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_reverse_int",
                          "sort()'s reverse must be a bool, got int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_reverse_arg",
                                            "reverse() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_pop_index_str",
                          "pop()'s index must be an int, got str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_immutable",
                          "cannot mutate 'xs': it is immutable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_param_immutable",
                          "cannot mutate 'xs': it is immutable"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_clear_in_dunder",
                                            "clear() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sort_in_defer_frozen_member",
                          "cannot mutate a member of 'zs': it holds "
                          "immutable 'ys'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_sort_in_dunder",
                                            "sort() mutates 'self'"));
}

/* index, count and remove over a list: typed as Python's, refused for an
 * element with no built-in ==, a key of the wrong type, an immutable list and
 * a read-only dunder; a char fill for the justify methods. */
void
test_tc_list_search(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "list_search_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_index_struct_elem",
                          "index() cannot compare a List[P]: only int, float, "
                          "str, char, bool and enum elements have an == yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_count_wrong_key",
                          "count() looks for str in a list of int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_remove_immutable",
                          "cannot mutate 'xs': it is immutable"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_list_remove_in_dunder",
                                            "remove() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_index_no_arg",
                          "index() takes the element to look for"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "center_char_fill_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "list_operators_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_plus_mixed",
                          "'+' takes two Lists of one element type, got "
                          "List[int] and List[float]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_list_plus_number",
                                            "arithmetic requires numbers"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_list_times_float",
                                            "arithmetic requires numbers"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_plus_empty_literal",
                          "cannot tell the element type of an empty list"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_times_empty_literal",
                          "cannot tell the element type of an empty list"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_const_list_aug",
                                            "cannot mutate the const 'C'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_const_set_aug",
                                            "cannot mutate the const 'C'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_const_list_repeat_in",
                                            "cannot mutate the const 'C'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_repeat_in_defer_frozen",
                          "cannot mutate 'm': it shares immutable 'ys'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_list_aug_mixed",
                                            "cannot extend List[int] with "
                                            "List[float]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_aug_immutable",
                          "cannot mutate 'a': it is immutable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_list_repeat_in_immutable",
                          "cannot mutate 'a': it is immutable"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_list_repeat_in_dunder",
                                            "mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_list_aug_in_dunder",
                                            "extend() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_center_int_fill",
                                            "center() cannot take int"));
}

/* The removing Set and Dict methods type as their Python results; a wrong
 * argument, an immutable or const receiver, a read-only dunder, a defer body
 * over an immutable alias and a shared Dict are each refused by name. */
void
test_tc_keyed_removers(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "keyed_removers_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_set_pop_arg",
                          "a set's pop() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "error_dict_pop_no_key",
            "a dict's pop() takes a key and an optional default"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_dict_pop_key_type",
                                            "pop() key expects str, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_dict_pop_default_type",
                          "pop() default expects int, got str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_popitem_arg",
                                            "popitem() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_popitem_on_set",
                          "Set[int] has no method 'popitem'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_discard_type",
                          "cannot discard str from a set of int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_discard_on_list",
                          "List[int] has no method 'discard'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_set_clear_arg",
                                            "clear() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_free_discard",
                                            "'discard' is a method"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_const_dict_pop",
                                            "cannot mutate the const 'C'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_immutable_dict_pop",
                          "cannot mutate 'd': it is immutable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_immutable_set_discard",
                          "cannot mutate 's': it is immutable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_immutable_dict_clear",
                          "cannot mutate 'd': it is immutable"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_dict_pop_in_dunder",
                                            "pop() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_set_discard_in_dunder",
                                            "discard() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_set_pop_in_dunder",
                                            "pop() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_popitem_in_dunder",
                                            "popitem() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_keyed_clear_in_dunder",
                                            "clear() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_set_discard_defer_frozen",
                          "cannot mutate 'm': it shares immutable 'ys'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_popitem_defer_frozen",
                          "cannot mutate 'm': it shares immutable 'ys'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_shared_dict_pop",
                                            "shared Dict has no method 'pop'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_popitem_frozen_alias",
                                            "cannot mutate"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_list_pop_three_args",
                                            "a list's pop() takes no "
                                            "argument or an index"));
}

/* Literal-only str.format() and `%` (gitea #1271): what the checker accepts,
 * and one row per refusal, each naming its problem. */
void
test_tc_format_literal_only(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "format_ok_types"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "format_late_ok"));
    /* an error in a later argument is reported before the ordering hint */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_types_msg("typecheck",
                                            "format_late_unknown_fn_rejected",
                                            "nosuch"));
    static const struct {
        const char *name;
        const char *msg;
    } rows[] = {
        {"format_nonliteral_rejected",
         "format() needs a string literal receiver"},
        {"percent_nonliteral_rejected",
         "'%' formatting needs a string literal on the left"},
        {"format_named_field_rejected", "supports only positional"},
        {"format_attr_field_rejected", "supports only positional"},
        {"format_conversion_rejected", "conversion is not supported"},
        {"format_nested_spec_rejected", "a nested '{' in a format spec"},
        {"format_too_few_args_rejected", "more fields than arguments"},
        {"format_unused_arg_rejected", "never used by the format string"},
        {"format_mixed_numbering_rejected", "cannot mix"},
        {"format_kwarg_rejected", "positional arguments only"},
        {"format_unterminated_rejected", "unterminated '{'"},
        {"format_single_close_rejected", "single '}'"},
        {"format_raw_literal_rejected", "plain \"...\" literal"},
        {"format_impure_reuse_rejected",
         "side effects must be used exactly once"},
        {"format_impure_reorder_rejected",
         "side effects must be used exactly once"},
        {"format_late_method_rejected", "bind the later argument"},
        {"format_late_call_after_field_rejected", "bind the later argument"},
        {"format_late_index_rejected", "bind the later argument"},
        {"format_late_call_result_rejected", "bind the later argument"},
        {"format_late_literal_rejected", "bind the later argument"},
        {"format_late_enum_str_call_rejected", "bind the later argument"},
        {"format_late_enum_str_index_rejected", "bind the later argument"},
        {"format_late_len_dunder_rejected", "bind the later argument"},
        {"percent_late_len_dunder_rejected", "bind the later argument"},
        {"format_late_user_len_rejected", "bind the later argument"},
        {"format_late_local_len_rejected", "bind the later argument"},
        {"format_late_param_len_rejected", "bind the later argument"},
        {"format_late_struct_len_rejected", "bind the later argument"},
        {"percent_late_call_result_rejected", "bind the later argument"},
        {"percent_late_method_rejected", "bind the later argument"},
        {"format_bad_spec_rejected", "type 'd' requires an int value"},
        {"percent_named_rejected", "'%(name)s' is not supported"},
        {"percent_too_few_rejected", "2 conversion(s) but 1 value(s)"},
        {"percent_too_many_rejected", "1 conversion(s) but 2 value(s)"},
        {"percent_plus_flag_rejected", "the '+' flag"},
        {"percent_star_width_rejected", "'*' width"},
        {"percent_repr_rejected", "'%r' conversion"},
        {"percent_char_rejected", "'%c' conversion"},
        {"percent_int_precision_rejected", "precision on '%d'"},
        {"percent_incomplete_rejected", "incomplete '%' format"},
        {"percent_computed_tuple_rejected", "bind the tuple to a name first"},
        {"percent_bad_arg_rejected", "type 'd' requires an int value"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].msg),
            rows[i].name);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_str_methods);
    RUN_TEST(test_tc_list_inplace);
    RUN_TEST(test_tc_list_search);
    RUN_TEST(test_tc_keyed_removers);
    RUN_TEST(test_tc_format_literal_only);
    return UNITY_END();
}
