/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_shared.c
 * @brief The VM compiler's shared-collection lowering: each operation is one
 *        SHARED_* opcode (vm_ops_shared.inc), a thin call into
 *        velo/lang/shared_coll.h.
 *
 * Operands are evaluated in the Dict forms' order (the handle, then the key,
 * then the value), and an augmented assignment evaluates its right-hand side
 * BEFORE the one atomic update, so a missing key faults after it.
 */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cgkeyed_bulk.h" /* velo_cgkeyed_bulk_op */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/exit_plan.h"
#include "velo/lang/set_bulk.h"
#include "velo/lang/shared_lower.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* How the collection of recorded type @p t holds its keys. */
static velo_lang_shared_keys_t
shared_keys(const velo_lang_type_t *t)
{
    const velo_lang_type_t *k = NULL;
    if (t != NULL) {
        k = t->kind == VELO_LT_SHARED_SET ? t->elem : t->key;
    }
    return velo_lang_shared_keys_of(k != NULL ? k->kind : VELO_LT_INT);
}

/* The value (a Dict's) or element (a List's) kind of the collection of
 * recorded type @p t; INT for a Set. */
static velo_lang_type_kind_t
shared_elem_kind(const velo_lang_type_t *t)
{
    const velo_lang_type_t *v = t != NULL && (t->kind == VELO_LT_SHARED_DICT ||
                                              t->kind == VELO_LT_SHARED_LIST ||
                                              t->kind == VELO_LT_SERVED_DICT)
                                    ? t->elem
                                    : NULL;
    return v != NULL ? v->kind : VELO_LT_INT;
}

/* How the collection of recorded type @p t holds its values. */
static velo_lang_shared_values_t
shared_values(const velo_lang_type_t *t)
{
    return velo_lang_shared_values_of(shared_elem_kind(t));
}

/* SHARED_BULK's arg for an extend of the shared List of type @p list_t: the
 * source's elements read as the List's element kind. */
static int32_t
shared_list_extend_arg(const velo_lang_type_t *list_t)
{
    return VELO_SHARED_BULK_ARG(
        VELO_SHARED_BULK_EXTEND, VELO_SHARED_BULK_SRC_LIST, VELO_LT_INT,
        list_t->elem != NULL ? list_t->elem->kind : VELO_LT_INT);
}

/* SHARED_BULK's arg for the call @p node (`update(s, t)`, `extend(xs, ys)`,
 * ...): its op, its plain source's shape, and the kinds the source's entries
 * are read as. */
static int32_t
shared_bulk_arg(const velo_ast_node_t *node)
{
    const velo_lang_type_t *t = node->items.items[0]->rtype;
    const velo_lang_type_t *src = node->items.items[1]->rtype;
    if (t != NULL && t->kind == VELO_LT_SHARED_LIST) {
        return shared_list_extend_arg(t);
    }
    bool is_set = t != NULL && t->kind == VELO_LT_SHARED_SET;
    const velo_lang_type_t *k = t == NULL ? NULL : is_set ? t->elem : t->key;
    const velo_lang_type_t *v = t != NULL && !is_set ? t->elem : NULL;
    int set_op = VELO_CGKEYED_BULK_UNION;
    (void)velo_lang_set_bulk_of(node->a->text, node->a->text_len, &set_op);
    int op = set_op == VELO_CGKEYED_BULK_DIFF ? VELO_SHARED_BULK_REMOVE
             : set_op == VELO_CGKEYED_BULK_INTERSECT
                 ? VELO_SHARED_BULK_INTERSECT
                 : VELO_SHARED_BULK_STORE;
    int shape = VELO_SHARED_BULK_SRC_LIST;
    if (src != NULL && src->kind == VELO_LT_SET) {
        shape = VELO_SHARED_BULK_SRC_SET;
    } else if (src != NULL && src->kind == VELO_LT_DICT) {
        shape = VELO_SHARED_BULK_SRC_DICT;
    } else if (!is_set) {
        shape = VELO_SHARED_BULK_SRC_PAIRS;
    }
    return VELO_SHARED_BULK_ARG(op, shape, k != NULL ? k->kind : VELO_LT_INT,
                                v != NULL ? v->kind : VELO_LT_INT);
}

/* One op on a served Dict (velo_ast_call_kind_is_served_op): the handle,
 * the key and the value pushed in that order, then ONE park site whose
 * opcode pushes the answer as the call's kind. */
