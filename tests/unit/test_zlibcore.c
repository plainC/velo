/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_zlibcore.c
 * @brief The C core both backends share (velo/formats/zlib.h,
 *        docs/zlib-design.md section 3): parity cannot see a wrong answer
 *        the two backends share, so these vectors are ABSOLUTE: the
 *        checksums' standard values, zlib 1.4's bytes, the slice bound, the
 *        final error, and the misuse statuses (a moved state, a finished
 *        deflater, a buffer that is not a state).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/zlib.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static const unsigned char k_hello[] = "hello hello hello hello hello\n";
#define HELLO_LEN (sizeof(k_hello) - 1)

/* A zeroed state of @p kind at the default sizes; the caller frees it. */
static unsigned char *
new_state(int kind, size_t *cap)
{
    *cap = velo_zlib_state_bytes(kind, 15, 8);
    TEST_ASSERT_TRUE(*cap > 0);
    unsigned char *st = (unsigned char *)calloc(1, *cap);
    TEST_ASSERT_NOT_NULL(st);
    return st;
}

static void
test_checksum_vectors(void)
{
    const unsigned char *d = (const unsigned char *)"123456789";
    TEST_ASSERT_EQUAL_UINT32(0xCBF43926u, velo_zlib_crc32(0, d, 9));
    TEST_ASSERT_EQUAL_UINT32(
        0xCBF43926u, velo_zlib_crc32(velo_zlib_crc32(0, d, 5), d + 5, 4));
    const unsigned char *w = (const unsigned char *)"Wikipedia";
    TEST_ASSERT_EQUAL_UINT32(0x11E60398u, velo_zlib_adler32(1, w, 9));
    TEST_ASSERT_EQUAL_UINT32(0u, velo_zlib_crc32(0, NULL, 0));
    TEST_ASSERT_EQUAL_UINT32(1u, velo_zlib_adler32(1, NULL, 0));
}

static void
test_state_sizes(void)
{
    /* zlib 1.4's formula plus our header; out-of-range parameters are 0. */
    TEST_ASSERT_TRUE(velo_zlib_state_bytes(VELO_ZLIB_DEFLATE, 15, 8) >=
                     268112u);
    TEST_ASSERT_TRUE(velo_zlib_state_bytes(VELO_ZLIB_INFLATE, 15, 8) >= 39952u);
    TEST_ASSERT_EQUAL_size_t(0, velo_zlib_state_bytes(VELO_ZLIB_DEFLATE, 8, 8));
    TEST_ASSERT_EQUAL_size_t(0,
                             velo_zlib_state_bytes(VELO_ZLIB_DEFLATE, 15, 10));
    TEST_ASSERT_EQUAL_size_t(0, velo_zlib_state_bytes(7, 15, 8));
}

/* Deflate one-shot at level 6 per framing, byte for byte. */
static void
deflate_golden(int64_t format, const unsigned char *want, size_t want_len)
{
    size_t cap = 0;
    unsigned char *st = new_state(VELO_ZLIB_DEFLATE, &cap);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_zlib_setup_deflate(st, cap, 6, format, 15, 8));
    unsigned char *out = NULL;
    size_t out_len = 0;
    TEST_ASSERT_EQUAL_INT(
        0, velo_zlib_deflate(st, cap, k_hello, HELLO_LEN, 2, &out, &out_len));
    TEST_ASSERT_EQUAL_size_t(want_len, out_len);
    TEST_ASSERT_EQUAL_MEMORY(want, out, want_len);
    TEST_ASSERT_EQUAL_INT64((int64_t)HELLO_LEN,
                            velo_zlib_info(st, cap, VELO_ZLIB_INFO_TOTAL_IN));
    TEST_ASSERT_EQUAL_INT64((int64_t)want_len,
                            velo_zlib_info(st, cap, VELO_ZLIB_INFO_TOTAL_OUT));
    /* A step after finish is a misuse, not a crash. */
    unsigned char *more = NULL;
    size_t more_len = 0;
    TEST_ASSERT_EQUAL_INT(
        VELO_ZLIB_MISUSE_FINISHED,
        velo_zlib_deflate(st, cap, k_hello, 1, 0, &more, &more_len));
    TEST_ASSERT_NULL(more);
    free(out);
    free(st);
}

static void
test_deflate_golden(void)
{
    static const unsigned char zl[] = {0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9,
                                       0xc9, 0x57, 0xc8, 0xc0, 0x4e, 0x72,
                                       0x01, 0x00, 0xad, 0xff, 0x0a, 0xef};
    static const unsigned char gz[] = {
        0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff,
        0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0xc0, 0x4e, 0x72,
        0x01, 0x00, 0x68, 0x02, 0x31, 0x66, 0x1e, 0x00, 0x00, 0x00};
    static const unsigned char raw[] = {0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57,
                                        0xc8, 0xc0, 0x4e, 0x72, 0x01, 0x00};
    deflate_golden(VELO_ZLIB_FORMAT_ZLIB, zl, sizeof(zl));
    deflate_golden(VELO_ZLIB_FORMAT_GZIP, gz, sizeof(gz));
    deflate_golden(VELO_ZLIB_FORMAT_RAW, raw, sizeof(raw));
}

