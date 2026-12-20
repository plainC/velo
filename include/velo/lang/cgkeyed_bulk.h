/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgkeyed_bulk.h
 * @brief The Set algebra both backends run (`|` `&` `-` `^`, their in-place
 *        forms, and the subset tests) and the Dict merge (`|`, `|=`,
 *        `update`), written ONCE over the keyed bodies of cgkeyed.h so the VM
 *        natives and the emitted C cannot disagree.
 *
 * Every operand is a keyed set body (a List source is first collected into
 * one, velo_cgkeyed_bulk_collect). A probe of one body for another's member
 * reuses the member's CACHED hash, so `__hash__` never runs here and `__eq__`
 * runs as cgkeyed.h's count rule says, in the operand's insertion order.
 * Orders: `a | b` is a's members then b's new ones; `a & b` and `a - b` keep
 * a's order; `a ^ b` is a's survivors then b's members a lacked. Each in-place
 * form tolerates @p dst == @p src (`s |= s`, `s -= s`). A FAULTED return means
 * an ops callback failed (its ctx says why); every probe of a call runs before
 * its first change, so a fault leaves the destination as it was. An OOM
 * leaves no half-written member.
 *
 * A Dict is a keyed body of keys plus a value column of 8-byte slots
 * (velo_cgkeyed_col). A merge overwrites the value of a key the destination
 * holds and appends a new key in the source's order, so the right side wins
 * and `a | b` is a's keys then b's new ones. A value slot moves through the
 * caller's velo_cgkeyed_bulk_xfer (the VM re-mints a cell value in the
 * destination's arena; the emitted C's slots move as they are).
 */

#ifndef VELO_LANG_CGKEYED_BULK_H
#define VELO_LANG_CGKEYED_BULK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"        /* velo_arena_t */
#include "velo/lang/cgkeyed.h" /* velo_list_i64, velo_cgkeyed_* */

/** What a Set algebra call returns (the emitted C's velo_cgset_bulk). */
typedef enum velo_cgkeyed_bulk_form {
    VELO_CGKEYED_BULK_NEW,    /**< a new set (`a | b`, `a.union(b)`) */
    VELO_CGKEYED_BULK_UPDATE, /**< the first operand, changed in place */
    VELO_CGKEYED_BULK_TEST    /**< a bool (`a.issubset(b)`) */
} velo_cgkeyed_bulk_form;

/** The in-place operator velo_cgkeyed_bulk_apply runs on its destination. */
typedef enum velo_cgkeyed_bulk_op {
    VELO_CGKEYED_BULK_UNION,     /**< `dst |= src` */
    VELO_CGKEYED_BULK_INTERSECT, /**< `dst &= src` */
    VELO_CGKEYED_BULK_DIFF,      /**< `dst -= src` */
    VELO_CGKEYED_BULK_SYMDIFF    /**< `dst ^= src` */
} velo_cgkeyed_bulk_op;

/** The test velo_cgkeyed_bulk_test answers about `a` and `b`. */
typedef enum velo_cgkeyed_bulk_test_op {
    VELO_CGKEYED_BULK_SUBSET,   /**< every member of a is in b */
    VELO_CGKEYED_BULK_SUPERSET, /**< every member of b is in a */
    VELO_CGKEYED_BULK_DISJOINT  /**< no member of a is in b */
} velo_cgkeyed_bulk_test_op;

