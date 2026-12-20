/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_termination_detection.c
 * @brief Cluster-wide termination detection for pairless schedulers (gitea
 *        #449; docs/scheduler-scale.md "Q3 amended").
 *
 * Every cluster here is UNPAIRED — no sync pair, exactly run_cluster's
 * ordinary cores — and its schedulers form one termination group. The
 * cluster is never told to stop: each case joins the engine threads and
 * relies on the GROUP to end them, so a case passes only if (a) no work is
 * stranded by an early idle exit and (b) a quiescent group really ends.
 *
 * THE #449 SHAPE: before termination detection, an idle unpaired core whose
 * only task was a parked receiver exited after its backoff ladder, and a
 * message that arrived later was silently lost (33/50 trials of a
 * 10k-round-trip ping-pong). The ping-pong below makes that certain rather
 * than likely: each side periodically blocks its OS thread for a few ms
 * mid-exchange (a stand-in for being descheduled), which drives the peer's
 * core to the bottom of its backoff ladder every time.
 *
 * A HUNG cluster cannot be joined, so the joins are guarded by a watchdog
 * that FAILS the process (exit 1) after a long stretch with no progress.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/termination.h"
#include "velo/timer.h"
#include "velo/types.h"
#include "velo/utils/log.h"

#include "unity.h"

#define MAX_CORES 4
/* A hang is NO PROGRESS (g_progress, the ping-pong workload) for this long,
 * never a bound on total time: a contended run can last minutes, since every
 * cross-thread hop costs a scheduling round. ctest's timeout is the backstop.
 */
#define HANG_LIMIT_NS (60ull * 1000000000ull)

/* Bumped by the workload on every unit of forward progress (a message
 * consumed); the wait loops restart their deadline when it moves. */
static atomic_uint_fast64_t g_progress;

typedef struct {
    uint64_t limit_ns;
    uint64_t deadline;
    uint64_t seen;
} hang_watch_t;

static void
hang_watch_start(hang_watch_t *w, uint64_t limit_ns)
{
    w->limit_ns = limit_ns;
    w->seen = atomic_load(&g_progress);
    w->deadline = velo_clock_now_ns() + limit_ns;
}

static void
hang_watch_init(hang_watch_t *w)
{
    hang_watch_start(w, HANG_LIMIT_NS);
}

/* True once HANG_LIMIT_NS passed with g_progress unmoved. */
static bool
hang_watch_expired(hang_watch_t *w)
{
    uint64_t now = atomic_load(&g_progress);
    if (now != w->seen) {
        hang_watch_start(w, w->limit_ns);
        return false;
    }
    return velo_clock_now_ns() > w->deadline;
}

/* ========================================================================== */
/* An unpaired cluster whose schedulers form one termination group            */
/* ========================================================================== */

static velo_scheduler_t *g_sch[MAX_CORES];
static velo_engine_t *g_eng[MAX_CORES];
static velo_thread_t g_th[MAX_CORES];
static velo_termination_t *g_group;
static uint32_t g_n;
static atomic_uint g_exited;
/* The group's verdict, captured right after the join so a failing assertion
 * never runs before the cluster is torn down (tearDown does that). */
static bool g_done;
static uint32_t g_abandoned;

static void cluster_fini(void);

void
setUp(void)
{
    velo_scheduler_reset_ids();
    atomic_store(&g_exited, 0);
}

void
tearDown(void)
{
    /* A failed assertion longjmps past the case's own teardown; a cluster
     * left registered would trip the next case's scheduler-id assert. */
    cluster_fini();
}

static void
cluster_boot(uint32_t n)
{
    g_n = n;
    for (uint32_t i = 0; i < n; i++) {
        g_sch[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(g_sch[i]);
        velo_worker_attach(g_sch[i]);
    }
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(g_sch[i], n));
    }
    velo_worker_unbind(); /* this thread runs none of them */
    g_group = velo_termination_create(n);
    TEST_ASSERT_NOT_NULL(g_group);
    for (uint32_t i = 0; i < n; i++) {
        g_eng[i] = velo_engine_create(g_sch[i], n, i);
        TEST_ASSERT_NOT_NULL(g_eng[i]);
        TEST_ASSERT_TRUE(velo_termination_add(g_group, g_sch[i]));
    }
}

