/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_logging.c
 * @brief The checker's hints for Python's `logging` spellings (gitea #1452
 * L2): a camelCase call names the snake_case task, `%`-args name the
 * f-string, and neither hint reaches a call it does not describe.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/logging_hints.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>

#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */

#include "lang_typecheck_harness.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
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
test_tc_logging_hints(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"camel_get_logger_rejected",
         "module 'logging' has no task or struct 'getLogger'; velo spells "
         "'getLogger' as 'get_logger' (snake_case)"},
        {"camel_basic_config_rejected",
         "velo spells 'basicConfig' as 'basic_config' (snake_case)"},
        {"percent_args_module_rejected",
         "too many positional arguments (expected 1); format the message "
         "with an f-string, f\"x={x}\""},
        {"percent_args_method_rejected",
         "method 'info' expects 1 argument(s), got 2; format the message "
         "with an f-string, f\"x={x}\""},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* The checker's whole message for case @p name, which must be refused. */
static void
assert_loaded_msg_is(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("typecheck", name, &loaded, NULL), name);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, name);
    TEST_ASSERT_EQUAL_STRING(want, diag.msg);
}

/* The hints describe only what they name: a non-logging surplus argument and
 * a camelCase name with no snake_case twin get the plain message. */
void
test_tc_logging_hints_stay_put(void)
{
    assert_loaded_msg_is("percent_args_elsewhere_no_hint",
                         "too many positional arguments (expected 2)");
    assert_loaded_msg_is("camel_unknown_no_hint",
                         "module 'logging' has no task or struct 'setLevel'");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_logging_hints);
    RUN_TEST(test_tc_logging_hints_stay_put);
    return UNITY_END();
}
