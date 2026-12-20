/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_stmt_fuse.c
 * @brief C backend: elementwise fusion of a tensor chain.
 *
 * A bind of a fusable elementwise tensor chain lowers to ONE loop under a
 * run-time guard (lower_fused_bind); the banner below has the design. The
 * statement dispatcher that calls it is codegen_stmt_lower.c; the seam is
 * codegen_stmt_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h" /* velo_dtype_class (array element load/store) */
#include "velo/lang/tensorkern.h" /* VELO_TENSOR_OP_DIV — the ONE op vocabulary */
#include "velo/lang/type.h"

/* ======================================================================== */
/* ELEMENTWISE FUSION.                                                      */
/*                                                                          */
/* THIS EMISSION IS NATIVE ONLY — the VM never generates C text — but the   */
/* FUSION DECISION is not: compiler.c's compile_fused_bind detects the      */
/* identical shape (the shared velo_ast_fuse_node_ok/_collect_leaves,       */
/* ast.h) and makes the SAME disarmed-vs-armed runtime choice this file's   */
/* own guard condition does below, evaluating a compiled "recipe" (fuse.h)  */
/* instead of emitting a loop, so the two cannot diverge in rounding        */
/* (fuse.h has the argument).                                               */
/*                                                                          */
/* `out = (a * b + c).relu()` unfused is three kernel calls and three       */
/* blocks, two of which exist only to be read once. Fused it is ONE loop    */
/* over one freshly allocated block, and the intermediates never touch      */
/* memory — the payoff case docs/ai-language-design.md's N3 names.          */
/*                                                                          */
/* NO NEW SURFACE. There is no `@fused` attribute: the transform is         */
/* automatic and the compiler owns it (DEC-50-META). An explicit attribute  */
/* becomes worth adding when a case shows automatic fusion choosing wrong,  */
/* and it is recorded as follow-up rather than shipped ahead of that case.  */
/*                                                                          */
/* THE ARMED NUMERICAL GUARD IS THE ONE OBSERVER OF AN INTERMEDIATE, AND    */
/* THAT DECIDES THE WHOLE DESIGN. WHILE THE GUARD IS ARMED, the VM does not */
/* fuse either (compile_fused_bind's own runtime test agrees): its `a * b`  */
/* materialises a block and its guarded store TRAPS on a non-finite product */
/* even when the chain's final value is finite. A fused loop that stored    */
/* only the final value would not — a silent backend divergence in exactly  */
/* the feature that exists to catch silent numerical wrongness. So the      */
/* fused statement is emitted UNDER A RUN-TIME GUARD: armed, it runs the    */
/* ordinary unfused chain, which is not an approximation of the VM's        */
/* semantics but literally the same code the unfused emitter produces (and  */
/* the same code the VM's OWN unfused fallback recompiles into, ast.h's     */
/* shared detection making the two backends' choice of arm identical by     */
/* construction rather than by coincidence).                                */
/*                                                                          */
/* THE ALTERNATIVE WAS CONSIDERED AND REFUSED: checking each intermediate   */
/* inside the fused loop. It changes WHICH non-finite value is found first  */
/* — the VM finishes every element of `a * b` before starting `+ c`, a      */
/* fused loop interleaves them — so a chain whose product is a NaN at       */
/* element 3 and whose sum is an Inf at element 0 reports NaN on the VM and */
/* Inf natively. It would also put a relaxed atomic load inside the loop    */
/* per element per intermediate, which is what the vectoriser would         */
/* stumble on, defeating the reason to fuse at all.                         */
/*                                                                          */
/* CONTIGUITY IS THE SECOND RUN-TIME CONDITION. The fused loop walks ONE    */
/* flat index, which describes a view only when it is contiguous, and       */
/* contiguity is not in the type (T4's one runtime fault says so). A        */
/* transposed operand therefore takes the unfused arm too. Same for a       */
/* dynamic length that disagrees: `velo_cgtensor_fuse_ok` compares the      */
/* shapes, so a disagreement falls through to the kernel that faults on it. */
/* ======================================================================== */

/** The most named tensors one fused chain may read — an alias for the shared
 * bound both backends' detection is capped at (ast.h). Kept as a local name
 * here since this file spells it often. */
#define CG_FUSE_MAX_LEAVES VELO_AST_FUSE_MAX_LEAVES

