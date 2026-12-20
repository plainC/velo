/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering, the Array calls: the constructor, the named
 * kernels, the axis reductions and the zero-copy views. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* the C-expression AST is bump-allocated */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h" /* velo_dtype_name (array helpers) */
#include "velo/lang/tensorkern.h" /* VELO_TENSOR_OP_MAX / _MIN: the ONE op vocabulary */
#include "velo/lang/type.h"

/* `Array[F32](n)` / `Array[F32, 8]()` — a zero-filled block. First,
 * because the callee is an INDEX shell rather than a name and every
 * arm below reads it as one. The FIXED length is emitted as the
 * literal the checker folded, so `Array[F32, 4 + 4]` and
 * `Array[F32, 8]` emit identical C. */
static cx_node_t *
lower_call_array_new(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const struct velo_lang_type *at = n->rtype;
    uint8_t nd = at != NULL ? at->ndim : 0;
    /* SEQUENCED: a DYNAMIC axis's expression rides this
     * `(int64_t[]){…}` compound literal's initializer list, whose
     * element order C11 6.7.9p23 leaves UNSPECIFIED — the same class
     * as a list/tuple/set/dict literal — against
     * the VM's fixed axis-order source order (compiler.c's ARRAY_NEW
     * arm: `for (i = 0; i < ndim; i++) if (dims[i] < 0)
     * compile_expr(items[dyn_arg++])`). Sequenced over just the
     * dynamic axes' nodes, in axis order; a fixed axis emits a
     * literal, no node to sequence. Gathered with cg_seq_call_default
     * rather than a hand-built cg_seq_item_t array. */
    size_t ndyn = 0;
    for (uint8_t i = 0; i < nd; i++) {
        if (at->dims[i] < 0) {
            ndyn++;
        }
    }
    size_t dyncap = ndyn > 0 ? ndyn : 1;
    const velo_ast_node_t **dynnodes =
        (const velo_ast_node_t **)velo_arena_alloc(&cg->cx_arena,
                                                   dyncap * sizeof *dynnodes);
    cx_node_t **dynvals =
        (cx_node_t **)velo_arena_alloc(&cg->cx_arena, dyncap * sizeof *dynvals);
    size_t dyn_arg = 0;
    for (uint8_t i = 0; i < nd; i++) {
        if (at->dims[i] < 0) {
            dynnodes[dyn_arg] = n->items.items[dyn_arg];
            dyn_arg++;
        }
    }
    cx_node_t *dynpre = NULL;
    if (!cg_seq_call_default(cg, mod, n, dynnodes, ndyn, dynvals, &dynpre)) {
        return cx_text(cg, "");
    }
    cx_node_t *aseq = cx_seq(cg);
    cx_push(cg, aseq,
            cx_textf(cg,
                     "velo_cgarray_new(velo__arena, VELO_DTYPE_%s, "
                     "(int64_t[]){",
                     array_dtype_name(at)));
    /* A DYNAMIC axis takes the next call argument, in axis order; a
     * fixed one emits the literal the checker folded. The VM's
     * ARRAY_NEW arm walks the same shape the same way —
     * the gate's `call_is_array_new` arm is the third reader, and all
     * three read the RECORDED TYPE rather than re-deriving the
     * bracket. */
    dyn_arg = 0;
    for (uint8_t i = 0; i < nd; i++) {
        cx_push(cg, aseq, cx_text(cg, i == 0 ? "" : ", "));
        if (at->dims[i] < 0) { /* not statically known */
            cx_push(cg, aseq, cx_text(cg, "(int64_t)("));
            cx_push(cg, aseq, dynvals[dyn_arg++]);
            cx_push(cg, aseq, cx_text(cg, ")"));
        } else {
            cx_push(cg, aseq,
                    cx_textf(cg, "INT64_C(%lld)", (long long)at->dims[i]));
        }
    }
    cx_push(cg, aseq, cx_textf(cg, "}, %u, velo__err)", (unsigned)nd));
    return cg_seq_finish(cg, dynpre, aseq);
}

