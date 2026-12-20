/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_image.c
 * @brief The VM's `image` module rows: each runs the plan the emitted C's
 *        entry runs (velo/lang/imagelang.h over velo/formats/image.h), so
 *        both backends share one kernel.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/lang/array.h"
#include "velo/lang/dtype.h"
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_OOM */
#include "velo/lang/imagelang.h"
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/tensorkern.h"
#include "velo/lang/value.h"
#include "velo/types.h"

/* The ref of array argument @p v (NULL data for none). */
static velo_tensor_ref_t
ref_of(const velo_lang_value_t *v)
{
    static const int64_t zero[VELO_TENSOR_MAX_RANK] = {0};
    const struct velo_lang_array *a = v->as.array;
    velo_tensor_ref_t r;
    if (a == NULL) {
        r.data = NULL;
        r.shape = zero;
        r.strides = zero;
        r.off = 0;
        r.dtype = VELO_DTYPE_U8;
        r.ndim = 0;
        return r;
    }
    r.data = a->data;
    r.shape = a->shape;
    r.strides = a->strides;
    r.off = a->offset;
    r.dtype = a->dtype;
    r.ndim = a->ndim;
    return r;
}

/* A row handed what image.velo never passes: a fault naming the row. */
static bool
misuse(velo_lang_native_ctx_t *ctx, const char *row)
{
    ctx->error = VELO_ERROR_LANG_RUNTIME;
    snprintf(ctx->msg, sizeof ctx->msg, "image: '%s' given a misused argument",
             row);
    return false;
}

/* A new block of @p shape for @p p's result, filled; false on OOM. */
static bool
mint_run(velo_lang_native_ctx_t *ctx, const velo_imagelang_plan_t *p,
         bool to_f32, velo_lang_value_t *out)
{
    struct velo_lang_array *arr =
        ctx->arrays != NULL
            ? velo_lang_array_new(ctx->arrays,
                                  to_f32 ? VELO_DTYPE_F32 : VELO_DTYPE_U8,
                                  p->shape, 3)
            : NULL;
    if (arr == NULL || arr->data == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    velo_imagelang_run(p, to_f32, arr->data, 0);
    *out = velo_lang_array_value(arr);
    return true;
}

/* `_compact*(px)`. */
static bool
compact(const velo_lang_value_t *a, velo_lang_value_t *out)
{
    velo_tensor_ref_t r = ref_of(&a[0]);
    *out = velo_lang_bool(velo_imagelang_compact_ref(&r));
    return true;
}

bool
nat_image_compact8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    return compact(a, out);
}

bool
nat_image_compact16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    return compact(a, out);
}

bool
nat_image_compact_f32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    return compact(a, out);
}

/* `_to_tensor*(px, chw, ms)`. */
static bool
to_tensor(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
          velo_lang_value_t *out, const char *row)
{
    velo_tensor_ref_t r = ref_of(&a[0]);
    velo_tensor_ref_t m = ref_of(&a[2]);
    velo_imagelang_plan_t p;
    if (!velo_imagelang_plan_to(&p, &r, a[1].as.i, &m)) {
        return misuse(ctx, row);
    }
    return mint_run(ctx, &p, true, out);
}

bool
nat_image_to_tensor8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    return to_tensor(ctx, a, out, "to_tensor8");
}

bool
nat_image_to_tensor16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    return to_tensor(ctx, a, out, "to_tensor16");
}

bool
nat_image_to_tensor_f32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    return to_tensor(ctx, a, out, "to_tensor_f32");
}

/* `_put*(out, i, px, chw, ms)`: 0, or -1 for a misuse (the C entry's
 * answer, which image.velo faults on). */
