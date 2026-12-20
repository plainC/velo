/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_bitlang.c
 * @brief `velo/lang/bitlang.h` — the `bits` module's boundary layer, pinned by
 *        ABSOLUTE values.
 *
 * THIS FILE EXISTS BECAUSE THE PARITY CASES CANNOT COVER IT. A `@native`
 * builtin makes both backends call the SAME C function — the VM through the
 * registry row's `fn`, the C backend through a direct call to its `cname` — so
 * `assert_codegen_loaded`, which diffs one backend against the other, is blind
 * by construction to a wrong BODY here: the answer is wrong identically on
 * each side and the diff stays silent. (A row whose `fn` and `cname` DISAGREE
 * does diverge, and the parity cases do catch that.)
 *
 * Measured, not assumed: a review planted four mutations in bitlang.h —
 * `bswap32` sign-extending, `bswap64` returning its argument, `bit_reverse`
 * returning its argument, and `rotr` calling the LEFT rotate — and every one
 * passed the whole codegen-parity suite and the system-test row. Each is
 * caught here.
 *
 * The values are absolute and hand-checked. Where a property is easier to
 * trust than a constant (an involution, a permutation preserving popcount) it
 * is asserted as well, but never INSTEAD: two of the planted mutations above
 * satisfy an identity vacuously.
 */

#include <stdint.h>

#include "velo/lang/bitlang.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* velo's `int` is a signed 64-bit two's complement, so -1 is all ones and
 * INT64_MIN is the sign bit alone. Both are ordinary inputs here, not edge
 * cases to be guarded — that totality is the header's promise. */
void
test_popcount_absolute(void)
{
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_popcount(0));
    TEST_ASSERT_EQUAL_INT64(8, velo_bitlang_popcount(255));
    TEST_ASSERT_EQUAL_INT64(64, velo_bitlang_popcount(-1));
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_popcount(INT64_MIN));
    TEST_ASSERT_EQUAL_INT64(32, velo_bitlang_popcount(6148914691236517205LL));
}

void
test_clz_ctz_ffs_absolute(void)
{
    TEST_ASSERT_EQUAL_INT64(64, velo_bitlang_clz(0));
    TEST_ASSERT_EQUAL_INT64(63, velo_bitlang_clz(1));
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_clz(INT64_MIN));
    TEST_ASSERT_EQUAL_INT64(53, velo_bitlang_clz(1024));

    TEST_ASSERT_EQUAL_INT64(64, velo_bitlang_ctz(0));
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_ctz(1));
    TEST_ASSERT_EQUAL_INT64(10, velo_bitlang_ctz(1024));
    TEST_ASSERT_EQUAL_INT64(63, velo_bitlang_ctz(INT64_MIN));

    /* ffs is 1-BASED and reserves 0 for "no bit set" — the whole reason it
     * exists beside ctz, and the one place the two must not be interchanged. */
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_ffs(0));
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_ffs(1));
    TEST_ASSERT_EQUAL_INT64(11, velo_bitlang_ffs(1024));
    TEST_ASSERT_EQUAL_INT64(64, velo_bitlang_ffs(INT64_MIN));
}

void
test_parity_absolute(void)
{
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_parity(0));
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_parity(1));
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_parity(3));
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_parity(7));
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_parity(-1)); /* 64 bits: even */
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_parity(INT64_MIN));
}

/* PLANTED AND CAUGHT: `return x;` here passed every parity case. */
void
test_bit_reverse_absolute(void)
{
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_reverse(0));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, velo_bitlang_reverse(1));
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_reverse(INT64_MIN));
    TEST_ASSERT_EQUAL_INT64(-1, velo_bitlang_reverse(-1));
    TEST_ASSERT_EQUAL_INT64(0x00000000000000ffLL,
                            velo_bitlang_reverse(0xff00000000000000ULL));
}

/* PLANTED AND CAUGHT: sign-extending bswap32, and bswap64 as the identity.
 * The sign-extension one is why the absolute below is a POSITIVE constant —
 * bswap32 keeps the low 32 bits and zero-extends, so it never returns a
 * negative, which is precisely what a mutation breaks. */
