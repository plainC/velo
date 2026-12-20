/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file list.h
 * @brief domain.velo list objects + the per-run object pool.
 *
 * Internal to the lang layer, used by the
 * bytecode VM. A list is a heap object owned by a pool; list *values*
 * (@ref VELO_LANG_LIST) only borrow the pointer, so the pool can be freed once
 * (at the end of a run) without per-value reference counting. Completes the
 * opaque @c struct velo_lang_list forward-declared in value.h.
 */
#ifndef VELO_LANG_LIST_H
#define VELO_LANG_LIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"        /* velo_arena_t (the cells) */
#include "velo/lang/cgkeyed.h" /* velo_list_i64 (the body) */
#include "velo/lang/slot.h"    /* the slot codec (velo_lang_list_get) */
#include "velo/lang/type.h"    /* velo_lang_type_kind_t (the stamps) */
#include "velo/lang/value.h"

/** A list: native's 8-byte-slot body (velo_list_i64) read and written through
 * the shared slot codec by its own stamps. Mutable in place
 * (`xs[i] = v`) and growable (`append`); values only borrow the pointer, so a
 * mutation is visible through every alias (Python-like), and a list never
 * crosses a task boundary (the checker rejects it, like a struct). */
struct velo_lang_list {
    /** The pool that minted this list — its ownership/lifetime domain. A value
     * whose owner is not the running task's pool is FOREIGN (shared across a
     * task boundary); mutating it copy-on-writes it into the local pool. MUST
     * be first: the shared velo_lang_obj_header prefix (object.h). */
    const void *owner;
    /** The STATIC element kind every element is stored by (DEC-412-S3-2):
     * `List[T]`'s T (a uniform tuple's element), stamped by EVERY producer at
     * construction and carried by every copy (slice, deepcopy/CoW). The same
     * slot rule as a dict's value column (velo/lang/slot.h,
     * velo_lang_slot_is_cell): a sum/protocol/error-union element and an
     * unrecorded (ANY) or unresolved (VAR) element are CELL kinds -- always
     * correct, never a guess; an `@extern` handle is its bare HANDLE slot. A
     * HETEROGENEOUS tuple has no uniform element: it stamps ANY here and
     * carries @c kinds. Interpret a slot's kind only through
     * velo_lang_list_slot_kind: every load and store does (S3c-2). */
    velo_lang_type_kind_t elem_kind;
    /** A HETEROGENEOUS tuple's per-position kinds (DEC-412-S3-4 (b)):
     * position i is stored by `kinds[i]` (the same slot rule as @c elem_kind,
     * per position), so no tuple position rides a cell unless its own type is a
     * cell kind. NULL for every list and uniform tuple. Borrowed and
     * PROGRAM-lifetime, never owned by the list: a literal's points into its
     * chunk's interned `tuple_kinds` table (MAKE_TUPLE), an `@extern` result
     * tuple's into its descriptor's `ret_tuple_kinds`; both outlive every value
     * a run makes. Its length is the tuple's arity (`count` at construction; a
     * tuple never grows). Every deep copy (deepcopy/CoW) carries it
     * (velo_lang_list_new_like); a slice never sees one (the checker refuses
     * slicing a heterogeneous tuple). Runtime producers that build tuples
     * without a descriptor leave it NULL (elem ANY: cells); every load reads
     * THIS runtime descriptor, never the reader's static type (S3c-2). */
    const velo_lang_type_kind_t *kinds;
    /** The element BODY: native's layout verbatim (*
     * docs/vm-native-layouts-design.md §12.3), one 8-byte slot per element by
     * velo/lang/slot.h's codec over velo_lang_list_slot_kind -- int/
     * enum/char/bool direct, a float its IEEE bits, a by-pointer kind its
     * pointer, a CELL kind a pointer to a {tag, obj} cell in @c cells.
     * @c velo__len is the element count, @c velo__cap the allocated slots;
     * the keyed columns (@c velo__hashes / @c velo__index) stay NULL. Grown
     * by realloc to velo_cglist_next_cap (DEC-412-S3-3 (c)). REACH THE
     * SLOTS ONLY THROUGH THE ACCESSORS BELOW. THE CELL INVARIANT: every slot
     * of a cell kind in [0, velo__len) points to a DISTINCT cell owned by
     * this list's @c cells -- minted (None) by the constructor or by append,
     * never shared with another list, never two slots on one cell -- so a
     * store overwrites the slot's cell in place and cannot fail; a
     * cell-kinded body's slots in [velo__len, velo__cap) are zero (growth
     * zeroes the new tail) or a dead cell of this list a pop left. */
    velo_list_i64 body;
    /** Where this list's CELLS live: NULL until a cell-kind slot exists
     * (only a sum/protocol/error-union/ANY/VAR element or tuple position
     * makes one); freed with the list (pool rewind/free). */
    velo_arena_t *cells;
};

/** Owns every list created during one evaluation/execution run. */
typedef struct velo_lang_list_pool {
    struct velo_lang_list **items;
    size_t count;
    size_t cap;
} velo_lang_list_pool_t;

