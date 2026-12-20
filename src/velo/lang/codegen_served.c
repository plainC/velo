/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_served.c
 * @brief The C backend's served Dict: the gate, the construction and THE
 *        SERVED PARK (velo/lang/cgserved.h over velo/lang/served.h, the
 *        library the VM's SERVED_* opcodes call too).
 *
 * Every op is a call node the checker made (typecheck_served.c) and ONE park
 * position, lowered only at a statement's root (stmt_served_call: a bare op,
 * `x = op`, `x: T = op`); the park hoist makes every other op such a root,
 * and native_expr_ok declines one it could not. At the state's label a
 * fresh op evaluates its operands in the VM compiler's order (the handle,
 * the key, the value) and posts the request into the task's slot velo__sv,
 * then the task parks on the request's future until the owner answers; the
 * statement then lowers with the op read as velo_cgserved_take (which clears
 * the slot). A resume re-enters at the label with the request posted. The
 * Domain deadline does not bound the wait: the owner answers every request,
 * a stopped owner by failing it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h" /* cx_indent */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/served.h"
#include "velo/lang/shared_lower.h"

/* A construction: `served Dict[K, V]()` / `(d)` (a TYPE callee) or the
 * pinned `served()` a `{}` became. */
static bool
call_is_served_ctor(const velo_ast_node_t *n, velo_ast_call_kind_t kind)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           (n->a->kind == VELO_AST_TYPE || n->a->kind == VELO_AST_IDENT) &&
           n->aux == (int32_t)kind;
}

/* The served Dict type of @p t's handle, resolved. */
static const struct velo_lang_type *
served_type(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return r != NULL && r->kind == VELO_LT_SERVED_DICT ? r : NULL;
}

/* How the served Dict of type @p t holds its keys and values. */
static velo_lang_shared_keys_t
served_keys(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = served_type(t);
    const struct velo_lang_type *k = r != NULL ? tsubst_resolve(r->key) : NULL;
    return velo_lang_shared_keys_of(k != NULL ? k->kind : VELO_LT_INT);
}

static velo_lang_shared_values_t
served_values(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = served_type(t);
    const struct velo_lang_type *v = r != NULL ? tsubst_resolve(r->elem) : NULL;
    return velo_lang_shared_values_of(v != NULL ? v->kind : VELO_LT_INT);
}

/* The slot ctype of the served Dict @p t's values. */
static cg_ctype_t
served_value_ctype(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = served_type(t);
    return r != NULL ? ctype_of_type(tsubst_resolve(r->elem)) : CT_OTHER;
}

static const char *
served_keys_name(const struct velo_lang_type *t)
{
    return served_keys(t) == VELO_LANG_SHARED_KEYS_STR
               ? "VELO_LANG_SHARED_KEYS_STR"
               : "VELO_LANG_SHARED_KEYS_WORD";
}

static const char *
served_values_name(const struct velo_lang_type *t)
{
    return served_values(t) == VELO_LANG_SHARED_VALUES_STR
               ? "VELO_LANG_SHARED_VALUES_STR"
               : "VELO_LANG_SHARED_VALUES_WORD";
}

/* A value the slot store packs: a scalar word or a str / bytes. */
static bool
served_word_ok(cg_ctype_t ct)
{
    return ct == CT_INT || ct == CT_FLOAT || ct == CT_BOOL || ct == CT_ENUM ||
           ct == CT_STRING;
}

