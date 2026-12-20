/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_served_xcore.c
 * @brief A served Dict (velo/lang/served.h) hammered from four cores: the
 *        posters race the owner's park on its doorbell.
 *
 * A minter on core 0 mints the Dict, stores key 1 -> 0 and queues client
 * tasks on every core; each client posts XC_OPS `d[1] += 1` and parks on
 * each answer. Once every client is done, the minter reads the key back and
 * frees its pool (the minting task's end). A lost doorbell wake parks a
 * client forever, so the count of answered ops stops; the run is judged by
 * that progress, never by its total time (a loaded box makes every round trip
 * slower, never a frozen count), and the count read must be exact.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/lang/served.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"

#include "unity.h"

#define XC_CORES 4
#define XC_CLIENTS 12
#define XC_OPS 20000u
/* The hang guard: this long with no answered op is a lost wake. */
#define XC_STALL_NS 60000000000ULL

typedef struct {
    velo_engine_t *engine;
    velo_scheduler_t *sched;
} xc_core_t;

static velo_scheduler_t *g_topo[XC_CORES];
static velo_chan_pool_t g_pool;
static velo_lang_served_t *g_s;
static atomic_int g_clients_left;
static atomic_int g_faults;
static atomic_int g_finished;
static _Atomic uint64_t
    g_answered; /* clients' ops answered (not the minter's) */
static uint64_t g_total;

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    unsigned done;
} client_t;

VELO_TASK_STATES_2(C_POST, C_TAKE);

static velo_task_status_t
client_run(velo_task_header_t *self)
{
    client_t *c = VELO_CONTAINER_OF(self, client_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, C_POST, C_TAKE);

C_POST_label:
    if (c->done == XC_OPS) {
        atomic_fetch_sub(&g_clients_left, 1);
        VELO_TASK_SUCCEED(self);
    }
    c->f = velo_lang_served_post(g_s, VELO_LANG_SERVED_UPDATE,
                                 VELO_LANG_SHARED_OP_ADD, false, 1, 1);
    if (c->f == NULL) {
        atomic_fetch_add(&g_faults, 1);
        atomic_fetch_sub(&g_clients_left, 1);
        VELO_TASK_SUCCEED(self);
    }
    self->user_state = C_TAKE;
    return velo_future_await(self, c->f);

C_TAKE_label: {
    uint64_t w = 0;
    if (velo_lang_served_take(c->f, &w) != 0) {
        atomic_fetch_add(&g_faults, 1);
    }
    velo_future_release(c->f);
    c->f = NULL;
    c->done++;
    atomic_fetch_add_explicit(&g_answered, 1, memory_order_relaxed);
}
    goto C_POST_label;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    client_t clients[XC_CLIENTS];
} minter_t;

VELO_TASK_STATES_3(M_SEEDED, M_WAIT, M_READ);

