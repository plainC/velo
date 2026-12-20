/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file imagepng.c
 * @brief velo/formats/png.h: the chunk walker, the text chunks, stb_image's
 *        PNG decoder behind a memory budget, and the PNG writer.
 *
 * The one TU that compiles stb_image (src/velo/lib/stb/VENDOR.txt): every
 * stb function is static here, so no stb symbol leaves the object.
 */
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/image.h"
#include "velo/formats/png.h"
#include "velo/formats/zlib.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

/* ---------------------------------------------------------------------- */
/* stb's allocations, held to a per-decode budget                          */
/* ---------------------------------------------------------------------- */

/* A decode is one synchronous call that never parks, so the budget of the
 * decode running on this thread is the only one stb can reach. */
typedef struct png_budget {
    size_t cap;  /* 0 outside a decode: every allocation refused */
    size_t used; /* bytes stb holds now */
    size_t peak;
    bool refused;
} png_budget_t;

static VELO_THREAD_LOCAL png_budget_t tl_budget;

/* Each block carries its size in front, so a free and a realloc can count
 * it; 16 bytes keep stb's blocks aligned for any of its types. */
#define PNG_HDR 16u

static void *
budget_malloc(size_t n)
{
    png_budget_t *b = &tl_budget;
    if (n > b->cap || b->used > b->cap - n || n > SIZE_MAX - PNG_HDR) {
        b->refused = true;
        return NULL;
    }
    unsigned char *p = (unsigned char *)malloc(n + PNG_HDR);
    if (p == NULL) {
        b->refused = true;
        return NULL;
    }
    memcpy(p, &n, sizeof n);
    b->used += n;
    if (b->used > b->peak) {
        b->peak = b->used;
    }
    return p + PNG_HDR;
}

static void
budget_free(void *q)
{
    if (q == NULL) {
        return;
    }
    unsigned char *p = (unsigned char *)q - PNG_HDR;
    size_t n;
    memcpy(&n, p, sizeof n);
    tl_budget.used -= n;
    free(p);
}

static void *
budget_realloc(void *q, size_t n)
{
    if (q == NULL) {
        return budget_malloc(n);
    }
    png_budget_t *b = &tl_budget;
    unsigned char *p = (unsigned char *)q - PNG_HDR;
    size_t old;
    memcpy(&old, p, sizeof old);
    if (n > old && (n - old > b->cap || b->used > b->cap - (n - old) ||
                    n > SIZE_MAX - PNG_HDR)) {
        b->refused = true;
        return NULL;
    }
    unsigned char *r = (unsigned char *)realloc(p, n + PNG_HDR);
    if (r == NULL) {
        b->refused = true;
        return NULL;
    }
    memcpy(r, &n, sizeof n);
    b->used = b->used - old + n;
    if (b->used > b->peak) {
        b->peak = b->used;
    }
    return r + PNG_HDR;
}

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS (1 << 24)
#define STBI_MALLOC(sz) budget_malloc(sz)
#define STBI_REALLOC_SIZED(p, oldsz, newsz) budget_realloc((p), (newsz))
#define STBI_FREE(p) budget_free(p)

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#endif
/* The separator keeps clang-format from sorting the vendored header. */
#include "velo/lib/stb/stb_image.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
/* An unused static stb declares is diagnosed at the end of the TU, past the
 * pop. */
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

size_t
velo_png_last_peak(void)
{
    return tl_budget.peak;
}

/* ---------------------------------------------------------------------- */
/* The chunk walker                                                        */
/* ---------------------------------------------------------------------- */

static const unsigned char k_sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

static uint32_t
be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           (uint32_t)p[3];
}

static bool
type_is(const unsigned char *t, const char *name)
{
    return memcmp(t, name, 4) == 0;
}

/* One chunk at @p pos: its data length, or a status (negative) with the
 * error at @p pos. @p check_crc false re-walks a file already checked. */
static int
chunk_at(const unsigned char *data, size_t len, size_t pos, bool check_crc,
         uint32_t *clen)
{
    if (len - pos < 12) {
        return -VELO_PNG_ERR_TRUNCATED;
    }
    uint32_t n = be32(data + pos);
    if (n > 0x7fffffffu) {
        return -VELO_PNG_ERR_CORRUPT;
    }
    if (n > len - pos - 12) {
        return -VELO_PNG_ERR_TRUNCATED;
    }
    for (int k = 4; k < 8; k++) {
        unsigned char c = data[pos + (size_t)k];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
            return -VELO_PNG_ERR_CORRUPT;
        }
    }
    if (check_crc && velo_zlib_crc32(0, data + pos + 4, (size_t)n + 4) !=
                         be32(data + pos + 8 + n)) {
        return -VELO_PNG_ERR_CORRUPT;
    }
    *clen = n;
    return 0;
}

/* Is @p depth a legal bit depth for colour type @p ct? */
static bool
depth_ok(int ct, int depth)
{
    switch (ct) {
    case 0:
        return depth == 1 || depth == 2 || depth == 4 || depth == 8 ||
               depth == 16;
    case 3:
        return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    case 2:
    case 4:
    case 6:
        return depth == 8 || depth == 16;
    default:
        return false;
    }
}

