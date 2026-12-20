/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_foreign_producer.c
 * @brief The foreign-producer hold (foreign_producer.h): a thread the
 * runtime does not drive attaches as a sender, holds the target alive, and
 * sends to a receiver parked on a PAIRLESS engine after a delay.
 *
 * The receiver is a chan host parked on its mailbox — nothing else is on
 * the engine, so without the hold the engine takes its idle exit at once
 * and the late send is lost (the no-hold case pins that this is still
 * today's behaviour). With the hold the send is delivered and the engine
 * ends only after the release. The same shape runs on a two-member
 * termination group (the run_cluster / --cores N cores), and the detector
 * itself is pinned directly: it must refuse quiescence while a hold is
 * held.
 *
 * A hung engine cannot be joined, so every join is guarded by a watchdog
 * that FAILS the process past a generous deadline.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/chan.h"
#include "velo/chan_host.h"
#include "velo/core/termination_engine.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/foreign_producer.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/termination.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

#define MAX_ENGINES 2
#define HANG_LIMIT_NS (60ull * 1000000000ull)
#define SEND_DELAY_NS 50000000ull /* 50 ms: far past any idle exit */
#define SENT_VALUE 42

static velo_scheduler_t *g_sch[MAX_ENGINES + 1]; /* + the foreign sender */
static velo_engine_t *g_eng[MAX_ENGINES];
static velo_thread_t g_th[MAX_ENGINES];
static uint32_t g_n; /* engines */
static velo_termination_t *g_group;
static atomic_uint g_exited;

static velo_chan_pool_t g_pool;
static struct velo_chan *g_chan;
static velo_chan_host_t *g_host;
static int g_host_id;

/* The foreign producer's script and what it observed. */
typedef struct {
    bool hold;
    atomic_int ready;         /* attached (and holding, if asked) */
    bool wait_for_exit;       /* send only after every engine exited */
    atomic_int alive_at_send; /* engines still running when it sent */
    atomic_int sent;
} producer_t;

void
setUp(void)
{
    velo_scheduler_reset_ids();
    atomic_store(&g_exited, 0);
}

static void
rig_fini(void)
{
    if (g_n == 0) {
        return;
    }
    for (uint32_t i = 0; i < g_n; i++) {
        velo_engine_destroy(g_eng[i]);
    }
    for (uint32_t i = 0; i <= g_n; i++) {
        velo_scheduler_destroy(g_sch[i]);
    }
    /* The host is PARKED, so no ready band reclaims it: the test owns it,
     * and frees it only AFTER its scheduler unlinked it from the mailbox-park
     * list (the other order is a use-after-free in that sweep). */
    velo_task_unregister(g_host_id);
    velo_task_destroy(&g_host->header.base);
    g_host = NULL;
    velo_termination_destroy(g_group);
    g_group = NULL;
    velo_chan_pool_free(&g_pool);
    g_n = 0;
}

void
tearDown(void)
{
    rig_fini();
}

/* n engines (schedulers 0..n-1, pairless) plus scheduler n for the foreign
 * thread; every table sized n + 1 so the sender owns a lane. The chan host
 * is registered on scheduler 0 and, when queued, parks on its mailbox at
 * its first slice. */
static void
rig_boot(uint32_t n, bool group, bool queue_host)
{
    g_n = n;
    for (uint32_t i = 0; i <= n; i++) {
        g_sch[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(g_sch[i]);
        velo_worker_attach(g_sch[i]);
    }
    for (uint32_t i = 0; i <= n; i++) {
        TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(g_sch[i], n + 1));
    }
    if (group) {
        g_group = velo_termination_create(n);
        TEST_ASSERT_NOT_NULL(g_group);
    }
    for (uint32_t i = 0; i < n; i++) {
        g_eng[i] = velo_engine_create(g_sch[i], n, i);
        TEST_ASSERT_NOT_NULL(g_eng[i]);
        if (group) {
            TEST_ASSERT_TRUE(velo_termination_add(g_group, g_sch[i]));
        }
    }

    g_pool = (velo_chan_pool_t){0};
    g_chan = velo_chan_new(&g_pool);
    TEST_ASSERT_NOT_NULL(g_chan);
    g_host = calloc(1, sizeof *g_host);
    TEST_ASSERT_NOT_NULL(g_host);
    velo_chan_host_init(g_host, VELO_CHAN_HOST_TASK_TYPE);
    velo_worker_attach(g_sch[0]); /* the host's home encodes in its id */
    g_host_id = velo_task_register(&g_host->header.base);
    TEST_ASSERT_TRUE(g_host_id > 0);
    if (queue_host) {
        g_host->header.base.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(g_sch[0], &g_host->header.base);
    }
    velo_worker_unbind(); /* this thread runs none of them */
}

static void *
engine_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    atomic_fetch_add(&g_exited, 1);
    return NULL;
}

