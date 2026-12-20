/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_shared.c
 * @brief The C backend's shared-collection gate and lowering: every
 *        operation is one call into velo/lang/cgshared.h, which wraps the
 *        library the VM's SHARED_* opcodes call (shared_coll.h).
 *
 * Operands are sequenced in the VM compiler's order (compiler_shared.c): the
 * handle, the key, then the value; an augmented assignment evaluates its
 * right-hand side before the one atomic update. A key and a value cross the
 * call as an int64 slot word (lower_shared_key, lower_slot_store /
 * lower_fallible_slot_read), the VM's stack word.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/cgkeyed_bulk.h" /* velo_cgkeyed_bulk_op */
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_plan_internal.h" /* the exit plan */
#include "velo/lang/codegen_stmt_internal.h" /* cx_indent */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/exit_plan.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/set_bulk.h"
#include "velo/lang/shared_lower.h"
#include "velo/lang/token.h"

/* A construction `shared T()` / `shared Dict[K, V](d)` / `shared
 * List[T](xs)` (its callee is the TYPE node, which call_is does not take) or
 * the pinned `shared()` an empty `{}` in a shared slot became. */
static bool
call_is_shared_ctor(const velo_ast_node_t *n, velo_ast_call_kind_t kind)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           (n->a->kind == VELO_AST_TYPE || n->a->kind == VELO_AST_IDENT) &&
           n->aux == (int32_t)kind;
}

/* The shared-collection call kinds (VELO_AST_CALL_BUILTIN_SHARED_*). */
static bool
call_is_shared(const velo_ast_node_t *n)
{
    return call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_NEW) ||
           call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_OF) ||
           (call_is(n, (velo_ast_call_kind_t)n->aux) &&
            velo_ast_call_kind_is_shared_op(n->aux));
}

/* Whether @p t (a recorded type) is a shared List. */
static bool
shared_is_list(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return r != NULL && r->kind == VELO_LT_SHARED_LIST;
}

/* The slot ctype of a shared List's element (@p t its recorded type): what
 * `append`'s value is packed as, as `xs[i] = v`'s is by its target. */
static cg_ctype_t
shared_elem_ctype(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return r != NULL && r->kind == VELO_LT_SHARED_LIST
               ? ctype_of_type(tsubst_resolve(r->elem))
               : CT_OTHER;
}

/* The cgshared.h copy a snapshot copy-out @p n (`copy(h)`) lowers to, by its
 * plain result's ctype; NULL when there is none (declined). The gate and
 * lower_call_shared both ask it. */
static const char *
shared_copy_fn(const velo_ast_node_t *n)
{
    switch (ctype_of(n)) {
    case CT_LIST_I64:
        return "velo_cgshared_copy_list(";
    case CT_SET_I64:
    case CT_SET_STR:
        return "velo_cgshared_copy_set(";
    case CT_DICT_II:
        return "velo_cgshared_copy_dict_ii(";
    case CT_DICT_SI:
        return "velo_cgshared_copy_dict_si(";
    default:
        return NULL;
    }
}

/* How a bulk op's plain source @p src reaches cgshared.h: a Set's or List's
 * element slots, a Dict's columns, or a List of pairs (dict_pairs_shape).
 * The gate and lower_shared_bulk both ask it. */
typedef enum {
    SHARED_SRC_NONE, /* declined */
    SHARED_SRC_ELEMS,
    SHARED_SRC_DICT_II,
    SHARED_SRC_DICT_SI,
    SHARED_SRC_PAIRS
} shared_src_t;