/* Samples per pixel in the file for colour type @p ct. */
static int
file_samples(int ct)
{
    static const int k_n[7] = {1, 0, 3, 1, 2, 0, 4};
    return ct >= 0 && ct <= 6 ? k_n[ct] : 0;
}

/* The walker's error: @p st at @p pos. */
static int
walk_fail(int st, size_t pos, int64_t *err_off)
{
    *err_off = (int64_t)pos;
    return st;
}

int
velo_png_info(const unsigned char *data, size_t len, velo_png_info_t *out,
              int64_t *err_off)
{
    memset(out, 0, sizeof *out);
    out->cabx_off = -1;
    *err_off = -1;
    if (len < 8 || memcmp(data, k_sig, 8) != 0) {
        bool prefix = len < 8 && (len == 0 || memcmp(data, k_sig, len) == 0);
        return walk_fail(prefix ? VELO_PNG_ERR_TRUNCATED : VELO_PNG_ERR_FORMAT,
                         0, err_off);
    }
    size_t pos = 8;
    bool ihdr = false;
    bool plte = false;
    bool idat = false;
    bool idat_over = false;
    bool trns = false;
    bool srgb = false;
    int64_t gama = -1;
    for (;;) {
        uint32_t n = 0;
        int st = chunk_at(data, len, pos, true, &n);
        if (st != 0) {
            return walk_fail(-st, pos, err_off);
        }
        const unsigned char *t = data + pos + 4;
        const unsigned char *d = data + pos + 8;
        if (!ihdr) {
            if (!type_is(t, "IHDR") || n != 13) {
                return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
            }
            uint32_t w = be32(d);
            uint32_t h = be32(d + 4);
            out->depth = d[8];
            out->color_type = d[9];
            out->interlace = d[12];
            if (w == 0 || h == 0 || w > 0x7fffffffu || h > 0x7fffffffu ||
                !depth_ok(out->color_type, out->depth) || d[10] != 0 ||
                d[11] != 0 || out->interlace > 1) {
                return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
            }
            if (w > VELO_PNG_AXIS_MAX || h > VELO_PNG_AXIS_MAX) {
                return walk_fail(VELO_PNG_ERR_TOO_LARGE, pos, err_off);
            }
            out->width = w;
            out->height = h;
            ihdr = true;
        } else if (type_is(t, "IHDR")) {
            return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
        } else if (type_is(t, "IEND")) {
            if (!idat || (out->color_type == 3 && !plte)) {
                return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
            }
            break;
        } else if (type_is(t, "IDAT")) {
            if (idat_over || (out->color_type == 3 && !plte)) {
                return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
            }
            idat = true;
        } else {
            if (idat) {
                idat_over = true;
            }
            if (type_is(t, "PLTE")) {
                if (idat || plte || n == 0 || n % 3 != 0 || n > 768 ||
                    out->color_type == 0 || out->color_type == 4) {
                    return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
                }
                plte = true;
            } else if (type_is(t, "tRNS")) {
                if (idat || out->color_type == 4 || out->color_type == 6 ||
                    (out->color_type == 3 && !plte)) {
                    return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
                }
                trns = true;
            } else if (type_is(t, "gAMA")) {
                if (n == 4) {
                    gama = be32(d);
                }
            } else if (type_is(t, "sRGB")) {
                srgb = true;
            } else if (type_is(t, "tEXt") || type_is(t, "zTXt") ||
                       type_is(t, "iTXt")) {
                if (++out->ntext > VELO_PNG_TEXT_MAX) {
                    return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
                }
            } else if (type_is(t, "veLY")) {
                out->nlayers++;
            } else if (type_is(t, "caBX")) {
                if (out->ncabx++ == 0) {
                    out->cabx_off = (int64_t)pos + 8;
                    out->cabx_len = n;
                }
            } else if (t[0] >= 'A' && t[0] <= 'Z') {
                /* a critical chunk this decoder does not know */
                return walk_fail(VELO_PNG_ERR_FORMAT, pos, err_off);
            }
        }
        pos += (size_t)n + 12;
    }
    int ch = file_samples(out->color_type);
    if (out->color_type == 3) {
        ch = trns ? 4 : 3;
    } else if (trns) {
        ch++;
    }
    out->channels = ch;
    out->bits = out->depth == 16 ? 16 : 8;
    out->space = !srgb && gama == 100000 ? 1 : 0;
    return VELO_PNG_OK;
}

/* ---------------------------------------------------------------------- */
/* Text chunks                                                             */
/* ---------------------------------------------------------------------- */

/* Is @p k (@p n bytes, Latin-1) a PNG keyword: 1..79 printable bytes, no
 * leading, trailing or double space? */
static bool
keyword_ok(const unsigned char *k, size_t n)
{
    if (n < 1 || n > 79 || k[0] == ' ' || k[n - 1] == ' ') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!((k[i] >= 32 && k[i] <= 126) || k[i] >= 161)) {
            return false;
        }
        if (k[i] == ' ' && i + 1 < n && k[i + 1] == ' ') {
            return false;
        }
    }
    return true;
}

