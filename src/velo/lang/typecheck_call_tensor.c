/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call_tensor.c
 * @brief Tensor views, tensor kernels and block-constructor extents.
 *
 * The tensor VIEW methods (reshape/transpose/slice), the tensor KERNELS and the
 * run-time extent rule shared by the Array and Tensor constructors. Called
 * from check_call_method (typecheck_call_method.c) and check_call_core
 * (typecheck_call.c). See typecheck.c's own top-of-file doc for the two-pass
 * checker this file is a satellite of.
 */

#include <stdbool.h>
#include <string.h>

#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_derive.h" /* rewrite_call_as_list_comp */
#include "velo/lang/typecheck_internal.h"

/* THE THREE ZERO-COPY VIEW OPERATIONS: `t.reshape[2, 3]()`,
 * `t.transpose()` and `t.slice[1, 3]()`.
 *
 * A VIEW ALIASES ITS BASE. That is the design, not a leak: it is what every
 * user of a numeric library already expects, and it is why none of these can
 * ever be composed with a struct invariant — `array_fence` refuses an
 * array/tensor as a struct field precisely so that no refinement predicate can
 * ever be attached to storage two names reach (see docs/tensor-design.md's T4
 * section). A write through a view is observable through the base, and the
 * codegen-parity suite pins that with absolute values on both backends.
 *
 * METHODS RATHER THAN FREE FUNCTIONS, deliberately. `reshape(t, …)` would have
 * to reserve three ordinary lowercase names in global scope — the thing
 * `Array` gets away with only because it is a reserved TYPE name that no
 * declaration may take. A method is namespaced by its receiver's type and
 * collides with nothing.
 *
 * THE CONSTANTS RIDE THE COMPILE-TIME BRACKET, the same one `Array[F32, 8]` and
 * `f[8](x)` use, because the language has exactly one and a shape is exactly
 * the kind of thing it is for. Every extent folds through the ONE constant
 * evaluator, so the result SHAPE is static and every agreement check below is a
 * compile error rather than a fault.
 *
 * @param attr    the ATTR node naming the method (also the report site).
 * @param recv    the receiver's already-checked type.
 * @param brk     the bracket (an INDEX node), or NULL for the bracket-less
 *                spelling.
 * @param handled set false when @p attr names none of the three, so the caller
 *                can raise its own "no such method" message.
 */
