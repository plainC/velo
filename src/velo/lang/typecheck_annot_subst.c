/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_annot_subst.c
 * @brief Checker: generic substitution, unification and the recorded-type round
 * trip.
 *
 * subst and unify over generic type parameters, the recorded-type round trip
 * (type_from_rtype), the iteration element type, and the AST recording
 * helpers (annotate / record_call_kind / record_resolved_decl).
 */

#include <stdbool.h>
#include <string.h>

#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_internal.h"

/* ---- generic type parameters: unification + substitution ---------------- */

/* tvar_binding_t is defined earlier, right after type_t (tc_t
 * needs it by value for its binding-scratch pool, declared well before
 * this point). */

/* subst's TY_FUNC arm: the signature's every parameter and its return,
 * substituted and re-interned (a tc_sig_t is pooled). */
static type_t
subst_func(tc_t *tc, type_t t, const tvar_binding_t *b, int nb)
{
    tc_sig_t *fs = tc_sig_push(tc);
    if (fs == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return t;
    }
    /* memset, not `*fs = (tc_sig_t){0}`: the compound literal is a
     * 2.5 KiB stack temporary, which put this frame over the checker's
     * budget (tools/check_frame_budget.sh). */
    memset(fs, 0, sizeof *fs);
    fs->nparams = t.sig->nparams;
    fs->mut_params = t.sig->mut_params;
    fs->effects = t.sig->effects;
    for (int i = 0; i < fs->nparams; i++) {
        fs->params[i] = subst(tc, t.sig->params[i], b, nb);
    }
    fs->ret = subst(tc, t.sig->ret, b, nb);
    const struct sig_s *interned = intern_sig(tc, fs);
    tc_sig_pop(tc);
    return (type_t){.kind = TY_FUNC, .sig = interned};
}

/* subst's shared-collection arm, out of line to keep subst's own frame:
 * the kind kept, the key and the element substituted. */
static type_t
subst_shared(tc_t *tc, type_t t, const tvar_binding_t *b, int nb)
{
    t.key = t.key ? elem_ptr(tc, subst(tc, *t.key, b, nb)) : NULL;
    t.elem = t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL;
    return t;
}

/* Replace every TY_VAR in @p t with its binding (an unbound var -> any),
 * recursing into container element/key, generic-struct argument,
 * function-signature types and an error union's ok half. */
type_t
subst(tc_t *tc, type_t t, const tvar_binding_t *b, int nb)
{
    switch (t.kind) {
    case TY_VAR:
        for (int i = 0; i < nb; i++) {
            if (b[i].var == t.sdecl) {
                return b[i].bound;
            }
        }
        return scalar(TY_ANY);
    case TY_LIST:
        return list_of(t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL);
    case TY_TUPLE: {
        if (t.elems == NULL || t.nelems == 0 || t.nelems > TC_MAX_PARAMS) {
            return tuple_of(t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb))
                                   : NULL); /* degraded/untyped tuple */
        }
        const type_t *pos[TC_MAX_PARAMS];
        for (uint32_t i = 0; i < t.nelems; i++) {
            pos[i] = t.elems[i] != NULL
                         ? elem_ptr(tc, subst(tc, *t.elems[i], b, nb))
                         : NULL;
        }
        return tuple_of_n(tc, pos, t.nelems);
    }
    case TY_SET:
        return set_of(t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL);
    case TY_SHARED_SET:
    case TY_SHARED_DICT:
    case TY_SHARED_LIST:
    case TY_SERVED_DICT:
        return subst_shared(tc, t, b, nb);
    case TY_CHAN:
        return chan_req_of(
            t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL,
            t.key ? elem_ptr(tc, subst(tc, *t.key, b, nb)) : NULL);
    case TY_DICT:
        return dict_of(t.key ? elem_ptr(tc, subst(tc, *t.key, b, nb)) : NULL,
                       t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL);
    case TY_STRUCT: {
        type_t r = t; /* a generic struct's args (elem/key) may hold vars */
        r.elem = t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL;
        r.key = t.key ? elem_ptr(tc, subst(tc, *t.key, b, nb)) : NULL;
        return r;
    }
    case TY_OPTIONAL: {
        /* `T | None`: a reference or optional binding flattens (P | None
         * is P) */
        type_t r = t.elem ? subst(tc, *t.elem, b, nb) : scalar(TY_ANY);
        if (r.kind == TY_STRUCT || r.kind == TY_SUM || r.kind == TY_PROTOCOL ||
            r.kind == TY_OPTIONAL || r.kind == TY_ANY) {
            return r;
        }
        type_t o = t;
        o.elem = elem_ptr(tc, r);
        return o;
    }
    case TY_ERRUNION: {
        /* `W[T] ! E`: the ok half may hold vars; the error decl is never
         * generic (`! E[str]` is a type error), so it is kept as is. */
        type_t r = t;
        r.elem = t.elem ? elem_ptr(tc, subst(tc, *t.elem, b, nb)) : NULL;
        return r;
    }
    case TY_FUNC:
        /* A function type substitutes through its SIGNATURE:
         * `(T) -> T` at T=int is `(int) -> int`. Sound since both backends run
         * the front end's monomorphized clones -- each clone's function-typed
         * parameter is concrete, and a lambda argument is typed against the
         * substituted type (an unbound T substitutes to `any`, a wildcard
         * position that admits the argument which then BINDS it;
         * check_task_sig_call defers a lambda argument until the other
         * arguments have bound what its parameters need). A var-free signature
         * is returned as is, so a task value keeps its own sig pointer. */
        if (t.sig != NULL && type_has_var(&t)) {
            return subst_func(tc, t, b, nb);
        }
        return t;
    default:
        return t;
    }
}