static void *
cluster_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    atomic_fetch_add(&g_exited, 1);
    return NULL;
}

/* Start every engine and wait for the GROUP to end them — nobody requests a
 * shutdown. Exits the process on a hang (an unjoinable thread). */
static void
cluster_run_to_quiescence(void)
{
    for (uint32_t i = 0; i < g_n; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&g_th[i], cluster_thread, g_eng[i]));
    }
    hang_watch_t watch;
    hang_watch_init(&watch);
    while (atomic_load(&g_exited) < g_n) {
        if (hang_watch_expired(&watch)) {
            fprintf(stderr,
                    "test_termination_detection: HUNG — %u of %u engine "
                    "threads ended; the group never terminated\n",
                    atomic_load(&g_exited), g_n);
            exit(1);
        }
        velo_thread_sleep_ns(1000000);
    }
    for (uint32_t i = 0; i < g_n; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&g_th[i]));
    }
    g_done = velo_termination_done(g_group);
    g_abandoned = velo_termination_abandoned(g_group);
}

static void
cluster_fini(void)
{
    if (g_group == NULL) {
        return; /* nothing booted, or already torn down */
    }
    for (uint32_t i = 0; i < g_n; i++) {
        velo_engine_destroy(g_eng[i]);
        velo_scheduler_destroy(g_sch[i]);
    }
    velo_termination_destroy(g_group);
    g_group = NULL;
    g_n = 0;
}

/* ========================================================================== */
/* Cross-core ping-pong with forced stalls (the #449 repro)                   */
/* ========================================================================== */

#define PP_MSG 7
#define PP_STALL_EVERY 997u
#define PP_STALL_NS 3000000ull /* 3 ms: far past the ~100 us ladder */

typedef struct {
    velo_messaging_task_header_t header;
    int my_id;
    int peer_id;
    bool initiator;
    bool started;
    uint64_t recvd;
    uint64_t rounds;
    bool protocol_error;
} pp_task_t;

static bool
pp_send(pp_task_t *t)
{
    uint64_t payload = t->recvd;
    return velo_task_send(t->my_id, t->peer_id, PP_MSG, &payload,
                          sizeof payload);
}

/* Mailbox consumed per docs/mailbox-consumer.md. The payload protocol: the
 * initiator's k-th ping carries k-1, the responder's k-th pong carries k, so
 * a dropped, duplicated or reordered message lands a wrong number. */
static velo_task_status_t
pp_run(velo_task_header_t *self)
{
    pp_task_t *t = VELO_CONTAINER_OF(self, pp_task_t, header.base);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    velo_task_mailbox_t *mb = velo_task_mailbox_of(self);
    if (t->initiator && !t->started) {
        t->started = true;
        if (!pp_send(t)) {
            t->protocol_error = true;
            VELO_TASK_SUCCEED(self);
        }
    }
    while (!velo_task_mailbox_is_empty(mb)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mb);
        uint64_t got = UINT64_MAX;
        bool good = env->message_type == PP_MSG &&
                    env->payload_size == sizeof got &&
                    env->sender_task_id == t->peer_id;
        if (good) {
            memcpy(&got, env->payload, sizeof got);
        }
        velo_task_mailbox_pop_discard(mb);
        free(env);
        t->recvd++;
        atomic_fetch_add(&g_progress, 1);
        uint64_t want = t->initiator ? t->recvd : t->recvd - 1;
        if (!good || got != want) {
            t->protocol_error = true;
            VELO_TASK_SUCCEED(self);
        }
        if (t->recvd % PP_STALL_EVERY == 0) {
            /* Hold this core's thread: the peer's core runs dry and descends
             * its whole backoff ladder before our next message. */
            velo_thread_sleep_ns(PP_STALL_NS);
        }
        if (t->initiator && t->recvd >= t->rounds) {
            VELO_TASK_SUCCEED(self);
        }
        if (!pp_send(t)) {
            t->protocol_error = true;
            VELO_TASK_SUCCEED(self);
        }
        if (!t->initiator && t->recvd >= t->rounds) {
            VELO_TASK_SUCCEED(self);
        }
    }
    VELO_TASK_BLOCK_RECEIVE(self);
}

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static void
pp_init(pp_task_t *t, bool initiator, uint64_t rounds)
{
    memset(t, 0, sizeof *t);
    velo_messaging_task_header_init(&t->header, 'p', pp_run);
    TEST_ASSERT_NOT_NULL(velo_task_mailbox_of(&t->header.base));
    t->initiator = initiator;
    t->rounds = rounds;
    t->my_id = velo_task_register(&t->header.base);
    TEST_ASSERT_TRUE(t->my_id > 0);
    /* READY, not INIT: the ENTRY dispatch's arm, and never stealable, so
     * each end stays on the core it is queued to and every message crosses
     * the bus. */
    t->header.base.sched_state = VELO_TASK_STATUS_READY;
}

