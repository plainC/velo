/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgcarry.h
 * @brief The emitted C's CARRIED `str` / `bytes` values (escape.h's
 *        velo_lang_scope_carry_t): a rewind of a loop pass copies the values
 *        it would free out before it and back in after it, above a carry
 *        floor the loop keeps, so a value no later pass replaces is copied
 *        once, not once a pass.
 *
 * cgobj.h includes this header at its end.
 */

#ifndef VELO_LANG_CGCARRY_H
#define VELO_LANG_CGCARRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"            /* velo_arena_t, mark, rewind */
#include "velo/lang/cgobj.h"       /* velo_cgstr_dup */
#include "velo/lang/cgstr.h"       /* velo_cgstr */
#include "velo/lang/region_pool.h" /* a carry out of a pass's regions */
#include "velo/types.h"            /* velo_arena_mark_t */

/* A CARRIED binding's value held outside the arena across a loop pass's
 * rewind (escape.h's velo_lang_scope_carry_t): out before the rewind, back
 * into the arena after it. */
typedef struct velo_cgstr_carry {
    char *velo__bytes; /* malloc'd; NULL for a None or a failed copy */
    int64_t velo__len;
    velo_cgstr *velo__keep; /* a value the rewind does not free, or NULL */
    bool velo__none;
} velo_cgstr_carry;
/* Does a rewind to @p velo__mark free @p velo__p? By position, not order:
 * the chunk behind can lie before the mark; spares past current are empty. */
static inline bool
velo_cgarena_since(const velo_arena_t *velo__arena,
                   velo_arena_mark_t velo__mark, const void *velo__p)
{
    const char *velo__c = (const char *)velo__p;
    const velo_arena_chunk_t *velo__k = velo__arena->first;
    if (velo__mark.chunk != NULL) {
        if (velo__c >= velo__mark.chunk->base + velo__mark.offset &&
            velo__c < velo__mark.chunk->cur) {
            return true;
        }
        if (velo__mark.chunk == velo__arena->current) {
            return false;
        }
        velo__k = velo__mark.chunk->next;
    }
    for (; velo__k != NULL; velo__k = velo__k->next) {
        if (velo__c >= velo__k->base && velo__c < velo__k->cur) {
            return true;
        }
        if (velo__k == velo__arena->current) {
            break;
        }
    }
    return false;
}
/* Copy @p velo__s out when a rewind to @p velo__mark (and of a non-NULL
 * @p velo__regions to @p velo__rmark) frees its header or its bytes (they can
 * lie apart), else keep it. A copy that cannot be made clears @p *velo__ok
 * (the caller then skips the rewind and drops every carry). */
static inline velo_cgstr_carry
velo_cgstr_carry_out(velo_cgstr *velo__s, const velo_arena_t *velo__arena,
                     velo_arena_mark_t velo__mark,
                     const velo_lang_region_pool_t *velo__regions,
                     size_t velo__rmark, bool *velo__ok)
{
    velo_cgstr_carry velo__c = {NULL, 0, NULL, velo__s == NULL};
    if (velo__s == NULL) {
        return velo__c;
    }
    if (!velo_cgarena_since(velo__arena, velo__mark, velo__s) &&
        !velo_cgarena_since(velo__arena, velo__mark, velo__s->velo__bytes) &&
        !velo_lang_region_pool_since(velo__regions, velo__rmark, velo__s) &&
        !velo_lang_region_pool_since(velo__regions, velo__rmark,
                                     velo__s->velo__bytes)) {
        velo__c.velo__keep = velo__s;
        return velo__c;
    }
    velo__c.velo__len = velo__s->velo__len;
    velo__c.velo__bytes = (char *)malloc((size_t)velo__s->velo__len + 1);
    if (velo__c.velo__bytes == NULL) {
        *velo__ok = false;
        return velo__c;
    }
    if (velo__s->velo__len > 0) {
        memcpy(velo__c.velo__bytes, velo__s->velo__bytes,
               (size_t)velo__s->velo__len);
    }
    return velo__c;
}
/* The carried value back in @p velo__arena, after the rewind; frees the
 * held copy. */
