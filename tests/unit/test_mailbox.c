/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_mailbox.c
 * @brief Unit tests for the per-task private mailbox queue.
 *
 * Tests exercise the real mailbox.h API against the types defined in
 * types.h and the capacity constant from config.h.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/mailbox.h"

#include "unity.h"

/* ========================================================================== */
/* Helpers                                                                   */
/* ========================================================================== */

static velo_task_mailbox_t g_mbox;

static velo_message_envelope_t *
make_envelope(int target, int sender, int type, const char *msg)
{
    velo_message_envelope_t *env = malloc(sizeof(velo_message_envelope_t));
    env->target_task_id = target;
    env->sender_task_id = sender;
    env->message_type = type;
    env->payload_size = strlen(msg) + 1;
    strncpy(env->payload, msg, VELO_CONFIG_PAYLOAD_MAX - 1);
    return env;
}

/* Push an envelope pointer directly into the ring (simulates the scheduler
 * dispatch step that fills the mailbox before the task runs). */
static void
push_envelope(velo_task_mailbox_t *mbox, velo_message_envelope_t *env)
{
    mbox->storage[mbox->tail & mbox->mask] = env;
    mbox->tail++;
}

/* ========================================================================== */
/* setUp / tearDown                                                          */
/* ========================================================================== */

void
setUp(void)
{
    velo_task_mailbox_init(&g_mbox);
}

void
tearDown(void)
{
    /* Drain any leftover envelopes to avoid leaks */
    while (!velo_task_mailbox_is_empty(&g_mbox)) {
        free(velo_task_mailbox_peek(&g_mbox));
        velo_task_mailbox_pop_discard(&g_mbox);
    }
    free((void *)g_mbox.storage);
}

/* ========================================================================== */
/* velo_task_mailbox_init                                                    */
/* ========================================================================== */

void
test_init_storage_is_not_null(void)
{
    TEST_ASSERT_NOT_NULL(g_mbox.storage);
}

void
test_init_mailbox_is_empty(void)
{
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_mbox));
}

void
test_init_head_and_tail_are_zero(void)
{
    TEST_ASSERT_EQUAL_size_t(0, g_mbox.head);
    TEST_ASSERT_EQUAL_size_t(0, g_mbox.tail);
}

void
test_init_mask_is_capacity_minus_one(void)
{
    TEST_ASSERT_EQUAL_size_t(VELO_CONFIG_MBOX_CAPACITY - 1, g_mbox.mask);
}

/* ========================================================================== */
/* velo_task_mailbox_set_capacity */
/* ========================================================================== */

void
test_set_capacity_sizes_new_mailbox(void)
{
    velo_task_mailbox_set_capacity(16);
    TEST_ASSERT_EQUAL_size_t(16, velo_task_mailbox_capacity());

    velo_task_mailbox_t mbox;
    velo_task_mailbox_init(&mbox);
    TEST_ASSERT_EQUAL_size_t(15, mbox.mask); /* mask = capacity - 1 */
    velo_task_mailbox_destroy(&mbox);

    /* Restore the default so later fixtures see VELO_CONFIG_MBOX_CAPACITY. */
    velo_task_mailbox_set_capacity(VELO_CONFIG_MBOX_CAPACITY);
}

void
test_set_capacity_rejects_invalid(void)
{
    velo_task_mailbox_set_capacity(64);
    TEST_ASSERT_EQUAL_size_t(64, velo_task_mailbox_capacity());
    /* Zero, one, and non-powers-of-two are ignored; the prior value stays. */
    velo_task_mailbox_set_capacity(0);
    velo_task_mailbox_set_capacity(1);
    velo_task_mailbox_set_capacity(100);
    TEST_ASSERT_EQUAL_size_t(64, velo_task_mailbox_capacity());

    velo_task_mailbox_set_capacity(VELO_CONFIG_MBOX_CAPACITY);
}

/* ========================================================================== */
/* velo_task_mailbox_is_empty */
/* ========================================================================== */

void
test_is_empty_true_when_no_messages(void)
{
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_mbox));
}

void
test_is_empty_false_after_push(void)
{
    velo_message_envelope_t *env = make_envelope(1, 2, 0, "hi");
    push_envelope(&g_mbox, env);
    TEST_ASSERT_FALSE(velo_task_mailbox_is_empty(&g_mbox));
    free(env);
    velo_task_mailbox_pop_discard(&g_mbox);
}

void
test_is_empty_true_after_all_consumed(void)
{
    velo_message_envelope_t *env = make_envelope(1, 2, 0, "hi");
    push_envelope(&g_mbox, env);
    free(velo_task_mailbox_peek(&g_mbox));
    velo_task_mailbox_pop_discard(&g_mbox);
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_mbox));
}

/* ========================================================================== */
/* velo_task_mailbox_peek */
/* ========================================================================== */

void
test_peek_returns_front_envelope(void)
{
    velo_message_envelope_t *env = make_envelope(10, 20, 99, "hello");
    push_envelope(&g_mbox, env);
    TEST_ASSERT_EQUAL_PTR(env, velo_task_mailbox_peek(&g_mbox));
    free(env);
    velo_task_mailbox_pop_discard(&g_mbox);
}