/* Solve type variables in @p pat by matching it structurally against the
 * concrete @p arg, recording bindings in @p b (up to TC_MAX_PARAMS). The first
 * binding for a given var wins; an `any` argument refines nothing. */
void
unify(type_t pat, type_t arg, tvar_binding_t *b, int *nb)
{
    if (pat.kind == TY_VAR) {
        if (arg.kind == TY_ANY) {
            return;
        }
        for (int i = 0; i < *nb; i++) {
            if (b[i].var == pat.sdecl) {
                return; /* already solved */
            }
        }
        if (*nb < TC_MAX_PARAMS) {
            b[*nb].var = pat.sdecl;
            b[*nb].bound = arg;
            (*nb)++;
        }
        return;
    }
    if (pat.kind == TY_OPTIONAL && pat.elem != NULL) {
        /* `T | None` against an optional binds its payload; against a T
         * (which wraps in) binds T */
        if (arg.kind == TY_OPTIONAL && arg.elem != NULL) {
            unify(*pat.elem, *arg.elem, b, nb);
        } else if (arg.kind != TY_NONE) {
            unify(*pat.elem, arg, b, nb);
        }
        return;
    }
    if (pat.kind == TY_ERRUNION && pat.elem != NULL &&
        arg.kind != TY_ERRUNION) {
        /* `T ! E` against a bare value binds its ok half, as a concrete
         * stored-result slot takes one; one of the union's errors binds
         * nothing. */
        if (!errunion_holds_error(arg, pat)) {
            unify(*pat.elem, arg, b, nb);
        }
        return;
    }
    if (pat.kind != arg.kind) {
        return;
    }
    switch (pat.kind) {
    case TY_LIST:
    case TY_SET:
    case TY_CHAN:
        if (pat.elem != NULL && arg.elem != NULL) {
            unify(*pat.elem, *arg.elem, b, nb);
        }
        if (pat.kind == TY_CHAN && pat.key != NULL && arg.key != NULL) {
            unify(*pat.key, *arg.key, b, nb); /* a request channel's reply */
        }
        break;
    case TY_TUPLE:
        /* Per position — `Tuple[T, int]` against `Tuple[str, int]` binds T at
         * position 0 only. Arity must agree for any position to bind. */
        if (pat.elems != NULL && arg.elems != NULL &&
            pat.nelems == arg.nelems) {
            for (uint32_t i = 0; i < pat.nelems; i++) {
                if (pat.elems[i] != NULL && arg.elems[i] != NULL) {
                    unify(*pat.elems[i], *arg.elems[i], b, nb);
                }
            }
        } else if (pat.elem != NULL && arg.elem != NULL) {
            unify(*pat.elem, *arg.elem, b, nb); /* degraded/untyped side */
        }
        break;
    case TY_DICT:
    case TY_SHARED_DICT:
    case TY_SHARED_SET:
    case TY_SHARED_LIST:
    case TY_SERVED_DICT:
        if (pat.key != NULL && arg.key != NULL) {
            unify(*pat.key, *arg.key, b, nb);
        }
        if (pat.elem != NULL && arg.elem != NULL) {
            unify(*pat.elem, *arg.elem, b, nb);
        }
        break;
    case TY_STRUCT:
        if (pat.sdecl == arg.sdecl) {
            if (pat.elem != NULL && arg.elem != NULL) {
                unify(*pat.elem, *arg.elem, b, nb);
            }
            if (pat.key != NULL && arg.key != NULL) {
                unify(*pat.key, *arg.key, b, nb);
            }
        }
        break;
    case TY_ERRUNION:
        /* `T ! E` against a result of the same error set binds its ok half. */
        if (pat.sdecl == arg.sdecl && pat.elem != NULL && arg.elem != NULL) {
            unify(*pat.elem, *arg.elem, b, nb);
        }
        break;
    case TY_FUNC:
        /* Per position, parameters then the return: `(T) -> U`
         * against `(int) -> str` binds T=int, U=str. Arity must agree. */
        if (pat.sig != NULL && arg.sig != NULL &&
            pat.sig->nparams == arg.sig->nparams) {
            for (int i = 0; i < pat.sig->nparams; i++) {
                unify(pat.sig->params[i], arg.sig->params[i], b, nb);
            }
            unify(pat.sig->ret, arg.sig->ret, b, nb);
        }
        break;
    default:
        break;
    }
}

