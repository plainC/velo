/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_future_system.c
 * @brief Integration test: producer/consumer tasks exchange a value through a
 * future, driven by the real engine + scheduler (backlog §19 P1).
 *
 * Proves end to end:
 *  - a consumer parks on velo_future_await and the producer's
 *    velo_promise_fulfill wakes it with the value;
 *  - a velo_promise_fail propagates the error to the awaiter;
 *  - several consumers awaiting one future all wake on a single fulfill
 *    (multi-waiter);
 *  - awaiting an already-resolved future still delivers the value (the one-tick
 *    re-queue path);
 *  - velo_future_await_timeout (P2): the deadline fires when the future stays
 *    unresolved, and a value arriving first cancels the timer (not timed out);
 *  - cross-scheduler resolution (P2): an awaiter parked on one core is woken by
 *    a producer fulfilling/failing from a *different* core's scheduler, driven
 *    by a real multi-core engine cluster on OS threads.
 */

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"

#include "unity.h"

/* ========================================================================== */
/* Consumer: await a future, then record the resolved value / failure */
/* ========================================================================== */

VELO_TASK_STATES_2(AWAIT_START, AWAIT_DONE);

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    int id;          /* registry id, when the test needs to signal it */
    int use_timeout; /* await with a deadline */
    uint32_t timeout_ms;
    atomic_int *parked; /* if set, published just before awaiting so a producer
                           on another core can wait for the park (cross-core) */
    int resumed;        /* reached AWAIT_DONE (woken by a resolve or timeout) */
    int terminated;     /* reached terminate: (cancelled mid-await) */
    int timed_out;      /* woken by the deadline rather than the value */
    int failed;
    int err;
    size_t n;
    char buf[64];
} consumer_t;

static velo_task_status_t
consumer_run(velo_task_header_t *self)
{
    consumer_t *c = VELO_CONTAINER_OF(self, consumer_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, AWAIT_START, AWAIT_DONE);

AWAIT_START_label:
    self->user_state = AWAIT_DONE;
    if (c->parked)
        atomic_store(c->parked,
                     1); /* about to park: cross-core producer waits */
    if (c->use_timeout)
        return velo_future_await_timeout(self, c->f, c->timeout_ms);
    return velo_future_await(self, c->f);

AWAIT_DONE_label:
    c->timed_out = velo_task_timed_out(self) ? 1 : 0;
    c->failed = velo_future_failed(c->f) ? 1 : 0;
    c->err = velo_future_error(c->f);
    c->n = velo_future_get(c->f, c->buf, sizeof(c->buf));
    c->resumed += 1; /* a count, not a flag: a spurious re-dispatch (e.g. a
                        leaked timeout timer) would push this past 1 */
    VELO_TASK_SUCCEED(self);

terminate:
    /* Cancelled while awaiting: the runtime cancelled our future-waiter entry
     * before routing us here, so a later resolve must not wake us. */
    c->terminated = 1;
    if (c->id > 0)
        velo_task_unregister(c->id);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Producer: resolve the future once, then complete */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    int fail;        /* resolve as failure instead of value */
    int brk;         /* abandon via velo_promise_break instead */
    int err;         /* error code when failing */
    int kill_id;     /* if > 0, terminate this task before resolving */
    const char *val; /* value when fulfilling */
} producer_t;

