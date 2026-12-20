/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file image.h
 * @brief The `image` module's pixel kernels (docs/image-design.md section 3,
 *        DEC-IMG-9): one pass between an image's samples and the F32 tensor
 *        a model takes, over raw storage both backends hand in.
 *
 * A raster is read through a @ref velo_image_view_t: element (0, 0, 0) and a
 * stride per axis in ELEMENTS, so a view of any axis order (a transpose, the
 * CHW side of a conversion) needs no copy. Every kernel trusts its view: the
 * caller has checked the extents (each at least 1) and that each stride
 * stays inside the block it names.
 */
#ifndef VELO_FORMATS_IMAGE_H
#define VELO_FORMATS_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** A sample format: the storage of `Image`, `Image16` and `ImageF32`. */
typedef enum velo_image_fmt {
    VELO_IMAGE_U8 = 0,  /**< 0..255 */
    VELO_IMAGE_U16 = 1, /**< 0..65535, native byte order */
    VELO_IMAGE_F32 = 2  /**< nominally 0..1 */
} velo_image_fmt_t;

/** A raster's samples by row (y), column (x) and channel (c). */
typedef struct velo_image_view {
    void *data; /**< sample (0, 0, 0) */
    int64_t h;
    int64_t w;
    int64_t c;
    int64_t sy; /**< elements between rows */
    int64_t sx; /**< elements between columns */
    int64_t sc; /**< elements between channels */
} velo_image_view_t;

/**
 * @brief Samples to floats: U8 over 255, U16 over 65535, F32 as it is, then
 *        `(v - mean[c]) / std[c]` when @p ms is not NULL (C means, then C
 *        standard deviations), each rounded once to F32.
 *
 * @p src is of format @p fmt; @p dst a float view of the same extents.
 */
void velo_image_to_f32(const velo_image_view_t *src, velo_image_fmt_t fmt,
                       const velo_image_view_t *dst, const double *ms);

/**
 * @brief Floats to 8-bit samples: `x * std[c] + mean[c]` when @p ms is not
 *        NULL, then times 255, NaN to 0, clamped to 0..255 and rounded half
 *        to even.
 *
 * @p src is a float view; @p dst a U8 view of the same extents.
 */
void velo_image_from_f32(const velo_image_view_t *src,
                         const velo_image_view_t *dst, const double *ms);

/** @brief The 8-bit sample of the float @p x (already scaled to 0..255):
 *  NaN to 0, clamped, rounded half to even. */
uint8_t velo_image_round_u8(double x);

/** @brief The 16-bit sample of @p x (already scaled to 0..65535), as
 *  velo_image_round_u8. */
uint16_t velo_image_round_u16(double x);

/* ---- The ops (docs/image-design.md section 4) ------------------------ */
/* Each writes a COMPACT @p dst ([H, W, C] row-major, its strides those of
 * that block) from a @p src view of the same extents unless it says
 * otherwise; @p src may have negative strides, which is how a crop, a flip
 * or a rotation is spelled. */

/**
 * @brief Copy @p src to @p dst sample by sample (@p elem bytes each), dst
 *        channel k from src channel `perm[k]`, or channel k when @p perm is
 *        NULL.
 */
void velo_image_copy(const velo_image_view_t *src, size_t elem,
                     const velo_image_view_t *dst, const int *perm);

/**
 * @brief Channel model @p src->c to @p dst->c (each 1..4): gray to colour
 *        replicates, colour to gray is BT.601 luma (8 and 16 bits:
 *        `(299 R + 587 G + 114 B + 500) / 1000`, floats: the same weights),
 *        alpha kept, added at its maximum (255, 65535, 1.0) or dropped.
 */
void velo_image_convert(const velo_image_view_t *src, velo_image_fmt_t fmt,
                        const velo_image_view_t *dst);

/**
 * @brief Samples of format @p sfmt to @p dfmt: 8 to 16 bits times 257, 16
 *        to 8 `(v * 255 + 32767) / 65535`, either to floats over its
 *        maximum, floats to either times its maximum (NaN to 0, clamped,
 *        rounded half to even).
 */
void velo_image_requant(const velo_image_view_t *src, velo_image_fmt_t sfmt,
                        const velo_image_view_t *dst, velo_image_fmt_t dfmt);

/**
 * @brief The sRGB transfer curve (IEC 61966-2-1) on the colour channels,
 *        alpha untouched: decoded to linear light when @p to_linear,
 *        encoded otherwise. 8 and 16-bit samples are rounded half to even;
 *        a float outside 0..1 follows the segment it falls in.
 */
void velo_image_transfer(const velo_image_view_t *src, velo_image_fmt_t fmt,
                         const velo_image_view_t *dst, bool to_linear);

/** A resize filter (image.velo's `Filter`, by value). */
typedef enum velo_image_filter {
    VELO_IMAGE_NEAREST = 0,  /**< the sample under each pixel centre */
    VELO_IMAGE_BILINEAR = 1, /**< Pillow's triangle, widened on downscale */
    VELO_IMAGE_AREA = 2      /**< the mean over each pixel's exact cover */
} velo_image_filter_t;

/**
 * @brief Resample @p src to @p dst's width and height (C the same) through
 *        @p filter.
 *
 * NEAREST reads source pixel `floor((x + 0.5) * in / out)` per axis, exact
 * in integers. BILINEAR is Pillow's `Image.resize(..., BILINEAR)`: a
 * triangle of support 1 widened by the downscale factor, in two separable
 * passes; for 8-bit samples with Pillow's fixed-point arithmetic and 8-bit
 * intermediate, so it equals Pillow whenever the passes run in Pillow's
 * order (horizontal first: taken unless that intermediate would be larger
 * than both images). AREA weights each source pixel by the length of the
 * output pixel's span it covers. With alpha (C of 2 or 4) both filter
 * premultiplied colour and divide it back out, as Pillow does. False when
 * a work buffer cannot be allocated (@p dst then holds nothing useful).
 */
bool velo_image_resize(const velo_image_view_t *src, velo_image_fmt_t fmt,
                       const velo_image_view_t *dst,
                       velo_image_filter_t filter);

#endif /* VELO_FORMATS_IMAGE_H */
