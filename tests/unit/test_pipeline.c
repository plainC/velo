/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/ref.c"
#include "velo/core/scheduler.c"
#include "velo/core/sync.c"
#include "velo/core/task_pipeline.c"
#include "velo/core/thread.h"
#include "velo/future.h" /* uses: velo_future_create/_await/_release */
#include "velo/io.h"     /* uses: velo__io_wait, VELO_IO_READ */
#include "velo/ipc.h"    /* uses: velo_ipc_pair, velo_ipc_close */
#include "velo/mailbox.h"
#include "velo/qsbr.h" /* uses: velo_qsbr_pending, _offline, _orphans_* */
#include "velo/types.h"
#include "velo/utils/log.c"

#include "test_helpers.h"
#include "unity.h"

#define TEST_WORKERS 4
#define MSG_COUNT 250000
#define TEST_MSG_TYPE 99

static atomic_long g_messages_processed = 0;
static atomic_long g_accumulated_sum = 0;
static atomic_int g_system_running = 1; /* volatile != atomic (Q1b) */
/* g_velo_task_registry comes from the included task_pipeline.c (its tentative
 * re-declaration here stopped merging once the slots went _Atomic). */

void
setUp(void)
{
}

void
tearDown(void)
{
    /* Restore the file-wide default binding — UNBOUND, which is what a thread
     * that has not attached now is. This belongs HERE, not at the end of each
     * test: a failing TEST_ASSERT aborts the test body, so a test that
     * deliberately leaves a stale binding would leak it into every case after
     * it — and the tests that exercise a bad binding are exactly the ones most
     * likely to fail. Each case that needs a particular id sets it itself. */
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;

    /* AND TAKE EVERY QSBR PARTICIPANT OFFLINE, for the same "belongs in
     * teardown, not in one case" reason.
     *
     * velo_qsbr_offline runs in exactly one place, velo_scheduler_destroy, and
     * ~10 cases in this binary free a scheduler struct DIRECTLY instead. Each
     * of those leaves an online participant whose local epoch never advances
     * again -- and qsbr_safe_epoch takes the MINIMUM over online participants,
     * so a single one of them stalls ALL reclamation process-wide, the ptrie GC
     * included, for every case that follows. PROVEN: the task-deferral case
     * below fails in this binary and passes when isolated to itself.
     *
     * Doing it here rather than inside that one case means the next test to
     * depend on reclamation does not have to rediscover this. Safe: any
     * scheduler still wanted is re-onlined by its next velo_scheduler_create,
     * and offlining an id whose scheduler is already gone is exactly what its
     * destroy would have done. */
    for (uint32_t i = 0; i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        velo_qsbr_offline(i);
    }
}

/* Allocates a messaging-tier task header. The mailbox is left for the caller to
 * set up explicitly, since these tests exercise specific mailbox capacities. */
static velo_task_header_t *
mock_messaging_task_alloc(velo_task_status_t (*run)(velo_task_header_t *))
{
    velo_messaging_task_header_t *mt = calloc(1, sizeof(*mt));
    if (mt == NULL) {
        return NULL;
    }
    velo_task_header_init(&mt->base, 0, run);
    mt->base.tier = VELO_TASK_TIER_MESSAGING;
    return &mt->base;
}

/* Allocates a LIGHT-tier task header (no mailbox) — the report collector must
 * handle both tiers, and a ready-band walk sees mostly these. */
static velo_task_header_t *
mock_task_alloc(velo_task_status_t (*run)(velo_task_header_t *))
{
    velo_task_header_t *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    velo_task_header_init(t, 0, run);
    return t;
}

/* Sleeps on a timer alone: parks in plain BLOCKED, never BLOCKED_RECEIVE, so
 * it lands in the timer heap and in none of the other four sources. */
static velo_task_status_t
sleeping_run(velo_task_header_t *self)
{
    return velo_task_sleep_ms(self, 60000);
}

/* Wiring for the inline-path probe: the run_fn below asks for a report while
 * it is being dispatched, which is the only way to be a DRIVER. */
static velo_scheduler_report_req_t *g_inline_probe_req = NULL;
static uint32_t g_inline_probe_sched_id = 0;
static bool g_inline_probe_answered = false;

/* Yields forever: stays on a ready band so the collector can see it there. */
static velo_task_status_t
yielding_run(velo_task_header_t *self)
{
    (void)self;
    if (g_inline_probe_req != NULL) {
        g_inline_probe_answered = velo_scheduler_request_report(
            g_inline_probe_sched_id, g_inline_probe_req, 20);
    }
    return VELO_TASK_STATUS_YIELD;
}

/* Parks with velo_task_receive_timeout, which registers the task in TWO of the
 * scheduler's five sources at once (the mailbox-parked list and the timer
 * heap). That double registration is what the dedup test needs. */
static velo_task_status_t
recv_timeout_mock_run(velo_task_header_t *self)
{
    velo_task_receive_timeout(self, 60000);
    return VELO_TASK_STATUS_BLOCKED_RECEIVE;
}

static velo_task_status_t
receiver_run(velo_task_header_t *self)
{
    velo_task_mailbox_t *mb = velo_task_mailbox_of(self);
    while (mb->head != mb->tail) {
        velo_message_envelope_t *msg = mb->storage[mb->head & mb->mask];
        mb->head++;
        if (msg->message_type == TEST_MSG_TYPE) {
            long val;
            memcpy(&val, msg->payload, sizeof(long));
            atomic_fetch_add_explicit(&g_accumulated_sum, val,
                                      memory_order_relaxed);
            atomic_fetch_add_explicit(&g_messages_processed, 1,
                                      memory_order_relaxed);
        }
        free(msg);
    }
    VELO_TASK_BLOCK_RECEIVE(self);
}

static velo_task_header_t *
mock_task_init(int task_id, uint32_t scheduler_id)
{
    velo_task_header_t *task = mock_messaging_task_alloc(receiver_run);
    if (!task)
        return NULL;
    task->task_id = VELO_TASK_MAKE_ID(task_id, scheduler_id);
    velo_task_mailbox_t *mb = velo_task_mailbox_of(task);
    mb->mask = 1023;
    mb->storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * 1024);
    /* Park the receiver: the pipeline re-queues it onto its home scheduler when
     * the first message lands. */
    task->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
    g_velo_task_registry[task_id] = task;
    return task;
}

static void
mock_task_free(velo_task_header_t *task)
{
    if (!task)
        return;
    velo_task_mailbox_t *mb = velo_task_mailbox_of(task);
    velo_task_mailbox_drain(mb);
    velo_task_mailbox_destroy(mb);
    free(task);
}

static void *
mock_scheduler_thread(void *arg)
{
    velo_scheduler_t *self = (velo_scheduler_t *)arg;
    velo_worker_attach(self);

    while (g_system_running) {
        /* Delivers inbound messages and re-queues any woken BLOCKED_RECEIVE
         * task onto this scheduler's ready queue. */
        velo_scheduler_dispatch_inbound(self, TEST_WORKERS);

        velo_task_header_t *task = velo_scheduler_pop_next(self);
        if (task) {
            velo_task_status_t st = task->run_fn(task);
            if (st == VELO_TASK_STATUS_YIELD)
                velo_scheduler_queue_task(self, task);
            /* Drop the reference handed to us on pop.  For YIELD we just
             * re-queued (re-incrementing it); for BLOCKED_RECEIVE the task
             * stays parked until the next message re-queues it. */
            velo_task_release(task);
        }

#if defined(__x86_64__) || defined(__i386__)
        __asm__ __volatile__("pause");
#elif defined(_M_X64) || defined(_M_IX86)
        _mm_pause();
#endif
    }
    return NULL;
}

typedef struct {
    uint32_t worker_id; /* scheduler lane this thread produces on */
    long count;         /* messages to send */
    long sum;           /* sum of values sent (out) */
} sender_arg_t;

/* Pushes `count` messages to task 1 (home scheduler 0) on its own bus lane,
 * identified by worker_id.  Distinct worker_ids map to distinct SPSC lanes, so
 * several of these run concurrently against one blocked receiver. */
static void *
two_sender_thread(void *arg)
{
    sender_arg_t *s = (sender_arg_t *)arg;
    tl_velo_this_thread_scheduler_id = s->worker_id;

    long local_sum = 0;
    for (long i = 1; i <= s->count; i++) {
        local_sum += i;
        while (!velo_task_send(0, 1, TEST_MSG_TYPE, &i, sizeof(long))) {
#if defined(__x86_64__)
            __asm__ __volatile__("pause");
#endif
        }
    }
    s->sum = local_sum;
    return NULL;
}

void
test_pipeline_integrity(void)
{
    atomic_store(&g_messages_processed, 0);
    atomic_store(&g_accumulated_sum, 0);
    g_system_running = 1;

    for (int i = 0; i < TEST_WORKERS; i++) {
        velo_worker_attach(velo_scheduler_create());
    }
    TEST_ASSERT_TRUE(velo_pipeline_init(TEST_WORKERS));

    velo_task_header_t *task1 = mock_task_init(1, 0);
    velo_task_header_t *task2 = mock_task_init(2, 3);

    velo_thread_t threads[TEST_WORKERS];
    for (int i = 0; i < TEST_WORKERS; i++) {
        velo_thread_spawn(&threads[i], mock_scheduler_thread,
                          g_velo_schedulers[i]);
    }

    tl_velo_this_thread_scheduler_id = 1;
    long mathematical_sum = 0;
    for (long i = 1; i <= MSG_COUNT; i++) {
        mathematical_sum += i;
        while (!velo_task_send(2, 1, TEST_MSG_TYPE, &i, sizeof(long))) {
#if defined(__x86_64__)
            __asm__ __volatile__("pause");
#endif
        }
    }

    int retries = 0;
    while (atomic_load(&g_messages_processed) < MSG_COUNT && retries++ < 100) {
        velo_thread_sleep_ns(10000000);
    }

    g_system_running = 0;
    for (int i = 0; i < TEST_WORKERS; i++) {
        velo_thread_join(&threads[i]);
    }

    TEST_ASSERT_EQUAL_INT64(MSG_COUNT, atomic_load(&g_messages_processed));
    TEST_ASSERT_EQUAL_INT64(mathematical_sum, atomic_load(&g_accumulated_sum));

    mock_task_free(task1);
    g_velo_task_registry[1] = NULL;
    mock_task_free(task2);
    g_velo_task_registry[2] = NULL;
    velo_pipeline_destroy(TEST_WORKERS);
    for (int i = 0; i < TEST_WORKERS; i++) {
        free(g_velo_schedulers[i]);
        g_velo_schedulers[i] = NULL;
    }
}

/**
 * Two schedulers concurrently send to one BLOCKED_RECEIVE task.  Exercises the
 * disjoint-lane delivery path and the home-thread wake/requeue under genuine
 * multi-producer pressure: every message must arrive exactly once and the task
 * must stay pinned to its home scheduler (no double-queue, no migration).
 */
void
test_pipeline_two_senders_one_receiver(void)
{
    atomic_store(&g_messages_processed, 0);
    atomic_store(&g_accumulated_sum, 0);
    g_system_running = 1;

    /* Reset to deterministic scheduler ids 0..3 (the id space and table persist
     * across tests; pipeline_init assumes ids are 0..num-1). Clear the table
     * FIRST: velo_scheduler_reset_ids warns if a scheduler is still registered,
     * because resetting the space under a live one would alias slots. */
    for (int i = 0; i < TEST_WORKERS; i++)
        g_velo_schedulers[i] = NULL;
    velo_scheduler_reset_ids();

    for (int i = 0; i < TEST_WORKERS; i++)
        velo_worker_attach(velo_scheduler_create());
    TEST_ASSERT_TRUE(velo_pipeline_init(TEST_WORKERS));

    velo_task_header_t *recv = mock_task_init(1, 0); /* home: scheduler 0 */

    /* Only scheduler 0 hosts a task; drive its drain/dispatch/run loop. */
    velo_thread_t worker0;
    velo_thread_spawn(&worker0, mock_scheduler_thread, g_velo_schedulers[0]);

    /* Two producers on distinct lanes (scheduler ids 2 and 3). */
    const long per_sender = MSG_COUNT / 2;
    sender_arg_t a = {.worker_id = 2, .count = per_sender, .sum = 0};
    sender_arg_t b = {.worker_id = 3, .count = per_sender, .sum = 0};
    velo_thread_t ta, tb;
    velo_thread_spawn(&ta, two_sender_thread, &a);
    velo_thread_spawn(&tb, two_sender_thread, &b);
    velo_thread_join(&ta);
    velo_thread_join(&tb);

    const long expected = per_sender * 2;
    int retries = 0;
    while (atomic_load(&g_messages_processed) < expected && retries++ < 200)
        velo_thread_sleep_ns(10000000);

    g_system_running = 0;
    velo_thread_join(&worker0);

    TEST_ASSERT_EQUAL_INT64(expected, atomic_load(&g_messages_processed));
    TEST_ASSERT_EQUAL_INT64(a.sum + b.sum, atomic_load(&g_accumulated_sum));
    /* Receiver ended parked on its home scheduler, never migrated. */
    TEST_ASSERT_EQUAL_UINT32(0, VELO_TASK_SCHED_ID(recv->task_id));

    mock_task_free(recv);
    g_velo_task_registry[1] = NULL;
    velo_pipeline_destroy(TEST_WORKERS);
    for (int i = 0; i < TEST_WORKERS; i++) {
        free(g_velo_schedulers[i]);
        g_velo_schedulers[i] = NULL;
    }
}

/* ========================================================================== */
/* velo_bus_init                                                              */
/* ========================================================================== */

void
test_bus_init_returns_non_null(void)
{
    velo_zero_alloc_bus_t *bus = velo_bus_init();
    TEST_ASSERT_NOT_NULL(bus);
    free(bus);
}

