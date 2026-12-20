/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery_sync_call_order.c
 * @brief Integration test: a SYNC-CALL child runs as its owner's inline
 * frames would (gitea #423, #563 S9; docs/lang/execution-order.md D2).
 *
 * The C backend lowers `v = f(...)` of a parking callee to a hidden spawn
 * (velo__nursery_spawn_sync_call) plus an await; the VM runs the callee as
 * frames of the caller, with no scheduling event between the call and the
 * callee's first statement, or between the callee's return and the caller's
 * next statement. The runtime closes that gap at the three hand-off edges
 * (types.h velo_credit_record_t::sync_call), each pinned here by an ORDER
 * LOG against a sibling that was spawned FIRST and is still queued:
 *
 *  - the spawn queues the callee at the band's HEAD, so it starts before
 *    the earlier-spawned sibling (`C1` before `S1`);
 *  - its terminal credit wakes the owner at the HEAD, so the owner's next
 *    step follows the callee's end before the sibling's next step (`O`
 *    right after `C2`);
 *  - a TERMINATE signal re-queues a parked callee at the HEAD, so its
 *    cancel chain precedes the sibling's, signalled by the same sweep (`C!`
 *    before `S!`);
 *  - a cancel DESCENDS the chain of in-flight sync calls (gitea #616): the
 *    callee's own scope is inner to the owner's, so its children are
 *    signalled before the owner's other children (`T!` before `S!`).
 *
 * One scheduler, one core: the orders are class D (deterministic at
 * `--cores 1`), which is the only place a test may assert them exactly.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/timer.h"

#include "unity.h"

/* ========================================================================== */
/* The order log                                                              */
/* ========================================================================== */

static char g_log[128];

static void
log_event(const char *token)
{
    size_t len = strlen(g_log);
    if (len > 0 && len < sizeof g_log - 1) {
        g_log[len++] = ' ';
        g_log[len] = '\0';
    }
    strncat(g_log + len, token, sizeof g_log - len - 1);
}

/* ========================================================================== */
/* Child task: log a step per run, yield between steps or park at once       */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header; /* light tier */
    char tag;                  /* 'C' = the sync-called callee, 'S' = sibling */
    int steps;                 /* runs before SUCCESS (yields between them) */
    int step;                  /* runs so far */
    bool park;                 /* sleep on the first run; leaves on a signal */
} child_task_t;

static velo_task_status_t
child_run(velo_task_header_t *self)
{
    child_task_t *c = VELO_CONTAINER_OF(self, child_task_t, header);
    char token[4] = {c->tag, '0', '\0', '\0'};

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    c->step++;
    token[1] = (char)('0' + c->step);
    log_event(token);
    if (c->park) {
        /* A timer park (p09k's `time.sleep(3000ms)`), held by the timer
         * registry: the owner's cancel cancels the timer and re-queues the
         * child straight to terminate:. */
        return velo_task_sleep_ms(self, 3000);
    }
    if (c->step < c->steps) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    token[1] = '!';
    log_event(token);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Owner task: spawn the sibling, then the sync call; wait; join             */
/* ========================================================================== */

enum {
    MODE_ORDER = 0, /* uncancelled: the call's wait, then the join */
    MODE_CANCEL = 1 /* both children park; a timer wakes the owner to cancel */
};

/* ========================================================================== */
/* Middle task: a sync-called callee that owns a scope of its own (#616)     */
/* ========================================================================== */

/* The `middle` of nestd.velo: spawns its own sibling ('T') and makes its own
 * sync call ('D'), both parking, then waits for the call. Its terminate path
 * is the emitted cleanup's shape: unwind, cancel its scope, join it. */
typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    child_task_t *sibling;
    child_task_t *callee;
} middle_task_t;

VELO_TASK_STATES_2(M_SPAWN, M_JOIN);