/* @p n Latin-1 bytes as a malloc'd NUL-terminated UTF-8 string, or NULL. */
static char *
latin1_utf8(const unsigned char *s, size_t n, size_t *out_len)
{
    char *o = (char *)malloc(2 * n + 1);
    size_t j = 0;
    if (o == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        if (s[i] < 0x80) {
            o[j++] = (char)s[i];
        } else {
            o[j++] = (char)(0xc0 | (s[i] >> 6));
            o[j++] = (char)(0x80 | (s[i] & 0x3f));
        }
    }
    o[j] = '\0';
    *out_len = j;
    return o;
}

/* Is @p s (@p n bytes) well-formed UTF-8 (no overlong form, surrogate or
 * code point past U+10FFFF)? */
static bool
utf8_ok(const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        size_t k;
        uint32_t cp;
        if (c < 0x80) {
            i++;
            continue;
        }
        if (c >= 0xc2 && c <= 0xdf) {
            k = 1;
            cp = c & 0x1fu;
        } else if (c >= 0xe0 && c <= 0xef) {
            k = 2;
            cp = c & 0x0fu;
        } else if (c >= 0xf0 && c <= 0xf4) {
            k = 3;
            cp = c & 0x07u;
        } else {
            return false;
        }
        if (n - i <= k) {
            return false;
        }
        for (size_t j = 1; j <= k; j++) {
            if ((s[i + j] & 0xc0) != 0x80) {
                return false;
            }
            cp = cp << 6 | (s[i + j] & 0x3fu);
        }
        if ((k == 2 && (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))) ||
            (k == 3 && (cp < 0x10000 || cp > 0x10ffff))) {
            return false;
        }
        i += k + 1;
    }
    return true;
}

/* Inflate the zlib stream @p in into a malloc'd buffer of at most
 * VELO_PNG_TEXT_VALUE_MAX bytes; false for bad data or past the bound. */
static bool
inflate_text(const unsigned char *in, size_t n, unsigned char **out,
             size_t *out_len)
{
    size_t cap = velo_zlib_state_bytes(VELO_ZLIB_INFLATE, 15, 8);
    void *st = calloc(1, cap);
    bool ok = false;
    *out = NULL;
    *out_len = 0;
    if (st != NULL &&
        velo_zlib_setup_inflate(st, cap, VELO_ZLIB_FORMAT_ZLIB, 15,
                                VELO_PNG_TEXT_VALUE_MAX, 0, false) == 0 &&
        velo_zlib_inflate(st, cap, in, n, true, 0, out, out_len) == 0 &&
        velo_zlib_info(st, cap, VELO_ZLIB_INFO_DONE) == 1) {
        ok = true;
    }
    free(st);
    if (!ok) {
        free(*out);
        *out = NULL;
    }
    return ok;
}

/* The NUL that ends a field starting at @p p, within @p end, or NULL. */
static const unsigned char *
field_end(const unsigned char *p, const unsigned char *end)
{
    return (const unsigned char *)memchr(p, 0, (size_t)(end - p));
}

/* Is the chunk type @p t a text chunk? */
static bool
is_text(const unsigned char *t)
{
    return type_is(t, "tEXt") || type_is(t, "zTXt") || type_is(t, "iTXt");
}

/* The text chunk at @p pos of a file the walker accepted: its keyword and
 * its value as UTF-8 (tEXt and zTXt are Latin-1, converted), each malloc'd
 * and NUL-terminated; ERR_METADATA for a bad keyword, a value past
 * VELO_PNG_TEXT_VALUE_MAX or holding a NUL, bad compressed data or an iTXt
 * value that is not UTF-8. */
