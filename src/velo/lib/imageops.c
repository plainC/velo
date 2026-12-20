/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime AND MIT-CMU
 */

/**
 * @file imageops.c
 * @brief velo/formats/image.h's ops (docs/image-design.md section 4): the
 *        copies a crop, flip, rotation or channel swap is, the channel
 *        models, the sample formats, the sRGB curve and the resize filters.
 *
 * The BILINEAR resize follows Pillow's (the Python Imaging Library fork)
 * src/libImaging/Resample.c (precompute_coeffs, normalize_coeffs_8bpc,
 * clip8, the 8-bit passes) and Convert.c (MULDIV255, rgbA2rgba), so that
 * an 8-bit result equals Pillow's: those routines are under Pillow's
 * MIT-CMU license as well as velo's. Copyright (c) 1997-2011 Secret Labs
 * AB, (c) 1995-2011 Fredrik Lundh, (c) 2010 Jeffrey A. Clark and
 * contributors; the permission notice is LICENSES/MIT-CMU.txt.
 */
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/image.h"

/* Sample (y, x, c) of @p v: its element index, which may be negative
 * relative to v->data when a stride is. */
static ptrdiff_t
at3(const velo_image_view_t *v, int64_t y, int64_t x, int64_t c)
{
    return (ptrdiff_t)(y * v->sy + x * v->sx + c * v->sc);
}

/* Element @p at of @p v's samples of format @p fmt, as a double in the
 * format's own units (0..255, 0..65535, the float). */
static double
rd(const velo_image_view_t *v, velo_image_fmt_t fmt, ptrdiff_t at)
{
    switch (fmt) {
    case VELO_IMAGE_U8:
        return (double)((const uint8_t *)v->data)[at];
    case VELO_IMAGE_U16:
        return (double)((const uint16_t *)v->data)[at];
    default:
        return (double)((const float *)v->data)[at];
    }
}

/* Store @p x (the format's own units) at element @p at of @p v: rounded
 * half to even and clamped for an integer format. */
static void
wr(const velo_image_view_t *v, velo_image_fmt_t fmt, ptrdiff_t at, double x)
{
    switch (fmt) {
    case VELO_IMAGE_U8:
        ((uint8_t *)v->data)[at] = velo_image_round_u8(x);
        break;
    case VELO_IMAGE_U16:
        ((uint16_t *)v->data)[at] = velo_image_round_u16(x);
        break;
    default:
        ((float *)v->data)[at] = (float)x;
        break;
    }
}

/* The largest sample of @p fmt: opaque alpha, full intensity. */
static double
fmt_max(velo_image_fmt_t fmt)
{
    return fmt == VELO_IMAGE_U8 ? 255.0 : fmt == VELO_IMAGE_U16 ? 65535.0 : 1.0;
}

uint16_t
velo_image_round_u16(double x)
{
    if (!(x > 0.0)) { /* NaN and every value at or below 0 */
        return 0;
    }
    if (x >= 65535.0) {
        return 65535;
    }
    int64_t r = (int64_t)x;   /* the floor: x is positive */
    double d = x - (double)r; /* exact: x is below 2^16 */
    if (d > 0.5 || (d == 0.5 && (r & 1) != 0)) {
        r++;
    }
    return (uint16_t)r;
}

void
velo_image_copy(const velo_image_view_t *src, size_t elem,
                const velo_image_view_t *dst, const int *perm)
{
    const unsigned char *s = (const unsigned char *)src->data;
    unsigned char *d = (unsigned char *)dst->data;
    ptrdiff_t e = (ptrdiff_t)elem;
    for (int64_t y = 0; y < dst->h; y++) {
        for (int64_t x = 0; x < dst->w; x++) {
            for (int64_t c = 0; c < dst->c; c++) {
                int64_t sc = perm != NULL ? perm[c] : c;
                memcpy(d + at3(dst, y, x, c) * e, s + at3(src, y, x, sc) * e,
                       elem);
            }
        }
    }
}

