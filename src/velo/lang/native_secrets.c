/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_secrets.c
 * @brief The VM's `secrets` module rows: the OS entropy draw the emitted C
 *        calls directly (velo_os_random_u64), so the module runs on the VM
 *        without libffi, and token_bytes and compare_digest over the bodies
 *        the emitted C shares (velo/lang/sodiumlang.h).
 */

#include <stdbool.h>
#include <stddef.h>

#include "velo/csprng.h"
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_OOM */
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/sodiumlang.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

bool
nat_secrets_os_random(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_os_random_u64());
    return true;
}

/* A str argument's bytes (NULL, with @p *len 0, for the empty one). */
static const unsigned char *
str_span(const velo_lang_value_t *v, size_t *len)
{
    *len = v->as.str != NULL ? velo_lang_str_len(v->as.str) : 0;
    return *len > 0 ? (const unsigned char *)velo_lang_str_bytes(v->as.str)
                    : NULL;
}

bool
nat_secrets_token_bytes(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = a[0].as.i > 0 ? (size_t)a[0].as.i : 0;
    char *buf = NULL;
    struct velo_lang_string *s =
        velo_lang_string_alloc(ctx->strings, len, &buf);
    if (s == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    if (len > 0) {
        velo_os_random_bytes(buf, len);
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_secrets_compare_digest(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t a_len;
    size_t b_len;
    const unsigned char *x = str_span(&a[0], &a_len);
    const unsigned char *y = str_span(&a[1], &b_len);
    *out = velo_lang_int(velo_sodiumlang_compare_span(x, a_len, y, b_len));
    return true;
}
