/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_qsbr_limbo.c
 * @brief Bounded limbo under expensive frees: the reclaim-convoy pin (#1019).
 *
 * T threads are each a QSBR participant with their own domain. A shared slot
 * table stands in for a trie: a commit exchanges a fresh object into a random
 * slot and retires the displaced one, so most frees are of objects another
 * thread allocated. Each slice runs C commits of K slots, reports quiescence,
 * then reclaims once. With an unbounded reclaim, a participant freeing a long
 * eligible prefix stalls every other grace period and the limbo runs away;
 * with a bounded one it stays small. The shapes are the gitea #68 limbo
 * probe's glibc row and its 200 ns-per-free row (gitea #1019).
 *
 * The verdicts count objects, never time or a limbo size. A participant the
 * OS preempts while online stalls every grace period, so on a loaded box the
 * limbo of a correct reclaim also grows past any fixed line until that
 * participant runs again: a peak is printed, not judged. The convoy itself
 * is a reclaim CALL that frees an unbounded prefix, so each row checks the
 * most objects one call freed against the bound; and once the retiring
 * stops, the participants, still quiescing, must drain the whole limbo.
 * In the quiescing rows that bound is the call's own `max` (the API
 * contract); the cap between their batches is pinned in test_qsbr.c.
 *
 * The plain rows use only the reclaim API that predates the fix, so a
 * teeth-check that reverts qsbr.c/qsbr.h still compiles them (and they run
 * away); the quiescing rows compile only against the fixed header.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/macros.h"
#include "velo/qsbr.h"

#include "test_helpers.h"
#include "unity.h"

#define LIMBO_THREADS 8
#define LIMBO_SLOTS 100000u
#define LIMBO_K 40
#define LIMBO_C 16
#define LIMBO_OBJ 32
#define LIMBO_SECONDS 1.0
/* A guard for the box, not a verdict: past this total the retiring stops
 * early (the checks still run on what was seen). */
#define LIMBO_GUARD 4000000u
/* The most objects one reclaim call may free: the plain call's bound, and
 * the quiescing rows' `max` (the stock header has no batch constant). */
#if defined(VELO_QSBR_RECLAIM_BATCH)
#define LIMBO_BATCH VELO_QSBR_RECLAIM_BATCH
#else
#define LIMBO_BATCH 2048u
#endif
#define LIMBO_QUIESCENT_MAX ((size_t)4 * LIMBO_BATCH)

typedef enum {
    RECLAIM_PLAIN,
    RECLAIM_QUIESCENT,
} reclaim_mode_t;

static _Atomic(void *) *g_slots;
static atomic_int g_stop;
static _Atomic size_t g_limbo[LIMBO_THREADS];
/* The most objects one reclaim call freed, per participant. */
static size_t g_max_call[LIMBO_THREADS];
/* Each participant's limbo after its drain. */
static size_t g_left[LIMBO_THREADS];
/* Frees on this thread, counted by the free function. */
static VELO_THREAD_LOCAL size_t tl_freed;
static velo_qsbr_domain_t *g_domains[LIMBO_THREADS];
static long g_spin_ns;
static reclaim_mode_t g_mode;

static void
limbo_free(void *ptr)
{
    if (g_spin_ns > 0) {
        double end = velo_get_monotonic_time() + (double)g_spin_ns * 1e-9;
        while (velo_get_monotonic_time() < end) {
        }
    }
    free(ptr);
    tl_freed++;
}

static uint64_t
xorshift(uint64_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

/* One reclaim call; records how many objects it actually freed. */
static void
limbo_reclaim(velo_qsbr_domain_t *d, unsigned id)
{
    size_t before = tl_freed;
#if defined(VELO_QSBR_RECLAIM_BATCH)
    if (g_mode == RECLAIM_QUIESCENT) {
        (void)velo_qsbr_reclaim_quiescent(d, id, LIMBO_QUIESCENT_MAX);
    } else {
        (void)velo_qsbr_reclaim(d);
    }
#else
    (void)velo_qsbr_reclaim(d);
#endif
    size_t freed = tl_freed - before;
    if (freed > g_max_call[id]) {
        g_max_call[id] = freed;
    }
}

static void *
limbo_worker(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    velo_qsbr_domain_t *d = g_domains[id];
    uint64_t s = 0x9e3779b97f4a7c15ull * (id + 1);
    velo_qsbr_online(id);
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        for (int c = 0; c < LIMBO_C; c++) {
            for (int k = 0; k < LIMBO_K; k++) {
                void *n = malloc(LIMBO_OBJ);
                memset(n, 1, LIMBO_OBJ);
                void *old =
                    atomic_exchange(&g_slots[xorshift(&s) % LIMBO_SLOTS], n);
                if (velo_qsbr_retire(d, old, limbo_free) != 0) {
                    limbo_free(old); /* allocation failure: not this pin */
                }
            }
        }
        velo_qsbr_quiescent(id);
        limbo_reclaim(d, id);
        atomic_store_explicit(&g_limbo[id], velo_qsbr_pending(d),
                              memory_order_relaxed);
    }
    /* The drain: no more retires, keep quiescing and reclaiming. A
     * participant that has drained goes offline, so it never holds back
     * another's grace period; a reclaim that stops freeing hangs here, and
     * the ctest timeout is the guard. */
    while (velo_qsbr_pending(d) > 0) {
        velo_qsbr_quiescent(id);
        limbo_reclaim(d, id);
        velo_thread_yield();
    }
    g_left[id] = velo_qsbr_pending(d);
    velo_qsbr_offline(id);
    return NULL;
}