/* Build the substitution bindings for a generic struct instance (its args live
 * in elem/key) so a field type's type variables can be resolved. */
int
struct_instance_bindings(const type_t *inst, tvar_binding_t *b)
{
    int nb = 0;
    if (inst->sdecl == NULL || inst->sdecl->c == NULL) {
        return 0;
    }
    const velo_ast_node_t *params = inst->sdecl->c;
    if (params->items.count >= 1 && inst->elem != NULL) {
        b[nb].var = params->items.items[0];
        b[nb].bound = *inst->elem;
        nb++;
    }
    if (params->items.count >= 2 && inst->key != NULL) {
        b[nb].var = params->items.items[1];
        b[nb].bound = *inst->key;
        nb++;
    }
    return nb;
}

/* Map a public recorded type kind back to the checker's internal kind — the
 * inverse of project_kind (the two enums differ in order, so this is a switch,
 * not a cast). */
static ty_kind_t
kind_from_rtype(velo_lang_type_kind_t k)
{
    switch (k) {
    case VELO_LT_ERRUNION:
        return TY_ERRUNION;
    case VELO_LT_INT:
        return TY_INT;
    case VELO_LT_FLOAT:
        return TY_FLOAT;
    case VELO_LT_BOOL:
        return TY_BOOL;
    case VELO_LT_CHAR:
        return TY_CHAR;
    case VELO_LT_BYTES:
        return TY_BYTES;
    case VELO_LT_NONE:
        return TY_NONE;
    case VELO_LT_LIST:
        return TY_LIST;
    case VELO_LT_FUTURE:
        return TY_FUTURE;
    case VELO_LT_STRUCT:
        return TY_STRUCT;
    case VELO_LT_STRING:
        return TY_STRING;
    case VELO_LT_PROTOCOL:
        return TY_PROTOCOL;
    case VELO_LT_DICT:
        return TY_DICT;
    case VELO_LT_SET:
        return TY_SET;
    case VELO_LT_ENUM:
        return TY_ENUM;
    case VELO_LT_CHAN:
        return TY_CHAN;
    case VELO_LT_TUPLE:
        return TY_TUPLE;
    case VELO_LT_RANGE:
        return TY_RANGE;
    case VELO_LT_FILE:
        return TY_FILE;
    case VELO_LT_SOCKET:
        return TY_SOCKET;
    case VELO_LT_ARRAY:
        return TY_ARRAY;
    case VELO_LT_FUNC:
        return TY_FUNC;
    case VELO_LT_VAR:
        return TY_VAR;
    case VELO_LT_SUM:
        return TY_SUM;
    case VELO_LT_SHARED_DICT:
        return TY_SHARED_DICT;
    case VELO_LT_SHARED_SET:
        return TY_SHARED_SET;
    case VELO_LT_SHARED_LIST:
        return TY_SHARED_LIST;
    case VELO_LT_OPTIONAL:
        return TY_OPTIONAL;
    case VELO_LT_SERVED_DICT:
        return TY_SERVED_DICT;
    case VELO_LT_HANDLE: /* a VM slot kind only (type.h): no rtype has it */
    case VELO_LT_ANY:
        break;
    }
    return TY_ANY;
}

