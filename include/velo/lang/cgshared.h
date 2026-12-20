/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgshared.h
 * @brief The emitted C's shared-collection calls: the codegen runtime's
 *        latch convention around velo/lang/shared_coll.h, the library the
 *        VM's SHARED_* opcodes call too.
 *
 * A key and a value travel as one int64 slot word, a float's IEEE bits
 * included (velo_cg_f64_to_slot) and a str key's `velo_cgstr *`, exactly as
 * the VM's stack slots carry them. A fault latches @c *velo__err with the
 * shared fault wording and the read returns 0. A NULL handle is the zero
 * default of an earlier faulted read in the same expression; the fault is
 * already latched, so it is never dereferenced.
 */
#ifndef VELO_LANG_CGSHARED_H
#define VELO_LANG_CGSHARED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/arena.h"            /* velo_arena_t: a str read's copy */
#include "velo/chan.h"             /* velo_chan_pool_t: the owning pool */
#include "velo/lang/cgdict_bulk.h" /* velo_cgdict_pair_fn (a bulk source) */
#include "velo/lang/cgkeyed.h"     /* velo_cgdict_ii (shared Dict.of) */
#include "velo/lang/cgobj.h" /* velo_cgdict, velo_cgstr_dup, the set and dict builders */
#include "velo/lang/cgrt.h"        /* velo_cgfault_kind */
#include "velo/lang/faultmsg.h"    /* the fault kinds */
#include "velo/lang/shared_coll.h" /* the collection itself */
#include "velo/types.h"            /* velo_error_code_t */

/** `shared Dict[K, V]()` / `shared Set[T]()` (or `{}`) whose keys are @p
 * velo__keys and values
 *  @p velo__values. */
static inline velo_lang_shared_t *
velo_cgshared_new(velo_chan_pool_t *velo__pool, bool velo__is_set,
                  velo_lang_shared_keys_t velo__keys,
                  velo_lang_shared_values_t velo__values,
                  velo_error_code_t *velo__err)
{
    velo_lang_shared_t *velo__s = velo_lang_shared_new(
        velo__pool, velo__is_set, velo__keys, velo__values);
    if (velo__s == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
    return velo__s;
}

/** A read's value word: a str value (@p velo__values STR) is the
 *  collection's copy, so a fresh arena copy replaces it before the caller
 *  can yield (§3.1); any other word stands. */
static inline int64_t
velo_cgshared__copy_out(velo_arena_t *velo__arena,
                        velo_lang_shared_values_t velo__values,
                        uint64_t velo__w)
{
    if (velo__values != VELO_LANG_SHARED_VALUES_STR) {
        return (int64_t)velo__w;
    }
    return (int64_t)(uintptr_t)velo_cgstr_dup(
        velo__arena, (const velo_cgstr *)(uintptr_t)velo__w);
}

/** A new shared Dict of a Dict's @p velo__n entries, its key and value slot
 *  columns (a keyed body, cgkeyed.h), in insertion order. */
static inline velo_lang_shared_t *
velo_cgshared__of(velo_chan_pool_t *velo__pool,
                  velo_lang_shared_keys_t velo__keys,
                  velo_lang_shared_values_t velo__values,
                  const int64_t *velo__kcol, const int64_t *velo__vcol,
                  int64_t velo__n, velo_error_code_t *velo__err)
{
    velo_lang_shared_t *velo__s = velo_cgshared_new(
        velo__pool, false, velo__keys, velo__values, velo__err);
    if (velo__s == NULL) {
        return velo__s;
    }
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        if (!velo_lang_shared_store(velo__s, velo__kcol[velo__i],
                                    (uint64_t)velo__vcol[velo__i])) {
            velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
            break;
        }
    }
    return velo__s;
}

/** `shared Dict[K, V](d)` from an int-keyed Dict whose values are held as
 *  @p velo__values. */
