/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_subprocess.c
 * @brief The VM's `subprocess` module rows: each calls the C function the
 *        emitted C calls (velo/subprocess.h, velo/lang/subprocesslang.h), so
 *        the module runs on the VM without libffi.
 */

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/subprocesslang.h"
#include "velo/lang/value.h"
#include "velo/subprocess.h"

bool
nat_subprocess_new(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_subprocess_new());
    return true;
}

bool
nat_subprocess_arg(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocesslang_arg_bytes(
        a[0].as.i, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str)));
    return true;
}

bool
nat_subprocess_cwd(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocesslang_cwd_bytes(
        a[0].as.i, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str)));
    return true;
}

bool
nat_subprocess_setenv(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocesslang_setenv_bytes(
        a[0].as.i, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str), velo_lang_str_bytes(a[2].as.str),
        velo_lang_str_len(a[2].as.str)));
    return true;
}

bool
nat_subprocess_unsetenv(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocesslang_unsetenv_bytes(
        a[0].as.i, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str)));
    return true;
}

bool
nat_subprocess_clear_env(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocess_clear_env(a[0].as.i));
    return true;
}

bool
nat_subprocess_start(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocess_start(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_subprocess_code(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_subprocess_code(a[0].as.i));
    return true;
}

bool
nat_subprocess_free(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_subprocess_free(a[0].as.i);
    *out = velo_lang_none();
    return true;
}
