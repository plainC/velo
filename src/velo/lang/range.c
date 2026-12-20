/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file range.c
 * @brief domain.velo lazy integer range (see range.h).
 */

#include "velo/lang/range.h"

#include <stdlib.h>

#include "velo/lang/int_ops.h"  /* velo_lang_irange_len (the one count) */
#include "velo/memory_budget.h" /* the compile-time budget's wrappers */
#include "velo/memstats.h"

struct velo_lang_range *
velo_lang_range_new(velo_lang_range_pool_t *pool, int64_t start, int64_t stop,
                    int64_t step)
{
    struct velo_lang_range *r = velo_memory_budget_calloc(1, sizeof(*r));
    if (r == NULL) {
        return NULL;
    }
    r->start = start;
    r->stop = stop;
    r->step = step;
    r->owner = pool;
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        /* items is a pointer-to-pointer array; cast both directions explicitly
         * (clang-tidy flags a multilevel void*<->T** conversion). */
        struct velo_lang_range **grown =
            (struct velo_lang_range **)velo_memory_budget_realloc(
                (void *)pool->items, newcap * sizeof(struct velo_lang_range *));
        if (grown == NULL) {
            velo_memory_budget_free(r);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = r;
    return r;
}

int64_t
velo_lang_range_len(const struct velo_lang_range *r)
{
    /* Count without materialising -- the ONE count formula both backends
     * read (velo_lang_irange_len, int_ops.h). It must not be a
     * local twin of the native emission that negated `step` signed, UB for a
     * step of INT64_MIN. */
    return velo_lang_irange_len(r->start, r->stop, r->step);
}

bool
velo_lang_range_at(const struct velo_lang_range *r, int64_t idx, int64_t *out)
{
    if (idx < 0 || idx >= velo_lang_range_len(r)) {
        return false;
    }
    /* start + idx*step in unsigned to avoid signed-overflow UB; the result is a
     * valid in-range value, so it round-trips through int64. The same rule as
     * velo_lang_islice_at (int_ops.h) and velo_cgrange_at (cgrt.h). */
    *out = (int64_t)((uint64_t)r->start + (uint64_t)idx * (uint64_t)r->step);
    return true;
}

void
velo_lang_range_pool_rewind(velo_lang_range_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_RANGE, pool->count, pool->cap);
    for (size_t i = mark; i < pool->count; i++) {
        velo_memory_budget_free(pool->items[i]);
    }
    if (mark < pool->count) {
        pool->count = mark;
    }
}

void
velo_lang_range_release_loop(velo_lang_range_pool_t *pool,
                             const struct velo_lang_range *r)
{
    if (pool != NULL && r != NULL && r->loop_owned && pool->count > 0 &&
        pool->items[pool->count - 1] == r) {
        velo_lang_range_pool_rewind(pool, pool->count - 1);
    }
}

void
velo_lang_range_pool_free(velo_lang_range_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_lang_range_pool_rewind(pool, 0);
    velo_memory_budget_free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}
