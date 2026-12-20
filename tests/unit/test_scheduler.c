/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_scheduler.c
 * @brief Unit tests for the O(1) round-robin task scheduler.
 *
 * White-box tests via direct source inclusion. Covers create/destroy
 * lifecycle, NULL safety, queue/pop FIFO ordering, refcount bookkeeping,
 * run-to-completion, and quantum_ticks slicing.
 */

#include <stdatomic.h>
#include <stdlib.h>

#include "velo/core/ref.c"
#include "velo/core/scheduler.c"
#include "velo/core/sync.c"
#include "velo/utils/log.c"

#include "unity.h"

/* ========================================================================== */
/* Concrete test task                                                         */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
    int exec_count;
    int yield_limit;
} test_task_t;

static velo_task_status_t
run_success(velo_task_header_t *self)
{
    VELO_TASK_SUCCEED(self);
}

static velo_task_status_t
run_failure(velo_task_header_t *self)
{
    VELO_TASK_FAIL(self);
}

static velo_task_status_t
run_yield_then_succeed(velo_task_header_t *self)
{
    test_task_t *t = VELO_CONTAINER_OF(self, test_task_t, header);
    t->exec_count++;
    if (t->exec_count <= t->yield_limit) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);
}

static atomic_int g_run_count;

static velo_task_status_t
run_count_yield(velo_task_header_t *self)
{
    atomic_fetch_add(&g_run_count, 1);
    VELO_TASK_YIELD(self);
}

/* Allocate a task with refcount=1 and the given run function. */
static test_task_t *
make_task(velo_task_status_t (*fn)(velo_task_header_t *))
{
    test_task_t *t = calloc(1, sizeof(test_task_t));
    atomic_store(&t->header.refc.refcount, 1);
    t->header.run_fn = fn;
    return t;
}

/* ========================================================================== */
/* setUp / tearDown                                                           */
/* ========================================================================== */

static velo_scheduler_t *g_sched;

void
setUp(void)
{
    g_sched = velo_scheduler_create();
    /* Every case takes an id here and gives it back in tearDown. If the id
     * space ever stops being reclaimed, this returns NULL and the whole file
     * segfaults on the next line — say what happened instead. */
    TEST_ASSERT_NOT_NULL_MESSAGE(g_sched,
                                 "velo_scheduler_create failed: the id space "
                                 "is exhausted (ids not reclaimed?)");
    /* Ensure spinlock is in unlocked state and broadcast paths are disabled */
    atomic_flag_clear(&g_sched->queue_lock);
    g_sched->global_sync_mutex = NULL;
    g_sched->global_work_cond = NULL;
    atomic_store(&g_run_count, 0);
}

void
tearDown(void)
{
    velo_scheduler_destroy(g_sched);
    g_sched = NULL;
}

/* ========================================================================== */
/* velo_scheduler_create                                                      */
/* ========================================================================== */

void
test_create_returns_non_null(void)
{
    TEST_ASSERT_NOT_NULL(g_sched);
}

void
test_create_queue_starts_empty(void)
{
    TEST_ASSERT_TRUE(!velo_scheduler_has_tasks(g_sched));
}

void
test_create_quantum_ticks_default(void)
{
    TEST_ASSERT_EQUAL_UINT32(32, g_sched->quantum_ticks);
}

void
test_create_has_tasks_false(void)
{
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
}

/* ========================================================================== */
/* velo_scheduler_destroy — NULL safety                                       */
/* ========================================================================== */

void
test_destroy_null_is_safe(void)
{
    velo_scheduler_destroy(NULL);
}

/* ========================================================================== */
/* velo_scheduler_has_tasks                                                   */
/* ========================================================================== */

void
test_has_tasks_null_returns_false(void)
{
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(NULL));
}

void
test_has_tasks_true_after_enqueue(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(g_sched));
    velo_scheduler_run(g_sched);
    free(t);
}

void
test_has_tasks_false_after_run(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    free(t);
}

/* ========================================================================== */
/* velo_scheduler_queue_task                                                  */
/* ========================================================================== */

void
test_queue_null_scheduler_is_safe(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(NULL, &t->header);
    free(t);
}

void
test_queue_null_task_is_safe(void)
{
    velo_scheduler_queue_task(g_sched, NULL);
}