static velo_task_status_t
producer_run(velo_task_header_t *self)
{
    producer_t *p = VELO_CONTAINER_OF(self, producer_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    if (p->kill_id > 0)
        velo_task_signal(p->kill_id, VELO_TASK_SIGNAL_TERMINATE);
    if (p->brk)
        velo_promise_break(p->f);
    else if (p->fail)
        velo_promise_fail(p->f, p->err);
    else
        velo_promise_fulfill(p->f, p->val, strlen(p->val) + 1);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness */
/* ========================================================================== */

static velo_scheduler_t *g_sched;
static velo_engine_t *g_engine;
static velo_mutex_t *g_mutex;
static velo_cond_t *g_cond;

static void
engine_begin(void)
{
    g_sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(g_sched);
    g_mutex = velo_mutex_create();
    g_cond = velo_cond_create();
    velo_scheduler_set_sync(g_sched, g_mutex, g_cond);
    velo_worker_attach(g_sched);
    g_engine = velo_engine_create(g_sched, 1, 0);
    TEST_ASSERT_NOT_NULL(g_engine);
}

static void
engine_queue(velo_task_header_t *task, velo_task_run_fn_t run)
{
    velo_task_header_init(task, 30, run);
    task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, task);
}

static void
engine_finish(void)
{
    velo_engine_run(g_engine);
    velo_engine_destroy(g_engine);
    velo_scheduler_destroy(g_sched);
    velo_mutex_destroy(g_mutex);
    velo_cond_destroy(g_cond);
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

/* Consumer queued first parks on the future; the producer fulfills it and the
 * consumer wakes with the value. */
void
test_await_then_fulfill_delivers_value(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);

    consumer_t *c = calloc(1, sizeof(*c));
    producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->val = "hello";

    engine_queue(&c->header, consumer_run); /* parks first */
    engine_queue(&p->header, producer_run); /* then fulfills */
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(0, c->failed);
    TEST_ASSERT_EQUAL_size_t(6, c->n); /* "hello" + NUL */
    TEST_ASSERT_EQUAL_STRING("hello", c->buf);

    velo_future_release(f);
    free(c);
    free(p);
}

/* A failed promise propagates its error code to the awaiter. */
void
test_fulfill_failure_propagates(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *c = calloc(1, sizeof(*c));
    producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->fail = 1;
    p->err = VELO_ERROR_TASK_NOT_FOUND;

    engine_queue(&c->header, consumer_run);
    engine_queue(&p->header, producer_run);
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(1, c->failed);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_NOT_FOUND, c->err);
    TEST_ASSERT_EQUAL_size_t(0, c->n);

    velo_future_release(f);
    free(c);
    free(p);
}

/* Two consumers awaiting one future both wake on a single fulfill. */
void
test_multi_waiter_all_receive(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *a = calloc(1, sizeof(*a));
    consumer_t *b = calloc(1, sizeof(*b));
    producer_t *p = calloc(1, sizeof(*p));
    a->f = f;
    b->f = f;
    p->f = f;
    p->val = "x";

    engine_queue(&a->header, consumer_run); /* both park */
    engine_queue(&b->header, consumer_run);
    engine_queue(&p->header, producer_run); /* one fulfill wakes both */
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, a->resumed);
    TEST_ASSERT_EQUAL_INT(1, b->resumed);
    TEST_ASSERT_EQUAL_STRING("x", a->buf);
    TEST_ASSERT_EQUAL_STRING("x", b->buf);

    velo_future_release(f);
    free(a);
    free(b);
    free(p);
}

/* Producer queued first resolves the future before the consumer ever awaits;
 * awaiting an already-resolved future still delivers the value. */
void
test_await_already_resolved(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *c = calloc(1, sizeof(*c));
    producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->val = "ready";

    engine_queue(&p->header, producer_run); /* fulfills first */
    engine_queue(&c->header, consumer_run); /* awaits resolved future */
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(0, c->failed);
    TEST_ASSERT_EQUAL_STRING("ready", c->buf);

    velo_future_release(f);
    free(c);
    free(p);
}

/* Abandoning a future (velo_promise_break) wakes a parked awaiter with the
 * broken-promise error rather than leaving it hung. */
void
test_break_wakes_awaiter(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *c = calloc(1, sizeof(*c));
    producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->brk = 1;

    engine_queue(&c->header, consumer_run); /* parks */
    engine_queue(&p->header, producer_run); /* breaks the promise */
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(1, c->failed);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FUTURE_BROKEN, c->err);

    velo_future_release(f);
    free(c);
    free(p);
}

