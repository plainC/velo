/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_path.c
 * @brief The VM's `path` module rows: each unwraps the VM's string and calls
 *        the pathlang core the emitted C calls (velo/lang/pathlang.h), so the
 *        two backends cannot answer differently.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h" /* VELO_FILE_PATH_MAX: path.home() */
#include "velo/lang/native_internal.h"
#include "velo/lang/pathlang.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/session.h" /* velo_session_getcwd: path.absolute() */

/* The VM's arm of the filesystem queries. It unwraps its own string type and
 * calls the SAME core the emitted C reaches through velo_pathlang_*, so the
 * two backends cannot answer differently — see include/velo/lang/pathlang.h. */
bool
nat_path_exists(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_file_info_t i;
    velo_pathlang_stat(velo_lang_str_bytes(a[0].as.str),
                       velo_lang_str_len(a[0].as.str), &i);
    *out = velo_lang_bool(i.exists);
    return true;
}

bool
nat_path_is_file(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_file_info_t i;
    velo_pathlang_stat(velo_lang_str_bytes(a[0].as.str),
                       velo_lang_str_len(a[0].as.str), &i);
    *out = velo_lang_bool(i.is_file);
    return true;
}

bool
nat_path_is_dir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_file_info_t i;
    velo_pathlang_stat(velo_lang_str_bytes(a[0].as.str),
                       velo_lang_str_len(a[0].as.str), &i);
    *out = velo_lang_bool(i.is_dir);
    return true;
}

bool
nat_path_size(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_pathlang_size_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_path_is_symlink(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_pathlang_is_symlink_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

/* ---- directory listing -------------------------
 *
 * A LATCH AND THREE COLUMNS, `debug`'s tasks_* / array_* cursor idiom, over
 * velo_pathlang_dir_scan/_name_bytes/_is_dir (pathlang.h carries the full
 * rationale for the shape). `dir_name`'s two-symbol str-return follows
 * nat_debug_frame_name's pattern exactly. */
bool
nat_path_dir_request(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_pathlang_dir_scan(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_path_dir_truncated(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_pathlang_dir_truncated());
    return true;
}

bool
nat_path_dir_name(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    const char *bytes = velo_pathlang_dir_name_bytes(a[0].as.i, &len);
    /* COPIED into the pool, never aliased — nat_debug_frame_name's rule. */
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_path_dir_is_dir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_pathlang_dir_is_dir(a[0].as.i));
    return true;
}

/* ---- the session cwd ---------------------------
 *
 * `cd`/`pwd`, plus a bare `ls`'s new default argument — see pathlang.h's
 * section note for the full design. `cwd_get`/`cwd_display` share
 * `dir_name`'s two-symbol str-return shape (a `@native` row with 0
 * arguments still needs it: the C backend's cname takes the arena
 * regardless of arity, keyed on the RETURN kind — codegen.c's comment on
 * `native_ret_str`). */
bool
nat_path_cwd_get(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    size_t len = 0;
    const char *bytes = velo_pathlang_cwd_get_bytes(&len);
    /* COPIED into the pool, never aliased — nat_debug_frame_name's rule. */
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_path_cwd_set(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_pathlang_cwd_set_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_path_cwd_display(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    size_t len = 0;
    const char *bytes = velo_pathlang_cwd_display_bytes(&len);
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_path_home(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    char text[VELO_FILE_PATH_MAX];
    size_t len = velo_pathlang_home_text(text, sizeof text);
    struct velo_lang_string *s = nat_str_dup(ctx, text, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_path_session_cwd(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    char *text = velo_session_getcwd(NULL);
    struct velo_lang_string *s = nat_str_dup(ctx, text != NULL ? text : "",
                                             text != NULL ? strlen(text) : 0);
    free(text);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* ---- the `path` module's platform seam ----------------
 *
 * The ONLY native the path library needs: everything else it does is lexical
 * and lives in velo. See include/velo/lang/pathlang.h for why the platform
 * answer has to come from C rather than from a velo-level compile-time test. */
bool
nat_path_is_windows(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_bool(velo_pathlang_is_windows());
    return true;
}
