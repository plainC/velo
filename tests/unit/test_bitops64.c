/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_bitops64.c
 * @brief `velo/bitops.h`: absolute values, and intrinsic-vs-software agreement.
 *
 * NOT to be confused with `test_bitops.c`, which covers the older
 * `include/utils/bitops.h` 32-bit MASK helpers — a different header that
 * happens to share a basename.
 *
 * Two kinds of assertion, and BOTH are needed. The absolute cases pin what each
 * operation MEANS (that `clz(0)` is 64 and not undefined, that `ffs` is
 * 1-based); the differential sweep pins the two arms against each other over a
 * corpus. Neither alone is enough: agreement between two identically-wrong
 * implementations proves nothing, and hand-written expectations cannot cover
 * enough of the input space to catch an off-by-one in a shift cascade.
 *
 * The software arms reach this file through `bitops_software.c`, which compiles
 * the header with its intrinsics disabled — otherwise the fallbacks are
 * unexecuted on every machine that has `__builtin_popcountll`.
 */

#include <stdint.h>

#include "velo/bitops.h"

#include "bitops_software.h"
#if defined(VELO_BITOPS_HAVE_MSVC_ARM)
#include "bitops_msvc.h"
#endif
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The corpus the differential sweep runs over: boundaries first (zero, one,
 * the sign bit, all-ones — where a shift cascade goes wrong), then structured
 * patterns, then a deterministic pseudo-random tail. Deterministic because a
 * failing sweep must be reproducible; the constants are SplitMix64's. */
#define VELO_BITOPS_CORPUS                                                     \
    640 /* 16 fixed + 64 single bits + 64 runs + 496 random */

static uint64_t
corpus_at(unsigned i)
{
    static const uint64_t fixed[] = {
        0ull,
        1ull,
        2ull,
        3ull,
        0x8000000000000000ull,
        0xffffffffffffffffull,
        0x7fffffffffffffffull,
        0x0123456789abcdefull,
        0xaaaaaaaaaaaaaaaaull,
        0x5555555555555555ull,
        0x00000000ffffffffull,
        0xffffffff00000000ull,
        0x0000000100000000ull,
        0x00000000000000ffull,
        0xff00000000000000ull,
        0x0000ffff0000ffffull,
    };
    if (i < sizeof fixed / sizeof fixed[0]) {
        return fixed[i];
    }
    /* Every single bit, then every low-bit run. Without these the random tail
     * below reaches only 17 of the 65 possible clz answers and 13 of 65 ctz
     * answers — a SplitMix64 word has 8 or fewer leading zeros ~99.6% of the
     * time, so it probes one end of the range and calls it coverage. */
    i -= (unsigned)(sizeof fixed / sizeof fixed[0]);
    if (i < 64u) {
        return 1ull << i;
    }
    if (i < 128u) {
        return (1ull << (i - 64u)) - 1ull;
    }
    /* SplitMix64 over the index: every bit width appears, and the sequence is
     * identical on every run and every platform. */
    uint64_t z = (uint64_t)i * 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

void
test_popcount_absolute_values(void)
{
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_popcount64(0));
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_popcount64(1));
    TEST_ASSERT_EQUAL_UINT(64, velo_bit_popcount64(UINT64_MAX));
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_popcount64(0x8000000000000000ull));
    TEST_ASSERT_EQUAL_UINT(32, velo_bit_popcount64(0xaaaaaaaaaaaaaaaaull));
    TEST_ASSERT_EQUAL_UINT(8, velo_bit_popcount64(0xffull));
}

/* Zero is the case the INTRINSICS leave undefined, so it is the case most
 * worth pinning: the header promises 64, and every caller may rely on it. */
void
test_clz_and_ctz_are_total_at_zero(void)
{
    TEST_ASSERT_EQUAL_UINT(64, velo_bit_clz64(0));
    TEST_ASSERT_EQUAL_UINT(64, velo_bit_ctz64(0));
    TEST_ASSERT_EQUAL_UINT(64, velo_bit_sw_clz64(0));
    TEST_ASSERT_EQUAL_UINT(64, velo_bit_sw_ctz64(0));
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_ffs64(0));
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_sw_ffs64(0));
}

