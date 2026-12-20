/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_imagecore.c
 * @brief The pixel kernels both backends share (velo/formats/image.h,
 *        docs/image-design.md DEC-IMG-9): parity cannot see a wrong answer
 *        the two backends share, so these vectors are ABSOLUTE: the 8-bit
 *        rounding (NaN, the clamp, ties to even), the scale of each format,
 *        mean/std both ways, and a strided view each way; the ops
 *        (section 4): copies through views, channel models, sample
 *        formats, the sRGB curve, and each resize filter (BILINEAR against
 *        Pillow's own answers).
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/formats/image.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* @p got is bit for bit the F32 @p want. */
static void
assert_f32_bits(float want, float got)
{
    uint32_t w;
    uint32_t g;
    memcpy(&w, &want, sizeof w);
    memcpy(&g, &got, sizeof g);
    TEST_ASSERT_EQUAL_HEX32(w, g);
}

static void
test_round_u8_edges(void)
{
    TEST_ASSERT_EQUAL_UINT8(0, velo_image_round_u8(NAN));
    TEST_ASSERT_EQUAL_UINT8(0, velo_image_round_u8(-INFINITY));
    TEST_ASSERT_EQUAL_UINT8(255, velo_image_round_u8(INFINITY));
    TEST_ASSERT_EQUAL_UINT8(0, velo_image_round_u8(-25.5));
    TEST_ASSERT_EQUAL_UINT8(255, velo_image_round_u8(1.02 * 255.0));
    TEST_ASSERT_EQUAL_UINT8(0, velo_image_round_u8(0.5));
    TEST_ASSERT_EQUAL_UINT8(2, velo_image_round_u8(1.5));
    TEST_ASSERT_EQUAL_UINT8(126, velo_image_round_u8(126.5));
    TEST_ASSERT_EQUAL_UINT8(128, velo_image_round_u8(127.5));
    TEST_ASSERT_EQUAL_UINT8(254, velo_image_round_u8(254.5));
    TEST_ASSERT_EQUAL_UINT8(255, velo_image_round_u8(254.500001));
    TEST_ASSERT_EQUAL_UINT8(1, velo_image_round_u8(1.4999999));
    TEST_ASSERT_EQUAL_UINT8(255, velo_image_round_u8(255.0));
}

/* Each format's scale, read HWC and written CHW (a 2 x 1 x 2 raster). */
static void
test_to_f32_formats_and_chw(void)
{
    uint8_t u8[4] = {0, 255, 51, 102};
    uint16_t u16[4] = {0, 65535, 32768, 1};
    float f32[4] = {0.25f, -1.0f, 2.0f, 0.5f};
    float out[4];
    velo_image_view_t dst = {out, 2, 1, 2, 1, 1, 2}; /* CHW: [2, 2, 1] */
    velo_image_view_t s8 = {u8, 2, 1, 2, 2, 2, 1};
    velo_image_to_f32(&s8, VELO_IMAGE_U8, &dst, NULL);
    assert_f32_bits(0.0f, out[0]); /* c0 y0 */
    assert_f32_bits(0.2f, out[1]); /* c0 y1 */
    assert_f32_bits(1.0f, out[2]); /* c1 y0 */
    assert_f32_bits(0.4f, out[3]); /* c1 y1 */
    velo_image_view_t s16 = {u16, 2, 1, 2, 2, 2, 1};
    velo_image_to_f32(&s16, VELO_IMAGE_U16, &dst, NULL);
    uint32_t bits;
    memcpy(&bits, &out[1], sizeof bits);
    TEST_ASSERT_EQUAL_HEX32(0x3f000080u, bits); /* 32768 / 65535, rounded */
    assert_f32_bits(1.0f, out[2]);
    velo_image_view_t sf = {f32, 2, 1, 2, 2, 2, 1};
    double ms[4] = {0.5, 0.0, 0.5, 2.0};
    velo_image_to_f32(&sf, VELO_IMAGE_F32, &dst, ms);
    assert_f32_bits(-0.5f, out[0]);
    assert_f32_bits(3.0f, out[1]);
    assert_f32_bits(-0.5f, out[2]);
    assert_f32_bits(0.25f, out[3]);
}

/* A CHW float view back to HWC bytes, mean/std undone first. */
static void
test_from_f32_chw_ms(void)
{
    float in[4] = {0.0f, 1.0f, -1.0f, 0.5f}; /* CHW [2, 1, 2] */
    uint8_t out[4] = {9, 9, 9, 9};
    velo_image_view_t src = {in, 1, 2, 2, 2, 1, 2};
    velo_image_view_t dst = {out, 1, 2, 2, 4, 2, 1};
    double ms[4] = {0.5, 0.25, 0.5, 0.5};
    velo_image_from_f32(&src, &dst, ms);
    TEST_ASSERT_EQUAL_UINT8(128, out[0]); /* x0 c0: 0.5 -> 127.5 */
    TEST_ASSERT_EQUAL_UINT8(0, out[1]);   /* x0 c1: -0.25 */
    TEST_ASSERT_EQUAL_UINT8(255, out[2]); /* x1 c0: 1.0 */
    TEST_ASSERT_EQUAL_UINT8(128, out[3]); /* x1 c1: 0.5 */
}

static void
test_round_u16_edges(void)
{
    TEST_ASSERT_EQUAL_UINT16(0, velo_image_round_u16(NAN));
    TEST_ASSERT_EQUAL_UINT16(0, velo_image_round_u16(-3.0));
    TEST_ASSERT_EQUAL_UINT16(65535, velo_image_round_u16(INFINITY));
    TEST_ASSERT_EQUAL_UINT16(65535, velo_image_round_u16(70000.0));
    TEST_ASSERT_EQUAL_UINT16(2, velo_image_round_u16(2.5));
    TEST_ASSERT_EQUAL_UINT16(32768, velo_image_round_u16(32767.5));
    TEST_ASSERT_EQUAL_UINT16(65534, velo_image_round_u16(65534.5));
}

/* A flipped view (a negative stride) copied with red and blue swapped. */
static void
test_copy_strides_perm(void)
{
    uint8_t src[6] = {1, 2, 3, 4, 5, 6}; /* 1 x 2 x 3 */
    uint8_t out[6] = {0};
    velo_image_view_t v = {src + 3, 1, 2, 3, 6, -3, 1};
    velo_image_view_t d = {out, 1, 2, 3, 6, 3, 1};
    int perm[4] = {2, 1, 0, 3};
    velo_image_copy(&v, 1, &d, perm);
    uint8_t want[6] = {6, 5, 4, 3, 2, 1};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, out, 6);
}