/* The fusion DETECTION (is @p n a fusable elementwise chain, and its leaves)
 * is not defined here: `velo_ast_fuse_node_ok` / `_collect_leaves`
 * (ast.h/ast.c) are the ONE copy, shared with the VM compiler's own automatic
 * fusion (compiler.c's `compile_fused_bind`) — see fuse.h for why a chain
 * either backend fuses and the other does not would be a silent divergence.
 * `n->rtype->kind == VELO_LT_ARRAY` there reads the same answer as this
 * file's own `ctype_of(n) == CT_ARRAY` at every call site below (both run
 * only on a fully checked, monomorphized tree). */

/* Does @p n's chain contain a DIVISION? The fused loop declares and reads a
 * zero-divisor flag only when it does, so a chain of `+ - *`
 * and `relu()` emits byte-identical C to the one that shipped before division
 * existed — and a divisionless loop pays no branch. */
static bool
fuse_chain_divides(const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_CALL) {
        return fuse_chain_divides(velo_ast_view_recv(n));
    }
    if (n->kind != VELO_AST_BINARY) {
        return false;
    }
    return velo_ast_tensor_binop(n->op) == VELO_TENSOR_OP_DIV ||
           fuse_chain_divides(n->a) || fuse_chain_divides(n->b);
}

/* One element of @p n, as a C expression over the loop index `velo__fi<seq>`.
 *
 * EVERY ARITHMETIC RULE IS NAMED, never written out: `velo_tensor_scalar_f`,
 * `velo_tensor_div_f` and `velo_tensor_relu_f` are the same functions the
 * unfused kernels call, so the fused loop and the kernel it replaces cannot
 * drift about what `-`, `/` or `relu` means. That is the whole reason
 * tensorkern.h factors them out. */
