/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast.c
 * @brief AST teardown and debug dump (see ast.h).
 */

#include "velo/lang/ast.h"

#include <assert.h>    /* a pin names a real builtin */
#include <stdatomic.h> /* the reachable_as call counter (a scaling pin) */
#include <stdint.h>    /* SIZE_MAX */
#include <stdio.h>     /* FILE: the dump */
#include <stdlib.h>
#include <string.h> /* memcmp, memcpy (owned lexemes) */

#include "velo/lang/ast_imports.h"   /* the installed import index */
#include "velo/lang/ast_module.h"    /* the sibling test module */
#include "velo/lang/builtin_names.h" /* the pin names a real builtin */
#include "velo/lang/lexer.h"         /* velo_token_list_destroy (aux_tokens) */
#include "velo/lang/mangle.h"        /* the joints */
#include "velo/lang/mangle_reserved.h" /* the reservations */
#include "velo/lang/prelude.h"         /* velo_prelude_call_is_flatten */
#include "velo/lang/tensorkern.h" /* velo_tensor_op_t — the ONE token->kernel map */
#include "velo/lang/type.h" /* VELO_LT_ARRAY — velo_ast_fuse_node_ok's own type
                               check */
#include "velo/text_out.h"
#include "velo/types.h" /* VELO_TASK_FLAG_* (velo_ast_task_flags_of) */

const velo_ast_node_t *
velo_ast_view_recv(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    return callee->kind == VELO_AST_INDEX ? callee->a->a : callee->a;
}

const velo_ast_node_t *
velo_ast_view_arg(const velo_ast_node_t *call, size_t k)
{
    const velo_ast_node_t *callee = call->a;
    if (callee->kind != VELO_AST_INDEX) {
        return NULL;
    }
    if (k == 0) {
        return callee->b;
    }
    /* BOUNDS-CHECKED past `b`: a caller may ask for an OPTIONAL trailing arg
     * (the tensor slice step, `t.slice[lo, hi, step]`'s `k == 2`)
     * without first re-deriving the bracket's own arity — `k - 1 <
     * items.count` is that arity test, inlined once here instead of at every
     * such call site. */
    return k - 1 < callee->items.count ? callee->items.items[k - 1] : NULL;
}

bool
velo_ast_tensor_index_is_view(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_INDEX && n->a != NULL &&
           n->a->rtype != NULL && n->a->rtype->kind == VELO_LT_ARRAY &&
           n->rtype != NULL && n->rtype->kind == VELO_LT_ARRAY;
}

bool
velo_ast_tensor_slice_is_rows(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_SLICE && n->a != NULL &&
           n->a->rtype != NULL && n->a->rtype->kind == VELO_LT_ARRAY;
}

/* True if @p attr is an ATTR node whose name is exactly @p name (length @p
 * len) — the one comparison every predicate below repeats, pulled out so
 * each reads as a plain name test rather than a `text_len == ... &&
 * memcmp(...)` pair. */
static bool
attr_name_is(const velo_ast_node_t *attr, const char *name, size_t len)
{
    return attr != NULL && attr->kind == VELO_AST_ATTR &&
           attr->text_len == len && memcmp(attr->text, name, len) == 0;
}

/* velo_ast_tensor_unary_op's own doc promises its return values match
 * tensorkern.h's velo_tensor_unary_op_t declaration order; this is what makes
 * that promise checked rather than asserted in prose. */
_Static_assert(
    VELO_TENSOR_UNARY_EXP == 0 && VELO_TENSOR_UNARY_LOG == 1 &&
        VELO_TENSOR_UNARY_SIGMOID == 2 && VELO_TENSOR_UNARY_TANH == 3 &&
        VELO_TENSOR_UNARY_ERF == 4 && VELO_TENSOR_UNARY_GELU == 5 &&
        VELO_TENSOR_UNARY_GELU_TANH == 6 && VELO_TENSOR_UNARY_SQRT == 7 &&
        VELO_TENSOR_UNARY_LOG2 == 8 && VELO_TENSOR_UNARY_LOG10 == 9 &&
        VELO_TENSOR_UNARY_LOG1P == 10 && VELO_TENSOR_UNARY_EXPM1 == 11 &&
        VELO_TENSOR_UNARY_EXP2 == 12 && VELO_TENSOR_UNARY_SIN == 13 &&
        VELO_TENSOR_UNARY_COS == 14 && VELO_TENSOR_UNARY_TAN == 15 &&
        VELO_TENSOR_UNARY_ASIN == 16 && VELO_TENSOR_UNARY_ACOS == 17 &&
        VELO_TENSOR_UNARY_ATAN == 18 && VELO_TENSOR_UNARY_SINH == 19 &&
        VELO_TENSOR_UNARY_COSH == 20 && VELO_TENSOR_UNARY_FLOOR == 21 &&
        VELO_TENSOR_UNARY_CEIL == 22 && VELO_TENSOR_UNARY_TRUNC == 23 &&
        VELO_TENSOR_UNARY_RSQRT == 24 && VELO_TENSOR_UNARY_SQUARE == 25 &&
        VELO_TENSOR_UNARY_SIGN == 26 && VELO_TENSOR_UNARY_ROUND == 27 &&
        VELO_TENSOR_UNARY_SILU == 28 && VELO_TENSOR_UNARY_SOFTPLUS == 29,
    "velo_ast_tensor_unary_op's literals must track "
    "velo_tensor_unary_op_t's declaration order");

bool
velo_ast_call_names_tensor_kernel(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    return attr_name_is(callee, "matmul", 6) ||
           attr_name_is(callee, "matmul_accel", 12) ||
           attr_name_is(callee, "relu", 4) || attr_name_is(callee, "sum", 3) ||
           /* THE TRANSCENDENTAL KERNELS (classifier C4) —
              exact mirrors of `relu`'s own row above. */
           attr_name_is(callee, "exp", 3) || attr_name_is(callee, "log", 3) ||
           attr_name_is(callee, "sigmoid", 7) ||
           attr_name_is(callee, "tanh", 4) || attr_name_is(callee, "erf", 3) ||
           attr_name_is(callee, "gelu", 4) ||
           attr_name_is(callee, "softmax", 7) ||
           attr_name_is(callee, "layer_norm", 10) ||
           attr_name_is(callee, "rms_norm", 8) ||
           attr_name_is(callee, "take", 4) || attr_name_is(callee, "max", 3) ||
           attr_name_is(callee, "argmax", 6) ||
           attr_name_is(callee, "top_k", 5) ||
           attr_name_is(callee, "maximum", 7) ||
           attr_name_is(callee, "minimum", 7) ||
           attr_name_is(callee, "normalize", 9) ||
           attr_name_is(callee, "take", 4) || attr_name_is(callee, "sqrt", 4) ||
           attr_name_is(callee, "abs", 3) || attr_name_is(callee, "log2", 4) ||
           attr_name_is(callee, "log10", 5) ||
           attr_name_is(callee, "log1p", 5) ||
           attr_name_is(callee, "expm1", 5) ||
           attr_name_is(callee, "exp2", 4) || attr_name_is(callee, "sin", 3) ||
           attr_name_is(callee, "cos", 3) || attr_name_is(callee, "rsqrt", 5) ||
           attr_name_is(callee, "square", 6) ||
           attr_name_is(callee, "sign", 4) ||
           attr_name_is(callee, "round", 5) ||
           attr_name_is(callee, "silu", 4) ||
           attr_name_is(callee, "softplus", 8) ||
           attr_name_is(callee, "tan", 3) || attr_name_is(callee, "asin", 4) ||
           attr_name_is(callee, "acos", 4) || attr_name_is(callee, "atan", 4) ||
           attr_name_is(callee, "sinh", 4) || attr_name_is(callee, "cosh", 4) ||
           attr_name_is(callee, "floor", 5) ||
           attr_name_is(callee, "ceil", 4) ||
           attr_name_is(callee, "trunc", 5) ||
           /* `mean()` / `mean(axis=k)` (classifier C5) — `sum`'s
              own row above already covers `sum(axis=k)`, since the axis
              form keeps the SAME callee name. */
           attr_name_is(callee, "mean", 4);
}

const velo_ast_node_t *
velo_ast_call_kwarg(const velo_ast_node_t *call, const char *name)
{
    size_t len = strlen(name);
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *it = call->items.items[i];
        if (it->kind == VELO_AST_KWARG && it->text_len == len &&
            memcmp(it->text, name, len) == 0) {
            return it->a;
        }
    }
    return NULL;
}

bool
velo_ast_call_names_tensor_view(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    const velo_ast_node_t *attr =
        callee != NULL && callee->kind == VELO_AST_INDEX ? callee->a : callee;
    return attr_name_is(attr, "reshape", 7) ||
           attr_name_is(attr, "transpose", 9) ||
           attr_name_is(attr, "slice", 5) || attr_name_is(attr, "flatten", 7);
}

bool
velo_ast_call_is_to_le_bytes(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    return call->aux == (int32_t)VELO_AST_CALL_BUILTIN_ARRAY_TO_LE_BYTES &&
           call->items.count == 0 && attr_name_is(callee, "to_le_bytes", 11) &&
           callee->a != NULL && callee->a->rtype != NULL &&
           callee->a->rtype->kind == VELO_LT_ARRAY;
}

bool
velo_ast_call_is_from_le_bytes(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    /* The bracket on the TYPE is never checked as an expression, so it
     * carries no rtype; a value subscript named `Array` (a local shadowing
     * the type) does. */
    const velo_ast_node_t *brk =
        attr_name_is(callee, "from_le_bytes", 13) ? callee->a : NULL;
    return call->aux == (int32_t)VELO_AST_CALL_BUILTIN_ARRAY_FROM_LE_BYTES &&
           call->items.count == 1 && brk != NULL &&
           brk->kind == VELO_AST_INDEX && brk->rtype == NULL &&
           brk->a != NULL && brk->a->kind == VELO_AST_IDENT &&
           brk->a->text_len == 5 && memcmp(brk->a->text, "Array", 5) == 0 &&
           call->rtype != NULL && call->rtype->kind == VELO_LT_ARRAY;
}

bool
velo_ast_call_is_fs_read_into(const velo_ast_node_t *call)
{
    /* A task-shaped callee (a name, or a module member): there `aux` is
     * only ever a call kind, never a method's receiver index. */
    const velo_ast_node_t *callee = call->a;
    bool task_shaped =
        callee != NULL && (callee->kind == VELO_AST_IDENT ||
                           (callee->kind == VELO_AST_ATTR &&
                            callee->aux == VELO_AST_ATTR_MODULE_MEMBER));
    return call->aux == (int32_t)VELO_AST_CALL_BUILTIN_FS_READ_INTO &&
           call->items.count == 3 && task_shaped;
}

