/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_setops.c
 * @brief The VM's Set algebra rows (`union`, `update`, `issubset`, ...)
 *        and, on a Dict receiver, the Dict merge (`union` is `d | o`,
 *        `update` is `d |= o`): each runs velo/lang/cgkeyed_bulk.h, the code
 *        the emitted C runs, on the keyed body with the executor's keyed ops;
 *        and a Set's element rows (`add`, `remove`, `discard`).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/arena.h"
#include "velo/lang/cgkeyed.h"
#include "velo/lang/cgkeyed_bulk.h"
#include "velo/lang/dict.h"     /* velo_lang_keyed_slot, velo_lang_keyed_ops */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_SET_REMOVE_MISSING */
#include "velo/lang/list.h"
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/set.h"
#include "velo/lang/set_bulk.h"
#include "velo/lang/slot.h"
#include "velo/lang/type.h" /* VELO_LT_SET, VELO_LT_STRUCT */
#include "velo/lang/value.h"
#include "velo/types.h" /* VELO_ERROR_* */

/* A Dict merge's value move (velo_cgkeyed_bulk_xfer) into @c dst from a
 * column of kind @c src_kind: a cell value is minted again in the
 * destination's own arena, a bare one is narrowed by the destination's kind
 * (a literal's stamp can be narrower than its binding's). */
typedef struct {
    struct velo_lang_dict *dst;
    velo_lang_type_kind_t src_kind;
} nat_dict_xfer_t;

static bool
nat_dict_xfer(void *vctx, int64_t slot, int64_t *out)
{
    const nat_dict_xfer_t *x = vctx;
    velo_lang_type_kind_t dk = x->dst->value_kind;
    if (!velo_lang_slot_is_cell(dk) && x->src_kind == dk) {
        *out = slot;
        return true;
    }
    velo_lang_cell_t c = velo_lang_cell_of_slot(slot, x->src_kind);
    if (velo_lang_slot_is_cell(dk)) {
        return velo_lang_cell_store(&x->dst->arena, c, out);
    }
    *out = velo_lang_cell_narrow_slot(c, dk);
    return true;
}

/* The key slot of list cell @p c under key kind @p kk, into @p out: a
 * `T | None` key's cell is copied into @p scratch (0 for None), every other
 * key is its payload's slot. false on OOM. */
static bool
nat_key_slot_of_cell(velo_arena_t *scratch, velo_lang_cell_t c,
                     velo_lang_type_kind_t kk, int64_t *out)
{
    if (!velo_lang_keyed_slot_borrows(kk)) {
        *out = velo_lang_keyed_slot(velo_lang_cell_payload(c), kk);
        return true;
    }
    if (velo_lang_cell_tag_read(c) == VELO_LANG_NONE) {
        *out = 0;
        return true;
    }
    return velo_lang_cell_store(scratch, c, out);
}

/* The keys of @p body before a bulk op, as an identity set in @p scratch:
 * what nat_own_new_keys leaves alone. Only a borrowing key kind needs it. */
static velo_cgkeyed_rc
nat_keys_before(velo_arena_t *scratch, const velo_list_i64 *body,
                velo_lang_type_kind_t kk, velo_list_i64 *before)
{
    if (!velo_lang_keyed_slot_borrows(kk)) {
        return VELO_CGKEYED_OK;
    }
    return velo_cgkeyed_bulk_collect(scratch, before, body->velo__items,
                                     body->velo__len, velo_cgkeyed_int_ops());
}

/* After a bulk op on @p body (owned by @p arena): every key slot it did not
 * hold before (@p before) came from a source or scratch container, so a
 * borrowing key kind's cell is copied into @p arena. */
static velo_cgkeyed_rc
nat_own_new_keys(velo_arena_t *arena, velo_list_i64 *body,
                 velo_lang_type_kind_t kk, const velo_list_i64 *before)
{
    if (!velo_lang_keyed_slot_borrows(kk)) {
        return VELO_CGKEYED_OK;
    }
    for (int64_t i = 0; i < body->velo__len; i++) {
        int64_t s = body->velo__items[i];
        int64_t at = -1;
        if (s == 0) {
            continue;
        }
        if (velo_cgkeyed_find(before, s, velo_cgkeyed_int_ops(), &at) !=
            VELO_CGKEYED_OK) {
            return VELO_CGKEYED_FAULTED;
        }
        if (at < 0 &&
            !velo_lang_keyed_slot_owned(arena, s, kk, &body->velo__items[i])) {
            return VELO_CGKEYED_OOM;
        }
    }
    return VELO_CGKEYED_OK;
}

