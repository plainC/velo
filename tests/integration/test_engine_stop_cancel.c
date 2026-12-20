/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_engine_stop_cancel.c
 * @brief Integration test: a STOPPED engine runs every task's cleanup before
 *        teardown (the cancel chain on the stop path, velo_engine_run).
 *
 * One task per place a scheduler holds a task — a timer, the mailbox-parked
 * list, an fd waiter, a future waiter and a ready band — is live when the
 * engine is asked to stop. Each one's `terminate:` must have run by the time
 * velo_engine_run returns, i.e. BEFORE velo_scheduler_destroy, whose
 * finalizers only release a parked task. A cleanup that itself parks is
 * waited for while the shutdown deadline's timer can still wake it, one that
 * keeps progressing is driven to its end, one that never settles is cut at
 * the drain's grace, and an IDLE exit runs no chain (the language drivers'
 * deadlock settle owns that).
 *
 * The engine runs on its own thread; a watchdog fails the process if a
 * stopped engine never returns (a drain that hangs is the regression).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/io.h"
#include "velo/ipc.h"
#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

#define HANG_LIMIT_NS (20ull * 1000 * 1000 * 1000)

typedef enum {
    K_TIMER,
    K_MAILBOX,
    K_IO,
    K_FUTURE,
    K_YIELD,
    K_CLEANUP_PARKS,  /* its cleanup parks until the shutdown deadline */
    K_CLEANUP_YIELDS, /* its cleanup yields CLEANUP_YIELDS times, then ends */
    K_CLEANUP_SPINS,  /* its cleanup yields forever */
    K_CLEANUP_SLEEPS, /* its cleanup sleeps far past any budget */
} kind_t;

#define CLEANUP_YIELDS 5000

typedef struct {
    velo_messaging_task_header_t header;
    kind_t kind;
    int fd;
    velo_future_t *future;
    atomic_int parked;  /* reached its park (polled by the main thread) */
    int terminated;     /* terminate: ran (read after the join) */
    int gave_up;        /* K_CLEANUP_PARKS: the deadline ended its wait */
    int done;           /* the cleanup settled on its own */
    int yields;         /* cleanup yields so far */
    uint64_t deadline;  /* velo_task_unwind_park's budget slot */
    uint64_t t_cleanup; /* when the cleanup started */
    uint64_t t_done;    /* when it settled */
} stopper_t;

VELO_TASK_STATES_3(ST_BODY, ST_CLEAN_WAIT, ST_CLEAN_STEP);

static velo_task_status_t
stopper_run(velo_task_header_t *self)
{
    stopper_t *t = VELO_CONTAINER_OF(self, stopper_t, header.base);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_3(self, ST_BODY, ST_CLEAN_WAIT, ST_CLEAN_STEP);

ST_BODY_label:
    atomic_store(&t->parked, 1);
    switch (t->kind) {
    case K_TIMER:
        return velo_task_sleep_ms(self, 600000);
    case K_IO:
        return velo__io_wait(self, t->fd, VELO_IO_READ);
    case K_FUTURE:
        return velo_future_await(self, t->future);
    case K_YIELD:
        return VELO_TASK_STATUS_YIELD;
    default:
        /* Keeper: the fixture's creation reference. */
        VELO_TASK_BLOCK_RECEIVE(self);
    }

ST_CLEAN_WAIT_label:
    goto clean_wait;
ST_CLEAN_STEP_label:
    goto clean_step;

terminate:
    t->terminated = 1;
    if (t->kind < K_CLEANUP_PARKS) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    VELO_TASK_UNWIND_BEGIN(self);
    t->t_cleanup = velo_clock_now_ns();
    if (t->kind == K_CLEANUP_SLEEPS) {
        self->user_state = ST_CLEAN_STEP;
        return velo_task_sleep_ms(self, 600000);
    }
    if (t->kind != K_CLEANUP_PARKS) {
        goto clean_step;
    }
    self->user_state = ST_CLEAN_WAIT;
clean_wait: {
    /* Waits for a message nobody sends: only the deadline ends it. */
    velo_task_status_t st;
    if (velo_task_unwind_park(self, &t->deadline, &st)) {
        return st;
    }
    t->gave_up = 1;
    t->t_done = velo_clock_now_ns();
    return VELO_TASK_STATUS_SUCCESS;
}
clean_step:
    if (t->kind == K_CLEANUP_SPINS ||
        (t->kind == K_CLEANUP_YIELDS && t->yields < CLEANUP_YIELDS)) {
        t->yields++;
        self->user_state = ST_CLEAN_STEP;
        self->sched_state = VELO_TASK_STATUS_YIELD;
        return VELO_TASK_STATUS_YIELD;
    }
    t->done = 1;
    return VELO_TASK_STATUS_SUCCESS;
}