void
test_queue_increments_ready_count(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    TEST_ASSERT_EQUAL_size_t(
        1, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));
    velo_scheduler_run(g_sched);
    free(t);
}

void
test_queue_multiple_tasks_count(void)
{
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    test_task_t *t3 = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);
    velo_scheduler_queue_task(g_sched, &t3->header);
    TEST_ASSERT_EQUAL_size_t(
        3, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));
    velo_scheduler_run(g_sched);
    free(t1);
    free(t2);
    free(t3);
}

void
test_queue_increments_task_refcount(void)
{
    test_task_t *t = make_task(run_success);
    uint32_t before = atomic_load(&t->header.refc.refcount);
    velo_scheduler_queue_task(g_sched, &t->header);
    uint32_t after = atomic_load(&t->header.refc.refcount);
    TEST_ASSERT_EQUAL_UINT32(before + 1, after);
    velo_scheduler_run(g_sched);
    free(t);
}

/* ========================================================================== */
/* velo_scheduler_pop_next                                                    */
/* ========================================================================== */

void
test_pop_null_scheduler_returns_null(void)
{
    TEST_ASSERT_NULL(velo_scheduler_pop_next(NULL));
}

void
test_pop_empty_queue_returns_null(void)
{
    TEST_ASSERT_NULL(velo_scheduler_pop_next(g_sched));
}

void
test_pop_returns_queued_task(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_task_header_t *got = velo_scheduler_pop_next(g_sched);
    TEST_ASSERT_EQUAL_PTR(&t->header, got);
    /* Balance the refcount that queue_task incremented */
    velo_task_release(&t->header);
    free(t);
}

void
test_pop_fifo_order(void)
{
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    test_task_t *t3 = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);
    velo_scheduler_queue_task(g_sched, &t3->header);

    TEST_ASSERT_EQUAL_PTR(&t1->header, velo_scheduler_pop_next(g_sched));
    TEST_ASSERT_EQUAL_PTR(&t2->header, velo_scheduler_pop_next(g_sched));
    TEST_ASSERT_EQUAL_PTR(&t3->header, velo_scheduler_pop_next(g_sched));

    velo_task_release(&t1->header);
    velo_task_release(&t2->header);
    velo_task_release(&t3->header);
    free(t1);
    free(t2);
    free(t3);
}

void
test_pop_decrements_ready_count(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_pop_next(g_sched);
    TEST_ASSERT_EQUAL_size_t(
        0, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));
    velo_task_release(&t->header);
    free(t);
}

void
test_pop_last_task_clears_head_and_tail(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_pop_next(g_sched);
    TEST_ASSERT_TRUE(!velo_scheduler_has_tasks(g_sched));
    /* The task is popped out and never run, so the test owns the allocation
     * outright; reclaim it directly (its queue refcount is moot off-queue). */
    free(t);
}

void
test_pop_isolates_task_from_queue(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_task_header_t *got = velo_scheduler_pop_next(g_sched);
    TEST_ASSERT_NULL(got->next);
    TEST_ASSERT_NULL(got->prev);
    velo_task_release(&t->header);
    free(t);
}

/* ========================================================================== */
/* velo_scheduler_run                                                         */
/* ========================================================================== */

void
test_run_success_task_drains_queue(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    free(t);
}

void
test_run_failure_task_drains_queue(void)
{
    test_task_t *t = make_task(run_failure);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    free(t);
}

void
test_run_yield_once_executes_twice(void)
{
    test_task_t *t = make_task(run_yield_then_succeed);
    t->yield_limit = 1;
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_EQUAL_INT(2, t->exec_count);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    free(t);
}

/* Sets the SCHEDULER coroutine's own TERMINATING flag from inside a slice and
 * yields forever — velo_scheduler_run must honor the shutdown handshake and
 * return (the coroutine callback answers TERMINATING with SUCCESS). Pins the
 * velo_task_drive fold: a driver that rewrote sched_state per entry would
 * stomp the flag and never return. */
static velo_task_status_t
run_terminate_scheduler_and_yield(velo_task_header_t *self)
{
    g_sched->header.sched_state = VELO_TASK_STATUS_TERMINATING;
    VELO_TASK_YIELD(self);
}

