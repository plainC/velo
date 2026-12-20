/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file imagelang.c
 * @brief The `image` module's rows for the emitted C, and the plan forms the
 *        VM's rows share (velo/lang/imagelang.h).
 */
#include "velo/lang/imagelang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/formats/image.h"
#include "velo/formats/png.h"
#include "velo/lang/cgarray.h" /* velo_cgarray's layout, velo_cgarray_ref */
#include "velo/lang/cgobj.h"   /* velo_cgalloc*, velo_cgstr_dup */
#include "velo/lang/cgstr.h"   /* velo_cgstr's layout */
#include "velo/lang/dtype.h"
#include "velo/lang/tensorkern.h"

/* What a misused minting row answers: rank 3, every extent 0, so every
 * bounds check refuses it and nothing is ever written through it. */
static velo_cgarray g_empty3 = {(unsigned char *)0, 0, 0, 3, {0}, {0}, 0};

bool
velo_imagelang_compact_ref(const velo_tensor_ref_t *t)
{
    return t->data != NULL && t->off == 0 &&
           velo_tensor_contiguous(t->shape, t->strides, t->ndim);
}

/* The sample format of storage @p d, false for one no image holds. */
static bool
fmt_of(velo_dtype_t d, velo_image_fmt_t *out)
{
    switch (d) {
    case VELO_DTYPE_U8:
        *out = VELO_IMAGE_U8;
        return true;
    case VELO_DTYPE_U16:
        *out = VELO_IMAGE_U16;
        return true;
    case VELO_DTYPE_F32:
        *out = VELO_IMAGE_F32;
        return true;
    default:
        return false;
    }
}

/* @p p's source view of the three axes of @p t from @p first, CHW when
 * @p p->chw; false unless every extent is at least 1 and C at most 4. */
static bool
plan_view(velo_imagelang_plan_t *p, const velo_tensor_ref_t *t, uint8_t first)
{
    if (t->data == NULL || t->ndim != first + 3 || !fmt_of(t->dtype, &p->fmt)) {
        return false;
    }
    const int64_t *s = t->shape + first;
    const int64_t *st = t->strides + first;
    int ya = p->chw ? 1 : 0;
    int xa = p->chw ? 2 : 1;
    int ca = p->chw ? 0 : 2;
    p->src.h = s[ya];
    p->src.w = s[xa];
    p->src.c = s[ca];
    p->src.sy = st[ya];
    p->src.sx = st[xa];
    p->src.sc = st[ca];
    p->src.data = t->data + (size_t)t->off * velo_dtype_size(t->dtype);
    return p->src.h >= 1 && p->src.w >= 1 && p->src.c >= 1 && p->src.c <= 4;
}

/* @p p's mean/std from @p ms: none when empty, else exactly 2 C of them. */
static bool
plan_ms(velo_imagelang_plan_t *p, const velo_tensor_ref_t *ms)
{
    if (ms == NULL || ms->data == NULL || ms->ndim != 1 ||
        ms->dtype != VELO_DTYPE_F64) {
        return false;
    }
    int64_t n = ms->shape[0];
    p->has_ms = n != 0;
    if (n != 0 && n != 2 * p->src.c) {
        return false;
    }
    for (int64_t k = 0; k < n; k++) {
        p->ms[k] = velo_dtype_load_f64(ms->data, VELO_DTYPE_F64,
                                       (size_t)(ms->off + k * ms->strides[0]));
    }
    return true;
}

bool
velo_imagelang_plan_to(velo_imagelang_plan_t *p, const velo_tensor_ref_t *px,
                       int64_t chw, const velo_tensor_ref_t *ms)
{
    p->chw = false;
    if (!plan_view(p, px, 0) || !plan_ms(p, ms)) {
        return false;
    }
    p->chw = chw != 0;
    int64_t h = p->src.h;
    int64_t w = p->src.w;
    int64_t c = p->src.c;
    p->shape[0] = p->chw ? c : h;
    p->shape[1] = p->chw ? h : w;
    p->shape[2] = p->chw ? w : c;
    return true;
}

bool
velo_imagelang_plan_from(velo_imagelang_plan_t *p, const velo_tensor_ref_t *t,
                         int64_t chw, const velo_tensor_ref_t *ms)
{
    p->chw = chw != 0;
    if (t->dtype != VELO_DTYPE_F32 || !plan_view(p, t, 0) || !plan_ms(p, ms)) {
        return false;
    }
    p->shape[0] = p->src.h;
    p->shape[1] = p->src.w;
    p->shape[2] = p->src.c;
    return true;
}