static int
text_at(const unsigned char *data, size_t pos, char **key, size_t *key_len,
        char **value, size_t *value_len, int64_t *err_off)
{
    *key = NULL;
    *value = NULL;
    *err_off = -1;
    uint32_t n = be32(data + pos);
    const unsigned char *t = data + pos + 4;
    const unsigned char *d = data + pos + 8;
    const unsigned char *end = d + n;
    const unsigned char *kz = field_end(d, end);
    if (kz == NULL || !keyword_ok(d, (size_t)(kz - d))) {
        return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
    }
    const unsigned char *v = kz + 1;
    unsigned char *raw = NULL; /* NULL for an empty inflated value too */
    size_t raw_len = 0;
    bool inflated = false;
    bool latin1 = !type_is(t, "iTXt");
    if (type_is(t, "zTXt")) {
        if (v >= end || *v != 0 ||
            !inflate_text(v + 1, (size_t)(end - v - 1), &raw, &raw_len)) {
            return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
        }
        inflated = true;
    } else if (type_is(t, "iTXt")) {
        /* flag, method, language\0, translated keyword\0, text */
        const unsigned char *lz = end - v >= 2 ? field_end(v + 2, end) : NULL;
        const unsigned char *tz = lz != NULL ? field_end(lz + 1, end) : NULL;
        if (tz == NULL || v[0] > 1 || (v[0] == 1 && v[1] != 0)) {
            return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
        }
        const unsigned char *body = tz + 1;
        size_t blen = (size_t)(end - body);
        if (v[0] == 1) {
            if (!inflate_text(body, blen, &raw, &raw_len)) {
                return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
            }
        } else {
            if (blen > VELO_PNG_TEXT_VALUE_MAX) {
                return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
            }
            raw = (unsigned char *)malloc(blen + 1);
            if (raw == NULL) {
                return walk_fail(VELO_PNG_ERR_MEMORY, pos, err_off);
            }
            if (blen > 0) {
                memcpy(raw, body, blen);
            }
            raw_len = blen;
        }
        if (!utf8_ok(raw, raw_len)) {
            free(raw);
            return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
        }
    }
    size_t vlen = 0;
    if (latin1) {
        const unsigned char *src = inflated ? raw : v;
        size_t slen = inflated ? raw_len : (size_t)(end - v);
        if (slen > VELO_PNG_TEXT_VALUE_MAX) {
            free(raw);
            return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
        }
        *value = latin1_utf8(src, slen, &vlen);
        free(raw);
    } else {
        *value = (char *)realloc(raw, raw_len + 1);
        if (*value == NULL) {
            free(raw);
        } else {
            (*value)[raw_len] = '\0';
            vlen = raw_len;
        }
    }
    if (*value == NULL) {
        return walk_fail(VELO_PNG_ERR_MEMORY, pos, err_off);
    }
    if (vlen > VELO_PNG_TEXT_VALUE_MAX || memchr(*value, 0, vlen) != NULL) {
        free(*value);
        *value = NULL;
        return walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
    }
    *value_len = vlen;
    *key = latin1_utf8(d, (size_t)(kz - d), key_len);
    if (*key == NULL) {
        free(*value);
        *value = NULL;
        return walk_fail(VELO_PNG_ERR_MEMORY, pos, err_off);
    }
    return VELO_PNG_OK;
}

/* ---------------------------------------------------------------------- */
/* Decoding                                                                */
/* ---------------------------------------------------------------------- */

/* a * b, saturating at SIZE_MAX. */
static size_t
mul_sat(size_t a, size_t b)
{
    return a != 0 && b > SIZE_MAX / a ? SIZE_MAX : a * b;
}

/* a + b, saturating at SIZE_MAX. */
static size_t
add_sat(size_t a, size_t b)
{
    return b > SIZE_MAX - a ? SIZE_MAX : a + b;
}

/* stb's budget for @p info: three times the larger of the filtered stream
 * (every row's filter byte, eight per row for Adam7's passes) and the
 * decoded pixels, plus 1 MiB; four times for Adam7, which holds a pass's
 * pixels beside the image and whose stream outgrows stb's first guess. */
static size_t
decode_budget(const velo_png_info_t *info)
{
    size_t w = (size_t)info->width;
    size_t h = (size_t)info->height;
    size_t bits = mul_sat(mul_sat(w, (size_t)file_samples(info->color_type)),
                          (size_t)info->depth);
    size_t row = add_sat(bits / 8, (bits % 8 != 0) ? 1u : 0u);
    size_t filtered = mul_sat(h, add_sat(row, 8));
    size_t decoded = mul_sat(mul_sat(mul_sat(w, h), (size_t)info->channels),
                             info->depth == 16 ? 2u : 1u);
    size_t raw = filtered > decoded ? filtered : decoded;
    return add_sat(mul_sat(raw, info->interlace != 0 ? 4u : 3u), 1u << 20);
}

/* Element @p at of stb's pixels @p px, 16-bit when @p wide, answered at
 * @p bits (16-bit samples narrowed to 8 rounded). */
static uint32_t
sample(const void *px, size_t at, bool wide, int bits)
{
    uint32_t v = wide ? ((const uint16_t *)px)[at] : ((const uint8_t *)px)[at];
    if (wide && bits == 8) {
        return (v * 255u + 32767u) / 65535u;
    }
    return v;
}

/* Store @p v at element @p at of @p dst, of @p bits. */
static void
store(void *dst, size_t at, int bits, uint32_t v)
{
    if (bits == 16) {
        ((uint16_t *)dst)[at] = (uint16_t)v;
    } else {
        ((uint8_t *)dst)[at] = (uint8_t)v;
    }
}