static velo_task_status_t
minter_run(velo_task_header_t *self)
{
    minter_t *m = VELO_CONTAINER_OF(self, minter_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_3(self, M_SEEDED, M_WAIT, M_READ);

M_SEEDED_label:
    g_s = velo_lang_served_new(&g_pool, VELO_LANG_SHARED_KEYS_WORD,
                               VELO_LANG_SHARED_VALUES_WORD);
    if (g_s == NULL) {
        atomic_store(&g_finished, -1);
        VELO_TASK_SUCCEED(self);
    }
    m->f = velo_lang_served_post(g_s, VELO_LANG_SERVED_SET, 0, false, 1, 0);
    self->user_state = M_WAIT;
    return velo_future_await(self, m->f);

M_WAIT_label:
    if (m->f != NULL) { /* the seed's answer: queue the clients */
        velo_future_release(m->f);
        m->f = NULL;
        atomic_store(&g_clients_left, XC_CLIENTS);
        for (int i = 0; i < XC_CLIENTS; i++) {
            client_t *c = &m->clients[i];
            velo_task_header_init(&c->header, 31, client_run);
            c->header.sched_state = VELO_TASK_STATUS_READY;
            velo_scheduler_queue_task(g_topo[i % XC_CORES], &c->header);
        }
    }
    if (atomic_load(&g_clients_left) > 0) {
        self->user_state = M_WAIT;
        VELO_TASK_YIELD(self);
    }
    m->f = velo_lang_served_post(g_s, VELO_LANG_SERVED_GET, 0, false, 1, 0);
    self->user_state = M_READ;
    return velo_future_await(self, m->f);

M_READ_label: {
    uint64_t w = 0;
    if (velo_lang_served_take(m->f, &w) != 0) {
        atomic_fetch_add(&g_faults, 1);
    }
    velo_future_release(m->f);
    m->f = NULL;
    g_total = w;
    velo_chan_pool_free(&g_pool); /* the minting task's end */
    atomic_store(&g_finished, 1);
}
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static void *
xc_thread_entry(void *arg)
{
    xc_core_t *w = (xc_core_t *)arg;
    velo_worker_attach(w->sched);
    velo_engine_run(w->engine);
    return NULL;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    memset(&g_pool, 0, sizeof g_pool);
    g_s = NULL;
    g_total = 0;
    atomic_store(&g_faults, 0);
    atomic_store(&g_finished, 0);
    atomic_store(&g_answered, 0);
    atomic_store(&g_clients_left, XC_CLIENTS);
}

void
tearDown(void)
{
}

void
test_posters_on_four_cores_never_lose_the_owner_wake(void)
{
    xc_core_t cores[XC_CORES];
    velo_thread_t threads[XC_CORES];
    velo_mutex_t *mtx = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    for (int i = 0; i < XC_CORES; i++) {
        g_topo[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(g_topo[i]);
        velo_scheduler_set_sync(g_topo[i], mtx, cond);
        velo_worker_attach(g_topo[i]);
    }
    for (int i = 0; i < XC_CORES; i++) {
        cores[i].engine = velo_engine_create(g_topo[i], XC_CORES, (uint32_t)i);
        cores[i].sched = g_topo[i];
        TEST_ASSERT_NOT_NULL(cores[i].engine);
    }
    minter_t *m = calloc(1, sizeof(*m));
    TEST_ASSERT_NOT_NULL(m);
    velo_task_header_init(&m->header, 30, minter_run);
    m->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_topo[0], &m->header);
    for (int i = 0; i < XC_CORES; i++) {
        velo_thread_spawn(&threads[i], xc_thread_entry, &cores[i]);
    }
    /* A lost wake freezes the answered count short of the total; a slow
     * run keeps counting. */
    uint64_t seen = 0;
    uint64_t still_ns = 0;
    while (atomic_load(&g_finished) == 0 && still_ns < XC_STALL_NS) {
        velo_thread_sleep_ns(10000000ULL);
        uint64_t now = atomic_load_explicit(&g_answered, memory_order_relaxed);
        still_ns = now == seen ? still_ns + 10000000ULL : 0;
        seen = now;
    }
    /* Let the owner see the close before the engines stop. */
    velo_thread_sleep_ns(50000000ULL);
    for (int i = 0; i < XC_CORES; i++) {
        velo_engine_request_shutdown(cores[i].engine);
    }
    for (int i = 0; i < XC_CORES; i++) {
        velo_thread_join(&threads[i]);
    }
    for (int i = 0; i < XC_CORES; i++) {
        velo_engine_destroy(cores[i].engine);
        velo_scheduler_destroy(g_topo[i]);
    }
    velo_mutex_destroy(mtx);
    velo_cond_destroy(cond);
    if (atomic_load(&g_finished) == 0) {
        printf("stalled at %llu of %llu answered ops\n",
               (unsigned long long)seen,
               (unsigned long long)XC_CLIENTS * XC_OPS);
    }
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(-1, atomic_load(&g_finished),
                                      "the served Dict was not minted");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, atomic_load(&g_finished),
                                  "the answered count stopped: a lost wake");
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_faults));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)XC_CLIENTS * XC_OPS, g_total);
    free(m);
}

/* ---- the owner's poll (docs/messaging-perf-design.md §3.1) -------------
 * Two cores, no stealing: the owner lives on core 0, a client on core 1.
 * The close and timer pins set the bound far past any wait here
 * (PIN_POLL_NS), so an owner that polled through what must end its poll
 * shows as a run that long; the backoff pin sets it far below one. */

#define PIN_POLL_NS VELO_LANG_SERVED_POLL_MAX_NS
#define PIN_SLEEP_MS 1000u
/* Far below PIN_POLL_NS, far above a loaded box's timer latency. */
#define PIN_LATE_NS 5000000000ULL
#define PIN_BACKOFF_POLL_NS 1000000ULL
#define PIN_BACKOFF_SLEEP_MS 50u

typedef enum { PIN_CLOSE, PIN_TIMER, PIN_BACKOFF } pin_kind_t;