void
velo_imagelang_run(const velo_imagelang_plan_t *p, bool to_f32,
                   unsigned char *dst, int64_t base)
{
    int64_t h = p->src.h;
    int64_t w = p->src.w;
    int64_t c = p->src.c;
    bool chw = to_f32 && p->chw;
    velo_image_view_t d = {
        dst + (size_t)base * (to_f32 ? sizeof(float) : 1u),
        h,
        w,
        c,
        chw ? w : w * c,
        chw ? 1 : c,
        chw ? h * w : 1,
    };
    const double *ms = p->has_ms ? p->ms : NULL;
    if (to_f32) {
        velo_image_to_f32(&p->src, p->fmt, &d, ms);
    } else {
        velo_image_from_f32(&p->src, &d, ms);
    }
}

/* A compact block of @p shape in @p arena, not zeroed (the plan writes every
 * element), or NULL. */
static velo_cgarray *
mint3(velo_arena_t *arena, velo_dtype_t dt, const int64_t shape[3])
{
    int64_t n = velo_tensor_elems(shape, 3);
    size_t b = velo_array_bytes(dt, n);
    if (b == 0) {
        return NULL;
    }
    velo_cgarray *a = velo_cgalloc(arena, sizeof *a);
    if (a == NULL) {
        return NULL;
    }
    a->velo__data = velo_cgalloc_aligned(arena, b, (size_t)VELO_ARRAY_ALIGN);
    if (a->velo__data == NULL) {
        return NULL;
    }
    a->velo__off = 0;
    a->velo__count = n;
    a->velo__sensitive = 0;
    a->velo__ndim = 3;
    for (int k = 0; k < 3; k++) {
        a->velo__shape[k] = shape[k];
    }
    velo_tensor_row_major_strides(a->velo__shape, 3, a->velo__strides);
    return a;
}

/* @p a as a ref of format @p dt (no array: the empty one, which every plan
 * refuses). */
static velo_tensor_ref_t
ref_of(const struct velo_cgarray *a, velo_dtype_t dt)
{
    if (a == NULL) {
        return velo_cgarray_ref(&g_empty3, (int32_t)dt);
    }
    return velo_cgarray_ref(a, (int32_t)dt);
}

bool
velo_imagelang_compact8(struct velo_cgarray *px)
{
    velo_tensor_ref_t r = ref_of(px, VELO_DTYPE_U8);
    return velo_imagelang_compact_ref(&r);
}

bool
velo_imagelang_compact16(struct velo_cgarray *px)
{
    velo_tensor_ref_t r = ref_of(px, VELO_DTYPE_U16);
    return velo_imagelang_compact_ref(&r);
}

bool
velo_imagelang_compact_f32(struct velo_cgarray *px)
{
    velo_tensor_ref_t r = ref_of(px, VELO_DTYPE_F32);
    return velo_imagelang_compact_ref(&r);
}

/* to_tensor of @p px stored as @p dt. */
static struct velo_cgarray *
to_tensor(velo_arena_t *arena, struct velo_cgarray *px, velo_dtype_t dt,
          int64_t chw, struct velo_cgarray *ms)
{
    velo_tensor_ref_t r = ref_of(px, dt);
    velo_tensor_ref_t m = ref_of(ms, VELO_DTYPE_F64);
    velo_imagelang_plan_t p;
    if (!velo_imagelang_plan_to(&p, &r, chw, &m)) {
        return &g_empty3;
    }
    velo_cgarray *out = mint3(arena, VELO_DTYPE_F32, p.shape);
    if (out == NULL) {
        return &g_empty3;
    }
    velo_imagelang_run(&p, true, out->velo__data, 0);
    return out;
}

struct velo_cgarray *
velo_imagelang_to_tensor8(velo_arena_t *velo__arena, struct velo_cgarray *px,
                          int64_t chw, struct velo_cgarray *ms)
{
    return to_tensor(velo__arena, px, VELO_DTYPE_U8, chw, ms);
}

