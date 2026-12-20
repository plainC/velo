/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_eval_command.c
 * @brief Integration tests for the `eval`/`lisp` shell builtin (phase 3a).
 *
 * Runs command lines through velo_apps_builtin_run against the
 * apps-layer builtin table (exercising shell + apps + lib together) and
 * captures the output via a tmpfile, asserting the rendered result or
 * diagnostic.
 */

#include <stdio.h>
#include <string.h>

#include "velo/apps/builtins.h"
#include "velo/formats/lisp_repl.h"

#include "shell_command.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
    /* `eval` keeps a lazily-created process-wide session; reset it between
     * cases so persistent definitions do not leak across tests (and to free
     * it cleanly under the leak sanitizer). */
    velo_apps_shutdown();
}

/* Run one command line through the builtin dispatch table, capturing output. */
static void
dispatch(const char *line, char *dst, size_t dstcap)
{
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    shell_command_run(out, 1, line);
    fflush(out);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t n = fread(dst, 1, dstcap - 1, out);
    dst[n] = '\0';
    fclose(out);
}

void
test_eval_arithmetic(void)
{
    char buf[256];
    dispatch("eval (+ 1 2)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("3\n", buf);
}

void
test_eval_nested(void)
{
    char buf[256];
    dispatch("eval (* (+ 1 2) (- 10 4))", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("18\n", buf);
}

void
test_eval_multiple_forms_share_line_state(void)
{
    /* define earlier in the line is visible to a later form (shared heap). */
    char buf[256];
    dispatch("eval (define x 10) (+ x 5)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("15\n", buf);
}

void
test_eval_state_persists_across_lines(void)
{
    /* Phase 3b: a define on one command line is visible on the next, because
     * `eval` runs against a persistent session. */
    char buf[256];
    dispatch("eval (define greeting 7)", buf, sizeof(buf));
    dispatch("eval (* greeting 6)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("42\n", buf);
}

void
test_eval_quote_list(void)
{
    char buf[256];
    dispatch("eval '(1 2 3)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("(1 2 3)\n", buf);
}

void
test_eval_usage_when_empty(void)
{
    char buf[256];
    dispatch("eval", buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "usage"));
}

void
test_eval_syntax_error(void)
{
    char buf[256];
    dispatch("eval (+ 1 2", buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "syntax error"));
}

void
test_eval_runtime_error(void)
{
    char buf[256];
    dispatch("eval (car 5)", buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "error"));
}

void
test_eval_unbound_symbol(void)
{
    char buf[256];
    dispatch("eval nope", buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "error"));
}

/*
 * A non-terminating program must abort at the step ceiling, not hang. The
 * helper is driven directly with a tiny ceiling so the test stays fast and
 * deterministic (the `eval` command itself uses VELO_LISP_REPL_MAX_STEPS).
 */
void
test_eval_step_ceiling_aborts_runaway(void)
{
    lisp_heap_t heap;
    lisp_heap_init(&heap);

    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lisp_repl_status_t status = velo_lisp_eval_to_stream(
        &heap, "(define f (lambda () (f))) (f)", out, 1000);
    TEST_ASSERT_EQUAL_INT(VELO_LISP_REPL_STEP_LIMIT, status);

    fflush(out);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    char buf[256];
    size_t n = fread(buf, 1, sizeof(buf) - 1, out);
    buf[n] = '\0';
    fclose(out);
    TEST_ASSERT_NOT_NULL(strstr(buf, "exceeded"));

    lisp_heap_destroy(&heap);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_eval_arithmetic);
    RUN_TEST(test_eval_nested);
    RUN_TEST(test_eval_multiple_forms_share_line_state);
    RUN_TEST(test_eval_state_persists_across_lines);
    RUN_TEST(test_eval_quote_list);
    RUN_TEST(test_eval_usage_when_empty);
    RUN_TEST(test_eval_syntax_error);
    RUN_TEST(test_eval_runtime_error);
    RUN_TEST(test_eval_unbound_symbol);
    RUN_TEST(test_eval_step_ceiling_aborts_runaway);
    return UNITY_END();
}