/* A FUNC descriptor back to its checker type: the parameter vector and the
 * return rebuilt and interned. A descriptor with no signature (an error
 * path's) stays sig-less. Its own function so type_from_rtype's frame does
 * not carry the pooled sig on its recursion. */
static type_t
type_func_from_rtype(tc_t *tc, const velo_lang_type_t *rt)
{
    if (rt->elem == NULL || rt->nelems > TC_MAX_PARAMS ||
        (rt->nelems > 0 && rt->elems == NULL)) {
        return scalar(TY_FUNC);
    }
    tc_sig_t *fs = tc_sig_push(tc);
    if (fs == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return scalar(TY_FUNC);
    }
    /* memset, not `*fs = (tc_sig_t){0}`: the compound literal is a
     * 2.5 KiB stack temporary, which put this frame over the checker's
     * budget (tools/check_frame_budget.sh). */
    memset(fs, 0, sizeof *fs);
    fs->nparams = (int)rt->nelems;
    for (uint32_t i = 0; i < rt->nelems; i++) {
        fs->params[i] = rt->elems[i] != NULL ? type_from_rtype(tc, rt->elems[i])
                                             : scalar(TY_ANY);
    }
    fs->ret = type_from_rtype(tc, rt->elem);
    fs->effects = rt->effects;
    const struct sig_s *interned = intern_sig(tc, fs);
    tc_sig_pop(tc);
    return (type_t){.kind = TY_FUNC, .sig = interned};
}

/* Reconstruct an internal type_t from a recorded (concrete) rtype, pooling
 * nested element/key types so their pointers stay stable — the inverse of
 * project_type. Turns a generic struct's recorded concrete instantiation
 * into a type_t whose type arguments can seed a substitution. A TY_FUNC keeps
 * its signature (type_func_from_rtype). */
/* A `nullable` descriptor back to its `T | None` (the projection's
 * inverse, typecheck_record.c project_type). Its own function so the payload
 * copy stays off type_from_rtype's recursive frame. */
static type_t
type_optional_from_rtype(tc_t *tc, const velo_lang_type_t *rt)
{
    velo_lang_type_t payload = *rt;
    payload.nullable = false;
    const type_t *elem = elem_ptr(tc, type_from_rtype(tc, &payload));
    if (elem == NULL) {
        return scalar(TY_ANY);
    }
    return (type_t){.kind = TY_OPTIONAL, .elem = elem};
}

type_t
type_from_rtype(tc_t *tc, const velo_lang_type_t *rt)
{
    if (rt->nullable) {
        return type_optional_from_rtype(tc, rt);
    }
    type_t t = {0};
    t.kind = kind_from_rtype(rt->kind);
    t.sdecl = rt->sdecl;
    t.refine = rt->refine;
    if (t.kind == TY_ARRAY && rt->ndim >= 1 &&
        rt->ndim <= VELO_TENSOR_MAX_RANK && rt->dims != NULL) {
        /* The shape rides the descriptor: without it a
         * round-tripped array would compare equal to every other array. */
        t.ndim = rt->ndim;
        t.dtype = (velo_dtype_t)rt->dtype;
        t.device = rt->device;
        for (uint8_t i = 0; i < rt->ndim; i++) {
            t.dims[i] = rt->dims[i];
        }
    }
    if (rt->elem != NULL) {
        t.elem = elem_ptr(tc, type_from_rtype(tc, rt->elem));
    }
    if (rt->key != NULL) {
        t.key = elem_ptr(tc, type_from_rtype(tc, rt->key));
    }
    if (t.kind == TY_TUPLE && rt->elems != NULL && rt->nelems > 0 &&
        rt->nelems <= TC_MAX_PARAMS) {
        const type_t *pos[TC_MAX_PARAMS];
        for (uint32_t i = 0; i < rt->nelems; i++) {
            pos[i] = rt->elems[i] != NULL
                         ? elem_ptr(tc, type_from_rtype(tc, rt->elems[i]))
                         : NULL;
        }
        return tuple_of_n(tc, pos, rt->nelems);
    }
    if (t.kind == TY_FUNC) {
        /* The signature rides the descriptor (`elems` the
         * parameters, `elem` the return), so it is rebuilt here: a generic
         * struct instantiated at two function types is two clones, and the
         * repoint pass tells them apart through this. */
        return type_func_from_rtype(tc, rt);
    }
    return t;
}

