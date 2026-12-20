/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_stacks.c
 * @brief Reference for the growable typed task stacks (storage spec P1b).
 *
 * A task declares typed coroutine stacks in VELO_TASK_INFO (.storage.stacks);
 * the runtime provisions them in the task's storage block and the
 * VELO_TASK_STORE_* macros push/pop them. The point it proves — the reason
 * these beat the fixed embedded arrays — is that a stack **grows past its
 * declared depth** instead of erroring: pushing more than the initial slots
 * reallocates the buffer from the task arena (no fixed cap), and the values
 * survive both the growth and a yield. See docs/task-storage-spec.md.
 */

#include <stdbool.h>
#include <stddef.h>

#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

#define STK_TASK_TYPE 'K'
#define STK_INTS 0    /* stack index 0: int slots, initial depth 4 */
#define STK_LONGS 1   /* stack index 1: long long slots, initial depth 2 */
#define STK_PUSHES 10 /* > depth 4, so STK_INTS must grow (4→8→16) */

/* Declared in spec order; the STK_* indices above match. */
static const velo_task_stack_spec_t stk_specs[] = {
    {"ints", sizeof(int), 4},
    {"longs", sizeof(long long), 2},
};

VELO_TASK_STATES_2(SP_FILL, SP_DRAIN);

typedef struct {
    velo_task_header_t header;
    bool done;
    bool ok;
    size_t
        size_after_push;   /* STK_INTS depth after the pushes (== STK_PUSHES) */
    size_t capacity_slots; /* STK_INTS capacity after growth (> initial 4)    */
    int sum_popped;        /* Σ of popped ints (0+1+…+9 == 45)                */
    int npopped;
    long long longsum; /* Σ of the two popped longs (100+200 == 300) */
} stk_task_t;

static velo_task_status_t
stk_run(velo_task_header_t *self)
{
    stk_task_t *t = VELO_CONTAINER_OF(self, stk_task_t, header);

    VELO_TASK_INFO(0, 1, 0, "store-stacks", "growable task-stack reference",
                   .storage = {.stacks = stk_specs, .stack_count = 2});
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_2(self, SP_FILL, SP_DRAIN);

SP_FILL_label:
    /* Push past the declared depth of 4 — the stack grows instead of erroring.
     */
    for (int i = 0; i < STK_PUSHES; i++) {
        VELO_TASK_STORE_PUSH(self, STK_INTS, int, i);
    }
    VELO_TASK_STORE_PUSH(self, STK_LONGS, long long, 100LL);
    VELO_TASK_STORE_PUSH(self, STK_LONGS, long long, 200LL);
    t->size_after_push = VELO_TASK_STORE_SIZE(STK_INTS, int);
    t->capacity_slots = (size_t)(velo_task_stack(STK_INTS)->max -
                                 velo_task_stack(STK_INTS)->base) /
                        sizeof(int);
    self->user_state = SP_DRAIN;
    return VELO_TASK_STATUS_YIELD; /* the stacks persist across this yield */

SP_DRAIN_label:
    while (!VELO_TASK_STORE_IS_EMPTY(STK_INTS)) {
        int v;
        VELO_TASK_STORE_POP(self, STK_INTS, int, v);
        t->sum_popped += v;
        t->npopped++;
    }
    {
        long long a;
        long long b;
        VELO_TASK_STORE_POP(self, STK_LONGS, long long, a); /* LIFO: 200 */
        VELO_TASK_STORE_POP(self, STK_LONGS, long long, b); /* then 100 */
        t->longsum = a + b;
    }
    t->ok = (t->size_after_push == (size_t)STK_PUSHES) &&
            (t->capacity_slots > 4) && /* grew past the declared depth */
            (t->npopped == STK_PUSHES) && (t->sum_popped == 45) &&
            (t->longsum == 300);
    t->done = true;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

void
test_task_stack_grows_past_declared_depth(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    stk_task_t task = {0};
    velo_task_header_init(&task.header, STK_TASK_TYPE, stk_run);
    task.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(owner, &task.header);

    for (int slice = 0; slice < 8 && !task.done; slice++) {
        velo_scheduler_as_coroutine_run(&owner->header);
    }

    TEST_ASSERT_TRUE(task.done);
    TEST_ASSERT_EQUAL_size_t((size_t)STK_PUSHES, task.size_after_push);
    TEST_ASSERT_GREATER_THAN_size_t(4u, task.capacity_slots); /* grew */
    TEST_ASSERT_EQUAL_INT(STK_PUSHES, task.npopped);
    TEST_ASSERT_EQUAL_INT(45, task.sum_popped); /* LIFO drained all values */
    TEST_ASSERT_EQUAL_INT64(300, task.longsum); /* second stack independent */
    TEST_ASSERT_TRUE(task.ok);

    velo_scheduler_destroy(owner);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_task_stack_grows_past_declared_depth);
    return UNITY_END();
}