/* THE THREE NAMED KERNELS. Each is one call into
 * cgarray.h, which builds the refs and calls the SHARED core — the
 * emitter names no arithmetic, exactly as the VM's opcode handlers
 * name none. `sum` picks its family from the RECEIVER's dtype class,
 * through the same one-site rule `array_accessor` follows. */
/* The TWO MATMUL SPELLINGS take one arm and differ only in the flag
 * handed to `velo_cgtensor_matmul` (T6-3) — compiler.c's arm has the
 * same shape, so the two backends cannot reach different dispatches.
 *
 * THREE-WAY GUARD, found via the macro-hardening MHF-S5 dogfood
 * (compiler.c's copy of this comment, and
 * velo_ast_call_names_tensor_kernel's own doc in ast.h, have the
 * full finding): `n->aux` on an ATTR-callee CALL is OVERLOADED with
 * an ordinary struct method call's receiver-index annotation, which
 * a struct count past 40 (one `from ast import *` already reaches
 * ~39) can put inside this small enum's own range. The callee's
 * NAME alone is not enough either — an ordinary method genuinely
 * named `sum`/`matmul`/etc. on a struct whose own index also
 * collides would still misdispatch on a name-only guard
 * (review-caught). Re-check both the callee's NAME and the
 * RECEIVER's recorded type before trusting `n->aux` as a tensor
 * kind — a real tensor call's ATTR name always literally IS one of
 * these AND its receiver is always an array, so this only narrows
 * the arm. */