void
test_bus_init_starts_empty(void)
{
    velo_zero_alloc_bus_t *bus = velo_bus_init();
    TEST_ASSERT_EQUAL_size_t(0, atomic_load(&bus->head));
    TEST_ASSERT_EQUAL_size_t(0, atomic_load(&bus->tail));
    free(bus);
}

/* ========================================================================== */
/* velo_task_send                                                             */
/* ========================================================================== */

void
test_task_send_to_unknown_target_returns_zero(void)
{
    g_velo_task_registry[999] = NULL;
    bool result = velo_task_send(1, 999, 0, "x", 1);
    TEST_ASSERT_FALSE(result);
}

void
test_task_send_oversized_payload_returns_zero(void)
{
    velo_task_header_t dummy = {0};
    g_velo_task_registry[77] = &dummy;
    bool result = velo_task_send(1, 77, 0, "x", VELO_CONFIG_PAYLOAD_MAX + 1);
    TEST_ASSERT_FALSE(result);
    g_velo_task_registry[77] = NULL;
}

void
test_task_send_local_delivery_succeeds(void)
{
    velo_task_header_t *target = mock_messaging_task_alloc(receiver_run);
    target->task_id = VELO_TASK_MAKE_ID(55, 7);
    target->sched_state = VELO_TASK_STATUS_INIT;
    velo_task_mailbox_t *tmb = velo_task_mailbox_of(target);
    tmb->mask = 7;
    tmb->storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * 8);
    tmb->head = 0;
    tmb->tail = 0;
    g_velo_task_registry[55] = target;
    tl_velo_this_thread_scheduler_id = 7;

    long val = 12345;
    bool result = velo_task_send(1, 55, 99, &val, sizeof(long));

    TEST_ASSERT_TRUE(result);
    /* A non-blocked target is not disturbed: only BLOCKED_RECEIVE tasks are
     * transitioned/re-queued on delivery (see
     * test_blocked_receive_requeued_on_local_message). */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_INIT, target->sched_state);
    TEST_ASSERT_NOT_NULL(tmb->storage[0]);

    long received;
    memcpy(&received, tmb->storage[0]->payload, sizeof(long));
    TEST_ASSERT_EQUAL_INT64(12345, received);

    velo_task_mailbox_drain(tmb);
    velo_task_mailbox_destroy(tmb);
    free(target);
    g_velo_task_registry[55] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* A REGISTERED-BUT-NEVER-QUEUED TASK HAS NO HOME, and a send to it is delivered
 * on the SENDER's scheduler rather than on scheduler 0.
 *
 * A home is stamped when a task is first queued, so this task has none. That
 * state used to be unrepresentable: velo_task_header_init left task_id 0 and
 * the home bits are read straight out of it, so "no home yet" and "homed on
 * scheduler 0" were the same 16 bits. Every send to such a task therefore
 * routed to scheduler 0 whoever sent it — indistinguishable from correct on a
 * single-scheduler run, and on any other scheduler a cross-core push onto a bus
 * belonging to a scheduler the task is not on.
 *
 * The sender here is scheduler 7, so the OLD behaviour would take the
 * cross-core path to scheduler 0 and this local mailbox would stay empty. Both
 * halves are asserted: that the home reads as the sentinel (the state exists at
 * all), and that the delivery followed the sender (it is used). */
void
test_send_to_unhomed_task_uses_sender_scheduler(void)
{
    velo_task_header_t *target = mock_messaging_task_alloc(receiver_run);
    /* THE STATE EXISTS AT INIT, before anything here touches task_id: a freshly
     * initialised task already says "no home". Asserted separately from the
     * routing below because they are two halves — velo_task_header_init
     * PRODUCING the sentinel, and the send USING it — and a test that set the
     * home itself would pin only the second. */
    TEST_ASSERT_EQUAL_UINT32(VELO_SCHEDULER_ID_NONE,
                             VELO_TASK_SCHED_ID(target->task_id));
    /* Registered, never queued — exactly velo_task_register's effect: it fills
     * in the INDEX and preserves whatever home bits are there. */
    target->task_id = VELO_TASK_MAKE_ID(56, VELO_SCHEDULER_ID_NONE);
    target->sched_state = VELO_TASK_STATUS_INIT;
    velo_task_mailbox_t *tmb = velo_task_mailbox_of(target);
    tmb->mask = 7;
    tmb->storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * 8);
    tmb->head = 0;
    tmb->tail = 0;
    g_velo_task_registry[56] = target;
    tl_velo_this_thread_scheduler_id = 7;

    /* NOT the tautology it looks like. The test wrote the sentinel through
     * VELO_TASK_MAKE_ID and reads it back through VELO_TASK_SCHED_ID, so this
     * pins the ROUND TRIP — i.e. that the sentinel FITS the 16-bit home field.
     * With the UINT32_MAX spelling it fails, because MAKE_ID masks to 0xFFFF.
     * It is the only place that property is pinned; do not delete it as
     * redundant with the assertion above, which pins a different thing (that
     * velo_task_header_init produces the sentinel at all). */
    TEST_ASSERT_EQUAL_UINT32(VELO_SCHEDULER_ID_NONE,
                             VELO_TASK_SCHED_ID(target->task_id));

    long val = 4242;
    bool result = velo_task_send(1, 56, 99, &val, sizeof(long));

    TEST_ASSERT_TRUE(result);
    /* Delivered LOCALLY (sender == adopted home), not pushed to scheduler 0. */
    TEST_ASSERT_NOT_NULL(tmb->storage[0]);
    long received;
    memcpy(&received, tmb->storage[0]->payload, sizeof(long));
    TEST_ASSERT_EQUAL_INT64(4242, received);

    velo_task_mailbox_drain(tmb);
    velo_task_mailbox_destroy(tmb);
    free(target);
    g_velo_task_registry[56] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* QUEUEING BINDS A HOME TO A TASK THAT HAS NONE, whatever its sched_state.
 *
 * velo_scheduler_queue_task used to stamp only when sched_state was INIT, which
 * was a PROXY for "this task has no home yet". The proxy silently missed a
 * case: a task queued in any other state was never stamped at all. That was
 * invisible while an unstamped home read as 0 — a real id, and in a
 * single-scheduler run the RIGHT one — so the task worked by luck and would
 * have broken on any scheduler but 0.
 *
 * Named here directly. It was previously pinned only by three integration
 * tests failing for opaque reasons (one as an assert-abort deep inside
 * velo_scheduler_create), which tells a maintainer that something is wrong but
 * not what invariant they broke. */
void
test_queue_binds_home_for_unhomed_non_init_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_task_header_t *task = mock_messaging_task_alloc(receiver_run);
    TEST_ASSERT_NOT_NULL(task);
    /* READY, not INIT — the state a caller sets when it hands over a task it
     * considers runnable (tests/integration/test_timer_timeout.c's rcv_init
     * does exactly this). The old INIT-only arm skipped such a task. */
    task->sched_state = VELO_TASK_STATUS_READY;
    TEST_ASSERT_EQUAL_UINT32(VELO_SCHEDULER_ID_NONE,
                             VELO_TASK_SCHED_ID(task->task_id));

    velo_scheduler_queue_task(sched, task);

    TEST_ASSERT_EQUAL_UINT32((uint32_t)sched->header.task_id,
                             VELO_TASK_SCHED_ID(task->task_id));

    velo_task_mailbox_destroy(velo_task_mailbox_of(task));
    velo_scheduler_destroy(sched);
    free(task);
    tl_velo_this_thread_scheduler_id = 0;
}

void
test_bus_full_backpressure_returns_zero(void)
{
    const uint32_t SENDER_SCHED = 1;
    const int TARGET_TASK_ID = 10;
    const char payload = 'x';

    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t target_sched_id = (uint32_t)sched->header.task_id;
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(sched, TEST_WORKERS));
    sched->inbound_buses[SENDER_SCHED] = velo_bus_init();

    /* Messaging-tier stub: cross-core sends fill the bus and never touch the
     * mailbox here, but the target must be a valid (messaging) send target. */
    velo_messaging_task_header_t target = {0};
    target.base.task_id = VELO_TASK_MAKE_ID(TARGET_TASK_ID, target_sched_id);
    target.base.tier = VELO_TASK_TIER_MESSAGING;
    g_velo_task_registry[TARGET_TASK_ID] = &target.base;
    tl_velo_this_thread_scheduler_id = SENDER_SCHED;

    for (int i = 0; i < VELO_CONFIG_BUS_CAPACITY; i++) {
        TEST_ASSERT_TRUE(velo_task_send(0, TARGET_TASK_ID, 0, &payload, 1));
    }
    TEST_ASSERT_FALSE(velo_task_send(0, TARGET_TASK_ID, 0, &payload, 1));

    g_velo_task_registry[TARGET_TASK_ID] = NULL;
    velo_scheduler_buses_fini(sched);
    free(sched);
    g_velo_schedulers[target_sched_id] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* ========================================================================== */
/* PARK-UNTIL-SPACE (velo_task_send_wait)                                     */
/* ========================================================================== */

/* A producer's run_fn is never actually dispatched in these cases — the park
 * is driven directly, as the timer/io/future park cases in this file do. */
static velo_task_status_t
sendwait_noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/** One local consumer with a REAL mailbox, plus a producer, on one scheduler.
 * Everything the park needs and nothing it does not. */
typedef struct {
    velo_scheduler_t *sched;
    velo_messaging_task_header_t consumer;
    velo_task_header_t *producer;
    int consumer_id;
    int producer_id;
} sendwait_fixture_t;

/* Build the fixture and FILL the consumer's mailbox, so the very next send is
 * refused — the state velo_task_send_wait exists for. The refusal itself is
 * asserted, not assumed: a fixture that quietly left room would make every
 * park case below vacuous. */
static void
sendwait_fixture_open(sendwait_fixture_t *f, int consumer_id, int producer_id)
{
    f->consumer_id = consumer_id;
    f->producer_id = producer_id;
    f->sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(f->sched);
    velo_worker_attach(f->sched);
    uint32_t wid = (uint32_t)f->sched->header.task_id;

    memset(&f->consumer, 0, sizeof f->consumer);
    f->consumer.base.task_id = VELO_TASK_MAKE_ID(consumer_id, wid);
    f->consumer.base.tier = VELO_TASK_TIER_MESSAGING;
    TEST_ASSERT_TRUE(velo_task_mailbox_init(&f->consumer.mailbox));
    g_velo_task_registry[consumer_id] = &f->consumer.base;

    f->producer = calloc(1, sizeof(*f->producer));
    TEST_ASSERT_NOT_NULL(f->producer);
    velo_task_header_init(f->producer, 0, sendwait_noop_run); /* refc == 1 */
    f->producer->task_id = VELO_TASK_MAKE_ID(producer_id, wid);
    g_velo_task_registry[producer_id] = f->producer;

    const char payload = 'x';
    size_t sent = 0;
    while (velo_task_send(producer_id, consumer_id, 0, &payload, 1)) {
        sent++;
        TEST_ASSERT_LESS_THAN_size_t(1u << 20, sent); /* never spin forever */
    }
    TEST_ASSERT_GREATER_THAN_size_t(0, sent);
    TEST_ASSERT_TRUE(velo_task_mailbox_is_full(&f->consumer.mailbox));
}

static void
sendwait_fixture_close(sendwait_fixture_t *f)
{
    g_velo_task_registry[f->consumer_id] = NULL;
    g_velo_task_registry[f->producer_id] = NULL;
    velo_task_mailbox_drain(&f->consumer.mailbox);
    velo_task_mailbox_destroy(&f->consumer.mailbox);
    /* destroy, not free(): it runs velo_scheduler_send_fini and the future
     * finalizer, which are what release a still-parked producer. */
    velo_scheduler_destroy(f->sched);
    tl_velo_this_thread_scheduler_id = 0;
}

/* Pop one envelope the way a consumer's run_fn would, freeing it — the ONLY
 * thing that can make room, and therefore the only trigger the wake may key
 * on. */
static void
sendwait_consume_one(sendwait_fixture_t *f)
{
    TEST_ASSERT_FALSE(velo_task_mailbox_is_empty(&f->consumer.mailbox));
    velo_message_envelope_t *env = velo_task_mailbox_peek(&f->consumer.mailbox);
    velo_task_mailbox_pop_discard(&f->consumer.mailbox);
    free(env);
}

/**
 * A refused local send followed by velo_task_send_wait PARKS: the task is
 * BLOCKED, off every ready band, and enrolled in BOTH the send-space registry
 * (one cell for the congested target) and the FUTURE-waiter registry — the
 * latter being the whole termination story, since it is the registry the
 * terminate cancel and the teardown finalizer already know about.
 */
void
test_send_wait_parks_on_a_full_local_mailbox(void)
{
    sendwait_fixture_t f;
    sendwait_fixture_open(&f, 40, 41);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(f.producer, 40));

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)f.producer->sched_state);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(f.sched));
    TEST_ASSERT_TRUE(velo_scheduler_has_send_waiters(f.sched));
    TEST_ASSERT_EQUAL_INT(1, f.sched->send_waiter_count);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, f.sched->future_waiter_count,
        "the park must go through the FUTURE registry — that reuse is what "
        "gives it the terminate cancel and the teardown finalizer for free");

    velo_task_release(f.producer); /* leave the park holding the only ref */
    sendwait_fixture_close(&f);
}

/**
 * The wake: one consumed envelope plus a notify pass re-queues the producer
 * and retires the cell. This is the case the whole primitive is for, and
 * neutering velo_scheduler_send_notify's fulfil is what leaves the producer
 * parked forever.
 */
