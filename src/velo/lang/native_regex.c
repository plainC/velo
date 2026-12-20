/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_regex.c
 * @brief The VM's `regex` module rows: each calls the velo/lang/regexlang.h
 *        function the emitted C calls, so the module runs on the VM in a
 *        build without libffi.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/formats/regex.h"
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/regexlang.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/types.h" /* velo_error_code_t */

bool
nat_regex_group_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_regexlang_group_count_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        a[1].as.i));
    return true;
}

bool
nat_regex_line_budget(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_regex_run_line_budget(a[1].as.i, velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_regex_error_pos(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_regexlang_error_pos_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        a[1].as.i));
    return true;
}

bool
nat_regex_error_rule(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    const char *r = velo_regexlang_error_rule_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        a[1].as.i);
    struct velo_lang_string *s = nat_str_dup(ctx, r, strlen(r));
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_regex_run(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    char buf[VELO_REGEXLANG_RUN_TEXT_MAX];
    size_t len = velo_regexlang_run_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        velo_lang_str_bytes(a[1].as.str), velo_lang_str_len(a[1].as.str),
        a[2].as.i, a[3].as.i, a[4].as.i, a[5].as.i, buf, sizeof buf);
    struct velo_lang_string *s = nat_str_dup(ctx, buf, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

static void *
nat_regex_run_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    velo_error_code_t err = VELO_SUCCESS;
    return velo_regexlang_run_prepare_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        velo_lang_str_bytes(a[1].as.str), velo_lang_str_len(a[1].as.str),
        a[2].as.i, a[3].as.i, a[4].as.i, a[5].as.i, &err);
}

static bool
nat_regex_run_finish(velo_lang_native_ctx_t *ctx, void *octx,
                     velo_lang_value_t *out)
{
    char buf[VELO_REGEXLANG_RUN_TEXT_MAX];
    size_t len = velo_regexlang_run_finish_bytes(octx, buf, sizeof buf);
    struct velo_lang_string *s = nat_str_dup(ctx, buf, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

const velo_lang_offload_ops_t g_nat_regex_run_steps = {
    .prepare = nat_regex_run_prepare,
    .finish = nat_regex_run_finish,
    .free = velo_regexlang_run_free,
    .step = velo_regexlang_run_step,
    .cprepare = "velo_regexlang_run_prepare",
    .cfinish = "velo_regexlang_run_finish",
    .cfree = "velo_regexlang_run_free",
    .cstep = "velo_regexlang_run_step"};
