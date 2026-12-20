/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_spsc_queue.c
 * @brief Unit tests for the lock-free SPSC ring buffer.
 *
 * Single-threaded tests cover init state, push/pop semantics, full/empty
 * boundaries, FIFO ordering, and pointer identity. The concurrent test
 * verifies data integrity under a producer/consumer thread pair.
 */

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include <stdint.h>

#include "velo/core/thread.h"

#include "unity.h"
#include "utils/spsc_queue.h"

#define QUEUE_CAPACITY 1024
#define ITERATIONS 1000000

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* velo_spsc_init                                                             */
/* ========================================================================== */

void
test_init_returns_non_null(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    TEST_ASSERT_NOT_NULL(q);
    velo_spsc_free(q);
}

void
test_init_queue_is_empty(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_is_empty(q));
    velo_spsc_free(q);
}

/* ========================================================================== */
/* velo_spsc_push / velo_spsc_pop                                            */
/* ========================================================================== */

void
test_pop_empty_returns_null(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    TEST_ASSERT_NULL(velo_spsc_pop(q));
    velo_spsc_free(q);
}

void
test_push_pop_single_item(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    long val = 101;
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_push(q, &val));
    TEST_ASSERT_EQUAL_INT(0, velo_spsc_is_empty(q));
    long *got = velo_spsc_pop(q);
    TEST_ASSERT_NOT_NULL(got);
    TEST_ASSERT_EQUAL_INT64(101, *got);
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_is_empty(q));
    velo_spsc_free(q);
}

void
test_pop_returns_same_pointer(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    long val = 42;
    velo_spsc_push(q, &val);
    TEST_ASSERT_EQUAL_PTR(&val, velo_spsc_pop(q));
    velo_spsc_free(q);
}

void
test_fifo_order(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    long v1 = 1, v2 = 2, v3 = 3;
    velo_spsc_push(q, &v1);
    velo_spsc_push(q, &v2);
    velo_spsc_push(q, &v3);
    TEST_ASSERT_EQUAL_PTR(&v1, velo_spsc_pop(q));
    TEST_ASSERT_EQUAL_PTR(&v2, velo_spsc_pop(q));
    TEST_ASSERT_EQUAL_PTR(&v3, velo_spsc_pop(q));
    velo_spsc_free(q);
}

/* ========================================================================== */
/* Full boundary                                                              */
/* ========================================================================== */

void
test_push_when_full_returns_zero(void)
{
    /* Capacity 4 ring can hold at most 3 items */
    velo_spsc_queue_t *q = velo_spsc_init(4);
    long v1 = 1, v2 = 2, v3 = 3, v4 = 4;
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_push(q, &v1));
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_push(q, &v2));
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_push(q, &v3));
    TEST_ASSERT_EQUAL_INT(0, velo_spsc_push(q, &v4));
    velo_spsc_free(q);
}

void
test_drain_restores_empty(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(4);
    long v1 = 1, v2 = 2, v3 = 3;
    velo_spsc_push(q, &v1);
    velo_spsc_push(q, &v2);
    velo_spsc_push(q, &v3);
    velo_spsc_pop(q);
    velo_spsc_pop(q);
    velo_spsc_pop(q);
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_is_empty(q));
    TEST_ASSERT_NULL(velo_spsc_pop(q));
    velo_spsc_free(q);
}

/* ========================================================================== */
/* Concurrent producer/consumer integrity                                    */
/* ========================================================================== */

typedef struct {
    velo_spsc_queue_t *queue;
    int64_t total_sum;
} thread_arg_t;

static void *
producer_worker(void *arg)
{
    velo_spsc_queue_t *q = ((thread_arg_t *)arg)->queue;
    for (long i = 1; i <= ITERATIONS; i++) {
        while (velo_spsc_push(q, (void *)(intptr_t)i) == 0) {
#if defined(__x86_64__) || defined(__i386__)
            __asm__ __volatile__("pause");
#elif defined(_M_X64) || defined(_M_IX86)
            _mm_pause();
#endif
        }
    }
    return NULL;
}

static void *
consumer_worker(void *arg)
{
    thread_arg_t *t = arg;
    long received = 0;
    while (received < ITERATIONS) {
        void *data = velo_spsc_pop(t->queue);
        if (data != NULL) {
            t->total_sum += (int64_t)(intptr_t)data;
            received++;
        } else {
#if defined(__x86_64__) || defined(__i386__)
            __asm__ __volatile__("pause");
#elif defined(_M_X64) || defined(_M_IX86)
            _mm_pause();
#endif
        }
    }
    return NULL;
}

void
test_concurrent_producer_consumer_integrity(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(QUEUE_CAPACITY);
    TEST_ASSERT_NOT_NULL(q);

    velo_thread_t prod, cons;
    thread_arg_t prod_arg = {.queue = q, .total_sum = 0};
    thread_arg_t cons_arg = {.queue = q, .total_sum = 0};

    velo_thread_spawn(&cons, consumer_worker, &cons_arg);
    velo_thread_spawn(&prod, producer_worker, &prod_arg);
    velo_thread_join(&prod);
    velo_thread_join(&cons);

    int64_t expected = ((int64_t)ITERATIONS * ((int64_t)ITERATIONS + 1)) / 2;
    TEST_ASSERT_EQUAL_INT64(expected, cons_arg.total_sum);
    TEST_ASSERT_EQUAL_INT(1, velo_spsc_is_empty(q));

    velo_spsc_free(q);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_returns_non_null);
    RUN_TEST(test_init_queue_is_empty);

    RUN_TEST(test_pop_empty_returns_null);
    RUN_TEST(test_push_pop_single_item);
    RUN_TEST(test_pop_returns_same_pointer);
    RUN_TEST(test_fifo_order);

    RUN_TEST(test_push_when_full_returns_zero);
    RUN_TEST(test_drain_restores_empty);

    RUN_TEST(test_concurrent_producer_consumer_integrity);

    return UNITY_END();
}
