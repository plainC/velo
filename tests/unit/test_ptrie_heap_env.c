/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_heap_env.c
 * @brief VELO_PTRIE_RESERVE_GB: the region heap's up-front reservation
 *        taken from the environment (src/velo/lib/ptrie_heap.c).
 *
 * The heap reads the variable once, at its first chunk, so each case needs a
 * process whose heap has no chunk yet: this file is built three times, with
 * PH_ENV_CASE naming the case (tests/unit/CMakeLists.txt), and with 2 MiB
 * chunks so a second chunk is cheap to reach.
 *   1 (set)      the variable reserves the range at the first allocation;
 *                also the parser's accepted and refused spellings.
 *   2 (explicit) a reservation asked for before the first chunk wins.
 *   3 (once)     a malformed value reserves nothing, and a value set after
 *                the first chunk is never read.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_heap.h"
#include "velo/lib/ptrie_pool.h" /* VELO_PTRIE_POOL_MAX_BLOCK */

#include "test_helpers.h"
#include "unity.h"

#ifndef PH_ENV_CASE
#error "PH_ENV_CASE names the case (1 set, 2 explicit, 3 once)"
#endif

#define CHUNK_BYTES ((size_t)1 << VELO_PTRIE_HEAP_CHUNK_LOG)
#define GIB ((size_t)1 << 30)

void
setUp(void)
{
}

void
tearDown(void)
{
}

static velo_ptrie_heap_stats_t
stats(void)
{
    velo_ptrie_heap_stats_t s;
    velo_ptrie_heap_stats(&s);
    return s;
}

/* Enough largest blocks to fill two chunks. */
#define MOST_BLOCKS (2 * CHUNK_BYTES / VELO_PTRIE_POOL_MAX_BLOCK + 8)
static void *g_blocks[MOST_BLOCKS];

/* Allocates largest blocks until the heap maps a chunk more than it has,
 * then frees them all. */
static void
reach_a_new_chunk(void)
{
    size_t chunks = stats().chunks;
    size_t n = 0;
    while (n < MOST_BLOCKS && stats().chunks <= chunks) {
        g_blocks[n] = velo_ptrie_heap_alloc(VELO_PTRIE_POOL_MAX_BLOCK);
        TEST_ASSERT_NOT_NULL(g_blocks[n]);
        n++;
    }
    TEST_ASSERT_GREATER_THAN_size_t(chunks, stats().chunks);
    for (size_t i = 0; i < n; i++) {
        velo_ptrie_heap_free(g_blocks[i], VELO_PTRIE_POOL_MAX_BLOCK);
    }
}

#if PH_ENV_CASE == 1
void
test_the_variable_reserves_at_the_first_allocation(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_PTRIE_RESERVE_GB", "1", 1));
    TEST_ASSERT_EQUAL_size_t(0, stats().reserved);
    reach_a_new_chunk();
    TEST_ASSERT_EQUAL_size_t(GIB, stats().reserved);
    /* The range is taken: a later explicit request is refused. */
    TEST_ASSERT_FALSE(velo_ptrie_reserve_node_space(CHUNK_BYTES));
    TEST_ASSERT_EQUAL_size_t(GIB, stats().reserved);
}

void
test_the_parser_takes_digits_up_to_the_ceiling(void)
{
    static const char *const ok[] = {"0", "1", "64", "0004", "4096"};
    static const uint32_t want[] = {0, 1, 64, 4, 4096};
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
        uint32_t gb = 99999;
        TEST_ASSERT_TRUE_MESSAGE(velo_ptrie_heap_parse_reserve_gb(ok[i], &gb),
                                 ok[i]);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(want[i], gb, ok[i]);
    }
    static const char *const bad[] = {
        "",  "-1",  "+1",   " 1",    "1 ",   "1x",
        "x", "1.5", "4097", "99999", "0x10", "18446744073709551617"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        uint32_t gb = 7;
        TEST_ASSERT_FALSE_MESSAGE(velo_ptrie_heap_parse_reserve_gb(bad[i], &gb),
                                  bad[i]);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(7, gb, bad[i]);
    }
    uint32_t gb = 7;
    TEST_ASSERT_FALSE(velo_ptrie_heap_parse_reserve_gb(NULL, &gb));
}
#elif PH_ENV_CASE == 2
void
test_an_explicit_reservation_wins_over_the_variable(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_PTRIE_RESERVE_GB", "1", 1));
#if VELO_PTRIE_HEAP
    TEST_ASSERT_TRUE(velo_ptrie_reserve_node_space(2 * CHUNK_BYTES));
    reach_a_new_chunk();
    TEST_ASSERT_EQUAL_size_t(2 * CHUNK_BYTES, stats().reserved);
#else
    TEST_ASSERT_FALSE(velo_ptrie_reserve_node_space(2 * CHUNK_BYTES));
#endif
}
#elif PH_ENV_CASE == 3
void
test_a_malformed_value_reserves_nothing_and_is_read_once(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_PTRIE_RESERVE_GB", "1x", 1));
    reach_a_new_chunk();
    TEST_ASSERT_EQUAL_size_t(0, stats().reserved);
    /* A good value after the first chunk is never read. */
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_PTRIE_RESERVE_GB", "1", 1));
    reach_a_new_chunk();
    TEST_ASSERT_EQUAL_size_t(0, stats().reserved);
    /* The variable took nothing, so an explicit request still can. */
#if VELO_PTRIE_HEAP
    TEST_ASSERT_TRUE(velo_ptrie_reserve_node_space(CHUNK_BYTES));
    TEST_ASSERT_EQUAL_size_t(CHUNK_BYTES, stats().reserved);
#endif
}
#endif

int
main(void)
{
    UNITY_BEGIN();
#if PH_ENV_CASE == 1
    RUN_TEST(test_the_variable_reserves_at_the_first_allocation);
    RUN_TEST(test_the_parser_takes_digits_up_to_the_ceiling);
#elif PH_ENV_CASE == 2
    RUN_TEST(test_an_explicit_reservation_wins_over_the_variable);
#elif PH_ENV_CASE == 3
    RUN_TEST(test_a_malformed_value_reserves_nothing_and_is_read_once);
#endif
    return UNITY_END();
}
