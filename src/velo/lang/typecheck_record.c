/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_record.c
 * @brief The checker's recorded types: the projection of a checked type onto
 * the public velo_lang_type_t descriptor, its stamp on an AST node, and the
 * descriptor arena (velo_lang_typeinfo_t) that owns them. Split out of
 * typecheck.c; the seam is typecheck_internal.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/typecheck_internal.h"

/* Project the checker's internal kind to the public one. An explicit switch (no
 * default) so adding/removing a ty_kind_t member trips -Wswitch rather than
 * silently mis-projecting. */
static velo_lang_type_kind_t
project_kind(ty_kind_t k)
{
    switch (k) {
    case TY_ANY:
        return VELO_LT_ANY;
    case TY_INT:
        return VELO_LT_INT;
    case TY_FLOAT:
        return VELO_LT_FLOAT;
    case TY_BOOL:
        return VELO_LT_BOOL;
    case TY_CHAR:
        return VELO_LT_CHAR;
    case TY_NONE:
        return VELO_LT_NONE;
    case TY_LIST:
        return VELO_LT_LIST;
    case TY_FUTURE:
        return VELO_LT_FUTURE;
    case TY_STRUCT:
        return VELO_LT_STRUCT;
    case TY_STRING:
        return VELO_LT_STRING;
    case TY_PROTOCOL:
        return VELO_LT_PROTOCOL;
    case TY_DICT:
        return VELO_LT_DICT;
    case TY_SET:
        return VELO_LT_SET;
    case TY_ENUM:
        return VELO_LT_ENUM;
    case TY_CHAN:
        return VELO_LT_CHAN;
    case TY_TUPLE:
        return VELO_LT_TUPLE;
    case TY_RANGE:
        return VELO_LT_RANGE;
    case TY_FILE:
        return VELO_LT_FILE;
    case TY_SOCKET:
        return VELO_LT_SOCKET;
    case TY_FUNC:
        return VELO_LT_FUNC;
    case TY_VAR:
        return VELO_LT_VAR;
    case TY_SUM:
        return VELO_LT_SUM;
    case TY_ERRUNION:
        return VELO_LT_ERRUNION;
    case TY_ARRAY:
        return VELO_LT_ARRAY;
    case TY_BYTES:
        return VELO_LT_BYTES;
    case TY_SHARED_DICT:
        return VELO_LT_SHARED_DICT;
    case TY_SERVED_DICT:
        return VELO_LT_SERVED_DICT;
    case TY_SHARED_SET:
        return VELO_LT_SHARED_SET;
    case TY_SHARED_LIST:
        return VELO_LT_SHARED_LIST;
    case TY_OPTIONAL:
        return VELO_LT_OPTIONAL;
    }
    return VELO_LT_ANY;
}

/* @ref tc_project_kind (typecheck_internal.h). */
velo_lang_type_kind_t
tc_project_kind(ty_kind_t k)
{
    return project_kind(k);
}

/* @ref tc_cross_row_of (typecheck_internal.h). */
velo_lang_cross_row_t
tc_cross_row_of(type_t t)
{
    while (t.kind == TY_OPTIONAL && t.elem != NULL) {
        t = *t.elem;
    }
    return velo_lang_cross_row_of(project_kind(t.kind));
}

/* Record @p t as @p node's resolved type (projected to the public descriptor)
 * when type recording is on. kind + a struct's decl are populated, and the
 * element/key types are DEEP-COPIED (recursively) into this arena —
 * t.elem/t.key point into tc.type_pool, which is freed before codegen runs, so
 * the pointers cannot be shared. */

/* Allocate + append a blank descriptor in the typeinfo arena, or NULL on OOM.
 */
static velo_lang_type_t *
ti_new(velo_lang_typeinfo_t *ti)
{
    if (ti->count == ti->cap) {
        size_t ncap = ti->cap == 0 ? 64 : ti->cap * 2;
        velo_lang_type_t **grown = (velo_lang_type_t **)realloc(
            (void *)ti->items, ncap * sizeof(velo_lang_type_t *));
        if (grown == NULL) {
            return NULL;
        }
        ti->items = grown;
        ti->cap = ncap;
    }
    velo_lang_type_t *d = calloc(1, sizeof *d);
    if (d == NULL) {
        return NULL;
    }
    ti->items[ti->count++] = d;
    return d;
}

/* Deep-copy an internal type into the typeinfo arena, recursively projecting
 * the element/key types (a list/set/tuple element, a dict key+value). NULL on
 * OOM (best-effort: a missing rtype just falls the backend to boxed).
 * Terminates — container elem/key bottom out at a scalar/struct, and a struct
 * is projected by its decl pointer, not by recursing into its fields. */
