/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file region_pool.c
 * @brief domain.velo per-owner adopted-region pool (see region_pool.h).
 */
#include "velo/lang/region_pool.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/region.h"

bool
velo_lang_region_track(velo_lang_region_pool_t *pool, velo_region_t *region)
{
    if (region == NULL) {
        return true; /* nothing to track */
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        velo_region_t **grown = (velo_region_t **)realloc(
            (void *)pool->items, newcap * sizeof(velo_region_t *));
        if (grown == NULL) {
            return false; /* untracked -> leaks; best-effort OOM */
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = region;
    return true;
}

void
velo_lang_region_pool_free(velo_lang_region_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    for (size_t i = 0; i < pool->count; i++) {
        velo_region_destroy(pool->items[i]);
    }
    free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}

size_t
velo_lang_region_pool_mark(const velo_lang_region_pool_t *pool)
{
    return pool != NULL ? pool->count : 0;
}

void
velo_lang_region_pool_rewind(velo_lang_region_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    while (pool->count > mark) {
        velo_region_destroy(pool->items[--pool->count]);
    }
}

bool
velo_lang_region_pool_untrack_since(velo_lang_region_pool_t *pool, size_t mark,
                                    velo_region_t *region)
{
    if (pool == NULL || region == NULL) {
        return false;
    }
    for (size_t i = mark; i < pool->count; i++) {
        if (pool->items[i] == region) {
            for (size_t j = i + 1; j < pool->count; j++) {
                pool->items[j - 1] = pool->items[j];
            }
            pool->count--;
            return true;
        }
    }
    return false;
}

bool
velo_lang_region_pool_since(const velo_lang_region_pool_t *pool, size_t mark,
                            const void *p)
{
    if (pool == NULL || p == NULL) {
        return false;
    }
    for (size_t i = mark; i < pool->count; i++) {
        if (velo_region_contains(pool->items[i], p)) {
            return true;
        }
    }
    return false;
}