int
velo_png_decode(const unsigned char *data, size_t len,
                const velo_png_info_t *info, int bits, int channels, void *dst,
                size_t dst_bytes)
{
    int want = channels != 0 ? channels : info->channels;
    size_t pixels = mul_sat((size_t)info->width, (size_t)info->height);
    tl_budget = (png_budget_t){0, 0, 0, false};
    if (want < 1 || want > 4 || (bits != 8 && bits != 16) ||
        (bits == 16 && info->bits != 16) ||
        dst_bytes != mul_sat(mul_sat(pixels, (size_t)want), (size_t)bits / 8)) {
        return VELO_PNG_ERR_FORMAT;
    }
    if (len > (size_t)INT_MAX) {
        return VELO_PNG_ERR_TOO_LARGE;
    }
    tl_budget = (png_budget_t){decode_budget(info), 0, 0, false};
    int x = 0;
    int y = 0;
    int file_n = 0;
    int n = info->channels;
    bool wide = info->depth == 16;
    /* Asked for the walker's channel count, stb answers exactly that many
     * (a palette expanded, a tRNS made alpha); its own count is the file's
     * samples, which this does not read. */
    void *pix = wide ? (void *)stbi_load_16_from_memory(data, (int)len, &x, &y,
                                                        &file_n, n)
                     : (void *)stbi_load_from_memory(data, (int)len, &x, &y,
                                                     &file_n, n);
    bool refused = tl_budget.refused;
    tl_budget.cap = 0;
    if (pix == NULL) {
        return refused ? VELO_PNG_ERR_MEMORY : VELO_PNG_ERR_CORRUPT;
    }
    if (x != info->width || y != info->height) {
        budget_free(pix);
        return VELO_PNG_ERR_CORRUPT;
    }
    uint32_t top = bits == 16 ? 65535u : 255u;
    for (size_t i = 0; i < pixels; i++) {
        size_t s = i * (size_t)n;
        size_t o = i * (size_t)want;
        uint32_t c0 = sample(pix, s, wide, bits);
        uint32_t c1 = n >= 2 ? sample(pix, s + 1, wide, bits) : 0;
        uint32_t c2 = n >= 3 ? sample(pix, s + 2, wide, bits) : 0;
        uint32_t a = n == 2   ? c1
                     : n == 4 ? sample(pix, s + 3, wide, bits)
                              : top;
        uint32_t r = c0;
        uint32_t g = n >= 3 ? c1 : c0;
        uint32_t b = n >= 3 ? c2 : c0;
        uint32_t l =
            n >= 3 ? (299u * r + 587u * g + 114u * b + 500u) / 1000u : c0;
        switch (want) {
        case 1:
            store(dst, o, bits, l);
            break;
        case 2:
            store(dst, o, bits, l);
            store(dst, o + 1, bits, a);
            break;
        case 3:
            store(dst, o, bits, r);
            store(dst, o + 1, bits, g);
            store(dst, o + 2, bits, b);
            break;
        default:
            store(dst, o, bits, r);
            store(dst, o + 1, bits, g);
            store(dst, o + 2, bits, b);
            store(dst, o + 3, bits, a);
            break;
        }
    }
    budget_free(pix);
    return VELO_PNG_OK;
}

/* ---------------------------------------------------------------------- */
/* Encoding                                                                */
/* ---------------------------------------------------------------------- */

/* An output buffer that grows; @c failed once a malloc failed. */
typedef struct png_out {
    unsigned char *p;
    size_t len;
    size_t cap;
    bool failed;
} png_out_t;

static void
out_put(png_out_t *o, const void *b, size_t n)
{
    if (o->failed) {
        return;
    }
    if (n > o->cap - o->len) {
        size_t cap = o->cap != 0 ? o->cap : 256;
        while (cap - o->len < n) {
            if (cap > SIZE_MAX / 2) {
                o->failed = true;
                return;
            }
            cap *= 2;
        }
        unsigned char *q = (unsigned char *)realloc(o->p, cap);
        if (q == NULL) {
            o->failed = true;
            return;
        }
        o->p = q;
        o->cap = cap;
    }
    if (n > 0) {
        memcpy(o->p + o->len, b, n);
    }
    o->len += n;
}

static void
put_be32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

/* One chunk: length, type, the @p na + @p nb bytes of @p a then @p b, CRC. */
static void
out_chunk(png_out_t *o, const char *type, const unsigned char *a, size_t na,
          const unsigned char *b, size_t nb)
{
    unsigned char hdr[8];
    unsigned char crc[4];
    put_be32(hdr, (uint32_t)(na + nb));
    memcpy(hdr + 4, type, 4);
    /* zlib's crc32 of a NULL buffer answers its initial value, so an empty
     * part is skipped rather than passed. */
    uint32_t c = velo_zlib_crc32(0, hdr + 4, 4);
    if (na > 0) {
        c = velo_zlib_crc32(c, a, na);
    }
    if (nb > 0) {
        c = velo_zlib_crc32(c, b, nb);
    }
    put_be32(crc, c);
    out_put(o, hdr, 8);
    out_put(o, a, na);
    out_put(o, b, nb);
    out_put(o, crc, 4);
}

int
velo_png_meta(const unsigned char *data, size_t len, int64_t ntext, char **out,
              size_t *out_len, int64_t *err_off)
{
    size_t used = 0;
    return velo_png_meta_within(data, len, ntext, VELO_PNG_TEXT_TOTAL_MAX,
                                &used, out, out_len, err_off);
}

