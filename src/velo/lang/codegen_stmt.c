/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_stmt.c
 * @brief C-statement lowering: blocks, scope rewinds, loops and comprehensions.
 *
 * The statement half the dispatcher in codegen_stmt_lower.c reaches: block
 * lowering as one defer scope, the sync loop label chain (struct
 * sync_loop_ctx, codegen_stmt_internal.h) and the loop-iteration /
 * generator-instance scope rewinds, the `for` loop opener/closer and
 * lower_native_for, and comprehensions.
 *
 * The "C-statement lowering" concern is split by area into this file,
 * codegen_stmt_match.c (`match` lowering per pattern shape),
 * codegen_stmt_exit.c (the exit edges: error bails, defer bodies, exit
 * plans, return / fail values, the `!`-propagation preambles),
 * codegen_stmt_lower.c (lower_native_stmt), codegen_stmt_expr.c (its
 * EXPR_STMT family), codegen_stmt_fuse.c (elementwise fusion),
 * codegen_task.c (per-task function emission), codegen_struct.c (enum / struct
 * / protocol-dispatch declaration emission, with codegen_struct_keyed.c,
 * codegen_struct_closure.c and codegen_struct_proto.c), codegen_export.c (the
 * `--emit-lib` surface, with codegen_export_convert.c and
 * codegen_export_wrap.c), codegen_module.c (the `--emit-module` surface) and
 * codegen_program.c (program assembly and the public entry points). What one of
 * them calls from another is declared in codegen_stmt_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cgcarry.h" /* VELO_CGSTR_CARRY_MAX */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h"    /* the mints-nothing allow-list */
#include "velo/lang/exit_plan.h" /* the sync exit edge */
#include "velo/lang/gen_plan.h"  /* the S1 recorder */
#include "velo/lang/gen_trace.h" /* --trace-gen's mint mode */
#include "velo/lang/mangle.h"    /* the joint every minted name is built on */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* ==================== C-statement lowering ==================
 *
 * Statements lower to the same cx tree as expressions. Two things are new at
 * this layer: INDENTATION is captured at build time (cx_indent bakes the
 * current level into a text node, so the writer needs no indent state), and
 * the COMMENT delegates — the only statement delegates that reach
 * emit_indent at write time — restore cg->indent to its build-time value
 * (ct) first, since once a compound statement is tree-built, cg->indent at
 * write time differs from the level its children were built at.
 *
 * cg->match_seq (the one order-sensitive counter) is allocated at BUILD
 * time; build order equals serialize order, so velo__matchN numbering matches
 * serialize order.
 */

/* Indentation at the current BUILD-time level (4 spaces per level, matching
 * emit_indent). */
cx_node_t *
cx_indent(cg_t *cg)
{
    return cx_textf(cg, "%*s", cg->indent * 4, "");
}

/* CX_DELEGATE trampolines for statement-level streaming helpers. Each
 * restores the build-time indent (ct) — see the section comment. */
void
cx_emit_lead_comment(cg_t *cg, const cx_node_t *self)
{
    int saved = cg->indent;
    cg->indent = self->ct;
    emit_source_comment(cg, self->ast->lead_comment,
                        self->ast->lead_comment_len);
    cg->indent = saved;
}

void
cx_emit_trail_comment(cg_t *cg, const cx_node_t *self)
{
    int saved = cg->indent;
    cg->indent = self->ct;
    emit_source_comment(cg, self->ast->trail_comment,
                        self->ast->trail_comment_len);
    cg->indent = saved;
}

/* Lower @p block's statements as ONE DEFER SCOPE, brace-free (the VM's
 * compile_block mirror): mark, statements, the block's own defers at its
 * fall-through (LIFO, non-error), pop. EVERY statement-list lowering must
 * come through here — a site iterating items[] raw diverges from the VM (for /
 * match-arm / select-arm / coop bodies): the every-block-context trap on the
 * codegen side. */
cx_node_t *
lower_block_stmts_scoped(cg_t *cg, uint16_t mod, const velo_ast_node_t *block)
{
    cx_node_t *seq = cx_seq(cg);
    int mark = cg->n_eu_defers;
    for (size_t i = 0; i < block->items.count && !cg->failed; i++) {
        cx_push(cg, seq, lower_native_stmt(cg, mod, block->items.items[i]));
    }
    if (!cg->failed && cg->n_eu_defers > mark) {
        /* A block ending in a terminal statement (return/fail) already
         * emitted every armed defer on that edge — the fall-through
         * emission would be dead C after it (the task-level emitter's
         * guard, mirrored). The set still pops. */
        bool terminal =
            block->items.count > 0 &&
            (block->items.items[block->items.count - 1]->kind ==
                 VELO_AST_RETURN ||
             block->items.items[block->items.count - 1]->kind == VELO_AST_FAIL);
        if (!terminal) {
            const velo_ast_node_t *rec = cg_exit_rec_enter(cg, block);
            cx_push(cg, seq,
                    lower_eu_defer_bodies_down_to(cg, mod, mark,
                                                  /*error_exit=*/false));
            cg->exit_rec_key = rec;
        }
        cg->n_eu_defers = mark;
    }
    return seq;
}

cx_node_t *
lower_native_block(cg_t *cg, uint16_t mod, const velo_ast_node_t *block)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, lower_block_stmts_scoped(cg, mod, block));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* @ref lower_list_elem_read (codegen_stmt_internal.h). The RHS only — no
 * trailing
 * `;` — so each caller places it after its own `<var> = `. Every ctype
 * @ref coop_for_iter_ctype_ok admits reaches here EXCEPT CT_STRING, which
 * every caller special-cases itself (a fresh 1-char string, not an element
 * read at all). */
cx_node_t *
lower_list_elem_read(cg_t *cg, uint16_t mod, const velo_ast_node_t *iter,
                     cx_node_t *container, const char *idx)
{
    /* For a list/set/dict: the element is bound from its int64 SLOT per the
     * element type — a float is bit-reinterpreted, a by-pointer value cast
     * back to its C type, an int read straight. An Array/Tensor (below) is
     * NOT this shape at all: it has no int64 slot, so it returns before any
     * of it. */
    /* ITERATING A DICT YIELDS ITS KEYS, which live in a different C array and
     * carry a different type field than a list's elements. Everything after
     * this — the float reinterpret, the tuple deref, the by-pointer cast — is
     * identical, because a key sits in the same int64 slot shape as an
     * element; only the storage array and the type source differ. */
    cg_ctype_t itct = ctype_of(iter);
    if (itct == CT_ARRAY) {
        /* A rank-1 Array/Tensor's element is not a slot: it is WIDENED
         * through the per-dtype accessor (dtype.h's class rule) rather than
         * read out of an int64 array — array_accessor/array_dtype_name pick
         * the same accessor+dtype pair the `a[i]` INDEX expr uses, so a
         * for-loop element and an explicit index read cannot disagree
         * (ITER-ARRAY, DEC-ITER-3). @p idx is the loop's single axis-0
         * index, wrapped in a one-element compound literal — the same
         * multi-index shape a higher rank would use, were rank-1 not the
         * only one iteration admits. */
        const struct velo_lang_type *at = iter->rtype;
        cx_node_t *aseq = cx_seq(cg);
        cx_push(cg, aseq, cx_textf(cg, "%s(", array_accessor(at, false)));
        cx_push(cg, aseq, container);
        cx_push(cg, aseq,
                cx_textf(cg,
                         ", VELO_DTYPE_%s, (int64_t[]){%s}, 1, "
                         "velo__err)",
                         array_dtype_name(at), idx));
        return aseq;
    }
    bool is_dict =
        itct == CT_DICT_SI || itct == CT_DICT_II || itct == CT_DICT_STRUCT;
    const char *arr = is_dict ? "velo__keys" : "velo__items";
    const struct velo_lang_type *elem = iter->rtype == NULL ? NULL
                                        : is_dict
                                            ? tsubst_resolve(iter->rtype->key)
                                            : tsubst_resolve(iter->rtype->elem);
    cg_ctype_t ect = ctype_of_type(elem);
    cx_node_t *seq = cx_seq(cg);
    if (ect == CT_FLOAT) {
        cx_push(cg, seq, cx_text(cg, "velo_cg_slot_to_f64("));
        cx_push(cg, seq, container);
        cx_push(cg, seq, cx_textf(cg, "->%s[%s])", arr, idx));
        return seq;
    }
    if (ct_slot_cell(ect)) {
        if (ect == CT_OPTIONAL) {
            char oname[192];
            if (!opt_cname_buf(cg, elem, oname, sizeof oname)) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "an optional element could not be named");
                return seq;
            }
            cx_push(cg, seq,
                    cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "slot_get(",
                             oname));
            cx_push(cg, seq, container);
            cx_push(cg, seq, cx_textf(cg, "->%s[%s])", arr, idx));
            return seq;
        }
        if (ect == CT_ERRUNION) {
            /* a minted-pointer element, as a tuple's */
            cx_push(cg, seq, cx_text(cg, "(*("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_eu_cname, mod, NULL, NULL, elem,
                                 CT_ERRUNION, NULL));
            cx_push(cg, seq, cx_text(cg, " *)"));
            cx_push(cg, seq, container);
            cx_push(cg, seq, cx_textf(cg, "->%s[%s])", arr, idx));
            return seq;
        }
        if (ect == CT_TUPLE) {
            /* A minted-pointer element derefs back to the by-value shape. */
            cx_push(cg, seq, cx_text(cg, "(*("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL, elem,
                                 CT_TUPLE, NULL));
            cx_push(cg, seq, cx_text(cg, " *)"));
            cx_push(cg, seq, container);
            cx_push(cg, seq, cx_textf(cg, "->%s[%s])", arr, idx));
            return seq;
        }
        /* ct_is_cgproto(ect) — a sum/protocol element/key (LG-S2): the same
         * OOM/None-guarded cell deref every other slot-cell reader uses. */
        cx_push(cg, seq, cx_text(cg, "velo_cgproto_slot_get("));
        cx_push(cg, seq, container);
        cx_push(cg, seq, cx_textf(cg, "->%s[%s])", arr, idx));
        return seq;
    }
    if (ct_is_ptr(ect)) {
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod,
                             elem != NULL ? elem->sdecl : NULL, NULL, elem,
                             (int)ect, NULL));
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, container);
    cx_push(cg, seq, cx_textf(cg, "->%s[%s]", arr, idx));
    return seq;
}

/* ---- the native loop-iteration scope --------------------
 * (docs/scoped-pools-design.md §2.2; the contract is cg_loop_rewinds' doc,
 * codegen_stmt_internal.h.) */

const velo_lang_exit_loop_t *
cg_plan_loop(cg_t *cg, const velo_ast_node_t *task, const velo_ast_node_t *loop)
{
    if (cg->failed || task == NULL) {
        return NULL;
    }
    const velo_lang_exit_loop_t *l =
        velo_lang_exit_plan_loop(cg_plan_of(cg, task), loop);
    if (l == NULL && !cg->failed) {
        cg_fail(cg, loop, VELO_CG_UNSUPPORTED,
                "internal: the exit plan has no entry for this loop");
    }
    return l;
}

/* A loop head asked a question its loop-table entry answers for the OTHER
 * loop shape (an iteration rewind of a lazy pull, an instance rewind of an
 * eager loop): the plan and this lowering disagree on the shape — loud. */
static unsigned
plan_shape_disagrees(cg_t *cg, const velo_ast_node_t *loop)
{
    cg_fail(cg, loop, VELO_CG_UNSUPPORTED,
            "internal: the exit plan and the loop's own lowering disagree "
            "on a lazy pull");
    return 0;
}

