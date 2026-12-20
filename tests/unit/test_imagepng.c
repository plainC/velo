/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_imagepng.c
 * @brief The PNG core both backends share (velo/formats/png.h,
 *        docs/image-design.md sections 5 and 7): the writer's bytes, the
 *        chunk walker's refusals, the text blob both ways and the decode's
 *        memory budget, which parity cannot see (both backends run this C).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/image.h"
#include "velo/formats/png.h"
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

/* A compact H x W x C view of @p data (8-bit unless @p wide). */
static velo_image_view_t
view_of(void *data, int64_t h, int64_t w, int64_t c)
{
    velo_image_view_t v = {data, h, w, c, w * c, c, 1};
    return v;
}

/* Encode @p v (no text); the caller frees *out. */
static size_t
encode(const velo_image_view_t *v, velo_image_fmt_t fmt, int space,
       unsigned char **out)
{
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_OK, velo_png_encode(v, fmt, 6, space, NULL, 0, out, &len));
    return len;
}

/* Rewrite the CRC of the chunk at @p pos after its data was changed. */
static void
fix_crc(unsigned char *p, size_t pos)
{
    uint32_t n = (uint32_t)p[pos] << 24 | (uint32_t)p[pos + 1] << 16 |
                 (uint32_t)p[pos + 2] << 8 | (uint32_t)p[pos + 3];
    uint32_t c = velo_zlib_crc32(0, p + pos + 4, (size_t)n + 4);
    p[pos + 8 + n] = (unsigned char)(c >> 24);
    p[pos + 9 + n] = (unsigned char)(c >> 16);
    p[pos + 10 + n] = (unsigned char)(c >> 8);
    p[pos + 11 + n] = (unsigned char)c;
}

/* The status of the walker over @p p (@p n bytes), its offset in @p off. */
static int
walk(const unsigned char *p, size_t n, int64_t *off)
{
    velo_png_info_t info;
    return velo_png_info(p, n, &info, off);
}

/* A 2 x 2 RGB image at level 6 with an sRGB chunk is these bytes exactly:
 * one zlib, one filter choice (Pillow reads them back as these pixels; the
 * interop test image_png_pillow checks our files at large). */
void
test_png_encode_golden_bytes(void)
{
    unsigned char px[12] = {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255};
    velo_image_view_t v = view_of(px, 2, 2, 3);
    unsigned char *out = NULL;
    size_t len = encode(&v, VELO_IMAGE_U8, 0, &out);
    static const char *const want =
        "89504e470d0a1a0a0000000d49484452000000020000000208020000"
        "00fdd49a73000000017352474200aece1ce90000001549444154789c"
        "63f8cfc0c0f09f811148fcffcf00001ef604fd865d5ba90000000049"
        "454e44ae426082";
    char hex[256];
    TEST_ASSERT_TRUE(len * 2 < sizeof hex);
    for (size_t i = 0; i < len; i++) {
        snprintf(hex + 2 * i, 3, "%02x", out[i]);
    }
    TEST_ASSERT_EQUAL_STRING(want, hex);
    free(out);
}

/* A strided view (a transpose) encodes as its compact copy does, and the
 * decode answers the samples; 16 bits are written big-endian. */