/** Add @p velo__n slots of @p velo__items to @p velo__dst in order, each a
 *  plain add (one `__hash__` per item): how a List source becomes a set. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk_collect(velo_arena_t *velo__arena, velo_list_i64 *velo__dst,
                          const int64_t *velo__items, int64_t velo__n,
                          const velo_cgkeyed_ops *velo__o)
{
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        int64_t velo__at = -1;
        velo_cgkeyed_rc velo__rc =
            velo_cgkeyed_add(velo__arena, velo__dst, velo__items[velo__i],
                             velo__o, (velo_cgkeyed_col *)0, &velo__at);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
    }
    return VELO_CGKEYED_OK;
}

/* Keep the members of @p velo__dst whose presence in @p velo__src equals
 * @p velo__keep_present, in order. Two passes: every probe runs before any
 * slot moves, so a faulting `__eq__` leaves @p velo__dst untouched; then one
 * compaction, reindex and version bump when any member left. The keep marks
 * live in @p velo__scratch. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk__filter(velo_arena_t *velo__scratch, velo_list_i64 *velo__dst,
                          const velo_list_i64 *velo__src,
                          bool velo__keep_present,
                          const velo_cgkeyed_ops *velo__o)
{
    int64_t velo__len = velo__dst->velo__len;
    if (velo__len == 0) {
        return VELO_CGKEYED_OK;
    }
    /* A body whose hashes or index are missing at len > 0 (never one these
     * functions built) is refused, untouched: a total-function guard, not a
     * contract. */
    if (velo__dst->velo__index == NULL || velo__dst->velo__hashes == NULL) {
        return VELO_CGKEYED_OOM;
    }
    bool *velo__keep =
        (bool *)velo_arena_alloc(velo__scratch, (size_t)velo__len);
    if (velo__keep == NULL) {
        return VELO_CGKEYED_OOM;
    }
    int64_t velo__kept = 0;
    for (int64_t velo__i = 0; velo__i < velo__len; velo__i++) {
        int64_t velo__at = -1;
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_find_h(
            velo__src, velo__dst->velo__items[velo__i],
            velo__dst->velo__hashes[velo__i], velo__o, &velo__at);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
        velo__keep[velo__i] = (velo__at >= 0) == velo__keep_present;
        velo__kept += velo__keep[velo__i] ? 1 : 0;
    }
    if (velo__kept == velo__len) {
        return VELO_CGKEYED_OK;
    }
    /* A sparse index (the body once grew far past what it holds): empty only
     * the live entries' slots before the compaction moves their hashes, and
     * place the kept ones back, so the cost is the members, not the
     * capacity. */
    bool velo__sparse = velo__len * 8 <= velo__dst->velo__index_cap;
    if (velo__sparse) {
        int64_t velo__off = *velo_cgkeyed_off_at(velo__dst->velo__index);
        for (int64_t velo__e = 0; velo__e < velo__len; velo__e++) {
            velo__dst->velo__index[velo_cgkeyed__slot_of(
                velo__dst, velo__dst->velo__hashes[velo__e],
                velo__e + velo__off)] = -1;
        }
    }
    int64_t velo__w = 0;
    for (int64_t velo__i = 0; velo__i < velo__len; velo__i++) {
        if (velo__keep[velo__i]) {
            velo__dst->velo__items[velo__w] = velo__dst->velo__items[velo__i];
            velo__dst->velo__hashes[velo__w] = velo__dst->velo__hashes[velo__i];
            velo__w++;
        }
    }
    velo__dst->velo__len = velo__w;
    if (velo__sparse) {
        *velo_cgkeyed_off_at(velo__dst->velo__index) = 0;
        for (int64_t velo__i = 0; velo__i < velo__w; velo__i++) {
            (void)velo_cgkeyed__place(velo__dst->velo__index,
                                      velo__dst->velo__index_cap,
                                      velo__dst->velo__hashes, velo__i);
        }
    } else {
        velo_cgkeyed__reindex(velo__dst->velo__index,
                              velo__dst->velo__index_cap,
                              velo__dst->velo__hashes, velo__w);
    }
    velo_cgkeyed__bump(velo__dst->velo__index);
    return VELO_CGKEYED_OK;
}

/* Empty @p velo__dst (`s -= s`, `s ^= s`): velo_cgkeyed_clear, which costs the
 * members when they are few against the index. */
static inline void
velo_cgkeyed_bulk__clear(velo_list_i64 *velo__dst)
{
    velo_cgkeyed_clear(velo__dst);
}

