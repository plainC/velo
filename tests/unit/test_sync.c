/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_sync.c
 * @brief Unit tests for the platform-abstracted mutex and condition variable.
 *
 * Single-threaded tests cover create/destroy lifecycle and NULL-safety.
 * Multi-threaded tests verify that signal and broadcast actually wake
 * blocked threads by using a shared flag and an OS-thread worker.
 */

#include <stdatomic.h>

#include "velo/core/sync.c"
#include "velo/core/thread.h"

#include "unity.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* ========================================================================== */
/* MUTEX — lifecycle                                                          */
/* ========================================================================== */

void
test_mutex_create_returns_non_null(void)
{
    velo_mutex_t *m = velo_mutex_create();
    TEST_ASSERT_NOT_NULL(m);
    velo_mutex_destroy(m);
}

void
test_mutex_destroy_null_is_safe(void)
{
    velo_mutex_destroy(NULL); /* must not crash */
}

void
test_mutex_unlock_null_is_safe(void)
{
    velo_mutex_unlock(NULL); /* must not crash */
}

void
test_mutex_lock_unlock_single_thread(void)
{
    velo_mutex_t *m = velo_mutex_create();
    TEST_ASSERT_NOT_NULL(m);
    velo_mutex_lock(m);
    velo_mutex_unlock(m);
    velo_mutex_destroy(m);
}

/* ========================================================================== */
/* MUTEX — exclusion (two threads)                                           */
/* ========================================================================== */

typedef struct {
    velo_mutex_t *mutex;
    atomic_int counter;
    int iterations;
} mutex_race_ctx_t;

static void *
mutex_increment_worker(void *arg)
{
    mutex_race_ctx_t *ctx = arg;
    for (int i = 0; i < ctx->iterations; i++) {
        velo_mutex_lock(ctx->mutex);
        int v = atomic_load(&ctx->counter);
        atomic_store(&ctx->counter, v + 1);
        velo_mutex_unlock(ctx->mutex);
    }
    return NULL;
}

void
test_mutex_protects_shared_counter(void)
{
    const int ITERS = 10000;
    mutex_race_ctx_t ctx = {
        .mutex = velo_mutex_create(),
        .counter = 0,
        .iterations = ITERS,
    };
    TEST_ASSERT_NOT_NULL(ctx.mutex);

    velo_thread_t t1, t2;
    velo_thread_spawn(&t1, mutex_increment_worker, &ctx);
    velo_thread_spawn(&t2, mutex_increment_worker, &ctx);
    velo_thread_join(&t1);
    velo_thread_join(&t2);

    TEST_ASSERT_EQUAL_INT(ITERS * 2, atomic_load(&ctx.counter));
    velo_mutex_destroy(ctx.mutex);
}

/* ========================================================================== */
/* COND — lifecycle                                                          */
/* ========================================================================== */

void
test_cond_create_returns_non_null(void)
{
    velo_cond_t *c = velo_cond_create();
    TEST_ASSERT_NOT_NULL(c);
    velo_cond_destroy(c);
}

void
test_cond_destroy_null_is_safe(void)
{
    velo_cond_destroy(NULL);
}

void
test_cond_signal_null_is_safe(void)
{
    velo_cond_signal(NULL);
}

void
test_cond_broadcast_null_is_safe(void)
{
    velo_cond_broadcast(NULL);
}

void
test_cond_wait_null_args_are_safe(void)
{
    velo_cond_t *c = velo_cond_create();
    velo_mutex_t *m = velo_mutex_create();
    velo_cond_wait(NULL, m);
    velo_cond_wait(c, NULL);
    velo_cond_wait(NULL, NULL);
    velo_cond_destroy(c);
    velo_mutex_destroy(m);
}

/* ========================================================================== */
/* COND — signal wakes a waiting thread                                      */
/* ========================================================================== */

typedef struct {
    velo_mutex_t *mutex;
    velo_cond_t *cond;
    atomic_int flag;
} cond_ctx_t;

static void *
cond_waiter(void *arg)
{
    cond_ctx_t *ctx = arg;
    velo_mutex_lock(ctx->mutex);
    while (atomic_load(&ctx->flag) == 0)
        velo_cond_wait(ctx->cond, ctx->mutex);
    velo_mutex_unlock(ctx->mutex);
    return NULL;
}

void
test_cond_signal_wakes_waiting_thread(void)
{
    cond_ctx_t ctx = {
        .mutex = velo_mutex_create(),
        .cond = velo_cond_create(),
        .flag = 0,
    };

    velo_thread_t waiter;
    velo_thread_spawn(&waiter, cond_waiter, &ctx);

    /* Give waiter time to enter velo_cond_wait */
    velo_thread_sleep_ns(5000000);

    velo_mutex_lock(ctx.mutex);
    atomic_store(&ctx.flag, 1);
    velo_cond_signal(ctx.cond);
    velo_mutex_unlock(ctx.mutex);

    velo_thread_join(&waiter);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&ctx.flag));

    velo_cond_destroy(ctx.cond);
    velo_mutex_destroy(ctx.mutex);
}

/* ========================================================================== */
/* COND — broadcast wakes all waiting threads                                */
/* ========================================================================== */

#define BROADCAST_THREADS 4

typedef struct {
    velo_mutex_t *mutex;
    velo_cond_t *cond;
    atomic_int flag;
    atomic_int woken;
} broadcast_ctx_t;

static void *
broadcast_waiter(void *arg)
{
    broadcast_ctx_t *ctx = arg;
    velo_mutex_lock(ctx->mutex);
    while (atomic_load(&ctx->flag) == 0)
        velo_cond_wait(ctx->cond, ctx->mutex);
    atomic_fetch_add(&ctx->woken, 1);
    velo_mutex_unlock(ctx->mutex);
    return NULL;
}

void
test_cond_broadcast_wakes_all_threads(void)
{
    broadcast_ctx_t ctx = {
        .mutex = velo_mutex_create(),
        .cond = velo_cond_create(),
        .flag = 0,
        .woken = 0,
    };

    velo_thread_t waiters[BROADCAST_THREADS];
    for (int i = 0; i < BROADCAST_THREADS; i++)
        velo_thread_spawn(&waiters[i], broadcast_waiter, &ctx);

    velo_thread_sleep_ns(5000000);

    velo_mutex_lock(ctx.mutex);
    atomic_store(&ctx.flag, 1);
    velo_cond_broadcast(ctx.cond);
    velo_mutex_unlock(ctx.mutex);

    for (int i = 0; i < BROADCAST_THREADS; i++)
        velo_thread_join(&waiters[i]);

    TEST_ASSERT_EQUAL_INT(BROADCAST_THREADS, atomic_load(&ctx.woken));

    velo_cond_destroy(ctx.cond);
    velo_mutex_destroy(ctx.mutex);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_mutex_create_returns_non_null);
    RUN_TEST(test_mutex_destroy_null_is_safe);
    RUN_TEST(test_mutex_unlock_null_is_safe);
    RUN_TEST(test_mutex_lock_unlock_single_thread);
    RUN_TEST(test_mutex_protects_shared_counter);

    RUN_TEST(test_cond_create_returns_non_null);
    RUN_TEST(test_cond_destroy_null_is_safe);
    RUN_TEST(test_cond_signal_null_is_safe);
    RUN_TEST(test_cond_broadcast_null_is_safe);
    RUN_TEST(test_cond_wait_null_args_are_safe);
    RUN_TEST(test_cond_signal_wakes_waiting_thread);
    RUN_TEST(test_cond_broadcast_wakes_all_threads);

    return UNITY_END();
}