int
velo_ast_tensor_binop(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUS:
        return VELO_TENSOR_OP_ADD;
    case VELO_TOK_MINUS:
        return VELO_TENSOR_OP_SUB;
    case VELO_TOK_STAR:
        return VELO_TENSOR_OP_MUL;
    case VELO_TOK_SLASH:
        return VELO_TENSOR_OP_DIV;
    case VELO_TOK_STARSTAR:
        return VELO_TENSOR_OP_POW;
    case VELO_TOK_SLASHSLASH:
        return VELO_TENSOR_OP_FLOORDIV;
    case VELO_TOK_PERCENT:
        return VELO_TENSOR_OP_MOD;
    default:
        return -1;
    }
}

bool
velo_ast_fuse_scalar_leaf_ok(const velo_ast_node_t *n)
{
    if (n == NULL || n->rtype == NULL || n->rtype->kind == VELO_LT_ARRAY) {
        return false;
    }
    if (n->rtype->kind != VELO_LT_INT && n->rtype->kind != VELO_LT_FLOAT) {
        return false;
    }
    return n->kind == VELO_AST_IDENT || n->kind == VELO_AST_INT ||
           n->kind == VELO_AST_FLOAT;
}

bool
velo_ast_fuse_node_ok(const velo_ast_node_t *n, int *depth)
{
    int da = 0;
    int db = 0;
    *depth = 0;
    /* The fusion walks (here, fuse_collect_*, the VM's build_fuse_steps and
     * the native lowering) recurse down the spine: a chain past the shared
     * recursive-walk bound does not fuse and runs as the unfused kernels,
     * identically on both backends. */
    if (velo_ast_spine_longer_than(n, VELO_AST_RECURSIVE_CHAIN_MAX)) {
        return false;
    }
    if (n == NULL || n->rtype == NULL || n->rtype->kind != VELO_LT_ARRAY) {
        /* A SCALAR LEAF is the ONE non-array node a chain may contain
         * — and only as an operand, which is where the recursion below
         * reaches it. The root itself is required to be array-typed by both
         * callers (`compile_fused_bind` / `lower_fused_bind` test
         * `rtype->kind == VELO_LT_ARRAY` on the whole right-hand side), so a
         * chain of pure scalars can never be admitted here. */
        return velo_ast_fuse_scalar_leaf_ok(n);
    }
    if (n->kind == VELO_AST_IDENT) {
        return true;
    }
    /* ADD..DIV only: `**`, `//` and `%` run as the unfused kernels. */
    if (n->kind == VELO_AST_BINARY && velo_ast_tensor_binop(n->op) >= 0 &&
        velo_ast_tensor_binop(n->op) <= VELO_TENSOR_OP_DIV) {
        if (!velo_ast_fuse_node_ok(n->a, &da) ||
            !velo_ast_fuse_node_ok(n->b, &db)) {
            return false;
        }
        *depth = (da > db ? da : db) + 1;
        return true;
    }
    /* The callee-NAME re-check is the same `aux`-overload guard the tensor
     * kernel/view arms elsewhere carry (velo_ast_call_names_tensor_kernel's
     * own doc) — `n->rtype->kind == VELO_LT_ARRAY` above already requires an
     * array RESULT (relu's own, and recursively its receiver's), which the
     * name check alone does not carry; together they close the class.
     *
     * RELU'S RECEIVER-ONLY RECURSION, WIDENED TO THE TRANSCENDENTAL
     * KERNELS (classifier C4): `exp`/`log`/`sigmoid`/`tanh` are
     * elementwise unary calls of the identical shape — one array-typed
     * receiver, no arguments — so a chain's tail may absorb any of the five
     * the same way, and the RPN step build_fuse_steps/fuse_scalar_expr emit
     * for the new four differs from RELU's only in which scalar function the
     * step names (see VELO_FUSE_STEP_UNARYFN, fuse.h). */
    if (n->kind == VELO_AST_CALL &&
        (velo_ast_call_is_tensor_relu_or_abs(n->aux) ||
         velo_ast_call_is_tensor_unaryfn(n->aux)) &&
        velo_ast_call_names_tensor_kernel(n)) {
        /* An integer `abs` of a format narrower than I64 does not fuse: its
         * result is not wrapped to the format (`abs` of -128 is 128 in an
         * I8 chain), so a following `relu()` would read 128 where the
         * unfused chain's store gave back -128. */
        if (n->aux == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ABS &&
            velo_dtype_class((velo_dtype_t)n->rtype->dtype) !=
                VELO_DTYPE_CLASS_FLOAT &&
            (velo_dtype_t)n->rtype->dtype != VELO_DTYPE_I64) {
            return false;
        }
        if (!velo_ast_fuse_node_ok(velo_ast_view_recv(n), &da)) {
            return false;
        }
        *depth = da + 1;
        return true;
    }
    return false;
}

bool
velo_ast_fuse_collect_leaves(const velo_ast_node_t *n,
                             const velo_ast_node_t **out, size_t *count)
{
    if (n->rtype == NULL || n->rtype->kind != VELO_LT_ARRAY) {
        /* A SCALAR LEAF contributes no TENSOR leaf. Tested before
         * the IDENT arm, which would otherwise collect `lr` in `w - lr * g`
         * as a tensor operand and hand the fusion condition a `double` to ask
         * about contiguity. `velo_ast_fuse_node_ok` already proved this node
         * is a legal scalar leaf. */
        return true;
    }
    if (n->kind == VELO_AST_IDENT) {
        for (size_t i = 0; i < *count; i++) {
            if (out[i]->text_len == n->text_len &&
                memcmp(out[i]->text, n->text, n->text_len) == 0) {
                return true;
            }
        }
        if (*count == VELO_AST_FUSE_MAX_LEAVES) {
            return false;
        }
        out[(*count)++] = n;
        return true;
    }
    if (n->kind == VELO_AST_CALL) {
        return velo_ast_fuse_collect_leaves(velo_ast_view_recv(n), out, count);
    }
    if (n->kind != VELO_AST_BINARY) {
        /* EXPLICIT rather than an `else` that assumes BINARY, for the same
         * reason codegen.c's original carried: this walk is only ever handed
         * a tree velo_ast_fuse_node_ok accepted, so the three kinds are
         * exhaustive today — but a kind added to one and not the other would
         * dereference `n->a` on a node with no operands. Refusing is always a
         * legal answer here (the statement lowers ordinarily). */
        return false;
    }
    return velo_ast_fuse_collect_leaves(n->a, out, count) &&
           velo_ast_fuse_collect_leaves(n->b, out, count);
}

bool
velo_ast_fuse_collect_scalars(const velo_ast_node_t *n,
                              const velo_ast_node_t **out, size_t *count)
{
    if (velo_ast_fuse_scalar_leaf_ok(n)) {
        if (*count == VELO_AST_FUSE_MAX_LEAVES) {
            return false;
        }
        out[(*count)++] = n;
        return true;
    }
    if (n->kind == VELO_AST_CALL) {
        return velo_ast_fuse_collect_scalars(velo_ast_view_recv(n), out, count);
    }
    if (n->kind != VELO_AST_BINARY) {
        /* An array-typed IDENT (a tensor leaf) and nothing else reaches here
         * on a tree velo_ast_fuse_node_ok accepted; refusing to descend is the
         * right answer for it, and EXPLICIT for the reason the tensor
         * collector's own twin gives — a kind added to one walk and not the
         * other must not dereference `n->a` on a node with no operands. */
        return true;
    }
    return velo_ast_fuse_collect_scalars(n->a, out, count) &&
           velo_ast_fuse_collect_scalars(n->b, out, count);
}

/* Copy one child list, deep. Returns false (having freed nothing — the caller
 * frees the half-built parent) on allocation failure. */
static bool
clone_list(velo_ast_list_t *dst, const velo_ast_list_t *src)
{
    if (src->count == 0) {
        return true;
    }
    velo_ast_node_t **items =
        (velo_ast_node_t **)calloc(src->count, sizeof(velo_ast_node_t *));
    if (items == NULL) {
        return false;
    }
    dst->items = items;
    dst->cap = src->count;
    for (size_t i = 0; i < src->count; i++) {
        velo_ast_node_t *child = velo_ast_clone(src->items[i]);
        if (child == NULL && src->items[i] != NULL) {
            return false; /* the parent's free reaps what was copied so far */
        }
        dst->items[i] = child;
        dst->count++;
    }
    return true;
}

/* Clone one node and everything under it except its `a` child, which the
 * caller supplies: @p a_clone is that child's finished copy (NULL when the
 * original has none). Takes ownership of @p a_clone — it is freed with the
 * half-built copy on failure. */
static velo_ast_node_t *
clone_node(const velo_ast_node_t *node, velo_ast_node_t *a_clone)
{
    velo_ast_node_t *copy = calloc(1, sizeof(*copy));
    if (copy == NULL) {
        velo_ast_free(a_clone);
        return NULL;
    }
    /* Every scalar and every BORROWED slice, in one go — the borrowed ones
     * point into the token list's source, which outlives the copy. This
     * deliberately copies `rtype` too, and then clears it below: a struct
     * assignment that enumerated the fields by hand would silently drop the
     * next one added. */
    *copy = *node;
    copy->rtype = NULL; /* this instantiation resolves its own */
    copy->named_decl = NULL;
    /* The copy is the CALLER's, not the program's, until the caller says
     * otherwise — and it is not a clone OF a clone: both would otherwise be
     * owned by the same pool entry, and named the same. */
    copy->prog_owned = false;
    copy->src_name = NULL;
    copy->src_name_len = 0;
    /* A memo is its original's. A copy keeps @c mono_from, so a copy of a
     * clone (a probe check's) asks the same original, and may fill the
     * original's memo with the answer every check gives. */
    copy->gen_owns_stamp = 0;
    copy->mut_below_stamp = 0;
    copy->items = (velo_ast_list_t){0};
    copy->metas = (velo_ast_list_t){0};
    copy->spelled_args = (velo_ast_list_t){0};
    /* PROGRAM-only pools: a declaration never has them, and a PROGRAM is not a
     * valid argument (see the header). Cleared so a stray one cannot be
     * double-freed through the copy. */
    copy->actions = (velo_ast_list_t){0};
    copy->owned = (velo_ast_list_t){0};
    copy->aux_tokens = NULL;
    copy->naux_tokens = 0;
    copy->owned_texts = NULL;
    copy->nowned_texts = 0;
    copy->owned_texts_cap = 0;
    copy->size_pins = NULL;
    copy->nsize_pins = 0;
    copy->size_pins_cap = 0;

    copy->a = a_clone;
    copy->b = velo_ast_clone(node->b);
    copy->c = velo_ast_clone(node->c);
    /* FOR/WHILE's owned parallel-result annotation: the whole-
     * struct copy above aliased it onto @p node's own subtree, which is not
     * this copy's to free — clone it for real, like a/b/c, before anything
     * below can bail out and free the (aliased) partial copy. */
    copy->result_type = velo_ast_clone(node->result_type);
    if ((copy->a == NULL && node->a != NULL) ||
        (copy->b == NULL && node->b != NULL) ||
        (copy->c == NULL && node->c != NULL) ||
        (copy->result_type == NULL && node->result_type != NULL) ||
        !clone_list(&copy->items, &node->items) ||
        !clone_list(&copy->metas, &node->metas)) {
        velo_ast_free(copy);
        return NULL;
    }
    /* A constructor call's spelled type arguments (`Box[int](3)` after the
     * check) are borrowed from the program's pool, so the copy borrows them
     * too: it must still read them as its expected type. */
    if (node->kind == VELO_AST_CALL && node->spelled_args.count > 0) {
        size_t n = node->spelled_args.count;
        velo_ast_node_t **arr = (velo_ast_node_t **)malloc(n * sizeof(*arr));
        if (arr == NULL) {
            velo_ast_free(copy);
            return NULL;
        }
        memcpy((void *)arr, (const void *)node->spelled_args.items,
               n * sizeof(*arr));
        copy->spelled_args =
            (velo_ast_list_t){.items = arr, .count = n, .cap = n};
    }
    return copy;
}

