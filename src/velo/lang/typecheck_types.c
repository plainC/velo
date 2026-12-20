/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_types.c
 * @brief The checker's type algebra.
 *
 * Split out of typecheck.c (mechanical move, no logic changes): interning a
 * type or signature into the checker's pools, the type constructors
 * (list/dict/set/chan/array/tensor/tuple/future/struct/type-variable), the
 * tensor shape helpers, generic type-parameter validation, a type's
 * spelling in a diagnostic (tn), the diagnostic emitters themselves
 * (tc_fail/tc_note), INVARIANT type equality and the one-directional
 * assignability rule, every declaration-table lookup (struct/const/enum/
 * module/protocol/sum/refinement, plain and module-qualified), the minted
 * constructor-task lexemes, hashability and the set/channel element rules,
 * protocol satisfaction, and the type join the literal folds use. See
 * typecheck.c's own top-of-file doc for the two-pass checker this file is a
 * satellite of.
 *
 * Split by concern: this file keeps interning, the type constructors, the
 * tensor shape helpers and generic type-parameter validation;
 * typecheck_types_diag.c the diagnostics, equality and assignability;
 * typecheck_types_lookup.c the declaration lookups; typecheck_types_proto.c
 * hashability, protocol satisfaction and the join. What they call across is
 * declared in typecheck_types_internal.h and typecheck_internal.h.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"   /* velo_ast_fold_int (const_int_index) */
#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h" /* the public dtype helpers */
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_types_internal.h"

type_t
scalar(ty_kind_t k)
{
    return (type_t){.kind = k};
}

/* Copy @p t into the pool and return a stable pointer (for a nested element /
 * key type). NULL on OOM — a NULL element degrades to "untyped", not a crash.
 */
const type_t *
intern(tc_t *tc, type_t t)
{
    type_t *slot = malloc(sizeof(type_t));
    if (slot == NULL) {
        return NULL;
    }
    *slot = t;
    if (tc->ntypes == tc->type_cap) {
        size_t newcap = tc->type_cap == 0 ? 16 : tc->type_cap * 2;
        /* Cast both directions of the realloc explicitly — clang-tidy flags a
         * multilevel void*<->type_t** conversion (bugprone-*). */
        type_t **grown = (type_t **)realloc((void *)tc->type_pool,
                                            newcap * sizeof(type_t *));
        if (grown == NULL) {
            free(slot);
            return NULL;
        }
        tc->type_pool = grown;
        tc->type_cap = newcap;
    }
    tc->type_pool[tc->ntypes++] = slot;
    return slot;
}

/* Copy *@p s into the signature pool and return a stable pointer (for a
 * TY_FUNC type derived from an annotation or a lambda). NULL on OOM -> the
 * function type degrades to opaque, not a crash.
 *
 * BY POINTER, not by value: tc_sig_t is over 2.5 KiB
 * (params[TC_MAX_PARAMS] of type_t, plus ret/extern_c_ret), and a by-value
 * parameter puts a full copy of it in the CALLER's outgoing-argument space
 * -- MEASURED as the single largest contributor to two callers'
 * (ty_from_annotation_func_type, check_lambda_impl) frames, well past this
 * function's own (already pooled) tc_sig_t local. Both callers already have a
 * live tc_sig_t to point at (tc_sig_push's result), so this costs them
 * nothing. */
const tc_sig_t *
intern_sig(tc_t *tc, const tc_sig_t *s)
{
    tc_sig_t *slot = malloc(sizeof(tc_sig_t));
    if (slot == NULL) {
        return NULL;
    }
    *slot = *s;
    if (tc->nsig_pool == tc->sig_pool_cap) {
        size_t newcap = tc->sig_pool_cap == 0 ? 8 : tc->sig_pool_cap * 2;
        tc_sig_t **grown = (tc_sig_t **)realloc((void *)tc->sig_pool,
                                                newcap * sizeof(tc_sig_t *));
        if (grown == NULL) {
            free(slot);
            return NULL;
        }
        tc->sig_pool = grown;
        tc->sig_pool_cap = newcap;
    }
    tc->sig_pool[tc->nsig_pool++] = slot;
    return slot;
}

type_t
list_of(const type_t *elem)
{
    return (type_t){.kind = TY_LIST, .elem = elem};
}

type_t
dict_of(const type_t *key, const type_t *val)
{
    return (type_t){.kind = TY_DICT, .elem = val, .key = key};
}

type_t
set_of(const type_t *elem)
{
    return (type_t){.kind = TY_SET, .elem = elem};
}

type_t
chan_of(const type_t *elem)
{
    return (type_t){.kind = TY_CHAN, .elem = elem};
}

/* `Chan[Req, Resp]` — a REQUEST channel: the request element
 * rides `elem` exactly as a `Chan[T]`'s does (so every element reader is
 * unchanged), and the REPLY type rides `key`, which a plain channel leaves
 * NULL. The public descriptor keeps the encoding (project_type copies `key`),
 * and velo_lang_chan_type_is_request (velo/lang/chan.h) is the one reader on
 * the backends' side. */
type_t
chan_req_of(const type_t *elem, const type_t *reply)
{
    return (type_t){.kind = TY_CHAN, .elem = elem, .key = reply};
}

/* True if @p t is a request channel (`Chan[Req, Resp]`) — the checker's twin
 * of velo_lang_chan_type_is_request. */
bool
chan_is_request(type_t t)
{
    return t.kind == TY_CHAN && t.key != NULL;
}

/* Two channel types' REQUEST-NESS agrees. An UNANNOTATED channel (the bare
 * `Chan()` constructor — no element yet) is the wildcard on both axes, the
 * NULL-element convention; once both sides carry an element, a `Chan[T]` and
 * a `Chan[T, R]` are different types (one expects every call to be answered)
 * — the NULL-key-as-wildcard reading would let a request channel alias a
 * plain one, and a plain `recv` would then read a call cell as a payload. */
bool
chan_request_shape_agrees(const type_t *a, const type_t *b)
{
    if (a->elem == NULL || b->elem == NULL) {
        return true;
    }
    return (a->key == NULL) == (b->key == NULL);
}