void
test_send_wait_wakes_when_a_slot_frees(void)
{
    sendwait_fixture_t f;
    sendwait_fixture_open(&f, 42, 43);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(f.producer, 42));
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(f.sched));

    /* Still full: a notify pass must NOT wake anybody. Without this half the
     * test would pass against a notify that woke unconditionally — which is
     * a spin, exactly what the park replaces. */
    velo_scheduler_send_notify(f.sched);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(f.sched));
    TEST_ASSERT_EQUAL_INT(1, f.sched->send_waiter_count);

    sendwait_consume_one(&f);
    velo_scheduler_send_notify(f.sched);

    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(f.sched));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, (int)f.producer->sched_state);
    TEST_ASSERT_EQUAL_INT(0, f.sched->send_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, f.sched->future_waiter_count);
    /* The re-offer now lands, which is the point of having been woken. */
    const char payload = 'y';
    TEST_ASSERT_TRUE(velo_task_send(43, 42, 0, &payload, 1));

    velo_task_release(f.producer);
    sendwait_fixture_close(&f);
}

/**
 * Several producers on one congested target share ONE wake cell and are ALL
 * woken by a single freed slot — the wake-all protocol a bounded channel's
 * per-home send_waiters[] use (chan.h). One wins the retry, the rest re-park;
 * the runtime promises the wake, never the slot.
 */
void
test_send_wait_shares_one_cell_and_wakes_every_producer(void)
{
    sendwait_fixture_t f;
    sendwait_fixture_open(&f, 44, 45);

    velo_task_header_t *second = calloc(1, sizeof(*second));
    TEST_ASSERT_NOT_NULL(second);
    velo_task_header_init(second, 0, sendwait_noop_run);
    second->task_id = VELO_TASK_MAKE_ID(46, (uint32_t)f.sched->header.task_id);
    g_velo_task_registry[46] = second;

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(f.producer, 44));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(second, 44));

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, f.sched->send_waiter_count,
                                  "one cell per congested TARGET, not one per "
                                  "producer");
    TEST_ASSERT_EQUAL_INT(2, f.sched->future_waiter_count);

    sendwait_consume_one(&f);
    velo_scheduler_send_notify(f.sched);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, (int)f.producer->sched_state);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, (int)second->sched_state);
    TEST_ASSERT_EQUAL_INT(0, f.sched->future_waiter_count);

    g_velo_task_registry[46] = NULL;
    velo_task_release(second);
    velo_task_release(f.producer);
    sendwait_fixture_close(&f);
}

/**
 * A CROSS-CORE route is declined a park and gets the documented retry posture
 * instead. Declining loudly (a YIELD the caller acts on) is the honest answer
 * while the lane's wake cell has no deferred-reclamation story — see
 * velo_task_send_wait's contract. A park here would be a wake nobody on this
 * thread can deliver.
 */
void
test_send_wait_declines_a_cross_core_route(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    /* A target homed on SOME OTHER scheduler id. */
    velo_messaging_task_header_t remote = {0};
    remote.base.task_id = VELO_TASK_MAKE_ID(47, wid + 1u);
    remote.base.tier = VELO_TASK_TIER_MESSAGING;
    TEST_ASSERT_TRUE(velo_task_mailbox_init(&remote.mailbox));
    g_velo_task_registry[47] = &remote.base;

    velo_task_header_t *producer = calloc(1, sizeof(*producer));
    TEST_ASSERT_NOT_NULL(producer);
    velo_task_header_init(producer, 0, sendwait_noop_run);
    producer->task_id = VELO_TASK_MAKE_ID(48, wid);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD,
                          (int)velo_task_send_wait(producer, 47));
    TEST_ASSERT_FALSE(velo_scheduler_has_send_waiters(sched));
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);

    g_velo_task_registry[47] = NULL;
    velo_task_mailbox_destroy(&remote.mailbox);
    velo_task_release(producer);
    velo_scheduler_destroy(sched);
    tl_velo_this_thread_scheduler_id = 0;
}

/**
 * A target that LEAVES THE REGISTRY while producers are parked on it wakes
 * them: a consumer that died can never free a slot, so the park would never
 * end. The woken producer's re-offer then fails, which is a refusal it can
 * see and act on.
 */
void
test_send_wait_wakes_when_the_target_disappears(void)
{
    sendwait_fixture_t f;
    sendwait_fixture_open(&f, 49, 50);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(f.producer, 49));

    g_velo_task_registry[49] = NULL; /* the consumer exits and unregisters */
    velo_scheduler_send_notify(f.sched);

    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(f.sched));
    TEST_ASSERT_EQUAL_INT(0, f.sched->send_waiter_count);
    const char payload = 'z';
    TEST_ASSERT_FALSE_MESSAGE(velo_task_send(50, 49, 0, &payload, 1),
                              "the wake must hand the producer a visible "
                              "refusal, not a second park");

    velo_task_release(f.producer);
    f.consumer_id = 49; /* already cleared above; close() is idempotent */
    sendwait_fixture_close(&f);
}

/**
 * TERMINATE while parked on a full mailbox leaves NO stale registration. This
 * is the termination-cleanup contract's obligation, and it is discharged by
 * the FUTURE registry's existing cancel — the reason this primitive adds no
 * fourth per-task park registry. Neuter velo_scheduler_future_cancel in the
 * terminate path and this case fails.
 */
void
test_terminate_releases_a_send_wait_parked_producer(void)
{
    sendwait_fixture_t f;
    sendwait_fixture_open(&f, 51, 52);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(f.producer, 51));
    velo_task_release(f.producer); /* the park holds the only reference */
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(f.sched));

    TEST_ASSERT_TRUE(velo_task_signal(52, VELO_TASK_SIGNAL_TERMINATE));

    /* Survived its own cancel sequence (not freed and re-read as garbage) and
     * is back on a ready band so its terminate: path can run. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_TERMINATING, (int)f.producer->sched_state,
        "a send-wait-parked task was released by its own cancel sequence");
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(f.sched));
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, f.sched->future_waiter_count,
                                  "terminate left a stale future-waiter "
                                  "registration behind");

    sendwait_fixture_close(&f);
}

/**
 * Teardown with a producer still parked: velo_scheduler_send_fini must free
 * the wake cells, and the future finalizer the task references — in that
 * order. Assertion-light on purpose; the ASan runtime tier is what reads the
 * verdict (a leaked cell or a double release), and it runs this binary.
 */
void
test_teardown_releases_a_send_wait_parked_producer(void)
{
    sendwait_fixture_t f;
    sendwait_fixture_open(&f, 53, 54);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(f.producer, 53));
    velo_task_release(f.producer);
    TEST_ASSERT_EQUAL_INT(1, f.sched->send_waiter_count);

    sendwait_fixture_close(&f); /* destroys with the producer still parked */
}

/* ========================================================================== */
/* BLOCKED_RECEIVE wakeup / requeue                                           */
/* ========================================================================== */

/**
 * A task parked in BLOCKED_RECEIVE must be woken and re-queued onto its own
 * home scheduler when a message arrives, and must NOT be queued twice if more
 * messages arrive while it is already on the ready queue.
 */
void
test_blocked_receive_requeued_on_local_message(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched); /* sets tl_velo_this_thread_scheduler_id */
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_messaging_task_alloc(receiver_run);
    velo_task_mailbox_init(velo_task_mailbox_of(task));
    task->task_id = VELO_TASK_MAKE_ID(40, wid);
    task->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
    g_velo_task_registry[40] = task;

    /* Parked: off every ready queue. */
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));

    long val = 7;
    TEST_ASSERT_TRUE(velo_task_send(40, 40, TEST_MSG_TYPE, &val, sizeof(val)));

    /* Woken: transitioned to READY and re-queued onto its home scheduler. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, task->sched_state);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched));

    /* A second message while already queued must not enqueue it again. */
    TEST_ASSERT_TRUE(velo_task_send(40, 40, TEST_MSG_TYPE, &val, sizeof(val)));

    TEST_ASSERT_EQUAL_PTR(task, velo_scheduler_pop_next(sched));
    TEST_ASSERT_NULL(velo_scheduler_pop_next(sched)); /* exactly one entry */

    g_velo_task_registry[40] = NULL;
    velo_task_mailbox_t *tmb40 = velo_task_mailbox_of(task);
    velo_task_mailbox_drain(tmb40);
    velo_task_mailbox_destroy(tmb40);
    free(task);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* THE COLLECTOR reports a task registered in TWO sources exactly ONCE.
 *
 * This is the case dedup exists for, and it is not hypothetical: every
 * `*_timeout` park double-registers. A task parked by
 * velo_task_receive_timeout is on the mailbox-parked list AND the timer heap
 * at the same time -- the very pair whose teardown ordering caused a
 * use-after-free in the slice that added the list. Without dedup this task
 * yields two ps rows, and the tasks that get duplicated are precisely the ones
 * hardest to reason about.
 *
 * It also pins the PRECEDENCE: mailbox outranks timer, so the row must say
 * MAILBOX ("parked for a message, with a deadline") rather than TIMER
 * ("sleeping"), which is the more informative of the two answers.
 */
void
test_collect_report_dedups_a_task_in_two_sources(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_messaging_task_alloc(recv_timeout_mock_run);
    TEST_ASSERT_NOT_NULL(task);
    velo_task_mailbox_init(velo_task_mailbox_of(task));
    task->task_id = VELO_TASK_MAKE_ID(43, wid);
    task->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[43] = task;

    /* Dispatch for real: the run_fn calls velo_task_receive_timeout, which
     * parks on the mailbox AND registers a timer. Setting state by hand would
     * reach neither registration. */
    velo_scheduler_queue_task(sched, task);
    velo_scheduler_as_coroutine_run(&sched->header);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, task->sched_state);
    /* The premise: it really is in BOTH sources. Without this the test could
     * pass while dedup was never exercised. */
    TEST_ASSERT_EQUAL_UINT32(
        1, (uint32_t)velo_task_list_count(&sched->mbox_parked));
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, sched->timer_count,
                                  "premise: receive_timeout must also register "
                                  "a timer, or dedup is untested here");

    velo_task_report_t rec[8];
    size_t truncated = 99;
    size_t n = velo_scheduler_collect_report(sched, rec, 8, &truncated);

    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        1, (uint32_t)n, "a task in two sources must be reported ONCE");
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)truncated);
    TEST_ASSERT_EQUAL_UINT64(VELO_TASK_MAKE_ID(43, wid), rec[0].task_id);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_REPORT_MAILBOX, rec[0].state,
        "mailbox outranks timer: the informative answer wins");

    velo_scheduler_timer_cancel(sched, task);
    /* OFF THE PARKED LIST BEFORE THE FREE. timer_cancel drops only the timer
     * registration, and pop_next cannot pop a BLOCKED_RECEIVE task (it is on no
     * band) -- so without this the task is freed while still chained, and
     * velo_scheduler_destroy's clear loop splices through freed memory. */
    velo_task_list_del(task);
    (void)velo_scheduler_pop_next(sched);
    g_velo_task_registry[43] = NULL;
    free((void *)velo_task_mailbox_of(task)->storage);
    free(task);
    velo_scheduler_destroy(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* THE TIMEOUT/WITHDRAW PATH — where a Blocker lived, and unpinned until now.
 *
 * A scheduler with no engine driving it never reaches a slice boundary, so the
 * request is never serviced and request_report must give up, return false, and
 * leave the slot EMPTY — otherwise the next requester is refused as busy
 * forever by a request whose owner is gone.
 *
 * WHAT THIS DOES NOT PIN, stated because an earlier version of this comment
 * claimed it did: the use-after-free that lived on this path (the service used
 * to READ the slot rather than CLAIM it, so a withdrawing requester's CAS could
 * succeed mid-fill and the scheduler then wrote into a dead frame). That needs
 * a service IN FLIGHT while the requester withdraws, and there is no driver
 * here — MEASURED: re-planting the read-not-claim bug leaves this test GREEN.
 * The window is the whole collect, so it is reachable by a concurrent stress
 * run under ASan, not by a deterministic pin. The structural fix (claim by
 * exchange, so a failed withdraw CAS proves the scheduler owns it) is what
 * closes it.
 *
 * The request is heap-allocated and freed on return so that if anything DOES
 * write to it afterwards, ASan reports it rather than scribbling a live stack.
 */
void
test_request_report_times_out_and_withdraws(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    /* ATTACH, or this test is vacuous: an unregistered scheduler makes
     * request_report return false at its velo_scheduler_by_id check, so the
     * timeout path is never reached and the false assertion below passes for
     * entirely the wrong reason (that is what the first version did).
     * Attaching registers it WITHOUT making this thread its DRIVER --
     * tl_driving_scheduler is set only inside a slice -- so the inline path is
     * correctly not taken and nothing will ever service the request. */
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    /* CLAIM A DRIVER, or this test is vacuous a second way: request_report
     * fast-fails a scheduler whose `driven` is false, so without this it
     * returns false at that gate and never reaches the path under test. There
     * is no engine here, so nothing sets it -- the flag is the fact "an engine
     * loop is running me", and we are standing in for one. (The first vacuity
     * was the missing attach; both were found by neutering, neither by the
     * suite.) */
    atomic_store_explicit(&sched->driven, true, memory_order_release);

    velo_task_report_t *records = calloc(4, sizeof(*records));
    velo_scheduler_report_req_t *req = calloc(1, sizeof(*req));
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(req);
    req->records = records;
    req->capacity = 4;

    bool answered = velo_scheduler_request_report(wid, req, 20);
    TEST_ASSERT_FALSE_MESSAGE(answered,
                              "a scheduler nobody drives cannot answer; "
                              "request_report must time out, not hang");
    /* The slot must be clear, or the next requester is refused as BUSY forever
     * by a request whose owner is gone. */
    TEST_ASSERT_NULL_MESSAGE(
        atomic_load_explicit(&sched->report_req, memory_order_acquire),
        "a withdrawn request must leave the slot empty");
    free(req);
    free(records);

    velo_scheduler_destroy(sched);
    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
    tl_velo_this_thread_scheduler_id = 0;
}

/* A SECOND REQUESTER IS REFUSED, not silently overwritten. */
void
test_request_report_rejects_a_busy_slot(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    /* Attached for the same reason as the timeout case: unregistered, this
     * would be refused by velo_scheduler_by_id and never reach the busy CAS. */
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    /* CLAIM A DRIVER, or this test is vacuous a second way: request_report
     * fast-fails a scheduler whose `driven` is false, so without this it
     * returns false at that gate and never reaches the path under test. There
     * is no engine here, so nothing sets it -- the flag is the fact "an engine
     * loop is running me", and we are standing in for one. (The first vacuity
     * was the missing attach; both were found by neutering, neither by the
     * suite.) */
    atomic_store_explicit(&sched->driven, true, memory_order_release);

    velo_task_report_t rec_a[2];
    velo_scheduler_report_req_t first = {0};
    first.records = rec_a;
    first.capacity = 2;
    /* Occupy the slot by hand: posting it for real would need a driver to take
     * it back off again, and this pins the REFUSAL, not the service. */
    atomic_store_explicit(&sched->report_req, &first, memory_order_release);

    velo_task_report_t rec_b[2];
    velo_scheduler_report_req_t second = {0};
    second.records = rec_b;
    second.capacity = 2;
    /* Timed: a BUSY refusal must be immediate. With the CAS neutered into an
     * unconditional store the call still returns false — by timing out — so
     * the boolean alone is weak teeth (the review said so). */
    double t0 = velo_get_monotonic_time();
    bool refused = !velo_scheduler_request_report(wid, &second, 400);
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_TRUE_MESSAGE(refused,
                             "a second requester must be told BUSY rather than "
                             "overwriting the first one's answer");
    TEST_ASSERT_TRUE_MESSAGE(elapsed < 0.2,
                             "a BUSY slot must be refused IMMEDIATELY, not by "
                             "waiting out the timeout");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        &first, atomic_load_explicit(&sched->report_req, memory_order_acquire),
        "the refused requester must not have displaced the first");

    atomic_store_explicit(&sched->report_req, NULL, memory_order_release);
    velo_scheduler_destroy(sched);
    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
    tl_velo_this_thread_scheduler_id = 0;
}