static cx_node_t *
lower_call_tensor_kernel(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *kernel_recv = velo_ast_view_recv(n);
    bool kernel_recv_is_array =
        kernel_recv != NULL && ctype_of(kernel_recv) == CT_ARRAY;
    if (kernel_recv_is_array && velo_ast_call_names_tensor_kernel(n) &&
        (velo_ast_call_is_matmul(n->aux) ||
         velo_ast_call_is_tensor_relu_or_abs(n->aux) ||
         n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM ||
         n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN ||
         velo_ast_call_is_tensor_unaryfn(n->aux))) {
        bool mm = velo_ast_call_is_matmul(n->aux);
        /* ONLY matmul reaches a delegate from this arm — velo_tensor_relu
         * and velo_tensor_sum_f/_sum_i (tensorkern.h) call no
         * velo_tensor_accel_* at all, only velo_tensor_binop and
         * velo_tensor_matmul do (verified: grep tensorkern.h for
         * velo_tensor_accel_ finds exactly those two callers). Setting
         * the bit for relu/sum too would tell --link-libs to link
         * OpenBLAS a relu-or-sum-only program provably never calls (the
         * archive never even extracts tensoraccel.o for it), which is
         * the same over-linking DEC-T6-4-2 measured and this refinement
         * exists to remove. */
        if (mm) {
            cg->native_has_tensor_kernel = true;
        }
        /* THE ONE THING THE TWO SPELLINGS DIFFER IN, spelled out at the
         * one site that depends on it: the flag `velo_cgtensor_matmul`
         * forwards to the kernel as `may_delegate`. A literal, so the
         * branch folds in the emitted C. */
        int accel =
            n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MATMUL_ACCEL;
        const velo_ast_node_t *recv = velo_ast_view_recv(n);
        cx_node_t *kseq = cx_seq(cg);
        if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM) {
            bool flt = recv->rtype != NULL &&
                       velo_dtype_class((velo_dtype_t)recv->rtype->dtype) ==
                           VELO_DTYPE_CLASS_FLOAT;
            cx_push(
                cg, kseq,
                cx_textf(cg, "%s(VELO_DTYPE_%s, ",
                         flt ? "velo_cgtensor_sum_f" : "velo_cgtensor_sum_i",
                         array_dtype_name(recv->rtype)));
            cx_push(cg, kseq, lower_native_expr(cg, mod, recv));
            cx_push(cg, kseq, cx_text(cg, ")"));
            return kseq;
        }
        if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN) {
            /* `t.mean()` (classifier C5) — the SAME shape as
             * the SUM arm just above (allocates nothing, no `velo__err`),
             * always the FLOAT-CLASS accessor since the checker refuses
             * an integer-format receiver. */
            cx_push(cg, kseq,
                    cx_textf(cg, "velo_cgtensor_mean_f(VELO_DTYPE_%s, ",
                             array_dtype_name(recv->rtype)));
            cx_push(cg, kseq, lower_native_expr(cg, mod, recv));
            cx_push(cg, kseq, cx_text(cg, ")"));
            return kseq;
        }
        if (velo_ast_call_is_tensor_unaryfn(n->aux)) {
            /* THE TRANSCENDENTAL KERNELS (classifier
             * C4): one function, `velo_cgtensor_unaryfn`, with the
             * `velo_tensor_unary_op_t` selector spelled as a literal
             * enumerator so the branch folds in the emitted C — the same
             * economy the SUM arm's float/int choice takes at emit time
             * rather than at run time. */
            cx_push(cg, kseq,
                    cx_textf(cg,
                             "velo_cgtensor_unaryfn(velo__arena, %s, "
                             "VELO_DTYPE_%s, ",
                             tensor_unary_op_cname(n->aux),
                             array_dtype_name(n->rtype)));
            cx_push(cg, kseq, lower_native_expr(cg, mod, recv));
            cx_push(cg, kseq, cx_text(cg, ", velo__err)"));
            return kseq;
        }
        cx_push(cg, kseq,
                cx_textf(cg, "%s(velo__arena, VELO_DTYPE_%s, ",
                         mm ? "velo_cgtensor_matmul"
                         : n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ABS
                             ? "velo_cgtensor_abs"
                             : "velo_cgtensor_relu",
                         array_dtype_name(n->rtype)));
        if (mm) {
            /* SEQUENCED: the two tensor operands must not
             * lower as independent C call arguments against the VM's
             * fixed left-to-right source order (compiler.c:
             * `compile_expr(recv); compile_expr(items[0])`). relu has a
             * single operand and nothing to sequence. */
            const velo_ast_node_t *mmnodes[2] = {recv, n->items.items[0]};
            cx_node_t *mmvals[2];
            cx_node_t *mmtpre = NULL;
            if (!cg_seq_call_default(cg, mod, n, mmnodes, 2, mmvals, &mmtpre)) {
                return cx_text(cg, "");
            }
            cx_push(cg, kseq, mmvals[0]);
            cx_push(cg, kseq, cx_text(cg, ", "));
            cx_push(cg, kseq, mmvals[1]);
            cx_push(cg, kseq, cx_textf(cg, ", %d", accel));
            cx_push(cg, kseq, cx_text(cg, ", velo__err)"));
            return cg_seq_finish(cg, mmtpre, kseq);
        }
        cx_push(cg, kseq, lower_native_expr(cg, mod, recv));
        cx_push(cg, kseq, cx_text(cg, ", velo__err)"));
        return kseq;
    }
    return NULL;
}

/* THE AXIS-REDUCING KERNELS `sum(axis=k)` / `mean(axis=k)` — the SAME
 * three-way guard as the block just above, widened by one operand: the
 * axis value, the call node's sole KWARG item.
 * `velo_cgtensor_reduce_axis` computes the output shape itself from the
 * receiver's own (possibly run-time) extents, the same way
 * `velo_cgtensor_matmul` derives its own from its operands — so the
 * emitter names no shape here at all. */