/* Luma, replication and alpha, per format. */
static void
test_convert_models(void)
{
    uint8_t rgb[3] = {200, 100, 50};
    uint8_t g[2] = {0};
    velo_image_view_t s = {rgb, 1, 1, 3, 3, 3, 1};
    velo_image_view_t d = {g, 1, 1, 2, 2, 2, 1};
    velo_image_convert(&s, VELO_IMAGE_U8, &d);
    TEST_ASSERT_EQUAL_UINT8(124, g[0]); /* (59800+58700+5700+500)/1000 */
    TEST_ASSERT_EQUAL_UINT8(255, g[1]);
    uint16_t ga[2] = {1000, 7};
    uint16_t rgba[4] = {0};
    velo_image_view_t s16 = {ga, 1, 1, 2, 2, 2, 1};
    velo_image_view_t d16 = {rgba, 1, 1, 4, 4, 4, 1};
    velo_image_convert(&s16, VELO_IMAGE_U16, &d16);
    TEST_ASSERT_EQUAL_UINT16(1000, rgba[0]);
    TEST_ASSERT_EQUAL_UINT16(1000, rgba[2]);
    TEST_ASSERT_EQUAL_UINT16(7, rgba[3]);
    float f[3] = {1.0f, 0.5f, 0.25f};
    float l = 0.0f;
    velo_image_view_t sf = {f, 1, 1, 3, 3, 3, 1};
    velo_image_view_t df = {&l, 1, 1, 1, 1, 1, 1};
    velo_image_convert(&sf, VELO_IMAGE_F32, &df);
    assert_f32_bits((float)(0.299 + 0.587 * 0.5 + 0.114 * 0.25), l);
}