void
test_run_honors_scheduler_terminating(void)
{
    test_task_t *t = make_task(run_terminate_scheduler_and_yield);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING,
                          g_sched->header.sched_state);
    /* The task is still QUEUED (it yielded; the run returned on the
     * scheduler's own TERMINATING). Drop only the creator's reference —
     * tearDown's velo_scheduler_destroy drains the ready band and its
     * velo_task_destroy ref-dec frees the block; an early free() here would
     * leave the band walking freed memory. */
    velo_task_release(&t->header);
}

void
test_run_multiple_tasks_all_complete(void)
{
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    test_task_t *t3 = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);
    velo_scheduler_queue_task(g_sched, &t3->header);
    velo_scheduler_run(g_sched);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    free(t1);
    free(t2);
    free(t3);
}

/* ========================================================================== */
/* quantum_ticks slicing                                                      */
/* ========================================================================== */

void
test_quantum_limits_tasks_per_slice(void)
{
    g_sched->quantum_ticks = 2;

    test_task_t *t1 = make_task(run_count_yield);
    test_task_t *t2 = make_task(run_count_yield);
    test_task_t *t3 = make_task(run_count_yield);
    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);
    velo_scheduler_queue_task(g_sched, &t3->header);

    /* Drive exactly one coroutine quantum slice */
    g_sched->header.run_fn(&g_sched->header);

    /* With quantum=2, only 2 of the 3 tasks ran */
    TEST_ASSERT_EQUAL_INT(2, atomic_load(&g_run_count));
    /* All 3 tasks still live in the queue (each yielded back) */
    TEST_ASSERT_EQUAL_size_t(
        3, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    /* Drain: destroy scheduler and free tasks (each refcount goes 2→1) */
    velo_scheduler_destroy(g_sched);
    g_sched = NULL;
    free(t1);
    free(t2);
    free(t3);
    /* Restore so tearDown's destroy(NULL) is safe */
    g_sched = velo_scheduler_create();
}

/* ========================================================================== */
/* Invalid task status handling (DoS prevention)                              */
/* ========================================================================== */

static velo_task_status_t
run_invalid_status(velo_task_header_t *self)
{
    (void)self;
    /* Return an invalid status code (not a valid enum value) — the POINT of
     * this run_fn is to probe the scheduler's defense against exactly the
     * cast the analyzer flags. */
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    return (velo_task_status_t)999;
}

static velo_task_status_t
run_block(velo_task_header_t *self)
{
    /* Raw status (the bare-park macro was removed with the
     * publish-then-park class): this drives the dispatch's BLOCKED arm. */
    self->sched_state = VELO_TASK_STATUS_BLOCKED;
    return VELO_TASK_STATUS_BLOCKED;
}

/* ========================================================================== */
/* Stackless coroutine task using VELO_TASK_ENTRY                             */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
    int phase_count;
    int total_phases;
} stateful_task_t;

static velo_task_status_t
run_stateful_task(velo_task_header_t *self)
{
    stateful_task_t *task = VELO_CONTAINER_OF(self, stateful_task_t, header);

    /* INIT entry point for first execution, READY for resumptions */
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, INIT, READY);

INIT:
    task->phase_count = 0;
    self->sched_state = VELO_TASK_STATUS_READY;
    // fall through to READY for first phase

READY:
    task->phase_count++;
    if (task->phase_count < task->total_phases) {
        /* Before yielding, set sched_state back to READY so we resume here */
        self->sched_state = VELO_TASK_STATUS_READY;
        return VELO_TASK_STATUS_YIELD;
    }
    VELO_TASK_SUCCEED(self);

terminate:
    /* Ensure cleanup happens even on termination */
    VELO_TASK_SUCCEED(self);
}

void
test_invalid_task_status_treated_as_failure(void)
{
    velo_task_header_t *task = velo_task_create(1, run_invalid_status);
    TEST_ASSERT_NOT_NULL(task);
    velo_scheduler_queue_task(g_sched, task);

    /* Run the scheduler - it should handle the invalid status gracefully */
    g_sched->header.run_fn(&g_sched->header);

    /* Verify the task left the queue (empty now). NOT "was destroyed": the
     * dispatch's contract-violation arm deliberately keeps the old leak
     * posture (an illegal status is unreviewed territory — the recorded
     * teardown decision), so it drops only the QUEUE's reference and the
     * creation reference remains ours. */
    TEST_ASSERT_EQUAL_size_t(
        0, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));
    velo_task_release(task);
}

/* ========================================================================== */
/* Complex task status transition tests                                       */
/* ========================================================================== */