struct velo_cgarray *
velo_imagelang_to_tensor16(velo_arena_t *velo__arena, struct velo_cgarray *px,
                           int64_t chw, struct velo_cgarray *ms)
{
    return to_tensor(velo__arena, px, VELO_DTYPE_U16, chw, ms);
}

struct velo_cgarray *
velo_imagelang_to_tensor_f32(velo_arena_t *velo__arena, struct velo_cgarray *px,
                             int64_t chw, struct velo_cgarray *ms)
{
    return to_tensor(velo__arena, px, VELO_DTYPE_F32, chw, ms);
}

/* stack's step: image @p i of compact batch @p out from @p px. */
static int64_t
put(struct velo_cgarray *out, int64_t i, struct velo_cgarray *px,
    velo_dtype_t dt, int64_t chw, struct velo_cgarray *ms)
{
    velo_tensor_ref_t r = ref_of(px, dt);
    velo_tensor_ref_t m = ref_of(ms, VELO_DTYPE_F64);
    velo_imagelang_plan_t p;
    if (out == NULL || out->velo__data == NULL || out->velo__ndim != 4 ||
        out->velo__off != 0 || i < 0 || i >= out->velo__shape[0] ||
        !velo_tensor_contiguous(out->velo__shape, out->velo__strides, 4) ||
        !velo_imagelang_plan_to(&p, &r, chw, &m) ||
        out->velo__shape[1] != p.shape[0] ||
        out->velo__shape[2] != p.shape[1] ||
        out->velo__shape[3] != p.shape[2]) {
        return -1;
    }
    velo_imagelang_run(&p, true, out->velo__data,
                       i * p.shape[0] * p.shape[1] * p.shape[2]);
    return 0;
}

int64_t
velo_imagelang_put8(struct velo_cgarray *out, int64_t i,
                    struct velo_cgarray *px, int64_t chw,
                    struct velo_cgarray *ms)
{
    return put(out, i, px, VELO_DTYPE_U8, chw, ms);
}

int64_t
velo_imagelang_put16(struct velo_cgarray *out, int64_t i,
                     struct velo_cgarray *px, int64_t chw,
                     struct velo_cgarray *ms)
{
    return put(out, i, px, VELO_DTYPE_U16, chw, ms);
}

int64_t
velo_imagelang_put_f32(struct velo_cgarray *out, int64_t i,
                       struct velo_cgarray *px, int64_t chw,
                       struct velo_cgarray *ms)
{
    return put(out, i, px, VELO_DTYPE_F32, chw, ms);
}

struct velo_cgarray *
velo_imagelang_from_tensor(velo_arena_t *velo__arena, struct velo_cgarray *t,
                           int64_t chw, struct velo_cgarray *ms)
{
    velo_tensor_ref_t r = ref_of(t, VELO_DTYPE_F32);
    velo_tensor_ref_t m = ref_of(ms, VELO_DTYPE_F64);
    velo_imagelang_plan_t p;
    if (!velo_imagelang_plan_from(&p, &r, chw, &m)) {
        return &g_empty3;
    }
    velo_cgarray *out = mint3(velo__arena, VELO_DTYPE_U8, p.shape);
    if (out == NULL) {
        return &g_empty3;
    }
    velo_imagelang_run(&p, false, out->velo__data, 0);
    return out;
}

/* ---- The ops --------------------------------------------------------- */

velo_dtype_t
velo_imagelang_dtype_of(velo_image_fmt_t f)
{
    return f == VELO_IMAGE_U8    ? VELO_DTYPE_U8
           : f == VELO_IMAGE_U16 ? VELO_DTYPE_U16
                                 : VELO_DTYPE_F32;
}

/* Move @p v's origin to sample (y, x, 0) of the view as it stands. */
static void
shift(velo_image_view_t *v, size_t elem, int64_t y, int64_t x)
{
    v->data = (unsigned char *)v->data +
              (ptrdiff_t)(y * v->sy + x * v->sx) * (ptrdiff_t)elem;
}

