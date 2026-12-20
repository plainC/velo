/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering for the removing Set and Dict methods:
 * `s.discard(x)`, `s.pop()`, `d.pop(k[, default])`, `d.popitem()` and `clear()`
 * on a Set or a Dict. The cores are cgdictops.h's (and cgkeyed.h's, which the
 * VM's executor runs too); a struct key's hash and eq run through the
 * per-struct helpers of codegen_struct_keyed.c. */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/type.h"

/* The position types of a native `(key, value)` pair: the tuple type of a
 * popitem() call. NULL unless @p n is a heterogeneous pair. */
static const struct velo_lang_type *
popitem_pos(const velo_ast_node_t *n, size_t i)
{
    const struct velo_lang_type *t =
        n->rtype != NULL ? tsubst_resolve(n->rtype) : NULL;
    if (t == NULL || t->kind != VELO_LT_TUPLE || t->nelems != 2 ||
        t->elems == NULL || ctype_of(n) != CT_TUPLE) {
        return NULL;
    }
    return tsubst_resolve(t->elems[i]);
}

/* A pair position read back from its int64 slot: a bare scalar, a float, a
 * by-pointer value, or a cell (a tuple, an optional, a sum / protocol:
 * lower_popitem_pos). An error union position declines. */
static bool
popitem_pos_ok(const velo_ast_node_t *n, size_t i)
{
    const struct velo_lang_type *p = popitem_pos(n, i);
    if (p == NULL) {
        return CG_DECLINE(n, "popitem() of a pair that is not a native "
                             "heterogeneous tuple");
    }
    cg_ctype_t ct = ctype_of_type(p);
    if (ct == CT_ERRUNION || !ct_slot_storable(ct)) {
        return CG_DECLINE(n, "popitem() of a key or value that does not ride "
                             "an int64 slot");
    }
    return true;
}

bool
native_keyed_pop_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->items.count < 1) {
        return CG_CHECKER_BELT(n, "a removing call has no receiver");
    }
    const velo_ast_node_t *recv = n->items.items[0];
    cg_ctype_t ct = ctype_of(recv);
    if (!native_expr_ok(cg, mod, recv)) {
        return false;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_POP)) {
        if (n->items.count != 1 || !ct_is_set_body(ct)) {
            return CG_DECLINE(n, "set pop() on a Set that does not lower "
                                 "natively");
        }
        if (!ct_slot_storable(container_elem_ctype(recv))) {
            return CG_DECLINE(n, "set pop() of an element that does not "
                                 "ride an int64 slot");
        }
        return true;
    }
    if (!ct_is_dict_body(ct)) {
        return CG_DECLINE(n, "pop()/popitem() on a Dict that does not lower "
                             "natively");
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_POPITEM)) {
        if (n->items.count != 1) {
            return CG_CHECKER_BELT(n, "popitem() takes no arguments");
        }
        if (ctype_of(n) == CT_LIST_I64) { /* K == V: a uniform pair is a list */
            if (!ct_slot_storable(container_elem_ctype(n))) {
                return CG_DECLINE(n, "popitem() of a pair whose element does "
                                     "not ride an int64 slot");
            }
            return true;
        }
        return popitem_pos_ok(n, 0) && popitem_pos_ok(n, 1);
    }
    if (n->items.count != 2 && n->items.count != 3) {
        return CG_CHECKER_BELT(n, "dict pop() takes a key and a default");
    }
    if (!ct_dict_key_ok(
            ct, keyed_arg_ctype(n->items.items[0], n->items.items[1]))) {
        return CG_DECLINE(n, "dict pop() with a key the dict's helpers do "
                             "not take");
    }
    if (!native_expr_ok(cg, mod, n->items.items[1])) {
        return false;
    }
    return n->items.count == 2 || native_expr_ok(cg, mod, n->items.items[2]);
}

/* s.discard(x): remove's shape (the set, then the element, in source order)
 * over the discard helpers, which take no fault on a miss. */