static atomic_int g_engine_done;

static void *
engine_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    atomic_store(&g_engine_done, 1);
    return NULL;
}

/* Wait for @p cond (an atomic flag) or fail the process past the limit:
 * a hung engine thread cannot be joined. */
static void
wait_flag(atomic_int *flag, const char *what)
{
    uint64_t deadline = velo_clock_host_ns() + HANG_LIMIT_NS;
    while (atomic_load(flag) == 0) {
        if (velo_clock_host_ns() > deadline) {
            fprintf(stderr, "test_engine_stop_cancel: HUNG waiting for %s\n",
                    what);
            exit(1);
        }
        velo_thread_sleep_ns(1000000);
    }
}

/* STOP_PRE: the tasks are TERMINATED and the stop requested before the
 * engine thread starts (a signal landing in the slice that stops). */
typedef enum { STOP_ENGINE, STOP_GLOBAL, STOP_NONE, STOP_PRE } stop_t;

/* Run @p n tasks on one engine thread; once every one has reached its park,
 * stop the engine as @p how says (STOP_NONE: the run ends IDLE on its own),
 * join, and tear down. Tasks are caller-owned and readable afterwards. */
static void
run_and_stop(stopper_t **tasks, int n, stop_t how)
{
    int sv[2] = {-1, -1};
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_future_t *fut = velo_future_create();
    TEST_ASSERT_NOT_NULL(fut);

    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(sched, mutex, cond);
    velo_worker_attach(sched);
    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    for (int i = 0; i < n; i++) {
        velo_messaging_task_header_init(&tasks[i]->header, 30, stopper_run);
        tasks[i]->fd = sv[0];
        tasks[i]->future = fut;
        tasks[i]->header.base.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(sched, &tasks[i]->header.base);
    }
    if (how == STOP_PRE) {
        for (int i = 0; i < n; i++) {
            velo_task_terminate_local(&tasks[i]->header.base);
        }
        velo_engine_request_shutdown(engine);
    }
    velo_worker_unbind(); /* the engine thread runs it */

    atomic_store(&g_engine_done, 0);
    velo_thread_t th;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&th, engine_thread, engine));
    if (how == STOP_ENGINE || how == STOP_GLOBAL) {
        for (int i = 0; i < n; i++) {
            wait_flag(&tasks[i]->parked, "a task to park");
        }
        /* The flag publishes before the park returns; the stop is read
         * between ticks, so the park has landed by then either way. */
        if (how == STOP_GLOBAL) {
            velo_engine_request_global_shutdown();
        } else {
            velo_engine_request_shutdown(engine);
        }
    }
    wait_flag(&g_engine_done, "the stopped engine to return");
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th));
    if (how == STOP_GLOBAL) {
        velo_engine_clear_global_shutdown();
    }

    velo_worker_attach(sched);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(sched);
    velo_worker_unbind();
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    velo_future_release(fut);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
    for (int i = 0; i < n; i++) {
        velo_task_mailbox_destroy(velo_task_mailbox_of(&tasks[i]->header.base));
    }
}

static stopper_t *
make(kind_t kind)
{
    stopper_t *t = (stopper_t *)calloc(1, sizeof(stopper_t));
    TEST_ASSERT_NOT_NULL(t);
    t->kind = kind;
    return t;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
    velo_engine_set_shutdown_deadline_ms(0);
    velo_clock_set_virtual(false);
}