/* The rank-1 spellings: `Array[d]` (a DYNAMIC extent) or `Array[d, n]`.
 * A thin wrapper over tensor_of, so the two spellings cannot produce
 * descriptors that differ in anything but the extent. */
type_t
array_of(velo_dtype_t d, int64_t alen)
{
    type_t t = {.kind = TY_ARRAY, .dtype = d, .ndim = 1};
    t.dims[0] = alen;
    return t;
}

/* `Tensor[d, [dims…]]` of rank @p ndim, and — at ndim 1 — every
 * `Array[…]` too. THE ONE CONSTRUCTOR for the whole family, so the
 * identity-bearing fields are never set apart from each other.
 *
 * @p ndim must be 1..VELO_TENSOR_MAX_RANK; the callers that parse a surface
 * shape check that first and report against the program text. */
type_t
tensor_of(velo_dtype_t d, const int64_t *dims, uint8_t ndim)
{
    type_t t = {.kind = TY_ARRAY, .dtype = d, .ndim = ndim};
    for (uint8_t i = 0; i < ndim && i < VELO_TENSOR_MAX_RANK; i++) {
        t.dims[i] = dims[i];
    }
    return t;
}

/* Total elements of a fully-static array/tensor type, or 0 when any extent is
 * dynamic (only a rank-1 `Array[T]`) — the ONE place the checker turns a shape
 * into a count, shared by the reshape agreement check and the constructor. */
int64_t
tensor_static_elems(type_t t)
{
    if (t.kind != TY_ARRAY || t.ndim == 0) {
        return 0;
    }
    for (uint8_t i = 0; i < t.ndim; i++) {
        if (t.dims[i] < 0) { /* not statically known */
            return 0;
        }
    }
    int64_t n = velo_tensor_elems(t.dims, t.ndim);
    return n > 0 ? n : 0;
}

/* How many of @p t's axes are DYNAMIC — extents the type declined to fix, whose
 * values arrive at the constructor and ride the descriptor.
 *
 * THE ONE COUNT, and it is a named predicate because FOUR sites read it and
 * they key on two different questions about the same fact: the CONSTRUCTOR's
 * arity rule (one run-time extent per dynamic axis, in axis order — the rule
 * `Array[F32](n)` has always had, now stated per axis), the elementwise
 * agreement (a dynamic axis defers to run time), reshape's count agreement,
 * and the total-element bound (a shape with a dynamic axis has no total yet).
 * Two inline copies of "does this shape have a run-time extent" on two
 * different axes is exactly the defect class this project names; the count is
 * the stronger form of the question, and `> 0` answers the weaker one.
 *
 * A DIMENSION VARIABLE IS NOT DYNAMIC. It is <= -2 and stands for a
 * const-generic value parameter monomorphization substitutes away — a
 * compile-time fact that has not landed yet, not a run-time one. The test is
 * therefore `== VELO_LT_ARRAY_DYNAMIC` and not `< 0`: reading it loosely would
 * make a generic signature's shape look constructible from run-time extents,
 * which resolve_value_gargs exists to refuse. */
uint8_t
tensor_dynamic_axes(const type_t *t)
{
    uint8_t n = 0;
    if (t == NULL || t->kind != TY_ARRAY) {
        return 0;
    }
    for (uint8_t i = 0; i < t->ndim && i < VELO_TENSOR_MAX_RANK; i++) {
        if (t->dims[i] == VELO_LT_ARRAY_DYNAMIC) {
            n++;
        }
    }
    return n;
}

/* ONE AXIS of the elementwise shape rule: the extent `a <op> b` has there, or
 * false when the pair has none (the meet, widened by
 * DEC-T-BCAST singleton-axis broadcast).
 *
 * THE RULE IS TWO RULES STACKED, and keeping them in one function is what
 * keeps them from drifting apart:
 *
 * 1. **The MEET**: a fixed extent beats a dynamic one. The obvious
 *    answer — hand back the left operand's extent — silently DISCARDS what the
 *    other side knew, so `dyn + fixed` would produce a dynamic result and the
 *    next `t[i, 4]` would lose its compile-time bound for no reason but operand
 *    order. Meeting keeps every compile-time fact either side carried, and is
 *    commutative, so `a + b` and `b + a` type the same.
 *
 * 2. **The STRETCH**: an extent of exactly 1 stretches to the other
 *    side's. Only 1 (the rank alignment is tensor_bcast_types', below).
 *
 * THE INTERESTING CELL IS `_` AGAINST A LITERAL 1, and it is the one place the
 * two rules disagree about which side wins. A plain meet would take the
 * literal, because a run-time extent that was not 1 would be a FAULT. Here the
 * 1 stretches, so the run-time extent is the answer and the result is DYNAMIC —
 * taking the literal there would claim a compile-time length of 1 for a result
 * that is `n` long. `_` against a literal k > 1 still takes k: either they
 * agree or the `_` is 1 and stretches, and both land on k.
 *
 * A DIMENSION VARIABLE (T4b, `<= VELO_LT_DIM_VAR_BASE`) is a STATIC extent for
 * this rule, exactly as it was for the equality it replaces: `K` against `K`
 * passes, `K` against a literal 1 stretches to `K`, and `K` against a literal
 * 5 is the compile error it has always been.
 *
 * @return false only when both extents are statically known, neither is 1, and
 *         they differ — the compile error. Everything else has an answer, and
 *         a disagreement the compiler cannot see is a run-time fault at the op
 *         (DEC-4-FAULT-SEAM). */
bool
tensor_bcast_axis(int64_t la, int64_t ra, int64_t *out)
{
    if (la == ra) {
        *out = la;
        return true;
    }
    if (la == VELO_LT_ARRAY_DYNAMIC) {
        *out = ra == 1 ? VELO_LT_ARRAY_DYNAMIC : ra;
        return true;
    }
    if (ra == VELO_LT_ARRAY_DYNAMIC) {
        *out = la == 1 ? VELO_LT_ARRAY_DYNAMIC : la;
        return true;
    }
    if (la == 1) {
        *out = ra;
        return true;
    }
    if (ra == 1) {
        *out = la;
        return true;
    }
    return false;
}