/* 1 MiB of zeros inflates in slices of at most VELO_ZLIB_SLICE_BYTES. */
static void
test_inflate_slices(void)
{
    size_t n = (size_t)1 << 20;
    unsigned char *zeros = (unsigned char *)calloc(1, n);
    TEST_ASSERT_NOT_NULL(zeros);
    size_t dcap = 0;
    unsigned char *dst = new_state(VELO_ZLIB_DEFLATE, &dcap);
    TEST_ASSERT_EQUAL_INT(
        0, velo_zlib_setup_deflate(dst, dcap, 9, VELO_ZLIB_FORMAT_ZLIB, 15, 8));
    unsigned char *c = NULL;
    size_t c_len = 0;
    TEST_ASSERT_EQUAL_INT(
        0, velo_zlib_deflate(dst, dcap, zeros, n, 2, &c, &c_len));
    size_t icap = 0;
    unsigned char *ist = new_state(VELO_ZLIB_INFLATE, &icap);
    TEST_ASSERT_EQUAL_INT(0, velo_zlib_setup_inflate(ist, icap,
                                                     VELO_ZLIB_FORMAT_AUTO, 15,
                                                     0, 0, true));
    size_t pos = 0;
    size_t total = 0;
    int slices = 0;
    for (;;) {
        unsigned char *out = NULL;
        size_t out_len = 0;
        TEST_ASSERT_EQUAL_INT(
            0, velo_zlib_inflate(ist, icap, c + pos, c_len - pos, true,
                                 VELO_ZLIB_SLICE_BYTES, &out, &out_len));
        pos += (size_t)velo_zlib_info(ist, icap, VELO_ZLIB_INFO_CONSUMED);
        TEST_ASSERT_TRUE(out_len <= VELO_ZLIB_SLICE_BYTES);
        /* FULL: the step stopped at its limit with the stream not ended. */
        bool done = velo_zlib_info(ist, icap, VELO_ZLIB_INFO_DONE) == 1;
        TEST_ASSERT_EQUAL_INT64(out_len == VELO_ZLIB_SLICE_BYTES && !done,
                                velo_zlib_info(ist, icap, VELO_ZLIB_INFO_FULL));
        if (out_len == 0) {
            break;
        }
        for (size_t i = 0; i < out_len; i++) {
            TEST_ASSERT_EQUAL_UINT8(0, out[i]);
        }
        total += out_len;
        slices++;
        free(out);
    }
    TEST_ASSERT_EQUAL_size_t(n, total);
    TEST_ASSERT_EQUAL_INT(16, slices);
    TEST_ASSERT_EQUAL_INT64(1, velo_zlib_info(ist, icap, VELO_ZLIB_INFO_DONE));
    free(c);
    free(ist);
    free(dst);
    free(zeros);
}

/* A data error is FINAL: the next step answers it again, at the same
 * offset, and answers no bytes. */
static void
test_inflate_error_is_final(void)
{
    static const unsigned char bad[] = {0x78, 0x9c, 0xff, 0xff, 0xff, 0xff};
    size_t cap = 0;
    unsigned char *st = new_state(VELO_ZLIB_INFLATE, &cap);
    TEST_ASSERT_EQUAL_INT(0, velo_zlib_setup_inflate(st, cap,
                                                     VELO_ZLIB_FORMAT_ZLIB, 15,
                                                     0, 0, true));
    for (int round = 0; round < 2; round++) {
        unsigned char *out = NULL;
        size_t out_len = 0;
        TEST_ASSERT_EQUAL_INT(VELO_ZLIB_ERR_DATA,
                              velo_zlib_inflate(st, cap, bad, sizeof(bad), true,
                                                0, &out, &out_len));
        TEST_ASSERT_NULL(out);
        TEST_ASSERT_EQUAL_size_t(0, out_len);
        TEST_ASSERT_EQUAL_INT64(3,
                                velo_zlib_info(st, cap, VELO_ZLIB_INFO_OFFSET));
        TEST_ASSERT_EQUAL_STRING("invalid block type",
                                 velo_zlib_message(st, cap));
    }
    free(st);
}

/* A started state copied elsewhere answers MISUSE_MOVED and never runs;
 * the original keeps working. A buffer that was never set up is no state. */
static void
test_moved_state(void)
{
    size_t cap = 0;
    unsigned char *st = new_state(VELO_ZLIB_DEFLATE, &cap);
    TEST_ASSERT_EQUAL_INT(
        0, velo_zlib_setup_deflate(st, cap, 6, VELO_ZLIB_FORMAT_ZLIB, 15, 8));
    unsigned char *out = NULL;
    size_t out_len = 0;
    TEST_ASSERT_EQUAL_INT(
        0, velo_zlib_deflate(st, cap, k_hello, HELLO_LEN, 0, &out, &out_len));
    free(out);
    unsigned char *copy = (unsigned char *)malloc(cap);
    TEST_ASSERT_NOT_NULL(copy);
    memcpy(copy, st, cap);
    out = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ZLIB_MISUSE_MOVED,
        velo_zlib_deflate(copy, cap, k_hello, 1, 2, &out, &out_len));
    TEST_ASSERT_NULL(out);
    TEST_ASSERT_EQUAL_INT64(VELO_ZLIB_MISUSE_MOVED,
                            velo_zlib_info(copy, cap, VELO_ZLIB_INFO_STATUS));
    TEST_ASSERT_EQUAL_INT(
        0, velo_zlib_deflate(st, cap, NULL, 0, 2, &out, &out_len));
    TEST_ASSERT_TRUE(out_len > 0);
    free(out);
    unsigned char *blank = (unsigned char *)calloc(1, cap);
    TEST_ASSERT_NOT_NULL(blank);
    TEST_ASSERT_EQUAL_INT(
        VELO_ZLIB_MISUSE_STATE,
        velo_zlib_deflate(blank, cap, NULL, 0, 2, &out, &out_len));
    free(blank);
    free(copy);
    free(st);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_checksum_vectors);
    RUN_TEST(test_state_sizes);
    RUN_TEST(test_deflate_golden);
    RUN_TEST(test_inflate_slices);
    RUN_TEST(test_inflate_error_is_final);
    RUN_TEST(test_moved_state);
    return UNITY_END();
}
