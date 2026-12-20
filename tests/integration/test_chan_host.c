/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_chan_host.c
 * @brief Cross-core channel sends through the HOST façade (chan_host.h): a
 * sender on core 1 ships raw slots over the SPSC bus fabric to the host on
 * core 0, which enqueues them into the (single-core) channel it fronts; a
 * polling consumer on core 0 drains them. Pins docs/channel-lifetime.md's
 * 4c option 1 — "route the send, not the memory" — end to end on a REAL
 * two-scheduler cluster: values arrive intact and in per-sender order, the
 * host's forwarded counter matches. What keeps the ring race-free is the
 * DESIGN — only the host's core touches it (TSan is not a clean gate for
 * cross-core paths today; pre-existing mailbox races trip it elsewhere).
 * Three single-scheduler cases below pin the closed-drop, bounded-full
 * retry (the slice must RETURN — the first cut's self-defer spun forever),
 * and the TERMINATING drain. */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/chan.h"
#include "velo/chan_host.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/macros.h" /* VELO_TASK_INDEX */
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

#define HOST_CORES 2
#define HOST_N 32 /* values sent; sum = N*(N+1)/2 = 528 */

static atomic_int g_done;
static atomic_int g_send_ok;
static atomic_int g_send_fail;
static atomic_int g_got;
static _Atomic int64_t g_sum;

/* The consumer: polls the channel each slice (yield) until it has drained
 * HOST_N values, then publishes the sum. Polling keeps the test independent
 * of the recv-future machinery — the HOST's local enqueue is what is under
 * test. */
typedef struct {
    velo_task_header_t header;
    int64_t sum;
    int got;
    struct velo_chan *chan;
} host_consumer_t;

static velo_task_status_t
host_consumer_run(velo_task_header_t *self)
{
    host_consumer_t *c = VELO_CONTAINER_OF(self, host_consumer_t, header);
    int64_t v;
    while (c->got < HOST_N && velo_chan_try_recv_raw(c->chan, &v)) {
        c->sum += v;
        c->got++;
    }
    if (c->got < HOST_N) {
        self->sched_state = VELO_TASK_STATUS_YIELD;
        return VELO_TASK_STATUS_YIELD;
    }
    /* Publish through globals BEFORE returning SUCCESS: the scheduler
     * DESTROYS (frees) a completed task, so the struct is unreadable after
     * — every task here is heap-allocated for exactly that contract. */
    atomic_store(&g_got, c->got);
    atomic_store(&g_sum, c->sum);
    atomic_store(&g_done, 1);
    self->sched_state = VELO_TASK_STATUS_SUCCESS;
    return VELO_TASK_STATUS_SUCCESS;
}

/* The remote sender (core 1): ships 1..HOST_N through the host, retrying a
 * refused (bus-full) send on the next slice — the documented posture. */
typedef struct {
    velo_task_header_t header;
    int next;
    int host_id;
    int self_id;
    struct velo_chan *chan;
} host_sender_t;

static velo_task_status_t
host_sender_run(velo_task_header_t *self)
{
    host_sender_t *s = VELO_CONTAINER_OF(self, host_sender_t, header);
    while (s->next <= HOST_N) {
        if (!velo_chan_host_send(s->self_id, s->host_id, s->chan,
                                 (int64_t)s->next)) {
            atomic_fetch_add(&g_send_fail, 1);
            /* Lane full: yield and retry — never spin inside one slice. */
            self->sched_state = VELO_TASK_STATUS_YIELD;
            return VELO_TASK_STATUS_YIELD;
        }
        atomic_fetch_add(&g_send_ok, 1);
        s->next++;
    }
    /* An owner-less task unregisters ITSELF before exiting (the registry
     * would otherwise retain this soon-freed header — the documented
     * freed-task-id hazard). */
    velo_task_unregister((int)VELO_TASK_INDEX(self->task_id));
    self->sched_state = VELO_TASK_STATUS_SUCCESS;
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    velo_engine_t *engine;
} host_payload_t;

static void *
host_thread_entry(void *arg)
{
    host_payload_t *pl = (host_payload_t *)arg;
    velo_worker_attach(pl->engine->root_scheduler);
    velo_engine_run(pl->engine);
    return NULL;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    atomic_store(&g_done, 0);
}

void
tearDown(void)
{
}

void
test_chan_host_cross_core_send(void)
{
    velo_thread_t threads[HOST_CORES];
    host_payload_t payloads[HOST_CORES];
    velo_scheduler_t *topo[HOST_CORES];
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();

    for (uint32_t i = 0; i < HOST_CORES; i++) {
        topo[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topo[i]);
        velo_scheduler_set_sync(topo[i], mutex, cond);
        velo_worker_attach(topo[i]);
    }
    /* Size the cross-core bus tables — an UNSIZED scheduler (table pointer
     * NULL) refuses every velo_task_send and the sender spins. This is the
     * eager test-facing wiring; production sizes only, and lanes mint on
     * first contact (scheduler-scale S1). */
    TEST_ASSERT_TRUE(velo_pipeline_init(HOST_CORES));
    for (uint32_t i = 0; i < HOST_CORES; i++) {
        payloads[i].engine = velo_engine_create(topo[i], HOST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }

    /* The channel + its host + the consumer live on core 0. Every task is
     * HEAP-allocated and its CREATION reference dropped after queueing (the
     * nursery's documented spawn contract) so a completed task is really
     * freed — except the HOST, whose reference the test keeps: it is parked
     * at shutdown, and a parked task is NOT in the ready bands the
     * scheduler teardown drains, so the test reclaims it explicitly. */
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);

    velo_chan_host_t *host = calloc(1, sizeof *host);
    TEST_ASSERT_NOT_NULL(host);
    velo_chan_host_init(host, 7);
    /* velo_task_register ENCODES the registering thread's scheduler id into
     * the task id — the bus routes by it. Attach the task's HOME scheduler
     * to this thread before registering (the setup loop left topo[1]
     * attached; every send failed with a home/queue mismatch until this). */
    velo_worker_attach(topo[0]);
    int host_id = velo_task_register(&host->header.base);
    TEST_ASSERT_TRUE(host_id > 0);
    host->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[0], &host->header.base);

    host_consumer_t *consumer = calloc(1, sizeof *consumer);
    TEST_ASSERT_NOT_NULL(consumer);
    velo_task_header_init(&consumer->header, 8, host_consumer_run);
    consumer->chan = ch;
    consumer->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[0], &consumer->header);
    velo_task_release(&consumer->header); /* drop the creation reference */

    /* The sender lives on core 1 and never touches the ring. */
    host_sender_t *sender = calloc(1, sizeof *sender);
    TEST_ASSERT_NOT_NULL(sender);
    velo_task_header_init(&sender->header, 9, host_sender_run);
    sender->next = 1;
    sender->host_id = host_id;
    sender->chan = ch;
    velo_worker_attach(topo[1]); /* the sender's home is core 1 */
    int sender_id = velo_task_register(&sender->header);
    TEST_ASSERT_TRUE(sender_id > 0);
    sender->self_id = sender_id;
    sender->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[1], &sender->header);
    velo_task_release(&sender->header); /* drop the creation reference */

    for (uint32_t i = 0; i < HOST_CORES; i++) {
        velo_thread_spawn(&threads[i], host_thread_entry, &payloads[i]);
    }
    for (int spins = 0; spins < 2000 && !atomic_load(&g_done); spins++) {
        velo_thread_sleep_ns(1000000);
    }
    for (uint32_t i = 0; i < HOST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    for (uint32_t i = 0; i < HOST_CORES; i++) {
        velo_thread_join(&threads[i]);
    }

    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_done));
    TEST_ASSERT_EQUAL_INT(HOST_N, atomic_load(&g_send_ok));
    TEST_ASSERT_EQUAL_INT(HOST_N, atomic_load(&g_got));
    TEST_ASSERT_EQUAL_INT64((int64_t)HOST_N * (HOST_N + 1) / 2,
                            atomic_load(&g_sum));
    /* The host is PARKED (BLOCK_RECEIVE) — a parked task is in NO ready
     * band, so the scheduler teardown does NOT reclaim it; the test owns
     * its reference and destroys it explicitly below. Counters read while
     * it is provably alive. */
    TEST_ASSERT_EQUAL_UINT64((uint64_t)HOST_N, host->forwarded);
    TEST_ASSERT_EQUAL_UINT64(0, host->dropped);

    /* Teardown order matters: the pipeline BEFORE the schedulers (destroy
     * detaches g_velo_schedulers[i], after which pipeline_destroy frees
     * nothing), the host after both, the pool last. */
    velo_pipeline_destroy(HOST_CORES);
    for (uint32_t i = 0; i < HOST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_task_unregister(host_id);
    velo_task_destroy(&host->header.base);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    velo_chan_pool_free(&pool);
}