type_t
check_tensor_view(tc_t *tc, const velo_ast_node_t *node,
                  const velo_ast_node_t *attr, type_t recv,
                  const velo_ast_node_t *brk, bool *handled)
{
    int64_t dims[VELO_TENSOR_MAX_RANK];
    bool is_reshape = name_eq(attr, "reshape");
    bool is_transpose = name_eq(attr, "transpose");
    bool is_slice = name_eq(attr, "slice");
    bool is_flatten = name_eq(attr, "flatten");
    *handled = true;
    if (!is_reshape && !is_transpose && !is_slice && !is_flatten) {
        *handled = false;
        return scalar(TY_ANY);
    }
    /* A view takes its arguments in the BRACKET and none in the call — so the
     * two spellings cannot be confused for each other, and `t.reshape(2, 3)`
     * gets told where the extents go rather than an arity count. */
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() takes no call arguments; its extents go in the "
                "compile-time bracket (`t.%.*s[…]()`)",
                (int)attr->text_len, attr->text, (int)attr->text_len,
                attr->text);
        return recv;
    }
    if (is_transpose) {
        if (brk != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, attr,
                    "transpose() takes no bracket: it reverses every axis");
            return recv;
        }
        /* REVERSING EVERY AXIS, which is `.T`'s rule in the vocabulary this
         * borrows from, and is total at every rank — a rank-1 transpose is the
         * identity rather than an error, because the general rule already says
         * what it means and a special case would be a second rule. */
        for (uint8_t i = 0; i < recv.ndim; i++) {
            dims[i] = recv.dims[recv.ndim - 1 - i];
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE);
        return tensor_of(recv.dtype, dims, recv.ndim);
    }
    if (is_flatten) {
        /* `t.flatten()` is `t.reshape[-1]()`: one axis holding every element,
         * so the source must have a static count. */
        int64_t have = tensor_static_elems(recv);
        if (brk != NULL || have == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, attr,
                    brk != NULL
                        ? "flatten() takes no bracket"
                        : "flatten() needs a statically shaped source; %s has "
                          "a run-time extent (spell the count: "
                          "`t.reshape[n]()`)",
                    tn(recv));
            return recv;
        }
        dims[0] = have;
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE);
        return tensor_of(recv.dtype, dims, 1);
    }
    if (brk == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, attr,
                is_reshape ? "reshape needs its target shape in a bracket: "
                             "`t.reshape[2, 3]()`"
                           : "slice needs its range in a bracket: "
                             "`t.slice[1, 3]()`");
        return recv;
    }
    size_t nb = index_arity(brk);
    type_t btypes[VELO_TENSOR_MAX_RANK + 1];
    /* TYPE the bracket arguments including the ones that
     * FOLD. The fold reads the AST and records nothing, so an unchecked
     * `1` reaches the native gate with no `rtype` and `ctype_of` answers "not
     * an int" — measured: the whole program declined at `slice[1, 2]`. Every
     * node a backend may walk has to carry its type, whether or not the
     * checker needed it. The types are KEPT rather than discarded, because
     * reshape's run-time extent arm needs them and a second check_expr on the
     * same node is a second set of diagnostics. */
    for (size_t i = 0; i < nb; i++) {
        type_t bt = check_expr(tc, index_arg(brk, i));
        if (i < VELO_TENSOR_MAX_RANK + 1) {
            btypes[i] = bt;
        }
    }
    if (is_reshape) {
        /* WHERE THE COUNT AGREEMENT IS CHECKED is decided by what
         * is known, exactly as the elementwise rule's is: both counts static
         * => a COMPILE error on a mismatch (T4's rule, unchanged); either side
         * holding a run-time extent => the run-time check both backends' view
         * helpers already perform. `have == 0` is tensor_static_elems'
         * "some extent is not statically known", which is now a legal source
         * rather than a refusal. */
        int64_t have = tensor_static_elems(recv);
        int64_t want = 0;
        size_t infer_at = nb; /* the one `-1` extent, nb when none */
        if (nb > VELO_TENSOR_MAX_RANK) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                    "a Tensor's rank must be between 1 and %d, got %zu",
                    VELO_TENSOR_MAX_RANK, nb);
            return recv;
        }
        for (size_t i = 0; i < nb; i++) {
            int64_t n = 0;
            /* An extent that does NOT fold is a RUN-TIME one.
             * fold_generic_value_arg is quiet on a non-constant — every
             * failure it reports itself sets tc->failed — so the two are told
             * apart by that flag rather than by re-deciding what a constant
             * is. The bracket arg was already type-checked at the top of this
             * function, which is what lets a backend lower it. */
            if (!fold_generic_value_arg(tc, index_arg(brk, i), &n)) {
                if (tc->failed) {
                    return recv;
                }
                type_t xt = btypes[i];
                if (!is_int_like(xt.kind) && xt.kind != TY_ANY) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, index_arg(brk, i),
                            "reshape's extents must be int constants or "
                            "run-time ints, got %s",
                            tn(xt));
                    return recv;
                }
                dims[i] = VELO_LT_ARRAY_DYNAMIC;
                continue;
            }
            if (n == -1) {
                /* the extent numpy and torch infer from the element count */
                if (infer_at != nb) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, index_arg(brk, i),
                            "reshape allows only one -1 extent");
                    return recv;
                }
                infer_at = i;
                dims[i] = 1;
                continue;
            }
            if (n <= 0 || n > VELO_ARRAY_MAX_LEN) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, index_arg(brk, i),
                        "a Tensor's extent must be between 1 and %lld, got "
                        "%lld",
                        (long long)VELO_ARRAY_MAX_LEN, (long long)n);
                return recv;
            }
            dims[i] = n;
        }
        if (infer_at != nb) {
            /* `-1` takes what the other extents leave of a STATIC count. */
            int64_t rest = 1;
            for (size_t i = 0; i < nb; i++) {
                if (dims[i] == VELO_LT_ARRAY_DYNAMIC) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                            "reshape's -1 needs every other extent constant");
                    return recv;
                }
                /* each extent is at most 2^28 and there are up to 7, so
                 * stop before the product can wrap: past `have` it cannot
                 * divide it anyway (rest = have + 1 is never a divisor). */
                rest = have != 0 && rest <= have / dims[i] ? rest * dims[i]
                                                           : have + 1;
            }
            if (have == 0 || have % rest != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, index_arg(brk, infer_at),
                        have == 0
                            ? "reshape's -1 needs a statically shaped source; "
                              "%s has a run-time extent"
                            : "reshape's -1 cannot make %s's %lld elements "
                              "fit the other extents",
                        tn(recv), (long long)have);
                return recv;
            }
            dims[infer_at] = have / rest;
        }
        type_t got = tensor_of(recv.dtype, dims, (uint8_t)nb);
        if (have == 0 || tensor_dynamic_axes(&got) > 0) {
            /* THE RUN-TIME HALF: one side's count is not a compile-time fact,
             * so the agreement is the one `velo_cgarray_reshape` /
             * `velo_lang_array_reshape` make against the two descriptors —
             * which is a REACHABLE fault class for the first time (T4's static
             * rule guaranteed it could not be), and is why both helpers now
             * name a count mismatch apart from a non-contiguous source. */
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE);
            return got;
        }
        want = velo_tensor_elems(dims, (uint8_t)nb);
        /* THE ELEMENT-COUNT AGREEMENT IS STATIC WHEN BOTH COUNTS ARE: a
         * mismatch the compiler can see is a COMPILE error and never a fault.
         * That is the static half of the DEC-4-FAULT-SEAM rule
         * added the run-time half above rather than relaxing this one. */
        if (want != have) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                    "reshape must preserve the element count: %s holds %lld, "
                    "the requested shape holds %lld",
                    tn(recv), (long long)have, (long long)want);
            return recv;
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE);
        return tensor_of(recv.dtype, dims, (uint8_t)nb);
    }
    /* slice[start, stop] — a HALF-OPEN range on axis 0, the rank-preserving
     * view. Axis 0 only in T4: a per-axis range wants a spelling that names
     * the axis, and inventing one before there is a kernel to use it would be
     * surface built ahead of its consumer. */
    if (nb != 2 && nb != 3) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                "slice takes a half-open range on axis 0, with an optional "
                "constant step: `t.slice[1, 3]()` or `t.slice[1, 9, 2]()`");
        return recv;
    }
    if (recv.dims[0] < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, attr,
                "slice needs a statically shaped source; %s has a run-time "
                "length",
                tn(recv));
        return recv;
    }
    int64_t lo = 0;
    int64_t hi = 0;
    if (!fold_generic_value_arg(tc, index_arg(brk, 0), &lo) ||
        !fold_generic_value_arg(tc, index_arg(brk, 1), &hi)) {
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                    "slice's bounds must be constant int expressions");
        }
        return recv;
    }
    if (!velo_tensor_slice_ok(recv.dims[0], lo, hi)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                "slice[%lld, %lld] is not a non-empty range inside axis 0 of "
                "%s (0..%lld)",
                (long long)lo, (long long)hi, tn(recv),
                (long long)recv.dims[0]);
        return recv;
    }
    /* The OPTIONAL third bracket arg: a stride,
     * always a compile-time CONSTANT — the static `Tensor[T,[shape]]` result
     * below needs the new extent at compile time, unlike the list/str
     * subscript step (a run-time expression, slice 1). A literal (or folded)
     * zero is a compile error, matching the subscript step's
     * literal-zero rule; a negative one is DEFERRED (v1
     * positive-only) rather than a fault or silent wraparound — the
     * reversed-offset formula it would need is unexercised representation
     * territory best done as its own follow-on. */
    int64_t step = 1;
    if (nb == 3) {
        const velo_ast_node_t *step_arg = index_arg(brk, 2);
        if (!fold_generic_value_arg(tc, step_arg, &step)) {
            if (!tc->failed) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, step_arg,
                        "slice's step must be a constant int expression");
            }
            return recv;
        }
        if (step == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                    "a tensor slice step may not be zero");
            return recv;
        }
        if (step < 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                    "a negative tensor slice step is not yet supported");
            return recv;
        }
        /* Bounding the step the same way reshape bounds an extent (`n >
         * VELO_ARRAY_MAX_LEN` above) is not cosmetic: with an UNbounded
         * step the ceil below, `(hi - lo + step - 1)`, is signed-overflow UB
         * for a step near INT64_MAX (found in review — it also minted a
         * statically NEGATIVE extent, a value `reshape`'s own extent guard
         * already treats as impossible), and `strides[0] * step`
         * (array.c/cgarray.h) overflows independently. Capped here, both
         * are ordinary bounded arithmetic. */
        if (step > VELO_ARRAY_MAX_LEN) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, step_arg,
                    "a tensor slice step must be at most %lld, got %lld",
                    (long long)VELO_ARRAY_MAX_LEN, (long long)step);
            return recv;
        }
    }
    for (uint8_t i = 0; i < recv.ndim; i++) {
        dims[i] = recv.dims[i];
    }
    /* Integer ceil of a positive step, matching the mechanics ruled in
     * docs/step-slices.md §5.2; step == 1 (the pre-S2 default) reduces to the
     * unchanged `hi - lo`. Written as `1 + (hi - lo - 1) / step` rather than
     * the more obvious `(hi - lo + step - 1) / step`: `velo_tensor_slice_ok`
     * already guarantees `hi > lo`, so `hi - lo - 1` cannot be negative and
     * this form never adds `step` before dividing — the other form is
     * signed-overflow UB for a step near INT64_MAX (found in review; the
     * `step > VELO_ARRAY_MAX_LEN` guard above now forecloses it too, but the
     * safe formula costs nothing and does not depend on that guard staying
     * in place). */
    dims[0] = 1 + (hi - lo - 1) / step;
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_SLICE);
    return tensor_of(recv.dtype, dims, recv.ndim);
}