/* @p p's view for a crop, flip or rotation of the view it holds. */
static bool
plan_geometry(velo_imagelang_op_t *p, size_t elem, int64_t a, int64_t b,
              int64_t c, int64_t d)
{
    velo_image_view_t *v = &p->src;
    int64_t h = v->h;
    int64_t w = v->w;
    int64_t sy = v->sy;
    int64_t sx = v->sx;
    switch (p->op) {
    case VELO_IMAGELANG_OP_CROP:
        if (a < 0 || b < 0 || c < 1 || d < 1 || a >= w || b >= h || c > w - a ||
            d > h - b) {
            return false;
        }
        shift(v, elem, b, a);
        v->w = c;
        v->h = d;
        return true;
    case VELO_IMAGELANG_OP_FLIP_H:
        shift(v, elem, 0, w - 1);
        v->sx = -sx;
        return true;
    case VELO_IMAGELANG_OP_FLIP_V:
        shift(v, elem, h - 1, 0);
        v->sy = -sy;
        return true;
    case VELO_IMAGELANG_OP_ROTATE90:
        /* numpy's rot90(t, k): k = 1 reads out[i, j] = in[j, W-1-i], k = 2
         * in[H-1-i, W-1-j], k = 3 in[H-1-j, i]. */
        if (a < 0 || a > 3) {
            return false;
        }
        if (a == 1) {
            shift(v, elem, 0, w - 1);
            v->sy = -sx;
            v->sx = sy;
        } else if (a == 2) {
            shift(v, elem, h - 1, w - 1);
            v->sy = -sy;
            v->sx = -sx;
        } else if (a == 3) {
            shift(v, elem, h - 1, 0);
            v->sy = sx;
            v->sx = -sy;
        }
        if (a == 1 || a == 3) {
            v->h = w;
            v->w = h;
        }
        return true;
    default:
        return true;
    }
}

bool
velo_imagelang_plan_op(velo_imagelang_op_t *p, const velo_tensor_ref_t *px,
                       int64_t op, int64_t a, int64_t b, int64_t c, int64_t d)
{
    velo_imagelang_plan_t base;
    base.chw = false;
    if (!plan_view(&base, px, 0) || op < VELO_IMAGELANG_OP_CROP ||
        op > VELO_IMAGELANG_OP_REQUANT) {
        return false;
    }
    p->src = base.src;
    p->fmt = base.fmt;
    p->dfmt = base.fmt;
    p->op = op;
    p->arg = a;
    for (int k = 0; k < 4; k++) {
        p->perm[k] = k;
    }
    size_t elem = velo_dtype_size(px->dtype);
    if (!plan_geometry(p, elem, a, b, c, d)) {
        return false;
    }
    int64_t oc = p->src.c;
    int64_t oh = p->src.h;
    int64_t ow = p->src.w;
    if (op == VELO_IMAGELANG_OP_SWAP_RB) {
        if (oc < 3) {
            return false;
        }
        p->perm[0] = 2;
        p->perm[2] = 0;
    } else if (op == VELO_IMAGELANG_OP_CONVERT) {
        if (a < 1 || a > 4) {
            return false;
        }
        oc = a;
    } else if (op == VELO_IMAGELANG_OP_RESIZE) {
        if (a < 1 || b < 1 || a > VELO_ARRAY_MAX_LEN ||
            b > VELO_ARRAY_MAX_LEN || c < VELO_IMAGE_NEAREST ||
            c > VELO_IMAGE_AREA) {
            return false;
        }
        ow = a;
        oh = b;
        p->arg = c;
    } else if (op == VELO_IMAGELANG_OP_REQUANT) {
        if (a < VELO_IMAGE_U8 || a > VELO_IMAGE_F32) {
            return false;
        }
        p->dfmt = (velo_image_fmt_t)a;
    }
    /* Each factor is at most 2^28 here, so neither product overflows. */
    if (ow * oh > VELO_ARRAY_MAX_LEN || ow * oh * oc > VELO_ARRAY_MAX_LEN) {
        return false;
    }
    p->shape[0] = oh;
    p->shape[1] = ow;
    p->shape[2] = oc;
    return true;
}