bool
cg_served_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                  bool *handled)
{
    *handled = node_is_served_op(n) ||
               call_is_served_ctor(n, VELO_AST_CALL_BUILTIN_SERVED_NEW) ||
               call_is_served_ctor(n, VELO_AST_CALL_BUILTIN_SERVED_OF);
    if (!*handled) {
        return false;
    }
    if (node_is_served_op(n)) {
        return CG_DECLINE(n, "a served Dict op parks; it lowers only as a "
                             "statement, bare or bound (`x = d[k]`)");
    }
    if (call_is_served_ctor(n, VELO_AST_CALL_BUILTIN_SERVED_OF)) {
        cg_ctype_t sct =
            n->items.count == 1 ? ctype_of(n->items.items[0]) : CT_OTHER;
        if (sct != CT_DICT_II && sct != CT_DICT_SI) {
            return CG_DECLINE(n, "a served Dict copied from this Dict does "
                                 "not lower natively");
        }
        return native_expr_ok(cg, mod, n->items.items[0]);
    }
    return true;
}

bool
cg_served_park_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    const velo_ast_node_t *call = stmt_served_call(st);
    if (call == NULL) {
        return CG_DECLINE(st, "a served Dict op here does not lower natively "
                              "(bind it to a name first: `x = d[k]`)");
    }
    velo_lang_served_op_t op = velo_lang_served_op_of(call->aux);
    int nops = velo_lang_served_operands(op);
    if (call->items.count !=
        (size_t)nops + (op == VELO_LANG_SERVED_UPDATE ? 1U : 0U)) {
        return CG_DECLINE(st, "a served Dict op of this shape does not lower "
                              "natively");
    }
    const velo_ast_node_t *h = call->items.items[0];
    cg_ctype_t vct = served_value_ctype(h->rtype);
    if (served_type(h->rtype) == NULL || !served_word_ok(vct)) {
        return CG_DECLINE(st, "a served Dict of this value type does not "
                              "lower natively");
    }
    if (nops >= 2 && !served_word_ok(ctype_of(call->items.items[1]))) {
        return CG_DECLINE(st, "a served Dict key of this type does not lower "
                              "natively");
    }
    if (st->kind != VELO_AST_EXPR_STMT && !ct_is_native(ctype_of(call))) {
        return CG_DECLINE(st, "a served Dict answer of this type does not "
                              "lower natively");
    }
    for (int i = 0; i < nops; i++) {
        if (!native_expr_ok(cg, mod, call->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* The construction, or (as the statement's op after its park,
 * cg->served_finish) the answer read: velo_cgserved_take. NULL when @p n is
 * neither. */
cx_node_t *
lower_call_served(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is_served_ctor(n, VELO_AST_CALL_BUILTIN_SERVED_NEW)) {
        return cx_textf(cg, "velo_cgserved_new(velo__chans, %s, %s, velo__err)",
                        served_keys_name(n->rtype),
                        served_values_name(n->rtype));
    }
    if (call_is_served_ctor(n, VELO_AST_CALL_BUILTIN_SERVED_OF)) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_text(cg, ctype_of(n->items.items[0]) == CT_DICT_SI
                                ? "velo_cgserved_of_si(velo__chans, "
                                : "velo_cgserved_of_ii(velo__chans, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq,
                cx_textf(cg, ", %s, velo__err)", served_values_name(n->rtype)));
        return seq;
    }
    if (!node_is_served_op(n)) {
        return NULL;
    }
    if (n != cg->served_finish) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a served Dict op lowered off its park");
        return cx_text(cg, "0");
    }
    velo_lang_served_op_t op = velo_lang_served_op_of(n->aux);
    bool reads_value =
        op == VELO_LANG_SERVED_GET || op == VELO_LANG_SERVED_GET_OR;
    const char *values =
        reads_value && served_values(n->items.items[0]->rtype) ==
                           VELO_LANG_SHARED_VALUES_STR
            ? "VELO_LANG_SHARED_VALUES_STR, velo__arena"
            : "VELO_LANG_SHARED_VALUES_WORD, NULL";
    cx_node_t *seq = cx_seq(cg);
    if (op == VELO_LANG_SERVED_HAS) {
        cx_push(cg, seq, cx_text(cg, "(bool)("));
    } else if (reads_value) {
        cx_push(cg, seq, lower_slot_read_open(cg, mod, n));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_cgserved_take(&velo__t->velo__sv, %s, "
                     "velo__err)",
                     values));
    if (op == VELO_LANG_SERVED_HAS) {
        cx_push(cg, seq, cx_text(cg, " != 0)"));
    } else if (reads_value) {
        cx_push(cg, seq, lower_slot_read_close(cg, n));
    }
    return seq;
}