/* Each format pair's rule. */
static void
test_requant_pairs(void)
{
    uint8_t u8[3] = {0, 1, 255};
    uint16_t u16[3] = {0};
    velo_image_view_t s8 = {u8, 1, 3, 1, 3, 1, 1};
    velo_image_view_t d16 = {u16, 1, 3, 1, 3, 1, 1};
    velo_image_requant(&s8, VELO_IMAGE_U8, &d16, VELO_IMAGE_U16);
    TEST_ASSERT_EQUAL_UINT16(257, u16[1]);
    TEST_ASSERT_EQUAL_UINT16(65535, u16[2]);
    uint16_t n[3] = {128, 129, 32896};
    uint8_t b[3] = {9, 9, 9};
    velo_image_view_t sn = {n, 1, 3, 1, 3, 1, 1};
    velo_image_view_t db = {b, 1, 3, 1, 3, 1, 1};
    velo_image_requant(&sn, VELO_IMAGE_U16, &db, VELO_IMAGE_U8);
    TEST_ASSERT_EQUAL_UINT8(0, b[0]);
    TEST_ASSERT_EQUAL_UINT8(1, b[1]);
    TEST_ASSERT_EQUAL_UINT8(128, b[2]);
    float x[3] = {0.5f, NAN, 1.5f};
    velo_image_view_t sx = {x, 1, 3, 1, 3, 1, 1};
    velo_image_requant(&sx, VELO_IMAGE_F32, &d16, VELO_IMAGE_U16);
    TEST_ASSERT_EQUAL_UINT16(32768, u16[0]); /* 32767.5, to even */
    TEST_ASSERT_EQUAL_UINT16(0, u16[1]);
    TEST_ASSERT_EQUAL_UINT16(65535, u16[2]);
}

/* The 8-bit table's values and alpha left alone. */
static void
test_transfer_u8(void)
{
    uint8_t ga[6] = {128, 128, 10, 10, 255, 1};
    uint8_t out[6] = {0};
    velo_image_view_t s = {ga, 1, 3, 2, 6, 2, 1};
    velo_image_view_t d = {out, 1, 3, 2, 6, 2, 1};
    velo_image_transfer(&s, VELO_IMAGE_U8, &d, true);
    uint8_t want[6] = {55, 128, 1, 10, 255, 1};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, out, 6);
    velo_image_transfer(&d, VELO_IMAGE_U8, &s, false);
    TEST_ASSERT_EQUAL_UINT8(128, ga[0]);
    TEST_ASSERT_EQUAL_UINT8(13, ga[2]);
}

/* BILINEAR against Pillow 12's own answers: down, up, a vertical pass and
 * gray+alpha premultiplied. */
