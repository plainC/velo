/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_cluster.c
 * @brief Integration: the multi-core engine a `.velo` program runs on
 * (gitea #447 S1, velo/core/lang_cluster.h).
 *
 * Drives the REAL boot velo_lang_vm_run takes under `--cores N`: core 0's
 * scheduler made by the caller, N-1 more on their own threads, the
 * ordinary cores in one termination group, the extern tier above them,
 * core 0's engine run by THIS thread. The load-bearing cases:
 *
 *   1. PLACEMENT + TERMINATION: an owner on core 0 spawns children through
 *      velo__nursery_spawn_on with velo_lang_cluster_place's round-robin
 *      target; every child runs (on the core it was placed on, which the
 *      child records, on that core's full scheduler stack), the owner's join
 * closes, and core 0's velo_engine_run RETURNS by itself — the group's
 * detection, not a stop request — with nothing abandoned. The tier is booted
 * beside the cluster at ids [N, N+1), so both layouts are pinned at once.
 *   2. SINGLE CORE: cores 1 is the historical shape — no group, no extra
 *      scheduler, place() answers NULL (the local spawn).
 *   3. DEADLOCK: a task parked on a future nobody fulfils ends the run
 *      with the group's abandoned count, never a hang.
 *   4. DEADLOCK FINALIZED: with the run's ENTRY parked joining children
 *      parked on other cores, the group's quiescence terminates the entry
 *      on its home core; its cleanup cancels and joins every child on its
 *      own core, nothing is abandoned, and the join still reports it.
 *
 * Every multi-core case is bounded by a watchdog that stops core 0's
 * engine: a lost termination fails the test, it does not hang it.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* the env clamp, the scheduler stack size */
#include "velo/core/extern_tier.h"
#include "velo/core/lang_cluster.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/macros.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/stack_floor.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/termination.h"
#include "velo/timer.h"

#include "test_helpers.h"
#include "unity.h"

#define LC_CORES 4
#define LC_CHILDREN 400

/* ----------------------------------------------------------- children --- */

typedef struct {
    velo_task_header_t header;
    int index;
    uint32_t *home_of;  /* [LC_CHILDREN]: the scheduler id each ran on */
    uintptr_t *room_of; /* [LC_CHILDREN]: its frame's height over the floor */
} child_t;

static velo_task_status_t
child_run(velo_task_header_t *self)
{
    child_t *c = VELO_CONTAINER_OF(self, child_t, header);
    velo_scheduler_t *s = velo_scheduler_self();
    c->home_of[c->index] = s != NULL ? (uint32_t)s->header.task_id : 9999u;
    c->room_of[c->index] =
        tl_velo_stack_floor != 0
            ? velo_stack_frame_address() - tl_velo_stack_floor
            : 0;
    VELO_TASK_SUCCEED(self);
}

/* -------------------------------------------------------------- owner --- */

typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    uint32_t *home_of;
    uintptr_t *room_of;
    atomic_int *done;
    int *ok_count;
} owner_t;

static void
count_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    (void)payload;
    (void)size;
    if (ok) {
        (*(int *)ctx)++;
    }
}

VELO_TASK_STATES_2(O_SPAWN, O_JOIN);

static velo_task_status_t
owner_run(velo_task_header_t *self)
{
    owner_t *o = VELO_CONTAINER_OF(self, owner_t, header.base);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, O_SPAWN, O_JOIN);

O_SPAWN_label:
    velo_nursery_init(&o->nursery, self);
    for (int i = 0; i < LC_CHILDREN; i++) {
        child_t *c = calloc(1, sizeof(*c));
        TEST_ASSERT_NOT_NULL(c);
        velo_task_header_init(&c->header, 33, child_run);
        c->index = i;
        c->home_of = o->home_of;
        c->room_of = o->room_of;
        /* THE PLACEMENT ENTRY the VM's SPAWN arm takes for a remote-safe
         * child: the cluster's round-robin target. */
        TEST_ASSERT_TRUE(velo__nursery_spawn_on(&o->nursery, &c->header,
                                                velo_lang_cluster_place()));
    }
    self->user_state = O_JOIN;
    /* fall through to the join */

