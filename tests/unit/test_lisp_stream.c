/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lisp_stream.c
 * @brief Unit tests for the streaming Lisp eval task (phase 6c).
 *
 * The task is driven directly (no engine): source is injected into its mailbox
 * as envelopes and its run_fn is called until it parks (BLOCKED_RECEIVE,
 * waiting for input) or completes (SUCCESS) — exercising the
 * mailbox-consumption and incremental-evaluation paths the scheduler would
 * otherwise drive.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/formats/lisp.h"
#include "velo/formats/lisp_session.h"
#include "velo/mailbox.h"
#include "velo/task.h"
#include "velo/types.h"

#include "unity.h"

static velo_lisp_session_t *g_session;
static velo_lisp_stream_t *g_stream;

void
setUp(void)
{
    g_session = velo_lisp_session_create();
    g_stream = velo_lisp_stream_create(g_session);
}

void
tearDown(void)
{
    velo_lisp_stream_destroy(g_stream);
    velo_lisp_session_destroy(g_session);
}

/* Injects one envelope into the stream's mailbox (the test-side producer, the
 * way test_json_parser does — production would use velo_task_send). */
static void
send(int message_type, const char *bytes)
{
    velo_message_envelope_t *env = malloc(sizeof(*env));
    TEST_ASSERT_NOT_NULL(env);
    env->message_type = message_type;
    env->target_task_id = 0;
    env->sender_task_id = 0;
    size_t n = bytes != NULL ? strlen(bytes) : 0;
    if (n > VELO_CONFIG_PAYLOAD_MAX) {
        n = VELO_CONFIG_PAYLOAD_MAX;
    }
    if (n > 0) {
        memcpy(env->payload, bytes, n);
    }
    env->payload_size = n;

    velo_task_mailbox_t *mbox =
        velo_task_mailbox_of(velo_lisp_stream_header(g_stream));
    mbox->storage[mbox->tail & mbox->mask] = env;
    mbox->tail++;
}

/* Drives the task through evaluation-budget yields until it parks for input or
 * completes; returns that terminal status for the current input. */
static velo_task_status_t
drive(void)
{
    /* NOT velo_task_drive: this loop runs the stream until it SETTLES —
     * including settling into BLOCKED_RECEIVE (parked for the next envelope),
     * which the drive-to-completion contract refuses by design. */
    velo_task_header_t *self = velo_lisp_stream_header(g_stream);
    velo_task_status_t st;
    int guard = 0;
    do {
        st = self->run_fn(self);
        if (++guard > 1000000) {
            TEST_FAIL_MESSAGE("stream did not settle");
        }
    } while (st == VELO_TASK_STATUS_YIELD);
    return st;
}

static int64_t
result_fixnum(void)
{
    return lisp_fixnum_value(velo_lisp_stream_result(g_stream));
}

/* A whole form delivered then finished evaluates to its value. */
void
test_stream_single_form(void)
{
    send(VELO_LISP_MSG_SOURCE, "(+ 1 2 3)");
    send(VELO_LISP_MSG_EOF, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive());
    TEST_ASSERT_FALSE(velo_lisp_stream_failed(g_stream));
    TEST_ASSERT_EQUAL_INT64(6, result_fixnum());
}

/* A form split across envelopes: the task parks for input between chunks, then
 * completes once the rest (and EOF) arrive. */
void
test_stream_form_split_across_envelopes(void)
{
    send(VELO_LISP_MSG_SOURCE, "(+ 1");
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, drive());

    send(VELO_LISP_MSG_SOURCE, " 2 3)");
    send(VELO_LISP_MSG_EOF, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive());
    TEST_ASSERT_EQUAL_INT64(6, result_fixnum());
}

/* Multiple forms in one stream; defines persist into later forms. */
void
test_stream_multiple_forms_persist_defines(void)
{
    send(VELO_LISP_MSG_SOURCE, "(define x 10) (define y 32) (+ x y)");
    send(VELO_LISP_MSG_EOF, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive());
    TEST_ASSERT_EQUAL_INT64(42, result_fixnum());
}

/* Forms arriving one per envelope are evaluated incrementally: a define is
 * applied before the form that uses it has even been delivered. */
void
test_stream_incremental_evaluation(void)
{
    send(VELO_LISP_MSG_SOURCE, "(define a 5) ");
    /* The define is evaluated now; with no complete next form the task parks.
     */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, drive());
    TEST_ASSERT_FALSE(velo_lisp_stream_failed(g_stream));

    send(VELO_LISP_MSG_SOURCE, "(* a a)");
    send(VELO_LISP_MSG_EOF, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive());
    TEST_ASSERT_EQUAL_INT64(25, result_fixnum());
}

/* A form evaluating to a heap value must survive the collection that runs at
 * the form boundary: the result is rooted alongside the session env, not just
 * what the env reaches. Build a list long enough to cross the GC threshold so a
 * collection actually fires. Without rooting the result this is a
 * use-after-free (the returned list is collected) — caught here, especially
 * under ASan. */
void
test_stream_heap_result_survives_gc(void)
{
    send(VELO_LISP_MSG_SOURCE, "(define b (lambda (n acc)"
                               " (if (< n 1) acc (b (- n 1) (cons n acc)))))"
                               "(b 2000 nil)");
    send(VELO_LISP_MSG_EOF, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive());
    TEST_ASSERT_FALSE(velo_lisp_stream_failed(g_stream));

    lisp_value_t r = velo_lisp_stream_result(g_stream);
    TEST_ASSERT_TRUE(lisp_is_cons(r));
    TEST_ASSERT_EQUAL_INT64(1, lisp_fixnum_value(lisp_car(r)));
    int count = 0;
    for (lisp_value_t e = r; lisp_is_cons(e); e = lisp_cdr(e)) {
        count++;
    }
    TEST_ASSERT_EQUAL_INT(2000, count); /* walks every cons: an ASan tripwire */
}

/* An unterminated form once finished is a parse error, reported via the failed
 * flag (the task still completes cleanly). */
void
test_stream_unterminated_is_failure(void)
{
    send(VELO_LISP_MSG_SOURCE, "(+ 1 2");
    send(VELO_LISP_MSG_EOF, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive());
    TEST_ASSERT_TRUE(velo_lisp_stream_failed(g_stream));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_stream_single_form);
    RUN_TEST(test_stream_form_split_across_envelopes);
    RUN_TEST(test_stream_multiple_forms_persist_defines);
    RUN_TEST(test_stream_incremental_evaluation);
    RUN_TEST(test_stream_heap_result_survives_gc);
    RUN_TEST(test_stream_unterminated_is_failure);
    return UNITY_END();
}
