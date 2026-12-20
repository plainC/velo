/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_time.c
 * @brief The `time` stdlib module's `time.sleep(d)` on both backends (gitea
 *        #1984; tests/lang_cases/codegen/169_time.velo).
 *
 * Each run row compiles the case to C, runs it and compares it to the VM, and
 * its stdout is an ABSOLUTE expectation. The emit row reads the C: a statement
 * `time.sleep(d)` is the timer park itself, never a call of the module's task.
 * The instants are pinned under virtual time by the ctest time_tests. One of
 * the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/loader.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

/* The emitted C of the codegen case @p name, loaded as the driver loads a
 * file (so `import time` resolves). The caller frees it. */
static char *
emit_loaded_case(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_load_source_diags(NULL, src, strlen(src),
                                                       &loaded, NULL, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, sink, NULL));
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_END));
    long sz = ftell(sink);
    TEST_ASSERT_TRUE(sz > 0);
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_SET));
    char *text = malloc((size_t)sz + 1);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_EQUAL_size_t((size_t)sz, fread(text, 1, (size_t)sz, sink));
    text[sz] = '\0';
    fclose(sink);
    return text;
}

/* How many times @p needle occurs in @p hay. */
static int
count_of(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *at = strstr(hay, needle); at != NULL;
         at = strstr(at + 1, needle)) {
        n++;
    }
    return n;
}

/* The case's ten statement sleeps are ten timer parks, and the module's task
 * is never emitted: nothing calls it. */
void
test_time_sleep_lowers_to_the_park(void)
{
    char *c = emit_loaded_case("time_sleep_block_contexts");
    TEST_ASSERT_EQUAL_INT(10, count_of(c, "velo_task_sleep_ms(velo__self"));
    TEST_ASSERT_NULL(strstr(c, "time___M___sleep"));
    free(c);
}

/* A spawn and an expression-position call reach the module's task. */
void
test_time_sleep_not_a_statement_runs_the_task(void)
{
    char *c = emit_loaded_case("time_sleep_spawned_and_in_an_expression");
    TEST_ASSERT_NOT_NULL(strstr(c, "time___M___sleep"));
    free(c);
}

#if VELO_CG_RUNS

void
test_time_sleep_block_contexts(void)
{
    assert_codegen_out("time_sleep_block_contexts", "a\nb\n7\ndone 5\nf\n");
}

void
test_time_sleep_select_cancel_deadline(void)
{
    assert_codegen_out("time_sleep_select_cancel_deadline",
                       "asleep\n0\nasleep\n0\n");
}

void
test_time_sleep_spawned_and_in_an_expression(void)
{
    assert_codegen_out("time_sleep_spawned_and_in_an_expression",
                       "spawned\nexpr None\n");
}

void
test_time_sleep_imported_names(void)
{
    assert_codegen_out("time_sleep_imported_names", "a\nb\nc\n");
}

void
test_user_task_named_sleep(void)
{
    assert_codegen_out("user_task_named_sleep",
                       "own sleep 3\nown sleep 4\n8\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_time_sleep_lowers_to_the_park);
    RUN_TEST(test_time_sleep_not_a_statement_runs_the_task);
#if VELO_CG_RUNS
    RUN_TEST(test_time_sleep_block_contexts);
    RUN_TEST(test_time_sleep_select_cancel_deadline);
    RUN_TEST(test_time_sleep_spawned_and_in_an_expression);
    RUN_TEST(test_time_sleep_imported_names);
    RUN_TEST(test_user_task_named_sleep);
#endif
    return UNITY_END();
}
