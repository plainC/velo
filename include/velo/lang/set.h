/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file set.h
 * @brief domain.velo runtime set object.
 *
 * A pool-owned, mutable collection of unique hashable elements (int / str /
 * bytes / bool / enum / char, a `str | None` / `bytes | None` whose None is
 * the NULL body, or a struct with __eq__+__hash__; a bool normalises to its
 * 0/1 int, like a dict key). Insertion-ordered; membership
 * is O(1).
 *
 * THE BODY IS THE NATIVE LAYOUT: a @ref velo_list_i64 keyed
 * body from velo/lang/cgkeyed.h, probed by the SAME functions the emitted C
 * calls, behind the VM's own object header, growing in the set's OWN arena
 * (finalised with the set by the pool rewind, DEC-412-4 (b)). EVERY VM set
 * has this one shape (DEC-412-7 (b)): a struct set probes with the
 * executor's `__hash__`/`__eq__` record, a scalar set with the scalar rules
 * (velo_lang_keyed_scalar_ops, dict.h, which also holds the slot↔value
 * boundary). Owned by a per-run pool used by the bytecode VM, so a
 * VELO_LANG_SET value only borrows the pointer (like lists).
 */
#ifndef VELO_LANG_SET_H
#define VELO_LANG_SET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"        /* velo_arena_t (the set's own growth arena) */
#include "velo/lang/cgkeyed.h" /* velo_list_i64 + velo_cgkeyed_ops */
#include "velo/lang/dict.h"    /* the slot↔value boundary + scalar ops */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (the static elem type) */
#include "velo/lang/value.h"

struct velo_lang_set {
    const void *owner; /**< Minting pool (ownership/lifetime domain); see
                          velo_lang_list::owner. MUST be first: the shared
                          velo_lang_obj_header prefix (object.h). */
    /* The static element type (Set[E]'s E), stamped at construction: what a
     * slot means (velo_lang_keyed_slot/_value) and which ops record probes
     * it. Mirrors velo_lang_dict::key_kind. */
    velo_lang_type_kind_t elem_kind;
    velo_arena_t arena; /**< growth storage for the body (DEC-412-4) */
    velo_list_i64 body; /**< the keyed body (cgkeyed.h), insertion-ordered */
};

typedef struct velo_lang_set_pool {
    struct velo_lang_set **items;
    size_t count;
    size_t cap;
} velo_lang_set_pool_t;

/** Allocate an empty set, owned by @p pool. NULL on OOM. */
struct velo_lang_set *velo_lang_set_new(velo_lang_set_pool_t *pool);

/** The number of elements in @p set. */
static inline size_t
velo_lang_set_count(const struct velo_lang_set *set)
{
    return (size_t)set->body.velo__len;
}

/** Element @p i as an operand-stack value (the load boundary). */
static inline velo_lang_value_t
velo_lang_set_elem_at(const struct velo_lang_set *set, size_t i)
{
    return velo_lang_keyed_value(set->body.velo__items[i], set->elem_kind);
}

/** Element @p i's CACHED hash. */
static inline int64_t
velo_lang_set_hash_at(const struct velo_lang_set *set, size_t i)
{
    return set->body.velo__hashes[i];
}

/* THE COUNT RULE is the shared probe's (velo/lang/cgkeyed.h),
 * identical on the C backend because it is the same code: `__hash__` runs
 * EXACTLY ONCE per add / contains / remove, on the query element; `__eq__`
 * runs only against a stored element whose cached hash is EQUAL, in insertion
 * order, stopping at the first match, as `stored.__eq__(query)`. Growth, a
 * remove and a copy (velo_lang_set_append_hashed) run neither.
 * @p dunders below is the executor's struct-element record (ignored for a
 * scalar set); a struct dunder's fault leaves the detail in its ctx. */

/** True if @p elem is a member of @p set (hashes @p elem once); false also
 *  when a dunder faulted. */
bool velo_lang_set_contains(const struct velo_lang_set *set,
                            velo_lang_value_t elem,
                            const velo_cgkeyed_ops *dunders);

/** velo_lang_set_contains for an element whose hash is already known (a
 *  cached hash read off another set's entry) — runs no `__hash__`. */
bool velo_lang_set_contains_hashed(const struct velo_lang_set *set,
                                   velo_lang_value_t elem, int64_t hash,
                                   const velo_cgkeyed_ops *dunders);

/** Add @p elem to @p set (a no-op if already present, preserving insertion
 *  order); hashes @p elem once. false on OOM or a dunder fault. */
bool velo_lang_set_add(struct velo_lang_set *set, velo_lang_value_t elem,
                       const velo_cgkeyed_ops *dunders);

/** Append @p elem with its known @p hash WITHOUT a membership probe — for a
 *  copy of another set's (already distinct) members, which carries each
 *  entry's cached hash and so runs no dunder. false on OOM. */
bool velo_lang_set_append_hashed(struct velo_lang_set *set,
                                 velo_lang_value_t elem, int64_t hash);

/** Remove @p elem (hashed once), preserving insertion order by closing the
 * gap on the shorter side; no callback, no allocation (velo_cgkeyed_remove).
 * @return false when @p elem is not a member (the caller reports the fault),
 *         or when a dunder faulted (the detail in @p dunders' ctx).
 */
bool velo_lang_set_remove(struct velo_lang_set *set, velo_lang_value_t elem,
                          const velo_cgkeyed_ops *dunders);

/** `s.pop()`: remove the LAST element (insertion order), its keyed slot in
 *  @p slot (the operand stack's bare representation of the element kind).
 *  false when the set is empty. No callback runs. */
bool velo_lang_set_pop(struct velo_lang_set *set, int64_t *slot);

/** `s.clear()`: every element out (the arrays stay allocated). */
void velo_lang_set_clear(struct velo_lang_set *set);

/** Release every set in the pool. NULL-safe. */
void velo_lang_set_pool_free(velo_lang_set_pool_t *pool);

/**
 * @brief Free every set minted at or after @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; @c cap and
 *        the pool's own array are KEPT. NULL-safe; a no-op when
 *        `mark >= count`.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing. Each freed set's own growth
 * arena is finalised with it (DEC-412-4 (b)).
 */
void velo_lang_set_pool_rewind(velo_lang_set_pool_t *pool, size_t mark);

#endif /* VELO_LANG_SET_H */