static void
served_op(compiler_t *co, const velo_ast_node_t *node)
{
    const velo_ast_node_t *const *it =
        (const velo_ast_node_t *const *)node->items.items;
    velo_lang_served_op_t op = velo_lang_served_op_of(node->aux);
    const velo_lang_type_t *t = it[0]->rtype;
    velo_vm_kind_t vk =
        (velo_vm_kind_t)(t != NULL && t->elem != NULL ? t->elem->kind
                                                      : VELO_LT_INT);
    int nops = velo_lang_served_operands(op);
    for (int i = 0; i < nops && !co->failed; i++) {
        compile_expr(co, it[i]);
        if (i == 2) {
            emit_widen_to(co, pushed_value_kind(it[2]), vk);
        }
    }
    if (co->failed) {
        return;
    }
    bool is_float = vk == (velo_vm_kind_t)VELO_LT_FLOAT;
    velo_lang_shared_op_t aug =
        op == VELO_LANG_SERVED_UPDATE
            ? velo_lang_shared_op_of(velo_lang_served_update_token(node))
            : VELO_LANG_SHARED_OP_ADD;
    (void)emit_park(co, VELO_OP_SERVED,
                    VELO_SERVED_ARG(op, aug, is_float, node_slot_kind(node)),
                    node, -1);
}

bool
cc_shared_call(compiler_t *co, const velo_ast_node_t *node)
{
    const velo_ast_node_t *const *it =
        (const velo_ast_node_t *const *)node->items.items;
    if (!velo_ast_call_kind_applies(node)) {
        return false;
    }
    if (velo_ast_call_kind_is_served_op(node->aux)) {
        served_op(co, node);
        return true;
    }
    switch (node->aux) {
    case VELO_AST_CALL_BUILTIN_SERVED_NEW:
        emit(co, VELO_OP_SERVED_NEW,
             VELO_SHARED_NEW_ARG(false, shared_keys(node->rtype),
                                 shared_values(node->rtype)));
        return true;
    case VELO_AST_CALL_BUILTIN_SERVED_OF:
        compile_expr(co, it[0]);
        emit(co, VELO_OP_SERVED_OF,
             VELO_SHARED_NEW_ARG(false, shared_keys(node->rtype),
                                 shared_values(node->rtype)));
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_NEW:
        if (node_type_kind(node) == VELO_LT_SHARED_LIST) {
            emit(co, VELO_OP_SHARED_LIST_NEW,
                 (int32_t)shared_values(node->rtype));
            return true;
        }
        emit(co, VELO_OP_SHARED_NEW,
             VELO_SHARED_NEW_ARG(node_type_kind(node) == VELO_LT_SHARED_SET,
                                 shared_keys(node->rtype),
                                 shared_values(node->rtype)));
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_OF:
        if (node_type_kind(node) == VELO_LT_SHARED_LIST) {
            /* A new List extended by the source: one commit. */
            emit(co, VELO_OP_SHARED_LIST_NEW,
                 (int32_t)shared_values(node->rtype));
            emit(co, VELO_OP_DUP, 0);
            compile_expr(co, it[0]);
            emit(co, VELO_OP_SHARED_BULK, shared_list_extend_arg(node->rtype));
            return true;
        }
        compile_expr(co, it[0]);
        emit(co, VELO_OP_SHARED_OF,
             VELO_SHARED_NEW_ARG(false, shared_keys(node->rtype),
                                 shared_values(node->rtype)));
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_GET: {
        compile_expr(co, it[0]);
        compile_expr(co, it[1]);
        compile_expr(co, it[2]);
        velo_vm_kind_t vk = node_slot_kind(node);
        emit_widen_to(co, pushed_value_kind(it[2]), vk);
        emit_rk(co, VELO_OP_SHARED_GET_OR, (int32_t)vk, vk);
        return true;
    }
    case VELO_AST_CALL_BUILTIN_SHARED_SETDEFAULT: {
        compile_expr(co, it[0]);
        compile_expr(co, it[1]);
        compile_expr(co, it[2]);
        velo_vm_kind_t vk = node_slot_kind(node);
        emit_widen_to(co, pushed_value_kind(it[2]), vk);
        emit_rk(co, VELO_OP_SHARED_SETDEFAULT, (int32_t)vk, vk);
        return true;
    }
    case VELO_AST_CALL_BUILTIN_SHARED_ADD:
    case VELO_AST_CALL_BUILTIN_SHARED_REMOVE:
        compile_expr(co, it[0]);
        compile_expr(co, it[1]);
        if (node->aux == VELO_AST_CALL_BUILTIN_SHARED_ADD) {
            emit(co, VELO_OP_SHARED_ADD, 0);
        } else {
            emit(co, VELO_OP_SHARED_REMOVE, 1);
        }
        emit(co, VELO_OP_CONST, add_const_none(co));
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_LEN:
        compile_expr(co, it[0]);
        emit(co, VELO_OP_SHARED_LEN, 0);
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_APPEND:
        compile_expr(co, it[0]);
        compile_expr(co, it[1]);
        emit_widen_to(co, pushed_value_kind(it[1]),
                      (velo_vm_kind_t)shared_elem_kind(it[0]->rtype));
        emit(co, VELO_OP_SHARED_LIST_APPEND, 0);
        emit(co, VELO_OP_CONST, add_const_none(co));
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_POP: {
        compile_expr(co, it[0]);
        velo_vm_kind_t vk = node_slot_kind(node);
        emit_rk(co, VELO_OP_SHARED_LIST_POP, (int32_t)vk, vk);
        return true;
    }
    case VELO_AST_CALL_BUILTIN_SHARED_BULK:
        compile_expr(co, it[0]);
        compile_expr(co, it[1]);
        emit(co, VELO_OP_SHARED_BULK, shared_bulk_arg(node));
        emit(co, VELO_OP_CONST, add_const_none(co));
        return true;
    case VELO_AST_CALL_BUILTIN_SHARED_COPY: {
        const velo_lang_type_t *t = it[0]->rtype;
        if (t != NULL && t->kind == VELO_LT_SHARED_LIST) {
            if (t->elem == NULL) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "internal: a shared List copy without an element "
                        "type");
                return true;
            }
            compile_expr(co, it[0]);
            emit(co, VELO_OP_SHARED_COPY,
                 VELO_SHARED_COPY_LIST_ARG(t->elem->kind));
            return true;
        }
        bool is_set = t != NULL && t->kind == VELO_LT_SHARED_SET;
        const velo_lang_type_t *k = t == NULL ? NULL
                                    : is_set  ? t->elem
                                              : t->key;
        const velo_lang_type_t *v = t != NULL && !is_set ? t->elem : NULL;
        compile_expr(co, it[0]);
        emit(co, VELO_OP_SHARED_COPY,
             VELO_SHARED_COPY_ARG(is_set, k != NULL ? k->kind : VELO_LT_INT,
                                  v != NULL ? v->kind : VELO_LT_INT));
        return true;
    }
    default:
        return false;
    }
}