bool
velo_imagelang_run_op(const velo_imagelang_op_t *p, unsigned char *dst)
{
    velo_image_view_t d = {dst,
                           p->shape[0],
                           p->shape[1],
                           p->shape[2],
                           p->shape[1] * p->shape[2],
                           p->shape[2],
                           1};
    switch (p->op) {
    case VELO_IMAGELANG_OP_CONVERT:
        velo_image_convert(&p->src, p->fmt, &d);
        return true;
    case VELO_IMAGELANG_OP_TO_LINEAR:
    case VELO_IMAGELANG_OP_TO_SRGB:
        velo_image_transfer(&p->src, p->fmt, &d,
                            p->op == VELO_IMAGELANG_OP_TO_LINEAR);
        return true;
    case VELO_IMAGELANG_OP_RESIZE:
        return velo_image_resize(&p->src, p->fmt, &d,
                                 (velo_image_filter_t)p->arg);
    case VELO_IMAGELANG_OP_REQUANT:
        velo_image_requant(&p->src, p->fmt, &d, p->dfmt);
        return true;
    default:
        velo_image_copy(&p->src,
                        velo_dtype_size(velo_imagelang_dtype_of(p->fmt)), &d,
                        p->perm);
        return true;
    }
}

/* Op @p op of @p px stored as @p dt, minted in @p arena. */
static struct velo_cgarray *
run_op(velo_arena_t *arena, struct velo_cgarray *px, velo_dtype_t dt,
       int64_t op, int64_t a, int64_t b, int64_t c, int64_t d)
{
    velo_tensor_ref_t r = ref_of(px, dt);
    velo_imagelang_op_t p;
    if (!velo_imagelang_plan_op(&p, &r, op, a, b, c, d)) {
        return &g_empty3;
    }
    velo_cgarray *out = mint3(arena, velo_imagelang_dtype_of(p.dfmt), p.shape);
    if (out == NULL) {
        return &g_empty3;
    }
    if (!velo_imagelang_run_op(&p, out->velo__data)) {
        velo_cgalloc_die();
    }
    return out;
}

struct velo_cgarray *
velo_imagelang_op8(velo_arena_t *velo__arena, struct velo_cgarray *px,
                   int64_t op, int64_t a, int64_t b, int64_t c, int64_t d)
{
    return run_op(velo__arena, px, VELO_DTYPE_U8, op, a, b, c, d);
}

struct velo_cgarray *
velo_imagelang_op16(velo_arena_t *velo__arena, struct velo_cgarray *px,
                    int64_t op, int64_t a, int64_t b, int64_t c, int64_t d)
{
    return run_op(velo__arena, px, VELO_DTYPE_U16, op, a, b, c, d);
}

struct velo_cgarray *
velo_imagelang_op_f32(velo_arena_t *velo__arena, struct velo_cgarray *px,
                      int64_t op, int64_t a, int64_t b, int64_t c, int64_t d)
{
    return run_op(velo__arena, px, VELO_DTYPE_F32, op, a, b, c, d);
}

struct velo_cgarray *
velo_imagelang_to16_from8(velo_arena_t *velo__arena, struct velo_cgarray *px)
{
    return run_op(velo__arena, px, VELO_DTYPE_U8, VELO_IMAGELANG_OP_REQUANT,
                  VELO_IMAGE_U16, 0, 0, 0);
}

struct velo_cgarray *
velo_imagelang_to8_from16(velo_arena_t *velo__arena, struct velo_cgarray *px)
{
    return run_op(velo__arena, px, VELO_DTYPE_U16, VELO_IMAGELANG_OP_REQUANT,
                  VELO_IMAGE_U8, 0, 0, 0);
}

struct velo_cgarray *
velo_imagelang_to16_from_f32(velo_arena_t *velo__arena, struct velo_cgarray *px)
{
    return run_op(velo__arena, px, VELO_DTYPE_F32, VELO_IMAGELANG_OP_REQUANT,
                  VELO_IMAGE_U16, 0, 0, 0);
}

/* ---- PNG ------------------------------------------------------------- */

bool
velo_imagelang_put_i64(const velo_tensor_ref_t *dst, const int64_t *v,
                       int64_t n)
{
    if (dst->data == NULL || dst->ndim != 1 || dst->dtype != VELO_DTYPE_I64 ||
        dst->shape[0] < n) {
        return false;
    }
    for (int64_t k = 0; k < n; k++) {
        memcpy(dst->data +
                   (size_t)(dst->off + k * dst->strides[0]) * sizeof(int64_t),
               &v[k], sizeof(int64_t));
    }
    return true;
}

