/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_os.c
 * @brief The VM's `os` module rows: each calls the C function the emitted C
 *        calls (velo/lang/oslang.h), so the two backends share one registry
 *        of sessions and one cwd.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/native_internal.h"
#include "velo/lang/oslang.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"

bool
nat_os_session_new(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_oslang_session_new_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_os_session_current(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_oslang_session_current());
    return true;
}

bool
nat_os_session_close(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_oslang_session_close(a[0].as.i);
    *out = velo_lang_none();
    return true;
}

bool
nat_os_chdir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_oslang_chdir_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_os_getcwd(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    char *text = velo_oslang_getcwd_text();
    struct velo_lang_string *s = nat_str_dup(ctx, text != NULL ? text : "",
                                             text != NULL ? strlen(text) : 0);
    free(text);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* A malloc'd span as a VM string; false on OOM. Frees it. */
static bool
str_out(velo_lang_native_ctx_t *ctx, char *text, size_t len,
        velo_lang_value_t *out)
{
    struct velo_lang_string *s =
        text != NULL ? nat_str_dup(ctx, text, len) : NULL;
    free(text);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_os_env_get(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    char *text =
        velo_oslang_env_get_text(a[0].as.i, velo_lang_str_bytes(a[1].as.str),
                                 velo_lang_str_len(a[1].as.str), &len);
    return str_out(ctx, text, len, out);
}

bool
nat_os_env_list(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    char *text = velo_oslang_env_list_text(a[0].as.i, &len);
    return str_out(ctx, text, len, out);
}

bool
nat_os_env_set(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_oslang_env_set_bytes(
        a[0].as.i, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str), velo_lang_str_bytes(a[2].as.str),
        velo_lang_str_len(a[2].as.str)));
    return true;
}

bool
nat_os_env_unset(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_oslang_env_unset_bytes(a[0].as.i, velo_lang_str_bytes(a[1].as.str),
                                    velo_lang_str_len(a[1].as.str)));
    return true;
}

bool
nat_os_env_clear(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_oslang_env_clear(a[0].as.i));
    return true;
}

bool
nat_os_fd_limit(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_oslang_fd_limit());
    return true;
}