static void
wait_exited(uint32_t want)
{
    uint64_t deadline = velo_clock_now_ns() + HANG_LIMIT_NS;
    while (atomic_load(&g_exited) < want) {
        if (velo_clock_now_ns() > deadline) {
            fprintf(stderr,
                    "test_foreign_producer: HUNG — %u of %u engine threads "
                    "ended\n",
                    atomic_load(&g_exited), want);
            exit(1);
        }
        velo_thread_sleep_ns(1000000);
    }
}

/* The FOREIGN thread: attach as a sender, hold, signal ready, wait, send,
 * release. Never runs an engine. */
static void *
producer_thread(void *arg)
{
    producer_t *p = arg;
    velo_worker_attach(g_sch[g_n]);
    if (p->hold) {
        velo_foreign_producer_hold();
    }
    atomic_store(&p->ready, 1);
    if (p->wait_for_exit) {
        wait_exited(g_n);
    } else {
        velo_thread_sleep_ns(SEND_DELAY_NS);
    }
    atomic_store(&p->alive_at_send, (int)(g_n - atomic_load(&g_exited)));
    if (velo_chan_host_send(0, g_host_id, g_chan, SENT_VALUE)) {
        atomic_store(&p->sent, 1);
    }
    if (p->hold) {
        velo_foreign_producer_release();
    }
    velo_worker_unbind();
    return NULL;
}

/* Start the producer (and let it take its hold — the contract's "while the
 * target is provably live": before any engine starts), then the engines;
 * join all. */
static void
run_with_producer(producer_t *p)
{
    velo_thread_t pt;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&pt, producer_thread, p));
    while (atomic_load(&p->ready) == 0) {
        velo_thread_sleep_ns(100000);
    }
    for (uint32_t i = 0; i < g_n; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&g_th[i], engine_thread, g_eng[i]));
    }
    wait_exited(g_n);
    for (uint32_t i = 0; i < g_n; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&g_th[i]));
    }
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&pt));
}

static void
assert_delivered(void)
{
    TEST_ASSERT_EQUAL_UINT64(1, g_host->forwarded);
    int64_t v = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(g_chan, &v));
    TEST_ASSERT_EQUAL_INT64(SENT_VALUE, v);
}

/** One pairless engine, a hold: the engine is still running when the
 *  delayed send lands, the message is delivered, and the release ends the
 *  engine (the join returns). */
static void
test_single_core_hold_keeps_engine_and_delivers(void)
{
    rig_boot(1, false, true);
    producer_t p = {.hold = true};
    run_with_producer(&p);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&p.sent));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&p.alive_at_send));
    assert_delivered();
    TEST_ASSERT_EQUAL_UINT32(0, velo_foreign_producer_holds());
}

/** No hold: today's behaviour — the engine idle-exits with its receiver
 *  parked, and a send after that is never applied. */
static void
test_single_core_without_hold_exits_and_loses_send(void)
{
    rig_boot(1, false, true);
    producer_t p = {.hold = false, .wait_for_exit = true};
    run_with_producer(&p);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&p.alive_at_send));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&p.sent)); /* parked on the lane */
    TEST_ASSERT_EQUAL_UINT64(0, g_host->forwarded);
}

