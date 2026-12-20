/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_bitops.c
 * @brief Unit tests for the 32-bit bit-field manipulation helpers.
 *
 * Covers both the unsafe macro variants (VELO_BIT_MASK32, VELO_GET_MASK32,
 * VELO_RESET_MASK32, VELO_SET_MASK32) and the safe inline function variants
 * (velo_safe_bit_mask32, velo_safe_get_mask32, velo_safe_reset_mask32,
 * velo_safe_set_mask32), including edge cases n=0 and n>=32.
 */

#include "unity.h"
#include "utils/bitops.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* ========================================================================== */
/* VELO_BIT_MASK32 */
/* ========================================================================== */

void
test_bit_mask32_single_bit(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000001UL, VELO_BIT_MASK32(0, 1));
    TEST_ASSERT_EQUAL_HEX32(0x00000080UL, VELO_BIT_MASK32(7, 1));
    TEST_ASSERT_EQUAL_HEX32(0x80000000UL, VELO_BIT_MASK32(31, 1));
}

void
test_bit_mask32_multi_bit(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000007UL, VELO_BIT_MASK32(0, 3));
    TEST_ASSERT_EQUAL_HEX32(0x000000F0UL, VELO_BIT_MASK32(4, 4));
    TEST_ASSERT_EQUAL_HEX32(0x0000FF00UL, VELO_BIT_MASK32(8, 8));
    TEST_ASSERT_EQUAL_HEX32(0xFFFF0000UL, VELO_BIT_MASK32(16, 16));
}

/* ========================================================================== */
/* VELO_GET_MASK32 */
/* ========================================================================== */

void
test_get_mask32_extracts_low_field(void)
{
    TEST_ASSERT_EQUAL_UINT32(0x5, VELO_GET_MASK32(0xAB5, 0, 4));
}

void
test_get_mask32_extracts_mid_field(void)
{
    /* bits [7:4] of 0xAB = 1010_1011 -> nibble at [7:4] = 0xA */
    TEST_ASSERT_EQUAL_UINT32(0xA, VELO_GET_MASK32(0xAB, 4, 4));
}

void
test_get_mask32_result_is_right_aligned(void)
{
    uint32_t word = 0x00070000UL;
    TEST_ASSERT_EQUAL_UINT32(7, VELO_GET_MASK32(word, 16, 3));
}

void
test_get_mask32_full_word(void)
{
    TEST_ASSERT_EQUAL_UINT32(0x12345678UL,
                             VELO_GET_MASK32(0x12345678UL, 0, 31));
}

/* ========================================================================== */
/* VELO_RESET_MASK32 */
/* ========================================================================== */

void
test_reset_mask32_clears_low_nibble(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xABCDABC0UL,
                            VELO_RESET_MASK32(0xABCDABCFUL, 0, 4));
}

void
test_reset_mask32_preserves_other_bits(void)
{
    uint32_t word = 0xFFFFFFFFUL;
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFF0FUL, VELO_RESET_MASK32(word, 4, 4));
}

void
test_reset_mask32_clears_high_bits(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x0000FFFFUL,
                            VELO_RESET_MASK32(0xFFFFFFFFUL, 16, 16));
}

/* ========================================================================== */
/* VELO_SET_MASK32 */
/* ========================================================================== */

void
test_set_mask32_writes_low_nibble(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000007UL,
                            VELO_SET_MASK32(0x00000000UL, 0, 4, 7));
}

void
test_set_mask32_overwrites_existing_value(void)
{
    /* 0x5F = 0101_1111; set bits [7:4] to 0xA -> 1010_1111 = 0xAF */
    TEST_ASSERT_EQUAL_HEX32(0x000000AFUL,
                            VELO_SET_MASK32(0x0000005FUL, 4, 4, 0xA));
}

void
test_set_mask32_masks_off_excess_val_bits(void)
{
    /* val=0xFF into a 4-bit field — only low 4 bits (0xF) should land */
    TEST_ASSERT_EQUAL_HEX32(0x0000000FUL,
                            VELO_SET_MASK32(0x00000000UL, 0, 4, 0xFF));
}

void
test_set_mask32_mid_field(void)
{
    uint32_t result = VELO_SET_MASK32(0x00000000UL, 8, 8, 0xAB);
    TEST_ASSERT_EQUAL_HEX32(0x0000AB00UL, result);
}

void
test_set_mask32_roundtrip_with_get(void)
{
    uint32_t word = 0x00000000UL;
    word = VELO_SET_MASK32(word, 0, 8, 0x12);
    word = VELO_SET_MASK32(word, 8, 8, 0x34);
    word = VELO_SET_MASK32(word, 16, 8, 0x56);
    word = VELO_SET_MASK32(word, 24, 7, 0x78);
    TEST_ASSERT_EQUAL_UINT32(0x12, VELO_GET_MASK32(word, 0, 8));
    TEST_ASSERT_EQUAL_UINT32(0x34, VELO_GET_MASK32(word, 8, 8));
    TEST_ASSERT_EQUAL_UINT32(0x56, VELO_GET_MASK32(word, 16, 8));
    TEST_ASSERT_EQUAL_UINT32(0x78, VELO_GET_MASK32(word, 24, 7));
}