void
velo_image_convert(const velo_image_view_t *src, velo_image_fmt_t fmt,
                   const velo_image_view_t *dst)
{
    int64_t n = src->c;
    int64_t want = dst->c;
    double top = fmt_max(fmt);
    for (int64_t y = 0; y < dst->h; y++) {
        for (int64_t x = 0; x < dst->w; x++) {
            double r = rd(src, fmt, at3(src, y, x, 0));
            double g = n >= 3 ? rd(src, fmt, at3(src, y, x, 1)) : r;
            double b = n >= 3 ? rd(src, fmt, at3(src, y, x, 2)) : r;
            double a = n == 2   ? rd(src, fmt, at3(src, y, x, 1))
                       : n == 4 ? rd(src, fmt, at3(src, y, x, 3))
                                : top;
            double l = r;
            if (n >= 3 && fmt == VELO_IMAGE_F32) {
                l = 0.299 * r + 0.587 * g + 0.114 * b;
            } else if (n >= 3) { /* exact: each term below 2^26 */
                uint32_t luma = (299u * (uint32_t)r + 587u * (uint32_t)g +
                                 114u * (uint32_t)b + 500u) /
                                1000u;
                l = (double)luma;
            }
            double out[4] = {l, a, 0.0, 0.0};
            if (want >= 3) {
                out[0] = r;
                out[1] = g;
                out[2] = b;
                out[3] = a;
            }
            for (int64_t c = 0; c < want; c++) {
                wr(dst, fmt, at3(dst, y, x, c), out[c]);
            }
        }
    }
}

void
velo_image_requant(const velo_image_view_t *src, velo_image_fmt_t sfmt,
                   const velo_image_view_t *dst, velo_image_fmt_t dfmt)
{
    for (int64_t y = 0; y < dst->h; y++) {
        for (int64_t x = 0; x < dst->w; x++) {
            for (int64_t c = 0; c < dst->c; c++) {
                double v = rd(src, sfmt, at3(src, y, x, c));
                ptrdiff_t o = at3(dst, y, x, c);
                if (sfmt == VELO_IMAGE_U8 && dfmt == VELO_IMAGE_U16) {
                    ((uint16_t *)dst->data)[o] = (uint16_t)(v * 257.0);
                } else if (sfmt == VELO_IMAGE_U16 && dfmt == VELO_IMAGE_U8) {
                    uint32_t u = (uint32_t)v;
                    ((uint8_t *)dst->data)[o] =
                        (uint8_t)((u * 255u + 32767u) / 65535u);
                } else if (sfmt == dfmt) {
                    wr(dst, dfmt, o, v);
                } else {
                    wr(dst, dfmt, o, v / fmt_max(sfmt) * fmt_max(dfmt));
                }
            }
        }
    }
}

/* sRGB-encoded @p v (0..1 nominal) to linear light, or back. */
static double
curve(double v, bool to_linear)
{
    if (to_linear) {
        return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
    }
    return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}

void
velo_image_transfer(const velo_image_view_t *src, velo_image_fmt_t fmt,
                    const velo_image_view_t *dst, bool to_linear)
{
    int64_t colour = dst->c >= 3 ? 3 : 1; /* alpha, when present, is last */
    double top = fmt_max(fmt);
    uint8_t table[256];
    if (fmt == VELO_IMAGE_U8) {
        for (int v = 0; v < 256; v++) {
            table[v] = velo_image_round_u8(curve(v / 255.0, to_linear) * 255.0);
        }
    }
    for (int64_t y = 0; y < dst->h; y++) {
        for (int64_t x = 0; x < dst->w; x++) {
            for (int64_t c = 0; c < dst->c; c++) {
                ptrdiff_t s = at3(src, y, x, c);
                ptrdiff_t o = at3(dst, y, x, c);
                double v = rd(src, fmt, s);
                if (c >= colour) {
                    wr(dst, fmt, o, v);
                } else if (fmt == VELO_IMAGE_U8) {
                    ((uint8_t *)dst->data)[o] = table[(uint8_t)v];
                } else {
                    wr(dst, fmt, o, curve(v / top, to_linear) * top);
                }
            }
        }
    }
}

/* ---- Resize ---------------------------------------------------------- */

/* Pillow's fixed-point precision for 8-bit samples (Resample.c). */
enum { PRECISION_BITS = 32 - 8 - 2 };

/* Taps cached per output coordinate; a span wider than this (a downscale
 * past 128x) computes the rest as it reads them. The weights are never
 * held per output, so a resize's memory is its two images and the
 * intermediate, whatever the extents. */
enum { TAP_CACHE = 256 };