bool
cg_store_long_lived(cg_t *cg, const velo_ast_node_t *n)
{
    const velo_ast_node_t *task = cg->cur_native_task;
    if (cg->failed || task == NULL || !native_uses_arena(cg)) {
        return false;
    }
    return velo_lang_exit_plan_store_long_lived(cg_plan_of(cg, task), n);
}

velo_lang_store_keep_t
cg_store_keep(cg_t *cg, const velo_ast_node_t *n)
{
    const velo_ast_node_t *task = cg->cur_native_task;
    if (cg->failed || task == NULL || !native_uses_arena(cg)) {
        return VELO_LANG_KEEP_NONE;
    }
    return velo_lang_exit_plan_store_keep(cg_plan_of(cg, task), n);
}

const char *
cg_ll_arena_name(int dest)
{
    static const char *const names[VELO_LANG_LL_DEST_MAX] = {
        "velo__dst0",  "velo__dst1",  "velo__dst2",  "velo__dst3",
        "velo__dst4",  "velo__dst5",  "velo__dst6",  "velo__dst7",
        "velo__dst8",  "velo__dst9",  "velo__dst10", "velo__dst11",
        "velo__dst12", "velo__dst13", "velo__dst14", "velo__dst15"};
    return dest >= 0 && dest < VELO_LANG_LL_DEST_MAX ? names[dest] : "velo__ll";
}

const char *
cg_store_ll_arena(cg_t *cg, const velo_ast_node_t *n)
{
    const velo_ast_node_t *task = cg->cur_native_task;
    if (cg->failed || task == NULL || !native_uses_arena(cg)) {
        return "velo__ll";
    }
    return cg_ll_arena_name(
        velo_lang_exit_plan_store_dest(cg_plan_of(cg, task), n));
}

const char *
cg_placed_ll_arena(cg_t *cg, const velo_ast_node_t *n)
{
    const velo_ast_node_t *task = cg->cur_native_task;
    if (cg->failed || task == NULL || !native_uses_arena(cg)) {
        return "velo__ll";
    }
    return cg_ll_arena_name(
        velo_lang_exit_plan_placed_dest(cg_plan_of(cg, task), n));
}

const velo_lang_ll_call_t *
cg_ll_call(cg_t *cg, const velo_ast_node_t *call)
{
    const velo_ast_node_t *task = cg->cur_native_task;
    if (cg->failed || task == NULL || !native_uses_arena(cg) ||
        cg->prog == NULL || task->rtype == NULL) {
        return NULL;
    }
    return velo_lang_exit_plan_ll_call(cg_plan_of(cg, task), call);
}

uint16_t
cg_task_ll_dests(cg_t *cg, const velo_ast_node_t *task)
{
    if (cg->failed || task == NULL || task->kind != VELO_AST_TASK_DECL ||
        task->b == NULL || !native_uses_arena(cg) || cg->prog == NULL ||
        task->rtype == NULL) {
        return 0;
    }
    const velo_lang_exit_plan_t *p = cg_plan_of(cg, task);
    return p != NULL && p->ll_per_call ? p->ll_dest_params : 0;
}

bool
cg_value_placed_long_lived(cg_t *cg, const velo_ast_node_t *n)
{
    const velo_ast_node_t *task = cg->cur_native_task;
    if (cg->failed || task == NULL || !native_uses_arena(cg)) {
        return false;
    }
    return velo_lang_exit_plan_value_placed(cg_plan_of(cg, task), n);
}

bool
cg_task_has_ll(cg_t *cg, const velo_ast_node_t *task)
{
    if (cg->failed || task == NULL || task->kind != VELO_AST_TASK_DECL ||
        task->b == NULL || !native_uses_arena(cg) || cg->prog == NULL ||
        task->rtype == NULL) {
        return false;
    }
    const velo_lang_exit_plan_t *p = cg_plan_of(cg, task);
    return p != NULL && p->ll_used && !p->ll_per_call;
}

bool
cg_task_ll_per_call(cg_t *cg, const velo_ast_node_t *task)
{
    if (cg->failed || task == NULL || task->kind != VELO_AST_TASK_DECL ||
        task->b == NULL || !native_uses_arena(cg) || cg->prog == NULL ||
        task->rtype == NULL) {
        return false;
    }
    const velo_lang_exit_plan_t *p = cg_plan_of(cg, task);
    return p != NULL && p->ll_per_call;
}

bool
cg_task_ll_child(cg_t *cg, const velo_ast_node_t *task)
{
    return cg_task_ll_per_call(cg, task) &&
           task_is_async_eff(cg, task->mod_id, task);
}

bool
cg_task_ll_borrows(cg_t *cg, const velo_ast_node_t *task)
{
    if (!cg_task_ll_per_call(cg, task)) {
        return false;
    }
    const velo_lang_exit_plan_t *p = cg_plan_of(cg, task);
    return p != NULL && p->ll_call_borrows;
}

unsigned
cg_instance_rewinds(cg_t *cg, const velo_ast_node_t *task,
                    const velo_ast_node_t *loop)
{
    if (cg->prog == NULL || task == NULL || task->rtype == NULL ||
        loop == NULL || !native_uses_arena(cg)) {
        return 0;
    }
    const velo_lang_exit_loop_t *pl = cg_plan_loop(cg, task, loop);
    if (pl == NULL) {
        return 0;
    }
    if (!pl->lazy) {
        return plan_shape_disagrees(cg, loop);
    }
    return pl->instance ? CG_SCOPE_REWIND_ARENA : 0;
}

unsigned
cg_loop_rewinds(cg_t *cg, const velo_ast_node_t *task,
                const velo_ast_node_t *loop, unsigned pools)
{
    if (cg->prog == NULL || task == NULL || task->rtype == NULL ||
        loop == NULL) {
        return 0;
    }
    unsigned what = 0;
    /* A pass that provably mints nothing into the arena gets no arena mark:
     * the rewind would reclaim nothing and costs an opaque call per pass.
     * The WHOLE loop is walked (a `while` condition and the body run every
     * pass; a `for`'s iterable runs before the mark, but walking it costs
     * only a decline). */
    if (native_uses_arena(cg) &&
        !velo_lang_scope_mints_nothing(loop, tsubst_resolve)) {
        what |= CG_SCOPE_REWIND_ARENA;
    }
    if ((pools & CG_SCOPE_REWIND_FUTURES) != 0 && cg->native_has_futures) {
        what |= CG_SCOPE_REWIND_FUTURES;
    }
    /* The region pool rewinds inside the arena's rewind (the carries read
     * both), a frame borrower's pass included: what a borrower called in the
     * pass adds to this pool (its adopts, and a copied argument's region,
     * arg_region_joins_frame) the escape walk classes as minted in the pass
     * (escape.c's user_call binds a hidden spawn's copied parameters FRESH),
     * so the pass's proof covers the pool as it covers the arena. A
     * borrower's own pass too: it marks and rewinds the pool it adopts into
     * (the run_fn's `velo__regions`, its caller's while it is borrowed), as
     * it does the arena; its caller is parked on it until it returns, so
     * nothing else adds to that pool between the mark and the rewind. */
    if ((what & CG_SCOPE_REWIND_ARENA) != 0 &&
        (pools & CG_SCOPE_REWIND_REGIONS) != 0) {
        what |= CG_SCOPE_REWIND_REGIONS;
    }
    if (what == 0) {
        return 0; /* nothing to reclaim: emit nothing (byte-identical) */
    }
    const velo_lang_exit_loop_t *pl = cg_plan_loop(cg, task, loop);
    if (pl == NULL) {
        return 0;
    }
    if (pl->lazy) {
        return plan_shape_disagrees(cg, loop);
    }
    return pl->rewinds ? what : 0;
}

typedef struct {
    const velo_ast_node_t *loop;
    int *seen;
} scope_loop_ordinal_walk_q_t;

static velo_ast_visit_t
scope_loop_ordinal_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *loop = ((scope_loop_ordinal_walk_q_t *)ctx)->loop;
    int *seen = ((scope_loop_ordinal_walk_q_t *)ctx)->seen;
    if (n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) {
        if (n == loop) {
            return VELO_AST_VISIT_STOP;
        }
        (*seen)++;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
scope_loop_ordinal_walk(const velo_ast_node_t *n, const velo_ast_node_t *loop,
                        int *seen)
{
    scope_loop_ordinal_walk_q_t q = {loop, seen};
    return velo_ast_visit(n, scope_loop_ordinal_walk_visit, &q);
}

int
cg_scope_loop_ordinal(const velo_ast_node_t *task, const velo_ast_node_t *loop)
{
    int seen = 0;
    if (task == NULL || !scope_loop_ordinal_walk(task->b, loop, &seen)) {
        return -1;
    }
    return seen;
}

/* The loop table entry of @p loop in an exit plan this emission already
 * built (every loop head asked cg_plan_loop before its rewinds), or NULL. */
static const velo_lang_exit_loop_t *
cached_plan_loop(const cg_t *cg, const velo_ast_node_t *loop)
{
    for (size_t i = 0; i < cg->n_xplans; i++) {
        const velo_lang_exit_loop_t *l =
            velo_lang_exit_plan_loop(cg->xplans[i], loop);
        if (l != NULL) {
            return l;
        }
    }
    return NULL;
}

/* every carry a loop has fits one velo_cgstr_carry_rewind */
_Static_assert(VELO_LANG_SCOPE_MAX_CARRY <= VELO_CGSTR_CARRY_MAX,
               "a loop carries more than the runtime's carrying rewind takes");

/* A carried binding's variable, or a CARRIED FIELD's `st->field`; a
 * CARRIED PATH FIELD's `((st)->p1)-> ... ->field`, as
 * `*(st != NULL && ... ? &(...->field) : &<nil>)` (docs/outer-mutation-
 * rewind-design.md 7.10): a None step reads no field, and @p nil, a NULL
 * `velo_cgstr *` the rewind carries as nothing, stands in. The variable's
 * identity is the binding's type (the root's, for a field). */
static cx_node_t *
carried_lvalue(cg_t *cg, const velo_lang_scope_carry_t *cy, const char *nil)
{
    const velo_ast_node_t *fa = cy->field;
    cx_node_t *seq = cx_seq(cg);
    if (fa != NULL && cy->npath > 0 && (cy->root_type == NULL || nil == NULL)) {
        cg_fail(cg, fa, VELO_CG_UNSUPPORTED,
                "internal: a carried path field has no root type or stand-in");
        return seq;
    }
    const velo_lang_type_t *bt =
        fa == NULL ? cy->type
                   : (cy->npath == 0 && cy->root_type == NULL ? fa->a->rtype
                                                              : cy->root_type);
    struct local_ident want = cg_type_identity(bt);
    if (fa == NULL) {
        return cg_alloc_use_typed(cg, cy->name, cy->len, &want);
    }
    if (cy->npath > 0) {
        cx_push(cg, seq, cx_text(cg, "*("));
        for (uint32_t s = 0; s <= cy->npath; s++) {
            cx_push(cg, seq, cx_text(cg, s > 0 ? " && " : ""));
            for (uint32_t i = 0; i < s; i++) {
                cx_push(cg, seq, cx_text(cg, "("));
            }
            cx_push(cg, seq, cx_text(cg, "("));
            cx_push(cg, seq, cg_alloc_use_typed(cg, cy->name, cy->len, &want));
            cx_push(cg, seq, cx_text(cg, ")"));
            for (uint32_t i = 0; i < s; i++) {
                cx_push(cg, seq, cx_text(cg, "->"));
                cx_push(cg, seq,
                        cx_ident(cg, cy->path[i]->text, cy->path[i]->text_len));
                cx_push(cg, seq, cx_text(cg, ")"));
            }
            cx_push(cg, seq, cx_text(cg, " != NULL"));
        }
        cx_push(cg, seq, cx_text(cg, " ? &("));
    }
    for (uint32_t i = 0; i < cy->npath; i++) {
        cx_push(cg, seq, cx_text(cg, "("));
    }
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, cg_alloc_use_typed(cg, cy->name, cy->len, &want));
    cx_push(cg, seq, cx_text(cg, ")"));
    for (uint32_t i = 0; i < cy->npath; i++) {
        cx_push(cg, seq, cx_text(cg, "->"));
        cx_push(cg, seq,
                cx_ident(cg, cy->path[i]->text, cy->path[i]->text_len));
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, cx_text(cg, "->"));
    cx_push(cg, seq, cx_ident(cg, fa->text, fa->text_len));
    if (cy->npath > 0) {
        cx_push(cg, seq, cx_textf(cg, ") : &%s)", nil));
    }
    return seq;
}

