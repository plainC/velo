/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_fs.c
 * @brief The VM's `fs` module rows: each calls the C function the emitted C
 *        calls (velo/lang/fslang.h), so the module runs on the VM without
 *        libffi.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/file.h"           /* VELO_FILE_PATH_MAX */
#include "velo/lang/cgoffload.h" /* velo_lang_offload_head_t */
#include "velo/lang/cgstr.h"     /* velo_cgstr */
#include "velo/lang/fslang.h"
#include "velo/lang/native.h" /* velo_lang_offload_ops_t */
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/types.h" /* velo_error_code_t */

bool
nat_fs_seek(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_seek(a[0].as.file, a[1].as.i));
    return true;
}

bool
nat_fs_try_lock(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_try_lock(a[0].as.file, a[1].as.i));
    return true;
}

bool
nat_fs_map_file(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_map_file(a[0].as.file, a[1].as.i));
    return true;
}

bool
nat_fs_unmap(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_unmap(a[0].as.file));
    return true;
}

/* A temp row's text (fslang.h) as the row's str. */
static bool
nat_fs_text_out(velo_lang_native_ctx_t *ctx, const char *text, size_t len,
                velo_lang_value_t *out)
{
    struct velo_lang_string *s = nat_str_dup(ctx, text, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_fs_temp_dir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    char text[VELO_FILE_PATH_MAX];
    return nat_fs_text_out(ctx, text,
                           velo_fslang_temp_dir_text(text, sizeof text), out);
}

bool
nat_fs_temp_name(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    char text[VELO_FILE_PATH_MAX];
    size_t len = velo_fslang_temp_name_text(velo_lang_str_bytes(a[0].as.str),
                                            velo_lang_str_len(a[0].as.str),
                                            text, sizeof text);
    return nat_fs_text_out(ctx, text, len, out);
}

bool
nat_fs_unlock(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_unlock(a[0].as.file));
    return true;
}

bool
nat_fs_tell(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_tell(a[0].as.file));
    return true;
}

bool
nat_fs_read_at(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    char *bytes = NULL;
    size_t len = 0;
    (void)velo_fslang_read_at_bytes(a[0].as.file, a[1].as.i, a[2].as.i, &bytes,
                                    &len);
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    free(bytes);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_fs_at_status(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_at_status(a[0].as.file));
    return true;
}

bool
nat_fs_write_at(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_write_at_bytes(
        a[0].as.file, a[1].as.i, velo_lang_str_bytes(a[2].as.str),
        velo_lang_str_len(a[2].as.str)));
    return true;
}

/* A stat's answer as the row's str. */
static bool
nat_fs_stat_out(velo_lang_native_ctx_t *ctx, const void *octx,
                velo_lang_value_t *out)
{
    char text[VELO_FSLANG_STAT_TEXT_MAX];
    size_t len = velo_fslang_stat_text(octx, text, sizeof text);
    struct velo_lang_string *s = nat_str_dup(ctx, text, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* The stat path as the C core takes it: a view of the str's bytes. */
static void *
nat_fs_stat_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = {velo_lang_str_bytes(a[0].as.str),
                       (int64_t)velo_lang_str_len(a[0].as.str)};
    return velo_fslang_stat_prepare(&path, a[1].as.i, &err);
}

static void *
nat_fs_stat_file_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_fslang_stat_file_prepare(a[0].as.file, &err);
}

/* In place: prepare, run, answer, free. */
static bool
nat_fs_stat_run(velo_lang_native_ctx_t *ctx, void *octx, velo_lang_value_t *out)
{
    if (octx == NULL) {
        return nat_fs_stat_out(ctx, NULL, out); /* the OOM answer */
    }
    if (!((velo_lang_offload_head_t *)octx)->done) {
        velo_fslang_stat_body(NULL, octx);
    }
    bool ok = nat_fs_stat_out(ctx, octx, out);
    velo_fslang_stat_free(octx);
    return ok;
}

bool
nat_fs_stat(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    return nat_fs_stat_run(ctx, nat_fs_stat_prepare(a, n), out);
}

bool
nat_fs_stat_file(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    return nat_fs_stat_run(ctx, nat_fs_stat_file_prepare(a, n), out);
}