/* The type bound to @p var among @p b, or `any` if unsolved. */
type_t
binding_for(const velo_ast_node_t *var, const tvar_binding_t *b, int nb)
{
    for (int i = 0; i < nb; i++) {
        if (b[i].var == var) {
            return b[i].bound;
        }
    }
    return scalar(TY_ANY);
}

/* The element type produced by iterating @p it: a list/tuple's element, a
 * range's int, a string's 1-char str, a set's element, a dict's key, a rank-1
 * Array/Tensor's widened scalar, a File's line, or (when @p allow_chan) a
 * Chan's message (ending at closed-and-drained). Fails with "<what> a list,
 * …, got X" if @p it is not iterable.
 *
 * @p allow_chan is false for a COMPREHENSION: ITER-CHAN (DEC-ITER-5) admits a
 * channel only as a `for msg in ch:` STATEMENT source — that is the one shape
 * both backends actually lower (the VM's FOR_ITER container-tag dispatch has no
 * channel arm; a channel's untagged slot needs the CHAN_FOR_NEXT opcode's own
 * {kind, type-offset} encoding, which only the FOR-statement compiler emits).
 * Admitting it here unconditionally would let
 * `[x for x in ch]` type-check and then either runtime-fault on the VM
 * (container_tag's unreachable default) or silently disagree with the
 * FOR-statement's own semantics — exactly the checker-admits/emitter-can't
 * trap this file's own header warns about. */