static const velo_lang_type_t *
project_type(velo_lang_typeinfo_t *ti, type_t t)
{
    velo_lang_type_t *d = ti_new(ti);
    if (d == NULL) {
        return NULL;
    }
    /* A pointer payload's optional is the payload's own descriptor, marked
     * (docs/optional-design.md DEC-OPT-4 (a)). */
    if (t.kind == TY_OPTIONAL && t.elem != NULL &&
        tc_opt_rides_null_niche(*t.elem)) {
        t = *t.elem;
        d->nullable = true;
    }
    d->kind = project_kind(t.kind);
    d->sdecl = t.sdecl;
    d->refine = t.refine;
    /* The array/tensor family's identity-bearing parameters. The dtype is
     * copied unconditionally rather than under a kind test (it is zero for
     * every other kind and ti_new calloc's, so this is a no-op there — one
     * line that cannot be forgotten beats a branch that can); the SHAPE has to
     * be allocated, so it is under the kind test and degrades to an
     * ndim-0 descriptor on OOM, which every reader treats as "not an array"
     * and therefore declines rather than mis-shapes. */
    d->dtype = (uint8_t)t.dtype;
    d->device = t.device; /* same unconditional-copy reasoning as the dtype */
    if (t.kind == TY_ARRAY && t.ndim > 0) {
        int64_t *dv = (int64_t *)malloc((size_t)t.ndim * sizeof *dv);
        if (dv != NULL) {
            for (uint8_t i = 0; i < t.ndim; i++) {
                dv[i] = t.dims[i];
            }
            if (ti->ndims_pool == ti->dims_pool_cap) {
                size_t ncap =
                    ti->dims_pool_cap == 0 ? 16 : ti->dims_pool_cap * 2;
                int64_t **grown = (int64_t **)realloc((void *)ti->dims_pool,
                                                      ncap * sizeof(*grown));
                if (grown == NULL) {
                    free(dv);
                    return d;
                }
                ti->dims_pool = grown;
                ti->dims_pool_cap = ncap;
            }
            ti->dims_pool[ti->ndims_pool++] = dv;
            d->dims = dv;
            d->ndim = t.ndim;
        }
    }
    d->elem = t.elem != NULL ? project_type(ti, *t.elem) : NULL;
    d->key = t.key != NULL ? project_type(ti, *t.key) : NULL;
    /* A FUNCTION type persists its SIGNATURE: `elems` /
     * `nelems` are the parameter types in order, `elem` the return type --
     * the tuple's own vector, reused, so every reader that already walks a
     * recorded type's positions (velo_lang_type_eq, the printers) sees a
     * signature without a new field. The native backend spells its typed
     * per-signature ABI from exactly these (fn_type_native / the
     * velo_cgfn_ typedefs); an opaque `Func` (sig == NULL) stays elems-less
     * and declines there. The VM never reads them (the checker verified the
     * call; the layout is all it needs). */
    if (t.kind == TY_FUNC && t.sig != NULL) {
        d->elem = project_type(ti, t.sig->ret);
        d->effects = t.sig->effects;
        d->mut_params = t.sig->mut_params;
    }
    const bool fn_sig = t.kind == TY_FUNC && t.sig != NULL;
    const uint32_t nvec = fn_sig ? (uint32_t)t.sig->nparams : t.nelems;
    const bool has_vec =
        fn_sig ? true : (t.kind == TY_TUPLE && t.elems != NULL && nvec > 0);
    if (has_vec && nvec > 0) {
        const velo_lang_type_t **arr =
            (const velo_lang_type_t **)malloc(nvec * sizeof(*arr));
        if (arr == NULL) {
            return d; /* best-effort: an elems-less tuple just declines */
        }
        for (uint32_t i = 0; i < nvec; i++) {
            if (fn_sig) {
                arr[i] = project_type(ti, t.sig->params[i]);
            } else {
                arr[i] =
                    t.elems[i] != NULL ? project_type(ti, *t.elems[i]) : NULL;
            }
        }
        if (ti->narrs == ti->arrs_cap) {
            size_t ncap = ti->arrs_cap == 0 ? 16 : ti->arrs_cap * 2;
            const velo_lang_type_t ***grown =
                (const velo_lang_type_t ***)realloc((void *)ti->arrs,
                                                    ncap * sizeof(*grown));
            if (grown == NULL) {
                free((void *)arr);
                return d;
            }
            ti->arrs = grown;
            ti->arrs_cap = ncap;
        }
        ti->arrs[ti->narrs++] = arr;
        d->elems = arr;
        d->nelems = nvec;
    }
    return d;
}

void
record_node_type(tc_t *tc, const velo_ast_node_t *node, type_t t)
{
    if (tc->types == NULL) {
        return;
    }
    /* An INFERRED nested optional (`[x]`, `Box(x)`, `(x, 1)` of an
     * `x: int | None`) is refused where it is minted, as an annotation's
     * is; a function value's signature has its own refusal. */
    if (t.kind != TY_FUNC && tc_refuse_nested_optional(tc, node, &t)) {
        return;
    }
    const velo_lang_type_t *d = project_type(tc->types, t);
    if (d != NULL) {
        ((velo_ast_node_t *)node)->rtype = d;
    }
}

/* @ref tc_retire_node (typecheck_internal.h). */
void
tc_retire_node(tc_t *tc, velo_ast_node_t *n)
{
    if (tc->nretired == tc->retired_cap) {
        size_t cap = tc->retired_cap == 0 ? 8 : tc->retired_cap * 2;
        velo_ast_node_t **g =
            (velo_ast_node_t **)realloc((void *)tc->retired, cap * sizeof *g);
        if (g == NULL) {
            /* Leaked, not freed: flow facts may still name a node in it. */
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
            return;
        }
        tc->retired = g;
        tc->retired_cap = cap;
    }
    tc->retired[tc->nretired++] = n;
}

void
velo_lang_typeinfo_free(velo_lang_typeinfo_t *types)
{
    if (types == NULL) {
        return;
    }
    for (size_t i = 0; i < types->count; i++) {
        free(types->items[i]);
    }
    free((void *)types->items);
    for (size_t i = 0; i < types->narrs; i++) {
        free((void *)types->arrs[i]);
    }
    free((void *)types->arrs);
    for (size_t i = 0; i < types->ndims_pool; i++) {
        free(types->dims_pool[i]);
    }
    free((void *)types->dims_pool);
    free(types);
}