/* Runs the shape, then checks that no reclaim call freed more than
 * @p call_bound objects and that every participant drained its limbo. */
static void
limbo_run(long spin_ns, reclaim_mode_t mode, size_t call_bound)
{
    g_spin_ns = spin_ns;
    g_mode = mode;
    atomic_store(&g_stop, 0);
    g_slots = calloc(LIMBO_SLOTS, sizeof(*g_slots));
    TEST_ASSERT_NOT_NULL(g_slots);
    for (size_t i = 0; i < LIMBO_SLOTS; i++) {
        g_slots[i] = malloc(LIMBO_OBJ);
    }
    for (unsigned i = 0; i < LIMBO_THREADS; i++) {
        atomic_store(&g_limbo[i], 0);
        g_max_call[i] = 0;
        g_left[i] = SIZE_MAX;
        g_domains[i] = velo_qsbr_domain_create();
        TEST_ASSERT_NOT_NULL(g_domains[i]);
    }

    velo_thread_t th[LIMBO_THREADS];
    for (unsigned i = 0; i < LIMBO_THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[i], limbo_worker, (void *)(uintptr_t)i));
    }
    size_t peak = 0;
    double start = velo_get_monotonic_time();
    double end = start + LIMBO_SECONDS;
    while (velo_get_monotonic_time() < end) {
        velo_thread_sleep_ns(5000000);
        size_t total = 0;
        for (unsigned i = 0; i < LIMBO_THREADS; i++) {
            total += atomic_load_explicit(&g_limbo[i], memory_order_relaxed);
        }
        if (total > peak) {
            peak = total;
        }
        if (total > LIMBO_GUARD) {
            break;
        }
    }
    double elapsed = velo_get_monotonic_time() - start;
    atomic_store(&g_stop, 1);
    size_t max_call = 0;
    size_t left = 0;
    for (unsigned i = 0; i < LIMBO_THREADS; i++) {
        velo_thread_join(&th[i]);
        velo_qsbr_domain_destroy(g_domains[i]);
        g_domains[i] = NULL;
        if (g_max_call[i] > max_call) {
            max_call = g_max_call[i];
        }
        left += g_left[i];
    }
    for (size_t i = 0; i < LIMBO_SLOTS; i++) {
        free(atomic_load(&g_slots[i]));
    }
    free(g_slots);
    printf("limbo peak %zu after %.2f s, most freed by one call %zu "
           "(spin %ld ns, %s reclaim)\n",
           peak, elapsed, max_call, spin_ns,
           mode == RECLAIM_PLAIN ? "plain" : "quiescent");
    TEST_ASSERT_LESS_OR_EQUAL_UINT64_MESSAGE(
        call_bound, max_call,
        "one reclaim call freed an unbounded prefix "
        "(reclaim convoy)");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(0, left, "the limbo did not drain");
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The probe's glibc row: frees of remotely allocated objects. */
void
test_limbo_bounded_glibc_free(void)
{
    limbo_run(0, RECLAIM_PLAIN, LIMBO_BATCH);
}

/* The probe's 200 ns row: an expensive free function. */
void
test_limbo_bounded_expensive_free(void)
{
    limbo_run(200, RECLAIM_PLAIN, LIMBO_BATCH);
}

#if defined(VELO_QSBR_RECLAIM_BATCH)
void
test_limbo_bounded_quiescing_glibc_free(void)
{
    limbo_run(0, RECLAIM_QUIESCENT, LIMBO_QUIESCENT_MAX);
}

void
test_limbo_bounded_quiescing_expensive_free(void)
{
    limbo_run(200, RECLAIM_QUIESCENT, LIMBO_QUIESCENT_MAX);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_limbo_bounded_glibc_free);
    RUN_TEST(test_limbo_bounded_expensive_free);
#if defined(VELO_QSBR_RECLAIM_BATCH)
    RUN_TEST(test_limbo_bounded_quiescing_glibc_free);
    RUN_TEST(test_limbo_bounded_quiescing_expensive_free);
#endif
    return UNITY_END();
}