O_JOIN_label:
    velo_nursery_drain(&o->nursery, self, count_cb, o->ok_count);
    if (o->nursery.outstanding > 0) {
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    velo_nursery_fini(&o->nursery);
    atomic_store_explicit(o->done, 1, memory_order_release);
    VELO_TASK_SUCCEED(self);

terminate:
    velo_nursery_fini(&o->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

/* A task parked forever on a future nobody fulfils: the deadlock shape. */
typedef struct {
    velo_task_header_t header;
    velo_future_t *never;
} waiter_t;

VELO_TASK_STATES_2(W_START, W_DONE);

static velo_task_status_t
waiter_run(velo_task_header_t *self)
{
    waiter_t *w = VELO_CONTAINER_OF(self, waiter_t, header);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);
READY:
    VELO_TASK_READY_ENTER_2(self, W_START, W_DONE);
W_START_label:
    self->user_state = W_DONE;
    return velo_future_await(self, w->never);
W_DONE_label:
    VELO_TASK_SUCCEED(self);
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* The finalize shape: an ENTRY owner joining children parked forever on
 * their own futures, placed across the cores. */
#define LC_PARKED 6

typedef struct {
    velo_task_header_t header;
    velo_future_t *never;
    atomic_int *cleaned;
    atomic_int *cleaned_off_core0;
} parked_child_t;

VELO_TASK_STATES_2(P_START, P_DONE);

static velo_task_status_t
parked_child_run(velo_task_header_t *self)
{
    parked_child_t *c = VELO_CONTAINER_OF(self, parked_child_t, header);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);
READY:
    VELO_TASK_READY_ENTER_2(self, P_START, P_DONE);
P_START_label:
    self->user_state = P_DONE;
    return velo_future_await(self, c->never);
P_DONE_label:
    VELO_TASK_SUCCEED(self);
terminate:
    /* Runs on the child's own core: a cancel reaches it there. */
    atomic_fetch_add(c->cleaned, 1);
    if (velo_scheduler_self() != NULL &&
        velo_scheduler_self()->header.task_id != 0) {
        atomic_fetch_add(c->cleaned_off_core0, 1);
    }
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    velo_future_t **nevers; /* [LC_PARKED] */
    atomic_int *cleaned;
    atomic_int *cleaned_off_core0;
    atomic_int *owner_cleaned;
} entry_owner_t;

VELO_TASK_STATES_2(E_SPAWN, E_JOIN);

static velo_task_status_t
entry_owner_run(velo_task_header_t *self)
{
    entry_owner_t *o = VELO_CONTAINER_OF(self, entry_owner_t, header.base);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, E_SPAWN, E_JOIN);

E_SPAWN_label:
    velo_nursery_init(&o->nursery, self);
    for (int i = 0; i < LC_PARKED; i++) {
        parked_child_t *c = calloc(1, sizeof(*c));
        TEST_ASSERT_NOT_NULL(c);
        velo_task_header_init(&c->header, 36, parked_child_run);
        c->never = o->nevers[i];
        c->cleaned = o->cleaned;
        c->cleaned_off_core0 = o->cleaned_off_core0;
        TEST_ASSERT_TRUE(velo__nursery_spawn_on(&o->nursery, &c->header,
                                                velo_lang_cluster_place()));
    }
    self->user_state = E_JOIN;
    /* fall through to the join */

E_JOIN_label:
    if (velo_nursery_drain(&o->nursery, self, NULL, NULL) > 0) {
        self->user_state = E_JOIN;
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    velo_nursery_fini(&o->nursery);
    if (velo_task_is_unwinding(self)) {
        atomic_store(o->owner_cleaned, 1);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    VELO_TASK_UNWIND_BEGIN(self);
    velo_nursery_cancel(&o->nursery);
    self->user_state = E_JOIN;
    goto E_JOIN_label;
}

/* ----------------------------------------------------------- watchdog --- */

typedef struct {
    velo_engine_t *engine;
    atomic_int *fired;
    uint64_t deadline_ns;
    atomic_int stop;
} watchdog_t;

static void *
watchdog_entry(void *arg)
{
    watchdog_t *w = (watchdog_t *)arg;
    while (!atomic_load_explicit(&w->stop, memory_order_acquire)) {
        if (velo_clock_now_ns() >= w->deadline_ns) {
            atomic_store_explicit(w->fired, 1, memory_order_release);
            velo_engine_request_shutdown(w->engine);
            break;
        }
        velo_thread_sleep_ns(5000000ull);
    }
    return NULL;
}

/* ------------------------------------------------------------- tests --- */

void
setUp(void)
{
    velo_init();
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* Run core 0's engine under a watchdog; returns true if the engine returned
 * on its own (the group's detection), false if the watchdog had to stop
 * it. */
static bool
run_core0_bounded(velo_lang_cluster_t *cluster, uint32_t deadline_ms)
{
    watchdog_t wd;
    atomic_int fired;
    atomic_store(&fired, 0);
    wd.engine = cluster->engines[0];
    wd.fired = &fired;
    wd.deadline_ns = velo_clock_now_ns() + (uint64_t)deadline_ms * 1000000ull;
    atomic_store(&wd.stop, 0);
    velo_thread_t wd_thread;
    TEST_ASSERT_EQUAL_INT(0,
                          velo_thread_spawn(&wd_thread, watchdog_entry, &wd));
    velo_engine_run(cluster->engines[0]);
    atomic_store_explicit(&wd.stop, 1, memory_order_release);
    velo_thread_join(&wd_thread);
    return atomic_load_explicit(&fired, memory_order_acquire) == 0;
}

void
test_cluster_places_round_robin_and_terminates_by_itself(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)core0->header.task_id);

    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, LC_CORES, 1));
    TEST_ASSERT_EQUAL_UINT32(LC_CORES, cluster.cores);
    TEST_ASSERT_EQUAL_UINT32(LC_CORES + 1, cluster.total);
    TEST_ASSERT_NOT_NULL(cluster.group);
    TEST_ASSERT_NOT_NULL(cluster.engines[0]);
    /* The tier landed ABOVE the ordinary cores. */
    TEST_ASSERT_EQUAL_UINT32(1u, cluster.tier.count);
    TEST_ASSERT_EQUAL_UINT32(LC_CORES, cluster.tier.base);
    TEST_ASSERT_EQUAL_UINT32(LC_CORES,
                             (uint32_t)cluster.tier.scheds[0]->header.task_id);
    for (uint32_t i = 1; i < LC_CORES; i++) {
        TEST_ASSERT_EQUAL_UINT32(i,
                                 (uint32_t)cluster.scheds[i]->header.task_id);
    }
    velo_worker_attach(core0);

    static uint32_t home_of[LC_CHILDREN];
    memset(home_of, 0xff, sizeof(home_of));
    static uintptr_t room_of[LC_CHILDREN];
    memset(room_of, 0, sizeof(room_of));
    atomic_int done;
    atomic_store(&done, 0);
    int ok_count = 0;
    owner_t *owner = calloc(1, sizeof(*owner));
    TEST_ASSERT_NOT_NULL(owner);
    velo_messaging_task_header_init(&owner->header, 34, owner_run);
    owner->home_of = home_of;
    owner->room_of = room_of;
    owner->done = &done;
    owner->ok_count = &ok_count;
    owner->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(core0, &owner->header.base);
    velo_task_release(&owner->header.base);

    bool by_itself = run_core0_bounded(&cluster, 10000);
    TEST_ASSERT_TRUE_MESSAGE(by_itself, "core 0's engine did not return at "
                                        "the group's detection (the run "
                                        "hung; the watchdog stopped it)");
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&done));
    TEST_ASSERT_EQUAL_INT(LC_CHILDREN, ok_count);
    TEST_ASSERT_TRUE(velo_termination_done(cluster.group));
    TEST_ASSERT_EQUAL_UINT32(0u, velo_termination_abandoned(cluster.group));

    /* Round-robin from the spawner's core (0): child i went to core
     * (1 + i) % N, and every child ran on the core it was placed on. */
    uint32_t per_core[LC_CORES] = {0};
    for (int i = 0; i < LC_CHILDREN; i++) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE((uint32_t)((1 + i) % LC_CORES),
                                         home_of[i],
                                         "a child ran on a core other than "
                                         "its round-robin placement");
        per_core[home_of[i]]++;
        /* A core the cluster started runs on the scheduler stack, its floor
         * set: the frame stands the whole stack less the margin over it,
         * give or take the engine's own frames. Where the default thread
         * stack is already that size (Linux at the usual `ulimit -s`) only
         * the floor is proven; under `ulimit -s 2048`, or on macOS, the size
         * is too. */
        if (home_of[i] != 0) {
            TEST_ASSERT_TRUE_MESSAGE(room_of[i] >=
                                         VELO_CONFIG_SCHEDULER_STACK_BYTES -
                                             VELO_STACK_FLOOR_MARGIN_BYTES -
                                             (uintptr_t)64 * 1024,
                                     "a cluster core runs on less than the "
                                     "scheduler stack, or has no floor");
        }
    }
    for (uint32_t k = 0; k < LC_CORES; k++) {
        TEST_ASSERT_EQUAL_UINT32(LC_CHILDREN / LC_CORES, per_core[k]);
    }

    velo_lang_cluster_shutdown_join(&cluster);
    TEST_ASSERT_EQUAL_UINT32(0u, cluster.cores);
    /* After the join the cluster is gone: placement is local again. */
    TEST_ASSERT_NULL(velo_lang_cluster_place());
    velo_scheduler_destroy(core0);
}