/* Is @p cy a CARRIED FUTURE (escape.h's velo_lang_scope_carry_t): a cell
 * the rewind keeps pooled, never a value copied across it? */
static bool
carry_is_future(const velo_lang_scope_carry_t *cy)
{
    return cy->field == NULL && cy->type != NULL &&
           cy->type->kind == VELO_LT_FUTURE;
}

/* The rewind of the arena to @p amark and, when @p what has
 * CG_SCOPE_REWIND_REGIONS, of the region pool to @p rmark: one region in
 * each the other's carry must see. */
static cx_node_t *
lower_arena_regions_rewind(cg_t *cg, unsigned what, const char *amark,
                           const char *rmark)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg, "velo_arena_rewind(velo__arena, %s);\n", amark));
    if ((what & CG_SCOPE_REWIND_REGIONS) != 0) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_lang_region_pool_rewind(velo__regions, %s);\n",
                         rmark));
    }
    return seq;
}

/* The arena rewind to @p amark (and the region pool's to @p rmark, per
 * @p what) with @p loop's CARRIED bindings carried across it
 * (velo_cgstr_carry_rewind: a value from before the marks is kept; a pass
 * that replaced none rewinds to the loop's carry floor, `<amark>_cf`, past
 * the copies the last such rewind made; otherwise each is copied out and
 * back in). A copy that cannot be made skips this pass's rewind: the pass
 * keeps its memory, every value stays live. */
static cx_node_t *
lower_carried_rewind(cg_t *cg, unsigned what, const char *amark,
                     const char *rmark, const velo_ast_node_t *loop)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_lang_exit_loop_t *pl =
        loop != NULL ? cached_plan_loop(cg, loop) : NULL;
    if (loop != NULL && pl == NULL) {
        cg_fail(cg, loop, VELO_CG_UNSUPPORTED,
                "internal: a rewinding loop has no exit plan entry");
        return seq;
    }
    uint32_t n = pl != NULL ? pl->carries.count : 0;
    uint32_t nstr = 0;
    for (uint32_t k = 0; k < n; k++) {
        nstr += carry_is_future(&pl->carries.at[k]) ? 0 : 1;
    }
    if (nstr == 0) {
        cx_push(cg, seq, lower_arena_regions_rewind(cg, what, amark, rmark));
        return seq;
    }
    if (nstr > VELO_CGSTR_CARRY_MAX) {
        cg_fail(cg, loop, VELO_CG_UNSUPPORTED,
                "internal: more carries than velo_cgstr_carry_rewind takes");
        return seq;
    }
    bool regions = (what & CG_SCOPE_REWIND_REGIONS) != 0;
    unsigned id = cg->carry_seq++;
    /* its own block: a rewind may follow a label, and its temps are
     * declarations */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    char nil[32];
    (void)snprintf(nil, sizeof nil, "velo__cynil%u", id);
    for (uint32_t k = 0; k < n; k++) {
        if (pl->carries.at[k].field != NULL && pl->carries.at[k].npath > 0) {
            /* a None step's stand-in (carried_lvalue) */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "velo_cgstr *%s = NULL;\n", nil));
            break;
        }
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "velo_cgstr **velo__cy%u[] = {", id));
    uint32_t at = 0;
    for (uint32_t k = 0; k < n; k++) {
        const velo_lang_scope_carry_t *cy = &pl->carries.at[k];
        if (carry_is_future(cy)) {
            continue;
        }
        cx_push(cg, seq, cx_text(cg, at++ > 0 ? ", &(" : "&("));
        cx_push(cg, seq, carried_lvalue(cg, cy, nil));
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            regions ? cx_textf(cg,
                               "(void)velo_cgstr_carry_rewind(velo__arena, "
                               "&%s" CG_CARRY_FLOOR_SFX ", %s, "
                               "velo__regions, %s, velo__cy%u, %u);\n",
                               amark, amark, rmark, id, nstr)
                    : cx_textf(cg,
                               "(void)velo_cgstr_carry_rewind(velo__arena, "
                               "&%s" CG_CARRY_FLOOR_SFX ", %s, NULL, 0, "
                               "velo__cy%u, %u);\n",
                               amark, amark, id, nstr));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

static cx_node_t *
lower_pools_rewind(cg_t *cg, unsigned what, const char *amark,
                   const char *fmark, const char *rmark,
                   const velo_ast_node_t *loop)
{
    cx_node_t *seq = cx_seq(cg);
    if ((what & CG_SCOPE_REWIND_ARENA) != 0) {
        cx_push(cg, seq, lower_carried_rewind(cg, what, amark, rmark, loop));
    }
    if ((what & CG_SCOPE_REWIND_FUTURES) != 0) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(
            cg, seq,
            cx_textf(cg,
                     "velo_lang_future_pool_rewind(&velo__t->velo__futures, "
                     "%s);\n",
                     fmark));
    }
    return seq;
}

/* Does a carried future of result type @p ft ride a region (a by-ref
 * result: escape_carry.c admits a `str` / `bytes` one)? */
static bool
carry_result_has_region(const velo_lang_type_t *ft)
{
    velo_lang_type_kind_t k = ft->elem != NULL ? ft->elem->kind : VELO_LT_ANY;
    return k == VELO_LT_STRING || k == VELO_LT_BYTES;
}

cx_node_t *
lower_scope_rewind(cg_t *cg, unsigned what, const char *amark,
                   const char *fmark, const char *rmark,
                   const velo_ast_node_t *loop)
{
    const velo_lang_exit_loop_t *pl =
        loop != NULL ? cached_plan_loop(cg, loop) : NULL;
    uint32_t n = pl != NULL ? pl->carries.count : 0;
    bool futs = (what & CG_SCOPE_REWIND_FUTURES) != 0;
    bool rgns = (what & CG_SCOPE_REWIND_ARENA) != 0 &&
                (what & CG_SCOPE_REWIND_REGIONS) != 0;
    uint32_t nkeep = 0;
    for (uint32_t k = 0; k < n; k++) {
        nkeep += carry_is_future(&pl->carries.at[k]) ? 1 : 0;
    }
    if (nkeep == 0 || (!futs && !rgns)) {
        return lower_pools_rewind(cg, what, amark, fmark, rmark, loop);
    }
    /* A CARRIED FUTURE's cell, and the region its by-ref result was adopted
     * in, leave their pools across the rewind and rejoin them past the
     * marks after it, for the next rewind to judge. */
    cx_node_t *seq = cx_seq(cg);
    unsigned id = cg->carry_seq++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    for (uint32_t k = 0; k < n; k++) {
        const velo_lang_scope_carry_t *cy = &pl->carries.at[k];
        if (!carry_is_future(cy)) {
            continue;
        }
        if (futs) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "bool velo__fk%u_%u = "
                             "velo_lang_future_pool_untrack_since(&velo__t->"
                             "velo__futures, %s, ",
                             id, k, fmark));
            cx_push(cg, seq, carried_lvalue(cg, cy, NULL));
            cx_push(cg, seq, cx_text(cg, ");\n"));
        }
        if (rgns && carry_result_has_region(cy->type)) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "velo_region_t *velo__fr%u_%u = "
                             "velo_lang_future_result_region(",
                             id, k));
            cx_push(cg, seq, carried_lvalue(cg, cy, NULL));
            cx_push(cg, seq, cx_text(cg, ");\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "bool velo__frk%u_%u = "
                             "velo_lang_region_pool_untrack_since("
                             "velo__regions, %s, velo__fr%u_%u);\n",
                             id, k, rmark, id, k));
        }
    }
    cx_push(cg, seq, lower_pools_rewind(cg, what, amark, fmark, rmark, loop));
    for (uint32_t k = 0; k < n; k++) {
        const velo_lang_scope_carry_t *cy = &pl->carries.at[k];
        if (!carry_is_future(cy)) {
            continue;
        }
        /* each right after its untrack: the slot is still there */
        if (futs) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "if (velo__fk%u_%u) {\n", id, k));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "(void)velo_lang_future_pool_track(&velo__t->"
                                "velo__futures, "));
            cx_push(cg, seq, carried_lvalue(cg, cy, NULL));
            cx_push(cg, seq, cx_text(cg, ");\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        if (rgns && carry_result_has_region(cy->type)) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "if (velo__frk%u_%u) {\n", id, k));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "(void)velo_lang_region_track(velo__regions, "
                             "velo__fr%u_%u);\n",
                             id, k));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* A CALL scope's entry mark (cg_t's call_rewinds), the function's first
 * statement after its entry guard: the parameters hold the caller's
 * values. Empty when the function is no CALL scope. */
cx_node_t *
lower_call_mark(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    if (cg->call_rewinds) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_arena_mark_t velo__cmark = "
                            "velo_arena_mark(velo__arena);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "(void)velo__cmark;\n"));
    }
    return seq;
}

/* A CALL scope's rewind on a normal exit, after the exit's defers, the
 * result already in the C local @p result (NULL: none). A carried
 * `str` / `bytes` result is copied out before it and back in after it; a
 * copy that cannot be made skips the rewind. A latched fault skips it too:
 * the error path keeps the call's memory. Empty when the function is no
 * CALL scope. */
cx_node_t *
lower_call_rewind(cg_t *cg, const char *result)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->call_rewinds) {
        return seq;
    }
    if (cg->ll_per_call && !cg_task_ll_borrows(cg, cg->cur_native_task)) {
        /* its velo__ll is velo__arena: adopting it into itself would
         * corrupt the chunk list */
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "internal: a CALL scope without a borrowed region");
        return seq;
    }
    /* a program with nothing fallible threads no error latch */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, cg->native_has_fallible
                            ? "if (*velo__err == VELO_SUCCESS) {\n"
                            : "{\n"));
    cg->indent++;
    if (cg->ll_per_call) {
        /* The call's long-lived region is part of what the call made: the
         * rewind below frees it with the rest (escape.h VELO_LANG_LL_CALL). */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_arena_adopt(velo__arena, velo__ll);\n"));
    }
    if (cg->call_carries && result != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "bool velo__ccok = true;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgstr_carry velo__cc = velo_cgstr_carry_out("
                         "%s, velo__arena, velo__cmark, NULL, 0, "
                         "&velo__ccok);\n",
                         result));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__ccok) {\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_arena_rewind(velo__arena, velo__cmark);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "%s = velo_cgstr_carry_in(velo__arena, &velo__cc);\n",
                         result));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "} else {\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_carry_drop(&velo__cc);\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_arena_rewind(velo__arena, velo__cmark);\n"));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* A SYNC loop's loop-entry mark: the C local @p amark, declared right before
 * the C loop opens — after the iterable is evaluated (an OUTER value: a
 * mark taken before it would let the first rewind free the list being
 * iterated). NULL @p amark (the loop does not rewind) emits nothing. */