/* ---- Single-scheduler cases: the subtle documented behaviours ---------- */

/* The bounded-full path: the slice must RETURN (YIELD) with the send
 * stashed — the first cut's self-defer spun forever inside one slice (the
 * regression this pins) — and the retry must make progress once a recv
 * frees the slot. Driven directly (no cluster): local sends reach the
 * mailbox through velo_task_send's same-core shortcut. */
void
test_chan_host_bounded_full_defers_and_returns(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_limit(ch, 1);
    TEST_ASSERT_TRUE(velo_chan_send_raw(ch, 7)); /* pre-fill: FULL */

    velo_chan_host_t *host = calloc(1, sizeof *host);
    TEST_ASSERT_NOT_NULL(host);
    velo_chan_host_init(host, 7);
    int host_id = velo_task_register(&host->header.base);
    TEST_ASSERT_TRUE(host_id > 0);

    TEST_ASSERT_TRUE(velo_chan_host_send(0, host_id, ch, 42));

    /* One slice: must RETURN (the pin), stashing the send. */
    velo_task_status_t st = host->header.base.run_fn(&host->header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, st);
    TEST_ASSERT_EQUAL_UINT64(1, host->deferred_full);
    TEST_ASSERT_EQUAL_UINT64(0, host->forwarded);

    /* Free the slot; the retry lands on the next slice. */
    int64_t v = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &v));
    st = host->header.base.run_fn(&host->header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, st);
    TEST_ASSERT_EQUAL_UINT64(1, host->forwarded);
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &v));
    TEST_ASSERT_EQUAL_INT(42, (int)v);

    velo_task_unregister(host_id);
    velo_task_destroy(&host->header.base);
    velo_chan_pool_free(&pool);
    velo_scheduler_destroy(sched);
}