void
test_cluster_single_core_is_the_historical_boot(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 1, 0));
    TEST_ASSERT_EQUAL_UINT32(1u, cluster.cores);
    TEST_ASSERT_EQUAL_UINT32(1u, cluster.total);
    TEST_ASSERT_NULL(cluster.group);
    TEST_ASSERT_EQUAL_UINT32(0u, cluster.tier.count);
    TEST_ASSERT_NOT_NULL(cluster.engines[0]);
    TEST_ASSERT_EQUAL_UINT32(0u, cluster.threads_live);
    velo_worker_attach(core0);
    TEST_ASSERT_NULL(velo_lang_cluster_place());
    /* Nothing queued: the pairless idle exit, as before. */
    velo_engine_run(cluster.engines[0]);
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);

    /* 0 reads as 1 too (the unset seam). */
    velo_scheduler_reset_ids();
    core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(1u, cluster.cores);
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);
}

/* THE SETTLE PROOF (docs/async-terminate.md 9.1): a run that drains on its
 * own proves its cores, a run ended by a stop proves nothing, and the next
 * boot clears it. */
void
test_cluster_settle_proof_only_on_a_drained_run(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 1, 0));
    velo_worker_attach(core0);
    TEST_ASSERT_FALSE(velo_task_settle_proved());
    velo_engine_run(cluster.engines[0]);
    velo_lang_cluster_shutdown_join(&cluster);
    bool drained = velo_task_settle_proved();
    velo_scheduler_destroy(core0);

    velo_scheduler_reset_ids();
    core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 1, 0));
    bool after_boot = velo_task_settle_proved();
    velo_worker_attach(core0);
    velo_engine_request_shutdown(cluster.engines[0]);
    velo_engine_run(cluster.engines[0]);
    velo_lang_cluster_shutdown_join(&cluster);
    bool stopped = velo_task_settle_proved();
    velo_scheduler_destroy(core0);
    velo_task_settle_set_proved(NULL, 0);

    TEST_ASSERT_TRUE_MESSAGE(drained, "a drained run set no settle proof");
    TEST_ASSERT_FALSE_MESSAGE(after_boot, "a boot kept the last run's proof");
    TEST_ASSERT_FALSE_MESSAGE(stopped, "a stopped run set a settle proof");
}