static shared_src_t
shared_bulk_src(const velo_ast_node_t *n)
{
    const struct velo_lang_type *t = tsubst_resolve(n->items.items[0]->rtype);
    const velo_ast_node_t *src = n->items.items[1];
    cg_ctype_t sct = ctype_of(src);
    if (t != NULL && t->kind == VELO_LT_SHARED_LIST) {
        /* `extend(xs, ys)`: ys's slots are xs's element words. */
        return sct == CT_LIST_I64 ? SHARED_SRC_ELEMS : SHARED_SRC_NONE;
    }
    if (t != NULL && t->kind == VELO_LT_SHARED_SET) {
        return sct == CT_SET_I64 || sct == CT_SET_STR || sct == CT_LIST_I64
                   ? SHARED_SRC_ELEMS
                   : SHARED_SRC_NONE;
    }
    if (sct == CT_DICT_II) {
        return SHARED_SRC_DICT_II;
    }
    if (sct == CT_DICT_SI) {
        return SHARED_SRC_DICT_SI;
    }
    return dict_pairs_shape(src) != CG_DICT_PAIRS_NONE ? SHARED_SRC_PAIRS
                                                       : SHARED_SRC_NONE;
}

bool
cg_shared_bulk_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                  const velo_ast_node_t *hoisted)
{
    if (n->items.count != 2 || shared_bulk_src(n) == SHARED_SRC_NONE) {
        return CG_DECLINE(n, "a bulk op on a shared collection from this "
                             "source does not lower natively");
    }
    const velo_ast_node_t *src = n->items.items[1];
    return native_expr_ok(cg, mod, n->items.items[0]) &&
           ((hoisted != NULL && src == hoisted) ||
            native_expr_ok(cg, mod, src));
}

bool
cg_shared_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                  bool *handled)
{
    *handled = call_is_shared(n);
    if (!*handled) {
        return false;
    }
    if (call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_OF) &&
        shared_is_list(n->rtype) &&
        (n->items.count != 1 || ctype_of(n->items.items[0]) != CT_LIST_I64)) {
        return CG_DECLINE(n, "a shared List copied from this List does not "
                             "lower natively");
    }
    if (call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_OF) &&
        !shared_is_list(n->rtype) &&
        (n->items.count != 1 || (ctype_of(n->items.items[0]) != CT_DICT_II &&
                                 ctype_of(n->items.items[0]) != CT_DICT_SI))) {
        return CG_DECLINE(n, "a shared Dict copied from this Dict does not "
                             "lower natively");
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_COPY) &&
        (n->items.count != 1 || shared_copy_fn(n) == NULL)) {
        return CG_DECLINE(n, "a copy of this shared collection does not "
                             "lower natively");
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_BULK)) {
        return cg_shared_bulk_ok(cg, mod, n, NULL);
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (!native_expr_ok(cg, mod, n->items.items[i])) {
            return false;
        }
    }
    return true;
}

cx_node_t *
lower_shared_key(cg_t *cg, const velo_ast_node_t *key, cx_node_t *val)
{
    if (!ct_is_ptr(ctype_of(key))) {
        return val;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "(int64_t)(uintptr_t)("));
    cx_push(cg, seq, val);
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* The key item of a sequenced operand list: its value is the key word, an
 * int64 (so a sequencing temporary is one too). */
static cg_seq_item_t
shared_key_item(cg_t *cg, uint16_t mod, const velo_ast_node_t *key)
{
    if (!ct_is_ptr(ctype_of(key))) {
        return cg_seq_plain(cg, mod, key);
    }
    return (cg_seq_item_t){
        key, lower_shared_key(cg, key, lower_native_expr(cg, mod, key)), CT_INT,
        NULL, NULL};
}

/* @p items[i] for each of @p n's arguments: the handle, then the key (when
 * @p keyed) as its key word, the last packed into a slot word of @p last_ct
 * when @p last_ct is not CT_OTHER. */