velo_ast_chain_op_t
velo_ast_chain_op(const velo_ast_node_t *n, size_t i)
{
    return (velo_ast_chain_op_t)(((uint64_t)n->ival >> (3 * i)) & 7);
}

bool
velo_ast_chain_linked(const velo_ast_node_t *n)
{
    return n->aux >= 2 && n->items.count == 2 * (size_t)n->aux + 1;
}

static velo_ast_visit_t
chain_refs_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->kind == VELO_AST_CHAIN_REF && n->aux >= 0 &&
        n->aux <= VELO_AST_CHAIN_MAX) {
        *(uint32_t *)ctx |= 1U << n->aux;
    }
    return VELO_AST_VISIT_DESCEND;
}

uint32_t
velo_ast_chain_refs(const velo_ast_node_t *n)
{
    uint32_t refs = 0;
    size_t ncmp = (size_t)n->aux;
    for (size_t i = 0; i < ncmp && ncmp + 1 + i < n->items.count; i++) {
        (void)velo_ast_visit(n->items.items[ncmp + 1 + i], chain_refs_visit,
                             &refs);
    }
    return refs;
}

bool
velo_ast_chain_operand_cloned(const velo_ast_node_t *e)
{
    switch (e->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
    case VELO_AST_STRING:
    case VELO_AST_BYTES:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
        return true;
    case VELO_AST_TUPLE:
        /* A tuple of literals repeats for free as well, and a link reads it
         * as a list where `in` needs one (`x in (1, 2) == t`). */
        for (size_t i = 0; i < e->items.count; i++) {
            if (!velo_ast_chain_operand_cloned(e->items.items[i])) {
                return false;
            }
        }
        return e->items.count > 0;
    default:
        return false;
    }
}

velo_ast_node_t *
velo_ast_clone(const velo_ast_node_t *node)
{
    if (node == NULL) {
        return NULL;
    }
    if (node->kind == VELO_AST_BINARY && node->a != NULL &&
        node->a->kind == VELO_AST_BINARY) {
        /* A flat operator chain: clone the spine bottom-up in a
         * loop, each node handed its left operand's finished copy. */
        const velo_ast_node_t **spine = NULL;
        size_t n = 0;
        if (!velo_ast_spine_collect(node, &spine, &n)) {
            return NULL;
        }
        velo_ast_node_t *cur = velo_ast_clone(spine[n - 1]->a);
        if (cur == NULL && spine[n - 1]->a != NULL) {
            free((void *)spine);
            return NULL;
        }
        for (size_t i = n; i-- > 0;) {
            cur = clone_node(spine[i], cur);
            if (cur == NULL) {
                free((void *)spine);
                return NULL;
            }
        }
        free((void *)spine);
        return cur;
    }
    return clone_node(node, velo_ast_clone(node->a));
}

bool
velo_ast_spawns_with_bare_name(const velo_ast_node_t *node, const char *name,
                               uint32_t len)
{
    size_t cap = 64;
    size_t top = 0;
    const velo_ast_node_t **stack =
        (const velo_ast_node_t **)malloc(cap * sizeof *stack);
    if (stack == NULL) {
        return true;
    }
    bool found = false;
    stack[top++] = node;
    while (top > 0 && !found) {
        const velo_ast_node_t *n = stack[--top];
        if (n == NULL) {
            continue;
        }
        if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
            n->a->kind == VELO_AST_CALL) {
            for (size_t i = 0; i < n->a->items.count; i++) {
                const velo_ast_node_t *arg = n->a->items.items[i];
                const velo_ast_node_t *val =
                    arg != NULL && arg->kind == VELO_AST_KWARG ? arg->a : arg;
                if (val != NULL && val->kind == VELO_AST_IDENT &&
                    val->text_len == len && memcmp(val->text, name, len) == 0) {
                    found = true;
                    break;
                }
            }
        }
        if (top + 3 + n->items.count > cap) {
            while (top + 3 + n->items.count > cap) {
                cap *= 2;
            }
            const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
                (void *)stack, cap * sizeof *stack);
            if (grown == NULL) {
                found = true; /* conservative: assume it spawns */
                break;
            }
            stack = grown;
        }
        stack[top++] = n->a;
        stack[top++] = n->b;
        stack[top++] = n->c;
        for (size_t i = 0; i < n->items.count; i++) {
            stack[top++] = n->items.items[i];
        }
    }
    free((void *)stack);
    return found;
}

/**
 * @brief Is @p n a method-shaped call whose name is `__x__` (`r.__add__(b)`,
 *        the form an operator over a struct is rewritten to, or a hand-written
 *        one)? A chain of them nests each call in the next one's receiver
 *        (`n->a->a`), as deep as the chain is long.
 */
static bool
velo_ast_is_dunder_call(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_CALL || n->a == NULL ||
        n->a->kind != VELO_AST_ATTR || n->a->a == NULL) {
        return false;
    }
    const char *t = n->a->text;
    size_t len = n->a->text_len;
    return t != NULL && len > 4 && memcmp(t, "__", 2) == 0 &&
           memcmp(t + len - 2, "__", 2) == 0;
}

velo_ast_sum_eq_t
velo_ast_sum_eq_form(const velo_ast_node_t *sum)
{
    size_t with_eq = 0;
    size_t n = sum != NULL ? sum->items.count : 0;
    bool minted = sum != NULL && sum->op == VELO_TOK_KW_ERROR;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vd = minted ? v->resolved_decl : v->named_decl;
        bool has = false;
        for (size_t m = 0;
             vd != NULL && vd->b != NULL && m < vd->b->items.count; m++) {
            const velo_ast_node_t *md = vd->b->items.items[m];
            has = has ||
                  (md->text_len == 6 && memcmp(md->text, "__eq__", 6) == 0);
        }
        with_eq += has ? 1 : 0;
    }
    if (with_eq == 0) {
        return VELO_AST_SUM_EQ_IDENTITY;
    }
    return with_eq == n ? VELO_AST_SUM_EQ_STRUCTURAL : VELO_AST_SUM_EQ_MIXED;
}

/* Is the struct @p sd a variant of the SUM_DECL @p sum? */
static bool
sum_has_variant(const velo_ast_node_t *sum, const velo_ast_node_t *sd)
{
    bool minted = sum->op == VELO_TOK_KW_ERROR;
    for (size_t i = 0; sd != NULL && i < sum->items.count; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        if ((minted ? v->resolved_decl : v->named_decl) == sd) {
            return true;
        }
    }
    return false;
}

const velo_ast_node_t *
velo_ast_sum_eq_pair(const struct velo_lang_type *a,
                     const struct velo_lang_type *b)
{
    if (a == NULL || b == NULL) {
        return NULL;
    }
    if (a->kind != VELO_LT_SUM) {
        const struct velo_lang_type *t = a;
        a = b;
        b = t;
    }
    const velo_ast_node_t *sum = a->kind == VELO_LT_SUM ? a->sdecl : NULL;
    if (sum == NULL ||
        velo_ast_sum_eq_form(sum) != VELO_AST_SUM_EQ_STRUCTURAL) {
        return NULL;
    }
    bool same = b->kind == VELO_LT_SUM && b->sdecl == sum;
    bool variant = b->kind == VELO_LT_STRUCT && sum_has_variant(sum, b->sdecl);
    return same || variant ? sum : NULL;
}

bool
velo_ast_is_dunder_chain(const velo_ast_node_t *n)
{
    return velo_ast_is_dunder_call(n) && velo_ast_is_dunder_call(n->a->a);
}

bool
velo_ast_dunder_chain_collect(const velo_ast_node_t *top,
                              const velo_ast_node_t ***out, size_t *n)
{
    size_t count = 0;
    for (const velo_ast_node_t *c = top; velo_ast_is_dunder_call(c);
         c = c->a->a) {
        count++;
    }
    *out = NULL;
    *n = 0;
    if (count == 0) {
        return true;
    }
    const velo_ast_node_t **v =
        (const velo_ast_node_t **)malloc(count * sizeof *v);
    if (v == NULL) {
        return false;
    }
    const velo_ast_node_t *c = top;
    for (size_t i = 0; i < count; i++) {
        v[i] = c;
        c = c->a->a;
    }
    *out = v;
    *n = count;
    return true;
}

bool
velo_ast_spine_collect(const velo_ast_node_t *top, const velo_ast_node_t ***out,
                       size_t *n)
{
    size_t count = 0;
    for (const velo_ast_node_t *c = top;
         c != NULL && c->kind == VELO_AST_BINARY; c = c->a) {
        count++;
    }
    *out = NULL;
    *n = 0;
    if (count == 0) {
        return true;
    }
    const velo_ast_node_t **v =
        (const velo_ast_node_t **)malloc(count * sizeof *v);
    if (v == NULL) {
        return false;
    }
    const velo_ast_node_t *c = top;
    for (size_t i = 0; i < count; i++) {
        v[i] = c;
        c = c->a;
    }
    *out = v;
    *n = count;
    return true;
}

/* A walk's worklist could not grow. Fatal, as the C stack overflow of a
 * recursive walk was: a walk cut short would hand its caller a partial
 * answer (an accepting check, a short collection) with nothing to say so. */
static void
ast_walk_out_of_memory(void)
{
    velo_text_puts("velo: out of memory (AST walk worklist)\n", stderr);
    abort();
}

