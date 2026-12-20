/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lisp_session.c
 * @brief Unit tests for the persistent Lisp session (phase 3b).
 *
 * Verifies that a session's heap and global environment persist across separate
 * velo_lisp_session_eval calls, so definitions made earlier remain visible.
 */

#include <stdio.h>
#include <string.h>

#include "velo/formats/lisp_session.h"

#include "unity.h"

static velo_lisp_session_t *g_session;

void
setUp(void)
{
    g_session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(g_session);
}

void
tearDown(void)
{
    velo_lisp_session_destroy(g_session);
    g_session = NULL;
}

/* Evaluate one line against the shared session, returning its captured output.
 */
static void
eval(const char *src, char *dst, size_t dstcap)
{
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lisp_session_eval(g_session, src, out, 1000000u);
    fflush(out);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t n = fread(dst, 1, dstcap - 1, out);
    dst[n] = '\0';
    fclose(out);
}

void
test_define_persists_across_evals(void)
{
    char buf[128];
    eval("(define x 10)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("x\n", buf); /* define returns the symbol */
    eval("(+ x 5)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("15\n", buf); /* x is still bound */
}

void
test_defined_function_persists(void)
{
    char buf[128];
    eval("(define inc (lambda (n) (+ n 1)))", buf, sizeof(buf));
    eval("(inc 41)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("42\n", buf);
}

void
test_redefinition_takes_effect(void)
{
    char buf[128];
    eval("(define x 1)", buf, sizeof(buf));
    eval("(define x 2)", buf, sizeof(buf));
    eval("x", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("2\n", buf);
}

void
test_fresh_session_has_no_prior_bindings(void)
{
    char buf[128];
    eval("(define y 7)", buf, sizeof(buf));

    /* A separate session must not see the other's definitions. */
    velo_lisp_session_t *other = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(other);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lisp_session_eval(other, "y", out, 1000000u);
    fflush(out);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    char ob[128];
    size_t n = fread(ob, 1, sizeof(ob) - 1, out);
    ob[n] = '\0';
    fclose(out);
    velo_lisp_session_destroy(other);

    TEST_ASSERT_NOT_NULL(strstr(ob, "error")); /* y is unbound in `other` */
}

void
test_gc_keeps_session_bounded(void)
{
    /* Each eval allocates throwaway conses (the read form + the list result).
     * With the GC reclaiming them between evals, the live-object count stays
     * bounded instead of growing with the number of evals. */
    char buf[128];
    for (int i = 0; i < 5000; i++) {
        eval("(list 1 2 3 4 5)", buf, sizeof(buf));
    }
    size_t count = velo_lisp_session_object_count(g_session);
    /* Without a GC this would be tens of thousands of objects. */
    TEST_ASSERT_LESS_THAN_size_t(4096, count);
}

void
test_gc_preserves_live_bindings(void)
{
    /* A define must survive collections triggered by later throwaway evals. */
    char buf[128];
    eval("(define sq (lambda (n) (* n n)))", buf, sizeof(buf));
    for (int i = 0; i < 3000; i++) {
        eval("(list 1 2 3 4 5)", buf, sizeof(buf));
    }
    eval("(sq 9)", buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("81\n", buf); /* sq was not collected */
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_define_persists_across_evals);
    RUN_TEST(test_defined_function_persists);
    RUN_TEST(test_redefinition_takes_effect);
    RUN_TEST(test_fresh_session_has_no_prior_bindings);
    RUN_TEST(test_gc_keeps_session_bounded);
    RUN_TEST(test_gc_preserves_live_bindings);
    return UNITY_END();
}
