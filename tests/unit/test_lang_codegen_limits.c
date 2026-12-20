/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_limits.c
 * @brief Each fixed language limit (velo/lang/lang_limits.h), AT the limit,
 * on both backends (gitea #1875, tests/lang_cases/codegen/99_limits).
 *
 * The checker refuses one past each (test_lang_typecheck_limits.c); here the
 * VM and the generated C must both RUN a program at it, with an absolute
 * stdout. One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* A select with 32 arms: the first ready arm in source order wins. */
void
test_limit_select_arms(void)
{
    assert_codegen_out("limit_select_arms_32", "0\n");
}

/* 32 defers armed at once run LIFO, at one level and across a nested block. */
void
test_limit_defers(void)
{
    static char want[1024];
    static char scoped[1024];
    size_t n = 0;
    size_t m = 0;
    for (int i = 31; i >= 0; i--) {
        n += (size_t)snprintf(want + n, sizeof want - n, "%d\n", i);
    }
    m += (size_t)snprintf(scoped + m, sizeof scoped - m, "99\n");
    for (int i = 31; i >= 0; i--) {
        m += (size_t)snprintf(scoped + m, sizeof scoped - m, "%d\n", i);
    }
    assert_codegen_out("limit_defers_32", want);
    assert_codegen_out("limit_defers_scoped_32", scoped);
    /* a transaction armed above 32 defers takes the native stack's extra slot
     */
    static char txn[1100];
    snprintf(txn, sizeof txn, "1\n%s", want);
    assert_codegen_out("limit_defers_32_txn", txn);
}

/* A method with 32 parameters, a lambda capturing 32 locals and a task with
 * 16 parameters. */
void
test_limit_params_and_captures(void)
{
    assert_codegen_out("limit_method_params_32", "496\n");
    assert_codegen_out("limit_lambda_captures_32", "496\n");
    assert_codegen_out("limit_task_params_16", "120\n");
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
    RUN_TEST(test_limit_select_arms);
    RUN_TEST(test_limit_defers);
    RUN_TEST(test_limit_params_and_captures);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