static cx_node_t *
lower_call_set_discard(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cg_ctype_t sct = ctype_of(n->items.items[0]);
    char fnbuf[160];
    if (sct == CT_SET_STRUCT) {
        set_struct_helper_call(fnbuf, sizeof fnbuf, cg, n->items.items[0],
                               "discard");
        cx_push(cg, seq, cx_textf(cg, "%s", fnbuf));
    } else {
        cx_push(cg, seq,
                cx_text(cg, sct == CT_SET_STR ? "velo_cgset_str_discard("
                                              : "velo_cgset_discard("));
    }
    cg_seq_item_t ops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_key(cg, mod, n->items.items[0], n->items.items[1])};
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, ops, 2, &pre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, ops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, ops[1].value);
    if (sct == CT_SET_STRUCT) {
        char pargs[96];
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
    } else {
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    }
    return cg_seq_finish(cg, pre, seq);
}

/* s.pop() -> the last element, read back from its slot as an index read is. */
static cx_node_t *
lower_call_set_pop(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *get = cx_seq(cg);
    cx_push(cg, get, cx_text(cg, "velo_cgset_pop("));
    cx_push(cg, get, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, get, cx_text(cg, ", velo__err)"));
    return lower_fallible_slot_read(cg, mod, n, get);
}

/* d.pop(k[, default]) -> V: the dict, the key and the default (stored as a
 * slot, 0 and no-default when absent) in source order, into the dict's pop
 * helper. */
static cx_node_t *
lower_call_dict_pop(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t dct = ctype_of(n->items.items[0]);
    bool has_dflt = n->items.count == 3;
    char gbuf[160];
    if (dct == CT_DICT_STRUCT) {
        dict_struct_helper_call(gbuf, sizeof gbuf, cg, n->items.items[0],
                                "pop");
    }
    cg_seq_item_t ops[3] = {
        cg_seq_plain(cg, mod, n->items.items[0]),                  /* dict */
        cg_seq_key(cg, mod, n->items.items[0], n->items.items[1]), /* key */
        has_dflt ? (cg_seq_item_t){n->items.items[2],
                                   lower_slot_store_as(cg, mod, n,
                                                       n->items.items[2]),
                                   CT_INT, NULL, NULL}
                 : (cg_seq_item_t){NULL, cx_text(cg, "(int64_t)0"), CT_INT,
                                   NULL, NULL},
    };
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, ops, has_dflt ? 3 : 2, &pre)) {
        return cx_text(cg, "");
    }
    cx_node_t *get = cx_seq(cg);
    cx_push(cg, get,
            dct == CT_DICT_STRUCT
                ? cx_textf(cg, "%s", gbuf)
                : cx_text(cg, dct == CT_DICT_SI ? "velo_cgdict_pop("
                                                : "velo_cgdict_ii_pop("));
    cx_push(cg, get, ops[0].value);
    cx_push(cg, get, cx_text(cg, ", "));
    cx_push(cg, get, ops[1].value);
    cx_push(cg, get, cx_text(cg, ", "));
    cx_push(cg, get, ops[2].value);
    cx_push(cg, get, cx_text(cg, has_dflt ? ", 1" : ", 0"));
    if (dct == CT_DICT_STRUCT) {
        char pargs[96];
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, get, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
    } else {
        cx_push(cg, get, cx_text(cg, ", velo__err)"));
    }
    return cg_seq_finish(cg, pre, lower_fallible_slot_read(cg, mod, n, get));
}

/* Position @p i of a popitem() pair, read back from the int64 temp @p slot.
 * After a fault (an empty dict) a by-pointer position reads as its fault
 * value, never the NULL its 0 slot casts to (velo_cg_slot_guard's rule). */
