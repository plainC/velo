/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_sim.c
 * @brief The VM's `sim` module rows: each calls the C function the emitted C
 *        calls (velo/lang/simlang.h), so the two backends share one registry
 *        of Worlds and one journal.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/native_internal.h"
#include "velo/lang/simlang.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"

bool
nat_sim_world_new(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_simlang_world_new());
    return true;
}

bool
nat_sim_world_session(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_simlang_world_session(a[0].as.i));
    return true;
}

bool
nat_sim_world_discard(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_simlang_world_discard(a[0].as.i);
    *out = velo_lang_none();
    return true;
}

bool
nat_sim_effect_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_simlang_effect_count(a[0].as.i));
    return true;
}

bool
nat_sim_effect_kind(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_simlang_effect_kind(a[0].as.i, a[1].as.i));
    return true;
}

/* @p text (malloc'd, NULL for "") as the row's str result; frees it. */
static bool
sim_text_out(velo_lang_native_ctx_t *ctx, char *text, velo_lang_value_t *out)
{
    struct velo_lang_string *s = nat_str_dup(ctx, text != NULL ? text : "",
                                             text != NULL ? strlen(text) : 0);
    free(text);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_sim_effect_what(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)n;
    return sim_text_out(
        ctx, velo_simlang_effect_what_text(a[0].as.i, a[1].as.i), out);
}

bool
nat_sim_effect_path(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)n;
    return sim_text_out(
        ctx, velo_simlang_effect_path_text(a[0].as.i, a[1].as.i), out);
}

bool
nat_sim_effect_to(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)n;
    return sim_text_out(ctx, velo_simlang_effect_to_text(a[0].as.i, a[1].as.i),
                        out);
}

bool
nat_sim_effect_size(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_simlang_effect_size(a[0].as.i, a[1].as.i));
    return true;
}