/* A list_dir's answer as the row's str. */
static bool
nat_fs_list_dir_out(velo_lang_native_ctx_t *ctx, const void *octx,
                    velo_lang_value_t *out)
{
    char head[24];
    const char *text = head;
    size_t len = velo_fslang_list_dir_text(octx, head, sizeof head, &text);
    struct velo_lang_string *s = nat_str_dup(ctx, text, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

static void *
nat_fs_list_dir_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = {velo_lang_str_bytes(a[0].as.str),
                       (int64_t)velo_lang_str_len(a[0].as.str)};
    return velo_fslang_list_dir_prepare(&path, &err);
}

/* A prepared list_dir or walk in place: run, answer, free. */
static bool
nat_fs_list_run(velo_lang_native_ctx_t *ctx, void *octx, velo_lang_value_t *out)
{
    if (octx != NULL && !((velo_lang_offload_head_t *)octx)->done) {
        velo_fslang_list_dir_body(NULL, octx);
    }
    bool ok = nat_fs_list_dir_out(ctx, octx, out); /* NULL: the OOM answer */
    if (octx != NULL) {
        velo_fslang_list_dir_free(octx);
    }
    return ok;
}

bool
nat_fs_list_dir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    return nat_fs_list_run(ctx, nat_fs_list_dir_prepare(a, n), out);
}

/* ------------------------------------------- the offload rows' VM side --- */

static void *
nat_fs_read_at_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_fslang_read_at_prepare(a[0].as.file, a[1].as.i, a[2].as.i,
                                       &err);
}

static bool
nat_fs_read_at_finish(velo_lang_native_ctx_t *ctx, void *octx,
                      velo_lang_value_t *out)
{
    const char *bytes = NULL;
    size_t len = 0;
    (void)velo_fslang_read_at_take(octx, &bytes, &len);
    struct velo_lang_string *s = nat_str_dup(ctx, bytes, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

static void *
nat_fs_read_all_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_fslang_read_all_prepare(a[0].as.file, &err);
}

bool
nat_fs_read_all(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    void *octx = nat_fs_read_all_prepare(a, n);
    if (octx == NULL) {
        return false; /* out of memory */
    }
    velo_fslang_read_all_run(octx);
    bool ok = nat_fs_read_at_finish(ctx, octx, out);
    velo_fslang_at_free(octx);
    return ok;
}

static void *
nat_fs_read_all_max_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_fslang_read_all_max_prepare(a[0].as.file, a[1].as.i, &err);
}

bool
nat_fs_read_all_max(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    void *octx = nat_fs_read_all_max_prepare(a, n);
    if (octx == NULL) {
        return false; /* out of memory */
    }
    velo_fslang_read_all_run(octx);
    bool ok = nat_fs_read_at_finish(ctx, octx, out);
    velo_fslang_at_free(octx);
    return ok;
}

static void *
nat_fs_write_at_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr data = {velo_lang_str_bytes(a[2].as.str),
                       (int64_t)velo_lang_str_len(a[2].as.str)};
    return velo_fslang_write_at_prepare(a[0].as.file, a[1].as.i, &data, &err);
}

static bool
nat_fs_write_at_finish(velo_lang_native_ctx_t *ctx, void *octx,
                       velo_lang_value_t *out)
{
    (void)ctx;
    *out = velo_lang_int(velo_fslang_write_at_finish(NULL, octx));
    return true;
}

const velo_lang_offload_ops_t g_nat_fs_read_at_offload = {
    .prepare = nat_fs_read_at_prepare,
    .finish = nat_fs_read_at_finish,
    .body = velo_fslang_at_body,
    .free = velo_fslang_at_free,
    .hold = velo_fslang_at_hold,
    .cprepare = "velo_fslang_read_at_prepare",
    .cfinish = "velo_fslang_read_at_finish",
    .cbody = "velo_fslang_at_body",
    .cfree = "velo_fslang_at_free",
    .chold = "velo_fslang_at_hold"};

const velo_lang_offload_ops_t g_nat_fs_read_all_offload = {
    .prepare = nat_fs_read_all_prepare,
    .finish = nat_fs_read_at_finish,
    .body = velo_fslang_at_body,
    .free = velo_fslang_at_free,
    .hold = velo_fslang_at_hold,
    .cprepare = "velo_fslang_read_all_prepare",
    .cfinish = "velo_fslang_read_at_finish",
    .cbody = "velo_fslang_at_body",
    .cfree = "velo_fslang_at_free",
    .chold = "velo_fslang_at_hold",
    .waits_readable = true};