static inline velo_lang_shared_t *
velo_cgshared_of_ii(velo_chan_pool_t *velo__pool, const velo_cgdict_ii *velo__d,
                    velo_lang_shared_values_t velo__values,
                    velo_error_code_t *velo__err)
{
    return velo__d == NULL
               ? velo_cgshared_new(velo__pool, false,
                                   VELO_LANG_SHARED_KEYS_WORD, velo__values,
                                   velo__err)
               : velo_cgshared__of(velo__pool, VELO_LANG_SHARED_KEYS_WORD,
                                   velo__values, velo__d->velo__keys,
                                   velo__d->velo__values, velo__d->velo__len,
                                   velo__err);
}

/** `shared Dict[K, V](d)` from a str- or bytes-keyed Dict (its key slots are
 *  `velo_cgstr *` words, the collection's str key words). */
static inline velo_lang_shared_t *
velo_cgshared_of_si(velo_chan_pool_t *velo__pool, const velo_cgdict *velo__d,
                    velo_lang_shared_values_t velo__values,
                    velo_error_code_t *velo__err)
{
    return velo__d == NULL
               ? velo_cgshared_new(velo__pool, false, VELO_LANG_SHARED_KEYS_STR,
                                   velo__values, velo__err)
               : velo_cgshared__of(velo__pool, VELO_LANG_SHARED_KEYS_STR,
                                   velo__values, velo__d->velo__keys,
                                   velo__d->velo__values, velo__d->velo__len,
                                   velo__err);
}

/** `d[k]`: the value's slot word (a str value copied into @p velo__arena);
 *  a missing key latches "key not found". */
static inline int64_t
velo_cgshared_get(const velo_lang_shared_t *velo__s, int64_t velo__k,
                  velo_lang_shared_values_t velo__values,
                  velo_arena_t *velo__arena, velo_error_code_t *velo__err)
{
    uint64_t velo__w = 0;
    if (velo__s == NULL) {
        return 0;
    }
    if (!velo_lang_shared_find(velo__s, velo__k, &velo__w)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
        return 0;
    }
    return velo_cgshared__copy_out(velo__arena, velo__values, velo__w);
}

/** `d.get(k, dflt)`: the value's slot word, or @p velo__dflt (a str copied
 *  into @p velo__arena either way; a NULL handle, an already-faulted read,
 *  answers the default as it is). */
static inline int64_t
velo_cgshared_get_or(const velo_lang_shared_t *velo__s, int64_t velo__k,
                     int64_t velo__dflt, velo_lang_shared_values_t velo__values,
                     velo_arena_t *velo__arena)
{
    if (velo__s == NULL) {
        return velo__dflt;
    }
    return velo_cgshared__copy_out(
        velo__arena, velo__values,
        velo_lang_shared_get_or(velo__s, velo__k, (uint64_t)velo__dflt));
}

/** `d.setdefault(k, v)`: the key's value slot word after one get-or-insert
 *  commit (a str copied into @p velo__arena); OOM faults and answers
 *  @p velo__v. */
static inline int64_t
velo_cgshared_setdefault(velo_lang_shared_t *velo__s, int64_t velo__k,
                         int64_t velo__v,
                         velo_lang_shared_values_t velo__values,
                         velo_arena_t *velo__arena,
                         velo_error_code_t *velo__err)
{
    uint64_t velo__w = 0;
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return velo__v; /* a fault is already latched: nothing is stored */
    }
    if (!velo_lang_shared_setdefault(velo__s, velo__k, (uint64_t)velo__v,
                                     &velo__w)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
        return velo__v;
    }
    return velo_cgshared__copy_out(velo__arena, velo__values, velo__w);
}

/** `k in d` / `x in s`. */
static inline bool
velo_cgshared_has(const velo_lang_shared_t *velo__s, int64_t velo__k)
{
    return velo__s != NULL && velo_lang_shared_contains(velo__s, velo__k);
}

/** `v in xs` on a shared List: one snapshot searched in place with an early
 *  stop. @p velo__w is the needle's slot word, @p velo__kind a
 *  velo_lang_shared_needle_t. A NULL handle (an earlier faulted read) holds
 *  nothing. */