/* One axis of a resize: how output o finds its taps. */
typedef struct axis {
    int64_t in;
    int64_t out;
    bool area;
    double scale;   /* in / out */
    double support; /* BILINEAR's half-width in source pixels */
    double ss;      /* 1 / the filter's widening */
} axis_t;

/* Output o's taps: `n` source samples from `lo`; BILINEAR's centre and
 * weight sum (Pillow's precompute_coeffs), cached weights in `k` / `fix`. */
typedef struct span {
    int64_t lo;
    int64_t n;
    double center;
    double ww;
    double k[TAP_CACHE];
    int32_t fix[TAP_CACHE];
} span_t;

static void
axis_init(axis_t *a, int64_t in, int64_t out, bool area)
{
    a->in = in;
    a->out = out;
    a->area = area;
    a->scale = (double)in / (double)out;
    double fs = a->scale < 1.0 ? 1.0 : a->scale;
    a->support = fs;
    a->ss = 1.0 / fs;
}

/* BILINEAR's unnormalised weight of source sample @p s for @p sp. */
static double
tri(const axis_t *a, const span_t *sp, int64_t s)
{
    double d = fabs(((double)s - sp->center + 0.5) * a->ss);
    return d < 1.0 ? 1.0 - d : 0.0;
}

/* Weight j of output @p o: BILINEAR's normalised as Pillow normalises it;
 * AREA's, output o spanning [o * in, (o + 1) * in) in units of 1 / out of
 * a source pixel, which spans [s * out, (s + 1) * out): the overlap over
 * the span's length `in`, exact in integers. */
static double
weight(const axis_t *a, const span_t *sp, int64_t o, int64_t j)
{
    int64_t s = sp->lo + j;
    if (a->area) {
        int64_t lo = o * a->in;
        int64_t hi = lo + a->in;
        int64_t b0 = s * a->out > lo ? s * a->out : lo;
        int64_t b1 = (s + 1) * a->out < hi ? (s + 1) * a->out : hi;
        return (double)(b1 - b0) / (double)a->in;
    }
    double k = tri(a, sp, s);
    return sp->ww != 0.0 ? k / sp->ww : k;
}

/* Pillow's normalize_coeffs_8bpc of one weight. */
static int32_t
fixed_of(double k)
{
    double f = k * (double)(1 << PRECISION_BITS);
    return (int32_t)(k < 0.0 ? f - 0.5 : f + 0.5);
}

/* Output @p o's span of @p a, its first TAP_CACHE weights cached. */
static void
span_of(const axis_t *a, int64_t o, span_t *sp)
{
    if (a->area) {
        sp->lo = o * a->in / a->out;
        sp->n = ((o + 1) * a->in - 1) / a->out - sp->lo + 1;
    } else {
        sp->center = ((double)o + 0.5) * a->scale;
        int64_t lo = (int64_t)(sp->center - a->support + 0.5);
        int64_t hi = (int64_t)(sp->center + a->support + 0.5);
        sp->lo = lo < 0 ? 0 : lo;
        sp->n = (hi > a->in ? a->in : hi) - sp->lo;
        sp->ww = 0.0;
        for (int64_t j = 0; j < sp->n; j++) {
            sp->ww += tri(a, sp, sp->lo + j);
        }
    }
    for (int64_t j = 0; j < sp->n && j < TAP_CACHE; j++) {
        sp->k[j] = weight(a, sp, o, j);
        sp->fix[j] = fixed_of(sp->k[j]);
    }
}

/* Weight j of the span @p sp of output @p o. */
static double
tap(const axis_t *a, const span_t *sp, int64_t o, int64_t j)
{
    return j < TAP_CACHE ? sp->k[j] : weight(a, sp, o, j);
}

/* One separable pass of @p in (format @p fmt) into @p out along x when
 * @p horiz, else along y; out's extents say how many outputs. Colour is
 * premultiplied by alpha (the last channel) on the way in when @p premul
 * and divided back out on the way out when @p unpremul. */
