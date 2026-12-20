/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_nocopy.c
 * @brief `@nocopy` (gitea #2151, DEC-NOCOPY-1): a marked struct, and any
 *        struct, sum or protocol value that can hold one, has no `.copy()`,
 *        through a generic too; the copy hints offer `mut` instead.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/nocopy.velo, the shared helpers in
 * lang_typecheck_harness.c. zlib's own streams are pinned by
 * test_lang_codegen_zlib.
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

/* Case @p name is refused with a message holding @p want. */
static void
assert_refused(const char *name, const char *want)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE, tc_case_types_msg("typecheck", name, want), name);
}

/* Every route to a second value over a marked struct's fields: the struct,
 * a holder (directly, through a List and a tuple, two levels down), a
 * generic task's and a generic struct's instance, a sum variant, a protocol
 * implementor, a narrowed optional, and the copy a helper makes each time a
 * loop calls it (the shape a run-time owner check could not catch: a dead
 * copy's address is reused by the next). */
static void
test_tc_nocopy_copy_refused(void)
{
    static const char *const own =
        "Tok is @nocopy: its state cannot be shared by two values, so it has "
        "no .copy() -- make another";
    assert_refused("nocopy_direct_rejected", own);
    assert_refused("nocopy_holder_rejected",
                   "Holder has no .copy(): it holds Tok, which is @nocopy");
    assert_refused("nocopy_deep_holder_rejected",
                   "Outer has no .copy(): it holds Tok, which is @nocopy");
    assert_refused("nocopy_generic_task_rejected", own);
    assert_refused("nocopy_generic_struct_rejected",
                   "Box[Tok] has no .copy(): it holds Tok, which is @nocopy");
    assert_refused("nocopy_sum_rejected",
                   "Either has no .copy(): it can hold Tok, which is @nocopy");
    assert_refused("nocopy_protocol_rejected",
                   "Getter has no .copy(): it can hold Tok, which is @nocopy");
    assert_refused("nocopy_optional_rejected", own);
    assert_refused("nocopy_loop_copy_rejected", own);
    /* The deferred walk: only Box's recorded instance holds a Tok. */
    assert_refused("nocopy_generic_implementor_rejected",
                   "Getter has no .copy(): an instance of it holds a @nocopy "
                   "struct");
}

/* Aliasing, a `mut` parameter's round trip, a List or Dict copy (its
 * elements are shared, not split), a deep copy, an unmarked struct and a
 * copied struct holding a Chan of marked structs (the walk stops at a Chan)
 * all stay legal. */
static void
test_tc_nocopy_controls_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nocopy_controls_ok"));
}

/* The frozen-value diagnostics offer `mut` and say why no copy is offered,
 * where an ordinary value's offer a `.copy()`. */
static void
test_tc_nocopy_hints(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg_without(
                              "typecheck", "nocopy_hint_frozen",
                              "declare `mut t: Tok` (a @nocopy value has no "
                              "copy)",
                              ".copy()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg_without(
                              "typecheck", "nocopy_hint_pass",
                              "declare `mut t: Tok` (a @nocopy value has no "
                              "copy)",
                              ".copy()"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "nocopy_hint_capture",
                                  "cannot mutate match capture 'c': a @nocopy "
                                  "value has no copy",
                                  ".copy()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg_without(
                              "typecheck", "nocopy_hint_store",
                              "declare `mut t: Tok` (a @nocopy value has no "
                              "copy)",
                              ".copy()"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "nocopy_hint_key_mut",
                                  "it is `mut`; declare 'k' without `mut` (a "
                                  "@nocopy value has no copy)",
                                  ".copy()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg_without(
                              "typecheck", "nocopy_hint_key_param",
                              "it is the caller's object (a @nocopy value has "
                              "no copy)",
                              ".copy()"));
}

/* The decorator's surface: a struct's, and argless. */
static void
test_tc_nocopy_surface(void)
{
    assert_refused("nocopy_on_enum_rejected",
                   "'@nocopy' cannot be used here: it belongs above the "
                   "struct it decorates");
    assert_refused("nocopy_with_args_rejected",
                   "'@nocopy' takes exactly 0 arguments");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_nocopy_copy_refused);
    RUN_TEST(test_tc_nocopy_controls_ok);
    RUN_TEST(test_tc_nocopy_hints);
    RUN_TEST(test_tc_nocopy_surface);
    return UNITY_END();
}
