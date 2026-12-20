/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_csprng.c
 * @brief Property tests for the OS entropy source (velo_os_random_u64,
 *        velo_os_random_bytes).
 *
 * A CSPRNG cannot be tested by value (it is non-deterministic), only by
 * property: the source is LIVE (successive draws differ) and DELIVERS ALL BITS
 * (no byte lane is stuck at zero). The `secrets` module's higher-level
 * invariants (in-range draws, unbiased spread) are pinned by the domain.velo
 * parity/codegen cases; this exercises the C primitive directly.
 */

#include <stdint.h>
#include <string.h>

#include "velo/csprng.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Three successive draws being identical is ~2^-128 — so if they are, the
 * source is not live (a stub returning a constant). */
void
test_entropy_is_live(void)
{
    int64_t a = velo_os_random_u64();
    int64_t b = velo_os_random_u64();
    int64_t c = velo_os_random_u64();
    TEST_ASSERT_FALSE(a == b && b == c);
}

/* OR forty draws together: a given bit staying 0 across all forty is ~2^-40, so
 * even across 64 bits the chance any lane never sets is ~64*2^-40 ~ 6e-11 — a
 * set-everywhere result confirms the source fills the whole 64-bit word, not
 * just a low lane, without a realistic flake. */
void
test_entropy_covers_all_bits(void)
{
    uint64_t acc = 0;
    for (int i = 0; i < 40; i++) {
        acc |= (uint64_t)velo_os_random_u64();
    }
    TEST_ASSERT_EQUAL_HEX64(UINT64_MAX, acc);
}

/* The byte source fills exactly the bytes asked for, every lane of an odd
 * length (Windows draws 32 bits at a time, getrandom may return short): 64
 * draws of 37 bytes ORed set every bit of every byte (a bit missed by all
 * 64 is ~37*8*2^-64), and the canary bytes around the span stay put. */
void
test_random_bytes_fill_exactly(void)
{
    unsigned char acc[37] = {0};
    for (int i = 0; i < 64; i++) {
        unsigned char buf[39];
        memset(buf, 0xA5, sizeof buf);
        velo_os_random_bytes(buf + 1, 37);
        TEST_ASSERT_EQUAL_HEX8(0xA5, buf[0]);
        TEST_ASSERT_EQUAL_HEX8(0xA5, buf[38]);
        for (int j = 0; j < 37; j++) {
            acc[j] |= buf[1 + j];
        }
    }
    for (int j = 0; j < 37; j++) {
        TEST_ASSERT_EQUAL_HEX8(0xFF, acc[j]);
    }
    velo_os_random_bytes(acc, 0); /* zero bytes: a no-op, not a fault */
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_entropy_is_live);
    RUN_TEST(test_entropy_covers_all_bits);
    RUN_TEST(test_random_bytes_fill_exactly);
    return UNITY_END();
}