/* Terminating a task while it awaits a future cancels its waiter entry; a
 * subsequent resolve must NOT wake it (no spurious wake / use-after-free). The
 * load-bearing termination-cleanup invariant, driven through the real signal
 * path. */
void
test_terminate_while_awaiting_no_spurious_wake(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *c = calloc(1, sizeof(*c));
    producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->val = "late";

    /* Register the awaiter so the producer can signal it by id (init first, as
     * velo_task_register expects an initialised header). */
    velo_task_header_init(&c->header, 30, consumer_run);
    c->id = velo_task_register(&c->header);
    TEST_ASSERT_TRUE(c->id > 0);
    c->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &c->header); /* awaits, then parks */

    p->kill_id = c->id; /* terminate the awaiter, then fulfill */
    engine_queue(&p->header, producer_run);
    engine_finish();

    /* The awaiter ran its terminate path and was never woken by the fulfill. */
    TEST_ASSERT_EQUAL_INT(1, c->terminated);
    TEST_ASSERT_EQUAL_INT(0, c->resumed);

    velo_future_release(f);
    free(c);
    free(p);
}

/* A timed await whose future is never resolved wakes on the deadline: the timer
 * keeps the engine alive, fires, and the consumer resumes timed_out (the future
 * still pending). */
void
test_await_timeout_fires_when_unresolved(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *c = calloc(1, sizeof(*c));
    c->f = f;
    c->use_timeout = 1;
    c->timeout_ms = 30;

    engine_queue(&c->header, consumer_run); /* parks; no producer ever runs */
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(1, c->timed_out);
    TEST_ASSERT_EQUAL_INT(0, c->failed); /* still pending, not failed */
    TEST_ASSERT_EQUAL_size_t(0, c->n);

    velo_future_release(f);
    free(c);
}

/* When the value arrives before the deadline, the resolve wins and cancels the
 * timer: the consumer wakes with the value and is not timed out. */
void
test_await_timeout_value_arrives_first(void)
{
    engine_begin();
    velo_future_t *f = velo_future_create();

    consumer_t *c = calloc(1, sizeof(*c));
    producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    c->use_timeout = 1;
    c->timeout_ms = 1000; /* generous; the fulfill happens immediately */
    p->f = f;
    p->val = "ok";

    engine_queue(&c->header, consumer_run);
    engine_queue(&p->header, producer_run);
    engine_finish();

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(0, c->timed_out); /* value won; timer cancelled */
    TEST_ASSERT_EQUAL_INT(0, c->failed);
    TEST_ASSERT_EQUAL_STRING("ok", c->buf);

    velo_future_release(f);
    free(c);
    free(p);
}

/* ========================================================================== */
/* Cross-scheduler resolution (P2): a real two-core engine cluster on OS threads
 */
/* ========================================================================== */

/* Producer pinned to a different core than the awaiter: yield until the awaiter
 * has parked (so we exercise the cross-core wake, not the already-resolved fast
 * path), settle briefly so the park is fully registered, then resolve. The
 * resolve runs on this core's scheduler and routes the wake to the awaiter's
 * home core. */
typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    atomic_int *parked; /* the awaiter's park flag (shared) */
    int fail;           /* resolve as failure instead of value */
    int race;           /* resolve immediately, racing the awaiter's park */
    int err;
    const char *val;
} xc_producer_t;