cx_node_t *
lower_sync_scope_mark(cg_t *cg, const char *amark)
{
    cx_node_t *seq = cx_seq(cg);
    if (amark != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_arena_mark_t %s = velo_arena_mark(velo__arena);"
                         "\n",
                         amark));
        /* its carry floor (velo_cgstr_carry_rewind), read only by a loop
         * that carries a str */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_arena_mark_t %s" CG_CARRY_FLOOR_SFX " = %s;\n",
                         amark, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "(void)%s" CG_CARRY_FLOOR_SFX ";\n", amark));
    }
    return seq;
}

/* The cached plan @p x is an entry of, or NULL. */
const velo_lang_exit_plan_t *
plan_holding(const cg_t *cg, const velo_lang_exit_t *x)
{
    for (size_t i = 0; x != NULL && i < cg->n_xplans; i++) {
        const velo_lang_exit_plan_t *p = cg->xplans[i];
        if (x >= p->exits && x < p->exits + p->n_exits) {
            return p;
        }
    }
    return NULL;
}

/* Does @p x owe a @p kind obligation on loop @p loop? */
static bool
cg_exit_owes_on(const cg_t *cg, const velo_lang_exit_t *x,
                velo_lang_exit_ob_kind_t kind, const velo_ast_node_t *loop)
{
    const velo_lang_exit_plan_t *p = plan_holding(cg, x);
    for (uint32_t k = 0; p != NULL && x != NULL && loop != NULL && k < x->count;
         k++) {
        const velo_lang_exit_ob_t *ob = &p->obs[x->first + k];
        if (ob->kind == kind && ob->node == loop) {
            return true;
        }
    }
    return false;
}

/* One level's rewind at a sync edge: @p what (the level's own lowering, mark
 * @p amark) is emitted when the exit plan owes an @p ob obligation on the
 * level's loop. A rewind the level's lowering has but the plan does not owe
 * is a disagreement between the plan and the loop — a loud internal error
 * (the VM's plan_loop_agrees twin), never a silently dropped or invented
 * rewind. The plan owing one the level has nothing for (it mints nothing
 * into the arena) emits nothing. */
static cx_node_t *
plan_level_rewind(cg_t *cg, const velo_lang_exit_t *x,
                  const struct sync_loop_ctx *p, unsigned what,
                  const char *amark, velo_lang_exit_ob_kind_t ob)
{
    if (what != 0 && !cg_exit_owes_on(cg, x, ob, p->node)) {
        cg_fail(cg, x != NULL ? x->node : p->node, VELO_CG_UNSUPPORTED,
                "internal: the exit plan and the loop's own lowering disagree "
                "on a rewind");
        return cx_seq(cg);
    }
    return lower_scope_rewind(cg, what, amark, NULL, NULL, p->node);
}

/* The rewinds a SYNC break/continue @p x owes before its jump (§2.2's edge
 * order: the defers already ran), read from the exit plan:
 * one per rewinding level from the innermost loop up to @p target, innermost
 * first — each a REWIND the plan names on that level's loop — the TARGET's
 * own included only when @p with_target — a `break` (the target's last pass
 * ends) or a raw C `continue;` (which skips the tail rewind); a multi-level
 * `goto <cont>` passes false, since that label sits right before the
 * target's own tail rewind (the plan's target REWIND is then the landing's).
 *
 * a lazy level's INSTANCE rewind (a lazy level has no
 * iteration rewind) is owed by every level the edge LEAVES for an outer
 * target (the plan's REWIND on it), and by the TARGET only when
 * @p target_instance — a multi-level `goto <brk>`, whose label sits after
 * the instance block's own end rewind; the plan names that as the target's
 * GEN_FREE (the instance ends with it). A raw `break;` of the lazy loop
 * lands ON that end rewind, and a `continue` of it stays in the instance,
 * so neither passes it.
 *
 * @p target NULL — the jump's target is a WALKER loop outside
 * every sync level (lower_walker_outer_jump) — leaves every level of the
 * chain for good: each one's rewind and instance rewind, innermost first. */
cx_node_t *
lower_sync_edge_rewinds(cg_t *cg, const velo_lang_exit_t *x,
                        const struct sync_loop_ctx *target, bool with_target,
                        bool target_instance)
{
    cx_node_t *seq = cx_seq(cg);
    bool brk = x != NULL && x->kind == VELO_LANG_EXIT_BREAK;
    for (const struct sync_loop_ctx *p = cg->sync_loop_chain;
         p != NULL && !cg->failed; p = p->parent) {
        /* S0 recorder: the level's GEN_FREE — this
         * lowering's own lazy verdict; the instance itself dies with its C
         * block — and its REWIND, per the plan's order (a level left for
         * good: both; the target: a break's GEN_FREE, its iteration
         * rewind, wherever the landing emits it). */
        if (p->lazy && (p != target || brk)) {
            if (p->gen_closes) {
                VELO_LANG_EXIT_REC_NOTE(
                    VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                    VELO_LANG_EXIT_OB_GEN_CLOSE, p->node, (uint32_t)p->depth);
            }
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                                    VELO_LANG_EXIT_OB_GEN_FREE, p->node,
                                    (uint32_t)p->depth);
            /* The GEN_FREE frees nothing here (a C block local), but the
             * abandoned instance is CLOSED at it (the plan's
             * GEN_CLOSE) and its --trace-gen `free` written -- the VM's
             * GEN_FREE position. */
            cx_push(cg, seq, cg_gen_level_end(cg, p, cg_gen_trace_why(x)));
        }
        if (p->pl != NULL &&
            (p->pl->rewinds || (p != target && p->pl->instance))) {
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                                    VELO_LANG_EXIT_OB_REWIND, p->node,
                                    (uint32_t)p->depth);
        }
        if (p == target) {
            if (with_target) {
                cx_push(cg, seq,
                        plan_level_rewind(cg, x, p, p->rewind, p->amark,
                                          VELO_LANG_EXIT_OB_REWIND));
            }
            if (target_instance) {
                cx_push(cg, seq,
                        plan_level_rewind(cg, x, p, p->inst_rewind,
                                          p->inst_amark,
                                          VELO_LANG_EXIT_OB_GEN_FREE));
            }
            break;
        }
        cx_push(cg, seq,
                plan_level_rewind(cg, x, p, p->rewind, p->amark,
                                  VELO_LANG_EXIT_OB_REWIND));
        cx_push(cg, seq,
                plan_level_rewind(cg, x, p, p->inst_rewind, p->inst_amark,
                                  VELO_LANG_EXIT_OB_REWIND));
    }
    return seq;
}

/* The frame of @p chain (innermost first) a break/continue's exit @p x
 * targets: the exit plan's @c target loop (the walk resolved
 * the label, or took the innermost loop, once for every backend: the VM's
 * loop_level_of and codegen_async_branch.c's loop_ctx_resolve read the same
 * node). NULL when no open frame holds it — a plan/lowering disagreement
 * the caller reports loudly. */
const struct sync_loop_ctx *
sync_loop_ctx_resolve(const struct sync_loop_ctx *chain,
                      const velo_lang_exit_t *x)
{
    for (const struct sync_loop_ctx *p = chain; x != NULL && p != NULL;
         p = p->parent) {
        if (p->node == x->target) {
            return p;
        }
    }
    return NULL;
}

/* True if emitting a break/continue against @p target right now would
 * RE-ENTER the defer-body lowering already on the call stack, without
 * bound (the checker-less-path mirror of the
 * VM's `defer_emit_n_loops >= 0 && (li + 1) <= co->defer_emit_n_loops`
 * check, compiler.c). `cg->in_eu_defer_body > 0` is the GATE: that term
 * alone decides whether this question means anything right now — outside
 * a defer-body re-lowering, `cg->eu_defer_entry_loop_depth`'s value is
 * stale/meaningless (0 is a perfectly legitimate FLOOR while re-lowering
 * one, not only a sentinel for "inactive", which is why the gate is a
 * separate explicit term here rather than folded into the depth compare
 * the way the VM's `>= 0` can be).
 *
 * @p target is NULL only for a malformed/checker-less unnamed break with no
 * enclosing loop at all — a separate, pre-existing concern this does not
 * change; treated as depth 0, which this function then (correctly, if
 * incidentally) also refuses whenever it fires while re-lowering a defer
 * body, since there is no loop for such a jump to mean anything FOR
 * either. */
bool
defer_body_break_escapes(const cg_t *cg, const struct sync_loop_ctx *target)
{
    if (cg->in_eu_defer_body <= 0) {
        return false;
    }
    int target_depth = (target != NULL ? target->depth : -1) + 1;
    return target_depth <= cg->eu_defer_entry_loop_depth;
}

/* Open the loop for `for <var> in <iter>` (a range or a List[int]): `{`, the
 * loop temps, the C `for` header, and the loop-variable binding, leaving the
 * body block open (close with lower_native_loop_close — the pair leaves
 * cg->indent two levels deeper across the body, exactly like the streaming
 * split it replaces). @p var is an existing function local (a for-loop var,
 * or a comprehension's renamed var — both hoisted by collect_locals). Shared
 * by the for statement and comprehensions. */
/* The multi-target `for k, v in d` VALUE bind: `<v> = <d>->velo__values[<k>]`
 * read back from the slot per the value target's stamped type (a float
 * bit-reinterpreted, a by-pointer value cast — the checker recorded the
 * target node's rtype for exactly this). No-op for the single-target form.
 * Shared by the two dict loop emitters so they cannot drift. */
static void
lower_for_dict_value_bind(cg_t *cg, cx_node_t *seq, uint16_t mod,
                          const velo_ast_node_t *node, const char *d,
                          const char *k)
{
    /* Only a FOR statement carries the `, v` value target in items[0] — on a
     * COMPREHENSION node items[0] is the FILTER condition (ast.h), and
     * treating it as a target emitted a nameless ` = d->velo__values[i];`
     * binding (uncompilable C) for every FILTERED dict comprehension. */
    if (node->kind != VELO_AST_FOR || node->items.count == 0) {
        return;
    }
    const velo_ast_node_t *vt = node->items.items[0];
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cg_alloc_spelling(cg,
                              cg_alloc_bind(cg, vt->text, vt->text_len,
                                            ctype_of(vt), expr_struct(vt),
                                            tsubst_resolve(vt->rtype)),
                              vt->text, vt->text_len));
    cx_push(cg, seq, cx_text(cg, " = "));
    cx_push(cg, seq, lower_slot_read_open(cg, mod, vt));
    cx_push(cg, seq, cx_textf(cg, "%s->velo__values[%s]", d, k));
    cx_push(cg, seq, lower_slot_read_close(cg, vt));
    cx_push(cg, seq, cx_text(cg, ";\n"));
}