static void
pp_release(pp_task_t *t)
{
    velo_task_unregister_task(&t->header.base);
    velo_task_release(&t->header.base); /* the creation reference */
}

static void
run_pingpong(uint32_t cores, uint64_t rounds)
{
    size_t pairs = cores / 2;
    /* One allocation per task: velo_task_release frees the header block. */
    pp_task_t *tasks[MAX_CORES] = {0};
    TEST_ASSERT_TRUE(2 * pairs <= MAX_CORES);

    cluster_boot(cores);
    for (size_t p = 0; p < pairs; p++) {
        pp_task_t *a = calloc(1, sizeof *a);
        pp_task_t *b = calloc(1, sizeof *b);
        TEST_ASSERT_NOT_NULL(a);
        TEST_ASSERT_NOT_NULL(b);
        pp_init(a, true, rounds);
        pp_init(b, false, rounds);
        a->peer_id = b->my_id;
        b->peer_id = a->my_id;
        tasks[2 * p] = a;
        tasks[2 * p + 1] = b;
        velo_scheduler_queue_task(g_sch[2 * p], &a->header.base);
        velo_scheduler_queue_task(g_sch[2 * p + 1], &b->header.base);
    }

    cluster_run_to_quiescence();

    /* The task structs outlive the teardown: the creation reference each
     * holds (released by pp_release below) keeps them alive. */
    cluster_fini();
    /* The STRAND first — it is the #449 symptom; the group verdict after. */
    for (size_t i = 0; i < 2 * pairs; i++) {
        TEST_ASSERT_FALSE(tasks[i]->protocol_error);
        /* Both ends saw every message: nothing was stranded. */
        TEST_ASSERT_EQUAL_UINT64(rounds, tasks[i]->recvd);
    }
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_UINT32(0, g_abandoned);
    for (size_t i = 0; i < 2 * pairs; i++) {
        pp_release(tasks[i]);
    }
}

/** The #449 repro at its measured shape: 2 unpaired cores, 10k round trips.
 *  Stranded 33/50 before; must complete every time. */
static void
test_pingpong_two_unpaired_cores_completes(void)
{
    run_pingpong(2, 10000);
}

/** Four unpaired cores, two cross-core pairs, 10k round trips each. */
static void
test_pingpong_four_unpaired_cores_completes(void)
{
    run_pingpong(4, 10000);
}

/* ========================================================================== */
/* Deadlock: every task parked, nothing in flight -> exit with a diagnostic  */
/* ========================================================================== */

typedef struct {
    velo_messaging_task_header_t header;
} waiter_task_t;

