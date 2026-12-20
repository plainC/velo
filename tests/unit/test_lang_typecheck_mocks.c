/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_mocks.c
 * @brief `testing.Mock[P]` (gitea #13 S2, DEC-TEST-6, -31, -32, -33): the
 * checker's recording fake for a protocol is typed, satisfies P, and is
 * refused for a `self` slot, a non-protocol, constructor arguments, a
 * mistyped script, a misspelled slot and a parameter it cannot deep-copy.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/mocks.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/types.h"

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

void
test_tc_mock_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_loaded("typecheck", "mock_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "mock_dotted_ok"));
}

void
test_tc_mock_rejections(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "mock_self_slot_rejected",
                           "Mock[Mk13View]: slot 'show' takes `self`, so a "
                           "mock cannot record its calls; a mocked slot is "
                           "spelled `mut self`"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "mock_not_protocol_rejected",
                                             "Mock[...] takes a protocol"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "mock_ctor_args_rejected",
                           "Mock[Mk13Clock]() takes no arguments: script it "
                           "through `returns`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "mock_script_type_rejected",
                           "cannot assign List[str] to a field of type "
                           "List[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "mock_unknown_slot_rejected",
                           "Mock[Mk13Clock].calls has no field 'later'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "mock_unrecordable_param_rejected",
                           "Mock[Mk13Greeter]: slot 'greet' takes 'who' "
                           "immutably at a type a mock cannot deep-copy, so "
                           "it cannot record it"));
}

/* How many of @p name's diagnostics mention testing's Recorder. */
static int
recorder_notes(const char *name)
{
    velo_lang_diag_list_t diags = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded_diags("typecheck", name, &diags));
    int n = 0;
    for (size_t i = 0; i < diags.count; i++) {
        if (strstr(diags.items[i].msg, "'Recorder'") != NULL) {
            n++;
        }
    }
    velo_lang_diag_list_destroy(&diags);
    return n;
}

/* An imported module's unused generic is noted only when the program named
 * it: `from testing import Mock` says nothing about Recorder. */
void
test_tc_mock_dead_generic_note(void)
{
    TEST_ASSERT_EQUAL_INT(0, recorder_notes("mock_import_no_recorder_note"));
    TEST_ASSERT_EQUAL_INT(1, recorder_notes("recorder_imported_unused_notes"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_mock_ok);
    RUN_TEST(test_tc_mock_rejections);
    RUN_TEST(test_tc_mock_dead_generic_note);
    return UNITY_END();
}