/**
 * @brief Allocates a list of @p count zero-slot elements (each loads as its
 * kind's zero, velo_lang_list_get), owned by @p pool and stamped with the
 * static element kind @p elem_kind (see velo_lang_list::elem_kind). Returns
 * NULL on allocation failure.
 */
struct velo_lang_list *velo_lang_list_new(velo_lang_list_pool_t *pool,
                                          size_t count,
                                          velo_lang_type_kind_t elem_kind);

/**
 * @brief Allocates a HETEROGENEOUS tuple of @p count zero-slot
 *        positions, owned by @p pool, whose position i is stored by
 *        `kinds[i]` (see velo_lang_list::kinds; @p kinds is borrowed and must
 *        hold @p count kinds and outlive the run). Returns NULL on allocation
 *        failure.
 */
struct velo_lang_list *velo_lang_tuple_new(velo_lang_list_pool_t *pool,
                                           size_t count,
                                           const velo_lang_type_kind_t *kinds);

/**
 * @brief Allocates a list of @p count zero-slot elements (each loads as its
 * kind's zero, velo_lang_list_get), owned by @p pool, carrying @p src's stamps
 * (its @c elem_kind and, for a heterogeneous tuple, its per-position @c kinds)
 * -- what a slice or a deep copy of @p src is stored by. Returns NULL on
 * allocation failure.
 */
struct velo_lang_list *
velo_lang_list_new_like(velo_lang_list_pool_t *pool, size_t count,
                        const struct velo_lang_list *src);

/** The static kind element @p i of @p list is stored by: the tuple's
 *  per-position kind when it carries one (velo_lang_list::kinds; `i` below
 *  its arity), else the list's uniform @c elem_kind. THE one reader of the
 *  two stamps. */
static inline velo_lang_type_kind_t
velo_lang_list_slot_kind(const struct velo_lang_list *list, size_t i)
{
    return list->kinds != NULL ? list->kinds[i] : list->elem_kind;
}

/** The element count of @p list (its body's length). */
static inline size_t
velo_lang_list_len(const struct velo_lang_list *list)
{
    return (size_t)list->body.velo__len;
}

/** Element @p i of @p list (`i < len`, the caller's bound check) of a
 *  BARE-stamped list, loaded through the slot codec by the list's RUNTIME
 *  stamp (velo_lang_list_slot_kind) -- never by the reader's static type (a
 *  literal's stamp can be narrower than its binding's, §14). An unwritten
 *  slot of a pre-sized list loads as its kind's zero: 0 / 0.0 / False for a
 *  scalar kind, None for a pointer kind (DEC-412-S3c-1). A cell-stamped
 *  element is read by velo_lang_list_get_cell (a Debug build aborts here). */
static inline velo_lang_value_t
velo_lang_list_get(const struct velo_lang_list *list, size_t i)
{
    return velo_lang_slot_value(list->body.velo__items[i],
                                velo_lang_list_slot_kind(list, i));
}

/** Element @p i of @p list as a CELL, whatever the stamp: a cell-stamped
 *  slot's cell copied out (an unwritten one is None), a bare-stamped one's
 *  value widened by the stamp (velo_lang_cell_of_slot) -- what a
 *  cell-width reader reads. */
static inline velo_lang_cell_t
velo_lang_list_get_cell(const struct velo_lang_list *list, size_t i)
{
    return velo_lang_cell_of_slot(list->body.velo__items[i],
                                  velo_lang_list_slot_kind(list, i));
}

/** Element @p i of @p list as its bare PAYLOAD, whatever the stamp: a
 *  bare-stamped element's value, a cell-stamped one's payload (its tag
 *  dropped) -- for a reader whose own static kind fixes what the payload
 *  means (a `List[str]` an unconstrained `[]` stamped ANY). */
static inline velo_lang_value_t
velo_lang_list_get_payload(const struct velo_lang_list *list, size_t i)
{
    velo_lang_type_kind_t k = velo_lang_list_slot_kind(list, i);
    return velo_lang_slot_is_cell(k)
               ? velo_lang_cell_payload(
                     velo_lang_cell_load(list->body.velo__items[i]))
               : velo_lang_slot_value(list->body.velo__items[i], k);
}

/**
 * @brief Store bare @p value as element @p i of BARE-stamped @p list
 *        (`i < len`, the caller's bound check; the append path's own
 *        `i == len`), through the slot codec by the list's runtime stamp
 *        (velo_lang_list_slot_kind). Never allocates, never fails.
 */
void velo_lang_list_set(struct velo_lang_list *list, size_t i,
                        velo_lang_value_t value);

/**
 * @brief Store cell @p c as element @p i of @p list, whatever the stamp. A
 *        CELL slot is OVERWRITTEN IN PLACE -- the cell the list minted for it
 *        at construction or append, writing the {tag, obj} pair whole
 *        (§12.3: nothing aliases a cell, every load copies it out); a BARE
 *        slot takes the cell's payload narrowed by the stamp (a Debug build
 *        aborts on a tag the stamp does not admit). Never allocates.
 */