static cx_node_t *
fuse_scalar_expr(cg_t *cg, uint16_t mod, const velo_ast_node_t *n, bool flt,
                 const char *dt, unsigned seq)
{
    cx_node_t *seq_node = cx_seq(cg);
    if (velo_ast_fuse_scalar_leaf_ok(n)) {
        /* THE BROADCAST OPERAND, held in a register by the C compiler rather
         * than loaded per element: the same expression text in the loop body,
         * which for a name or a literal is free and side-effect-free (the
         * SHARED leaf rule, ast.h). The cast is what widens an `int` scalar in
         * a float chain, matching the VM's own trailing I2F — and the single
         * narrowing stays the store, so `t * 0.1` on an F16 tensor multiplies
         * by the full binary64 `0.1`. Tested BEFORE the IDENT arm, which would
         * otherwise emit a tensor LOAD for a `double` local. */
        cx_push(cg, seq_node,
                cx_textf(cg, "(%s)(", flt ? "double" : "int64_t"));
        cx_push(cg, seq_node, lower_native_expr(cg, mod, n));
        cx_push(cg, seq_node, cx_text(cg, ")"));
        return seq_node;
    }
    if (n->kind == VELO_AST_IDENT) {
        cx_push(cg, seq_node,
                cx_textf(cg, "%s(",
                         flt ? "velo_dtype_load_f64" : "velo_dtype_load_i64"));
        cx_push(cg, seq_node, lower_native_expr(cg, mod, n));
        cx_push(cg, seq_node,
                cx_textf(cg,
                         "->velo__data, VELO_DTYPE_%s, "
                         "(size_t)(",
                         dt));
        cx_push(cg, seq_node, lower_native_expr(cg, mod, n));
        cx_push(cg, seq_node, cx_textf(cg, "->velo__off + velo__fi%u))", seq));
        return seq_node;
    }
    if (n->kind == VELO_AST_CALL) {
        /* THE TRANSCENDENTAL KERNELS (classifier C4) call
         * ONE scalar function regardless of `flt` — they are float-only by
         * the type, so a fused chain containing one is always the float
         * arm — unlike RELU, which keeps its own float/int choice here
         * because RELU alone admits an integer-dtype chain. */
        if (velo_ast_call_is_tensor_unaryfn(n->aux)) {
            cx_push(cg, seq_node,
                    cx_textf(cg, "velo_tensor_unary_f(%s, ",
                             tensor_unary_op_cname(n->aux)));
            cx_push(
                cg, seq_node,
                fuse_scalar_expr(cg, mod, velo_ast_view_recv(n), flt, dt, seq));
            cx_push(cg, seq_node, cx_text(cg, ")"));
            return seq_node;
        }
        bool is_abs = n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ABS;
        cx_push(cg, seq_node,
                cx_textf(cg, "%s(",
                         is_abs
                             ? (flt ? "velo_tensor_abs_f" : "velo_tensor_abs_i")
                         : flt ? "velo_tensor_relu_f"
                               : "velo_tensor_relu_i"));
        cx_push(cg, seq_node,
                fuse_scalar_expr(cg, mod, velo_ast_view_recv(n), flt, dt, seq));
        cx_push(cg, seq_node, cx_text(cg, ")"));
        return seq_node;
    }
    if (velo_ast_tensor_binop(n->op) == VELO_TENSOR_OP_DIV) {
        /* DIVISION IS THE ONE OPERATOR THAT CAN FAIL, so it does not ride the
         * total three's spelling: it takes the zero-divisor flag this loop
         * declares and the loop's own tail reads. Float-class only — `/` on an
         * integer-dtype tensor is a compile error. */
        cx_push(cg, seq_node, cx_text(cg, "velo_tensor_div_f("));
        cx_push(cg, seq_node, fuse_scalar_expr(cg, mod, n->a, flt, dt, seq));
        cx_push(cg, seq_node, cx_text(cg, ", "));
        cx_push(cg, seq_node, fuse_scalar_expr(cg, mod, n->b, flt, dt, seq));
        cx_push(cg, seq_node, cx_textf(cg, ", &velo__fdz%u)", seq));
        return seq_node;
    }
    /* An integer intermediate narrower than I64 wraps to its format here, as
     * the unfused chain's store between the steps does: a `relu()` reads the
     * wrapped value. */
    const bool wrap = !flt && strcmp(dt, "I64") != 0;
    if (wrap) {
        cx_push(cg, seq_node,
                cx_textf(cg, "velo_dtype_wrap_i64(VELO_DTYPE_%s, ", dt));
    }
    cx_push(cg, seq_node,
            cx_textf(cg, "%s(%d, ",
                     flt ? "velo_tensor_scalar_f" : "velo_tensor_scalar_i",
                     velo_ast_tensor_binop(n->op)));
    cx_push(cg, seq_node, fuse_scalar_expr(cg, mod, n->a, flt, dt, seq));
    cx_push(cg, seq_node, cx_text(cg, ", "));
    cx_push(cg, seq_node, fuse_scalar_expr(cg, mod, n->b, flt, dt, seq));
    cx_push(cg, seq_node, cx_text(cg, wrap ? "))" : ")"));
    return seq_node;
}

/* `x = <elementwise chain>` — a LET or a plain-`=` ASSIGN to a NAME — as a
 * guarded fused loop, or NULL when this statement is not one the pass takes
 * (the caller then emits it ordinarily).
 *
 * BOTH BINDING FORMS, because which one a program writes is a `mut` away and
 * the transform must not depend on it: `mut d = a * b + c` is a LET,
 * `d = a * b + c` on a fresh name is an ASSIGN, and a user reading the emitted
 * C would have no way to explain why only one of them fused.
 *
 * The BINDING happens before either arm, so both write the same C variable —
 * which is also why the transform is a STATEMENT-level one: a fused loop is a
 * sequence of statements, and a velo expression nested inside a larger one has
 * nowhere to put them.
 *
 * @param name the target's lexeme (the LET's own text, or the ASSIGN target
 *             IDENT's).
 */