void
velo_imagelang_png_info_of(const unsigned char *d, size_t n, int64_t *v)
{
    velo_png_info_t info;
    int64_t off = -1;
    int st = velo_png_info(d, n, &info, &off);
    v[VELO_IMAGELANG_PNG_STATUS] = st;
    v[VELO_IMAGELANG_PNG_OFFSET] = off;
    v[VELO_IMAGELANG_PNG_WIDTH] = info.width;
    v[VELO_IMAGELANG_PNG_HEIGHT] = info.height;
    v[VELO_IMAGELANG_PNG_DEPTH] = info.depth;
    v[VELO_IMAGELANG_PNG_COLOR_TYPE] = info.color_type;
    v[VELO_IMAGELANG_PNG_INTERLACE] = info.interlace;
    v[VELO_IMAGELANG_PNG_CHANNELS] = info.channels;
    v[VELO_IMAGELANG_PNG_BITS] = info.bits;
    v[VELO_IMAGELANG_PNG_SPACE] = info.space;
    v[VELO_IMAGELANG_PNG_NTEXT] = info.ntext;
    v[VELO_IMAGELANG_PNG_NLAYERS] = info.nlayers;
    v[VELO_IMAGELANG_PNG_NCABX] = info.ncabx;
    v[VELO_IMAGELANG_PNG_CABX_OFF] = info.cabx_off;
    v[VELO_IMAGELANG_PNG_CABX_LEN] = info.cabx_len;
}

char *
velo_imagelang_png_meta_of(const unsigned char *d, size_t n, int64_t cap,
                           int64_t st[3], size_t *len)
{
    velo_png_info_t info;
    char *out = NULL;
    size_t used = 0;
    *len = 0;
    st[1] = -1;
    st[2] = 0;
    st[0] = velo_png_info(d, n, &info, &st[1]);
    if (st[0] == VELO_PNG_OK) {
        size_t total = cap <= 0 ? 0
                       : (uint64_t)cap > VELO_PNG_TEXT_TOTAL_MAX
                           ? VELO_PNG_TEXT_TOTAL_MAX
                           : (size_t)cap;
        st[0] = velo_png_meta_within(d, n, info.ntext, total, &used, &out, len,
                                     &st[1]);
        st[2] = (int64_t)used;
    }
    return out;
}

/* `_png_layers`: the `veLY` headers of @p d into @p v (the status, the
 * offset, then VELO_IMAGELANG_PNG_LAYER_SLOTS per layer; @p v_len slots)
 * and their names as a malloc'd NUL-ended blob; false for a misuse (@p v
 * too short for the file's layers; nothing returned). */
static bool
png_layers_of(const unsigned char *d, size_t n, int64_t *v, int64_t v_len,
              char **names, size_t *names_len)
{
    velo_png_info_t info;
    *names = NULL;
    *names_len = 0;
    if (v_len < 2) {
        return false;
    }
    v[1] = -1;
    v[0] = velo_png_info(d, n, &info, &v[1]);
    if (v[0] != VELO_PNG_OK) {
        return true;
    }
    if (info.nlayers > (v_len - 2) / VELO_IMAGELANG_PNG_LAYER_SLOTS) {
        return false;
    }
    velo_png_layer_t *ls = (velo_png_layer_t *)malloc(
        sizeof *ls * (size_t)(info.nlayers > 0 ? info.nlayers : 1));
    if (ls == NULL) {
        v[0] = VELO_PNG_ERR_MEMORY;
        return true;
    }
    v[0] = velo_png_layers(d, n, info.nlayers, ls, names, names_len, &v[1]);
    for (int64_t k = 0; v[0] == VELO_PNG_OK && k < info.nlayers; k++) {
        int64_t *s = v + 2 + k * VELO_IMAGELANG_PNG_LAYER_SLOTS;
        s[0] = ls[k].offset;
        s[1] = ls[k].length;
        s[2] = ls[k].format;
        s[3] = ls[k].space;
    }
    free(ls);
    return true;
}

int64_t
velo_imagelang_png_decode_into(const unsigned char *d, size_t n,
                               int64_t channels, const velo_tensor_ref_t *px,
                               int bits)
{
    velo_png_info_t info;
    int64_t off = -1;
    velo_dtype_t want = bits == 16 ? VELO_DTYPE_U16 : VELO_DTYPE_U8;
    if (px->ndim != 3 || px->dtype != want || channels < 0 || channels > 4 ||
        !velo_imagelang_compact_ref(px)) {
        return -1;
    }
    int st = velo_png_info(d, n, &info, &off);
    if (st != VELO_PNG_OK) {
        return st;
    }
    int64_t c = channels != 0 ? channels : info.channels;
    if (px->shape[0] != info.height || px->shape[1] != info.width ||
        px->shape[2] != c || (bits == 16 && info.bits != 16)) {
        return -1;
    }
    size_t bytes =
        (size_t)velo_tensor_elems(px->shape, 3) * velo_dtype_size(px->dtype);
    return velo_png_decode(d, n, &info, bits, (int)c, px->data, bytes);
}

