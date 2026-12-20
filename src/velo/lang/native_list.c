/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_list.c
 * @brief Native registry: the in-place list methods (reverse, sort), clear on
 *        a list, set or dict, and the element scans (index, count, remove),
 *        over the slot cores of cgkeyed.h the emitted C runs too.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/lang/cgkeyed.h"  /* the list slot cores */
#include "velo/lang/cgstr.h"    /* the string span core both backends call */
#include "velo/lang/dict.h"     /* velo_lang_dict_clear */
#include "velo/lang/faultmsg.h" /* every fixed fault wording */
#include "velo/lang/int_ops.h"  /* velo_lang_repeat_fits */
#include "velo/lang/list.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/set.h" /* velo_lang_set_clear */
#include "velo/lang/slot.h"
#include "velo/lang/string.h"
#include "velo/lang/type.h"

/* The list methods that only move slots: reverse(xs), clear(xs). Each
 * returns None. */
bool
nat_list_reverse(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "reverse() requires a list");
        return false;
    }
    velo_cglist_reverse(&a[0].as.list->body);
    *out = velo_lang_none();
    return true;
}

/* clear(x) on a list, set or dict: every element out in place (a set or a
 * dict keeps its arrays, its index emptied). */
bool
nat_clear(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    if (nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        velo_cglist_clear(&a[0].as.list->body);
    } else if (nat_arg_is(ctx, 0, VELO_LT_SET)) {
        velo_lang_set_clear(a[0].as.set);
    } else if (nat_arg_is(ctx, 0, VELO_LT_DICT)) {
        velo_lang_dict_clear(a[0].as.dict);
    } else {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "clear() requires a list, set or dict");
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* index / count / remove over a list: the key becomes the slot the list's own
 * store would write (an int-like its integer, a float its bits, a str its
 * velo_cgstr body); a CELL-stamped list (an unrecorded element type) compares
 * the key as a cell of its static kind. */
static bool
slot_eq_int(int64_t x, int64_t key)
{
    return x == key;
}

static bool
slot_eq_f64(int64_t x, int64_t key)
{
    return velo_cg_slot_to_f64(x) == velo_cg_slot_to_f64(key);
}

static bool
slot_eq_str(int64_t x, int64_t key)
{
    const velo_cgstr *bx = (const velo_cgstr *)(uintptr_t)x;
    const velo_cgstr *by = (const velo_cgstr *)(uintptr_t)key;
    return velo_cgstr_span_eq(bx->velo__bytes, bx->velo__len, by->velo__bytes,
                              by->velo__len);
}

static bool
slot_eq_cell(int64_t x, int64_t key)
{
    const velo_lang_cell_t cx = *(const velo_lang_cell_t *)(uintptr_t)x;
    const velo_lang_cell_t ck = *(const velo_lang_cell_t *)(uintptr_t)key;
    velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(cx);
    if (tag != VELO_LANG_CELL_TAG_READ(ck)) {
        return false;
    }
    if (tag == VELO_LANG_FLOAT) {
        return cx.as.f == ck.as.f;
    }
    if (tag == VELO_LANG_STRING) {
        return velo_lang_str_cmp(cx.as.str, ck.as.str) == 0;
    }
    if (tag == VELO_LANG_BOOL) {
        return cx.as.b == ck.as.b;
    }
    return cx.as.i == ck.as.i;
}

/* The comparison and the key slot of call argument 1 against list @p al.
 * @p cell is the scratch a cell-stamped list's key lives in. */
static velo_cglist_eq_fn
list_search_key(velo_lang_native_ctx_t *ctx, const struct velo_lang_list *al,
                const velo_lang_value_t *a, velo_lang_cell_t *cell,
                int64_t *key)
{
    velo_lang_type_kind_t kk = velo_lang_native_arg_kind(ctx, 1);
    if (velo_lang_slot_is_cell(al->elem_kind)) {
        cell->tag = kk == VELO_LT_FLOAT    ? VELO_LANG_FLOAT
                    : kk == VELO_LT_STRING ? VELO_LANG_STRING
                    : kk == VELO_LT_BOOL   ? VELO_LANG_BOOL
                                           : VELO_LANG_INT;
        cell->as = a[1].as;
        *key = (int64_t)(uintptr_t)cell;
        return slot_eq_cell;
    }
    if (al->elem_kind == VELO_LT_FLOAT) {
        *key = velo_cg_f64_to_slot(kk == VELO_LT_FLOAT ? a[1].as.f
                                                       : (double)a[1].as.i);
        return slot_eq_f64;
    }
    if (al->elem_kind == VELO_LT_STRING) {
        *key = (int64_t)(uintptr_t)velo_lang_string_body(a[1].as.str);
        return slot_eq_str;
    }
    *key = kk == VELO_LT_BOOL ? (a[1].as.b ? 1 : 0) : a[1].as.i;
    return slot_eq_int;
}

/* index(xs, x) / count(xs, x) / remove(xs, x): the cores of cgkeyed.h. The
 * registry names are the unwritable list___* spellings, so a str's index /
 * count and a set's remove keep theirs. */
static bool
nat_list_search(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                velo_lang_value_t *out, int mode)
{
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "a list method needs a list");
        return false;
    }
    struct velo_lang_list *al = a[0].as.list;
    velo_lang_cell_t cell;
    int64_t key;
    velo_cglist_eq_fn eq = list_search_key(ctx, al, a, &cell, &key);
    if (mode == 2) { /* count */
        *out = velo_lang_int(velo_cglist_count_of(&al->body, eq, key));
        return true;
    }
    int64_t at = velo_cglist_index_of(&al->body, eq, key);
    if (at < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, mode == 0 ? VELO_LANG_FAULT_LIST_INDEX_MISSING
                                      : VELO_LANG_FAULT_LIST_REMOVE_MISSING);
        return false;
    }
    if (mode == 0) {
        *out = velo_lang_int(at);
        return true;
    }
    int64_t gone;
    velo_cglist_pop_at_slot(&al->body, at, &gone);
    *out = velo_lang_none();
    return true;
}