/* A TASK FREE IS DEFERRED, NOT IMMEDIATE — the whole point of the slice.
 *
 * Asserted through velo_qsbr_pending rather than by trying to observe freed
 * memory (which is exactly the thing that must not be touched). Pending > 0
 * after the last reference drops IS the deferral; without the retire the count
 * stays 0 and the header is gone the instant the refcount hits zero, which is
 * the use-after-free window this closes for every g_velo_task_registry
 * consumer.
 *
 * Then the slice boundary reclaims it: a scheduler reports quiescent there, so
 * the grace period for a single-participant domain closes in one slice.
 */
void
test_task_free_is_deferred_to_qsbr(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    TEST_ASSERT_NULL_MESSAGE(sched->task_gc,
                             "the limbo is lazy: no task freed yet, no domain");

    /* NOTE the stale-participant hazard this case depends on is handled in
     * tearDown, which offlines every participant between cases -- see the
     * comment there for why a single bare-freed scheduler stalls reclamation
     * process-wide. */

    velo_task_header_t *task = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(task);
    task->task_id = VELO_TASK_MAKE_ID(61, wid);
    /* mock_task_alloc's header init takes the creation reference; dropping it
     * here is the last one, so this release is the free path. */
    velo_task_release(task);

    TEST_ASSERT_NOT_NULL_MESSAGE(sched->task_gc,
                                 "the first retire must create the limbo");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        1, (uint32_t)velo_qsbr_pending(sched->task_gc),
        "a task's last reference must RETIRE it, not free it — an immediate "
        "free is the use-after-free every registry consumer used to race");

    /* Slice boundaries reclaim it. MEASURED: not the first one -- a retire is
     * stamped with the current epoch and a grace period needs every
     * participant to pass a quiescent state AFTER it, so the earliest boundary
     * that can free it is the second. Bounded rather than exact so the pin
     * survives a change in how many passes the epoch needs; what it holds is
     * that the limbo DRAINS, which is what stops it growing without bound. */
    /* Bound comfortably above VELO_TASK_GC_SLICE_CADENCE: reclaim runs on a
     * cadence, not every boundary, so a tight bound here would fail for a
     * reason that has nothing to do with the deferral being correct. DERIVED
     * from the cadence rather than hardcoded: a literal here silently became
     * too small the moment the cadence was retuned 16 -> 64, and the test then
     * failed for that reason alone. */
    int slices = 0;
    while (velo_qsbr_pending(sched->task_gc) > 0 &&
           slices < (int)(VELO_TASK_GC_SLICE_CADENCE * 4u)) {
        velo_scheduler_as_coroutine_run(&sched->header);
        slices++;
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        0, (uint32_t)velo_qsbr_pending(sched->task_gc),
        "slice boundaries must reclaim what was retired, or the limbo grows "
        "without bound");
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(
        1, slices,
        "reclamation must take more than one boundary -- if it drained on the "
        "very first, the grace period is not being honoured and the deferral "
        "protects nobody");

    velo_scheduler_destroy(sched);
    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
    tl_velo_this_thread_scheduler_id = 0;
}

/* A header retired on a scheduler destroyed while another participant may
 * still read it (a registry lookup on another scheduler) is orphaned, not
 * freed, and freed once that participant is past it. */
void
test_destroy_orphans_a_header_another_reader_may_hold(void)
{
    const unsigned reader = 100;
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;
    velo_qsbr_online(reader);

    velo_task_header_t *task = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(task);
    task->task_id = VELO_TASK_MAKE_ID(62, wid);
    velo_task_release(task);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)velo_qsbr_pending(sched->task_gc));

    size_t before = velo_qsbr_orphans_pending();
    velo_scheduler_destroy(sched);
    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
    TEST_ASSERT_EQUAL_size_t(before + 1, velo_qsbr_orphans_pending());
    velo_qsbr_quiescent(reader);
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(
        1, velo_qsbr_orphans_reclaim(VELO_SCHEDULER_ID_NONE));
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_orphans_pending());
    velo_qsbr_offline(reader);
}

/* DESTROY ANSWERS A PENDING REQUEST instead of stranding it.
 *
 * The third discharge point for a report obligation (the others are the slice
 * boundary and the engine leaving its run loop). Without it a requester spins
 * its whole timeout and then runs its withdraw CAS against a freed scheduler.
 */
void
test_destroy_drains_a_pending_report_request(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_report_t rec[2];
    velo_scheduler_report_req_t req = {0};
    req.records = rec;
    req.capacity = 2;
    /* Posted by hand: a real request needs a driver to take it back off, and
     * this pins the DRAIN, not the service. */
    atomic_store_explicit(&sched->report_req, &req, memory_order_release);

    velo_scheduler_destroy(sched);

    TEST_ASSERT_TRUE_MESSAGE(
        atomic_load_explicit(&req.done, memory_order_acquire),
        "destroy must ANSWER a pending request, not drop it — the requester is "
        "spinning on done and would CAS against a freed scheduler");
    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)atomic_load_explicit(&req.count, memory_order_relaxed));

    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
    tl_velo_this_thread_scheduler_id = 0;
}

/* THE INLINE OWN-SCHEDULER PATH returns promptly — cmd_ps's own path, and the
 * one whose absence would be a DEADLOCK rather than a wrong answer. */
