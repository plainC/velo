/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_expr_core.c
 * @brief VM compiler: the per-kind expression switch.
 *
 * compile_expr_core lowers one expression node to bytecode; a call goes to
 * compile_call_expr (compiler_expr_call.c).
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_enum_mask (@flags bounded `~`) */
#include "velo/lang/bytecode.h"
#include "velo/lang/compiler_internal.h"
#include "velo/lang/dtype.h"     /* VELO_TENSOR_MAX_RANK (the shape bound) */
#include "velo/lang/exit_plan.h" /* every escape's obligations */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/placement.h"    /* velo_lang_spawn_placement */
#include "velo/lang/shared_lower.h" /* velo_lang_type_is_shared, ... */
#include "velo/lang/string.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* Fold the enum member ATTR @p node of enum @p ed to the member's int
 * constant. NULL @p ed (a missing checker stamp) or a missing member is an
 * internal error (the checker guarantees both). */

static void
emit_enum_member(compiler_t *co, const velo_ast_node_t *ed,
                 const velo_ast_node_t *node)
{
    if (ed == NULL) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "enum member has no checker stamp");
        return;
    }
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        if (m->text_len == node->text_len &&
            memcmp(m->text, node->text, node->text_len) == 0) {
            emit(co, VELO_OP_CONST,
                 add_const(co, velo_lang_int(m->ival), VELO_LT_ENUM));
            return;
        }
    }
    co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "enum has no such member");
}

/* A chain operand's slot meaning "read the operand again": a local name,
 * which nothing a later operand or link runs can rebind. */
#define CHAIN_REREAD (-2)

/* A comparison chain `a < b == c` (VELO_AST_CHAIN, linked by the checker):
 * each operand a link references is evaluated once, left to right, into a
 * temp -- or, a local name, read where the link reads it -- and comparison i
 * runs right after its right operand; the first false one ends the chain
 * with False. A literal operand is cloned into its links, so it has no
 * temp. */
static void
compile_chain(compiler_t *co, const velo_ast_node_t *node)
{
    if (!velo_ast_chain_linked(node)) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "comparison chain has no links (type-check before "
                "compiling)");
        return;
    }
    size_t n = (size_t)node->aux;
    uint32_t refs = velo_ast_chain_refs(node);
    int slots[VELO_AST_CHAIN_MAX + 1];
    int jfalse[VELO_AST_CHAIN_MAX];
    const velo_ast_node_t *saved_node = co->chain_node;
    const int *saved = co->chain_slots;
    for (size_t k = 0; k <= n && !co->failed; k++) {
        slots[k] = -1;
        if ((refs >> k) & 1U) {
            const velo_ast_node_t *e = node->items.items[k];
            if (e->kind == VELO_AST_IDENT &&
                local_get(co, e->text, e->text_len) >= 0) {
                slots[k] = CHAIN_REREAD;
            } else {
                compile_expr(co, e);
                slots[k] = local_temp(co, e->rtype);
                if (slots[k] < 0) {
                    return; /* OOM (co->failed set) */
                }
                emit_store(co, slots[k]);
            }
        }
        if (k == 0) {
            continue;
        }
        co->chain_node = node;
        co->chain_slots = slots;
        compile_expr(co, node->items.items[n + k]);
        co->chain_node = saved_node;
        co->chain_slots = saved;
        jfalse[k - 1] = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, 0);
    }
    if (co->failed) {
        return;
    }
    emit(co, VELO_OP_CONST, add_const_bool(co, true));
    int jend = emit(co, VELO_OP_JUMP, 0);
    for (size_t i = 0; i < n; i++) {
        patch_jump(co, jfalse[i]); /* every failed comparison lands here */
    }
    emit(co, VELO_OP_CONST, add_const_bool(co, false));
    patch_jump(co, jend);
}

/* `a == b` / `a != b` with a `T | None` side (DEC-OPT-8): both operands as
 * optional cells (a T or None WIDENs), compared by EQ_OPT on the payload's
 * kind. */
static void
compile_optional_eq(compiler_t *co, const velo_ast_node_t *node)
{
    const velo_ast_node_t *on =
        node_slot_kind(node->a) == VELO_LT_OPTIONAL ? node->a : node->b;
    const velo_lang_type_t *ot = cc_resolve_tvar(on->rtype);
    velo_lang_type_kind_t pk =
        velo_lang_slot_kind_of_type(cc_resolve_tvar(ot->elem));
    compile_expr(co, node->a);
    emit_widen_to(co, pushed_value_kind(node->a), VELO_LT_OPTIONAL);
    compile_expr(co, node->b);
    emit_widen_to(co, pushed_value_kind(node->b), VELO_LT_OPTIONAL);
    emit(co, VELO_OP_EQ_OPT, VELO_EQ_OPT_ARG(pk, node->op == VELO_TOK_NE));
}

/* `a == b` / `a != b` on a sum whose `==` is STRUCTURAL
 * (velo_ast_sum_eq_pair): both operands as sum cells (a variant struct
 * WIDENs), compared by EQ_SUM. */
static bool
compile_sum_eq(compiler_t *co, const velo_ast_node_t *node)
{
    if ((node->op != VELO_TOK_EQ && node->op != VELO_TOK_NE) ||
        node->a->kind == VELO_AST_NONE || node->b->kind == VELO_AST_NONE ||
        velo_ast_sum_eq_pair(cc_resolve_tvar(node->a->rtype),
                             cc_resolve_tvar(node->b->rtype)) == NULL) {
        return false;
    }
    compile_expr(co, node->a);
    emit_widen_to(co, pushed_value_kind(node->a), VELO_LT_SUM);
    compile_expr(co, node->b);
    emit_widen_to(co, pushed_value_kind(node->b), VELO_LT_SUM);
    emit(co, VELO_OP_EQ_SUM, node->op == VELO_TOK_NE ? 1 : 0);
    return true;
}

/* Whether @p n's recorded type is a `T | None` over a pointer payload (the
 * payload's descriptor marked `nullable`, slot 0 = None). */
static bool
node_is_nullable(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar(n != NULL ? n->rtype : NULL);
    return t != NULL && t->nullable;
}

/* `a == b` / `a != b` with a pointer-payload `T | None` side (DEC-OPT-8):
 * both operands stay one pointer slot each (None is slot 0), compared by
 * EQ_OPT_PTR on the payload's kind. */
static void
compile_optional_ptr_eq(compiler_t *co, const velo_ast_node_t *node)
{
    const velo_ast_node_t *on = node_is_nullable(node->a) ? node->a : node->b;
    velo_lang_type_kind_t pk = (velo_lang_type_kind_t)node_slot_kind(on);
    compile_expr(co, node->a);
    compile_expr(co, node->b);
    emit(co, VELO_OP_EQ_OPT_PTR, VELO_EQ_OPT_ARG(pk, node->op == VELO_TOK_NE));
}

/* ELEMENTWISE TENSOR ARITHMETIC `a <top> b` where at least one operand is a
 * tensor: a NEW tensor, so it cannot ride the scalar path at all — no operand
 * coercion, and the opcode allocates. The checker proved both sides are one
 * type (or one is a number), so one operand's kind decides. ONE copy, read by
 * the binary operators and by the `maximum` / `minimum` methods.
 *
 * TENSOR-SCALAR BROADCAST. Both operands are compiled IN SOURCE ORDER — the
 * scalar side may be any expression, so its evaluation must not be moved — and
 * the opcode's operand carries which side the scalar was on, because `-` and
 * `/` do not commute. The int scalar of a FLOAT chain is widened here, by the
 * same trailing I2F the scalar arithmetic path uses, so the kernel wrapper
 * reads one field of the value and never its tag.
 *
 * A BOOL scalar gets its own B2I first, UNCONDITIONALLY — the kernel wrapper
 * (velo_lang_array_binop_scalar) reads the value through .as.i or .as.f, never
 * .as.b, so a bool operand must leave the stack as an int before it reaches
 * TENSOR_BINOP_SCALAR even on an integer-dtype tensor, where `widen` below is
 * false.
 *
 * PRESENTLY A NO-OP ON THIS VALUE REPRESENTATION (proven by
 * deleting both emits: test_lang_codegen stayed 1160/1160 green) — every
 * velo_lang_value_t is zero-filled at construction (velo_lang_bool, value.h)
 * and nothing ever writes .as.b in place, so .as.i already reads the same 0/1
 * union bytes `bool` occupies. It is still the CORRECT, defensive spelling:
 * the de-box ladder plans to shrink this union, which is exactly the change
 * that would turn a missing B2I here from harmless into a live miscompile. Do
 * not remove it as "dead". */