/* The closed-drop path: fire-and-forget, counted, never a fault. */
void
test_chan_host_closed_send_drops_counted(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    TEST_ASSERT_TRUE(velo_chan_close(ch));

    velo_chan_host_t *host = calloc(1, sizeof *host);
    TEST_ASSERT_NOT_NULL(host);
    velo_chan_host_init(host, 7);
    int host_id = velo_task_register(&host->header.base);
    TEST_ASSERT_TRUE(host_id > 0);

    TEST_ASSERT_TRUE(velo_chan_host_send(0, host_id, ch, 1));
    velo_task_status_t st = host->header.base.run_fn(&host->header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, st);
    TEST_ASSERT_EQUAL_UINT64(1, host->dropped);
    TEST_ASSERT_EQUAL_UINT64(0, host->forwarded);

    velo_task_unregister(host_id);
    velo_task_destroy(&host->header.base);
    velo_chan_pool_free(&pool);
    velo_scheduler_destroy(sched);
}

/* The TERMINATING path: drain-and-APPLY what is queued, then SUCCESS. */
void
test_chan_host_terminating_drains_then_exits(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);

    velo_chan_host_t *host = calloc(1, sizeof *host);
    TEST_ASSERT_NOT_NULL(host);
    velo_chan_host_init(host, 7);
    int host_id = velo_task_register(&host->header.base);
    TEST_ASSERT_TRUE(host_id > 0);

    TEST_ASSERT_TRUE(velo_chan_host_send(0, host_id, ch, 5));
    host->header.base.sched_state = VELO_TASK_STATUS_TERMINATING;
    velo_task_status_t st = host->header.base.run_fn(&host->header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
    TEST_ASSERT_EQUAL_UINT64(1, host->forwarded);
    int64_t v = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(ch, &v));
    TEST_ASSERT_EQUAL_INT(5, (int)v);

    velo_task_unregister(host_id);
    velo_task_destroy(&host->header.base);
    velo_chan_pool_free(&pool);
    velo_scheduler_destroy(sched);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_chan_host_cross_core_send);
    RUN_TEST(test_chan_host_bounded_full_defers_and_returns);
    RUN_TEST(test_chan_host_closed_send_drops_counted);
    RUN_TEST(test_chan_host_terminating_drains_then_exits);
    return UNITY_END();
}