void
cc_shared_assign(compiler_t *co, const velo_ast_node_t *stmt)
{
    const velo_ast_node_t *ix = stmt->a;
    compile_expr(co, ix->a); /* the handle */
    compile_expr(co, ix->b); /* the key */
    compile_expr(co, stmt->b);
    velo_lang_type_kind_t vk = node_type_kind(ix);
    emit_widen_to(co, pushed_value_kind(stmt->b), (velo_vm_kind_t)vk);
    if (co->failed) {
        return;
    }
    bool list = node_type_kind(ix->a) == VELO_LT_SHARED_LIST;
    if (velo_token_is_augassign(stmt->op)) {
        emit(co, VELO_OP_SHARED_UPDATE,
             VELO_SHARED_UPDATE_ARG(velo_lang_shared_op_of(stmt->op),
                                    vk == VELO_LT_FLOAT, list));
        return;
    }
    if (list) {
        emit(co, VELO_OP_SHARED_LIST_SET, 0);
        return;
    }
    emit(co, VELO_OP_SHARED_STORE, 0);
}

void
cc_shared_del(compiler_t *co, const velo_ast_node_t *stmt)
{
    compile_expr(co, stmt->a->a); /* the handle */
    compile_expr(co, stmt->a->b); /* the key */
    if (!co->failed) {
        emit(co, VELO_OP_SHARED_REMOVE, 0);
    }
}

/* `with d.transaction():`, its fall-through the exit plan's one TXN_COMMIT:
 *   top: <d>; TXN_BEGIN
 *        <body>                  ; a fault / `!` / `fail` runs TXN_ABORT
 *        TXN_COMMIT; JUMP_IF_FALSE_BOOL top   ; the RERUN edge
 * A re-run evaluates <d> again: a name or a field chain the body cannot
 * rebind (§4.2 rule 2), so the same collection. */
void
cc_shared_txn(compiler_t *co, const velo_ast_node_t *node)
{
    int top = (int)co->chunk->count;
    compile_expr(co, node->a);
    emit(co, VELO_OP_TXN_BEGIN, 0);
    /* Inside a defer body the head in force is FORCED to what the defer
     * still owes (emit_one_defer), which knows nothing of this block: a
     * fault in the body heads at the block's own TXN_ABORT, whose chain then
     * goes on to the obligations armed before the defer. */
    int32_t saved_fault = co->fault_cur;
    if (co->cplan != NULL && co->fault_forced) {
        int32_t ob = velo_lang_cancel_plan_ob_of(co->cplan, node);
        if (ob >= 0) {
            co->fault_cur = ob;
            fault_note(co, ob);
        }
    }
    compile_block(co, node->b);
    if (co->fault_cur != saved_fault) {
        co->fault_cur = saved_fault;
        fault_note(co, saved_fault);
    }
    const velo_lang_exit_t *x = plan_exit(co, node);
    if (co->failed) {
        return;
    }
    if (x->count != 1 ||
        co->xplan->obs[x->first].kind != VELO_LANG_EXIT_OB_TXN_COMMIT) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a transaction fall-through the exit plan does not "
                "shape as one commit");
        return;
    }
    /* S0 recorder: a fall-through's non-join obligations key on its body. */
    const velo_ast_node_t *rec = exit_rec_enter(co, node->b);
    VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                            VELO_LANG_EXIT_OB_TXN_COMMIT, node, 0);
    emit(co, VELO_OP_TXN_COMMIT, 0);
    emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, top);
    co->exit_rec_key = rec;
}