const velo_lang_offload_ops_t g_nat_fs_read_all_max_offload = {
    .prepare = nat_fs_read_all_max_prepare,
    .finish = nat_fs_read_at_finish,
    .body = velo_fslang_at_body,
    .free = velo_fslang_at_free,
    .hold = velo_fslang_at_hold,
    .cprepare = "velo_fslang_read_all_max_prepare",
    .cfinish = "velo_fslang_read_at_finish",
    .cbody = "velo_fslang_at_body",
    .cfree = "velo_fslang_at_free",
    .chold = "velo_fslang_at_hold",
    .waits_readable = true};

const velo_lang_offload_ops_t g_nat_fs_write_at_offload = {
    .prepare = nat_fs_write_at_prepare,
    .finish = nat_fs_write_at_finish,
    .body = velo_fslang_at_body,
    .free = velo_fslang_at_free,
    .hold = velo_fslang_at_hold,
    .cprepare = "velo_fslang_write_at_prepare",
    .cfinish = "velo_fslang_write_at_finish",
    .cbody = "velo_fslang_at_body",
    .cfree = "velo_fslang_at_free",
    .chold = "velo_fslang_at_hold"};

static bool
nat_fs_stat_finish(velo_lang_native_ctx_t *ctx, void *octx,
                   velo_lang_value_t *out)
{
    return nat_fs_stat_out(ctx, octx, out);
}

const velo_lang_offload_ops_t g_nat_fs_stat_offload = {
    .prepare = nat_fs_stat_prepare,
    .finish = nat_fs_stat_finish,
    .body = velo_fslang_stat_body,
    .free = velo_fslang_stat_free,
    .hold = NULL,
    .cprepare = "velo_fslang_stat_prepare",
    .cfinish = "velo_fslang_stat_finish",
    .cbody = "velo_fslang_stat_body",
    .cfree = "velo_fslang_stat_free",
    .chold = NULL};

const velo_lang_offload_ops_t g_nat_fs_stat_file_offload = {
    .prepare = nat_fs_stat_file_prepare,
    .finish = nat_fs_stat_finish,
    .body = velo_fslang_stat_body,
    .free = velo_fslang_stat_free,
    .hold = NULL,
    .cprepare = "velo_fslang_stat_file_prepare",
    .cfinish = "velo_fslang_stat_finish",
    .cbody = "velo_fslang_stat_body",
    .cfree = "velo_fslang_stat_free",
    .chold = NULL};

static bool
nat_fs_list_dir_finish(velo_lang_native_ctx_t *ctx, void *octx,
                       velo_lang_value_t *out)
{
    return nat_fs_list_dir_out(ctx, octx, out);
}

static void *
nat_fs_walk_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = {velo_lang_str_bytes(a[0].as.str),
                       (int64_t)velo_lang_str_len(a[0].as.str)};
    return velo_fslang_walk_prepare(&path, &err);
}

bool
nat_fs_walk(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    return nat_fs_list_run(ctx, nat_fs_walk_prepare(a, n), out);
}

const velo_lang_offload_ops_t g_nat_fs_walk_offload = {
    .prepare = nat_fs_walk_prepare,
    .finish = nat_fs_list_dir_finish,
    .body = velo_fslang_list_dir_body,
    .free = velo_fslang_list_dir_free,
    .hold = NULL,
    .cprepare = "velo_fslang_walk_prepare",
    .cfinish = "velo_fslang_list_dir_finish",
    .cbody = "velo_fslang_list_dir_body",
    .cfree = "velo_fslang_list_dir_free",
    .chold = NULL};

const velo_lang_offload_ops_t g_nat_fs_list_dir_offload = {
    .prepare = nat_fs_list_dir_prepare,
    .finish = nat_fs_list_dir_finish,
    .body = velo_fslang_list_dir_body,
    .free = velo_fslang_list_dir_free,
    .hold = NULL,
    .cprepare = "velo_fslang_list_dir_prepare",
    .cfinish = "velo_fslang_list_dir_finish",
    .cbody = "velo_fslang_list_dir_body",
    .cfree = "velo_fslang_list_dir_free",
    .chold = NULL};