void
test_request_report_inline_for_own_scheduler(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(task);
    task->task_id = VELO_TASK_MAKE_ID(52, wid);
    velo_scheduler_queue_task(sched, task);

    /* Drive one slice so this thread becomes the DRIVER, then ask from inside
     * that dispatch — which is where cmd_ps really runs. Asking with a short
     * timeout is the teeth: the transport path could never answer here (no
     * other thread drives), so a false or a 20 ms stall both mean the inline
     * path was not taken. */
    velo_scheduler_report_req_t req = {0};
    velo_task_report_t rec[4];
    req.records = rec;
    req.capacity = 4;
    g_inline_probe_req = &req;
    g_inline_probe_sched_id = wid;
    velo_scheduler_as_coroutine_run(&sched->header);

    TEST_ASSERT_TRUE_MESSAGE(g_inline_probe_answered,
                             "asking about the scheduler this task runs on "
                             "must be answered INLINE — waiting for a slice "
                             "boundary that cannot arrive is a deadlock");
    g_inline_probe_req = NULL;

    (void)velo_scheduler_pop_next(sched);
    free(task);
    velo_scheduler_destroy(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* A TIMER-ONLY TASK IS REPORTED — the timer heap is not a redundant source.
 *
 * It is tempting to drop the timer walk on the reasoning that a task waiting
 * with a timeout is already on the mailbox-parked list. That reasoning covers
 * velo_task_receive_timeout and misses velo_task_sleep_ms, which arms a timer
 * and parks in plain VELO_TASK_STATUS_BLOCKED — never BLOCKED_RECEIVE, so it
 * never enters the parked list. It is in the timer heap and NOWHERE ELSE.
 *
 * Dropping the walk would therefore make every sleeping task invisible to ps,
 * including every velo_periodic_t (which sleeps between ticks). Nothing else
 * in the suite would notice: the dedup case has its task in two sources, so it
 * still reports one row with the timer walk gone.
 */
void
test_collect_report_sees_a_timer_only_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_task_alloc(sleeping_run);
    TEST_ASSERT_NOT_NULL(task);
    task->task_id = VELO_TASK_MAKE_ID(47, wid);
    task->sched_state = VELO_TASK_STATUS_READY;

    velo_scheduler_queue_task(sched, task);
    velo_scheduler_as_coroutine_run(&sched->header);

    /* The premise, asserted: in the timer heap and in NO other source. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, sched->timer_count,
                                  "premise: sleep_ms must arm a timer");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        0, (uint32_t)velo_task_list_count(&sched->mbox_parked),
        "premise: a sleeping task is NOT on the mailbox-parked list — that is "
        "the whole reason the timer heap cannot be dropped");

    velo_task_report_t rec[4];
    size_t truncated = 0;
    size_t n = velo_scheduler_collect_report(sched, rec, 4, &truncated);

    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        1, (uint32_t)n, "a task parked only on a timer must still be reported");
    TEST_ASSERT_EQUAL_INT(VELO_TASK_REPORT_TIMER, rec[0].state);

    velo_scheduler_timer_cancel(sched, task);
    (void)velo_scheduler_pop_next(sched);
    free(task);
    velo_scheduler_destroy(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* TRUNCATION IS A COUNT, NOT A SILENT DROP. */
void
test_collect_report_counts_truncation(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *tasks[3];
    for (int i = 0; i < 3; i++) {
        tasks[i] = mock_task_alloc(yielding_run);
        TEST_ASSERT_NOT_NULL(tasks[i]);
        tasks[i]->task_id = VELO_TASK_MAKE_ID(50 + i, wid);
        velo_scheduler_queue_task(sched, tasks[i]);
    }

    velo_task_report_t rec[2];
    size_t truncated = 0;
    size_t n = velo_scheduler_collect_report(sched, rec, 2, &truncated);

    TEST_ASSERT_EQUAL_UINT32(2, (uint32_t)n);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, (uint32_t)truncated,
                                     "the task that did not fit must be "
                                     "COUNTED, not dropped in silence");

    for (int i = 0; i < 3; i++) {
        (void)velo_scheduler_pop_next(sched);
    }
    for (int i = 0; i < 3; i++) {
        free(tasks[i]);
    }
    velo_scheduler_destroy(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* THE MAILBOX-PARKED LIST tracks a task across a real park and a real wake.
 *
 * Why this test dispatches for real instead of setting sched_state by hand
 * (as its neighbour above does): the link happens in the SCHEDULER'S
 * BLOCKED_RECEIVE arm, so a hand-set state never reaches it and the assertions
 * would pass with the list permanently empty — the shape of pin this repo
 * keeps having to retire.
 *
 * What it holds: a mailbox-parked task is on NO ready band and in none of the
 * three per-scheduler registries, so before this list a scheduler had no way
 * to enumerate the tasks it owns — which is why ps reaches into foreign
 * headers. Both directions are asserted, because a link that is never undone
 * leaves a freed task chained into a live scheduler.
 */
void
test_mailbox_park_list_tracks_parked_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_messaging_task_alloc(receiver_run);
    TEST_ASSERT_NOT_NULL(task);
    velo_task_mailbox_init(velo_task_mailbox_of(task));
    task->task_id = VELO_TASK_MAKE_ID(41, wid);
    task->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[41] = task;

    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)velo_task_list_count(&sched->mbox_parked));

    /* Dispatch for real: receiver_run finds an empty mailbox and parks. */
    velo_scheduler_queue_task(sched, task);
    velo_scheduler_as_coroutine_run(&sched->header);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, task->sched_state);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        1, (uint32_t)velo_task_list_count(&sched->mbox_parked),
        "a mailbox-parked task must be on its scheduler's parked list");
    TEST_ASSERT_EQUAL_PTR(task, sched->mbox_parked.next);

    /* The wake unlinks — through velo_scheduler_queue_task, the one funnel
     * every revival path uses. */
    long val = 5;
    TEST_ASSERT_TRUE(velo_task_send(41, 41, TEST_MSG_TYPE, &val, sizeof(val)));

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, task->sched_state);
    /* THE TEETH FOR THE UNLINK TERM, and they belong HERE, before the pop:
     * O(1), and it reports a named FAIL at this line. The two assertions after
     * the pop cannot do that job — see below. */
    TEST_ASSERT_TRUE_MESSAGE(velo_task_list_empty(&sched->mbox_parked),
                             "a woken task must leave the parked list");
    /* POP FIRST, then assert — and the order is the point. A woken task is
     * unlinked from the parked list and immediately ADDED TO A READY BAND, so
     * `next` is non-NULL here by design; asserting it before the pop fails on
     * correct code (it did, and the ladder caught it). After the pop, both
     * facts are checkable. Note NEITHER is teeth on its own: pop_front NULLs
     * both links unconditionally, so the next==NULL assertion holds whether or
     * not queue_task unlinked, and with the unlink removed the count walk
     * SEGVs on the spliced list rather than reporting a failure (measured —
     * an earlier comment here predicted a hang). They stay as documentation of
     * the post-state; the check before the pop is what fails honestly. */
    TEST_ASSERT_EQUAL_PTR(task, velo_scheduler_pop_next(sched));
    TEST_ASSERT_NULL_MESSAGE(task->next,
                             "a woken task must leave the parked list, or a "
                             "freed task stays chained into its scheduler");
    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)velo_task_list_count(&sched->mbox_parked));

    g_velo_task_registry[41] = NULL;
    velo_task_mailbox_t *mb41 = velo_task_mailbox_of(task);
    velo_task_mailbox_drain(mb41);
    velo_task_mailbox_destroy(mb41);
    free(task);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* velo_scheduler_set_task_priority, the hand-back of a sync call's band
 * (gitea #1024): a READY task moves to the HEAD of its new band with the band
 * counts moved and ready_count kept; a same-band call moves nothing; a
 * mailbox-parked task keeps its list and only takes the band. */
void
test_set_task_priority_rebands_ready_and_parked(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;
    const int normal = VELO_PRIORITY_BAND_INDEX(VELO_PRIORITY_NORMAL);
    const int deferred = VELO_PRIORITY_BAND_INDEX(VELO_PRIORITY_DEFERRED);

    velo_task_header_t *a = mock_messaging_task_alloc(receiver_run);
    velo_task_header_t *b = mock_messaging_task_alloc(receiver_run);
    velo_task_header_t *c = mock_messaging_task_alloc(receiver_run);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(c);
    a->task_id = VELO_TASK_MAKE_ID(42, wid);
    b->task_id = VELO_TASK_MAKE_ID(43, wid);
    c->task_id = VELO_TASK_MAKE_ID(44, wid);
    a->sched_state = VELO_TASK_STATUS_READY;
    b->sched_state = VELO_TASK_STATUS_READY;
    velo_task_set_priority(b, VELO_PRIORITY_DEFERRED);
    velo_scheduler_queue_task(sched, b);
    velo_scheduler_queue_task(sched, a);
    TEST_ASSERT_EQUAL_UINT32(2, atomic_load(&sched->ready_count));

    /* (c) the same band: no move, a stays where it was queued. */
    velo_scheduler_set_task_priority(sched, a, VELO_PRIORITY_NORMAL);
    TEST_ASSERT_EQUAL_PTR(a, sched->ready_bands[normal].next);
    TEST_ASSERT_EQUAL_UINT32(1, atomic_load(&sched->ready_band_count[normal]));

    /* (a) READY, NORMAL -> DEFERRED: the head of DEFERRED, ahead of b. */
    velo_scheduler_set_task_priority(sched, a, VELO_PRIORITY_DEFERRED);
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_DEFERRED,
                          VELO_PRIORITY_DECODE(a->priority));
    TEST_ASSERT_TRUE(velo_task_list_empty(&sched->ready_bands[normal]));
    TEST_ASSERT_EQUAL_PTR(a, sched->ready_bands[deferred].next);
    TEST_ASSERT_EQUAL_PTR(b, a->next);
    TEST_ASSERT_EQUAL_UINT32(0, atomic_load(&sched->ready_band_count[normal]));
    TEST_ASSERT_EQUAL_UINT32(2,
                             atomic_load(&sched->ready_band_count[deferred]));
    TEST_ASSERT_EQUAL_UINT32(2, atomic_load(&sched->ready_count));

    /* (b) mailbox-parked: only the band changes; it stays on the parked
     * list and no count moves. */
    c->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
    velo_task_list_add_tail(&sched->mbox_parked, c); /* as a park links it */
    TEST_ASSERT_EQUAL_PTR(c, sched->mbox_parked.next);
    velo_scheduler_set_task_priority(sched, c, VELO_PRIORITY_DEFERRED);
    TEST_ASSERT_EQUAL_INT(VELO_PRIORITY_DEFERRED,
                          VELO_PRIORITY_DECODE(c->priority));
    TEST_ASSERT_EQUAL_PTR(c, sched->mbox_parked.next);
    TEST_ASSERT_EQUAL_UINT32(0, atomic_load(&sched->ready_band_count[normal]));
    TEST_ASSERT_EQUAL_UINT32(2,
                             atomic_load(&sched->ready_band_count[deferred]));
    TEST_ASSERT_EQUAL_UINT32(2, atomic_load(&sched->ready_count));

    velo_task_list_del(c);
    TEST_ASSERT_EQUAL_PTR(a, velo_scheduler_pop_next(sched));
    TEST_ASSERT_EQUAL_PTR(b, velo_scheduler_pop_next(sched));
    free(a);
    free(b);
    free(c);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* ========================================================================== */
/* Bounds checking tests for cleanup work                                     */
/* ========================================================================== */

void
test_task_send_negative_target_id_returns_false(void)
{
    const char payload = 'x';
    bool result = velo_task_send(1, -1, 0, &payload, 1);
    TEST_ASSERT_FALSE(result);
}

void
test_task_send_target_id_at_max_returns_false(void)
{
    const char payload = 'x';
    bool result = velo_task_send(1, VELO_CONFIG_MAX_TASKS, 0, &payload, 1);
    TEST_ASSERT_FALSE(result);
}

void
test_task_send_target_id_beyond_max_returns_false(void)
{
    const char payload = 'x';
    bool result =
        velo_task_send(1, VELO_CONFIG_MAX_TASKS + 100, 0, &payload, 1);
    TEST_ASSERT_FALSE(result);
}

void
test_task_send_invalid_scheduler_indices_returns_false(void)
{
    velo_task_header_t target = {0};
    /* target_worker will be extracted from task_id, set it to max+1 */
    target.task_id = VELO_TASK_MAKE_ID(10, VELO_CONFIG_MAX_SCHEDULERS);
    g_velo_task_registry[10] = &target;
    tl_velo_this_thread_scheduler_id = 0;

    const char payload = 'x';
    bool result = velo_task_send(1, 10, 0, &payload, 1);
    TEST_ASSERT_FALSE(result);

    g_velo_task_registry[10] = NULL;
}

/* ========================================================================== */
/* CONTROL SIGNALS (velo_task_signal)                                         */
/* ========================================================================== */

static velo_task_status_t
signal_noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* A task whose CLEANUP SUSPENDS: it enters terminate, marks itself unwinding,
 * runs the first half of its cleanup, then parks exactly as a join would before
 * finishing. Counters are file-static because the scheduler destroys the task
 * on the terminal status, so they must outlive it. */
static int g_unwind_cleanup_runs;
static int g_unwind_body_runs;

static velo_task_status_t
unwind_parking_run(velo_task_header_t *self)
{
    switch (self->sched_state) {
    case VELO_TASK_STATUS_INIT:
    case VELO_TASK_STATUS_READY:
        break;
    case VELO_TASK_STATUS_TERMINATING:
        goto terminate;
    default:
        VELO_TASK_FAIL(self);
    }
    switch (self->user_state) {
    case 0:
        goto body;
    case 1:
        goto cleanup_resume; /* resumes INSIDE terminate */
    default:
        VELO_TASK_FAIL(self);
    }
body:
    g_unwind_body_runs++;
    goto terminate; /* self-initiated cleanup, no signal involved */

terminate:
    VELO_TASK_UNWIND_BEGIN(self);
    g_unwind_cleanup_runs++; /* the half that must not run twice */
    self->user_state = 1;
    VELO_TASK_BLOCK_RECEIVE(self);
cleanup_resume:
    return VELO_TASK_STATUS_SUCCESS;
}

/* A TERMINATE signal to a task parked INSIDE its own terminate must be a no-op.
 *
 * velo_task_apply_signal's idempotence guard used to test sched_state alone,
 * which is sound only while cleanup is straight-line. It is not any more: a
 * parking cleanup overwrites sched_state with BLOCKED_RECEIVE (and its wake
 * would overwrite that with READY), so a task suspended mid-cleanup presents as
 * an ordinary parked task. Waved through, the signal cancels the wait the
 * cleanup is parked on and re-queues the task to the TOP of terminate — running
 * the whole cleanup a second time over resources the first pass released.
 *
 * Two things are asserted, and the second is the one the fix is really about:
 * that the signal leaves the task parked (it fails first, "Expected 4 Was 5",
 * when the `unwinding` term is dropped from the guard), and that cleanup runs
 * exactly ONCE end to end. The second needs its own slice below — a re-queue
 * here would overwrite the rogue TERMINATING and mask the re-dispatch. */
void
test_signal_ignored_while_parked_inside_terminate(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    g_unwind_cleanup_runs = 0;
    g_unwind_body_runs = 0;

    velo_messaging_task_header_t *m = calloc(1, sizeof(*m));
    TEST_ASSERT_NOT_NULL(m);
    velo_messaging_task_header_init(m, 0, unwind_parking_run);
    velo_task_header_t *task = &m->base;
    task->task_id = VELO_TASK_MAKE_ID(45, wid);
    g_velo_task_registry[45] = task;

    /* The test keeps its own reference for the whole run. A task parked on a
     * timer/io/future registry is kept alive by that registry; this one parks
     * on nothing (its wake is delivered by hand below), so without a held
     * reference the pop-reference drop in the scheduler's BLOCKED_RECEIVE arm
     * would take the count to zero and free the task the moment its cleanup
     * suspended. */
    velo_scheduler_queue_task(sched, task);

    /* Slice 1: body runs, cleanup starts, cleanup parks. */
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT(1, g_unwind_body_runs);
    TEST_ASSERT_EQUAL_INT(1, g_unwind_cleanup_runs);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                          (int)task->sched_state);
    TEST_ASSERT_TRUE_MESSAGE(velo_task_is_unwinding(task),
                             "a task parked mid-cleanup is still unwinding");
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));

    /* THE ASSERTION THAT MATTERS: the signal is accepted (the target exists)
     * but applies nothing — the task stays parked where its cleanup left it,
     * and is NOT re-dispatched to the top of terminate. */
    TEST_ASSERT_TRUE(velo_task_signal(45, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_BLOCKED_RECEIVE, (int)task->sched_state,
        "a signal must not re-terminate a task already unwinding");
    TEST_ASSERT_FALSE_MESSAGE(velo_scheduler_has_tasks(sched),
                              "the parked cleanup must not be re-queued");

    /* Slice 2: run the scheduler again WITHOUT waking the task by hand. This is
     * what observes the double-cleanup directly rather than by proxy — if the
     * signal had been applied, the task would be sitting on the ready queue in
     * TERMINATING and this slice would re-enter it at the TOP of terminate. */
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_unwind_cleanup_runs,
        "a rogue signal must not re-run the first half of cleanup");

    /* Slice 3: the wait the cleanup arranged completes and wakes it — the
     * ordinary READY path — and cleanup finishes from where it parked. Guarded,
     * because an unconditional re-queue of an already-queued task corrupts the
     * intrusive ready list on the very failure this test is about. */
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));
    task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, task);
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_unwind_cleanup_runs,
                                  "cleanup ran exactly once end to end");
    TEST_ASSERT_EQUAL_INT(1, g_unwind_body_runs);

    g_velo_task_registry[45] = NULL;
    velo_scheduler_destroy(sched);
    /* Drop the reference held above. velo_task_destroy already ran from the
     * scheduler's SUCCESS arm; this takes the count to zero, which is where
     * the release frees (mailbox ring and all — velo_task_free). */
    velo_task_release(task);
    tl_velo_this_thread_scheduler_id = 0;
}

/* A cleanup that SUSPENDS must not free the task it is cleaning up.
 *
 * A parked task is off every ready band, so it stays alive only through the
 * registry it parked on — and a bare VELO_TASK_BLOCK_RECEIVE registers with
 * nobody (unlike an io/timer/future park, each of which takes a reference:
 * io.c:70, timer.c:190, future.c:359). A nursery child is the sharp case:
 * velo_nursery_spawn queues it and then drops the creation reference
 * (nursery.c:220-225), so the ready queue holds its ONLY one. The scheduler's
 * BLOCKED_RECEIVE arm drops exactly that reference — so without the unwinding
 * reference the task is freed at the instant its cleanup suspends, and its wake
 * runs on freed memory.
 *
 * This reproduces the spawn's reference state exactly, plus a CANARY reference
 * the test itself holds. The canary is what makes the assertion deterministic
 * rather than ASan-dependent: it keeps the memory readable either way, so the
 * refcount can simply be read. With the fix the count after the park is 2
 * (canary + unwinding); without it, 1 — and in the real spawn case, where there
 * is no canary, that 1 is 0 and the task is gone. */
