/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_gate_call.c
 * @brief C backend gates: the builtin-call arms of native_expr_ok.
 *
 * The builtin-and-method half of native_expr_ok's CALL arm (set(), copy, the
 * container, string, tensor and numeric builtins, and the struct-method
 * dispatch); the call-to-a-user-task-by-name half stays in codegen_gate.c.
 * Seam: codegen_gate_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h" /* VELO_TENSOR_MAX_RANK (the shape bound) */
#include "velo/lang/native.h"
#include "velo/lang/type.h" /* velo_lang_type fields (VELO_LT_*) */

/* The arguments of method call @p n, bound as the emitter binds them
 * (call_bind_args) to the static callee @p md or, through a protocol, to the
 * protocol's slot: keywords to their parameters, and an omitted default (a
 * method's only: a slot declares none) gated in the method's module
 * (bound_arg_mod), as the task-call arm. */
static bool
method_call_args_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    const velo_ast_node_t *md, bool protocol)
{
    /* THE SLOT RULE for a method argument (fn_value_fits_slot; the task-call
     * arm's twin): the declared parameter is the method's, offset by the
     * receiver (`self` is items[0]). A PROTOCOL receiver resolves no
     * implementation here (the dispatch is dynamic), so the slot is the
     * PROTOCOL's own declared signature (its bodyless TASK_DECL), which
     * every implementation matches exactly. */
    const velo_ast_node_t *sig = md;
    if (sig == NULL && protocol) {
        const struct velo_lang_type *rt = tsubst_resolve(n->a->a->rtype);
        sig = rt != NULL && rt->sdecl != NULL
                  ? method_of(rt->sdecl, n->a->text, n->a->text_len)
                  : NULL;
    }
    velo_bind_result_t res;
    res.nfixed = 0;
    if (sig != NULL) {
        char errbuf[128];
        const velo_ast_node_t *at;
        if (velo_ast_bind_call(n, sig, 1, VELO_AST_BIND_MAX, &res, errbuf,
                               sizeof errbuf, &at) != 0) {
            return CG_CHECKER_BELT(n, "a method call does not bind to the "
                                      "method's parameters (checker: call "
                                      "binding)");
        }
    }
    size_t nargs = sig != NULL ? (size_t)res.nfixed : n->items.count;
    for (size_t i = 0; i < nargs; i++) {
        const velo_ast_node_t *arg =
            sig != NULL ? res.fixed[i] : n->items.items[i];
        const velo_ast_node_t *mp = sig != NULL && i + 1 < sig->items.count
                                        ? sig->items.items[i + 1]
                                        : NULL;
        uint16_t amod = bound_arg_mod(mp, arg, sig, mod);
        if (arg->kind == VELO_AST_KWARG || !native_expr_ok(cg, amod, arg)) {
            return false;
        }
        if (mp == NULL && ctype_of(arg) == CT_FUNC) {
            return CG_DECLINE(n, "a function value is passed to a method "
                                 "whose declared parameter cannot be "
                                 "resolved here");
        }
        const char *fn_why = mp != NULL
                                 ? fn_value_slot_decline(
                                       cg, param_type(mp), arg,
                                       "a function value is passed to a method "
                                       "parameter of a wider function type (no "
                                       "adapter is lowered for it yet)")
                                 : NULL;
        if (fn_why != NULL) {
            return CG_DECLINE(n, fn_why);
        }
    }
    return true;
}