static bool
shared_seq_args(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                cg_seq_item_t *items, size_t count, bool keyed,
                cg_ctype_t last_ct, cx_node_t **pre)
{
    for (size_t i = 0; i < count; i++) {
        const velo_ast_node_t *a = n->items.items[i];
        if (i + 1 == count && last_ct != CT_OTHER) {
            items[i] = (cg_seq_item_t){a, lower_slot_store(cg, mod, last_ct, a),
                                       CT_INT, NULL, NULL};
        } else if (i == 1 && keyed) {
            items[i] = shared_key_item(cg, mod, a);
        } else {
            items[i] = cg_seq_plain(cg, mod, a);
        }
    }
    return cg_seq_group(cg, n, items, count, pre);
}

/* The runtime's spelling of how the collection of type @p t holds its keys
 * (velo_lang_shared_keys_of, the VM compiler's one copy). */
static const char *
shared_keys_name(const struct velo_lang_type *t)
{
    const struct velo_lang_type *k = NULL;
    if (t != NULL) {
        k = tsubst_resolve(t->kind == VELO_LT_SHARED_SET ? t->elem : t->key);
    }
    return velo_lang_shared_keys_of(k != NULL ? k->kind : VELO_LT_INT) ==
                   VELO_LANG_SHARED_KEYS_STR
               ? "VELO_LANG_SHARED_KEYS_STR"
               : "VELO_LANG_SHARED_KEYS_WORD";
}

/* How the collection of type @p t holds its values
 * (velo_lang_shared_values_of, the VM compiler's one copy). */
static velo_lang_shared_values_t
shared_values(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    const struct velo_lang_type *v = NULL;
    if (r != NULL &&
        (r->kind == VELO_LT_SHARED_DICT || r->kind == VELO_LT_SHARED_LIST)) {
        v = tsubst_resolve(r->elem);
    }
    return velo_lang_shared_values_of(v != NULL ? v->kind : VELO_LT_INT);
}

/* Its runtime spelling. */
static const char *
shared_values_name(const struct velo_lang_type *t)
{
    return shared_values(t) == VELO_LANG_SHARED_VALUES_STR
               ? "VELO_LANG_SHARED_VALUES_STR"
               : "VELO_LANG_SHARED_VALUES_WORD";
}

/* A read's trailing value class and arena: a str value is copied into the
 * arena (a str-typed read latches native_has_strings, so the program threads
 * one); any other read names no arena, which a program with no arena-using
 * feature does not declare. */
static const char *
shared_read_args(const struct velo_lang_type *t)
{
    return shared_values(t) == VELO_LANG_SHARED_VALUES_STR
               ? ", VELO_LANG_SHARED_VALUES_STR, velo__arena"
               : ", VELO_LANG_SHARED_VALUES_WORD, NULL";
}

/* `velo_cgshared_<fn>(<items...><tail>`: the call over sequenced items. */
static cx_node_t *
shared_call_text(cg_t *cg, const char *head, const cg_seq_item_t *items,
                 size_t count, const char *tail)
{
    cx_node_t *call = cx_seq(cg);
    cx_push(cg, call, cx_text(cg, head));
    for (size_t i = 0; i < count; i++) {
        if (i > 0) {
            cx_push(cg, call, cx_text(cg, ", "));
        }
        cx_push(cg, call, items[i].value);
    }
    cx_push(cg, call, cx_textf(cg, "%s", tail)); /* copies: may be a local */
    return call;
}

/* A bulk op (`update(s, t)`, `difference_update(s, t)`,
 * `intersection_update(s, t)`, a shared List's `extend(xs, ys)`) -> one
 * cgshared.h call, the handle and then the source evaluated in the VM
 * compiler's order. */