static void
assert_every_kind_cleaned(stop_t how)
{
    stopper_t *tasks[5];
    const kind_t kinds[5] = {K_TIMER, K_MAILBOX, K_IO, K_FUTURE, K_YIELD};
    for (int i = 0; i < 5; i++) {
        tasks[i] = make(kinds[i]);
    }
    run_and_stop(tasks, 5, how);
    static const char *const names[5] = {"timer park", "mailbox park",
                                         "io park", "future park",
                                         "ready (yielding) task"};
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, tasks[i]->terminated, names[i]);
    }
    for (int i = 0; i < 5; i++) {
        free(tasks[i]);
    }
}

/* velo_engine_request_shutdown: every held task runs terminate: before the
 * engine returns (before teardown's finalizers could release it). */
void
test_engine_stop_runs_every_cleanup(void)
{
    assert_every_kind_cleaned(STOP_ENGINE);
}

/* A lone engine whose only pending work is a long timer notices a stop
 * request within milliseconds, not at the timer's deadline. */
void
test_lone_timer_engine_notices_a_stop_promptly(void)
{
    stopper_t *t = make(K_TIMER);
    stopper_t *tasks[1] = {t};
    uint64_t t0 = velo_clock_now_ns();
    run_and_stop(tasks, 1, STOP_ENGINE);
    uint64_t took = velo_clock_now_ns() - t0;
    TEST_ASSERT_EQUAL_INT(1, t->terminated);
    TEST_ASSERT_TRUE_MESSAGE(took < 500ull * 1000 * 1000,
                             "the stop waited on the timer");
    free(t);
}

void
test_lone_timer_engine_notices_a_global_stop_promptly(void)
{
    stopper_t *t = make(K_TIMER);
    stopper_t *tasks[1] = {t};
    uint64_t t0 = velo_clock_now_ns();
    run_and_stop(tasks, 1, STOP_GLOBAL);
    uint64_t took = velo_clock_now_ns() - t0;
    TEST_ASSERT_EQUAL_INT(1, t->terminated);
    TEST_ASSERT_TRUE_MESSAGE(took < 500ull * 1000 * 1000,
                             "the global stop waited on the timer");
    free(t);
}

/* The process-wide request takes the same path. */
void
test_global_stop_runs_every_cleanup(void)
{
    assert_every_kind_cleaned(STOP_GLOBAL);
}

/* A cleanup that PARKS is waited for while the shutdown deadline's timer can
 * wake it: it reaches its give-up edge inside the run, not at teardown. */
void
test_stop_waits_for_a_bounded_cleanup_park(void)
{
    velo_engine_set_shutdown_deadline_ms(50);
    stopper_t *t = make(K_CLEANUP_PARKS);
    stopper_t *keep = make(K_IO); /* else the run ends IDLE first */
    stopper_t *tasks[2] = {t, keep};
    run_and_stop(tasks, 2, STOP_ENGINE);
    TEST_ASSERT_EQUAL_INT(1, t->terminated);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, t->gave_up,
                                  "the drain must wait out the deadline");
    TEST_ASSERT_TRUE(t->t_done - t->t_cleanup >= 45ull * 1000 * 1000);
    free(t);
    free(keep);
}

/* With no deadline nothing can wake a parked cleanup, so the drain ends and
 * teardown releases it: the stop must still RETURN (no hang). */
void
test_stop_does_not_wait_for_an_unbounded_cleanup_park(void)
{
    stopper_t *t = make(K_CLEANUP_PARKS);
    stopper_t *keep = make(K_IO); /* else the run ends IDLE first */
    stopper_t *tasks[2] = {t, keep};
    run_and_stop(tasks, 2, STOP_ENGINE);
    TEST_ASSERT_EQUAL_INT(1, t->terminated);
    TEST_ASSERT_EQUAL_INT(0, t->gave_up);
    free(t);
    free(keep);
}

/* A cleanup that makes progress across many slices is driven to its end. */
void
test_stop_finishes_a_long_yielding_cleanup(void)
{
    stopper_t *t = make(K_CLEANUP_YIELDS);
    stopper_t *keep = make(K_IO);
    stopper_t *tasks[2] = {t, keep};
    run_and_stop(tasks, 2, STOP_ENGINE);
    TEST_ASSERT_EQUAL_INT(CLEANUP_YIELDS, t->yields);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, t->done,
                                  "a cleanup still progressing was cut off");
    free(t);
    free(keep);
}