/* Collect the List of (key, value) tuples @p xs into the scratch dict body
 * @p ck / @p cv, its values in @p d's value encoding (a cell minted in
 * @p scratch). */
static velo_cgkeyed_rc
nat_dict_collect(velo_arena_t *scratch, const struct velo_lang_dict *d,
                 const struct velo_lang_list *xs, velo_list_i64 *ck,
                 velo_cgkeyed_col *cv, const velo_cgkeyed_ops *o)
{
    for (size_t i = 0; i < velo_lang_list_len(xs); i++) {
        const struct velo_lang_list *t =
            velo_lang_list_get_payload(xs, i).as.list;
        int64_t k = 0;
        if (!nat_key_slot_of_cell(scratch, velo_lang_list_get_cell(t, 0),
                                  d->key_kind, &k)) {
            return VELO_CGKEYED_OOM;
        }
        velo_lang_cell_t c = velo_lang_list_get_cell(t, 1);
        int64_t v = 0;
        if (!velo_lang_slot_is_cell(d->value_kind)) {
            v = velo_lang_cell_narrow_slot(c, d->value_kind);
        } else if (!velo_lang_cell_store(scratch, c, &v)) {
            return VELO_CGKEYED_OOM;
        }
        velo_cgkeyed_rc rc =
            velo_cgkeyed_bulk_collect_pair(scratch, ck, cv, k, v, o);
        if (rc != VELO_CGKEYED_OK) {
            return rc;
        }
    }
    return VELO_CGKEYED_OK;
}

/* The Dict merge of @p form on a[0] with a[1] (a Dict, or a List of pairs
 * collected into a scratch dict first): NEW (`d | o`) returns a fresh Dict,
 * UPDATE changes a[0]. */
static bool
nat_dict_bulk(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
              velo_lang_value_t *out, velo_lang_set_bulk_form_t form)
{
    bool src_list = nat_arg_is(ctx, 1, VELO_LT_LIST);
    if ((!src_list && !nat_arg_is(ctx, 1, VELO_LT_DICT)) ||
        form == VELO_LANG_SET_BULK_TEST ||
        (form == VELO_LANG_SET_BULK_NEW && ctx->dicts == NULL)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "a Dict merge requires a dict and a dict or list");
        return false;
    }
    struct velo_lang_dict *d = a[0].as.dict;
    const velo_cgkeyed_ops *o = velo_lang_keyed_ops(d->key_kind, ctx->keyed);
    velo_arena_t scratch;
    velo_arena_init(&scratch, 0);
    velo_list_i64 ck = {0};
    velo_cgkeyed_col cv = {NULL, sizeof(int64_t)};
    const velo_list_i64 *sk = &ck;
    const int64_t *sv = NULL;
    velo_lang_type_kind_t src_kind = d->value_kind;
    velo_cgkeyed_rc rc = VELO_CGKEYED_OK;
    if (src_list) {
        rc = nat_dict_collect(&scratch, d, a[1].as.list, &ck, &cv, o);
        sv = cv.velo__base;
    } else {
        sk = &a[1].as.dict->keys;
        sv = a[1].as.dict->values;
        src_kind = a[1].as.dict->value_kind;
    }
    struct velo_lang_dict *dst = d;
    if (rc == VELO_CGKEYED_OK && form == VELO_LANG_SET_BULK_NEW) {
        dst = velo_lang_dict_new(ctx->dicts, d->key_kind, d->value_kind);
        if (dst == NULL) {
            rc = VELO_CGKEYED_OOM;
        } else {
            nat_dict_xfer_t x0 = {dst, d->value_kind};
            velo_cgkeyed_bulk_xfer xf0 = {nat_dict_xfer, &x0};
            velo_cgkeyed_col col = {dst->values, sizeof(int64_t)};
            rc = velo_cgkeyed_bulk_copy(&dst->arena, &dst->keys, &col, &d->keys,
                                        d->values, &xf0);
            dst->values = col.velo__base;
        }
    }
    velo_list_i64 before = {0};
    if (rc == VELO_CGKEYED_OK && dst == d) {
        rc = nat_keys_before(&scratch, &dst->keys, d->key_kind, &before);
    }
    if (rc == VELO_CGKEYED_OK) {
        nat_dict_xfer_t x = {dst, src_kind};
        velo_cgkeyed_bulk_xfer xf = {nat_dict_xfer, &x};
        velo_cgkeyed_col col = {dst->values, sizeof(int64_t)};
        rc = velo_cgkeyed_bulk_merge(&dst->arena, &scratch, &dst->keys, &col,
                                     sk, sv, o, &xf);
        dst->values = col.velo__base;
    }
    if (rc == VELO_CGKEYED_OK && dst != d) {
        /* bulk_copy above took d's own slots: every slot is foreign */
        before = (velo_list_i64){0};
    }
    if (rc == VELO_CGKEYED_OK) {
        rc = nat_own_new_keys(&dst->arena, &dst->keys, d->key_kind, &before);
    }
    velo_arena_fini(&scratch);
    if (rc != VELO_CGKEYED_OK) {
        /* A FAULTED dunder is reported by the executor's keyed drain, which
         * takes priority over this text. */
        if (rc == VELO_CGKEYED_OOM) {
            ctx->error = VELO_ERROR_OUT_OF_MEMORY;
            nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        } else {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "a Dict merge could not compare its keys");
        }
        return false;
    }
    *out = form == VELO_LANG_SET_BULK_NEW ? velo_lang_dict_value(dst)
                                          : velo_lang_none();
    return true;
}