void
test_clz_absolute_values(void)
{
    TEST_ASSERT_EQUAL_UINT(63, velo_bit_clz64(1));
    TEST_ASSERT_EQUAL_UINT(62, velo_bit_clz64(2));
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_clz64(0x8000000000000000ull));
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_clz64(UINT64_MAX));
    TEST_ASSERT_EQUAL_UINT(31, velo_bit_clz64(0x0000000100000000ull));
}

void
test_ctz_and_ffs_absolute_values(void)
{
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_ctz64(1));
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_ctz64(2));
    TEST_ASSERT_EQUAL_UINT(63, velo_bit_ctz64(0x8000000000000000ull));
    TEST_ASSERT_EQUAL_UINT(32, velo_bit_ctz64(0x0000000100000000ull));
    /* ffs is 1-BASED where ctz is 0-based — the whole reason both exist. */
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_ffs64(1));
    TEST_ASSERT_EQUAL_UINT(2, velo_bit_ffs64(2));
    TEST_ASSERT_EQUAL_UINT(64, velo_bit_ffs64(0x8000000000000000ull));
}

void
test_bswap_absolute_values(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x04030201u, velo_bit_bswap32(0x01020304u));
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, velo_bit_bswap32(0x00000000u));
    TEST_ASSERT_EQUAL_HEX32(0xffffffffu, velo_bit_bswap32(0xffffffffu));
    TEST_ASSERT_EQUAL_HEX64(0x0807060504030201ull,
                            velo_bit_bswap64(0x0102030405060708ull));
    /* An involution: swapping twice is the identity. */
    TEST_ASSERT_EQUAL_HEX64(
        0x0123456789abcdefull,
        velo_bit_bswap64(velo_bit_bswap64(0x0123456789abcdefull)));
}

void
test_parity_absolute_values(void)
{
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_parity64(0));
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_parity64(1));
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_parity64(3));
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_parity64(7));
    TEST_ASSERT_EQUAL_UINT(0, velo_bit_parity64(UINT64_MAX)); /* 64 bits */
    TEST_ASSERT_EQUAL_UINT(1, velo_bit_parity64(0x8000000000000000ull));
}

void
test_reverse_absolute_values(void)
{
    TEST_ASSERT_EQUAL_HEX64(0x8000000000000000ull, velo_bit_reverse64(1));
    TEST_ASSERT_EQUAL_HEX64(1ull, velo_bit_reverse64(0x8000000000000000ull));
    TEST_ASSERT_EQUAL_HEX64(0ull, velo_bit_reverse64(0));
    TEST_ASSERT_EQUAL_HEX64(UINT64_MAX, velo_bit_reverse64(UINT64_MAX));
    /* Also an involution, and the check that catches a half-done cascade. */
    TEST_ASSERT_EQUAL_HEX64(
        0x0123456789abcdefull,
        velo_bit_reverse64(velo_bit_reverse64(0x0123456789abcdefull)));
}

/* k == 0 and k == 64 are the UB-adjacent cases: the naive rotate identity
 * shifts by 64 there, which C leaves undefined. */