/* THE BROADCAST OF TWO TENSOR TYPES, numpy's rule (DEC-TC-5): the shapes
 * align at their LAST axes, an axis the lower-rank side lacks is an extent of
 * 1, and each aligned pair is tensor_bcast_axis's. The ONE copy of the rule in
 * types; the extents twin is tensorkern.h's velo_tensor_bcast_shape. On
 * success @p out is @p l with the result's rank and extents; on a
 * disagreement @p axis is the RESULT's axis the two disagree on. Which rank
 * pairs a program may use is the caller's gate, not this rule. */
bool
tensor_bcast_types(type_t l, type_t r, type_t *out, uint8_t *axis)
{
    uint8_t n = l.ndim > r.ndim ? l.ndim : r.ndim;
    *out = l.ndim >= r.ndim ? l : r;
    out->dtype = l.dtype;
    for (uint8_t k = 0; k < n && k < VELO_TENSOR_MAX_RANK; k++) {
        uint8_t i = (uint8_t)(n - 1 - k);
        int64_t x = k < l.ndim ? l.dims[l.ndim - 1 - k] : 1;
        int64_t y = k < r.ndim ? r.dims[r.ndim - 1 - k] : 1;
        if (!tensor_bcast_axis(x, y, &out->dims[i])) {
            *axis = i;
            return false;
        }
    }
    out->ndim = n;
    return true;
}

/* Does @p t's shape hold a SYMBOLIC extent — a dimension variable?
 * The checker's twin of velo_lang_type_has_dim_var on the public
 * descriptor, and like it NOT recursive: array_fence refuses an array inside
 * any container, so a shape is only ever the whole type. */
bool
type_has_dim_var(const type_t *t)
{
    if (t == NULL || t->kind != TY_ARRAY) {
        return false;
    }
    for (uint8_t i = 0; i < t->ndim && i < VELO_TENSOR_MAX_RANK; i++) {
        if (VELO_LT_DIM_IS_VAR(t->dims[i])) {
            return true;
        }
    }
    return false;
}

/* The SOURCE NAME of the dimension variable extent @p d names, given the `[…]`
 * list @p dimvars it indexes — `"K"` for the extent standing in for `K: int`.
 * NULL (with *len 0) when the pair does not resolve, which no accepted program
 * can produce: the extent is minted from a position in this very list.
 *
 * ONE lookup, read by tn() and by every T4b diagnostic, so a dimension variable
 * is never named two ways. */
const char *
dim_var_name(const velo_ast_node_t *dimvars, int64_t d, uint32_t *len)
{
    *len = 0;
    if (dimvars == NULL || !VELO_LT_DIM_IS_VAR(d)) {
        return NULL;
    }
    int i = VELO_LT_DIM_VAR_INDEX(d);
    if (i < 0 || (size_t)i >= dimvars->items.count) {
        return NULL;
    }
    const velo_ast_node_t *p = dimvars->items.items[i];
    *len = p->text_len;
    return p->text;
}

/* Do @p a and @p b describe the same storage — same format, same rank, same
 * extents?
 *
 * THE ONE SHAPE COMPARISON on the checker's side, and it is a named predicate
 * because THREE callers read it: type_invariant_eq (nominal identity),
 * type_same (structural identity) and tensor_widens_to (which reaches
 * assignable's array arm). Two of those three already held an inline copy of
 * the T3 rule, which is precisely the two-inline-copies-on-two-axes shape this
 * project treats as a defect class — a rank added to one copy and not the
 * other would call `Tensor[F32, [2, 4]]` and `Tensor[F32, [4, 2]]` the same
 * type on one path and not the other. `velo_lang_type_eq`'s array arm is its
 * twin on the public descriptor.
 *
 * IDENTITY STAYS STRICT UNDER DEC-49-WIDEN, and that is the whole reason the
 * widening got a SECOND function rather than a relaxation of this one. A
 * widening is a question about ASSIGNMENT — may this value flow into that slot
 * — and identity is a question about TYPES. Loosening this would make
 * `Array[F32, 8]` and `Array[F32]` the same type in a list element, in a
 * fixpoint's "did the inferred return change", and in `velo_lang_type_eq`'s
 * twin, none of which asked. */
bool
tensor_same(const type_t *a, const type_t *b)
{
    /* Device joins identity here for the same reason velo_lang_type_eq's
     * twin compares it while host is still the only value: this is the
     * copy assignable() and the inference fixpoint actually read, and a
     * blind spot left in it would be silently inherited the day a second
     * device exists — a cross-device tensor must never be an assignment
     * (docs/tensor-design.md, T6-1). */
    if (a->dtype != b->dtype || a->ndim != b->ndim || a->device != b->device) {
        return false;
    }
    for (uint8_t i = 0; i < a->ndim; i++) {
        if (a->dims[i] != b->dims[i]) {
            return false;
        }
    }
    return true;
}

