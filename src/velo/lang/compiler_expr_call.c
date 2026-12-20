/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_expr_call.c
 * @brief VM compiler: a call expression.
 *
 * compile_call_expr lowers one VELO_AST_CALL node to bytecode (builtins,
 * constructors, task calls, methods), with the helpers only it uses.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_enum_mask (@flags bounded `~`) */
#include "velo/lang/bytecode.h"
#include "velo/lang/chan.h" /* _type_is_request, _elem_rides_envelope */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/dtype.h"      /* VELO_TENSOR_MAX_RANK (the shape bound) */
#include "velo/lang/exit_plan.h"  /* every escape's obligations */
#include "velo/lang/io_timeout.h" /* VELO_LANG_TIMEOUT_NONE */
#include "velo/lang/native.h"
#include "velo/lang/set_bulk.h"
#include "velo/lang/shared_lower.h" /* velo_lang_type_is_shared, ... */
#include "velo/lang/string.h"
#include "velo/lang/struct.h"        /* the layout stamps */
#include "velo/lang/tensorkern_nn.h" /* the norms' default eps */
#include "velo/lang/type.h"

/* Is @p t a List / Set / Dict, or a pointer-payload `T | None` of one? Their
 * str() is the render walker's text (STR_RENDER); one slot each. */
static bool
co_str_renders_container(const velo_lang_type_t *t)
{
    t = cc_resolve_tvar(t);
    if (t != NULL && t->kind == VELO_LT_OPTIONAL) {
        t = cc_resolve_tvar(t->elem);
    }
    return t != NULL && (t->kind == VELO_LT_LIST || t->kind == VELO_LT_SET ||
                         t->kind == VELO_LT_DICT || t->kind == VELO_LT_TUPLE);
}

/* Push every field of the constructor @p node of @p sdecl, in order: a
 * supplied argument per leading field, then each omitted trailing field's
 * DEFAULT (`field->b`, compiled in the struct's own module, the same
 * module-switch a task's param default gets). The checker already
 * validated the count and the defaults. Each value goes in at the LAYOUT's
 * field kind: a bare variant into a sum-typed field gains
 * its tag, so MAKE_STRUCT pops one width per field. @p li is the ctor
 * site's slayouts index (-1 after a failure: nothing is emitted). */
static void
compile_ctor_fields(compiler_t *co, const velo_ast_node_t *sdecl,
                    const velo_ast_node_t *node, int li)
{
    if (co->failed || li < 0) {
        return;
    }
    /* A constructor a long-lived store builds in the region (MM v4 T2):
     * each `str` field is copied into the long-lived pool. */
    bool built = velo_lang_exit_plan_value_placed(co->xplan, node);
    const velo_lang_struct_layout_t *L = co->chunk->slayouts[li];
    size_t nf = sdecl->items.count;
    for (size_t i = 0; i < nf && !co->failed; i++) {
        const velo_ast_node_t *val;
        if (i < node->items.count) {
            val = node->items.items[i];
            compile_expr(co, val);
        } else {
            val = sdecl->items.items[i]->b;
            uint16_t saved_mod = co->cur_mod;
            size_t saved_floor = co_default_scope_enter(co, sdecl->mod_id);
            compile_expr(co, val);
            co_default_scope_leave(co, saved_floor, saved_mod);
        }
        if (!co->failed && i < L->nfields) {
            emit_widen_to(co, pushed_value_kind(val),
                          (velo_vm_kind_t)L->kinds[i]);
            if (built && L->kinds[i] == VELO_LT_STRING) {
                emit(co, VELO_OP_LL_COPY,
                     VELO_LL_ARG(0, ll_placed_dest_arg(co, node)));
            }
        }
    }
}

/* Emit constructor @p node's MAKE_STRUCT of layout @p li, or LL_MAKE_STRUCT
 * when a long-lived store builds it in its region (MM v4 T2; exit_plan.h's
 * ll_placed and ll_placed_dests). */
static void
emit_make_struct(compiler_t *co, const velo_ast_node_t *node, int li)
{
    if (co->failed) {
        return;
    }
    if (!velo_lang_exit_plan_value_placed(co->xplan, node)) {
        emit(co, VELO_OP_MAKE_STRUCT, li);
        return;
    }
    if (li < 0 || li > VELO_LL_LOW(-1)) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a long-lived constructor's layout index does not "
                "fit its operand");
        return;
    }
    emit(co, VELO_OP_LL_MAKE_STRUCT,
         VELO_LL_ARG(li, ll_placed_dest_arg(co, node)));
}

/* print's keyword operands @p kwv (sep, end, file, flush; NULL where
 * absent) evaluate in the order the call writes them. When that shows
 * (velo_ast_kw_values_reorder), each non-inert one is evaluated ahead, in
 * written order, into a temp: @p kwt[q] is its slot, -1 for one compiled in
 * its place. */
static void
print_kw_ahead(compiler_t *co, const velo_ast_node_t *call,
               const velo_ast_node_t *const kwv[4], int kwt[4])
{
    for (int q = 0; q < 4; q++) {
        kwt[q] = -1;
    }
    if (!velo_ast_kw_values_reorder(call, kwv, 4)) {
        return;
    }
    for (size_t i = 0; i < call->items.count && !co->failed; i++) {
        const velo_ast_node_t *a = call->items.items[i];
        for (int q = 0; q < 4; q++) {
            if (a->kind != VELO_AST_KWARG || a->a != kwv[q] ||
                velo_ast_arg_is_inert(kwv[q])) {
                continue;
            }
            compile_expr(co, kwv[q]);
            kwt[q] =
                local_temp_kind(co, (velo_vm_kind_t)pushed_value_kind(kwv[q]));
            if (kwt[q] < 0) {
                return; /* out of memory: co->failed is set */
            }
            emit_store(co, kwt[q]);
        }
    }
}

/* A call that mutates its first operand in place (pop, popitem): copy-on-write
 * the receiver's root local first, so a foreign (shared) compound is
 * privatised before the mutation, as the generic native arm does. */
static void
compile_cow_receiver(compiler_t *co, const velo_ast_node_t *call)
{
    const velo_ast_node_t *root = NULL;
    int cow = cow_root_slot(co, call->items.items[0], &root);
    if (cow >= 0) {
        emit_cow_local(co, cow, root);
    }
}

bool
compile_timeout_operand(compiler_t *co, const velo_ast_node_t *e)
{
    if (e->kind == VELO_AST_NONE) {
        emit(co, VELO_OP_CONST, add_const_int(co, VELO_LANG_TIMEOUT_NONE));
        return true;
    }
    compile_expr(co, e);
    if (node_slot_kind(e) != (velo_vm_kind_t)VELO_LT_OPTIONAL) {
        return false;
    }
    emit(co, VELO_OP_TIMEOUT_OPT, 0);
    return true;
}

/* Push method call @p node's arguments after `self`, bound to @p md's
 * parameters as a task call's are (keywords, omitted defaults: the checker
 * proved the bind), each at its parameter's slot kind. Returns how many were
 * pushed; -1 when the compile failed. */
static int
compile_method_args(compiler_t *co, const velo_ast_node_t *node,
                    const velo_ast_node_t *md)
{
    velo_bind_result_t res;
    char errbuf[128];
    const velo_ast_node_t *at = node;
    if (velo_ast_bind_call(node, md, 1, VELO_LANG_MAX_ARGS, &res, errbuf,
                           sizeof errbuf, &at) < 0) {
        co_fail(co, VELO_ERROR_LANG_TYPE, at, "%s", errbuf);
        return -1;
    }
    compile_bound_args(co, &res, md, 1, NULL);
    return co->failed ? -1 : res.nfixed;
}

/* Method call @p node naming the regions of row @p lc (the exit plan's
 * ll_calls): a struct's method is never overridden, so it is a direct CALL
 * of the method, `self` first, the regions above the arguments (as a
 * destination task call's, compile_task_call_with_fn). */
static void
compile_method_dest_call(compiler_t *co, const velo_ast_node_t *node,
                         const velo_lang_ll_call_t *lc)
{
    int fn = -1;
    for (size_t f = 0; f < co->nfns && fn < 0; f++) {
        if (co->fns[f].decl == lc->callee) {
            fn = (int)f;
        }
    }
    if (fn < 0 || lc->callee->is_generator) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a destination method call has no function");
        return;
    }
    const velo_ast_node_t *md = lc->callee;
    compile_expr(co, node->a->a); /* self */
    if (co->failed || compile_method_args(co, node, md) < 0 ||
        !compile_ll_dest_regions(co, node, lc)) {
        return;
    }
    int call_at = emit_park(co, VELO_OP_CALL, fn, node, -1);
    if (call_at >= 0) {
        co->chunk->code[call_at].flags |=
            VELO_INSTR_LL_DESTS | VELO_INSTR_METHOD_RECV;
    }
}