/* Run the Set algebra call of @p form / @p op on a[0] with a[1] (a Set, or a
 * List collected into a scratch set first); on a Dict a[0], the Dict merge. */
static bool
nat_set_bulk(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
             velo_lang_value_t *out, velo_lang_set_bulk_form_t form, int op)
{
    if (nat_arg_is(ctx, 0, VELO_LT_DICT) && op == VELO_CGKEYED_BULK_UNION) {
        return nat_dict_bulk(ctx, a, out, form);
    }
    bool src_list = nat_arg_is(ctx, 1, VELO_LT_LIST);
    if (!nat_arg_is(ctx, 0, VELO_LT_SET) ||
        (!src_list && !nat_arg_is(ctx, 1, VELO_LT_SET)) ||
        (form == VELO_LANG_SET_BULK_NEW && ctx->sets == NULL)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "a Set operation requires a set and a set or list");
        return false;
    }
    struct velo_lang_set *s = a[0].as.set;
    velo_lang_type_kind_t ek = s->elem_kind;
    const velo_cgkeyed_ops *o = velo_lang_keyed_ops(ek, ctx->keyed);
    velo_arena_t scratch;
    velo_arena_init(&scratch, 0);
    velo_list_i64 collected = {0};
    const velo_list_i64 *src = src_list ? &collected : &a[1].as.set->body;
    velo_cgkeyed_rc rc = VELO_CGKEYED_OK;
    if (src_list) {
        const struct velo_lang_list *xs = a[1].as.list;
        size_t n = velo_lang_list_len(xs);
        for (size_t i = 0; i < n && rc == VELO_CGKEYED_OK; i++) {
            int64_t slot = 0;
            rc = nat_key_slot_of_cell(&scratch, velo_lang_list_get_cell(xs, i),
                                      ek, &slot)
                     ? velo_cgkeyed_bulk_collect(&scratch, &collected, &slot, 1,
                                                 o)
                     : VELO_CGKEYED_OOM;
        }
    }
    struct velo_lang_set *dst = s;
    bool test = false;
    if (rc == VELO_CGKEYED_OK && form == VELO_LANG_SET_BULK_NEW) {
        dst = velo_lang_set_new(ctx->sets);
        if (dst == NULL) {
            rc = VELO_CGKEYED_OOM;
        } else {
            dst->elem_kind = ek;
            for (size_t i = 0; i < velo_lang_set_count(s); i++) {
                if (!velo_lang_set_append_hashed(dst,
                                                 velo_lang_set_elem_at(s, i),
                                                 velo_lang_set_hash_at(s, i))) {
                    rc = VELO_CGKEYED_OOM;
                    break;
                }
            }
        }
    }
    velo_list_i64 before = {0};
    if (rc == VELO_CGKEYED_OK && form != VELO_LANG_SET_BULK_TEST) {
        /* a NEW set's copy of s owns its cells (append_hashed) */
        rc = nat_keys_before(&scratch, &dst->body, ek, &before);
    }
    if (rc == VELO_CGKEYED_OK) {
        rc = form == VELO_LANG_SET_BULK_TEST
                 ? velo_cgkeyed_bulk_test(
                       &s->body, src, (velo_cgkeyed_bulk_test_op)op, o, &test)
                 : velo_cgkeyed_bulk_apply(&dst->arena, &scratch, &dst->body,
                                           src, (velo_cgkeyed_bulk_op)op, o);
    }
    if (rc == VELO_CGKEYED_OK && form != VELO_LANG_SET_BULK_TEST) {
        rc = nat_own_new_keys(&dst->arena, &dst->body, ek, &before);
    }
    velo_arena_fini(&scratch);
    if (rc != VELO_CGKEYED_OK) {
        /* A FAULTED dunder is reported by the executor's keyed drain, which
         * takes priority over this text. */
        if (rc == VELO_CGKEYED_OOM) {
            ctx->error = VELO_ERROR_OUT_OF_MEMORY;
            nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        } else {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "a Set operation could not compare its elements");
        }
        return false;
    }
    *out = form == VELO_LANG_SET_BULK_NEW    ? velo_lang_set_value(dst)
           : form == VELO_LANG_SET_BULK_TEST ? velo_lang_bool(test)
                                             : velo_lang_none();
    return true;
}

