/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_zlib.c
 * @brief The VM's `zlib` module rows: each reaches the code the emitted C
 *        reaches (velo/lang/zliblang.h over velo/formats/zlib.h), so both
 *        backends run one codec.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/zlib.h"
#include "velo/lang/array.h"
#include "velo/lang/dtype.h" /* VELO_DTYPE_U8 */
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/lang/zliblang.h"

/* A state array's storage, or NULL (with @p *cap 0) when it is not one span
 * of bytes (zliblang.c's rule for the emitted C's array). */
static void *
state_span(const velo_lang_value_t *v, size_t *cap)
{
    const struct velo_lang_array *a = v->as.array;
    *cap = 0;
    if (a == NULL || a->data == NULL || a->dtype != VELO_DTYPE_U8 ||
        a->ndim != 1 || a->strides[0] != 1 || a->count == 0) {
        return NULL;
    }
    *cap = a->count;
    return a->data + a->offset;
}

/* A malloc'd span as a VM bytes value ("" for NULL); false on OOM. Frees
 * it. */
static bool
bytes_out(velo_lang_native_ctx_t *ctx, unsigned char *bytes, size_t len,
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
nat_zlib_state_bytes(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_zliblang_state_bytes(a[0].as.i, a[1].as.i, a[2].as.i));
    return true;
}

bool
nat_zlib_setup_deflate(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t cap;
    void *p = state_span(&a[0], &cap);
    *out = velo_lang_int(
        p == NULL ? VELO_ZLIB_MISUSE_STATE
                  : velo_zlib_setup_deflate(p, cap, a[1].as.i, a[2].as.i,
                                            a[3].as.i, a[4].as.i));
    return true;
}

bool
nat_zlib_setup_inflate(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t cap;
    void *p = state_span(&a[0], &cap);
    *out = velo_lang_int(p == NULL ? VELO_ZLIB_MISUSE_STATE
                                   : velo_zlib_setup_inflate(
                                         p, cap, a[1].as.i, a[2].as.i,
                                         a[3].as.i, a[4].as.i, a[5].as.i != 0));
    return true;
}

bool
nat_zlib_deflate(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t cap;
    void *p = state_span(&a[0], &cap);
    size_t len = 0;
    unsigned char *bytes = velo_zliblang_deflate_bytes(
        p, cap, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str), a[2].as.i, &len);
    return bytes_out(ctx, bytes, len, out);
}

bool
nat_zlib_inflate(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t cap;
    void *p = state_span(&a[0], &cap);
    size_t len = 0;
    unsigned char *bytes = velo_zliblang_inflate_bytes(
        p, cap, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str), a[2].as.i, a[3].as.i, a[4].as.i, &len);
    return bytes_out(ctx, bytes, len, out);
}

bool
nat_zlib_info(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t cap;
    void *p = state_span(&a[0], &cap);
    *out = velo_lang_int(velo_zlib_info(p, cap, a[1].as.i));
    return true;
}

bool
nat_zlib_message(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t cap;
    void *p = state_span(&a[0], &cap);
    const char *m = velo_zlib_message(p, cap);
    struct velo_lang_string *s = nat_str_dup(ctx, m, strlen(m));
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_zlib_crc32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int((int64_t)velo_zlib_crc32(
        (uint32_t)a[1].as.i,
        (const unsigned char *)velo_lang_str_bytes(a[0].as.str),
        velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_zlib_adler32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int((int64_t)velo_zlib_adler32(
        (uint32_t)a[1].as.i,
        (const unsigned char *)velo_lang_str_bytes(a[0].as.str),
        velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_gzip_raw_text(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)n;
    struct velo_lang_string *s = nat_str_dup(
        ctx, velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str));
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}