static velo_task_status_t
xc_producer_run(velo_task_header_t *self)
{
    xc_producer_t *p = VELO_CONTAINER_OF(self, xc_producer_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (!p->race) {
        if (!atomic_load(p->parked))
            VELO_TASK_YIELD(self); /* re-poll parked next slice (YIELD label) */
        /* The awaiter is parked on its home core's future-waiter registry; let
         * the registration fully settle, then resolve from this other core. */
        velo_thread_sleep_ns(2000000); /* 2 ms */
    }
    /* race mode: resolve on the very first slice so the result can land inside
     * the awaiter's park (the future_park recheck window) on the other core —
     * exercises the timeout-timer + cross-scheduler unwind path. */
    if (p->fail)
        velo_promise_fail(p->f, p->err);
    else
        velo_promise_fulfill(p->f, p->val, strlen(p->val) + 1);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

#define XC_CORES 2

typedef struct {
    velo_engine_t *engine;
    velo_scheduler_t *sched;
} xc_core_t;

static void *
xc_thread_entry(void *arg)
{
    xc_core_t *w = (xc_core_t *)arg;
    /* Bind THIS OS thread to its scheduler: velo_worker_attach sets the
     * thread-local scheduler id that velo_future_await / velo_promise_* read to
     * route the wake. Without it both engine threads would default to id 0 and
     * the producer would take the same-home inline path instead of the
     * cross-scheduler route under test. */
    velo_worker_attach(w->sched);
    velo_engine_run(w->engine);
    return NULL;
}

/* Drive an awaiter on core 0 and a producer on core 1 until the value (or
 * failure) is delivered cross-core, then tear the cluster down. The consumer
 * and producer are pre-seeded onto distinct cores; with one task per core
 * neither is work-stealable, so each stays on its home scheduler. */
static void
run_cross_scheduler(consumer_t *c, xc_producer_t *p, atomic_int *parked)
{
    velo_scheduler_t *topo[XC_CORES];
    xc_core_t cores[XC_CORES];
    velo_thread_t threads[XC_CORES];
    velo_mutex_t *mtx = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();

    for (int i = 0; i < XC_CORES; i++) {
        topo[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topo[i]);
        velo_scheduler_set_sync(topo[i], mtx, cond);
        /* Register the scheduler in g_velo_schedulers[] now (so cross-core
         * lookups resolve); each engine thread re-attaches to set its own
         * thread-local id in xc_thread_entry. */
        velo_worker_attach(topo[i]);
    }
    for (int i = 0; i < XC_CORES; i++) {
        cores[i].engine = velo_engine_create(topo[i], XC_CORES, (uint32_t)i);
        cores[i].sched = topo[i];
        TEST_ASSERT_NOT_NULL(cores[i].engine);
    }

    /* Awaiter -> core 0 (its home); producer -> core 1. */
    c->parked = parked;
    velo_task_header_init(&c->header, 30, consumer_run);
    c->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[0], &c->header);

    p->parked = parked;
    velo_task_header_init(&p->header, 30, xc_producer_run);
    p->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[1], &p->header);

    for (int i = 0; i < XC_CORES; i++)
        velo_thread_spawn(&threads[i], xc_thread_entry, &cores[i]);

    /* Both tasks run to completion well within this window. */
    velo_thread_sleep_ns(1000000000ULL);
    for (int i = 0; i < XC_CORES; i++)
        velo_engine_request_shutdown(cores[i].engine);
    for (int i = 0; i < XC_CORES; i++)
        velo_thread_join(&threads[i]);

    for (int i = 0; i < XC_CORES; i++) {
        velo_engine_destroy(cores[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_mutex_destroy(mtx);
    velo_cond_destroy(cond);
}

/* The awaiter parks on core 0; the producer fulfills from core 1; the wake is
 * routed home and the awaiter resumes with the value. */
void
test_cross_scheduler_fulfill_wakes_awaiter(void)
{
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    atomic_int parked = 0;

    consumer_t *c = calloc(1, sizeof(*c));
    xc_producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->val = "xcore";

    run_cross_scheduler(c, p, &parked);

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(0, c->failed);
    TEST_ASSERT_EQUAL_STRING("xcore", c->buf);

    velo_future_release(f);
    free(c);
    free(p);
}

/* A failure resolved on another core propagates its error code to the awaiter.
 */
void
test_cross_scheduler_fail_propagates(void)
{
    velo_future_t *f = velo_future_create();
    atomic_int parked = 0;

    consumer_t *c = calloc(1, sizeof(*c));
    xc_producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    p->f = f;
    p->fail = 1;
    p->err = VELO_ERROR_TASK_NOT_FOUND;

    run_cross_scheduler(c, p, &parked);

    TEST_ASSERT_EQUAL_INT(1, c->resumed);
    TEST_ASSERT_EQUAL_INT(1, c->failed);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_NOT_FOUND, c->err);

    velo_future_release(f);
    free(c);
    free(p);
}

/* A timed await whose value is resolved cross-core while the awaiter is still
 * parking (the future_park recheck window): the value must be delivered exactly
 * once and not time out, and the armed timeout timer must be cancelled on the
 * recheck-unwind path so it cannot later re-dispatch the completed task. A
 * leaked timer would surface as resumed > 1 or timed_out == 1. */
void
test_cross_scheduler_timeout_race_no_leaked_timer(void)
{
    velo_future_t *f = velo_future_create();
    atomic_int parked = 0;

    consumer_t *c = calloc(1, sizeof(*c));
    xc_producer_t *p = calloc(1, sizeof(*p));
    c->f = f;
    c->use_timeout = 1;
    c->timeout_ms = 200; /* value wins; a leaked timer would fire well within
                            the 1 s run window */
    p->f = f;
    p->race = 1; /* resolve immediately, racing the park */
    p->val = "raced";

    run_cross_scheduler(c, p, &parked);

    TEST_ASSERT_EQUAL_INT(1, c->resumed);   /* delivered exactly once */
    TEST_ASSERT_EQUAL_INT(0, c->timed_out); /* value won, no spurious timeout */
    TEST_ASSERT_EQUAL_INT(0, c->failed);
    TEST_ASSERT_EQUAL_STRING("raced", c->buf);

    velo_future_release(f);
    free(c);
    free(p);
}

/* ========================================================================== */
/* Lost-wake stress: a resolve from a plain thread racing the home's descent  */
/* into its deep cond wait                                                    */
/* ========================================================================== */

/* The home engine sets cond_parked before its last predicate check and a
 * remote resolve broadcasts only when it reads it set (future.c
 * future_wake_remote). Each round the producer resolves after a random 0-160
 * us, so the resolve lands before, during and after the home's backoff (the
 * yields, the naps, the cond wait); a lost wake leaves the awaiter parked
 * and the round never completes. */
#define LW_ROUNDS 20000u

typedef struct {
    velo_task_header_t header;
    _Atomic(velo_future_t *) slot; /* the round's future, for the producer */
    _Atomic uint32_t done;         /* rounds the awaiter has resumed from */
} lw_awaiter_t;

static velo_task_status_t
lw_awaiter_run(velo_task_header_t *self)
{
    lw_awaiter_t *a = VELO_CONTAINER_OF(self, lw_awaiter_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, AWAIT_START, AWAIT_DONE);

AWAIT_START_label:
    if (atomic_load(&a->done) == LW_ROUNDS) {
        VELO_TASK_SUCCEED(self);
    }
    {
        velo_future_t *f = velo_future_create();
        if (f == NULL) {
            VELO_TASK_SUCCEED(self);
        }
        velo_future_acquire(f); /* the producer's reference */
        atomic_store(&a->slot, f);
        self->user_state = AWAIT_DONE;
        return velo_future_await(self, f);
    }

AWAIT_DONE_label:
    velo_future_release(atomic_exchange(&a->slot, NULL));
    atomic_fetch_add(&a->done, 1);
    goto AWAIT_START_label;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    lw_awaiter_t *a;
    _Atomic int stop;
} lw_producer_t;

static void *
lw_producer_main(void *arg)
{
    lw_producer_t *p = arg;
    uint64_t rng = 0x9e3779b97f4a7c15ull;
    uint32_t round = 0;
    while (!atomic_load(&p->stop) && round < LW_ROUNDS) {
        velo_future_t *f = atomic_load(&p->a->slot);
        if (f == NULL || atomic_load(&p->a->done) != round) {
            velo_thread_yield();
            continue;
        }
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint64_t delay = rng % 160000u;
        if (delay > 1000u) {
            velo_thread_sleep_ns(delay);
        }
        velo_promise_fulfill(f, &round, sizeof round);
        velo_future_release(f);
        while (!atomic_load(&p->stop) && atomic_load(&p->a->done) == round) {
            velo_thread_yield();
        }
        round++;
    }
    return NULL;
}

void
test_cross_scheduler_resolve_racing_deep_sleep_never_loses_a_wake(void)
{
    velo_scheduler_t *topo[XC_CORES];
    xc_core_t cores[XC_CORES];
    velo_thread_t threads[XC_CORES];
    velo_mutex_t *mtx = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    for (int i = 0; i < XC_CORES; i++) {
        topo[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topo[i]);
        velo_scheduler_set_sync(topo[i], mtx, cond);
        velo_worker_attach(topo[i]);
    }
    for (int i = 0; i < XC_CORES; i++) {
        cores[i].engine = velo_engine_create(topo[i], XC_CORES, (uint32_t)i);
        cores[i].sched = topo[i];
        TEST_ASSERT_NOT_NULL(cores[i].engine);
    }
    lw_awaiter_t *a = calloc(1, sizeof *a);
    TEST_ASSERT_NOT_NULL(a);
    velo_task_header_init(&a->header, 30, lw_awaiter_run);
    a->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(topo[0], &a->header);
    for (int i = 0; i < XC_CORES; i++) {
        velo_thread_spawn(&threads[i], xc_thread_entry, &cores[i]);
    }
    lw_producer_t p = {.a = a};
    velo_thread_t producer;
    velo_thread_spawn(&producer, lw_producer_main, &p);

    /* A lost wake stalls the count for good; a loaded box only slows it.
     * The hang guard is 60 s with no round completed. */
    uint32_t seen = 0;
    uint64_t still_ns = 0;
    while (atomic_load(&a->done) < LW_ROUNDS && still_ns < 60000000000ull) {
        velo_thread_sleep_ns(1000000ull);
        uint32_t now = atomic_load(&a->done);
        still_ns = now == seen ? still_ns + 1000000ull : 0;
        seen = now;
    }
    uint32_t done = atomic_load(&a->done);
    atomic_store(&p.stop, 1);
    velo_thread_join(&producer);
    velo_future_t *left = atomic_exchange(&a->slot, NULL);
    if (left != NULL && done < LW_ROUNDS) {
        /* Unpark if the producer never resolved; a parked awaiter is
         * released by teardown. */
        velo_promise_fulfill(left, &done, sizeof done);
        velo_future_release(left);
    }
    velo_thread_sleep_ns(20000000ull);
    for (int i = 0; i < XC_CORES; i++) {
        velo_engine_request_shutdown(cores[i].engine);
    }
    for (int i = 0; i < XC_CORES; i++) {
        velo_thread_join(&threads[i]);
    }
    for (int i = 0; i < XC_CORES; i++) {
        velo_engine_destroy(cores[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_mutex_destroy(mtx);
    velo_cond_destroy(cond);
    free(a);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(LW_ROUNDS, done,
                                     "a remote resolve lost its wake");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_await_then_fulfill_delivers_value);
    RUN_TEST(test_fulfill_failure_propagates);
    RUN_TEST(test_multi_waiter_all_receive);
    RUN_TEST(test_await_already_resolved);
    RUN_TEST(test_break_wakes_awaiter);
    RUN_TEST(test_terminate_while_awaiting_no_spurious_wake);
    RUN_TEST(test_await_timeout_fires_when_unresolved);
    RUN_TEST(test_await_timeout_value_arrives_first);
    RUN_TEST(test_cross_scheduler_fulfill_wakes_awaiter);
    RUN_TEST(test_cross_scheduler_fail_propagates);
    RUN_TEST(test_cross_scheduler_timeout_race_no_leaked_timer);
    RUN_TEST(test_cross_scheduler_resolve_racing_deep_sleep_never_loses_a_wake);
    return UNITY_END();
}
