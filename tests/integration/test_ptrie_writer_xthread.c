/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_writer_xthread.c
 * @brief Integration test: trie writes routed across threads over the SPSC bus.
 *
 * A producer thread submits inserts to a trie's writer task, which lives on a
 * different scheduler (the owner). The requests cross the inbound SPSC bus and
 * are applied serially on the owner, proving any thread can write to the trie
 * without serialising itself. Kept in its own executable so the global
 * scheduler-id counter starts at zero and the bus-matrix indices line up.
 */

#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/collections/ptrie_writer.h"
#include "velo/core/thread.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"

#include "unity.h"

#define CT_KEYS 1000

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

typedef struct {
    velo_scheduler_t *producer_sched;
    int writer_id;
    uint64_t *keys;
    unsigned n;
} producer_arg_t;

static void *
ct_producer(void *arg)
{
    producer_arg_t *p = arg;
    velo_worker_attach(p->producer_sched); /* this thread's scheduler id */
    for (unsigned i = 0; i < p->n; i++) {
        while (!velo_ptrie_writer_submit(0, p->writer_id, p->keys[i],
                                         val_of(p->keys[i])))
            velo_thread_yield(); /* bus full: let the owner drain */
    }
    return NULL;
}

void
test_writer_cross_thread_delivery(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();    /* id 0 */
    velo_scheduler_t *producer = velo_scheduler_create(); /* id 1 */
    TEST_ASSERT_NOT_NULL(owner);
    TEST_ASSERT_NOT_NULL(producer);

    /* Populate g_velo_schedulers[] for both, then allocate the inbound bus
     * matrix. worker_attach is idempotent; the owner attaches last so this
     * (owner) thread's local scheduler id is 0. */
    velo_worker_attach(producer);
    velo_worker_attach(owner);
    TEST_ASSERT_TRUE(velo_pipeline_init(2));

    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_writer_t writer;
    velo_ptrie_writer_init(&writer, trie);
    int wid = velo_task_register(&writer.header.base);
    TEST_ASSERT_TRUE(wid > 0);
    velo_scheduler_queue_task(owner, &writer.header.base);

    uint64_t keys[CT_KEYS];
    for (unsigned i = 0; i < CT_KEYS; i++)
        keys[i] = splitmix64(i + 0x2000);

    producer_arg_t parg = {.producer_sched = producer,
                           .writer_id = wid,
                           .keys = keys,
                           .n = CT_KEYS};
    velo_thread_t producer_thread;
    velo_thread_spawn(&producer_thread, ct_producer, &parg);

    /* Owner loop: drain inbound buses into the writer's mailbox, then run a
     * slice so the writer applies the inserts. Bounded guard avoids hanging on
     * a regression. */
    unsigned long guard = 0;
    const unsigned long guard_max = 100000000UL;
    while (velo_ptrie_count(trie) < CT_KEYS && guard++ < guard_max) {
        velo_scheduler_dispatch_inbound(owner, 2);
        velo_scheduler_as_coroutine_run(&owner->header);
    }

    velo_thread_join(&producer_thread);
    /* Drain anything that landed between the last count check and join. */
    for (int i = 0; i < 4; i++) {
        velo_scheduler_dispatch_inbound(owner, 2);
        velo_scheduler_as_coroutine_run(&owner->header);
    }

    TEST_ASSERT_EQUAL_UINT(CT_KEYS, velo_ptrie_count(trie));
    for (unsigned i = 0; i < CT_KEYS; i++)
        TEST_ASSERT_EQUAL_UINT64(val_of(keys[i]),
                                 velo_ptrie_find(trie, keys[i], 0));

    velo_task_unregister(wid);
    velo_task_mailbox_drain(&writer.header.mailbox);
    velo_task_mailbox_destroy(&writer.header.mailbox);
    velo_pipeline_destroy(2);
    velo_scheduler_destroy(owner);
    velo_scheduler_destroy(producer);
    velo_ptrie_destroy(trie);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_writer_cross_thread_delivery);

    return UNITY_END();
}
