/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery_isolate.c
 * @brief Integration test: nursery CONTAINMENT mode (gitea #134, CF-S1).
 *
 * `velo_nursery_credit` (src/velo/core/nursery.c) has exactly one new branch:
 * when a nursery's `isolate` field is set (via @ref velo_nursery_set_isolate,
 * the ONE writer), a faulting child bumps `contained_faults` instead of
 * latching `failed` and cancelling the siblings. Everything else about the
 * scope is unchanged: the join still completes once every child (faulted or
 * not) has reported, siblings run to completion untouched, and an explicit
 * `velo_nursery_cancel` still cancels every outstanding child regardless of
 * containment.
 *
 * Same parent/child shape as test_nursery.c's uncaught-failure case, kept
 * deliberately separate rather than folded in: an isolated scope's siblings
 * must actually FINISH (bounded yields) rather than yield forever and rely on
 * cancellation, which is the opposite of what containment is supposed to let
 * happen — sharing the sibling file's YIELDS_UNBOUNDED children would be
 * testing the wrong thing.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* ========================================================================== */
/* Child task: yield a bounded number of times, then either fault (uncaught,
 * mirroring an ordinary handler bug — the scheduler's terminal switch reports
 * the FAIL completion on the child's behalf) or report a result. */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header; /* light tier — children only send */
    int parent_id;
    int result;
    int yields_left;
    bool should_fault;
} child_task_t;