/** The --cores N shape: a two-member termination group. The hold keeps
 *  the group from being declared quiescent; the release lets it end. */
static void
test_termination_group_hold_keeps_group_and_delivers(void)
{
    rig_boot(2, true, true);
    producer_t p = {.hold = true};
    run_with_producer(&p);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&p.sent));
    TEST_ASSERT_EQUAL_INT(2, atomic_load(&p.alive_at_send));
    TEST_ASSERT_TRUE(velo_termination_done(g_group));
    assert_delivered();
}

/** No hold on the group: it ends while the receiver is parked (the
 *  deadlock diagnostic abandons the host) and the late send is lost. */
static void
test_termination_group_without_hold_ends_early(void)
{
    rig_boot(2, true, true);
    producer_t p = {.hold = false, .wait_for_exit = true};
    run_with_producer(&p);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&p.alive_at_send));
    TEST_ASSERT_TRUE(velo_termination_done(g_group));
    TEST_ASSERT_EQUAL_UINT64(0, g_host->forwarded);
}

/** The DETECTOR, driven directly (no engine threads): with every member
 *  passive and nothing posted it must refuse while a hold is held — and
 *  move the detecting member's posted count so its sleep cannot block —
 *  then succeed once the hold is released. */
static void
test_detector_refuses_quiescence_while_held(void)
{
    rig_boot(2, true, false);
    velo_foreign_producer_hold();
    for (uint32_t i = 0; i < 2; i++) {
        (void)velo_termination_enter_passive(g_sch[i],
                                             velo_termination_posted(g_sch[i]));
    }
    uint64_t before = velo_termination_posted(g_sch[1]);
    bool done_held = velo_termination_detect(g_sch[1]);
    uint64_t after = velo_termination_posted(g_sch[1]);
    velo_foreign_producer_release();
    TEST_ASSERT_FALSE(done_held);
    TEST_ASSERT_FALSE(velo_termination_done(g_group));
    TEST_ASSERT_TRUE(after > before);
    /* The self-notify moved posted past member 1's recorded `seen`: it
     * re-enters passive at the new count, as its engine would. */
    velo_termination_leave_passive(g_sch[1]);
    (void)velo_termination_enter_passive(g_sch[1], after);
    TEST_ASSERT_TRUE(velo_termination_detect(g_sch[1]));
    TEST_ASSERT_TRUE(velo_termination_done(g_group));
}

/** The STOP path while held: member 0 is passive (it parked before the
 *  hold), member 1 is stopped and retires with a hold held, so the
 *  retiring detector refuses. It must wake the LIVE member 0 to poll the
 *  hold — notifying the exiting member would leave nobody to re-detect
 *  after the release, and member 0 would sleep forever. */
static void
test_retire_while_held_ends_remaining_member(void)
{
    rig_boot(2, true, true);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_thread_spawn(&g_th[0], engine_thread, g_eng[0]));
    velo_thread_sleep_ns(200000000ull); /* member 0 goes passive */
    velo_foreign_producer_hold();
    velo_termination_retire(g_sch[1]); /* what a stopped engine does */
    velo_foreign_producer_release();
    wait_exited(1);
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&g_th[0]));
    TEST_ASSERT_TRUE(velo_termination_done(g_group));
}

static bool
count_hook(void *ctx)
{
    (*(int *)ctx)++;
    return false;
}

/** Both passive, nothing in flight: a settled group needs every member to
 *  have seen the stop. A hold does not count and the hook does not run: a
 *  stop ends the run whatever the deadlock verdict. */