void
test_bswap_absolute(void)
{
    TEST_ASSERT_EQUAL_INT64(0x04030201LL, velo_bitlang_bswap32(0x01020304LL));
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_bswap32(0));
    TEST_ASSERT_EQUAL_INT64(4294967295LL, velo_bitlang_bswap32(-1));
    /* The high half is DISCARDED, not preserved: two inputs differing only
     * above bit 31 give the same answer. */
    TEST_ASSERT_EQUAL_INT64(velo_bitlang_bswap32(0x01020304LL),
                            velo_bitlang_bswap32(0x7fffffff01020304LL));

    TEST_ASSERT_EQUAL_INT64(0x0807060504030201LL,
                            velo_bitlang_bswap64(0x0102030405060708LL));
    TEST_ASSERT_EQUAL_INT64(72057594037927936LL, velo_bitlang_bswap64(1));
    TEST_ASSERT_EQUAL_INT64(0, velo_bitlang_bswap64(0));
    TEST_ASSERT_EQUAL_INT64(-1, velo_bitlang_bswap64(-1));
}

/* PLANTED AND CAUGHT: rotr calling the LEFT rotate. The two are distinguished
 * only by an asymmetric input — 1 rotated either way lands somewhere
 * different, while -1 and 0 are fixed points for both. */
void
test_rotate_absolute(void)
{
    TEST_ASSERT_EQUAL_INT64(2, velo_bitlang_rotl(1, 1));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, velo_bitlang_rotr(1, 1));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, velo_bitlang_rotl(1, 63));
    TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_rotl(INT64_MIN, 1));
    TEST_ASSERT_EQUAL_INT64(-1152921504606846961LL, velo_bitlang_rotl(255, 60));
    TEST_ASSERT_EQUAL_INT64(-1, velo_bitlang_rotr(-1, 5));

    /* The distance is taken modulo 64, INCLUDING a negative one — the property
     * that had to survive rotl moving out of velo, where `k & 63` was written
     * explicitly. */
    for (int64_t k = 0; k <= 64; k++) {
        TEST_ASSERT_EQUAL_INT64(
            velo_bitlang_rotl(0x0123456789abcdefLL, k),
            velo_bitlang_rotl(0x0123456789abcdefLL, k + 64));
        TEST_ASSERT_EQUAL_INT64(
            velo_bitlang_rotl(0x0123456789abcdefLL, k),
            velo_bitlang_rotl(0x0123456789abcdefLL, k - 64));
        /* rotr is rotl's inverse at every distance. */
        TEST_ASSERT_EQUAL_INT64(
            0x0123456789abcdefLL,
            velo_bitlang_rotr(velo_bitlang_rotl(0x0123456789abcdefLL, k), k));
    }
}

/* Properties that hold for every word, over a corpus that reaches every
 * possible clz/ctz answer — the middle distances a hand-picked list misses. */
void
test_properties_over_corpus(void)
{
    for (int i = 0; i < 64; i++) {
        int64_t single = (int64_t)(1ULL << i);
        int64_t run = (int64_t)((1ULL << i) - 1ULL);

        TEST_ASSERT_EQUAL_INT64(1, velo_bitlang_popcount(single));
        TEST_ASSERT_EQUAL_INT64(63 - i, velo_bitlang_clz(single));
        TEST_ASSERT_EQUAL_INT64(i, velo_bitlang_ctz(single));
        TEST_ASSERT_EQUAL_INT64(i + 1, velo_bitlang_ffs(single));
        TEST_ASSERT_EQUAL_INT64(i, velo_bitlang_popcount(run));

        /* A rotate PERMUTES bits, so it never changes how many are set. */
        for (int64_t k = 0; k <= 64; k += 7) {
            TEST_ASSERT_EQUAL_INT64(
                1, velo_bitlang_popcount(velo_bitlang_rotl(single, k)));
        }
        /* Both swaps and the reverse are involutions. */
        TEST_ASSERT_EQUAL_INT64(
            single, velo_bitlang_bswap64(velo_bitlang_bswap64(single)));
        TEST_ASSERT_EQUAL_INT64(
            single, velo_bitlang_reverse(velo_bitlang_reverse(single)));
    }
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_popcount_absolute);
    RUN_TEST(test_clz_ctz_ffs_absolute);
    RUN_TEST(test_parity_absolute);
    RUN_TEST(test_bit_reverse_absolute);
    RUN_TEST(test_bswap_absolute);
    RUN_TEST(test_rotate_absolute);
    RUN_TEST(test_properties_over_corpus);

    return UNITY_END();
}