void
test_task_yields_multiple_times_then_succeeds(void)
{
    /* Task that yields 3 times, accumulating work, then succeeds */
    test_task_t *task = make_task(run_yield_then_succeed);
    task->yield_limit = 3;
    velo_scheduler_queue_task(g_sched, &task->header);

    /* Run until task completes */
    while (atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed) >
           0) {
        g_sched->header.run_fn(&g_sched->header);
    }

    /* Task should have executed 4 times (yield 3 times + final success) */
    TEST_ASSERT_EQUAL_INT(4, task->exec_count);
    TEST_ASSERT_EQUAL_size_t(
        0, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    free(task);
}

void
test_multiple_tasks_interleaved_execution(void)
{
    /* Two tasks that yield at different rates */
    test_task_t *t1 = make_task(run_yield_then_succeed);
    test_task_t *t2 = make_task(run_yield_then_succeed);
    t1->yield_limit = 1; /* Yields once then succeeds */
    t2->yield_limit = 2; /* Yields twice then succeeds */

    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);

    TEST_ASSERT_EQUAL_size_t(
        2, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    /* Run until both tasks complete */
    while (atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed) >
           0) {
        g_sched->header.run_fn(&g_sched->header);
    }

    /* t1 executes 2 times (yield once + success) */
    /* t2 executes 3 times (yield twice + success) */
    TEST_ASSERT_EQUAL_INT(2, t1->exec_count);
    TEST_ASSERT_EQUAL_INT(3, t2->exec_count);
    TEST_ASSERT_EQUAL_size_t(
        0, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    free(t1);
    free(t2);
}

void
test_task_blocked_stays_blocked(void)
{
    /* Task that blocks should not be re-queued automatically */
    velo_task_header_t *task = velo_task_create(1, run_block);
    TEST_ASSERT_NOT_NULL(task);
    velo_scheduler_queue_task(g_sched, task);

    TEST_ASSERT_EQUAL_size_t(
        1, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    /* Run scheduler: task blocks */
    g_sched->header.run_fn(&g_sched->header);

    /* Task should be removed from queue (blocked, not re-queued) */
    TEST_ASSERT_EQUAL_size_t(
        0, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));
    /* A bare-BLOCKED task is parked with NO registration (no timer, fd or
     * future), so no finalizer ever reaches it — the creation reference is
     * still ours to drop. */
    velo_task_release(task);
}