void
test_suspending_cleanup_holds_its_own_reference(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    g_unwind_cleanup_runs = 0;
    g_unwind_body_runs = 0;

    velo_messaging_task_header_t *m = calloc(1, sizeof(*m));
    TEST_ASSERT_NOT_NULL(m);
    velo_messaging_task_header_init(m, 0, unwind_parking_run); /* refc 1 */
    velo_task_header_t *task = &m->base;
    task->task_id = VELO_TASK_MAKE_ID(46, wid);
    g_velo_task_registry[46] = task;

    velo_ref_inc(&task->refc);              /* refc 2: the test's canary */
    velo_scheduler_queue_task(sched, task); /* refc 3: the queue's */
    velo_task_release(task); /* refc 2: the spawn's creation-ref drop */

    /* The task now sits in exactly a spawned child's reference state, one
     * canary above it: the ready queue holds one, the test holds one. */
    TEST_ASSERT_EQUAL_INT(2, (int)atomic_load(&task->refc.refcount));

    /* Run: body, then cleanup starts and SUSPENDS. The pop consumes the queue's
     * reference and the BLOCKED_RECEIVE arm drops it. */
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT(1, g_unwind_cleanup_runs);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                          (int)task->sched_state);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        2, (int)atomic_load(&task->refc.refcount),
        "a suspended cleanup must hold a reference of its own — without it "
        "this is 1 here, and 0 for a real spawned child (freed mid-cleanup)");

    /* Finish the cleanup. The terminal path releases the unwinding reference
     * and then the pop reference, leaving only the canary. */
    task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, task);
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT(1, g_unwind_cleanup_runs);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, (int)atomic_load(&task->refc.refcount),
        "the unwinding reference is released exactly once, at destroy");
    TEST_ASSERT_FALSE_MESSAGE(velo_task_is_unwinding(task),
                              "destroy clears the flag as it releases");

    g_velo_task_registry[46] = NULL;
    velo_scheduler_destroy(sched);
    velo_task_release(task); /* the canary; frees */
    tl_velo_this_thread_scheduler_id = 0;
}

/* VELO_TASK_UNWIND_BEGIN is IDEMPOTENT, and that is load-bearing rather than
 * defensive: cleanup is reachable from several exit edges (a normal fall-
 * through, a fault bail, an explicit return), and a macro that took a reference
 * per edge would leak the task once per extra edge — silently, since a leaked
 * task simply never frees. Nothing else in the suite enters `terminate:` twice,
 * so without this case the guard can be deleted with every test still green. */
void
test_unwind_begin_takes_one_reference_however_often_it_runs(void)
{
    velo_messaging_task_header_t *m = calloc(1, sizeof(*m));
    TEST_ASSERT_NOT_NULL(m);
    velo_messaging_task_header_init(m, 0, signal_noop_run);
    velo_task_header_t *task = &m->base;
    TEST_ASSERT_EQUAL_INT(1, (int)atomic_load(&task->refc.refcount));

    VELO_TASK_UNWIND_BEGIN(task);
    TEST_ASSERT_EQUAL_INT(2, (int)atomic_load(&task->refc.refcount));
    TEST_ASSERT_TRUE(velo_task_is_unwinding(task));

    VELO_TASK_UNWIND_BEGIN(task);
    VELO_TASK_UNWIND_BEGIN(task);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        2, (int)atomic_load(&task->refc.refcount),
        "re-entering cleanup must not take a second unwinding reference");

    /* And the release is symmetric: one call clears it, further calls no-op. */
    velo_task_release_unwinding(task);
    TEST_ASSERT_EQUAL_INT(1, (int)atomic_load(&task->refc.refcount));
    velo_task_release_unwinding(task);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, (int)atomic_load(&task->refc.refcount),
        "releasing twice must not free the task a reference early");
    TEST_ASSERT_FALSE(velo_task_is_unwinding(task));

    velo_task_mailbox_destroy(velo_task_mailbox_of(task));
    free(m);
}

/* A task torn down while parked MID-CLEANUP must not leak.
 *
 * velo_task_destroy is NOT the single funnel every teardown path reaches: a
 * parked task is off every ready band, so velo_scheduler_destroy's drain loop
 * never sees it, and the scheduler's timer/io/future finalizers are its only
 * release path — each dropping the parked reference (velo_task_release).
 * An unwinding task therefore stops one reference short of zero and leaks
 * itself, whole. This is the termination-cleanup invariant (task.h): a new
 * per-task reference must be wired into the teardown finalizer, exactly as a
 * new per-task REGISTRATION must be.
 *
 * There are THREE such finalizers, and this runs against each — one shared
 * body, one `park` per registry. Covering one is not covering the rule, and a
 * teeth-check that reverts all three files together cannot tell a wired
 * finalizer from an unwired one: each call site needs a case that fails when
 * that site ALONE is neutered.
 *
 * The canary makes it observable without LeakSanitizer: after teardown the only
 * surviving reference must be the test's own. */
typedef enum {
    UNWIND_PARK_TIMER,
    UNWIND_PARK_IO,
    UNWIND_PARK_FUTURE
} unwind_park_kind_t;

static void
check_teardown_releases_parked_unwinding(unwind_park_kind_t park)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(task, 0, signal_noop_run); /* refc 1 */
    task->task_id = VELO_TASK_MAKE_ID(47, wid);
    g_velo_task_registry[47] = task;

    velo_ref_inc(&task->refc);    /* refc 2: the test's canary */
    VELO_TASK_UNWIND_BEGIN(task); /* refc 3: the unwinding reference */

    /* Park on the registry under test, leaving it armed at teardown. */
    int pipefd[2] = {-1, -1};
    velo_future_t *fut = NULL;
    switch (park) {
    case UNWIND_PARK_TIMER:
        TEST_ASSERT_TRUE(velo_scheduler_timer_try_arm(sched, task, 10000));
        break;
    case UNWIND_PARK_IO:
        TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(pipefd));
        /* Never written, so the waiter is still registered at teardown. */
        TEST_ASSERT_EQUAL_INT(
            VELO_TASK_STATUS_BLOCKED,
            (int)velo__io_wait(task, pipefd[0], VELO_IO_READ));
        break;
    case UNWIND_PARK_FUTURE:
        fut = velo_future_create();
        TEST_ASSERT_NOT_NULL(fut);
        /* Never fulfilled, so the awaiter is still registered at teardown. */
        TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                              (int)velo_future_await(task, fut));
        break;
    }
    /* Drop the creation reference as velo_nursery_spawn does: the park's own
     * reference and the unwinding reference are now all that keep it alive. */
    velo_task_release(task);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));

    velo_scheduler_destroy(sched);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, (int)atomic_load(&task->refc.refcount),
        "teardown must release a parked task's unwinding reference too — "
        "otherwise the task leaks whole, and nothing else can ever free it");
    TEST_ASSERT_FALSE(velo_task_is_unwinding(task));

    if (fut != NULL) {
        velo_future_release(fut);
    }
    if (pipefd[0] >= 0) {
        velo_ipc_close(pipefd[0]);
        velo_ipc_close(pipefd[1]);
    }
    g_velo_task_registry[47] = NULL;
    velo_task_release(task); /* the canary; frees */
    tl_velo_this_thread_scheduler_id = 0;
}

void
test_teardown_releases_a_timer_parked_unwinding_task(void)
{
    check_teardown_releases_parked_unwinding(UNWIND_PARK_TIMER);
}

void
test_teardown_releases_an_io_parked_unwinding_task(void)
{
    check_teardown_releases_parked_unwinding(UNWIND_PARK_IO);
}

void
test_teardown_releases_a_future_parked_unwinding_task(void)
{
    check_teardown_releases_parked_unwinding(UNWIND_PARK_FUTURE);
}

/* The same signal to a task parked on a REAL TIMER — the case the test below
 * does not cover, because it parks its task without arming anything.
 *
 * Each *_cancel in velo_task_apply_signal drops the PARKED reference its
 * registry holds. A parked task is off every ready band, so that can be its
 * LAST reference: the first cancel then releases the task, and the remaining
 * cancels plus the re-queue run on freed memory. The tell is not a crash at
 * the free but a CORRUPTED sched_state — the task gets queued with garbage
 * where TERMINATING was just written, so its run_fn falls to the `default:`
 * arm and never reaches its terminate label, never releasing its resources
 * and never settling a future an owner may be awaiting.
 *
 * The assertion that matters is therefore `sched_state == TERMINATING` AFTER
 * the signal, with a timer actually armed. velo_task_apply_signal holds a
 * guard reference across the cancel-and-queue sequence to keep that true. */
void
test_signal_terminate_timer_parked_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(task, 0, signal_noop_run); /* refc == 1 */
    task->task_id = VELO_TASK_MAKE_ID(43, wid);
    g_velo_task_registry[43] = task;

    /* Arm a real timer: this takes the PARKED reference (refc 1 -> 2), then
     * drop the caller's own so the timer registry holds the ONLY one — exactly
     * the state a task is in after `sleep` returns to the scheduler. */
    TEST_ASSERT_TRUE(velo_scheduler_timer_try_arm(sched, task, 10000));
    velo_task_release(task);
    task->sched_state = VELO_TASK_STATUS_BLOCKED;
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));

    TEST_ASSERT_TRUE(velo_task_signal(43, VELO_TASK_SIGNAL_TERMINATE));

    /* Survived the cancel sequence: still TERMINATING (not freed and re-read
     * as garbage), and re-queued so it can run its terminate path. */
    /* NOTE the detector: in a plain build this reads whatever
     * velo_scheduler_queue_task's list-add happened to clobber in the freed
     * header (observed 163 / 190 / 191 / 203, never 5), so it is probabilistic.
     * ASan is the deterministic one — it reports a heap-use-after-free at
     * ref.c reached from velo_scheduler_queue_task. Do not trust a green plain
     * build alone if this ever starts passing again. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_TERMINATING, (int)task->sched_state,
        "a timer-parked task was released by its own cancel sequence");
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched));

    g_velo_task_registry[43] = NULL;
    /* velo_scheduler_destroy, not free(): arming a timer allocated the heap,
     * and destroy is what drains the ready band (dropping the queue's
     * reference) and runs velo_scheduler_timer_fini. The neighbouring tests
     * get away with free() only because they arm nothing. */
    velo_scheduler_destroy(sched);
    (void)wid;
    tl_velo_this_thread_scheduler_id = 0;
}

/* THE SECOND INSTANCE of the same release-then-use bug, in
 * velo_task_wake_on_message: a message arriving for a task parked by
 * velo_task_receive_timeout cancels its paired timer and then writes
 * sched_state and re-queues it. The cancel releases the timer's parked
 * reference, which for a HEAP task is its only one — a nursery child is left
 * in exactly that state, since the spawn queues it and drops the creation ref.
 *
 * The pre-existing coverage (test_timer_timeout.c's
 * test_receive_timeout_message_wins_and_cancels_timer) cannot catch it: it
 * uses a STACK task whose creation reference is never dropped, so the
 * refcount never reaches zero and the cancel is harmless. Same blind spot as
 * the signal test below, for the same reason. */
void
test_wake_on_message_timer_parked_heap_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_messaging_task_header_t *m = calloc(1, sizeof(*m));
    TEST_ASSERT_NOT_NULL(m);
    velo_messaging_task_header_init(m, 0, signal_noop_run);
    velo_task_header_t *task = &m->base;
    task->task_id = VELO_TASK_MAKE_ID(44, wid);
    g_velo_task_registry[44] = task;

    /* Park it the way velo_task_receive_timeout does: arm the timer (which
     * takes the parked ref), then drop our own so the timer holds the ONLY
     * reference. */
    TEST_ASSERT_TRUE(velo_scheduler_timer_try_arm(sched, task, 10000));
    velo_task_release(task);
    task->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;

    /* Deliver a message: the wake path cancels the timer, then uses the task.
     */
    TEST_ASSERT_TRUE(velo_task_send(0, 44, TEST_MSG_TYPE, NULL, 0));

    /* ASan is the detector here, as for the signal test below: with the guard
     * removed it reports a heap-use-after-free inside
     * velo_task_wake_on_message at the sched_state write. In a plain build
     * this assertion may still pass on freed memory, so a green plain run
     * proves nothing on its own. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_READY, (int)task->sched_state,
        "a timer-parked receiver was released by its own timer cancel");
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched));

    g_velo_task_registry[44] = NULL;
    velo_scheduler_destroy(sched);
    (void)wid;
    tl_velo_this_thread_scheduler_id = 0;
}

/* A control signal reaches a LIGHT (mailbox-less) task on the calling thread:
 * applied inline, flipping it to TERMINATING and re-queuing it if it was
 * parked. */