static pin_kind_t g_pin;
static velo_scheduler_t *g_pin_scheds[2];
static atomic_bool g_pin_client_answered;
static _Atomic uint64_t g_pin_late_ns;

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    uint64_t deadline;
    unsigned answered;
} pin_task_t;

static void
pin_close(void)
{
    velo_chan_pool_free(&g_pool); /* closes the Dict */
    atomic_store(&g_finished, 1);
}

VELO_TASK_STATES_3(P_START, P_TAKE, P_SLEPT);

/* Core 1: one SET, then (PIN_CLOSE) a sleep and the close while the owner
 * on core 0 polls, or (PIN_BACKOFF) a sleep past the bound, a second SET
 * and the close. */
static velo_task_status_t
pin_client_run(velo_task_header_t *self)
{
    pin_task_t *c = VELO_CONTAINER_OF(self, pin_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_3(self, P_START, P_TAKE, P_SLEPT);

P_START_label:
    c->f = velo_lang_served_post(g_s, VELO_LANG_SERVED_SET, 0, false, 1, 7);
    if (c->f == NULL) {
        atomic_fetch_add(&g_faults, 1);
        VELO_TASK_SUCCEED(self);
    }
    self->user_state = P_TAKE;
    return velo_future_await(self, c->f);

P_TAKE_label: {
    uint64_t w = 0;
    if (velo_lang_served_take(c->f, &w) != 0) {
        atomic_fetch_add(&g_faults, 1);
    }
    velo_future_release(c->f);
    c->f = NULL;
    atomic_store(&g_pin_client_answered, true);
    c->answered++;
}
    if (g_pin == PIN_TIMER) {
        VELO_TASK_SUCCEED(self);
    }
    if (g_pin == PIN_BACKOFF && c->answered == 2) {
        pin_close();
        VELO_TASK_SUCCEED(self);
    }
    self->user_state = P_SLEPT;
    return velo_task_sleep_ms(self, g_pin == PIN_BACKOFF ? PIN_BACKOFF_SLEEP_MS
                                                         : PIN_SLEEP_MS);

P_SLEPT_label:
    if (g_pin == PIN_BACKOFF) {
        goto P_START_label;
    }
    pin_close();
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* Core 0, beside the owner (PIN_TIMER): a sleep whose timer comes due while
 * the owner polls, then the close. */
static velo_task_status_t
pin_sleeper_run(velo_task_header_t *self)
{
    pin_task_t *t = VELO_CONTAINER_OF(self, pin_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_3(self, P_START, P_TAKE, P_SLEPT);

P_START_label:
    t->deadline = velo_clock_now_ns() + PIN_SLEEP_MS * 1000000ULL;
    self->user_state = P_SLEPT;
    return velo_task_sleep_ms(self, PIN_SLEEP_MS);

P_SLEPT_label:
    atomic_store(&g_pin_late_ns, velo_clock_now_ns() - t->deadline);
    if (!atomic_load(&g_pin_client_answered)) {
        atomic_fetch_add(&g_faults, 1); /* the owner never polled: no pin */
    }
    pin_close();
    VELO_TASK_SUCCEED(self);

P_TAKE_label:
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    velo_task_header_t header;
    pin_task_t client;
    pin_task_t sleeper;
} pin_minter_t;

/* Core 0: mint the Dict (its owner lives here), queue the others, end. */
static velo_task_status_t
pin_minter_run(velo_task_header_t *self)
{
    pin_minter_t *m = VELO_CONTAINER_OF(self, pin_minter_t, header);
    g_s = velo_lang_served_new(&g_pool, VELO_LANG_SHARED_KEYS_WORD,
                               VELO_LANG_SHARED_VALUES_WORD);
    if (g_s == NULL) {
        atomic_store(&g_finished, -1);
        return VELO_TASK_STATUS_SUCCESS;
    }
    if (g_pin == PIN_TIMER) {
        velo_task_header_init(&m->sleeper.header, 33, pin_sleeper_run);
        m->sleeper.header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(g_pin_scheds[0], &m->sleeper.header);
    }
    velo_task_header_init(&m->client.header, 32, pin_client_run);
    m->client.header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_pin_scheds[1], &m->client.header);
    return VELO_TASK_STATUS_SUCCESS;
}

/* Run one pin; returns the host ns from the start to every engine joined. */
static uint64_t
pin_run(pin_kind_t kind, uint64_t poll_ns)
{
    g_pin = kind;
    atomic_store(&g_pin_client_answered, false);
    atomic_store(&g_pin_late_ns, UINT64_MAX);
    velo_lang_served_set_poll_ns(poll_ns);
    xc_core_t cores[2];
    velo_thread_t threads[2];
    velo_mutex_t *mtx = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    for (int i = 0; i < 2; i++) {
        g_pin_scheds[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(g_pin_scheds[i]);
        velo_scheduler_set_sync(g_pin_scheds[i], mtx, cond);
        velo_worker_attach(g_pin_scheds[i]);
    }
    for (int i = 0; i < 2; i++) {
        cores[i].engine = velo_engine_create(g_pin_scheds[i], 2, (uint32_t)i);
        cores[i].sched = g_pin_scheds[i];
        TEST_ASSERT_NOT_NULL(cores[i].engine);
        velo_engine_set_steal_domain(cores[i].engine, 0);
    }
    pin_minter_t *m = calloc(1, sizeof(*m));
    TEST_ASSERT_NOT_NULL(m);
    velo_task_header_init(&m->header, 30, pin_minter_run);
    m->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_pin_scheds[0], &m->header);
    uint64_t t0 = velo_clock_host_ns();
    for (int i = 0; i < 2; i++) {
        velo_thread_spawn(&threads[i], xc_thread_entry, &cores[i]);
    }
    while (atomic_load(&g_finished) == 0 &&
           velo_clock_host_ns() - t0 < 2 * PIN_POLL_NS) {
        velo_thread_sleep_ns(10000000ULL);
    }
    /* Let the owner see the close before the engines stop. */
    velo_thread_sleep_ns(50000000ULL);
    for (int i = 0; i < 2; i++) {
        velo_engine_request_shutdown(cores[i].engine);
    }
    for (int i = 0; i < 2; i++) {
        velo_thread_join(&threads[i]);
    }
    uint64_t took = velo_clock_host_ns() - t0;
    for (int i = 0; i < 2; i++) {
        velo_engine_destroy(cores[i].engine);
        velo_scheduler_destroy(g_pin_scheds[i]);
    }
    velo_mutex_destroy(mtx);
    velo_cond_destroy(cond);
    velo_lang_served_set_poll_ns(VELO_LANG_SERVED_POLL_NS);
    free(m);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, atomic_load(&g_finished),
                                  "the pin never closed its Dict");
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_faults));
    return took;
}

