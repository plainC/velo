/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_node_release.c
 * @brief Every ptrie node is released through the node-access seam.
 *
 * Compiles ptrie.c in with counting PT_NODE_ALLOC / PT_NODE_RELEASE, so the
 * seam's allocator is observable: a node retired by a copy-on-write write
 * and reclaimed through QSBR must come back through pt_block_destroy, the
 * same release destroy uses. A retire callback that bypasses the seam leaves
 * the release count short of the allocation count. An attempt that fails
 * part-way returns the nodes it built straight to the pool: they were never
 * published, so they never reach QSBR. Root records are counted with the
 * nodes (PT_ROOT_REC_ALLOC / _RELEASE), so a record a commit leaks, or a
 * failed record allocation, shows here too.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_pool.h"

#include "unity.h"

static size_t g_node_allocs;
static size_t g_node_releases;
/* Fail the allocation with this 1-based number (0: never). */
static size_t g_fail_at;

static void *
counting_alloc(size_t size)
{
    if (g_fail_at != 0 && g_node_allocs + 1 == g_fail_at) {
        g_fail_at = 0;
        return NULL;
    }
    void *p = velo_ptrie_pool_alloc(size);
    if (p) {
        g_node_allocs++;
    }
    return p;
}

static void
counting_release(void *p, size_t size)
{
    if (p) {
        g_node_releases++;
    }
    velo_ptrie_pool_free(p, size);
}

#define PT_NODE_ALLOC counting_alloc
#define PT_NODE_RELEASE counting_release
#define PT_ROOT_REC_ALLOC counting_alloc
#define PT_ROOT_REC_RELEASE counting_release
/* The unity include is the point: the counting allocator replaces the
 * seam's for this translation unit only. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

void
setUp(void)
{
    g_node_allocs = 0;
    g_node_releases = 0;
    g_fail_at = 0;
}

void
tearDown(void)
{
}

static uint64_t
mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

/* Replacements retire whole spines into the trie's own domain (no scheduler
 * on this thread); draining it must release every retired node through the
 * seam, and destroy the rest. */
void
test_retired_nodes_release_through_the_seam(void)
{
    enum { KEYS = 2000, ROUNDS = 3 };
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t i = 0; i < KEYS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(i), i + 1));
    }
    for (unsigned r = 0; r < ROUNDS; r++) {
        for (uint64_t i = 0; i < KEYS; i++) {
            TEST_ASSERT_EQUAL_INT(0,
                                  velo_ptrie_insert(trie, mix(i), i + 2 + r));
        }
    }

    size_t retired = velo_ptrie_pending(trie);
    TEST_ASSERT_TRUE(retired >= (size_t)KEYS * ROUNDS);
    size_t before = g_node_releases;
    while (velo_ptrie_pending(trie) > 0) {
        TEST_ASSERT_TRUE(velo_ptrie_reclaim(trie) > 0);
    }
    TEST_ASSERT_EQUAL_size_t(retired, g_node_releases - before);

    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(g_node_allocs, g_node_releases);
}

/* Limbo still pending at destroy drains through the seam too. */
void
test_destroy_releases_limbo_through_the_seam(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t i = 0; i < 64; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(i), 1));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(i), 2));
    }
    TEST_ASSERT_TRUE(velo_ptrie_pending(trie) > 0);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(g_node_allocs, g_node_releases);
}

/* Fail each allocation of one write in turn: the write reports failure, the
 * trie is unchanged, nothing was retired, and every node the attempt had
 * built already went back through the seam. */