static cx_node_t *
lower_call_tensor_axis_reduce(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *ar_recv = velo_ast_view_recv(n);
    bool ar_recv_is_array = ar_recv != NULL && ctype_of(ar_recv) == CT_ARRAY;
    if (ar_recv_is_array && velo_ast_call_names_tensor_kernel(n) &&
        velo_ast_call_is_tensor_axis_reduce(n->aux)) {
        bool want_mean =
            n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN_AXIS;
        const velo_ast_node_t *axis_expr = n->items.items[0]->a;
        /* SEQUENCED: the receiver and the axis value
         * must not lower as independent C call arguments against the
         * VM's fixed left-to-right source order (compiler.c:
         * `compile_expr(ar_recv); compile_expr(axis_expr)`). Gathered
         * with cg_seq_call_default. */
        const velo_ast_node_t *arnodes[2] = {ar_recv, axis_expr};
        cx_node_t *arvals[2];
        cx_node_t *arpre = NULL;
        if (!cg_seq_call_default(cg, mod, n, arnodes, 2, arvals, &arpre)) {
            return cx_text(cg, "");
        }
        cx_node_t *kseq = cx_seq(cg);
        cx_push(cg, kseq,
                cx_textf(cg,
                         "velo_cgtensor_reduce_axis(velo__arena, "
                         "VELO_DTYPE_%s, ",
                         array_dtype_name(ar_recv->rtype)));
        cx_push(cg, kseq, arvals[0]);
        cx_push(cg, kseq, cx_text(cg, ", "));
        cx_push(cg, kseq, arvals[1]);
        cx_push(cg, kseq, cx_textf(cg, ", %d, velo__err)", want_mean ? 1 : 0));
        return cg_seq_finish(cg, arpre, kseq);
    }
    return NULL;
}

/* `t.max()` / `t.argmax()`, `t.top_k(k)`, `t.normalize([eps=e])`: the
 * same three-way guard; the receiver, then the operand, in the VM compiler's
 * order (an absent eps its default). */
static cx_node_t *
lower_call_tensor_select(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = velo_ast_view_recv(n);
    const velo_ast_node_t *nodes[2];
    cx_node_t *vals[2];
    cx_node_t *pre = NULL;
    size_t count = 1;
    const char *dt;
    cx_node_t *seq;
    if (recv == NULL || ctype_of(recv) != CT_ARRAY ||
        !velo_ast_call_names_tensor_kernel(n) ||
        (n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAX &&
         n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX &&
         n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TOP_K &&
         n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE)) {
        return NULL;
    }
    nodes[0] = recv;
    if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TOP_K) {
        if (n->items.count != 1) {
            return NULL;
        }
        nodes[count++] = n->items.items[0];
    } else if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE &&
               velo_ast_call_kwarg(n, "eps") != NULL) {
        nodes[count++] = velo_ast_call_kwarg(n, "eps");
    }
    if (!cg_seq_call_default(cg, mod, n, nodes, count, vals, &pre)) {
        return cx_text(cg, "");
    }
    dt = array_dtype_name(recv->rtype);
    seq = cx_seq(cg);
    if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TOP_K) {
        cx_push(cg, seq,
                cx_textf(cg, "velo_cgtensor_top_k(velo__arena, VELO_DTYPE_%s, ",
                         dt));
        cx_push(cg, seq, vals[0]);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, vals[1]);
    } else if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgtensor_normalize(velo__arena, VELO_DTYPE_%s, ",
                         dt));
        cx_push(cg, seq, vals[0]);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                count > 1 ? vals[1] : cx_text(cg, "VELO_TENSOR_NORMALIZE_EPS"));
    } else {
        bool flt = velo_dtype_class((velo_dtype_t)recv->rtype->dtype) ==
                   VELO_DTYPE_CLASS_FLOAT;
        const char *fn = n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX
                             ? "velo_cgtensor_argmax"
                         : flt ? "velo_cgtensor_max_f"
                               : "velo_cgtensor_max_i";
        cx_push(cg, seq, cx_textf(cg, "%s(VELO_DTYPE_%s, ", fn, dt));
        cx_push(cg, seq, vals[0]);
    }
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* `t.take(ids)`: the same three-way guard; the receiver, then the ids. */
static cx_node_t *
lower_call_tensor_take(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = velo_ast_view_recv(n);
    const velo_ast_node_t *nodes[2];
    cx_node_t *vals[2];
    cx_node_t *pre = NULL;
    cx_node_t *seq;
    if (recv == NULL || ctype_of(recv) != CT_ARRAY ||
        !velo_ast_call_names_tensor_kernel(n) ||
        n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TAKE ||
        n->items.count != 1) {
        return NULL;
    }
    nodes[0] = recv;
    nodes[1] = n->items.items[0];
    if (!cg_seq_call_default(cg, mod, n, nodes, 2, vals, &pre)) {
        return cx_text(cg, "");
    }
    seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "velo_cgtensor_take(velo__arena, VELO_DTYPE_%s, ",
                     array_dtype_name(recv->rtype)));
    cx_push(cg, seq, vals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, vals[1]);
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* `t.maximum(u)` / `t.minimum(u)`: the same three-way guard; the receiver and
 * the operand (a tensor, or a number) sequenced in source order, then the same
 * helper calls the binary operators emit. */