static bool
put(const velo_lang_value_t *a, velo_lang_value_t *out)
{
    velo_tensor_ref_t o = ref_of(&a[0]);
    velo_tensor_ref_t r = ref_of(&a[2]);
    velo_tensor_ref_t m = ref_of(&a[4]);
    int64_t i = a[1].as.i;
    velo_imagelang_plan_t p;
    if (o.data == NULL || o.ndim != 4 || o.dtype != VELO_DTYPE_F32 ||
        !velo_imagelang_compact_ref(&o) || i < 0 || i >= o.shape[0] ||
        !velo_imagelang_plan_to(&p, &r, a[3].as.i, &m) ||
        o.shape[1] != p.shape[0] || o.shape[2] != p.shape[1] ||
        o.shape[3] != p.shape[2]) {
        *out = velo_lang_int(-1);
        return true;
    }
    velo_imagelang_run(&p, true, o.data,
                       i * p.shape[0] * p.shape[1] * p.shape[2]);
    *out = velo_lang_int(0);
    return true;
}

bool
nat_image_put8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    return put(a, out);
}

bool
nat_image_put16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    return put(a, out);
}

bool
nat_image_put_f32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    return put(a, out);
}

bool
nat_image_from_tensor(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_tensor_ref_t r = ref_of(&a[0]);
    velo_tensor_ref_t m = ref_of(&a[2]);
    velo_imagelang_plan_t p;
    if (!velo_imagelang_plan_from(&p, &r, a[1].as.i, &m)) {
        return misuse(ctx, "from_tensor");
    }
    return mint_run(ctx, &p, false, out);
}

/* ---- The ops --------------------------------------------------------- */

/* Op @p op of pixels argument @p px into a new block; a fault on a misuse
 * or OOM. */
static bool
op_row(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *px, int64_t op,
       const int64_t args[4], velo_lang_value_t *out, const char *row)
{
    velo_tensor_ref_t r = ref_of(px);
    velo_imagelang_op_t p;
    if (!velo_imagelang_plan_op(&p, &r, op, args[0], args[1], args[2],
                                args[3])) {
        return misuse(ctx, row);
    }
    velo_dtype_t dt = velo_imagelang_dtype_of(p.dfmt);
    struct velo_lang_array *arr =
        ctx->arrays != NULL ? velo_lang_array_new(ctx->arrays, dt, p.shape, 3)
                            : NULL;
    if (arr == NULL || arr->data == NULL ||
        !velo_imagelang_run_op(&p, arr->data)) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    *out = velo_lang_array_value(arr);
    return true;
}

/* `_op*(px, op, a, b, c, d)`. */
static bool
op_args(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
        velo_lang_value_t *out, const char *row)
{
    int64_t args[4] = {a[2].as.i, a[3].as.i, a[4].as.i, a[5].as.i};
    return op_row(ctx, &a[0], a[1].as.i, args, out, row);
}

bool
nat_image_op8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    return op_args(ctx, a, out, "op8");
}

bool
nat_image_op16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return op_args(ctx, a, out, "op16");
}

bool
nat_image_op_f32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    return op_args(ctx, a, out, "op_f32");
}

/* `_to*_from*(px)`: @p px's samples as format @p fmt. */
static bool
requant(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
        velo_image_fmt_t fmt, velo_lang_value_t *out, const char *row)
{
    int64_t args[4] = {(int64_t)fmt, 0, 0, 0};
    return op_row(ctx, &a[0], VELO_IMAGELANG_OP_REQUANT, args, out, row);
}

bool
nat_image_to16_from8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    return requant(ctx, a, VELO_IMAGE_U16, out, "to16_from8");
}

bool
nat_image_to8_from16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    return requant(ctx, a, VELO_IMAGE_U8, out, "to8_from16");
}

bool
nat_image_to16_from_f32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    return requant(ctx, a, VELO_IMAGE_U16, out, "to16_from_f32");
}

/* ---- PNG ------------------------------------------------------------- */

/* The bytes of bytes argument @p v. */
static const unsigned char *
bytes_of(const velo_lang_value_t *v, size_t *n)
{
    *n = velo_lang_str_len(v->as.str);
    return (const unsigned char *)velo_lang_str_bytes(v->as.str);
}

/* A malloc'd span as a VM str/bytes value ("" for NULL); false on OOM.
 * Frees it. */