/* A cleanup that never settles (yields on, or sleeps far past the budget)
 * delays the stop by the drain's grace, never hangs it. */
void
test_stop_bounds_a_cleanup_that_never_settles(void)
{
    stopper_t *spin = make(K_CLEANUP_SPINS);
    stopper_t *nap = make(K_CLEANUP_SLEEPS);
    stopper_t *keep = make(K_IO);
    stopper_t *tasks[3] = {spin, nap, keep};
    uint64_t t0 = velo_clock_now_ns();
    run_and_stop(tasks, 3, STOP_ENGINE);
    uint64_t took_ms = (velo_clock_now_ns() - t0) / 1000000ull;
    TEST_ASSERT_EQUAL_INT(1, spin->terminated);
    TEST_ASSERT_EQUAL_INT(1, nap->terminated);
    TEST_ASSERT_EQUAL_INT(0, spin->done);
    TEST_ASSERT_EQUAL_INT(0, nap->done);
    TEST_ASSERT_TRUE_MESSAGE(took_ms < 10ull * VELO_CONFIG_STOP_DRAIN_GRACE_MS,
                             "the stop drain outlived its grace");
    free(spin);
    free(nap);
    free(keep);
}

/* Under virtual time the stop drain jumps the clock to a timed cleanup's
 * deadline: a cleanup sleeping 10 minutes finishes at once instead of being
 * given up at the drain's real-time budget. */
void
test_virtual_stop_drain_jumps_a_timed_cleanup(void)
{
    velo_engine_set_shutdown_deadline_ms(2000);
    stopper_t *nap = make(K_CLEANUP_SLEEPS);
    stopper_t *keep = make(K_IO); /* else the run ends IDLE first */
    stopper_t *tasks[2] = {nap, keep};
    velo_clock_set_virtual(true);
    uint64_t t0 = velo_clock_host_ns();
    run_and_stop(tasks, 2, STOP_ENGINE);
    uint64_t took_ms = (velo_clock_host_ns() - t0) / 1000000ull;
    velo_clock_set_virtual(false);
    TEST_ASSERT_EQUAL_INT(1, nap->terminated);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, nap->done,
                                  "the drain gave the cleanup up");
    TEST_ASSERT_TRUE_MESSAGE(took_ms < 1500ull,
                             "the drain waited real time for the cleanup");
    free(nap);
    free(keep);
}

/* A task already TERMINATING when the stop lands is still owed its cleanup:
 * the drain must run it although the sweep signals nothing new. */
void
test_stop_runs_a_cleanup_signalled_before_it(void)
{
    stopper_t *t = make(K_CLEANUP_YIELDS);
    run_and_stop(&t, 1, STOP_PRE);
    TEST_ASSERT_EQUAL_INT(1, t->terminated);
    TEST_ASSERT_EQUAL_INT(1, t->done);
    free(t);
}

/* An IDLE exit (everything parked, no stop request) sends no TERMINATE. */
void
test_idle_exit_runs_no_chain(void)
{
    stopper_t *t = make(K_MAILBOX);
    run_and_stop(&t, 1, STOP_NONE);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&t->parked));
    TEST_ASSERT_EQUAL_INT(0, t->terminated);
    free(t);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_engine_stop_runs_every_cleanup);
    RUN_TEST(test_global_stop_runs_every_cleanup);
    RUN_TEST(test_lone_timer_engine_notices_a_stop_promptly);
    RUN_TEST(test_lone_timer_engine_notices_a_global_stop_promptly);
    RUN_TEST(test_stop_waits_for_a_bounded_cleanup_park);
    RUN_TEST(test_stop_does_not_wait_for_an_unbounded_cleanup_park);
    RUN_TEST(test_stop_finishes_a_long_yielding_cleanup);
    RUN_TEST(test_stop_bounds_a_cleanup_that_never_settles);
    RUN_TEST(test_stop_runs_a_cleanup_signalled_before_it);
    RUN_TEST(test_virtual_stop_drain_jumps_a_timed_cleanup);
    RUN_TEST(test_idle_exit_runs_no_chain);
    return UNITY_END();
}
