/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_tz.c
 * @brief The VM's `datetime` named-zone rows: each calls the C function the
 *        emitted C calls (velo/lang/tzlang.h), so `in_zone` runs on the VM
 *        without libffi.
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/tzlang.h"
#include "velo/lang/value.h"

bool
nat_datetime_tz_offset(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_tzlang_offset_bytes(velo_lang_str_bytes(a[0].as.str),
                                 velo_lang_str_len(a[0].as.str), a[1].as.i));
    return true;
}

bool
nat_datetime_tz_abbr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    const char *abbr =
        velo_tzlang_abbr_bytes(velo_lang_str_bytes(a[0].as.str),
                               velo_lang_str_len(a[0].as.str), a[1].as.i);
    /* COPIED into the pool: the answer is a per-thread buffer. */
    struct velo_lang_string *s = nat_str_dup(ctx, abbr, strlen(abbr));
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}
