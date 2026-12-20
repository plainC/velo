/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery_system.c
 * @brief System test: structured-concurrency nursery on the real multi-core
 *        engine.
 *
 * Boots a full SYS_CORES-scheduler engine cluster on real OS threads — the same
 * topology main.c's run_cluster builds — and drives a velo_nursery end to end
 * through it: a messaging parent, seeded onto core 0, spawns child tasks, joins
 * them (parking with VELO_TASK_BLOCK_RECEIVE), and the cluster shuts down
 * cleanly. Unlike the single-scheduler integration test, this exercises the
 * production stack: per-thread schedulers, the engine tick loop, idle-core
 * backoff/sleep, the wakeup path, and teardown — for both the happy join and
 * cooperative cancellation.
 *
 * The nursery itself stays on core 0 (children are queued READY, and the engine
 * only steals INIT tasks), so the other cores idle and exit cleanly; the point
 * is that the feature works unchanged inside the real runtime, not just a
 * hand-rolled harness. Results are published through atomics and read after the
 * threads join.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

#define SYS_CORES 3
#define SYS_CHILDREN 6
/* 1 + 2 + ... + SYS_CHILDREN: the expected sum of normal results. */
#define SYS_RESULT_SUM (SYS_CHILDREN * (SYS_CHILDREN + 1) / 2)
#define YIELDS_UNBOUNDED 1000000

/* Final tallies, written on core 0 and read by the main thread after join. */
static atomic_int g_collected_count;
static atomic_int g_collected_sum;
static atomic_int g_cancelled_count;
static atomic_int g_join_done;
/* Spawn rejections, latched from the parent task. Asserted on the MAIN thread
 * after the join, never in the task: this file runs its parent on a spawned OS
 * thread, and Unity signals failure by longjmp to an AbortFrame owned by the
 * main thread — jumping across threads is undefined. Every other check here
 * follows the same latch-then-assert shape. */
static atomic_int g_spawn_rejected;

/* Reset the global scheduler-id counter so each case's cluster lands at ids
 * 0..SYS_CORES-1 — the engine's steal sweep and g_velo_schedulers[] indexing
 * assume a scheduler's id equals its slot. Safe here because the previous case
 * destroyed its schedulers (clearing their g_velo_schedulers[] slots) before
 * this runs. */
static void
velo_test_reset_scheduler_ids(void)
{
    velo_scheduler_reset_ids();
}

void
setUp(void)
{
    atomic_store(&g_collected_count, 0);
    atomic_store(&g_collected_sum, 0);
    atomic_store(&g_cancelled_count, 0);
    atomic_store(&g_join_done, 0);
    atomic_store(&g_spawn_rejected, 0);
    /* Fresh cluster per case: ids must land at 0..SYS_CORES-1. */
    velo_test_reset_scheduler_ids();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Child task: yield a few times, report a result, succeed (or terminate)     */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header; /* light tier — children only send */
    int parent_id;
    int result;
    int yields_left;
} sys_child_t;

static velo_task_status_t
sys_child_run(velo_task_header_t *self)
{
    sys_child_t *c = VELO_CONTAINER_OF(self, sys_child_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (c->yields_left > 0) {
        c->yields_left--;
        VELO_TASK_YIELD(self);
    }
    if (!velo_subtask_complete(self, c->parent_id, &c->result,
                               sizeof(c->result))) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    /* Cancelled: report a negative sentinel so the join still decrements. */
    {
        int cancelled = -1;
        velo_subtask_complete(self, c->parent_id, &cancelled,
                              sizeof(cancelled));
    }
    return VELO_TASK_STATUS_SUCCESS;
}

static void
sys_collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    (void)ctx;
    (void)ok;
    if (size >= sizeof(int)) {
        int result;
        memcpy(&result, payload, sizeof(result));
        if (result < 0) {
            atomic_fetch_add(&g_cancelled_count, 1);
        } else {
            atomic_fetch_add(&g_collected_count, 1);
            atomic_fetch_add(&g_collected_sum, result);
        }
    }
}

/* ========================================================================== */
/* Parent task: init the nursery on its own core, spawn, optionally cancel, */
/* then join */
/* ========================================================================== */

typedef struct {
    velo_messaging_task_header_t header; /* messaging tier — owns a mailbox */
    velo_nursery_t nursery;
    int num_children;
    int cancel; /* cancel all children right after spawning */
    sys_child_t *children[SYS_CHILDREN];
} sys_parent_t;

VELO_TASK_STATES_2(SP_SPAWN, SP_JOIN);