static void
pass(const velo_image_view_t *in, velo_image_fmt_t ifmt,
     const velo_image_view_t *out, velo_image_fmt_t ofmt, bool horiz,
     const axis_t *ax, span_t *sp, bool premul, bool unpremul)
{
    int64_t nc = out->c;
    double itop = fmt_max(ifmt);
    double otop = fmt_max(ofmt);
    int64_t nout = horiz ? out->w : out->h;
    int64_t nother = horiz ? out->h : out->w;
    for (int64_t o = 0; o < nout; o++) {
        span_of(ax, o, sp);
        for (int64_t m = 0; m < nother; m++) {
            int64_t y = horiz ? m : o;
            int64_t x = horiz ? o : m;
            double acc[4] = {0.0, 0.0, 0.0, 0.0};
            for (int64_t j = 0; j < sp->n; j++) {
                int64_t s = sp->lo + j;
                int64_t iy = horiz ? y : s;
                int64_t ix = horiz ? s : x;
                double k = tap(ax, sp, o, j);
                double a =
                    premul ? rd(in, ifmt, at3(in, iy, ix, nc - 1)) / itop : 1.0;
                for (int64_t c = 0; c < nc; c++) {
                    double v = rd(in, ifmt, at3(in, iy, ix, c));
                    acc[c] += k * (c < nc - 1 ? v * a : v);
                }
            }
            if (unpremul) {
                double a = acc[nc - 1] / otop;
                for (int64_t c = 0; c < nc - 1; c++) {
                    acc[c] = a > 0.0 ? acc[c] / a : 0.0;
                }
            }
            for (int64_t c = 0; c < nc; c++) {
                wr(out, ofmt, at3(out, y, x, c), acc[c]);
            }
        }
    }
}

/* MULDIV255 of Pillow's Convert.c: a * b / 255, rounded. */
static uint32_t
muldiv255(uint32_t a, uint32_t b)
{
    uint32_t t = a * b + 128u;
    return ((t >> 8) + t) >> 8;
}

/* Pillow's clip8: a fixed-point sum to its 8-bit sample. */
static uint8_t
clip8(int64_t s)
{
    if (s >= ((int64_t)1 << PRECISION_BITS << 8)) {
        return 255;
    }
    if (s <= 0) {
        return 0;
    }
    return (uint8_t)(s >> PRECISION_BITS);
}

/* pass() for 8-bit samples in Pillow's fixed point (ResampleHorizontal_8bpc
 * and ResampleVertical_8bpc); premultiplied 8-bit colour in (Pillow's
 * rgba2rgbA) when @p premul, never divided out here. */
static void
pass8(const velo_image_view_t *in, const velo_image_view_t *out, bool horiz,
      const axis_t *ax, span_t *sp, bool premul)
{
    int64_t nc = out->c;
    const uint8_t *src = (const uint8_t *)in->data;
    int64_t nout = horiz ? out->w : out->h;
    int64_t nother = horiz ? out->h : out->w;
    for (int64_t o = 0; o < nout; o++) {
        span_of(ax, o, sp);
        for (int64_t m = 0; m < nother; m++) {
            int64_t y = horiz ? m : o;
            int64_t x = horiz ? o : m;
            int64_t acc[4];
            for (int64_t c = 0; c < nc; c++) {
                acc[c] = (int64_t)1 << (PRECISION_BITS - 1);
            }
            for (int64_t j = 0; j < sp->n; j++) {
                int64_t s = sp->lo + j;
                int64_t iy = horiz ? y : s;
                int64_t ix = horiz ? s : x;
                int32_t k =
                    j < TAP_CACHE ? sp->fix[j] : fixed_of(weight(ax, sp, o, j));
                uint32_t a = src[at3(in, iy, ix, nc - 1)];
                for (int64_t c = 0; c < nc; c++) {
                    uint32_t v = src[at3(in, iy, ix, c)];
                    if (premul && c < nc - 1) {
                        v = muldiv255(v, a);
                    }
                    acc[c] += (int64_t)v * k;
                }
            }
            for (int64_t c = 0; c < nc; c++) {
                ((uint8_t *)out->data)[at3(out, y, x, c)] = clip8(acc[c]);
            }
        }
    }
}

/* Pillow's rgbA2rgba on the compact @p v: premultiplied colour divided
 * back out, except where alpha is 0 or 255. */