static cx_node_t *
lower_shared_bulk(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    int op = VELO_CGKEYED_BULK_UNION;
    (void)velo_lang_set_bulk_of(n->a->text, n->a->text_len, &op);
    shared_src_t kind = shared_bulk_src(n);
    const velo_ast_node_t *src = n->items.items[1];
    char pair_fn[CG_CNAME_BUF_MAX + 16] = "velo_cgdict_pair_of_list";
    if (kind == SHARED_SRC_PAIRS &&
        dict_pairs_shape(src) == CG_DICT_PAIRS_SHAPE) {
        char tname[CG_CNAME_BUF_MAX];
        const struct velo_lang_type *lt = tsubst_resolve(src->rtype);
        if (!tup_cname_buf(cg, lt->elem, tname, sizeof tname)) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "a shared Dict update's pair shape could not be named");
            return cx_text(cg, "");
        }
        (void)snprintf(pair_fn, sizeof pair_fn,
                       "%s" VELO_MANGLE_JOINT_INTERNAL "pair", tname);
    }
    const char *head = NULL;
    char tail[CG_CNAME_BUF_MAX + 40] = ", velo__err)";
    switch (kind) {
    case SHARED_SRC_DICT_II:
        head = "velo_cgshared_store_dict_ii(";
        break;
    case SHARED_SRC_DICT_SI:
        head = "velo_cgshared_store_dict_si(";
        break;
    case SHARED_SRC_PAIRS:
        head = "velo_cgshared_store_pairs(";
        (void)snprintf(tail, sizeof tail, ", %s, velo__err)", pair_fn);
        break;
    default:
        head = shared_is_list(n->items.items[0]->rtype)
                   ? "velo_cgshared_list_extend("
               : op == VELO_CGKEYED_BULK_DIFF ? "velo_cgshared_remove_elems("
               : op == VELO_CGKEYED_BULK_INTERSECT
                   ? "velo_cgshared_intersect_elems("
                   : "velo_cgshared_store_elems(";
        break;
    }
    cg_seq_item_t items[2] = {cg_seq_plain(cg, mod, n->items.items[0]),
                              cg_seq_plain(cg, mod, src)};
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, items, 2, &pre)) {
        return cx_text(cg, "");
    }
    cx_node_t *call = cx_seq(cg);
    cx_push(cg, call, cx_text(cg, head));
    cx_push(cg, call, items[0].value);
    cx_push(cg, call,
            cx_text(cg, kind == SHARED_SRC_PAIRS ? ", velo__arena, " : ", "));
    cx_push(cg, call, items[1].value);
    cx_push(cg, call, cx_textf(cg, "%s", tail));
    return cg_seq_finish(cg, pre, call);
}