void
test_cluster_deadlock_ends_with_the_abandoned_count(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 2, 0));
    velo_worker_attach(core0);

    velo_future_t *never = velo_future_create();
    TEST_ASSERT_NOT_NULL(never);
    waiter_t *w = calloc(1, sizeof(*w));
    TEST_ASSERT_NOT_NULL(w);
    velo_task_header_init(&w->header, 35, waiter_run);
    w->never = never;
    w->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(core0, &w->header);
    velo_task_release(&w->header);

    bool by_itself = run_core0_bounded(&cluster, 10000);
    TEST_ASSERT_TRUE_MESSAGE(by_itself, "a deadlocked program must END "
                                        "(the group's deadlock policy), "
                                        "not hang");
    TEST_ASSERT_TRUE(velo_termination_done(cluster.group));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_termination_abandoned(cluster.group));
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);
    velo_future_release(never);
}

/* THE DEADLOCK FINALIZED ACROSS SCHEDULERS: the entry joins children
 * parked on futures nobody fulfils, placed on every core. The run must end
 * by itself with every child's cleanup run (most on cores other than the
 * entry's), the entry's own cleanup complete, nothing abandoned — and the
 * join must still report the deadlock. */
void
test_cluster_deadlock_is_finalized_across_schedulers(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, LC_CORES, 0));
    velo_worker_attach(core0);

    velo_future_t *nevers[LC_PARKED];
    for (int i = 0; i < LC_PARKED; i++) {
        nevers[i] = velo_future_create();
        TEST_ASSERT_NOT_NULL(nevers[i]);
    }
    atomic_int cleaned;
    atomic_int cleaned_off_core0;
    atomic_int owner_cleaned;
    atomic_store(&cleaned, 0);
    atomic_store(&cleaned_off_core0, 0);
    atomic_store(&owner_cleaned, 0);
    entry_owner_t *owner = calloc(1, sizeof(*owner));
    TEST_ASSERT_NOT_NULL(owner);
    velo_messaging_task_header_init(&owner->header, 37, entry_owner_run);
    owner->nevers = nevers;
    owner->cleaned = &cleaned;
    owner->cleaned_off_core0 = &cleaned_off_core0;
    owner->owner_cleaned = &owner_cleaned;
    owner->header.base.sched_state = VELO_TASK_STATUS_READY;
    /* The creation reference is kept until after the join: the cluster
     * borrows the entry, as a host's does. */
    velo_lang_cluster_set_entry(&cluster, &owner->header.base);
    velo_scheduler_queue_task(core0, &owner->header.base);

    bool by_itself = run_core0_bounded(&cluster, 10000);
    uint32_t settled =
        velo_lang_cluster_settle_deadlock(&cluster, &owner->header.base);
    bool done = velo_termination_done(cluster.group);
    uint32_t abandoned = velo_termination_abandoned(cluster.group);
    /* The teardown BEFORE the verdicts, so a failing assert leaves no
     * booted cluster behind for the next test. */
    uint32_t reported = velo_lang_cluster_shutdown_join(&cluster);
    velo_task_release(&owner->header.base);
    velo_scheduler_destroy(core0);
    for (int i = 0; i < LC_PARKED; i++) {
        velo_future_release(nevers[i]);
    }

    TEST_ASSERT_TRUE_MESSAGE(by_itself, "a finalized deadlock must END, "
                                        "not hang");
    TEST_ASSERT_EQUAL_UINT32(0u, settled);
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_INT_MESSAGE(LC_PARKED, atomic_load(&cleaned),
                                  "a parked child's cleanup never ran");
    TEST_ASSERT_TRUE_MESSAGE(atomic_load(&cleaned_off_core0) > 0,
                             "no child was finalized on another core");
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&owner_cleaned));
    TEST_ASSERT_EQUAL_UINT32(0u, abandoned);
    /* Core 0's census at the finalize: the entry plus the one child the
     * round-robin (cores 1, 2, 3, 0, 1, 2) placed there. */
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(2u, reported,
                                     "a finalized deadlock is still reported");
}