static velo_task_status_t
middle_run(velo_task_header_t *self)
{
    middle_task_t *m = VELO_CONTAINER_OF(self, middle_task_t, header.base);

    static const velo_task_spawn_t middle_spawns[] = {
        {"child", child_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "middle", "sync-call order test middle callee",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = middle_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, M_SPAWN, M_JOIN);

M_SPAWN_label:
    log_event("M1");
    velo_nursery_init(&m->nursery, self);
    TEST_ASSERT_TRUE(VELO_NURSERY_SPAWN(&m->nursery, &m->sibling->header));
    TEST_ASSERT_TRUE(
        velo__nursery_spawn_sync_call(&m->nursery, &m->callee->header));
    /* Park on the call; only the owner's cancel ends it here. */
    self->user_state = M_JOIN;
    VELO_TASK_BLOCK_RECEIVE(self);

M_JOIN_label:
    if (velo_nursery_drain(&m->nursery, self, NULL, NULL) > 0) {
        self->user_state = M_JOIN;
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    log_event("M2");
    velo_nursery_fini(&m->nursery);
    VELO_TASK_SUCCEED(self);

terminate:
    VELO_TASK_UNWIND_BEGIN(self);
    log_event("M!");
    velo_nursery_cancel(&m->nursery);
    self->user_state = M_JOIN;
    goto M_JOIN_label;
}

typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    child_task_t *sibling;
    child_task_t *callee;
    middle_task_t *middle; /* non-NULL: the sync call is to THIS (#616) */
    int mode;
} owner_task_t;

VELO_TASK_STATES_3(O_SPAWN, O_CALL, O_JOIN);

static velo_task_status_t
owner_run(velo_task_header_t *self)
{
    owner_task_t *o = VELO_CONTAINER_OF(self, owner_task_t, header.base);

    static const velo_task_spawn_t owner_spawns[] = {
        {"child", child_run, {0, 1, 0}},
        {"middle", middle_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "owner", "sync-call order test owner",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = owner_spawns, .spawn_count = 2);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_3(self, O_SPAWN, O_CALL, O_JOIN);

O_SPAWN_label:
    /* The sibling FIRST (it is queued, not run: a spawn never runs the
     * child), then the sync call's hidden spawn. */
    TEST_ASSERT_TRUE(VELO_NURSERY_SPAWN(&o->nursery, &o->sibling->header));
    TEST_ASSERT_TRUE(velo__nursery_spawn_sync_call(
        &o->nursery,
        o->middle != NULL ? &o->middle->header.base : &o->callee->header));
    if (o->mode == MODE_CANCEL) {
        /* Let both children run to their park, then cancel from a timer
         * wake: the signal sweep then finds BOTH parked. */
        self->user_state = O_JOIN;
        return velo_task_receive_timeout(self, 20);
    }
    self->user_state = O_CALL;
    /* fall through: the call's await */

O_CALL_label:
    /* The callee's completion is credited by the drain, which clears the
     * nursery's sync_call slot (velo_nursery_forget_child_at) — the one
     * runtime-visible "the call returned". */
    velo_nursery_drain(&o->nursery, self, NULL, NULL);
    if (o->nursery.sync_call.id != 0) {
        self->user_state = O_CALL;
        VELO_TASK_BLOCK_RECEIVE(self); /* woken by the next credit */
    }
    log_event("O");
    self->user_state = O_JOIN;
    /* fall through: the scope's join */

O_JOIN_label:
    if (o->mode == MODE_CANCEL && velo_task_timed_out(self)) {
        log_event("X");
        velo_nursery_cancel(&o->nursery);
    }
    if (velo_nursery_drain(&o->nursery, self, NULL, NULL) > 0) {
        self->user_state = O_JOIN;
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness                                                                    */
/* ========================================================================== */

static child_task_t *
make_child(char tag, int steps, bool park)
{
    child_task_t *c = (child_task_t *)calloc(1, sizeof *c);
    TEST_ASSERT_NOT_NULL(c);
    velo_task_header_init(&c->header, 31, child_run);
    c->tag = tag;
    c->steps = steps;
    c->park = park;
    return c;
}

/* Run one owner through a real single-core engine (the test_nursery.c
 * shape: the harness owns the owner, the queue owns the children). */
static void
run_owner_impl(int mode, int sibling_steps, int callee_steps, bool park,
               bool nested)
{
    g_log[0] = '\0';

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    owner_task_t *owner = (owner_task_t *)calloc(1, sizeof *owner);
    TEST_ASSERT_NOT_NULL(owner);
    velo_messaging_task_header_init(&owner->header, 30, owner_run);
    velo_nursery_init(&owner->nursery, &owner->header.base);
    owner->mode = mode;
    owner->sibling = make_child('S', sibling_steps, park);
    owner->callee = nested ? NULL : make_child('C', callee_steps, park);
    if (nested) {
        /* The sync call goes to a middle callee instead: its own sibling
         * 'T' and its own sync-called 'D', both parking. */
        middle_task_t *m = (middle_task_t *)calloc(1, sizeof *m);
        TEST_ASSERT_NOT_NULL(m);
        velo_messaging_task_header_init(&m->header, 31, middle_run);
        m->sibling = make_child('T', 1, park);
        m->callee = make_child('D', 1, park);
        owner->middle = m;
    }

    owner->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &owner->header.base);
    velo_engine_run(engine);

    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_SUCCESS,
                                  owner->header.base.sched_state,
                                  "the owner did not complete");

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    velo_nursery_fini(&owner->nursery);
    free(owner);
}

static void
run_owner(int mode, int sibling_steps, int callee_steps, bool park)
{
    run_owner_impl(mode, sibling_steps, callee_steps, park, /*nested=*/false);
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

/* Uncancelled (p09's shape): the callee's first step precedes the
 * earlier-spawned sibling's (the spawn hand-off), and the owner's step
 * follows the callee's end before the sibling's next step (the terminal
 * hand-off). With the spawn at the tail the log reads `S1 C1 S2 C2 O S3`;
 * with the wake at the tail, `C1 S1 C2 S2 O S3`. */
void
test_sync_call_child_runs_before_queued_sibling_and_returns_first(void)
{
    run_owner(MODE_ORDER, /*sibling_steps=*/3, /*callee_steps=*/2,
              /*park=*/false);
    TEST_ASSERT_EQUAL_STRING("C1 S1 C2 O S2 S3", g_log);
}

/* Cancelled while both children are parked (p09k's shape): the cancel
 * sweep signals the sibling first (children[] order), yet the callee's
 * chain runs first (the signal hand-off). With the signal at the tail the
 * log reads `C1 S1 X S! C!`. */
void
test_sync_call_child_cancel_chain_precedes_sibling(void)
{
    run_owner(MODE_CANCEL, /*sibling_steps=*/1, /*callee_steps=*/1,
              /*park=*/true);
    TEST_ASSERT_EQUAL_STRING("C1 S1 X C! S!", g_log);
}

/* NESTED sync calls under a cancel (gitea #616, nestd.velo's shape): the
 * owner's cancel descends into the in-flight callee's own scope and signals
 * ITS children first (`D`, then `T`), then the owner's (`M` at the head,
 * then `S`) — every open Domain innermost first, as the VM's frames unwind.
 * Without the descent the callee's scope is signalled only when the callee
 * runs its terminate path, behind the owner's sibling: `X M! D! S! T! M2`. */
void
test_sync_call_cancel_descends_into_callee_scope(void)
{
    run_owner_impl(MODE_CANCEL, /*sibling_steps=*/1, /*callee_steps=*/1,
                   /*park=*/true, /*nested=*/true);
    TEST_ASSERT_EQUAL_STRING("M1 D1 S1 T1 X M! D! T! S! M2", g_log);
}

/* The primitive itself: a task queued at the FRONT dispatches before one
 * queued at the tail earlier, and a later tail queue lands behind both. */
void
test_queue_task_front_dispatches_first(void)
{
    g_log[0] = '\0';
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    child_task_t *a = make_child('S', 1, false);
    child_task_t *b = make_child('C', 1, false);
    child_task_t *c = make_child('T', 1, false);
    child_task_t *all[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        all[i]->header.sched_state = VELO_TASK_STATUS_READY;
    }
    velo_scheduler_queue_task(scheduler, &a->header);
    velo_scheduler_queue_task_front(scheduler, &b->header);
    velo_scheduler_queue_task(scheduler, &c->header);
    for (int i = 0; i < 3; i++) {
        /* The queue's reference is the only one left: each frees itself
         * at its SUCCESS, as a nursery child does after its spawn. */
        velo_task_release(&all[i]->header);
    }
    velo_engine_run(engine);
    TEST_ASSERT_EQUAL_STRING("C1 S1 T1", g_log);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sync_call_child_runs_before_queued_sibling_and_returns_first);
    RUN_TEST(test_sync_call_child_cancel_chain_precedes_sibling);
    RUN_TEST(test_sync_call_cancel_descends_into_callee_scope);
    RUN_TEST(test_queue_task_front_dispatches_first);
    return UNITY_END();
}