cx_node_t *
lower_call_shared(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (!call_is_shared(n)) {
        return NULL;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_BULK)) {
        return lower_shared_bulk(cg, mod, n);
    }
    cg_seq_item_t items[3];
    cx_node_t *pre = NULL;
    if (call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_NEW) &&
        shared_is_list(n->rtype)) {
        return cx_textf(cg,
                        "velo_cgshared_list_new(velo__chans, %s, velo__err)",
                        shared_values_name(n->rtype));
    }
    if (call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_NEW)) {
        const struct velo_lang_type *t = tsubst_resolve(n->rtype);
        bool is_set = t != NULL && t->kind == VELO_LT_SHARED_SET;
        return cx_textf(cg,
                        "velo_cgshared_new(velo__chans, %s, %s, %s, velo__err)",
                        is_set ? "true" : "false", shared_keys_name(t),
                        shared_values_name(t));
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_POP)) {
        if (n->items.count != 1) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "pop() on a shared List takes no argument");
            return cx_text(cg, "");
        }
        if (!shared_seq_args(cg, mod, n, items, 1, false, CT_OTHER, &pre)) {
            return cx_text(cg, "");
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, lower_slot_read_open(cg, mod, n));
        char tail[80];
        (void)snprintf(tail, sizeof tail, "%s, velo__err)",
                       shared_read_args(n->items.items[0]->rtype));
        cx_push(
            cg, seq,
            shared_call_text(cg, "velo_cgshared_list_pop(", items, 1, tail));
        cx_push(cg, seq, lower_slot_read_close(cg, n));
        return cg_seq_finish(cg, pre, seq);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_APPEND)) {
        if (n->items.count != 2) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "append() on a shared List takes one element");
            return cx_text(cg, "");
        }
        cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
        bool grouped =
            shared_seq_args(cg, mod, n, items, 2, false,
                            shared_elem_ctype(n->items.items[0]->rtype), &pre);
        bool guarded = cg_seq_guard_end(cg, guard);
        if (!grouped) {
            return cx_text(cg, "");
        }
        return cg_seq_finish_guarded(
            cg, pre,
            shared_call_text(cg, "velo_cgshared_list_append(", items, 2,
                             ", velo__err)"),
            guarded);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_GET) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SHARED_SETDEFAULT)) {
        bool setdefault = call_is(n, VELO_AST_CALL_BUILTIN_SHARED_SETDEFAULT);
        if (n->items.count != 3) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "get() / setdefault() on a shared Dict takes a key and a "
                    "default");
            return cx_text(cg, "");
        }
        if (!shared_seq_args(cg, mod, n, items, 3, true, ctype_of(n), &pre)) {
            return cx_text(cg, "");
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, lower_slot_read_open(cg, mod, n));
        char tail[80];
        (void)snprintf(tail, sizeof tail, "%s%s)",
                       shared_read_args(n->items.items[0]->rtype),
                       setdefault ? ", velo__err" : "");
        cx_push(cg, seq,
                shared_call_text(cg,
                                 setdefault ? "velo_cgshared_setdefault("
                                            : "velo_cgshared_get_or(",
                                 items, 3, tail));
        cx_push(cg, seq, lower_slot_read_close(cg, n));
        return cg_seq_finish(cg, pre, seq);
    }
    size_t count = n->items.count;
    if (count > sizeof items / sizeof items[0]) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a shared-collection call with too many arguments");
        return cx_text(cg, "");
    }
    bool keyed = call_is(n, VELO_AST_CALL_BUILTIN_SHARED_ADD) ||
                 call_is(n, VELO_AST_CALL_BUILTIN_SHARED_REMOVE);
    if (!shared_seq_args(cg, mod, n, items, count, keyed, CT_OTHER, &pre)) {
        return cx_text(cg, "");
    }
    const char *head = "velo_cgshared_len(";
    const char *tail = ")";
    char of_tail[64];
    if (call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_OF) &&
        shared_is_list(n->rtype)) {
        head = "velo_cgshared_list_of(velo__chans, ";
        (void)snprintf(of_tail, sizeof of_tail, ", %s, velo__err)",
                       shared_values_name(n->rtype));
        tail = of_tail;
    } else if (call_is_shared_ctor(n, VELO_AST_CALL_BUILTIN_SHARED_OF)) {
        head = ctype_of(n->items.items[0]) == CT_DICT_SI
                   ? "velo_cgshared_of_si(velo__chans, "
                   : "velo_cgshared_of_ii(velo__chans, ";
        (void)snprintf(of_tail, sizeof of_tail, ", %s, velo__err)",
                       shared_values_name(n->rtype));
        tail = of_tail;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_COPY)) {
        head = shared_copy_fn(n);
        const struct velo_lang_type *t =
            tsubst_resolve(n->items.items[0]->rtype);
        if (t != NULL && t->kind == VELO_LT_SHARED_SET) {
            (void)snprintf(of_tail, sizeof of_tail,
                           ", %s, velo__arena, velo__err)",
                           ctype_of(n) == CT_SET_STR ? "true" : "false");
        } else {
            (void)snprintf(of_tail, sizeof of_tail,
                           ", %s, velo__arena, velo__err)",
                           shared_values_name(t));
        }
        tail = of_tail;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_ADD)) {
        head = "velo_cgshared_store(";
        tail = ", 0, velo__err)";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_REMOVE)) {
        head = "velo_cgshared_remove(";
        tail = ", VELO_LANG_FAULT_SET_REMOVE_MISSING, velo__err)";
    }
    return cg_seq_finish(cg, pre,
                         shared_call_text(cg, head, items, count, tail));
}