/* Parks for a message nobody will ever send. */
static velo_task_status_t
waiter_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_BLOCK_RECEIVE(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/** Two schedulers, each with a task parked waiting on the other: the group is
 *  quiescent with work outstanding — a deadlock. It must END (never hang),
 *  with one warning per scheduler naming its parked count, and the
 *  abandoned total counting both. */
static void
test_mutual_deadlock_terminates_with_diagnostic(void)
{
    cluster_boot(2);
    waiter_task_t *w[2];
    for (uint32_t i = 0; i < 2; i++) {
        w[i] = calloc(1, sizeof *w[i]);
        TEST_ASSERT_NOT_NULL(w[i]);
        velo_messaging_task_header_init(&w[i]->header, 'w', waiter_run);
        TEST_ASSERT_TRUE(velo_task_register(&w[i]->header.base) > 0);
        w[i]->header.base.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(g_sch[i], &w[i]->header.base);
    }

    /* Capture the log so the DIAGNOSTIC itself is asserted, not only the
     * count. tmpfile() can be refused (some Windows setups); the count
     * assertion below still holds the policy then. */
    FILE *saved_stream = g_velo_log_stream;
    FILE *log = tmpfile();
    if (log != NULL) {
        g_velo_log_stream = log;
    }

    uint64_t t0 = velo_clock_now_ns();
    cluster_run_to_quiescence();
    uint64_t took_ms = (velo_clock_now_ns() - t0) / 1000000ull;
    g_velo_log_stream = saved_stream;

    cluster_fini();
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_UINT32(2, g_abandoned);
    /* Bounded: termination is detected at the bottom of the backoff ladder,
     * not after a timeout. 10 s is a load ceiling, not an expectation. */
    TEST_ASSERT_TRUE(took_ms < 10000);
    if (log != NULL) {
        char text[2048] = {0};
        TEST_ASSERT_EQUAL_INT(0, fseek(log, 0, SEEK_SET));
        size_t got = fread(text, 1, sizeof text - 1, log);
        TEST_ASSERT_EQUAL_INT(0, ferror(log));
        text[got] = '\0';
        fclose(log);
        /* One line per scheduler, each naming its parked count. */
        const char *needle = "cluster quiescent with 1 task(s) still parked "
                             "(1 on a mailbox receive, 0 on a future)";
        const char *first = strstr(text, needle);
        TEST_ASSERT_NOT_NULL_MESSAGE(first, text);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(first + 1, needle), text);
    }
    for (uint32_t i = 0; i < 2; i++) {
        velo_task_unregister_task(&w[i]->header.base);
        velo_task_release(&w[i]->header.base);
    }
}

/* ========================================================================== */
/* A remote future resolve wakes a passive member                             */
/* ========================================================================== */

VELO_TASK_STATES_2(AW_START, AW_DONE);

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    int resumed;
    size_t n;
    char buf[16];
} awaiter_t;

static velo_task_status_t
awaiter_run(velo_task_header_t *self)
{
    awaiter_t *a = VELO_CONTAINER_OF(self, awaiter_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, AW_START, AW_DONE);

AW_START_label:
    self->user_state = AW_DONE;
    return velo_future_await(self, a->f);

AW_DONE_label:
    a->n = velo_future_get(a->f, a->buf, sizeof a->buf);
    a->resumed++;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

VELO_TASK_STATES_2(LP_SLEEP, LP_ACT);

/* Sleeps on its own core long enough for every other member to go passive,
 * then acts cross-core: resolves `f` (future case) or queues `late` onto
 * scheduler 0 (enqueue case). */
typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    velo_task_header_t *late;
} late_producer_t;

