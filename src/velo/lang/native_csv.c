/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_csv.c
 * @brief The VM's `csv` module rows: each calls the velo/lang/csvscan.h
 *        function the emitted C calls, so both backends scan with one core.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/csvscan.h"
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_OOM */
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

bool
nat_csv_scan_record(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    char *ans = velo_csvscan_record_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        a[1].as.i, a[2].as.i, a[3].as.i, a[4].as.i, a[5].as.i, a[6].as.i,
        a[7].as.i, &len);
    if (ans == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    struct velo_lang_string *s = nat_str_dup(ctx, ans, len);
    free(ans);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_csv_find_end(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len = velo_lang_str_len(a[0].as.str);
    int64_t lim = a[1].as.i;
    size_t nn = lim < 0 ? 0 : ((uint64_t)lim > len ? len : (size_t)lim);
    *out = velo_lang_int(velo_csvscan_find_end_bytes(
        velo_lang_str_bytes(a[0].as.str), nn, a[2].as.i, a[3].as.i, a[4].as.i,
        a[5].as.i));
    return true;
}
