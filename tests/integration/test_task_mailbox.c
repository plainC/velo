/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_mailbox.c
 * @brief Integration tests for the per-task mailbox and JSON parser pipeline.
 *
 * Verifies that JSON fragments delivered into a task mailbox are consumed
 * correctly by velo_json_parser_run: partial input triggers YIELD with
 * preserved coroutine state, and a complete document resolves to SUCCESS.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/formats/json.h"
#include "velo/mailbox.h"
#include "velo/task.h"

#include "unity.h"

/* ========================================================================== */
/* Fixtures                                                                   */
/* ========================================================================== */

static velo_json_task_t g_task;

/* Two-fragment JSON document: { "status": "complete" } */
static const char FRAG1[] = "{ \"status\": ";
static const char FRAG2[] = "\"complete\" }";

void
setUp(void)
{
    memset(&g_task, 0, sizeof(g_task));
    g_task.header.base.run_fn = velo_json_parser_run;
    g_task.header.base.tier = VELO_TASK_TIER_MESSAGING;
    velo_task_mailbox_init(&g_task.header.mailbox);
}

void
tearDown(void)
{
    velo_task_mailbox_drain(&g_task.header.mailbox);
    velo_task_mailbox_destroy(&g_task.header.mailbox);
    /* The parser provisions its stacks on first run; this hand-driven task is
     * never velo_task_destroy'd, so reclaim them here. NULL-safe. */
    velo_task_storage_release(&g_task.header.base);
}

/* ========================================================================== */
/* Helpers                                                                    */
/* ========================================================================== */

/* Appends one heap-allocated envelope to the task mailbox. */
static void
deliver_fragment(const char *data, size_t len)
{
    velo_message_envelope_t *env = malloc(sizeof(velo_message_envelope_t));
    TEST_ASSERT_NOT_NULL(env);
    memset(env, 0, sizeof(*env));
    memcpy(env->payload, data, len);
    env->payload_size = len;
    velo_task_mailbox_t *mbox = &g_task.header.mailbox;
    mbox->storage[mbox->tail & mbox->mask] = env;
    mbox->tail++;
}

/* ========================================================================== */
/* Mailbox                                                                    */
/* ========================================================================== */

void
test_mailbox_empty_after_init(void)
{
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_task.header.mailbox));
}

void
test_mailbox_not_empty_after_delivery(void)
{
    deliver_fragment(FRAG1, sizeof(FRAG1) - 1);
    TEST_ASSERT_FALSE(velo_task_mailbox_is_empty(&g_task.header.mailbox));
}

/* ========================================================================== */
/* JSON parser pipeline                                                       */
/* ========================================================================== */

void
test_json_parser_run_fn_is_set(void)
{
    TEST_ASSERT_NOT_NULL(g_task.header.base.run_fn);
}

void
test_json_parser_yields_on_partial_input(void)
{
    deliver_fragment(FRAG1, sizeof(FRAG1) - 1);
    velo_task_status_t status = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, status);
}

void
test_json_parser_state_preserved_across_yield(void)
{
    /* Partial input yields mid-structure; the parser's (runtime-provisioned)
     * state/data stacks persist across the yield, so delivering the rest and
     * resuming completes the document rather than restarting. */
    deliver_fragment(FRAG1, sizeof(FRAG1) - 1);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD,
                          g_task.header.base.run_fn(&g_task.header.base));
    deliver_fragment(FRAG2, sizeof(FRAG2) - 1);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          g_task.header.base.run_fn(&g_task.header.base));
}

void
test_json_parser_succeeds_on_complete_input(void)
{
    deliver_fragment(FRAG1, sizeof(FRAG1) - 1);
    g_task.header.base.run_fn(&g_task.header.base);
    deliver_fragment(FRAG2, sizeof(FRAG2) - 1);
    velo_task_status_t status = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, status);
}

void
test_json_parser_key_count(void)
{
    deliver_fragment(FRAG1, sizeof(FRAG1) - 1);
    g_task.header.base.run_fn(&g_task.header.base);
    deliver_fragment(FRAG2, sizeof(FRAG2) - 1);
    g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_UINT32(1, g_task.verified_keys_count);
}

void
test_json_parser_value_count(void)
{
    deliver_fragment(FRAG1, sizeof(FRAG1) - 1);
    g_task.header.base.run_fn(&g_task.header.base);
    deliver_fragment(FRAG2, sizeof(FRAG2) - 1);
    g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_UINT32(1, g_task.verified_values_count);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_mailbox_empty_after_init);
    RUN_TEST(test_mailbox_not_empty_after_delivery);

    RUN_TEST(test_json_parser_run_fn_is_set);
    RUN_TEST(test_json_parser_yields_on_partial_input);
    RUN_TEST(test_json_parser_state_preserved_across_yield);
    RUN_TEST(test_json_parser_succeeds_on_complete_input);
    RUN_TEST(test_json_parser_key_count);
    RUN_TEST(test_json_parser_value_count);

    return UNITY_END();
}