static velo_task_status_t
late_producer_run(velo_task_header_t *self)
{
    late_producer_t *p = VELO_CONTAINER_OF(self, late_producer_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, LP_SLEEP, LP_ACT);

LP_SLEEP_label:
    self->user_state = LP_ACT;
    return velo_task_sleep_ms(self, 30);

LP_ACT_label:
    if (p->f != NULL) {
        velo_promise_fulfill(p->f, "late", 5);
    }
    if (p->late != NULL) {
        velo_scheduler_queue_task(g_sch[0], p->late);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/** Core 0's only task awaits a future that a task on core 1 resolves 30 ms
 *  later. Before #449 core 0 exited idle (a pairless core with a future
 *  waiter and no extern job in flight) and the awaiter never resumed. */
static void
test_remote_future_resolve_wakes_passive_member(void)
{
    cluster_boot(2);
    awaiter_t *a = calloc(1, sizeof *a);
    late_producer_t *p = calloc(1, sizeof *p);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(p);
    a->f = velo_future_create();
    TEST_ASSERT_NOT_NULL(a->f);
    p->f = a->f;
    velo_task_header_init(&a->header, 'a', awaiter_run);
    velo_task_header_init(&p->header, 'l', late_producer_run);
    a->header.sched_state = VELO_TASK_STATUS_READY;
    p->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sch[0], &a->header);
    velo_scheduler_queue_task(g_sch[1], &p->header);

    cluster_run_to_quiescence();

    TEST_ASSERT_EQUAL_INT(1, a->resumed);
    TEST_ASSERT_EQUAL_STRING("late", a->buf);
    cluster_fini();
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_UINT32(0, g_abandoned);
    velo_future_release(a->f);
    velo_task_release(&a->header);
    velo_task_release(&p->header);
}

/* A light task that records that it ran. */
typedef struct {
    velo_task_header_t header;
    atomic_int ran;
} flag_task_t;

static velo_task_status_t
flag_run(velo_task_header_t *self)
{
    flag_task_t *t = VELO_CONTAINER_OF(self, flag_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    atomic_fetch_add(&t->ran, 1);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/** Core 0 starts with NOTHING (it goes passive at once); 30 ms later a task
 *  on core 1 queues work onto it from that foreign thread. The enqueue must
 *  wake the passive member — before #449 core 0 had long exited. */
static void
test_late_cross_thread_enqueue_wakes_passive_member(void)
{
    cluster_boot(2);
    flag_task_t *late = calloc(1, sizeof *late);
    late_producer_t *p = calloc(1, sizeof *p);
    TEST_ASSERT_NOT_NULL(late);
    TEST_ASSERT_NOT_NULL(p);
    velo_task_header_init(&late->header, 'f', flag_run);
    late->header.sched_state = VELO_TASK_STATUS_READY;
    p->late = &late->header;
    velo_task_header_init(&p->header, 'l', late_producer_run);
    p->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sch[1], &p->header);

    cluster_run_to_quiescence();

    TEST_ASSERT_EQUAL_INT(1, atomic_load(&late->ran));
    cluster_fini();
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_UINT32(0, g_abandoned);
    velo_task_release(&late->header);
    velo_task_release(&p->header);
}

/* ========================================================================== */
/* A HOLDER keeps one member busy (on a timer) until the main thread lets go, */
/* so the cases below can act on the OTHER, passive member while the group    */
/* is provably still alive.                                                   */
/* ========================================================================== */

static atomic_int g_release_holder;

VELO_TASK_STATES_1(HOLD_POLL);

typedef struct {
    velo_task_header_t header;
} holder_task_t;

static velo_task_status_t
holder_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    if (atomic_load(&g_release_holder) == 0) {
        self->user_state = HOLD_POLL;
        return velo_task_sleep_ms(self, 5);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static holder_task_t *
holder_start(uint32_t core)
{
    atomic_store(&g_release_holder, 0);
    holder_task_t *h = calloc(1, sizeof *h);
    TEST_ASSERT_NOT_NULL(h);
    velo_task_header_init(&h->header, 'h', holder_run);
    h->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sch[core], &h->header);
    return h;
}

static void
cluster_start(void)
{
    for (uint32_t i = 0; i < g_n; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&g_th[i], cluster_thread, g_eng[i]));
    }
}

/* Wait (bounded, process-fatal on a hang) until `want` engine threads have
 * returned, then — once all have — join them and capture the verdict. */
static void
cluster_wait_exited(uint32_t want)
{
    hang_watch_t watch;
    hang_watch_init(&watch);
    while (atomic_load(&g_exited) < want) {
        if (hang_watch_expired(&watch)) {
            fprintf(stderr,
                    "test_termination_detection: HUNG — %u of %u engine "
                    "threads ended (wanted %u)\n",
                    atomic_load(&g_exited), g_n, want);
            exit(1);
        }
        velo_thread_sleep_ns(1000000);
    }
    if (want == g_n) {
        for (uint32_t i = 0; i < g_n; i++) {
            TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&g_th[i]));
        }
        g_done = velo_termination_done(g_group);
        g_abandoned = velo_termination_abandoned(g_group);
    }
}

/** DEC-449-7, the RETIRE path: member 1 idles passive while member 0 is held
 *  busy; member 1 alone is stopped by request. It must withdraw from the
 *  quorum — without that the passive count can never reach it again and
 *  member 0, once released, parks forever (the hang guard fires). */
