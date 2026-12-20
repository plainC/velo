/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_region_transfer.c
 * @brief The canonical transferable-value-region worked example (Dream Engine
 *        epic item #2) — the ownership-moving complement to the scratch arena's
 *        test_arena_consumer_reference.
 *
 * It shows the ONLY sanctioned cross-boundary handoff: a PRODUCER thread builds
 * a value graph in a region (intra-region pointers and all), detaches it, and
 * publishes the value + its region through a SYNCHRONISING transport; a
 * CONSUMER thread acquires them through the same transport, adopts the region,
 * walks and verifies the value, then frees it. Ownership moves; the bytes never
 * do. Run under ThreadSanitizer (-DCMAKE_BUILD_TYPE=SanitizeThread) it is
 * clean, because the release/acquire on the transport is the ENTIRE
 * happens-before edge — the region itself carries no synchronisation (see
 * region.h's memory-safety contract). A real future / channel provides that
 * edge in production; here one release/acquire atomic stands in for it.
 *
 * The graph is a long chain whose `next` pointers reference other region
 * allocations and whose count forces the backing arena across several chunks —
 * so it proves that (a) intra-region pointers stay valid after ownership moves
 * (the memory never moves) and (b) a multi-chunk region survives the handoff
 * and is freed exactly once, by the consumer.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/config.h" /* VELO_CONFIG_REGION_CHUNK_SIZE */
#include "velo/core/thread.h"
#include "velo/region.h"

#include "unity.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* A node whose `next` points at another allocation IN THE SAME region — the
 * pointer that must remain valid after ownership moves to the consumer. */
typedef struct region_node {
    int value;
    struct region_node *next;
} region_node_t;

#define REGION_NODE_COUNT 10000 /* enough to span several arena chunks */

/* The handoff carried across the boundary: the value (head) plus its lifetime
 * (region). A real future carries exactly this shape (a pointer into a region +
 * the region it lives in). Both are plain fields, published behind g_ready. */
typedef struct {
    velo_region_t *region;
    region_node_t *head;
} region_handoff_t;

/* The transport: g_ready is the release/acquire signal. The producer fills the
 * plain g_handoff fields (region + value pointer), then releases g_ready; the
 * consumer's acquire on g_ready orders those fields AND every node write into
 * view. Stands in for a future's seq_cst store / a channel send. */
static region_handoff_t g_handoff;
static _Atomic(int) g_ready;

/* The consumer's verdict, published back to main after the join. */
static _Atomic(int) g_consumer_ok;

/* The sum of 0..COUNT-1 — the checksum the consumer must reproduce by walking
 * the transferred graph. */
static long
expected_sum(void)
{
    long s = 0;
    for (int i = 0; i < REGION_NODE_COUNT; i++) {
        s += i;
    }
    return s;
}

/* PRODUCER: build the graph in a fresh region, seal it, publish it. Never
 * touches the region after detach — the consumer owns it thereafter. */
static void *
producer_thread(void *arg)
{
    (void)arg;
    velo_region_t *region = velo_region_create(0);
    region_node_t *head = NULL;
    for (int i = 0; region != NULL && i < REGION_NODE_COUNT; i++) {
        region_node_t *node =
            velo_region_alloc(region, sizeof *node); /* BUILDING */
        if (node == NULL) { /* OOM building — abandon */
            velo_region_destroy(region);
            region = NULL;
            head = NULL;
            break;
        }
        node->value = i;
        node->next = head; /* an intra-region back-pointer */
        head = node;
    }
    if (region != NULL) {
        velo_region_detach(region); /* BUILDING -> SEALED; done writing */
    }
    g_handoff.region = region; /* plain fields, ordered by the release below */
    g_handoff.head = head;
    atomic_store_explicit(&g_ready, /* PUBLISH — hands off ownership */
                          1, memory_order_release);
    return NULL;
}

/* CONSUMER: acquire the value + region, adopt, walk + verify the graph, free.
 */
static void *
consumer_thread(void *arg)
{
    (void)arg;
    /* ACQUIRE (spin until published) — the paired edge to the producer's
     * release; after this load every producer write (both handoff fields + all
     * the nodes) is visible. */
    while (atomic_load_explicit(&g_ready, memory_order_acquire) == 0) {
        velo_thread_yield();
    }
    velo_region_t *region = g_handoff.region;
    region_node_t *head = g_handoff.head;
    if (region == NULL) { /* producer hit OOM building the region */
        atomic_store_explicit(&g_consumer_ok, 0, memory_order_relaxed);
        return NULL;
    }
    velo_region_adopt(region); /* SEALED -> ADOPTED; consumer now owns it */

    /* Walk the intra-region pointer chain built on the OTHER thread — every
     * `next` resolves because the memory never moved. */
    long sum = 0;
    int count = 0;
    for (region_node_t *n = head; n != NULL; n = n->next) {
        sum += n->value;
        count++;
    }
    bool ok = count == REGION_NODE_COUNT && sum == expected_sum();
    atomic_store_explicit(&g_consumer_ok, ok ? 1 : 0, memory_order_relaxed);
    velo_region_destroy(region); /* consumer frees — exactly once */
    return NULL;
}

/* The cross-thread ownership transfer: producer builds + publishes, consumer
 * adopts + reads + frees. TSan-clean via the transport's release/acquire. */
static void
test_region_cross_thread_transfer(void)
{
    g_handoff.region = NULL;
    g_handoff.head = NULL;
    atomic_store_explicit(&g_ready, 0, memory_order_relaxed);
    atomic_store_explicit(&g_consumer_ok, -1, memory_order_relaxed);

    velo_thread_t prod;
    velo_thread_t cons;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&cons, consumer_thread, NULL));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&prod, producer_thread, NULL));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&prod));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&cons));

    /* The consumer adopted, walked, and checksum-verified a graph built
     * entirely on the producer thread, then freed it. */
    TEST_ASSERT_EQUAL_INT(
        1, atomic_load_explicit(&g_consumer_ok, memory_order_relaxed));
}

