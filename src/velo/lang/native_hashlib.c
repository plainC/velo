/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_hashlib.c
 * @brief The VM's `hashlib` rows (BLAKE2b, SHA-256, SHA-512): each reaches
 *        the span form the emitted C's row reaches
 *        (velo/lang/hashliblang.h), so both backends run one body.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/array.h"
#include "velo/lang/dtype.h"    /* VELO_DTYPE_U8 */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_OOM */
#include "velo/lang/hashliblang.h"
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/secure_zero.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* A state array's bytes, or NULL (with @p *len 0) when it is not one span of
 * bytes (hashliblang.c's rule for the emitted C's array). */
static unsigned char *
state_span(const velo_lang_value_t *v, size_t *len)
{
    const struct velo_lang_array *a = v->as.array;
    *len = 0;
    if (a == NULL || a->data == NULL || a->dtype != VELO_DTYPE_U8 ||
        a->ndim != 1 || a->strides[0] != 1 || a->count == 0) {
        return NULL;
    }
    *len = a->count;
    return a->data + a->offset;
}

/* A str argument's bytes (NULL, with @p *len 0, for the empty one). */
static const unsigned char *
str_span(const velo_lang_value_t *v, size_t *len)
{
    *len = v->as.str != NULL ? velo_lang_str_len(v->as.str) : 0;
    return *len > 0 ? (const unsigned char *)velo_lang_str_bytes(v->as.str)
                    : NULL;
}

/* @p len digest bytes (none when @p len is -1) as a fresh string. */
static bool
mint_digest(velo_lang_native_ctx_t *ctx, const unsigned char *d, int64_t len,
            velo_lang_value_t *out)
{
    struct velo_lang_string *s =
        nat_str_dup(ctx, (const char *)d, len > 0 ? (size_t)len : 0);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_hashlib_state(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)n;
    int64_t len = (int64_t)velo_hashliblang_state_bytes(a[0].as.i);
    struct velo_lang_array *arr =
        ctx->arrays != NULL
            ? velo_lang_array_new_sensitive(ctx->arrays, VELO_DTYPE_U8, &len, 1)
            : NULL;
    if (arr == NULL || (len > 0 && arr->data == NULL)) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    *out = velo_lang_array_value(arr);
    return true;
}

bool
nat_hashlib_init(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t st_len;
    size_t key_len;
    size_t salt_len;
    size_t person_len;
    unsigned char *st = state_span(&a[1], &st_len);
    const unsigned char *key = str_span(&a[3], &key_len);
    const unsigned char *salt = str_span(&a[4], &salt_len);
    const unsigned char *person = str_span(&a[5], &person_len);
    *out = velo_lang_int(velo_hashliblang_init_span(
        a[0].as.i, st, st_len, a[2].as.i, key, key_len, salt, salt_len, person,
        person_len));
    return true;
}

bool
nat_hashlib_wipe(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t st_len;
    unsigned char *st = state_span(&a[0], &st_len);
    if (st != NULL) {
        velo_secure_zero(st, st_len);
    }
    *out = velo_lang_int(0);
    return true;
}

bool
nat_hashlib_update(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t st_len;
    size_t m_len;
    unsigned char *st = state_span(&a[1], &st_len);
    const unsigned char *m = str_span(&a[2], &m_len);
    *out = velo_lang_int(
        velo_hashliblang_update_span(a[0].as.i, st, st_len, m, m_len));
    return true;
}

bool
nat_hashlib_digest(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t st_len;
    unsigned char d[VELO_HASHLIBLANG_MAX_DIGEST];
    const unsigned char *st = state_span(&a[1], &st_len);
    int64_t len =
        velo_hashliblang_digest_span(a[0].as.i, st, st_len, a[2].as.i, d);
    return mint_digest(ctx, d, len, out);
}

bool
nat_hashlib_hash(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t m_len;
    size_t key_len;
    size_t salt_len;
    size_t person_len;
    unsigned char d[VELO_HASHLIBLANG_MAX_DIGEST];
    const unsigned char *m = str_span(&a[1], &m_len);
    const unsigned char *key = str_span(&a[3], &key_len);
    const unsigned char *salt = str_span(&a[4], &salt_len);
    const unsigned char *person = str_span(&a[5], &person_len);
    int64_t len =
        velo_hashliblang_hash_span(a[0].as.i, m, m_len, a[2].as.i, key, key_len,
                                   salt, salt_len, person, person_len, d);
    return mint_digest(ctx, d, len, out);
}