void
test_rotate_absolute_values(void)
{
    TEST_ASSERT_EQUAL_HEX64(1ull, velo_bit_rotl64(1, 0));
    TEST_ASSERT_EQUAL_HEX64(1ull, velo_bit_rotl64(1, 64));
    TEST_ASSERT_EQUAL_HEX64(1ull, velo_bit_rotr64(1, 0));
    TEST_ASSERT_EQUAL_HEX64(1ull, velo_bit_rotr64(1, 64));
    TEST_ASSERT_EQUAL_HEX64(2ull, velo_bit_rotl64(1, 1));
    TEST_ASSERT_EQUAL_HEX64(0x8000000000000000ull, velo_bit_rotr64(1, 1));
    TEST_ASSERT_EQUAL_HEX64(0x8000000000000000ull, velo_bit_rotl64(1, 63));
    /* PAST the modulus: 65 must behave as 1, not shift by 65 (UB) nor 0. */
    TEST_ASSERT_EQUAL_HEX64(2ull, velo_bit_rotl64(1, 65));
    TEST_ASSERT_EQUAL_HEX64(0x8000000000000000ull, velo_bit_rotr64(1, 65));
    TEST_ASSERT_EQUAL_HEX64(1ull, velo_bit_rotl64(1, 128));
    /* Opposite directions compose back to the identity. */
    TEST_ASSERT_EQUAL_HEX64(
        0x0123456789abcdefull,
        velo_bit_rotr64(velo_bit_rotl64(0x0123456789abcdefull, 17), 17));
}

/* THE DIFFERENTIAL: the intrinsic arm and the portable arm must agree on every
 * corpus value, for every operation. This is what makes the fallbacks real
 * code rather than untested prose. */
void
test_intrinsic_and_software_arms_agree(void)
{
    for (unsigned i = 0; i < VELO_BITOPS_CORPUS; i++) {
        uint64_t x = corpus_at(i);
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_popcount64(x),
                               velo_bit_popcount64(x));
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_clz64(x), velo_bit_clz64(x));
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_ctz64(x), velo_bit_ctz64(x));
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_ffs64(x), velo_bit_ffs64(x));
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_parity64(x), velo_bit_parity64(x));
        TEST_ASSERT_EQUAL_HEX32(velo_bit_sw_bswap32((uint32_t)x),
                                velo_bit_bswap32((uint32_t)x));
        TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_bswap64(x), velo_bit_bswap64(x));
        TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_reverse64(x),
                                velo_bit_reverse64(x));
        /* Every shift distance, including the 0/64 wrap ends. */
        for (unsigned k = 0; k <= 64; k++) {
            TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_rotl64(x, k),
                                    velo_bit_rotl64(x, k));
            TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_rotr64(x, k),
                                    velo_bit_rotr64(x, k));
        }
    }
}

/* The identities that hold for every word, checked against the corpus rather
 * than against a second implementation — so a shared misconception in both
 * arms still fails here. */
void
test_algebraic_identities_hold(void)
{
    for (unsigned i = 0; i < VELO_BITOPS_CORPUS; i++) {
        uint64_t x = corpus_at(i);
        unsigned pop = velo_bit_popcount64(x);
        TEST_ASSERT_EQUAL_UINT(pop & 1u, velo_bit_parity64(x));
        TEST_ASSERT_EQUAL_UINT(64u - pop, velo_bit_popcount64(~x));
        TEST_ASSERT_EQUAL_HEX64(x, velo_bit_reverse64(velo_bit_reverse64(x)));
        TEST_ASSERT_EQUAL_HEX64(x, velo_bit_bswap64(velo_bit_bswap64(x)));
        /* A reversed word's leading zeros are the original's trailing ones. */
        TEST_ASSERT_EQUAL_UINT(velo_bit_ctz64(x),
                               velo_bit_clz64(velo_bit_reverse64(x)));
        /* THE ROTATES HAVE NO SECOND IMPLEMENTATION to differ from on a GNU
         * build — bitops_software.c compiles identical code for them — so
         * these are the only coverage the modulo-64 contract has.
         *
         * AND ON x86 THEY CANNOT FAIL, which is worth stating rather than
         * discovering: the ISA masks a shift count to 6 bits, so `x << 65`
         * already behaves as `x << 1` and deleting `k &= 63u` from the header
         * leaves every assertion below true. MEASURED — the plant passes 11/11
         * here. They still earn their place: the contract is real on an ISA
         * that does NOT mask (AArch64 yields 0), and they document the intent.
         * The detector for the UB itself is a sanitizer, and this file is
         * clean under it today:
         *
         *   gcc -std=c11 -fsanitize=undefined -fno-sanitize-recover=all \
         *       -Iinclude -Itests -Itests/vendor -Itests/unit \
         *       tests/unit/test_bitops64.c tests/unit/bitops_software.c \
         *       tests/vendor/unity.c -o /tmp/ubsan_bitops && /tmp/ubsan_bitops
         *
         * With the guard deleted that reports "shift exponent 64 is too large"
         * at bitops.h's rotate. The ladder does not build this under UBSan
         * (the box is CPU-bound and CLAUDE.md declines new build rungs), so
         * that command is the pin — run it if you touch the rotates. */
        for (unsigned k = 0; k <= 64; k++) {
            TEST_ASSERT_EQUAL_HEX64(velo_bit_rotl64(x, k),
                                    velo_bit_rotl64(x, k + 64u));
            TEST_ASSERT_EQUAL_HEX64(velo_bit_rotr64(x, k),
                                    velo_bit_rotr64(x, k + 64u));
            TEST_ASSERT_EQUAL_HEX64(x,
                                    velo_bit_rotr64(velo_bit_rotl64(x, k), k));
            /* Composition: rotating twice is rotating by the sum. */
            TEST_ASSERT_EQUAL_HEX64(velo_bit_rotl64(x, k + 7u),
                                    velo_bit_rotl64(velo_bit_rotl64(x, k), 7));
        }
        if (x != 0) {
            /* The set bits all lie inside [ctz, 63 - clz]. */
            TEST_ASSERT_TRUE(velo_bit_ctz64(x) + velo_bit_clz64(x) <= 63u);
            TEST_ASSERT_EQUAL_UINT(velo_bit_ctz64(x) + 1u, velo_bit_ffs64(x));
        }
    }
}