static void
unpremul8(const velo_image_view_t *v)
{
    uint8_t *p = (uint8_t *)v->data;
    for (int64_t y = 0; y < v->h; y++) {
        for (int64_t x = 0; x < v->w; x++) {
            uint32_t a = p[at3(v, y, x, v->c - 1)];
            if (a == 0 || a == 255) {
                continue;
            }
            for (int64_t c = 0; c < v->c - 1; c++) {
                uint32_t q = 255u * p[at3(v, y, x, c)] / a;
                p[at3(v, y, x, c)] = (uint8_t)(q > 255u ? 255u : q);
            }
        }
    }
}

/* NEAREST: source pixel floor((o + 0.5) * in / out) of each axis. */
static void
resize_nearest(const velo_image_view_t *src, velo_image_fmt_t fmt,
               const velo_image_view_t *dst)
{
    size_t e = fmt == VELO_IMAGE_U8 ? 1u : fmt == VELO_IMAGE_U16 ? 2u : 4u;
    const unsigned char *s = (const unsigned char *)src->data;
    unsigned char *d = (unsigned char *)dst->data;
    for (int64_t y = 0; y < dst->h; y++) {
        int64_t sy = ((2 * y + 1) * src->h) / (2 * dst->h);
        for (int64_t x = 0; x < dst->w; x++) {
            int64_t sx = ((2 * x + 1) * src->w) / (2 * dst->w);
            for (int64_t c = 0; c < dst->c; c++) {
                memcpy(d + at3(dst, y, x, c) * (ptrdiff_t)e,
                       s + at3(src, sy, sx, c) * (ptrdiff_t)e, e);
            }
        }
    }
}

bool
velo_image_resize(const velo_image_view_t *src, velo_image_fmt_t fmt,
                  const velo_image_view_t *dst, velo_image_filter_t filter)
{
    int64_t iw = src->w;
    int64_t ih = src->h;
    int64_t ow = dst->w;
    int64_t oh = dst->h;
    int64_t nc = dst->c;
    if (filter == VELO_IMAGE_NEAREST) {
        resize_nearest(src, fmt, dst);
        return true;
    }
    size_t e = fmt == VELO_IMAGE_U8 ? 1u : fmt == VELO_IMAGE_U16 ? 2u : 4u;
    if (iw == ow && ih == oh) {
        velo_image_copy(src, e, dst, NULL);
        return true;
    }
    bool fixed = filter == VELO_IMAGE_BILINEAR && fmt == VELO_IMAGE_U8;
    bool area = filter == VELO_IMAGE_AREA;
    bool alpha = nc == 2 || nc == 4;
    bool hneed = iw != ow;
    bool vneed = ih != oh;
    bool two = hneed && vneed;
    int64_t big = iw * ih > ow * oh ? iw * ih : ow * oh;
    /* Horizontal first (Pillow's order) unless that intermediate would be
     * larger than both images; the other order's is then smaller than the
     * larger one, since the two intermediates multiply to in * out. */
    bool h1 = hneed && (!vneed || ow * ih <= big);
    axis_t ax_h;
    axis_t ax_v;
    axis_init(&ax_h, iw, ow, area);
    axis_init(&ax_v, ih, oh, area);
    const axis_t *a1 = h1 ? &ax_h : &ax_v;
    const axis_t *a2 = h1 ? &ax_v : &ax_h;
    int64_t mh = h1 ? ih : oh;
    int64_t mw = h1 ? ow : iw;
    velo_image_view_t mid = {NULL, mh, mw, nc, mw * nc, nc, 1};
    velo_image_fmt_t mfmt = fixed ? VELO_IMAGE_U8 : VELO_IMAGE_F32;
    span_t *sp = malloc(sizeof *sp);
    if (two) {
        mid.data = malloc((size_t)(mh * mw * nc) * (fixed ? 1u : 4u));
    }
    bool ok = sp != NULL && (!two || mid.data != NULL);
    if (ok) {
        const velo_image_view_t *o1 = two ? &mid : dst;
        if (fixed) {
            pass8(src, o1, h1, a1, sp, alpha);
            if (two) {
                pass8(&mid, dst, !h1, a2, sp, false);
            }
            if (alpha) {
                unpremul8(dst);
            }
        } else {
            pass(src, fmt, o1, two ? mfmt : fmt, h1, a1, sp, alpha,
                 alpha && !two);
            if (two) {
                pass(&mid, mfmt, dst, fmt, !h1, a2, sp, false, alpha);
            }
        }
    }
    free(mid.data);
    free(sp);
    return ok;
}
