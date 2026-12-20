/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_utf8.c
 * @brief Unit tests for the shared UTF-8 codec (velo/lang/utf8.h).
 *
 * The codec is the leaf both domain.velo backends bridge `str` (UTF-8 bytes)
 * and `char` (a Unicode scalar value) through, so encode/decode must be exact
 * and reject every ill-formed sequence identically. Also the only compile of
 * the header-only utf8.h.
 */

#include <string.h>

#include "velo/lang/utf8.h"

#include "unity.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* Encode @p cp, decode it back, and assert an exact round-trip. */
static void
assert_roundtrip(int64_t cp)
{
    char buf[4];
    int n = velo_utf8_encode(cp, buf);
    TEST_ASSERT_TRUE_MESSAGE(n >= 1 && n <= 4, "encode a scalar value");
    int64_t out = -1;
    int m = velo_utf8_decode(buf, (size_t)n, 0, &out);
    TEST_ASSERT_EQUAL_INT(n, m);
    TEST_ASSERT_EQUAL_INT64(cp, out);
}

void
test_roundtrip_boundaries(void)
{
    const int64_t cps[] = {0,          0x7F,       0x80,    0x7FF,
                           0x800,      0xFFFF,     0x10000, 0x10FFFF,
                           0x41 /*A*/, 0xE9 /*é*/, 0x1F600 /*😀*/};
    for (size_t i = 0; i < sizeof cps / sizeof cps[0]; i++) {
        assert_roundtrip(cps[i]);
    }
}

void
test_encode_lengths(void)
{
    char b[4];
    TEST_ASSERT_EQUAL_INT(1, velo_utf8_encode(0x7F, b));
    TEST_ASSERT_EQUAL_INT(2, velo_utf8_encode(0x80, b));
    TEST_ASSERT_EQUAL_INT(2, velo_utf8_encode(0x7FF, b));
    TEST_ASSERT_EQUAL_INT(3, velo_utf8_encode(0x800, b));
    TEST_ASSERT_EQUAL_INT(3, velo_utf8_encode(0xFFFF, b));
    TEST_ASSERT_EQUAL_INT(4, velo_utf8_encode(0x10000, b));
    TEST_ASSERT_EQUAL_INT(4, velo_utf8_encode(0x10FFFF, b));
}

void
test_encode_rejects_non_scalar(void)
{
    char b[4];
    TEST_ASSERT_EQUAL_INT(0, velo_utf8_encode(-1, b));
    TEST_ASSERT_EQUAL_INT(0, velo_utf8_encode(0xD800, b)); /* surrogate */
    TEST_ASSERT_EQUAL_INT(0, velo_utf8_encode(0xDFFF, b));
    TEST_ASSERT_EQUAL_INT(0, velo_utf8_encode(0x110000, b)); /* > max */
}

/* Assert the byte sequence is REJECTED by the decoder. */
static void
assert_bad(const char *s, size_t len)
{
    int64_t out;
    TEST_ASSERT_EQUAL_INT(0, velo_utf8_decode(s, len, 0, &out));
}

void
test_decode_rejects_illformed(void)
{
    assert_bad("\x80", 1);             /* lone continuation byte */
    assert_bad("\xF8", 1);             /* 0xF8 lead (5-byte, illegal) */
    assert_bad("\xFF", 1);             /* 0xFF */
    assert_bad("\xC2", 1);             /* truncated 2-byte */
    assert_bad("\xE0\x80", 2);         /* truncated 3-byte */
    assert_bad("\xC0\x80", 2);         /* overlong NUL */
    assert_bad("\xE0\x80\x80", 3);     /* overlong 3-byte */
    assert_bad("\xF0\x80\x80\x80", 4); /* overlong 4-byte */
    assert_bad("\xED\xA0\x80", 3);     /* surrogate D800 */
    assert_bad("\xF4\x90\x80\x80", 4); /* > 0x10FFFF */
    assert_bad("\xC2\x20", 2);         /* second byte not a continuation */
}

void
test_count(void)
{
    /* "a" + "é" (2 bytes) + "😀" (4 bytes) = 3 code points, 7 bytes. */
    const char *s = "a\xC3\xA9\xF0\x9F\x98\x80";
    TEST_ASSERT_EQUAL_INT64(3, velo_utf8_count(s, strlen(s)));
    TEST_ASSERT_EQUAL_INT64(0, velo_utf8_count("", 0));
    TEST_ASSERT_EQUAL_INT64(-1, velo_utf8_count("\xC0", 1)); /* invalid -> -1 */
}

/* Assert @p s (@p len bytes) is well-formed. */
static void
assert_valid(const char *s, size_t len)
{
    size_t off = 999;
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, velo_utf8_validate(s, len, &off), s);
    TEST_ASSERT_EQUAL_size_t(999, off); /* untouched on success */
}

