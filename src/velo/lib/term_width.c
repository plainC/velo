/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file term_width.c
 * @brief The display width of a code point (velo/term.h), by binary search
 *        over the generated ranges of width 0 and 2.
 */

#include <stddef.h>
#include <stdint.h>

#include "velo/term.h"

typedef struct {
    uint32_t lo;
    uint32_t hi;
    uint8_t width;
} term_width_range_t;

#define VELO_TERM_WIDTH_TABLE
#include "term_width_ranges.inc"

int64_t
velo_term_width(int64_t cp)
{
    if (cp >= 0x20 && cp < 0x7f) {
        return 1;
    }
    if (cp < 0 || cp > 0x10ffff) {
        return 0;
    }
    size_t lo = 0;
    size_t hi = sizeof(g_width_ranges) / sizeof(g_width_ranges[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const term_width_range_t *r = &g_width_ranges[mid];
        if ((uint32_t)cp < r->lo) {
            hi = mid;
        } else if ((uint32_t)cp > r->hi) {
            lo = mid + 1;
        } else {
            return r->width;
        }
    }
    return 1;
}

/* One UTF-8 scalar at @p s; advances it. An invalid byte is one column-less
 * byte, so a broken string still measures. */
static int64_t
term_next_cp(const unsigned char **s)
{
    const unsigned char *p = *s;
    int64_t cp = p[0];
    size_t n = 1;
    if (cp >= 0xc2 && cp <= 0xdf && (p[1] & 0xc0) == 0x80) {
        cp = ((cp & 0x1f) << 6) | (p[1] & 0x3f);
        n = 2;
    } else if (cp >= 0xe0 && cp <= 0xef && (p[1] & 0xc0) == 0x80 &&
               (p[2] & 0xc0) == 0x80) {
        cp =
            ((cp & 0x0f) << 12) | ((int64_t)(p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        n = 3;
    } else if (cp >= 0xf0 && cp <= 0xf4 && (p[1] & 0xc0) == 0x80 &&
               (p[2] & 0xc0) == 0x80 && (p[3] & 0xc0) == 0x80) {
        cp = ((cp & 0x07) << 18) | ((int64_t)(p[1] & 0x3f) << 12) |
             ((int64_t)(p[2] & 0x3f) << 6) | (p[3] & 0x3f);
        n = 4;
    } else if (cp >= 0x80) {
        cp = 0;
    }
    *s = p + n;
    return cp;
}

int64_t
velo_term_text_width(const char *s)
{
    int64_t w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p != '\0') {
        w += velo_term_width(term_next_cp(&p));
    }
    return w;
}

const char *
velo_term_unicode_version(void)
{
    return VELO_TERM_WIDTH_UNICODE;
}