bool
velo_ast_visit_ex(const velo_ast_node_t *root, unsigned slots,
                  velo_ast_visit_fn fn, void *ctx)
{
    size_t cap = 64;
    size_t top = 0;
    const velo_ast_node_t **stack =
        (const velo_ast_node_t **)malloc(cap * sizeof *stack);
    if (stack == NULL) {
        ast_walk_out_of_memory();
    }
    const bool rtype = (slots & VELO_AST_VISIT_RESULT_TYPE) != 0;
    const bool metas = (slots & VELO_AST_VISIT_METAS) != 0;
    bool stopped = false;
    if (root != NULL) {
        stack[top++] = root;
    }
    while (top > 0 && !stopped) {
        const velo_ast_node_t *n = stack[--top];
        velo_ast_visit_t r = fn(n, ctx);
        if (r == VELO_AST_VISIT_STOP) {
            stopped = true;
            break;
        }
        if (r == VELO_AST_VISIT_SKIP) {
            continue;
        }
        size_t room = 4 + n->items.count + (metas ? n->metas.count : 0);
        if (top + room > cap) {
            size_t ncap = cap * 2;
            while (top + room > ncap) {
                ncap *= 2;
            }
            const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
                (void *)stack, ncap * sizeof *grown);
            if (grown == NULL) {
                ast_walk_out_of_memory();
            }
            stack = grown;
            cap = ncap;
        }
        /* Pushed in reverse, so `a` pops first and a subtree is finished
         * before the next sibling starts. */
        for (size_t i = metas ? n->metas.count : 0; i-- > 0;) {
            if (n->metas.items[i] != NULL) {
                stack[top++] = n->metas.items[i];
            }
        }
        for (size_t i = n->items.count; i-- > 0;) {
            if (n->items.items[i] != NULL) {
                stack[top++] = n->items.items[i];
            }
        }
        if (rtype && n->result_type != NULL) {
            stack[top++] = n->result_type;
        }
        if (n->c != NULL) {
            stack[top++] = n->c;
        }
        if (n->b != NULL) {
            stack[top++] = n->b;
        }
        if (n->a != NULL) {
            stack[top++] = n->a;
        }
    }
    free((void *)stack);
    return stopped;
}

bool
velo_ast_visit(const velo_ast_node_t *root, velo_ast_visit_fn fn, void *ctx)
{
    return velo_ast_visit_ex(root, 0, fn, ctx);
}

bool
velo_ast_visit_slots_ex(velo_ast_node_t **root, unsigned slots,
                        velo_ast_visit_slot_fn fn, void *ctx)
{
    const bool rtype = (slots & VELO_AST_VISIT_RESULT_TYPE) != 0;
    const bool metas = (slots & VELO_AST_VISIT_METAS) != 0;
    size_t cap = 64;
    size_t top = 0;
    velo_ast_node_t ***stack = (velo_ast_node_t ***)malloc(cap * sizeof *stack);
    if (stack == NULL) {
        ast_walk_out_of_memory();
    }
    bool stopped = false;
    if (root != NULL && *root != NULL) {
        stack[top++] = root;
    }
    while (top > 0) {
        velo_ast_node_t **slot = stack[--top];
        velo_ast_visit_t r = fn(slot, ctx);
        if (r == VELO_AST_VISIT_STOP) {
            stopped = true;
            break;
        }
        velo_ast_node_t *n = *slot;
        if (r == VELO_AST_VISIT_SKIP || n == NULL) {
            continue;
        }
        size_t room = 4 + n->items.count + (metas ? n->metas.count : 0);
        if (top + room > cap) {
            size_t ncap = cap * 2;
            while (top + room > ncap) {
                ncap *= 2;
            }
            velo_ast_node_t ***grown = (velo_ast_node_t ***)realloc(
                (void *)stack, ncap * sizeof *grown);
            if (grown == NULL) {
                ast_walk_out_of_memory();
            }
            stack = grown;
            cap = ncap;
        }
        for (size_t i = metas ? n->metas.count : 0; i-- > 0;) {
            if (n->metas.items[i] != NULL) {
                stack[top++] = &n->metas.items[i];
            }
        }
        for (size_t i = n->items.count; i-- > 0;) {
            if (n->items.items[i] != NULL) {
                stack[top++] = &n->items.items[i];
            }
        }
        if (rtype && n->result_type != NULL) {
            stack[top++] = &n->result_type;
        }
        if (n->c != NULL) {
            stack[top++] = &n->c;
        }
        if (n->b != NULL) {
            stack[top++] = &n->b;
        }
        if (n->a != NULL) {
            stack[top++] = &n->a;
        }
    }
    free((void *)stack);
    return stopped;
}

bool
velo_ast_visit_slots(velo_ast_node_t **root, velo_ast_visit_slot_fn fn,
                     void *ctx)
{
    return velo_ast_visit_slots_ex(root, 0, fn, ctx);
}

/* One pending node of a velo_ast_walk. */
typedef struct {
    const velo_ast_node_t *n;
    uintptr_t tag;
} ast_walk_item_t;

/* A growable list of pending nodes. */
typedef struct {
    ast_walk_item_t *v;
    size_t n;
    size_t cap;
} ast_walk_vec_t;

struct velo_ast_walk {
    ast_walk_vec_t stack; /* the worklist */
    ast_walk_vec_t kids;  /* what the current callback queued, in order */
    bool stop;
};

static void
ast_walk_vec_add(velo_ast_walk_t *w, ast_walk_vec_t *v,
                 const velo_ast_node_t *n, uintptr_t tag)
{
    if (v->n == v->cap) {
        size_t ncap = v->cap == 0 ? 64 : v->cap * 2;
        ast_walk_item_t *grown = realloc(v->v, ncap * sizeof *grown);
        if (grown == NULL) {
            ast_walk_out_of_memory();
        }
        v->v = grown;
        v->cap = ncap;
    }
    v->v[v->n++] = (ast_walk_item_t){n, tag};
}

void
velo_ast_walk_push(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag)
{
    if (n != NULL) {
        ast_walk_vec_add(w, &w->kids, n, tag);
    }
}

void
velo_ast_walk_push_children(velo_ast_walk_t *w, const velo_ast_node_t *n,
                            uintptr_t tag)
{
    velo_ast_walk_push(w, n->a, tag);
    velo_ast_walk_push(w, n->b, tag);
    velo_ast_walk_push(w, n->c, tag);
    for (size_t i = 0; i < n->items.count; i++) {
        velo_ast_walk_push(w, n->items.items[i], tag);
    }
}

void
velo_ast_walk_stop(velo_ast_walk_t *w)
{
    w->stop = true;
}

bool
velo_ast_walk(const velo_ast_node_t *root, uintptr_t tag, velo_ast_walk_fn fn,
              void *ctx)
{
    velo_ast_walk_t w = {0};
    if (root != NULL) {
        ast_walk_vec_add(&w, &w.stack, root, tag);
    }
    while (w.stack.n > 0 && !w.stop) {
        ast_walk_item_t it = w.stack.v[--w.stack.n];
        w.kids.n = 0;
        fn(&w, it.n, it.tag, ctx);
        /* Reversed onto the stack, so the first queued child pops first. */
        for (size_t i = w.kids.n; i-- > 0 && !w.stop;) {
            ast_walk_vec_add(&w, &w.stack, w.kids.v[i].n, w.kids.v[i].tag);
        }
    }
    free(w.stack.v);
    free(w.kids.v);
    return w.stop;
}

/* The walk behind velo_ast_depth_exceeds / velo_ast_nesting_exceeds: a
 * chain's spine links cost a level each when the spine is at most
 * @p charged nodes long and none when it is longer (SIZE_MAX: every link
 * costs one). */
static bool
ast_depth_exceeds(const velo_ast_node_t *root, size_t limit, size_t charged)
{
    typedef struct {
        const velo_ast_node_t *n;
        size_t depth;
        unsigned char spine; /* 0 off a spine, 1 a short one, 2 a long one */
    } item_t;
    size_t cap = 64;
    size_t top = 0;
    item_t *stack = malloc(cap * sizeof *stack);
    if (stack == NULL) {
        return true;
    }
    bool deep = false;
    if (root != NULL) {
        stack[top++] = (item_t){root, 1, 0};
    }
    while (top > 0 && !deep) {
        item_t it = stack[--top];
        if (it.depth > limit) {
            deep = true;
            break;
        }
        const velo_ast_node_t *n = it.n;
        size_t room = 3 + n->items.count;
        if (top + room > cap) {
            size_t ncap = cap * 2;
            while (top + room > ncap) {
                ncap *= 2;
            }
            item_t *grown = realloc(stack, ncap * sizeof *grown);
            if (grown == NULL) {
                deep = true;
                break;
            }
            stack = grown;
            cap = ncap;
        }
        const velo_ast_node_t *kids[3] = {n->a, n->b, n->c};
        for (size_t k = 0; k < 3; k++) {
            if (kids[k] == NULL) {
                continue;
            }
            if (k == 0 && velo_ast_is_chain(n)) {
                unsigned char sp = it.spine;
                if (sp == 0) {
                    sp = charged != SIZE_MAX &&
                                 velo_ast_spine_longer_than(n, charged)
                             ? 2
                             : 1;
                }
                stack[top++] =
                    (item_t){kids[k], it.depth + (sp == 2 ? 0 : 1), sp};
            } else {
                stack[top++] = (item_t){kids[k], it.depth + 1, 0};
            }
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (n->items.items[i] != NULL) {
                stack[top++] = (item_t){n->items.items[i], it.depth + 1, 0};
            }
        }
    }
    free(stack);
    return deep;
}

bool
velo_ast_depth_exceeds(const velo_ast_node_t *root, size_t limit)
{
    return ast_depth_exceeds(root, limit, SIZE_MAX);
}

bool
velo_ast_nesting_exceeds(const velo_ast_node_t *root, size_t limit,
                         size_t charged)
{
    return ast_depth_exceeds(root, limit, charged);
}

bool
velo_ast_chain_children(const velo_ast_node_t *top,
                        const velo_ast_node_t ***kids, size_t *nkids)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    *kids = NULL;
    *nkids = 0;
    if (!velo_ast_spine_collect(top, &spine, &ns)) {
        return false;
    }
    if (ns == 0) {
        return true;
    }
    size_t total = 1;
    for (size_t k = 0; k < ns; k++) {
        total += 2 + spine[k]->items.count;
    }
    const velo_ast_node_t **v =
        (const velo_ast_node_t **)malloc(total * sizeof *v);
    if (v == NULL) {
        free((void *)spine);
        return false;
    }
    size_t m = 0;
    v[m++] = spine[ns - 1]->a;
    for (size_t k = ns; k-- > 0;) {
        v[m++] = spine[k]->b;
        v[m++] = spine[k]->c;
        for (size_t i = 0; i < spine[k]->items.count; i++) {
            v[m++] = spine[k]->items.items[i];
        }
    }
    free((void *)spine);
    *kids = v;
    *nkids = m;
    return true;
}

bool
velo_ast_spine_longer_than(const velo_ast_node_t *n, size_t limit)
{
    size_t len = 0;
    while (n != NULL && n->kind == VELO_AST_BINARY && len <= limit) {
        len++;
        n = n->a;
    }
    return len > limit;
}

/* Free @p node and everything under it. A caller that has already freed the
 * `a` subtree (velo_ast_free's spine climb) has cleared `a` first. */