/* A cleanup that ITSELF deadlocks: the entry's terminate parks on a future
 * nobody fulfils without cancelling its children. The finalize is queued
 * ONCE, so the next quiescence ends the group with the tasks abandoned —
 * never a loop of settlers that each report progress. */
typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    velo_future_t *child_never;
    velo_future_t *cleanup_never;
    atomic_int *cleaned;
    atomic_int *cleaned_off_core0;
} stuck_owner_t;

VELO_TASK_STATES_3(S_SPAWN, S_JOIN, S_CLEANUP);

static velo_task_status_t
stuck_owner_run(velo_task_header_t *self)
{
    stuck_owner_t *o = VELO_CONTAINER_OF(self, stuck_owner_t, header.base);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_3(self, S_SPAWN, S_JOIN, S_CLEANUP);

S_SPAWN_label:
    velo_nursery_init(&o->nursery, self);
    {
        parked_child_t *c = calloc(1, sizeof(*c));
        TEST_ASSERT_NOT_NULL(c);
        velo_task_header_init(&c->header, 36, parked_child_run);
        c->never = o->child_never;
        c->cleaned = o->cleaned;
        c->cleaned_off_core0 = o->cleaned_off_core0;
        TEST_ASSERT_TRUE(velo__nursery_spawn_on(&o->nursery, &c->header,
                                                velo_lang_cluster_place()));
    }
    self->user_state = S_JOIN;
    /* fall through to the join */

S_JOIN_label:
    if (velo_nursery_drain(&o->nursery, self, NULL, NULL) > 0) {
        self->user_state = S_JOIN;
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    velo_nursery_fini(&o->nursery);
    VELO_TASK_SUCCEED(self);

S_CLEANUP_label:
    velo_nursery_fini(&o->nursery);
    VELO_TASK_SUCCEED(self);

terminate:
    VELO_TASK_UNWIND_BEGIN(self);
    self->user_state = S_CLEANUP;
    return velo_future_await(self, o->cleanup_never);
}

void
test_cluster_deadlock_whose_cleanup_deadlocks_still_ends(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, LC_CORES, 0));
    velo_worker_attach(core0);

    velo_future_t *child_never = velo_future_create();
    velo_future_t *cleanup_never = velo_future_create();
    TEST_ASSERT_NOT_NULL(child_never);
    TEST_ASSERT_NOT_NULL(cleanup_never);
    atomic_int cleaned;
    atomic_int cleaned_off_core0;
    atomic_store(&cleaned, 0);
    atomic_store(&cleaned_off_core0, 0);
    stuck_owner_t *owner = calloc(1, sizeof(*owner));
    TEST_ASSERT_NOT_NULL(owner);
    velo_messaging_task_header_init(&owner->header, 38, stuck_owner_run);
    owner->child_never = child_never;
    owner->cleanup_never = cleanup_never;
    owner->cleaned = &cleaned;
    owner->cleaned_off_core0 = &cleaned_off_core0;
    owner->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_lang_cluster_set_entry(&cluster, &owner->header.base);
    velo_scheduler_queue_task(core0, &owner->header.base);

    bool by_itself = run_core0_bounded(&cluster, 10000);
    uint32_t settled =
        velo_lang_cluster_settle_deadlock(&cluster, &owner->header.base);
    bool done = velo_termination_done(cluster.group);
    uint32_t reported = velo_lang_cluster_shutdown_join(&cluster);
    velo_task_release(&owner->header.base);
    velo_scheduler_destroy(core0);
    velo_future_release(child_never);
    velo_future_release(cleanup_never);

    TEST_ASSERT_TRUE_MESSAGE(by_itself, "a cleanup that deadlocks must still "
                                        "END the run (one finalize), not "
                                        "hang");
    TEST_ASSERT_EQUAL_UINT32(0u, settled);
    TEST_ASSERT_TRUE(done);
    /* The child was never cancelled: its cleanup did not run. */
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&cleaned));
    /* The finalize's census (the entry alone on core 0; the child went to
     * core 1) plus the two abandoned at the group's end. */
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(3u, reported,
                                     "the stuck cleanup's deadlock is "
                                     "reported");
}