/* `gelu`'s one keyword, `approximate=`, a string literal: "none" (the exact
 * form, the default) or "tanh". Folded here, so a backend sees only the
 * recorded call kind. Sets @p tanh_form; false after a reported error. */
static bool
gelu_approximate(tc_t *tc, const velo_ast_node_t *node, bool *tanh_form)
{
    const velo_ast_node_t *kw = node->items.items[0];
    const velo_ast_node_t *v;
    if (node->items.count != 1 || kw->kind != VELO_AST_KWARG ||
        kw->text_len != 11 || memcmp(kw->text, "approximate", 11) != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "gelu() takes no arguments, or one 'approximate=' keyword");
        return false;
    }
    v = kw->a;
    (void)check_expr(tc, v);
    if (tc->failed) {
        return false;
    }
    if (v->kind == VELO_AST_STRING && v->text_len == 6 &&
        memcmp(v->text + 1, "tanh", 4) == 0) {
        *tanh_form = true;
        return true;
    }
    if (v->kind == VELO_AST_STRING && v->text_len == 6 &&
        memcmp(v->text + 1, "none", 4) == 0) {
        *tanh_form = false;
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, v,
            "approximate= is the string literal \"none\" or \"tanh\"");
    return false;
}

/* A libm-backed elementwise kernel: its method name and the call kind the
 * checker records for it. */
