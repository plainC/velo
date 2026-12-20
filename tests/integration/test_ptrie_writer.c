/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_writer.c
 * @brief Integration test for owner-scheduler write routing (same thread).
 *
 * A writer task serialises inserts to a trie on its owner scheduler so callers
 * never lock. This exercises the same-thread local mailbox hand-off; the
 * cross-thread SPSC-bus path is covered in test_ptrie_writer_xthread.c (a
 * separate executable, since the global scheduler-id counter must start at zero
 * for the bus-matrix indices to line up).
 */

#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/collections/ptrie_writer.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"

#include "unity.h"

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uintptr_t
val_of(uint64_t key)
{
    return (uintptr_t)(key ^ 0x9e3779b97f4a7c15ull) | 1u;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* same-thread routing (local mailbox hand-off)                               */
/* ========================================================================== */

void
test_writer_local_delivery(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(
        owner); /* this thread is the owner: tl scheduler id set */

    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_writer_t writer;
    velo_ptrie_writer_init(&writer, trie);
    int wid = velo_task_register(&writer.header.base);
    TEST_ASSERT_TRUE(wid > 0);
    velo_scheduler_queue_task(owner, &writer.header.base);

    const unsigned n = 1000;
    uint64_t keys[1000];
    for (unsigned i = 0; i < n; i++)
        keys[i] = splitmix64(i + 1);

    /* First slice parks the writer in BLOCKED_RECEIVE. */
    velo_scheduler_as_coroutine_run(&owner->header);

    /* Submit one insert then run a slice to apply it: the writer drains its
     * whole mailbox each run, so this never overflows. */
    for (unsigned i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(
            velo_ptrie_writer_submit(0, wid, keys[i], val_of(keys[i])));
        velo_scheduler_as_coroutine_run(&owner->header);
    }

    TEST_ASSERT_EQUAL_UINT(n, velo_ptrie_count(trie));
    for (unsigned i = 0; i < n; i++)
        TEST_ASSERT_EQUAL_UINT64(val_of(keys[i]),
                                 velo_ptrie_find(trie, keys[i], 0));

    velo_task_unregister(wid);
    velo_task_mailbox_drain(&writer.header.mailbox);
    velo_task_mailbox_destroy(&writer.header.mailbox);
    velo_scheduler_destroy(owner);
    velo_ptrie_destroy(trie);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_writer_local_delivery);

    return UNITY_END();
}
