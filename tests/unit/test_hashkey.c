/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_hashkey.c
 * @brief The keyed-hash seam (velo/hashkey.h): the FAST level's values are
 *        the ones every keyed container and `hash()` had before the seam, a
 *        VELO_HASH_SEED value parses or is refused, a seed fixes the key, and
 *        the keyed level is SipHash-1-3 under the process key.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h> /* getenv, setenv */
#include <string.h> /* memcpy, strlen */

#include "velo/hashkey.h"
#include "velo/lang/cgkeyed.h"

#include "test_helpers.h"
#include "unity.h"

void
setUp(void)
{
    velo_hash_setup(VELO_HASH_FAST, false, 0);
}

void
tearDown(void)
{
    velo_hash_setup(VELO_HASH_FAST, false, 0);
}

/* FAST is the pre-seam hash, bit for bit: `hash()` output and every golden
 * that prints one depend on it. */
void
test_fast_values_are_unchanged(void)
{
    TEST_ASSERT_EQUAL_HEX64(0x14650fb0739d0383ULL,
                            (uint64_t)velo_hash_bytes("", 0));
    TEST_ASSERT_EQUAL_HEX64(0x44bd8ad473cd9906ULL,
                            (uint64_t)velo_hash_bytes("a", 1));
    TEST_ASSERT_EQUAL_HEX64(0x2de036563488b1fbULL,
                            (uint64_t)velo_hash_bytes("velo", 4));
    TEST_ASSERT_EQUAL_HEX64(0xe220a8397b1dcdafULL, (uint64_t)velo_hash_i64(0));
    TEST_ASSERT_EQUAL_HEX64(0x63033b0ca389c35aULL, (uint64_t)velo_hash_i64(5));
}

void
test_seed_parse(void)
{
    uint64_t v = 7;
    TEST_ASSERT_TRUE(velo_hash_parse_seed("0", &v));
    TEST_ASSERT_EQUAL_UINT64(0, v);
    TEST_ASSERT_TRUE(velo_hash_parse_seed("18446744073709551615", &v));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, v);
    v = 7;
    TEST_ASSERT_FALSE(velo_hash_parse_seed("18446744073709551616", &v));
    TEST_ASSERT_FALSE(velo_hash_parse_seed("", &v));
    TEST_ASSERT_FALSE(velo_hash_parse_seed("-1", &v));
    TEST_ASSERT_FALSE(velo_hash_parse_seed("12x", &v));
    TEST_ASSERT_FALSE(velo_hash_parse_seed(" 1", &v));
    TEST_ASSERT_FALSE(velo_hash_parse_seed(NULL, &v));
    TEST_ASSERT_EQUAL_UINT64(7, v); /* a refused value leaves @p out alone */
}

/* A seed gives the same key every time, two seeds two keys; without a seed a
 * keyed level draws its key from the OS. */
void
test_seed_fixes_the_key(void)
{
    velo_hash_setup(VELO_HASH_PROCESS, true, 1);
    TEST_ASSERT_TRUE(velo_hash_state.fixed);
    uint64_t a0 = velo_hash_state.k0;
    uint64_t a1 = velo_hash_state.k1;
    velo_hash_setup(VELO_HASH_PROCESS, true, 1);
    TEST_ASSERT_EQUAL_HEX64(a0, velo_hash_state.k0);
    TEST_ASSERT_EQUAL_HEX64(a1, velo_hash_state.k1);
    velo_hash_setup(VELO_HASH_PROCESS, true, 2);
    TEST_ASSERT_FALSE(velo_hash_state.k0 == a0 && velo_hash_state.k1 == a1);
    velo_hash_setup(VELO_HASH_PROCESS, false, 0);
    TEST_ASSERT_FALSE(velo_hash_state.fixed);
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_PROCESS, velo_hash_state.level);
    uint64_t r0 = velo_hash_state.k0;
    uint64_t r1 = velo_hash_state.k1;
    velo_hash_setup(VELO_HASH_PROCESS, false, 0);
    TEST_ASSERT_FALSE(velo_hash_state.k0 == r0 && velo_hash_state.k1 == r1);
}

/* The state main saw, before setUp first resets it. */
static velo_hash_state_t g_startup;

/* The load-time constructor ran velo_hash_init before main: ready, at
 * VELO_HASH's level, PROCESS when it is unset. */
void
test_startup_is_keyed(void)
{
    velo_hash_level_t want = VELO_HASH_PROCESS;
    const char *word = getenv("VELO_HASH");
    if (word != NULL && *word != '\0') {
        (void)velo_hash_parse_level(word, &want);
    }
    TEST_ASSERT_TRUE(g_startup.ready);
    TEST_ASSERT_EQUAL_INT32(want, g_startup.level);
}