cx_node_t *
lower_fused_bind(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                 const char *name, uint32_t name_len)
{
    const velo_ast_node_t *leaves[CG_FUSE_MAX_LEAVES];
    const velo_ast_node_t *scalars[CG_FUSE_MAX_LEAVES];
    size_t nleaves = 0;
    size_t nscalars = 0;
    int depth = 0;
    unsigned seq;
    bool flt;
    bool divides;
    const char *dt;
    cx_node_t *out;
    /* The SCALAR collection is run here too even though this backend never
     * indexes it — a broadcast operand is re-read inline in the loop body, not
     * passed in a vector — because it is the ONE place the shared cap is
     * enforced. Without it a nine-scalar chain would fuse
     * natively and decline on the VM, which is a fused-vs-unfused rounding
     * divergence for the identical program. */
    if (n->b == NULL || !velo_ast_fuse_node_ok(n->b, &depth) || depth < 2 ||
        !velo_ast_fuse_collect_leaves(n->b, leaves, &nleaves) || nleaves == 0 ||
        !velo_ast_fuse_collect_scalars(n->b, scalars, &nscalars)) {
        return NULL;
    }
    if (n->b->rtype == NULL || n->b->rtype->kind != VELO_LT_ARRAY ||
        n->b->rtype->ndim == 0 || n->b->rtype->ndim > VELO_TENSOR_MAX_RANK) {
        return NULL;
    }
    seq = cg->fuse_seq++;
    dt = array_dtype_name(n->b->rtype);
    flt = velo_dtype_class((velo_dtype_t)n->b->rtype->dtype) ==
          VELO_DTYPE_CLASS_FLOAT;
    divides = fuse_chain_divides(n->b);
    {
        const velo_ast_node_t *bsd = NULL;
        const struct velo_lang_type *blt = NULL;
        cg_ctype_t bct;
        cg_alloc_t *ba;
        /* THE TARGET'S SPELLING IS DEFERRED, and it is the LET arm's own
         * "build the value FIRST" lesson applied to a statement whose value
         * and target interleave. `cg_alloc_bind` MUTATES the allocation table,
         * and this statement's leaves may include the target itself
         * (`d = (d * b + c).relu()`), which must read the OLD allocation. So
         * every leaf is lowered first and these two placeholders are filled
         * afterwards — the tree is written once, at the end, so a node pushed
         * empty and filled later serializes correctly.
         *
         * Today the gate declines a local rebound at another type, so the two
         * allocations would coincide anyway; relying on that would be a
         * correctness argument living in a different file. */
        cx_node_t *tgt_fused = cx_seq(cg);
        cx_node_t *tgt_unfused = cx_seq(cg);
        out = cx_seq(cg);
        /* THE FUSION CONDITION, evaluated once per statement: the numerical
         * guard is disarmed (so no intermediate is observable) and every
         * operand is a flat run of elements agreeing in shape with the first
         * (so one linear index describes them all). */
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out, cx_text(cg, "if (!velo_lang_trap_numeric_enabled()"));
        for (size_t i = 0; i < nleaves; i++) {
            cx_push(cg, out,
                    cx_textf(cg, " && %s(",
                             i == 0 ? "velo_cgtensor_flat"
                                    : "velo_cgtensor_fuse_ok"));
            if (i != 0) {
                cx_push(cg, out, lower_native_expr(cg, mod, leaves[0]));
                cx_push(cg, out, cx_text(cg, ", "));
            }
            cx_push(cg, out, lower_native_expr(cg, mod, leaves[i]));
            cx_push(cg, out, cx_text(cg, ")"));
        }
        cx_push(cg, out, cx_text(cg, ") {\n"));
        cg->indent++;
        /* The result block takes its shape from the first operand at RUN TIME
         * rather than from a literal: the checker already proved every operand
         * agrees, so a second spelling here could only ever disagree with the
         * first — and it makes the dynamic rank-1 length work unchanged. */
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out,
                cx_textf(cg,
                         "velo_cgarray *velo__fz%u = velo_cgarray_new("
                         "velo__arena, VELO_DTYPE_%s, ",
                         seq, dt));
        cx_push(cg, out, lower_native_expr(cg, mod, leaves[0]));
        cx_push(cg, out, cx_text(cg, "->velo__shape, "));
        cx_push(cg, out, lower_native_expr(cg, mod, leaves[0]));
        cx_push(cg, out, cx_text(cg, "->velo__ndim, velo__err);\n"));
        cx_push(cg, out, cx_indent(cg));
        if (divides) {
            /* THE ZERO-DIVISOR FLAG, declared only for a chain that divides
             * so every other fused loop emits exactly the C it
             * always did. ONE flag for the whole loop rather than one per
             * element, because the loop BREAKS the first time it is set —
             * "stop at the first refused element", the rule every kernel in
             * tensorkern.h already follows — so it is never read after having
             * been set by an earlier element. */
            cx_push(cg, out, cx_indent(cg));
            cx_push(cg, out, cx_textf(cg, "int velo__fdz%u = 0;\n", seq));
        }
        cx_push(cg, out,
                cx_textf(cg,
                         "for (int64_t velo__fi%u = 0; velo__fi%u < "
                         "velo__fz%u->velo__count; velo__fi%u++) {\n",
                         seq, seq, seq, seq));
        cg->indent++;
        cx_push(cg, out, cx_indent(cg));
        /* THE STORE IS UNGUARDED, and that is the arm's own precondition
         * rather than an omission: this branch runs only while the numerical
         * guard is disarmed, where `velo_cgarray_set_f64`'s check would answer
         * NONE for every value anyway. The block is freshly allocated, so it is
         * contiguous with offset 0 and the flat index IS the element index. */
        cx_push(cg, out,
                cx_textf(cg,
                         "%s(velo__fz%u->velo__data, VELO_DTYPE_%s, "
                         "(size_t)velo__fi%u, ",
                         flt ? "velo_dtype_store_f64" : "velo_dtype_store_i64",
                         seq, dt, seq));
        cx_push(cg, out, fuse_scalar_expr(cg, mod, n->b, flt, dt, seq));
        cx_push(cg, out, cx_text(cg, ");\n"));
        if (divides) {
            /* AFTER the store, because the flag is set from INSIDE the store's
             * own argument expression — there is nowhere earlier to read it.
             * The element that was written is the one being refused, and the
             * whole block is discarded by the fault, so writing it changes
             * nothing observable. The result becomes the OOM/refusal sentinel
             * and the error is latched with `velo_cgfault`, which is exactly
             * what the unfused arm's `velo_cgtensor_ok` does for the same
             * verdict — one answer for one fault, whichever arm ran. */
            cx_push(cg, out, cx_indent(cg));
            cx_push(cg, out, cx_textf(cg, "if (velo__fdz%u) {\n", seq));
            cg->indent++;
            cx_push(cg, out, cx_indent(cg));
            cx_push(cg, out,
                    cx_text(cg, "velo_cgfault_kind(velo__err, "
                                "VELO_LANG_FAULT_DIV_ZERO);\n"));
            cx_push(cg, out, cx_indent(cg));
            cx_push(cg, out,
                    cx_textf(cg, "velo__fz%u = &velo_cg_oom_array;\n", seq));
            cx_push(cg, out, cx_indent(cg));
            cx_push(cg, out, cx_text(cg, "break;\n"));
            cg->indent--;
            cx_push(cg, out, cx_indent(cg));
            cx_push(cg, out, cx_text(cg, "}\n"));
        }
        cg->indent--;
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out, cx_text(cg, "}\n"));
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out, tgt_fused);
        cx_push(cg, out, cx_textf(cg, " = velo__fz%u;\n", seq));
        cg->indent--;
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out, cx_text(cg, "} else {\n"));
        cg->indent++;
        /* THE UNFUSED ARM IS THE ORDINARY EMISSION, not a re-implementation of
         * it — which is what makes "armed behaves exactly like the VM" a fact
         * about the code rather than a claim about two loops.
         *
         * `lower_native_expr_to` and not `lower_native_expr`, because that is
         * what the ordinary binding tail does: the LET arm coerces to the
         * annotation's ctype and the plain-`=` ASSIGN arm to the target's. No
         * program today binds a tensor chain into a slot of another ctype, so
         * the coercion is a no-op — but this IS a copy of a binding tail, and
         * a copy that silently drops one of its steps is the drift class this
         * file carries warnings about. `binding_ctype` is pure and takes a
         * `const cg_t *`, so asking it here does not disturb the deferred
         * bind below. */
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out, tgt_unfused);
        cx_push(cg, out, cx_text(cg, " = "));
        cx_push(cg, out,
                lower_native_expr_to(cg, mod, n->b,
                                     binding_ctype(cg, n, &bsd, &blt)));
        cx_push(cg, out, cx_text(cg, ";\n"));
        cg->indent--;
        cx_push(cg, out, cx_indent(cg));
        cx_push(cg, out, cx_text(cg, "}\n"));
        /* Every leaf is lowered; the binding may now take effect. */
        bct = binding_ctype(cg, n, &bsd, &blt);
        ba = cg_alloc_bind(cg, name, name_len, bct, bsd, blt);
        cx_push(cg, tgt_fused, cg_alloc_spelling(cg, ba, name, name_len));
        cx_push(cg, tgt_unfused, cg_alloc_spelling(cg, ba, name, name_len));
    }
    return out;
}