void
test_png_view_and_16_bit(void)
{
    uint16_t base[2 * 3];
    uint16_t t[3 * 2];
    for (int i = 0; i < 6; i++) {
        base[i] = (uint16_t)(i * 10007 + 3);
    }
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 2; x++) {
            t[y * 2 + x] = base[x * 3 + y];
        }
    }
    velo_image_view_t tv = {base, 3, 2, 1, 1, 3, 1};
    velo_image_view_t cv = view_of(t, 3, 2, 1);
    unsigned char *a = NULL;
    unsigned char *b = NULL;
    size_t na = encode(&tv, VELO_IMAGE_U16, 2, &a);
    size_t nb = encode(&cv, VELO_IMAGE_U16, 2, &b);
    TEST_ASSERT_EQUAL_size_t(nb, na);
    TEST_ASSERT_EQUAL_MEMORY(b, a, na);
    velo_png_info_t info;
    int64_t off = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(a, na, &info, &off));
    TEST_ASSERT_EQUAL_INT(16, info.depth);
    TEST_ASSERT_EQUAL_INT(1, info.channels);
    TEST_ASSERT_EQUAL_INT(0, info.space); /* DATA: neither chunk */
    uint16_t back[6];
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_OK, velo_png_decode(a, na, &info, 16, 0, back, sizeof back));
    TEST_ASSERT_EQUAL_MEMORY(t, back, sizeof t);
    uint8_t n8[6];
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK,
                          velo_png_decode(a, na, &info, 8, 0, n8, sizeof n8));
    for (int i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL_UINT8((t[i] * 255u + 32767u) / 65535u, n8[i]);
    }
    free(a);
    free(b);
}

/* The walker's refusals, each at its chunk. */
void
test_png_walker_refusals(void)
{
    static const unsigned char k_plte[4] = {'P', 'L', 'T', 'E'};
    static const unsigned char k_ihdr[4] = {'I', 'H', 'D', 'R'};
    unsigned char px[4] = {1, 2, 3, 4};
    velo_image_view_t v = view_of(px, 2, 2, 1);
    unsigned char *png = NULL;
    size_t n = encode(&v, VELO_IMAGE_U8, 1, &png);
    unsigned char *p = malloc(n);
    int64_t off = 0;
    TEST_ASSERT_NOT_NULL(p);

    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_TRUNCATED, walk(png, 5, &off));
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_TRUNCATED, walk(png, 0, &off));
    memcpy(p, png, n);
    p[1] = 'Q';
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_FORMAT, walk(p, n, &off));
    TEST_ASSERT_EQUAL_INT64(0, off);

    memcpy(p, png, n); /* a bad depth for gray */
    p[24] = 3;
    fix_crc(p, 8);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));
    TEST_ASSERT_EQUAL_INT64(8, off);

    memcpy(p, png, n); /* a width of 0 */
    memset(p + 16, 0, 4);
    fix_crc(p, 8);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));

    memcpy(p, png, n); /* an interlace method of 2 */
    p[28] = 2;
    fix_crc(p, 8);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));

    memcpy(p, png, n); /* a chunk length past 2^31 */
    p[33] = 0x80;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));
    TEST_ASSERT_EQUAL_INT64(33, off);

    memcpy(p, png, n); /* a chunk type that is not letters */
    p[37] = '1';
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));

    memcpy(p, png, n); /* gAMA renamed PLTE: a palette in a gray file */
    memcpy(p + 37, k_plte, sizeof k_plte);
    fix_crc(p, 33);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));

    memcpy(p, png, n); /* gAMA renamed IHDR: a second header */
    memcpy(p + 37, k_ihdr, sizeof k_ihdr);
    fix_crc(p, 33);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_CORRUPT, walk(p, n, &off));

    memcpy(p, png, n); /* the file ends before IEND's CRC */
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_TRUNCATED, walk(p, n - 1, &off));
    free(p);
    free(png);
}

/* Text both ways: written in the blob's order, read back as the same blob;
 * a Latin-1 key survives; the refusals of a bad blob. */