/* VELO_HASH's words, exactly; anything else is refused. */
void
test_level_parse(void)
{
    velo_hash_level_t l = VELO_HASH_PROCESS;
    TEST_ASSERT_TRUE(velo_hash_parse_level("fast", &l));
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_FAST, l);
    TEST_ASSERT_TRUE(velo_hash_parse_level("container", &l));
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_CONTAINER, l);
    TEST_ASSERT_TRUE(velo_hash_parse_level("process", &l));
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_PROCESS, l);
    TEST_ASSERT_FALSE(velo_hash_parse_level("Fast", &l));
    TEST_ASSERT_FALSE(velo_hash_parse_level("", &l));
    TEST_ASSERT_FALSE(velo_hash_parse_level("process ", &l));
    TEST_ASSERT_FALSE(velo_hash_parse_level(NULL, &l));
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_PROCESS, l); /* refused: untouched */
}

/* SipHash-1-3 against CPython's own (`PYTHONHASHSEED=0` hashes bytes under
 * the all-zero key) and, under the reference key 00..0f, against a reference
 * implementation that reproduces the SipHash paper's 2-4 vector. */
void
test_siphash13_vectors(void)
{
    TEST_ASSERT_EQUAL_INT64(-4594863902769663758LL,
                            velo_hash_siphash13(0, 0, "abc", 3));
    TEST_ASSERT_EQUAL_INT64(-7712962755478248686LL,
                            velo_hash_siphash13(0, 0, "abcdefghijklmnop", 16));
    unsigned char m[64];
    for (size_t i = 0; i < sizeof m; i++) {
        m[i] = (unsigned char)i;
    }
    const uint64_t k0 = 0x0706050403020100ULL;
    const uint64_t k1 = 0x0f0e0d0c0b0a0908ULL;
    TEST_ASSERT_EQUAL_HEX64(0xabac0158050fc4dcULL,
                            (uint64_t)velo_hash_siphash13(k0, k1, m, 0));
    TEST_ASSERT_EQUAL_HEX64(0xd320d86d2a519956ULL,
                            (uint64_t)velo_hash_siphash13(k0, k1, m, 15));
    TEST_ASSERT_EQUAL_HEX64(0xf17997ec4b4a6065ULL,
                            (uint64_t)velo_hash_siphash13(k0, k1, m, 64));
}

/* PROCESS hashes str / bytes by SipHash-1-3 under the process key and an
 * int by the keyed add-then-multiply step and the splitmix64 finaliser:
 * mix64((v + k0) * (k1 | 1)). FAST is untouched by the key. */
void
test_process_level_hashes(void)
{
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    velo_hash_state.k0 = 0;
    velo_hash_state.k1 = 0;
    velo_hash_set_level(VELO_HASH_PROCESS); /* re-derives the int step words */
    TEST_ASSERT_EQUAL_INT64(-4594863902769663758LL, velo_hash_bytes("abc", 3));
    /* key zero: (5 + 0) * 1 = 5, the FAST hash of 5 */
    TEST_ASSERT_EQUAL_HEX64(0x63033b0ca389c35aULL, (uint64_t)velo_hash_i64(5));
    velo_hash_state.k0 = 1;
    velo_hash_state.k1 = 2; /* forced odd: 3 */
    velo_hash_set_level(VELO_HASH_PROCESS);
    TEST_ASSERT_EQUAL_INT64(velo_hash_mix64(18), velo_hash_i64(5));
    TEST_ASSERT_EQUAL_INT64(velo_hash_mix64((int64_t)(UINT64_MAX * 3u)),
                            velo_hash_i64(-2));
    velo_hash_setup(VELO_HASH_FAST, false, 0);
    TEST_ASSERT_EQUAL_HEX64(0x63033b0ca389c35aULL, (uint64_t)velo_hash_i64(5));
}

/* A hand-written __hash__ is the table hash as it is at FAST and is
 * post-mixed at PROCESS. */
void
test_struct_hash_post_mix_by_level(void)
{
    velo_hash_setup(VELO_HASH_FAST, false, 0);
    TEST_ASSERT_EQUAL_INT64(13, velo_cgkeyed_struct_hash(13));
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    TEST_ASSERT_EQUAL_INT64(velo_hash_keyed_mix64(13),
                            velo_cgkeyed_struct_hash(13));
    velo_hash_setup(VELO_HASH_FAST, false, 0);
}

/* CONTAINER hashes an int by SipHash-1-3 over its 8 little-endian bytes, so
 * velo_hash_i64 and the byte hash of the same 8 bytes agree. */