void velo_lang_list_set_cell(struct velo_lang_list *list, size_t i,
                             velo_lang_cell_t c);

/**
 * @brief Appends bare @p value to BARE-stamped @p list, growing its body
 *        (realloc to velo_cglist_next_cap, DEC-412-S3-3 (c)) if full.
 *        Returns false on allocation failure.
 */
bool velo_lang_list_append(struct velo_lang_list *list,
                           velo_lang_value_t value);

/** velo_lang_list_append of a CELL, whatever the stamp (as
 *  velo_lang_list_set_cell). false on allocation failure. */
bool velo_lang_list_append_cell(struct velo_lang_list *list,
                                velo_lang_cell_t c);

/**
 * @brief `xs.pop()` of a BARE-stamped list: the last element of @p list into
 *        @p out, shrinking it (velo_cglist_pop_slot). false (nothing
 *        written) on an empty list.
 */
bool velo_lang_list_pop(struct velo_lang_list *list, velo_lang_value_t *out);

/**
 * @brief `list.insert(i, value)`: Python's position rule (a negative @p i
 *        counts from the end, then it clamps into [0, len]). false on
 *        allocation failure, the list unchanged.
 */
bool velo_lang_list_insert(struct velo_lang_list *list, int64_t i,
                           velo_lang_value_t value);

/** velo_lang_list_insert for a CELL element. */
bool velo_lang_list_insert_cell(struct velo_lang_list *list, int64_t i,
                                velo_lang_cell_t c);

/**
 * @brief `list.extend(src)`: append @p src's elements as of the call (its
 *        length read once, so `xs.extend(xs)` doubles @p list), each as a
 *        cell so a cell-kinded @p list mints its own cell per new slot.
 *        false on allocation failure, the elements appended so far kept.
 */
bool velo_lang_list_extend(struct velo_lang_list *list,
                           const struct velo_lang_list *src);

/** velo_lang_list_pop as a CELL, whatever the stamp (a bare element
 *  widened). A cell-kinded element's cell stays in the vacated slot as a dead
 *  cell of this list, reused by the next store there. */
bool velo_lang_list_pop_cell(struct velo_lang_list *list,
                             velo_lang_cell_t *out);

/** `list.pop(i)` (velo_cglist_pop_pos's position rule) as a bare value /
 *  as a CELL: the element at @p i out, the later ones moving down. false (the
 *  list unchanged) when @p i misses, an empty list included. */
bool velo_lang_list_pop_at(struct velo_lang_list *list, int64_t i,
                           velo_lang_value_t *out);
bool velo_lang_list_pop_at_cell(struct velo_lang_list *list, int64_t i,
                                velo_lang_cell_t *out);

/**
 * @brief Copy @p n elements of @p src, starting at @p lo and stepping by
 *        @p step (already normalised, int_ops.h), into elements `[0, n)` of
 *        the FRESH list @p dst (pre-sized to at least @p n, carrying
 *        @p src's stamps -- velo_lang_list_new_like). A shallow copy: a bare
 *        slot body is one velo_cglist_walk; a cell-kinded one copies each
 *        cell's value into the cell @p dst minted for that slot (cells are
 *        never shared between lists).
 */
void velo_lang_list_copy_into(struct velo_lang_list *dst,
                              const struct velo_lang_list *src, int64_t lo,
                              int64_t n, int64_t step);

/**
 * @brief Structural `==` over two lists' bodies when the codec decides it
 *        without a tag read: both carry the same uniform SCALAR stamp (int/
 *        enum/char/bool: raw slots, velo_cglist_slots_eq; float: IEEE,
 *        velo_cglist_f64_slots_eq). Returns false and leaves @p eq unset
 *        otherwise (the caller compares element-wise).
 */
bool velo_lang_list_scalar_eq(const struct velo_lang_list *a,
                              const struct velo_lang_list *b, bool *eq);

/**
 * @brief `key in list` when the codec decides it without an element tag read:
 *        a uniform int/enum/char/bool stamp (exact raw-slot compare,
 *        velo_cglist_contains_slot), float (by IEEE value,
 *        velo_cglist_f64_contains -- an int key widens), or str/bytes (by
 *        bytes). @p key is bool-normalised by the caller; @p key_kind is its
 *        STATIC kind (the key's rtype, OP_IN's arg -- no tag
 *        read). Returns false and leaves @p found unset otherwise (the
 *        caller scans element-wise).
 */
bool velo_lang_list_scalar_contains(const struct velo_lang_list *list,
                                    velo_lang_value_t key,
                                    velo_lang_type_kind_t key_kind,
                                    bool *found);

/**
 * @brief Frees every list in @p pool and the pool's own array, then resets it.
 *        NULL-safe.
 */
void velo_lang_list_pool_free(velo_lang_list_pool_t *pool);

/**
 * @brief Free every list minted at or after @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; @c cap and
 *        the pool's own array are KEPT. NULL-safe; a no-op when
 *        `mark >= count`.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing.
 */
void velo_lang_list_pool_rewind(velo_lang_list_pool_t *pool, size_t mark);

#endif /* VELO_LANG_LIST_H */