static void
free_node(velo_ast_node_t *node)
{
    velo_ast_free(node->a);
    velo_ast_free(node->b);
    velo_ast_free(node->c);
    /* FOR/WHILE only: the parallel result-binding's OWNED type
     * annotation — a/b/c are all already spoken for on a FOR node (var type,
     * iterable, body), so this rides its own slot and needs its own free,
     * exactly like a LET's `a` would if LET had one of those to spare. */
    velo_ast_free(node->result_type);
    for (size_t i = 0; i < node->items.count; i++) {
        /* A prog_owned child is a monomorphized clone: it sits here, in the
         * declarations, but the PROGRAM's pool owns it. Freeing it from its
         * parent too would free it twice. */
        if (node->items.items[i] != NULL && !node->items.items[i]->prog_owned) {
            velo_ast_free(node->items.items[i]);
        }
    }
    free((void *)node->items.items);
    for (size_t i = 0; i < node->metas.count; i++) {
        velo_ast_free(node->metas.items[i]);
    }
    free((void *)node->metas.items);
    free((void *)node->spelled_args.items); /* the array: the pool owns them */
    for (size_t i = 0; i < node->actions.count; i++) {
        velo_ast_free(node->actions.items[i]);
    }
    free((void *)node->actions.items);
    /* Freed after the children above, which borrow these sub-lexed sources —
     * and, the same way, the synthesized lexemes an expanded node borrows. */
    for (size_t i = 0; i < node->naux_tokens; i++) {
        velo_token_list_destroy(&node->aux_tokens[i]);
    }
    free(node->aux_tokens);
    velo_ast_free_expansions(node);
    free(node);
}

void
velo_ast_free(velo_ast_node_t *node)
{
    if (node == NULL) {
        return;
    }
    /* A flat operator chain is a BINARY node under a BINARY node ... as deep
     * as it is long, so its left spine is freed by walking down
     * it and back up: the descent REVERSES each `a` link to point at the
     * parent (the tree is being destroyed, so nothing else reads it), and
     * the climb frees each node after the child below it, exactly the order
     * the recursion freed in -- a child before the lexemes its parent owns. */
    velo_ast_node_t *up = NULL;
    while (node->kind == VELO_AST_BINARY && node->a != NULL &&
           node->a->kind == VELO_AST_BINARY) {
        velo_ast_node_t *down = node->a;
        node->a = up;
        up = node;
        node = down;
    }
    free_node(node);
    while (up != NULL) {
        node = up;
        up = node->a;
        node->a = NULL;
        free_node(node);
    }
}

void
velo_ast_free_expansions(velo_ast_node_t *program)
{
    if (program == NULL) {
        return;
    }
    /* The owned nodes first: each is a whole subtree, and one may borrow a
     * synthesized lexeme (an expansion inside an arm a later `@if` dropped). */
    for (size_t i = 0; i < program->owned.count; i++) {
        velo_ast_free(program->owned.items[i]);
    }
    /* A pointer-to-pointer array: cast explicitly (clang-tidy flags a
     * multilevel void*<->T** conversion), as parser.c and loader.c do for their
     * lists. */
    free((void *)program->owned.items);
    program->owned = (velo_ast_list_t){0};
    for (size_t i = 0; i < program->nowned_texts; i++) {
        free(program->owned_texts[i]);
    }
    free((void *)program->owned_texts);
    program->owned_texts = NULL;
    program->nowned_texts = 0;
    /* The `@sizeof` layout receipts: a flat array of borrowed decl pointers,
     * so only the array is owned. Reaped here with the other pools because the
     * merged program of a multi-file build is freed SHALLOWLY, and this is the
     * one hand-free path both that and velo_ast_free go through. */
    free(program->size_pins);
    program->size_pins = NULL;
    program->nsize_pins = 0;
    program->size_pins_cap = 0;
    /* The `@macro` expansion frames: individually
     * malloc'd, opaque to this file — freed by pointer alone, never
     * dereferenced. */
    for (size_t i = 0; i < program->nframe_pool; i++) {
        free((void *)program->frame_pool[i]);
    }
    free((void *)program->frame_pool);
    program->frame_pool = NULL;
    program->nframe_pool = 0;
    program->frame_pool_cap = 0;
}

/* Grow a pool geometrically, like every other list in the front end. @p cap is
 * updated on success; @p items is left untouched on failure. */
static bool
pool_reserve(void **items, size_t count, size_t *cap, size_t elem)
{
    if (count < *cap) {
        return true;
    }
    size_t newcap = *cap == 0 ? 4 : *cap * 2;
    void *grown = realloc(*items, newcap * elem);
    if (grown == NULL) {
        return false;
    }
    *items = grown;
    *cap = newcap;
    return true;
}

bool
velo_ast_own(velo_ast_node_t *program, velo_ast_node_t *node)
{
    if (node == NULL) {
        return true;
    }
    if (program == NULL) {
        return false;
    }
    void *items = (void *)program->owned.items;
    if (!pool_reserve(&items, program->owned.count, &program->owned.cap,
                      sizeof(velo_ast_node_t *))) {
        return false;
    }
    program->owned.items = (velo_ast_node_t **)items;
    program->owned.items[program->owned.count++] = node;
    return true;
}

bool
velo_ast_name_is_private(const char *text, uint32_t len)
{
    /* A leading underscore marks a top-level declaration module-private,
     * Python's `_name` convention enforced. The ONE definition of the marker.
     */
    return len > 0 && text != NULL && text[0] == '_';
}

const char *
velo_ast_decl_base_name(const velo_ast_node_t *decl, uint32_t *len)
{
    /* A clone's src_name is `<base>[<args>]` (typecheck_decl.c
     * make_struct_clone / make_clone): the base is what precedes the `[`. */
    if (decl->mono_clone && decl->src_name != NULL) {
        uint32_t n = 0;
        while (n < decl->src_name_len && decl->src_name[n] != '[') {
            n++;
        }
        *len = n;
        return decl->src_name;
    }
    *len = decl->text_len;
    return decl->text;
}

/* velo_ast_subtree_writes_name's query and its velo_ast_visit callback. */
typedef struct {
    const char *name;
    uint32_t len;
    bool (*allowed)(const velo_ast_node_t *write); /* NULL: none */
} writes_name_q_t;

