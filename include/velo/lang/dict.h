/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file dict.h
 * @brief domain.velo runtime dict (map) object, and the VM side of the
 *        keyed-container library both backends share.
 *
 * A pool-owned, mutable key→value map keyed by any hashable-key type (the
 * checker's hashable_key_ok: int/str/bytes/bool/enum/char, a `str | None` /
 * `bytes | None` whose None is the NULL body, or a struct with
 * __eq__+__hash__). Entries keep insertion order (iteration is stable);
 * lookup is O(1).
 *
 * THE KEY COLUMN IS THE NATIVE LAYOUT (docs/vm-native-layouts-design.md
 * §4.1): a @ref velo_list_i64 keyed body from velo/lang/cgkeyed.h -- 8-byte key
 * SLOTS, cached hashes, the open-addressing index -- probed by the SAME
 * functions the emitted C calls. A key leaves the body for the operand stack
 * through velo_lang_keyed_value, which rebuilds its tag from the dict's STATIC
 * key kind (never from the stored element), and enters it through
 * velo_lang_keyed_slot -- the container↔operand boundary, crossed once per
 * load/store, adding no boxing. THE VALUE COLUMN IS NATIVE'S TOO: one 8-byte
 * slot per entry, parallel to the keys, its meaning fixed by the dict's STATIC
 * value kind (the shared value slot codec, velo/lang/slot.h: velo_lang_slot_of
 * / _value, a cell's velo_lang_cell_store / _load) exactly as a native `Dict[K,
 * V]`'s int64_t value is by V. A value whose static type does not fix its
 * runtime tag (a sum, protocol or error union) rides a {tag, obj} CELL minted
 * in the dict's arena -- the VM twin of native's velo_cgproto cell
 * (DEC-412-S2b-1 (a)). The body grows in the dict's OWN arena, finalised with
 * the dict by the pool rewind (DEC-412-4 (b)), so whoever owns the object owns
 * its growth storage by construction (a task, a dunder sub-VM, a crossing
 * holder).
 *
 * How a key is hashed and compared is an EXPLICIT @ref velo_cgkeyed_ops record
 * (no thread-local hook): a STRUCT key runs the executor's record (the VM's
 * sub-VM `__hash__`/`__eq__` callbacks), every scalar key the dict's own scalar
 * rules (velo_lang_keyed_scalar_ops). Owned by a per-run pool used by the
 * bytecode VM, so a VELO_LANG_DICT value only borrows the pointer.
 */
#ifndef VELO_LANG_DICT_H
#define VELO_LANG_DICT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"        /* velo_arena_t (the dict's own growth arena) */
#include "velo/lang/cgkeyed.h" /* velo_list_i64, velo_cgkeyed_ops */
#include "velo/lang/cgstr.h"   /* velo_cgstr (a str key slot's pointee) */
#include "velo/lang/slot.h"    /* velo_lang_slot_value (the value column) */
#include "velo/lang/string.h"  /* velo_lang_string_body / _of_body */
#include "velo/lang/type.h"    /* velo_lang_type_kind_t (the static key/value
                               types) */
#include "velo/lang/value.h"

/** A key/element as an 8-byte keyed-body SLOT, by the container's STATIC kind
 *  @p kind: a struct as its pointer, a str/bytes as its embedded velo_cgstr
 *  (the native slot's pointee), every other hashable kind
 *  (int, bool normalised to 0/1, enum, char) as its integer. The store half of
 *  the boundary -- a field read, no allocation. */
static inline int64_t
velo_lang_keyed_slot(velo_lang_value_t v, velo_lang_type_kind_t kind)
{
    if (kind == VELO_LT_STRUCT) {
        return (int64_t)(uintptr_t)v.as.strct;
    }
    if (kind == VELO_LT_TUPLE) {
        /* a composite key: the immutable tuple itself (its positions' kinds
         * ride it), docs/composite-keys-design.md */
        return (int64_t)(uintptr_t)v.as.list;
    }
    if (kind == VELO_LT_OPTIONAL) {
        /* a by-value `T | None` key: @p v views its cell; None is the 0
         * slot, a present one the cell's address, BORROWED until an insert
         * keeps its own copy (velo_lang_keyed_slot_owned) */
        const velo_lang_cell_t *c = velo_lang_view_cell(v);
        return c == NULL || velo_lang_cell_tag_read(*c) == VELO_LANG_NONE
                   ? 0
                   : (int64_t)(uintptr_t)c;
    }
    if (kind == VELO_LT_STRING || kind == VELO_LT_BYTES) {
        return (int64_t)(uintptr_t)velo_lang_string_body(v.as.str);
    }
    if (kind == VELO_LT_BOOL) {
        return v.as.b ? 1 : 0; /* a bool view's payload is `as.b` */
    }
    return v.as.i;
}

/** The load half of the boundary: the operand-stack value of keyed-body
 *  @p slot, its tag rebuilt from the container's STATIC kind @p kind -- a
 *  struct, a str (bytes is the same runtime object), a bool (normalised
 *  to 0/1 on store), else an int (int, enum, char: every one INT-tagged,
 *  velo_lang_slot_admits).
 *  VELO_LT_ANY is INT-ONLY: an unrecorded kind (no checked compile stores a
 * value under one) reads every slot back as an int, so an
 *  unstamped str/struct set or dict is unsupported -- its lookups are
 *  pointer-identity, and its elements also load as
 *  ints. Every checked program stamps a concrete kind. */
static inline velo_lang_value_t
velo_lang_keyed_value(int64_t slot, velo_lang_type_kind_t kind)
{
    if (kind == VELO_LT_STRUCT) {
        return velo_lang_struct_value(
            (struct velo_lang_struct *)(uintptr_t)slot);
    }
    if (kind == VELO_LT_TUPLE) {
        return velo_lang_list_value((struct velo_lang_list *)(uintptr_t)slot);
    }
    if (kind == VELO_LT_OPTIONAL) {
        /* a view of the container's own cell; the 0 slot views None */
        static const velo_lang_cell_t velo__none = {.tag = VELO_LANG_NONE};
        return velo_lang_cell_view(
            slot != 0 ? (const velo_lang_cell_t *)(uintptr_t)slot
                      : &velo__none);
    }
    if (kind == VELO_LT_STRING || kind == VELO_LT_BYTES) {
        return velo_lang_string_value(
            velo_lang_string_of_body((velo_cgstr *)(uintptr_t)slot));
    }
    if (kind == VELO_LT_BOOL) {
        /* The slot holds the normalised 0/1; the value leaves BOOL-tagged,
         * the tag its static kind fixes (an INT-tagged bool key
         * stored into a bool-stamped slot tripped the Debug check). */
        return velo_lang_bool(slot != 0);
    }
    return velo_lang_int(slot);
}

/** The VM's scalar key rules as a keyed-ops record, by static kind: str/bytes
 *  hash their bytes by THE str / bytes hash (velo/hashkey.h velo_hash_bytes)
 *  and compare bytes; every other scalar (and VELO_LT_ANY) hashes the integer
 *  by THE int-like hash (velo_hash_i64) and compares it. Never for a
 *  struct, whose record is the executor's. Static, never NULL. */
const velo_cgkeyed_ops *velo_lang_keyed_scalar_ops(velo_lang_type_kind_t kind);

/** The COMPOSITE key rules (docs/composite-keys-design.md) for a container of
 *  static key kind @p kind (VELO_LT_TUPLE): hash and compare a key
 *  position by position, each position read by its own stored kind, down to
 *  the scalar rules. Static, never NULL. */
const velo_cgkeyed_ops *
velo_lang_keyed_composite_ops(velo_lang_type_kind_t kind);

/** Whether static key kind @p kind is a COMPOSITE key (a tuple): its slot is
 *  a pointer to the immutable record, probed by the composite rules. */
static inline bool
velo_lang_keyed_is_composite(velo_lang_type_kind_t kind)
{
    return kind == VELO_LT_TUPLE || kind == VELO_LT_OPTIONAL;
}

/** Whether a key slot of static kind @p kind may point at a cell its
 *  container must own: a by-value `T | None` (its operand's cell is only
 *  borrowed by the op). */
static inline bool
velo_lang_keyed_slot_borrows(velo_lang_type_kind_t kind)
{
    return kind == VELO_LT_OPTIONAL;
}

/** The slot an INSERT stores for @p slot, a key slot of static kind @p kind
 *  (velo_lang_keyed_slot), into @p out: the same slot, except a present
 *  by-value `T | None`, whose borrowed cell is copied into @p arena first
 *  (a container owns its key cells). false on OOM, nothing written. */
bool velo_lang_keyed_slot_owned(velo_arena_t *arena, int64_t slot,
                                velo_lang_type_kind_t kind, int64_t *out);

/** The record a keyed container of static kind @p kind probes with: the
 *  executor's struct-dunder record @p dunders (NULL -> a struct op faults
 *  cleanly) for a struct, the composite rules for a tuple, the scalar rules
 *  otherwise. */
static inline const velo_cgkeyed_ops *
velo_lang_keyed_ops(velo_lang_type_kind_t kind, const velo_cgkeyed_ops *dunders)
{
    if (kind == VELO_LT_STRUCT) {
        return dunders;
    }
    return velo_lang_keyed_is_composite(kind)
               ? velo_lang_keyed_composite_ops(kind)
               : velo_lang_keyed_scalar_ops(kind);
}

/* --- the VALUE column ----------------------
 *
 * A dict value is an 8-byte SLOT whose meaning the dict's static VALUE kind
 * fixes (stamped from Dict[K, V]'s V at construction, never read off a value),
 * through the shared value slot codec (velo/lang/slot.h; S3c-1 renamed S2b's
 * dict-only codec so a list body rides the same one). A CELL kind's {tag, obj}
 * cell is minted per STORE in the dict's own arena (DEC-412-4 (b)) and
 * immutable once minted (a replacing store mints a fresh one), so a load's
 * copy can never alias a later write. */

/** The growth arena's chunk size for one keyed container: small, since most
 *  sets/dicts are; a larger growth step gets a chunk of its own size. */
#define VELO_LANG_KEYED_ARENA_CHUNK 256

struct velo_lang_dict {
    const void *owner; /**< Minting pool (ownership/lifetime domain); see
                          velo_lang_list::owner. MUST be first: the shared
                          velo_lang_obj_header prefix (object.h). */
    /* The static key type (Dict[K,V]'s K), stamped at construction from the
     * checked type: what a key slot means (velo_lang_keyed_slot/_value) and
     * which ops record probes it. VELO_LT_STRUCT routes through the
     * executor's dunders. */
    velo_lang_type_kind_t key_kind;
    /* The static VALUE type kind (Dict[K,V]'s V), stamped at construction
     * beside key_kind: what a value slot means
     * (velo_lang_slot_value / velo_lang_cell_load). velo_lang_dict_new takes
     * both kinds, so no dict ever exists unstamped. */
    velo_lang_type_kind_t value_kind;
    velo_arena_t
        arena; /**< growth storage for keys, values, cells (DEC-412-4) */
    velo_list_i64 keys; /**< the keyed body (cgkeyed.h), insertion-ordered */
    int64_t *values;    /**< value SLOTS, parallel to keys.velo__items */
};

typedef struct velo_lang_dict_pool {
    struct velo_lang_dict **items;
    size_t count;
    size_t cap;
} velo_lang_dict_pool_t;

/** Allocate an empty dict, owned by @p pool, stamped with its static key kind
 *  @p key_kind and value kind @p value_kind (Dict[K,V]'s K and V). NULL on
 *  OOM. */
struct velo_lang_dict *velo_lang_dict_new(velo_lang_dict_pool_t *pool,
                                          velo_lang_type_kind_t key_kind,
                                          velo_lang_type_kind_t value_kind);

/** The number of entries in @p d. */
static inline size_t
velo_lang_dict_count(const struct velo_lang_dict *d)
{
    return (size_t)d->keys.velo__len;
}

/** Entry @p i's key as an operand-stack value (the load boundary). */
static inline velo_lang_value_t
velo_lang_dict_key_at(const struct velo_lang_dict *d, size_t i)
{
    return velo_lang_keyed_value(d->keys.velo__items[i], d->key_kind);
}

/** Entry @p i's value of a BARE-value-kinded dict (the load boundary; a
 *  Debug build aborts on a cell value kind). */
static inline velo_lang_value_t
velo_lang_dict_value_at(const struct velo_lang_dict *d, size_t i)
{
    return velo_lang_slot_value(d->values[i], d->value_kind);
}

/** Entry @p i's value as its bare PAYLOAD, whatever the value kind (a cell
 *  value's tag dropped) -- for a reader whose own static kind fixes what the
 *  payload means (velo_lang_list_get_payload's twin). */
static inline velo_lang_value_t
velo_lang_dict_value_payload_at(const struct velo_lang_dict *d, size_t i)
{
    return velo_lang_slot_is_cell(d->value_kind)
               ? velo_lang_cell_payload(velo_lang_cell_load(d->values[i]))
               : velo_lang_slot_value(d->values[i], d->value_kind);
}

/** Entry @p i's value as a CELL, whatever the value kind (a bare one
 *  widened). */
static inline velo_lang_cell_t
velo_lang_dict_value_cell_at(const struct velo_lang_dict *d, size_t i)
{
    return velo_lang_cell_of_slot(d->values[i], d->value_kind);
}

/** Entry @p i's CACHED key hash. */
static inline int64_t
velo_lang_dict_hash_at(const struct velo_lang_dict *d, size_t i)
{
    return d->keys.velo__hashes[i];
}

/** True if a keyed container whose key (dict) / element (set) STAMP is
 * @p kind takes a SCALAR key: an int-like kind (int, bool, enum, char) or a
 * str/bytes. Asked of the container's static stamp, never of a key value's
 * runtime tag, so it answers once per container op, not per
 * key. VELO_LT_ANY (an unrecorded stamp, whose keyed
 * codec is int-only) is admitted as before. A struct stamp is the caller's
 * own arm (its dunders), so it is not a scalar key here. */
bool velo_lang_dict_key_kind_ok(velo_lang_type_kind_t kind);

/* THE COUNT RULE is the shared probe's (velo/lang/cgkeyed.h): a
 * struct key's `__hash__` runs EXACTLY ONCE per find / set, on the query key;
 * `__eq__` only against an entry whose cached hash is EQUAL, in insertion
 * order, first match, as `stored.__eq__(query)`; growth and a copy
 * (velo_lang_dict_append_hashed) run neither. @p dunders below is the
 * executor's struct-key record (ignored for a scalar-keyed dict). */

/** Index of @p key in @p dict (hashes @p key once), or -1 -- also -1 when a
 *  struct key's dunder faulted, the detail in @p dunders' ctx (the executor
 *  tells "absent" from "faulted" by its ctx, not this return). */
ptrdiff_t velo_lang_dict_find(const struct velo_lang_dict *dict,
                              velo_lang_value_t key,
                              const velo_cgkeyed_ops *dunders);

/** velo_lang_dict_find for a key whose hash is already known (another dict's
 *  cached entry hash) — runs no `__hash__`. */
ptrdiff_t velo_lang_dict_find_hashed(const struct velo_lang_dict *dict,
                                     velo_lang_value_t key, int64_t hash,
                                     const velo_cgkeyed_ops *dunders);

/** Set @p Dict[@p key] = @p value (replace if present, else append, preserving
 *  insertion order); hashes @p key once. @p value is stored as a slot by the
 *  dict's value_kind (a CELL kind mints its cell first, so an OOM there
 *  leaves the dict untouched). false on OOM or a dunder fault (the executor
 *  tells them apart by its ctx). */
bool velo_lang_dict_set(struct velo_lang_dict *dict, velo_lang_value_t key,
                        velo_lang_value_t value,
                        const velo_cgkeyed_ops *dunders);

/** velo_lang_dict_set of a CELL value, whatever the value kind: a cell kind
 *  mints its cell, a bare one stores the payload narrowed by the kind (a
 *  Debug build aborts on a tag the kind does not admit). */
bool velo_lang_dict_set_cell(struct velo_lang_dict *dict, velo_lang_value_t key,
                             velo_lang_cell_t value,
                             const velo_cgkeyed_ops *dunders);

/** Append (@p key, @p value) with the key's known @p hash WITHOUT a find — for
 *  a copy of another dict's (already distinct) keys; runs no dunder. false on
 *  OOM. */
bool velo_lang_dict_append_hashed(struct velo_lang_dict *dict,
                                  velo_lang_value_t key,
                                  velo_lang_value_t value, int64_t hash);

/** velo_lang_dict_append_hashed of a CELL value (as
 *  velo_lang_dict_set_cell). */
bool velo_lang_dict_append_hashed_cell(struct velo_lang_dict *dict,
                                       velo_lang_value_t key,
                                       velo_lang_cell_t value, int64_t hash);

/** Remove @p key from @p dict (`del d[k]`): hashes @p key once, closes the gap
 *  on its shorter side keeping insertion order (values with the keys); no
 *  callback, no allocation (velo_cgkeyed_remove). VELO_CGKEYED_MISSING when
 * absent, VELO_CGKEYED_FAULTED when a struct key's dunder faulted (the detail
 * in @p dunders' ctx). */
velo_cgkeyed_rc velo_lang_dict_remove(struct velo_lang_dict *dict,
                                      velo_lang_value_t key,
                                      const velo_cgkeyed_ops *dunders);

/** `d.pop(k)`: remove @p key as velo_lang_dict_remove does and give its value
 *  SLOT in @p vslot (the dict's value_kind says what it means).
 *  VELO_CGKEYED_MISSING when absent (nothing changes), VELO_CGKEYED_FAULTED
 *  when a struct key's dunder faulted. */
velo_cgkeyed_rc velo_lang_dict_pop(struct velo_lang_dict *dict,
                                   velo_lang_value_t key,
                                   const velo_cgkeyed_ops *dunders,
                                   int64_t *vslot);

/** `d.popitem()`: remove the LAST entry (insertion order), its key slot in
 *  @p kslot and value slot in @p vslot. VELO_CGKEYED_MISSING when empty. No
 *  callback runs. */
velo_cgkeyed_rc velo_lang_dict_popitem(struct velo_lang_dict *dict,
                                       int64_t *kslot, int64_t *vslot);

/** `d.clear()`: every entry out (the arrays stay allocated). */
void velo_lang_dict_clear(struct velo_lang_dict *dict);

/** Release every dict in the pool. NULL-safe. */
void velo_lang_dict_pool_free(velo_lang_dict_pool_t *pool);

/**
 * @brief Free every dict minted at or after @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; @c cap and
 *        the pool's own array are KEPT. NULL-safe; a no-op when
 *        `mark >= count`.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing. Each freed dict's own growth
 * arena is finalised with it (DEC-412-4 (b)).
 */
void velo_lang_dict_pool_rewind(velo_lang_dict_pool_t *pool, size_t mark);

#endif /* VELO_LANG_DICT_H */