/* hoist comprehension @p comp — used DIRECTLY as a `for`'s
 * iterable (lower_native_loop_open below) or a bare `return`'s value (the
 * VELO_AST_RETURN emitter) — into a fresh, statement-scoped native temp,
 * declared and built immediately before the enclosing statement exactly as a
 * bound `zs = [...]` already lowers (lower_native_comprehension). Arms the
 * ONE-SHOT cg->comp_hoist_node/_name substitution lower_native_expr's own
 * VELO_AST_COMPREHENSION arm reads: the next time @p comp ITSELF (matched by
 * POINTER IDENTITY — the await-subst seam's own convention, codegen_internal.h)
 * reaches lower_native_expr, it reads back this temp's plain name instead of
 * failing to lower a comprehension as one expression. Every ctype a
 * comprehension can build (CT_LIST_I64/SET_I64/SET_STR/SET_STRUCT/DICT_SI/
 * DICT_II/DICT_STRUCT) spells as a bare opaque pointer regardless of element/
 * key type (emit_native_type's own dispatch), so the declaration needs no
 * sdecl/instance type. The temp is never passed to cg_alloc_bind — it has no
 * source-level name to ever rebind, and each call mints a fresh, globally
 * unique one (comp_hoist_seq), so cg_alloc_use's NULL-for-unbound-name /
 * cg_alloc_spelling's plain-identifier fallback already gives exactly the
 * bare name wanted. Returns the declaration+build code to push before the
 * enclosing statement.
 *
 * Non-static: codegen_async_branch.c's own `return`-that-LEAVES-a-Domain edge
 * (emit_async_branch's CG_STMT_RETURN arm, the exit plan owing a join)
 * bypasses lower_native_stmt entirely — its value-then-plan exit order is
 * that arm's own business, so it cannot pick up the hoist
 * lower_native_stmt_body's RETURN case does; it calls this directly
 * instead, the same way lower_native_for does for the `for`-iterable case,
 * before lowering the return value. */
cx_node_t *
hoist_comprehension_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *comp)
{
    char nm[24];
    int nn = snprintf(nm, sizeof nm, "velo__cph%u", cg->comp_hoist_seq++);
    const char *name = cx_intern(cg, nm, (uint32_t)nn);
    cg_ctype_t bct = ctype_of(comp);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, NULL,
                         (int)bct, NULL));
    cx_push(cg, seq, cx_textf(cg, "%s;\n", name));
    cg->comp_hoist_node = comp;
    cg->comp_hoist_name = name;
    cx_push(cg, seq,
            lower_native_comprehension(cg, mod, comp, name, (uint32_t)nn));
    return seq;
}

int
hoist_comprehensions_open(cg_t *cg, uint16_t mod, cx_node_t *seq,
                          const velo_ast_node_t *const *comps, int n)
{
    int mark = cg->n_comp_subst;
    if (n <= 0 || n > CG_MAX_COMP_HOISTS) {
        return mark;
    }
    const velo_ast_node_t *one_node = cg->comp_hoist_node;
    const char *one_name = cg->comp_hoist_name;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    const char *names[CG_MAX_COMP_HOISTS];
    for (int i = 0; i < n; i++) {
        cx_push(cg, seq, hoist_comprehension_stmt(cg, mod, comps[i]));
        names[i] = cg->comp_hoist_name;
        /* A fault while building one leaves the rest unbuilt, as the VM
         * never reaches them. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "if (%s1) {\n", cg_latch_conjunct(cg)));
        cg->indent++;
    }
    /* Registered after every build, as the gate pushes them: siblings never
     * read one another, so a later one's element sees only its own. */
    for (int i = 0; i < n; i++) {
        if (cg->n_comp_subst == CG_COMP_HOIST_STACK) {
            cg_fail(cg, comps[i], VELO_CG_UNSUPPORTED,
                    "internal: too many comprehensions built ahead at once");
            break;
        }
        cg->comp_subst_nodes[cg->n_comp_subst] = comps[i];
        cg->comp_subst_names[cg->n_comp_subst] = names[i];
        cg->n_comp_subst++;
    }
    cg->comp_hoist_node = one_node;
    cg->comp_hoist_name = one_name;
    return mark;
}

void
hoist_comprehensions_close(cg_t *cg, cx_node_t *seq, int n, int mark)
{
    if (n <= 0 || n > CG_MAX_COMP_HOISTS) {
        return;
    }
    for (int i = 0; i <= n; i++) {
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cg->n_comp_subst = mark;
}

/* A Dict / Set loop (cg_iter_changed_fault): declare its entry version
 * `<base>___I___ver` from the collection temp @p c into @p seq (a faulted
 * iterable's NULL reads 0: the latch conjunct ends the loop before the first
 * check) and return the step check conjunct (lower_iter_step_check); for any
 * other iterable, nothing and an empty node. */
static cx_node_t *
lower_iter_ver_entry(cg_t *cg, cx_node_t *seq, uint16_t mod,
                     const velo_ast_node_t *loop, const velo_ast_node_t *iter,
                     const char *base, const char *c)
{
    if (cg_iter_changed_fault(ctype_of(iter)) == NULL) {
        return cx_seq(cg);
    }
    char ver[CG_FOR_TEMP_NAME_MAX];
    velo_mangle_for_temp(ver, sizeof ver, base, VELO_MANGLE_FOR_TEMP_VER);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "uint64_t %s = %s != NULL ? "
                     "velo_cgkeyed_ver(%s->velo__index) : 0;\n",
                     ver, c, c));
    return lower_iter_step_check(cg, mod, loop,
                                 cx_copy_n(cg, CX_TEXT, c, (uint32_t)strlen(c)),
                                 cx_intern(cg, ver, (uint32_t)strlen(ver)));
}