void
test_a_polling_owner_ends_at_the_close(void)
{
    velo_lang_served_poll_counts_t before;
    velo_lang_served_poll_counts_t after;
    velo_lang_served_poll_counts(&before);
    uint64_t took = pin_run(PIN_CLOSE, PIN_POLL_NS);
    velo_lang_served_poll_counts(&after);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(before.closed + 1, after.closed,
                                     "the close did not end the poll");
    TEST_ASSERT_TRUE_MESSAGE(took < PIN_LATE_NS,
                             "the owner polled past the close");
}

void
test_a_timer_due_beside_a_polling_owner_fires(void)
{
    velo_lang_served_poll_counts_t before;
    velo_lang_served_poll_counts_t after;
    velo_lang_served_poll_counts(&before);
    (void)pin_run(PIN_TIMER, PIN_POLL_NS);
    velo_lang_served_poll_counts(&after);
    TEST_ASSERT_TRUE_MESSAGE(after.other_work > before.other_work,
                             "no poll stopped for the timer");
    TEST_ASSERT_EQUAL_UINT64(before.timed_out, after.timed_out);
    TEST_ASSERT_TRUE_MESSAGE(atomic_load(&g_pin_late_ns) < PIN_LATE_NS,
                             "the timer waited out the owner's poll");
}

/* A poll that misses makes the owner park without polling next time. */
void
test_a_missing_owner_skips_its_next_poll(void)
{
    velo_lang_served_poll_counts_t before;
    velo_lang_served_poll_counts_t after;
    velo_lang_served_poll_counts(&before);
    (void)pin_run(PIN_BACKOFF, PIN_BACKOFF_POLL_NS);
    velo_lang_served_poll_counts(&after);
    TEST_ASSERT_TRUE_MESSAGE(after.timed_out > before.timed_out,
                             "no poll missed across the client's sleep");
    TEST_ASSERT_TRUE_MESSAGE(after.skipped > before.skipped,
                             "the owner polled again right after a miss");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_posters_on_four_cores_never_lose_the_owner_wake);
    RUN_TEST(test_a_polling_owner_ends_at_the_close);
    RUN_TEST(test_a_timer_due_beside_a_polling_owner_fires);
    RUN_TEST(test_a_missing_owner_skips_its_next_poll);
    return UNITY_END();
}