static void
test_stopped_member_retires_so_the_rest_still_ends(void)
{
    cluster_boot(2);
    holder_task_t *h = holder_start(0);
    cluster_start();
    velo_thread_sleep_ns(50000000); /* member 1 reaches passive */
    velo_engine_request_shutdown(g_eng[1]);
    cluster_wait_exited(1); /* member 1's thread has returned */
    TEST_ASSERT_FALSE(velo_termination_done(g_group)); /* 0 still holds */
    atomic_store(&g_release_holder, 1);
    cluster_wait_exited(2);
    cluster_fini();
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_UINT32(0, g_abandoned);
    velo_task_release(&h->header);
}

/** A passive member stays DRIVEN, so a report request (`ps`) must WAKE it to
 *  answer — the request_report notify. Without it the request times out
 *  (the shell printed "no answer from scheduler 1"). */
static void
test_report_request_wakes_passive_member(void)
{
    cluster_boot(2);
    holder_task_t *h = holder_start(0);
    cluster_start();
    velo_thread_sleep_ns(50000000); /* member 1 reaches passive */
    velo_task_report_t records[8];
    velo_scheduler_report_req_t req;
    memset(&req, 0, sizeof req);
    req.records = records;
    req.capacity = 8;
    bool answered = velo_scheduler_request_report(1, &req, 2000);
    atomic_store(&g_release_holder, 1);
    cluster_wait_exited(2);
    cluster_fini();
    TEST_ASSERT_TRUE(answered);
    TEST_ASSERT_TRUE(g_done);
    velo_task_release(&h->header);
}

/* A messaging receiver that records whether its terminate: ran. */
typedef struct {
    velo_messaging_task_header_t header;
    atomic_int terminated;
} victim_task_t;

static velo_task_status_t
victim_run(velo_task_header_t *self)
{
    victim_task_t *v = VELO_CONTAINER_OF(self, victim_task_t, header.base);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_BLOCK_RECEIVE(self);

terminate:
    atomic_store(&v->terminated, 1);
    return VELO_TASK_STATUS_SUCCESS;
}

VELO_TASK_STATES_2(KS_SLEEP, KS_KILL);

typedef struct {
    velo_task_header_t header;
    int victim_id;
} killer_task_t;

static velo_task_status_t
killer_run(velo_task_header_t *self)
{
    killer_task_t *k = VELO_CONTAINER_OF(self, killer_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, KS_SLEEP, KS_KILL);

KS_SLEEP_label:
    self->user_state = KS_KILL;
    return velo_task_sleep_ms(self, 30);

KS_KILL_label:
    (void)velo_task_signal(k->victim_id, VELO_TASK_SIGNAL_TERMINATE);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/** A cross-core TERMINATE to a task parked on a passive member must wake that
 *  member and run the task's terminate: — the velo_task_signal notify.
 *  Without it the group still detects quiescence and the victim is reported
 *  ABANDONED instead of terminated. */
static void
test_remote_signal_wakes_passive_member(void)
{
    cluster_boot(2);
    victim_task_t *v = calloc(1, sizeof *v);
    killer_task_t *k = calloc(1, sizeof *k);
    TEST_ASSERT_NOT_NULL(v);
    TEST_ASSERT_NOT_NULL(k);
    velo_messaging_task_header_init(&v->header, 'v', victim_run);
    k->victim_id = velo_task_register(&v->header.base);
    TEST_ASSERT_TRUE(k->victim_id > 0);
    v->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_task_header_init(&k->header, 'k', killer_run);
    k->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sch[0], &v->header.base);
    velo_scheduler_queue_task(g_sch[1], &k->header);

    cluster_run_to_quiescence();

    cluster_fini();
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&v->terminated));
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_UINT32(0, g_abandoned);
    velo_task_unregister_task(&v->header.base);
    velo_task_release(&v->header.base);
    velo_task_release(&k->header);
}

/** A one-member group with no work ends at once (the single-core case keeps
 *  its clean exit), and an empty group API is NULL-safe. */
static void
test_single_member_group_ends_and_api_is_null_safe(void)
{
    cluster_boot(1);
    cluster_run_to_quiescence();
    cluster_fini();
    TEST_ASSERT_TRUE(g_done);

    TEST_ASSERT_NULL(velo_termination_create(0));
    TEST_ASSERT_FALSE(velo_termination_done(NULL));
    TEST_ASSERT_EQUAL_UINT32(0, velo_termination_abandoned(NULL));
    velo_termination_notify(NULL);
    velo_termination_destroy(NULL);
}