void
test_peek_does_not_consume_message(void)
{
    velo_message_envelope_t *env = make_envelope(1, 2, 0, "x");
    push_envelope(&g_mbox, env);
    velo_task_mailbox_peek(&g_mbox);
    velo_task_mailbox_peek(&g_mbox);
    TEST_ASSERT_FALSE(velo_task_mailbox_is_empty(&g_mbox));
    free(env);
    velo_task_mailbox_pop_discard(&g_mbox);
}

void
test_peek_preserves_fifo_order(void)
{
    velo_message_envelope_t *e1 = make_envelope(1, 0, 1, "first");
    velo_message_envelope_t *e2 = make_envelope(1, 0, 2, "second");
    velo_message_envelope_t *e3 = make_envelope(1, 0, 3, "third");

    push_envelope(&g_mbox, e1);
    push_envelope(&g_mbox, e2);
    push_envelope(&g_mbox, e3);

    TEST_ASSERT_EQUAL_PTR(e1, velo_task_mailbox_peek(&g_mbox));
    free(velo_task_mailbox_peek(&g_mbox));
    velo_task_mailbox_pop_discard(&g_mbox);

    TEST_ASSERT_EQUAL_PTR(e2, velo_task_mailbox_peek(&g_mbox));
    free(velo_task_mailbox_peek(&g_mbox));
    velo_task_mailbox_pop_discard(&g_mbox);

    TEST_ASSERT_EQUAL_PTR(e3, velo_task_mailbox_peek(&g_mbox));
    free(velo_task_mailbox_peek(&g_mbox));
    velo_task_mailbox_pop_discard(&g_mbox);
}

/* ========================================================================== */
/* velo_task_mailbox_pop_discard */
/* ========================================================================== */

void
test_pop_discard_advances_head(void)
{
    velo_message_envelope_t *env = make_envelope(1, 2, 0, "msg");
    push_envelope(&g_mbox, env);
    size_t head_before = g_mbox.head;
    free(velo_task_mailbox_peek(&g_mbox));
    velo_task_mailbox_pop_discard(&g_mbox);
    TEST_ASSERT_EQUAL_size_t(head_before + 1, g_mbox.head);
}

void
test_pop_discard_empties_single_item_queue(void)
{
    velo_message_envelope_t *env = make_envelope(1, 2, 0, "msg");
    push_envelope(&g_mbox, env);
    free(velo_task_mailbox_peek(&g_mbox));
    velo_task_mailbox_pop_discard(&g_mbox);
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_mbox));
}

/* ========================================================================== */
/* Ring-buffer wrap-around                                                   */
/* ========================================================================== */

void
test_wraparound_maintains_fifo_order(void)
{
    /* Fill most of the ring, drain it, then push past the wrap point */
    enum { FILL = 8 };
    velo_message_envelope_t *envs[FILL * 2];

    for (int i = 0; i < FILL; i++) {
        envs[i] = make_envelope(1, 0, i, "fill");
        push_envelope(&g_mbox, envs[i]);
    }
    /* Drain completely */
    for (int i = 0; i < FILL; i++) {
        free(velo_task_mailbox_peek(&g_mbox));
        velo_task_mailbox_pop_discard(&g_mbox);
    }
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_mbox));

    /* Push again — cursors have wrapped around the ring */
    for (int i = 0; i < FILL; i++) {
        envs[i] = make_envelope(2, 0, i, "wrap");
        push_envelope(&g_mbox, envs[i]);
    }
    for (int i = 0; i < FILL; i++) {
        TEST_ASSERT_EQUAL_INT(i, velo_task_mailbox_peek(&g_mbox)->message_type);
        free(velo_task_mailbox_peek(&g_mbox));
        velo_task_mailbox_pop_discard(&g_mbox);
    }
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(&g_mbox));
}

/* ========================================================================== */
/* Envelope field integrity                                                  */
/* ========================================================================== */

void
test_envelope_fields_survive_round_trip(void)
{
    velo_message_envelope_t *env = make_envelope(7, 3, 42, "payload");
    push_envelope(&g_mbox, env);

    velo_message_envelope_t *got = velo_task_mailbox_peek(&g_mbox);
    TEST_ASSERT_EQUAL_INT(7, got->target_task_id);
    TEST_ASSERT_EQUAL_INT(3, got->sender_task_id);
    TEST_ASSERT_EQUAL_INT(42, got->message_type);
    TEST_ASSERT_EQUAL_STRING("payload", got->payload);

    free(got);
    velo_task_mailbox_pop_discard(&g_mbox);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_storage_is_not_null);
    RUN_TEST(test_init_mailbox_is_empty);
    RUN_TEST(test_init_head_and_tail_are_zero);
    RUN_TEST(test_init_mask_is_capacity_minus_one);

    RUN_TEST(test_set_capacity_sizes_new_mailbox);
    RUN_TEST(test_set_capacity_rejects_invalid);

    RUN_TEST(test_is_empty_true_when_no_messages);
    RUN_TEST(test_is_empty_false_after_push);
    RUN_TEST(test_is_empty_true_after_all_consumed);

    RUN_TEST(test_peek_returns_front_envelope);
    RUN_TEST(test_peek_does_not_consume_message);
    RUN_TEST(test_peek_preserves_fifo_order);

    RUN_TEST(test_pop_discard_advances_head);
    RUN_TEST(test_pop_discard_empties_single_item_queue);

    RUN_TEST(test_wraparound_maintains_fifo_order);
    RUN_TEST(test_envelope_fields_survive_round_trip);

    return UNITY_END();
}