bool
nat_set_union(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_NEW,
                        VELO_CGKEYED_BULK_UNION);
}

bool
nat_set_intersection(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_NEW,
                        VELO_CGKEYED_BULK_INTERSECT);
}

bool
nat_set_difference(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_NEW,
                        VELO_CGKEYED_BULK_DIFF);
}

bool
nat_set_symmetric_difference(velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *a, size_t n,
                             velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_NEW,
                        VELO_CGKEYED_BULK_SYMDIFF);
}

bool
nat_set_update(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_UPDATE,
                        VELO_CGKEYED_BULK_UNION);
}

bool
nat_set_intersection_update(velo_lang_native_ctx_t *ctx,
                            const velo_lang_value_t *a, size_t n,
                            velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_UPDATE,
                        VELO_CGKEYED_BULK_INTERSECT);
}

bool
nat_set_difference_update(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_UPDATE,
                        VELO_CGKEYED_BULK_DIFF);
}

bool
nat_set_symmetric_difference_update(velo_lang_native_ctx_t *ctx,
                                    const velo_lang_value_t *a, size_t n,
                                    velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_UPDATE,
                        VELO_CGKEYED_BULK_SYMDIFF);
}

bool
nat_set_issubset(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_TEST,
                        VELO_CGKEYED_BULK_SUBSET);
}

bool
nat_set_issuperset(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_TEST,
                        VELO_CGKEYED_BULK_SUPERSET);
}

bool
nat_set_isdisjoint(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_bulk(ctx, a, out, VELO_LANG_SET_BULK_TEST,
                        VELO_CGKEYED_BULK_DISJOINT);
}

/* add(s, x): add an element to a set (a no-op if present). Mutates in place. */
bool
nat_add(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "add() requires a set");
        return false;
    }
    /* A STRUCT set dedups by the element's __eq__/__hash__ (the executor's
     * keyed-ops record, ctx->keyed),
     * not the int/str key rule — a struct element is valid there. The checker
     * already validated the element type against the set's Set[T]. */
    if (a[0].as.set->elem_kind != VELO_LT_STRUCT &&
        !velo_lang_dict_key_kind_ok(a[0].as.set->elem_kind)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "a set element must be hashable (a scalar, or a struct with "
                 "__eq__/__hash__)");
        return false;
    }
    velo_lang_cell_t kc; /* a `T | None` element's cell */
    if (!velo_lang_set_add(
            a[0].as.set,
            velo_lang_native_arg_key(ctx, a, 1, a[0].as.set->elem_kind, &kc),
            ctx->keyed)) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* s.remove(x): remove an element from a set (the checker admits only the
 * flagged method rewrite). Faults when x is not a member — Python's
 * set.remove contract. Returns None. */
bool
nat_set_remove(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    /* a `T | None` key's cell (velo_lang_native_arg_key) */
    velo_lang_cell_t kc;
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "remove() requires a set");
        return false;
    }
    if (!velo_lang_set_remove(
            a[0].as.set,
            velo_lang_native_arg_key(ctx, a, 1, a[0].as.set->elem_kind, &kc),
            ctx->keyed)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_SET_REMOVE_MISSING);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* s.discard(x): remove an element when it is a member; a miss is no fault.
 * A struct element's dunder fault is the keyed drain's, after this returns. */
bool
nat_set_discard(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    /* a `T | None` key's cell (velo_lang_native_arg_key) */
    velo_lang_cell_t kc;
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "discard() requires a set");
        return false;
    }
    (void)velo_lang_set_remove(
        a[0].as.set,
        velo_lang_native_arg_key(ctx, a, 1, a[0].as.set->elem_kind, &kc),
        ctx->keyed);
    *out = velo_lang_none();
    return true;
}
