/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery_nested.c
 * @brief Integration test: a task that is BOTH a nursery child and a nursery
 *        owner — the core-level half of the nested-nursery epic (backlog #60).
 *
 * The language cannot express this yet: a spawned child has no owner, so
 * `with Domain()` inside one fails. Before teaching the lowering, the question
 * is whether the RUNTIME supports the shape at all, because an attempt at the
 * lowering suggested it does not — an owner-child ran its grandchild and then
 * BOTH it and its own parent lost their continuations.
 *
 * This file asks that question with no language involved:
 *
 *     root (messaging, owns R) -> mid (messaging, R's child, owns M)
 *                                     -> leaf (light, M's child)
 *
 * `mid` holds two roles at once. It has ONE registry id with TWO HOLDS on it —
 * root's spawn takes one so root can signal it, and its own velo_nursery_init
 * takes the other so leaf can report to it (acquire reuses an existing
 * registration rather than adding a second) — and the completion path has to
 * keep the roles apart.
 *
 * The chain that must hold: leaf reports to M, mid's join drains it, mid then
 * reports to R, root's join drains that. Any break shows up as a missing
 * marker rather than a hang, because every step publishes one.
 *
 * The SECOND case is about that hold count, and it is the shape the first case
 * cannot reach: mid CLOSES its own nursery and keeps running. Its fini releases
 * a hold, and if root's spawn never took one, that release was the last —
 * unregistering a task that is still alive. root's `cancel` then skips it
 * (velo_nursery_slot_is_our_child finds a NULL slot) and the cancel silently
 * does nothing. Measured through the language before it was fixed here: a child
 * that had closed a Domain ran its full 5s sleep against a `d.cancel()` that
 * should have stopped it in 50ms, on BOTH backends — and codegen-parity cannot
 * see that, because the two agree, both wrongly.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* Ordered markers, so a break names itself rather than showing up as a hang. */
static int g_leaf_ran;
static int g_mid_joined;   /* mid's own join completed */
static int g_mid_reported; /* mid reported up to root */
static int g_root_joined;  /* root's join completed */
static int g_leaf_result;  /* what mid collected from leaf */
static int g_mid_result;   /* what root collected from mid */

/* LINGER mode (the second case): mid keeps running after closing its own
 * nursery, and root cancels it there. */
static int g_linger;          /* mode selector, read by both mid and root */
static int g_mid_after_close; /* mid is alive PAST its own velo_nursery_fini */
static int g_mid_terminated;  /* root's cancel actually reached it */

/* How many slices mid lingers before giving up and reporting normally. The
 * BOUND is what keeps a broken cancel a FAILED ASSERTION instead of a hung
 * suite: root needs one slice to observe g_mid_after_close and one to signal,
 * so anything past a handful is margin. */
enum { MID_LINGER_SLICES = 64 };

/* ---------------------------------------------------------------- leaf --- */

typedef struct {
    velo_task_header_t header;
    int parent_id;
    int result;
} leaf_task_t;

static velo_task_status_t
leaf_run(velo_task_header_t *self)
{
    leaf_task_t *l = VELO_CONTAINER_OF(self, leaf_task_t, header);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    g_leaf_ran = 1;
    if (!velo_subtask_complete(self, l->parent_id, &l->result,
                               sizeof(l->result))) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ----------------------------------------------------------------- mid --- */

/* BOTH a child (of root's nursery) and an owner (of its own). Messaging tier
 * because an owner joins by parking on its mailbox. */
typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery; /* its own — the second role */
    int parent_id;          /* where it reports UP */
    int result;
    int lingered; /* slices spent alive past its own fini */
    leaf_task_t *leaf;
} mid_task_t;

VELO_TASK_STATES_3(MID_SPAWN, MID_JOIN, MID_LINGER);

static void
mid_collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    (void)ctx;
    (void)ok;
    if (size >= sizeof(int)) {
        memcpy(&g_leaf_result, payload, sizeof(g_leaf_result));
    }
}

static velo_task_status_t
mid_run(velo_task_header_t *self)
{
    mid_task_t *m = VELO_CONTAINER_OF(self, mid_task_t, header.base);
    /* The spawn target must be DECLARED — velo__nursery_spawn_checked asserts
     * it, so a task's info block is the authority on what it may spawn. mid
     * declares MESSAGING because it owns a nursery, which is the whole point of
     * this test. */
    static const velo_task_spawn_t mid_spawns[] = {
        {"nested-leaf", leaf_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "nested-mid", "Child that owns its own nursery",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = mid_spawns, .spawn_count = 1);
    /* ENTRY_2, and the YIELD arm is REQUIRED rather than decoration: in linger
     * mode this task yields, and ENTRY_1 dispatches only READY/INFO/TERMINATING
     * — a YIELD sched_state would fall to `default:` and FAIL the task. Both
     * labels enter the same user_state dispatch, so a resumed mid picks up
     * where it left off. */
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_3(self, MID_SPAWN, MID_JOIN, MID_LINGER);

MID_SPAWN_label:
    /* The second registration. root's spawn already registered this task so it
     * could be signalled; this one exists so leaf has somewhere to report. */
    velo_nursery_init(&m->nursery, self);
    m->leaf->parent_id = velo_nursery_owner_id(&m->nursery);
    if (!VELO_NURSERY_SPAWN(&m->nursery, &m->leaf->header)) {
        TEST_FAIL_MESSAGE("mid could not spawn its leaf");
    }
    self->user_state = MID_JOIN;
    /* fall through */

MID_JOIN_label:
    VELO_NURSERY_JOIN(&m->nursery, self, mid_collect_cb, m);
    velo_nursery_fini(&m->nursery);
    g_mid_joined = 1;
    if (g_linger) {
        self->user_state = MID_LINGER;
        /* fall through */
    } else {
        /* Only now report UP. If the two roles are confused, this is the step
         * that never happens — or happens against the wrong registry slot. */
        if (!velo_subtask_complete(self, m->parent_id, &m->result,
                                   sizeof(m->result))) {
            VELO_TASK_YIELD(self);
        }
        g_mid_reported = 1;
        VELO_TASK_SUCCEED(self);
    }

MID_LINGER_label:
    /* ALIVE PAST ITS OWN fini — the whole point of the second case. The
     * nursery this task owned is closed and its hold on the registration
     * released, but the task is still running and must still be addressable,
     * because root is about to signal it by registry id.
     *
     * Publishing the marker BEFORE the bound is checked matters: root waits on
     * it, so a mid that never got here must not leave root spinning to its own
     * bound as well. */
    g_mid_after_close = 1;
    if (++m->lingered < MID_LINGER_SLICES) {
        VELO_TASK_YIELD(self);
    }
    /* The bound expired: root's cancel never arrived. Report normally so the
     * suite FAILS on g_mid_terminated rather than hanging — a hang says
     * nothing about which end broke. */
    if (!velo_subtask_complete(self, m->parent_id, &m->result,
                               sizeof(m->result))) {
        VELO_TASK_YIELD(self);
    }
    g_mid_reported = 1;
    VELO_TASK_SUCCEED(self);

terminate:
    g_mid_terminated = 1;
    /* Termination Cleanup Invariant: release what this task owns. With the
     * JOIN PIN a skipped fini leaks the whole task, not just the child array.
     * Safe on a never-opened or already-finied nursery (zeroed / idempotent).
     */
    velo_nursery_cancel(&m->nursery);
    velo_nursery_fini(&m->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- root --- */

static velo_task_status_t mid_run(velo_task_header_t *self);

typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    mid_task_t *mid;
} root_task_t;

VELO_TASK_STATES_3(ROOT_SPAWN, ROOT_WAIT, ROOT_JOIN);

static void
root_collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    (void)ctx;
    (void)ok;
    if (size >= sizeof(int)) {
        memcpy(&g_mid_result, payload, sizeof(g_mid_result));
    }
}

static velo_task_status_t
root_run(velo_task_header_t *self)
{
    root_task_t *r = VELO_CONTAINER_OF(self, root_task_t, header.base);
    static const velo_task_spawn_t root_spawns[] = {
        {"nested-mid", mid_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "nested-root", "Owner whose child is also an owner",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = root_spawns, .spawn_count = 1);
    /* ENTRY_2 for the same reason mid needs it: ROOT_WAIT yields. */
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_3(self, ROOT_SPAWN, ROOT_WAIT, ROOT_JOIN);

ROOT_SPAWN_label:
    velo_nursery_init(&r->nursery, self);
    r->mid->parent_id = velo_nursery_owner_id(&r->nursery);
    if (!VELO_NURSERY_SPAWN(&r->nursery, &r->mid->header.base)) {
        TEST_FAIL_MESSAGE("root could not spawn mid");
    }
    self->user_state = g_linger ? ROOT_WAIT : ROOT_JOIN;
    if (!g_linger) {
        goto ROOT_JOIN_label;
    }
    /* fall through */

ROOT_WAIT_label:
    /* Wait until mid is PAST its own velo_nursery_fini, then cancel. Cancelling
     * before that would prove nothing: mid would still be holding its own
     * nursery open, so its registration would still be held either way and the
     * cancel would land whether or not the spawn counts as a holder. The whole
     * question is whether a child that has CLOSED its nursery is still
     * addressable. */
    if (!g_mid_after_close) {
        VELO_TASK_YIELD(self);
    }
    velo_nursery_cancel(&r->nursery);
    self->user_state = ROOT_JOIN;
    /* fall through */

ROOT_JOIN_label:
    VELO_NURSERY_JOIN(&r->nursery, self, root_collect_cb, r);
    velo_nursery_fini(&r->nursery);
    g_root_joined = 1;
    VELO_TASK_SUCCEED(self);

terminate:
    /* Same obligation as mid's terminate: — see the note there. */
    velo_nursery_cancel(&r->nursery);
    velo_nursery_fini(&r->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ------------------------------------------------------------- harness --- */

static void
run_nested(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    leaf_task_t *leaf = (leaf_task_t *)calloc(1, sizeof(*leaf));
    TEST_ASSERT_NOT_NULL(leaf);
    velo_task_header_init(&leaf->header, 41, leaf_run);
    leaf->result = 7;

    mid_task_t *mid = (mid_task_t *)calloc(1, sizeof(*mid));
    TEST_ASSERT_NOT_NULL(mid);
    velo_messaging_task_header_init(&mid->header, 42, mid_run);
    mid->leaf = leaf;
    mid->result = 11;

    root_task_t *root = (root_task_t *)calloc(1, sizeof(*root));
    TEST_ASSERT_NOT_NULL(root);
    velo_messaging_task_header_init(&root->header, 43, root_run);
    root->mid = mid;

    root->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &root->header.base);
    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    free(root);
}

/* Every registry slot must be back — nothing leaked an id. Same helper
 * test_nursery_stack.c carries, for the same reason: both cases below assert
 * it, and one copy each is how the two drift.
 *
 * g_velo_task_registry is a PROCESS global that setUp does not reset (a test
 * cannot safely zero it — it is the runtime's own state, not the fixture's), so
 * a slot leaked by an earlier case is reported here under a later case's name.
 * Read a failure as "some case in this file leaked an id", then bisect by
 * running them singly. */
static void
assert_registry_drained(void)
{
    for (int i = 0; i < VELO_CONFIG_MAX_TASKS; i++) {
        TEST_ASSERT_NULL_MESSAGE(g_velo_task_registry[i],
                                 "a registry slot survived the run");
    }
}

static void
setUp_globals(void)
{
    g_leaf_ran = 0;
    g_mid_joined = 0;
    g_mid_reported = 0;
    g_root_joined = 0;
    g_leaf_result = 0;
    g_mid_result = 0;
    g_linger = 0;
    g_mid_after_close = 0;
    g_mid_terminated = 0;
    velo_scheduler_reset_ids();
}

void
setUp(void)
{
    setUp_globals();
}

void
tearDown(void)
{
}

/* The full owner-child chain, pinned end to end. This test used to pin the
 * LIMIT (an owner-child was freed the moment its join parked — the join-pin
 * note in velo_nursery_init tells that story); now it pins the capability.
 * Each marker names its step, so a regression reports where the chain broke
 * rather than hanging. */
static void
test_child_owning_a_nursery_joins_and_reports_up(void)
{
    run_nested();
    /* The grandchild ran... */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_leaf_ran, "leaf never ran");
    /* ...its completion woke the parked owner-child, whose join drained it. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(7, g_leaf_result,
                                  "mid never collected leaf's result");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_mid_joined,
                                  "mid's join never completed");
    /* The owner-child then reported UP, and the grandparent's join drained
     * that — the two roles kept apart all the way. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_mid_reported, "mid never reported up");
    TEST_ASSERT_EQUAL_INT_MESSAGE(11, g_mid_result,
                                  "root never collected mid's result");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_root_joined,
                                  "root's join never completed");
    /* And the registry drained: neither role left a slot behind, which pins
     * the unregister-a-stranger / leaked-slot class for one full loop. */
    assert_registry_drained();
}

/* A child that has CLOSED its own nursery is still cancellable by its parent.
 *
 * The hold count is the whole mechanism: mid's velo_nursery_fini releases ITS
 * hold on mid's registration, and root's spawn has to be holding the other one
 * or that release clears the slot out from under a running task. With the slot
 * NULL, velo_nursery_cancel's identity test (velo_nursery_slot_is_our_child)
 * answers false and the child is skipped — a cancel that silently cancels
 * nothing, which is the worst shape available: no error, no diagnostic, just a
 * child that keeps running.
 *
 * mid's linger is BOUNDED, so a regression fails on g_mid_terminated here
 * rather than hanging the suite. */
static void
test_cancel_reaches_a_child_that_closed_its_own_nursery(void)
{
    g_linger = 1;
    run_nested();
    /* The premise: mid really did close its own nursery and keep running. If
     * this is 0 the case proves nothing about cancellation, so assert it before
     * the thing under test. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_mid_joined,
                                  "mid's own join never completed");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_mid_after_close,
                                  "mid never reached the linger past its fini");
    /* The thing under test. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_mid_terminated,
        "root's cancel never reached mid — it closed its own nursery and "
        "unregistered itself while still running");
    /* mid must have been CANCELLED rather than have run out its bound and
     * reported normally: both end with root joining, and only this tells them
     * apart. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, g_mid_reported,
        "mid reported normally — its linger bound expired before the cancel");
    /* Cancellation JOINS: the runtime reports a terminated child to its owner,
     * so root's join still completes rather than hanging. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_root_joined,
                                  "root's join never completed after cancel");
    /* A cancelled child must not leave its id behind either: the runtime's
     * terminal report unregisters it, which is the same clear the new
     * spawn-side hold relies on. */
    assert_registry_drained();
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_child_owning_a_nursery_joins_and_reports_up);
    RUN_TEST(test_cancel_reaches_a_child_that_closed_its_own_nursery);
    return UNITY_END();
}