/* The post of @p call's request into the task's slot: its operands in the
 * VM compiler's order, each packed as a slot word. */
static cx_node_t *
served_post(cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    velo_lang_served_op_t op = velo_lang_served_op_of(call->aux);
    int nops = velo_lang_served_operands(op);
    const velo_ast_node_t *h = call->items.items[0];
    cg_ctype_t vct = served_value_ctype(h->rtype);
    cg_seq_item_t items[3];
    items[0] = cg_seq_plain(cg, mod, h);
    if (nops >= 2) {
        const velo_ast_node_t *k = call->items.items[1];
        items[1] = (cg_seq_item_t){
            k, lower_shared_key(cg, k, lower_native_expr(cg, mod, k)), CT_INT,
            NULL, NULL};
    }
    if (nops == 3) {
        const velo_ast_node_t *v = call->items.items[2];
        items[2] = (cg_seq_item_t){v, lower_slot_store(cg, mod, vct, v), CT_INT,
                                   NULL, NULL};
    }
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, call, items, (size_t)nops, &pre)) {
        return cx_text(cg, "NULL");
    }
    static const char *const k_ops[] = {
        [VELO_LANG_SERVED_GET] = "VELO_LANG_SERVED_GET",
        [VELO_LANG_SERVED_GET_OR] = "VELO_LANG_SERVED_GET_OR",
        [VELO_LANG_SERVED_HAS] = "VELO_LANG_SERVED_HAS",
        [VELO_LANG_SERVED_LEN] = "VELO_LANG_SERVED_LEN",
        [VELO_LANG_SERVED_SET] = "VELO_LANG_SERVED_SET",
        [VELO_LANG_SERVED_DEL] = "VELO_LANG_SERVED_DEL",
        [VELO_LANG_SERVED_UPDATE] = "VELO_LANG_SERVED_UPDATE",
    };
    int aug =
        op == VELO_LANG_SERVED_UPDATE
            ? (int)velo_lang_shared_op_of(velo_lang_served_update_token(call))
            : VELO_LANG_SHARED_OP_ADD;
    cx_node_t *post = cx_seq(cg);
    cx_push(cg, post, cx_text(cg, "velo_cgserved_post("));
    cx_push(cg, post, items[0].value);
    cx_push(cg, post,
            cx_textf(cg, ", %s, (velo_lang_shared_op_t)%d, %s, ", k_ops[op],
                     aug, vct == CT_FLOAT ? "true" : "false"));
    cx_push(cg, post, nops >= 2 ? items[1].value : cx_text(cg, "0"));
    cx_push(cg, post, cx_text(cg, ", "));
    cx_push(cg, post, nops == 3 ? items[2].value : cx_text(cg, "0"));
    cx_push(cg, post, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, pre, post);
}

void
emit_async_served_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task, const velo_ast_node_t *st,
                       const local_set_t *all, int *state)
{
    const velo_ast_node_t *call = stmt_served_call(st);
    emit_fault_bail_if_latched(cg, fn, task);
    cg_resume_state(cg, state, call, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, call, -1);
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__sv == NULL) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__sv = "));
    cx_push(cg, fn, served_post(cg, mod, call));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* An operand's fault, or the post's OOM: nothing was posted. */
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (!velo_future_is_ready(velo__t->velo__sv)) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    return velo_future_await(velo__self, "
                        "velo__t->velo__sv);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->served_finish = call;
    cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    cg->served_finish = NULL;
    emit_fault_bail_if_latched(cg, fn, task);
}