static inline bool
velo_cgshared_list_has(const velo_lang_shared_t *velo__s, int64_t velo__w,
                       int velo__kind)
{
    return velo__s != NULL &&
           velo_lang_shared_list_has(velo__s,
                                     (velo_lang_shared_needle_t)velo__kind,
                                     (uint64_t)velo__w, NULL) != 0;
}

/** `len(d)` / `len(s)`. */
static inline int64_t
velo_cgshared_len(const velo_lang_shared_t *velo__s)
{
    return velo__s == NULL ? 0 : velo_lang_shared_len(velo__s);
}

/** `d[k] = v` (@p velo__w the value's slot word) or `s.add(x)`. */
static inline void
velo_cgshared_store(velo_lang_shared_t *velo__s, int64_t velo__k,
                    int64_t velo__w, velo_error_code_t *velo__err)
{
    if (velo__s != NULL &&
        !velo_lang_shared_store(velo__s, velo__k, (uint64_t)velo__w)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
}

/** `del d[k]` (@p velo__miss KEY_NOT_FOUND) or `s.remove(x)`
 *  (SET_REMOVE_MISSING): a missing key latches @p velo__miss. */
static inline void
velo_cgshared_remove(velo_lang_shared_t *velo__s, int64_t velo__k,
                     velo_lang_fault_kind_t velo__miss,
                     velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return; /* a fault is already latched: nothing is removed */
    }
    int velo__rc = velo_lang_shared_remove(velo__s, velo__k);
    if (velo__rc <= 0) {
        velo_cgfault_kind(velo__err,
                          velo__rc < 0 ? VELO_LANG_FAULT_OOM : velo__miss);
    }
}

/** `d[k] op= v`: ONE atomic read-modify-write (@p velo__w the operand's slot
 *  word); a fault latches its kind and stores nothing. */
static inline void
velo_cgshared_update(velo_lang_shared_t *velo__s, int64_t velo__k,
                     velo_lang_shared_op_t velo__op, bool velo__is_float,
                     int64_t velo__w, velo_error_code_t *velo__err)
{
    if (velo__s == NULL) {
        return;
    }
    int velo__f = velo_lang_shared_update(velo__s, velo__k, velo__op,
                                          velo__is_float, (uint64_t)velo__w);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
    }
}

/* ---- shared List (shared_coll.h): one read or one commit each ------------
 * Each miss latches List's own fault; a str element read or popped is copied
 * into @p velo__arena before the caller can yield (§3.1). */

/** `shared List[T]()` (or `[]`) whose elements are held as @p velo__values. */
static inline velo_lang_shared_t *
velo_cgshared_list_new(velo_chan_pool_t *velo__pool,
                       velo_lang_shared_values_t velo__values,
                       velo_error_code_t *velo__err)
{
    velo_lang_shared_t *velo__s =
        velo_lang_shared_list_new(velo__pool, velo__values);
    if (velo__s == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
    return velo__s;
}

/** `xs[i]`: the element's slot word; out of range latches "index out of
 *  range". */
static inline int64_t
velo_cgshared_list_get(const velo_lang_shared_t *velo__s, int64_t velo__i,
                       velo_lang_shared_values_t velo__values,
                       velo_arena_t *velo__arena, velo_error_code_t *velo__err)
{
    uint64_t velo__w = 0;
    if (velo__s == NULL) {
        return 0;
    }
    int velo__f = velo_lang_shared_list_get(velo__s, velo__i, &velo__w);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
        return 0;
    }
    return velo_cgshared__copy_out(velo__arena, velo__values, velo__w);
}

/** `xs[i] = v` (@p velo__w the element's slot word); out of range latches
 *  "list index out of range" and stores nothing. */
static inline void
velo_cgshared_list_set(velo_lang_shared_t *velo__s, int64_t velo__i,
                       int64_t velo__w, velo_error_code_t *velo__err)
{
    if (velo__s == NULL) {
        return;
    }
    int velo__f =
        velo_lang_shared_list_set(velo__s, velo__i, (uint64_t)velo__w);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
    }
}