bool
native_call_builtin_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       bool *handled)
{
    *handled = true;
    {
        /* The bare `set()`: the empty set literal's twin, typed by
         * the recorded Set[T] (expected type / join / inferred return). Gated
         * on the same three set ctypes the literal arm admits; a set of a
         * boxed element kind (set[float]) stays declined. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_SET_EMPTY)) {
            cg_ctype_t sct = ctype_of(n);
            if (sct != CT_SET_I64 && sct != CT_SET_STR &&
                sct != CT_SET_STRUCT) {
                return CG_DECLINE(n, "a bare set() has no native element type");
            }
            return true;
        }
        /* The conversion `set(xs)`: the same three set ctypes as
         * the bare form (a Set[float] is a boxed set kind and stays declined),
         * over a list that itself lowers -- a CT_LIST_I64 whose element ctype
         * matches the set's (the checker's guarantee: it types the set from
         * the list's element). */
        if (call_is(n, VELO_AST_CALL_BUILTIN_SET_FROM_LIST)) {
            cg_ctype_t sct = ctype_of(n);
            if (sct != CT_SET_I64 && sct != CT_SET_STR &&
                sct != CT_SET_STRUCT) {
                return CG_DECLINE(n, "set(xs) has no native set element type");
            }
            if (n->items.count != 1 ||
                ctype_of(n->items.items[0]) != CT_LIST_I64 ||
                !native_expr_ok(cg, mod, n->items.items[0])) {
                return CG_DECLINE(n, "set(xs) over a list that does not lower "
                                     "natively");
            }
            return true;
        }
        /* `x.copy()`: the SHALLOW copy. Admitted for exactly the
         * shapes the CALL arm of lower_native_expr (codegen_expr_call.c) has a
         * case for, which asserts native_copy_shape_ok -- a List, a Set, a
         * Dict (int, str or struct keys), a struct, a sum / protocol and an
         * Array -- over a receiver that itself lowers. A struct-keyed Dict
         * copies through velo_cgdict_keyed_dup (cached hashes). */
        if (call_is(n, VELO_AST_CALL_BUILTIN_COPY)) {
            if (n->items.count != 1) {
                return CG_DECLINE(n, "copy() without a receiver");
            }
            const velo_ast_node_t *recv = n->items.items[0];
            if (!native_copy_shape_ok(recv)) {
                return CG_DECLINE(n, "x.copy() of a value with no native "
                                     "shallow copy");
            }
            return native_expr_ok(cg, mod, recv);
        }
        /* `x.deepcopy()`: the DEEP copy, admitted exactly when
         * native_deepcopy_shape_ok says the DEEPCOPY crossing cell copies the
         * receiver natively (E1's machinery) -- the predicate the CALL arm of
         * lower_native_expr asserts -- over a receiver that itself lowers. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_DEEPCOPY)) {
            if (n->items.count != 1) {
                return CG_DECLINE(n, "deepcopy() without a receiver");
            }
            const velo_ast_node_t *recv = n->items.items[0];
            const char *why = NULL;
            if (!native_deepcopy_shape_ok(cg, recv, NULL, &why)) {
                return CG_DECLINE(n, why);
            }
            return native_expr_ok(cg, mod, recv);
        }
        /* The bytes <-> Array conversions (velo/lang/bytesconv.h): each
         * lowers when its operands do; the shapes are
         * velo_ast_call_is_*'s, which the emitter and the VM compiler read
         * too. */
        if (velo_ast_call_is_to_le_bytes(n)) {
            const velo_ast_node_t *recv = velo_ast_view_recv(n);
            if (ctype_of(recv) != CT_ARRAY) {
                return CG_CHECKER_BELT(n, "to_le_bytes' receiver is not an "
                                          "Array (checker: "
                                          "check_array_to_le_bytes)");
            }
            return native_expr_ok(cg, mod, recv);
        }
        if (velo_ast_call_is_from_le_bytes(n)) {
            if (ctype_of(n->items.items[0]) != CT_STRING) {
                return CG_CHECKER_BELT(n, "from_le_bytes' operand is not "
                                          "bytes (checker: "
                                          "check_array_static_call)");
            }
            return native_expr_ok(cg, mod, n->items.items[0]);
        }
        if (velo_ast_call_is_fs_read_into(n)) {
            if (ctype_of(n) != CT_ERRUNION ||
                ctype_of(n->items.items[0]) != CT_FILE ||
                ctype_of(n->items.items[2]) != CT_ARRAY) {
                return CG_CHECKER_BELT(n, "fs.read_into's operands are not a "
                                          "File, an int and an Array "
                                          "(checker: check_fs_read_into)");
            }
            for (size_t i = 0; i < 3; i++) {
                if (!native_expr_ok(cg, mod, n->items.items[i])) {
                    return false;
                }
            }
            return true;
        }
        /* `Array[F32](n)` / `Array[F32, 8]()` — a zero-filled block.
         * Recognised by the CHECKER's tag, not by re-reading the bracket:
         * the callee is an INDEX shell, and the arms below all assume a callee
         * that is a name or a func-typed expression. The dynamic form's length
         * must itself be a native int. */
        if (call_is_array_new(n)) {
            if (n->rtype == NULL || n->rtype->kind != VELO_LT_ARRAY) {
                return CG_DECLINE(n, "an Array construction has no type");
            }
            if (n->rtype->ndim == 0 || n->rtype->ndim > VELO_TENSOR_MAX_RANK) {
                return CG_DECLINE(n, "an Array construction has no shape");
            }
            /* ONE call argument per DYNAMIC axis, in axis order — the gate's
             * copy of check_block_ctor_extents' rule, read off the SAME
             * recorded type the emitter walks. Rank 1 is T3's
             * single length; rank 2 is `Tensor[F32](rows, cols)`. Each such
             * extent must itself be a native int. */
            {
                size_t dyn_arg = 0;
                for (uint8_t i = 0; i < n->rtype->ndim; i++) {
                    if (n->rtype->dims[i] >= 0) {
                        continue;
                    }
                    if (dyn_arg >= n->items.count) {
                        return CG_DECLINE(
                            n, "a dynamic extent has no constructor argument");
                    }
                    const velo_ast_node_t *e = n->items.items[dyn_arg++];
                    if (!ct_is_int_like(ctype_of(e))) {
                        /* Checker twin: typecheck_call.c:634 ("%s's extent
                         * must be an integer"). */
                        return CG_CHECKER_BELT(
                            n, "a run-time extent is not an int (checker: "
                               "Array extent type)");
                    }
                    if (!native_expr_ok(cg, mod, e)) {
                        return CG_DECLINE(
                            n, "a run-time extent is not a native int");
                    }
                }
                return n->items.count == dyn_arg;
            }
        }
        /* THE NAMED KERNELS (T6-3). Same receiver rule as the
         * views below; either matmul spelling's right operand is the call's
         * one argument. THE GATE MUST NOT TELL THE TWO SPELLINGS APART: they
         * are the same operation over the same operand types and the emitter
         * lowers them through one arm, so a gate that admitted only `matmul`
         * would decline every program that wrote `matmul_accel` — the
         * gate/emitter drift this file exists to prevent, in its quieter
         * direction (an over-decline rather than a crash). */
        /* THREE-WAY GUARD, found via the macro-hardening MHF-S5 dogfood
         * (compiler.c's copy of this comment, and
         * velo_ast_call_names_tensor_kernel's own doc in ast.h, have the
         * full finding): `n->aux` on an ATTR-callee CALL is OVERLOADED with
         * an ordinary struct method call's receiver-index annotation, which
         * a struct count past 40 (routine once a program imports a module
         * that itself imports `ast`, whose ~39 curated structs alone reach
         * it) can put inside this small enum's own range — this file's own
         * "over-decline, not a crash" posture is exactly why THIS site's
         * instance is a wrong DECLINE (measured: `sqlparse.velo`'s
         * `_skip_trivia`, an ordinary zero-arg `self._at_end()` call,
         * misread as "a tensor kernel over a boxed receiver" and the whole
         * program refused native lowering) rather than a crash — but still
         * wrong. The callee's NAME alone is not enough either — an ordinary
         * method genuinely named `sum`/`matmul`/etc. on a struct whose own
         * index also collides would still misdispatch here on a name-only
         * guard (review-caught). Re-check both the callee's NAME and the
         * RECEIVER's recorded type before trusting `n->aux`; a real tensor
         * call's ATTR name always literally IS one of these AND its
         * receiver is always an array, so this only WIDENS admission back to
         * correct, never past it. */
        {
            const velo_ast_node_t *kernel_recv =
                n->a != NULL ? velo_ast_view_recv(n) : NULL;
            bool kernel_recv_is_array =
                kernel_recv != NULL && ctype_of(kernel_recv) == CT_ARRAY;
            if (kernel_recv_is_array && velo_ast_call_names_tensor_kernel(n) &&
                (velo_ast_call_is_matmul(n->aux) ||
                 velo_ast_call_is_tensor_relu_or_abs(n->aux) ||
                 n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM ||
                 /* THE TRANSCENDENTAL KERNELS (classifier
                  * C4) take the SAME shape RELU/SUM already do here: a bare
                  * zero-argument call whose only requirement is that the
                  * receiver itself lowers natively. */
                 velo_ast_call_is_tensor_unaryfn(n->aux) ||
                 /* `mean()` (classifier C5) joins them too — the
                  * bare form is the identical shape. */
                 n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN)) {
                const velo_ast_node_t *recv = kernel_recv;
                if (!native_expr_ok(cg, mod, recv)) {
                    return false;
                }
                if (velo_ast_call_is_matmul(n->aux)) {
                    if (n->items.count != 1 ||
                        ctype_of(n->items.items[0]) != CT_ARRAY) {
                        /* Checker twin: typecheck_call.c:522 ("%s() takes a
                         * tensor"). */
                        return CG_CHECKER_BELT(
                            n, "matmul's operand is not a tensor (checker: "
                               "matmul operand)");
                    }
                    return native_expr_ok(cg, mod, n->items.items[0]);
                }
                return true;
            }
        }
        /* THE AXIS-REDUCING KERNELS `sum(axis=k)` / `mean(axis=k)` — the SAME
         * three-way guard as the block just above, widened by one argument
         * shape: exactly one KEYWORD argument named 'axis', whose value must
         * itself be a native int (a literal in every program whose result shape
         * is static; a run-time expression when the result is DYNAMIC — either
         * way the gate does not assume the emitter's shape, it re-derives it).
         */
        {
            const velo_ast_node_t *ar_recv =
                n->a != NULL ? velo_ast_view_recv(n) : NULL;
            bool ar_recv_is_array =
                ar_recv != NULL && ctype_of(ar_recv) == CT_ARRAY;
            if (ar_recv_is_array && velo_ast_call_names_tensor_kernel(n) &&
                velo_ast_call_is_tensor_axis_reduce(n->aux)) {
                if (!native_expr_ok(cg, mod, ar_recv)) {
                    return false;
                }
                if (n->items.count != 1 ||
                    n->items.items[0]->kind != VELO_AST_KWARG) {
                    /* Checker twin: typecheck_call.c:438 (no arguments, or
                     * exactly one `axis=`). */
                    return CG_CHECKER_BELT(
                        n, "an axis reduction has no axis argument (checker: "
                           "axis reduction arity)");
                }
                {
                    const velo_ast_node_t *axis_expr = n->items.items[0]->a;
                    if (!ct_is_int_like(ctype_of(axis_expr))) {
                        /* Checker twin: typecheck_call.c:476 ("axis= must be
                         * an int"). */
                        return CG_CHECKER_BELT(
                            n, "an axis reduction's axis is not an int "
                               "(checker: axis= type)");
                    }
                    if (!native_expr_ok(cg, mod, axis_expr)) {
                        return CG_DECLINE(
                            n, "an axis reduction's axis is not a native int");
                    }
                }
                return true;
            }
        }
        /* The neural-network kernels (`softmax`, `layer_norm`, `rms_norm`):
         * the receiver and every operand, positional or keyword, must lower
         * natively. */
        {
            const velo_ast_node_t *sm_recv =
                n->a != NULL ? velo_ast_view_recv(n) : NULL;
            if (sm_recv != NULL && ctype_of(sm_recv) == CT_ARRAY &&
                velo_ast_call_names_tensor_kernel(n) &&
                velo_ast_call_is_tensor_nn(n->aux)) {
                if (!native_expr_ok(cg, mod, sm_recv)) {
                    return false;
                }
                for (size_t i = 0; i < n->items.count; i++) {
                    const velo_ast_node_t *it = n->items.items[i];
                    const velo_ast_node_t *v =
                        it->kind == VELO_AST_KWARG ? it->a : it;
                    if (!native_expr_ok(cg, mod, v)) {
                        return CG_DECLINE(n, "a neural-network kernel's "
                                             "operand does not lower "
                                             "natively");
                    }
                }
                return true;
            }
        }
        /* The three ZERO-COPY VIEWS. The receiver must lower
         * natively; a slice's two bounds must be native ints (the checker
         * folded them, so they are literals in every program that compiles,
         * but the gate does not assume the emitter's shape). Same
         * three-way GUARD as the matmul/relu/sum block above: re-check the
         * callee's NAME (through the ATTR the INDEX shell wraps, for
         * `t.reshape[..]()`/`t.slice[..]()`, or the plain ATTR itself for
         * `t.transpose()`) AND the RECEIVER's recorded type before trusting
         * `n->aux`. */
        {
            const velo_ast_node_t *view_recv =
                n->a != NULL ? velo_ast_view_recv(n) : NULL;
            bool view_recv_is_array =
                view_recv != NULL && ctype_of(view_recv) == CT_ARRAY;
            if (view_recv_is_array && velo_ast_call_names_tensor_view(n) &&
                (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE ||
                 n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE ||
                 n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SLICE)) {
                const velo_ast_node_t *recv = view_recv;
                if (!native_expr_ok(cg, mod, recv)) {
                    return false;
                }
                /* A RESHAPE'S TARGET SHAPE IS ITS RECORDED TYPE, and the
                 * emitter writes it unconditionally — so the gate owes the same
                 * guard the ARRAY_NEW arm above carries. project_type degrades
                 * to an `ndim == 0` array descriptor when its dims allocation
                 * fails, and an unguarded emitter turns that into
                 * `(int64_t[]){}` — an empty compound literal, which is a hard
                 * error under the parity flags'
                 * `-std=c11 -pedantic-errors`. Every OTHER reader treats ndim 0
                 * as "not an array" and declines; this was the one that did
                 * not. */
                if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE &&
                    (n->rtype == NULL || n->rtype->kind != VELO_LT_ARRAY ||
                     n->rtype->ndim == 0 ||
                     n->rtype->ndim > VELO_TENSOR_MAX_RANK)) {
                    return CG_DECLINE(n, "a reshape has no recorded shape");
                }
                /* A RUN-TIME TARGET EXTENT is lowered from the
                 * BRACKET, so it is gated like a slice bound: the emitter
                 * reads `velo_ast_view_arg(n, i)` at every axis the checker
                 * left dynamic, and a non-native one there would be walked
                 * into rather than declined. */
                if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE) {
                    for (uint8_t i = 0; i < n->rtype->ndim; i++) {
                        if (n->rtype->dims[i] >= 0) {
                            continue;
                        }
                        const velo_ast_node_t *e = velo_ast_view_arg(n, i);
                        if (e == NULL || !ct_is_int_like(ctype_of(e))) {
                            /* Checker twin: typecheck_call.c:158 ("reshape's
                             * extents must be int constants or ..."). */
                            return CG_CHECKER_BELT(
                                n, "a reshape extent is missing or not an int "
                                   "(checker: reshape extents)");
                        }
                        if (!native_expr_ok(cg, mod, e)) {
                            return CG_DECLINE(
                                n, "a reshape extent is not a native int");
                        }
                    }
                }
                if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SLICE) {
                    for (size_t i = 0; i < 2; i++) {
                        const velo_ast_node_t *b = velo_ast_view_arg(n, i);
                        if (b == NULL || !ct_is_int_like(ctype_of(b))) {
                            /* Checker twin: typecheck_call.c:224 ("slice's
                             * bounds must be constant int expressions"). */
                            return CG_CHECKER_BELT(
                                n, "a slice bound is missing or not an int "
                                   "(checker: slice bounds)");
                        }
                        if (!native_expr_ok(cg, mod, b)) {
                            return CG_DECLINE(
                                n, "a slice bound is not native int");
                        }
                    }
                    /* The OPTIONAL third bracket arg: when the
                     * program wrote a step, it must lower natively too, exactly
                     * like the two bounds above — absent, the emitter supplies
                     * the literal 1 and there is nothing here to gate. */
                    const velo_ast_node_t *step = velo_ast_view_arg(n, 2);
                    if (step != NULL && !ct_is_int_like(ctype_of(step))) {
                        /* Checker twin: typecheck_call.c:251 ("slice's step
                         * must be a constant int expression"). */
                        return CG_CHECKER_BELT(n, "a slice step is not an int "
                                                  "(checker: slice step)");
                    }
                    if (step != NULL && !native_expr_ok(cg, mod, step)) {
                        return CG_DECLINE(n, "a slice step is not native int");
                    }
                }
                return true;
            }
        }
        /* Calling a function value f(a0, ...): a func-typed callee of any
         * expression shape (velo_cgcall_<m> reads it once) of a native
         * signature, every argument position-equal to its parameter, a
         * struct or None into a sum / protocol one, or an int into a float
         * one (call_value_args_match -- the emitter asserts the same) and
         * itself native (any arity, any native type). */
        if (n->a != NULL && ctype_of(n->a) == CT_FUNC) {
            if (node_is_fnval_async_call(cg, n)) {
                /* The admitted position (a `name = f(x)` binding in a
                 * parking task) short-circuits in the statement gates; the
                 * park hoist binds every other one first. */
                return CG_DECLINE(n, "a call through a function value that "
                                     "can wait lowers only bound to a name "
                                     "(`v = f(x)`) in a task that parks");
            }
            if (!native_expr_ok(cg, mod, n->a)) {
                return CG_DECLINE(n, "the function value being called does "
                                     "not lower natively");
            }
            const char *callee_why = fn_type_decline(
                cg, n->a->rtype,
                "the callee's function type does not lower natively "
                "(a parameter or return that is not a native value "
                "type, a fallible or None return, or an opaque Func)");
            if (callee_why != NULL) {
                return CG_DECLINE(n, callee_why);
            }
            if (!call_value_args_match(cg, n)) {
                return CG_DECLINE(
                    n, "an argument of a call through a function value is "
                       "not position-equal to its parameter (a conversion "
                       "the typed call does not make)");
            }
            for (size_t i = 0; i < n->items.count; i++) {
                if (!native_expr_ok(cg, mod, n->items.items[i])) {
                    return CG_DECLINE(n, "an argument of a call through a "
                                         "function value does not lower "
                                         "natively");
                }
            }
            return true;
        }
        /* Struct construction `Name(f0, …)` — arena-allocated by-pointer, all
         * arguments native. (A same-named user task wins, so this is checked
         * before the task-call arm, mirroring is_struct_ctor.) */
        if (is_struct_ctor(cg, n)) {
            /* Walk ALL fields, not just the supplied args: an omitted trailing
             * field's DEFAULT (`field->b`) is emitted at the call site too, so
             * a non-native default (e.g. a boxed construction) must decline the
             * program here rather than lower a broken ctor call. Reach the decl
             * exactly as the emitter does (nominal_decl), and gate each omitted
             * default in the STRUCT's module (`sd->mod_id`) — the module the
             * emitter lowers it in — or the two disagree on a cross-module
             * default. */
            const velo_ast_node_t *sd = nominal_decl(n->rtype);
            size_t nf = sd != NULL ? sd->items.count : n->items.count;
            for (size_t i = 0; i < nf; i++) {
                bool omitted = i >= n->items.count;
                const velo_ast_node_t *arg =
                    omitted ? sd->items.items[i]->b : n->items.items[i];
                uint16_t amod = omitted ? sd->mod_id : mod;
                if (arg == NULL || arg->kind == VELO_AST_KWARG ||
                    !native_expr_ok(cg, amod, arg)) {
                    return false;
                }
                /* BELT: an argument stamped with an `any` position (an empty
                 * literal typed before its type parameter bound) has no
                 * signature to register (type_mentions_any). The checker
                 * re-checks such an argument; this declines whatever slips. */
                if (sd != NULL && struct_decl_is_generic(sd) &&
                    type_mentions_any(arg->rtype)) {
                    return CG_DECLINE(n, "a generic struct argument is typed "
                                         "with an unbound `any` position");
                }
                /* A generic struct's field typed as a function of its type
                 * parameters (`f: (T) -> T`) is a slot only under
                 * the instantiation's binding (T -> int): bind it, or the
                 * slot's signature is unregistered and every such store
                 * declines. A no-op for a concrete struct (nsub == 0). */
                struct tsubst_entry csub[2];
                int ncsub =
                    sd != NULL ? struct_inst_subst(sd, n->rtype, csub) : 0;
                tsubst_saved_t csave = tsubst_bind(csub, ncsub);
                const char *fn_why =
                    sd == NULL
                        ? NULL
                        : fn_value_slot_decline(
                              cg, field_type(sd, n->rtype, sd->items.items[i]),
                              arg,
                              "a function value is stored into a field of a "
                              "wider function type (no adapter is lowered for "
                              "it yet)");
                tsubst_restore(csave);
                if (fn_why != NULL) {
                    return CG_DECLINE(n, fn_why);
                }
            }
            return true;
        }
        /* range(...) as a VALUE (assigned, indexed, len'd — not a for-loop
         * iterable, which is inlined). Stricter than the for-loop
         * (native_range_ok): velo_cgrange_new's len formula assumes a positive
         * literal step, so range_call_ok requires one; a negative/computed-step
         * value boxes. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_RANGE)) {
            return range_call_ok(cg, mod, n);
        }
        /* contains(set, x) -> bool: a native int/str set + a matching
         * element. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_SET_CONTAINS)) {
            cg_ctype_t vct =
                n->items.count == 2 ? ctype_of(n->items.items[1]) : CT_OTHER;
            return n->items.count == 2 &&
                   ct_set_elem_ok(n->items.items[0], vct) &&
                   native_expr_ok(cg, mod, n->items.items[0]) &&
                   native_expr_ok(cg, mod, n->items.items[1]);
        }
        /* len on a native list / string / range / set / dict / chan -> its
         * length. The CHAN arm reads the channel's BUFFERED count (the VM's
         * nat_len answer) via one velo_chan_len call. It needs no
         * bare-IDENT restriction — NOT because the expression is emitted
         * once (the async park-loop emits a while condition at TWO sites,
         * entry guard + loop-back; review-measured) but because a len is a
         * SIDE-EFFECT-FREE, NON-PARKING read, so re-emission is harmless,
         * where re-emitting a send/recv would duplicate an EFFECT. It
         * copies no element, so the crossing rules a send's element must
         * satisfy do not apply either: a chan read is home-core-only by
         * the velo_chan contract, which a native single-scheduler binary
         * satisfies exactly as the VM does (cg_engine drives ONE user
         * scheduler; the extern tier runs jobs, not velo tasks). */
        if (call_is(n, VELO_AST_CALL_BUILTIN_LEN) && n->items.count == 1 &&
            (ctype_of(n->items.items[0]) == CT_LIST_I64 ||
             ctype_of(n->items.items[0]) == CT_CHAN ||
             ctype_of(n->items.items[0]) == CT_TUPLE ||
             ctype_of(n->items.items[0]) == CT_STRING ||
             ctype_of(n->items.items[0]) == CT_RANGE ||
             ctype_of(n->items.items[0]) == CT_SET_I64 ||
             ctype_of(n->items.items[0]) == CT_SET_STR ||
             ctype_of(n->items.items[0]) == CT_SET_STRUCT ||
             ctype_of(n->items.items[0]) == CT_DICT_SI ||
             ctype_of(n->items.items[0]) == CT_DICT_II ||
             ctype_of(n->items.items[0]) == CT_DICT_STRUCT ||
             ctype_of(n->items.items[0]) == CT_ARRAY) &&
            native_expr_ok(cg, mod, n->items.items[0])) {
            return true;
        }
        /* String builtins: `chr(n)` takes one native int; the rest take all
         * native-string args. Arity + arg kinds were already validated by the
         * checker; re-confirm the native ctype here so a boxed operand falls
         * the program to boxed. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_CHR) ||
            call_is(n, VELO_AST_CALL_BUILTIN_CHAR)) {
            /* chr(n) / char(n): one native int -> a str / a char. */
            return n->items.count == 1 &&
                   ctype_of(n->items.items[0]) == CT_INT &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_CHARS)) {
            /* s.chars(): one native str -> a List[char] (CT_LIST_I64), or
             * a runtime receiver's `List[char] ! ValueError` through the
             * per-program velo_cgchars_eu wrapper (EU_FAM_CHARS). */
            return n->items.count == 1 &&
                   ctype_of(n->items.items[0]) == CT_STRING &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        /* The bytes conversions. encode()/hex() take one
         * native str-represented value; decode() too, in BOTH its forms — a
         * literal receiver's plain str (the identity) and a runtime
         * receiver's `str ! ValueError`, which unlike chars()'s union is
         * lowered for real through the per-program velo_cgdecode_eu wrapper
         * (EU_FAM_DECODE), so there is no decline-on-union branch here. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_ENCODE) ||
            call_is(n, VELO_AST_CALL_BUILTIN_DECODE) ||
            call_is(n, VELO_AST_CALL_BUILTIN_BYTES_HEX)) {
            return n->items.count == 1 &&
                   ctype_of(n->items.items[0]) == CT_STRING &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_BYTES)) {
            /* bytes(xs) over a native List[int], or bytes(a) over a rank-1
             * Array[U8] — the SAME admission str()'s array arm makes, keyed on
             * the recorded type since CT_ARRAY alone cannot tell the dtype. */
            if (n->items.count != 1) {
                return false;
            }
            const velo_ast_node_t *barg = n->items.items[0];
            cg_ctype_t bt = ctype_of(barg);
            bool u8_bytes = bt == CT_ARRAY && barg->rtype != NULL &&
                            barg->rtype->ndim == 1 &&
                            barg->rtype->dtype == VELO_DTYPE_U8;
            bool int_list =
                bt == CT_LIST_I64 && container_elem_ctype(barg) == CT_INT;
            /* The INLINE empty literal `bytes([])` has no element ctype to
             * read (review Should-fix: it declined while a typed empty list
             * lowered) — admitted here and lowered as the empty bytes by
             * the emitter's own arm, with nothing to evaluate. */
            bool empty_lit =
                barg->kind == VELO_AST_LIST && barg->items.count == 0;
            if (empty_lit) {
                return true;
            }
            return (u8_bytes || int_list) && native_expr_ok(cg, mod, barg);
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_SPLIT) ||
            call_is(n, VELO_AST_CALL_BUILTIN_RSPLIT)) {
            /* s.split(sep): two native strs -> a List[str] (CT_LIST_I64).
             * Never a checked union (an empty sep FAULTS), so
             * there is no decline-on-union branch like chars()'s above. */
            return (n->items.count == 2 || n->items.count == 3) &&
                   ctype_of(n->items.items[0]) == CT_STRING &&
                   ctype_of(n->items.items[1]) == CT_STRING &&
                   (n->items.count == 2 ||
                    ctype_of(n->items.items[2]) == CT_INT) &&
                   native_expr_ok(cg, mod, n->items.items[0]) &&
                   native_expr_ok(cg, mod, n->items.items[1]) &&
                   (n->items.count == 2 ||
                    native_expr_ok(cg, mod, n->items.items[2]));
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_SPLITLINES)) {
            /* s.splitlines(): one native str -> a List[str]. */
            return n->items.count == 1 &&
                   ctype_of(n->items.items[0]) == CT_STRING &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_KEYS) ||
            call_is(n, VELO_AST_CALL_BUILTIN_DICT_VALUES)) {
            /* d.keys()/d.values() -> a native list from a native dict (str or
             * int key). A non-native dict already declines the program. */
            return n->items.count == 1 &&
                   (ctype_of(n->items.items[0]) == CT_DICT_SI ||
                    ctype_of(n->items.items[0]) == CT_DICT_II ||
                    ctype_of(n->items.items[0]) == CT_DICT_STRUCT) &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_GET) ||
            call_is(n, VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT)) {
            /* d.get(k, default) / d.setdefault(k, v): a native dict, a
             * native key, a native default; returns V (read back from the
             * value slot). d.get(k): V | None, the found slot wrapped
             * (dict_get_wraps_found) or read as the result, 0 = None. */
            if (n->items.count == 2 &&
                call_is(n, VELO_AST_CALL_BUILTIN_DICT_GET)) {
                return (ctype_of(n->items.items[0]) == CT_DICT_SI ||
                        ctype_of(n->items.items[0]) == CT_DICT_II ||
                        ctype_of(n->items.items[0]) == CT_DICT_STRUCT) &&
                       (dict_get_wraps_found(n) ||
                        ct_slot_takes_none(ctype_of(n)) ||
                        node_is_nullable(n)) &&
                       native_expr_ok(cg, mod, n->items.items[0]) &&
                       native_expr_ok(cg, mod, n->items.items[1]);
            }
            return n->items.count == 3 &&
                   (ctype_of(n->items.items[0]) == CT_DICT_SI ||
                    ctype_of(n->items.items[0]) == CT_DICT_II ||
                    ctype_of(n->items.items[0]) == CT_DICT_STRUCT) &&
                   native_expr_ok(cg, mod, n->items.items[0]) &&
                   native_expr_ok(cg, mod, n->items.items[1]) &&
                   native_expr_ok(cg, mod, n->items.items[2]);
        }
        if (call_is_str_builtin(n)) {
            /* The classification methods (isdigit/…) also take a CHAR receiver
             * (an int64 code point) — accept it exactly as the emitter detects
             * it (rtype == char), so gate and emitter cannot disagree on which
             * runtime helper the receiver takes. Every other str builtin needs
             * str args. */
            bool classify = call_is(n, VELO_AST_CALL_BUILTIN_ISDIGIT) ||
                            call_is(n, VELO_AST_CALL_BUILTIN_ISALPHA) ||
                            call_is(n, VELO_AST_CALL_BUILTIN_ISALNUM) ||
                            call_is(n, VELO_AST_CALL_BUILTIN_ISSPACE);
            for (size_t i = 0; i < n->items.count; i++) {
                const velo_ast_node_t *arg = n->items.items[i];
                bool char_recv =
                    classify && i == 0 && arg->rtype != NULL &&
                    tsubst_resolve(arg->rtype)->kind == VELO_LT_CHAR;
                /* join's second arg is the List[str] (slot-stored strs —
                 * exactly what velo_cgstr_join reads back). */
                bool join_list = call_is(n, VELO_AST_CALL_BUILTIN_JOIN) &&
                                 i == 1 && ctype_of(arg) == CT_LIST_I64 &&
                                 container_elem_ctype(arg) == CT_STRING;
                /* an int among the str arguments, as the registry row marks it
                 * (find's start, replace's count, ljust's width) */
                bool int_arg =
                    i > 0 && n->a != NULL && arg->rtype != NULL &&
                    ctype_of(arg) == CT_INT &&
                    velo_lang_native_arg_is_int(n->a->text, n->a->text_len, i);
                bool char_arg =
                    i > 0 && n->a != NULL && arg->rtype != NULL &&
                    tsubst_resolve(arg->rtype)->kind == VELO_LT_CHAR &&
                    velo_lang_native_arg_is_char(n->a->text, n->a->text_len, i);
                if ((ctype_of(arg) != CT_STRING && !char_recv && !join_list &&
                     !int_arg && !char_arg) ||
                    !native_expr_ok(cg, mod, arg)) {
                    return false;
                }
            }
            return true;
        }
        /* str(): one native scalar, string, or struct argument (a struct
         * renders through its `__str__` / the opaque `#<Name>` form), or a
         * None-typed one (the literal "None"; the emitter's own
         * arm, which expr_is_none_typed names -- the scalar ternary's else-arm
         * would render it as a bool). str of a list stays declined. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_STR)) {
            if (n->items.count != 1) {
                return false;
            }
            cg_ctype_t at = ctype_of(n->items.items[0]);
            const velo_ast_node_t *sarg = n->items.items[0];
            /* An Array argument is admitted ONLY in the one shape the checker
             * admits -- rank 1, dtype U8: `str(bytes)` is a
             * byte copy, and no other dtype has that reading. Keyed on the
             * RECORDED type rather than on CT_ARRAY alone, which cannot tell
             * an `Array[U8]` from an `Array[F32]`. */
            bool u8_bytes = at == CT_ARRAY && sarg->rtype != NULL &&
                            sarg->rtype->ndim == 1 &&
                            sarg->rtype->dtype == VELO_DTYPE_U8;
            /* A by-value `T | None` renders through its family's `str`
             * helper (opt_str_converter); a pointer-payload one is a
             * CT_STRING (velo_cgstr_or_none). */
            bool opt =
                at == CT_OPTIONAL && opt_str_converter(sarg->rtype) != NULL;
            /* A List / Set / Dict / Tuple (or a pointer-payload optional of
             * one) or a sum: the text print writes, through the same walker, so
             * exactly the shapes print's gate admits (render_type_ok). */
            bool shape = str_render_shape(sarg->rtype) && str_render_ct(at) &&
                         render_type_ok(cg, at, sarg->rtype, sarg);
            if (at == CT_STRUCT && sarg->rtype != NULL &&
                struct_parking_str(cg, sarg->rtype->sdecl) != NULL) {
                /* the emitter calls the plain symbol (an f-string's hole is
                 * a str() too) */
                return CG_DECLINE(n, "str() of a struct whose `__str__` has "
                                     "no plain symbol (it lowers only as a "
                                     "state-machine run_fn)");
            }
            return (ct_is_scalar(at) || at == CT_STRING || at == CT_STRUCT ||
                    u8_bytes || opt || shape || expr_is_none_typed(sarg)) &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        /* format(value, spec): the VALUE is int/float/str
         * (the checker's VELO_NAT_ARG_FORMAT_SPEC already proved this — the
         * gate re-states it in ctype terms, same as str()/int()/float() do),
         * the spec a native string; the bespoke emitter picks one of three
         * wrappers by the value's ctype (codegen.c), so all three must be
         * admitted here. NOT `ct_is_scalar(vt)` — that also admits CT_BOOL,
         * which the emitter's int/float/else ternary would route into
         * velo_cg_format_str expecting a `velo_cgstr *` (a review caught this:
         * planted TY_BOOL into the checker's arg-kind fence alone and got
         * uncompilable C, `_Bool` where a `velo_cgstr *` was expected — the
         * checker fences it off today, but the gate must restate the
         * EMITTER's actual dispatch, not a looser one). */
        if (call_is(n, VELO_AST_CALL_BUILTIN_FORMAT)) {
            if (n->items.count != 2) {
                return false;
            }
            cg_ctype_t vt = ctype_of(n->items.items[0]);
            return (vt == CT_INT || vt == CT_FLOAT || vt == CT_STRING) &&
                   ctype_of(n->items.items[1]) == CT_STRING &&
                   native_expr_ok(cg, mod, n->items.items[0]) &&
                   native_expr_ok(cg, mod, n->items.items[1]);
        }
        /* int()/float(): one native scalar or string argument. The result type
         * is native by construction. int() alone also reads an enum (its
         * member value — the checker admits TY_ENUM only there). */
        if (call_is(n, VELO_AST_CALL_BUILTIN_INT) ||
            call_is(n, VELO_AST_CALL_BUILTIN_FLOAT)) {
            if (n->items.count == 2 && call_is(n, VELO_AST_CALL_BUILTIN_INT)) {
                /* int(s, base): a str and an int, `int ! ValueError`. */
                return ctype_of(n->items.items[0]) == CT_STRING &&
                       ctype_of(n->items.items[1]) == CT_INT &&
                       native_expr_ok(cg, mod, n->items.items[0]) &&
                       native_expr_ok(cg, mod, n->items.items[1]);
            }
            if (n->items.count != 1) {
                return false;
            }
            cg_ctype_t at = ctype_of(n->items.items[0]);
            return (ct_is_scalar(at) || at == CT_STRING ||
                    (at == CT_ENUM && call_is(n, VELO_AST_CALL_BUILTIN_INT))) &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        /* round(): one scalar arg -> velo_cgfround of a float (fit-tested,
         * faults), the identity cast of an int-like. */
        if (call_is_round(n)) {
            if (n->items.count == 2) {
                /* round(x, nd): a float and an int, velo_lang_fround_nd. */
                return ctype_of(n->items.items[0]) == CT_FLOAT &&
                       ctype_of(n->items.items[1]) == CT_INT &&
                       native_expr_ok(cg, mod, n->items.items[0]) &&
                       native_expr_ok(cg, mod, n->items.items[1]);
            }
            return n->items.count == 1 &&
                   ct_is_scalar(ctype_of(n->items.items[0])) &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        /* abs / min / max are same-num: the result ctype (recorded by the
         * checker) is int or float, and every argument must ALREADY be that
         * ctype — a mixed int/float min falls to boxed (the oracle compares by
         * double but returns the original value, which a single native type
         * can't represent). */
        /* id(x) is the struct pointer as an int — one by-reference argument,
         * and nothing to fault on (None is a null pointer, which yields 0 just
         * as the VM's nat_id does). */
        if (call_is(n, VELO_AST_CALL_BUILTIN_ID)) {
            return n->items.count == 1 &&
                   ctype_of(n->items.items[0]) == CT_STRUCT &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        /* hash(x): one hashable scalar (int/bool/char->int/enum/str). The
         * checker already rejected float/struct; the emitter lowers a str via
         * velo_cghash_str and every other (int-represented) kind via
         * velo_lang_hash_i64. */
        if (call_is(n, VELO_AST_CALL_BUILTIN_HASH)) {
            if (n->items.count != 1) {
                return false;
            }
            cg_ctype_t at = ctype_of(n->items.items[0]);
            return (at == CT_INT || at == CT_BOOL || at == CT_ENUM ||
                    at == CT_STRING) &&
                   native_expr_ok(cg, mod, n->items.items[0]);
        }
        if (call_is(n, VELO_AST_CALL_BUILTIN_ABS) ||
            call_is(n, VELO_AST_CALL_BUILTIN_MIN) ||
            call_is(n, VELO_AST_CALL_BUILTIN_MAX)) {
            cg_ctype_t rt = ctype_of(n);
            /* A CHAR result rides CT_INT (DN2): the i64 fold below IS the
             * code-point compare, and print keys on the velo rtype, so the
             * winner still renders as a character. Nothing to add here — do
             * not "fix" this gate to reject a non-numeric SAME_NUM result.
             * CT_STRING: min/max over strings (DG3a) — the checker
             * guarantees ALL-str (mixed rejects), and the per-arg rt
             * equality below carries that through; velo_cgmin_str/
             * velo_cgmax_str fold by velo_cgstr_cmp, the same ordering
             * `<` lowers through. abs can never be str (checker). */
            if (n->items.count < 1 ||
                (rt != CT_INT && rt != CT_FLOAT && rt != CT_STRING)) {
                return false;
            }
            for (size_t i = 0; i < n->items.count; i++) {
                if (ctype_of(n->items.items[i]) != rt ||
                    !native_expr_ok(cg, mod, n->items.items[i])) {
                    return false;
                }
            }
            return true;
        }
        /* A method call `recv.m(args)` (callee is an ATTR). A concrete struct
         * receiver (the checker recorded its struct index in aux >= 0)
         * dispatches statically to velo_user_<Struct>___S___<m>; an ENUM
         * receiver dispatches statically too, by its recorded
         * type's decl pointer (never a struct index — an enum is never
         * monomorphized, so callee_method_decl needs none); a protocol
         * receiver (CT_PROTOCOL) dispatches dynamically on the value's tag.
         */
        if (n->a != NULL && n->a->kind == VELO_AST_ATTR &&
            n->a->aux != VELO_AST_ATTR_MODULE_MEMBER) {
            bool concrete = n->aux >= 0 && expr_struct(n->a->a) != NULL;
            bool is_enum = ctype_of(n->a->a) == CT_ENUM;
            bool protocol = ctype_of(n->a->a) == CT_PROTOCOL;
            if ((!concrete && !is_enum && !protocol) ||
                !native_expr_ok(cg, mod, n->a->a)) {
                return false;
            }
            /* An ASYNC method emits NO plain symbol — only a
             * state-machine run_fn — so a NESTED call to it cannot lower
             * here; only the admitted root positions can (call_to_async_ok).
             * The task-call arm in codegen_gate.c fences exactly this with
             * task_emits_plain_fn. Without it,
             * `t += c.tick()` would call a symbol that does not exist
             * (uncompilable C where the same program with a
             * free async task declines cleanly). */
            const velo_ast_node_t *md = callee_method_decl(cg, n);
            if (md != NULL && !task_emits_plain_fn(cg, md) &&
                cg_gate_in_lambda_body()) {
                /* The forwarding arm spawns a TASK (lambda_forward_call):
                 * a method call has no spawn entry to forward to. */
                return CG_DECLINE(
                    n, "a lambda body calls a method that lowers only as a "
                       "state-machine run_fn (a parking method): a lambda "
                       "whose body can wait lowers natively only as one call "
                       "of a task taking each of its parameters once, as a "
                       "bare name, and a method call is not such a forward");
            }
            if (md != NULL && !task_emits_plain_fn(cg, md)) {
                return CG_DECLINE(n, "the method has no plain symbol (it "
                                     "lowers only as a state-machine run_fn)");
            }
            /* PROTOCOL dispatch's own twin of the check just above:
             * callee_method_decl is ALWAYS NULL for a protocol receiver (it
             * names no static owner, by design — see its own doc), so `md`
             * above never resolves and never fires for a protocol call. The
             * dispatch helper (emit_native_dispatch_helpers) calls every
             * satisfying struct's PLAIN method symbol unconditionally, with
             * no `_run`-machine fallback, so a protocol whose dispatch table
             * would need one still has to decline here. The dispatch
             * is lowered for a call at an admitted async-call ROOT position
             * (the call site parks, the tag selects —
             * lower_native_async_call_root); THIS arm is the NESTED-position
             * one, which has nothing but the plain thunk to reach, so it stays
             * a DECLINE, not a miscompile, by the same narrowed rule
             * protocol_dispatch_ok documents. */
            if (protocol && cg_gate_in_lambda_body() &&
                !protocol_dispatch_ok(cg, n->a->a->rtype, n->a->text,
                                      n->a->text_len)) {
                return CG_DECLINE(
                    n, "a lambda body calls a protocol method that parks: a "
                       "lambda whose body can wait lowers natively only as "
                       "one call of a task taking each of its parameters "
                       "once, as a bare name, and a method call is not such "
                       "a forward");
            }
            if (protocol && !protocol_dispatch_ok(cg, n->a->a->rtype,
                                                  n->a->text, n->a->text_len)) {
                return CG_DECLINE(
                    n, "a call of a protocol method that parks sits where "
                       "only a plain call can reach it (a position the "
                       "async-call root gates refuse, e.g. `return "
                       "c.run()`), and a parking implementation has no "
                       "plain symbol");
            }
            return method_call_args_ok(cg, mod, n, md, protocol);
        }
    }
    *handled = false;
    return false;
}