void
compile_tensor_binop(compiler_t *co, const velo_ast_node_t *a,
                     const velo_ast_node_t *b, int top)
{
    bool a_arr = node_type_kind(a) == VELO_LT_ARRAY;
    bool b_arr = node_type_kind(b) == VELO_LT_ARRAY;
    if (a_arr && b_arr) {
        compile_expr(co, a);
        compile_expr(co, b);
        if (!co->failed) {
            emit(co, VELO_OP_TENSOR_BINOP, top);
        }
        return;
    }
    {
        const velo_ast_node_t *tn_node = a_arr ? a : b;
        const velo_ast_node_t *sc_node = a_arr ? b : a;
        bool flt = tn_node->rtype != NULL &&
                   velo_dtype_class((velo_dtype_t)tn_node->rtype->dtype) ==
                       VELO_DTYPE_CLASS_FLOAT;
        bool sc_bool = node_is_bool(sc_node);
        bool widen = flt && (node_is_int(sc_node) || sc_bool);
        compile_expr(co, a);
        if (!a_arr) {
            if (sc_bool) {
                emit(co, VELO_OP_B2I, 0);
            }
            if (widen) {
                emit(co, VELO_OP_I2F, 0);
            }
        }
        compile_expr(co, b);
        if (a_arr) {
            if (sc_bool) {
                emit(co, VELO_OP_B2I, 0);
            }
            if (widen) {
                emit(co, VELO_OP_I2F, 0);
            }
        }
        if (!co->failed) {
            /* the scalar's class after the widen above: float on a
             * float-class tensor, else int */
            emit(co, VELO_OP_TENSOR_BINOP_SCALAR,
                 VELO_TENSOR_SCALAR_ARG(top, a_arr, flt));
        }
    }
}

