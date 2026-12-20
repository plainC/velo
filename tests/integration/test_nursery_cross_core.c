/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery_cross_core.c
 * @brief Integration test: nursery completions from OTHER schedulers cannot
 *        be lost (gitea #447 S0, DEC-447-3).
 *
 * The case docs/structured-concurrency.md said was missing: an owner on core
 * 0 joins children PLACED on other cores (velo__nursery_spawn_on). Before
 * the completion credit, a child's ending reached its owner only as a bus
 * envelope, and a 64-slot lane refuses when full — measured at 2000-3000
 * children: hundreds of reports dropped, the join hung forever
 * (docs/multicore-runtime-design.md §2.4). Now the ending is an atomic
 * counter bump plus a per-child record, and the wake is a coalesced hint the
 * credit re-posts by construction; nothing here can be refused.
 *
 * Three pins:
 *   1. THE BURST: 3000 children over 7 remote cores (>> VELO_CONFIG_BUS_
 *      CAPACITY), every 7th ending in FAILURE under an ISOLATED scope —
 *      every completion counted, the join returns, the fault count is
 *      exact, and a disjoint-slot output buffer the children wrote is seen
 *      whole by the owner after the join (the acquire edge of the credit).
 *   2. THE MIX: the same with children spread over ALL cores, the owner's
 *      own included, so the local (direct wake) and remote (hint stack)
 *      credit paths interleave on one scope.
 *   3. FAULT PROPAGATION: one placed child faults while its placed siblings
 *      sleep; the owner latches `failed`, cancels the siblings through the
 *      cross-core signal path, each runs its terminate: label, and the join
 *      returns long before the sleeps would have — DEC-FP's rules, across
 *      cores.
 *   4. THE CANCEL FLOOD (gitea #447 S2): 200 placed sleepers on ONE remote
 *      core — three times a bus lane — cancelled in one walk. velo_task_signal
 *      refuses the excess (the lane is full), and before S2 those cancels
 *      were silently dropped: the join waited out the sleepers' own 5 s.
 *      Now a refused signal is owed on the child's record and re-sent by the
 *      owner's next drain; every sleeper runs its terminate: label and the
 *      join closes within the deadline.
 *
 * The owner's core is driven by THIS thread's tick loop (an owner parked on
 * its join is mailbox-parked, which keeps no engine alive — the pairless
 * exit arm would end velo_engine_run); the other cores run velo_engine_run
 * on their own threads with a shared sync pair, so an idle one waits on the
 * work cond — and is woken by velo_scheduler_wake — rather than exiting.
 * Every wait is bounded: a lost completion fails the test, it does not hang
 * it (which is what lets tools/teeth_run.sh classify a revert).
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
#include "velo/timer.h"

#include "unity.h"

#define XC_CORES 8
#define BURST_CHILDREN 3000
#define BURST_FAIL_EVERY 7
#define SLEEPER_SIBLINGS 6
#define FLOOD_SLEEPERS 200

/* ========================================================================== */
/* Children                                                                   */
/* ========================================================================== */

/* A burst child: write its disjoint slot of the shared output, then end —
 * in SUCCESS or, every BURST_FAIL_EVERY-th, in FAILURE. No entry macro and
 * no terminate label on purpose: it is never cancelled (its scope is
 * isolated or never faults), and the terminal status is the whole report. */
typedef struct {
    velo_task_header_t header;
    int index;
    uint32_t *out;
} burst_child_t;

static velo_task_status_t
burst_child_run(velo_task_header_t *self)
{
    burst_child_t *c = VELO_CONTAINER_OF(self, burst_child_t, header);
    c->out[c->index] = (uint32_t)c->index * 3u + 1u;
    if (c->index % BURST_FAIL_EVERY == 0) {
        VELO_RAISE_EXCEPTION(self, 42, "burst child faulted on purpose");
        VELO_TASK_FAIL(self);
    }
    VELO_TASK_SUCCEED(self);
}

/* A sleeper: park on a timer far longer than the test allows, so it can
 * only end through the first-fault cancel reaching it on its own core. The
 * one indexed 0 is the faulter: a short nap (so its siblings are parked
 * first), then an uncaught FAILURE. */
typedef struct {
    velo_task_header_t header;
    int index;
    atomic_int *terminated;
} sleeper_t;

VELO_TASK_STATES_2(S_START, S_WOKE);

static velo_task_status_t
sleeper_run(velo_task_header_t *self)
{
    sleeper_t *s = VELO_CONTAINER_OF(self, sleeper_t, header);

    /* On wake the timer drain re-queues us READY; user_state picks the
     * label (the test_timer_sleep.c shape). */
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, S_START, S_WOKE);

S_START_label:
    self->user_state = S_WOKE;
    return velo_task_sleep_ms(self, (s->index == 0) ? 20u : 5000u);

S_WOKE_label:
    if (s->index == 0) {
        VELO_RAISE_EXCEPTION(self, 43, "placed child faulted on purpose");
        VELO_TASK_FAIL(self);
    }
    /* A sibling that slept its whole 5 s was NOT cancelled: the test's
     * deadline is shorter, so this arm is only reached by a bug. */
    VELO_TASK_SUCCEED(self);

terminate:
    atomic_fetch_add_explicit(s->terminated, 1, memory_order_relaxed);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Owner                                                                      */
/* ========================================================================== */

typedef enum {
    SHAPE_BURST_REMOTE,
    SHAPE_BURST_MIXED,
    SHAPE_FAULT,
    SHAPE_CANCEL_FLOOD
} shape_t;

/* What the owner leaves behind for the test thread: it frees itself at its
 * terminal, so nothing is read from the task after `done`. */
typedef struct {
    atomic_int done;
    int ok_count;
    int fail_count;
    bool failed;
    uint32_t contained;
    int outstanding_at_exit;
} outcome_t;

typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    shape_t shape;
    velo_scheduler_t **topo;
    uint32_t *out;
    atomic_int *terminated;
    outcome_t *outcome;
} owner_t;

static void
count_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    outcome_t *o = (outcome_t *)ctx;
    (void)payload;
    (void)size;
    if (ok) {
        o->ok_count++;
    } else {
        o->fail_count++;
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
    TEST_ASSERT_TRUE(velo_nursery_owner_id(&o->nursery) > 0);
    if (o->shape == SHAPE_CANCEL_FLOOD) {
        /* Every sleeper on ONE remote core: one (owner core, target core)
         * lane carries all 200 cancels, and holds 64. Indexes start at 1 so
         * none takes the sleeper's index-0 fault arm. */
        for (int i = 1; i <= FLOOD_SLEEPERS; i++) {
            sleeper_t *s = calloc(1, sizeof(*s));
            TEST_ASSERT_NOT_NULL(s);
            velo_task_header_init(&s->header, 31, sleeper_run);
            s->index = i;
            s->terminated = o->terminated;
            TEST_ASSERT_TRUE(
                velo__nursery_spawn_on(&o->nursery, &s->header, o->topo[1]));
        }
        /* The cancel, in one walk, before the first drain: the walk's own
         * velo_task_signal calls see the lane fill up. */
        velo_nursery_cancel(&o->nursery);
    } else if (o->shape == SHAPE_FAULT) {
        for (int i = 0; i < SLEEPER_SIBLINGS + 1; i++) {
            sleeper_t *s = calloc(1, sizeof(*s));
            TEST_ASSERT_NOT_NULL(s);
            velo_task_header_init(&s->header, 31, sleeper_run);
            s->index = i;
            s->terminated = o->terminated;
            /* Never on the owner's core: every sibling's cancel crosses. */
            velo_scheduler_t *target = o->topo[1 + (i % (XC_CORES - 1))];
            TEST_ASSERT_TRUE(
                velo__nursery_spawn_on(&o->nursery, &s->header, target));
        }
    } else {
        velo_nursery_set_isolate(&o->nursery, true);
        for (int i = 0; i < BURST_CHILDREN; i++) {
            burst_child_t *c = calloc(1, sizeof(*c));
            TEST_ASSERT_NOT_NULL(c);
            velo_task_header_init(&c->header, 32, burst_child_run);
            c->index = i;
            c->out = o->out;
            velo_scheduler_t *target = (o->shape == SHAPE_BURST_MIXED)
                                           ? o->topo[i % XC_CORES]
                                           : o->topo[1 + (i % (XC_CORES - 1))];
            TEST_ASSERT_TRUE(
                velo__nursery_spawn_on(&o->nursery, &c->header, target));
        }
    }
    self->user_state = O_JOIN;
    /* fall through to the join */

O_JOIN_label:
    velo_nursery_drain(&o->nursery, self, count_cb, o->outcome);
    if (o->nursery.outstanding > 0) {
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    o->outcome->failed = velo_nursery_failed(&o->nursery);
    o->outcome->contained = velo_nursery_contained_faults(&o->nursery);
    o->outcome->outstanding_at_exit = o->nursery.outstanding;
    velo_nursery_fini(&o->nursery);
    atomic_store_explicit(&o->outcome->done, 1, memory_order_release);
    VELO_TASK_SUCCEED(self);

terminate:
    velo_nursery_fini(&o->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness: core 0 ticked here, cores 1..N-1 on their own threads            */
/* ========================================================================== */

typedef struct {
    velo_engine_t *engine;
    velo_scheduler_t *sched;
} xc_core_t;

static void *
xc_thread_entry(void *arg)
{
    xc_core_t *w = (xc_core_t *)arg;
    velo_worker_attach(w->sched);
    velo_engine_run(w->engine);
    return NULL;
}

/* THE WATCHDOG. Core 0's tick parks in the shared work cond whenever the
 * core is idle, and only a wake ends that park — which is exactly the
 * mechanism under test, so on a LOST wake the tick never returns and the
 * deadline check after it never runs. This thread turns that hang into a
 * failure: it waits for the owner's `done` (then stops the engine so the
 * owner's own last pass returns instead of parking), or for the deadline
 * (then flags the timeout and stops the engine, which broadcasts the cond). */
typedef struct {
    velo_engine_t *engine;
    atomic_int *done;
    atomic_int timed_out;
    uint64_t deadline_ns;
} watchdog_t;

static void *
watchdog_entry(void *arg)
{
    watchdog_t *w = (watchdog_t *)arg;
    while (!atomic_load_explicit(w->done, memory_order_acquire)) {
        if (velo_clock_now_ns() > w->deadline_ns) {
            atomic_store_explicit(&w->timed_out, 1, memory_order_release);
            break;
        }
        velo_thread_sleep_ns(2000000ull); /* 2 ms */
    }
    velo_engine_request_shutdown(w->engine);
    return NULL;
}

/* Run one owner of `shape` to completion across XC_CORES schedulers, within
 * `deadline_ms` of wall clock. A join that does not close in time is a lost
 * completion, and FAILS rather than hangs. */
static void
run_shape(shape_t shape, outcome_t *outcome, uint32_t *out,
          atomic_int *terminated, uint32_t deadline_ms)
{
    velo_scheduler_t *topo[XC_CORES];
    xc_core_t cores[XC_CORES];
    velo_thread_t threads[XC_CORES];
    velo_thread_t watchdog_thread;
    watchdog_t watchdog;
    velo_mutex_t *mtx = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();

    for (int i = 0; i < XC_CORES; i++) {
        topo[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topo[i]);
        velo_scheduler_set_sync(topo[i], mtx, cond);
        velo_worker_attach(topo[i]);
    }
    /* Size the bus tables: the fault pin's cancel signals cross cores as
     * envelopes (the credit itself needs no lane). */
    TEST_ASSERT_TRUE(velo_pipeline_init(XC_CORES));
    for (int i = 0; i < XC_CORES; i++) {
        cores[i].engine = velo_engine_create(topo[i], XC_CORES, (uint32_t)i);
        cores[i].sched = topo[i];
        TEST_ASSERT_NOT_NULL(cores[i].engine);
    }

    /* The owner's home is core 0 — attached to THIS thread, which ticks it.
     * Heap, creation reference dropped after queueing (the documented spawn
     * contract): the owner frees itself at its terminal. */
    velo_worker_attach(topo[0]);
    owner_t *owner = calloc(1, sizeof(*owner));
    TEST_ASSERT_NOT_NULL(owner);
    velo_messaging_task_header_init(&owner->header, 30, owner_run);
    owner->shape = shape;
    owner->topo = topo;
    owner->out = out;
    owner->terminated = terminated;
    owner->outcome = outcome;
    owner->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[0], &owner->header.base);
    velo_task_release(&owner->header.base);

    for (int i = 1; i < XC_CORES; i++) {
        velo_thread_spawn(&threads[i], xc_thread_entry, &cores[i]);
    }
    watchdog.engine = cores[0].engine;
    watchdog.done = &outcome->done;
    atomic_store_explicit(&watchdog.timed_out, 0, memory_order_relaxed);
    watchdog.deadline_ns =
        velo_clock_now_ns() + (uint64_t)deadline_ms * 1000000ull;
    velo_thread_spawn(&watchdog_thread, watchdog_entry, &watchdog);

    /* Core 0 is ticked HERE. The tick parks in the work cond when the core
     * is idle and is woken by the credit hint's velo_scheduler_wake (the
     * mechanism under test) — or, once the owner is done or the deadline
     * has passed, by the watchdog's shutdown request. */
    while (!atomic_load_explicit(&outcome->done, memory_order_acquire) &&
           !atomic_load_explicit(&watchdog.timed_out, memory_order_acquire)) {
        if (velo_engine_tick(cores[0].engine) == VELO_ENGINE_IDLE) {
            break; /* shutdown requested */
        }
    }
    velo_thread_join(&watchdog_thread);
    bool timed_out =
        atomic_load_explicit(&watchdog.timed_out, memory_order_acquire) != 0;

    for (int i = 1; i < XC_CORES; i++) {
        velo_engine_request_shutdown(cores[i].engine);
    }
    for (int i = 1; i < XC_CORES; i++) {
        velo_thread_join(&threads[i]);
    }

    for (int i = 0; i < XC_CORES; i++) {
        velo_engine_destroy(cores[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_pipeline_destroy(XC_CORES);
    velo_mutex_destroy(mtx);
    velo_cond_destroy(cond);

    TEST_ASSERT_FALSE_MESSAGE(timed_out, "the join did not close in time: a "
                                         "placed child's completion was lost");
}

/* ========================================================================== */
/* Tests                                                                      */
/* ========================================================================== */

static uint32_t g_out[BURST_CHILDREN];

void
setUp(void)
{
    velo_scheduler_reset_ids();
    memset(g_out, 0, sizeof(g_out));
}

void
tearDown(void)
{
}

static void
assert_burst(const outcome_t *o)
{
    const int expected_fail = (BURST_CHILDREN + BURST_FAIL_EVERY - 1) /
                              BURST_FAIL_EVERY; /* indexes 0, 7, 14, ... */
    TEST_ASSERT_EQUAL_INT(0, o->outstanding_at_exit);
    TEST_ASSERT_EQUAL_INT(BURST_CHILDREN - expected_fail, o->ok_count);
    TEST_ASSERT_EQUAL_INT(expected_fail, o->fail_count);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)expected_fail, o->contained);
    TEST_ASSERT_FALSE(o->failed); /* isolated: never latched */
    /* The acquire edge: every child's slot write is visible after the join,
     * on the owner's core, without any lock but the credit itself. */
    for (int i = 0; i < BURST_CHILDREN; i++) {
        TEST_ASSERT_EQUAL_UINT32((uint32_t)i * 3u + 1u, g_out[i]);
    }
}

/* Pin 1: 3000 remote completions, ~47x a bus lane, into one scope. */
void
test_nursery_cross_core_burst_counts_every_completion(void)
{
    outcome_t outcome;
    memset(&outcome, 0, sizeof(outcome));
    atomic_int terminated = 0;
    run_shape(SHAPE_BURST_REMOTE, &outcome, g_out, &terminated, 60000);
    assert_burst(&outcome);
}

/* Pin 2: the local and remote credit paths interleaved on one scope. */
void
test_nursery_cross_core_mixed_local_and_remote(void)
{
    outcome_t outcome;
    memset(&outcome, 0, sizeof(outcome));
    atomic_int terminated = 0;
    run_shape(SHAPE_BURST_MIXED, &outcome, g_out, &terminated, 60000);
    assert_burst(&outcome);
}

/* Pin 3: a fault in one placed child still propagates per the existing
 * rules — latched, siblings cancelled across cores, join closes early. */
void
test_nursery_cross_core_fault_cancels_placed_siblings(void)
{
    outcome_t outcome;
    memset(&outcome, 0, sizeof(outcome));
    atomic_int terminated = 0;
    /* Under the siblings' 5 s sleep: closing in time proves the cancel
     * reached them rather than the sleeps expiring, with a second of slack
     * for a loaded box (eight engine threads plus the watchdog). */
    run_shape(SHAPE_FAULT, &outcome, g_out, &terminated, 4000);
    TEST_ASSERT_EQUAL_INT(0, outcome.outstanding_at_exit);
    TEST_ASSERT_TRUE(outcome.failed);
    TEST_ASSERT_EQUAL_UINT32(0u, outcome.contained);
    TEST_ASSERT_EQUAL_INT(1, outcome.fail_count);
    TEST_ASSERT_EQUAL_INT(SLEEPER_SIBLINGS, outcome.ok_count);
    TEST_ASSERT_EQUAL_INT(
        SLEEPER_SIBLINGS,
        atomic_load_explicit(&terminated, memory_order_relaxed));
}

/* Pin 4: a cancel of three lanes' worth of placed children on one core
 * lands on every one of them (gitea #447 S2). The sleepers' 5 s timers would
 * otherwise close the join on their own; the 4 s deadline is what proves
 * the owed signals were re-sent rather than dropped. */
void
test_nursery_cross_core_cancel_flood_lands_every_signal(void)
{
    outcome_t outcome;
    memset(&outcome, 0, sizeof(outcome));
    atomic_int terminated = 0;
    run_shape(SHAPE_CANCEL_FLOOD, &outcome, g_out, &terminated, 4000);
    TEST_ASSERT_EQUAL_INT(0, outcome.outstanding_at_exit);
    TEST_ASSERT_FALSE(outcome.failed);
    TEST_ASSERT_EQUAL_INT(0, outcome.fail_count);
    TEST_ASSERT_EQUAL_INT(FLOOD_SLEEPERS, outcome.ok_count);
    TEST_ASSERT_EQUAL_INT(
        FLOOD_SLEEPERS,
        atomic_load_explicit(&terminated, memory_order_relaxed));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nursery_cross_core_burst_counts_every_completion);
    RUN_TEST(test_nursery_cross_core_mixed_local_and_remote);
    RUN_TEST(test_nursery_cross_core_fault_cancels_placed_siblings);
    RUN_TEST(test_nursery_cross_core_cancel_flood_lands_every_signal);
    return UNITY_END();
}