int
velo_png_meta_within(const unsigned char *data, size_t len, int64_t ntext,
                     size_t total_max, size_t *used, char **out,
                     size_t *out_len, int64_t *err_off)
{
    png_out_t o = {NULL, 0, 0, false};
    size_t total = 0;
    int64_t seen = 0;
    int st = VELO_PNG_OK;
    *used = 0;
    *out = NULL;
    *out_len = 0;
    *err_off = -1;
    /* One walk, each text chunk decoded where it is found. */
    for (size_t pos = 8; st == VELO_PNG_OK && seen < ntext;) {
        uint32_t n = 0;
        if (len < 8 || chunk_at(data, len, pos, false, &n) != 0 ||
            type_is(data + pos + 4, "IEND")) {
            st = walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
            break;
        }
        if (is_text(data + pos + 4)) {
            char *k = NULL;
            char *v = NULL;
            size_t kl = 0;
            size_t vl = 0;
            seen++;
            st = text_at(data, pos, &k, &kl, &v, &vl, err_off);
            if (st == VELO_PNG_OK && vl > total_max - total) {
                st = walk_fail(VELO_PNG_ERR_METADATA, pos, err_off);
            }
            if (st == VELO_PNG_OK) {
                total += vl;
                out_put(&o, k, kl + 1);
                out_put(&o, v, vl + 1);
            }
            free(k);
            free(v);
        }
        pos += (size_t)n + 12;
    }
    if (st == VELO_PNG_OK && o.failed) {
        st = VELO_PNG_ERR_MEMORY;
    }
    if (st != VELO_PNG_OK) {
        free(o.p);
        return st;
    }
    *used = total;
    *out = (char *)o.p;
    *out_len = o.len;
    return VELO_PNG_OK;
}

/* The bytes of a `veLY` header before its name: version, format, space,
 * flags. */
#define LAYER_HDR 4u

int
velo_png_layers(const unsigned char *data, size_t len, int64_t nlayers,
                velo_png_layer_t *out, char **names, size_t *names_len,
                int64_t *err_off)
{
    png_out_t o = {NULL, 0, 0, false};
    int64_t seen = 0;
    *names = NULL;
    *names_len = 0;
    *err_off = -1;
    for (size_t pos = 8; seen < nlayers;) {
        uint32_t n = 0;
        if (len < 8 || chunk_at(data, len, pos, false, &n) != 0 ||
            type_is(data + pos + 4, "IEND")) {
            free(o.p);
            return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
        }
        if (type_is(data + pos + 4, "veLY")) {
            const unsigned char *d = data + pos + 8;
            const unsigned char *end = d + n;
            const unsigned char *nul =
                n > LAYER_HDR ? field_end(d + LAYER_HDR, end) : NULL;
            if (nul == NULL || d[0] != 1 || d[1] == 0 || d[2] > 2 ||
                d[3] != 0 ||
                !keyword_ok(d + LAYER_HDR, (size_t)(nul - d) - LAYER_HDR)) {
                free(o.p);
                return walk_fail(VELO_PNG_ERR_CORRUPT, pos, err_off);
            }
            size_t ul = 0;
            char *u =
                latin1_utf8(d + LAYER_HDR, (size_t)(nul - d) - LAYER_HDR, &ul);
            if (u == NULL) {
                o.failed = true;
            } else {
                out_put(&o, u, ul + 1);
                free(u);
            }
            velo_png_layer_t *l = &out[seen++];
            l->format = d[1];
            l->space = d[2];
            l->offset = (int64_t)(pos + 8) + (int64_t)(nul - d) + 1;
            l->length = (int64_t)(end - nul) - 1;
        }
        pos += (size_t)n + 12;
    }
    if (o.failed) {
        free(o.p);
        return VELO_PNG_ERR_MEMORY;
    }
    *names = (char *)o.p;
    *names_len = o.len;
    return VELO_PNG_OK;
}

/* One deflate of @p in (zlib framing) into a malloc'd buffer; a status. */
static int
deflate_all(const unsigned char *in, size_t n, int level, unsigned char **out,
            size_t *out_len)
{
    size_t cap = velo_zlib_state_bytes(VELO_ZLIB_DEFLATE, 15, 8);
    void *st = calloc(1, cap);
    int rc = VELO_PNG_ERR_MEMORY;
    *out = NULL;
    *out_len = 0;
    if (st != NULL &&
        velo_zlib_setup_deflate(st, cap, level, VELO_ZLIB_FORMAT_ZLIB, 15, 8) ==
            0 &&
        velo_zlib_deflate(st, cap, in, n, 2, out, out_len) == 0) {
        rc = VELO_PNG_OK;
    }
    free(st);
    return rc;
}

/* The Paeth predictor. */
static unsigned char
paeth(unsigned char a, unsigned char b, unsigned char c)
{
    int p = (int)a + (int)b - (int)c;
    int pa = abs(p - (int)a);
    int pb = abs(p - (int)b);
    int pc = abs(p - (int)c);
    if (pa <= pb && pa <= pc) {
        return a;
    }
    return pb <= pc ? b : c;
}

/* Row @p cur filtered by filter @p f into @p o (bpp bytes a pixel, @p prev
 * the row above, zeros for the first); answers libpng's cost, the sum of
 * each byte read as a signed difference's magnitude. */
static uint64_t
filter_row(int f, const unsigned char *cur, const unsigned char *prev, size_t n,
           size_t bpp, unsigned char *o)
{
    uint64_t cost = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char a = i >= bpp ? cur[i - bpp] : 0;
        unsigned char b = prev[i];
        unsigned char c = i >= bpp ? prev[i - bpp] : 0;
        unsigned char x = cur[i];
        switch (f) {
        case 1:
            x = (unsigned char)(x - a);
            break;
        case 2:
            x = (unsigned char)(x - b);
            break;
        case 3:
            x = (unsigned char)(x - (unsigned char)(((unsigned)a + b) / 2));
            break;
        case 4:
            x = (unsigned char)(x - paeth(a, b, c));
            break;
        default:
            break;
        }
        o[i] = x;
        cost += x < 128 ? x : 256u - x;
    }
    return cost;
}

