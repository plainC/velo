/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file bytesrepr.h
 * @brief The `bytes` REPR shared by both `domain.velo` backends (*
 * docs/bytes-design.md DEC-B-4).
 *
 * `print(b)` and a bytes value nested in a container both render the
 * re-parseable literal `b"…"`: printable ASCII (0x20..0x7E) verbatim except
 * `"` -> `\"` and `\` -> `\\`, every other byte as `\xHH` (lowercase hex).
 * Unlike a str — whose top-level print is the raw bytes (its NESTED render
 * is escaped too by render.h's velo_lang_render_str_repr,
 * with this file's `\xHH` spelling) — a byte string is binary, so what prints
 * is a valid velo literal of the same value at every level and a NUL never
 * vanishes into the terminal.
 *
 * Header-only `static inline` like utf8.h: compiled once into the VM's
 * renderer (native.c) and #include'd verbatim into the generated C (cgobj.h),
 * so the two backends cannot drift on a single byte's spelling.
 */
#ifndef VELO_LANG_BYTESREPR_H
#define VELO_LANG_BYTESREPR_H

#include <stddef.h>

/** The repr's length in bytes for @p n source bytes at @p b — the `b"` and
 * `"` included — so a caller can size a buffer exactly. */
static inline size_t
velo_bytes_repr_len(const char *b, size_t n)
{
    size_t out = 3; /* b" ... " */
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)b[i];
        if (c == '"' || c == '\\') {
            out += 2;
        } else if (c >= 0x20 && c <= 0x7e) {
            out += 1;
        } else {
            out += 4; /* \xHH */
        }
    }
    return out;
}

/** Write the repr of @p n bytes at @p b into @p dst, which must hold at least
 * @ref velo_bytes_repr_len bytes (no NUL is appended). Returns the count
 * written, always equal to that length. */
static inline size_t
velo_bytes_repr_write(char *dst, const char *b, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    size_t o = 0;
    dst[o++] = 'b';
    dst[o++] = '"';
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)b[i];
        if (c == '"' || c == '\\') {
            dst[o++] = '\\';
            dst[o++] = (char)c;
        } else if (c >= 0x20 && c <= 0x7e) {
            dst[o++] = (char)c;
        } else {
            dst[o++] = '\\';
            dst[o++] = 'x';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 0xf];
        }
    }
    dst[o++] = '"';
    return o;
}

#endif /* VELO_LANG_BYTESREPR_H */