typedef struct {
    const char *name;
    velo_ast_call_kind_t kind;
} tc_libm_unary_t;

/* THE NAMED KERNELS: `a.matmul(b)`, `t.relu()` and `t.sum()`,
 * plus the elementwise unary family (`velo_tensor_unary_op_t`: `t.exp()`,
 * `t.erf()`, `t.sqrt()`, ...) — exact mirrors of `relu()`'s own shape,
 * added here rather than as a separate function.
 *
 * METHODS FOR THE SAME REASON THE VIEWS ARE — a method is namespaced by its
 * receiver's type and reserves nothing, and `sum` is a name a program is
 * entitled to. The T4 review's lesson is what makes that true rather than
 * intended: the caller types the RECEIVER first and only then asks this, so a
 * struct with a field called `sum` holding function values keeps compiling.
 *
 * NOT `@native` ROWS IN A `tensor` STDLIB MODULE, which is what the plan
 * sketched, and the census that changed it is recorded in
 * `docs/tensor-design.md`'s T5 section: `check_native_task` refuses a GENERIC
 * `@native` ("it binds one C function"), which is exactly what `matmul`'s
 * shape signature would need; the row's `arg_kind`/`ret_kind` vocabulary is
 * scalar-only; and the emitted call is `cname(args…)` with neither the arena a
 * kernel allocates its result from nor the error word it faults through. Three
 * widenings for a mechanism's first consumer, against a seam that already
 * shipped in T4 and needs none of them.
 *
 * THE ARITHMETIC IS NOWHERE HERE. This decides types and records a call kind;
 * both backends then call the one core in `velo/lang/tensorkern.h`.
 *
 * @param handled set false when @p attr names none of the three, so the caller
 *                can go on to raise its own "no such method" message.
 */