void
test_cluster_refuses_a_populated_id_space(void)
{
    velo_scheduler_t *s0 = velo_scheduler_create();
    velo_scheduler_t *s1 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s0);
    TEST_ASSERT_NOT_NULL(s1);
    velo_lang_cluster_t cluster;
    /* core 0 at id 1: a multi-core boot needs id 0 (the tier's and the
     * placement cursor's contiguity contract). */
    TEST_ASSERT_FALSE(velo_lang_cluster_boot(&cluster, s1, 2, 0));
    TEST_ASSERT_EQUAL_UINT32(0u, cluster.cores);
    TEST_ASSERT_NULL(velo_lang_cluster_place());
    velo_scheduler_destroy(s1);
    velo_scheduler_destroy(s0);
}

/* The native binary's spelling of the knob (S1n reads it): every arm of
 * velo_lang_cluster_cores_from_env, so a parse that drifted from the CLI's
 * (bad input runs single-core, loudly) would be seen here. */
void
test_cluster_cores_from_env_every_arm(void)
{
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_CORES"));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "abc", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "4x", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "-1", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    /* strtoul took these; the CLI and the heap reader refuse them. */
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "+4", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", " 4", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "0", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "1", 1));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "8", 1));
    TEST_ASSERT_EQUAL_UINT32(8u, velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_CORES", "99999999", 1));
    TEST_ASSERT_EQUAL_UINT32(VELO_CONFIG_MAX_SCHEDULERS,
                             velo_lang_cluster_cores_from_env());
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_CORES"));
}

/* The extern tier's twin knob reads the same grammar as VELO_CORES. */
void
test_extern_tier_count_from_env_every_arm(void)
{
    static const struct {
        const char *text;
        uint32_t want;
    } rows[] = {
        {"", 0u},   {"abc", 0u}, {"-1", 0u},
        {"+3", 0u}, {" 3", 0u},  {"3 ", 0u},
        {"0", 0u},  {"3", 3u},   {"99999999", VELO_CONFIG_MAX_SCHEDULERS - 1u},
    };
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_EXTERN_SCHEDULERS"));
    TEST_ASSERT_EQUAL_UINT32(0u, velo_extern_tier_count_from_env());
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, setenv("VELO_EXTERN_SCHEDULERS", rows[i].text, 1));
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(
            rows[i].want, velo_extern_tier_count_from_env(), rows[i].text);
    }
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_EXTERN_SCHEDULERS"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cluster_places_round_robin_and_terminates_by_itself);
    RUN_TEST(test_cluster_single_core_is_the_historical_boot);
    RUN_TEST(test_cluster_settle_proof_only_on_a_drained_run);
    RUN_TEST(test_cluster_deadlock_ends_with_the_abandoned_count);
    RUN_TEST(test_cluster_deadlock_is_finalized_across_schedulers);
    RUN_TEST(test_cluster_deadlock_whose_cleanup_deadlocks_still_ends);
    RUN_TEST(test_cluster_refuses_a_populated_id_space);
    RUN_TEST(test_cluster_cores_from_env_every_arm);
    RUN_TEST(test_extern_tier_count_from_env_every_arm);
    return UNITY_END();
}
