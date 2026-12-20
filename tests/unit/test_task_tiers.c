/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_tiers.c
 * @brief Light (base) vs messaging task-header tiers.
 *
 * Exercises the capability-tier split: a light task carries no mailbox and is
 * not a valid message target, while a messaging task does and is. Also locks in
 * the tier/byte-budget invariants.
 */

#include <stdbool.h>
#include <string.h> /* uses: memset (the promotion case zero-inits) */

#include "velo/limits.h"
#include "velo/macros.h"
#include "velo/scheduler.h" /* uses: tl_velo_this_thread_scheduler_id */
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* velo_task_send resolves its target through the runtime registry
 * (g_velo_task_registry, declared in task_pipeline.h and defined by velo_core).
 */

void
setUp(void)
{
}

void
tearDown(void)
{
}

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* A light task created via velo_task_create sits at the base tier and exposes
 * no mailbox. */
void
test_light_task_has_no_mailbox(void)
{
    velo_task_header_t *task = velo_task_create(0, noop_run);
    TEST_ASSERT_NOT_NULL(task);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_TIER_BASE, task->tier);
    TEST_ASSERT_NULL(velo_task_mailbox_of(task));
    velo_task_destroy(task);
}

/* A messaging task carries a mailbox reachable generically via the accessor. */
void
test_messaging_task_has_mailbox(void)
{
    velo_messaging_task_header_t mt;
    velo_messaging_task_header_init(&mt, 0, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_TIER_MESSAGING, mt.base.tier);

    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&mt.base);
    TEST_ASSERT_NOT_NULL(mbox);
    TEST_ASSERT_EQUAL_PTR(&mt.mailbox, mbox);
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(mbox));

    /* Embedded (not heap-created): tear the mailbox down directly rather than
     * via velo_task_destroy (which would free the stack header). */
    velo_task_mailbox_drain(mbox);
    velo_task_mailbox_destroy(mbox);
}

/* Sending to a light task is rejected outright (it owns no mailbox). */
void
test_send_to_light_task_is_rejected(void)
{
    velo_task_header_t *light = velo_task_create(0, noop_run);
    TEST_ASSERT_NOT_NULL(light);
    light->task_id = VELO_TASK_MAKE_ID(5, 0);
    g_velo_task_registry[5] = light;

    char byte = 'x';
    TEST_ASSERT_FALSE(velo_task_send(0, 5, 0, &byte, 1));

    g_velo_task_registry[5] = NULL;
    velo_task_destroy(light);
}

/* A LIGHT task that embeds the messaging header can be promoted in place: the
 * mailbox appears, sends start being accepted, and a second call is a no-op.
 *
 * This is the seam the domain.velo VM uses to give a SPAWNED task a Domain of
 * its own (#60 slice 2): a child is born light, because most never open one and
 * the ring is kilobytes, and promotes itself at DOMAIN_OPEN. The tier decision
 * cannot be made at birth — a synchronous call shares the caller's VM state, so
 * a called helper's Domain opens on the child's task — and getting it wrong is
 * a HANG, so the primitive is pinned here on its own rather than only through
 * that path. */