static inline velo_cgstr *
velo_cgstr_carry_in(velo_arena_t *velo__arena, velo_cgstr_carry *velo__c)
{
    if (velo__c->velo__none) {
        return NULL;
    }
    if (velo__c->velo__keep != NULL) {
        return velo__c->velo__keep;
    }
    velo_cgstr velo__tmp = {velo__c->velo__bytes, velo__c->velo__len};
    velo_cgstr *velo__r = velo_cgstr_dup(velo__arena, &velo__tmp);
    free(velo__c->velo__bytes);
    velo__c->velo__bytes = NULL;
    return velo__r;
}
/* A carry whose rewind did not run: free the held copy. */
static inline void
velo_cgstr_carry_drop(velo_cgstr_carry *velo__c)
{
    free(velo__c->velo__bytes);
    velo__c->velo__bytes = NULL;
}

/* The most values one velo_cgstr_carry_rewind carries (a loop's carries are
 * fewer: escape.h's VELO_LANG_SCOPE_MAX_CARRY). */
#define VELO_CGSTR_CARRY_MAX 8

/* Does a rewind to @p velo__mark (and of a non-NULL @p velo__regions to
 * @p velo__rmark) free any part of @p velo__s? */
static inline bool
velo_cgstr_carry_frees(const velo_cgstr *velo__s,
                       const velo_arena_t *velo__arena,
                       velo_arena_mark_t velo__mark,
                       const velo_lang_region_pool_t *velo__regions,
                       size_t velo__rmark)
{
    return velo__s != NULL &&
           (velo_cgarena_since(velo__arena, velo__mark, velo__s) ||
            velo_cgarena_since(velo__arena, velo__mark, velo__s->velo__bytes) ||
            velo_lang_region_pool_since(velo__regions, velo__rmark, velo__s) ||
            velo_lang_region_pool_since(velo__regions, velo__rmark,
                                        velo__s->velo__bytes));
}

/* One rewind of a loop pass that carries the @p velo__n values @p velo__vals
 * point at, its arena to the loop's mark @p velo__mark (and a non-NULL
 * @p velo__regions to @p velo__rmark). @p velo__floor is the loop's CARRY
 * FLOOR, the mark itself at the loop's entry: the copies the last carrying
 * rewind made lie between the two and nothing else does. A pass that left
 * every value where a rewind to the floor keeps it (no replacement, or one
 * from before the marks) rewinds to the floor and copies nothing. Otherwise
 * each value the rewind to the mark frees is copied out, the arena rewinds
 * to the mark, the copies are minted again and the floor moves past them.
 * A copy that cannot be made skips the rewind (false): every value stays
 * live. */
static inline bool
velo_cgstr_carry_rewind(velo_arena_t *velo__arena,
                        velo_arena_mark_t *velo__floor,
                        velo_arena_mark_t velo__mark,
                        velo_lang_region_pool_t *velo__regions,
                        size_t velo__rmark, velo_cgstr **const *velo__vals,
                        size_t velo__n)
{
    if (velo__n > VELO_CGSTR_CARRY_MAX) {
        return false;
    }
    bool velo__moved = false;
    for (size_t velo__i = 0; velo__i < velo__n && !velo__moved; velo__i++) {
        velo__moved =
            velo_cgstr_carry_frees(*velo__vals[velo__i], velo__arena,
                                   *velo__floor, velo__regions, velo__rmark);
    }
    if (!velo__moved) {
        velo_arena_rewind(velo__arena, *velo__floor);
        if (velo__regions != NULL) {
            velo_lang_region_pool_rewind(velo__regions, velo__rmark);
        }
        return true;
    }
    velo_cgstr_carry velo__c[VELO_CGSTR_CARRY_MAX];
    bool velo__ok = true;
    for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
        velo__c[velo__i] =
            velo_cgstr_carry_out(*velo__vals[velo__i], velo__arena, velo__mark,
                                 velo__regions, velo__rmark, &velo__ok);
    }
    if (!velo__ok) {
        for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
            velo_cgstr_carry_drop(&velo__c[velo__i]);
        }
        return false;
    }
    velo_arena_rewind(velo__arena, velo__mark);
    if (velo__regions != NULL) {
        velo_lang_region_pool_rewind(velo__regions, velo__rmark);
    }
    for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
        *velo__vals[velo__i] =
            velo_cgstr_carry_in(velo__arena, &velo__c[velo__i]);
    }
    *velo__floor = velo_arena_mark(velo__arena);
    return true;
}

#endif /* VELO_LANG_CGCARRY_H */