void
test_png_text_blob(void)
{
    unsigned char px[3] = {9, 8, 7};
    velo_image_view_t v = view_of(px, 1, 1, 3);
    static const char blob[] = "Software\0velo\0caf\xc3\xa9\0\xe2\x9c\x93\0";
    size_t blen = sizeof blob - 1;
    unsigned char *png = NULL;
    size_t n = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK,
                          velo_png_encode(&v, VELO_IMAGE_U8, 6, 0,
                                          (const unsigned char *)blob, blen,
                                          &png, &n));
    velo_png_info_t info;
    int64_t off = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(png, n, &info, &off));
    TEST_ASSERT_EQUAL_INT(2, info.ntext);
    char *back = NULL;
    size_t back_len = 0;
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_OK, velo_png_meta(png, n, info.ntext, &back, &back_len, &off));
    TEST_ASSERT_EQUAL_size_t(blen, back_len);
    TEST_ASSERT_EQUAL_MEMORY(blob, back, blen);
    free(back);
    free(png);

    static const char *const bad[] = {
        "k\0a",              /* the blob ends inside an entry */
        " k\0v\0",           /* a leading space */
        "a  b\0v\0",         /* a double space */
        "\xe2\x9c\x93\0v\0", /* a key past Latin-1 */
        "\0v\0",             /* an empty key */
        "k\0\xff\0",         /* a value that is not UTF-8 */
    };
    static const size_t bad_len[] = {3, 5, 7, 6, 3, 4};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_PNG_ERR_METADATA,
            velo_png_encode(&v, VELO_IMAGE_U8, 6, 0,
                            (const unsigned char *)bad[i], bad_len[i], &png,
                            &n),
            bad[i]);
    }
}

/* Values past 8 MiB in all are refused on the way out. */
void
test_png_text_total_bound(void)
{
    unsigned char px[1] = {0};
    velo_image_view_t v = view_of(px, 1, 1, 1);
    size_t each = VELO_PNG_TEXT_VALUE_MAX;
    size_t len = 9 * (3 + each + 1);
    unsigned char *blob = malloc(len);
    unsigned char *png = NULL;
    size_t n = 0;
    TEST_ASSERT_NOT_NULL(blob);
    for (size_t i = 0; i < 9; i++) {
        unsigned char *e = blob + i * (3 + each + 1);
        e[0] = 'k';
        e[1] = (unsigned char)('0' + i);
        e[2] = 0;
        memset(e + 3, 'x', each);
        e[3 + each] = 0;
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_ERR_METADATA,
        velo_png_encode(&v, VELO_IMAGE_U8, 1, 0, blob, len, &png, &n));
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK,
                          velo_png_encode(&v, VELO_IMAGE_U8, 1, 0, blob,
                                          8 * (3 + each + 1), &png, &n));
    free(png);
    free(blob);
}

/* The whole of fixture @p name, malloc'd, its length in @p n. */
static unsigned char *
read_fixture(const char *name, size_t *n)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", VELO_PNG_FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    unsigned char *d = malloc(1 << 20);
    TEST_ASSERT_NOT_NULL(d);
    *n = fread(d, 1, 1 << 20, f);
    fclose(f);
    return d;
}

/* Nine zTXt chunks of 1 MiB each pass the 8 MiB the decoded values may
 * hold in all: refused at the ninth chunk; empty compressed values (zTXt and
 * a compressed iTXt) decode as "". */
void
test_png_text_total_decode(void)
{
    size_t n = 0;
    unsigned char *d = read_fixture("text_total.png", &n);
    velo_png_info_t info;
    int64_t off = 0;
    char *blob = NULL;
    size_t blen = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(d, n, &info, &off));
    TEST_ASSERT_EQUAL_INT(9, info.ntext);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_METADATA,
                          velo_png_meta(d, n, info.ntext, &blob, &blen, &off));
    TEST_ASSERT_EQUAL_INT64(8481, off);
    TEST_ASSERT_NULL(blob);
    free(d);

    d = read_fixture("empty_text.png", &n);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(d, n, &info, &off));
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK,
                          velo_png_meta(d, n, info.ntext, &blob, &blen, &off));
    TEST_ASSERT_EQUAL_size_t(7, blen);
    TEST_ASSERT_EQUAL_MEMORY("k\0\0k2\0\0", blob, 7);
    free(blob);
    free(d);
}

/* The walker counts veLY and caBX chunks and records the store's span;
 * velo_png_layers reads each layer header in file order (payload span,
 * format, space, the names as a blob) and refuses a bad one at its chunk;
 * velo_png_meta_within holds the values to the cap it is given
 * (docs/ai-container-design.md sections 3 and 5). */
