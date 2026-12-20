/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_del.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the `del` statement (gitea #1022, #1270) and slice assignment (gitea #1270).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/del.velo, the shared helpers in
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

/* `del d[k]` (gitea #1022): v1 deletes one Dict entry through a `mut` root;
 * every other target is refused by name with what v1 supports. */
void
test_tc_del(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "del_ok"));
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"del_name_rejected", "cannot del the name 'x': del supports a Dict "
                              "entry `del d[k]`, a List element `del xs[i]` "
                              "and a List slice `del xs[a:b]`"},
        {"del_list_immutable_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"del_slice_immutable_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"del_list_index_type_rejected", "a list index must be an integer"},
        {"del_index_bool_rejected", "a list index must be an integer, got "
                                    "bool"},
        {"del_slice_bound_type_rejected", "a slice bound must be an integer"},
        {"del_slice_step_zero_rejected", "a slice step may not be zero"},
        {"del_slice_dict_rejected", "cannot del a slice of Dict[int, int]"},
        {"del_list_const_rejected", "cannot mutate the const 'C'"},
        {"del_slice_const_rejected", "cannot mutate the const 'C'"},
        {"del_set_rejected", "cannot del from a Set: del supports a Dict "
                             "entry"},
        {"del_attr_rejected", "cannot del the attribute 'x': del supports"},
        {"del_multi_rejected", "del takes one target: del supports a Dict "
                               "entry"},
        {"del_key_type_rejected", "dict key expects str, got int"},
        {"del_immutable_rejected",
         "cannot mutate 'd': it is immutable (declare it `mut`)"},
        {"del_const_rejected", "cannot mutate the const 'C'"},
        {"del_str_rejected", "cannot del an element of str: del supports"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* `xs[a:b:k] = ys` (gitea #1270): a List of the same element type into a
 * `mut` List; every other shape is refused by name. */
void
test_tc_slice_assign(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"slice_assign_immutable_rejected",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"slice_assign_const_rejected", "cannot mutate the const 'C'"},
        {"slice_assign_aug_rejected", "a slice takes only plain `=`"},
        {"slice_assign_str_rejected",
         "slice assignment requires a List, got str (a str is immutable)"},
        {"slice_assign_elem_rejected", "cannot assign List[str] to a slice of "
                                       "List[int]"},
        {"slice_assign_float_list_rejected",
         "cannot assign List[int] to a slice of List[float]"},
        {"slice_assign_not_list_rejected", "cannot assign int to a slice of "
                                           "List[int]"},
        {"slice_assign_bound_type_rejected", "a slice bound must be an "
                                             "integer"},
        {"slice_assign_step_zero_rejected", "a slice step may not be zero"},
        {"slice_assign_shared_rejected", "cannot assign to a slice of shared "
                                         "List[int]"},
        {"slice_assign_bool_bound_rejected", "a slice bound must be an "
                                             "integer, got bool"},
        {"slice_assign_frozen_param_rejected", "store a `.deepcopy()`"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_del);
    RUN_TEST(test_tc_slice_assign);
    return UNITY_END();
}
