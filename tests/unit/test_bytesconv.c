/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_bytesconv.c
 * @brief `velo/lang/bytesconv.h`, the one core behind `to_le_bytes`,
 *        `from_le_bytes` and `fs.read_into` (gitea #1709).
 *
 * The language-level cases (test_lang_codegen_bytesconv) pin each format's
 * bits on this machine, which is little-endian, so they never run the
 * big-endian arm. This file runs it on purpose: every encode and decode is
 * asserted with `swap` false AND true against hand-written byte images. The
 * element-count rule and its fault wording are pinned here too.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/bytesconv.h"
#include "velo/lang/dtype.h"
#include "velo/lang/tensorkern.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A rank-1 ref over @p data, @p n elements of @p d, stride @p stride. */
static velo_tensor_ref_t
ref1(unsigned char *data, velo_dtype_t d, int64_t *shape, int64_t *strides,
     int64_t n, int64_t stride, int64_t off)
{
    shape[0] = n;
    strides[0] = stride;
    velo_tensor_ref_t r;
    r.data = data;
    r.shape = shape;
    r.strides = strides;
    r.off = off;
    r.dtype = d;
    r.ndim = 1;
    return r;
}

static void
test_host_is_little_endian_here(void)
{
    /* The CI hosts are all little-endian; were one not, the language cases
     * would be the ones exercising the swap and this file the plain copy. */
    TEST_ASSERT_FALSE(velo_bytesconv_swap_needed());
}

/* An F32 block's image, plain and byte-reversed per element. */
static void
test_encode_contiguous_both_orders(void)
{
    /* 1.5f = 0x3fc00000, -2.0f = 0xc0000000, in host (LE) storage. */
    unsigned char store[8] = {0x00, 0x00, 0xc0, 0x3f, 0x00, 0x00, 0x00, 0xc0};
    int64_t sh[1];
    int64_t st[1];
    velo_tensor_ref_t r = ref1(store, VELO_DTYPE_F32, sh, st, 2, 1, 0);
    TEST_ASSERT_EQUAL_size_t(8, velo_bytesconv_size(&r));
    unsigned char out[8];
    TEST_ASSERT_TRUE(velo_bytesconv_encode(out, &r, false));
    TEST_ASSERT_EQUAL_MEMORY(store, out, 8);
    unsigned char rev[8] = {0x3f, 0xc0, 0x00, 0x00, 0xc0, 0x00, 0x00, 0x00};
    TEST_ASSERT_TRUE(velo_bytesconv_encode(out, &r, true));
    TEST_ASSERT_EQUAL_MEMORY(rev, out, 8);
}

/* A strided view is read through its strides, and the offset counts. */
static void
test_encode_strided_view(void)
{
    /* I16 elements 1..6; the view takes elements 1, 3, 5 (offset 1, step
     * 2): 2, 4, 6. */
    unsigned char store[12] = {1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0};
    int64_t sh[1];
    int64_t st[1];
    velo_tensor_ref_t r = ref1(store, VELO_DTYPE_I16, sh, st, 3, 2, 1);
    unsigned char out[6];
    TEST_ASSERT_TRUE(velo_bytesconv_encode(out, &r, false));
    unsigned char want[6] = {2, 0, 4, 0, 6, 0};
    TEST_ASSERT_EQUAL_MEMORY(want, out, 6);
    TEST_ASSERT_TRUE(velo_bytesconv_encode(out, &r, true));
    unsigned char want_be[6] = {0, 2, 0, 4, 0, 6};
    TEST_ASSERT_EQUAL_MEMORY(want_be, out, 6);
}

/* Decoding stores bits verbatim (an F64 NaN payload survives) and, swapped,
 * reverses each element; decode_n leaves the elements past n alone. */
static void
test_decode_both_orders_and_prefix(void)
{
    unsigned char le[16] = {0x01, 0, 0, 0, 0, 0, 0xf8, 0x7f,
                            0,    0, 0, 0, 0, 0, 0xf0, 0x3f};
    unsigned char store[16];
    memset(store, 0xaa, sizeof store);
    int64_t sh[1];
    int64_t st[1];
    velo_tensor_ref_t r = ref1(store, VELO_DTYPE_F64, sh, st, 2, 1, 0);
    TEST_ASSERT_TRUE(velo_bytesconv_decode(&r, le, false));
    TEST_ASSERT_EQUAL_MEMORY(le, store, 16);
    unsigned char be[16] = {0x7f, 0xf8, 0, 0, 0, 0, 0, 0x01,
                            0x3f, 0xf0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_TRUE(velo_bytesconv_decode(&r, be, true));
    TEST_ASSERT_EQUAL_MEMORY(le, store, 16);
    memset(store, 0xaa, sizeof store);
    TEST_ASSERT_TRUE(velo_bytesconv_decode_n(&r, le, 1, false));
    TEST_ASSERT_EQUAL_MEMORY(le, store, 8);
    for (size_t i = 8; i < 16; i++) {
        TEST_ASSERT_EQUAL_HEX8(0xaa, store[i]);
    }
    TEST_ASSERT_FALSE(velo_bytesconv_decode_n(&r, le, 3, false));
    TEST_ASSERT_FALSE(velo_bytesconv_decode_n(&r, le, -1, false));
}

/* A strided destination is written through its strides only. */
static void
test_decode_strided_destination(void)
{
    unsigned char store[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    int64_t sh[1];
    int64_t st[1];
    velo_tensor_ref_t r = ref1(store, VELO_DTYPE_U8, sh, st, 4, 2, 0);
    unsigned char src[4] = {1, 2, 3, 4};
    TEST_ASSERT_TRUE(velo_bytesconv_decode(&r, src, true));
    unsigned char want[8] = {1, 9, 2, 9, 3, 9, 4, 9};
    TEST_ASSERT_EQUAL_MEMORY(want, store, 8);
}

/* A NULL block, a bad shape: nothing written, false answered. */
static void
test_refusals(void)
{
    int64_t sh[1];
    int64_t st[1];
    unsigned char out[4];
    velo_tensor_ref_t r = ref1(NULL, VELO_DTYPE_F32, sh, st, 1, 1, 0);
    TEST_ASSERT_FALSE(velo_bytesconv_encode(out, &r, false));
    TEST_ASSERT_FALSE(velo_bytesconv_decode(&r, out, false));
    r = ref1(out, VELO_DTYPE_F32, sh, st, -1, 1, 0);
    TEST_ASSERT_EQUAL_size_t(0, velo_bytesconv_size(&r));
    TEST_ASSERT_FALSE(velo_bytesconv_encode(out, &r, false));
    /* An EMPTY block (gitea #1844) is no refusal: no bytes, nothing written. */
    r = ref1(out, VELO_DTYPE_F32, sh, st, 0, 1, 0);
    TEST_ASSERT_EQUAL_size_t(0, velo_bytesconv_size(&r));
    TEST_ASSERT_TRUE(velo_bytesconv_encode(out, &r, false));
    TEST_ASSERT_TRUE(velo_bytesconv_decode(&r, out, false));
}

/* from_le_bytes' element count, and the one wording of each refusal. */
static void
test_count_and_fault_text(void)
{
    TEST_ASSERT_EQUAL_INT64(2, velo_bytesconv_count(VELO_DTYPE_F32, 8));
    TEST_ASSERT_EQUAL_INT64(3, velo_bytesconv_count(VELO_DTYPE_U8, 3));
    TEST_ASSERT_EQUAL_INT64(1, velo_bytesconv_count(VELO_DTYPE_BF16, 2));
    TEST_ASSERT_EQUAL_INT64(-1, velo_bytesconv_count(VELO_DTYPE_F32, 7));
    TEST_ASSERT_EQUAL_INT64(0, velo_bytesconv_count(VELO_DTYPE_F64, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_bytesconv_count(VELO_DTYPE_U8, VELO_ARRAY_MAX_LEN + 1));
    TEST_ASSERT_EQUAL_INT64(
        VELO_ARRAY_MAX_LEN,
        velo_bytesconv_count(VELO_DTYPE_U8, VELO_ARRAY_MAX_LEN));
    char msg[160];
    velo_bytesconv_count_fault(msg, sizeof msg, VELO_DTYPE_F32, 7);
    TEST_ASSERT_EQUAL_STRING("from_le_bytes(): 7 bytes is not a whole number "
                             "of 4-byte F32 elements",
                             msg);
    velo_bytesconv_count_fault(msg, sizeof msg, VELO_DTYPE_U8,
                               VELO_ARRAY_MAX_LEN + 1);
    TEST_ASSERT_EQUAL_STRING("from_le_bytes(): 268435457 bytes make "
                             "268435457 elements, more than an Array holds "
                             "(at most 268435456)",
                             msg);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_host_is_little_endian_here);
    RUN_TEST(test_encode_contiguous_both_orders);
    RUN_TEST(test_encode_strided_view);
    RUN_TEST(test_decode_both_orders_and_prefix);
    RUN_TEST(test_decode_strided_destination);
    RUN_TEST(test_refusals);
    RUN_TEST(test_count_and_fault_text);
    return UNITY_END();
}