/** `xs[i] op= v` on a List of int or float: ONE atomic read-modify-write
 *  (@p velo__w the operand's slot word); out of range latches "index out of
 *  range", any fault stores nothing. */
static inline void
velo_cgshared_list_update(velo_lang_shared_t *velo__s, int64_t velo__i,
                          velo_lang_shared_op_t velo__op, bool velo__is_float,
                          int64_t velo__w, velo_error_code_t *velo__err)
{
    if (velo__s == NULL) {
        return;
    }
    int velo__f = velo_lang_shared_list_update(
        velo__s, velo__i, velo__op, velo__is_float, (uint64_t)velo__w);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
    }
}

/** `xs.append(v)` (@p velo__w the element's slot word). */
static inline void
velo_cgshared_list_append(velo_lang_shared_t *velo__s, int64_t velo__w,
                          velo_error_code_t *velo__err)
{
    if (velo__s != NULL &&
        velo_lang_shared_list_append(velo__s, (uint64_t)velo__w) != 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
}

/** `xs.extend(ys)`: @p velo__src's element slots appended as one run, in
 *  one commit. With a fault already latched (a faulted operand left a zero
 *  default) nothing runs. */
static inline void
velo_cgshared_list_extend(velo_lang_shared_t *velo__s,
                          const velo_list_i64 *velo__src,
                          velo_error_code_t *velo__err)
{
    if (velo__s == NULL || velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return;
    }
    int velo__f = velo_lang_shared_list_extend(
        velo__s, (const uint64_t *)velo__src->velo__items,
        (size_t)velo__src->velo__len);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
    }
}

/** `shared List[T](xs)`: a new shared List holding @p velo__src's element
 *  slots, in order, in one commit. NULL when a fault was already latched or
 *  the list could not be made; on a failed extend the handle is returned
 *  with the fault latched. */
static inline velo_lang_shared_t *
velo_cgshared_list_of(velo_chan_pool_t *velo__pool,
                      const velo_list_i64 *velo__src,
                      velo_lang_shared_values_t velo__values,
                      velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    velo_lang_shared_t *velo__s =
        velo_cgshared_list_new(velo__pool, velo__values, velo__err);
    velo_cgshared_list_extend(velo__s, velo__src, velo__err);
    return velo__s;
}

/** `xs.pop()`: the removed last element's slot word (a str copied into
 *  @p velo__arena); an empty list latches "pop(): the list is empty". */
static inline int64_t
velo_cgshared_list_pop(velo_lang_shared_t *velo__s,
                       velo_lang_shared_values_t velo__values,
                       velo_arena_t *velo__arena, velo_error_code_t *velo__err)
{
    uint64_t velo__w = 0;
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return 0; /* a fault is already latched: nothing is popped */
    }
    int velo__f = velo_lang_shared_list_pop(velo__s, &velo__w);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
        return 0;
    }
    /* The popped word is this caller's own reference: copied, then let go. */
    int64_t velo__v =
        velo_cgshared__copy_out(velo__arena, velo__values, velo__w);
    velo_lang_shared_list_release(velo__s, velo__w);
    return velo__v;
}

/* ---- bulk operations (shared_coll.h): ONE commit each -------------------
 * The plain source is a native Set's or List's element slots, a Dict's key
 * and value columns, or a List of pairs split by its shape's pair function,
 * each slot the collection's key or value word. With a fault already
 * latched (a faulted operand left a zero default) nothing runs. */

/** A bulk call's fault, latched. */
static inline void
velo_cgshared__bulk_fault(int velo__f, velo_error_code_t *velo__err)
{
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
    }
}

/** `s |= t` / `s.update(xs)`: a Set's or List's element slots. */
static inline void
velo_cgshared_store_elems(velo_lang_shared_t *velo__s,
                          const velo_list_i64 *velo__src,
                          velo_error_code_t *velo__err)
{
    if (velo__s == NULL || *velo__err != VELO_SUCCESS) {
        return;
    }
    velo_cgshared__bulk_fault(
        velo__src == NULL
            ? 0
            : velo_lang_shared_store_many(velo__s, velo__src->velo__items,
                                          (const uint64_t *)0,
                                          (size_t)velo__src->velo__len),
        velo__err);
}