static cx_node_t *
lower_call_tensor_maxmin(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = velo_ast_view_recv(n);
    const velo_ast_node_t *nodes[2];
    cx_node_t *vals[2];
    cx_node_t *pre = NULL;
    cx_node_t *seq;
    bool a_arr;
    bool b_arr;
    int top;
    if (recv == NULL || ctype_of(recv) != CT_ARRAY ||
        !velo_ast_call_names_tensor_kernel(n) ||
        !velo_ast_call_is_tensor_maxmin(n->aux) || n->items.count != 1) {
        return NULL;
    }
    top = n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAXIMUM
              ? VELO_TENSOR_OP_MAX
              : VELO_TENSOR_OP_MIN;
    nodes[0] = recv;
    nodes[1] = n->items.items[0];
    a_arr = true;
    b_arr = ctype_of(nodes[1]) == CT_ARRAY;
    if (!cg_seq_call_default(cg, mod, n, nodes, 2, vals, &pre)) {
        return cx_text(cg, "");
    }
    cg->native_has_tensor_kernel = true;
    seq = cx_seq(cg);
    if (a_arr && b_arr) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgtensor_binop(velo__arena, %d, VELO_DTYPE_%s, ",
                         top, array_dtype_name(n->rtype)));
        cx_push(cg, seq, vals[0]);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, vals[1]);
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    } else {
        bool flt = velo_dtype_class((velo_dtype_t)n->rtype->dtype) ==
                   VELO_DTYPE_CLASS_FLOAT;
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgtensor_binop_s%c(velo__arena, %d, "
                         "VELO_DTYPE_%s, ",
                         flt ? 'f' : 'i', top, array_dtype_name(n->rtype)));
        cx_push(cg, seq, vals[0]);
        cx_push(cg, seq, cx_textf(cg, ", (%s)(", flt ? "double" : "int64_t"));
        cx_push(cg, seq, vals[1]);
        cx_push(cg, seq, cx_text(cg, "), 1, velo__err)"));
    }
    return cg_seq_finish(cg, pre, seq);
}

/* `t.layer_norm(g, b[, eps=e])` / `t.rms_norm(g[, eps=e])`: the same
 * three-way guard; the operands are sequenced in source order (receiver,
 * scale, shift, eps), an absent shift a null block and an absent eps the
 * default the VM compiler pushes. */
