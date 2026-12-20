/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file set.c
 * @brief domain.velo runtime set object (see set.h): the pool, plus thin
 *        wrappers over the shared keyed probe (velo/lang/cgkeyed.h).
 */

#include "velo/lang/set.h"

#include <stdlib.h>

#include "velo/arena.h"         /* the set's own growth arena */
#include "velo/lang/cgkeyed.h"  /* the shared probe/add/remove/append */
#include "velo/lang/dict.h"     /* velo_lang_keyed_slot / velo_lang_keyed_ops */
#include "velo/memory_budget.h" /* the compile-time budget's wrappers */
#include "velo/memstats.h"

/* The ops record @p set probes with: the executor's struct record for a
 * struct set, the scalar rules otherwise (DEC-412-7 (b): one body shape for
 * every VM set). */
static const velo_cgkeyed_ops *
set_ops(const struct velo_lang_set *set, const velo_cgkeyed_ops *dunders)
{
    return velo_lang_keyed_ops(set->elem_kind, dunders);
}

struct velo_lang_set *
velo_lang_set_new(velo_lang_set_pool_t *pool)
{
    struct velo_lang_set *set = velo_memory_budget_calloc(1, sizeof(*set));
    if (set == NULL) {
        return NULL;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        /* items is a pointer-to-pointer array; cast both directions explicitly
         * (clang-tidy flags a multilevel void*<->T** conversion). */
        struct velo_lang_set **grown =
            (struct velo_lang_set **)velo_memory_budget_realloc(
                (void *)pool->items, newcap * sizeof(struct velo_lang_set *));
        if (grown == NULL) {
            velo_memory_budget_free(set);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    /* The arena allocates nothing until the first append (arena.c), so an
     * empty set costs only this struct. */
    velo_arena_init(&set->arena, VELO_LANG_KEYED_ARENA_CHUNK);
    velo_arena_set_counted(&set->arena); /* a Domain memory budget */
    set->owner = pool; /* ownership/lifetime domain (CoW across a boundary) */
    pool->items[pool->count++] = set;
    return set;
}

bool
velo_lang_set_contains(const struct velo_lang_set *set, velo_lang_value_t elem,
                       const velo_cgkeyed_ops *dunders)
{
    int64_t at = -1;
    return velo_cgkeyed_find(&set->body,
                             velo_lang_keyed_slot(elem, set->elem_kind),
                             set_ops(set, dunders), &at) == VELO_CGKEYED_OK &&
           at >= 0;
}

bool
velo_lang_set_contains_hashed(const struct velo_lang_set *set,
                              velo_lang_value_t elem, int64_t hash,
                              const velo_cgkeyed_ops *dunders)
{
    int64_t at = -1;
    return velo_cgkeyed_find_h(&set->body,
                               velo_lang_keyed_slot(elem, set->elem_kind), hash,
                               set_ops(set, dunders), &at) == VELO_CGKEYED_OK &&
           at >= 0;
}

bool
velo_lang_set_add(struct velo_lang_set *set, velo_lang_value_t elem,
                  const velo_cgkeyed_ops *dunders)
{
    int64_t at = -1;
    int64_t slot = velo_lang_keyed_slot(elem, set->elem_kind);
    if (velo_lang_keyed_slot_borrows(set->elem_kind) && slot != 0) {
        /* a borrowed cell: a member keeps its own, a new one gets a copy */
        if (velo_cgkeyed_find(&set->body, slot, set_ops(set, dunders), &at) !=
            VELO_CGKEYED_OK) {
            return false;
        }
        if (at >= 0) {
            return true;
        }
        if (!velo_lang_keyed_slot_owned(&set->arena, slot, set->elem_kind,
                                        &slot)) {
            return false;
        }
    }
    return velo_cgkeyed_add(&set->arena, &set->body, slot,
                            set_ops(set, dunders), (velo_cgkeyed_col *)0,
                            &at) == VELO_CGKEYED_OK;
}

bool
velo_lang_set_append_hashed(struct velo_lang_set *set, velo_lang_value_t elem,
                            int64_t hash)
{
    int64_t slot = 0;
    return velo_lang_keyed_slot_owned(
               &set->arena, velo_lang_keyed_slot(elem, set->elem_kind),
               set->elem_kind, &slot) &&
           velo_cgkeyed_append_hashed(&set->arena, &set->body, slot, hash,
                                      (velo_cgkeyed_col *)0) == VELO_CGKEYED_OK;
}

bool
velo_lang_set_remove(struct velo_lang_set *set, velo_lang_value_t elem,
                     const velo_cgkeyed_ops *dunders)
{
    return velo_cgkeyed_remove(
               &set->body, velo_lang_keyed_slot(elem, set->elem_kind),
               set_ops(set, dunders), (velo_cgkeyed_col *)0) == VELO_CGKEYED_OK;
}

bool
velo_lang_set_pop(struct velo_lang_set *set, int64_t *slot)
{
    int64_t unused = 0;
    return velo_cgkeyed_pop_last(&set->body, (velo_cgkeyed_col *)0, slot,
                                 &unused) == VELO_CGKEYED_OK;
}

void
velo_lang_set_clear(struct velo_lang_set *set)
{
    velo_cgkeyed_clear(&set->body);
}

void
velo_lang_set_pool_rewind(velo_lang_set_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_SET, pool->count, pool->cap);
    for (size_t i = mark; i < pool->count; i++) {
        /* The body's every array lives in the set's own arena. */
        velo_arena_fini(&pool->items[i]->arena);
        velo_memory_budget_free(pool->items[i]);
    }
    if (mark < pool->count) {
        pool->count = mark;
    }
}

void
velo_lang_set_pool_free(velo_lang_set_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_lang_set_pool_rewind(pool, 0);
    velo_memory_budget_free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}