/** `s -= t`: a Set's element slots. */
static inline void
velo_cgshared_remove_elems(velo_lang_shared_t *velo__s,
                           const velo_list_i64 *velo__src,
                           velo_error_code_t *velo__err)
{
    if (velo__s == NULL || *velo__err != VELO_SUCCESS || velo__src == NULL) {
        return;
    }
    velo_cgshared__bulk_fault(
        velo_lang_shared_remove_many(velo__s, velo__src->velo__items,
                                     (size_t)velo__src->velo__len),
        velo__err);
}

/** `s &= t`: a Set's element slots (an empty one empties @p velo__s). */
static inline void
velo_cgshared_intersect_elems(velo_lang_shared_t *velo__s,
                              const velo_list_i64 *velo__src,
                              velo_error_code_t *velo__err)
{
    if (velo__s == NULL || *velo__err != VELO_SUCCESS) {
        return;
    }
    velo_cgshared__bulk_fault(
        velo_lang_shared_intersect_many(
            velo__s, velo__src != NULL ? velo__src->velo__items : (int64_t *)0,
            velo__src != NULL ? (size_t)velo__src->velo__len : 0),
        velo__err);
}

/** `d |= o` / `d.update(o)`: a Dict's @p velo__n key and value slots. */
static inline void
velo_cgshared__store_cols(velo_lang_shared_t *velo__s,
                          const int64_t *velo__kcol, const int64_t *velo__vcol,
                          int64_t velo__n, velo_error_code_t *velo__err)
{
    if (velo__s == NULL || *velo__err != VELO_SUCCESS) {
        return;
    }
    velo_cgshared__bulk_fault(
        velo_lang_shared_store_many(
            velo__s, velo__kcol, (const uint64_t *)velo__vcol, (size_t)velo__n),
        velo__err);
}

/** `d |= o` from an int-keyed Dict. */
static inline void
velo_cgshared_store_dict_ii(velo_lang_shared_t *velo__s,
                            const velo_cgdict_ii *velo__o,
                            velo_error_code_t *velo__err)
{
    if (velo__o != NULL) {
        velo_cgshared__store_cols(velo__s, velo__o->velo__keys,
                                  velo__o->velo__values, velo__o->velo__len,
                                  velo__err);
    }
}

/** `d |= o` from a str- or bytes-keyed Dict. */
static inline void
velo_cgshared_store_dict_si(velo_lang_shared_t *velo__s,
                            const velo_cgdict *velo__o,
                            velo_error_code_t *velo__err)
{
    if (velo__o != NULL) {
        velo_cgshared__store_cols(velo__s, velo__o->velo__keys,
                                  velo__o->velo__values, velo__o->velo__len,
                                  velo__err);
    }
}

/** `d.update(pairs)`: a List of (key, value) tuples, each split by
 *  @p velo__pair into its key and value slots. */
static inline void
velo_cgshared_store_pairs(velo_lang_shared_t *velo__s,
                          velo_arena_t *velo__arena,
                          const velo_list_i64 *velo__xs,
                          velo_cgdict_pair_fn velo__pair,
                          velo_error_code_t *velo__err)
{
    if (velo__s == NULL || *velo__err != VELO_SUCCESS || velo__xs == NULL ||
        velo__xs->velo__len == 0) {
        return;
    }
    size_t velo__n = (size_t)velo__xs->velo__len;
    int64_t *velo__k = (int64_t *)malloc(velo__n * sizeof(int64_t));
    int64_t *velo__v = (int64_t *)malloc(velo__n * sizeof(int64_t));
    if (velo__k == NULL || velo__v == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    } else {
        for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
            velo__pair(velo__arena, velo__xs->velo__items[velo__i],
                       &velo__k[velo__i], &velo__v[velo__i]);
        }
        velo_cgshared__store_cols(velo__s, velo__k, velo__v, (int64_t)velo__n,
                                  velo__err);
    }
    free(velo__k);
    free(velo__v);
}

