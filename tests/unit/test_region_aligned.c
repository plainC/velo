/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_region_aligned.c
 * @brief Unit tests for velo_region_alloc_aligned (region.h) — the
 *        OVER-ALIGNED allocation a transferable region lacked, and the
 *        concrete reason gitea #49 T3 fenced an `Array`/`Tensor` out of every
 *        crossing position (gitea #111 lifts that fence).
 *
 * The property under test is narrow and load-bearing: a block handed out here
 * is aligned to the requested power of two, EVERY TIME — including across a
 * chunk boundary, where the arena has to grow and the fresh chunk's own base
 * is only as aligned as `malloc` made it. A block that quietly lost
 * VELO_ARRAY_ALIGN would still run: the accel arm's own guard tests the
 * ELEMENT size (4 or 8 bytes), not 64, so the failure would be a slower
 * kernel here and a fault on a stricter ISA somewhere else, with no trace back
 * to this allocation. See velo_array_block_aligned (dtype.h).
 *
 * The lifetime state machine itself is covered by
 * tests/integration/test_region_transfer.c, which drives a real producer /
 * consumer hand-off; this file tests the allocator alone.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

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

static bool
is_aligned_to(const void *p, size_t a)
{
    return ((uintptr_t)p % (uintptr_t)a) == 0;
}

/* The plain case: one over-aligned block out of a fresh region. */
void
test_region_alloc_aligned_basic(void)
{
    velo_region_t *r = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(r);
    void *p = velo_region_alloc_aligned(r, 128, 64);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(is_aligned_to(p, 64));
    /* It is real memory, not just a plausible address. */
    memset(p, 0xA5, 128);
    TEST_ASSERT_EQUAL_UINT8(0xA5, ((unsigned char *)p)[127]);
    velo_region_destroy(r);
}

/* EVERY block, not just the first — including the ones that force a new chunk.
 * A cursor advanced by an unaligned size is exactly how an allocator hands out
 * a first aligned block and a second misaligned one, and a fresh chunk's own
 * malloc base is aligned to the widest scalar, not to 64. */
void
test_region_alloc_aligned_across_chunks(void)
{
    velo_region_t *r = velo_region_create(256); /* tiny: forces growth */
    TEST_ASSERT_NOT_NULL(r);
    for (int i = 0; i < 64; i++) {
        /* An ODD size between the aligned ones, so the cursor is never
         * accidentally left at a multiple of 64 by the sizes alone. */
        void *pad = velo_region_alloc(r, 3);
        void *p = velo_region_alloc_aligned(r, 100, 64);
        TEST_ASSERT_NOT_NULL(pad);
        TEST_ASSERT_NOT_NULL(p);
        TEST_ASSERT_TRUE(is_aligned_to(p, 64));
        memset(p, i, 100);
    }
    TEST_ASSERT_TRUE(velo_region_capacity(r) >= velo_region_used(r));
    velo_region_destroy(r);
}

/* An allocation LARGER than the region's chunk gets a chunk sized to fit, and
 * it is still aligned — the growth path's own answer, not the fast path's. */
void
test_region_alloc_aligned_oversized(void)
{
    velo_region_t *r = velo_region_create(128);
    TEST_ASSERT_NOT_NULL(r);
    void *p = velo_region_alloc_aligned(r, (size_t)64 * 1024, 64);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(is_aligned_to(p, 64));
    memset(p, 0, (size_t)64 * 1024);
    TEST_ASSERT_TRUE(velo_region_capacity(r) >= (size_t)64 * 1024);
    velo_region_destroy(r);
}

/* An @p align at or below the arena's own is legal and simply costs nothing —
 * the documented contract, so a caller need not branch on the alignment it
 * wants. */
void
test_region_alloc_aligned_small_alignment(void)
{
    velo_region_t *r = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(r);
    void *p = velo_region_alloc_aligned(r, 8, 8);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(is_aligned_to(p, 8));
    velo_region_destroy(r);
}

/* NULL-safe, like every other region entry point. */
void
test_region_alloc_aligned_null_region(void)
{
    TEST_ASSERT_NULL(velo_region_alloc_aligned(NULL, 64, 64));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_region_alloc_aligned_basic);
    RUN_TEST(test_region_alloc_aligned_across_chunks);
    RUN_TEST(test_region_alloc_aligned_oversized);
    RUN_TEST(test_region_alloc_aligned_small_alignment);
    RUN_TEST(test_region_alloc_aligned_null_region);
    return UNITY_END();
}