bool
nat_list_index(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_list_search(ctx, a, out, 0);
}

bool
nat_list_remove(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_list_search(ctx, a, out, 1);
}

bool
nat_list_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_list_search(ctx, a, out, 2);
}

/* sort()'s order over the slots of one element kind: a bare int / char /
 * bool slot is its integer, a float its bits, a str its velo_cgstr body. A CELL
 * stamp (an unrecorded element type) compares by each cell's runtime tag. */
static bool
slot_less_int(int64_t x, int64_t y)
{
    return x < y;
}

static bool
slot_less_f64(int64_t x, int64_t y)
{
    return velo_cg_slot_to_f64(x) < velo_cg_slot_to_f64(y);
}

static bool
slot_less_str(int64_t x, int64_t y)
{
    const velo_cgstr *bx = (const velo_cgstr *)(uintptr_t)x;
    const velo_cgstr *by = (const velo_cgstr *)(uintptr_t)y;
    return velo_cgstr_span_cmp(bx->velo__bytes, bx->velo__len, by->velo__bytes,
                               by->velo__len) < 0;
}

static bool
slot_less_cell(int64_t x, int64_t y)
{
    const velo_lang_cell_t cx = *(const velo_lang_cell_t *)(uintptr_t)x;
    const velo_lang_cell_t cy = *(const velo_lang_cell_t *)(uintptr_t)y;
    velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(cx);
    if (tag == VELO_LANG_FLOAT) {
        return cx.as.f < cy.as.f;
    }
    if (tag == VELO_LANG_STRING) {
        return velo_lang_str_cmp(cx.as.str, cy.as.str) < 0;
    }
    if (tag == VELO_LANG_BOOL) {
        return (int)cx.as.b < (int)cy.as.b;
    }
    return cx.as.i < cy.as.i;
}

/* sort(xs) / sort(xs, reverse): the stable merge sort of cgkeyed.h, the
 * order by the list's element kind. Returns None. */
bool
nat_list_sort(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sort() requires a list");
        return false;
    }
    struct velo_lang_list *al = a[0].as.list;
    bool rev = n > 1 && a[1].as.b;
    velo_cglist_less_fn less = slot_less_int;
    if (velo_lang_slot_is_cell(al->elem_kind)) {
        less = slot_less_cell;
    } else if (al->elem_kind == VELO_LT_FLOAT) {
        less = slot_less_f64;
    } else if (al->elem_kind == VELO_LT_STRING) {
        less = slot_less_str;
    }
    if (al->body.velo__len >= 2) {
        int64_t *tmp = malloc((size_t)al->body.velo__len * sizeof(int64_t));
        if (tmp == NULL) {
            ctx->error = VELO_ERROR_OUT_OF_MEMORY;
            nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
            return false;
        }
        velo_cglist_sort_slots(&al->body, less, rev, tmp);
        free(tmp);
    }
    *out = velo_lang_none();
    return true;
}

/* xs *= n: the list grows to n copies of itself (n <= 0 empties it); a
 * product past VELO_LANG_REPEAT_MAX_LEN or memory is an OOM, the list left as
 * it was grown so far. */
bool
nat_list_repeat_in(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "a list method needs a list");
        return false;
    }
    struct velo_lang_list *al = a[0].as.list;
    int64_t rn = a[1].as.i;
    int64_t len = al->body.velo__len;
    if (rn <= 0) {
        velo_cglist_clear(&al->body);
    } else if (len == 0) {
        /* nothing to repeat: not a loop to rn */
    } else if (!velo_lang_repeat_fits(len, rn)) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    } else {
        for (int64_t k = 1; k < rn; k++) {
            for (int64_t i = 0; i < len; i++) {
                /* read before the append, which may move the body */
                velo_lang_cell_t c = velo_lang_list_get_cell(al, (size_t)i);
                if (!velo_lang_list_append_cell(al, c)) {
                    ctx->error = VELO_ERROR_OUT_OF_MEMORY;
                    nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
                    return false;
                }
            }
        }
    }
    *out = velo_lang_none();
    return true;
}
