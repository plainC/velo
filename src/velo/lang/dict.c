/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file dict.c
 * @brief domain.velo runtime dict (map) object (see dict.h): the pool, thin
 *        wrappers over the shared keyed probe (velo/lang/cgkeyed.h), and the
 *        VM's scalar key rules as a keyed-ops record.
 */

#include "velo/lang/dict.h"

#include <stdint.h>
#ifndef NDEBUG
#include <stdio.h> /* the Debug-only admissibility check's report */
#endif
#include <stdlib.h>

#include "velo/arena.h"         /* the dict's own growth arena */
#include "velo/lang/cgkeyed.h"  /* the shared probe/add/append */
#include "velo/lang/cgobj.h"    /* velo_cgkeyed_str_ops (the str-key rules) */
#include "velo/lang/list.h"     /* a tuple key's positions */
#include "velo/lang/slot.h"     /* the value column's codec (store half) */
#include "velo/memory_budget.h" /* the compile-time budget's wrappers */
#include "velo/memstats.h"
#include "velo/text_out.h"

/* --- the scalar key rules (the struct rules are the executor's) ----------- */

/* The str (or bytes -- the same runtime object) key rules are
 * the emitted C's own record, velo_cgkeyed_str_ops (cgobj.h):
 * a str key's slot holds the string's embedded velo_cgstr --
 * the pointee a native str slot holds -- so the VM and native hash it by
 * velo_lang_hash_bytes (THE string hash, the one `hash(s)` returns) and
 * compare by the span core's equality, as ONE record (the VM's two
 * former adapters are gone). Pinned on both sides: test_lang_keyed_counts[_
 * native]. */

const velo_cgkeyed_ops *
velo_lang_keyed_scalar_ops(velo_lang_type_kind_t kind)
{
    /* Every other scalar is an int-like key: the int rules the emitted C's
     * Set[int]/Dict[int, V] run too (cgkeyed.h). */
    return kind == VELO_LT_STRING || kind == VELO_LT_BYTES
               ? velo_cgkeyed_str_ops()
               : velo_cgkeyed_int_ops();
}

/* --- the composite key rules (docs/composite-keys-design.md) -------------
 *
 * A tuple key's slot is the tuple list itself. Each position is read as a
 * cell (velo_lang_list_get_cell: its stored kind, or a cell-stamped slot's
 * own tag) and keyed by the scalar rules; a nested tuple recurses. Equal
 * keys hash equal: equality is position-wise by the same per-position rule.
 * The checker admits only int/bool/enum/char/str/bytes positions and nested
 * tuples of them (hashable_key_ok), so the walk never meets another tag. */

/* The hash of one tuple position @p c. */
static int64_t
composite_hash_cell(velo_lang_cell_t c)
{
    switch (velo_lang_cell_tag_read(c)) {
    case VELO_LANG_STRING:
        return velo_cgkeyed_str_hash(
            (int64_t)(uintptr_t)velo_lang_string_body(c.as.str));
    case VELO_LANG_LIST: {
        const struct velo_lang_list *l = c.as.list;
        int64_t h = VELO_CGKEYED_COMPOSITE_SEED;
        for (size_t i = 0; i < velo_lang_list_len(l); i++) {
            h = velo_cgkeyed_combine(
                h, composite_hash_cell(velo_lang_list_get_cell(l, i)));
        }
        return velo_cgkeyed_int_hash(h);
    }
    case VELO_LANG_BOOL:
        return velo_cgkeyed_int_hash(c.as.b ? 1 : 0);
    case VELO_LANG_NONE:
        return 0;
    default:
        return velo_cgkeyed_int_hash(c.as.i);
    }
}

/* Whether tuple positions @p a and @p b are equal. */
static bool
composite_eq_cell(velo_lang_cell_t a, velo_lang_cell_t b)
{
    velo_lang_value_kind_t ta = velo_lang_cell_tag_read(a);
    if (ta != velo_lang_cell_tag_read(b)) {
        return false;
    }
    switch (ta) {
    case VELO_LANG_STRING:
        return velo_cgkeyed_str_eq(
            (int64_t)(uintptr_t)velo_lang_string_body(a.as.str),
            (int64_t)(uintptr_t)velo_lang_string_body(b.as.str));
    case VELO_LANG_LIST: {
        const struct velo_lang_list *la = a.as.list;
        const struct velo_lang_list *lb = b.as.list;
        if (velo_lang_list_len(la) != velo_lang_list_len(lb)) {
            return false;
        }
        for (size_t i = 0; i < velo_lang_list_len(la); i++) {
            if (!composite_eq_cell(velo_lang_list_get_cell(la, i),
                                   velo_lang_list_get_cell(lb, i))) {
                return false;
            }
        }
        return true;
    }
    case VELO_LANG_BOOL:
        return a.as.b == b.as.b;
    case VELO_LANG_NONE:
        return true;
    default:
        return a.as.i == b.as.i;
    }
}