/* ---- the snapshot walk (velo_lang_shared_walk): a plain copy -----------
 * `h.copy()`, and a shared operand a non-mutating op, a subset test or a
 * bulk source reads whole: one snapshot of the entries into a new plain Set
 * or Dict in @p velo__arena, each str key or value copied out as it is
 * visited (§3.1). A NULL handle (an earlier faulted read) copies to an empty
 * one. */

/** A walk's copy under way. */
typedef struct velo_cgshared__copy {
    velo_arena_t *velo__arena;
    velo_list_i64 *velo__set;  /**< a Set's copy, or NULL */
    velo_cgdict_ii *velo__dii; /**< an int-keyed Dict's, or NULL */
    velo_cgdict *velo__dsi;    /**< a str- or bytes-keyed Dict's, or NULL */
    bool velo__str_keys;
    velo_lang_shared_values_t velo__values;
    velo_list_i64 *velo__list; /**< a List's (index order), or NULL */
} velo_cgshared__copy;

/** One entry into the copy (an OOM is raised by the builders). */
static inline bool
velo_cgshared__copy_visit(int64_t velo__k, uint64_t velo__v, void *velo__ctx)
{
    const velo_cgshared__copy *velo__c = (const velo_cgshared__copy *)velo__ctx;
    velo_arena_t *velo__a = velo__c->velo__arena;
    if (velo__c->velo__list != NULL) {
        velo_cglist_i64_append(
            velo__a, velo__c->velo__list,
            velo_cgshared__copy_out(velo__a, velo__c->velo__values, velo__v));
        return true;
    }
    if (velo__c->velo__str_keys) {
        velo__k = (int64_t)(uintptr_t)velo_cgstr_dup(
            velo__a, (const velo_cgstr *)(uintptr_t)velo__k);
    }
    if (velo__c->velo__set != NULL) {
        if (velo__c->velo__str_keys) {
            velo_cgset_str_add(velo__a, velo__c->velo__set,
                               (velo_cgstr *)(uintptr_t)velo__k);
        } else {
            velo_cgset_add(velo__a, velo__c->velo__set, velo__k);
        }
        return true;
    }
    int64_t velo__w =
        velo_cgshared__copy_out(velo__a, velo__c->velo__values, velo__v);
    if (velo__c->velo__dsi != NULL) {
        velo_cgdict_set(velo__a, velo__c->velo__dsi,
                        (velo_cgstr *)(uintptr_t)velo__k, velo__w);
    } else {
        velo_cgdict_ii_set(velo__a, velo__c->velo__dii, velo__k, velo__w);
    }
    return true;
}

/** Walks @p velo__s's snapshot into @p velo__c. */
static inline void
velo_cgshared__walk(const velo_lang_shared_t *velo__s,
                    velo_cgshared__copy *velo__c, velo_error_code_t *velo__err)
{
    if (velo__s != NULL && *velo__err == VELO_SUCCESS &&
        velo_lang_shared_walk(velo__s, velo_cgshared__copy_visit, velo__c) !=
            0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
}

/** `xs[a:b]` on a shared List (step 1): a plain List of the window of one
 *  snapshot, each str element copied into @p velo__arena. A NULL handle (an
 *  earlier faulted read) slices to an empty List. */
static inline velo_list_i64 *
velo_cgshared_list_slice(const velo_lang_shared_t *velo__s, bool velo__has_lo,
                         int64_t velo__lo, bool velo__has_hi, int64_t velo__hi,
                         velo_lang_shared_values_t velo__values,
                         velo_arena_t *velo__arena,
                         velo_error_code_t *velo__err)
{
    velo_cgshared__copy velo__c = {
        .velo__arena = velo__arena,
        .velo__values = velo__values,
        .velo__list = velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0)};
    if (velo__s != NULL && *velo__err == VELO_SUCCESS &&
        velo_lang_shared_list_range(velo__s, velo__has_lo, velo__lo,
                                    velo__has_hi, velo__hi,
                                    velo_cgshared__copy_visit, &velo__c) != 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
    return velo__c.velo__list;
}

/** `s.copy()` on a shared Set: int-like elements, or str / bytes ones
 *  (@p velo__str_keys). */
static inline velo_list_i64 *
velo_cgshared_copy_set(const velo_lang_shared_t *velo__s, bool velo__str_keys,
                       velo_arena_t *velo__arena, velo_error_code_t *velo__err)
{
    velo_cgshared__copy velo__c = {
        velo__arena,
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0),
        NULL,
        NULL,
        velo__str_keys,
        VELO_LANG_SHARED_VALUES_WORD,
        NULL};
    velo_cgshared__walk(velo__s, &velo__c, velo__err);
    return velo__c.velo__set;
}

