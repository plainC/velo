/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_spin_lock.c
 * @brief VELO_LOCK under many waiters.
 *
 * Many threads (64; 16 in a TSan build) take one VELO_LOCK in a
 * tight loop, each holding it across a short critical section: every
 * increment must land, and the run must finish in bounded time. A bare
 * test-and-set spin (no pause, no yield, no sleep) lets the waiters starve
 * the holder. Under TSan, unpinned on the 32-thread box at load ~20, a
 * bare-spin waiter's 16-thread run timed out at 150 s; pinned to 4 CPUs it
 * finished at once, so the teeth need the threads spread over many cores
 * (and a busy box). tools/tsan_cores.sh runs this under TSan, unpinned.
 */

#include <stdatomic.h>
#include <stdint.h>

#include "velo/core/internal.h"
#include "velo/core/thread.h"

#include "test_helpers.h" /* velo_get_monotonic_time */
#include "unity.h"

/* Under TSan a smaller crowd: every atomic there goes through TSan's own
 * per-address synchronization, and 64 threads on one flag stall in it on a
 * loaded box whatever the lock does. GCC says TSan with __SANITIZE_THREAD__,
 * clang with __has_feature(thread_sanitizer). */
#if defined(__SANITIZE_THREAD__)
#define SPIN_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SPIN_UNDER_TSAN 1
#endif
#endif
#ifndef SPIN_THREADS
#if defined(SPIN_UNDER_TSAN)
#define SPIN_THREADS 16
#else
#define SPIN_THREADS 64
#endif
#endif
#ifndef SPIN_ROUNDS
#if defined(SPIN_UNDER_TSAN)
#define SPIN_ROUNDS 500
#else
#define SPIN_ROUNDS 2000
#endif
#endif
enum { THREADS = SPIN_THREADS, ROUNDS = SPIN_ROUNDS };

static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static uint64_t g_count; /* guarded by g_lock */
static atomic_int g_started;

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void *
contender(void *arg)
{
    (void)arg;
    atomic_fetch_add(&g_started, 1);
    while (atomic_load(&g_started) < THREADS) {
        velo_thread_yield();
    }
    for (unsigned i = 0; i < ROUNDS; i++) {
        VELO_LOCK(&g_lock);
        uint64_t c = g_count;
        for (unsigned k = 0; k < 8; k++) {
            velo_thread_spin_pause();
        }
        g_count = c + 1;
        VELO_UNLOCK(&g_lock);
    }
    return NULL;
}

static void
test_every_increment_lands_under_many_waiters(void)
{
    velo_thread_t th[THREADS];
    double t0 = velo_get_monotonic_time();
    for (unsigned i = 0; i < THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&th[i], contender, NULL));
    }
    for (unsigned i = 0; i < THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    TEST_ASSERT_EQUAL_UINT64((uint64_t)THREADS * ROUNDS, g_count);
    /* Generous: the point is bounded, not fast (a TSan run on a busy box). */
    TEST_ASSERT_LESS_THAN_UINT(240u,
                               (unsigned)(velo_get_monotonic_time() - t0));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_increment_lands_under_many_waiters);
    return UNITY_END();
}