void
test_png_bundle_layers(void)
{
    size_t n = 0;
    unsigned char *d = read_fixture("bundle3.png", &n);
    velo_png_info_t info;
    velo_png_layer_t ls[3];
    int64_t off = 0;
    char *names = NULL;
    size_t nl = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(d, n, &info, &off));
    TEST_ASSERT_EQUAL_INT64(3, info.nlayers);
    TEST_ASSERT_EQUAL_INT64(0, info.ncabx);
    TEST_ASSERT_EQUAL_INT64(-1, info.cabx_off);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK,
                          velo_png_layers(d, n, 3, ls, &names, &nl, &off));
    TEST_ASSERT_EQUAL_size_t(16, nl);
    TEST_ASSERT_EQUAL_MEMORY("pose\0depth\0mask\0", names, 16);
    free(names);
    const int64_t want[3][4] = {
        {241, 140, 1, 0}, {403, 143, 1, 2}, {567, 86, 1, 2}};
    for (int k = 0; k < 3; k++) {
        TEST_ASSERT_EQUAL_INT64(want[k][0], ls[k].offset);
        TEST_ASSERT_EQUAL_INT64(want[k][1], ls[k].length);
        TEST_ASSERT_EQUAL_INT(want[k][2], ls[k].format);
        TEST_ASSERT_EQUAL_INT(want[k][3], ls[k].space);
    }
    char *blob = NULL;
    size_t blen = 0;
    size_t used = 0;
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_ERR_METADATA,
        velo_png_meta_within(d, n, info.ntext, 9, &used, &blob, &blen, &off));
    TEST_ASSERT_NULL(blob);
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_OK,
        velo_png_meta_within(d, n, info.ntext, 12, &used, &blob, &blen, &off));
    TEST_ASSERT_EQUAL_size_t(12, used);
    free(blob);
    free(d);

    d = read_fixture("bundle_cabx.png", &n);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(d, n, &info, &off));
    TEST_ASSERT_EQUAL_INT64(1, info.ncabx);
    TEST_ASSERT_EQUAL_INT64(99, info.cabx_off);
    TEST_ASSERT_EQUAL_INT64(13, info.cabx_len);
    TEST_ASSERT_EQUAL_MEMORY("c2pa-store-67", d + 99, 13);
    free(d);

    static const char *const k_bad[] = {
        "bundle_bad_version.png", "bundle_bad_flags.png",
        "bundle_bad_space.png", "bundle_bad_name.png", "bundle_no_nul.png"};
    for (size_t k = 0; k < sizeof k_bad / sizeof k_bad[0]; k++) {
        d = read_fixture(k_bad[k], &n);
        TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(d, n, &info, &off));
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_PNG_ERR_CORRUPT,
            velo_png_layers(d, n, info.nlayers, ls, &names, &nl, &off),
            k_bad[k]);
        TEST_ASSERT_EQUAL_INT64(224, off);
        TEST_ASSERT_NULL(names);
        free(d);
    }
}

/* velo_png_layer_chunk frames a layer as velo_png_layers reads it: the
 * header bytes, the name as Latin-1, the payload, a CRC over it all; a
 * name that is not a keyword and a space past 2 are refused. */