/* A tuple key slot as the cell the walk reads. */
static velo_lang_cell_t
composite_tuple_cell(int64_t slot)
{
    velo_lang_cell_t c = {.tag = VELO_LANG_LIST};
    c.as.list = (struct velo_lang_list *)(uintptr_t)slot;
    return c;
}

static bool
composite_tuple_hash_cb(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    *out = composite_hash_cell(composite_tuple_cell(slot));
    return true;
}

static bool
composite_tuple_eq_cb(void *ctx, int64_t stored, int64_t query, bool *out)
{
    (void)ctx;
    *out = composite_eq_cell(composite_tuple_cell(stored),
                             composite_tuple_cell(query));
    return true;
}

/* A `T | None` key slot as the cell the walk reads: 0 is None. */
static velo_lang_cell_t
composite_opt_cell(int64_t slot)
{
    if (slot == 0) {
        velo_lang_cell_t none = {.tag = VELO_LANG_NONE};
        return none;
    }
    return *(const velo_lang_cell_t *)(uintptr_t)slot;
}

static bool
composite_opt_hash_cb(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    *out = composite_hash_cell(composite_opt_cell(slot));
    return true;
}

static bool
composite_opt_eq_cb(void *ctx, int64_t stored, int64_t query, bool *out)
{
    (void)ctx;
    *out = composite_eq_cell(composite_opt_cell(stored),
                             composite_opt_cell(query));
    return true;
}

bool
velo_lang_keyed_slot_owned(velo_arena_t *arena, int64_t slot,
                           velo_lang_type_kind_t kind, int64_t *out)
{
    if (velo_lang_keyed_slot_borrows(kind) && slot != 0) {
        return velo_lang_cell_store(
            arena, *(const velo_lang_cell_t *)(uintptr_t)slot, out);
    }
    *out = slot;
    return true;
}

const velo_cgkeyed_ops *
velo_lang_keyed_composite_ops(velo_lang_type_kind_t kind)
{
    static const velo_cgkeyed_ops tuple_ops = {composite_tuple_hash_cb,
                                               composite_tuple_eq_cb, NULL};
    static const velo_cgkeyed_ops opt_ops = {composite_opt_hash_cb,
                                             composite_opt_eq_cb, NULL};
    return kind == VELO_LT_OPTIONAL ? &opt_ops : &tuple_ops;
}

/* --- the dict ---------------------------------------------------------------
 */

/* The ops record @p dict probes with (the set_ops twin). */
static const velo_cgkeyed_ops *
dict_ops(const struct velo_lang_dict *dict, const velo_cgkeyed_ops *dunders)
{
    return velo_lang_keyed_ops(dict->key_kind, dunders);
}

