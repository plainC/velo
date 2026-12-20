/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_priority.c
 * @brief Integration tests for strict priority bands (#16 Phase 1).
 *
 * Drives a single scheduler directly (queue, run one slice) to verify the ready
 * queue is priority-ordered: a higher band runs before a lower one regardless
 * of enqueue order, tasks within a band stay FIFO, the default band is NORMAL,
 * and work-stealing takes the lowest-priority task while leaving the victim's
 * last.
 */

#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* Each task records its id into a shared order log when it runs. */
#define MAX_REC 16
static int g_order[MAX_REC];
static int g_order_n;

typedef struct {
    velo_task_header_t header;
    int id;
} rec_task_t;

static velo_task_status_t
rec_run(velo_task_header_t *self)
{
    rec_task_t *t = VELO_CONTAINER_OF(self, rec_task_t, header);
    if (g_order_n < MAX_REC) {
        g_order[g_order_n++] = t->id;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

static void
rec_init(rec_task_t *t, int id, velo_task_priority_t prio)
{
    velo_task_header_init(&t->header, 1, rec_run);
    velo_task_set_priority(&t->header, prio);
    t->id = id;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    g_order_n = 0;
}

void
tearDown(void)
{
    /* The DEFERRED gate is PROCESS-GLOBAL: a failed assert longjmps out
     * of the gate test with it closed, and every later test then sees
     * phantom-empty schedulers. Restore unconditionally. */
    velo_priority_set_deferred_enabled(true);
}

/* ========================================================================== */
/* Priority ordering                                                          */
/* ========================================================================== */

/* Enqueue LOW, HIGH, NORMAL (deliberately not in priority order); one slice
 * must run them HIGH, NORMAL, LOW. */
void
test_high_runs_before_low(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    rec_task_t lo;
    rec_task_t hi;
    rec_task_t no;
    rec_init(&lo, 3, VELO_PRIORITY_LOW);
    rec_init(&hi, 1, VELO_PRIORITY_HIGH);
    rec_init(&no, 2, VELO_PRIORITY_NORMAL);

    velo_scheduler_queue_task(s, &lo.header);
    velo_scheduler_queue_task(s, &hi.header);
    velo_scheduler_queue_task(s, &no.header);

    velo_scheduler_as_coroutine_run(&s->header);

    TEST_ASSERT_EQUAL_INT(3, g_order_n);
    TEST_ASSERT_EQUAL_INT(1, g_order[0]); /* HIGH */
    TEST_ASSERT_EQUAL_INT(2, g_order[1]); /* NORMAL */
    TEST_ASSERT_EQUAL_INT(3, g_order[2]); /* LOW */

    velo_scheduler_destroy(s);
}

/* Two tasks in the same band run in enqueue order (FIFO within a band). */
void
test_fifo_within_band(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    rec_task_t a;
    rec_task_t b;
    rec_init(&a, 10, VELO_PRIORITY_NORMAL);
    rec_init(&b, 20, VELO_PRIORITY_NORMAL);
    velo_scheduler_queue_task(s, &a.header);
    velo_scheduler_queue_task(s, &b.header);

    velo_scheduler_as_coroutine_run(&s->header);

    TEST_ASSERT_EQUAL_INT(2, g_order_n);
    TEST_ASSERT_EQUAL_INT(10, g_order[0]);
    TEST_ASSERT_EQUAL_INT(20, g_order[1]);

    velo_scheduler_destroy(s);
}

/* A running task re-bands ITSELF; the new band takes effect at its re-queue.
 * This is the ONE behavioral pin of self-demotion (the lang builtin
 * set_priority lowers to velo_task_set_priority on the running header):
 * examples/priority.velo retired its same-sleep race proof as a measured
 * contention flake, so the timer-free place to hold the invariant is here,
 * where the test drives the enqueue. The demoter is enqueued FIRST, so with
 * the demotion neutered FIFO-within-HIGH runs it first in round two — the
 * final asserts pass only through the feature. */
static velo_task_status_t
demote_run(velo_task_header_t *self)
{
    rec_task_t *t = VELO_CONTAINER_OF(self, rec_task_t, header);
    if (g_order_n < MAX_REC) {
        g_order[g_order_n++] = t->id;
    }
    if (t->id < 100) {
        t->id += 100; /* mark round one done */
        velo_task_set_priority(self, VELO_PRIORITY_LOW);
        return VELO_TASK_STATUS_YIELD;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
yield_once_run(velo_task_header_t *self)
{
    rec_task_t *t = VELO_CONTAINER_OF(self, rec_task_t, header);
    if (g_order_n < MAX_REC) {
        g_order[g_order_n++] = t->id;
    }
    if (t->id < 100) {
        t->id += 100;
        return VELO_TASK_STATUS_YIELD;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_self_demotion_takes_effect_at_requeue(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    rec_task_t demoter;
    rec_task_t peer;
    rec_init(&demoter, 1, VELO_PRIORITY_HIGH);
    demoter.header.run_fn = demote_run;
    rec_init(&peer, 2, VELO_PRIORITY_HIGH);
    peer.header.run_fn = yield_once_run;

    velo_scheduler_queue_task(s, &demoter.header);
    velo_scheduler_queue_task(s, &peer.header);

    /* Bounded drain: each task takes two slices (YIELD then SUCCESS). */
    int spins = 0;
    while (g_order_n < 4 && spins++ < 16) {
        velo_scheduler_as_coroutine_run(&s->header);
    }

    TEST_ASSERT_EQUAL_INT(4, g_order_n);
    TEST_ASSERT_EQUAL_INT(1, g_order[0]);   /* demoter, round one (HIGH) */
    TEST_ASSERT_EQUAL_INT(2, g_order[1]);   /* peer, round one (HIGH) */
    TEST_ASSERT_EQUAL_INT(102, g_order[2]); /* peer FIRST: demoter is LOW now */
    TEST_ASSERT_EQUAL_INT(101, g_order[3]); /* demoter, round two, from LOW */

    velo_scheduler_destroy(s);
}

/* ========================================================================== */
/* Default priority and clamping                                              */
/* ========================================================================== */

void
test_default_priority_is_normal(void)
{
    velo_task_header_t h;
    velo_task_header_init(&h, 1, rec_run);
    /* The FIELD is the signed band's 3-bit two's-complement encoding
     * (types.h) — reads decode. NORMAL = 0 encodes to 0, so the default
     * needs no init line at all (that is the signed model's point). */
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_NORMAL,
                          (int)VELO_PRIORITY_DECODE(h.priority));

    velo_task_set_priority(&h, VELO_PRIORITY_HIGH);
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_HIGH,
                          (int)VELO_PRIORITY_DECODE(h.priority));

    velo_task_set_priority(&h, VELO_PRIORITY_LOW);
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_LOW,
                          (int)VELO_PRIORITY_DECODE(h.priority));

    /* The clamp's NEW direction (signed bands): far below the range lands
     * on CRITICAL — the highest band, nearest-valid — and far above on
     * DEFERRED. */
    /* Deliberately out-of-range: the clamp is the behavior under test.
     * The analyzer is right that the cast leaves the enum's range — that
     * is the input a buggy caller would hand this API. */
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    velo_task_set_priority(&h, (velo_task_priority_t)-99);
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_CRITICAL,
                          (int)VELO_PRIORITY_DECODE(h.priority));
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    velo_task_set_priority(&h, (velo_task_priority_t)99);
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_DEFERRED,
                          (int)VELO_PRIORITY_DECODE(h.priority));
}

/* ========================================================================== */
/* Priority-aware work-stealing                                               */
/* ========================================================================== */

/* A thief steals the lowest-priority task, leaving the victim's high-priority
 * work behind. */
void
test_steal_takes_lowest_priority(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    rec_task_t hi;
    rec_task_t lo;
    rec_init(&hi, 1, VELO_PRIORITY_HIGH);
    rec_init(&lo, 2, VELO_PRIORITY_LOW);
    velo_scheduler_queue_task(s, &hi.header); /* both stay INIT (never run) */
    velo_scheduler_queue_task(s, &lo.header);

    velo_task_header_t *stolen = velo_scheduler_steal(s);
    TEST_ASSERT_EQUAL_PTR(&lo.header, stolen); /* lowest priority taken */

    /* The victim keeps the HIGH task — it is what pop_next now returns. */
    velo_task_header_t *remaining = velo_scheduler_pop_next(s);
    TEST_ASSERT_EQUAL_PTR(&hi.header, remaining);

    /* Balance the queue refcounts on the two tasks we pulled out by hand. */
    velo_task_release(&lo.header);
    velo_task_release(&hi.header);
    velo_scheduler_destroy(s);
}

/* THE DEFERRED GATE (gitea #31): while closed, DEFERRED work may not
 * advance AT ALL — invisible to dispatch (pop_next), to the idle
 * predicates (has_tasks) and to stealing, all through the ONE
 * velo_priority_band_runnable predicate. Reopening releases it. */
void
test_deferred_gate_blocks_and_releases(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    rec_task_t d;
    rec_task_t extra;
    rec_init(&d, 1, VELO_PRIORITY_DEFERRED);
    velo_scheduler_queue_task(s, &d.header);

    TEST_ASSERT_TRUE(velo_priority_deferred_enabled()); /* default OPEN */
    velo_priority_set_deferred_enabled(false);

    /* CLOSED: absent to every reader of the gate. */
    TEST_ASSERT_FALSE_MESSAGE(velo_scheduler_has_tasks(s),
                              "gated work must be ABSENT to the idle/exit "
                              "predicates, or the dispatch loop spins on a "
                              "task pop_next refuses to hand it");
    TEST_ASSERT_NULL_MESSAGE(velo_scheduler_pop_next(s),
                             "pop_next dispatched a gated DEFERRED task");
    /* A second, stealable task so the ready_count >= 2 fast-gate passes:
     * the steal must STILL refuse the gated one (it scans lowest-first, so
     * DEFERRED would be its first pick when runnable). */
    rec_init(&extra, 2, VELO_PRIORITY_NORMAL);
    velo_scheduler_queue_task(s, &extra.header);
    velo_task_header_t *stolen = velo_scheduler_steal(s);
    TEST_ASSERT_EQUAL_PTR_MESSAGE(&extra.header, stolen,
                                  "a conditions-gated band must not be "
                                  "stolen into execution");
    velo_task_release(&extra.header);

    /* THE STEAL IS A POP, so the NORMAL band's count must follow it — or the
     * victim looks permanently busy in its own idle predicate (Q1b slice 2).
     *
     * This site rather than a new test because the state it needs already
     * exists here: the gate is still CLOSED and the only remaining queued task
     * is the gated DEFERRED one, so a TRUE can only be the stolen task's stale
     * count. Without this the omission still fails the suite — but as a
     * 120-SECOND CTEST TIMEOUT across half a dozen binaries, which names
     * nothing and reads as a hang; measured. A hang is the ambiguous-signal
     * class this repo keeps converting into a named assertion. */
    TEST_ASSERT_FALSE_MESSAGE(velo_scheduler_has_tasks(s),
                              "velo_scheduler_steal must decrement the "
                              "per-band ready count");

    /* REOPENED: the same task is dispatchable again. */
    velo_priority_set_deferred_enabled(true);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(s));
    velo_task_header_t *popped = velo_scheduler_pop_next(s);
    TEST_ASSERT_EQUAL_PTR(&d.header, popped);
    velo_task_release(&d.header);
    velo_scheduler_destroy(s);
}

/* The victim's only ready task is never stolen. */
void
test_steal_leaves_last_task(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    rec_task_t only;
    rec_init(&only, 1, VELO_PRIORITY_LOW);
    velo_scheduler_queue_task(s, &only.header);

    TEST_ASSERT_NULL(velo_scheduler_steal(s));

    velo_scheduler_destroy(s);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_high_runs_before_low);
    RUN_TEST(test_fifo_within_band);
    RUN_TEST(test_self_demotion_takes_effect_at_requeue);
    RUN_TEST(test_default_priority_is_normal);
    RUN_TEST(test_steal_takes_lowest_priority);
    RUN_TEST(test_deferred_gate_blocks_and_releases);
    RUN_TEST(test_steal_leaves_last_task);
    return UNITY_END();
}