/** Run @p velo__op on @p velo__dst with the set body @p velo__src (which may
 *  be @p velo__dst itself). @p velo__arena grows @p velo__dst; the working
 *  arrays go in @p velo__scratch, which the caller resets or finishes. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk_apply(velo_arena_t *velo__arena, velo_arena_t *velo__scratch,
                        velo_list_i64 *velo__dst,
                        const velo_list_i64 *velo__src,
                        velo_cgkeyed_bulk_op velo__op,
                        const velo_cgkeyed_ops *velo__o)
{
    int64_t velo__n = velo__src->velo__len;
    if (velo__dst == velo__src) {
        if (velo__op == VELO_CGKEYED_BULK_DIFF ||
            velo__op == VELO_CGKEYED_BULK_SYMDIFF) {
            velo_cgkeyed_bulk__clear(velo__dst);
        }
        return VELO_CGKEYED_OK;
    }
    if (velo__op == VELO_CGKEYED_BULK_INTERSECT ||
        velo__op == VELO_CGKEYED_BULK_DIFF) {
        return velo_cgkeyed_bulk__filter(
            velo__scratch, velo__dst, velo__src,
            velo__op == VELO_CGKEYED_BULK_INTERSECT, velo__o);
    }
    /* The members of src that dst lacks, by position, read before dst
     * changes (a `^` removes from dst first). */
    int64_t *velo__new = (int64_t *)0;
    int64_t velo__k = 0;
    if (velo__n > 0) {
        velo__new = (int64_t *)velo_arena_alloc(
            velo__scratch, (size_t)velo__n * sizeof(int64_t));
        if (velo__new == NULL) {
            return VELO_CGKEYED_OOM;
        }
    }
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        int64_t velo__at = -1;
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_find_h(
            velo__dst, velo__src->velo__items[velo__i],
            velo__src->velo__hashes[velo__i], velo__o, &velo__at);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
        if (velo__at < 0) {
            velo__new[velo__k++] = velo__i;
        }
    }
    if (velo__op == VELO_CGKEYED_BULK_SYMDIFF) {
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_bulk__filter(
            velo__scratch, velo__dst, velo__src, false, velo__o);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
    }
    for (int64_t velo__j = 0; velo__j < velo__k; velo__j++) {
        int64_t velo__i = velo__new[velo__j];
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_append_hashed(
            velo__arena, velo__dst, velo__src->velo__items[velo__i],
            velo__src->velo__hashes[velo__i], (velo_cgkeyed_col *)0);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
    }
    return VELO_CGKEYED_OK;
}

/** Answer @p velo__op about the set bodies @p velo__a and @p velo__b in
 *  @p velo__out. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk_test(const velo_list_i64 *velo__a,
                       const velo_list_i64 *velo__b,
                       velo_cgkeyed_bulk_test_op velo__op,
                       const velo_cgkeyed_ops *velo__o, bool *velo__out)
{
    const velo_list_i64 *velo__walk =
        velo__op == VELO_CGKEYED_BULK_SUPERSET ? velo__b : velo__a;
    const velo_list_i64 *velo__probe =
        velo__op == VELO_CGKEYED_BULK_SUPERSET ? velo__a : velo__b;
    bool velo__want = velo__op != VELO_CGKEYED_BULK_DISJOINT;
    *velo__out = true;
    for (int64_t velo__i = 0; velo__i < velo__walk->velo__len; velo__i++) {
        int64_t velo__at = -1;
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_find_h(
            velo__probe, velo__walk->velo__items[velo__i],
            velo__walk->velo__hashes[velo__i], velo__o, &velo__at);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
        if ((velo__at >= 0) != velo__want) {
            *velo__out = false;
            return VELO_CGKEYED_OK;
        }
    }
    return VELO_CGKEYED_OK;
}

/** How a Dict merge moves one value slot from its source into the
 *  destination's column: @c velo__fn writes the destination's slot for
 *  @p velo__slot, false on OOM. A NULL record moves the slot as it is. */
typedef struct velo_cgkeyed_bulk_xfer {
    bool (*velo__fn)(void *velo__ctx, int64_t velo__slot, int64_t *velo__out);
    void *velo__ctx;
} velo_cgkeyed_bulk_xfer;

/* The destination slot of source value @p velo__slot (velo_cgkeyed_bulk_xfer).
 */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk__xfer(const velo_cgkeyed_bulk_xfer *velo__x,
                        int64_t velo__slot, int64_t *velo__out)
{
    if (velo__x == NULL || velo__x->velo__fn == NULL) {
        *velo__out = velo__slot;
        return VELO_CGKEYED_OK;
    }
    return velo__x->velo__fn(velo__x->velo__ctx, velo__slot, velo__out)
               ? VELO_CGKEYED_OK
               : VELO_CGKEYED_OOM;
}

/** Store the pair (@p velo__k, @p velo__v) in the dict body @p velo__dst
 *  with value column @p velo__vals: a plain `d[k] = v` (one `__hash__`), so a
 *  later pair of an equal key wins. How a List of pairs becomes a dict. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk_collect_pair(velo_arena_t *velo__arena,
                               velo_list_i64 *velo__dst,
                               velo_cgkeyed_col *velo__vals, int64_t velo__k,
                               int64_t velo__v, const velo_cgkeyed_ops *velo__o)
{
    int64_t velo__at = -1;
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_add(velo__arena, velo__dst, velo__k,
                                                velo__o, velo__vals, &velo__at);
    /* A hit or a fresh append implies a non-empty body, so the column
     * exists; the NULL test only spells that for the analyzer. */
    if (velo__rc == VELO_CGKEYED_OK && velo__vals->velo__base != NULL) {
        ((int64_t *)velo__vals->velo__base)[velo__at] = velo__v;
    }
    return velo__rc;
}