void
test_signal_terminate_local_light_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched); /* sets tl_velo_this_thread_scheduler_id */
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = calloc(1, sizeof(*task));
    velo_task_header_init(task, 0, signal_noop_run); /* light: no mailbox */
    task->task_id = VELO_TASK_MAKE_ID(41, wid);
    task->sched_state =
        VELO_TASK_STATUS_BLOCKED; /* parked, off the ready list */
    g_velo_task_registry[41] = task;

    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));

    TEST_ASSERT_TRUE(velo_task_signal(41, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING, task->sched_state);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched)); /* re-queued to unwind */

    /* Idempotent on an already-terminating task; a non-signal value is
     * rejected; a gone target no-ops false. */
    TEST_ASSERT_TRUE(velo_task_signal(41, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_FALSE(velo_task_signal(41, TEST_MSG_TYPE));
    g_velo_task_registry[41] = NULL;
    TEST_ASSERT_FALSE(velo_task_signal(41, VELO_TASK_SIGNAL_TERMINATE));

    free(task);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* The cross-core path: a signal to a task homed on another scheduler is stamped
 * onto that scheduler's inbound bus and applied by its dispatch_inbound — the
 * only way a light task on a remote core is cancelled. */
void
test_signal_terminate_cross_core_via_bus(void)
{
    const uint32_t SENDER_SCHED = 1;
    const int TARGET_TASK_ID = 12;

    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t target_sched_id = (uint32_t)sched->header.task_id;
    TEST_ASSERT_TRUE(target_sched_id != SENDER_SCHED); /* distinct lanes */
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(sched, TEST_WORKERS));
    sched->inbound_buses[SENDER_SCHED] = velo_bus_init();

    velo_task_header_t *target = calloc(1, sizeof(*target));
    velo_task_header_init(target, 0, signal_noop_run); /* light, queued READY */
    target->task_id = VELO_TASK_MAKE_ID(TARGET_TASK_ID, target_sched_id);
    target->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[TARGET_TASK_ID] = target;

    /* Signal from the sender lane: cross-core, stamps the bus but does not
     * apply yet. */
    tl_velo_this_thread_scheduler_id = SENDER_SCHED;
    TEST_ASSERT_TRUE(
        velo_task_signal(TARGET_TASK_ID, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, target->sched_state);

    /* The home scheduler drains the bus and applies it ON ITS OWN THREAD --
     * and that now requires restoring the binding, which this comment used to
     * claim without the code doing it. The `tl = SENDER_SCHED` above is needed
     * only to make velo_task_signal take its remote path; draining while still
     * bound to the sender is a wrong-thread delivery, harmless here only
     * because the target is READY rather than parked. */
    tl_velo_this_thread_scheduler_id = target_sched_id;
    velo_scheduler_dispatch_inbound(sched, TEST_WORKERS);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING, target->sched_state);

    g_velo_task_registry[TARGET_TASK_ID] = NULL;
    velo_scheduler_buses_fini(sched);
    free(target);
    free(sched);
    g_velo_schedulers[target_sched_id] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* A signalled task that is already on the ready queue (READY, not parked) is
 * flipped to TERMINATING in place — it must NOT be enqueued a second time, or
 * it would be dispatched (and torn down) twice. */
void
test_signal_terminate_queued_task_not_requeued(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = calloc(1, sizeof(*task));
    velo_task_header_init(task, 0, signal_noop_run);
    task->task_id = VELO_TASK_MAKE_ID(43, wid);
    task->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[43] = task;
    velo_scheduler_queue_task(sched, task); /* already queued once */
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched));

    TEST_ASSERT_TRUE(velo_task_signal(43, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING, task->sched_state);

    /* Exactly one entry on the queue: flipped in place, not re-enqueued. */
    TEST_ASSERT_EQUAL_PTR(task, velo_scheduler_pop_next(sched));
    TEST_ASSERT_NULL(velo_scheduler_pop_next(sched));

    g_velo_task_registry[43] = NULL;
    free(task);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* A signal to a task that has already finished is a harmless no-op: the apply
 * step leaves a terminal state untouched and never re-queues it. */
void
test_signal_ignores_terminal_task(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = calloc(1, sizeof(*task));
    velo_task_header_init(task, 0, signal_noop_run);
    task->task_id = VELO_TASK_MAKE_ID(44, wid);
    task->sched_state = VELO_TASK_STATUS_SUCCESS; /* already terminal */
    g_velo_task_registry[44] = task;

    TEST_ASSERT_TRUE(velo_task_signal(44, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->sched_state);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched)); /* not queued */

    g_velo_task_registry[44] = NULL;
    free(task);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* velo_task_signal rejects out-of-range target ids (id 0 is reserved). */
void
test_signal_rejects_invalid_target(void)
{
    TEST_ASSERT_FALSE(velo_task_signal(0, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_FALSE(velo_task_signal(-1, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_FALSE(
        velo_task_signal(VELO_CONFIG_MAX_TASKS, VELO_TASK_SIGNAL_TERMINATE));
}

/* An UNSIZED target (bus table pointer NULL — the pre-boot posture) refuses a
 * cross-core signal rather than silently dropping it. Pre-S1 this test read
 * "no bus lane => false"; on a SIZED table that premise INVERTS (the producer
 * lazily mints the lane — pinned by the next test), so what this now pins is
 * the refusal of a scheduler velo_scheduler_set_cluster_size never ran on. */
void
test_signal_cross_core_unsized_table_returns_false(void)
{
    const int TID = 14;
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t home = (uint32_t)sched->header.task_id;
    uint32_t sender = (home == 1) ? 2u : 1u; /* a different, valid lane */

    velo_task_header_t *target = calloc(1, sizeof(*target));
    velo_task_header_init(target, 0, signal_noop_run);
    target->task_id = VELO_TASK_MAKE_ID(TID, home);
    target->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[TID] = target;

    tl_velo_this_thread_scheduler_id = sender; /* table NULL: unsized */
    TEST_ASSERT_FALSE(velo_task_signal(TID, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, target->sched_state);

    g_velo_task_registry[TID] = NULL;
    free(target);
    free(sched);
    g_velo_schedulers[home] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* The lazy mint (scheduler-scale S1): on a SIZED table a cross-core signal to
 * a lane with no bus CREATES the bus and delivers, and the lane persists for
 * the next delivery — the production boot never pre-mints, so this path is
 * every first contact between a scheduler pair. */
void
test_signal_cross_core_lazy_mints_bus_lane(void)
{
    const int TID = 15;
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t home = (uint32_t)sched->header.task_id;
    uint32_t sender = (home == 1) ? 2u : 1u;
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(sched, TEST_WORKERS));
    TEST_ASSERT_NULL(sched->inbound_buses[sender]); /* nothing pre-minted */

    velo_task_header_t *target = calloc(1, sizeof(*target));
    velo_task_header_init(target, 0, signal_noop_run);
    target->task_id = VELO_TASK_MAKE_ID(TID, home);
    target->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[TID] = target;

    tl_velo_this_thread_scheduler_id = sender;
    TEST_ASSERT_TRUE(velo_task_signal(TID, VELO_TASK_SIGNAL_TERMINATE));
    velo_zero_alloc_bus_t *lane = sched->inbound_buses[sender];
    TEST_ASSERT_NOT_NULL(lane); /* minted by the signal itself */

    /* BACK TO THE HOME THREAD BEFORE DRAINING. The `tl = sender` above exists
     * only to make velo_task_signal take its REMOTE path (bus the envelope
     * instead of applying inline) — that is what this case is about. The DRAIN
     * is the home scheduler's own job and writes the target's header, so
     * running it still bound to the sender is a wrong-thread delivery. It
     * happened to be harmless here because the target is READY rather than
     * parked, which is exactly the kind of accident an assert at
     * dispatch_inbound's entry exists to stop relying on. */
    tl_velo_this_thread_scheduler_id = home;
    velo_scheduler_dispatch_inbound(sched, TEST_WORKERS);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING, target->sched_state);

    /* A second delivery reuses the minted lane — no re-mint. Back to the
     * sender for the signal itself. */
    tl_velo_this_thread_scheduler_id = sender;
    target->sched_state = VELO_TASK_STATUS_READY;
    TEST_ASSERT_TRUE(velo_task_signal(TID, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_PTR(lane, sched->inbound_buses[sender]);

    g_velo_task_registry[TID] = NULL;
    velo_scheduler_buses_fini(sched);
    free(target);
    free(sched);
    g_velo_schedulers[home] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* The work-stealing edge case: a signal lands on the bus of the scheduler the
 * target USED to home on, but the target has since migrated. dispatch_inbound
 * must re-route the signal to the target's new home via the signal path — never
 * forward it through velo_task_send (which is data-only and rejects light
 * targets). Two hops: A's bus -> B's bus -> apply on B. */
void
test_signal_cross_core_migrated_target_reroutes(void)
{
    /* Deterministic ids: A=0, B=1 (the id space and table persist across
     * tests). Clear the table before resetting the space — see above. */
    for (int i = 0; i < TEST_WORKERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    velo_scheduler_reset_ids();

    velo_scheduler_t *A = velo_scheduler_create(); /* id 0 */
    velo_scheduler_t *B = velo_scheduler_create(); /* id 1 */
    velo_worker_attach(A);
    velo_worker_attach(B);
    uint32_t a = (uint32_t)A->header.task_id;
    uint32_t b = (uint32_t)B->header.task_id;

    /* First hop lands in A's inbound (sender lane b); the re-route lands in
     * B's inbound (sender lane a). Sized tables; the lanes themselves are
     * minted lazily by the signals below. */
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(A, TEST_WORKERS));
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(B, TEST_WORKERS));

    const int TID = 13;
    velo_task_header_t *target = calloc(1, sizeof(*target));
    velo_task_header_init(target, 0, signal_noop_run); /* light */
    target->sched_state = VELO_TASK_STATUS_READY;
    g_velo_task_registry[TID] = target;

    /* Stamp the signal into A's bus, as if the target still homed on A. */
    target->task_id = VELO_TASK_MAKE_ID(TID, a);
    tl_velo_this_thread_scheduler_id = b;
    TEST_ASSERT_TRUE(velo_task_signal(TID, VELO_TASK_SIGNAL_TERMINATE));

    /* The target has since migrated to B. */
    target->task_id = VELO_TASK_MAKE_ID(TID, b);

    /* A drains: actual home is B, so it re-routes onto B's bus and leaves the
     * target untouched for now. */
    tl_velo_this_thread_scheduler_id = a;
    velo_scheduler_dispatch_inbound(A, TEST_WORKERS);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, target->sched_state);

    /* B drains and applies it on its own (home) thread. */
    tl_velo_this_thread_scheduler_id = b;
    velo_scheduler_dispatch_inbound(B, TEST_WORKERS);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING, target->sched_state);

    g_velo_task_registry[TID] = NULL;
    velo_scheduler_buses_fini(A);
    velo_scheduler_buses_fini(B);
    free(target);
    free(A);
    free(B);
    g_velo_schedulers[a] = NULL;
    g_velo_schedulers[b] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

/* Signals are tier-agnostic: a messaging-tier task parked in BLOCKED_RECEIVE is
 * woken and re-queued to unwind, and the control signal bypasses its mailbox
 * entirely (no envelope is delivered). */
void
test_signal_wakes_blocked_messaging_task_without_touching_mailbox(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_task_init(45, wid); /* messaging, parked */
    velo_task_mailbox_t *mb = velo_task_mailbox_of(task);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched));
    TEST_ASSERT_EQUAL_UINT64(mb->head, mb->tail); /* mailbox empty */

    tl_velo_this_thread_scheduler_id = wid; /* local apply */
    TEST_ASSERT_TRUE(velo_task_signal(45, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING, task->sched_state);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched)); /* re-queued to unwind */
    TEST_ASSERT_EQUAL_UINT64(mb->head, mb->tail);      /* mailbox untouched */

    g_velo_task_registry[45] = NULL;
    velo_scheduler_pop_next(sched); /* drain the requeue */
    mock_task_free(task);
    free(sched);
    g_velo_schedulers[wid] = NULL;
    tl_velo_this_thread_scheduler_id = 0;
}

void
test_dispatcher_negative_num_schedulers_returns_early(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    /* dispatch_inbound with negative num_schedulers should return early */
    velo_scheduler_dispatch_inbound(sched, -1);
    /* If we reach here, the function returned safely (no crash/exit) */
    TEST_ASSERT_TRUE(1);
    velo_scheduler_destroy(sched);
}

void
test_dispatcher_excessive_num_schedulers_returns_early(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    /* dispatch_inbound with excessive num_schedulers should return early */
    velo_scheduler_dispatch_inbound(sched, VELO_CONFIG_MAX_SCHEDULERS + 1);
    /* If we reach here, the function returned safely (no crash/exit) */
    TEST_ASSERT_TRUE(1);
    velo_scheduler_destroy(sched);
}

/* A task still QUEUED when its scheduler is destroyed must leave the TASK
 * REGISTRY, not just be freed. Only a task that exits under its own power
 * unregisters itself, so without this the registry keeps naming freed memory —
 * and a later velo_task_send reads that dead task's home scheduler out of it.
 * With scheduler ids reused, that home can resolve to a LIVE scheduler, which
 * would queue and then run the freed task. */
void
test_destroy_unregisters_still_queued_tasks(void)
{
    for (int i = 0; i < TEST_WORKERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    velo_scheduler_reset_ids();

    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(task, 0, signal_noop_run); /* light task */
    int id = velo_task_register(task);
    TEST_ASSERT_TRUE(id > 0);
    TEST_ASSERT_EQUAL_PTR(task, g_velo_task_registry[id]);

    /* Queued, never run — so it is still on a ready band at teardown. */
    velo_scheduler_queue_task(sched, task);
    velo_scheduler_destroy(sched);

    TEST_ASSERT_NULL_MESSAGE(g_velo_task_registry[id],
                             "a task freed at scheduler teardown must not be "
                             "left in the task registry");
    /* The LAST REFERENCE is released, never bare-freed (the closed #64
     * bare-free class — velo_task_release runs the one teardown path; at
     * refcount 1 here, probe-measured, it frees the calloc base). */
    velo_task_release(task);
}

/* Detaching UNBINDS the calling thread, not just the registry slot. Otherwise
 * the thread-local id keeps naming an id that velo_scheduler_destroy has just
 * returned to the space — and once another scheduler takes it, every
 * task-facing API on this thread would resolve to that unrelated scheduler and
 * touch its arena, timer heap and ready queue off-thread. */
void
test_detach_unbinds_the_calling_thread(void)
{
    for (int i = 0; i < TEST_WORKERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    velo_scheduler_reset_ids();

    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t id = (uint32_t)sched->header.task_id;
    TEST_ASSERT_EQUAL_UINT(id, tl_velo_this_thread_scheduler_id);
    TEST_ASSERT_EQUAL_PTR(sched, velo_scheduler_self());

    velo_worker_detach(sched);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(
        VELO_SCHEDULER_ID_NONE, tl_velo_this_thread_scheduler_id,
        "detach must unbind this thread, not leave it naming a freed id");
    /* And the sentinel must resolve to "no scheduler" rather than indexing
     * g_velo_schedulers[] out of bounds. */
    TEST_ASSERT_NULL(velo_scheduler_self());

    velo_scheduler_destroy(sched);
}

/* Detach must only unbind the thread that was actually bound HERE — a thread
 * bound to a different scheduler keeps its own binding. */
void
test_detach_leaves_another_threads_binding_alone(void)
{
    for (int i = 0; i < TEST_WORKERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    velo_scheduler_reset_ids();

    velo_scheduler_t *a = velo_scheduler_create();
    velo_scheduler_t *b = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    velo_worker_attach(a);
    velo_worker_attach(b); /* this "thread" is now bound to b */

    velo_worker_detach(
        a); /* a different scheduler leaving must not unbind us */
    TEST_ASSERT_EQUAL_UINT((uint32_t)b->header.task_id,
                           tl_velo_this_thread_scheduler_id);
    TEST_ASSERT_EQUAL_PTR(b, velo_scheduler_self());

    velo_scheduler_destroy(a);
    velo_scheduler_destroy(b);
}

/* A FRESH thread that never attached must resolve to no scheduler.
 *
 * The thread-local id defaults to VELO_SCHEDULER_ID_NONE, which is out of
 * range, so velo_scheduler_self() answers NULL. It used to default to 0 — a
 * REAL id — and such a thread therefore operated on scheduler 0's arena, timer
 * heap and ready queue while believing it owned them. That is the silent
 * aliasing the sentinel exists to prevent, and it is what let the engine runner
 * threads go their whole life unbound behind a green suite. */
/* One named type, used by both the thread and the test: two separately declared
 * anonymous structs would not be compatible types in C11, so writing through
 * one and reading through the other is a strict-aliasing violation even when
 * the layouts match. */
struct unattached_probe {
    uint32_t id;
    velo_scheduler_t *self;
};

static void *
unattached_probe_thread(void *arg)
{
    struct unattached_probe *out = (struct unattached_probe *)arg;
    out->id = tl_velo_this_thread_scheduler_id;
    out->self = velo_scheduler_self();
    return NULL;
}

void
test_unattached_thread_resolves_to_no_scheduler(void)
{
    for (int i = 0; i < TEST_WORKERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    velo_scheduler_reset_ids();

    /* A real scheduler exists at id 0 — the point is that the fresh thread must
     * NOT resolve to it. */
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    TEST_ASSERT_EQUAL_UINT(0, (uint32_t)sched->header.task_id);

    struct unattached_probe probe = {12345, (velo_scheduler_t *)0x1};

    velo_thread_t t;
    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn(&t, unattached_probe_thread, &probe));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&t));

    TEST_ASSERT_EQUAL_UINT_MESSAGE(
        VELO_SCHEDULER_ID_NONE, probe.id,
        "a thread that never attached must start unbound, not on id 0");
    TEST_ASSERT_NULL_MESSAGE(probe.self,
                             "an unattached thread must resolve to NO "
                             "scheduler, not alias scheduler 0");

    velo_scheduler_destroy(sched);
}

/* The registration REFCOUNT (backlog #62), and specifically the one line whose
 * deletion leaves the whole suite green: velo_task_unregister zeroing the
 * count.
 *
 * The reachable shape is a task registered by something OTHER than acquire —
 * velo__nursery_spawn's velo_task_register, the shell's job tracking — that
 * then opens a nursery of its own (capability A, shipped). Its terminal
 * unregister must clear the COUNT as well as the slot, or the next task to
 * recycle that index inherits a stale count > 0, can never release it, and the
 * registry fills index by index over a process lifetime.
 *
 * This file #includes task_pipeline.c, so the static array is readable here. */
static velo_task_status_t
refs_noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* Read a registry slot with an EXPLICIT range guard. clang-analyzer cannot see
 * that Unity's TEST_ASSERT_* aborts the test, so an unguarded
 * `g_velo_task_registry[id]` after an `id > 0` assertion reads to it as a
 * possible out-of-bounds access (security.ArrayBound) — and the guard is honest
 * documentation besides, since velo_task_register returns <= 0 when the
 * registry is full. */
static velo_task_header_t *
registry_slot(int id)
{
    if (id <= 0 || id >= VELO_CONFIG_MAX_TASKS) {
        return NULL;
    }
    return g_velo_task_registry[id];
}

void
test_registration_refcount_survives_slot_recycling(void)
{
    /* REGISTERED DIRECTLY, not through acquire, and that IS the case. acquire
     * resets the count itself on its register-inside-acquire branch, so a
     * version where both tasks reach the registry through acquire passes even
     * with the zeroing deleted — the first draft of this test did exactly that,
     * and was toothless for the one line it exists to pin.
     *
     * The production shape is the same: velo__nursery_spawn's
     * velo_task_register or the shell's job tracking registers
     * a task, and THEN that task opens a nursery of its own (capability A,
     * shipped). Its acquire finds itself already registered, skips the reset,
     * and counts on top of whatever the slot carried. */
    velo_task_header_t a = {0};
    velo_task_header_init(&a, 0, refs_noop_run);
    int ia = velo_task_register(&a);
    TEST_ASSERT_TRUE(ia > 0);
    TEST_ASSERT_EQUAL_INT(ia, velo_task_registration_acquire(&a));

    /* A dies through a TERMINAL unregister, which knows nothing of holders. */
    velo_task_unregister(ia);
    TEST_ASSERT_NULL(registry_slot(ia));

    /* B recycles the index the same way and releases its one hold — the slot
     * must CLEAR. Without the zeroing it inherits A's count and stays claimed
     * forever. The register cursor ROTATES (it deliberately avoids handing
     * back a just-freed slot — see test_register_cursor_rotates), so force
     * the same-slot recycle this pin is about: this file includes
     * task_pipeline.c, making the static cursor settable. */
    g_task_register_cursor = ia;
    velo_task_header_t b = {0};
    velo_task_header_init(&b, 0, refs_noop_run);
    int ib = velo_task_register(&b);
    TEST_ASSERT_EQUAL_INT_MESSAGE(ia, ib, "expected the index to be recycled");
    TEST_ASSERT_EQUAL_INT(ib, velo_task_registration_acquire(&b));
    velo_task_registration_release(ib, &b);
    TEST_ASSERT_NULL_MESSAGE(registry_slot(ib),
                             "a recycled index inherited a stale holder count");
}

/* The register cursor ROTATES: a just-freed slot is NOT the next one handed
 * out while other slots are free. This is what stretches the 8-bit
 * generation counter's wrap window — a scan that always restarted at 1
 * recycled the lowest slot fastest, so a spawn-heavy loop could wrap one
 * slot's generation (256 recycles) in seconds while the rest of the
 * registry sat idle. With rotation the wrap time multiplies by the free-slot
 * count. Also pins the 1-based wrap: a cursor past the end restarts at 1,
 * never 0 (id 0 is "unset" everywhere). */
void
test_register_cursor_rotates(void)
{
    velo_task_header_t a = {0};
    velo_task_header_init(&a, 0, refs_noop_run);
    int ia = velo_task_register(&a);
    TEST_ASSERT_TRUE(ia > 0);
    velo_task_unregister(ia);

    velo_task_header_t b = {0};
    velo_task_header_init(&b, 0, refs_noop_run);
    int ib = velo_task_register(&b);
    /* Unregister BEFORE asserting: a Unity failure longjmps out, and a
     * stack-local header left in the registry corrupts the process for
     * every later test (measured during this test's own teeth-check —
     * the FAIL printed, then teardown SEGV'd walking the dead frame). */
    velo_task_unregister(ib);
    TEST_ASSERT_TRUE(ib > 0);
    TEST_ASSERT_TRUE_MESSAGE(ib != ia,
                             "a just-freed slot must not be the next handed "
                             "out (cursor rotation)");

    /* Wrap: point the cursor past the last index; the next register must
     * restart from the BOTTOM of the range (so it lands at or below the
     * slot b just freed — earlier tests in this process may hold low
     * slots, so "at most ib" is the robust form of "restarted at 1"),
     * and never hand out 0. */
    g_task_register_cursor = VELO_CONFIG_MAX_TASKS;
    velo_task_header_t c = {0};
    velo_task_header_init(&c, 0, refs_noop_run);
    int ic = velo_task_register(&c);
    if (ic > 0) {
        velo_task_unregister(ic); /* before the assert — same reason */
    }
    TEST_ASSERT_TRUE_MESSAGE(ic > 0 && ic <= ib,
                             "an out-of-range cursor restarts from the "
                             "bottom, 1-based");
}

/* Two holders share one index, and only the LAST release clears it — the
 * property the nursery stack depends on (an inner scope closing must not
 * unregister the owner an outer scope's children still address). */
void
test_registration_refcount_holds_until_last_release(void)
{
    velo_task_header_t t = {0};
    velo_task_header_init(&t, 0, refs_noop_run);

    int i1 = velo_task_registration_acquire(&t);
    int i2 = velo_task_registration_acquire(&t);
    TEST_ASSERT_TRUE(i1 > 0);
    TEST_ASSERT_EQUAL_INT_MESSAGE(i1, i2, "both holders must share ONE index");

    velo_task_registration_release(i1, &t);
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        &t, g_velo_task_registry[i1],
        "the slot must survive while a holder remains");

    velo_task_registration_release(i2, &t);
    TEST_ASSERT_NULL_MESSAGE(registry_slot(i1),
                             "the last release must clear the slot");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pipeline_integrity);
    RUN_TEST(test_pipeline_two_senders_one_receiver);
    RUN_TEST(test_bus_init_returns_non_null);
    RUN_TEST(test_bus_init_starts_empty);
    RUN_TEST(test_task_send_to_unknown_target_returns_zero);
    RUN_TEST(test_task_send_oversized_payload_returns_zero);
    RUN_TEST(test_task_send_local_delivery_succeeds);
    RUN_TEST(test_send_to_unhomed_task_uses_sender_scheduler);
    RUN_TEST(test_queue_binds_home_for_unhomed_non_init_task);
    RUN_TEST(test_bus_full_backpressure_returns_zero);
    RUN_TEST(test_send_wait_parks_on_a_full_local_mailbox);
    RUN_TEST(test_send_wait_wakes_when_a_slot_frees);
    RUN_TEST(test_send_wait_shares_one_cell_and_wakes_every_producer);
    RUN_TEST(test_send_wait_declines_a_cross_core_route);
    RUN_TEST(test_send_wait_wakes_when_the_target_disappears);
    RUN_TEST(test_terminate_releases_a_send_wait_parked_producer);
    RUN_TEST(test_teardown_releases_a_send_wait_parked_producer);
    RUN_TEST(test_blocked_receive_requeued_on_local_message);
    RUN_TEST(test_mailbox_park_list_tracks_parked_task);
    RUN_TEST(test_set_task_priority_rebands_ready_and_parked);
    RUN_TEST(test_collect_report_dedups_a_task_in_two_sources);
    RUN_TEST(test_collect_report_counts_truncation);
    RUN_TEST(test_collect_report_sees_a_timer_only_task);
    RUN_TEST(test_request_report_times_out_and_withdraws);
    RUN_TEST(test_request_report_rejects_a_busy_slot);
    RUN_TEST(test_request_report_inline_for_own_scheduler);
    RUN_TEST(test_destroy_drains_a_pending_report_request);
    RUN_TEST(test_task_free_is_deferred_to_qsbr);
    RUN_TEST(test_destroy_orphans_a_header_another_reader_may_hold);
    RUN_TEST(test_task_send_negative_target_id_returns_false);
    RUN_TEST(test_task_send_target_id_at_max_returns_false);
    RUN_TEST(test_task_send_target_id_beyond_max_returns_false);
    RUN_TEST(test_task_send_invalid_scheduler_indices_returns_false);
    RUN_TEST(test_wake_on_message_timer_parked_heap_task);
    RUN_TEST(test_signal_terminate_timer_parked_task);
    RUN_TEST(test_signal_terminate_local_light_task);
    RUN_TEST(test_signal_ignored_while_parked_inside_terminate);
    RUN_TEST(test_suspending_cleanup_holds_its_own_reference);
    RUN_TEST(test_unwind_begin_takes_one_reference_however_often_it_runs);
    RUN_TEST(test_teardown_releases_a_timer_parked_unwinding_task);
    RUN_TEST(test_teardown_releases_an_io_parked_unwinding_task);
    RUN_TEST(test_teardown_releases_a_future_parked_unwinding_task);
    RUN_TEST(test_signal_terminate_cross_core_via_bus);
    RUN_TEST(test_signal_terminate_queued_task_not_requeued);
    RUN_TEST(test_signal_ignores_terminal_task);
    RUN_TEST(test_signal_rejects_invalid_target);
    RUN_TEST(test_signal_cross_core_unsized_table_returns_false);
    RUN_TEST(test_signal_cross_core_lazy_mints_bus_lane);
    RUN_TEST(test_signal_cross_core_migrated_target_reroutes);
    RUN_TEST(test_destroy_unregisters_still_queued_tasks);
    RUN_TEST(test_registration_refcount_survives_slot_recycling);
    RUN_TEST(test_register_cursor_rotates);
    RUN_TEST(test_registration_refcount_holds_until_last_release);
    RUN_TEST(test_detach_unbinds_the_calling_thread);
    RUN_TEST(test_detach_leaves_another_threads_binding_alone);
    RUN_TEST(test_unattached_thread_resolves_to_no_scheduler);
    RUN_TEST(test_signal_wakes_blocked_messaging_task_without_touching_mailbox);
    RUN_TEST(test_dispatcher_negative_num_schedulers_returns_early);
    RUN_TEST(test_dispatcher_excessive_num_schedulers_returns_early);
    return UNITY_END();
}
