/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file png.h
 * @brief PNG in and out for the `image` module (docs/image-design.md
 *        sections 5 and 7): a chunk walker of ours, the vendored stb_image
 *        decoding behind a memory budget, and a writer of ours over the
 *        vendored zlib.
 *
 * Status codes: 0, or one of the `image.err_*` constants (an input's fault,
 * with the byte offset where it was found, or -1). Every call is
 * synchronous and allocates only through malloc, freed before it returns
 * except where an output is handed to the caller.
 */
#ifndef VELO_FORMATS_PNG_H
#define VELO_FORMATS_PNG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/formats/image.h" /* velo_image_view_t */

/** Status codes, the `image.err_*` constants. */
enum {
    VELO_PNG_OK = 0,
    VELO_PNG_ERR_FORMAT = 1,    /**< not a PNG, or a feature not supported */
    VELO_PNG_ERR_CORRUPT = 2,   /**< a bad CRC, bad data, bad chunk order */
    VELO_PNG_ERR_TRUNCATED = 3, /**< the input ended inside the image */
    VELO_PNG_ERR_TOO_LARGE = 4, /**< an axis past 2^24, data past INT_MAX */
    VELO_PNG_ERR_MEMORY = 6,    /**< the decode's memory budget ran out */
    VELO_PNG_ERR_METADATA = 7   /**< a text chunk past its bounds, a bad key */
};

/** The most text chunks one file may hold. */
#define VELO_PNG_TEXT_MAX 256
/** The most bytes one decoded text value may hold. */
#define VELO_PNG_TEXT_VALUE_MAX 1048576
/** The most bytes all of a file's decoded text may hold. */
#define VELO_PNG_TEXT_TOTAL_MAX 8388608
/** The longest axis a decode accepts (stb's STBI_MAX_DIMENSIONS). */
#define VELO_PNG_AXIS_MAX 16777216

/** What a PNG holds, from its header and chunks (no pixel is decoded). */
typedef struct velo_png_info {
    int64_t width;
    int64_t height;
    int depth;        /**< bits per sample in the file: 1, 2, 4, 8 or 16 */
    int color_type;   /**< 0 gray, 2 RGB, 3 palette, 4 gray+alpha, 6 RGBA */
    int interlace;    /**< 0 or 1 (Adam7) */
    int channels;     /**< what a decode answers: 1..4 (a palette is 3, 4 with
                           tRNS; a tRNS adds alpha to gray and RGB) */
    int bits;         /**< what a decode answers: 8, or 16 for a 16-bit file */
    int space;        /**< `image.ColorSpace`: 1 LINEAR for gAMA 1.0, else 0 */
    int ntext;        /**< tEXt, zTXt and iTXt chunks */
    int64_t nlayers;  /**< `veLY` chunks (docs/ai-container-design.md) */
    int64_t ncabx;    /**< `caBX` chunks (a C2PA manifest store) */
    int64_t cabx_off; /**< the first `caBX`'s data offset, or -1 */
    int64_t cabx_len; /**< its data length */
} velo_png_info_t;

/** One `veLY` chunk as @ref velo_png_layers reads its header. */
typedef struct velo_png_layer {
    int64_t offset; /**< the payload's first byte in the file */
    int64_t length; /**< the payload's bytes */
    int format;     /**< 1 a nested PNG; another value a later writer's */
    int space;      /**< `image.ColorSpace`: 0 SRGB, 1 LINEAR, 2 DATA */
} velo_png_layer_t;

/**
 * @brief Walk @p data: the signature, every chunk's length and CRC, IHDR's
 *        fields, the chunk order, IEND.
 * @return a status; @p *err_off the offset of an error (-1 for none).
 */
int velo_png_info(const unsigned char *data, size_t len, velo_png_info_t *out,
                  int64_t *err_off);

/**
 * @brief Every text chunk of a PNG @ref velo_png_info accepted (@p ntext
 *        of them), in file order, as one malloc'd blob: each entry's key,
 *        a NUL, its value, a NUL (UTF-8; the caller frees it).
 * @return a status: @ref VELO_PNG_ERR_METADATA for a bad keyword, a value
 *         past @ref VELO_PNG_TEXT_VALUE_MAX (of UTF-8) or holding a NUL, bad
 *         compressed data, an iTXt value that is not UTF-8, or values past
 *         @ref VELO_PNG_TEXT_TOTAL_MAX in all; @p *err_off the chunk's
 *         offset.
 */