/* ------------------------------------------------------- the mutations --- */

/* Argument @p i as the C core takes a str: a view of its bytes. */
static velo_cgstr
nat_fs_str_view(const velo_lang_value_t *a, size_t i)
{
    velo_cgstr s = {velo_lang_str_bytes(a[i].as.str),
                    (int64_t)velo_lang_str_len(a[i].as.str)};
    return s;
}

static void *
nat_fs_make_dir_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_make_dir_prepare(&path, a[1].as.i, a[2].as.i, &err);
}

static void *
nat_fs_remove_dir_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_remove_dir_prepare(&path, &err);
}

static void *
nat_fs_remove_file_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_remove_file_prepare(&path, &err);
}

static void *
nat_fs_remove_tree_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_remove_tree_prepare(&path, &err);
}

static void *
nat_fs_rename_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr src = nat_fs_str_view(a, 0);
    velo_cgstr dst = nat_fs_str_view(a, 1);
    return velo_fslang_rename_prepare(&src, &dst, &err);
}

static void *
nat_fs_copy_file_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr src = nat_fs_str_view(a, 0);
    velo_cgstr dst = nat_fs_str_view(a, 1);
    return velo_fslang_copy_file_prepare(&src, &dst, &err);
}

static void *
nat_fs_write_file_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    velo_cgstr data = nat_fs_str_view(a, 1);
    return velo_fslang_write_file_prepare(&path, &data, a[2].as.i, a[3].as.i,
                                          &err);
}

static void *
nat_fs_chmod_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_chmod_prepare(&path, a[1].as.i, &err);
}

static bool
nat_fs_mutate_finish(velo_lang_native_ctx_t *ctx, void *octx,
                     velo_lang_value_t *out)
{
    (void)ctx;
    *out = velo_lang_int(velo_fslang_mutate_finish(NULL, octx));
    return true;
}

/* In place: prepare, run, answer, free. */
static bool
nat_fs_mutate_run(velo_lang_native_ctx_t *ctx, void *octx,
                  velo_lang_value_t *out)
{
    if (octx != NULL && !((velo_lang_offload_head_t *)octx)->done) {
        velo_fslang_mutate_body(NULL, octx);
    }
    bool ok = nat_fs_mutate_finish(ctx, octx, out); /* NULL: the OOM answer */
    if (octx != NULL) {
        velo_fslang_mutate_free(octx);
    }
    return ok;
}

bool
nat_fs_make_dir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_make_dir_prepare(a, n), out);
}

bool
nat_fs_remove_dir(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_remove_dir_prepare(a, n), out);
}

bool
nat_fs_remove_file(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_remove_file_prepare(a, n), out);
}

bool
nat_fs_remove_tree(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_remove_tree_prepare(a, n), out);
}

bool
nat_fs_rename(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_rename_prepare(a, n), out);
}

bool
nat_fs_copy_file(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_copy_file_prepare(a, n), out);
}

bool
nat_fs_write_file(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_write_file_prepare(a, n), out);
}

bool
nat_fs_chmod(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    return nat_fs_mutate_run(ctx, nat_fs_chmod_prepare(a, n), out);
}

#define NAT_FS_MUTATE_OFFLOAD(fn)                                              \
    const velo_lang_offload_ops_t g_nat_fs_##fn##_offload = {                  \
        .prepare = nat_fs_##fn##_prepare,                                      \
        .finish = nat_fs_mutate_finish,                                        \
        .body = velo_fslang_mutate_body,                                       \
        .free = velo_fslang_mutate_free,                                       \
        .hold = NULL,                                                          \
        .cprepare = "velo_fslang_" #fn "_prepare",                             \
        .cfinish = "velo_fslang_mutate_finish",                                \
        .cbody = "velo_fslang_mutate_body",                                    \
        .cfree = "velo_fslang_mutate_free",                                    \
        .chold = NULL};

NAT_FS_MUTATE_OFFLOAD(make_dir)
NAT_FS_MUTATE_OFFLOAD(remove_dir)
NAT_FS_MUTATE_OFFLOAD(remove_file)
NAT_FS_MUTATE_OFFLOAD(remove_tree)
NAT_FS_MUTATE_OFFLOAD(rename)
NAT_FS_MUTATE_OFFLOAD(copy_file)
NAT_FS_MUTATE_OFFLOAD(write_file)
NAT_FS_MUTATE_OFFLOAD(chmod)