static cx_node_t *
lower_call_tensor_norm(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = velo_ast_view_recv(n);
    const velo_ast_node_t *nodes[4];
    cx_node_t *vals[4];
    cx_node_t *pre = NULL;
    size_t count = 1;
    size_t npos;
    bool layer;
    const velo_ast_node_t *eps;
    cx_node_t *seq;
    if (recv == NULL || ctype_of(recv) != CT_ARRAY ||
        !velo_ast_call_names_tensor_kernel(n) ||
        (n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM &&
         n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RMS_NORM)) {
        return NULL;
    }
    layer = n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM;
    npos = layer ? 2 : 1;
    eps = velo_ast_call_kwarg(n, "eps");
    if (n->items.count < npos) {
        return NULL;
    }
    nodes[0] = recv;
    for (size_t i = 0; i < npos; i++) {
        nodes[count++] = n->items.items[i];
    }
    if (eps != NULL) {
        nodes[count++] = eps;
    }
    if (!cg_seq_call_default(cg, mod, n, nodes, count, vals, &pre)) {
        return cx_text(cg, "");
    }
    seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "velo_cgtensor_norm(velo__arena, VELO_DTYPE_%s, ",
                     array_dtype_name(recv->rtype)));
    cx_push(cg, seq, vals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, vals[1]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, layer ? vals[2] : cx_text(cg, "(const velo_cgarray *)0"));
    cx_push(cg, seq, cx_text(cg, ", "));
    if (eps != NULL) {
        cx_push(cg, seq, vals[npos + 1]);
    } else if (layer) {
        cx_push(cg, seq, cx_text(cg, "VELO_TENSOR_LAYER_NORM_EPS"));
    } else {
        cx_push(cg, seq,
                cx_textf(cg, "velo_tensor_rms_default_eps(VELO_DTYPE_%s)",
                         array_dtype_name(recv->rtype)));
    }
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* `t.softmax(...)`: the same three-way guard. The keyword operands are
 * sequenced in source order (the call rule; the VM compiler's order too),
 * then passed by name, an absent one as its default literal. */
static cx_node_t *
lower_call_tensor_softmax(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = velo_ast_view_recv(n);
    const velo_ast_node_t *nodes[3];
    cx_node_t *vals[3];
    cx_node_t *pre = NULL;
    cx_node_t *axis_val = NULL;
    cx_node_t *causal_val = NULL;
    size_t count = 1;
    const velo_ast_node_t *axis;
    const velo_ast_node_t *causal;
    cx_node_t *seq;
    if (recv == NULL || ctype_of(recv) != CT_ARRAY ||
        !velo_ast_call_names_tensor_kernel(n) ||
        n->aux != (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SOFTMAX ||
        n->items.count > 2) {
        return NULL;
    }
    axis = velo_ast_call_kwarg(n, "axis");
    causal = velo_ast_call_kwarg(n, "causal");
    nodes[0] = recv;
    for (size_t i = 0; i < n->items.count; i++) {
        nodes[count++] = n->items.items[i]->a;
    }
    if (!cg_seq_call_default(cg, mod, n, nodes, count, vals, &pre)) {
        return cx_text(cg, "");
    }
    for (size_t i = 1; i < count; i++) {
        if (nodes[i] == axis) {
            axis_val = vals[i];
        } else if (nodes[i] == causal) {
            causal_val = vals[i];
        }
    }
    seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "velo_cgtensor_softmax(velo__arena, VELO_DTYPE_%s, ",
                     array_dtype_name(recv->rtype)));
    cx_push(cg, seq, vals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, axis_val != NULL ? axis_val : cx_text(cg, "0"));
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, causal_val != NULL ? causal_val : cx_text(cg, "0"));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* The three ZERO-COPY VIEWS, keyed on the CHECKER's
 * recorded call kind and reading the node's shape through ast.h's two
 * accessors — the same ones compiler.c uses, so the two backends
 * cannot walk it differently.
 *
 * Same THREE-WAY GUARD as the matmul/relu/sum block above and
 * compiler.c's own copy: re-check the callee's NAME (through the
 * ATTR the INDEX shell wraps, for `t.reshape[..]()`/`t.slice[..]()`,
 * or the plain ATTR itself for `t.transpose()`) AND the RECEIVER's
 * recorded type before trusting `n->aux`. */
