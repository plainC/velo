/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_variant_patterns.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the variant pattern `case V as v:` over a sum subject binds the matched
 * object at the variant's type, and `@derive[iter]` edges of a sum holding
 * the struct, which the synthesized walk follows through it (gitea #1779).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/variant_patterns.velo, the shared helpers in
 * lang_typecheck_harness.c. Both backends running it are pinned by
 * test_lang_codegen_match.c.
 */

#include "velo/types.h" /* velo_error_code_t */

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

/* The binding is at the VARIANT's type, top-level and nested, with a guard
 * reading it, and one name may be bound at two variants by two arms; it
 * follows the capture's definite-assignment rule after the match; and a
 * generic body takes it in every clone (a dead arm where A cannot be). */
static void
test_tc_variant_pat_accepted(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "variant_pat_binds_the_variant"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "variant_pat_nested_and_guarded"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "variant_pat_read_where_every_path_bound"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "variant_pat_generic_clone"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "variant_pat_on_a_fallible_result"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "variant_pat_on_a_protocol_subject"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "fallible_optional_capture_narrowed"));
}

/* What the form refuses: a subject that is no sum, a struct that is no
 * variant, a read after the match where another arm did not bind it, an
 * or-pattern alternative, and a write
 * through the binding (a match capture is read-only). */
static void
test_tc_variant_pat_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "variant_pat_needs_a_sum_subject",
                          "'A' is a struct: `A as <name>` tests a variant of "
                          "a sum or protocol subject, and this one is A"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "variant_pat_not_a_variant",
                          "'C' is not a variant of sum type AB, so `C as "
                          "<name>` can never match"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "variant_pat_read_after_match_unbound",
                          "'p' may be used before it is assigned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "variant_pat_not_in_an_or",
                          "an or-pattern alternative cannot hold an `as` "
                          "pattern"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "variant_pat_fallible_guarded_is_not_total",
                          "matching a fallible result (int ! Bad) must handle "
                          "every error type; 'Bad' has no UNCONDITIONAL arm "
                          "(a guard, refinement or literal field can fail)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "variant_pat_fallible_not_the_error",
                          "matching a fallible result (int ! Bad) must handle "
                          "every error type; 'Bad' has no UNCONDITIONAL arm "
                          "(a guard, refinement or literal field can fail)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "variant_pat_fallible_nested_struct_is_refused",
            "'Inner' is a struct: `Inner as <name>` tests a "
            "variant of a sum or protocol subject, and this one is Inner"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "fallible_optional_capture_not_narrowed",
                          "augmented assignment requires numbers"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "variant_pat_protocol_non_satisfier",
                          "'Other' does not satisfy protocol Shape, so `Other "
                          "as <name>` can never match"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "variant_pat_capture_is_read_only",
                                            "cannot mutate match capture 'p'"));
}

/* An unguarded arm per variant of a sum plus an unguarded `case None:` is a
 * total match (gitea #1840); a missing variant, a guarded None arm and a
 * guarded or literal-field variant arm are not, so a function ending there
 * still reaches its end. */
static void
test_tc_sum_match_total(void)
{
    static const char k_falls_off[] =
        "task 'f' can reach the end of its body without returning a value";
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "sum_match_total_with_none_arm"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "sum_match_missing_variant_not_total",
                          k_falls_off));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "sum_match_guarded_none_not_total",
                                            k_falls_off));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "sum_match_guarded_variant_not_total",
                          k_falls_off));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "sum_match_literal_field_not_total",
                                            k_falls_off));
}

/* gitea #1995: a match over a tuple whose arms together cover every value of
 * every position (sum variants and None, enum members, True and False) is
 * total; a missing combination, a `@flags` enum, a guard, a literal field
 * and a refinement capture leave a path through. */
static void
test_tc_tuple_match_total(void)
{
    static const char *const k_not_total[] = {
        "tuple_match_none_position_missing",
        "tuple_match_bool_missing",
        "tuple_match_enum_member_missing",
        "tuple_match_flags_enum_not_total",
        "tuple_match_guarded_not_total",
        "tuple_match_literal_field_not_total",
        "tuple_match_refinement_not_total",
        "tuple_match_struct_none_missing",
        "tuple_match_optional_field_not_total",
    };
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tuple_match_total_sums"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "tuple_match_total_enum_bool"));
    for (size_t i = 0; i < sizeof k_not_total / sizeof k_not_total[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", k_not_total[i],
                              "task 'f' can reach the end of its body without "
                              "returning a value"),
            k_not_total[i]);
    }
}

/* `@derive[iter]` takes an edge of a sum holding the struct (inferred), and
 * refuses `@edges` naming a sum field whose sum does not hold it. */
static void
test_tc_iter_sum_edges(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "iter_sum_edge_inferred"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "iter_edges_sum_without_the_struct",
                          "'@edges' on 'N': field 'other' is not a 'N', a sum "
                          "holding it, or a List of either"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_variant_pat_accepted);
    RUN_TEST(test_tc_variant_pat_rejected);
    RUN_TEST(test_tc_iter_sum_edges);
    RUN_TEST(test_tc_sum_match_total);
    RUN_TEST(test_tc_tuple_match_total);
    return UNITY_END();
}