type_t
check_tensor_kernel(tc_t *tc, const velo_ast_node_t *node,
                    const velo_ast_node_t *attr, type_t recv, bool *handled)
{
    /* THE TWO MATMUL SPELLINGS SHARE EVERY RULE BELOW, and that identity is
     * the T6-3 contract rather than an economy: DEC-T6-2(b) buys a program a
     * different SUMMATION ORDER, not a different type rule, so
     * `matmul_accel(b)` must be accepted and refused in exactly the cases
     * `matmul(b)` is, produce the same result shape, and fault the same way.
     * One arm with one recorded-kind difference is what makes that true by
     * construction; two arms would be two rule sets a paired sweep could only
     * observe drifting after the fact. `mn` carries the spelling into the
     * diagnostics so a message still names what the program wrote. */
    bool is_accel = name_eq(attr, "matmul_accel");
    bool is_matmul = is_accel || name_eq(attr, "matmul");
    bool is_abs = name_eq(attr, "abs");
    bool is_relu = name_eq(attr, "relu") || is_abs;
    bool is_sum = name_eq(attr, "sum");
    /* THE TRANSCENDENTAL KERNELS (classifier slice C4) —
     * exact mirrors of `relu` in shape (a bare, zero-argument method call
     * returning a NEW tensor of the receiver's own type), differing only in
     * being FLOAT-CLASS ONLY (checked below, the same refusal `/` already
     * has) and in which `velo_ast_call_kind_t` / `velo_tensor_unary_op_t`
     * each records. */
    bool is_exp = name_eq(attr, "exp");
    bool is_log = name_eq(attr, "log");
    bool is_sigmoid = name_eq(attr, "sigmoid");
    bool is_tanh = name_eq(attr, "tanh");
    bool is_erf = name_eq(attr, "erf");
    bool is_gelu = name_eq(attr, "gelu");
    const tc_libm_unary_t *libm = NULL;
    static const tc_libm_unary_t k_libm[] = {
        {"sqrt", VELO_AST_CALL_BUILTIN_TENSOR_SQRT},
        {"log2", VELO_AST_CALL_BUILTIN_TENSOR_LOG2},
        {"log10", VELO_AST_CALL_BUILTIN_TENSOR_LOG10},
        {"log1p", VELO_AST_CALL_BUILTIN_TENSOR_LOG1P},
        {"expm1", VELO_AST_CALL_BUILTIN_TENSOR_EXPM1},
        {"exp2", VELO_AST_CALL_BUILTIN_TENSOR_EXP2},
        {"sin", VELO_AST_CALL_BUILTIN_TENSOR_SIN},
        {"cos", VELO_AST_CALL_BUILTIN_TENSOR_COS},
        {"rsqrt", VELO_AST_CALL_BUILTIN_TENSOR_RSQRT},
        {"square", VELO_AST_CALL_BUILTIN_TENSOR_SQUARE},
        {"sign", VELO_AST_CALL_BUILTIN_TENSOR_SIGN},
        {"round", VELO_AST_CALL_BUILTIN_TENSOR_ROUND},
        {"silu", VELO_AST_CALL_BUILTIN_TENSOR_SILU},
        {"softplus", VELO_AST_CALL_BUILTIN_TENSOR_SOFTPLUS},
        {"tan", VELO_AST_CALL_BUILTIN_TENSOR_TAN},
        {"asin", VELO_AST_CALL_BUILTIN_TENSOR_ASIN},
        {"acos", VELO_AST_CALL_BUILTIN_TENSOR_ACOS},
        {"atan", VELO_AST_CALL_BUILTIN_TENSOR_ATAN},
        {"sinh", VELO_AST_CALL_BUILTIN_TENSOR_SINH},
        {"cosh", VELO_AST_CALL_BUILTIN_TENSOR_COSH},
        {"floor", VELO_AST_CALL_BUILTIN_TENSOR_FLOOR},
        {"ceil", VELO_AST_CALL_BUILTIN_TENSOR_CEIL},
        {"trunc", VELO_AST_CALL_BUILTIN_TENSOR_TRUNC},
    };
    for (size_t i = 0; i < sizeof k_libm / sizeof k_libm[0]; i++) {
        if (name_eq(attr, k_libm[i].name)) {
            libm = &k_libm[i];
            break;
        }
    }
    bool is_unaryfn = is_exp || is_log || is_sigmoid || is_tanh || is_erf ||
                      is_gelu || libm != NULL;
    /* `mean()` / `mean(axis=k)` (classifier slice C5): the bare
     * form joins `sum`'s own bare-call arm below (widened by one division
     * and the float-class refusal); the axis form joins `sum(axis=k)`'s own
     * new arm just below that. */
    bool is_mean = name_eq(attr, "mean");
    if (name_eq(attr, "tolist")) {
        *handled = true;
        if (node->items.count != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "tolist() takes no "
                    "arguments");
            return recv;
        }
        if (recv.ndim != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, attr,
                    "tolist() needs a rank-1 tensor, got %s (a flat list of "
                    "a tensor of any rank is `t.flatten().tolist()`)",
                    tn(recv));
            return recv;
        }
        return rewrite_call_as_list_comp(tc, (velo_ast_node_t *)node, recv);
    }
    const char *mn = is_accel ? "matmul_accel" : "matmul";
    *handled = true;
    if (!is_matmul && !is_relu && !is_sum && !is_unaryfn && !is_mean) {
        *handled = false;
        return scalar(TY_ANY);
    }
    if (is_relu || is_unaryfn ||
        ((is_sum || is_mean) && node->items.count == 0)) {
        bool gelu_tanh = false;
        if (is_gelu && node->items.count != 0 &&
            !gelu_approximate(tc, node, &gelu_tanh)) {
            return recv;
        }
        if (node->items.count != 0 && !is_gelu) {
            /* Only relu/unaryfn ever reach this branch with a nonzero count
             * — sum/mean are gated to items.count == 0 above, so a call with
             * arguments falls through to the axis-form arm below instead. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() takes no arguments",
                    (int)attr->text_len, attr->text);
            return recv;
        }
        if (is_unaryfn) {
            /* FLOAT-CLASS ONLY, at the type — the same refusal `/` already
             * has (`tensor_div_dtype_ok`'s own doc): a tensor arithmetic
             * rule never promotes a storage format, and libm's `exp`/`log`/
             * `tanh` have no meaningful integer answer to fall back on. */
            if (velo_dtype_class(recv.dtype) != VELO_DTYPE_CLASS_FLOAT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%.*s()' is not defined for %s: the elementwise "
                        "math kernels (exp, log, sigmoid, tanh, erf, gelu, "
                        "sqrt, ...) need a float-storage tensor (use a "
                        "float dtype)",
                        (int)attr->text_len, attr->text, tn(recv));
                return recv;
            }
            record_call_kind(tc, node,
                             is_exp       ? VELO_AST_CALL_BUILTIN_TENSOR_EXP
                             : is_log     ? VELO_AST_CALL_BUILTIN_TENSOR_LOG
                             : is_sigmoid ? VELO_AST_CALL_BUILTIN_TENSOR_SIGMOID
                             : is_tanh    ? VELO_AST_CALL_BUILTIN_TENSOR_TANH
                             : is_erf     ? VELO_AST_CALL_BUILTIN_TENSOR_ERF
                             : gelu_tanh
                                 ? VELO_AST_CALL_BUILTIN_TENSOR_GELU_TANH
                             : is_gelu ? VELO_AST_CALL_BUILTIN_TENSOR_GELU
                                       : libm->kind);
            return recv;
        }
        if (is_relu) {
            record_call_kind(tc, node,
                             is_abs ? VELO_AST_CALL_BUILTIN_TENSOR_ABS
                                    : VELO_AST_CALL_BUILTIN_TENSOR_RELU);
            return recv;
        }
        if (is_mean) {
            /* FLOAT-CLASS ONLY (classifier C5) — the same
             * refusal '/' and the transcendentals already have; `/`'s
             * true-division rule is exactly what makes 'mean' meaningful
             * only for a float format. */
            if (velo_dtype_class(recv.dtype) != VELO_DTYPE_CLASS_FLOAT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'mean()' is not defined for %s: mean needs a "
                        "float-storage tensor (use a float dtype)",
                        tn(recv));
                return scalar(TY_FLOAT);
            }
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_MEAN);
            return scalar(TY_FLOAT);
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_SUM);
        /* THE ELEMENT RULE, NOT A NEW ONE: a read widens to `float` for every
         * float format and `int` for every integer one (the Array section's
         * standing sentence), so a sum of them has the same two answers. */
        return scalar(velo_dtype_class(recv.dtype) == VELO_DTYPE_CLASS_FLOAT
                          ? TY_FLOAT
                          : TY_INT);
    }
    if (is_sum || is_mean) {
        /* THE AXIS FORM: `sum(axis=k)` / `mean(axis=k)` (classifier slice C5)
         * — a RANK-2 -> RANK-1 reduction, told apart from matmul's one
         * POSITIONAL argument by requiring exactly one KEYWORD argument named
         * 'axis'. Anything else (a second argument, a positional, an unknown
         * keyword) is refused here BY NAME rather than falling into matmul's
         * "takes a tensor" message below, which would be about a different
         * operation entirely. */
        const velo_ast_node_t *axis_arg = NULL;
        if (node->items.count == 1 &&
            node->items.items[0]->kind == VELO_AST_KWARG) {
            const velo_ast_node_t *kw = node->items.items[0];
            if (kw->text_len == 4 && memcmp(kw->text, "axis", 4) == 0) {
                axis_arg = kw->a;
            }
        }
        if (axis_arg == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() takes no arguments, or exactly one 'axis=' "
                    "keyword argument",
                    (int)attr->text_len, attr->text);
            return is_mean ? scalar(TY_FLOAT) : recv;
        }
        if (is_mean && velo_dtype_class(recv.dtype) != VELO_DTYPE_CLASS_FLOAT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'mean(axis=)' is not defined for %s: mean needs a "
                    "float-storage tensor (use a float dtype)",
                    tn(recv));
            return recv;
        }
        /* RANK-2 ONLY (v1): a rank-1 axis
         * reduction is the full reduce already spelled with no argument, and
         * a rank above 2 has no kernel yet — both refused BY NAME rather
         * than silently treated as some other shape (docs/tensor-design.md's
         * axis-reduction note has the residue). */
        if (recv.ndim == 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'axis=' is not defined on a rank-1 tensor: that is the "
                    "full reduce, spelled '%.*s()' with no argument",
                    (int)attr->text_len, attr->text);
            return recv;
        }
        if (recv.ndim != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'axis=' is rank-2 only, got %s", tn(recv));
            return recv;
        }
        {
            type_t axis_t = check_expr(tc, axis_arg);
            int64_t axis_lit = 0;
            int64_t dims[1];
            if (tc->failed) {
                return recv;
            }
            if (!is_int_like(axis_t.kind) && axis_t.kind != TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, axis_arg,
                        "axis= must be an int, got %s", tn(axis_t));
                return recv;
            }
            if (fold_generic_value_arg(tc, axis_arg, &axis_lit)) {
                if (axis_lit != 0 && axis_lit != 1) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, axis_arg,
                            "axis must be 0 or 1 for a rank-2 tensor, got "
                            "%lld",
                            (long long)axis_lit);
                    return recv;
                }
                dims[0] = recv.dims[axis_lit == 0 ? 1 : 0];
            } else {
                if (tc->failed) {
                    return recv;
                }
                /* A RUN-TIME axis (the dynamic-extent posture):
                 * which extent the result holds is not known until the value
                 * is, so the result is a DYNAMIC extent exactly as a
                 * run-time reshape target's is (check_tensor_view's own
                 * reshape arm, above) — an out-of-range value is a
                 * positioned RUNTIME FAULT on both backends rather than a
                 * compile error, because there is nothing left here to
                 * check. */
                dims[0] = VELO_LT_ARRAY_DYNAMIC;
            }
            record_call_kind(tc, node,
                             is_mean ? VELO_AST_CALL_BUILTIN_TENSOR_MEAN_AXIS
                                     : VELO_AST_CALL_BUILTIN_TENSOR_SUM_AXIS);
            return tensor_of(recv.dtype, dims, 1);
        }
    }
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s() takes exactly one tensor, got %zu arguments", mn,
                node->items.count);
        return recv;
    }
    {
        type_t b = check_expr(tc, node->items.items[0]);
        int64_t dims[2];
        if (tc->failed) {
            return recv;
        }
        if (b.kind != TY_ARRAY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                    "%s() takes a tensor, got %s", mn, tn(b));
            return recv;
        }
        if (recv.dtype != b.dtype) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() needs one storage format on both sides, got %s "
                    "and %s",
                    mn, tn(recv), tn(b));
            return recv;
        }
        if (recv.ndim != 2 || (b.ndim != 2 && b.ndim != 1)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() takes a rank-2 receiver and a rank-2 or rank-1 "
                    "operand, got %s and %s",
                    mn, tn(recv), tn(b));
            return recv;
        }
        /* THE INNER DIMENSION IS THE WHOLE CHECK, and it is the same agreement
         * `examples/matmul.velo` spells with a shared `K` — proved here by
         * comparing two extents rather than by unifying two variables, because
         * a builtin's shape rule is read off the argument types directly. A
         * negative extent is not statically known (only a dimension variable
         * inside a generic body's provisional pass can be one here, since a
         * rank-2 tensor has no dynamic spelling), and the clone re-checks with
         * constants. */
        if (recv.dims[1] >= 0 && b.dims[0] >= 0 && recv.dims[1] != b.dims[0]) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s()'s inner dimensions must agree: %s has %lld "
                    "columns, %s has %lld rows",
                    mn, tn(recv), (long long)recv.dims[1], tn(b),
                    (long long)b.dims[0]);
            return recv;
        }
        dims[0] = recv.dims[0];
        if (b.ndim == 1) {
            /* THE MATRIX-VECTOR PRODUCT: `[M, K] @ [K]` is `[M]`, numpy's
             * and torch's answer for a rank-1 right operand. */
            record_call_kind(tc, node,
                             is_accel
                                 ? VELO_AST_CALL_BUILTIN_TENSOR_MATMUL_ACCEL
                                 : VELO_AST_CALL_BUILTIN_TENSOR_MATMUL);
            return tensor_of(recv.dtype, dims, 1);
        }
        dims[1] = b.dims[1];
        /* THE PRODUCT'S TOTAL IS BOUNDED BY THE SAME CONSTANT A WRITTEN SHAPE
         * IS, and it has to be checked HERE because matmul is the one
         * construct that MANUFACTURES a shape: two perfectly legal operands
         * (a [32768, 1] and a [1, 32768], 32768 elements each) name a 2^30
         * result that `Tensor[F32, [32768, 32768]]` is refused for outright.
         * Without this the program compiled and deferred to a runtime fault
         * the two backends reported with DIFFERENT codes — the VM folded the
         * bad shape into its allocation-failure channel
         * (VELO_ERROR_OUT_OF_MEMORY) while the emitted C latched
         * VELO_ERROR_LANG_RUNTIME. Refusing at the type closes that
         * divergence with no runtime change at all.
         *
         * Quiet for a SYMBOLIC shape, the same condition ty_from_annotation's
         * copy carries: a dimension variable has no total until the values
         * land, and the clone is checked with constants. */
        if (dims[0] >= 0 && dims[1] >= 0 && velo_tensor_elems(dims, 2) < 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() of %s and %s would hold more than %lld elements", mn,
                    tn(recv), tn(b), (long long)VELO_ARRAY_MAX_LEN);
            return recv;
        }
        record_call_kind(tc, node,
                         is_accel ? VELO_AST_CALL_BUILTIN_TENSOR_MATMUL_ACCEL
                                  : VELO_AST_CALL_BUILTIN_TENSOR_MATMUL);
        return tensor_of(recv.dtype, dims, 2);
    }
}