static cx_node_t *
lower_call_tensor_view(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *view_recv = velo_ast_view_recv(n);
    bool view_recv_is_array =
        view_recv != NULL && ctype_of(view_recv) == CT_ARRAY;
    if (view_recv_is_array && velo_ast_call_names_tensor_view(n) &&
        (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE ||
         n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE ||
         n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SLICE)) {
        const struct velo_lang_type *rt = n->rtype;
        cx_node_t *vseq = cx_seq(cg);
        if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE) {
            cx_push(cg, vseq,
                    cx_text(cg, "velo_cgarray_transpose(velo__arena, "));
            cx_push(cg, vseq,
                    lower_native_expr(cg, mod, velo_ast_view_recv(n)));
            cx_push(cg, vseq, cx_text(cg, ")"));
            return vseq;
        }
        if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SLICE) {
            /* The OPTIONAL third bracket arg: re-lower
             * the program's own step expression when present — the same
             * "folded but re-evaluated" treatment `lo`/`hi` already get
             * — or emit the literal 1 when it is absent, which is
             * exactly the pre-S2 `velo_cgarray_slice` call.
             *
             * SEQUENCED: recv/lo/hi/[step] must not lower
             * as independent C call arguments against the VM's fixed
             * left-to-right source order (compiler.c:
             * `compile_expr(recv); compile_expr(lo); compile_expr(hi);
             * [compile_expr(step)]`). Gathered with
             * cg_seq_call_default. */
            const velo_ast_node_t *step = velo_ast_view_arg(n, 2);
            const velo_ast_node_t *slnodes[4] = {velo_ast_view_recv(n),
                                                 velo_ast_view_arg(n, 0),
                                                 velo_ast_view_arg(n, 1), step};
            size_t nsl = step != NULL ? 4 : 3;
            cx_node_t *slvals[4];
            cx_node_t *slpre = NULL;
            if (!cg_seq_call_default(cg, mod, n, slnodes, nsl, slvals,
                                     &slpre)) {
                return cx_text(cg, "");
            }
            cx_push(cg, vseq, cx_text(cg, "velo_cgarray_slice(velo__arena, "));
            cx_push(cg, vseq, slvals[0]);
            cx_push(cg, vseq, cx_text(cg, ", (int64_t)("));
            cx_push(cg, vseq, slvals[1]);
            cx_push(cg, vseq, cx_text(cg, "), (int64_t)("));
            cx_push(cg, vseq, slvals[2]);
            cx_push(cg, vseq, cx_text(cg, "), "));
            if (step != NULL) {
                cx_push(cg, vseq, cx_text(cg, "(int64_t)("));
                cx_push(cg, vseq, slvals[3]);
                cx_push(cg, vseq, cx_text(cg, ")"));
            } else {
                cx_push(cg, vseq, cx_text(cg, "INT64_C(1)"));
            }
            cx_push(cg, vseq, cx_text(cg, ", velo__err)"));
            return cg_seq_finish(cg, slpre, vseq);
        }
        /* reshape: the TARGET shape is the call's own recorded type at
         * every axis the checker FOLDED, and the bracket node itself
         * at every axis it left dynamic — emitting the
         * -1 sentinel as a literal is what the fence lift measured
         * (`INT64_C(-1)`, and a "needs a contiguous source" fault for
         * a correct program). The VM's arm is the same walk.
         *
         * SEQUENCED: the receiver is one call argument
         * and the dynamic-axis dims ride a SECOND argument's own
         * `(int64_t[]){…}` compound literal — both the receiver-vs-
         * literal order (an ordinary call argument list) and the
         * literal's own element order (C11 6.7.9p23)
         * are UNSPECIFIED in C, against the VM's fixed order
         * `compile_expr(recv)` then dynamic axes in axis order.
         * Grouped together (recv first) so one sequencing pass
         * covers both. Gathered with cg_seq_call_default. */
        size_t nrdyn = 0;
        for (uint8_t i = 0; rt != NULL && i < rt->ndim; i++) {
            if (rt->dims[i] < 0) {
                nrdyn++;
            }
        }
        const velo_ast_node_t **rsnodes =
            (const velo_ast_node_t **)velo_arena_alloc(
                &cg->cx_arena, (nrdyn + 1) * sizeof *rsnodes);
        cx_node_t **rsvals = (cx_node_t **)velo_arena_alloc(
            &cg->cx_arena, (nrdyn + 1) * sizeof *rsvals);
        rsnodes[0] = velo_ast_view_recv(n);
        size_t rdyn = 1;
        for (uint8_t i = 0; rt != NULL && i < rt->ndim; i++) {
            if (rt->dims[i] < 0) {
                rsnodes[rdyn++] = velo_ast_view_arg(n, i);
            }
        }
        cx_node_t *rspre = NULL;
        if (!cg_seq_call_default(cg, mod, n, rsnodes, nrdyn + 1, rsvals,
                                 &rspre)) {
            return cx_text(cg, "");
        }
        cx_push(cg, vseq, cx_text(cg, "velo_cgarray_reshape(velo__arena, "));
        cx_push(cg, vseq, rsvals[0]);
        cx_push(cg, vseq, cx_text(cg, ", (int64_t[]){"));
        rdyn = 1;
        for (uint8_t i = 0; rt != NULL && i < rt->ndim; i++) {
            cx_push(cg, vseq, cx_text(cg, i == 0 ? "" : ", "));
            if (rt->dims[i] < 0) {
                cx_push(cg, vseq, cx_text(cg, "(int64_t)("));
                cx_push(cg, vseq, rsvals[rdyn++]);
                cx_push(cg, vseq, cx_text(cg, ")"));
                continue;
            }
            cx_push(cg, vseq,
                    cx_textf(cg, "INT64_C(%lld)", (long long)rt->dims[i]));
        }
        cx_push(cg, vseq,
                cx_textf(cg, "}, %u, velo__err)",
                         rt != NULL ? (unsigned)rt->ndim : 0u));
        return cg_seq_finish(cg, rspre, vseq);
    }
    return NULL;
}