static void
test_stop_settled_needs_every_member_and_ignores_hold_and_hook(void)
{
    int hooks = 0;
    rig_boot(2, true, false);
    TEST_ASSERT_TRUE(
        velo_termination_set_quiesce_hook(g_group, count_hook, &hooks));
    for (uint32_t i = 0; i < 2; i++) {
        (void)velo_termination_enter_passive(g_sch[i],
                                             velo_termination_posted(g_sch[i]));
    }
    TEST_ASSERT_FALSE(velo_termination_stop_settled(g_sch[0]));
    velo_termination_stop_enter(g_sch[0]);
    TEST_ASSERT_FALSE(velo_termination_stop_settled(g_sch[0]));
    velo_termination_stop_enter(g_sch[1]);
    velo_foreign_producer_hold();
    bool settled_held = velo_termination_stop_settled(g_sch[0]);
    velo_foreign_producer_release();
    TEST_ASSERT_TRUE(settled_held);
    TEST_ASSERT_EQUAL_INT(0, hooks);
    TEST_ASSERT_FALSE(velo_termination_done(g_group));
}

/** An event past a member's `seen` is work in flight. */
static void
test_stop_settled_refuses_an_event_in_flight(void)
{
    rig_boot(2, true, false);
    for (uint32_t i = 0; i < 2; i++) {
        (void)velo_termination_enter_passive(g_sch[i],
                                             velo_termination_posted(g_sch[i]));
        velo_termination_stop_enter(g_sch[i]);
    }
    TEST_ASSERT_TRUE(velo_termination_stop_settled(g_sch[0]));
    velo_termination_notify(g_sch[1]);
    TEST_ASSERT_FALSE(velo_termination_stop_settled(g_sch[0]));
    velo_termination_leave_passive(g_sch[1]);
    (void)velo_termination_enter_passive(g_sch[1],
                                         velo_termination_posted(g_sch[1]));
    TEST_ASSERT_TRUE(velo_termination_stop_settled(g_sch[0]));
}

/** A retired member counts as having seen the stop. */
static void
test_stop_settled_counts_a_retired_member(void)
{
    rig_boot(2, true, false);
    (void)velo_termination_enter_passive(g_sch[0],
                                         velo_termination_posted(g_sch[0]));
    velo_termination_stop_enter(g_sch[0]);
    TEST_ASSERT_FALSE(velo_termination_stop_settled(g_sch[0]));
    (void)velo_termination_enter_passive(g_sch[1],
                                         velo_termination_posted(g_sch[1]));
    velo_termination_retire(g_sch[1]);
    TEST_ASSERT_TRUE(velo_termination_stop_settled(g_sch[0]));
}

/** A member that missed the flag goes passive beside a stopping peer: the
 *  detector must not end the group before that member has swept, and a
 *  done group has settled. */
static void
test_detector_waits_for_a_stopping_member(void)
{
    rig_boot(2, true, false);
    for (uint32_t i = 0; i < 2; i++) {
        (void)velo_termination_enter_passive(g_sch[i],
                                             velo_termination_posted(g_sch[i]));
    }
    velo_termination_stop_enter(g_sch[0]);
    TEST_ASSERT_FALSE(velo_termination_detect(g_sch[1]));
    TEST_ASSERT_FALSE(velo_termination_done(g_group));
    velo_termination_retire(g_sch[0]);
    TEST_ASSERT_TRUE(velo_termination_detect(g_sch[1]));
    TEST_ASSERT_TRUE(velo_termination_stop_settled(g_sch[1]));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_single_core_hold_keeps_engine_and_delivers);
    RUN_TEST(test_single_core_without_hold_exits_and_loses_send);
    RUN_TEST(test_termination_group_hold_keeps_group_and_delivers);
    RUN_TEST(test_termination_group_without_hold_ends_early);
    RUN_TEST(test_detector_refuses_quiescence_while_held);
    RUN_TEST(test_retire_while_held_ends_remaining_member);
    RUN_TEST(test_stop_settled_needs_every_member_and_ignores_hold_and_hook);
    RUN_TEST(test_stop_settled_refuses_an_event_in_flight);
    RUN_TEST(test_stop_settled_counts_a_retired_member);
    RUN_TEST(test_detector_waits_for_a_stopping_member);
    return UNITY_END();
}