void
test_promote_light_task_to_messaging(void)
{
    velo_messaging_task_header_t mt;
    memset(&mt, 0, sizeof(mt));
    velo_task_header_init(&mt.base, 0, noop_run);

    /* Same-scheduler delivery, so velo_task_send takes its local path and its
     * verdict is really about the TIER. Without this the send fails on an
     * out-of-range scheduler id and both assertions below would pass for the
     * wrong reason. */
    tl_velo_this_thread_scheduler_id = 0;

    /* Born light: no mailbox, and not a valid send target. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_TIER_BASE, mt.base.tier);
    TEST_ASSERT_NULL(velo_task_mailbox_of(&mt.base));
    mt.base.task_id = VELO_TASK_MAKE_ID(6, 0);
    g_velo_task_registry[6] = &mt.base;
    char byte = 'x';
    TEST_ASSERT_FALSE(velo_task_send(0, 6, 0, &byte, 1));

    /* Promoted: the ring is there, the accessor finds it, and a send lands. */
    TEST_ASSERT_TRUE(velo_task_promote_messaging(&mt));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_TIER_MESSAGING, mt.base.tier);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&mt.base);
    TEST_ASSERT_NOT_NULL(mbox);
    TEST_ASSERT_EQUAL_PTR(&mt.mailbox, mbox);
    TEST_ASSERT_TRUE(velo_task_mailbox_is_empty(mbox));
    TEST_ASSERT_TRUE(velo_task_send(0, 6, 0, &byte, 1));
    TEST_ASSERT_FALSE(velo_task_mailbox_is_empty(mbox));

    /* Idempotent: a second promotion succeeds and does NOT swap the ring —
     * which would strand the allocation and drop the message delivered above.
     */
    velo_task_mailbox_t *before = mbox;
    TEST_ASSERT_TRUE(velo_task_promote_messaging(&mt));
    TEST_ASSERT_EQUAL_PTR(before, velo_task_mailbox_of(&mt.base));
    TEST_ASSERT_FALSE(velo_task_mailbox_is_empty(mbox));

    g_velo_task_registry[6] = NULL;
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
    /* Embedded, so tear the mailbox down directly (as the sibling case does).
     * That a PROMOTED ring is reached by the ordinary teardown is the point:
     * velo_task_destroy dispatches through velo_task_mailbox_of, so a promoted
     * task frees its ring exactly like a messaging-from-birth one — run under
     * ASan, this case is what catches a leak there. */
    velo_task_mailbox_drain(mbox);
    velo_task_mailbox_destroy(mbox);
}

/* VELO_TASK_BLOCK_RECEIVE_CHECKED raises instead of parking a LIGHT task.
 *
 * The unguarded macro would set BLOCKED_RECEIVE and return it, and nothing
 * could ever wake the task: a light task's mailbox park registers with nobody,
 * and a light nursery owner's drain returns `outstanding` without draining, so
 * its join never even observes a completion. A HANG is the worst outcome
 * available, so the guard converts it into a raised failure. */
static velo_task_status_t
light_parker_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        tl_velo_task_info = &velo__task_info;
        return VELO_TASK_STATUS_SUCCESS;
    }
    VELO_TASK_BLOCK_RECEIVE_CHECKED(self);
}

void
test_checked_mailbox_park_raises_on_a_light_task(void)
{
    velo_messaging_task_header_t mt;
    memset(&mt, 0, sizeof(mt));
    velo_task_header_init(&mt.base, 0, light_parker_run);
    mt.base.sched_state = VELO_TASK_STATUS_READY;

    /* LIGHT: the park must not happen. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, light_parker_run(&mt.base));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_NOT_MESSAGING,
                          velo_task_exception(&mt.base)->error_code);
    /* And it did NOT leave the task looking parked, which would strand it. */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                              mt.base.sched_state);

    /* Promoted: the same macro now parks, which is the other half of the
     * contract — the guard must not refuse a task that legitimately can park.
     */
    TEST_ASSERT_TRUE(velo_task_promote_messaging(&mt));
    mt.base.sched_state = VELO_TASK_STATUS_READY;
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                          light_parker_run(&mt.base));

    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&mt.base);
    velo_task_mailbox_drain(mbox);
    velo_task_mailbox_destroy(mbox);
}

/* NULL is rejected rather than crashing (the accessor family's convention). */
void
test_promote_null_is_rejected(void)
{
    TEST_ASSERT_FALSE(velo_task_promote_messaging(NULL));
}

/* The messaging tier is a strict superset of the base tier, and both stay
 * within their byte budgets. */
void
test_header_tier_sizes_are_ordered(void)
{
    TEST_ASSERT_TRUE(sizeof(velo_task_header_t) <
                     sizeof(velo_messaging_task_header_t));
    TEST_ASSERT_TRUE(sizeof(velo_task_header_t) <=
                     VELO_LIMIT_TASK_HEADER_STRUCT_BYTES);
    TEST_ASSERT_TRUE(sizeof(velo_messaging_task_header_t) <=
                     VELO_LIMIT_MESSAGING_TASK_HEADER_STRUCT_BYTES);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_light_task_has_no_mailbox);
    RUN_TEST(test_messaging_task_has_mailbox);
    RUN_TEST(test_send_to_light_task_is_rejected);
    RUN_TEST(test_promote_light_task_to_messaging);
    RUN_TEST(test_promote_null_is_rejected);
    RUN_TEST(test_checked_mailbox_park_raises_on_a_light_task);
    RUN_TEST(test_header_tier_sizes_are_ordered);
    return UNITY_END();
}