/* The keyword @p k (@p n bytes of UTF-8) in Latin-1 into @p out (80
 * bytes); false unless every code point is Latin-1 and the result a PNG
 * keyword. */
static bool
key_latin1(const unsigned char *k, size_t n, unsigned char *out, size_t *out_n)
{
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = k[i];
        if (c >= 0x80) {
            if ((c != 0xc2 && c != 0xc3) || i + 1 >= n ||
                (k[i + 1] & 0xc0) != 0x80) {
                return false;
            }
            c = (unsigned char)(((c & 0x03u) << 6) | (k[i + 1] & 0x3fu));
            i++;
        }
        if (j == 79) {
            return false;
        }
        out[j++] = c;
    }
    *out_n = j;
    return keyword_ok(out, j);
}

/* One entry of the text blob at @p *pos: `key NUL value NUL`. */
typedef struct text_entry {
    const unsigned char *key;
    size_t key_len;
    const unsigned char *value;
    size_t value_len;
} text_entry_t;

/* The entry at @p *pos of @p text (@p len bytes), moving @p *pos past it;
 * false when the blob ends inside one. */
static bool
text_next(const unsigned char *text, size_t len, size_t *pos, text_entry_t *e)
{
    const unsigned char *end = text + len;
    const unsigned char *k = text + *pos;
    const unsigned char *kz = field_end(k, end);
    if (kz == NULL) {
        return false;
    }
    const unsigned char *vz = field_end(kz + 1, end);
    if (vz == NULL) {
        return false;
    }
    e->key = k;
    e->key_len = (size_t)(kz - k);
    e->value = kz + 1;
    e->value_len = (size_t)(vz - kz - 1);
    *pos = (size_t)(vz + 1 - text);
    return true;
}

/* Is the text blob well formed: whole entries, each key a keyword in
 * Latin-1, each value UTF-8 within the decode's bounds? */
static bool
text_ok(const unsigned char *text, size_t len)
{
    size_t pos = 0;
    size_t total = 0;
    int64_t count = 0;
    while (pos < len) {
        text_entry_t e;
        unsigned char key[80];
        size_t kn = 0;
        if (!text_next(text, len, &pos, &e) ||
            !key_latin1(e.key, e.key_len, key, &kn) ||
            e.value_len > VELO_PNG_TEXT_VALUE_MAX ||
            !utf8_ok(e.value, e.value_len)) {
            return false;
        }
        total += e.value_len;
        count++;
    }
    return count <= VELO_PNG_TEXT_MAX && total <= VELO_PNG_TEXT_TOTAL_MAX;
}

/* The iTXt chunks of the text blob (already checked). A value over 1 KiB
 * is compressed. */
static int
out_text(png_out_t *o, const unsigned char *text, size_t len)
{
    size_t pos = 0;
    while (pos < len) {
        text_entry_t e;
        unsigned char head[80 + 4];
        size_t kn = 0;
        if (!text_next(text, len, &pos, &e) ||
            !key_latin1(e.key, e.key_len, head, &kn)) {
            return VELO_PNG_ERR_METADATA;
        }
        bool z = e.value_len > 1024;
        head[kn] = 0;
        head[kn + 1] = z ? 1 : 0; /* compression flag */
        head[kn + 2] = 0;         /* method */
        head[kn + 3] = 0;         /* language */
        head[kn + 4] = 0;         /* translated keyword */
        if (z) {
            unsigned char *zb = NULL;
            size_t zl = 0;
            int rc = deflate_all(e.value, e.value_len, 9, &zb, &zl);
            if (rc != VELO_PNG_OK) {
                return rc;
            }
            out_chunk(o, "iTXt", head, kn + 5, zb, zl);
            free(zb);
        } else {
            out_chunk(o, "iTXt", head, kn + 5, e.value, e.value_len);
        }
    }
    return VELO_PNG_OK;
}