static velo_ast_visit_t
writes_name_visit(const velo_ast_node_t *node, void *ctx)
{
    const writes_name_q_t *q = ctx;
    const char *name = q->name;
    uint32_t len = q->len;
    bool hit = false;
    switch (node->kind) {
    /* Every way the language BINDS or reassigns a name: a LET, a for /
     * comprehension loop var, an `except … as`, a `select` case capture (all in
     * node->text; text_len 0 => no capture), a match capture (a PATTERN node),
     * or an assignment to a bare IDENT (plain or augmented). This is the ONE
     * definition of that set — collect_locals (codegen.c) collects the same set
     * (in structured/collector form, plus its comprehension-binder / WITH
     * cases), and macro_collect_binders (typecheck.c, macro system S2) collects
     * it a THIRD time, gathered rather than queried, over a `@quote` template's
     * clone (docs/macros-design.md DEC-MACRO-5 — a binder a template
     * introduces is hygienically renamed, and a binding form this switch
     * knows about but that collector does not is a SILENT hygiene hole: a
     * template-bound name that is never renamed). A new binding form must be
     * taught to all THREE. (all three now match PAT_REFINE too.) */
    case VELO_AST_FOR:
        /* A multi-target `for k, v in d` binds its EXTRA targets (items)
         * exactly like the primary loop var. */
        for (size_t i = 0; i < node->items.count && !hit; i++) {
            const velo_ast_node_t *ex = node->items.items[i];
            hit = ex->text_len == len && memcmp(ex->text, name, len) == 0;
        }
        /* A `parallel for` binds its result name as well (no backend's
         * collect_locals needs it: the checker desugars the loop first). */
        if (!hit && node->is_parallel && node->result_name != NULL) {
            hit = node->result_name_len == len &&
                  memcmp(node->result_name, name, len) == 0;
        }
        if (hit) {
            break;
        }
        /* FALLTHROUGH to the primary-name test. */
        /* fall through */
    case VELO_AST_LET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
        hit = node->text_len == len && memcmp(node->text, name, len) == 0;
        break;
    case VELO_AST_ASSIGN:
        hit = node->a != NULL && node->a->kind == VELO_AST_IDENT &&
              node->a->text_len == len && memcmp(node->a->text, name, len) == 0;
        break;
    case VELO_AST_PATTERN:
        hit = (node->aux == VELO_AST_PAT_CAPTURE ||
               node->aux == VELO_AST_PAT_REFINE) &&
              node->text_len == len && memcmp(node->text, name, len) == 0;
        break;
    default:
        break;
    }
    if (hit && q->allowed != NULL && q->allowed(node)) {
        hit = false;
    }
    return hit ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

bool
velo_ast_subtree_writes_name(const velo_ast_node_t *node, const char *name,
                             uint32_t len)
{
    writes_name_q_t q = {name, len, NULL};
    return velo_ast_visit(node, writes_name_visit, &q);
}

bool
velo_ast_subtree_writes_name_unless(
    const velo_ast_node_t *node, const char *name, uint32_t len,
    bool (*allowed)(const velo_ast_node_t *write))
{
    writes_name_q_t q = {name, len, allowed};
    return velo_ast_visit(node, writes_name_visit, &q);
}

static velo_ast_visit_t
task_flags_visit(const velo_ast_node_t *n, void *ctx)
{
    /* `with Domain()` opens a nursery whose join is delivered on the task's
     * mailbox, and `spawn` starts a child: either way the task spawns
     * children and is messaging-tier. */
    if (n->kind == VELO_AST_SPAWN || n->kind == VELO_AST_WITH) {
        *(uint32_t *)ctx |=
            VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING;
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

uint32_t
velo_ast_task_flags_of(const velo_ast_node_t *body)
{
    uint32_t flags = 0;
    (void)velo_ast_visit(body, task_flags_visit, &flags);
    return flags;
}

bool
velo_ast_tls_call_is_bytes(const velo_ast_node_t *call, bool is_write)
{
    if (!is_write) {
        const struct velo_lang_type *rt = call->rtype;
        return rt != NULL && rt->kind == VELO_LT_ERRUNION && rt->elem != NULL &&
               rt->elem->kind == VELO_LT_BYTES;
    }
    if (call->items.count >= 2) {
        const struct velo_lang_type *dt = call->items.items[1]->rtype;
        return dt != NULL && dt->kind == VELO_LT_BYTES;
    }
    return false;
}

/* True if MATCH_CASE @p arm is an UNGUARDED wildcard/capture arm — it matches
 * UNCONDITIONALLY at the language level (no guard can fail it, no pattern can
 * fail to match), so its mere presence among a match's arms makes the whole
 * dispatch TOTAL regardless of which arm actually wins at runtime. Static:
 * only velo_ast_match_is_total reads it. */
static bool
ast_match_arm_is_catch_all(const velo_ast_node_t *arm)
{
    return arm != NULL && arm->b == NULL && arm->a != NULL &&
           (arm->a->aux == VELO_AST_PAT_WILDCARD ||
            arm->a->aux == VELO_AST_PAT_CAPTURE);
}

bool
velo_ast_match_is_total(const velo_ast_node_t *m)
{
    /* `m->flag` is the ENUM-TOTALITY bit (L4, typecheck_expr.c's
     * enum_match_is_total) — also set for an irrefutable tuple arm, and for
     * a sum subject with an unconditional arm per variant beside an
     * unguarded `case None:`:
     * stamped on every MATCH node during typecheck (unconditionally, even to
     * false for a non-enum subject), so it survives on the AST for a later
     * reader — codegen included — to ask "was this match already proven total a
     * different way". */
    if (m->flag) {
        return true;
    }
    for (size_t i = 0; i < m->items.count; i++) {
        if (ast_match_arm_is_catch_all(m->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* A statement `fault(msg)` under @p fault (see velo_ast_fault_rule_t). */
static bool
stmt_is_diverting_fault(const velo_ast_node_t *n, velo_ast_fault_rule_t fault)
{
    const velo_ast_node_t *call = n->a;
    if (fault == VELO_AST_FAULT_FALLS_THROUGH || call == NULL ||
        call->kind != VELO_AST_CALL || call->a == NULL ||
        call->a->kind != VELO_AST_IDENT) {
        return false;
    }
    if (call->aux == (int32_t)VELO_AST_CALL_BUILTIN_FAULT) {
        return true;
    }
    return fault == VELO_AST_FAULT_BY_NAME && call->a->text_len == 5 &&
           memcmp(call->a->text, "fault", 5) == 0;
}

bool
velo_ast_stmt_diverts(const velo_ast_node_t *n, velo_ast_fault_rule_t fault)
{
    if (n == NULL) {
        return false;
    }
    switch (n->kind) {
    case VELO_AST_RETURN:
    case VELO_AST_FAIL:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        return true;
    case VELO_AST_EXPR_STMT:
        return stmt_is_diverting_fault(n, fault);
    case VELO_AST_BLOCK:
        return velo_ast_block_diverts(n, fault);
    case VELO_AST_WITH:
    case VELO_AST_TRANSACTION:
        /* `with Domain([dur]) as d:` runs its body unconditionally, and a
         * transaction's runs to its commit at least once. A file `with`
         * never reaches here (parser.c desugars it to a plain BLOCK). */
        return velo_ast_block_diverts(n->b, fault);
    case VELO_AST_IF:
        return n->c != NULL && velo_ast_block_diverts(n->b, fault) &&
               velo_ast_stmt_diverts(n->c, fault);
    case VELO_AST_MATCH:
        return velo_ast_match_diverts(n, fault);
    default:
        return false;
    }
}

const velo_ast_node_t *
velo_ast_with_deadline(const velo_ast_node_t *with)
{
    if (with == NULL || with->a == NULL || with->a->kind == VELO_AST_NONE) {
        return NULL;
    }
    return with->a;
}

const velo_ast_node_t *
velo_ast_with_session(const velo_ast_node_t *with)
{
    for (size_t i = 0; with != NULL && i < with->items.count; i++) {
        const velo_ast_node_t *it = with->items.items[i];
        if (it != NULL && it->kind == VELO_AST_KWARG) {
            return it;
        }
    }
    return NULL;
}

bool
velo_ast_block_diverts(const velo_ast_node_t *blk, velo_ast_fault_rule_t fault)
{
    if (blk == NULL || blk->kind != VELO_AST_BLOCK) {
        return false;
    }
    for (size_t i = 0; i < blk->items.count; i++) {
        if (velo_ast_stmt_diverts(blk->items.items[i], fault)) {
            return true;
        }
    }
    return false;
}

bool
velo_ast_match_diverts(const velo_ast_node_t *m, velo_ast_fault_rule_t fault)
{
    for (size_t i = 0; i < m->items.count; i++) {
        const velo_ast_node_t *arm = m->items.items[i];
        if (arm == NULL || arm->kind != VELO_AST_MATCH_CASE) {
            return false;
        }
        if (!velo_ast_block_diverts(arm->c, fault)) {
            return false;
        }
    }
    return velo_ast_match_is_total(m);
}

bool
velo_ast_decl_is_generic(const velo_ast_node_t *decl)
{
    return decl != NULL && decl->c != NULL && decl->c->items.count > 0;
}

bool
velo_ast_is_ambient_error(const velo_ast_node_t *decl)
{
    return decl != NULL && decl->kind == VELO_AST_STRUCT_DECL &&
           decl->op == VELO_TOK_KW_ERROR && decl->derived && decl->prog_owned &&
           decl->items.count == 2 && decl->items.items[0]->a != NULL &&
           decl->items.items[0]->a->text_len == 3 &&
           memcmp(decl->items.items[0]->a->text, "str", 3) == 0;
}

/* The largest program whose import-scope answers a Debug build checks
 * against the scan of every item. */
#define IMPORT_SCOPE_CROSSCHECK_MAX 256

/* velo_ast_visible_from's import arm over @p n candidate items @p imps: every
 * item of the program, or the imports @p from_mod wrote of @p decl's module
 * (velo/lang/ast_imports.h). */
static bool
visible_through(const velo_ast_node_t *const *imps, size_t n, uint16_t from_mod,
                const velo_ast_node_t *decl)
{
    const char *name = decl->text;
    uint32_t len = decl->text_len;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *imp = imps[i];
        if (imp->kind != VELO_AST_IMPORT || imp->mod_id != from_mod ||
            imp->import_from != decl->mod_id) {
            continue;
        }
        if (imp->flag) {
            /* `import X` (dotted): X's names are NOT flat-visible
             * — they are reached only as `X.member`, a separate resolution path
             * (module_lookup + the ATTR module-member case). An empty `items`
             * here is a module qualifier, not a wildcard, so this import
             * contributes nothing to the flat visibility matrix. */
            continue;
        }
        if (imp->items.count == 0) {
            return true; /* `import *` — every name of that module */
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            /* An aliased item `from X import y as z` (nm->a = the alias IDENT)
             * binds the LOCAL name z, not the real name y — it makes the decl
             * reachable as z (velo_ast_reachable_as), NOT visible under its own
             * name. This question is about the REAL name, so an aliased item
             * does not answer it. nm->text stays the real name (which decl). */
            if (nm->a != NULL) {
                continue;
            }
            if (nm->text_len == len && memcmp(nm->text, name, len) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool
velo_ast_visible_from(const velo_ast_node_t *program, uint16_t from_mod,
                      const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->mono_clone) {
        /* A MONOMORPHIZED CLONE's name (`ident___int`) is the front end's: in
         * no module's source and no import list, so no import could have named
         * it.
         *
         * The NULL arm is a guard, not a case: every table this rule filters
         * holds declarations. It is kept because the rule is public and a
         * caller with nothing to ask about should get "visible" rather than a
         * crash — not because a NULL decl is known to reach it. */
        return true;
    }
    if (from_mod == decl->mod_id) {
        return true; /* a module always sees its own declarations */
    }
    /* A PRIVATE (`_name`) declaration is reachable ONLY from its own module
     * — no import brings it in, and `from X import *` silently SKIPS it
     * (the wildcard arm below never runs for it). Checked before the import
     * scan, so this is the ONE place privacy scopes the flat namespace. */
    if (velo_ast_name_is_private(decl->text, decl->text_len) &&
        !velo_ast_private_reaches(program, decl->mod_id, from_mod)) {
        return false;
    }
    if (program == NULL) {
        return false;
    }
    const velo_ast_node_t *const *imps = NULL;
    size_t nimps = 0;
    if (velo_ast_import_scope_pair(program, from_mod, decl->mod_id, &imps,
                                   &nimps)) {
        bool seen = visible_through(imps, nimps, from_mod, decl);
        /* DEBUG CROSS-CHECK on small programs: the index agrees with the
         * scan. */
        assert(program->items.count > IMPORT_SCOPE_CROSSCHECK_MAX ||
               seen == visible_through(
                           (const velo_ast_node_t *const *)program->items.items,
                           program->items.count, from_mod, decl));
        return seen;
    }
    return visible_through((const velo_ast_node_t *const *)program->items.items,
                           program->items.count, from_mod, decl);
}

/* velo_ast_reachable_as's alias arm over @p n candidate items @p imps, as
 * visible_through: `from X import <decl's real name> as <name>` written by
 * @p from_mod (through the loader's derived import only, when @p priv). */
static bool
aliased_through(const velo_ast_node_t *const *imps, size_t n, uint16_t from_mod,
                const velo_ast_node_t *decl, bool priv, const char *name,
                uint32_t len)
{
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *imp = imps[i];
        if (imp->kind != VELO_AST_IMPORT || imp->flag ||
            imp->mod_id != from_mod || imp->import_from != decl->mod_id ||
            (priv && !imp->derived)) {
            continue;
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            if (nm->a == NULL) {
                continue; /* unaliased — a real-name binding, handled above */
            }
            /* nm->text is the real name (which decl), nm->a->text the alias. */
            if (nm->text_len == decl->text_len &&
                memcmp(nm->text, decl->text, decl->text_len) == 0 &&
                nm->a->text_len == len && memcmp(nm->a->text, name, len) == 0) {
                return true;
            }
        }
    }
    return false;
}

static _Atomic size_t g_reachable_as_calls;

size_t
velo_ast_reachable_as_calls(void)
{
    return atomic_load_explicit(&g_reachable_as_calls, memory_order_relaxed);
}

bool
velo_ast_reachable_as(const velo_ast_node_t *program, uint16_t from_mod,
                      const velo_ast_node_t *decl, const char *name,
                      uint32_t len)
{
    atomic_fetch_add_explicit(&g_reachable_as_calls, 1, memory_order_relaxed);
    if (decl == NULL) {
        return false;
    }
    /* A DERIVED decl (@derive's synthesized tasks) is reachable from ANY
     * module under its real name: its minted spelling holds the reserved
     * `___` run, so no user can write it — the reservation IS the access
     * control — and it is semantically part of a type the caller already
     * sees. Without this, `str(enum)` on a name-derived FOREIGN enum could
     * not resolve under a `from X import` (no qualifier import to go dotted
     * through). One rule, one copy: the checker and both backends resolve
     * through here. */
    if (decl->derived && decl->text_len == len &&
        memcmp(decl->text, name, len) == 0) {
        return true;
    }
    /* Reachable under its REAL name — exactly the visibility question (own
     * module, `import *`, or an UNALIASED `from X import name`). A mono clone
     * is reachable only by its own minted name, which this arm covers. */
    if (decl->text_len == len && memcmp(decl->text, name, len) == 0) {
        return velo_ast_visible_from(program, from_mod, decl);
    }
    /* Reachable under an ALIAS: `from X import (decl's real name) as name`,
     * written by from_mod. Only a real (non-clone, cross-module) decl can be
     * aliased, and only through a named (non-wildcard, non-dotted) import. A
     * PRIVATE decl is reachable cross-module only through the loader's
     * synthetic prelude import (`derived`), which aliases the prelude's
     * dispatch helpers under spellings no user can write (velo/lang/prelude.h);
     * the loader rejects a written aliased private import, so refusing one
     * here is defence-in-depth. */
    if (program == NULL || decl->mono_clone || from_mod == decl->mod_id) {
        return false;
    }
    bool priv = velo_ast_name_is_private(decl->text, decl->text_len) &&
                !velo_ast_private_reaches(program, decl->mod_id, from_mod);
    if (priv && !velo_mangle_contains_sep(name, len)) {
        return false; /* only a reserved-run alias reaches a private decl */
    }
    const velo_ast_node_t *const *imps = NULL;
    size_t nimps = 0;
    if (velo_ast_import_scope_pair(program, from_mod, decl->mod_id, &imps,
                                   &nimps)) {
        bool aliased =
            aliased_through(imps, nimps, from_mod, decl, priv, name, len);
        /* DEBUG CROSS-CHECK on small programs, as in velo_ast_visible_from. */
        assert(program->items.count > IMPORT_SCOPE_CROSSCHECK_MAX ||
               aliased ==
                   aliased_through(
                       (const velo_ast_node_t *const *)program->items.items,
                       program->items.count, from_mod, decl, priv, name, len));
        return aliased;
    }
    return aliased_through((const velo_ast_node_t *const *)program->items.items,
                           program->items.count, from_mod, decl, priv, name,
                           len);
}

int64_t
velo_ast_enum_mask(const velo_ast_node_t *edecl)
{
    if (edecl == NULL || edecl->kind != VELO_AST_ENUM_DECL) {
        return 0;
    }
    int64_t mask = 0;
    for (size_t i = 0; i < edecl->items.count; i++) {
        mask |= edecl->items.items[i]->ival;
    }
    return mask;
}

const velo_ast_node_t *
velo_ast_enum_wide_member(const velo_ast_node_t *edecl)
{
    if (edecl == NULL || edecl->kind != VELO_AST_ENUM_DECL) {
        return NULL;
    }
    for (size_t i = 0; i < edecl->items.count; i++) {
        const velo_ast_node_t *m = edecl->items.items[i];
        if (m->ival < INT32_MIN || m->ival > INT32_MAX) {
            return m;
        }
    }
    return NULL;
}

void
velo_ast_import_qualifier(const velo_ast_node_t *imp, const char **text,
                          uint32_t *len)
{
    /* `import X` is reached as `X.member`; `import X as Y` as `Y.member`. The
     * qualifier a reader writes before the dot is the ALIAS when there is one
     * (`imp->a`, an IDENT), else the module name (`imp->text`). This is the ONE
     * copy of that rule — every dotted-member lookup (checker, VM, codegen)
     * matches the base against it, so an alias resolves everywhere or nowhere.
     * `imp->text` stays the REAL module name for the loader and the mangled
     * prefix; only the source-level qualifier moves. */
    if (imp->a != NULL) {
        *text = imp->a->text;
        *len = imp->a->text_len;
        return;
    }
    *text = imp->text;
    *len = imp->text_len;
}

const char *
velo_ast_own_text(velo_ast_node_t *program, const char *text, size_t len)
{
    if (program == NULL || text == NULL) {
        return NULL;
    }
    char *copy = malloc(len + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, text, len);
    copy[len] = '\0';
    void *items = (void *)program->owned_texts;
    if (!pool_reserve(&items, program->nowned_texts, &program->owned_texts_cap,
                      sizeof(char *))) {
        free(copy);
        return NULL;
    }
    program->owned_texts = (char **)items;
    program->owned_texts[program->nowned_texts++] = copy;
    return copy;
}

/* @ref velo_ast_struct_shown_name (ast.h). */
const char *
velo_ast_struct_shown_name(const velo_ast_node_t *sd, uint32_t *len)
{
    bool minted = sd->kind == VELO_AST_STRUCT_DECL && sd->src_name != NULL;
    *len = minted ? sd->src_name_len : sd->text_len;
    return minted ? sd->src_name : sd->text;
}

const char *
velo_ast_struct_note_name(const velo_ast_node_t *sd, uint32_t *len)
{
    const char *shown = velo_ast_struct_shown_name(sd, len);
    if (*len <= 8) {
        return shown;
    }
    return velo_ast_decl_base_name(sd, len);
}

bool
velo_ast_add_size_pin(velo_ast_node_t *program, const velo_ast_node_t *decl,
                      int64_t bytes)
{
    if (program == NULL || decl == NULL) {
        return false;
    }
    for (size_t i = 0; i < program->nsize_pins; i++) {
        if (program->size_pins[i].decl == decl) {
            return true; /* one receipt per type, however often it is asked */
        }
    }
    void *items = program->size_pins;
    if (!pool_reserve(&items, program->nsize_pins, &program->size_pins_cap,
                      sizeof(*program->size_pins))) {
        return false;
    }
    program->size_pins = items;
    program->size_pins[program->nsize_pins].decl = decl;
    program->size_pins[program->nsize_pins].bytes = bytes;
    program->nsize_pins++;
    return true;
}

bool
velo_ast_pool_macro_frame(velo_ast_node_t *program,
                          const struct velo_macro_expansion *frame)
{
    if (program == NULL || frame == NULL) {
        return false;
    }
    void *items = (void *)program->frame_pool;
    if (!pool_reserve(&items, program->nframe_pool, &program->frame_pool_cap,
                      sizeof(*program->frame_pool))) {
        return false;
    }
    program->frame_pool = (const struct velo_macro_expansion **)items;
    program->frame_pool[program->nframe_pool++] = frame;
    return true;
}

static velo_ast_visit_t
stamp_position_visit(velo_ast_node_t **slot, void *ctx)
{
    const uint32_t *pos = ctx;
    (*slot)->line = pos[0];
    (*slot)->col = pos[1];
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
stamp_expansion_visit(velo_ast_node_t **slot, void *ctx)
{
    velo_ast_node_t *node = *slot;
    node->expanded_from = (const struct velo_macro_expansion *)ctx;
    /* Captured BEFORE the template tier's caller (macro_expand) overwrites
     * line/col to the call site via velo_ast_stamp_position right after this
     * returns — see tmpl_line/tmpl_col's own doc on velo_ast_node_t. */
    node->tmpl_line = node->line;
    node->tmpl_col = node->col;
    return VELO_AST_VISIT_DESCEND;
}

void
velo_ast_stamp_position(velo_ast_node_t *node, uint32_t line, uint32_t col)
{
    uint32_t pos[2] = {line, col};
    (void)velo_ast_visit_slots(&node, stamp_position_visit, pos);
}

void
velo_ast_stamp_expansion(velo_ast_node_t *node,
                         const struct velo_macro_expansion *frame)
{
    (void)velo_ast_visit_slots(&node, stamp_expansion_visit, (void *)frame);
}

const char *
velo_ast_kind_name(velo_ast_kind_t kind)
{
    switch (kind) {
    case VELO_AST_PROGRAM:
        return "PROGRAM";
    case VELO_AST_TASK_DECL:
        return "TASK";
    case VELO_AST_STRUCT_DECL:
        return "STRUCT";
    case VELO_AST_SUM_DECL:
        return "SUM";
    case VELO_AST_REFINE_DECL:
        return "REFINE";
    case VELO_AST_INVARIANT:
        return "INVARIANT";
    case VELO_AST_PARAM:
        return "PARAM";
    case VELO_AST_FIELD:
        return "FIELD";
    case VELO_AST_TYPE:
        return "TYPE";
    case VELO_AST_BLOCK:
        return "BLOCK";
    case VELO_AST_LET:
        return "LET";
    case VELO_AST_ASSIGN:
        return "ASSIGN";
    case VELO_AST_RETURN:
        return "RETURN";
    case VELO_AST_YIELD:
        return "YIELD";
    case VELO_AST_ERRUNION_TYPE:
        return "ERRUNION_TYPE";
    case VELO_AST_FAIL:
        return "FAIL";
    case VELO_AST_TRYPROP:
        return "TRYPROP";
    case VELO_AST_DEFER:
        return "DEFER";
    case VELO_AST_FOR:
        return "FOR";
    case VELO_AST_IF:
        return "IF";
    case VELO_AST_WHILE:
        return "WHILE";
    case VELO_AST_PASS:
        return "PASS";
    case VELO_AST_META_IF:
        return "META_IF";
    case VELO_AST_META_FOR:
        return "META_FOR";
    case VELO_AST_SLEEP:
        return "SLEEP";
    case VELO_AST_WITH:
        return "WITH";
    case VELO_AST_SPAWN:
        return "SPAWN";
    case VELO_AST_SELECT:
        return "SELECT";
    case VELO_AST_CASE:
        return "CASE";
    case VELO_AST_TIMEOUT:
        return "TIMEOUT";
    case VELO_AST_READABLE:
        return "READABLE";
    case VELO_AST_RECV_ARM:
        return "RECV_ARM";
    case VELO_AST_CANCEL:
        return "CANCEL";
    case VELO_AST_DEL:
        return "DEL";
    case VELO_AST_TRANSACTION:
        return "TRANSACTION";
    case VELO_AST_EXPR_STMT:
        return "EXPR_STMT";
    case VELO_AST_IDENT:
        return "IDENT";
    case VELO_AST_INT:
        return "INT";
    case VELO_AST_FLOAT:
        return "FLOAT";
    case VELO_AST_STRING:
        return "STRING";
    case VELO_AST_CHAR:
        return "CHAR";
    case VELO_AST_BYTES:
        return "BYTES";
    case VELO_AST_FSTRING:
        return "FSTRING";
    case VELO_AST_DURATION:
        return "DURATION";
    case VELO_AST_BOOL:
        return "BOOL";
    case VELO_AST_NONE:
        return "NONE";
    case VELO_AST_BINARY:
        return "BINARY";
    case VELO_AST_UNARY:
        return "UNARY";
    case VELO_AST_AWAIT:
        return "AWAIT";
    case VELO_AST_CALL:
        return "CALL";
    case VELO_AST_LAMBDA:
        return "LAMBDA";
    case VELO_AST_CHAIN:
        return "CHAIN";
    case VELO_AST_CHAIN_REF:
        return "CHAIN_REF";
    case VELO_AST_OPTIONAL_TYPE:
        return "OPTIONAL_TYPE";
    case VELO_AST_FUNC_TYPE:
        return "FUNC_TYPE";
    case VELO_AST_ATTR:
        return "ATTR";
    case VELO_AST_INDEX:
        return "INDEX";
    case VELO_AST_SLICE:
        return "SLICE";
    case VELO_AST_LIST:
        return "LIST";
    case VELO_AST_TUPLE:
        return "TUPLE";
    case VELO_AST_DICT:
        return "DICT";
    case VELO_AST_SET:
        return "SET";
    case VELO_AST_KWARG:
        return "KWARG";
    case VELO_AST_IMPORT:
        return "IMPORT";
    case VELO_AST_CONST_DECL:
        return "CONST_DECL";
    case VELO_AST_ENUM_DECL:
        return "ENUM_DECL";
    case VELO_AST_PROTOCOL_DECL:
        return "PROTOCOL_DECL";
    case VELO_AST_MATCH_CASE:
        return "MATCH_CASE";
    case VELO_AST_COND:
        return "COND";
    case VELO_AST_RAISE:
        return "RAISE";
    case VELO_AST_META:
        return "META";
    case VELO_AST_META_QUOTE:
        return "META_QUOTE";
    case VELO_AST_MATCH:
        return "MATCH";
    case VELO_AST_PATTERN:
        return "PATTERN";
    case VELO_AST_BREAK:
        return "BREAK";
    case VELO_AST_CONTINUE:
        return "CONTINUE";
    case VELO_AST_COMPREHENSION:
        return "COMPREHENSION";
    }
    /* No `default:` above, on purpose: a future @ref velo_ast_kind_t added
     * without a matching `case` here now fails the BUILD under -Wswitch
     * instead of degrading to "?" at RUNTIME, which is how 18 kinds went
     * silently unnamed before this function existed as its own entity
     * (ast.h's own doc on this function). */
    return "?";
}

static void
ast_dump_rec(velo_ast_walk_t *w, const velo_ast_node_t *node, uintptr_t tag,
             void *ctx)
{
    FILE *out = ctx;
    uintptr_t depth = tag;
    for (uintptr_t i = 0; i < depth; i++) {
        fputs("  ", out);
    }
    fputs(velo_ast_kind_name(node->kind), out);
    if (node->kind == VELO_AST_TASK_DECL && node->flag) {
        fputs(" async", out);
    }
    if (node->kind == VELO_AST_BOOL) {
        fputs(node->flag ? " True" : " False", out);
    }
    if (node->op != 0) {
        fprintf(out, " op=%s", velo_token_kind_name(node->op));
    }
    if (node->text != NULL) {
        fprintf(out, " '%.*s'", (int)node->text_len, node->text);
    }
    if (node->label != NULL) {
        fprintf(out, " as '%.*s'", (int)node->label_len, node->label);
    }
    fputc('\n', out);
    velo_ast_walk_push_children(w, node, depth + 1);
}

void
velo_ast_dump(const velo_ast_node_t *node, FILE *out)
{
    (void)velo_ast_walk(node, 0, ast_dump_rec, out);
}

void
velo_ast_pin_builtin_callee(velo_ast_node_t *callee)
{
    if (callee != NULL && callee->kind == VELO_AST_IDENT) {
        assert(velo_lang_is_builtin_name(callee->text, callee->text_len));
        callee->flag = true;
    }
}

bool
velo_ast_callee_is_pinned_builtin(const velo_ast_node_t *callee)
{
    return callee != NULL && callee->kind == VELO_AST_IDENT && callee->flag;
}

const velo_ast_node_t *
velo_ast_tail_loop(const velo_ast_node_t *task)
{
    const velo_ast_node_t *b = task != NULL ? task->b : NULL;
    if (b == NULL || b->items.count == 0) {
        return NULL;
    }
    /* The loop, after the locals it keeps parameters in. */
    for (size_t i = 0; i + 1 < b->items.count; i++) {
        if (((const velo_ast_node_t *)b->items.items[i])->kind !=
            VELO_AST_LET) {
            return NULL;
        }
    }
    const velo_ast_node_t *w = b->items.items[b->items.count - 1];
    return w->kind == VELO_AST_WHILE && w->tail_loop ? w : NULL;
}

const velo_ast_node_t *
velo_ast_body_worker(const velo_ast_node_t *task)
{
    const velo_ast_node_t *b = task != NULL ? task->b : NULL;
    if (b == NULL || b->items.count != 1) {
        return NULL;
    }
    const velo_ast_node_t *ret = b->items.items[0];
    const velo_ast_node_t *call = ret->kind == VELO_AST_RETURN ? ret->a : NULL;
    const velo_ast_node_t *w = call != NULL && call->kind == VELO_AST_CALL
                                   ? call->resolved_decl
                                   : NULL;
    return w != NULL && w->kind == VELO_AST_TASK_DECL && w->body_of == task
               ? w
               : NULL;
}

const velo_ast_node_t *
velo_ast_running_body(const velo_ast_node_t *task)
{
    for (const velo_ast_node_t *w = velo_ast_body_worker(task); w != NULL;
         w = velo_ast_body_worker(w)) {
        task = w;
    }
    return task;
}

const velo_ast_node_t *
velo_ast_source_task(const velo_ast_node_t *decl)
{
    while (decl != NULL && decl->body_of != NULL) {
        decl = decl->body_of;
    }
    return decl;
}

bool
velo_ast_is_tail_call_site(const velo_ast_node_t *loop,
                           const velo_ast_node_t *n)
{
    return loop != NULL && n->kind == VELO_AST_CONTINUE && n->text != NULL &&
           n->text_len == loop->label_len &&
           memcmp(n->text, loop->label, n->text_len) == 0;
}

bool
velo_ast_call_is_field_value(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee =
        call != NULL && call->kind == VELO_AST_CALL ? call->a : NULL;
    return callee != NULL && callee->kind == VELO_AST_ATTR &&
           callee->aux >= 0 && callee->rtype != NULL &&
           callee->rtype->kind == VELO_LT_FUNC;
}

/* Does @p *t (@p *n bytes) start with @p s? Then steps past it. */
static bool
text_eat(const char **t, size_t *n, const char *s)
{
    size_t k = strlen(s);
    if (*n < k || memcmp(*t, s, k) != 0) {
        return false;
    }
    *t += k;
    *n -= k;
    return true;
}

bool
velo_prelude_callee_is(const velo_ast_node_t *callee, const char *name)
{
    if (callee == NULL || callee->kind != VELO_AST_IDENT) {
        return false;
    }
    const char *t = callee->text;
    size_t n = callee->text_len;
    if (!text_eat(&t, &n, VELO_PRELUDE_MODULE)) {
        return false;
    }
    if (text_eat(&t, &n, VELO_MANGLE_JOINT_INTERNAL)) {
        return text_eat(&t, &n, name) && n == 0; /* the alias */
    }
    /* A clone: `prelude<module joint>_<name><generic joint><args>`. */
    return text_eat(&t, &n, VELO_MANGLE_JOINT_MODULE) &&
           text_eat(&t, &n, "_") && text_eat(&t, &n, name) &&
           text_eat(&t, &n, VELO_MANGLE_JOINT_GENERIC) && n > 0;
}

bool
velo_prelude_declares(const velo_ast_node_t *program,
                      const velo_ast_node_t *decl)
{
    if (program == NULL || decl == NULL || program->mod_paths == NULL ||
        (size_t)decl->mod_id >= program->nmod_paths) {
        return false;
    }
    const char *path = program->mod_paths[decl->mod_id];
    return path != NULL && strcmp(path, VELO_PRELUDE_PATH) == 0;
}

bool
velo_prelude_call_is_flatten(const velo_ast_node_t *node)
{
    return node != NULL && node->kind == VELO_AST_CALL &&
           node->items.count == 1 && velo_prelude_callee_is(node->a, "flatten");
}

/* Same spelling and kind, compared on the node alone. */
static bool
node_same_text(const velo_ast_node_t *x, const velo_ast_node_t *y)
{
    return x->kind == y->kind && x->text_len == y->text_len &&
           (x->text_len == 0 || memcmp(x->text, y->text, x->text_len) == 0);
}

/* @p x and @p y spell the same place: a name, then fields (`a.b`) and
 * subscripts by a name or a literal (`xs[i]`, `d["k"]`). */
static bool
place_same(const velo_ast_node_t *x, const velo_ast_node_t *y)
{
    while (x != NULL && y != NULL && node_same_text(x, y)) {
        if (x->kind == VELO_AST_IDENT) {
            return true;
        }
        if (x->kind == VELO_AST_INDEX) {
            const velo_ast_node_t *i = x->b;
            const velo_ast_node_t *j = y->b;
            if (i == NULL || j == NULL || x->items.count != 0 ||
                y->items.count != 0 || !node_same_text(i, j) ||
                (i->kind != VELO_AST_IDENT && i->kind != VELO_AST_INT &&
                 i->kind != VELO_AST_STRING)) {
                return false;
            }
        } else if (x->kind != VELO_AST_ATTR) {
            return false;
        }
        x = x->a;
        y = y->a;
    }
    return false;
}

velo_ast_node_t *
velo_ast_assign_to_discard(velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_ASSIGN || n->op != VELO_TOK_ASSIGN ||
        n->a == NULL || n->a->kind != VELO_AST_IDENT || n->a->text_len != 1 ||
        n->a->text[0] != '_') {
        return n;
    }
    velo_ast_free(n->a);
    n->kind = VELO_AST_EXPR_STMT;
    n->op = 0;
    n->a = n->b;
    n->b = NULL;
    n->flag = true;
    return n;
}

void
velo_ast_stamp_str_append(velo_ast_node_t *assign)
{
    const velo_ast_node_t *target = assign->a;
    if (assign->op != VELO_TOK_ASSIGN || target == NULL) {
        return;
    }
    const velo_ast_node_t *leaf = assign->b;
    while (leaf != NULL && leaf->kind == VELO_AST_BINARY &&
           leaf->op == VELO_TOK_PLUS) {
        leaf = leaf->a;
    }
    if (leaf == NULL || !place_same(leaf, target)) {
        return;
    }
    for (velo_ast_node_t *n = assign->b; n != leaf; n = n->a) {
        n->str_append = true;
    }
}

bool
velo_ast_call_kind_is_served_op(int32_t call_kind)
{
    switch (call_kind) {
    case VELO_AST_CALL_BUILTIN_SERVED_GET:
    case VELO_AST_CALL_BUILTIN_SERVED_GET_OR:
    case VELO_AST_CALL_BUILTIN_SERVED_HAS:
    case VELO_AST_CALL_BUILTIN_SERVED_LEN:
    case VELO_AST_CALL_BUILTIN_SERVED_SET:
    case VELO_AST_CALL_BUILTIN_SERVED_DEL:
    case VELO_AST_CALL_BUILTIN_SERVED_UPDATE:
        return true;
    default:
        return false;
    }
}

bool
velo_ast_call_kind_applies(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call != NULL ? call->a : NULL;
    return callee != NULL &&
           (callee->kind == VELO_AST_IDENT || callee->kind == VELO_AST_TYPE ||
            (callee->kind == VELO_AST_ATTR &&
             callee->aux == VELO_AST_ATTR_MODULE_MEMBER));
}

/* Read by the TXN-PURE walk (typecheck_defer.c), the escape analysis's
 * copying calls (escape.c) and the C backend's call_is_shared. */
bool
velo_ast_call_kind_is_shared_op(int32_t call_kind)
{
    switch (call_kind) {
    case VELO_AST_CALL_BUILTIN_SHARED_GET:
    case VELO_AST_CALL_BUILTIN_SHARED_ADD:
    case VELO_AST_CALL_BUILTIN_SHARED_REMOVE:
    case VELO_AST_CALL_BUILTIN_SHARED_LEN:
    case VELO_AST_CALL_BUILTIN_SHARED_BULK:
    case VELO_AST_CALL_BUILTIN_SHARED_COPY:
    case VELO_AST_CALL_BUILTIN_SHARED_SETDEFAULT:
    case VELO_AST_CALL_BUILTIN_SHARED_APPEND:
    case VELO_AST_CALL_BUILTIN_SHARED_POP:
        return true;
    default:
        return false;
    }
}
