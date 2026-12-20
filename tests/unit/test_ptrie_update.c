/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_update.c
 * @brief velo_ptrie_update, and writers that own no scheduler.
 *
 * The callback's contract case by case (decline, absent, unchanged, a set),
 * and a writer without an owned scheduler stalled inside its callback while
 * another such writer displaces and reclaims the nodes it is reading: the
 * trie's own-domain lock must hold the second writer off for the whole first
 * write (ASan reports the read of a freed node otherwise). Compiles ptrie.c
 * in to count live nodes.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/lib/ptrie_pool.h"

#include "test_helpers.h" /* velo_get_monotonic_time */
#include "unity.h"

static atomic_size_t g_live_nodes;

static void *
counting_alloc(size_t size)
{
    void *p = velo_ptrie_pool_alloc(size);
    if (p) {
        atomic_fetch_add(&g_live_nodes, 1);
    }
    return p;
}

static void
counting_release(void *p, size_t size)
{
    if (p) {
        atomic_fetch_sub(&g_live_nodes, 1);
    }
    velo_ptrie_pool_free(p, size);
}

#define PT_NODE_ALLOC counting_alloc
#define PT_NODE_RELEASE counting_release
/* The unity include is the point: the counting allocator replaces the
 * seam's for this translation unit only. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

void
setUp(void)
{
}

void
tearDown(void)
{
}

typedef struct {
    int calls;
    bool saw_present;
    uintptr_t saw_old;
    bool write;
    uintptr_t out;
} probe_t;

static bool
probe_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    probe_t *p = ctx;
    p->calls++;
    p->saw_present = present;
    p->saw_old = old;
    *out = p->out;
    return p->write;
}

static void
drain(velo_ptrie_t *trie)
{
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
}

void
test_update_contract(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    probe_t p = {0};

    /* Absent: present false, old 0; stored, count up. */
    p.write = true;
    p.out = 41;
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(trie, 9, probe_fn, &p));
    TEST_ASSERT_FALSE(p.saw_present);
    TEST_ASSERT_EQUAL_UINT64(0, p.saw_old);
    TEST_ASSERT_EQUAL_size_t(1, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_UINT64(41, velo_ptrie_find(trie, 9, 0));

    /* Present: the callback sees the value. */
    p.out = 42;
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(trie, 9, probe_fn, &p));
    TEST_ASSERT_TRUE(p.saw_present);
    TEST_ASSERT_EQUAL_UINT64(41, p.saw_old);
    TEST_ASSERT_EQUAL_UINT64(42, velo_ptrie_find(trie, 9, 0));

    /* Declined: nothing changes. */
    drain(trie);
    size_t nodes = atomic_load(&g_live_nodes);
    p.write = false;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update(trie, 9, probe_fn, &p));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update(trie, 10, probe_fn, &p));
    TEST_ASSERT_EQUAL_UINT64(42, velo_ptrie_find(trie, 9, 0));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 10));
    TEST_ASSERT_EQUAL_size_t(1, velo_ptrie_count(trie));

    /* The same value: nothing is written. */
    p.write = true;
    p.out = 42;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update(trie, 9, probe_fn, &p));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(trie));
    TEST_ASSERT_EQUAL_size_t(nodes, atomic_load(&g_live_nodes));

    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_update(trie, 9, NULL, &p));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_update(NULL, 9, probe_fn, &p));
    velo_ptrie_destroy(trie);
}

void
test_update_on_a_set(void)
{
    velo_ptrie_t *set = velo_ptrie_create_with(0, NULL, NULL);
    TEST_ASSERT_NOT_NULL(set);
    probe_t p = {0};
    p.write = true;
    p.out = 77;
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(set, 3, probe_fn, &p));
    TEST_ASSERT_TRUE(velo_ptrie_contains(set, 3));
    /* Present: a set's key holds every value, so nothing is written. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update(set, 3, probe_fn, &p));
    TEST_ASSERT_TRUE(p.saw_present);
    TEST_ASSERT_EQUAL_size_t(1, velo_ptrie_count(set));
    velo_ptrie_destroy(set);
}

/* ---- a stalled writer without a scheduler ---- */

enum { STALL_KEYS = 64 };

static velo_ptrie_t *g_trie;
static atomic_int g_in_fn;
static atomic_int g_release;
static atomic_int g_other_started;

static bool
stall_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)ctx;
    atomic_store(&g_in_fn, 1);
    while (!atomic_load(&g_release)) {
        velo_thread_yield();
    }
    *out = (present ? old : 0) + 1;
    return true;
}

static void *
stalled_writer(void *arg)
{
    (void)arg;
    (void)velo_ptrie_update(g_trie, 5, stall_fn, NULL);
    return NULL;
}

/* Displace every node of the published tree and drain the own domain. */
static void *
displacing_writer(void *arg)
{
    (void)arg;
    atomic_store(&g_other_started, 1);
    for (uint64_t k = 0; k < STALL_KEYS; k++) {
        (void)velo_ptrie_insert(g_trie, k * 0x9e3779b97f4a7c15ull, k + 100);
    }
    drain(g_trie);
    return NULL;
}

void
test_writer_without_a_scheduler_is_not_freed_under(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t k = 0; k < STALL_KEYS; k++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(g_trie, k * 0x9e3779b97f4a7c15ull, k));
    }
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(g_trie, 5, 1));
    drain(g_trie);

    velo_thread_t a;
    velo_thread_t b;
    velo_thread_spawn(&a, stalled_writer, NULL);
    while (!atomic_load(&g_in_fn)) {
        velo_thread_yield();
    }
    velo_thread_spawn(&b, displacing_writer, NULL);
    while (!atomic_load(&g_other_started)) {
        velo_thread_yield();
    }
    /* Give the second writer time to run, if anything would let it. */
    double until = velo_get_monotonic_time() + 0.05;
    while (velo_get_monotonic_time() < until) {
        velo_thread_yield();
    }
    atomic_store(&g_release, 1);
    velo_thread_join(&a);
    velo_thread_join(&b);

    TEST_ASSERT_EQUAL_UINT64(2, velo_ptrie_find(g_trie, 5, 0));
    for (uint64_t k = 0; k < STALL_KEYS; k++) {
        TEST_ASSERT_EQUAL_UINT64(
            k + 100, velo_ptrie_find(g_trie, k * 0x9e3779b97f4a7c15ull, 0));
    }
    velo_ptrie_destroy(g_trie);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_update_contract);
    RUN_TEST(test_update_on_a_set);
    RUN_TEST(test_writer_without_a_scheduler_is_not_freed_under);
    return UNITY_END();
}