static velo_task_status_t
sys_parent_run(velo_task_header_t *self)
{
    sys_parent_t *p = VELO_CONTAINER_OF(self, sys_parent_t, header.base);

    static const velo_task_spawn_t sys_spawns[] = {
        {"sys-child", sys_child_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "sys-parent", "Nursery system-test parent",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = sys_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, SP_SPAWN, SP_JOIN);

SP_SPAWN_label:
    /* Bind the nursery here, on the core that actually runs the parent, so the
     * owner's home (and children's completions) resolve to this scheduler. */
    velo_nursery_init(&p->nursery, self);
    for (int i = 0; i < p->num_children; i++) {
        p->children[i]->parent_id = velo_nursery_owner_id(&p->nursery);
        if (!VELO_NURSERY_SPAWN(&p->nursery, &p->children[i]->header)) {
            atomic_fetch_add(&g_spawn_rejected, 1);
        }
    }
    if (p->cancel) {
        velo_nursery_cancel(&p->nursery);
    }
    self->user_state = SP_JOIN;
    /* fall through */

SP_JOIN_label:
    /* The canonical join barrier: drain + park-until-empty in one step. A
     * BLOCKED_RECEIVE wake re-enters here (user_state == SP_JOIN) until every
     * child has reported. Cancellation, when requested, was issued in SP_SPAWN,
     * so the join itself is the simple form. */
    VELO_NURSERY_JOIN(&p->nursery, self, sys_collect_cb, p);
    velo_nursery_fini(&p->nursery); /* owner leaves the registry */
    atomic_store(&g_join_done, 1);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Cluster harness                                                            */
/* ========================================================================== */

typedef struct {
    velo_engine_t *engine;
} sys_payload_t;

static void *
sys_thread_entry(void *arg)
{
    sys_payload_t *pl = (sys_payload_t *)arg;
    /* Set this OS thread's scheduler id so in-task messaging/nursery_init bind
     * to the core it runs on. */
    velo_worker_attach(pl->engine->root_scheduler);
    velo_engine_run(pl->engine);
    return NULL;
}

/* Build a SYS_CORES cluster, seed `parent` onto core 0, run until the join
 * publishes g_join_done (bounded), then shut down and tear everything down. */
static void
run_nursery_cluster(sys_parent_t *parent)
{
    velo_thread_t threads[SYS_CORES];
    sys_payload_t payloads[SYS_CORES];
    velo_scheduler_t *topo[SYS_CORES];

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();

    for (uint32_t i = 0; i < SYS_CORES; i++) {
        topo[i] =
            velo_scheduler_create(); /* ids 0..SYS_CORES-1 (reset above) */
        TEST_ASSERT_NOT_NULL(topo[i]);
        velo_scheduler_set_sync(topo[i], mutex, cond);
        velo_worker_attach(topo[i]); /* register in g_velo_schedulers[i] */
    }
    for (uint32_t i = 0; i < SYS_CORES; i++) {
        payloads[i].engine = velo_engine_create(topo[i], SYS_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }

    /* Seed the parent onto core 0; it registers itself (nursery_init) when run.
     */
    parent->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[0], &parent->header.base);

    for (uint32_t i = 0; i < SYS_CORES; i++) {
        velo_thread_spawn(&threads[i], sys_thread_entry, &payloads[i]);
    }

    /* Wait (bounded ~2s) for the join to publish its result rather than racing
     * a fixed sleep; on a bug the wait times out and the assertions still fire.
     */
    for (int spins = 0; spins < 2000 && !atomic_load(&g_join_done); spins++) {
        velo_thread_sleep_ns(1000000);
    }

    for (uint32_t i = 0; i < SYS_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    for (uint32_t i = 0; i < SYS_CORES; i++) {
        velo_thread_join(&threads[i]);
    }

    for (uint32_t i = 0; i < SYS_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
}

/* Allocate a parent (owned by this harness; it reaches SUCCESS while queued, so
 * the runtime never frees it) with `n` children whose first `n - n_unbounded`
 * complete after `yields` and whose trailing `n_unbounded` run effectively
 * forever. */
static sys_parent_t *
make_parent(int n, int yields, int n_unbounded, int cancel)
{
    sys_parent_t *parent = (sys_parent_t *)calloc(1, sizeof(sys_parent_t));
    TEST_ASSERT_NOT_NULL(parent);
    velo_messaging_task_header_init(&parent->header, 0, sys_parent_run);
    parent->num_children = n;
    parent->cancel = cancel;

    for (int i = 0; i < n; i++) {
        sys_child_t *child = (sys_child_t *)calloc(1, sizeof(sys_child_t));
        TEST_ASSERT_NOT_NULL(child);
        velo_task_header_init(&child->header, 0, sys_child_run);
        child->result = i + 1; /* results 1..n => sum SYS_RESULT_SUM */
        child->yields_left = (i >= n - n_unbounded) ? YIELDS_UNBOUNDED : yields;
        parent->children[i] = child;
    }
    return parent;
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

/* Happy path: a parent spawns SYS_CHILDREN children that each yield a few times
 * and complete; the join collects every result on the live multi-core engine.
 */
void
test_nursery_system_spawn_join(void)
{
    sys_parent_t *parent = make_parent(SYS_CHILDREN, /*yields=*/2,
                                       /*n_unbounded=*/0, /*cancel=*/0);
    run_nursery_cluster(parent);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, atomic_load(&g_spawn_rejected),
        "a spawn was rejected (child cap / registry)");
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_join_done));
    TEST_ASSERT_EQUAL_INT(SYS_CHILDREN, atomic_load(&g_collected_count));
    TEST_ASSERT_EQUAL_INT(SYS_RESULT_SUM, atomic_load(&g_collected_sum));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_cancelled_count));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);

    free(parent);
}

/* Cooperative cancellation on the real engine: every child runs effectively
 * forever, the parent cancels them all, and the join completes once each has
 * unwound through its terminate: path. */
void
test_nursery_system_cancel(void)
{
    sys_parent_t *parent =
        make_parent(SYS_CHILDREN, /*yields=*/0,
                    /*n_unbounded=*/SYS_CHILDREN, /*cancel=*/1);
    run_nursery_cluster(parent);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, atomic_load(&g_spawn_rejected),
        "a spawn was rejected (child cap / registry)");
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_join_done));
    TEST_ASSERT_EQUAL_INT(SYS_CHILDREN, atomic_load(&g_cancelled_count));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_collected_count));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);

    free(parent);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nursery_system_spawn_join);
    RUN_TEST(test_nursery_system_cancel);
    return UNITY_END();
}