static bool
span_out(velo_lang_native_ctx_t *ctx, void *bytes, size_t len,
         velo_lang_value_t *out)
{
    struct velo_lang_string *s = nat_str_dup(
        ctx, bytes != NULL ? (const char *)bytes : "", bytes != NULL ? len : 0);
    free(bytes);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_image_png_info(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len;
    const unsigned char *d = bytes_of(&a[0], &len);
    int64_t v[VELO_IMAGELANG_PNG_INFO_LEN];
    velo_tensor_ref_t r = ref_of(&a[1]);
    velo_imagelang_png_info_of(d, len, v);
    if (!velo_imagelang_put_i64(&r, v, VELO_IMAGELANG_PNG_INFO_LEN)) {
        return misuse(ctx, "png_info");
    }
    *out = velo_lang_int(v[VELO_IMAGELANG_PNG_STATUS]);
    return true;
}

bool
nat_image_png_meta(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len;
    const unsigned char *d = bytes_of(&a[0], &len);
    int64_t st[3];
    size_t blen = 0;
    velo_tensor_ref_t r = ref_of(&a[2]);
    char *blob = velo_imagelang_png_meta_of(d, len, a[1].as.i, st, &blen);
    if (!velo_imagelang_put_i64(&r, st, 3)) {
        free(blob);
        return misuse(ctx, "png_meta");
    }
    return span_out(ctx, blob, blen, out);
}

bool
nat_image_png_layers(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len;
    const unsigned char *d = bytes_of(&a[0], &len);
    velo_tensor_ref_t r = ref_of(&a[1]);
    size_t blen = 0;
    char *names = velo_imagelang_png_layers_ref(d, len, &r, &blen);
    return span_out(ctx, names, blen, out);
}

/* `_png_decode*(data, channels, mut px)`. */
static bool
png_decode(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
           velo_lang_value_t *out, int bits, const char *row)
{
    size_t len;
    const unsigned char *d = bytes_of(&a[0], &len);
    velo_tensor_ref_t r = ref_of(&a[2]);
    int64_t st = velo_imagelang_png_decode_into(d, len, a[1].as.i, &r, bits);
    if (st < 0) {
        return misuse(ctx, row);
    }
    *out = velo_lang_int(st);
    return true;
}

bool
nat_image_png_decode8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    return png_decode(ctx, a, out, 8, "png_decode8");
}

bool
nat_image_png_decode16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)n;
    return png_decode(ctx, a, out, 16, "png_decode16");
}

/* `_png_encode*(px, space, level, meta, mut st)`. */
static bool
png_encode(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
           velo_lang_value_t *out, const char *row)
{
    size_t mlen;
    const unsigned char *m = bytes_of(&a[3], &mlen);
    velo_tensor_ref_t px = ref_of(&a[0]);
    velo_tensor_ref_t sr = ref_of(&a[4]);
    int64_t st[2];
    size_t len = 0;
    unsigned char *png = velo_imagelang_png_encode_of(&px, a[1].as.i, a[2].as.i,
                                                      m, mlen, st, &len);
    if (st[0] < 0 || !velo_imagelang_put_i64(&sr, st, 2)) {
        free(png);
        return misuse(ctx, row);
    }
    return span_out(ctx, png, len, out);
}

bool
nat_image_png_encode8(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    return png_encode(ctx, a, out, "png_encode8");
}

bool
nat_image_png_encode16(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)n;
    return png_encode(ctx, a, out, "png_encode16");
}

bool
nat_image_png_layer_chunk(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)n;
    size_t nn;
    size_t pn;
    const unsigned char *nm = bytes_of(&a[0], &nn);
    const unsigned char *p = bytes_of(&a[2], &pn);
    velo_tensor_ref_t sr = ref_of(&a[3]);
    int64_t st[2];
    size_t len = 0;
    unsigned char *chunk =
        velo_imagelang_png_layer_chunk_of(nm, nn, a[1].as.i, p, pn, st, &len);
    if (!velo_imagelang_put_i64(&sr, st, 2)) {
        free(chunk);
        return misuse(ctx, "png_layer_chunk");
    }
    return span_out(ctx, chunk, len, out);
}