/* The bytes <-> Array conversions, each one call of the core the VM's rows
 * reach (velo/lang/bytesconv.h): `to_le_bytes` and `from_le_bytes` through
 * cgarray.h, `fs.read_into` through the per-program `int ! IoError` wrapper
 * (emit_read_into_eu_wrapper). NULL for any other call. */
static cx_node_t *
lower_call_bytesconv(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    if (velo_ast_call_is_to_le_bytes(n)) {
        const velo_ast_node_t *recv = velo_ast_view_recv(n);
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgarray_to_le_bytes(velo__arena, "
                         "VELO_DTYPE_%s, ",
                         array_dtype_name(recv->rtype)));
        cx_push(cg, seq, lower_native_expr(cg, mod, recv));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (velo_ast_call_is_from_le_bytes(n)) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgarray_from_le_bytes(velo__arena, "
                         "VELO_DTYPE_%s, ",
                         array_dtype_name(n->rtype)));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return seq;
    }
    if (velo_ast_call_is_fs_read_into(n)) {
        /* SEQUENCED: the File, the position and the Array in source order,
         * the VM's push order. */
        const velo_ast_node_t *nodes[3] = {n->items.items[0], n->items.items[1],
                                           n->items.items[2]};
        cx_node_t *vals[3];
        cx_node_t *pre = NULL;
        if (!cg_seq_call_default(cg, mod, n, nodes, 3, vals, &pre)) {
            return cx_text(cg, "");
        }
        cx_push(cg, seq, cx_text(cg, "velo_cgread_into_eu(velo__arena, "));
        cx_push(cg, seq, vals[0]);
        cx_push(cg, seq, cx_text(cg, ", (int64_t)("));
        cx_push(cg, seq, vals[1]);
        cx_push(cg, seq, cx_text(cg, "), "));
        cx_push(cg, seq, vals[2]);
        cx_push(cg, seq,
                cx_textf(cg, ", VELO_DTYPE_%s, velo__err)",
                         array_dtype_name(n->items.items[2]->rtype)));
        return cg_seq_finish(cg, pre, seq);
    }
    return NULL;
}

/* A block's constructor, the kernels and the views. */
cx_node_t *
lower_call_tensor(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is_array_new(n)) {
        return lower_call_array_new(cg, mod, n);
    }
    cx_node_t *bc = lower_call_bytesconv(cg, mod, n);
    if (bc != NULL) {
        return bc;
    }
    cx_node_t *r = lower_call_tensor_kernel(cg, mod, n);
    if (r == NULL) {
        r = lower_call_tensor_axis_reduce(cg, mod, n);
    }
    if (r == NULL) {
        r = lower_call_tensor_softmax(cg, mod, n);
    }
    if (r == NULL) {
        r = lower_call_tensor_norm(cg, mod, n);
    }
    if (r == NULL) {
        r = lower_call_tensor_take(cg, mod, n);
    }
    if (r == NULL) {
        r = lower_call_tensor_maxmin(cg, mod, n);
    }
    if (r == NULL) {
        r = lower_call_tensor_select(cg, mod, n);
    }
    if (r == NULL) {
        r = lower_call_tensor_view(cg, mod, n);
    }
    return r;
}
