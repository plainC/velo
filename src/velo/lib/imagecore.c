/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file imagecore.c
 * @brief velo/formats/image.h: the sample conversions between an image and
 *        the F32 tensor a model takes.
 */
#include <stddef.h>
#include <stdint.h>

#include "velo/formats/image.h"

/* Element @p at of @p v as a double, read as format @p fmt. */
static double
sample_at(const velo_image_view_t *v, velo_image_fmt_t fmt, int64_t at)
{
    switch (fmt) {
    case VELO_IMAGE_U8:
        return (double)((const uint8_t *)v->data)[at] / 255.0;
    case VELO_IMAGE_U16:
        return (double)((const uint16_t *)v->data)[at] / 65535.0;
    default:
        return (double)((const float *)v->data)[at];
    }
}

void
velo_image_to_f32(const velo_image_view_t *src, velo_image_fmt_t fmt,
                  const velo_image_view_t *dst, const double *ms)
{
    float *out = (float *)dst->data;
    for (int64_t y = 0; y < src->h; y++) {
        for (int64_t x = 0; x < src->w; x++) {
            int64_t si = y * src->sy + x * src->sx;
            int64_t di = y * dst->sy + x * dst->sx;
            for (int64_t c = 0; c < src->c; c++) {
                double v = sample_at(src, fmt, si + c * src->sc);
                if (ms != NULL) {
                    v = (v - ms[c]) / ms[src->c + c];
                }
                out[di + c * dst->sc] = (float)v;
            }
        }
    }
}

uint8_t
velo_image_round_u8(double x)
{
    if (!(x > 0.0)) { /* NaN and every value at or below 0 */
        return 0;
    }
    if (x >= 255.0) {
        return 255;
    }
    int64_t r = (int64_t)x;   /* the floor: x is positive */
    double d = x - (double)r; /* exact: x is below 2^8 */
    if (d > 0.5 || (d == 0.5 && (r & 1) != 0)) {
        r++;
    }
    return (uint8_t)r;
}

void
velo_image_from_f32(const velo_image_view_t *src, const velo_image_view_t *dst,
                    const double *ms)
{
    const float *in = (const float *)src->data;
    uint8_t *out = (uint8_t *)dst->data;
    for (int64_t y = 0; y < src->h; y++) {
        for (int64_t x = 0; x < src->w; x++) {
            int64_t si = y * src->sy + x * src->sx;
            int64_t di = y * dst->sy + x * dst->sx;
            for (int64_t c = 0; c < src->c; c++) {
                double v = (double)in[si + c * src->sc];
                if (ms != NULL) {
                    v = v * ms[src->c + c] + ms[c];
                }
                out[di + c * dst->sc] = velo_image_round_u8(v * 255.0);
            }
        }
    }
}