/** `xs.copy()` on a shared List whose elements are @p velo__values: a plain
 *  List of one snapshot, in index order. */
static inline velo_list_i64 *
velo_cgshared_copy_list(const velo_lang_shared_t *velo__s,
                        velo_lang_shared_values_t velo__values,
                        velo_arena_t *velo__arena, velo_error_code_t *velo__err)
{
    velo_cgshared__copy velo__c = {
        .velo__arena = velo__arena,
        .velo__values = velo__values,
        .velo__list = velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0)};
    velo_cgshared__walk(velo__s, &velo__c, velo__err);
    return velo__c.velo__list;
}

/** `d.copy()` on an int-keyed shared Dict whose values are @p velo__values. */
static inline velo_cgdict_ii *
velo_cgshared_copy_dict_ii(const velo_lang_shared_t *velo__s,
                           velo_lang_shared_values_t velo__values,
                           velo_arena_t *velo__arena,
                           velo_error_code_t *velo__err)
{
    velo_cgshared__copy velo__c = {velo__arena,
                                   NULL,
                                   velo_cgdict_ii_new(velo__arena,
                                                      (const int64_t *)0,
                                                      (const int64_t *)0, 0),
                                   NULL,
                                   false,
                                   velo__values,
                                   NULL};
    velo_cgshared__walk(velo__s, &velo__c, velo__err);
    return velo__c.velo__dii;
}

/** `d.copy()` on a str- or bytes-keyed shared Dict. */
static inline velo_cgdict *
velo_cgshared_copy_dict_si(const velo_lang_shared_t *velo__s,
                           velo_lang_shared_values_t velo__values,
                           velo_arena_t *velo__arena,
                           velo_error_code_t *velo__err)
{
    velo_cgshared__copy velo__c = {
        velo__arena,
        NULL,
        NULL,
        velo_cgdict_new(velo__arena, (velo_cgstr **)0, (const int64_t *)0, 0),
        true,
        velo__values,
        NULL};
    velo_cgshared__walk(velo__s, &velo__c, velo__err);
    return velo__c.velo__dsi;
}

/** `with d.transaction():`'s start: opens (or, on a re-run, re-opens) the
 *  thread's transaction on @p velo__s; an allocation failure latches OOM
 *  and opens nothing. */
static inline void
velo_cgshared_txn_begin(velo_lang_shared_t *velo__s,
                        velo_error_code_t *velo__err)
{
    if (velo__s == NULL) {
        return;
    }
    int velo__f = velo_lang_shared_txn_begin(velo__s);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
    }
}

/** The block's end: with a fault latched (a body that skipped, or a failed
 *  begin) it aborts the transaction, else it commits. False only when the
 *  commit lost on a key the body read: the body runs again from
 *  velo_cgshared_txn_begin. */
static inline bool
velo_cgshared_txn_end(velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        velo_lang_shared_txn_abort();
        return true;
    }
    bool velo__committed = true;
    int velo__f = velo_lang_shared_txn_commit(&velo__committed);
    if (velo__f != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__f);
        return true;
    }
    return velo__committed;
}

#endif /* VELO_LANG_CGSHARED_H */