cx_node_t *
lower_shared_list_has(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *xs = velo_lang_shared_list_in_handle(n);
    if (xs == NULL) {
        return NULL;
    }
    /* The VM compiler's order: the handle, then the needle. */
    cg_seq_item_t items[2];
    items[0] = cg_seq_plain(cg, mod, xs);
    items[1] = (cg_seq_item_t){
        n->a, lower_slot_store(cg, mod, shared_elem_ctype(xs->rtype), n->a),
        CT_INT, NULL, NULL};
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, items, 2, &pre)) {
        return cx_text(cg, "");
    }
    char tail[24];
    (void)snprintf(
        tail, sizeof tail, ", %d)",
        velo_lang_shared_needle_of(tsubst_resolve(xs->rtype)->elem->kind));
    return cg_seq_finish(
        cg, pre,
        shared_call_text(cg, "velo_cgshared_list_has(", items, 2, tail));
}

cx_node_t *
lower_shared_list_slice(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *xs = velo_lang_shared_list_slice_handle(n);
    if (xs == NULL) {
        return NULL;
    }
    /* The VM compiler's order: the handle, the start, the stop. */
    cg_seq_item_t items[3];
    size_t count = 0;
    items[count++] = cg_seq_plain(cg, mod, xs);
    if (n->b != NULL) {
        items[count++] = cg_seq_plain(cg, mod, n->b);
    }
    if (n->c != NULL) {
        items[count++] = cg_seq_plain(cg, mod, n->c);
    }
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, items, count, &pre)) {
        return cx_text(cg, "");
    }
    size_t at = 1;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cgshared_list_slice("));
    cx_push(cg, seq, items[0].value);
    cx_push(cg, seq, cx_text(cg, n->b != NULL ? ", true, " : ", false, "));
    if (n->b != NULL) {
        cx_push(cg, seq, items[at++].value);
    } else {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq, cx_text(cg, n->c != NULL ? ", true, " : ", false, "));
    if (n->c != NULL) {
        cx_push(cg, seq, items[at++].value);
    } else {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq,
            cx_textf(cg, ", %s, velo__arena, velo__err)",
                     shared_values_name(xs->rtype)));
    return cg_seq_finish(cg, pre, seq);
}

cx_node_t *
lower_shared_index(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   cx_node_t *base, cx_node_t *key)
{
    cx_node_t *get = cx_seq(cg);
    bool list = shared_is_list(n->a->rtype);
    cx_push(
        cg, get,
        cx_text(cg, list ? "velo_cgshared_list_get(" : "velo_cgshared_get("));
    cx_push(cg, get, base);
    cx_push(cg, get, cx_text(cg, ", "));
    cx_push(cg, get, list ? key : lower_shared_key(cg, n->b, key));
    cx_push(cg, get,
            cx_textf(cg, "%s, velo__err)", shared_read_args(n->a->rtype)));
    return lower_fallible_slot_read(cg, mod, n, get);
}

bool
cg_shared_stmt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *ix = n->a;
    if (shared_is_list(ix->a->rtype) && n->kind == VELO_AST_DEL) {
        return CG_CHECKER_BELT(n, "the checker refuses del on a shared List "
                                  "element");
    }
    return native_expr_ok(cg, mod, ix->a) && native_expr_ok(cg, mod, ix->b) &&
           (n->kind == VELO_AST_DEL || native_expr_ok(cg, mod, n->b));
}