/* ========================================================================== */
/* velo_safe_bit_mask32 — edge cases */
/* ========================================================================== */

void
test_safe_bit_mask32_zero_n_returns_zero(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000000UL, velo_safe_bit_mask32(0, 0));
    TEST_ASSERT_EQUAL_HEX32(0x00000000UL, velo_safe_bit_mask32(15, 0));
}

void
test_safe_bit_mask32_n_32_returns_all_ones(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFUL, velo_safe_bit_mask32(0, 32));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFUL, velo_safe_bit_mask32(0, 64));
}

void
test_safe_bit_mask32_normal(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x000000F0UL, velo_safe_bit_mask32(4, 4));
    TEST_ASSERT_EQUAL_HEX32(0x00FF0000UL, velo_safe_bit_mask32(16, 8));
}

/* ========================================================================== */
/* velo_safe_get_mask32 — edge cases */
/* ========================================================================== */

void
test_safe_get_mask32_zero_n_returns_zero(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, velo_safe_get_mask32(0xFFFFFFFFUL, 0, 0));
}

void
test_safe_get_mask32_start_out_of_range_returns_zero(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, velo_safe_get_mask32(0xFFFFFFFFUL, 32, 4));
}

void
test_safe_get_mask32_normal(void)
{
    TEST_ASSERT_EQUAL_UINT32(0xAB, velo_safe_get_mask32(0x0000AB00UL, 8, 8));
}

/* ========================================================================== */
/* velo_safe_reset_mask32 — edge cases */
/* ========================================================================== */

void
test_safe_reset_mask32_zero_n_no_change(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFUL,
                            velo_safe_reset_mask32(0xFFFFFFFFUL, 4, 0));
}

void
test_safe_reset_mask32_n_32_clears_all(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000000UL,
                            velo_safe_reset_mask32(0xFFFFFFFFUL, 0, 32));
}

void
test_safe_reset_mask32_normal(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xFFFF00FFUL,
                            velo_safe_reset_mask32(0xFFFFFFFFUL, 8, 8));
}

/* ========================================================================== */
/* velo_safe_set_mask32 — edge cases */
/* ========================================================================== */

void
test_safe_set_mask32_zero_n_no_change(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x12345678UL,
                            velo_safe_set_mask32(0x12345678UL, 4, 0, 0xF));
}

void
test_safe_set_mask32_n_32_sets_all(void)
{
    TEST_ASSERT_EQUAL_HEX32(
        0xFFFFFFFFUL, velo_safe_set_mask32(0x00000000UL, 0, 32, 0xFFFFFFFFUL));
}

void
test_safe_set_mask32_normal(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x0000CD00UL,
                            velo_safe_set_mask32(0x00000000UL, 8, 8, 0xCD));
}

void
test_safe_set_mask32_roundtrip_with_get(void)
{
    uint32_t word = 0xFFFFFFFFUL;
    word = velo_safe_set_mask32(word, 0, 8, 0x00);
    word = velo_safe_set_mask32(word, 8, 8, 0x00);
    TEST_ASSERT_EQUAL_UINT32(0x00, velo_safe_get_mask32(word, 0, 8));
    TEST_ASSERT_EQUAL_UINT32(0x00, velo_safe_get_mask32(word, 8, 8));
    TEST_ASSERT_EQUAL_UINT32(0xFF, velo_safe_get_mask32(word, 16, 8));
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_bit_mask32_single_bit);
    RUN_TEST(test_bit_mask32_multi_bit);

    RUN_TEST(test_get_mask32_extracts_low_field);
    RUN_TEST(test_get_mask32_extracts_mid_field);
    RUN_TEST(test_get_mask32_result_is_right_aligned);
    RUN_TEST(test_get_mask32_full_word);

    RUN_TEST(test_reset_mask32_clears_low_nibble);
    RUN_TEST(test_reset_mask32_preserves_other_bits);
    RUN_TEST(test_reset_mask32_clears_high_bits);

    RUN_TEST(test_set_mask32_writes_low_nibble);
    RUN_TEST(test_set_mask32_overwrites_existing_value);
    RUN_TEST(test_set_mask32_masks_off_excess_val_bits);
    RUN_TEST(test_set_mask32_mid_field);
    RUN_TEST(test_set_mask32_roundtrip_with_get);

    RUN_TEST(test_safe_bit_mask32_zero_n_returns_zero);
    RUN_TEST(test_safe_bit_mask32_n_32_returns_all_ones);
    RUN_TEST(test_safe_bit_mask32_normal);

    RUN_TEST(test_safe_get_mask32_zero_n_returns_zero);
    RUN_TEST(test_safe_get_mask32_start_out_of_range_returns_zero);
    RUN_TEST(test_safe_get_mask32_normal);

    RUN_TEST(test_safe_reset_mask32_zero_n_no_change);
    RUN_TEST(test_safe_reset_mask32_n_32_clears_all);
    RUN_TEST(test_safe_reset_mask32_normal);

    RUN_TEST(test_safe_set_mask32_zero_n_no_change);
    RUN_TEST(test_safe_set_mask32_n_32_sets_all);
    RUN_TEST(test_safe_set_mask32_normal);
    RUN_TEST(test_safe_set_mask32_roundtrip_with_get);

    return UNITY_END();
}
