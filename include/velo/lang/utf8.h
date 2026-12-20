/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file utf8.h
 * @brief The UTF-8 codec shared by both `domain.velo` backends.
 *
 * `str` is UTF-8 bytes; a `char` is a Unicode SCALAR VALUE (a code point in
 * 0..0x10FFFF excluding the surrogate range 0xD800..0xDFFF). These two leaf
 * functions bridge the two — `s.chars()` decodes, `str(c)` encodes — and being
 * header-only `static inline` (like int_ops.h) they compile once into the VM
 * and are #include'd verbatim into the generated C, so both backends decode and
 * encode identically.
 */
#ifndef VELO_LANG_UTF8_H
#define VELO_LANG_UTF8_H

#include <stddef.h>
#include <stdint.h>

/** True if @p cp is a Unicode scalar value: 0..0x10FFFF and not a surrogate. */
static inline int
velo_utf8_is_scalar(int64_t cp)
{
    return cp >= 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
}

/**
 * Encode code point @p cp as UTF-8 into @p out (must hold >= 4 bytes).
 * @return the number of bytes written (1..4), or 0 if @p cp is not a scalar
 *         value (the caller faults; nothing is written).
 */
static inline int
velo_utf8_encode(int64_t cp, char *out)
{
    if (!velo_utf8_is_scalar(cp)) {
        return 0;
    }
    unsigned c = (unsigned)cp;
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xC0 | (c >> 6));
        out[1] = (char)(0x80 | (c & 0x3F));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12));
        out[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((c >> 6) & 0x3F));
    out[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

/**
 * Decode one code point from @p s + @p pos (with @p len total bytes) into
 * @p out_cp. Rejects a truncated / overlong / surrogate / out-of-range /
 * bad-continuation sequence (the strictness that makes a round-trip exact).
 * @return the number of bytes consumed (1..4), or 0 on an invalid sequence
 *         (the caller faults).
 */
static inline int
velo_utf8_decode(const char *s, size_t len, size_t pos, int64_t *out_cp)
{
    if (pos >= len) {
        return 0;
    }
    unsigned char b0 = (unsigned char)s[pos];
    if (b0 < 0x80) {
        *out_cp = b0;
        return 1;
    }
    int n;      /* total byte length */
    int64_t cp; /* accumulated code point */
    int64_t lo; /* smallest value legal at this length (overlong guard) */
    if ((b0 & 0xE0) == 0xC0) {
        n = 2;
        cp = b0 & 0x1F;
        lo = 0x80;
    } else if ((b0 & 0xF0) == 0xE0) {
        n = 3;
        cp = b0 & 0x0F;
        lo = 0x800;
    } else if ((b0 & 0xF8) == 0xF0) {
        n = 4;
        cp = b0 & 0x07;
        lo = 0x10000;
    } else {
        return 0; /* a lone continuation byte or 0xF8..0xFF */
    }
    if (pos + (size_t)n > len) {
        return 0; /* truncated */
    }
    for (int i = 1; i < n; i++) {
        unsigned char b = (unsigned char)s[pos + (size_t)i];
        if ((b & 0xC0) != 0x80) {
            return 0; /* not a continuation byte */
        }
        cp = (cp << 6) | (b & 0x3F);
    }
    if (cp < lo || !velo_utf8_is_scalar(cp)) {
        return 0; /* overlong, surrogate, or > 0x10FFFF */
    }
    *out_cp = cp;
    return n;
}

/** Number of code points in @p s (@p len bytes), or -1 on invalid UTF-8. */
static inline int64_t
velo_utf8_count(const char *s, size_t len)
{
    int64_t count = 0;
    size_t pos = 0;
    while (pos < len) {
        int64_t cp;
        int adv = velo_utf8_decode(s, len, pos, &cp);
        if (adv == 0) {
            return -1;
        }
        pos += (size_t)adv;
        count++;
    }
    return count;
}

/**
 * Validate @p len bytes at @p s as well-formed UTF-8 (`b.decode()`,
 * docs/bytes-design.md DEC-B-6). The ONE validator both backends
 * and the checker's literal-decidability check call, so the three cannot
 * disagree on what decodes or on WHERE a decode fails.
 *
 * @return 1 if every byte belongs to a well-formed sequence (the empty input
 *         is well-formed). Otherwise 0, and @p *bad_off is the byte offset of
 *         the FIRST ill-formed sequence — the offset of its lead byte (a lone
 *         continuation byte, a 0xC0/0xC1/0xF5..0xFF lead, the lead of a
 *         truncated / overlong / surrogate / out-of-range sequence, or the
 *         lead whose continuation byte is not one), which is the `code` a
 *         decode's ValueError carries. Strictness is velo_utf8_decode's (the
 *         Unicode well-formed byte-sequence table).
 */
static inline int
velo_utf8_validate(const char *s, size_t len, size_t *bad_off)
{
    size_t pos = 0;
    while (pos < len) {
        int64_t cp;
        int adv = velo_utf8_decode(s, len, pos, &cp);
        if (adv == 0) {
            *bad_off = pos;
            return 0;
        }
        pos += (size_t)adv;
    }
    return 1;
}

#endif /* VELO_LANG_UTF8_H */