/* Single-thread lifecycle + intra-region-pointer correctness: build a chain,
 * detach, adopt, walk it, verify the checksum, free. */
static void
test_region_lifecycle_and_pointers(void)
{
    velo_region_t *region = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(region);

    region_node_t *head = NULL;
    for (int i = 0; i < REGION_NODE_COUNT; i++) {
        region_node_t *node = velo_region_alloc(region, sizeof *node);
        TEST_ASSERT_NOT_NULL(node);
        node->value = i;
        node->next = head;
        head = node;
    }
    TEST_ASSERT_GREATER_THAN_size_t(0u, velo_region_used(region));

    velo_region_detach(region); /* seal */
    velo_region_adopt(region);  /* take ownership (same thread here) */

    long sum = 0;
    int count = 0;
    for (region_node_t *n = head; n != NULL; n = n->next) {
        sum += n->value;
        count++;
    }
    TEST_ASSERT_EQUAL_INT(REGION_NODE_COUNT, count);
    TEST_ASSERT_EQUAL_INT64(expected_sum(), sum);

    velo_region_destroy(region);
}

/* The default region chunk (VELO_CONFIG_REGION_CHUNK_SIZE) is deliberately
 * small — a region holds ONE boundary-crossing value, so the 64 KB the arena
 * uses for per-scheduler scratch was ~256x of waste per crossing. Shrinking it
 * does not change what a region can HOLD, and these two cases pin the paths
 * that the old oversized default hid:
 *
 *   - a SINGLE allocation larger than the chunk. The arena sizes an oversized
 *     chunk to fit it (need > chunk_size ? need : chunk_size), so this must not
 *     truncate or fail.
 *   - MANY small allocations, spilling across chained chunks, with pointers
 *     handed out before the spill still valid afterwards. Bump allocators hand
 *     out interior pointers, so a chunk chain that relocated anything would
 *     corrupt them — this is the property the whole region design rests on.
 *
 * Both were reachable before, just rarely: with a 64 KB default a test had to
 * work hard to spill. Now every real crossing exercises them. */
static void
test_region_payload_larger_than_chunk(void)
{
    velo_region_t *region = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(region);

    /* Comfortably past any sane default chunk. */
    const size_t big = (size_t)256u * 1024u;
    unsigned char *buf = velo_region_alloc(region, big);
    TEST_ASSERT_NOT_NULL(buf);
    for (size_t i = 0; i < big; i += 4096u) {
        buf[i] = (unsigned char)(i & 0xFFu);
    }
    buf[big - 1u] =
        0xABu; /* the LAST byte: the 4096 stride never lands on it */

    /* CAPACITY, not used. velo_region_used is cursor-derived — it reports the
     * 256 KB that was requested even if the chunk behind it were 256 bytes, so
     * it cannot fail this test. Proven: truncating position_fit's oversize path
     * leaves a used-based assertion passing. */
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(big, velo_region_capacity(region));

    velo_region_detach(region);
    velo_region_adopt(region);
    for (size_t i = 0; i < big; i += 4096u) {
        TEST_ASSERT_EQUAL_UINT8((unsigned char)(i & 0xFFu), buf[i]);
    }
    TEST_ASSERT_EQUAL_UINT8(0xABu, buf[big - 1u]);
    velo_region_destroy(region);
}

static void
test_region_survives_chunk_chaining(void)
{
    velo_region_t *region = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(region);

    /* Derived from the knob, not hardcoded: enough int64 slots to overrun the
     * default chunk several times over. A fixed count would silently stop
     * testing chaining the day the knob is raised, while the comment still
     * claimed it did. */
    enum {
        CHAIN_N = (int)(VELO_CONFIG_REGION_CHUNK_SIZE / sizeof(int64_t)) * 4
    };
    int64_t *slots[CHAIN_N];
    for (int i = 0; i < CHAIN_N; i++) {
        slots[i] = velo_region_alloc(region, sizeof *slots[i]);
        TEST_ASSERT_NOT_NULL(slots[i]);
        *slots[i] = (int64_t)i * 3;
    }
    /* Prove a spill actually happened, or the case below proves nothing. */
    TEST_ASSERT_GREATER_THAN_size_t((size_t)VELO_CONFIG_REGION_CHUNK_SIZE,
                                    velo_region_used(region));

    velo_region_detach(region);
    velo_region_adopt(region);
    for (int i = 0; i < CHAIN_N; i++) {
        TEST_ASSERT_EQUAL_INT64_MESSAGE(
            (int64_t)i * 3, *slots[i],
            "a pointer handed out before a chunk spill must stay valid");
    }
    velo_region_destroy(region);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_region_payload_larger_than_chunk);
    RUN_TEST(test_region_survives_chunk_chaining);
    RUN_TEST(test_region_lifecycle_and_pointers);
    RUN_TEST(test_region_cross_thread_transfer);
    return UNITY_END();
}
