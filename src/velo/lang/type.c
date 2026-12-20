/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file type.c
 * @brief Shared operations on the resolved static-type descriptor (type.h).
 */
#include "velo/lang/type.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool
velo_lang_type_has_dim_var(const velo_lang_type_t *t)
{
    if (t == NULL || t->kind != VELO_LT_ARRAY || t->dims == NULL) {
        return false;
    }
    for (uint8_t i = 0; i < t->ndim; i++) {
        if (VELO_LT_DIM_IS_VAR(t->dims[i])) {
            return true;
        }
    }
    return false;
}

bool
velo_lang_type_eq(const velo_lang_type_t *a, const velo_lang_type_t *b)
{
    if (a == b) {
        return true;
    }
    if (a == NULL || b == NULL || a->kind != b->kind || a->sdecl != b->sdecl ||
        a->nullable != b->nullable) {
        return false;
    }
    if (a->kind == VELO_LT_ARRAY) {
        /* An array/tensor's identity is its STORAGE FORMAT and its SHAPE —
         * rank included: `Array[F32, 8]`, `Array[F32, 9]`, `Array[F32]` and
         * `Tensor[F32, [2, 4]]` are four types, not one with four
         * annotations. elem/key are NULL for an array, so falling through would
         * have compared two empty slots and called every array equal to every
         * other.
         *
         * STRICT IN BOTH DIRECTIONS, AND IT STAYS STRICT UNDER DEC-49-WIDEN.
         * `Array[F32, 8]` now ASSIGNS into `Array[F32]` (typecheck_types.c's
         * tensor_widens_to), and this function must not follow: a widening is a
         * question about a value flowing into a slot, while this one is asked
         * where two types must BE the same — a generic binding conflict
         * (compiler.c), a C-token dedup and a local's identity (codegen.c).
         * Answering true for a pair that merely widens would make one C
         * variable out of two locals of different shape, and would let two
         * calls binding `T` to different lengths agree. One-directional there,
         * an equivalence here; the asymmetry is the design, not an oversight.
         *
         * AND IT IS WHAT MAKES THE UNIFICATION REAL. `Array[F32, 8]` and
         * `Tensor[F32, [8]]` produce the SAME descriptor — dtype F32, ndim 1,
         * dims {8} — so this answers true and there is no conversion, no
         * coercion and no second optimizer path to keep in step. The two
         * spellings differ only in which one a diagnostic prints back
         * (typecheck_types_diag.c's tn(): `Array` at rank 1, `Tensor` above
         * it).
         *
         * THE DEVICE IS PART OF THAT IDENTITY TOO. It reads
         * as a dead term today and is deliberately written anyway: `host` is
         * the only value the bracket admits, so the two sides cannot differ
         * until a device backend lands — but the alternative is a descriptor
         * field that equality does not consult, which is the shape a later
         * phase silently inherits. It is an EQUALITY term rather than a
         * widening one for the reason the paragraph above gives about shape:
         * a host<->device move copies the whole block, so it is an explicit
         * conversion, never an assignment (docs/tensor-design.md T6). */
        if (a->dtype != b->dtype || a->ndim != b->ndim ||
            a->device != b->device) {
            return false;
        }
        for (uint8_t i = 0; i < a->ndim; i++) {
            if (a->dims == NULL || b->dims == NULL ||
                a->dims[i] != b->dims[i]) {
                return false;
            }
        }
        return true;
    }
    if (a->kind == VELO_LT_FUNC) {
        /* A function type is its SIGNATURE: the parameter
         * vector (`elems`) and the return (`elem`), position by position. An
         * opaque `Func` carries neither and equals only another one. */
        if (a->nelems != b->nelems || !velo_lang_type_eq(a->elem, b->elem)) {
            return false;
        }
        for (uint32_t i = 0; i < a->nelems; i++) {
            const velo_lang_type_t *ea = a->elems != NULL ? a->elems[i] : NULL;
            const velo_lang_type_t *eb = b->elems != NULL ? b->elems[i] : NULL;
            if (!velo_lang_type_eq(ea, eb)) {
                return false;
            }
        }
        return true;
    }
    if (a->kind == VELO_LT_TUPLE) {
        /* Arity is part of a tuple's type, and two uniform tuples of the same
         * element still differ by arity — so the per-position vector, not the
         * shared elem, is the authority here. */
        if (a->nelems != b->nelems) {
            return false;
        }
        if (a->nelems == 0) {
            /* Degraded (error-recovery) tuples carry no vector: compare the
             * uniform elem so two different degraded tuples stay unequal. */
            return velo_lang_type_eq(a->elem, b->elem);
        }
        for (uint32_t i = 0; i < a->nelems; i++) {
            const velo_lang_type_t *ea = a->elems != NULL ? a->elems[i] : NULL;
            const velo_lang_type_t *eb = b->elems != NULL ? b->elems[i] : NULL;
            if (!velo_lang_type_eq(ea, eb)) {
                return false;
            }
        }
        return true;
    }
    return velo_lang_type_eq(a->elem, b->elem) &&
           velo_lang_type_eq(a->key, b->key);
}

bool
velo_lang_type_absorbs_none(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_OPTIONAL:
    case VELO_LT_STRUCT:
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL:
        return true;
    default:
        return t->nullable || velo_lang_type_rides_null_niche(t);
    }
}

bool
velo_lang_type_rides_null_niche(const velo_lang_type_t *t)
{
    if (t == NULL || t->nullable) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_LIST:
    case VELO_LT_DICT:
    case VELO_LT_SET:
        return true;
    case VELO_LT_TUPLE:
        return t->elem != NULL; /* uniform: a list on both backends */
    default:
        return false;
    }
}

uint32_t
velo_lang_type_value_count(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return 0; /* UNKNOWN, not an arity — see the header. */
    }
    /* `nelems` alone, deliberately: a tuple carries its arity whether it
     * lowers as a by-value struct or (uniform) as a list, and the whole point
     * of this accessor is to be right where the representation is not. A
     * degraded/untyped tuple has no positions to count and is one value. */
    if (t->kind == VELO_LT_TUPLE && t->nelems > 0) {
        return t->nelems;
    }
    return 1;
}