/* --------------------------------------------------- the path queries --- */

/* A query's answer as the row's str. */
static bool
nat_fs_query_finish(velo_lang_native_ctx_t *ctx, void *octx,
                    velo_lang_value_t *out)
{
    char head[24];
    const char *text = head;
    size_t len = velo_fslang_query_text(octx, head, sizeof head, &text);
    struct velo_lang_string *s = nat_str_dup(ctx, text, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* In place: prepare, run, answer, free. */
static bool
nat_fs_query_run(velo_lang_native_ctx_t *ctx, void *octx,
                 velo_lang_value_t *out)
{
    if (octx != NULL && !((velo_lang_offload_head_t *)octx)->done) {
        velo_fslang_query_body(NULL, octx);
    }
    bool ok = nat_fs_query_finish(ctx, octx, out); /* NULL: the OOM answer */
    if (octx != NULL) {
        velo_fslang_query_free(octx);
    }
    return ok;
}

static void *
nat_fs_disk_free_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_disk_free_prepare(&path, &err);
}

bool
nat_fs_disk_free(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    return nat_fs_query_run(ctx, nat_fs_disk_free_prepare(a, n), out);
}

static void *
nat_fs_readlink_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_readlink_prepare(&path, &err);
}

bool
nat_fs_readlink(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    return nat_fs_query_run(ctx, nat_fs_readlink_prepare(a, n), out);
}

static void *
nat_fs_resolve_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgstr path = nat_fs_str_view(a, 0);
    return velo_fslang_resolve_prepare(&path, &err);
}

bool
nat_fs_resolve(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    return nat_fs_query_run(ctx, nat_fs_resolve_prepare(a, n), out);
}

#define NAT_FS_QUERY_OFFLOAD(fn)                                               \
    const velo_lang_offload_ops_t g_nat_fs_##fn##_offload = {                  \
        .prepare = nat_fs_##fn##_prepare,                                      \
        .finish = nat_fs_query_finish,                                         \
        .body = velo_fslang_query_body,                                        \
        .free = velo_fslang_query_free,                                        \
        .hold = NULL,                                                          \
        .cprepare = "velo_fslang_" #fn "_prepare",                             \
        .cfinish = "velo_fslang_query_finish",                                 \
        .cbody = "velo_fslang_query_body",                                     \
        .cfree = "velo_fslang_query_free",                                     \
        .chold = NULL};

NAT_FS_QUERY_OFFLOAD(disk_free)
NAT_FS_QUERY_OFFLOAD(readlink)
NAT_FS_QUERY_OFFLOAD(resolve)

static void *
nat_fs_sync_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_fslang_sync_prepare(a[0].as.file, &err);
}

static void *
nat_fs_close_checked_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_fslang_close_checked_prepare(a[0].as.file, &err);
}

static bool
nat_fs_sync_finish(velo_lang_native_ctx_t *ctx, void *octx,
                   velo_lang_value_t *out)
{
    (void)ctx;
    *out = velo_lang_int(velo_fslang_sync_finish(NULL, octx));
    return true;
}

bool
nat_fs_sync(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_sync(a[0].as.file));
    return true;
}

bool
nat_fs_close_checked(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_fslang_close_checked(a[0].as.file));
    return true;
}

#define NAT_FS_SYNC_OFFLOAD(fn)                                                \
    const velo_lang_offload_ops_t g_nat_fs_##fn##_offload = {                  \
        .prepare = nat_fs_##fn##_prepare,                                      \
        .finish = nat_fs_sync_finish,                                          \
        .body = velo_fslang_sync_body,                                         \
        .free = velo_fslang_sync_free,                                         \
        .hold = NULL,                                                          \
        .cprepare = "velo_fslang_" #fn "_prepare",                             \
        .cfinish = "velo_fslang_sync_finish",                                  \
        .cbody = "velo_fslang_sync_body",                                      \
        .cfree = "velo_fslang_sync_free",                                      \
        .chold = NULL};

NAT_FS_SYNC_OFFLOAD(sync)
NAT_FS_SYNC_OFFLOAD(close_checked)