unsigned char *
velo_imagelang_png_encode_of(const velo_tensor_ref_t *px, int64_t space,
                             int64_t level, const unsigned char *meta,
                             size_t meta_len, int64_t st[2], size_t *len)
{
    velo_image_fmt_t fmt;
    unsigned char *out = NULL;
    *len = 0;
    st[0] = -1;
    st[1] = -1;
    if (px->data == NULL || px->ndim != 3 || !fmt_of(px->dtype, &fmt) ||
        fmt == VELO_IMAGE_F32 || space < 0 || space > 2 || level < 0 ||
        level > 9) {
        return NULL;
    }
    velo_image_view_t v = {
        px->data + (size_t)px->off * velo_dtype_size(px->dtype),
        px->shape[0],
        px->shape[1],
        px->shape[2],
        px->strides[0],
        px->strides[1],
        px->strides[2],
    };
    if (v.h < 1 || v.w < 1 || v.c < 1 || v.c > 4) {
        return NULL;
    }
    st[0] = velo_png_encode(&v, fmt, (int)level, (int)space, meta, meta_len,
                            &out, len);
    return out;
}

/* The bytes of @p s ("" for none). */
static const unsigned char *
str_bytes(const struct velo_cgstr *s, size_t *n)
{
    if (s == NULL || s->velo__bytes == NULL) {
        *n = 0;
        return (const unsigned char *)"";
    }
    *n = (size_t)s->velo__len;
    return (const unsigned char *)s->velo__bytes;
}

/* A malloc'd span minted into @p arena ("" for NULL); frees it. */
static struct velo_cgstr *
mint_owned(velo_arena_t *arena, void *bytes, size_t len)
{
    velo_cgstr view = {bytes != NULL ? (const char *)bytes : "",
                       bytes != NULL ? (int64_t)len : 0};
    struct velo_cgstr *out = velo_cgstr_dup(arena, &view);
    free(bytes);
    return out;
}

int64_t
velo_imagelang_png_info(struct velo_cgstr *data, struct velo_cgarray *v)
{
    size_t n;
    const unsigned char *d = str_bytes(data, &n);
    int64_t out[VELO_IMAGELANG_PNG_INFO_LEN];
    velo_tensor_ref_t r = ref_of(v, VELO_DTYPE_I64);
    velo_imagelang_png_info_of(d, n, out);
    if (!velo_imagelang_put_i64(&r, out, VELO_IMAGELANG_PNG_INFO_LEN)) {
        return -1;
    }
    return out[VELO_IMAGELANG_PNG_STATUS];
}

struct velo_cgstr *
velo_imagelang_png_meta(velo_arena_t *velo__arena, struct velo_cgstr *data,
                        int64_t cap, struct velo_cgarray *st)
{
    size_t n;
    const unsigned char *d = str_bytes(data, &n);
    int64_t s[3];
    size_t len = 0;
    char *blob = velo_imagelang_png_meta_of(d, n, cap, s, &len);
    velo_tensor_ref_t r = ref_of(st, VELO_DTYPE_I64);
    if (!velo_imagelang_put_i64(&r, s, 3)) {
        free(blob);
        blob = NULL;
    }
    return mint_owned(velo__arena, blob, len);
}

char *
velo_imagelang_png_layers_ref(const unsigned char *d, size_t n,
                              const velo_tensor_ref_t *r, size_t *len)
{
    int64_t v_len = r->data != NULL && r->ndim == 1 ? r->shape[0] : 0;
    int64_t *v =
        (int64_t *)calloc((size_t)(v_len > 2 ? v_len : 2), sizeof(int64_t));
    char *names = NULL;
    *len = 0;
    if (v == NULL) {
        return NULL;
    }
    if (!png_layers_of(d, n, v, v_len, &names, len)) {
        v[0] = -1;
        v[1] = -1;
        v_len = v_len < 2 ? v_len : 2;
    }
    if (!velo_imagelang_put_i64(r, v, v_len)) {
        free(names);
        names = NULL;
        *len = 0;
    }
    free(v);
    return names;
}

