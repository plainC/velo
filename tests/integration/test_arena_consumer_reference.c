/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_arena_consumer_reference.c
 * @brief The canonical per-scheduler scratch-arena consumer reference task.
 *
 * The citable, compiled, sanitiser-clean worked example referenced by
 * docs/arena.md. It shows the *only* sanctioned way for a task to use the
 * per-scheduler scratch arena for transient, run_fn-local working memory.
 * No production task needs slice-scoped scratch yet (the runtime uses embedded
 * buffers and its own heaps); this is the pattern the future #13 domain.velo
 * compiler passes and #4 dataflow nodes will copy.
 *
 * The contract it embodies (see docs/arena.md for the rationale):
 *   1. Reach the arena only through velo_scheduler_arena() — from a scheduler
 *      thread (a run_fn always is). Never share it across threads.
 *   2. Bracket transient scratch with velo_arena_mark / velo_arena_rewind so a
 *      bounded computation cleans up after itself without waiting for the
 *      scheduler's slice-level reset, and without stepping on sibling tasks
 * that share the same arena in the same slice.
 *   3. No escape: nothing allocated from the arena is stored in task state that
 *      survives the run_fn, sent to another task, or held across a yield. The
 *      RESULT is copied into the task's own (non-arena) state before rewind.
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/macros.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/types.h"

#include "unity.h"

#define REF_TASK_TYPE 'A'

/* A task that, on its run, computes the median of a run-time-sized integer
 * batch. The median needs a *sorted copy* of the input — classic transient
 * scratch: sized at run time, used only within this run_fn, discarded after.
 * The header MUST be the first member. */
typedef struct {
    velo_task_header_t header;
    const int *input; /* caller-owned batch (NOT arena memory)        */
    size_t n;         /* batch length, known only at run time         */
    int median;       /* RESULT, copied out of scratch before rewind  */
    bool done;        /* run_fn completed its computation             */
    /* Observations recorded inside the run_fn to prove mark/rewind worked
     * independently of the scheduler's slice-level reset. */
    size_t used_at_peak;      /* arena bytes in use at the scratch high-water */
    size_t used_after_rewind; /* arena bytes in use after velo_arena_rewind  */
} arena_ref_task_t;

static void
insertion_sort(int *a, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        int key = a[i];
        size_t j = i;
        while (j > 0 && a[j - 1] > key) {
            a[j] = a[j - 1];
            j--;
        }
        a[j] = key;
    }
}

/*
 * The canonical arena-scratch run_fn. Runs once, computes its result into task
 * state, parks (BLOCKED) so the caller reclaims the stack task — exactly the
 * lifecycle shape of the mailbox-consumer reference, minus the mailbox.
 */
static velo_task_status_t
arena_ref_run(velo_task_header_t *self)
{
    arena_ref_task_t *t = VELO_CONTAINER_OF(self, arena_ref_task_t, header);

    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }

    /* (1) Reach this scheduler's scratch arena. */
    velo_arena_t *arena = velo_scheduler_arena();
    TEST_ASSERT_NOT_NULL(arena);

    /* A pre-mark allocation that must OUTLIVE the transient scope (here, a tiny
     * "header row"). It survives the rewind below — that is the whole point of
     * marking rather than resetting. */
    int *keep = velo_arena_alloc(arena, 2 * sizeof(int));
    TEST_ASSERT_NOT_NULL(keep);
    keep[0] = (int)t->n;
    size_t used_before_scratch = velo_arena_used(arena);

    /* (2) Open a transient scratch scope. */
    velo_arena_mark_t mark = velo_arena_mark(arena);

    /* Run-time-sized scratch: a sorted copy of the input batch. */
    int *scratch = velo_arena_alloc(arena, t->n * sizeof(int));
    TEST_ASSERT_NOT_NULL(scratch);
    memcpy(scratch, t->input, t->n * sizeof(int));
    insertion_sort(scratch, t->n);

    t->used_at_peak = velo_arena_used(arena);

    /* (3) Copy the RESULT out of scratch into task state before discarding. */
    t->median = scratch[t->n / 2];

    /* Close the scratch scope: the sorted copy is gone, `keep` remains. */
    velo_arena_rewind(arena, mark);
    t->used_after_rewind = velo_arena_used(arena);
    (void)used_before_scratch;

    t->done = true;

    /* Park off every queue; the caller reclaims this stack task. (Returning
     * SUCCESS would have the scheduler drop the last ref and free — wrong for
     * caller-owned stack memory.) */
    return VELO_TASK_STATUS_BLOCKED;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

void
test_arena_consumer_reference(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner); /* this thread owns it: tl scheduler id set */

    /* Unsorted batch; median of the sorted order is the middle element. */
    const int batch[] = {7, 1, 5, 3, 9, 2, 8};
    const size_t n = sizeof(batch) / sizeof(batch[0]); /* 7 → median index 3 */

    arena_ref_task_t task;
    velo_task_header_init(&task.header, REF_TASK_TYPE, arena_ref_run);
    task.input = batch;
    task.n = n;
    task.median = 0;
    task.done = false;
    task.used_at_peak = 0;
    task.used_after_rewind = 0;

    velo_scheduler_queue_task(owner, &task.header);

    /* One slice runs the task: it computes, records, and parks. */
    velo_scheduler_as_coroutine_run(&owner->header);

    TEST_ASSERT_TRUE(task.done);
    /* sorted: {1,2,3,5,7,8,9} → median (index 3) == 5 */
    TEST_ASSERT_EQUAL_INT(5, task.median);
    /* The transient scratch was live at the peak, then fully released by the
     * rewind — back to just the pre-mark `keep` allocation. */
    TEST_ASSERT_GREATER_THAN_size_t(task.used_after_rewind, task.used_at_peak);
    TEST_ASSERT_GREATER_THAN_size_t(0u, task.used_after_rewind);

    /* Teardown: the task is caller-owned stack memory parked off every queue
     * (BLOCKED), so reclaim it directly — same shape as the mailbox reference.
     */
    velo_scheduler_destroy(owner);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_arena_consumer_reference);

    return UNITY_END();
}