void
test_png_layer_chunk(void)
{
    unsigned char *c = NULL;
    size_t n = 0;
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_OK,
        velo_png_layer_chunk((const unsigned char *)"caf\xc3\xa9", 5, 2,
                             (const unsigned char *)"PNG", 3, &c, &n));
    static const unsigned char k_want[] = {0,   0,    0, 12,  'v', 'e', 'L',
                                           'Y', 1,    1, 2,   0,   'c', 'a',
                                           'f', 0xe9, 0, 'P', 'N', 'G'};
    TEST_ASSERT_EQUAL_size_t(sizeof k_want + 4, n);
    TEST_ASSERT_EQUAL_MEMORY(k_want, c, sizeof k_want);
    TEST_ASSERT_EQUAL_UINT32(velo_zlib_crc32(0, c + 4, 16),
                             (uint32_t)c[20] << 24 | (uint32_t)c[21] << 16 |
                                 (uint32_t)c[22] << 8 | (uint32_t)c[23]);
    free(c);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_METADATA,
                          velo_png_layer_chunk((const unsigned char *)" x", 2,
                                               0, NULL, 0, &c, &n));
    TEST_ASSERT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_FORMAT,
                          velo_png_layer_chunk((const unsigned char *)"x", 1, 3,
                                               NULL, 0, &c, &n));
    TEST_ASSERT_NULL(c);
    static const unsigned char k_one = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_TOO_LARGE,
                          velo_png_layer_chunk((const unsigned char *)"x", 1, 0,
                                               &k_one, 0x7fffffffu - 5, &c,
                                               &n));
    TEST_ASSERT_NULL(c);
    TEST_ASSERT_EQUAL_INT(
        VELO_PNG_ERR_METADATA,
        velo_png_layer_chunk((const unsigned char *)"\xe2\x9c\x93", 3, 0, NULL,
                             0, &c, &n));
    TEST_ASSERT_NULL(c);
}

/* An IDAT bomb (a 64 x 64 gray header over 64 MiB of zeros) ends in
 * ERR_MEMORY with stb never past its budget, 3 * (64 * 65) + 1 MiB. */
void
test_png_idat_bomb_budget(void)
{
    size_t n = 0;
    unsigned char *d = read_fixture("idat_bomb.png", &n);
    velo_png_info_t info;
    int64_t off = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(d, n, &info, &off));
    unsigned char px[64 * 64];
    TEST_ASSERT_EQUAL_INT(VELO_PNG_ERR_MEMORY,
                          velo_png_decode(d, n, &info, 8, 0, px, sizeof px));
    TEST_ASSERT_TRUE(velo_png_last_peak() <= 3u * 64u * 65u + (1u << 20));
    free(d);
}

/* A 2048 x 2048 RGB decode holds at most twice its pixels (the inflated
 * rows and the output) under the budget. */
void
test_png_decode_peak(void)
{
    size_t w = 2048;
    size_t raw = w * w * 3;
    unsigned char *px = malloc(raw);
    unsigned char *back = malloc(raw);
    TEST_ASSERT_NOT_NULL(px);
    TEST_ASSERT_NOT_NULL(back);
    for (size_t i = 0; i < raw; i++) {
        px[i] = (unsigned char)(i * 2654435761u >> 24);
    }
    velo_image_view_t v = view_of(px, (int64_t)w, (int64_t)w, 3);
    unsigned char *png = NULL;
    size_t n = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_encode(&v, VELO_IMAGE_U8, 1, 0,
                                                       NULL, 0, &png, &n));
    velo_png_info_t info;
    int64_t off = 0;
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK, velo_png_info(png, n, &info, &off));
    TEST_ASSERT_EQUAL_INT(VELO_PNG_OK,
                          velo_png_decode(png, n, &info, 8, 0, back, raw));
    TEST_ASSERT_EQUAL_MEMORY(px, back, raw);
    size_t peak = velo_png_last_peak();
    TEST_ASSERT_TRUE(peak >= raw);
    TEST_ASSERT_TRUE(peak <= 2 * (raw + w) + (1u << 20));
    free(png);
    free(px);
    free(back);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_png_encode_golden_bytes);
    RUN_TEST(test_png_view_and_16_bit);
    RUN_TEST(test_png_walker_refusals);
    RUN_TEST(test_png_text_blob);
    RUN_TEST(test_png_text_total_bound);
    RUN_TEST(test_png_text_total_decode);
    RUN_TEST(test_png_bundle_layers);
    RUN_TEST(test_png_layer_chunk);
    RUN_TEST(test_png_idat_bomb_budget);
    RUN_TEST(test_png_decode_peak);
    return UNITY_END();
}