/* gitea #479: the quiescence hook's call count; it reports progress on its
 * first two calls only. */
static atomic_int g_hook_calls;

static bool
progress_twice_hook(void *ctx)
{
    (void)ctx;
    return atomic_fetch_add(&g_hook_calls, 1) < 2;
}

/** The QUIESCENCE HOOK (gitea #479): a hook that reports progress keeps the
 *  group alive — every member is notified and goes passive again, so the
 *  detector runs the hook once more — and the group ends only once the hook
 *  says nothing changed: three calls, then done, never a hang. */
static void
test_quiesce_hook_progress_defers_termination(void)
{
    cluster_boot(2);
    atomic_store(&g_hook_calls, 0);
    TEST_ASSERT_TRUE(
        velo_termination_set_quiesce_hook(g_group, progress_twice_hook, NULL));
    cluster_run_to_quiescence();
    cluster_fini();
    TEST_ASSERT_TRUE(g_done);
    TEST_ASSERT_EQUAL_INT(3, atomic_load(&g_hook_calls));
    TEST_ASSERT_FALSE(velo_termination_set_quiesce_hook(NULL, NULL, NULL));
}

/** The watchdog bounds the time WITHOUT progress: a run that keeps making
 *  progress outlives the limit, a stalled one does not. */
static void
test_hang_watch_restarts_on_progress(void)
{
    hang_watch_t w;
    hang_watch_start(&w, 40ull * 1000000ull);
    for (int i = 0; i < 6; i++) {
        velo_thread_sleep_ns(
            20ull * 1000000ull); /* six steps: 120 ms, past the 40 ms limit */
        atomic_fetch_add(&g_progress, 1);
        TEST_ASSERT_FALSE(hang_watch_expired(&w));
    }
    velo_thread_sleep_ns(80ull * 1000000ull);
    TEST_ASSERT_TRUE(hang_watch_expired(&w));
}

/** Enrolment refusals: a paired scheduler, a second group, a full group. */
static void
test_add_refuses_paired_duplicate_and_overflow(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    velo_scheduler_t *t = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_NOT_NULL(t);
    velo_termination_t *g = velo_termination_create(1);
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_TRUE(velo_termination_add(g, s));
    TEST_ASSERT_FALSE(velo_termination_add(g, s)); /* already a member */
    TEST_ASSERT_FALSE(velo_termination_add(g, t)); /* full */
    velo_termination_t *g2 = velo_termination_create(2);
    TEST_ASSERT_NOT_NULL(g2);
    TEST_ASSERT_FALSE(velo_termination_add(g2, s)); /* member elsewhere */
    velo_mutex_t *mu = velo_mutex_create();
    velo_cond_t *cv = velo_cond_create();
    velo_scheduler_set_sync(t, mu, cv);
    TEST_ASSERT_FALSE(velo_termination_add(g2, t)); /* holds a pair */
    velo_scheduler_set_sync(t, NULL, NULL);
    velo_cond_destroy(cv);
    velo_mutex_destroy(mu);
    /* Destroy the group FIRST here (the other order is cluster_fini's): it
     * must detach the live scheduler. */
    velo_termination_destroy(g);
    TEST_ASSERT_NULL(s->term_member);
    velo_termination_destroy(g2);
    velo_scheduler_destroy(s);
    velo_scheduler_destroy(t);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pingpong_two_unpaired_cores_completes);
    RUN_TEST(test_pingpong_four_unpaired_cores_completes);
    RUN_TEST(test_mutual_deadlock_terminates_with_diagnostic);
    RUN_TEST(test_remote_future_resolve_wakes_passive_member);
    RUN_TEST(test_late_cross_thread_enqueue_wakes_passive_member);
    RUN_TEST(test_stopped_member_retires_so_the_rest_still_ends);
    RUN_TEST(test_report_request_wakes_passive_member);
    RUN_TEST(test_remote_signal_wakes_passive_member);
    RUN_TEST(test_single_member_group_ends_and_api_is_null_safe);
    RUN_TEST(test_quiesce_hook_progress_defers_termination);
    RUN_TEST(test_add_refuses_paired_duplicate_and_overflow);
    RUN_TEST(test_hang_watch_restarts_on_progress);
    return UNITY_END();
}