static void
test_resize_bilinear_pillow(void)
{
    uint8_t row[4] = {0, 100, 200, 255};
    uint8_t o2[2] = {0};
    uint8_t o3[3] = {0};
    velo_image_view_t s = {row, 1, 4, 1, 4, 1, 1};
    velo_image_view_t d2 = {o2, 1, 2, 1, 2, 1, 1};
    velo_image_view_t d3 = {o3, 1, 3, 1, 3, 1, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&s, VELO_IMAGE_U8, &d2, VELO_IMAGE_BILINEAR));
    TEST_ASSERT_EQUAL_UINT8(71, o2[0]);
    TEST_ASSERT_EQUAL_UINT8(209, o2[1]);
    TEST_ASSERT_TRUE(
        velo_image_resize(&s, VELO_IMAGE_U8, &d3, VELO_IMAGE_BILINEAR));
    uint8_t w3[3] = {30, 150, 239};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(w3, o3, 3);
    uint8_t col[3] = {10, 20, 200};
    uint8_t o5[5] = {0};
    velo_image_view_t sc = {col, 3, 1, 1, 1, 1, 1};
    velo_image_view_t d5 = {o5, 5, 1, 1, 1, 1, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&sc, VELO_IMAGE_U8, &d5, VELO_IMAGE_BILINEAR));
    uint8_t w5[5] = {10, 14, 20, 128, 200};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(w5, o5, 5);
    uint8_t la[6] = {200, 255, 0, 0, 100, 51};
    uint8_t ol[4] = {0};
    velo_image_view_t sl = {la, 1, 3, 2, 6, 2, 1};
    velo_image_view_t dl = {ol, 1, 2, 2, 4, 2, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&sl, VELO_IMAGE_U8, &dl, VELO_IMAGE_BILINEAR));
    uint8_t wl[4] = {200, 159, 103, 32};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(wl, ol, 4);
}

/* NEAREST's exact centres and AREA's exact span weights. */
static void
test_resize_nearest_area(void)
{
    uint8_t row[4] = {10, 20, 30, 40};
    uint8_t o[3] = {0};
    velo_image_view_t s = {row, 1, 4, 1, 4, 1, 1};
    velo_image_view_t d = {o, 1, 3, 1, 3, 1, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&s, VELO_IMAGE_U8, &d, VELO_IMAGE_NEAREST));
    uint8_t wn[3] = {10, 30, 40}; /* sources 0, 2, 3 */
    TEST_ASSERT_EQUAL_UINT8_ARRAY(wn, o, 3);
    uint8_t three[3] = {10, 40, 70};
    uint8_t a2[2] = {0};
    velo_image_view_t s3 = {three, 1, 3, 1, 3, 1, 1};
    velo_image_view_t d2 = {a2, 1, 2, 1, 2, 1, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&s3, VELO_IMAGE_U8, &d2, VELO_IMAGE_AREA));
    TEST_ASSERT_EQUAL_UINT8(20, a2[0]); /* (2 * 10 + 40) / 3 */
    TEST_ASSERT_EQUAL_UINT8(60, a2[1]); /* (40 + 2 * 70) / 3 */
}

/* A constant image stays that constant through every filter, format and
 * pass order (2 x 9 to 9 x 2 takes the vertical pass first), with alpha. */
static void
test_resize_constant_every_path(void)
{
    enum { N = 2 * 9 * 4 };
    uint8_t s8[N];
    uint16_t s16[N];
    float sf[N];
    uint8_t d8[N];
    uint16_t d16[N];
    float df[N];
    for (int i = 0; i < N; i++) {
        s8[i] = (uint8_t)(i % 4 == 3 ? 128 : 77);
        s16[i] = (uint16_t)(i % 4 == 3 ? 40000 : 1234);
        sf[i] = i % 4 == 3 ? 0.5f : 0.25f;
    }
    for (int f = VELO_IMAGE_NEAREST; f <= VELO_IMAGE_AREA; f++) {
        velo_image_filter_t filt = (velo_image_filter_t)f;
        velo_image_view_t a = {s8, 9, 2, 4, 8, 4, 1};
        velo_image_view_t b = {d8, 2, 9, 4, 36, 4, 1};
        TEST_ASSERT_TRUE(velo_image_resize(&a, VELO_IMAGE_U8, &b, filt));
        a.data = s16;
        b.data = d16;
        TEST_ASSERT_TRUE(velo_image_resize(&a, VELO_IMAGE_U16, &b, filt));
        a.data = sf;
        b.data = df;
        TEST_ASSERT_TRUE(velo_image_resize(&a, VELO_IMAGE_F32, &b, filt));
        for (int i = 0; i < N; i++) {
            TEST_ASSERT_EQUAL_UINT8(i % 4 == 3 ? 128 : 77, d8[i]);
            TEST_ASSERT_EQUAL_UINT16(i % 4 == 3 ? 40000 : 1234, d16[i]);
            TEST_ASSERT_FLOAT_WITHIN(1e-6f, i % 4 == 3 ? 0.5f : 0.25f, df[i]);
        }
    }
}