cx_node_t *
lower_shared_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *ix = n->a;
    bool is_del = n->kind == VELO_AST_DEL;
    cg_ctype_t vct = ctype_of(ix);
    cg_seq_item_t items[3] = {cg_seq_plain(cg, mod, ix->a),
                              shared_key_item(cg, mod, ix->b)};
    if (!is_del) {
        items[2] = (cg_seq_item_t){n->b, lower_slot_store(cg, mod, vct, n->b),
                                   CT_INT, NULL, NULL};
    }
    cx_node_t *pre = NULL;
    cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
    bool grouped = cg_seq_group(cg, n, items, is_del ? 2 : 3, &pre);
    bool guarded = cg_seq_guard_end(cg, guard);
    if (!grouped) {
        return cx_text(cg, "");
    }
    cx_node_t *call;
    bool list = shared_is_list(ix->a->rtype);
    if (list && !velo_token_is_augassign(n->op)) {
        /* `xs[i] = v`: the checker admits no del on a List. */
        call = shared_call_text(cg, "velo_cgshared_list_set(", items, 3,
                                ", velo__err)");
    } else if (is_del) {
        call = shared_call_text(cg, "velo_cgshared_remove(", items, 2,
                                ", VELO_LANG_FAULT_KEY_NOT_FOUND, velo__err)");
    } else if (velo_token_is_augassign(n->op)) {
        cx_node_t *head = cx_seq(cg);
        cx_push(cg, head,
                cx_text(cg, list ? "velo_cgshared_list_update("
                                 : "velo_cgshared_update("));
        cx_push(cg, head, items[0].value);
        cx_push(cg, head, cx_text(cg, ", "));
        cx_push(cg, head, items[1].value);
        cx_push(cg, head,
                cx_textf(cg, ", (velo_lang_shared_op_t)%d, %s, ",
                         (int)velo_lang_shared_op_of(n->op),
                         vct == CT_FLOAT ? "true" : "false"));
        cx_push(cg, head, items[2].value);
        cx_push(cg, head, cx_text(cg, ", velo__err)"));
        call = head;
    } else {
        call = shared_call_text(cg, "velo_cgshared_store(", items, 3,
                                ", velo__err)");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cg_seq_finish_guarded(cg, pre, call, guarded));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    return seq;
}

/* `with d.transaction():`, its fall-through the exit plan's one TXN_COMMIT
 * (compiler_shared.c's cc_shared_txn, the VM's twin):
 *   do {
 *       velo_cgshared_txn_begin(<d>, velo__err);
 *       <body>
 *   } while (!velo_cgshared_txn_end(velo__err));   // the RERUN edge
 * The body may not leave by break / continue (§4.2 rule 5), so the C loop
 * captures none. While the body lowers, the TRANSACTION is armed on the
 * defer stack, so a fault's cleanup runs its ABORT before anything armed
 * outside (lower_one_defer); a body that skipped on a latched fault (a defer
 * body's model) reaches txn_end, which aborts. A re-run evaluates <d> again:
 * a name or a field chain the body cannot rebind (rule 2). */
cx_node_t *
lower_shared_txn(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_lang_exit_t *x = cg_plan_exit(cg, n);
    if (x == NULL) {
        return seq;
    }
    uint32_t nobs = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &nobs);
    if (nobs != 1 || obs[0].kind != VELO_LANG_EXIT_OB_TXN_COMMIT) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a transaction fall-through the exit plan does not "
                "shape as one commit");
        return seq;
    }
    if (cg->n_eu_defers >=
        (int)(sizeof cg->eu_defers / sizeof cg->eu_defers[0])) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "too many defer blocks in one task");
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "do {\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_cgshared_txn_begin("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, ", velo__err);\n"));
    int mark = cg->n_eu_defers;
    cg->eu_defers[mark] = n;
    cg->eu_defer_err[mark] = true; /* never a normal exit's */
    cg->n_eu_defers++;
    cx_push(cg, seq, lower_block_stmts_scoped(cg, mod, n->b));
    cg->n_eu_defers = mark;
    cg->indent--;
    /* S0 recorder: a fall-through's obligation keys on its body. */
    const velo_ast_node_t *rec = cg_exit_rec_enter(cg, n->b);
    VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                            VELO_LANG_EXIT_OB_TXN_COMMIT, n, 0);
    cg->exit_rec_key = rec;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "} while (!velo_cgshared_txn_end(velo__err));\n"));
    return seq;
}