static cx_node_t *
lower_native_loop_open(cg_t *cg, uint16_t mod, const velo_ast_node_t *node,
                       const velo_ast_node_t *iter, const char *var,
                       uint32_t varlen, const char *amark)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    for_temp_base(cg, node, base, sizeof base);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (cg_comp_of(iter, NULL) != NULL) {
        /* the iterable itself is an inline comprehension —
         * hoist it right inside the block this function just opened, before
         * any per-ctype dispatch runs. Every branch below then reads it back
         * through the substitution (lower_native_expr(cg, mod, iter), called
         * a few lines down in each ctype's own "<decl> = <lowered iter>;"
         * line) exactly as it already reads any other iterable expression —
         * so no per-ctype branch needs its own copy of this. */
        cx_push(cg, seq, hoist_comprehension_stmt(cg, mod, iter));
    }
    const char *latch = cg_latch_conjunct(cg);

    char k[CG_FOR_TEMP_NAME_MAX];
    velo_mangle_for_temp(k, sizeof k, base, VELO_MANGLE_FOR_TEMP_K);

    if (ctype_of(iter) == CT_DICT_SI) {
        /* `for k in <dict>` binds each string key in insertion order. */
        char d[CG_FOR_TEMP_NAME_MAX];
        velo_mangle_for_temp(d, sizeof d, base, VELO_MANGLE_FOR_TEMP_D);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo_cgdict *%s = ", d));
        cx_push(cg, seq, lower_native_expr(cg, mod, iter));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_node_t *chk =
            lower_iter_ver_entry(cg, seq, mod, node, iter, base, d);
        cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "for (int64_t %s = 0; %s", k, latch));
        cx_push(cg, seq, chk);
        cx_push(cg, seq,
                cx_textf(cg, "%s < %s->velo__len; %s += 1) {\n", k, d, k));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq,
                    cg_alloc_spelling(
                        cg, cg_alloc_bind(cg, var, varlen, vct, vsd, vlt), var,
                        varlen));
        }
        /* a key is a velo_cgstr * held in an int64 slot */
        cx_push(cg, seq,
                cx_textf(cg, " = (velo_cgstr *)%s->velo__keys[%s];\n", d, k));
        lower_for_dict_value_bind(cg, seq, mod, node, d, k);
        return seq;
    }
    if (ctype_of(iter) == CT_ARRAY) {
        /* `for x in <rank-1 Array/Tensor>` (ITER-ARRAY,
         * DEC-ITER-3): a synthetic index over axis 0 (`velo__shape[0]`, the
         * SAME field `len()` reads — not `velo__count`, which is the whole
         * block's element total and only agrees with axis 0 at rank 1), and
         * the element WIDENED through lower_list_elem_read's ARRAY arm
         * (the per-dtype accessor, never a slot). Iteration therefore
         * follows the view's LOGICAL order via velo_tensor_offset (folded
         * into velo_cgarray_get_f64/_i64's bounds check) rather than flat
         * storage order: a transposed or strided view's k-th element is at
         * `off + k*stride`, which is exactly what the accessor computes and
         * a flat scan of `velo__data` would get wrong the moment the view
         * is not contiguous. */
        char av[CG_FOR_TEMP_NAME_MAX];
        velo_mangle_for_temp(av, sizeof av, base, VELO_MANGLE_FOR_TEMP_A);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo_cgarray *%s = ", av));
        cx_push(cg, seq, lower_native_expr(cg, mod, iter));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "for (int64_t %s = 0; %s%s < %s->velo__shape[0]; "
                         "%s += 1) {\n",
                         k, latch, k, av, k));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq,
                    cg_alloc_spelling(
                        cg, cg_alloc_bind(cg, var, varlen, vct, vsd, vlt), var,
                        varlen));
        }
        cx_push(cg, seq, cx_text(cg, " = "));
        /* cx_copy_n, not cx_text: `av` is a stack buffer the caller frees, so
         * the container node must own its bytes. */
        cx_push(cg, seq,
                lower_list_elem_read(
                    cg, mod, iter,
                    cx_copy_n(cg, CX_TEXT, av, (uint32_t)strlen(av)), k));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        return seq;
    }
    if (ctype_of(iter) == CT_FILE) {
        /* `for line in f` (ITER-FILE): unlike every
         * other iterable here there is no length/index — the File's OWN read
         * cursor IS the loop's state (persists on the File object itself, not
         * in a synthetic index), so the termination test lives in the
         * CONDITION exactly like the lazy-generator pull above (a `while
         * (latch && step(...) == VALUE)`), not in a bound comparison. A read
         * ERROR faults (velo_cg_for_file_done latches velo__err), which the
         * latch conjunct then stops the loop on next test, matching every
         * other native loop's fault-stops-iteration convention — no `break`
         * needed. velo_cg_for_file_line reads the line the VM's FOR_ITER arm
         * reads (newline stripped), so the CRLF/blank-line/no-trailing-newline
         * edge cases cannot drift between the backends. */
        char fv[CG_FOR_TEMP_NAME_MAX];
        velo_mangle_for_temp(fv, sizeof fv, base, VELO_MANGLE_FOR_TEMP_F);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "struct velo_lang_file *%s = ", fv));
        cx_push(cg, seq, lower_native_expr(cg, mod, iter));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "for (; %s!velo_cg_for_file_done(%s, velo__err);) {\n",
                         latch, fv));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq,
                    cg_alloc_spelling(
                        cg, cg_alloc_bind(cg, var, varlen, vct, vsd, vlt), var,
                        varlen));
        }
        cx_push(
            cg, seq,
            cx_textf(cg, " = velo_cg_for_file_line(velo__arena, %s);\n", fv));
        return seq;
    }
    /* A Set[int]/Set[str] reuses the List storage (a deduped velo_list_i64),
     * so it iterates its elements exactly like a list — the element read below
     * casts a by-pointer element (a Set[str]'s velo_cgstr *) off its slot. */
    if (ctype_of(iter) == CT_LIST_I64 || ctype_of(iter) == CT_SET_I64 ||
        ctype_of(iter) == CT_SET_STR || ctype_of(iter) == CT_SET_STRUCT) {
        char lst[CG_FOR_TEMP_NAME_MAX];
        velo_mangle_for_temp(lst, sizeof lst, base, VELO_MANGLE_FOR_TEMP_LST);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo_list_i64 *%s = ", lst));
        cx_push(cg, seq, lower_native_expr(cg, mod, iter));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_node_t *chk =
            lower_iter_ver_entry(cg, seq, mod, node, iter, base, lst);
        cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "for (int64_t %s = 0; %s", k, latch));
        cx_push(cg, seq, chk);
        cx_push(cg, seq,
                cx_textf(cg, "%s < %s->velo__len; %s += 1) {\n", k, lst, k));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq,
                    cg_alloc_spelling(
                        cg, cg_alloc_bind(cg, var, varlen, vct, vsd, vlt), var,
                        varlen));
        }
        cx_push(cg, seq, cx_text(cg, " = "));
        /* cx_copy_n, not cx_text: `lst` is a stack buffer the caller frees, so
         * the container node must own its bytes. */
        cx_push(cg, seq,
                lower_list_elem_read(
                    cg, mod, iter,
                    cx_copy_n(cg, CX_TEXT, lst, (uint32_t)strlen(lst)), k));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        return seq;
    }
    if (ctype_of(iter) == CT_DICT_II || ctype_of(iter) == CT_DICT_STRUCT) {
        /* `for k in <dict>` binds each key in insertion order — an int-valued
         * key straight from the slot, a STRUCT key cast back to its pointer
         * (cg_slot_expr). */
        char d[CG_FOR_TEMP_NAME_MAX];
        velo_mangle_for_temp(d, sizeof d, base, VELO_MANGLE_FOR_TEMP_D);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo_cgdict_ii *%s = ", d));
        cx_push(cg, seq, lower_native_expr(cg, mod, iter));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_node_t *chk =
            lower_iter_ver_entry(cg, seq, mod, node, iter, base, d);
        cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "for (int64_t %s = 0; %s", k, latch));
        cx_push(cg, seq, chk);
        cx_push(cg, seq,
                cx_textf(cg, "%s < %s->velo__len; %s += 1) {\n", k, d, k));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq,
                    cg_alloc_spelling(
                        cg, cg_alloc_bind(cg, var, varlen, vct, vsd, vlt), var,
                        varlen));
        }
        {
            const struct velo_lang_type *kty =
                iter->rtype != NULL ? tsubst_resolve(iter->rtype->key) : NULL;
            char kslot[CG_SLOT_EXPR_MAX];
            char kread[CG_SLOT_EXPR_MAX];
            snprintf(kslot, sizeof kslot, "%s->velo__keys[%s]", d, k);
            cg_slot_expr(kread, sizeof kread, cg, ctype_of_type(kty), kty,
                         kslot);
            cx_push(cg, seq, cx_textf(cg, " = %s;\n", kread));
        }
        lower_for_dict_value_bind(cg, seq, mod, node, d, k);
        return seq;
    }
    if (ctype_of(iter) == CT_STRING) {
        /* `for c in <str>` binds each character as a fresh, NUL-terminated
         * 1-char string (a copy — see velo_cgstr_char), matching the
         * interpreters' per-char string so int(c)/float(c) don't over-read. */
        char s[CG_FOR_TEMP_NAME_MAX];
        velo_mangle_for_temp(s, sizeof s, base, VELO_MANGLE_FOR_TEMP_S);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo_cgstr *%s = ", s));
        cx_push(cg, seq, lower_native_expr(cg, mod, iter));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "for (int64_t %s = 0; %s%s < %s->velo__len; "
                         "%s += 1) {\n",
                         k, latch, k, s, k));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq,
                    cg_alloc_spelling(
                        cg, cg_alloc_bind(cg, var, varlen, vct, vsd, vlt), var,
                        varlen));
        }
        /* A BYTES iterable binds the byte as an int instead (design §4.7 —
         * type_is_bytes reader 3); binding_ctype gave the loop var CT_INT for
         * the same reason. */
        if (type_is_bytes(iter->rtype)) {
            cx_push(cg, seq,
                    cx_textf(cg, " = velo_cgstr_byte_at(%s, %s);\n", s, k));
            return seq;
        }
        cx_push(
            cg, seq,
            cx_textf(cg, " = velo_cgstr_char(velo__arena, %s, %s);\n", s, k));
        return seq;
    }

    size_t n = iter->items.count;
    const velo_ast_node_t *start_e = n == 1 ? NULL : iter->items.items[0];
    const velo_ast_node_t *stop_e = iter->items.items[n == 1 ? 0 : 1];
    const velo_ast_node_t *step_e = n == 3 ? iter->items.items[2] : NULL;
    char start[CG_FOR_TEMP_NAME_MAX];
    char stop[CG_FOR_TEMP_NAME_MAX];
    char step[CG_FOR_TEMP_NAME_MAX];
    char count[CG_FOR_TEMP_NAME_MAX];
    velo_mangle_for_temp(start, sizeof start, base, VELO_MANGLE_FOR_TEMP_START);
    velo_mangle_for_temp(stop, sizeof stop, base, VELO_MANGLE_FOR_TEMP_STOP);
    velo_mangle_for_temp(step, sizeof step, base, VELO_MANGLE_FOR_TEMP_STEP);
    velo_mangle_for_temp(count, sizeof count, base, VELO_MANGLE_FOR_TEMP_COUNT);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "int64_t %s = ", start));
    if (start_e != NULL) {
        cx_push(cg, seq, lower_native_expr(cg, mod, start_e));
    } else {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "int64_t %s = ", stop));
    cx_push(cg, seq, lower_native_expr(cg, mod, stop_e));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "int64_t %s = ", step));
    if (step_e != NULL) {
        cx_push(cg, seq, lower_native_expr(cg, mod, step_e));
    } else {
        cx_push(cg, seq, cx_text(cg, "1"));
    }
    cx_push(cg, seq, cx_text(cg, ";\n"));
    if (!range_step_pos_literal(iter)) {
        /* General path (any int step): a zero step faults. A known positive
         * literal step is non-zero, so the fast path skips the check. */
        cx_push(cg, seq, lower_range_step_zero_fault(cg, step));
    }
    /* The count is the VM's own velo_lang_irange_len (int_ops.h):
     * ceil of the span over |step| in the step's direction, else 0,
     * computed unsigned and clamped. Both paths emit the CALL, never a
     * formula -- the signed `(stop - start + step - 1) / step` would wrap
     * to <= 0 on a wide span (range(INT64_MIN, INT64_MAX, INT64_MAX) is 3
     * iterations), and its negative-step twin would negate an INT64_MIN
     * step. A zero step (faulted just above) counts 0, so the loop
     * body is skipped on the faulted path. int_ops.h is always included
     * (codegen_program.c). The loop var is start + k*step for either sign,
     * through the wrapping velo_lang_iadd / imul: on a wide
     * negative-step span `k * step` overflows int64 although the sum lands
     * in range (range(INT64_MAX, INT64_MIN, -INT64_MAX): k = 2), which the
     * raw signed form left to -fwrapv.
     * The resumable/coop walker (codegen_async_loop.c) and the generator
     * walker (codegen_async_gen.c) still step the persisted variable but
     * leave before an advance that would cross the stop
     * (emit_range_resumable_next, which both of them call), so
     * they run this count too. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg, "int64_t %s = velo_lang_irange_len(%s, %s, %s);\n",
                     count, start, stop, step));
    cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg, "for (int64_t %s = 0; %s%s < %s; %s += 1) {\n", k,
                     latch, k, count, k));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    {
        const velo_ast_node_t *vsd = NULL;
        const struct velo_lang_type *vlt = NULL;
        cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
        cx_push(cg, seq,
                cg_alloc_spelling(cg,
                                  cg_alloc_bind(cg, var, varlen, vct, vsd, vlt),
                                  var, varlen));
    }
    cx_push(cg, seq,
            cx_textf(cg, " = velo_lang_iadd(%s, velo_lang_imul(%s, %s));\n",
                     start, k, step));
    return seq;
}

/* @ref lower_range_step_zero_fault (codegen_stmt_internal.h). */
cx_node_t *
lower_range_step_zero_fault(cg_t *cg, const char *step)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(
        cg, seq,
        cx_textf(cg, "if (%s == 0 && *velo__err == VELO_SUCCESS) {\n", step));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgfault_kind(velo__err, "
                        "VELO_LANG_FAULT_RANGE_STEP_ZERO);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* Close a loop opened by lower_native_loop_open (the for body + the outer
 * block). */
