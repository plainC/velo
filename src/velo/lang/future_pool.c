/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file future_pool.c
 * @brief domain.velo per-run future pool (see future_pool.h).
 */

#include "velo/lang/future_pool.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/future.h"
#include "velo/memstats.h"

/* THE REGION RECLAIM LIVES in
 * velo_future_release's last-reference path (region is core, so nothing
 * blocked it structurally). The pool just releases: what nobody took is
 * reclaimed exactly
 * when the last holder lets go, which is provably no earlier than the reclaim
 * it replaces: that one ran at recycle and at pool teardown, both
 * immediately BEFORE their release. The forget-on-adopt discriminator rides
 * with the reclaim, in future.c. */

velo_future_t *
velo_lang_future_new(velo_lang_future_pool_t *pool)
{
    velo_future_t *future = velo_future_create(); /* one reference */
    if (future == NULL) {
        return NULL;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        velo_future_t **grown = (velo_future_t **)realloc(
            (void *)pool->items, newcap * sizeof(velo_future_t *));
        if (grown == NULL) {
            velo_future_release(future);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = future;
    return future;
}

void
velo_lang_future_recycle(velo_lang_future_pool_t *pool, velo_future_t *future)
{
    if (pool == NULL || future == NULL) {
        return;
    }
    for (size_t i = pool->count; i > 0; i--) {
        if (pool->items[i - 1] == future) {
            pool->items[i - 1] = pool->items[pool->count - 1];
            pool->count--;
            velo_future_release(future);
            return;
        }
    }
}

void
velo_lang_future_pool_rewind(velo_lang_future_pool_t *pool, size_t mark)
{
    if (pool == NULL || mark >= pool->count) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_FUTURE, pool->count, pool->cap);
    /* One stable pass: release a SETTLED cell, slide a PENDING one down to
     * the next kept position. Order among the kept cells is preserved (no
     * caller depends on it, but a stable compaction keeps the pool's layout
     * a pure function of the mint order and the settle states). */
    size_t kept = mark;
    for (size_t i = mark; i < pool->count; i++) {
        velo_future_t *future = pool->items[i];
        if (velo_future_is_ready(future)) {
            velo_future_release(future);
        } else {
            pool->items[kept++] = future;
        }
    }
    pool->count = kept;
}

bool
velo_lang_future_pool_untrack_since(velo_lang_future_pool_t *pool, size_t mark,
                                    velo_future_t *future)
{
    if (pool == NULL || future == NULL) {
        return false;
    }
    for (size_t i = mark; i < pool->count; i++) {
        if (pool->items[i] == future) {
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
velo_lang_future_pool_track(velo_lang_future_pool_t *pool,
                            velo_future_t *future)
{
    if (pool == NULL || future == NULL) {
        return false;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        velo_future_t **grown = (velo_future_t **)realloc(
            (void *)pool->items, newcap * sizeof(velo_future_t *));
        if (grown == NULL) {
            return false;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = future;
    return true;
}

struct velo_region *
velo_lang_future_result_region(const velo_future_t *future)
{
    /* must match the emitted crossing's velo__pl (region_fulfill_close) */
    struct {
        void *value;
        struct velo_region *region;
    } pl = {0};
    if (velo_future_get(future, &pl, sizeof pl) != sizeof pl) {
        return NULL;
    }
    return pl.region;
}

void
velo_lang_future_pool_free(velo_lang_future_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_FUTURE, pool->count, pool->cap);
    for (size_t i = 0; i < pool->count; i++) {
        velo_future_release(pool->items[i]);
    }
    free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}