static cx_node_t *
lower_popitem_pos(cg_t *cg, uint16_t mod, const velo_ast_node_t *n, size_t i,
                  const char *slot)
{
    const struct velo_lang_type *p = popitem_pos(n, i);
    cg_ctype_t ct = ctype_of_type(p);
    cx_node_t *seq = cx_seq(cg);
    if (ct == CT_OPTIONAL || ct_is_cgproto(ct)) {
        /* 0 (None, or a faulted pop) reads as the absent record / the None
         * pair */
        char buf[CG_CNAME_BUF_MAX * 2];
        cg_slot_expr(buf, sizeof buf, cg, ct, p, slot);
        cx_push(cg, seq, cx_textf(cg, "%s", buf));
        return seq;
    }
    if (ct == CT_TUPLE) {
        /* a minted record's pointer; a faulted pop reads the shape's fault
         * record, never the NULL its 0 slot is */
        cx_push(cg, seq, cx_text(cg, "(*("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL, p,
                             CT_TUPLE, NULL));
        cx_push(cg, seq,
                cx_textf(cg, " *)velo_cg_slot_guard(%s, velo__err, &", slot));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_zero, mod, NULL, NULL, p,
                             CT_TUPLE, NULL));
        cx_push(cg, seq, cx_text(cg, "))"));
        return seq;
    }
    if (ct == CT_FLOAT) {
        cx_push(cg, seq, cx_textf(cg, "velo_cg_slot_to_f64(%s)", slot));
        return seq;
    }
    if (!ct_is_ptr(ct)) {
        cx_push(cg, seq, cx_text(cg, slot));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, nominal_decl(p), NULL, p,
                         (int)ct, NULL));
    cx_push(cg, seq, cx_text(cg, ")"));
    if (ct_fault_value_nonzero(ct)) {
        cx_push(cg, seq,
                cx_textf(cg, "velo_cg_slot_guard(%s, velo__err, ", slot));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_zero, mod, NULL, NULL, p,
                             (int)ct, NULL));
        cx_push(cg, seq, cx_text(cg, ")"));
    } else {
        cx_push(cg, seq, cx_text(cg, slot));
    }
    return seq;
}

/* d.popitem() -> the by-value (key, value) pair: one pop helper call fills two
 * int64 temps (the key returned, the value through the pointer), then the
 * pair literal reads each back. The helper runs no callback, so even a
 * struct-keyed dict needs no per-struct helper. */
static cx_node_t *
lower_call_dict_popitem(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t dct = ctype_of(n->items.items[0]);
    const char *tk =
        cg->arg_seq_active ? cg_arg_temp_new(cg, CT_INT, NULL, NULL) : NULL;
    const char *tv =
        tk != NULL ? cg_arg_temp_new(cg, CT_INT, NULL, NULL) : NULL;
    if (tv == NULL) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "popitem() could not reserve its temporaries");
        return cx_text(cg, "");
    }
    cx_node_t *call = cx_seq(cg);
    cx_push(cg, call,
            cx_text(cg, dct == CT_DICT_SI ? "velo_cgdict_popitem("
                                          : "velo_cgdict_ii_popitem("));
    cx_push(cg, call, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, call, cx_textf(cg, ", &%s, velo__err)", tv));
    cx_node_t *pre = cx_seq(cg);
    cg_arg_temp_emit(cg, pre, NULL, tk, call);
    cx_node_t *tup = cx_seq(cg);
    if (ctype_of(n) == CT_LIST_I64) {
        /* K == V: the pair is a two-slot list, the slots exactly as stored */
        cx_push(cg, tup,
                cx_textf(cg,
                         "velo_cglist_i64_new(velo__arena, (const int64_t "
                         "[2]){%s, %s}, 2)",
                         tk, tv));
        return cg_seq_finish(cg, pre, tup);
    }
    cx_push(cg, tup, cx_text(cg, "("));
    cx_push(cg, tup,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, n->rtype,
                         CT_TUPLE, NULL));
    cx_push(cg, tup, cx_text(cg, "){.velo__p0 = "));
    cx_push(cg, tup, lower_popitem_pos(cg, mod, n, 0, tk));
    cx_push(cg, tup, cx_text(cg, ", .velo__p1 = "));
    cx_push(cg, tup, lower_popitem_pos(cg, mod, n, 1, tv));
    cx_push(cg, tup, cx_text(cg, "}"));
    return cg_seq_finish(cg, pre, tup);
}

/* clear() on a Set or a Dict: the body emptied in place. */
static cx_node_t *
lower_call_keyed_clear(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t ct = ctype_of(n->items.items[0]);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, ct_is_set_body(ct) ? "velo_cgset_clear("
                        : ct == CT_DICT_SI ? "velo_cgdict_clear("
                                           : "velo_cgdict_ii_clear("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

cx_node_t *
lower_call_keyed_removers(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_DISCARD)) {
        return lower_call_set_discard(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_POP)) {
        return lower_call_set_pop(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_POP)) {
        return lower_call_dict_pop(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_POPITEM)) {
        return lower_call_dict_popitem(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_CLEAR) && n->items.count == 1 &&
        (ct_is_set_body(ctype_of(n->items.items[0])) ||
         ct_is_dict_body(ctype_of(n->items.items[0])))) {
        return lower_call_keyed_clear(cg, mod, n);
    }
    return NULL;
}