static cx_node_t *
lower_native_loop_close(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

cx_node_t *
lower_native_for(cg_t *cg, uint16_t mod, struct sync_loop_ctx *frame,
                 const velo_ast_node_t *node)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *gcall = NULL;
    const velo_ast_node_t *lgen =
        node->flag ? NULL : native_gen_lazy_callee(node->b, &gcall);
    if (lgen != NULL) {
        /* The LAZY pull: a stack step-machine instance driven inline —
         * `{ velo_gen_g___I___t si = {0}; si.p = args...;
         *    while (velo_gen_g___I___step(&si, arena, ..., &v)
         *           == VELO_GEN_VALUE) { body } }`.
         * break/continue are plain C; the instance dies with the block (its
         * by-ref yields live in the threaded arena, so a held element survives
         * the loop). The fault latch guards the while exactly as every native
         * loop condition does.
         *
         * A FALLIBLE callee (`for v in g(...)!`) adds a per-site error
         * cgproto and a third outcome: the loop condition becomes an
         * explicit `== VELO_GEN_VALUE` (VELO_GEN_FAILED is truthy, so a
         * plain test would run the body on a garbage element), and the
         * PROPAGATE PATH sits after the loop — the consumer's error-exit
         * defers, then its own error exit. That is the native analog of the
         * VM's GEN_TRY_FAIL block, with one improvement the VM's per-vm_state
         * flag could not have: the flag is a PER-SITE LOCAL here, so nothing
         * has to clear it across calls. `break` leaves it unset, so the
         * propagate path correctly does nothing after a break. */
        bool fallible = cg_gen_is_fallible(lgen);
        if (VELO_LANG_GEN_REC_ON()) {
            /* The gen plan's STORAGE row: a C block local;
             * EAGER when a generator body is lowered as its collect / spawned
             * form, not as its step. */
            const velo_ast_node_t *body = cg->cur_native_task;
            velo_lang_gen_rec_event_t ev = {
                .kind = VELO_LANG_GEN_REC_SITE,
                .backend = VELO_LANG_GEN_REC_NATIVE,
                .decl = body,
                .node = node,
                .pc = -1,
                .storage = VELO_LANG_GEN_STORAGE_STACK,
                .eager = body != NULL && body->is_generator && !cg->in_gen_step,
                .slot = -1,
            };
            velo_lang_gen_rec_note(&ev);
        }
        cg_alloc_save_t gentry;
        cg_alloc_save(cg, &gentry);
        unsigned k = cg->match_seq++; /* unique instance/temp id */
        /* --trace-gen: an edge leaving this level names the instance. */
        frame->gen_k = k;
        frame->gen_decl = lgen;
        frame->gen_closes = velo_lang_gen_owes_close(lgen);
        /* this loop's INSTANCE scope (the FOR case decided
         * it and pushed it in this loop's frame). The mark opens the block,
         * BEFORE the instance's arguments are evaluated, so everything the
         * statement mints sits above it; the block's END rewinds it. */
        const struct sync_loop_ctx *gself = cg->sync_loop_chain;
        const char *inst_amark = gself != NULL ? gself->inst_amark : NULL;
        unsigned inst_rewind = gself != NULL ? gself->inst_rewind : 0;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, seq, lower_sync_scope_mark(cg, inst_amark));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cg_gen_name(cg, lgen));
        cx_push(cg, seq,
                cx_textf(cg,
                         VELO_MANGLE_JOINT_INTERNAL "t velo__gsi%u = {0};\n",
                         k));
        if (fallible) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "velo_cgproto velo__gerr%u = {0, (void *)0};\n",
                             k));
        }
        {
            /* Receiver + every bound argument, through the ONE pull-site
             * binder (kwargs and omitted defaults included), off the
             * UNWRAPPED call the classifier handed back. */
            char lv[32];
            snprintf(lv, sizeof lv, "velo__gsi%u.", k);
            /* A None receiver latches and falls to the loop's first
             * err check, which leaves before any pull. */
            cx_push(cg, seq, cg_gen_fill_params(cg, mod, gcall, lgen, lv, ""));
        }
        char tinst[32];
        snprintf(tinst, sizeof tinst, "(&velo__gsi%u)", k);
        {
            /* --trace-gen: the instance MINTS after its
             * arguments are bound -- never at the zero-init above -- the
             * VM's GEN_MAKE order. */
            char trec[48];
            snprintf(trec, sizeof trec, "&velo__gsi%u.velo__tr", k);
            /* Only when the binding did not fault (a None receiver, or a
             * faulting argument): the VM faults before GEN_MAKE's mint, so
             * nothing is minted there either. */
            bool tguard = cg->trace_gen && cg->native_has_fallible;
            if (tguard) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
                cg->indent++;
            }
            cx_push(cg, seq,
                    cg_gen_trace_mint(cg, lgen, trec, VELO_GEN_TRACE_LAZY,
                                      cg_gen_trace_parent(cg)));
            if (tguard) {
                cg->indent--;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "}\n"));
            }
        }
        /* THE TOP-LEVEL PULL'S OWN DEPTH (the VM's gen_pull is invoked for
         * EVERY pull — this OUTERMOST one included, since VELO_OP_GEN_NEXT and
         * GEN_COLLECT both call it — so its shared counter treats "how many
         * pulls are on the C stack right now" uniformly, whether the outermost
         * pull itself ever delegates or not. The delegation-site wrap in
         * emit_gen_branch only ever covers a pull made FROM WITHIN another
         * generator's own step; it never covers THIS site, the consumer's own
         * first pull of the chain. Without this wrap native undercounts by
         * exactly one level (the outermost), unlike the VM (which counts its
         * own outermost pull as level one).
         *
         * Restructured from `while (cond && step(...)) { body }` into an
         * explicit `for (;;) { ...; if (!ok) break; body }`: the step's
         * OUTCOME must be captured into a local BETWEEN the call and the
         * depth leave (leave() must run before the loop decides whether to
         * keep going), and a C loop CONDITION cannot sequence a
         * side-effecting leave() after its own call without a comma-
         * expression contortion. break/continue from the loop BODY (plain,
         * or a named `cont_label` goto) are unaffected either way — C's
         * break/continue target the nearest enclosing loop construct
         * regardless of whether it is spelled `while` or `for`. */
        {
            const velo_ast_node_t *vsd = NULL;
            const struct velo_lang_type *vlt = NULL;
            cg_ctype_t vct = binding_ctype(cg, node, &vsd, &vlt);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "for (;;) {\n"));
            cg->indent++;
            if (cg->native_has_fallible) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(
                    cg, seq,
                    cx_text(cg,
                            "if (*velo__err != VELO_SUCCESS) { break; }\n"));
                /* A program that pulls a generator DECLARES one, and
                 * program_has_generator is one of native_has_fallible's
                 * disjuncts, so this check is in fact always
                 * emitted here; the gate stays because the check
                 * references `velo__err`, which an infallible unit does not
                 * have. */
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (!velo_gen_depth_enter()) { "
                                    "velo_cgfault_kind(velo__err, "
                                    "VELO_LANG_FAULT_GEN_DEPTH); "));
                cx_push(cg, seq, cg_gen_trace_depth_fault(cg, lgen, tinst));
                cx_push(cg, seq, cx_text(cg, "break; }\n"));
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "velo_gen_outcome_t velo__gso%u = ", k));
            cx_push(cg, seq, cg_gen_name(cg, lgen));
            cx_push(cg, seq,
                    cx_textf(cg,
                             VELO_MANGLE_JOINT_INTERNAL
                             "step(&velo__gsi%u, velo__arena",
                             k));
            if (cg->native_has_files) {
                cx_push(cg, seq, cx_text(cg, ", velo__files"));
            }
            if (cg->native_has_channels) {
                cx_push(cg, seq, cx_text(cg, ", velo__chans"));
            }
            if (cg->native_has_sockets) {
                cx_push(cg, seq, cx_text(cg, ", velo__sockets"));
            }
            if (cg->native_has_fallible) {
                cx_push(cg, seq, cx_text(cg, ", velo__err"));
            }
            cx_push(cg, seq, cx_text(cg, ", &"));
            cx_push(
                cg, seq,
                cg_alloc_spelling(cg,
                                  cg_alloc_bind(cg, node->text, node->text_len,
                                                vct, vsd, vlt),
                                  node->text, node->text_len));
            if (fallible) {
                cx_push(cg, seq, cx_textf(cg, ", &velo__gerr%u", k));
            }
            cx_push(cg, seq, cx_text(cg, ");\n"));
            if (cg->native_has_fallible) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "velo_gen_depth_leave();\n"));
            }
            {
                /* --trace-gen: the pull's outcome -- a yield, or the
                 * instance's end (the VM's gen_pull arms + GEN_NEXT's
                 * release). */
                char tout[24];
                snprintf(tout, sizeof tout, "velo__gso%u", k);
                cx_push(cg, seq, cg_gen_trace_outcome(cg, lgen, tinst, tout));
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    fallible
                        ? cx_textf(cg,
                                   "if (velo__gso%u != VELO_GEN_VALUE) { "
                                   "break; }\n",
                                   k)
                        : cx_textf(cg, "if (!velo__gso%u) { break; }\n", k));
        }
        cx_push(cg, seq, lower_block_stmts_scoped(cg, mod, node->c));
        /* a needed `cont` label goes right before this
         * inner loop's own closing brace — falling through it (by ordinary
         * flow, or a goto from a nested loop) re-enters the loop's own top
         * (pulling the next element), exactly a continue for THIS loop.
         * cg->sync_loop_chain is THIS loop's own frame (pushed by the
         * VELO_AST_FOR case in lower_native_stmt_body before calling here). */
        if (cg->sync_loop_chain != NULL &&
            cg->sync_loop_chain->cont_label != NULL) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "%s:;\n", cg->sync_loop_chain->cont_label));
        }
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        if (fallible) {
            /* The PROPAGATE PATH. `velo__gerr<k>.velo__obj` is the discriminant
             * — the site's cgproto starts {0, NULL} and only a VELO_GEN_FAILED
             * step writes it, so a normal exhaustion and a `break` both leave
             * it NULL. Never the TAG: a tag of 0 is a real struct index (the
             * same reason velo_cgproto_ident_eq tests obj first). */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "if (velo__gerr%u.velo__obj != (void *)0) {\n",
                             k));
            cg->indent++;
            /* --trace-gen: the `!` leaves the enclosing lazy levels (the
             * failed instance itself already ended at its outcome). */
            cx_push(cg, seq, cg_gen_frame_levels_end(cg, node->b));
            const velo_ast_node_t *rec = cg_exit_rec_enter(cg, node->b);
            cx_push(cg, seq,
                    lower_exit_defers(cg, mod, cg_plan_exit(cg, node->b)));
            cg->exit_rec_key = rec;
            cx_push(cg, seq,
                    lower_eu_propagate_proto(cg, mod,
                                             cx_textf(cg, "velo__gerr%u", k)));
            if (cg->in_native_main_task) {
                /* The store above wrote velo__result; the run_fn leaves
                 * through terminate, exactly as the TRYPROP preamble does. */
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
            }
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        /* The instance's END: exhaustion and a raw `break;` both reach
         * here; a failed pull left through the propagate path above with its
         * error value's storage intact. The instance struct dies with the
         * block right after. */
        cx_push(
            cg, seq,
            lower_scope_rewind(cg, inst_rewind, inst_amark, NULL, NULL, node));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg_alloc_merge(cg, &gentry, &gentry);
        return seq;
    }
    /* The loop (var binding included) may run zero times. */
    cg_alloc_save_t entry;
    cg_alloc_save(cg, &entry);
    /* cg->sync_loop_chain is THIS loop's frame here (the FOR
     * case pushed it), so its rewind decision rides in with it. */
    const struct sync_loop_ctx *self = cg->sync_loop_chain;
    cx_push(cg, seq,
            lower_native_loop_open(cg, mod, node, node->b, node->text,
                                   node->text_len,
                                   self != NULL ? self->amark : NULL));
    cx_push(cg, seq, lower_block_stmts_scoped(cg, mod, node->c));
    /* same splice as the lazy-generator path above —
     * right before lower_native_loop_close's FIRST brace (the `for(...)`'s
     * own), so falling through runs its own `k += 1` advance and condition
     * re-test next. */
    if (self != NULL && self->cont_label != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "%s:;\n", self->cont_label));
    }
    /* The fall-through tail rewind: after the body's defers and the `cont`
     * label, before the C `for`'s advance. */
    if (self != NULL) {
        cx_push(cg, seq,
                lower_scope_rewind(cg, self->rewind, self->amark, NULL, NULL,
                                   self->node));
    }
    cx_push(cg, seq, lower_native_loop_close(cg));
    cg_alloc_merge(cg, &entry, &entry);
    return seq;
}

/* Build a comprehension directly into the target local @p tgt (a native list /
 * set / dict): init it empty, then loop the iterable, and for each item that
 * passes the optional filter, append / add / set the element. A multi-`for`
 * one (@p root under its `_flatten` joins, cg_comp_of) opens each level's
 * loop and filter inside the one before and appends the innermost element
 * straight into @p tgt: no list per level, and the element is stored at the
 * destination's element type. */