void
test_container_level_int_is_siphash(void)
{
    velo_hash_setup(VELO_HASH_CONTAINER, true, 0);
    velo_hash_state.k0 = 0;
    velo_hash_state.k1 = 0;
    TEST_ASSERT_EQUAL_INT64(-2652361773392756964LL, velo_hash_i64(5));
    velo_hash_state.k0 = 0x0706050403020100ULL;
    velo_hash_state.k1 = 0x0f0e0d0c0b0a0908ULL;
    TEST_ASSERT_EQUAL_HEX64(0x7013c1412987a291ULL, (uint64_t)velo_hash_i64(-7));
    const int64_t vs[] = {0, 1, -1, 5, INT64_MIN, INT64_MAX};
    for (size_t i = 0; i < sizeof vs / sizeof vs[0]; i++) {
        unsigned char le[8];
        for (size_t j = 0; j < 8; j++) {
            le[j] = (unsigned char)((uint64_t)vs[i] >> (8 * j));
        }
        TEST_ASSERT_EQUAL_INT64(velo_hash_bytes(le, 8), velo_hash_i64(vs[i]));
    }
    velo_hash_setup(VELO_HASH_FAST, false, 0);
}

/* velo_hash_init runs once: the load-time constructor already did, at
 * PROCESS, so a second call (main's) changes neither the level nor the key. */
void
test_init_runs_once(void)
{
    velo_hash_setup(VELO_HASH_PROCESS, true, 3);
    uint64_t k0 = velo_hash_state.k0;
    velo_hash_init();
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_PROCESS, velo_hash_state.level);
    TEST_ASSERT_EQUAL_HEX64(k0, velo_hash_state.k0);
}

/* velo_hash_set_level keeps the key it finds (a seeded one stays the seed's)
 * and draws one only when the state has none: FAST with no seed. */
void
test_set_level_keeps_or_draws_the_key(void)
{
    velo_hash_setup(VELO_HASH_PROCESS, true, 9);
    const velo_hash_state_t seeded = velo_hash_state;
    velo_hash_set_level(VELO_HASH_CONTAINER);
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_CONTAINER, velo_hash_state.level);
    TEST_ASSERT_TRUE(velo_hash_state.fixed);
    TEST_ASSERT_EQUAL_HEX64(seeded.k0, velo_hash_state.k0);
    TEST_ASSERT_EQUAL_HEX64(seeded.k1, velo_hash_state.k1);
    velo_hash_set_level(VELO_HASH_FAST);
    TEST_ASSERT_EQUAL_INT64(velo_hash_mix64(5), velo_hash_i64(5));
    velo_hash_set_level(VELO_HASH_PROCESS);
    TEST_ASSERT_EQUAL_HEX64(seeded.k0, velo_hash_state.k0);
    velo_hash_setup(VELO_HASH_FAST, false, 0);
    TEST_ASSERT_EQUAL_HEX64(0, velo_hash_state.k0 | velo_hash_state.k1);
    velo_hash_set_level(VELO_HASH_PROCESS);
    TEST_ASSERT_EQUAL_INT32(VELO_HASH_PROCESS, velo_hash_state.level);
    TEST_ASSERT_FALSE(velo_hash_state.fixed);
    TEST_ASSERT_TRUE((velo_hash_state.k0 | velo_hash_state.k1) != 0);
}

/* An emitted program's build-time level applies unless VELO_HASH names a
 * level: unset, empty and malformed values leave the build's level. */
void
test_build_level_yields_to_velo_hash(void)
{
    const char *had = getenv("VELO_HASH");
    char keep[32] = "";
    bool kept = had != NULL && strlen(had) < sizeof keep;
    if (kept) {
        memcpy(keep, had, strlen(had) + 1);
    }
    static const struct {
        const char *value; /* NULL: unset */
        int32_t want;
    } rows[] = {{NULL, VELO_HASH_FAST},
                {"", VELO_HASH_FAST},
                {"bogus", VELO_HASH_FAST},
                {"container", VELO_HASH_PROCESS}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        if (rows[i].value == NULL) {
            (void)unsetenv("VELO_HASH");
        } else {
            (void)setenv("VELO_HASH", rows[i].value, 1);
        }
        velo_hash_setup(VELO_HASH_PROCESS, true, 0);
        velo_hash_set_build_level(VELO_HASH_FAST);
        TEST_ASSERT_EQUAL_INT32(rows[i].want, velo_hash_state.level);
    }
    if (kept) {
        (void)setenv("VELO_HASH", keep, 1);
    } else {
        (void)unsetenv("VELO_HASH");
    }
}

int
main(void)
{
    g_startup = velo_hash_state;
    UNITY_BEGIN();
    RUN_TEST(test_startup_is_keyed);
    RUN_TEST(test_fast_values_are_unchanged);
    RUN_TEST(test_seed_parse);
    RUN_TEST(test_level_parse);
    RUN_TEST(test_seed_fixes_the_key);
    RUN_TEST(test_siphash13_vectors);
    RUN_TEST(test_process_level_hashes);
    RUN_TEST(test_struct_hash_post_mix_by_level);
    RUN_TEST(test_container_level_int_is_siphash);
    RUN_TEST(test_init_runs_once);
    RUN_TEST(test_set_level_keeps_or_draws_the_key);
    RUN_TEST(test_build_level_yields_to_velo_hash);
    return UNITY_END();
}