int velo_png_meta(const unsigned char *data, size_t len, int64_t ntext,
                  char **out, size_t *out_len, int64_t *err_off);

/**
 * @brief @ref velo_png_meta with the bound on all decoded values @p total_max
 *        bytes instead of @ref VELO_PNG_TEXT_TOTAL_MAX (a bundle's layers
 *        share one budget); @p *used the bytes of every value decoded, a
 *        value a later key replaces included.
 */
int velo_png_meta_within(const unsigned char *data, size_t len, int64_t ntext,
                         size_t total_max, size_t *used, char **out,
                         size_t *out_len, int64_t *err_off);

/**
 * @brief The @p nlayers `veLY` chunks of a PNG @ref velo_png_info accepted,
 *        in file order, into @p out: each header (version 1, flags 0, a
 *        space 0..2, a keyword name ended by a NUL) checked, the payload not
 *        read (a format byte of 0 is refused); the names as one malloc'd
 *        blob in @p *names, each UTF-8 and
 *        NUL-ended (the caller frees it).
 * @return a status: @ref VELO_PNG_ERR_CORRUPT for a bad header;
 *         @p *err_off the chunk's offset.
 */
int velo_png_layers(const unsigned char *data, size_t len, int64_t nlayers,
                    velo_png_layer_t *out, char **names, size_t *names_len,
                    int64_t *err_off);

/**
 * @brief Decode the pixels of a PNG @ref velo_png_info accepted into @p dst,
 *        H x W x C of @p bits (8: U8, 16: U16 native order) with C
 *        @p channels (0: the file's, @p info->channels).
 *
 * A 16-bit file read at 8 bits is narrowed `(v * 255 + 32767) / 65535`; a
 * channel change follows the rules of `image.decode_png8` (gray to RGB
 * replicates, RGB to gray is `(299 R + 587 G + 114 B + 500) / 1000`, alpha
 * added as the maximum or dropped). stb's allocations are held to
 * `3 * max(filtered, decoded) + 1 MiB` bytes (`4 *` for Adam7): past it the
 * decode ends in @ref VELO_PNG_ERR_MEMORY.
 * @return a status.
 */
int velo_png_decode(const unsigned char *data, size_t len,
                    const velo_png_info_t *info, int bits, int channels,
                    void *dst, size_t dst_bytes);

/**
 * @brief Encode @p src (@p fmt U8 or U16, C 1..4) as a PNG into a malloc'd
 *        @p *out: IHDR, sRGB (@p space 0) or gAMA 1.0 (@p space 1), one
 *        iTXt per text entry, IDAT, IEND.
 *
 * @p text holds the entries in the order they are written, in
 * @ref velo_png_meta's form (key NUL value NUL, UTF-8): each key a PNG
 * keyword of Latin-1 characters, each value within the decode's bounds.
 * @p space 2 (DATA) writes neither colour chunk. A row is filtered by the
 * filter of least sum of absolute differences (libpng's heuristic), so equal
 * input gives equal bytes.
 * @return a status (@ref VELO_PNG_ERR_METADATA for a bad keyword or a
 *         malformed @p text, @ref VELO_PNG_ERR_MEMORY when malloc fails).
 */
int velo_png_encode(const velo_image_view_t *src, velo_image_fmt_t fmt,
                    int level, int space, const unsigned char *text,
                    size_t text_len, unsigned char **out, size_t *out_len);

/**
 * @brief One `veLY` chunk (docs/ai-container-design.md section 3) into a
 *        malloc'd @p *out: version 1, format 1, @p space (0..2), flags 0,
 *        the UTF-8 @p name as Latin-1, a NUL, then @p payload (a PNG
 *        @ref velo_png_encode wrote), framed and CRC'd.
 * @return a status: @ref VELO_PNG_ERR_METADATA for a name that is not a PNG
 *         keyword of Latin-1 characters, @ref VELO_PNG_ERR_FORMAT for a
 *         space past 2, @ref VELO_PNG_ERR_TOO_LARGE for a chunk past 2^31,
 *         @ref VELO_PNG_ERR_MEMORY when malloc fails.
 */
int velo_png_layer_chunk(const unsigned char *name, size_t name_len, int space,
                         const unsigned char *payload, size_t payload_len,
                         unsigned char **out, size_t *out_len);

/** @brief The peak bytes stb held during the last decode on this thread
 *  (a test's measure of the budget). */
size_t velo_png_last_peak(void);

#endif /* VELO_FORMATS_PNG_H */