void
test_failed_attempt_releases_its_chunk(void)
{
    const uint64_t KEYS = 300;
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t i = 0; i < KEYS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(i), i + 1));
    }
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }

    unsigned partial = 0;
    for (uint64_t k = KEYS; k < 2 * KEYS; k++) {
        for (size_t nth = 1;; nth++) {
            size_t live = g_node_allocs - g_node_releases;
            g_fail_at = g_node_allocs + nth;
            int rc = velo_ptrie_insert(trie, mix(k), k + 1);
            if (rc == 0) {
                g_fail_at = 0;
                break;
            }
            partial += nth > 1;
            TEST_ASSERT_EQUAL_size_t(live, g_node_allocs - g_node_releases);
            TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(trie));
            TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_find(trie, mix(k), 0));
        }
        while (velo_ptrie_pending(trie) > 0) {
            (void)velo_ptrie_reclaim(trie);
        }
    }
    /* Some failures struck after the attempt had built nodes. */
    TEST_ASSERT_TRUE(partial > 0);
    TEST_ASSERT_EQUAL_size_t(2 * KEYS, velo_ptrie_count(trie));
    for (uint64_t k = 0; k < 2 * KEYS; k++) {
        TEST_ASSERT_EQUAL_UINT64(k + 1, velo_ptrie_find(trie, mix(k), 0));
    }
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(g_node_allocs, g_node_releases);
}

/* One write of @p key (a removal when @p remove) with each of its
 * allocations failing in turn until it succeeds: every failed try reports
 * failure, leaves the key as it was and retires nothing, and its chunk went
 * back through the seam. Returns the failed tries that struck after the
 * write had built a block. */
static unsigned
fail_each_allocation(velo_ptrie_t *trie, uint64_t key, bool remove,
                     uintptr_t value)
{
    unsigned partial = 0;
    size_t count = velo_ptrie_count(trie);
    uintptr_t before = velo_ptrie_find(trie, key, 0);
    for (size_t nth = 1;; nth++) {
        size_t live = g_node_allocs - g_node_releases;
        g_fail_at = g_node_allocs + nth;
        int rc = remove ? velo_ptrie_remove(trie, key)
                        : velo_ptrie_insert(trie, key, value);
        if (rc >= 0) {
            g_fail_at = 0;
            TEST_ASSERT_EQUAL_INT(remove ? 1 : 0, rc);
            break;
        }
        partial += nth > 1;
        TEST_ASSERT_EQUAL_size_t(live, g_node_allocs - g_node_releases);
        TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(trie));
        TEST_ASSERT_EQUAL_size_t(count, velo_ptrie_count(trie));
        TEST_ASSERT_EQUAL_UINT64(before, velo_ptrie_find(trie, key, 0));
    }
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
    return partial;
}

static uint64_t
pair_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(key / 2);
}

static bool
int_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

/* Every write shape, each allocation failing in turn: a removal that puts
 * a survivor inline or collapses a node, and in a keyed trie a push-down
 * into a bucket and a fold-back out of one. */
static void
fail_every_write(velo_ptrie_t *trie, uint64_t (*key)(uint64_t), uint64_t n,
                 bool set)
{
    unsigned partial = 0;
    for (uint64_t i = 0; i < n; i++) {
        partial += fail_each_allocation(trie, key(i), false, i + 1);
    }
    for (uint64_t i = 0; i < n; i += 3) {
        partial += fail_each_allocation(trie, key(i), true, 0);
    }
    TEST_ASSERT_TRUE(partial > 0);
    for (uint64_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_UINT64(i % 3 == 0 ? 0
                                 : set      ? 1
                                            : i + 1,
                                 velo_ptrie_find(trie, key(i), 0));
    }
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(g_node_allocs, g_node_releases);
}

static uint64_t
key_mix(uint64_t i)
{
    return mix(i);
}

static uint64_t
key_seq(uint64_t i)
{
    return i;
}

void
test_failed_writes_of_every_kind_release_their_chunk(void)
{
    fail_every_write(velo_ptrie_create(), key_mix, 400, false);
    fail_every_write(velo_ptrie_create(), key_seq, 400, false);
    fail_every_write(velo_ptrie_create_with(0, NULL, NULL), key_mix, 400, true);
    velo_ptrie_key_ops_t ops = {pair_hash, int_eq, NULL, NULL};
    fail_every_write(
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL), key_seq,
        400, false);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_retired_nodes_release_through_the_seam);
    RUN_TEST(test_destroy_releases_limbo_through_the_seam);
    RUN_TEST(test_failed_attempt_releases_its_chunk);
    RUN_TEST(test_failed_writes_of_every_kind_release_their_chunk);
    return UNITY_END();
}