cx_node_t *
lower_native_comprehension(cg_t *cg, uint16_t mod, const velo_ast_node_t *root,
                           const char *tgt, uint32_t tgtlen)
{
    size_t flat = 0;
    const velo_ast_node_t *comp = cg_comp_of(root, &flat);
    if (comp == NULL || flat > CG_COMP_MAX_JOINS) {
        cg_fail(cg, root, VELO_CG_UNSUPPORTED,
                "a comprehension the gate did not admit reached the emitter");
        return cx_text(cg, "");
    }
    const velo_ast_node_t *top = comp; /* the built container's type */
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cg_alloc_spelling(cg, cg_alloc_use(cg, tgt, tgtlen), tgt, tgtlen));
    /* A str-element set / str-key dict builds a keyed body probed under the
     * str-key rules (velo_cgkeyed_str_ops, via velo_cgset_str_* /
     * velo_cgdict[_si]_*); the empty allocator is the same shape either way
     * (an empty int-slot body whose keyed columns the first add grows), but
     * the DICT case differs
     * in its C type (velo_cgdict vs velo_cgdict_ii). comp->a is the element
     * (set) / key (dict). */
    bool str_key_or_elem = ctype_of(comp->a) == CT_STRING;
    /* A struct-element set builds through its per-struct
     * velo_cgset_<S>___I___new / _add (value-dedup via __eq__), threading
     * arena+err. */
    bool comp_sstruct =
        comp->aux == VELO_AST_COMP_SET && ctype_of(comp) == CT_SET_STRUCT;
    /* A struct-KEYED dict comp builds through velo_cgdict_<S>___I___set (value-
     * dedup on the key's __eq__); its empty seed is a plain velo_cgdict_ii. */
    bool comp_dstruct =
        comp->aux == VELO_AST_COMP_DICT && ctype_of(comp) == CT_DICT_STRUCT;
    char comp_dsetfn[160];
    char comp_pargs[96]; /* the pool aliases the per-struct helpers thread */
    pool_args_string(cg, comp_pargs, sizeof comp_pargs);
    if (comp_dstruct) {
        dict_struct_helper_call(comp_dsetfn, sizeof comp_dsetfn, cg, comp,
                                "set");
    }
    char comp_newfn[160];
    char comp_addfn[160];
    char comp_stype[CG_CNAME_BUF_MAX];
    if (comp_sstruct) {
        set_struct_helper_call(comp_newfn, sizeof comp_newfn, cg, comp, "new");
        set_struct_helper_call(comp_addfn, sizeof comp_addfn, cg, comp, "add");
        (void)keyed_key_cdecl(cg, keyed_key_type(comp), comp_stype,
                              sizeof comp_stype);
    }
    if (comp_sstruct) {
        cx_push(cg, seq,
                cx_textf(cg, " = %svelo__arena, %svelo__err, (%s*)0, 0);\n",
                         comp_newfn, comp_pargs, comp_stype));
    } else {
        cx_push(
            cg, seq,
            cx_text(cg,
                    comp->aux == VELO_AST_COMP_SET
                        ? " = velo_cgset_new(velo__arena, (const int64_t *)0, "
                          "0);\n"
                    : comp->aux == VELO_AST_COMP_DICT
                        ? (str_key_or_elem
                               ? " = velo_cgdict_new(velo__arena, (velo_cgstr "
                                 "**)0, "
                                 "(const int64_t *)0, 0);\n"
                               /* CT_DICT_STRUCT seeds the same empty ii. */
                               : " = velo_cgdict_ii_new(velo__arena, (const "
                                 "int64_t "
                                 "*)0, (const int64_t *)0, 0);\n")
                        : " = velo_cglist_i64_new(velo__arena, (const int64_t "
                          "*)0, 0);\n"));
    }

    /* The comp var is a hoisted function local (renamed `x___C___<n>` by the
     * parser, so it is its own — see collect_locals),
     * so do not re-declare it here. */
    uint64_t filtered = 0; /* bit i: level i opened a filter's block */
    for (size_t i = 0; i <= flat; i++) {
        if (i > 0) {
            comp = comp->a; /* the next level of a multi-`for` one */
        }
        cx_push(cg, seq,
                lower_native_loop_open(cg, mod, comp, comp->c, comp->text,
                                       comp->text_len, /*amark=*/NULL));
        if (comp->items.count >= 1) {
            filtered |= (uint64_t)1 << i;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if ("));
            cx_push(
                cg, seq,
                cx_unparen(lower_native_expr(cg, mod, comp->items.items[0])));
            cx_push(cg, seq, cx_text(cg, ") {\n"));
            cg->indent++;
        }
    }
    /* A comprehension inside the element (cg_comp_hoists, the gate's
     * native_comp_level_ok) is built each iteration ahead of it. */
    const velo_ast_node_t *ehs[CG_MAX_COMP_HOISTS];
    int nehs =
        cg_comp_of(comp->a, NULL) != NULL ? 0 : cg_comp_elem_hoists(comp, ehs);
    if (nehs < 0) {
        cg_fail(cg, comp->a, VELO_CG_UNSUPPORTED,
                "internal: a comprehension element the gate did not admit");
        return cx_text(cg, "");
    }
    /* A word element whose built-ahead comprehensions are all the pass
     * mints (velo_lang_comp_elem_mints_only_comps) rewinds them each pass:
     * the word is computed into a temp, the arena rewound to the pass's
     * mark, and only then stored, so the target's growth lands after the
     * rewind. */
    unsigned erw = 0;
    bool erewind =
        nehs > 0 && comp->aux == VELO_AST_COMP_LIST && native_uses_arena(cg) &&
        velo_lang_comp_elem_mints_only_comps(comp->a, tsubst_resolve);
    if (erewind) {
        erw = cg->comp_hoist_seq++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_arena_mark_t velo__cpm%u = "
                         "velo_arena_mark(velo__arena);\n",
                         erw));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "int64_t velo__cpv%u = 0;\n", erw));
    }
    /* `[f(x)! for …]`: the element's `!` is hoisted here, inside the
     * innermost loop, and the element reads its ok half. */
    const velo_ast_node_t *eprop = comp_elem_tryprop(cg, mod, comp);
    const velo_ast_node_t *saved_tp_node = cg->tryprop_subst_node;
    const char *saved_tp_name = cg->tryprop_subst_name;
    if (eprop != NULL) {
        unsigned k = 0;
        cx_push(cg, seq, lower_eu_tryprop_preamble(cg, mod, eprop, &k));
        char tbuf[40];
        int tn = snprintf(tbuf, sizeof tbuf, "velo__eu%u.velo__ok", k);
        cg->tryprop_subst_node = eprop;
        cg->tryprop_subst_name = cx_intern(cg, tbuf, tn > 0 ? (uint32_t)tn : 0);
    }
    int emark = hoist_comprehensions_open(cg, mod, seq, ehs, nehs);
    cx_push(cg, seq, cx_indent(cg));
    if (erewind) {
        cx_push(cg, seq, cx_textf(cg, "velo__cpv%u = ", erw));
        cx_push(cg, seq, lower_container_store(cg, mod, comp, comp->a, NULL));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        hoist_comprehensions_close(cg, seq, nehs, emark);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "if (%s1) {\n", cg_latch_conjunct(cg)));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "velo_arena_rewind(velo__arena, velo__cpm%u);\n",
                         erw));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_append(velo__arena, "));
        cx_push(
            cg, seq,
            cg_alloc_spelling(cg, cg_alloc_use(cg, tgt, tgtlen), tgt, tgtlen));
        cx_push(cg, seq, cx_textf(cg, ", velo__cpv%u);\n", erw));
        for (int k = 0; k < 2; k++) {
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
    } else if (comp->aux == VELO_AST_COMP_SET) {
        /* A struct element dedups by VALUE via its __eq__
         * (velo_cgset_<S>___I___add, threading arena+err); a str element by the
         * keyed probe under the str-key rules (velo_cgset_str_add,
         * velo_cgkeyed_str_ops); an int/bool/enum element by its int64 slot
         * (velo_cgset_add). */
        if (comp_sstruct) {
            cx_push(cg, seq,
                    cx_textf(cg, "%svelo__arena, %svelo__err, ", comp_addfn,
                             comp_pargs));
        } else {
            cx_push(cg, seq,
                    cx_text(cg, str_key_or_elem
                                    ? "velo_cgset_str_add(velo__arena, "
                                    : "velo_cgset_add(velo__arena, "));
        }
        cx_push(
            cg, seq,
            cg_alloc_spelling(cg, cg_alloc_use(cg, tgt, tgtlen), tgt, tgtlen));
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, cg_seq_key(cg, mod, top, comp->a).value);
        cx_push(cg, seq, cx_text(cg, ");\n"));
    } else if (comp->aux == VELO_AST_COMP_DICT) {
        /* A str KEY inserts into a velo_cgdict (value-compared keys); an int
         * key into a velo_cgdict_ii. The value slot store is identical
         * (int/float/ bool/enum as-is, a str pointer as int64).
         *
         * SEQUENCED: the key and value must not lower as
         * two independent C call arguments against the VM's fixed
         * left-to-right source order (compiler.c's COMPREHENSION arm:
         * `compile_expr(node->a); compile_expr(node->b)`) -- the direct
         * per-iteration sibling of the dict LITERAL's own k/v sequencing
         * (`ditems`), since a comprehension's insert is
         * built here rather than through the literal's arm. The value's
         * item is the slot-packed CT_INT shape a dict literal's value uses.
         * This call is emitted once as TEXT inside the loop body, but it still
         * lowers within the enclosing LET statement's own arg-sequencing window
         * (lower_native_stmt), so the hoisted temp's declaration lands once,
         * above the loop, and its comma-assignment re-runs every iteration --
         * exactly like any other call sequenced inside a while/if body. */
        const velo_ast_node_t *cval = comp->b;
        cg_seq_item_t cditems[2] = {
            cg_seq_key(cg, mod, top, comp->a),
            {cval, lower_container_store(cg, mod, comp, cval, NULL), CT_INT,
             NULL, NULL},
        };
        cx_node_t *cdpre = NULL;
        if (!cg_seq_group(cg, comp, cditems, 2, &cdpre)) {
            return cx_text(cg, "");
        }
        /* Build the call as an EXPRESSION (no trailing ";\n" yet) so
         * cg_seq_finish can wrap it in `(pre, call)` exactly like every
         * other sequenced site -- this arm's own trailing ";\n" is appended
         * after, same as an ordinary sequenced expression statement. */
        cx_node_t *callexpr = cx_seq(cg);
        cx_push(cg, callexpr,
                comp_dstruct
                    ? cx_textf(cg, "%svelo__arena, %svelo__err, ", comp_dsetfn,
                               comp_pargs)
                    : cx_text(cg, str_key_or_elem
                                      ? "velo_cgdict_set(velo__arena, "
                                      : "velo_cgdict_ii_set(velo__arena, "));
        cx_push(
            cg, callexpr,
            cg_alloc_spelling(cg, cg_alloc_use(cg, tgt, tgtlen), tgt, tgtlen));
        cx_push(cg, callexpr, cx_text(cg, ", "));
        cx_push(cg, callexpr, cditems[0].value);
        cx_push(cg, callexpr, cx_text(cg, ", "));
        cx_push(cg, callexpr, cditems[1].value);
        cx_push(cg, callexpr, cx_text(cg, ")"));
        cx_push(cg, seq, cg_seq_finish(cg, cdpre, callexpr));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    } else if (cg_comp_of(comp->a, NULL) != NULL) {
        /* A NESTED comprehension element (XG2): build the inner list into
         * a block-scoped TEMP each outer iteration, then append its
         * pointer as the slot value — exactly the value a nested list
         * literal appends. Only the temp is block-scoped: the inner
         * comp's loop VAR is a hoisted function local (collect_locals hoists
         * the whole element chain) under the parser's per-comprehension
         * rename, so it shares no slot with an outer binding,
         * on the VM either. (A first cut block-scoped the C variable alone
         * while the VM still shared the slot, and shipped two silent
         * divergences and a UB read -- one rule in the FRONT END is what
         * keeps the backends together; nested_comp_shared_slot pins it.)
         * Deeper nesting re-enters this arm with a fresh velo__icomp<N>. */
        unsigned icomp = cg->icomp_seq++;
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "velo_list_i64 *velo__icomp%u = NULL;\n", icomp));
        char icname[32];
        int icn_len = snprintf(icname, sizeof icname, "velo__icomp%u", icomp);
        /* INTERNED, not the stack buffer: the cx tree serializes after
         * this frame is gone, and the spelling nodes keep the POINTER
         * (the stray-0xFF garbage the first cut emitted). */
        const char *icn = cx_intern(cg, icname, (uint32_t)icn_len);
        cx_push(cg, seq,
                lower_native_comprehension(cg, mod, comp->a, icn,
                                           (uint32_t)icn_len));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_append(velo__arena, "));
        cx_push(
            cg, seq,
            cg_alloc_spelling(cg, cg_alloc_use(cg, tgt, tgtlen), tgt, tgtlen));
        cx_push(cg, seq, cx_textf(cg, ", (int64_t)velo__icomp%u);\n", icomp));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_append(velo__arena, "));
        cx_push(
            cg, seq,
            cg_alloc_spelling(cg, cg_alloc_use(cg, tgt, tgtlen), tgt, tgtlen));
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, lower_container_store(cg, mod, comp, comp->a, NULL));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
    if (!erewind) {
        hoist_comprehensions_close(cg, seq, nehs, emark);
    }
    cg->tryprop_subst_node = saved_tp_node;
    cg->tryprop_subst_name = saved_tp_name;
    for (size_t i = flat + 1; i-- > 0;) {
        if ((filtered >> i) & 1u) {
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        cx_push(cg, seq, lower_native_loop_close(cg));
    }
    return seq;
}