/* May a value shaped @p from flow into a slot shaped @p to — ONE-DIRECTIONAL
 * FIXED -> DYNAMIC WIDENING (ruled 2026-08-29)?
 *
 * `Array[F32, 8]` assigns into `Array[F32]`; the reverse does not, and the
 * dtype must match exactly. THE REFINEMENT ARGUMENT, VERBATIM: a
 * fixed-length block genuinely IS a rank-1 block of run-time length — every
 * `Array[F32, 8]` satisfies everything `Array[F32]` promises — so the subset
 * flows OUT freely and nothing is lost but a compile-time fact. The way IN is
 * what must be refused, because it needs a check that DOES NOT EXIST: there is
 * no `Array.of(n)` for shapes, no narrowing pattern, and no run-time site at
 * which a length could be tested and a type earned. Refusing the reverse is
 * therefore not conservatism, it is the absence of a mechanism.
 *
 * THE PRICE, STATED: an index into a widened value loses its STATIC bound.
 * `f[10]` on an `Array[I32, 4]` is a compile error; `d[10]` on the same block
 * seen as `Array[I32]` is the run-time fault every dynamic array already gets
 * (tensor_static_index_ok skips a negative extent by construction, which is
 * why the widening needs nothing there). Safety is unchanged — the bounds check
 * is in the accessor, not in the type — and the loss is exactly the one the
 * programmer asked for by writing the dynamic spelling.
 *
 * IT COSTS NOTHING AT RUN TIME, and that is not a coincidence: `Array[F32, 8]`
 * and `Array[F32]` are ONE representation on both backends (`velo_lang_array` /
 * `velo_cgarray`, each carrying its own shape vector), so a widening emits no
 * conversion, no copy and no code. Contrast a dtype widening — F32 -> F64 would
 * have to COPY a block, which is the cost this type family exists to make
 * visible — and that is why the dtype comparison here stays exact.
 *
 * EXTENT: per axis, at any rank. Written per axis from the start (when
 * @ref VELO_LT_ARRAY_DYNAMIC was legal only at a rank-1 array's single axis),
 * and inherited without an edit by the dynamically shaped rank-2 `Tensor[T,
 * [_, _]]` spelling: each `to` extent is either equal or
 * dynamic, at whatever rank.
 *
 * NOT the symbolic-extent rule. A dimension variable (`Array[I32, N]`)
 * is <= -2 and is NOT dynamic: it is handled by assignable's own
 * earlier arm, and `resolve_value_gargs` still refuses to infer one from a
 * run-time length. Reading the sentinel exactly (== -1) rather than `< 0` is
 * what keeps the two apart here — the one place in the file that asks WHICH
 * negative an extent is rather than whether it is static. Today `< 0` would
 * behave identically, because no dim-var target can reach this function at
 * all; it would become wrong the moment assignable's dim-var arm stopped
 * intercepting, and the exact test is free.
 *
 * IT ASKS tensor_same THE FINAL QUESTION rather than re-spelling the
 * comparison: it fills each dynamic target axis in from the source and hands
 * the result to the ONE shape comparison. So the two functions cannot drift on
 * dtype, on rank, or on whatever a later phase adds to a shape (T6's device
 * tag) — a widening is exactly "identity, with the axes the target declined to
 * fix". The copy is a by-value @ref type_t with an inline 8-word shape, and the
 * loop is bounded exactly as tensor_same's is (by `ndim`, which every
 * construction site validates to 1..VELO_TENSOR_MAX_RANK) — one bound for the
 * pair, rather than a second one here that its own callee would not honour. */
bool
tensor_widens_to(const type_t *from, const type_t *to)
{
    if (from->ndim != to->ndim) {
        return false;
    }
    type_t fixed = *to;
    for (uint8_t i = 0; i < to->ndim; i++) {
        if (to->dims[i] == VELO_LT_ARRAY_DYNAMIC) {
            fixed.dims[i] = from->dims[i];
        }
    }
    return tensor_same(from, &fixed);
}

/* The COMPUTE type reading an `Array[d]` element yields — velo `float` for
 * every float format, velo `int` for every integer one (dtype.h's widening
 * contract).
 *
 * THIS IS THE CHECKER'S HALF OF THE ACCESSOR-FROM-CLASS RULE, and it is one
 * function on purpose. Both backends pick between `velo_dtype_load_f64` and
 * `velo_dtype_load_i64` from `velo_dtype_class(d)`, and the static type of
 * `a[i]` is derived from that same class through this — so a float-class dtype
 * cannot reach an int accessor, or an int-typed expression a float one. The
 * mismatch is not checked anywhere; there is no site at which it can be
 * spelled. (velo_lang_dtype_compute_kind answers VELO_LT_ANY for a reserved
 * id, which array_from_bracket has already refused.) */
type_t
array_elem_type(type_t a)
{
    return scalar(velo_lang_dtype_compute_kind(a.dtype) == VELO_LT_FLOAT
                      ? TY_FLOAT
                      : TY_INT);
}

/* The degraded/untyped tuple (no per-position vector) — error-recovery paths
 * only; a real tuple type always carries its positions (tuple_of_n). */
type_t
tuple_of(const type_t *elem)
{
    return (type_t){.kind = TY_TUPLE, .elem = elem};
}

/* Copy @p elems (n pooled type pointers) into the elems pool and return the
 * stable array, or NULL on OOM (the tuple degrades to untyped). */
static const type_t *const *
intern_elems(tc_t *tc, const type_t *const *elems, uint32_t n)
{
    if (n == 0) {
        /* A 0-element elems array has nothing to intern; degrade to untyped
         * (the caller treats NULL as "no interned elems") rather than a
         * malloc(0) whose return is implementation-defined. */
        return NULL;
    }
    const type_t **arr = (const type_t **)malloc(n * sizeof(*arr));
    if (arr == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < n; i++) {
        arr[i] = elems[i];
    }
    if (tc->nelems_pool == tc->elems_pool_cap) {
        size_t newcap = tc->elems_pool_cap == 0 ? 8 : tc->elems_pool_cap * 2;
        const type_t ***grown = (const type_t ***)realloc(
            (void *)tc->elems_pool, newcap * sizeof(*grown));
        if (grown == NULL) {
            free((void *)arr);
            return NULL;
        }
        tc->elems_pool = grown;
        tc->elems_pool_cap = newcap;
    }
    tc->elems_pool[tc->nelems_pool++] = arr;
    return arr;
}

/* A fixed-arity tuple over @p n pooled per-position types (n >= 1). `elem` is
 * derived: the shared type when every position agrees (the uniform tuple —
 * this is what keeps iteration / variable indexing / the list-shaped native
 * lowering working unchanged), NULL when heterogeneous. OOM degrades to the
 * untyped tuple rather than crashing. */
type_t
tuple_of_n(tc_t *tc, const type_t *const *elems, uint32_t n)
{
    const type_t *const *arr = intern_elems(tc, elems, n);
    if (arr == NULL) {
        return tuple_of(NULL);
    }
    /* Both relations: type_same is argument-blind for structs (Tuple[G[str],
     * G[int]] is heterogeneous) and inst_type_same blind to a function's
     * `mut` positions and identity, so neither alone may hand a variable
     * index or a `for` one element type. */
    const type_t *uniform = arr[0];
    for (uint32_t i = 1; i < n && uniform != NULL; i++) {
        if (!type_same(uniform, arr[i]) || !inst_type_same(uniform, arr[i])) {
            uniform = NULL;
        }
    }
    return (type_t){
        .kind = TY_TUPLE, .elem = uniform, .elems = arr, .nelems = n};
}

