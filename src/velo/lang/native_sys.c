/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_sys.c
 * @brief The VM's `sys` module rows: each calls the C function the emitted C
 *        calls (velo/os_env.h, velo/lang/syslang.h), so the module runs on the
 *        VM without libffi.
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/syslang.h"
#include "velo/lang/value.h"
#include "velo/os_env.h"
#include "velo/profile.h" /* the run profile's word */

/* The result is COPIED into the pool: it is the process's own string. */
static bool
sys_str_result(velo_lang_native_ctx_t *ctx, const char *text,
               velo_lang_value_t *out)
{
    struct velo_lang_string *s = nat_str_dup(ctx, text, strlen(text));
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_sys_argc(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_os_argc());
    return true;
}

bool
nat_sys_argv(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)n;
    return sys_str_result(ctx, velo_os_argv(a[0].as.i), out);
}

bool
nat_sys_has_library(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_syslang_has_library_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_sys_profile(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    return sys_str_result(ctx, velo_profile_name(velo_profile_current()), out);
}