/* Append entry @p velo__i of the source dict (@p velo__src, @p velo__svals)
 * to the destination with its cached hash, its value through @p velo__x. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk__append(velo_arena_t *velo__arena, velo_list_i64 *velo__dst,
                          velo_cgkeyed_col *velo__vals,
                          const velo_list_i64 *velo__src,
                          const int64_t *velo__svals, int64_t velo__i,
                          const velo_cgkeyed_bulk_xfer *velo__x)
{
    int64_t velo__v = 0;
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_bulk__xfer(velo__x, velo__svals[velo__i], &velo__v);
    if (velo__rc != VELO_CGKEYED_OK) {
        return velo__rc;
    }
    velo__rc = velo_cgkeyed_append_hashed(
        velo__arena, velo__dst, velo__src->velo__items[velo__i],
        velo__src->velo__hashes[velo__i], velo__vals);
    if (velo__rc == VELO_CGKEYED_OK && velo__vals->velo__base != NULL) {
        ((int64_t *)velo__vals->velo__base)[velo__dst->velo__len - 1] = velo__v;
    }
    return velo__rc;
}

/** Copy every entry of the source dict (@p velo__src, @p velo__svals) into
 *  the EMPTY destination with the cached hashes: no probe, so no `__eq__`
 *  runs (the first half of `a | b`). */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk_copy(velo_arena_t *velo__arena, velo_list_i64 *velo__dst,
                       velo_cgkeyed_col *velo__vals,
                       const velo_list_i64 *velo__src,
                       const int64_t *velo__svals,
                       const velo_cgkeyed_bulk_xfer *velo__x)
{
    /* A non-empty source has its values; the NULL test only spells that
     * for the analyzer. */
    for (int64_t velo__i = 0;
         velo__svals != NULL && velo__i < velo__src->velo__len; velo__i++) {
        velo_cgkeyed_rc velo__rc =
            velo_cgkeyed_bulk__append(velo__arena, velo__dst, velo__vals,
                                      velo__src, velo__svals, velo__i, velo__x);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
    }
    return VELO_CGKEYED_OK;
}

/** Merge the source dict (@p velo__src, @p velo__svals) into the destination
 *  (@p velo__dst, @p velo__vals), which may be the source itself: a key the
 *  destination holds takes the source's value in place, a new key is
 *  appended in the source's order. Every probe runs first (the positions go
 *  in @p velo__scratch), so a faulting `__eq__` changes nothing. */
static inline velo_cgkeyed_rc
velo_cgkeyed_bulk_merge(velo_arena_t *velo__arena, velo_arena_t *velo__scratch,
                        velo_list_i64 *velo__dst, velo_cgkeyed_col *velo__vals,
                        const velo_list_i64 *velo__src,
                        const int64_t *velo__svals,
                        const velo_cgkeyed_ops *velo__o,
                        const velo_cgkeyed_bulk_xfer *velo__x)
{
    int64_t velo__n = velo__src->velo__len;
    if (velo__dst == velo__src || velo__n == 0 || velo__svals == NULL) {
        return VELO_CGKEYED_OK; /* a non-empty source has its values */
    }
    int64_t *velo__at = (int64_t *)velo_arena_alloc(
        velo__scratch, (size_t)velo__n * sizeof(int64_t));
    if (velo__at == NULL) {
        return VELO_CGKEYED_OOM;
    }
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_find_h(
            velo__dst, velo__src->velo__items[velo__i],
            velo__src->velo__hashes[velo__i], velo__o, &velo__at[velo__i]);
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
    }
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        velo_cgkeyed_rc velo__rc = VELO_CGKEYED_OK;
        if (velo__at[velo__i] < 0) {
            velo__rc = velo_cgkeyed_bulk__append(velo__arena, velo__dst,
                                                 velo__vals, velo__src,
                                                 velo__svals, velo__i, velo__x);
        } else {
            int64_t velo__v = 0;
            velo__rc = velo_cgkeyed_bulk__xfer(velo__x, velo__svals[velo__i],
                                               &velo__v);
            if (velo__rc == VELO_CGKEYED_OK && velo__vals->velo__base != NULL) {
                ((int64_t *)velo__vals->velo__base)[velo__at[velo__i]] =
                    velo__v;
            }
        }
        if (velo__rc != VELO_CGKEYED_OK) {
            return velo__rc;
        }
    }
    return VELO_CGKEYED_OK;
}

#endif /* VELO_LANG_CGKEYED_BULK_H */