/* Assert @p s (@p len bytes) is ill-formed and the reported offset is
 * @p want — the byte offset of the FIRST ill-formed sequence's lead byte. */
static void
assert_invalid_at(const char *s, size_t len, size_t want)
{
    size_t off = 999;
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, velo_utf8_validate(s, len, &off), s);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(want, off, s);
}

/* gitea #356 S3 (docs/bytes-design.md DEC-B-6): the GOLDEN pins of the one
 * validator `b.decode()` runs on both backends. A codegen-parity case can
 * only prove the VM and the native binary AGREE; both read this header, so a
 * shared wrong answer would pass every parity pin — these are the absolute
 * expectations, written against the Unicode well-formed byte-sequence table
 * (Table 3-7) rather than against the decoder's own output. */
void
test_validate_well_formed(void)
{
    assert_valid("", 0);
    assert_valid("abc", 3);
    assert_valid("a\0b", 3);             /* an embedded NUL is a code point */
    assert_valid("\xC2\x80", 2);         /* U+0080: the smallest 2-byte */
    assert_valid("\xDF\xBF", 2);         /* U+07FF: the largest 2-byte */
    assert_valid("\xE0\xA0\x80", 3);     /* U+0800: the smallest 3-byte */
    assert_valid("\xED\x9F\xBF", 3);     /* U+D7FF: just below surrogates */
    assert_valid("\xEE\x80\x80", 3);     /* U+E000: just above surrogates */
    assert_valid("\xEF\xBF\xBF", 3);     /* U+FFFF */
    assert_valid("\xF0\x90\x80\x80", 4); /* U+10000: the smallest 4-byte */
    assert_valid("\xF4\x8F\xBF\xBF", 4); /* U+10FFFF: the largest scalar */
    assert_valid("h\xC3\xA9", 3);        /* "hé" */
    assert_valid("\xE2\x82\xAC", 3);     /* "€" */
    assert_valid("\xF0\x9F\x98\x80", 4); /* "😀" */
    const char *mixed = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\0z";
    assert_valid(mixed, 12);
}

void
test_validate_offsets(void)
{
    /* A lone continuation byte, at the start and after valid text. */
    assert_invalid_at("\x80", 1, 0);
    assert_invalid_at("abc\x80", 4, 3);
    assert_invalid_at("h\xC3\xA9\xBF", 4, 3); /* after a 2-byte sequence */
    /* A truncated sequence at the END of the input: the offset is the lead. */
    assert_invalid_at("\xC3", 1, 0);
    assert_invalid_at("ab\xE2\x82", 4, 2);
    assert_invalid_at("abc\xF0\x9F\x98", 6, 3);
    /* A truncated sequence in the MIDDLE (the next byte is not a
     * continuation): still the lead's offset, not the byte that broke it. */
    assert_invalid_at("\xE2\x28\xA1", 3, 0);
    assert_invalid_at("x\xC3\x41", 3, 1);
    /* Overlong encodings: C0/C1 leads, and E0/F0 with a too-small second
     * byte (Table 3-7's E0 A0..BF and F0 90..BF rows). */
    assert_invalid_at("\xC0\x80", 2, 0);
    assert_invalid_at("\xC1\xBF", 2, 0);
    assert_invalid_at("a\xE0\x80\x80", 4, 1);
    assert_invalid_at("a\xE0\x9F\xBF", 4, 1);
    assert_invalid_at("ab\xF0\x80\x80\x80", 6, 2);
    assert_invalid_at("ab\xF0\x8F\xBF\xBF", 6, 2);
    /* Surrogates U+D800..U+DFFF (ED A0..BF): not scalar values. */
    assert_invalid_at("\xED\xA0\x80", 3, 0);
    assert_invalid_at("xy\xED\xBF\xBF", 5, 2);
    /* Above U+10FFFF: F4 90.., and the F5..FF leads. */
    assert_invalid_at("\xF4\x90\x80\x80", 4, 0);
    assert_invalid_at("z\xF5\x80\x80\x80", 5, 1);
    assert_invalid_at("\xF8\x88\x80\x80\x80", 5, 0);
    assert_invalid_at("\xFF", 1, 0);
    /* The FIRST failure wins: a later valid sequence changes nothing. */
    assert_invalid_at("\xFF\xC3\xA9", 3, 0);
    assert_invalid_at("\xF0\x9F\x98\x80\xFF\xFF", 6, 4);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_roundtrip_boundaries);
    RUN_TEST(test_encode_lengths);
    RUN_TEST(test_encode_rejects_non_scalar);
    RUN_TEST(test_decode_rejects_illformed);
    RUN_TEST(test_count);
    RUN_TEST(test_validate_well_formed);
    RUN_TEST(test_validate_offsets);
    return UNITY_END();
}