void
compile_call_expr(compiler_t *co, const velo_ast_node_t *node)
{
    const velo_ast_node_t *callee = node->a;
    /* `shared Dict[K, V]()`: a TYPE callee, which no arm below reads. */
    if (callee->kind == VELO_AST_TYPE) {
        if (!cc_shared_call(co, node)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "a type called as a constructor that is not a "
                    "shared value's");
        }
        return;
    }
    if (compile_bytesconv_call(co, node)) {
        return; /* the bytes <-> Array conversions */
    }
    /* `Array[F32](n)` / `Array[F32, 8]()` — a zero-filled storage block.
     * Read off the CALL's own RECORDED TYPE rather than by
     * re-reading the bracket: the checker already decided that this
     * subscript-shaped callee is a construction and not an index (the T1
     * decision), and the block's format and length are exactly the two
     * fields of the type it recorded. Re-deriving them here would be a
     * second copy of that decision on a second axis. Ahead of every arm
     * below because the callee is an INDEX node, which they all assume
     * it is not.
     *
     * NO NULL GUARD ON `callee`, deliberately: a CALL always has one (the
     * parser cannot build one without it) and every arm below reads it
     * bare. A test here taught clang-analyzer that it CAN be NULL and
     * turned the NEXT arm's read into a reported null dereference — a
     * guard that manufactured a false positive out of an invariant. */
    if (node->rtype != NULL && node->rtype->kind == VELO_LT_ARRAY &&
        node->rtype->ndim > 0 && node->rtype->ndim <= VELO_TENSOR_MAX_RANK &&
        callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->a->kind == VELO_AST_IDENT) {
        if (shape_reached_backend_symbolic(co, node)) {
            return;
        }
        /* The extents, axis 0 first: a DYNAMIC axis takes the next call
         * argument, a fixed one pushes as the constant the type carries.
         * That is the checker's check_block_ctor_extents rule read off the
         * recorded type — one run-time extent per dynamic axis, in axis
         * order — which at rank 1 is T3's single length and at rank 2 is
         * `Tensor[F32](rows, cols)`. The C backend's arm
         * walks the same shape the same way. */
        size_t dyn_arg = 0;
        for (uint8_t i = 0; i < node->rtype->ndim && !co->failed; i++) {
            if (node->rtype->dims[i] < 0) { /* not statically known */
                if (dyn_arg >= node->items.count) {
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                            "internal: a dynamic extent has no argument");
                    return;
                }
                compile_tensor_int(co, node->items.items[dyn_arg++]);
            } else {
                emit(co, VELO_OP_CONST,
                     add_const_int(co, node->rtype->dims[i]));
            }
        }
        if (!co->failed) {
            emit(co, VELO_OP_ARRAY_NEW,
                 (int32_t)node->rtype->dtype |
                     ((int32_t)node->rtype->ndim << 8));
        }
        return;
    }
    /* The three ZERO-COPY VIEWS and THE THREE NAMED
     * KERNELS, keyed on the CHECKER's recorded call kind
     * AND on the callee's spelling AND on the receiver's recorded type —
     * see velo_ast_call_names_tensor_kernel's own doc (ast.h) for why
     * all three: `aux` is OVERLOADED between `velo_ast_call_kind_t` and
     * an ordinary struct method call's declaration-order receiver index
     * (`typecheck_call.c`'s `annotate(node, si)`, "the interpreters ignore
     * this" is that write's own stated contract), so `aux` alone is not
     * trustworthy (macro hardening MHF-S5's dogfood: `sqlparse.velo`'s
     * `_Lexer._at_end()` landed on `si == 44 ==
     * VELO_AST_CALL_BUILTIN_TENSOR_MATMUL` and dereferenced
     * `node->items.items[0]` on a node whose ARGS live in `node->a` — a
     * SIGSEGV), and the callee's name ALONE is not enough either (an
     * ordinary method genuinely named `sum`/`slice`/etc. on a struct
     * whose OWN index also collides would still misdispatch on a
     * name-only guard — review-caught). The receiver's type is the
     * third, closing test: only a real tensor kernel/view call has an
     * ARRAY receiver. Each pushes its operands and emits ONE opcode;
     * vm.c then calls the shared core, so no arithmetic is spelled on
     * this side. */
    {
        int32_t kk = node->aux;
        /* The TWO MATMUL SPELLINGS take one arm and differ only in the
         * opcode's `arg` (T6-3) — the same shape the C backend's arm has,
         * so neither backend can reach a different dispatch than the
         * other. */
        bool mm = velo_ast_call_is_matmul(kk);
        /* THE TRANSCENDENTAL KERNELS (classifier C4)
         * take the SAME arm RELU/SUM already share, told apart from RELU
         * only by which opcode/arg the tail below picks — see
         * velo_ast_call_is_tensor_unaryfn's own doc (ast.h) for why this
         * is a widened condition rather than a fourth arm. */
        bool unaryfn = velo_ast_call_is_tensor_unaryfn(kk);
        const velo_ast_node_t *kernel_recv = velo_ast_view_recv(node);
        bool kernel_recv_is_array = kernel_recv != NULL &&
                                    kernel_recv->rtype != NULL &&
                                    kernel_recv->rtype->kind == VELO_LT_ARRAY;
        /* `mean()` (classifier C5) joins SUM's own arm here,
         * widened by one opcode choice at the tail — the bare form is
         * the SAME shape (a receiver, no arguments), differing only in
         * which one-pop-one-push opcode it emits. */
        bool is_mean = kk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN;
        if (kernel_recv_is_array && velo_ast_call_names_tensor_kernel(node) &&
            (mm || velo_ast_call_is_tensor_relu_or_abs(kk) ||
             kk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM || unaryfn ||
             is_mean)) {
            compile_expr(co, velo_ast_view_recv(node));
            if (mm) {
                compile_expr(co, node->items.items[0]);
            }
            if (!co->failed) {
                emit_rk(
                    co,
                    mm ? VELO_OP_TENSOR_MATMUL
                    : kk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RELU
                        ? VELO_OP_TENSOR_RELU
                    : kk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ABS
                        ? VELO_OP_TENSOR_ABS
                    : unaryfn ? VELO_OP_TENSOR_UNARYFN
                    : is_mean ? VELO_OP_TENSOR_MEAN
                              : VELO_OP_TENSOR_SUM,
                    mm        ? (kk == (int32_t)
                                      VELO_AST_CALL_BUILTIN_TENSOR_MATMUL_ACCEL
                                     ? 1
                                     : 0)
                    : unaryfn ? velo_ast_tensor_unary_op(kk)
                              : 0,
                    node_slot_kind(node));
            }
            return;
        }
    }
    {
        /* THE AXIS-REDUCING KERNELS `sum(axis=k)` / `mean(axis=k)`
         * — the same THREE-WAY GUARD as the block
         * above, widened by ONE more operand: the axis value, the call
         * node's sole KWARG item, pushed after the receiver so the VM
         * opcode pops it first. */
        int32_t kk2 = node->aux;
        const velo_ast_node_t *ar_recv = velo_ast_view_recv(node);
        bool ar_recv_is_array = ar_recv != NULL && ar_recv->rtype != NULL &&
                                ar_recv->rtype->kind == VELO_LT_ARRAY;
        if (ar_recv_is_array && velo_ast_call_names_tensor_kernel(node) &&
            velo_ast_call_is_tensor_axis_reduce(kk2)) {
            compile_expr(co, ar_recv);
            if (!co->failed) {
                compile_tensor_int(co, node->items.items[0]->a);
            }
            if (!co->failed) {
                emit(co, VELO_OP_TENSOR_REDUCE_AXIS,
                     kk2 == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN_AXIS
                         ? 1
                         : 0);
            }
            return;
        }
    }
    {
        /* `t.max()` / `t.argmax()`, `t.top_k(k)`, `t.normalize([eps=e])`:
         * the receiver, then the operand (an absent eps its default). */
        const velo_ast_node_t *mx_recv = velo_ast_view_recv(node);
        if (mx_recv != NULL && mx_recv->rtype != NULL &&
            mx_recv->rtype->kind == VELO_LT_ARRAY &&
            velo_ast_call_names_tensor_kernel(node) &&
            (node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAX ||
             node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX ||
             node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TOP_K ||
             node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE)) {
            compile_expr(co, mx_recv);
            if (co->failed) {
                return;
            }
            if (node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TOP_K) {
                compile_tensor_int(co, node->items.items[0]);
                if (!co->failed) {
                    emit(co, VELO_OP_TENSOR_TOP_K, 0);
                }
                return;
            }
            if (node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE) {
                const velo_ast_node_t *eps = velo_ast_call_kwarg(node, "eps");
                if (eps != NULL) {
                    compile_expr(co, eps);
                } else {
                    emit(co, VELO_OP_CONST,
                         add_const(co,
                                   velo_lang_float(VELO_TENSOR_NORMALIZE_EPS),
                                   VELO_LT_FLOAT));
                }
                if (!co->failed) {
                    emit(co, VELO_OP_TENSOR_NORMALIZE, 0);
                }
                return;
            }
            emit_rk(co, VELO_OP_TENSOR_MAX,
                    node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX
                        ? 1
                        : 0,
                    node_slot_kind(node));
            return;
        }
        /* `t.take(ids)`: the receiver, then the ids. */
        const velo_ast_node_t *tk_recv = velo_ast_view_recv(node);
        if (tk_recv != NULL && tk_recv->rtype != NULL &&
            tk_recv->rtype->kind == VELO_LT_ARRAY &&
            velo_ast_call_names_tensor_kernel(node) &&
            node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TAKE &&
            node->items.count == 1) {
            compile_expr(co, tk_recv);
            if (!co->failed) {
                compile_expr(co, node->items.items[0]);
            }
            if (!co->failed) {
                emit(co, VELO_OP_TENSOR_TAKE, 0);
            }
            return;
        }
        /* `t.maximum(u)` / `t.minimum(u)`: the receiver, then the operand (a
         * tensor or a number), through the binary operators' own compile. */
        const velo_ast_node_t *mxm_recv = velo_ast_view_recv(node);
        if (mxm_recv != NULL && mxm_recv->rtype != NULL &&
            mxm_recv->rtype->kind == VELO_LT_ARRAY &&
            velo_ast_call_names_tensor_kernel(node) &&
            velo_ast_call_is_tensor_maxmin(node->aux) &&
            node->items.count == 1) {
            compile_tensor_binop(
                co, mxm_recv, node->items.items[0],
                node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAXIMUM
                    ? VELO_TENSOR_OP_MAX
                    : VELO_TENSOR_OP_MIN);
            return;
        }
        /* `t.layer_norm(g, b[, eps=e])` / `t.rms_norm(g[, eps=e])`: the
         * receiver, the positional scale (and shift), then eps, in source
         * order; an absent eps is pushed as its default. */
        const velo_ast_node_t *nm_recv = velo_ast_view_recv(node);
        if (nm_recv != NULL && nm_recv->rtype != NULL &&
            nm_recv->rtype->kind == VELO_LT_ARRAY &&
            velo_ast_call_names_tensor_kernel(node) &&
            (node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM ||
             node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RMS_NORM)) {
            bool layer =
                node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM;
            const velo_ast_node_t *eps = velo_ast_call_kwarg(node, "eps");
            size_t npos = layer ? 2 : 1;
            compile_expr(co, nm_recv);
            for (size_t i = 0; i < npos && !co->failed; i++) {
                compile_expr(co, node->items.items[i]);
            }
            if (!co->failed) {
                if (eps != NULL) {
                    compile_expr(co, eps);
                } else {
                    emit(co, VELO_OP_CONST,
                         add_const(co,
                                   velo_lang_float(
                                       layer ? VELO_TENSOR_LAYER_NORM_EPS
                                             : velo_tensor_rms_default_eps(
                                                   (velo_dtype_t)
                                                       nm_recv->rtype->dtype)),
                                   VELO_LT_FLOAT));
                }
            }
            if (!co->failed) {
                emit(co,
                     layer ? VELO_OP_TENSOR_LAYER_NORM
                           : VELO_OP_TENSOR_RMS_NORM,
                     0);
            }
            return;
        }
        /* `t.softmax(...)`: the same three-way guard. The keyword operands
         * run in source order (the call rule), an absent one as its default
         * (axis 0, causal False) pushed after them; the opcode's arg says
         * whether the causal flag or the axis ended up on top. */
        const velo_ast_node_t *sm_recv = velo_ast_view_recv(node);
        if (sm_recv != NULL && sm_recv->rtype != NULL &&
            sm_recv->rtype->kind == VELO_LT_ARRAY &&
            velo_ast_call_names_tensor_kernel(node) &&
            node->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SOFTMAX) {
            const velo_ast_node_t *axis = velo_ast_call_kwarg(node, "axis");
            const velo_ast_node_t *causal = velo_ast_call_kwarg(node, "causal");
            bool axis_on_top = false;
            compile_expr(co, sm_recv);
            for (size_t i = 0; i < node->items.count && !co->failed; i++) {
                const velo_ast_node_t *v = node->items.items[i]->a;
                if (v == axis) {
                    compile_tensor_int(co, v);
                    axis_on_top = true;
                } else if (v == causal) {
                    compile_expr(co, v);
                    axis_on_top = false;
                }
            }
            if (!co->failed && axis == NULL) {
                emit(co, VELO_OP_CONST, add_const_int(co, 0));
                axis_on_top = true;
            }
            if (!co->failed && causal == NULL) {
                emit(co, VELO_OP_CONST, add_const_bool(co, false));
                axis_on_top = false;
            }
            if (!co->failed) {
                emit(co, VELO_OP_TENSOR_SOFTMAX, axis_on_top ? 1 : 0);
            }
            return;
        }
    }
    {
        int32_t vk = node->aux;
        /* Same three-way GUARD as the matmul/relu/sum block above (its
         * doc comment and velo_ast_call_names_tensor_view's own (ast.h)
         * have the full finding): `aux`, the callee's spelling, AND the
         * receiver's recorded type, all three, before `vk` is trusted as
         * one of these three view kinds. */
        const velo_ast_node_t *view_recv = velo_ast_view_recv(node);
        bool view_recv_is_array = view_recv != NULL &&
                                  view_recv->rtype != NULL &&
                                  view_recv->rtype->kind == VELO_LT_ARRAY;
        if (view_recv_is_array && velo_ast_call_names_tensor_view(node) &&
            (vk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE ||
             vk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE ||
             vk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SLICE)) {
            compile_expr(co, velo_ast_view_recv(node));
            if (co->failed) {
                return;
            }
            if (vk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE) {
                emit(co, VELO_OP_TENSOR_TRANSPOSE, 0);
                return;
            }
            if (vk == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SLICE) {
                compile_tensor_int(co, velo_ast_view_arg(node, 0));
                compile_tensor_int(co, velo_ast_view_arg(node, 1));
                /* The OPTIONAL third arg: a step, compiled
                 * last (so it is popped FIRST) only when the program
                 * wrote one — `arg` tells the VM whether to expect it,
                 * the same presence-flag shape `matmul_accel` uses for
                 * its own one-bit variant. */
                const velo_ast_node_t *step = velo_ast_view_arg(node, 2);
                if (step != NULL) {
                    compile_tensor_int(co, step);
                }
                if (!co->failed) {
                    emit(co, VELO_OP_TENSOR_SLICE, step != NULL ? 1 : 0);
                }
                return;
            }
            /* reshape: the TARGET shape is the call's own recorded type
             * wherever the checker FOLDED it, and the bracket node itself
             * at every axis the checker left dynamic — the
             * recorded extent there is the -1 sentinel, which pushed as a
             * constant would name a shape no allocator produces. (That is
             * exactly what the fence-lift measured: `INT64_C(-1)` in the
             * emitted C and a "needs a contiguous source" fault from the
             * VM, for a program whose real mistake was nothing at all.)
             * The C backend's arm is the same walk. */
            if (node->rtype == NULL || node->rtype->kind != VELO_LT_ARRAY ||
                node->rtype->ndim == 0 ||
                node->rtype->ndim > VELO_TENSOR_MAX_RANK) {
                /* The `ndim == 0` half is project_type's OOM-degraded
                 * descriptor: BOTH backends refuse it in the same place,
                 * so a shape the C backend declines is not one the VM
                 * quietly builds at rank 0. */
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "internal: reshape has no recorded shape");
                return;
            }
            if (shape_reached_backend_symbolic(co, node)) {
                return;
            }
            for (uint8_t i = 0; i < node->rtype->ndim && !co->failed; i++) {
                if (node->rtype->dims[i] < 0) {
                    compile_tensor_int(co, velo_ast_view_arg(node, i));
                } else {
                    emit(co, VELO_OP_CONST,
                         add_const_int(co, node->rtype->dims[i]));
                }
            }
            if (!co->failed) {
                emit(co, VELO_OP_TENSOR_RESHAPE, (int32_t)node->rtype->ndim);
            }
            return;
        }
    }
    /* Dotted module call `math.sqrt(x)` (the checker tagged the ATTR): a
     * plain task call to the module's function, not a method call. Resolve
     * the function by (module, member) and emit exactly as a flat call —
     * the module carries in the resolved fn's mangled symbol, so nothing
     * downstream differs. Checked before the method case, which would
     * compile `math` as a value and fail. */
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux == VELO_AST_ATTR_MODULE_MEMBER) {
        int fn =
            TASK_FN(co, node,
                    module_fn_lookup(co, callee->a->text, callee->a->text_len,
                                     callee->text, callee->text_len));
        if (fn >= 0) {
            compile_task_call_with_fn(co, node, callee, fn);
            return;
        }
        /* A dotted struct constructor `shapes.Point(3, 4)`: build it
         * exactly as a flat ctor, on the module's struct decl (its mod_id
         * carries the C name). */
        const velo_ast_node_t *sdecl = CTOR_DECL(
            co, node,
            module_struct_lookup(co, callee->a->text, callee->a->text_len,
                                 callee->text, callee->text_len));
        if (sdecl != NULL) {
            /* Same field-default fill as the flat ctor above: push each
             * omitted trailing field's default (in the struct's module) so
             * MAKE_STRUCT always pops a full field count. */
            int li = ctor_slayout(co, sdecl, node);
            compile_ctor_fields(co, sdecl, node, li);
            emit_make_struct(co, node, li);
            return;
        }
        co_fail(co, VELO_ERROR_LANG_NAME, node,
                "unknown module task or struct '%.*s'", (int)callee->text_len,
                callee->text);
        return;
    }
    /* `o.f(x)` through a FUNCTION-TYPED FIELD: the checker
     * stamped the callee as the field read it is, so it is not a method
     * call -- it falls through to the call-through-value arm below, which
     * compiles the ATTR as a GET_FIELD (its aux is the field index). */
    if (callee->kind == VELO_AST_ATTR && !velo_ast_call_is_field_value(node)) {
        /* An ENUM receiver's method resolves STATICALLY,
         * unlike a struct's below: the enum type is known at
         * compile time and never subtyped, and an enum value carries NO
         * decl pointer at runtime to dispatch on (it erases to a bare
         * int64 — VELO_OP_CALL_METHOD's decl read
         * (velo_lang_struct_decl) would be garbage for one). Resolve
         * directly to its fns[] slot and emit an ordinary CALL with `self`
         * pushed first, exactly like a resolved task call.
         * pattern_enum_decl reads the receiver's recorded type the same way
         * the native backend's nominal_decl does. */
        const velo_ast_node_t *edecl = pattern_enum_decl(callee->a);
        if (edecl != NULL) {
            int fn = -1;
            for (size_t f = 0; f < co->nfns; f++) {
                if (co->fns[f].method_of == edecl &&
                    co->fns[f].name_len == callee->text_len &&
                    memcmp(co->fns[f].name, callee->text, callee->text_len) ==
                        0) {
                    fn = (int)f;
                    break;
                }
            }
            if (fn < 0) {
                co_fail(co, VELO_ERROR_LANG_NAME, node,
                        "%.*s has no method '%.*s'", (int)edecl->text_len,
                        edecl->text, (int)callee->text_len, callee->text);
                return;
            }
            compile_expr(co, callee->a); /* self, by value */
            if (co->failed ||
                compile_method_args(co, node, co->fns[fn].decl) < 0) {
                return;
            }
            /* Defensive, not reachable via the checker (which refuses a
             * generator enum method, DEC-68-1 residue): the total
             * answer is the eager collect driver rather than a
             * malformed lazy pull. */
            emit_park(co,
                      co->fns[fn].decl->is_generator ? VELO_OP_GEN_COLLECT
                                                     : VELO_OP_CALL,
                      fn, node, -1);
            return;
        }
        /* A method call naming regions for its destination parameters
         * (the exit plan's ll_calls; a struct receiver only): a direct
         * CALL of the method, as a destination task call is. */
        const velo_lang_ll_call_t *mlc =
            velo_lang_exit_plan_ll_call(co->xplan, node);
        if (mlc != NULL) {
            compile_method_dest_call(co, node, mlc);
            return;
        }
        /* Method call `obj.m(args)`: push the receiver (self) then the
         * args, and dispatch dynamically on the receiver's runtime struct
         * type (the checker has verified the method exists + the arg
         * types). */
        compile_expr(co, callee->a); /* self */
        /* A sum / protocol receiver is a two-slot cell: the dispatch
         * reads its OBJECT (the variant struct), so narrow it to the
         * pointer first (a None still faults in the arm).
         * The arguments go in at the method's declared parameter kinds
         * (one signature for every implementor, the checker's rule), and
         * the descriptor records the slots they occupy. */
        if (kind_is_cell(node_slot_kind(callee->a))) {
            emit(co, VELO_OP_NARROW, (int32_t)VELO_LT_STRUCT);
        }
        const velo_lang_type_t *rt = cc_resolve_tvar(callee->a->rtype);
        const velo_ast_node_t *mdecl =
            rt != NULL
                ? method_decl_of(rt->sdecl, callee->text, callee->text_len)
                : NULL;
        int margslots = 1;
        int nargs = (int)node->items.count;
        if (mdecl != NULL) {
            nargs = compile_method_args(co, node, mdecl);
            for (int i = 0; i < nargs; i++) {
                margslots += kind_is_cell(type_slot_kind(
                                 mdecl->items.items[i + 1]->rtype))
                                 ? 2
                                 : 1;
            }
        }
        for (int i = 0; mdecl == NULL && i < nargs && !co->failed; i++) {
            compile_expr(co, node->items.items[i]);
            velo_vm_kind_t pk = pushed_value_kind(node->items.items[i]);
            margslots += kind_is_cell(pk) ? 2 : 1;
        }
        if (co->failed) {
            return;
        }
        int mi =
            add_mcall(co, callee->text, callee->text_len, 1 + nargs, margslots);
        if (!co->failed) {
            note_rkind(co, emit_park(co, VELO_OP_CALL_METHOD, mi, node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* Dynamic call through a function VALUE: a non-name callee (e.g.
     * `(lambda x: x)(1)`) or a local variable holding a Func (a local
     * shadows a task of the same name). Push the callee, then the args,
     * then CALL_VALUE. */
    /* A PINNED builtin callee (a front-end synthesised call)
     * never resolves to a user local / struct / task of its name. */
    const bool pinned = velo_ast_callee_is_pinned_builtin(callee);
    int cslot = callee->kind == VELO_AST_IDENT && !pinned
                    ? local_get_kind(co, callee->text, callee->text_len,
                                     node_slot_kind(callee))
                    : -1;
    if (callee->kind != VELO_AST_IDENT || cslot >= 0) {
        if (callee->kind == VELO_AST_IDENT) {
            emit_load(co, cslot);
        } else {
            compile_expr(co, callee);
        }
        /* Each argument at the FUNCTION TYPE's parameter kind,
         * and the slots they occupy in the operand. */
        const velo_lang_type_t *ft = cc_resolve_tvar(callee->rtype);
        int vslots = 0;
        for (size_t i = 0; i < node->items.count && !co->failed; i++) {
            compile_expr(co, node->items.items[i]);
            velo_vm_kind_t pk =
                ft != NULL && ft->kind == VELO_LT_FUNC && i < ft->nelems
                    ? type_slot_kind(ft->elems[i])
                    : pushed_value_kind(node->items.items[i]);
            emit_widen_to(co, pushed_value_kind(node->items.items[i]), pk);
            vslots += kind_is_cell(pk) ? 2 : 1;
        }
        if (!co->failed) {
            note_rkind(co,
                       emit_park(co, VELO_OP_CALL_VALUE,
                                 VELO_CALL_VALUE_ARG(node->items.count, vslots),
                                 node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* Struct construction `Name(field0, …)`: push the fields, then build.
     */
    const velo_ast_node_t *sdecl =
        pinned
            ? NULL
            : CTOR_DECL(co, node,
                        co_struct_lookup(co, callee->text, callee->text_len));
    if (sdecl != NULL) {
        /* MAKE_STRUCT pops a fixed field count, so field DEFAULTS are
         * filled here: push a supplied arg per leading field, then each
         * omitted trailing field's default (`field->b`, compiled in the
         * struct's own module, the same module-switch a task's param
         * default gets). The checker already validated the count and the
         * defaults; this stays a backstop. */
        size_t nf = sdecl->items.count;
        if (node->items.count > nf) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "struct '%.*s' has %zu field(s), got %zu",
                    (int)sdecl->text_len, sdecl->text, nf, node->items.count);
            return;
        }
        int li = ctor_slayout(co, sdecl, node); /* the layout stamp */
        compile_ctor_fields(co, sdecl, node, li);
        emit_make_struct(co, node, li);
        return;
    }
    /* A user-defined task shadows a builtin of the same name (set/add/
     * len/…): resolve it as a normal call below. A method the checker
     * rewrote (`s.upper()` → `upper(s)`, node->flag) is NEVER shadowed,
     * though — it is definitively the string method, so a same-named user
     * `task upper` must not hijack it (the checker resolves it to the
     * native the same way, and the C backend dispatches off the recorded
     * kind). */
    if (cc_shared_call(co, node)) {
        return;
    }
    bool ushadow =
        !node->flag && !pinned &&
        TASK_FN(co, node, fn_lookup(co, callee->text, callee->text_len)) >= 0;
    /* set() -> empty set; set(xs) -> a set from a list. A constructor
     * (allocates), so it is a special form, not a native. */
    if (!ushadow && callee->text_len == 3 &&
        memcmp(callee->text, "set", 3) == 0) {
        if (node->items.count == 0) {
            emit(co, VELO_OP_MAKE_SET,
                 VELO_CONTAINER_ARG(0, node_elem_kind(node)));
        } else if (node->items.count == 1) {
            compile_expr(co, node->items.items[0]); /* the list */
            if (!co->failed) {
                emit(co, VELO_OP_SET_FROM_LIST,
                     VELO_CONTAINER_ARG(0, node_elem_kind(node)));
            }
        } else {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "set() takes no argument or a single list");
        }
        return;
    }
    /* range(stop) / range(start, stop) / range(start, stop, step): a lazy
     * integer sequence, built by MAKE_RANGE (no list materialised). */
    if (!ushadow && name_is(callee, "range") && node->items.count >= 1 &&
        node->items.count <= 3) {
        for (size_t i = 0; i < node->items.count && !co->failed; i++) {
            compile_expr(co, node->items.items[i]);
        }
        bool own = node == co->loop_range;
        co->loop_range_marked = own;
        emit(co, VELO_OP_MAKE_RANGE,
             (int32_t)node->items.count | (own ? VELO_MAKE_RANGE_LOOP : 0));
        return;
    }
    /* Channel builtins: Chan() constructs, send/recv are the conduit ops
     * (recv can park the VM-task). */
    if (!ushadow && name_is(callee, "Chan") && node->items.count <= 1) {
        /* The opcode ARG carries the bounded capacity (0 = unbounded); the
         * checker pinned a literal to a positive int within int32 (a
         * size literal included), so it decodes here without an error
         * path. Any other value is on the stack: VELO_CHAN_CAP_ON_STACK. */
        int64_t cap = 0;
        if (node->items.count == 1) {
            const velo_ast_node_t *a = node->items.items[0];
            if (a->kind == VELO_AST_KWARG) {
                a = a->a; /* Chan(cap=N): the digits live on the VALUE,
                           * not on the KWARG node */
            }
            if (a->kind == VELO_AST_INT) {
                if (a->text == NULL ||
                    !velo_lang_parse_int_literal(a->text, a->text_len, &cap)) {
                    cap = 0;
                }
            } else {
                compile_expr(co, a);
                if (co->failed) {
                    return;
                }
                cap = VELO_CHAN_CAP_ON_STACK;
            }
        }
        emit(co, VELO_OP_MAKE_CHAN, (int32_t)cap);
        if (node->rx_hold) {
            /* The minting task may itself receive on it (the
             * checker's receive summary): held for the channel's life. */
            emit(co, VELO_OP_CHAN_RX_OWNER, 0);
        }
        return;
    }
    if (!ushadow && name_is(callee, "send") && node->items.count == 2) {
        /* Bake the channel's STATIC element kind (Chan[T] -> T, off the
         * channel operand's rtype) so the VM packs the scalar by type, not
         * the runtime tag (de-box D). */
        velo_lang_type_kind_t ek = chan_elem_slot_kind(node->items.items[0]);
        int32_t eoff = chan_elem_type_arg(co, node->items.items[0], ek);
        compile_expr(co, node->items.items[0]); /* channel */
        if (!co->failed) {
            compile_expr(co, node->items.items[1]); /* value */
            emit_widen_to(co, pushed_value_kind(node->items.items[1]),
                          (velo_vm_kind_t)ek);
        }
        if (!co->failed) {
            emit_park(co, VELO_OP_CHAN_SEND, VELO_CONTAINER_ARG(eoff, ek), node,
                      -1);
        }
        return;
    }
    if (!ushadow && name_is(callee, "recv") && node->items.count == 2) {
        /* recv(ch, timeout=d): [channel, timeout ms], one bounded park
         * whose result is `T ! TimeoutError` (the checker refuses a request
         * channel here); `timeout=None` parks with no deadline. */
        const velo_ast_node_t *chn = node->items.items[0];
        const velo_ast_node_t *kw = node->items.items[1];
        if (kw->kind != VELO_AST_KWARG) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, kw,
                    "recv() only accepts the 'timeout' keyword argument");
            return;
        }
        velo_lang_type_kind_t ek = chan_elem_slot_kind(chn);
        int32_t eoff = chan_elem_type_arg(co, chn, ek);
        compile_expr(co, chn);
        bool may_be_none = false;
        if (!co->failed) {
            may_be_none = compile_timeout_operand(co, kw->a);
        }
        if (!co->failed) {
            const velo_ast_node_t *te =
                co_struct_lookup(co, "TimeoutError", 12);
            if (te != NULL) {
                int di = add_sdecl(co, te);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_timeouterror = di;
            }
            note_rkind(
                co,
                emit_park(co, VELO_OP_CHAN_RECV_TIMED,
                          VELO_CHAN_RECV_TIMED_ARG(eoff, ek, may_be_none), node,
                          -1),
                node_slot_kind(node));
        }
        return;
    }
    if (!ushadow && name_is(callee, "recv") && node->items.count == 1) {
        velo_lang_type_kind_t ek = chan_elem_slot_kind(node->items.items[0]);
        int32_t eoff = chan_elem_type_arg(co, node->items.items[0], ek);
        /* A REQUEST channel's recv takes a call and owes its reply
         * — its own opcode, same packing; the one
         * predicate decides, as on the C backend. */
        velo_opcode_t op = velo_lang_chan_type_is_request(
                               cc_resolve_tvar(node->items.items[0]->rtype))
                               ? VELO_OP_CHAN_RECV_CALL
                               : VELO_OP_CHAN_RECV;
        compile_expr(co, node->items.items[0]); /* channel */
        if (!co->failed) {
            emit_park(co, op, VELO_CONTAINER_ARG(eoff, ek), node, -1);
        }
        return;
    }
    if (!ushadow && name_is(callee, "ask") && node->items.count == 3) {
        /* ask(ch, v, timeout=d): [channel, value, timeout ms], CHAN_ASK's
         * post and parks bounded by one deadline; the result is
         * `Resp ! TimeoutError`. */
        const velo_ast_node_t *chn = node->items.items[0];
        const velo_ast_node_t *kw = node->items.items[2];
        if (kw->kind != VELO_AST_KWARG) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, kw,
                    "ask() only accepts the 'timeout' keyword argument");
            return;
        }
        velo_lang_type_kind_t ek = chan_elem_slot_kind(chn);
        int32_t eoff = chan_elem_type_arg(co, chn, ek);
        compile_expr(co, chn);
        if (!co->failed) {
            compile_expr(co, node->items.items[1]);
            emit_widen_to(co, pushed_value_kind(node->items.items[1]),
                          (velo_vm_kind_t)ek);
        }
        bool may_be_none = false;
        if (!co->failed) {
            may_be_none = compile_timeout_operand(co, kw->a);
        }
        if (!co->failed) {
            const velo_ast_node_t *te =
                co_struct_lookup(co, "TimeoutError", 12);
            if (te != NULL) {
                int di = add_sdecl(co, te);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_timeouterror = di;
            }
            note_rkind(co,
                       emit_park(co, VELO_OP_CHAN_ASK_TIMED,
                                 VELO_CHAN_ASK_TIMED_ARG(eoff, ek, may_be_none),
                                 node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    if (!ushadow && (name_is(callee, "ask") || name_is(callee, "reply")) &&
        node->items.count == 2) {
        /* ask(ch, v) / reply(ch, v) on a request channel.
         * ask packs the REQUEST element exactly as send does; reply packs
         * the REPLY type (the channel type's key) the same way, since
         * the receiver copies it into a holder the reply future owns. */
        bool is_ask = name_is(callee, "ask");
        const velo_ast_node_t *chn = node->items.items[0];
        velo_lang_type_kind_t ek;
        int32_t eoff;
        if (is_ask) {
            ek = chan_elem_slot_kind(chn);
            eoff = chan_elem_type_arg(co, chn, ek);
        } else {
            const velo_lang_type_t *ct = cc_resolve_tvar(chn->rtype);
            const velo_lang_type_t *rt =
                ct != NULL ? cc_resolve_tvar(ct->key) : NULL;
            ek = chan_slot_kind(rt);
            eoff = chan_type_arg(co, chn, rt, ek);
        }
        compile_expr(co, chn); /* channel */
        if (!co->failed) {
            compile_expr(co, node->items.items[1]); /* value */
            emit_widen_to(co, pushed_value_kind(node->items.items[1]),
                          (velo_vm_kind_t)ek);
        }
        if (!co->failed) {
            if (is_ask) {
                /* the REPLY's kind: the call's own type */
                note_rkind(co,
                           emit_park(co, VELO_OP_CHAN_ASK,
                                     VELO_CONTAINER_ARG(eoff, ek), node, -1),
                           node_slot_kind(node));
            } else {
                emit(co, VELO_OP_CHAN_REPLY, VELO_CONTAINER_ARG(eoff, ek));
            }
        }
        return;
    }
    if (!ushadow && name_is(callee, "close") && node->items.count == 1 &&
        node->items.items[0]->rtype != NULL &&
        node->items.items[0]->rtype->kind == VELO_LT_CHAN) {
        /* The CHANNEL close only — a File/Socket close falls through to
         * the native-table path (claiming the name compiled close(File)
         * to OP_CHAN_CLOSE on the first cut). */
        compile_expr(co, node->items.items[0]); /* channel */
        if (!co->failed) {
            emit(co, VELO_OP_CHAN_CLOSE, 0);
        }
        return;
    }
    /* File input: readline/read/lines are cooperative reads (they can
     * park), so they compile to VELO_OP_IO_READ (mode 0/1/2/3), not a
     * native.
     */
    if (!ushadow && node->items.count == 2 && name_is(callee, "read")) {
        /* read(f, n): at most n bytes, "" at EOF (mode 3, [File, n]). */
        compile_expr(co, node->items.items[0]); /* the File */
        compile_expr(co, node->items.items[1]); /* n */
        if (!co->failed) {
            emit_park(co, VELO_OP_IO_READ, 3, node, -1);
        }
        return;
    }
    if (!ushadow && node->items.count == 1 &&
        (name_is(callee, "readline") || name_is(callee, "read") ||
         name_is(callee, "lines"))) {
        int32_t mode = name_is(callee, "readline") ? 0
                       : name_is(callee, "read")   ? 1
                                                   : 2;
        compile_expr(co, node->items.items[0]); /* the File */
        if (!co->failed) {
            emit_park(co, VELO_OP_IO_READ, mode, node, -1);
        }
        return;
    }
    /* s.chars() -> List[char]: the checker rewrote the method to the free
     * form chars(s) (node->flag, so never ushadow'd). No native (the RET
     * kinds can't spell List[char]); compile the str, then VELO_OP_CHARS
     * decodes it. */
    if (!ushadow && name_is(callee, "chars") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the str */
        if (!co->failed) {
            /* A RUNTIME receiver's chars() is fallible (the checker
             * recorded `List[char] ! ValueError`): bake the ambient
             * decl and set the union-mode arg, so a malformed input
             * yields the ValueError VALUE instead of a fault. A
             * literal receiver stayed infallible (arg 0, faults only
             * on OOM — the checker proved the decode). */
            bool eu =
                node->rtype != NULL && node->rtype->kind == VELO_LT_ERRUNION;
            if (eu) {
                const velo_ast_node_t *ve =
                    co_struct_lookup(co, "ValueError", 10);
                if (ve != NULL) {
                    int di = add_sdecl(co, ve);
                    if (co->failed) {
                        return;
                    }
                    co->chunk->eu_valueerror = di;
                }
            }
            emit(co, VELO_OP_CHARS, eu ? 1 : 0);
        }
        return;
    }
    /* The bytes conversions: the checker rewrote each
     * method to its free form with the receiver as items[0] (node->flag,
     * never ushadow'd), and resolved the constructor at its call site.
     * encode(s) is the IDENTITY: a velo str IS UTF-8 bytes and
     * the two types share one runtime object, so compiling the receiver
     * is the whole lowering — no opcode. */
    if (!ushadow && name_is(callee, "encode") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the str, rebound */
        return;
    }
    if (!ushadow && name_is(callee, "hex") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the bytes */
        if (!co->failed) {
            emit(co, VELO_OP_BYTES_HEX, 0);
        }
        return;
    }
    if (!ushadow && name_is(callee, "decode") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the bytes */
        if (!co->failed) {
            /* chars()'s shape: a RUNTIME receiver's decode() is fallible
             * (the checker recorded `str ! ValueError`) — bake the
             * ambient decl and set union mode; a literal receiver was
             * validated by the checker (arg 0, cannot fail). */
            bool eu =
                node->rtype != NULL && node->rtype->kind == VELO_LT_ERRUNION;
            if (eu) {
                const velo_ast_node_t *ve =
                    co_struct_lookup(co, "ValueError", 10);
                if (ve != NULL) {
                    int di = add_sdecl(co, ve);
                    if (co->failed) {
                        return;
                    }
                    co->chunk->eu_valueerror = di;
                }
            }
            emit(co, VELO_OP_DECODE_UTF8, eu ? 1 : 0);
        }
        return;
    }
    if (!ushadow && name_is(callee, "str") && node->items.count == 1 &&
        node_slot_kind(node->items.items[0]) == VELO_LT_OPTIONAL) {
        /* str() of a by-value `T | None` (and so an f-string hole):
         * STR_OPT renders by the payload's kind, which the cell's tag
         * alone cannot tell (a char's tag is an int's). */
        const velo_ast_node_t *oa = node->items.items[0];
        const velo_lang_type_t *ot = cc_resolve_tvar(oa->rtype);
        compile_expr(co, oa);
        emit(co, VELO_OP_STR_OPT,
             (int32_t)velo_lang_slot_kind_of_type(
                 cc_resolve_tvar(ot != NULL ? ot->elem : NULL)));
        return;
    }
    if (!ushadow && name_is(callee, "str") && node->items.count == 1 &&
        co_str_renders_container(node->items.items[0]->rtype)) {
        /* str() of a List/Set/Dict/Tuple (or a pointer-payload optional of
         * one): the text a print of the value writes, through the print sites'
         * baked type and descriptor. */
        const velo_ast_node_t *ra = node->items.items[0];
        compile_expr(co, ra);
        int toff = (int)co->chunk->nprint_types;
        if (!co->failed && store_print_type(co, ra->rtype, true) < 0) {
            return; /* OOM */
        }
        if (!co->failed) {
            emit(co, VELO_OP_STR_RENDER, toff);
        }
        return;
    }
    if (!ushadow && name_is(callee, "bytes") && node->items.count == 1) {
        const velo_ast_node_t *a0 = node->items.items[0];
        if (a0->rtype != NULL && a0->rtype->kind == VELO_LT_ARRAY) {
            /* bytes(Array[U8]) is the EXACT twin of str(Array[U8])
             * (DEC-B-9): the same `str` native row's array arm mints the
             * byte copy, and only the recorded static type differs. */
            int snat = velo_lang_native_find("str", 3);
            if (snat < 0) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "internal: 'str' has no native");
                return;
            }
            compile_expr(co, a0);
            int koff = store_native_arg_kinds(
                co, (const velo_ast_node_t *const *)node->items.items, NULL, 1);
            if (co->failed) {
                return;
            }
            emit_rk(co, VELO_OP_CALL_NATIVE, VELO_NATIVE_ARG(koff, snat, 1),
                    node_slot_kind(node));
            return;
        }
        compile_expr(co, a0); /* the List[int] */
        if (!co->failed) {
            emit(co, VELO_OP_BYTES_FROM_LIST, 0);
        }
        return;
    }
    /* s.split(sep) -> List[str]: the checker rewrote the
     * method to the free form split(s, sep) (node->flag). No native (the
     * RET kinds can't spell List[str]); compile s then sep, then
     * VELO_OP_SPLIT builds the list. An empty sep FAULTS at runtime (a
     * bad-argument-value posture, never a checked union), so there is no
     * union-mode arg to bake here, unlike chars(). */
    bool is_rsplit = name_is(callee, "rsplit");
    if (!ushadow && (name_is(callee, "split") || is_rsplit) &&
        (node->items.count == 2 || node->items.count == 3)) {
        compile_expr(co, node->items.items[0]); /* the str */
        compile_expr(co, node->items.items[1]); /* the separator */
        if (node->items.count == 3) {
            compile_expr(co, node->items.items[2]); /* maxsplit */
        }
        if (!co->failed) { /* bit 1: a maxsplit, bit 0: from the right */
            emit(co, VELO_OP_SPLIT,
                 (node->items.count == 3 ? 2 : 0) | (is_rsplit ? 1 : 0));
        }
        return;
    }
    /* s.splitlines() -> List[str]: same shape, one arg, never faults. */
    if (!ushadow && name_is(callee, "splitlines") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the str */
        if (!co->failed) {
            emit(co, VELO_OP_SPLITLINES, 0);
        }
        return;
    }
    /* d.keys() / d.values() -> a list of the dict's keys/values (rewritten
     * to the free form keys(d)/values(d)); d.get(k, default) -> the value
     * or a default. Dedicated opcodes (the result type is not a native
     * RET). */
    /* xs + ys / xs * n / n * xs (the rewrite's reserved callees): a new
     * list from a dedicated opcode (its pool is the run's). */
    if (node->flag && node->items.count == 2 &&
        (node->aux == VELO_AST_CALL_BUILTIN_LIST_CONCAT ||
         node->aux == VELO_AST_CALL_BUILTIN_LIST_REPEAT ||
         node->aux == VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT)) {
        compile_expr(co, node->items.items[0]);
        compile_expr(co, node->items.items[1]);
        if (!co->failed) {
            emit(co,
                 node->aux == VELO_AST_CALL_BUILTIN_LIST_CONCAT
                     ? VELO_OP_LIST_CONCAT
                     : VELO_OP_LIST_REPEAT,
                 node->aux == VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT ? 1 : 0);
        }
        return;
    }
    /* xs.pop() -> the last element (rewritten to the free form pop(xs));
     * a dedicated opcode — the element type is not a native RET kind. The
     * checker's kind says which container: a list (pop(), pop(i)), a set
     * (pop()) or a dict (pop(k), pop(k, default)); each mutates its
     * receiver, so a foreign compound is privatised first. */
    if (!ushadow && name_is(callee, "pop") && node->items.count >= 1 &&
        node->items.count <= 3) {
        compile_cow_receiver(co, node);
        compile_expr(co, node->items.items[0]); /* the container */
        bool key_cell = false;
        for (size_t i = 1; i < node->items.count && !co->failed; i++) {
            if (i == 1 && node->aux == VELO_AST_CALL_BUILTIN_DICT_POP) {
                key_cell = compile_key_operand(co, node->items.items[1],
                                               node->items.items[0]);
            } else {
                compile_expr(co, node->items.items[i]); /* i, k, default */
            }
        }
        if (!co->failed) {
            /* the arg IS the element's site kind */
            velo_vm_kind_t pk = node_slot_kind(node);
            velo_opcode_t op = VELO_OP_LIST_POP;
            if (node->aux == VELO_AST_CALL_BUILTIN_SET_POP) {
                op = VELO_OP_SET_POP;
            } else if (node->aux == VELO_AST_CALL_BUILTIN_DICT_POP) {
                op = node->items.count == 3 ? VELO_OP_DICT_POP_OR
                                            : VELO_OP_DICT_POP;
                if (node->items.count == 3) { /* the default is the result
                                                 on a miss: at its kind */
                    emit_widen_to(co, pushed_value_kind(node->items.items[2]),
                                  pk);
                }
            } else if (node->items.count == 2) {
                op = VELO_OP_LIST_POP_AT;
            }
            emit_rk(co, op, VELO_KEY_CELL_ARG((int32_t)pk, key_cell), pk);
        }
        return;
    }
    /* d.popitem() -> the last entry as a (key, value) tuple. */
    if (!ushadow && name_is(callee, "popitem") && node->items.count == 1) {
        compile_cow_receiver(co, node);
        compile_expr(co, node->items.items[0]); /* the dict */
        int32_t toff = co->failed ? -1 : intern_tuple_kinds(co, node->rtype, 2);
        if (!co->failed) {
            /* a uniform pair (K == V) is a list: arity 0 and its kind */
            emit(co, VELO_OP_DICT_POPITEM,
                 toff >= 0 ? VELO_TUPLE_ARG(toff, 2)
                           : VELO_TUPLE_ARG(list_elem_kind(node->rtype), 0));
        }
        return;
    }
    /* x.copy() -> the SHALLOW copy of a list / dict / set / struct / sum
     * / protocol / array (the method rewrite's free form,
     * node->flag). A dedicated opcode: the arg is the receiver's slot
     * kind (its width), the result the same kind. */
    if (!ushadow && node->flag && name_is(callee, "copy") &&
        node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the receiver */
        if (!co->failed) {
            velo_lang_type_kind_t ck = pushed_value_kind(node->items.items[0]);
            emit(co, VELO_OP_COPY, (int32_t)ck);
        }
        return;
    }
    /* x.deepcopy() -> the DEEP copy (node->flag, the method
     * rewrite's free form). The copier dispatches on the receiver's full
     * static type, so it rides a print_types row (the COW_VALUE
     * shape). */
    if (!ushadow && node->flag && name_is(callee, "deepcopy") &&
        node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the receiver */
        if (!co->failed) {
            int off = store_print_type(
                co, cc_resolve_tvar(node->items.items[0]->rtype), false);
            if (off >= 0) {
                emit(co, VELO_OP_DEEPCOPY, VELO_DEEPCOPY_ARG(off, false));
            }
        }
        return;
    }
    if (!ushadow && name_is(callee, "keys") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the dict */
        if (!co->failed) {
            emit(co, VELO_OP_DICT_VIEW, 0);
        }
        return;
    }
    if (!ushadow && name_is(callee, "values") && node->items.count == 1) {
        compile_expr(co, node->items.items[0]); /* the dict */
        if (!co->failed) {
            emit(co, VELO_OP_DICT_VIEW, 1);
        }
        return;
    }
    if (node->aux == VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT &&
        node->items.count == 3) {
        /* A store, as `d[k] = v`: CoW the root before mutating, and a
         * foreign value is privatised by its static type. */
        const velo_ast_node_t *droot = NULL;
        int cow = cow_root_slot(co, node->items.items[0], &droot);
        if (cow >= 0) {
            emit_cow_local(co, cow, droot);
        }
        compile_expr(co, node->items.items[0]); /* the dict */
        bool key_cell =
            compile_key_operand(co, node->items.items[1], node->items.items[0]);
        compile_expr(co, node->items.items[2]); /* the value */
        if (!co->failed) {
            velo_vm_kind_t vk = node_slot_kind(node);
            emit_widen_to(co, pushed_value_kind(node->items.items[2]), vk);
            int off = store_print_type(co, node->rtype, false);
            if (off >= 0) {
                emit(co, VELO_OP_COW_VALUE, off);
            }
            emit_rk(co, VELO_OP_DICT_SETDEFAULT,
                    VELO_KEY_CELL_ARG((int32_t)vk, key_cell), vk);
        }
        return;
    }
    if (!ushadow && name_is(callee, "get") &&
        (node->items.count == 3 || node->items.count == 2)) {
        compile_expr(co, node->items.items[0]); /* the dict */
        bool key_cell =
            compile_key_operand(co, node->items.items[1], node->items.items[0]);
        /* the default; `d.get(k)`'s is None (its result is optional) */
        bool none_dflt = node->items.count == 2;
        if (none_dflt) {
            emit(co, VELO_OP_CONST, add_const_none(co));
        } else {
            compile_expr(co, node->items.items[2]);
        }
        if (!co->failed) {
            /* The default IS the result on the missing-key path: into
             * the value kind, which the arg carries so the arm knows
             * the default's width. */
            velo_vm_kind_t vk = node_slot_kind(node);
            emit_widen_to(co,
                          none_dflt ? VELO_LT_NONE
                                    : pushed_value_kind(node->items.items[2]),
                          vk);
            emit_rk(co, VELO_OP_DICT_GET,
                    VELO_KEY_CELL_ARG((int32_t)vk, key_cell), vk);
        }
        return;
    }
    /* File output: write(f, s) is a cooperative write (it can park), so it
     * compiles to VELO_OP_IO_WRITE, not the nat_write native. */
    if (!ushadow && node->items.count == 2 && name_is(callee, "write")) {
        compile_expr(co, node->items.items[0]); /* the File */
        compile_expr(co, node->items.items[1]); /* the str */
        if (!co->failed) {
            emit_park(co, VELO_OP_IO_WRITE, 0, node, -1);
        }
        return;
    }
    /* sock_recv(s) parks on the fd (a dedicated opcode); listen is a
     * synchronous native (resolved below), sock_send rides sock_write's
     * SOCK_WRITE arm. */
    if (!ushadow && node->items.count == 1 && name_is(callee, "sock_recv")) {
        compile_expr(co, node->items.items[0]); /* the Socket */
        if (!co->failed) {
            note_rkind(co, emit_park(co, VELO_OP_SOCK_RECV, 0, node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* accept(s[, timeout=<duration>]) -> `Socket ! IoError`: one opcode with
     * a timeout operand above the Socket, which an absent keyword fills with
     * None (no deadline). It needs the ambient IoError bake sock_read's timed
     * arm does. The checker admits at most 2 items; the keyword is
     * re-validated here as a backstop. */
    if (!ushadow && (node->items.count == 1 || node->items.count == 2) &&
        name_is(callee, "accept")) {
        const velo_ast_node_t *kw =
            node->items.count == 2 ? node->items.items[1] : NULL;
        if (kw != NULL && (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                           memcmp(kw->text, "timeout", 7) != 0)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, kw,
                    "accept() only accepts the 'timeout' keyword "
                    "argument");
            return;
        }
        compile_expr(co, node->items.items[0]); /* the Socket */
        bool may_be_none = true;
        if (!co->failed) {
            if (kw != NULL) {
                may_be_none = compile_timeout_operand(co, kw->a);
            } else {
                emit(co, VELO_OP_CONST,
                     add_const_int(co, VELO_LANG_TIMEOUT_NONE));
            }
        }
        if (!co->failed) {
            const velo_ast_node_t *io = co_struct_lookup(co, "IoError", 7);
            if (io != NULL) {
                int di = add_sdecl(co, io);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_ioerror = di;
            }
            note_rkind(co,
                       emit_park(co, VELO_OP_SOCK_ACCEPT,
                                 VELO_SOCK_ACCEPT_ARG(may_be_none), node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* connect(path) / connect(host, port), each with an optional
     * `timeout=`: one parking opcode. Operands run in source order and
     * stay on the stack across the park; an untimed connect pushes
     * VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS as its timeout. */
    if (!ushadow && name_is(callee, "connect")) {
        size_t n = node->items.count;
        const velo_ast_node_t *kw = node->items.items[n - 1];
        bool timed = kw->kind == VELO_AST_KWARG;
        size_t positional = timed ? n - 1 : n;
        compile_expr(co, node->items.items[0]); /* the address */
        if (!co->failed && positional == 2) {
            compile_expr(co, node->items.items[1]); /* the port */
        }
        bool may_be_none = false;
        if (!co->failed && timed) {
            may_be_none = compile_timeout_operand(co, kw->a);
        } else if (!co->failed) {
            emit(co, VELO_OP_CONST,
                 add_const_int(co, VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS));
        }
        if (!co->failed) {
            const velo_ast_node_t *io = co_struct_lookup(co, "IoError", 7);
            if (io != NULL) {
                int di = add_sdecl(co, io);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_ioerror = di;
            }
            note_rkind(co,
                       emit_park(co, VELO_OP_SOCK_CONNECT,
                                 VELO_SOCK_CONNECT_ARG(positional == 2, true,
                                                       may_be_none),
                                 node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* sock_read(s, max[, timeout=<duration>]) parks too,
     * so it is a dedicated opcode
     * like accept/sock_recv above -- but unlike them it returns
     * `str ! IoError`, so it needs the SAME ambient-IoError bake the
     * generic native path below does for FILE_EU/SOCKET_EU: a dedicated
     * opcode bypasses that path entirely, so this is the one site for it.
     * The checker admits at most 3 items (2 positional + an optional
     * `timeout` KWARG, typecheck_call.c's own sock_read arm) and validates
     * the 3rd is that kwarg -- but a 3rd item is re-validated here too
     * as a backstop, the same defensiveness print()'s own kwarg arm
     * takes just below, rather than trusting the checker's kwarg check.
     * sock_write is its own dedicated opcode just below this one. */
    if (!ushadow && (node->items.count == 2 || node->items.count == 3) &&
        (name_is(callee, "sock_read") || name_is(callee, "sock_read_bytes"))) {
        bool has_timeout = node->items.count == 3;
        /* `sock_read_bytes` is the SAME opcode:
         * the minted object is the same binary-safe string and only the
         * checker's recorded result type differs. The bit feeds a fault
         * MESSAGE and nothing else (bytecode.h). */
        bool is_bytes = name_is(callee, "sock_read_bytes");
        if (has_timeout) {
            const velo_ast_node_t *kw = node->items.items[2];
            if (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                memcmp(kw->text, "timeout", 7) != 0) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, kw,
                        "%.*s() only accepts the 'timeout' keyword "
                        "argument",
                        (int)callee->text_len, callee->text);
                return;
            }
        }
        compile_expr(co, node->items.items[0]); /* the Socket */
        compile_expr(co, node->items.items[1]); /* max */
        bool may_be_none = false;
        if (has_timeout && !co->failed) {
            may_be_none = compile_timeout_operand(co, node->items.items[2]->a);
        }
        if (!co->failed) {
            const velo_ast_node_t *io = co_struct_lookup(co, "IoError", 7);
            if (io != NULL) {
                int di = add_sdecl(co, io);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_ioerror = di;
            }
            note_rkind(co,
                       emit_park(co, VELO_OP_SOCK_READ,
                                 VELO_SOCK_READ_ARG(has_timeout, is_bytes,
                                                    may_be_none),
                                 node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* sock_write(s, data[, timeout=<duration>]): parks on writability like
     * sock_read, under the same ambient-IoError bake. The untimed form is the
     * same opcode with VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS pushed in the
     * timeout slot (`timeout=None` is none, 0 polls: io_timeout.h), so no
     * write ever blocks a thread. The 3rd item's shape is re-validated here
     * for the same backstop reason sock_read's own arm gives. sock_send is the
     * same opcode with the framed bit (VELO_SOCK_WRITE_FRAMED_BIT): one frame,
     * None, faults. */
    if (!ushadow && (node->items.count == 2 || node->items.count == 3) &&
        (name_is(callee, "sock_write") || name_is(callee, "sock_write_bytes") ||
         name_is(callee, "sock_send"))) {
        bool framed = name_is(callee, "sock_send");
        const velo_ast_node_t *kw =
            node->items.count == 3 ? node->items.items[2] : NULL;
        if (kw != NULL && (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                           memcmp(kw->text, "timeout", 7) != 0)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, kw,
                    "%.*s() only accepts the 'timeout' keyword "
                    "argument",
                    (int)callee->text_len, callee->text);
            return;
        }
        compile_expr(co, node->items.items[0]); /* the Socket */
        compile_expr(co, node->items.items[1]); /* data */
        bool may_be_none = false;
        if (!co->failed && kw != NULL) {
            may_be_none = compile_timeout_operand(co, kw->a);
        } else if (!co->failed) {
            emit(co, VELO_OP_CONST,
                 add_const_int(co, VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS));
        }
        if (!co->failed && !framed) {
            const velo_ast_node_t *io = co_struct_lookup(co, "IoError", 7);
            if (io != NULL) {
                int di = add_sdecl(co, io);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_ioerror = di;
            }
        }
        if (!co->failed) {
            note_rkind(co,
                       emit_park(co, VELO_OP_SOCK_WRITE,
                                 VELO_SOCK_WRITE_ARG(
                                     name_is(callee, "sock_write_bytes"),
                                     framed, may_be_none),
                                 node, -1),
                       node_slot_kind(node));
        }
        return;
    }
    /* set_priority(band): a special form rather than a native, because it
     * acts on the RUNNING TASK — which a native never sees
     * (velo_lang_native_ctx_t carries pools and argument kinds, not a task
     * header). The VM applies it through the task's own vm_state. */
    if (!ushadow && name_is(callee, "set_priority")) {
        if (node->items.count == 1) {
            compile_expr(co, node->items.items[0]);
            if (!co->failed) {
                emit(co, VELO_OP_SET_PRIORITY, 0);
                /* Every expression form leaves a value; this one's is
                 * None, which the enclosing EXPR_STMT then pops — the same
                 * shape print() uses. */
                emit(co, VELO_OP_CONST, add_const_none(co));
            }
        } else {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "set_priority() takes exactly one argument");
        }
        return;
    }
    /* print(…, sep=, end=, file=, flush=): a special form (not a
     * native) because of the keywords. Push the positional args, then
     * sep, end and the target (the File, or None for the print stream),
     * then the `flush=` bool when there is one (VELO_PRINT_FLUSH), then
     * VELO_OP_PRINT. */
    if (!ushadow && name_is(callee, "print")) {
        const velo_ast_node_t *file_expr = NULL;
        const velo_ast_node_t *sep_expr = NULL;
        const velo_ast_node_t *end_expr = NULL;
        const velo_ast_node_t *flush_expr = NULL;
        bool seen_kw = false;
        int npos = 0;
        for (size_t i = 0; i < node->items.count && !co->failed; i++) {
            const velo_ast_node_t *arg = node->items.items[i];
            if (arg->kind == VELO_AST_KWARG) {
                const velo_ast_node_t **slot =
                    arg->text_len == 4 && memcmp(arg->text, "file", 4) == 0
                        ? &file_expr
                    : arg->text_len == 3 && memcmp(arg->text, "sep", 3) == 0
                        ? &sep_expr
                    : arg->text_len == 3 && memcmp(arg->text, "end", 3) == 0
                        ? &end_expr
                    : arg->text_len == 5 && memcmp(arg->text, "flush", 5) == 0
                        ? &flush_expr
                        : NULL;
                if (slot == NULL) {
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, arg,
                            "print() only accepts the 'file', 'sep', "
                            "'end' and 'flush' keywords");
                    return;
                }
                if (*slot != NULL) {
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, arg,
                            "print() got a keyword twice");
                    return;
                }
                *slot = arg->a;
                seen_kw = true;
            } else if (seen_kw) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, arg,
                        "print() argument after a keyword argument");
                return;
            } else {
                compile_expr(co, arg);
                if (co->failed) {
                    return; /* compile error / OOM */
                }
                npos++;
            }
        }
        if (co->failed) {
            return;
        }
        /* The positional arg types are appended consecutively from here
         * so OP_PRINT can render each by type (de-box D) -- only AFTER
         * every arg is compiled: an arg's own code may append to the same
         * table (a by-ref recv/send's element type, a COW key), and an
         * entry interleaved between two arg types shifted every later
         * render onto the wrong type (`print(recv(ch) ==
         * None)` printed `<value>`). */
        int types_off = (int)co->chunk->nprint_types;
        if ((uint32_t)types_off > (UINT32_MAX >> 9)) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "too many print sites in one chunk");
            return;
        }
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arg = node->items.items[i];
            if (arg->kind != VELO_AST_KWARG &&
                store_print_type(co, arg->rtype, true) < 0) {
                return; /* OOM */
            }
        }
        /* The keyword operands go on the stack in a fixed order: sep,
         * end, file, then flush. A missing sep, end or file is None (the
         * default); a missing flush pushes nothing. They EVALUATE in the
         * order written: print_kw_ahead evaluates them ahead into temps
         * when that order differs observably. */
        const velo_ast_node_t *kwv[4] = {sep_expr, end_expr, file_expr,
                                         flush_expr};
        int kwt[4];
        print_kw_ahead(co, node, kwv, kwt);
        for (int q = 0; q < 4 && !co->failed; q++) {
            if (kwt[q] >= 0) {
                emit_load(co, kwt[q]);
            } else if (kwv[q] != NULL) {
                compile_expr(co, kwv[q]);
            } else if (q < 3) {
                emit(co, VELO_OP_CONST, add_const_none(co));
            }
        }
        if (co->failed) {
            return;
        }
        emit_park(co, VELO_OP_PRINT,
                  VELO_PRINT_ARG(types_off, npos, flush_expr != NULL), node,
                  -1);
        return;
    }
    /* round(x, nd): a float to nd digits, its own opcode (the one-argument
     * round is the int-returning native below). */
    if (!ushadow && name_is(callee, "round") && node->items.count == 2) {
        compile_expr(co, node->items.items[0]);
        compile_expr(co, node->items.items[1]);
        if (!co->failed) {
            emit(co, VELO_OP_ROUND_ND, 0);
        }
        return;
    }
    /* Native builtin (len/str/int/float/math): one CALL_NATIVE, the index
     * and argument count packed into the operand. */
    int nat = ushadow ? -1
              : node->aux == VELO_AST_CALL_BUILTIN_LIST_INDEX
                  ? velo_lang_native_find(VELO_NAT_LIST_INDEX,
                                          sizeof(VELO_NAT_LIST_INDEX) - 1)
              : node->aux == VELO_AST_CALL_BUILTIN_LIST_COUNT
                  ? velo_lang_native_find(VELO_NAT_LIST_COUNT,
                                          sizeof(VELO_NAT_LIST_COUNT) - 1)
              : node->aux == VELO_AST_CALL_BUILTIN_LIST_REMOVE
                  ? velo_lang_native_find(VELO_NAT_LIST_REMOVE,
                                          sizeof(VELO_NAT_LIST_REMOVE) - 1)
                  : velo_lang_native_find(callee->text, callee->text_len);
    if (nat >= 0) {
        const velo_lang_native_t *nf = velo_lang_native_at(nat);
        if (node->items.count < nf->min_argc ||
            node->items.count > nf->max_argc) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "%s() takes %u..%u argument(s), got %zu", nf->name,
                    nf->min_argc, nf->max_argc, node->items.count);
            return;
        }
        /* append(xs, v) / add(s, x) / insert(xs, i, v) / extend(xs, ys) /
         * reverse / clear / sort / remove(xs, x) and the in-place Set and
         * Dict forms
         * mutate their first argument
         * in place:
         * copy-on-write it first if it is a foreign (shared) compound. */
        bool set_update =
            (node->aux == VELO_AST_CALL_BUILTIN_SET_BULK ||
             node->aux == VELO_AST_CALL_BUILTIN_DICT_BULK) &&
            velo_lang_set_bulk_of(callee->text, callee->text_len, NULL) ==
                VELO_LANG_SET_BULK_UPDATE;
        if ((name_is(callee, "append") || name_is(callee, "add") ||
             name_is(callee, "insert") || name_is(callee, "extend") ||
             name_is(callee, "reverse") || name_is(callee, "clear") ||
             name_is(callee, "sort") || name_is(callee, "remove") ||
             name_is(callee, "discard") ||
             node->aux == VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN || set_update) &&
            node->items.count >= 1) {
            const velo_ast_node_t *root = NULL;
            int cow = cow_root_slot(co, node->items.items[0], &root);
            if (cow >= 0) {
                emit_cow_local(co, cow, root);
            }
        }
        bool one_copy = velo_lang_shared_reads_one_copy(node);
        /* The value's call is given back once the store has copied its
         * result: a scope at the next loop level's slot, marked after the
         * receiver (exit_plan.h ll_value_scopes). */
        int value_li = -1;
        if (!one_copy &&
            velo_lang_exit_plan_store_rewinds_value(co->xplan, node) &&
            co->n_loops < VELO_LANG_MAX_LOOP_DEPTH) {
            value_li = co->n_loops;
        }
        for (size_t i = 0; i < node->items.count && !co->failed; i++) {
            if (i == 1 && one_copy) {
                emit(co, VELO_OP_DUP, 0); /* the first operand's copy */
            } else {
                if (i == 1 && value_li >= 0) {
                    emit_scope_mark_slot(co, value_li);
                }
                compile_expr(co, node->items.items[i]);
            }
        }
        /* append(xs, v) / add(s, x) store their 2nd argument (insert(xs, i,
         * v): the 3rd), on TOS, into the owned aggregate — privatise it if
         * it is a foreign compound. extend(xs, ys) privatises the whole
         * ys, as append does its value: defensive, since a typed program
         * snapshots what crosses a spawn, so every element is owned.
         */
        bool is_insert = name_is(callee, "insert");
        if (!co->failed &&
            (name_is(callee, "append") || name_is(callee, "add") ||
             name_is(callee, "extend") || is_insert || set_update) &&
            node->items.count == (is_insert ? 3U : 2U)) {
            /* The stored value's type AS PUSHED: an int
             * the checker widened for a float container is the
             * container's element type by the time it is on the stack. */
            const velo_ast_node_t *stored =
                node->items.items[is_insert ? 2 : 1];
            const velo_lang_type_t *vt = stored->rtype;
            if (node_widens_on_push(stored)) {
                const velo_lang_type_t *ct =
                    cc_resolve_tvar(node->items.items[0]->rtype);
                vt = ct != NULL ? ct->elem : NULL;
                while (vt != NULL && (vt->kind == VELO_LT_OPTIONAL ||
                                      vt->kind == VELO_LT_ERRUNION)) {
                    vt = vt->elem; /* the float payload, still bare */
                }
            }
            int off = store_print_type(co, vt, false);
            if (off >= 0) {
                emit(co, VELO_OP_COW_VALUE, off);
            }
            if (vt != NULL && vt->kind == VELO_LT_STRING &&
                velo_lang_exit_plan_store_long_lived(co->xplan, node) &&
                !velo_lang_exit_plan_value_placed(co->xplan, stored)) {
                /* append keeps every element; add only a new one */
                emit(co, VELO_OP_LL_COPY,
                     VELO_LL_ARG(name_is(callee, "add") ? 2 : 0,
                                 ll_dest_arg(co, node)));
            }
        }
        int koff = store_native_arg_kinds(
            co, (const velo_ast_node_t *const *)node->items.items, NULL,
            node->items.count);
        if (co->failed) {
            return;
        }
        if (velo_lang_native_at(nat)->ret_kind == VELO_NAT_RET_FILE_EU ||
            velo_lang_native_at(nat)->ret_kind == VELO_NAT_RET_SOCKET_EU ||
            velo_lang_native_at(nat)->ret_kind == VELO_NAT_RET_INT_EU_IO) {
            /* Bake the ambient IoError decl so the VM can construct the
             * error VALUE at an expected failure (it holds no AST). On
             * the program-less compile path the decl is not in the
             * (absent) program —
             * the -1 default stays and the failure remains a fault.
             * INT_EU_IO (sock_write) reuses the SAME
             * ambient decl as FILE_EU/SOCKET_EU -- IoError, not a
             * fourth error family. */
            const velo_ast_node_t *io = co_struct_lookup(co, "IoError", 7);
            if (io != NULL) {
                int di = add_sdecl(co, io);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_ioerror = di;
            }
        }
        if ((velo_lang_native_at(nat)->ret_kind == VELO_NAT_RET_INT_EU_STR ||
             velo_lang_native_at(nat)->ret_kind == VELO_NAT_RET_FLOAT_EU_STR) &&
            (node->items.count == 1 || node->items.count == 2) &&
            node->items.items[0]->rtype != NULL &&
            node->items.items[0]->rtype->kind == VELO_LT_STRING) {
            /* The conversions' ambient (ValueError) — baked ONLY for
             * the recorded-STR-arg overload (the fallible one). An
             * infallible overload's failure cannot be `expected`, but
             * keeping the bake unreachable BY CONSTRUCTION beats
             * relying on that (conv_tag falls back to the RUNTIME tag
             * for an any-kind arg, and the static-type story should
             * not lean on any-routes staying checker-rejected). */
            const velo_ast_node_t *ve = co_struct_lookup(co, "ValueError", 10);
            if (ve != NULL) {
                int di = add_sdecl(co, ve);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_valueerror = di;
            }
        }
        if (velo_lang_native_at(nat)->offload != NULL) {
            /* `open`: at a FILE PARK SITE it parks on its job. */
            note_rkind(
                co,
                emit_park(co, VELO_OP_CALL_NATIVE,
                          VELO_NATIVE_ARG(koff, nat, (int)node->items.count),
                          node, -1),
                node_slot_kind(node));
            return;
        }
        emit_rk(co, VELO_OP_CALL_NATIVE,
                VELO_NATIVE_ARG(koff, nat, (int)node->items.count),
                node_slot_kind(node));
        if (value_li >= 0) {
            emit(co, VELO_OP_SCOPE_REWIND, scope_slot(co, value_li));
        }
        return;
    }
    /* User task: resolve to a function index (forward refs OK), bind the
     * call's positional + keyword arguments to the parameters (filling
     * defaults), push them in positional order, then CALL. */
    int fn = TASK_FN(co, node, fn_lookup(co, callee->text, callee->text_len));
    if (fn < 0) {
        co_fail(co, VELO_ERROR_LANG_NAME, node, "unknown function '%.*s'",
                (int)callee->text_len, callee->text);
        return;
    }
    compile_task_call_with_fn(co, node, callee, fn);
}