/* CHECK A STORAGE-BLOCK CONSTRUCTOR'S RUN-TIME EXTENTS against the shape its
 * bracket resolved to: ONE run-time extent per DYNAMIC axis, in axis order
 * (rank 1, generalised to every rank).
 *
 * ONE RULE FOR BOTH SPELLINGS, and it is a function because the alternative is
 * two arity rules — `Array[F32](n)`'s and `Tensor[F32](r, c)`'s — that would
 * have to agree about the same fact from two places. It is also the rule
 * stated per AXIS rather than per rank, which is what makes the
 * partially-fixed shape `Tensor[F32, [_, 3]]` need no third case: it takes one
 * extent, for its one dynamic axis.
 *
 * Every extent must be int-typed; the VALUES are the run time's business (a
 * non-positive one, or a product past the allocator's ceiling, faults where
 * `velo_cgarray_new` / `velo_lang_array_new` check it — the same site, and the
 * same fault, a bad `Array[F32](n)` length has always taken).
 *
 * Reports and returns false on a violation. @p at is the CALL, blamed for an
 * arity mistake; a bad extent blames the argument itself.
 *
 * BOTH BACKENDS READ THE SAME RULE OFF THE RECORDED TYPE — compiler.c's
 * ARRAY_NEW arm and codegen.c's `call_is_array_new` arm each walk the shape
 * and take the next call argument at each dynamic axis, so an arity this
 * accepts is an arity they can lower, at any rank. */
bool
check_block_ctor_extents(tc_t *tc, const velo_ast_node_t *at, type_t shape)
{
    uint8_t want = tensor_dynamic_axes(&shape);
    if (at->items.count != (size_t)want) {
        if (want == 0) {
            /* THE NOUN COMES FROM THE RANK, exactly as tn()'s spelling does: a
             * rank-1 block has a LENGTH and anything above has a SHAPE, so the
             * T3 message stays byte-identical while a Tensor's names the thing
             * it actually has. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "%s already has its %s: write `%s()`", tn(shape),
                    shape.ndim == 1 ? "length" : "shape", tn(shape));
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "%s needs one run-time extent per `_` axis, in axis order "
                    "(%u, got %zu)",
                    tn(shape), (unsigned)want, at->items.count);
        }
        return false;
    }
    for (size_t i = 0; i < at->items.count; i++) {
        type_t et = check_expr(tc, at->items.items[i]);
        if (tc->failed) {
            return false;
        }
        if (!is_int_like(et.kind) && et.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at->items.items[i],
                    "%s's extent must be an integer, got %s", tn(shape),
                    tn(et));
            return false;
        }
    }
    return true;
}