/* A compile-time-constant integer index expression: an INT literal, optionally
 * under one unary minus (`t[2]`, `t[-1]`). This is what gives an index into a
 * HETEROGENEOUS tuple a static per-position type; anything else (a variable, an
 * arithmetic expression) has no compile-time position. The SHAPE is checked
 * here; the value comes from THE constant fold (velo_ast_fold_int),
 * so `t[-0x8000000000000000]` wraps like the runtime instead of negating
 * INT64_MIN in the compiler (N8). codegen's tuple_const_pos reads the same
 * shape and fold. */
bool
const_int_index(const velo_ast_node_t *e, int64_t *out)
{
    const velo_ast_node_t *lit =
        e->kind == VELO_AST_UNARY && e->op == VELO_TOK_MINUS ? e->a : e;
    return lit != NULL && lit->kind == VELO_AST_INT &&
           velo_ast_fold_int(e, NULL, out) == VELO_AST_FOLD_OK;
}

/* A future carrying the awaited value's type (the spawned task's return type),
 * so `await f` / a select-case binding resolve to a concrete static type
 * instead of TY_ANY. NULL elem = an untyped future (its await stays TY_ANY). */
type_t
future_of(const type_t *elem)
{
    return (type_t){.kind = TY_FUTURE, .elem = elem};
}

/* Does @p t hold a CONTAINED future anywhere type_uncontained looks? */
static bool
type_has_contained(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_FUTURE) {
        return t->contained;
    }
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_has_contained(t->elems[i])) {
                return true;
            }
        }
        return false;
    }
    return (t->kind == TY_LIST || t->kind == TY_SET || t->kind == TY_DICT ||
            t->kind == TY_CHAN || t->kind == TY_OPTIONAL) &&
           (type_has_contained(t->elem) || type_has_contained(t->key));
}

/* @p t with every future in it (itself, a container element or key, a tuple
 * position) with its CONTAINED bit cleared. A `mut` binding's slot can later
 * take a future from a plain Domain (a store, an append, a loop's rebind), and
 * no assignability rule reads the bit, so its type never claims it. */
type_t
type_uncontained(tc_t *tc, type_t t)
{
    if (!type_has_contained(&t)) {
        return t;
    }
    if (t.kind == TY_FUTURE) {
        t.contained = false;
        return t;
    }
    if (t.kind == TY_TUPLE && t.elems != NULL) {
        const type_t *el[TC_MAX_PARAMS];
        if (t.nelems > TC_MAX_PARAMS) {
            return t;
        }
        for (uint32_t i = 0; i < t.nelems; i++) {
            el[i] = t.elems[i] != NULL
                        ? elem_ptr(tc, type_uncontained(tc, *t.elems[i]))
                        : NULL;
        }
        type_t r = tuple_of_n(tc, el, t.nelems);
        return r;
    }
    if (t.kind == TY_LIST || t.kind == TY_SET || t.kind == TY_DICT ||
        t.kind == TY_CHAN || t.kind == TY_OPTIONAL) {
        if (t.elem != NULL) {
            t.elem = elem_ptr(tc, type_uncontained(tc, *t.elem));
        }
        if (t.key != NULL) {
            t.key = elem_ptr(tc, type_uncontained(tc, *t.key));
        }
    }
    return t;
}

type_t
struct_type(const velo_ast_node_t *decl)
{
    return (type_t){.kind = TY_STRUCT, .sdecl = decl};
}

/* A generic type parameter `T`; @p param is its declaring IDENT node (identity
 * used for substitution). */
type_t
tvar_of(const velo_ast_node_t *param)
{
    return (type_t){.kind = TY_VAR, .sdecl = param};
}

/* The type of `self` inside a struct's method: the struct instantiated with its
 * OWN type parameters as arguments (so a `Box[T]`'s `self.value` reads as `T`).
 * For a non-generic struct this is the plain struct type. */
type_t
struct_self_type(tc_t *tc, const velo_ast_node_t *sdecl)
{
    type_t t = struct_type(sdecl);
    if (velo_ast_decl_is_generic(sdecl)) {
        t.elem = elem_ptr(tc, tvar_of(sdecl->c->items.items[0]));
        if (sdecl->c->items.count >= 2) {
            t.key = elem_ptr(tc, tvar_of(sdecl->c->items.items[1]));
        }
    }
    return t;
}

/* @ref method_self_type (typecheck_internal.h). */
type_t
method_self_type(tc_t *tc, const velo_ast_node_t *sdecl)
{
    for (int i = 0; sdecl->mono_clone && i < tc->nstruct_monos; i++) {
        const tc_struct_mono_t *m = &tc->struct_monos[i];
        if (m->clone != sdecl) {
            continue;
        }
        type_t t = struct_type(m->from);
        if (m->ntuple >= 1) {
            t.elem = elem_ptr(tc, m->tuple[0]);
        }
        if (m->ntuple >= 2) {
            t.key = elem_ptr(tc, m->tuple[1]);
        }
        return t;
    }
    return struct_self_type(tc, sdecl);
}

/* True if @p name is a built-in type spelling — so it cannot name a
 * type parameter NOR a declared type (struct/enum/protocol/sum). A declaration
 * that shadowed one would make `x: List` ambiguous between the builtin and the
 * declaration, which the constructor (`List(…)`) and the annotation resolved
 * differently; reserving the names removes the ambiguity outright. This list
 * MUST cover every spelling ty_from_annotation_impl accepts as a builtin (both
 * the lowercase and the Capitalized container spellings, and the scalars) — a
 * name missing here slips through as a shadowing declaration. */
bool
is_builtin_type_name(const char *s, uint32_t n)
{
    static const char *const names[] = {
        "int",   "float", "bool",   "char",  "None",  "str",  "any",
        "range", "File",  "Socket", "Func",  "list",  "List", "dict",
        "Dict",  "set",   "Set",    "tuple", "Tuple", "Chan", "Out",
        "Emit",  "Array", "Tensor", "bytes"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strlen(names[i]) == n && memcmp(names[i], s, n) == 0) {
            return true;
        }
    }
    return false;
}

/* True if the type-annotation subtree @p ann names @p name (@p len) anywhere —
 * as the type itself (`T`) or nested inside it (`List[T]`, `Dict[K, T]`, the
 * params/return of a `(T) -> R` function type). Purely syntactic (matches the
 * annotation's spelling), so it needs no resolution: recurse both @c a (a
 * function type's return) and every @c items entry (nested type arguments). */