/* The IDAT payload: the filtered rows of @p src, deflated. */
static int
idat_bytes(const velo_image_view_t *src, bool wide, int level,
           unsigned char **z, size_t *zl)
{
    size_t bpp = (size_t)src->c * (wide ? 2u : 1u);
    size_t rowb = mul_sat((size_t)src->w, bpp);
    size_t rows = (size_t)src->h;
    size_t total = mul_sat(rows, add_sat(rowb, 1));
    if (total == SIZE_MAX || rowb > SIZE_MAX / 7) {
        return VELO_PNG_ERR_MEMORY;
    }
    unsigned char *raw = (unsigned char *)malloc(total);
    unsigned char *buf = (unsigned char *)calloc(7, rowb != 0 ? rowb : 1);
    int rc = VELO_PNG_ERR_MEMORY;
    if (raw != NULL && buf != NULL) {
        unsigned char *prev = buf;
        unsigned char *cur = buf + rowb;
        unsigned char *cand = buf + 2 * rowb; /* five candidates */
        for (size_t y = 0; y < rows; y++) {
            for (size_t x = 0; x < (size_t)src->w; x++) {
                for (size_t c = 0; c < (size_t)src->c; c++) {
                    int64_t at = (int64_t)y * src->sy + (int64_t)x * src->sx +
                                 (int64_t)c * src->sc;
                    size_t o = x * bpp + c * (wide ? 2u : 1u);
                    if (wide) {
                        uint16_t v = ((const uint16_t *)src->data)[at];
                        cur[o] = (unsigned char)(v >> 8);
                        cur[o + 1] = (unsigned char)v;
                    } else {
                        cur[o] = ((const uint8_t *)src->data)[at];
                    }
                }
            }
            int best = 0;
            uint64_t best_cost = UINT64_MAX;
            for (int f = 0; f < 5; f++) {
                uint64_t cost = filter_row(f, cur, prev, rowb, bpp,
                                           cand + (size_t)f * rowb);
                if (cost < best_cost) {
                    best = f;
                    best_cost = cost;
                }
            }
            unsigned char *dst = raw + y * (rowb + 1);
            dst[0] = (unsigned char)best;
            memcpy(dst + 1, cand + (size_t)best * rowb, rowb);
            unsigned char *t = prev;
            prev = cur;
            cur = t;
        }
        rc = deflate_all(raw, total, level, z, zl);
    }
    free(raw);
    free(buf);
    return rc;
}

int
velo_png_encode(const velo_image_view_t *src, velo_image_fmt_t fmt, int level,
                int space, const unsigned char *text, size_t text_len,
                unsigned char **out, size_t *out_len)
{
    static const unsigned char k_ct[5] = {0, 0, 4, 2, 6};
    *out = NULL;
    *out_len = 0;
    if ((fmt != VELO_IMAGE_U8 && fmt != VELO_IMAGE_U16) || src->c < 1 ||
        src->c > 4 || src->w < 1 || src->h < 1 || src->w > VELO_PNG_AXIS_MAX ||
        src->h > VELO_PNG_AXIS_MAX || level < -1 || level > 9 || space < 0 ||
        space > 2) {
        return VELO_PNG_ERR_FORMAT;
    }
    if (!text_ok(text, text_len)) {
        return VELO_PNG_ERR_METADATA;
    }
    bool wide = fmt == VELO_IMAGE_U16;
    unsigned char *z = NULL;
    size_t zl = 0;
    int rc = idat_bytes(src, wide, level, &z, &zl);
    if (rc != VELO_PNG_OK) {
        return rc;
    }
    png_out_t o = {NULL, 0, 0, false};
    out_put(&o, k_sig, 8);
    unsigned char ihdr[13];
    put_be32(ihdr, (uint32_t)src->w);
    put_be32(ihdr + 4, (uint32_t)src->h);
    ihdr[8] = wide ? 16 : 8;
    ihdr[9] = k_ct[src->c];
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    out_chunk(&o, "IHDR", ihdr, 13, NULL, 0);
    if (space == 1) {
        unsigned char g[4];
        put_be32(g, 100000);
        out_chunk(&o, "gAMA", g, 4, NULL, 0);
    } else if (space == 0) {
        unsigned char intent = 0; /* perceptual */
        out_chunk(&o, "sRGB", &intent, 1, NULL, 0);
    }
    rc = out_text(&o, text, text_len);
    for (size_t at = 0; rc == VELO_PNG_OK && at < zl;) {
        size_t n = zl - at < ((size_t)1 << 20) ? zl - at : (size_t)1 << 20;
        out_chunk(&o, "IDAT", z + at, n, NULL, 0);
        at += n;
    }
    free(z);
    out_chunk(&o, "IEND", NULL, 0, NULL, 0);
    if (rc != VELO_PNG_OK || o.failed) {
        free(o.p);
        return rc != VELO_PNG_OK ? rc : VELO_PNG_ERR_MEMORY;
    }
    *out = o.p;
    *out_len = o.len;
    return VELO_PNG_OK;
}

int
velo_png_layer_chunk(const unsigned char *name, size_t name_len, int space,
                     const unsigned char *payload, size_t payload_len,
                     unsigned char **out, size_t *out_len)
{
    unsigned char hdr[LAYER_HDR + 80];
    size_t kl = 0;
    *out = NULL;
    *out_len = 0;
    if (space < 0 || space > 2) {
        return VELO_PNG_ERR_FORMAT;
    }
    if (!key_latin1(name, name_len, hdr + LAYER_HDR, &kl)) {
        return VELO_PNG_ERR_METADATA;
    }
    hdr[0] = 1;
    hdr[1] = 1;
    hdr[2] = (unsigned char)space;
    hdr[3] = 0;
    hdr[LAYER_HDR + kl] = 0;
    size_t nh = LAYER_HDR + kl + 1;
    if (payload_len > 0x7fffffffu - nh) {
        return VELO_PNG_ERR_TOO_LARGE;
    }
    png_out_t o = {NULL, 0, 0, false};
    out_chunk(&o, "veLY", hdr, nh, payload, payload_len);
    if (o.failed) {
        free(o.p);
        return VELO_PNG_ERR_MEMORY;
    }
    *out = o.p;
    *out_len = o.len;
    return VELO_PNG_OK;
}