/* A downscale whose span passes the cached taps (600 to 2: 600 taps for
 * BILINEAR, 300 for AREA) keeps a constant row constant on every path. */
static void
test_resize_wide_span(void)
{
    enum { W = 600 };
    static uint8_t s8[W];
    static float sf[W];
    for (int i = 0; i < W; i++) {
        s8[i] = 201;
        sf[i] = 0.75f;
    }
    for (int f = VELO_IMAGE_BILINEAR; f <= VELO_IMAGE_AREA; f++) {
        uint8_t d8[2] = {0};
        float df[2] = {0};
        velo_image_view_t a = {s8, 1, W, 1, W, 1, 1};
        velo_image_view_t b = {d8, 1, 2, 1, 2, 1, 1};
        TEST_ASSERT_TRUE(
            velo_image_resize(&a, VELO_IMAGE_U8, &b, (velo_image_filter_t)f));
        TEST_ASSERT_EQUAL_UINT8(201, d8[0]);
        TEST_ASSERT_EQUAL_UINT8(201, d8[1]);
        a.data = sf;
        b.data = df;
        TEST_ASSERT_TRUE(
            velo_image_resize(&a, VELO_IMAGE_F32, &b, (velo_image_filter_t)f));
        TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.75f, df[0]);
        TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.75f, df[1]);
    }
}

/* AREA of a ramp past the cached taps: each output the exact mean of its
 * 300 sources, so a tap read from the wrong index shows. */
static void
test_resize_wide_ramp(void)
{
    enum { W = 600 };
    static float sf[W];
    for (int i = 0; i < W; i++) {
        sf[i] = (float)i;
    }
    float df[2] = {0};
    velo_image_view_t a = {sf, 1, W, 1, W, 1, 1};
    velo_image_view_t b = {df, 1, 2, 1, 2, 1, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&a, VELO_IMAGE_F32, &b, VELO_IMAGE_AREA));
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, 149.5f, df[0]);
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, 449.5f, df[1]);
}

/* A transparent pixel's colour does not bleed: AREA of opaque red beside
 * transparent green is red at half alpha. */
static void
test_resize_alpha_no_bleed(void)
{
    uint16_t px[8] = {65535, 0, 0, 65535, 0, 65535, 0, 0};
    uint16_t out[4] = {0};
    velo_image_view_t s = {px, 1, 2, 4, 8, 4, 1};
    velo_image_view_t d = {out, 1, 1, 4, 4, 4, 1};
    TEST_ASSERT_TRUE(
        velo_image_resize(&s, VELO_IMAGE_U16, &d, VELO_IMAGE_AREA));
    uint16_t want[4] = {65535, 0, 0, 32768}; /* 32767.5 to even */
    TEST_ASSERT_EQUAL_UINT16_ARRAY(want, out, 4);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_round_u8_edges);
    RUN_TEST(test_to_f32_formats_and_chw);
    RUN_TEST(test_from_f32_chw_ms);
    RUN_TEST(test_round_u16_edges);
    RUN_TEST(test_copy_strides_perm);
    RUN_TEST(test_convert_models);
    RUN_TEST(test_requant_pairs);
    RUN_TEST(test_transfer_u8);
    RUN_TEST(test_resize_bilinear_pillow);
    RUN_TEST(test_resize_nearest_area);
    RUN_TEST(test_resize_constant_every_path);
    RUN_TEST(test_resize_wide_span);
    RUN_TEST(test_resize_wide_ramp);
    RUN_TEST(test_resize_alpha_no_bleed);
    return UNITY_END();
}