static bool
annotation_mentions(const velo_ast_node_t *ann, const char *name, uint32_t len)
{
    if (ann == NULL) {
        return false;
    }
    if (ann->text_len == len && ann->text != NULL &&
        memcmp(ann->text, name, len) == 0) {
        return true;
    }
    if (annotation_mentions(ann->a, name, len)) {
        return true;
    }
    for (size_t i = 0; i < ann->items.count; i++) {
        if (annotation_mentions(ann->items.items[i], name, len)) {
            return true;
        }
    }
    return false;
}

/* Is @p p — one item of a declaration's `[…]` generic parameter list — a
 * CONST-GENERIC VALUE parameter (`N: int`) rather than a type parameter (`T`)?
 *
 * THE ANNOTATION IS THE WHOLE DISCRIMINATOR, and it is spelled here once so
 * that the parser (which only records it), the validator, the substitution and
 * the call-site resolver cannot drift about what `N: int` means. */
bool
tparam_is_value(const velo_ast_node_t *p)
{
    return p != NULL && p->a != NULL;
}

/* Does @p decl declare any const-generic value parameter? */
bool
decl_has_value_tparams(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->c == NULL) {
        return false;
    }
    for (size_t i = 0; i < decl->c->items.count; i++) {
        if (tparam_is_value(decl->c->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* IS @p n A MULTI-ARGUMENT BRACKET ITS BASE DOES NOT ADMIT? Refuse it if so,
 * and say so.
 *
 * A NAMED PREDICATE BECAUSE TWO ARMS READ IT, which is the whole point: an
 * `VELO_AST_INDEX` is EVALUATED in exactly two places — as an expression
 * (check_expr) and as an assignment TARGET (check_assign_target) — and the
 * refusal lived only in the first. `xs[0, 1] = 5` therefore meant `xs[0] = 5`,
 * `xs[0, nosuchname] = 5` compiled with a name nothing ever resolved, and both
 * backends dropped the extra arguments silently while parity called the wrong
 * program correct (MEASURED; at HEAD every one of those was a parse error).
 * The contract that an INDEX reaching a backend has an EMPTY `items`
 * (ast.h) is only true while every evaluating arm asks this.
 *
 * TYPE-DIRECTED SINCE T4, and in ONE copy for the same reason it became a
 * predicate: a rank-n tensor is indexed `t[i, j]` in BOTH positions, so the
 * admission has to be the refusal's own decision rather than a second test one
 * arm remembers and the other does not. It is keyed on the BASE's type — a
 * multi-argument subscript is admitted on an array/tensor and refused on
 * everything else, exactly as before — which is why both arms now type the base
 * BEFORE asking. That reordering is safe because the base is an expression they
 * were going to check anyway; the arity itself is checked against the rank by
 * tensor_static_index_ok, not here.
 *
 * check_call resolves a real instantiation before either arm can see it, so
 * anything that gets here is a subscript, not an instantiation.
 *
 * @return true when @p n was refused (the caller stops). */
bool
reject_multi_arg_bracket(tc_t *tc, const velo_ast_node_t *n, type_t base)
{
    if (n == NULL || n->items.count == 0) {
        return false;
    }
    if (base.kind == TY_ARRAY) {
        return false; /* `t[i, j]` — the rank is checked against the type */
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
            "a subscript takes ONE index; a bracket with several arguments "
            "indexes a Tensor or instantiates a const-generic task "
            "('f[8, 4](…)')");
    return true;
}

/* AN EXPLICIT GENERIC-ARGUMENT LIST IS CONCRETE-ONLY IN T1: refuse a call in
 * @p n's subtree that passes the enclosing generic's own type parameter @p tp
 * on, as in `inner[T, 2](x)` inside `outer[T]`.
 *
 * It has to be refused HERE, on the declaration, because a generic task's body
 * is checked only through its CLONES — and in a clone the bracket still spells
 * `T` (subst_tparams rewrites TYPE annotations and a value parameter's IDENT,
 * not a bare IDENT standing for a type in a bracket), so the checker's own
 * report would be "unknown type 'T'" against a line where the programmer wrote
 * something perfectly sensible. Supporting the shape is T4's business
 * (docs/tensor-design.md), and it wants the substitution to know a bracket
 * from a subscript.
 *
 * Only a CALL's callee bracket is examined, so an ordinary `xs[i]` — even one
 * indexed by a name that happens to match a type parameter, which is already
 * an error for its own reasons — keeps its own diagnostic. */
typedef struct {
    tc_t *tc;
    const velo_ast_node_t *tp;
    const velo_ast_node_t *decl;
} tparam_walk_t;

static velo_ast_visit_t
generic_args_concrete_visit(const velo_ast_node_t *n, void *ctx)
{
    const tparam_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *tp = w->tp;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_INDEX) {
        const velo_ast_node_t *idx = n->a;
        for (size_t i = 0; i <= idx->items.count; i++) {
            const velo_ast_node_t *a =
                i == 0 ? idx->b : idx->items.items[i - 1];
            if (a != NULL && a->kind == VELO_AST_IDENT &&
                a->text_len == tp->text_len &&
                memcmp(a->text, tp->text, tp->text_len) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "an explicit generic argument must be a CONCRETE "
                        "type: '%.*s' is a type parameter of '%.*s', and a "
                        "generic may not pass its own type parameter on",
                        (int)tp->text_len, tp->text, (int)w->decl->text_len,
                        w->decl->text);
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
check_generic_args_concrete(tc_t *tc, const velo_ast_node_t *n,
                            const velo_ast_node_t *tp,
                            const velo_ast_node_t *decl)
{
    tparam_walk_t w = {tc, tp, decl};
    (void)velo_ast_visit(n, generic_args_concrete_visit, &w);
}

/* THE VALUE PARAMETER'S NAME IS RESERVED INSIDE ITS TASK, and this is what
 * enforces it: within @p n (a value-generic task's parameters, return
 * annotation and body), the name may appear ONLY as a bare expression IDENT.
 *
 * The rule is a WHITELIST on purpose, and it is the hygiene half of the
 * substitution. `N` is substituted into the clone by splicing the folded
 * literal over every IDENT that spells it (subst_tparams), which is sound only
 * while no construct in the body REBINDS the name — a parameter, a `let`, a
 * loop variable, a match capture, a comprehension target, a `select` case
 * binding, a domain name. Every one of those carries the name in the node's
 * `text` under a kind that is not IDENT, so refusing "the name under any other
 * kind" closes the whole class at once, including the kinds a future slice
 * adds. Enumerating the BINDING kinds instead would be a blacklist, and a
 * missed kind there is a silent wrong answer (the literal spliced over a
 * different variable's use), not a diagnostic.
 *
 * It also refuses the name in a TYPE position, which is the value-where-type
 * mistake said precisely rather than as "unknown type 'N'".
 *
 * ONE HOLE, OPENED BY T4b: an extent position inside an `Array`/`Tensor`
 * bracket. It closes a defect the unification made visible rather than
 * creating one. `Tensor[F32, [N, 2]]`'s shape list is parsed as an EXPRESSION,
 * so its extents are IDENTs this whitelist already admits — and it compiles at
 * master, in a signature AND in a body. An `Array` bracket's length CAN begin a
 * type and arrives as a bare VELO_AST_TYPE, so `Array[F32, N]` was refused
 * (MEASURED at 2d9efb9e: "'N' is a const-generic value parameter of 'f' (an
 * int), not a type") — the identical dimension in the identical position,
 * accepted at every rank but one. That is ONE TYPE WITH TWO RULES, which is
 * exactly what T4's unification exists to prevent, so the fix is to admit the
 * rank-1 spelling everywhere the other already worked rather than to refuse
 * both. It is a strict widening: no program that compiled stops.
 *
 * The hole is a DIRECT item of an `Array`/`Tensor` bracket and nothing else —
 * no nesting, no other type name. What the name MEANS there still depends on
 * position, and that is shape_extent's business, not this scan's: in a
 * SIGNATURE it is a symbolic dimension (dimvar_scope), and in a body it is an
 * ordinary per-clone constant that subst_tparams has already replaced with its
 * literal.
 *
 * The scan runs on the GENERIC declaration, before any clone exists, so the
 * caret lands on the programmer's source. */
static void
value_tparam_name_free_node(velo_ast_walk_t *walk, const velo_ast_node_t *n,
                            uintptr_t tag, void *ctx)
{
    (void)tag;
    const tparam_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *vp = w->tp;
    const velo_ast_node_t *decl = w->decl;
    if (tc->failed) {
        velo_ast_walk_stop(walk);
        return;
    }
    if (n->kind == VELO_AST_TYPE && n->text != NULL &&
        ((n->text_len == 5 && memcmp(n->text, "Array", 5) == 0) ||
         (n->text_len == 6 && memcmp(n->text, "Tensor", 6) == 0))) {
        velo_ast_walk_push(walk, n->a, 0);
        velo_ast_walk_push(walk, n->b, 0);
        velo_ast_walk_push(walk, n->c, 0);
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *it = n->items.items[i];
            /* ITEM 0 IS THE STORAGE FORMAT, never an extent, so it keeps T1's
             * precise message: `Array[N, 3]` is the value-where-type mistake
             * and saying so beats "'N' is not a storage format". */
            if (i > 0 && it != NULL && it->kind == VELO_AST_TYPE &&
                it->items.count == 0 && it->a == NULL && it->text != NULL &&
                it->text_len == vp->text_len &&
                memcmp(it->text, vp->text, vp->text_len) == 0) {
                continue; /* `Array[F32, N]` — a dimension, not a type */
            }
            velo_ast_walk_push(walk, it, 0);
        }
        return;
    }
    if (n->text != NULL && n->text_len == vp->text_len &&
        memcmp(n->text, vp->text, vp->text_len) == 0 &&
        n->kind != VELO_AST_IDENT) {
        if (n->kind == VELO_AST_TYPE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                    "'%.*s' is a const-generic value parameter of '%.*s' (an "
                    "int), not a type",
                    (int)vp->text_len, vp->text, (int)decl->text_len,
                    decl->text);
            return;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                "'%.*s' is a const-generic value parameter of '%.*s': the "
                "name is reserved — read it, never re-bind it (rename this "
                "one)",
                (int)vp->text_len, vp->text, (int)decl->text_len, decl->text);
        return;
    }
    velo_ast_walk_push_children(walk, n, 0);
}

static void
check_value_tparam_name_free(tc_t *tc, const velo_ast_node_t *n,
                             const velo_ast_node_t *vp,
                             const velo_ast_node_t *decl)
{
    tparam_walk_t w = {tc, vp, decl};
    (void)velo_ast_walk(n, 0, value_tparam_name_free_node, &w);
}

/* THE SIBLING for a PARAMETER DEFAULT, where even a READ is refused.
 *
 * A default is the one position inside a task that is evaluated in the
 * CALLEE's scope but at the CALLER's site, and the clone's substitution does
 * not reach it as the body's uses are reached — so `task rep[N: int](x: int =
 * N)` surfaced as a bare "unbound name 'N'", which contradicts the rule that a
 * value parameter is readable in expressions. Refusing it here says what is
 * actually true: readable in the BODY, not in a default, in T1.
 *
 * Same whitelist discipline as its sibling, one notch stricter: the name is
 * refused under EVERY kind here, IDENT included. */
static velo_ast_visit_t
value_tparam_in_default_visit(const velo_ast_node_t *n, void *ctx)
{
    const tparam_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *vp = w->tp;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->text != NULL && n->text_len == vp->text_len &&
        memcmp(n->text, vp->text, vp->text_len) == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                "a parameter default may not read '%.*s', the const-generic "
                "value parameter of '%.*s' (T1) — read it in the body",
                (int)vp->text_len, vp->text, (int)w->decl->text_len,
                w->decl->text);
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
check_value_tparam_in_default(tc_t *tc, const velo_ast_node_t *n,
                              const velo_ast_node_t *vp,
                              const velo_ast_node_t *decl)
{
    tparam_walk_t w = {tc, vp, decl};
    (void)velo_ast_visit(n, value_tparam_in_default_visit, &w);
}

/* Validate a decl's `[T, …]` type-parameter list: at most @p max_params, no
 * name that shadows a built-in type, and every parameter inferable from a
 * call's arguments — it must appear in a task PARAMETER's or a struct FIELD's
 * type (decl->items each carry their type in @c a). That is exactly how the
 * monomorphizing backends pick an instantiation: codegen binds a task's vars
 * from the call args and a struct's from its constructor (field) args, and the
 * interpreters do the same. A type variable that appears only in the return
 * type, only in a struct METHOD's signature (methods live in @c b and are NOT
 * scanned — a struct is specialized at construction, before any method runs),
 * or nowhere at all cannot be bound this way and is rejected. This also keeps
 * the three backends in agreement: such a generic type-checks-and-runs in the
 * interpreters today but fail-to-emits in codegen — a divergence this closes.
 */
void
validate_type_params(tc_t *tc, const velo_ast_node_t *decl, size_t max_params)
{
    if (decl->c == NULL) {
        return;
    }
    if (decl->c->items.count > max_params) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "'%.*s' has too many type parameters (at most %zu supported)",
                (int)decl->text_len, decl->text, max_params);
        return;
    }
    for (size_t i = 0; i < decl->c->items.count; i++) {
        const velo_ast_node_t *p = decl->c->items.items[i];
        if (is_builtin_type_name(p->text, p->text_len)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "type parameter '%.*s' shadows a built-in type",
                    (int)p->text_len, p->text);
            return;
        }
        if (tparam_is_value(p)) {
            /* A CONST-GENERIC VALUE parameter. Its own three
             * rules, and then it is EXEMPT from the inferability rule below —
             * a value appears in no parameter TYPE, and is spelled explicitly
             * at the call instead. */
            if (p->a->kind == VELO_AST_TYPE && p->a->items.count == 0 &&
                p->a->text != NULL &&
                protocol_lookup(tc, p->a->text, p->a->text_len) != NULL) {
                /* `T: Shape` reads as a bound; only a value parameter's
                 * `N: int` exists, so say what is missing and the way
                 * round. */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, p->a,
                        "bounded type parameters ('%.*s: %.*s') are not "
                        "supported yet: take the protocol as the "
                        "parameter type (`x: %.*s`)",
                        (int)p->text_len, p->text, (int)p->a->text_len,
                        p->a->text, (int)p->a->text_len, p->a->text);
                return;
            }
            if (decl->kind != VELO_AST_TASK_DECL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                        "'%.*s': a struct may not take a const-generic value "
                        "parameter yet (DEC-49-T1-SPLIT: tasks only); see "
                        "docs/tensor-design.md",
                        (int)decl->text_len, decl->text);
                return;
            }
            if (p->a->kind != VELO_AST_TYPE || p->a->items.count != 0 ||
                p->a->text == NULL || p->a->text_len != 3 ||
                memcmp(p->a->text, "int", 3) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, p->a,
                        "a const-generic value parameter must be declared "
                        "'%.*s: int' — 'int' is the only value-parameter type "
                        "in v1",
                        (int)p->text_len, p->text);
                return;
            }
            for (size_t j = 0; j < decl->items.count && !tc->failed; j++) {
                /* The DEFAULT first: tc_fail latches the first error, and the
                 * default's message is the precise one when both would fire
                 * (a default reading `N` is also a bare IDENT the general
                 * walker admits). */
                check_value_tparam_in_default(tc, decl->items.items[j]->b, p,
                                              decl);
                check_value_tparam_name_free(tc, decl->items.items[j], p, decl);
            }
            check_value_tparam_name_free(tc, decl->a, p, decl);
            check_value_tparam_name_free(tc, decl->b, p, decl);
            if (tc->failed) {
                return;
            }
            continue;
        }
        check_generic_args_concrete(tc, decl->b, p, decl);
        if (tc->failed) {
            return;
        }
        bool in_param = false;
        for (size_t j = 0; j < decl->items.count && !in_param; j++) {
            in_param = annotation_mentions(decl->items.items[j]->a, p->text,
                                           p->text_len);
        }
        if (!in_param) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "type parameter '%.*s' cannot be inferred from a call's "
                    "arguments: it must appear in a parameter type (a task) or "
                    "a field type (a struct), not only in the return type, a "
                    "method, or nowhere",
                    (int)p->text_len, p->text);
            return;
        }
    }
}