void
compile_expr_core(compiler_t *co, const velo_ast_node_t *node)
{
    switch (node->kind) {
    case VELO_AST_TRYPROP: {
        /* postfix `e !` — if the value is one of e's ERROR variants, run the
         * error-exit defers and return it (propagation); else the value IS
         * the ok result. The error set comes from the checker's recorded
         * type (the VM compiles after velo_lang_typecheck_types); the tag
         * test is VELO_OP_MATCH_TYPE, the sum-pattern machinery. */
        compile_expr(co, node->a);
        if (co->failed) {
            return;
        }
        const struct velo_lang_type *ut = node->a->rtype;
        if (ut == NULL || ut->kind != VELO_LT_ERRUNION || ut->sdecl == NULL) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "'!' requires the recorded fallible type (compile with "
                    "the checker)");
            return;
        }
        int slot = local_temp(co, ut); /* the whole `T ! E` value */
        if (co->failed) {
            return;
        }
        emit_widen_to(co, pushed_value_kind(node->a), local_kind(co, slot));
        emit_store(co, slot);
        const velo_ast_node_t *err = ut->sdecl;
        size_t nvar = err->kind == VELO_AST_SUM_DECL ? err->items.count : 1;
        for (size_t i = 0; i < nvar && !co->failed; i++) {
            const velo_ast_node_t *sdecl = err;
            if (err->kind == VELO_AST_SUM_DECL) {
                const velo_ast_node_t *v = err->items.items[i];
                /* The variant's own decl, stamped where the checker minted
                 * the union: by name, an imported `mx.A` read
                 * in a module with its own `A` resolved to the wrong one. */
                sdecl = co->checked
                            ? v->resolved_decl
                            : co_struct_lookup(co, v->text, v->text_len);
                if (sdecl == NULL) {
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                            "unknown error struct '%.*s'", (int)v->text_len,
                            v->text);
                    return;
                }
            }
            int di = add_sdecl(co, sdecl);
            if (co->failed) {
                return;
            }
            emit_load(co, slot);
            emit(co, VELO_OP_MATCH_TYPE, VELO_MATCH_TYPE_ARG(di, true));
            int next = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, 0);
            /* it IS this error: propagate — the same edge sequence a `fail`
             * emits (the union, two slots, into the task's own union return;
             * a GENERATOR returns the bare error struct, as its `fail`
             * does, so the cell is narrowed first).
             */
            emit_load(co, slot);
            if (co->chunk->is_generator) {
                emit(co, VELO_OP_NARROW, (int32_t)VELO_LT_STRUCT);
            }
            /* A `!` inside a Domain is a return edge out of the block, so it
             * closes the block first — the ban this replaced existed for
             * exactly that. Parking here is safe mid-expression: the error
             * value LOADed above rides the heap-resident operand stack. */
            /* S0 recorder: one emission of this `!`'s edge per variant. */
            const velo_ast_node_t *rec = exit_rec_enter(co, node);
            const velo_lang_exit_t *x = plan_exit(co, node);
            emit_propagate_gen_frees(co, x);
            emit_exit_obs(co, x, node);
            co->exit_rec_key = rec;
            if (co->failed) {
                return;
            }
            emit_return(co);
            patch_jump(co, next);
        }
        /* The ok value: the SAME slot, read as the ok half -- the unwrap
         * (LOAD_W + NARROW): the cell's payload is the bare
         * ok value, the tests above having proved it is no error.
         *
         * A `None ! E` call has no ok value to unwrap: push the one-slot None
         * the expression's static type says it pushes. Loading the slot
         * left the TWO-slot cell where every reader (the statement's POP
         * above all) expects one slot -- emit_load_as declines to NARROW to
         * NONE -- which the Debug kind walk aborts on and a Release build
         * mis-pops (found while writing the `cuda` module). */
        if (type_slot_kind(ut->elem) == (velo_vm_kind_t)VELO_LT_NONE) {
            emit(co, VELO_OP_CONST, add_const_none(co));
            return;
        }
        emit_load_as(co, slot, type_slot_kind(ut->elem));
        return;
    }
    case VELO_AST_INT: {
        velo_lang_value_t v;
        /* BACKSTOP: the checker rejects an out-of-range decimal
         * literal at compile time, so this is unreachable for a checked
         * program; kept loud rather than deleted. */
        if (!const_int(node->text, node->text_len, &v)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "invalid integer literal");
            return;
        }
        emit(co, VELO_OP_CONST, add_const(co, v, VELO_LT_INT));
        return;
    }
    case VELO_AST_FLOAT: {
        velo_lang_value_t v;
        if (!const_float(node->text, node->text_len, &v)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "invalid float literal");
            return;
        }
        emit(co, VELO_OP_CONST, add_const(co, v, VELO_LT_FLOAT));
        return;
    }
    case VELO_AST_CHAR: {
        /* A char literal is its Unicode code point, int-represented (the static
         * type char makes str()/compare treat it as a char). The parser already
         * validated the one-code-point rule. */
        int64_t cp;
        if (!velo_lang_parse_char_literal(node->text, node->text_len, &cp)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "invalid char literal");
            return;
        }
        emit(co, VELO_OP_CONST, add_const_int(co, cp));
        return;
    }
    case VELO_AST_BOOL:
        emit(co, VELO_OP_CONST, add_const_bool(co, node->flag));
        return;
    case VELO_AST_NONE:
        emit(co, VELO_OP_CONST, add_const_none(co));
        return;
    case VELO_AST_STRING: {
        int idx = add_str_lit(co, node->text, node->text_len);
        if (!co->failed) {
            emit(co, VELO_OP_MAKE_STRING, idx);
        }
        return;
    }
    case VELO_AST_BYTES: {
        /* A bytes literal: decoded by the shared bytes decoder
         * into (bytes, len) — an embedded NUL survives, as a str's does — and
         * minted by the SAME MAKE_STRING the str literal uses: one runtime
         * object, a distinct static type. The parser validated the
         * body, so a decode failure here is OOM. */
        char *bytes = NULL;
        size_t n = 0;
        const char *why = NULL;
        if (!velo_lang_bytes_unescape(node->text, node->text_len, &bytes, &n,
                                      &why)) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return;
        }
        int idx = store_str_lit(co, bytes, n);
        if (!co->failed) {
            emit(co, VELO_OP_MAKE_STRING, idx);
        }
        return;
    }
    case VELO_AST_FSTRING:
        /* Desugared to str()-concat by the parser; never reached. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: f-string not lowered");
        return;
    case VELO_AST_DURATION: {
        velo_lang_value_t v;
        if (!const_duration(node->text, node->text_len, &v)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "invalid duration literal");
            return;
        }
        emit(co, VELO_OP_CONST,
             add_const(co, v, VELO_LT_INT)); /* whole milliseconds */
        return;
    }
    case VELO_AST_IDENT: {
        /* The row the checker's recorded kind names (local_get_kind). A
         * read of a proved-present `T | None` cell is typed T but reads the
         * optional's own row (emit_load_as NARROWs it): an inferred local
         * retyped to T on another path has a T row this path never wrote. A
         * null-niche payload's optional is the payload's own row, so only a
         * cell optional has an OPTIONAL row to find. */
        int slot = velo_ast_read_unwraps(node) && node->rtype != NULL &&
                           !velo_lang_type_rides_null_niche(
                               cc_resolve_tvar(node->rtype))
                       ? local_get_kind(co, node->text, node->text_len,
                                        VELO_LT_OPTIONAL)
                       : -1;
        if (slot < 0 || local_kind(co, slot) != VELO_LT_OPTIONAL) {
            slot = local_get_kind(co, node->text, node->text_len,
                                  node_slot_kind(node));
        }
        if (slot < 0) {
            /* A bare task name used as a value -> a capture-less function. The
             * task is never generic here: the checker rejects a generic
             * task-as- value (it has no concrete instantiation to specialize),
             * so this fn is a single non-generic slot. */
            int fn =
                TASK_FN(co, node, fn_lookup(co, node->text, node->text_len));
            if (fn >= 0) {
                if (need_value_record(co, fn, node)) {
                    emit(co, VELO_OP_MAKE_CLOSURE, (fn << 8) | 0);
                }
                return;
            }
            co_fail(co, VELO_ERROR_LANG_NAME, node, "unbound name '%.*s'",
                    (int)node->text_len, node->text);
            return;
        }
        emit_load_as(co, slot, node_slot_kind(node));
        return;
    }
    case VELO_AST_LAMBDA:
        compile_lambda(co, node);
        return;
    case VELO_AST_COND: {
        /* `X if C else Y`: <cond>; JIF Lelse; <then>; JUMP Lend;
         * Lelse: <else>; Lend: — the SAME cond/then/else jump shape
         * VELO_AST_IF uses (compile_stmt_core, compiler_stmt.c), except both
         * arms are VALUE expressions (compile_expr, not compile_block — an
         * expression arm cannot itself be a defer scope) and there is no elif
         * chain to recurse into. Exactly one of the two arms ever runs and
         * pushes exactly one value, so the stack carries one net value either
         * way — no opcode new to the VM, no boxing: the checker's static
         * type_join already picked the ONE type both arms share, or the
         * expected type (cond_expected_type); each arm is pushed
         * as-is, which a sum/protocol slot takes unchanged. */
        compile_expr(co, node->a);
        if (co->failed) {
            return;
        }
        int jf = emit_jump_if_false(co, 0); /* -> Lelse */
        compile_expr(co, node->b);          /* the 'then' value */
        if (co->failed) {
            return;
        }
        /* Each arm into the JOINED kind: a bare variant arm
         * of a sum-typed conditional gains its tag, so both edges reach Lend
         * at one width. */
        emit_widen_to(co, pushed_value_kind(node->b), node_slot_kind(node));
        int jend = emit(co, VELO_OP_JUMP, 0); /* -> Lend, skipping 'else' */
        patch_jump(co, jf);                   /* Lelse */
        compile_expr(co, node->c);            /* the 'else' value */
        if (co->failed) {
            return;
        }
        emit_widen_to(co, pushed_value_kind(node->c), node_slot_kind(node));
        patch_jump(co, jend); /* Lend */
        return;
    }
    case VELO_AST_UNARY:
        if (node->op == VELO_TOK_KW_NOT) {
            /* `not x` -> the negation of a BOOL (bool-only since the
             * truthiness removal): x; JIF Ltrue; CONST false; JUMP end;
             * Ltrue: CONST true; end:. */
            compile_expr(co, node->a);
            int jf = emit_jump_if_false(co, 0);
            emit(co, VELO_OP_CONST, add_const_bool(co, false));
            int jend = emit(co, VELO_OP_JUMP, 0);
            patch_jump(co, jf); /* Ltrue */
            emit(co, VELO_OP_CONST, add_const_bool(co, true));
            patch_jump(co, jend); /* end */
            return;
        }
        compile_expr(co, node->a);
        bool int_operand = node_is_int(node->a);
        bool bool_operand = node_is_bool(node->a);
        /* A bool operand widens to its int value (B2I) and then uses the typed
         * int op, so unary '-'/'~' never needs a runtime tag dispatch. A
         * statically int/float operand goes straight to its typed op; anything
         * else (only an un-monomorphized type var, which never reaches the VM
         * once the generic-arithmetic bodies monomorphize) has no typed op and
         * is a compile error, mirroring compile_binary. */
        if (node->op == VELO_TOK_TILDE) {
            /* `~f` on a `@flags` enum is the BOUNDED complement: the checker
             * typed it in the enum, so confine the raw complement to the
             * members' bit universe — BITNOT then AND with the enum's mask
             * (velo_ast_enum_mask, the one mask definition both backends
             * emit from). */
            if (node_is_enum(node->a)) {
                const velo_lang_type_t *t = cc_resolve_tvar(node->a->rtype);
                emit(co, VELO_OP_BITNOT_INT, 0);
                emit(co, VELO_OP_CONST,
                     add_const_int(
                         co, velo_ast_enum_mask(t != NULL ? t->sdecl : NULL)));
                emit(co, VELO_OP_BITAND_INT, 0);
                return;
            }
            if (bool_operand) {
                emit(co, VELO_OP_B2I, 0);
            } else if (!int_operand) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "no typed opcode: unary '~' operand has no recorded "
                        "static type");
                return;
            }
            emit(co, VELO_OP_BITNOT_INT, 0);
            return;
        }
        if (node->op == VELO_TOK_PLUS) {
            /* Identity on a number; a bool widens to its int value. */
            if (bool_operand) {
                emit(co, VELO_OP_B2I, 0);
            } else if (!int_operand && !node_is_float(node->a)) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "no typed opcode: unary '+' operand has no recorded "
                        "static type");
            }
            return;
        }
        if (node->op != VELO_TOK_MINUS) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "unsupported unary op");
            return;
        }
        if (bool_operand) {
            emit(co, VELO_OP_B2I, 0); /* -bool == -(its int value) */
            emit(co, VELO_OP_NEG_INT, 0);
        } else if (int_operand) {
            emit(co, VELO_OP_NEG_INT, 0);
        } else if (node_is_float(node->a)) {
            emit(co, VELO_OP_NEG_FLOAT, 0);
        } else {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "no typed opcode: unary '-' operand has no recorded static "
                    "type");
        }
        return;
    case VELO_AST_BINARY: {
        /* `and`/`or` short-circuit + bool-check both operands; not arithmetic.
         */
        if (node->op == VELO_TOK_KW_AND || node->op == VELO_TOK_KW_OR) {
            compile_logical(co, node);
            return;
        }
        if (compile_sum_eq(co, node)) {
            return;
        }
        if ((node->op == VELO_TOK_EQ || node->op == VELO_TOK_NE) &&
            (node_slot_kind(node->a) == VELO_LT_OPTIONAL ||
             node_slot_kind(node->b) == VELO_LT_OPTIONAL)) {
            compile_optional_eq(co, node);
            return;
        }
        if ((node->op == VELO_TOK_EQ || node->op == VELO_TOK_NE) &&
            (node_is_nullable(node->a) || node_is_nullable(node->b))) {
            compile_optional_ptr_eq(co, node);
            return;
        }
        /* Membership `x in c`: push the container then the key (key on top, as
         * MATCH_HASKEY expects), and let OP_IN dispatch on the container's
         * runtime kind. Not arithmetic. */
        if (node->op == VELO_TOK_KW_IN) {
            const velo_ast_node_t *shared_xs =
                velo_lang_shared_list_in_handle(node);
            if (shared_xs != NULL) {
                /* A shared List's `in`: its one snapshot searched in place
                 * with an early stop, not copied out whole. */
                compile_expr(co, shared_xs);
                compile_expr(co, node->a);
                emit(co, VELO_OP_SHARED_LIST_HAS,
                     velo_lang_shared_needle_of(shared_xs->rtype->elem->kind));
                return;
            }
            compile_expr(co, node->b); /* the container */
            /* the key (on top), a `T | None` keyed container's widened */
            bool key_cell = node_type_kind(node->b) == VELO_LT_DICT ||
                                    node_type_kind(node->b) == VELO_LT_SET
                                ? compile_key_operand(co, node->a, node->b)
                                : (compile_expr(co, node->a), false);
            if (velo_lang_type_is_shared(node->b->rtype)) {
                emit(co, VELO_OP_SHARED_HAS, 0);
                return;
            }
            if (!co->failed) {
                /* `int in bytes` is BYTE membership (DEC-B-10), decided from
                 * the STATIC kinds here because a bytes container is a str
                 * object at run time. The arg PACKS that flag (low bits) with
                 * the container's static kind, which OP_IN dispatches on
                 * instead of the container's runtime tag. */
                velo_lang_type_kind_t ck = node_type_kind(node->b);
                velo_lang_type_kind_t kk =
                    key_cell ? VELO_LT_OPTIONAL : node_type_kind(node->a);
                bool byte_in = ck == VELO_LT_BYTES && kk != VELO_LT_BYTES;
                /* The list arm compares each element against the KEY's
                 * static kind, packed beside the
                 * container's: no value tag is read on any arm. */
                if (ck == VELO_LT_ANY) {
                    /* No recorded kind: the op has no tag fallback since
                     * S3b, so refuse loudly, as the typed arithmetic does. */
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                            "no typed opcode: 'in' operand has no recorded "
                            "static type");
                    return;
                }
                emit(co, VELO_OP_IN,
                     VELO_IN_ARG(byte_in ? VELO_OP_IN_BYTE : 0, kk, ck));
            }
            return;
        }
        /* Container `==`/`!=`: a structural compare by value (EQ_VALUE), not
         * the scalar/reference typed ops below. The checker admits it only
         * between two of the same comparable container type. */
        if (node->op == VELO_TOK_EQ || node->op == VELO_TOK_NE) {
            velo_lang_type_kind_t ak = node_type_kind(node->a);
            if (ak == VELO_LT_LIST || ak == VELO_LT_SET || ak == VELO_LT_DICT ||
                ak == VELO_LT_TUPLE) {
                compile_expr(co, node->a);
                compile_expr(co, node->b);
                /* Both operands are one value_eq_ok type (the checker), so
                 * a's type drives the walk for both. */
                int off = co->failed ? -1 : store_eq_desc(co, node->a->rtype);
                if (off >= 0) {
                    emit(co, VELO_OP_EQ_VALUE,
                         VELO_EQ_VALUE_ARG(off, node->op == VELO_TOK_NE));
                }
                return;
            }
        }
        /* ELEMENTWISE TENSOR ARITHMETIC: a NEW tensor, so it cannot ride the
         * scalar path below at all (compile_tensor_binop). */
        {
            int top = velo_ast_tensor_binop(node->op);
            if (top >= 0 && (node_type_kind(node->a) == VELO_LT_ARRAY ||
                             node_type_kind(node->b) == VELO_LT_ARRAY)) {
                compile_tensor_binop(co, node->a, node->b, top);
                return;
            }
        }
        bool a_flt = node_is_float(node->a), b_flt = node_is_float(node->b);
        bool a_bool = node_is_bool(node->a), b_bool = node_is_bool(node->b);
        /* A bool operand acts as its int value (0/1) in every arithmetic /
         * comparison / bitwise op (Python): a B2I right after it is pushed
         * makes it int, so it is "int-like" from here. An enum is already an
         * int64 (its ordinal), so it is int-like too — reachable via ==/!=
         * (against an int-like operand -> EQ_INT, or a float ->
         * mixed/EQ_FLOAT) and via `|`/`&`/`^` on a `@flags` enum pair (the
         * typed int bit ops); other enum arithmetic is a checker error. */
        bool a_intlike = node_is_int(node->a) || a_bool ||
                         node_is_enum(node->a) || node_is_char(node->a);
        bool b_intlike = node_is_int(node->b) || b_bool ||
                         node_is_enum(node->b) || node_is_char(node->b);
        int fop = binop_float_typed(node->op);
        /* A mixed int-like/float pair widens the int side to float at compile
         * time (a trailing I2F) and uses the typed FLOAT op, so the VM runs the
         * fast tag-free path with no runtime tag dispatch — matching the eager
         * int->float widening (the same int->double conversion the C
         * backend does). Only where a
         * FLOAT op exists; bitwise is int-only and a mixed pair for it is a
         * checker error, never reached. */
        bool mixed = fop >= 0 && ((a_intlike && b_flt) || (a_flt && b_intlike));
        /* True division `/` is always float even for int/int, and there is no
         * typed-int `/` — so widen BOTH int operands and use DIV_FLOAT (matches
         * Python). */
        bool int_div = node->op == VELO_TOK_SLASH && a_intlike && b_intlike;
        /* A reference comparison over a CELL operand (a sum / protocol,
         * `s == None`): EQ_REF compares OBJECT pointers, so the cell is
         * narrowed to its object first; a None cell's
         * object is NULL, as a bare None is. */
        bool a_ref = node_is_ref(node->a) && node_is_ref(node->b);
        compile_expr(co, node->a);
        if (a_bool) {
            emit(co, VELO_OP_B2I, 0); /* bool left operand -> its int value */
        }
        if ((mixed && a_intlike) || int_div) {
            emit(co, VELO_OP_I2F, 0); /* widen the int left operand */
        }
        if (a_ref && kind_is_cell(node_slot_kind(node->a))) {
            emit(co, VELO_OP_NARROW, (int32_t)VELO_LT_STRUCT);
        }
        compile_expr(co, node->b);
        if (b_bool) {
            emit(co, VELO_OP_B2I, 0); /* bool right operand -> its int value */
        }
        if ((mixed && b_intlike) || int_div) {
            emit(co, VELO_OP_I2F, 0); /* widen the int right operand */
        }
        if (a_ref && kind_is_cell(node_slot_kind(node->b))) {
            emit(co, VELO_OP_NARROW, (int32_t)VELO_LT_STRUCT);
        }
        int typed = -1;
        /* Distinct operand shapes selecting the same typed opcode. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        if (int_div) {
            typed = fop; /* DIV_FLOAT over the two widened operands */
        } else if (a_intlike && b_intlike) {
            typed = binop_int_typed(node->op);
        } else if ((a_flt && b_flt) || mixed) {
            typed = fop;
        } else if (node_is_string(node->a) && node_is_string(node->b)) {
            /* Both statically str: ==/!= and the ORDERING relations compare
             * byte-lexicographically, + concatenates. The typed op reads
             * .as.str tag-free (no runtime a.kind==STRING check). */
            typed = node->op == VELO_TOK_EQ   ? VELO_OP_EQ_STR
                    : node->op == VELO_TOK_NE ? VELO_OP_NE_STR
                    : node->op == VELO_TOK_LT ? VELO_OP_LT_STR
                    : node->op == VELO_TOK_LE ? VELO_OP_LE_STR
                    : node->op == VELO_TOK_GT ? VELO_OP_GT_STR
                    : node->op == VELO_TOK_GE ? VELO_OP_GE_STR
                    : node->op == VELO_TOK_PLUS
                        ? (node->str_append ? VELO_OP_APPEND_STR
                                            : VELO_OP_CONCAT_STR)
                        : -1;
        } else if (node->op == VELO_TOK_STAR && node_is_string(node->a) &&
                   node_is_int(node->b)) {
            typed = VELO_OP_REPEAT_STR;
        } else if (node->op == VELO_TOK_STAR && node_is_int(node->a) &&
                   node_is_string(node->b)) {
            emit(co, VELO_OP_REPEAT_STR, 1); /* `n * s` */
            return;
        } else if (node_is_ref(node->a) && node_is_ref(node->b)) {
            /* Both statically a reference type (struct/protocol/sum/None):
             * ==/!= compare object pointers (identity, or is-None against None)
             * tag-free. No other operator is defined on references. */
            typed = node->op == VELO_TOK_EQ   ? VELO_OP_EQ_REF
                    : node->op == VELO_TOK_NE ? VELO_OP_NE_REF
                                              : -1;
        }
        if (typed < 0) {
            /* No typed opcode for these operands. Unreachable for a typechecked
             * program (the checker rejects an operator its operands do not
             * support, and its is_number/eq_comparable/is_int constraints leave
             * every accepted operator with a typed form); reachable only for an
             * un-typechecked inspection compile (operand rtype == NULL). There
             * is no generic tag-dispatched fallback anymore — fail loudly. */
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "binary operator has no typed opcode: an operand has no "
                    "recorded static type (type-check before compiling)");
            return;
        }
        if (typed == VELO_OP_APPEND_STR &&
            velo_lang_exit_plan_value_placed(co->xplan, node)) {
            /* an append onto a stored place, onto its long-lived buffer */
            emit(co, VELO_OP_APPEND_STR,
                 VELO_LL_ARG(1, ll_placed_dest_arg(co, node)));
            return;
        }
        if (typed == VELO_OP_CONCAT_STR &&
            velo_lang_exit_plan_value_placed(co->xplan, node)) {
            /* a long-lived store's value, built straight in its region */
            emit(co, VELO_OP_LL_CONCAT,
                 VELO_LL_ARG(2, ll_placed_dest_arg(co, node)));
            return;
        }
        emit(co, (velo_opcode_t)typed, 0);
        if (a_bool && b_bool && velo_token_is_bool_bitop(node->op)) {
            emit_int_to_bool(co); /* `bool & bool` is a bool */
        }
        return;
    }
    case VELO_AST_CHAIN:
        compile_chain(co, node);
        return;
    case VELO_AST_CHAIN_REF:
        if (co->chain_slots == NULL || node->aux < 0 ||
            node->aux > VELO_AST_CHAIN_MAX ||
            (co->chain_slots[node->aux] < 0 &&
             co->chain_slots[node->aux] != CHAIN_REREAD)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "internal: a chain operand read outside its chain");
            return;
        }
        if (co->chain_slots[node->aux] == CHAIN_REREAD) {
            /* A local name, read where the link reads it. */
            compile_expr(co, co->chain_node->items.items[node->aux]);
            return;
        }
        emit_load(co, co->chain_slots[node->aux]);
        return;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE: /* a tuple is a runtime list (immutability is static)
                          */
        if (node->items.count > VELO_CONTAINER_MAX_COUNT) {
            /* Fail LOUDLY rather than truncate the packed count. */
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "list literal has too many elements");
            return;
        }
        {
            /* Each element into the container's element kind:
             * a heterogeneous tuple's position kind, else the list's
             * element kind -- a bare variant in a `List[Shape]` literal
             * gains its tag here. */
            const velo_lang_type_t *lt = cc_resolve_tvar(node->rtype);
            bool het = lt != NULL && lt->kind == VELO_LT_TUPLE &&
                       lt->elem == NULL && lt->elems != NULL &&
                       lt->nelems == node->items.count;
            for (size_t i = 0; i < node->items.count && !co->failed; i++) {
                compile_expr(co, node->items.items[i]);
                emit_widen_to(
                    co, pushed_value_kind(node->items.items[i]),
                    het ? (velo_vm_kind_t)dict_value_kind(
                              cc_resolve_tvar(lt->elems[i]))
                        : (velo_vm_kind_t)list_elem_kind(node->rtype));
            }
        }
        if (!co->failed) {
            /* A HETEROGENEOUS tuple carries a per-position descriptor
             * (MAKE_TUPLE); every other literal falls
             * through to MAKE_LIST. */
            int32_t off =
                intern_tuple_kinds(co, node->rtype, node->items.count);
            if (co->failed) {
                return;
            }
            if (off >= 0) {
                emit(co, VELO_OP_MAKE_TUPLE,
                     VELO_TUPLE_ARG(off, node->items.count));
                return;
            }
        }
        /* MAKE_LIST packs the count with the element stamp.
         * */
        emit(
            co, VELO_OP_MAKE_LIST,
            VELO_CONTAINER_ARG(node->items.count, list_elem_kind(node->rtype)));
        return;
    case VELO_AST_DICT: /* items = k0,v0,k1,v1,…; MAKE_DICT packs pair count +
                           the static key and value kinds */
        if (node->items.count / 2 > VELO_DICT_MAX_PAIRS) {
            /* Fail LOUDLY rather than truncate the packed count. */
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "dict literal has too many entries");
            return;
        }
        for (size_t i = 0; i < node->items.count && !co->failed; i++) {
            compile_expr(co, node->items.items[i]);
            /* a value into the dict's value kind, a key into its key kind
             * (an int into an `int | None` key widens) */
            emit_widen_to(co, pushed_value_kind(node->items.items[i]),
                          (velo_vm_kind_t)(i % 2 == 1
                                               ? node_dict_value_kind(node)
                                               : node_dict_key_kind(node)));
        }
        emit(co, VELO_OP_MAKE_DICT,
             VELO_DICT_ARG(node->items.count / 2, node_dict_key_kind(node),
                           node_dict_value_kind(node)));
        return;
    case VELO_AST_SET:
        if (node->items.count > VELO_CONTAINER_MAX_COUNT) {
            /* Fail LOUDLY rather than truncate the packed count.
             * */
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "set literal has too many elements");
            return;
        }
        for (size_t i = 0; i < node->items.count && !co->failed; i++) {
            compile_expr(co, node->items.items[i]);
            emit_widen_to(co, pushed_value_kind(node->items.items[i]),
                          (velo_vm_kind_t)node_elem_kind(node));
        }
        emit(co, VELO_OP_MAKE_SET,
             VELO_CONTAINER_ARG(node->items.count, node_elem_kind(node)));
        return;
    case VELO_AST_COMPREHENSION: {
        /* Build a fresh empty collector in a hidden local, run a `for` loop
         * over the iterable (the same (iterable, idx) FOR_ITER as
         * VELO_AST_FOR), apply the optional filter, collect each kept element,
         * and leave the collector as the expression's value. */
        velo_opcode_t make = node->aux == VELO_AST_COMP_SET ? VELO_OP_MAKE_SET
                             : node->aux == VELO_AST_COMP_DICT
                                 ? VELO_OP_MAKE_DICT
                                 : VELO_OP_MAKE_LIST;
        /* Empty collector (count 0); pack the static key/elem kind so the
         * VM stamps it (a list's element stamp). */
        int32_t make_arg =
            node->aux == VELO_AST_COMP_DICT
                ? VELO_DICT_ARG(0, node_dict_key_kind(node),
                                node_dict_value_kind(node))
            : node->aux == VELO_AST_COMP_SET
                ? VELO_CONTAINER_ARG(0, node_elem_kind(node))
                : VELO_CONTAINER_ARG(0, list_elem_kind(node->rtype));
        emit(co, make, make_arg);                    /* empty collector */
        int coll_slot = local_temp(co, node->rtype); /* anonymous */
        if (co->failed) {
            return;
        }
        emit_store(co, coll_slot);

        compile_expr(co, node->c); /* the iterable */
        for (int s = 1; s < VELO_FOR_ITER_SLOTS(node_type_kind(node->c));
             s++) { /* [version,] idx */
            emit(co, VELO_OP_CONST, add_const_int(co, 0));
        }
        /* A comprehension's binder is scoped to the comprehension, and the
         * checker stamps no type on the COMP node; the element type would have
         * to be re-derived from the iterable, which is a rule codegen already
         * owns (binding_ctype). Recorded untyped rather than derived twice. */
        /* ... but its KIND is derivable: the iterable's
         * element kind, which is also what FOR_ITER pushes here. */
        velo_vm_kind_t comp_elem = iter_elem_kind(node->c);
        int target_slot =
            local_define_kind(co, node->text, node->text_len, NULL, comp_elem);
        if (co->failed) {
            return;
        }
        int top = (int)co->chunk->count;
        int exit_iter =
            emit_park(co, VELO_OP_FOR_ITER, 0 /* patched to end */, node, -1);
        note_rkind(co, exit_iter, comp_elem);
        emit_store(co, target_slot);

        if (node->items.count > 0) { /* filter: a falsy value skips this item */
            compile_expr(co, node->items.items[0]);
            emit_jump_if_false(co, top);
        }

        emit_load(co, coll_slot);
        if (node->aux == VELO_AST_COMP_DICT) {
            bool key_cell = compile_key_operand(co, node->a, node); /* key */
            compile_expr(co, node->b);                              /* value */
            emit_widen_to(co, pushed_value_kind(node->b),
                          (velo_vm_kind_t)node_dict_value_kind(node));
            emit(co, VELO_OP_SET_INDEX,
                 VELO_KEY_CELL_ARG(
                     VELO_STORE_ARG(VELO_LT_DICT, node_dict_value_kind(node)),
                     key_cell)); /* d[k] = v into the collector */
        } else {
            compile_expr(co, node->a); /* element: a NATIVE argument, read
                                          by its own pushed kind (no widen:
                                          the native's value view carries
                                          the tag into the list's codec) */
            int nat = node->aux == VELO_AST_COMP_SET
                          ? velo_lang_native_find("add", 3)
                          : velo_lang_native_find("append", 6);
            /* The generated add/append has no source arg NODES, but its kinds
             * are known statically: the collector is a List (append) / Set
             * (add), and the element is node->a. Bake those concrete kinds
             * so nat_arg_is checks the collector tag-free, exactly like a
             * direct add/append call. */
            const velo_lang_type_kind_t akinds[2] = {
                node->aux == VELO_AST_COMP_SET ? VELO_LT_SET : VELO_LT_LIST,
                pushed_value_kind(node->a)};
            int koff = store_native_arg_kinds(co, NULL, akinds, 2);
            if (co->failed) {
                return;
            }
            emit_rk(co, VELO_OP_CALL_NATIVE, VELO_NATIVE_ARG(koff, nat, 2),
                    VELO_LT_NONE);
            emit(co, VELO_OP_POP, 0); /* discard append()/add()'s None result */
        }
        if (co->failed) {
            return;
        }
        emit(co, VELO_OP_JUMP, top);
        patch_jump(co, exit_iter); /* end: the iterator pair is popped */
        pack_for_iter_kind(co, exit_iter, node->c, comp_elem); /* de-box D */
        emit_load(co, coll_slot); /* the collector is the result */
        return;
    }
    case VELO_AST_INDEX:
        compile_expr(co, node->a); /* base */
        /* A PARTIAL INDEX IS A VIEW, NOT AN ELEMENT: `t[i]` on a
         * rank-2 tensor pushes row `i` as a rank-1 view. Tested FIRST, and
         * through the shared predicate rather than by re-comparing arity
         * against rank, so this backend and the C one cannot disagree about
         * which of the two a subscript is. */
        if (velo_ast_tensor_index_is_view(node)) {
            size_t nix = 1 + node->items.count;
            for (size_t i = 0; i < nix && !co->failed; i++) {
                compile_tensor_int(co,
                                   i == 0 ? node->b : node->items.items[i - 1]);
            }
            if (!co->failed) {
                emit(co, VELO_OP_TENSOR_ROW, (int32_t)nix);
            }
            return;
        }
        /* A MULTI-INDEX is a tensor's, and only a tensor's — the checker's
         * reject_multi_arg_bracket admits `items` on no other base. Rank 1
         * stays on the shared INDEX op (which lists, dicts and strings also
         * use); rank >= 2 gets its own, because that op takes exactly one. */
        if (node->items.count > 0) {
            for (size_t i = 0; i < 1 + node->items.count && !co->failed; i++) {
                compile_tensor_int(co,
                                   i == 0 ? node->b : node->items.items[i - 1]);
            }
            if (!co->failed) {
                emit_rk(co, VELO_OP_TENSOR_INDEX,
                        (int32_t)(1 + node->items.count), node_slot_kind(node));
            }
            return;
        }
        bool key_cell = node_type_kind(node->a) == VELO_LT_DICT
                            ? compile_key_operand(co, node->b, node->a)
                            : (compile_expr(co, node->b), false); /* index */
        if (node_type_kind(node->a) == VELO_LT_SHARED_DICT ||
            node_type_kind(node->a) == VELO_LT_SHARED_LIST) {
            emit_rk(co,
                    node_type_kind(node->a) == VELO_LT_SHARED_LIST
                        ? VELO_OP_SHARED_LIST_GET
                        : VELO_OP_SHARED_GET,
                    (int32_t)node_slot_kind(node), node_slot_kind(node));
            return;
        }
        emit_rk(co, VELO_OP_INDEX,
                VELO_KEY_CELL_ARG(VELO_INDEX_ARG(node_type_kind(node->a),
                                                 node_slot_kind(node)),
                                  key_cell),
                node_slot_kind(node));
        return;
    case VELO_AST_SLICE: {
        const velo_ast_node_t *shared_xs =
            velo_lang_shared_list_slice_handle(node);
        if (shared_xs != NULL) {
            /* A shared List's window of one snapshot, not the whole List
             * copied out and cut. */
            compile_expr(co, shared_xs);
            if (node->b != NULL) {
                compile_expr(co, node->b); /* start */
            }
            if (node->c != NULL) {
                compile_expr(co, node->c); /* stop */
            }
            emit(co, VELO_OP_SHARED_LIST_SLICE,
                 VELO_SHARED_SLICE_ARG(node->b != NULL, node->c != NULL,
                                       shared_xs->rtype->elem->kind));
            return;
        }
        compile_expr(co, node->a); /* base */
        /* `t[lo:hi]` — the run-time ROW RANGE rides the EXISTING
         * TENSOR_SLICE op, whose `lo`/`hi` have always been stack operands;
         * only the bracketed spelling's bounds were compile-time constants.
         * `arg` 0 is "no step", which the checker has already made the only
         * possibility here. */
        if (velo_ast_tensor_slice_is_rows(node)) {
            compile_tensor_int(co, node->b);
            if (!co->failed) {
                compile_tensor_int(co, node->c);
            }
            if (!co->failed) {
                emit(co, VELO_OP_TENSOR_SLICE, 0);
            }
            return;
        }
        if (node->b != NULL) {
            compile_expr(co, node->b); /* start */
        }
        if (node->c != NULL) {
            compile_expr(co, node->c); /* stop */
        }
        bool has_step = node->items.count > 0;
        if (has_step) {
            compile_expr(co, node->items.items[0]); /* step */
        }
        emit(co, VELO_OP_SLICE,
             VELO_SLICE_ARG(node_type_kind(node->a), node->b != NULL,
                            node->c != NULL, has_step));
        return;
    }
    case VELO_AST_CALL:
        compile_call_expr(co, node);
        return;
    case VELO_AST_SPAWN: {
        /* `spawn f(args) inside d` — an expression pushing a future. Valid only
         * inside the matching Domain block; the future is bound (STORE) or
         * discarded (POP) by the enclosing statement. */
        if (co->n_domains == 0) {
            /* Checker: typecheck_expr.c SPAWN arm (n_domains == 0). */
            CO_CHECKER_BELT(co, VELO_ERROR_LANG_RUNTIME, node,
                            "spawn is only allowed inside a Domain block");
            return;
        }
        /* The INNERMOST open Domain — an inner block shadows an outer one, so
         * naming an enclosing Domain from inside a nested block is an unknown
         * name here rather than a silent bind to the wrong scope. */
        if (node->text_len != co->domains[co->n_domains - 1].len ||
            memcmp(node->text, co->domains[co->n_domains - 1].name,
                   node->text_len) != 0) {
            /* Checker: typecheck_expr.c SPAWN arm (innermost-name test). */
            CO_CHECKER_BELT(co, VELO_ERROR_LANG_NAME, node,
                            "spawn refers to an unknown domain '%.*s'",
                            (int)node->text_len, node->text);
            return;
        }
        const velo_ast_node_t *call = node->a; /* parser guarantees a CALL */
        const velo_ast_node_t *callee = call->a;
        /* A MODULE-DOTTED callee (`spawn m.f(...) inside d`):
         * the checker tags it VELO_AST_ATTR_MODULE_MEMBER, exactly as it
         * tags a plain dotted CALL's callee, and only ever does so for an
         * ordinary (non-extern) task — the spawn-target gate in
         * typecheck_expr.c has already rejected a dotted target that resolves
         * to an `@extern`. */
        bool dotted = callee->kind == VELO_AST_ATTR &&
                      callee->aux == VELO_AST_ATTR_MODULE_MEMBER;
        if (callee->kind != VELO_AST_IDENT && !dotted) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "spawn requires a named task");
            return;
        }
        /* A COROUTINE `@extern`: spawn a native module task
         * (velo_module_spawn_v) rather than a child VM-task. Bind + push the
         * args, then SPAWN_MODULE packs them into a velo_module_arg_t vector by
         * kind. coro_lookup resolves the callee like any spawn target
         * (fn_lookup, module-scoped) and reads its table index off the
         * recorded plan; it is skipped for a dotted callee -- the checker
         * guarantees a dotted spawn target is never an `@extern`. */
        const velo_ast_node_t *coro = NULL;
        int ci = dotted
                     ? -1
                     : coro_lookup(co, callee->text, callee->text_len, &coro);
        if (ci >= 0) {
            velo_bind_result_t cres;
            char cerr[128];
            const velo_ast_node_t *cat = call;
            if (velo_ast_bind_call(call, coro, 0, VELO_LANG_MAX_ARGS, &cres,
                                   cerr, sizeof cerr, &cat) < 0) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, cat, "%s", cerr);
                return;
            }
            compile_bound_args(co, &cres, coro, 0, NULL);
            emit(co, VELO_OP_SPAWN_MODULE,
                 VELO_EXTERN_ARG(ci, (int)cres.nfixed)); /* pushes None */
            return;
        }
        /* A dotted callee resolves through module_fn_lookup — the SAME
         * module-aware resolver the plain dotted CALL arm uses (below, the
         * VELO_AST_ATTR case's module-function-value arm, and the CALL
         * case), so an aliased import (`import lib as l`) and a same-named
         * task in a DIFFERENT module resolve identically to a plain dotted
         * call. fn_lookup (a bare IDENT, scoped by velo_ast_reachable_as)
         * is unchanged for the non-dotted case. */
        int fn = TASK_FN(
            co, call,
            dotted ? module_fn_lookup(co, callee->a->text, callee->a->text_len,
                                      callee->text, callee->text_len)
                   : fn_lookup(co, callee->text, callee->text_len));
        if (fn < 0) {
            /* Unreachable on a checked program (the checker already proved
             * this target resolves); named for the program-less compile
             * path. */
            co_fail(co, VELO_ERROR_LANG_NAME, node, "unknown task '%.*s'",
                    (int)callee->text_len, callee->text);
            return;
        }
        velo_bind_result_t res;
        char errbuf[128];
        const velo_ast_node_t *at = call;
        if (velo_ast_bind_call(call, co->fns[fn].decl, 0, VELO_LANG_MAX_ARGS,
                               &res, errbuf, sizeof errbuf, &at) < 0) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, at, "%s", errbuf);
            return;
        }
        /* A `priority <expr>` band goes on the stack BEFORE the arguments, so
         * that SPAWN — which binds argc values off the top into the child's
         * locals — finds it directly underneath them. The instruction's operand
         * carries the flag saying it is there. */
        if (node->b != NULL) {
            compile_expr(co, node->b);
            if (co->failed) {
                return;
            }
        }
        compile_spawn_bound_args(co, &res, co->fns[fn].decl, node->pfor_spawn);
        /* Like a plain call, route a spawned generic to the specialization
         * matching this spawn's argument types (else the plain slot). */
        int spawn_slot = cc_resolve_call_slot(co->fns[fn].decl, call);
        int spawn_fn = spawn_slot >= 0 ? spawn_slot : fn;
        /* The operand keeps the index in 24 bits (the top bits carry the
         * priority flag). Absurd to reach, and guarded anyway — the same
         * answer pack_for_iter_kind gives its own packed field, because the
         * alternative is a silently wrong callee. */
        if ((uint32_t)spawn_fn > 0x00FFFFFFu) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "too many tasks to spawn one by index");
            return;
        }
        /* The placement verdict rides the operand too: the
         * checker's ONE predicate, asked here because the AST does not
         * survive to the SPAWN arm. */
        bool remote_safe = velo_lang_spawn_placement(node, NULL) ==
                           VELO_LANG_PLACE_REMOTE_SAFE;
        int spawn_at =
            emit(co, VELO_OP_SPAWN,
                 VELO_SPAWN_ARG(spawn_fn, node->b != NULL, node->pfor_spawn,
                                remote_safe)); /* pushes the child's future */
        uint32_t borrow_mask = 0;
        for (int i = 0; i < res.nfixed && i < 32; i++) {
            if (res.fixed[i] != NULL && res.fixed[i]->spawn_borrow) {
                borrow_mask |= UINT32_C(1) << (uint32_t)i;
            }
        }
        note_spawn_site(co, spawn_at, co->fns[spawn_fn].name,
                        co->fns[spawn_fn].name_len, borrow_mask);
        return;
    }
    case VELO_AST_AWAIT:
        /* Park on the future, then push its resolved value. */
        compile_expr(co, node->a);
        if (!co->failed) {
            /* The arg carries the result kind: the arm's width; a fault VIEW
             * (`await h ! TaskFault`) also the sdecls index of the value's
             * decl the checker stamped. */
            int view = 0;
            if (node->text != NULL) {
                if (node->named_decl == NULL) {
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                            "internal: a fault view without its checked decl");
                    return;
                }
                int di = add_sdecl(co, node->named_decl);
                if (co->failed) {
                    return;
                }
                view = di + 1;
            }
            note_rkind(co,
                       emit_park(co, VELO_OP_AWAIT,
                                 VELO_AWAIT_ARG(node_slot_kind(node), view),
                                 node, -1),
                       node_slot_kind(node));
        }
        return;
    case VELO_AST_ATTR: {
        /* On a checked body the checker decided the enum member — flat
         * `Color.RED` or dotted `shapes.Dir.NORTH` — and stamped its enum:
         * fold from that, no by-name lookup of the base. */
        if (co->checked && node->aux == VELO_AST_ATTR_ENUM_MEMBER) {
            emit_enum_member(co, node->resolved_decl, node);
            return;
        }
        /* Enum member `Color.RED`: fold to the member's int constant (the
         * checker verified the base is an enum + the member exists). A local of
         * the same name shadows the enum (then it's field access, below). */
        if (!co->checked && node->a->kind == VELO_AST_IDENT &&
            local_get(co, node->a->text, node->a->text_len) < 0) {
            const velo_ast_node_t *ed =
                enum_decl_lookup(co, node->a->text, node->a->text_len);
            if (ed != NULL) {
                emit_enum_member(co, ed, node);
                return;
            }
        }
        /* Dotted enum member `shapes.Dir.NORTH`: the base is `module.Enum` (an
         * ATTR). Resolve the enum by module + name (not flat-visible), fold the
         * member's int — the same fold, one level of dot deeper. */
        if (!co->checked && node->a->kind == VELO_AST_ATTR &&
            node->a->a->kind == VELO_AST_IDENT &&
            local_get(co, node->a->a->text, node->a->a->text_len) < 0) {
            const velo_ast_node_t *ed =
                module_enum_lookup(co, node->a->a->text, node->a->a->text_len,
                                   node->a->text, node->a->text_len);
            if (ed != NULL) {
                emit_enum_member(co, ed, node);
                return;
            }
        }
        /* A module-function value `math.sqrt` used as a first-class value: mint
         * a capture-less closure over the module task (module_fn_lookup gives
         * the fn slot in co->fns, same table fn_lookup indexes). The bare
         * task-as-value IDENT does exactly this, one dot shallower; a CALL
         * `math.sqrt(x)` is compiled in the CALL case, not here. The checker
         * rejects a generic module task as a value, so the slot is non-generic.
         */
        if (node->a->kind == VELO_AST_IDENT &&
            local_get(co, node->a->text, node->a->text_len) < 0) {
            int mfn =
                TASK_FN(co, node,
                        module_fn_lookup(co, node->a->text, node->a->text_len,
                                         node->text, node->text_len));
            if (mfn >= 0) {
                if (need_value_record(co, mfn, node)) {
                    emit(co, VELO_OP_MAKE_CLOSURE, (mfn << 8) | 0);
                }
                return;
            }
        }
        /* Reflection `<taskname>.<field>`: the checker tagged node->aux with a
         * velo_ast_reflect_t; fold the task's compiled info to a constant.
         *
         * The three reflect tags by NAME, not `aux < -1`. That range also holds
         * VELO_AST_ATTR_MODULE_MEMBER (-6), whose base is a MODULE name, not a
         * task — fn_lookup on it would fail with a misleading "unknown task".
         * The checker rejects a bare module-function value today (it only tags
         * a CALL's callee, handled above), so -6 does not reach here;
         * enumerating keeps it that way when the value form lands (matches
         * codegen, which has always listed the three). */
        if (node->aux == VELO_AST_REFLECT_NAME ||
            node->aux == VELO_AST_REFLECT_DESCRIPTION ||
            node->aux == VELO_AST_REFLECT_FLAGS) {
            int fn = TASK_FN(co, node->a,
                             fn_lookup(co, node->a->text, node->a->text_len));
            if (fn < 0) { /* checker guarantees this resolves */
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "unknown task");
                return;
            }
            const velo_task_info_t *info = &co->fns[fn].info;
            if (node->aux == VELO_AST_REFLECT_FLAGS) {
                emit(co, VELO_OP_CONST,
                     add_const_int(co, (int64_t)info->flags));
                return;
            }
            const char *s = node->aux == VELO_AST_REFLECT_NAME
                                ? info->name
                                : info->description;
            int idx = add_raw_str_lit(co, s, strlen(s));
            if (!co->failed) {
                emit(co, VELO_OP_MAKE_STRING, idx);
            }
            return;
        }
        /* Struct field read. The type checker resolved the field to node->aux.
         */
        if (node->aux < 0) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "field access requires a struct");
            return;
        }
        compile_expr(co, node->a); /* the struct */
        if (co->failed) {
            return;
        }
        /* An `@extern` VIEW read: the base is a bare C pointer, not a velo
         * struct, so GET_FIELD would deref garbage — read the pointee's
         * member through the modelled C layout instead. Keyed on the base's
         * RECORDED type (the flag marks a handle; aux >= 0 marks fields, which
         * only a view has among handles). */
        const struct velo_lang_type *vbt = node->a->rtype;
        if (vbt != NULL && vbt->kind == VELO_LT_STRUCT && vbt->sdecl != NULL &&
            velo_lang_extern_struct_is_view(vbt->sdecl)) {
            uint16_t voff = 0;
            uint8_t vkind = 0;
            extern_view_field(vbt->sdecl, node->aux, &voff, &vkind);
            emit(co, VELO_OP_EXTERN_VIEW,
                 (int32_t)(((uint32_t)voff << 8) | vkind));
            return;
        }
        /* A `T | None` field the checker proved present: read the field
         * at its own kind, then NARROW a cell to the payload (a pointer
         * payload's slot is already the payload's). */
        velo_lang_type_t opt = {0};
        const velo_lang_type_t *ft = node->rtype;
        const bool narrow =
            velo_ast_read_unwraps(node) && ft != NULL &&
            !velo_lang_type_rides_null_niche(cc_resolve_tvar(ft));
        if (narrow) {
            opt.kind = VELO_LT_OPTIONAL;
            opt.elem = cc_resolve_tvar(ft);
            ft = &opt;
        }
        emit(co, VELO_OP_GET_FIELD, field_arg(co, node, node->aux, ft));
        if (narrow) {
            emit(co, VELO_OP_NARROW, (int32_t)node_slot_kind(node));
        }
        return;
    }
    case VELO_AST_KWARG:
        /* Consumed by a task-call binding; reaching here means it was used
         * outside a task call. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "keyword argument '%.*s' is only allowed in a task call "
                "or a struct constructor",
                (int)node->text_len, node->text);
        return;
    case VELO_AST_META_QUOTE:
        /* `@quote(e)` in expression position: COMPILE-TIME, folded away by the
         * macro expander before either backend runs (the statement arm of
         * compile_stmt_core says the same thing for the block form). */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a '@quote' reached the VM unexpanded (the macro "
                "expander resolves it during the type check)");
        return;
    default:
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "this expression is not supported by the bytecode VM yet");
        return;
    }
}