struct velo_cgstr *
velo_imagelang_png_layers(velo_arena_t *velo__arena, struct velo_cgstr *data,
                          struct velo_cgarray *v)
{
    size_t n;
    const unsigned char *d = str_bytes(data, &n);
    velo_tensor_ref_t r = ref_of(v, VELO_DTYPE_I64);
    size_t len = 0;
    char *names = velo_imagelang_png_layers_ref(d, n, &r, &len);
    return mint_owned(velo__arena, names, len);
}

int64_t
velo_imagelang_png_decode8(struct velo_cgstr *data, int64_t channels,
                           struct velo_cgarray *px)
{
    size_t n;
    const unsigned char *d = str_bytes(data, &n);
    velo_tensor_ref_t r = ref_of(px, VELO_DTYPE_U8);
    return velo_imagelang_png_decode_into(d, n, channels, &r, 8);
}

int64_t
velo_imagelang_png_decode16(struct velo_cgstr *data, int64_t channels,
                            struct velo_cgarray *px)
{
    size_t n;
    const unsigned char *d = str_bytes(data, &n);
    velo_tensor_ref_t r = ref_of(px, VELO_DTYPE_U16);
    return velo_imagelang_png_decode_into(d, n, channels, &r, 16);
}

/* `_png_encode*` of @p px stored as @p dt. */
static struct velo_cgstr *
png_encode(velo_arena_t *arena, struct velo_cgarray *px, velo_dtype_t dt,
           int64_t space, int64_t level, struct velo_cgstr *meta,
           struct velo_cgarray *st)
{
    size_t mn;
    const unsigned char *m = str_bytes(meta, &mn);
    velo_tensor_ref_t r = ref_of(px, dt);
    int64_t s[2];
    size_t len = 0;
    unsigned char *png =
        velo_imagelang_png_encode_of(&r, space, level, m, mn, s, &len);
    velo_tensor_ref_t sr = ref_of(st, VELO_DTYPE_I64);
    if (!velo_imagelang_put_i64(&sr, s, 2)) {
        free(png);
        png = NULL;
    }
    return mint_owned(arena, png, len);
}

struct velo_cgstr *
velo_imagelang_png_encode8(velo_arena_t *velo__arena, struct velo_cgarray *px,
                           int64_t space, int64_t level,
                           struct velo_cgstr *meta, struct velo_cgarray *st)
{
    return png_encode(velo__arena, px, VELO_DTYPE_U8, space, level, meta, st);
}

struct velo_cgstr *
velo_imagelang_png_encode16(velo_arena_t *velo__arena, struct velo_cgarray *px,
                            int64_t space, int64_t level,
                            struct velo_cgstr *meta, struct velo_cgarray *st)
{
    return png_encode(velo__arena, px, VELO_DTYPE_U16, space, level, meta, st);
}

unsigned char *
velo_imagelang_png_layer_chunk_of(const unsigned char *name, size_t name_len,
                                  int64_t space, const unsigned char *payload,
                                  size_t payload_len, int64_t st[2],
                                  size_t *len)
{
    unsigned char *out = NULL;
    st[1] = -1;
    st[0] = velo_png_layer_chunk(name, name_len,
                                 space < 0 || space > 2 ? -1 : (int)space,
                                 payload, payload_len, &out, len);
    return out;
}

struct velo_cgstr *
velo_imagelang_png_layer_chunk(velo_arena_t *velo__arena,
                               struct velo_cgstr *name, int64_t space,
                               struct velo_cgstr *payload,
                               struct velo_cgarray *st)
{
    size_t nn;
    size_t pn;
    const unsigned char *nm = str_bytes(name, &nn);
    const unsigned char *p = str_bytes(payload, &pn);
    int64_t s[2];
    size_t len = 0;
    unsigned char *chunk =
        velo_imagelang_png_layer_chunk_of(nm, nn, space, p, pn, s, &len);
    velo_tensor_ref_t r = ref_of(st, VELO_DTYPE_I64);
    if (!velo_imagelang_put_i64(&r, s, 2)) {
        free(chunk);
        chunk = NULL;
    }
    return mint_owned(velo__arena, chunk, len);
}