void
test_stateful_task_with_velo_task_entry(void)
{
    /* Test a stackless coroutine task using VELO_TASK_ENTRY */
    stateful_task_t *task = calloc(1, sizeof(stateful_task_t));
    TEST_ASSERT_NOT_NULL(task);

    velo_task_header_init(&task->header, 1, run_stateful_task);
    task->total_phases = 3;

    velo_scheduler_queue_task(g_sched, &task->header);
    TEST_ASSERT_EQUAL_size_t(
        1, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    /* Run until task completes */
    while (atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed) >
           0) {
        g_sched->header.run_fn(&g_sched->header);
    }

    /* Task should have executed through INIT, RUNNING (3x), and CLEANUP */
    TEST_ASSERT_EQUAL_INT(3, task->phase_count);

    free(task);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

/* ========================================================================== */
/* Scheduler id space                                                         */
/* ========================================================================== */

/* An id is RECLAIMED when its scheduler is destroyed, so a process that stands
 * up and tears down schedulers in sequence never runs out — only the number
 * LIVE AT ONCE is capped. This used to be a monotonic counter that never gave
 * an id back, so the (MAX+1)th create failed with a single scheduler live, and
 * the failure surfaced as a bare out-of-memory in whichever caller happened to
 * be that one (every velo_lang_run_vm creates one, so 65 VM runs in a process
 * was enough). */
void
test_scheduler_ids_are_reclaimed(void)
{
    for (unsigned i = 0; i < VELO_CONFIG_MAX_SCHEDULERS * 3u + 1u; i++) {
        velo_scheduler_t *s = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL_MESSAGE(
            s, "scheduler id space was not reclaimed on destroy");
        velo_scheduler_destroy(s);
    }
}

/* Ids are handed out LOWEST-FREE, so a freed id is reused before a higher one
 * is minted. That is what keeps a freshly created cluster on ids 0..N-1, which
 * the inbound-bus matrix indexes by. */
void
test_scheduler_id_reuses_the_lowest_free(void)
{
    velo_scheduler_t *a = velo_scheduler_create();
    velo_scheduler_t *b = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    uint64_t id_a = a->header.task_id;
    TEST_ASSERT_NOT_EQUAL_UINT64(id_a, b->header.task_id);

    velo_scheduler_destroy(a); /* frees the lower of the two */
    velo_scheduler_t *c = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(id_a, c->header.task_id,
                                     "a freed id must be reused before a new "
                                     "one is minted");
    velo_scheduler_destroy(b);
    velo_scheduler_destroy(c);
}

/* Exhaustion is a real limit — MAX_SCHEDULERS LIVE at once — and refusing is
 * the contract. (setUp holds one, so one fewer fills the space. A CRIT line in
 * the log here is the expected report, not a failure.) */
void
test_scheduler_create_refuses_when_all_ids_live(void)
{
    velo_scheduler_t *live[VELO_CONFIG_MAX_SCHEDULERS];
    unsigned n = 0;
    while (n < VELO_CONFIG_MAX_SCHEDULERS) {
        velo_scheduler_t *s = velo_scheduler_create();
        if (s == NULL) {
            break;
        }
        live[n++] = s;
    }
    /* setUp's g_sched already holds one id, so the space fills one short. This
     * doubles as a leak check: if some earlier case in this file destroyed a
     * scheduler without its id coming back, `n` lands low and it looks like
     * THIS test is wrong. It isn't — look for the case that leaked. */
    TEST_ASSERT_EQUAL_UINT_MESSAGE(VELO_CONFIG_MAX_SCHEDULERS - 1u, n,
                                   "fewer ids available than expected: an "
                                   "earlier case in this file leaked one");
    TEST_ASSERT_NULL_MESSAGE(velo_scheduler_create(),
                             "creating past the cap must refuse, not alias an "
                             "in-use id");
    for (unsigned i = 0; i < n; i++) {
        velo_scheduler_destroy(live[i]);
    }
    /* The space is usable again once they are gone. */
    velo_scheduler_t *again = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(again);
    velo_scheduler_destroy(again);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_create_returns_non_null);
    RUN_TEST(test_create_queue_starts_empty);
    RUN_TEST(test_create_quantum_ticks_default);
    RUN_TEST(test_create_has_tasks_false);

    RUN_TEST(test_destroy_null_is_safe);

    RUN_TEST(test_has_tasks_null_returns_false);
    RUN_TEST(test_has_tasks_true_after_enqueue);
    RUN_TEST(test_has_tasks_false_after_run);

    RUN_TEST(test_queue_null_scheduler_is_safe);
    RUN_TEST(test_queue_null_task_is_safe);
    RUN_TEST(test_queue_increments_ready_count);
    RUN_TEST(test_queue_multiple_tasks_count);
    RUN_TEST(test_queue_increments_task_refcount);

    RUN_TEST(test_pop_null_scheduler_returns_null);
    RUN_TEST(test_pop_empty_queue_returns_null);
    RUN_TEST(test_pop_returns_queued_task);
    RUN_TEST(test_pop_fifo_order);
    RUN_TEST(test_pop_decrements_ready_count);
    RUN_TEST(test_pop_last_task_clears_head_and_tail);
    RUN_TEST(test_pop_isolates_task_from_queue);

    RUN_TEST(test_run_success_task_drains_queue);
    RUN_TEST(test_run_failure_task_drains_queue);
    RUN_TEST(test_run_yield_once_executes_twice);
    RUN_TEST(test_run_honors_scheduler_terminating);
    RUN_TEST(test_run_multiple_tasks_all_complete);

    RUN_TEST(test_quantum_limits_tasks_per_slice);

    RUN_TEST(test_invalid_task_status_treated_as_failure);

    RUN_TEST(test_task_yields_multiple_times_then_succeeds);
    RUN_TEST(test_multiple_tasks_interleaved_execution);
    RUN_TEST(test_task_blocked_stays_blocked);

    RUN_TEST(test_stateful_task_with_velo_task_entry);

    RUN_TEST(test_scheduler_ids_are_reclaimed);
    RUN_TEST(test_scheduler_id_reuses_the_lowest_free);
    RUN_TEST(test_scheduler_create_refuses_when_all_ids_live);

    return UNITY_END();
}