type_t
iter_elem_type(tc_t *tc, type_t it, const velo_ast_node_t *at, const char *what,
               bool allow_chan)
{
    switch (it.kind) {
    case TY_ANY:
        return scalar(TY_ANY);
    case TY_TUPLE:
        if (it.elem == NULL && it.elems != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "%s a uniform sequence, but %s is heterogeneous — its "
                    "positions have different types; index them individually",
                    what, tn(it));
            return scalar(TY_ANY);
        }
        return deref_or_any(it.elem); /* uniform (or degraded/untyped) */
    case TY_LIST:
    case TY_SET:
        return deref_or_any(it.elem);
    case TY_RANGE:
        return scalar(TY_INT);
    case TY_STRING:
        return scalar(TY_STRING);
    case TY_BYTES:
        /* `for x in b` yields each byte as an INT 0..255 (design §4.7) — the
         * same element `b[i]` reads, so an indexed loop and a for-in cannot
         * disagree; a str yields 1-byte strs instead. Both backends key on the
         * static kind: the VM's FOR_ITER arm reads VELO_CONTAINER_KIND(arg),
         * codegen binding_ctype/type_is_bytes. */
        return scalar(TY_INT);
    case TY_DICT: /* iterating a dict yields its keys */
        return deref_or_any(it.key);
    case TY_ARRAY:
        /* ITER-ARRAY: a RANK-1 Array/Tensor
         * iterates, yielding each element WIDENED to the compute scalar —
         * array_elem_type is the SAME rule `a[i]` uses, so a for-loop
         * element and an explicit index read are typed identically. Rank>1
         * stays FENCED: a higher-rank iteration would yield row VIEWS (a
         * view descriptor minted per step), which is real design/measurement
         * work nobody has done — recorded as the v1 growth point, not
         * reasoned around here. Both backends refuse a rank>1 `for`
         * identically because this is the checker: the VM's FOR_ITER
         * container tag and the native `coop_for_iter_ctype_ok` predicate
         * (whose readers all learned the rank-1 ARRAY arm) never see one. */
        if (it.ndim == 1) {
            return array_elem_type(it);
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s an iterable; a Tensor of rank %u is not iterable — "
                "iterating a rank>1 Array/Tensor would yield row views, "
                "which is not built yet (gitea #78/#80, DEC-ITER-3); write "
                "`for i in range(len(a))` and index it",
                what, (unsigned)it.ndim);
        return scalar(TY_ANY);
    case TY_FILE:
        /* ITER-FILE: `for line in f` pulls lines
         * lazily until EOF, each a `str` without its trailing newline
         * (unlike readline, which keeps it; both backends drive the SAME
         * take_line machinery — vm.c's FOR_ITER
         * FILE arm, codegen.c's lower_native_loop_open CT_FILE arm). A
         * read ERROR mid-iteration FAULTS, exactly as a direct readline()
         * call already does — there is no separate error type for the
         * iteration the way `File ! IoError` covers the OPEN. */
        return scalar(TY_STRING);
    case TY_CHAN: {
        /* ITER-CHAN: `for msg in ch` pulls each
         * message via recv (parking) until the channel is CLOSED AND
         * DRAINED, then the loop ends NORMALLY — no fault, unlike a bare
         * recv() on a closed-drained channel (VELO_ERROR_CHAN_CLOSED). A
         * for-loop pull IS a recv, so the element-type admission mirrors
         * recv()'s exactly: a concrete element (an unannotated `Chan()`'s
         * `any` element is a type error, same message as send()/recv()) that
         * crosses the task boundary (chan_elem_boundary_ok, the shared
         * admission all four channel sites funnel through). See this
         * function's own doc for why @p allow_chan exists — a comprehension
         * refuses here, a `for` statement does not. */
        if (!allow_chan) {
            /* Written to fit VELO_LANG_EVAL_ERROR_MAX (160) WHOLE — see
             * vm.c's CHAN_SEND diagnostic for why a truncated message is
             * worse than a terse one; measured, not eyeballed. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "a channel iterates only as a `for msg in ch:` "
                    "statement, not a comprehension — its messages are "
                    "pulled lazily by a parking recv");
            return scalar(TY_ANY);
        }
        if (chan_is_request(it)) {
            /* A pulled call would owe a reply the loop has no statement to
             * give at the right moment; the request channel's loop is the
             * explicit `while True: req = recv(ch) ... reply(ch, r)`. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "a request channel does not iterate — take each call with "
                    "recv(ch) and answer it with reply(ch, v)");
            return scalar(TY_ANY);
        }
        type_t et = deref_or_any(it.elem);
        if (et.kind == TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "%s a channel with a concrete element type — annotate it "
                    "(Chan[int], Chan[str], Chan[Point], …)",
                    what);
            return scalar(TY_ANY);
        }
        if (!chan_elem_boundary_ok(tc, et, at)) {
            return scalar(TY_ANY);
        }
        return et;
    }
    default: {
        char hbuf[160];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s a list, tuple, range, string, bytes, set, dict, or a "
                "struct with __iter__ ('@derive[iter]'), got %s%s",
                what, tn(it), tc_optional_hint_if(it, NULL, hbuf, sizeof hbuf));
        return scalar(TY_ANY);
    }
    }
}

/* Record a backend hint on a node (an ATTR's resolved field index). The AST is
 * a mutable resource the caller owns; the pass otherwise reads it, so the write
 * is localised here rather than shedding const across every checker signature.
 */
void
annotate(const velo_ast_node_t *node, int32_t aux)
{
    ((velo_ast_node_t *)node)->aux = aux;
}

/* Record a plain-name CALL's resolved kind on its aux for the C backend — only
 * during the recording check (velo_lang_typecheck_types); the interpreters
 * re-resolve names and never read a plain CALL's aux, so this stays invisible
 * to them. The node's callee is an IDENT here (past the ATTR-method /
 * func-value branches), so it cannot collide with the method-call struct index.
 */
void
record_call_kind(tc_t *tc, const velo_ast_node_t *call,
                 velo_ast_call_kind_t kind)
{
    if (tc->types != NULL) {
        ((velo_ast_node_t *)call)->aux = (int32_t)kind;
    }
}

/* @p node's spelled name means @p decl, for the compiler queries. */
void
record_named_decl(tc_t *tc, const velo_ast_node_t *node,
                  const velo_ast_node_t *decl)
{
    if (tc->types != NULL) {
        ((velo_ast_node_t *)node)->named_decl = decl;
    }
}

/* Record @p node's resolved DECLARATION — the same recording-only
 * gate as record_call_kind, and always called alongside it (or alongside the
 * equivalent bare-task-value resolution): a backend reads this back instead of
 * re-deriving the same answer by a fresh name lookup, which is what let a
 * LOCAL shadow of a task/builtin slip past codegen.
 * See @c resolved_decl's own doc (ast.h) for the exact set of sites and
 * node shapes this is written for. */
void
record_resolved_decl(tc_t *tc, const velo_ast_node_t *node,
                     const velo_ast_node_t *decl)
{
    if (tc->types != NULL) {
        ((velo_ast_node_t *)node)->resolved_decl = decl;
    }
}