struct velo_lang_dict *
velo_lang_dict_new(velo_lang_dict_pool_t *pool, velo_lang_type_kind_t key_kind,
                   velo_lang_type_kind_t value_kind)
{
    struct velo_lang_dict *dict = velo_memory_budget_calloc(1, sizeof(*dict));
    if (dict == NULL) {
        return NULL;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        /* items is a pointer-to-pointer array; cast both directions explicitly
         * (clang-tidy flags a multilevel void*<->T** conversion). */
        struct velo_lang_dict **grown =
            (struct velo_lang_dict **)velo_memory_budget_realloc(
                (void *)pool->items, newcap * sizeof(struct velo_lang_dict *));
        if (grown == NULL) {
            velo_memory_budget_free(dict);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    /* Nothing is allocated until the first insert (arena.c). */
    velo_arena_init(&dict->arena, VELO_LANG_KEYED_ARENA_CHUNK);
    velo_arena_set_counted(&dict->arena); /* a Domain memory budget */
    dict->key_kind = key_kind;
    dict->value_kind = value_kind;
    dict->owner = pool; /* ownership/lifetime domain (CoW across a boundary) */
    pool->items[pool->count++] = dict;
    return dict;
}

bool
velo_lang_dict_key_kind_ok(velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_BOOL:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_TUPLE:
    case VELO_LT_OPTIONAL: /* a by-value `T | None` (its cell slot) */
    case VELO_LT_ANY:
        return true;
    default:
        return false;
    }
}

ptrdiff_t
velo_lang_dict_find(const struct velo_lang_dict *dict, velo_lang_value_t key,
                    const velo_cgkeyed_ops *dunders)
{
    int64_t at = -1;
    if (velo_cgkeyed_find(&dict->keys,
                          velo_lang_keyed_slot(key, dict->key_kind),
                          dict_ops(dict, dunders), &at) != VELO_CGKEYED_OK) {
        return -1; /* a dunder faulted; its ctx latched the detail */
    }
    return (ptrdiff_t)at;
}

ptrdiff_t
velo_lang_dict_find_hashed(const struct velo_lang_dict *dict,
                           velo_lang_value_t key, int64_t hash,
                           const velo_cgkeyed_ops *dunders)
{
    int64_t at = -1;
    if (velo_cgkeyed_find_h(&dict->keys,
                            velo_lang_keyed_slot(key, dict->key_kind), hash,
                            dict_ops(dict, dunders), &at) != VELO_CGKEYED_OK) {
        return -1; /* __eq__ faulted; its ctx latched the detail */
    }
    return (ptrdiff_t)at;
}

/* The value slot for cell @p c under @p dict's value kind: a cell kind mints
 * a fresh cell in the dict's arena (immutable once minted, so a load's copy
 * never aliases a later write); a bare kind is the payload narrowed by the
 * kind. false on OOM. */
static bool
dict_cell_slot(struct velo_lang_dict *dict, velo_lang_cell_t c, int64_t *out)
{
    if (velo_lang_slot_is_cell(dict->value_kind)) {
        return velo_lang_cell_store(&dict->arena, c, out);
    }
#ifndef NDEBUG
    velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(c);
    if (!velo_lang_slot_admits(dict->value_kind, tag)) {
        velo_text_printf(
            stderr,
            "velo: internal error: a dict value stamped kind %d stored a "
            "cell tagged %d (gitea #412 S2b, DEC-412-S3-5)\n",
            (int)dict->value_kind, (int)tag);
        abort();
    }
#endif
    *out = velo_lang_cell_narrow_slot(c, dict->value_kind);
    return true;
}

/* Set @p dict[@p key] to the ready value slot @p vslot. */
static bool
dict_set_slot(struct velo_lang_dict *dict, velo_lang_value_t key, int64_t vslot,
              const velo_cgkeyed_ops *dunders)
{
    /* ONE hash serves the find and the insert (a borrowed `T | None` key:
     * a find, then the add); the value column
     * grows and stays parallel with the key body. */
    int64_t at = -1;
    int64_t kslot = velo_lang_keyed_slot(key, dict->key_kind);
    if (velo_lang_keyed_slot_borrows(dict->key_kind) && kslot != 0) {
        /* a borrowed cell: an entry keeps its own, a new one gets a copy
         * (the composite rules are pure, so the second hash is free) */
        if (velo_cgkeyed_find(&dict->keys, kslot, dict_ops(dict, dunders),
                              &at) != VELO_CGKEYED_OK) {
            return false;
        }
        if (at >= 0) {
            dict->values[at] = vslot;
            return true;
        }
        if (!velo_lang_keyed_slot_owned(&dict->arena, kslot, dict->key_kind,
                                        &kslot)) {
            return false;
        }
    }
    velo_cgkeyed_col col = {(void *)dict->values, sizeof(int64_t)};
    velo_cgkeyed_rc rc = velo_cgkeyed_add(&dict->arena, &dict->keys, kslot,
                                          dict_ops(dict, dunders), &col, &at);
    dict->values = (int64_t *)col.velo__base;
    if (rc != VELO_CGKEYED_OK) {
        return false;
    }
    dict->values[at] = vslot;
    return true;
}

bool
velo_lang_dict_set(struct velo_lang_dict *dict, velo_lang_value_t key,
                   velo_lang_value_t value, const velo_cgkeyed_ops *dunders)
{
    return dict_set_slot(dict, key, velo_lang_slot_of(dict->value_kind, value),
                         dunders);
}

bool
velo_lang_dict_set_cell(struct velo_lang_dict *dict, velo_lang_value_t key,
                        velo_lang_cell_t value, const velo_cgkeyed_ops *dunders)
{
    /* The value's slot is made FIRST, so a cell OOM leaves the dict
     * untouched. */
    int64_t vslot = 0;
    return dict_cell_slot(dict, value, &vslot) &&
           dict_set_slot(dict, key, vslot, dunders);
}

velo_cgkeyed_rc
velo_lang_dict_remove(struct velo_lang_dict *dict, velo_lang_value_t key,
                      const velo_cgkeyed_ops *dunders)
{
    velo_cgkeyed_col col = {(void *)dict->values, sizeof(int64_t)};
    velo_cgkeyed_rc rc = velo_cgkeyed_remove(
        &dict->keys, velo_lang_keyed_slot(key, dict->key_kind),
        dict_ops(dict, dunders), &col);
    dict->values = (int64_t *)col.velo__base;
    return rc;
}

velo_cgkeyed_rc
velo_lang_dict_pop(struct velo_lang_dict *dict, velo_lang_value_t key,
                   const velo_cgkeyed_ops *dunders, int64_t *vslot)
{
    velo_cgkeyed_col col = {(void *)dict->values, sizeof(int64_t)};
    velo_cgkeyed_rc rc = velo_cgkeyed_pop_key(
        &dict->keys, velo_lang_keyed_slot(key, dict->key_kind),
        dict_ops(dict, dunders), &col, vslot);
    dict->values = (int64_t *)col.velo__base;
    return rc;
}

velo_cgkeyed_rc
velo_lang_dict_popitem(struct velo_lang_dict *dict, int64_t *kslot,
                       int64_t *vslot)
{
    velo_cgkeyed_col col = {(void *)dict->values, sizeof(int64_t)};
    velo_cgkeyed_rc rc = velo_cgkeyed_pop_last(&dict->keys, &col, kslot, vslot);
    dict->values = (int64_t *)col.velo__base;
    return rc;
}

void
velo_lang_dict_clear(struct velo_lang_dict *dict)
{
    velo_cgkeyed_clear(&dict->keys);
}

/* Append (@p key, the ready value slot @p vslot) with the key's @p hash. */
static bool
dict_append_slot(struct velo_lang_dict *dict, velo_lang_value_t key,
                 int64_t vslot, int64_t hash)
{
    int64_t kslot = 0;
    if (!velo_lang_keyed_slot_owned(&dict->arena,
                                    velo_lang_keyed_slot(key, dict->key_kind),
                                    dict->key_kind, &kslot)) {
        return false;
    }
    velo_cgkeyed_col col = {(void *)dict->values, sizeof(int64_t)};
    velo_cgkeyed_rc rc = velo_cgkeyed_append_hashed(&dict->arena, &dict->keys,
                                                    kslot, hash, &col);
    dict->values = (int64_t *)col.velo__base;
    if (rc != VELO_CGKEYED_OK) {
        return false;
    }
    dict->values[dict->keys.velo__len - 1] = vslot;
    return true;
}

bool
velo_lang_dict_append_hashed(struct velo_lang_dict *dict, velo_lang_value_t key,
                             velo_lang_value_t value, int64_t hash)
{
    return dict_append_slot(dict, key,
                            velo_lang_slot_of(dict->value_kind, value), hash);
}

bool
velo_lang_dict_append_hashed_cell(struct velo_lang_dict *dict,
                                  velo_lang_value_t key, velo_lang_cell_t value,
                                  int64_t hash)
{
    int64_t vslot = 0;
    return dict_cell_slot(dict, value, &vslot) &&
           dict_append_slot(dict, key, vslot, hash);
}

void
velo_lang_dict_pool_rewind(velo_lang_dict_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_DICT, pool->count, pool->cap);
    for (size_t i = mark; i < pool->count; i++) {
        /* Keys, hashes, index, value slots and value cells all live in the
         * dict's own arena. */
        velo_arena_fini(&pool->items[i]->arena);
        velo_memory_budget_free(pool->items[i]);
    }
    if (mark < pool->count) {
        pool->count = mark;
    }
}

void
velo_lang_dict_pool_free(velo_lang_dict_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_lang_dict_pool_rewind(pool, 0);
    velo_memory_budget_free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}