static velo_task_status_t
child_run(velo_task_header_t *self)
{
    child_task_t *c = VELO_CONTAINER_OF(self, child_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (c->yields_left > 0) {
        c->yields_left--;
        VELO_TASK_YIELD(self);
    }
    if (c->should_fault) {
        /* Fault without reporting: the scheduler's terminal path reports the
         * FAIL completion and unregisters the child — the same "index out of
         * range" shape the design document describes, at the C level. */
        VELO_RAISE_EXCEPTION(self, 42, "contained-fault test child faulted");
        /* ...and say which child it was, for the owner's join (gitea #586). */
        velo_task_set_fail_note(self, "note of a faulting child", false);
        VELO_TASK_FAIL(self);
    }
    if (!velo_subtask_complete(self, c->parent_id, &c->result,
                               sizeof(c->result))) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    /* Cancelled: report a negative sentinel so the parent's join still
     * decrements for us. */
    {
        int cancelled = -1;
        velo_subtask_complete(self, c->parent_id, &cancelled,
                              sizeof(cancelled));
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Parent task: spawn children under a (possibly isolated) nursery, join.    */
/* ========================================================================== */

#define MAX_KIDS 8

/* Yield count that outlives any test: such a child never completes on its
 * own, so it only leaves via cancellation (mirrors test_nursery.c's constant
 * of the same name/purpose). */
#define YIELDS_UNBOUNDED 1000000

typedef struct {
    velo_messaging_task_header_t header; /* messaging tier — owns a mailbox */
    velo_nursery_t nursery;
    int num_children;
    child_task_t *children[MAX_KIDS];
    bool cancel_immediately; /* cancel right after spawn, before any child runs
                              */
    int collected_sum;       /* sum of normal (non-cancelled) child results */
    int collected_count;     /* number of normal completions received */
    int cancelled_count;     /* number of cancelled completions received */
    int failed_count;        /* number of failure completions received */
    char fail_note[80];      /* the first failing child's note, copied at the
                              * join before the fini frees it (gitea #586) */
    bool had_note;           /* ...and whether the nursery had one at all */
} parent_task_t;

VELO_TASK_STATES_2(P_SPAWN, P_JOIN);

/* A child reports a negative sentinel from its terminate: path; positives are
 * normal results. !ok marks a faulted child (a FAIL completion). */
static void
collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    parent_task_t *p = (parent_task_t *)ctx;
    if (!ok) {
        p->failed_count++;
        return;
    }
    if (size >= sizeof(int)) {
        int result;
        memcpy(&result, payload, sizeof(result));
        if (result < 0) {
            p->cancelled_count++;
        } else {
            p->collected_sum += result;
            p->collected_count++;
        }
    }
}

static velo_task_status_t
parent_run(velo_task_header_t *self)
{
    parent_task_t *p = VELO_CONTAINER_OF(self, parent_task_t, header.base);

    static const velo_task_spawn_t parent_spawns[] = {
        {"child", child_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "isolate-parent", "Nursery isolate test parent",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = parent_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, P_SPAWN, P_JOIN);

P_SPAWN_label:
    for (int i = 0; i < p->num_children; i++) {
        p->children[i]->parent_id = velo_nursery_owner_id(&p->nursery);
        TEST_ASSERT_TRUE_MESSAGE(
            VELO_NURSERY_SPAWN(&p->nursery, &p->children[i]->header),
            "spawn rejected — the child cap or task registry is exhausted");
    }
    if (p->cancel_immediately) {
        velo_nursery_cancel(&p->nursery);
    }
    self->user_state = P_JOIN;
    /* fall through to the join */

P_JOIN_label:
    velo_nursery_drain(&p->nursery, self, collect_cb, p);
    if (p->nursery.outstanding > 0) {
        VELO_TASK_BLOCK_RECEIVE(self); /* park; woken on the next completion */
    }
    {
        /* What the language layers do at a join (gitea #586): read the failing
         * child's note while the scope is open, then close it. */
        const char *note = velo_nursery_fail_note(&p->nursery);
        p->had_note = note != NULL;
        if (note != NULL) {
            snprintf(p->fail_note, sizeof p->fail_note, "%s", note);
        }
        velo_nursery_fini(&p->nursery);
    }
    VELO_TASK_SUCCEED(self); /* all children joined */

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness */
/* ========================================================================== */

/* Spawn `n` children through a nursery whose containment mode is `isolate`,
 * run them to completion on a real engine, and return the parent for
 * inspection (caller frees it; children free themselves).
 *
 * `fault_mask` bit i means "child i faults instead of completing normally".
 * A non-faulting child yields `yields` times then reports `results[i]`,
 * except the trailing `n_unbounded` children (the highest indices), which
 * yield effectively forever — used where a test must prove cancellation
 * actually reached a child rather than merely raced a completion it would
 * have reached on its own. `cancel_immediately` cancels the whole scope
 * right after spawn (before any child has run a slice), to prove an
 * explicit cancel is unaffected by containment. */
static parent_task_t *
run_isolate_nursery(int n, const int *results, int yields, int fault_mask,
                    int n_unbounded, bool isolate, bool cancel_immediately)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    parent_task_t *parent = (parent_task_t *)calloc(1, sizeof(parent_task_t));
    TEST_ASSERT_NOT_NULL(parent);
    velo_messaging_task_header_init(&parent->header, 30, parent_run);
    velo_nursery_init(&parent->nursery, &parent->header.base);
    /* Set right after init, exactly as a backend that opened an isolated
     * `with Domain(isolate=True)` scope does (VM: vm_scope_push; native: the
     * emitted setter call right after velo_nursery_init). */
    velo_nursery_set_isolate(&parent->nursery, isolate);
    parent->num_children = n;
    parent->cancel_immediately = cancel_immediately;

    for (int i = 0; i < n; i++) {
        child_task_t *child = (child_task_t *)calloc(1, sizeof(child_task_t));
        TEST_ASSERT_NOT_NULL(child);
        velo_task_header_init(&child->header, 31, child_run);
        child->result = results != NULL ? results[i] : 0;
        child->yields_left = (i >= n - n_unbounded) ? YIELDS_UNBOUNDED : yields;
        child->should_fault = (fault_mask & (1 << i)) != 0;
        parent->children[i] = child;
    }

    parent->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &parent->header.base);
    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    velo_nursery_fini(&parent->nursery); /* owner leaves the registry */

    return parent;
}

void
setUp(void)
{
    velo_init();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests                                                                      */
/* ========================================================================== */

/* An isolated scope's faulting child: no latch, no sibling cancel, the
 * counter reads 1, and the join completes with BOTH siblings' results in
 * hand — the exact shape CF-S1's design describes for `http.serve`. */
void
test_nursery_isolate_contains_one_faulting_child(void)
{
    const int results[3] = {0, 20, 30}; /* child 0 faults; its result is moot */
    parent_task_t *parent =
        run_isolate_nursery(3, results, /*yields=*/2, /*fault_mask=*/0x1,
                            /*n_unbounded=*/0, /*isolate=*/true,
                            /*cancel_immediately=*/false);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_FALSE_MESSAGE(velo_nursery_failed(&parent->nursery),
                              "an isolated fault must never latch `failed`");
    TEST_ASSERT_FALSE_MESSAGE(parent->had_note,
                              "an isolated scope latches no failing child, so "
                              "it has no note to name one by (gitea #586)");
    TEST_ASSERT_EQUAL_INT(1, parent->failed_count);
    TEST_ASSERT_EQUAL_UINT32(1,
                             velo_nursery_contained_faults(&parent->nursery));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, parent->cancelled_count,
        "an isolated fault must never cancel its siblings");
    TEST_ASSERT_EQUAL_INT(2, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(50, parent->collected_sum);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* Two faulting children under one isolated scope: the counter reads 2, the
 * third (non-faulting) sibling still completes untouched. */
void
test_nursery_isolate_counts_two_faulting_children(void)
{
    const int results[3] = {0, 0, 30};
    parent_task_t *parent =
        run_isolate_nursery(3, results, /*yields=*/2, /*fault_mask=*/0x3,
                            /*n_unbounded=*/0, /*isolate=*/true,
                            /*cancel_immediately=*/false);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_FALSE(velo_nursery_failed(&parent->nursery));
    TEST_ASSERT_EQUAL_INT(2, parent->failed_count);
    TEST_ASSERT_EQUAL_UINT32(2,
                             velo_nursery_contained_faults(&parent->nursery));
    TEST_ASSERT_EQUAL_INT(0, parent->cancelled_count);
    TEST_ASSERT_EQUAL_INT(1, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(30, parent->collected_sum);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* The very same shape with containment OFF: today's behaviour is unchanged —
 * `failed` latches and the runtime siblings are cancelled. child[0] faults on
 * its first slice (yields=0); children[1..2] yield effectively forever
 * (n_unbounded=2), so they can ONLY leave via the cancel this test is
 * proving still fires — matching test_nursery.c's own
 * test_nursery_uncaught_failure_propagates shape. */
void
test_nursery_isolate_off_matches_todays_propagation(void)
{
    const int results[3] = {0, 20, 30};
    parent_task_t *parent =
        run_isolate_nursery(3, results, /*yields=*/0, /*fault_mask=*/0x1,
                            /*n_unbounded=*/2, /*isolate=*/false,
                            /*cancel_immediately=*/false);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_TRUE_MESSAGE(velo_nursery_failed(&parent->nursery),
                             "off, a fault must still latch `failed`");
    /* gitea #586: the latching child's note reached the owner, word for word,
     * through its completion record. */
    TEST_ASSERT_TRUE_MESSAGE(parent->had_note, "the failing child's note");
    TEST_ASSERT_EQUAL_STRING("note of a faulting child", parent->fail_note);
    TEST_ASSERT_EQUAL_INT(1, parent->failed_count);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        0, velo_nursery_contained_faults(&parent->nursery),
        "the counter must stay at 0 when containment was never turned on");
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, parent->cancelled_count,
                                  "off, siblings must still be cancelled");
    TEST_ASSERT_EQUAL_INT(0, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* An explicit velo_nursery_cancel on an isolated scope is untouched: every
 * outstanding child is still cancelled, and cancellation (a DONE completion,
 * never a FAIL one) never bumps contained_faults. */
void
test_nursery_isolate_explicit_cancel_still_cancels(void)
{
    const int results[3] = {0, 0, 0};
    parent_task_t *parent =
        run_isolate_nursery(3, results, /*yields=*/0, /*fault_mask=*/0x0,
                            /*n_unbounded=*/3, /*isolate=*/true,
                            /*cancel_immediately=*/true);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_FALSE(velo_nursery_failed(&parent->nursery));
    TEST_ASSERT_EQUAL_UINT32(0,
                             velo_nursery_contained_faults(&parent->nursery));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        3, parent->cancelled_count,
        "cancel must still reach every child of an isolated scope");
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nursery_isolate_contains_one_faulting_child);
    RUN_TEST(test_nursery_isolate_counts_two_faulting_children);
    RUN_TEST(test_nursery_isolate_off_matches_todays_propagation);
    RUN_TEST(test_nursery_isolate_explicit_cancel_still_cancels);
    return UNITY_END();
}
