/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_param.c
 * @brief `@param` on both backends (gitea #4,
 *        tests/lang_cases/codegen/99_param).
 *
 * The fold runs in the front end, so the VM and the generated C must print
 * the same values; the stdout is an ABSOLUTE expectation, so both going wrong
 * the same way still fails. The `--param` values themselves are pinned in
 * test_lang_param.c (the fold) and the system suite (the CLI). One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/param.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every type's default, a negated int and float, a str holding quotes and
 * braces (a literal, never an f-string), and a bool steering a branch. */
void
test_param_defaults(void)
{
    assert_codegen_out("param_defaults",
                       "1000\n-5\n2.5\n-0.5\na \"quoted\" {name}\nTrue\n"
                       "a \"quoted\" {name}: 499495 -1.25\n");
}

/* `--param` values, folded once into the loaded program both backends then
 * run: a negative int, a float, a str holding a quote, a backslash, a
 * newline, a tab and braces, and a bool. The native column's string literal
 * is the emitter's rendering of the folded lexeme, so a value that escaped
 * differently there would print differently from the VM. */
void
test_param_values(void)
{
    char *src = velo_case("codegen", "param_values");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_load_source_diags(NULL, src, strlen(src),
                                                       &loaded, NULL, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_params_t params;
    velo_lang_params_init(&params);
    const char *const args[] = {"n=-42", "scale=-2.5e1",
                                "label=a\"b\\c\nd\te{f}", "loud=True"};
    for (size_t i = 0; i < sizeof(args) / sizeof(args[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_params_add(&params, args[i], &diag),
            diag.msg);
    }
    rc = velo_lang_params_apply(loaded.merged, &params, &diag);
    velo_lang_params_destroy(&params);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    g_cg_expect_out = "-42\n-25\na\"b\\c\nd\te{f}\n"
                      "[\"a\\\"b\\\\c\\nd\\te{f}\"]\n12\nTrue\n";
    assert_codegen_prog(loaded.merged, "param_values");
    velo_lang_loaded_free(&loaded);
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_param_defaults);
    RUN_TEST(test_param_values);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