/* If @p name is a type parameter in scope (@p scope's items), return its IDENT
 * node (for a TY_VAR), else NULL. */
const velo_ast_node_t *
tparam_lookup(const velo_ast_node_t *scope, const char *name, uint32_t len)
{
    if (scope == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < scope->items.count; i++) {
        const velo_ast_node_t *p = scope->items.items[i];
        if (p->text_len == len && memcmp(p->text, name, len) == 0) {
            return p;
        }
    }
    return NULL;
}

type_t
enum_type(const velo_ast_node_t *decl)
{
    return (type_t){.kind = TY_ENUM, .sdecl = decl};
}

type_t
protocol_type(const velo_ast_node_t *decl)
{
    return (type_t){.kind = TY_PROTOCOL, .sdecl = decl};
}

type_t
sum_type(const velo_ast_node_t *decl)
{
    return (type_t){.kind = TY_SUM, .sdecl = decl};
}

/* The element/key type a pooled pointer names, or "any" (untyped) if NULL. */
type_t
deref_or_any(const type_t *p)
{
    return p != NULL ? *p : scalar(TY_ANY);
}

/* Intern @p t as an element/key pointer, or NULL for an untyped ("any") one. */
const type_t *
elem_ptr(tc_t *tc, type_t t)
{
    return t.kind == TY_ANY ? NULL : intern(tc, t);
}

const char *
kind_name(ty_kind_t k)
{
    switch (k) {
    case TY_INT:
        return "int";
    case TY_FLOAT:
        return "float";
    case TY_BOOL:
        return "bool";
    case TY_CHAR:
        return "char";
    case TY_NONE:
        return "None";
    case TY_LIST:
        return "List";
    case TY_FUTURE:
        return "future";
    case TY_STRING:
        return "str";
    case TY_BYTES:
        return "bytes";
    case TY_RANGE:
        return "range";
    case TY_FILE:
        return "File";
    case TY_SOCKET:
        return "Socket";
    case TY_ARRAY:
        return "Array";
    case TY_FUNC:
        return "Func";
    default:
        return "any";
    }
}