/* THE MSVC ARM, executed. Present only on a MinGW build (which supplies
 * <intrin.h> without being MSVC), where bitops_msvc.c compiles the arm the
 * maintainer's build uses. On MSVC itself this is unnecessary — there the
 * intrinsics ARE velo_bit_*, already covered by the differential above. */
void
test_msvc_arm_agrees_with_software(void)
{
#if defined(VELO_BITOPS_HAVE_MSVC_ARM)
    for (unsigned i = 0; i < VELO_BITOPS_CORPUS; i++) {
        uint64_t x = corpus_at(i);
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_popcount64(x),
                               velo_bit_msvc_popcount64(x));
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_clz64(x), velo_bit_msvc_clz64(x));
        TEST_ASSERT_EQUAL_UINT(velo_bit_sw_ctz64(x), velo_bit_msvc_ctz64(x));
        TEST_ASSERT_EQUAL_HEX32(velo_bit_sw_bswap32((uint32_t)x),
                                velo_bit_msvc_bswap32((uint32_t)x));
        TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_bswap64(x),
                                velo_bit_msvc_bswap64(x));
        for (unsigned k = 0; k <= 64; k++) {
            TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_rotl64(x, k),
                                    velo_bit_msvc_rotl64(x, k));
            TEST_ASSERT_EQUAL_HEX64(velo_bit_sw_rotr64(x, k),
                                    velo_bit_msvc_rotr64(x, k));
        }
    }
#else
    TEST_IGNORE_MESSAGE("no <intrin.h> on this build: the MSVC arm is compiled "
                        "and run by the MinGW/wine build instead");
#endif
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_popcount_absolute_values);
    RUN_TEST(test_clz_and_ctz_are_total_at_zero);
    RUN_TEST(test_clz_absolute_values);
    RUN_TEST(test_ctz_and_ffs_absolute_values);
    RUN_TEST(test_bswap_absolute_values);
    RUN_TEST(test_parity_absolute_values);
    RUN_TEST(test_reverse_absolute_values);
    RUN_TEST(test_rotate_absolute_values);

    RUN_TEST(test_intrinsic_and_software_arms_agree);
    RUN_TEST(test_algebraic_identities_hold);
    RUN_TEST(test_msvc_arm_agrees_with_software);

    return UNITY_END();
}
