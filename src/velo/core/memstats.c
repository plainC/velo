/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file memstats.c
 * @brief The opt-in memory high-water counters (see memstats.h).
 */
#include "velo/memstats.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/text_out.h"

atomic_bool velo_memstats_on_ = false;

static atomic_bool g_registered = false;

/* Largest single arena sampled: used / capacity at that sampling point. */
static atomic_size_t g_arena_used_peak;
static atomic_size_t g_arena_cap_at_peak;
static atomic_size_t g_arena_samples;
/* The process-wide ledger of live chunk bytes and its peak. */
static atomic_int_least64_t g_arena_reserved;
static atomic_int_least64_t g_arena_reserved_peak;

typedef struct {
    atomic_size_t count_peak;
    atomic_size_t cap_peak;
    atomic_size_t samples;
} pool_stat_t;

static pool_stat_t g_pool[VELO_MEMSTATS_KINDS];

static const char *const g_pool_name[VELO_MEMSTATS_KINDS] = {
    "list", "array", "struct",  "string", "dict",
    "set",  "range", "closure", "future",
};

static void
max_size(atomic_size_t *slot, size_t value)
{
    size_t cur = atomic_load_explicit(slot, memory_order_relaxed);
    while (value > cur &&
           !atomic_compare_exchange_weak_explicit(
               slot, &cur, value, memory_order_relaxed, memory_order_relaxed)) {
    }
}

static void velo_memstats_report(void);

void
velo_memstats_init(void)
{
    const char *env = getenv("VELO_MEMSTATS");
    if (env == NULL || env[0] == '\0' || (env[0] == '0' && env[1] == '\0')) {
        return;
    }
    atomic_store_explicit(&velo_memstats_on_, true, memory_order_relaxed);
    if (!atomic_exchange(&g_registered, true)) {
        (void)atexit(velo_memstats_report);
    }
}

void
velo_memstats_arena_sample_(size_t used, size_t capacity)
{
    atomic_fetch_add_explicit(&g_arena_samples, 1, memory_order_relaxed);
    size_t cur = atomic_load_explicit(&g_arena_used_peak, memory_order_relaxed);
    while (used > cur) {
        if (atomic_compare_exchange_weak_explicit(&g_arena_used_peak, &cur,
                                                  used, memory_order_relaxed,
                                                  memory_order_relaxed)) {
            /* The (used, cap) pair can still tear between two samplers; the
             * peak itself cannot go backwards. Read only at exit. */
            atomic_store_explicit(&g_arena_cap_at_peak, capacity,
                                  memory_order_relaxed);
            break;
        }
    }
}

void
velo_memstats_pool_sample_(velo_memstats_kind_t kind, size_t count, size_t cap)
{
    pool_stat_t *st = &g_pool[kind];
    atomic_fetch_add_explicit(&st->samples, 1, memory_order_relaxed);
    max_size(&st->count_peak, count);
    max_size(&st->cap_peak, cap);
}

void
velo_memstats_arena_chunk_(int64_t delta)
{
    int64_t now = atomic_fetch_add_explicit(&g_arena_reserved, delta,
                                            memory_order_relaxed) +
                  delta;
    int64_t peak =
        atomic_load_explicit(&g_arena_reserved_peak, memory_order_relaxed);
    while (now > peak && !atomic_compare_exchange_weak_explicit(
                             &g_arena_reserved_peak, &peak, now,
                             memory_order_relaxed, memory_order_relaxed)) {
    }
}

bool
velo_memstats_dump(FILE *out)
{
    if (!velo_memstats_enabled()) {
        return false;
    }
    velo_text_printf(
        out,
        "velo-memstats: arena reserved_peak=%" PRId64 " used_peak=%zu "
        "cap_at_peak=%zu samples=%zu\n",
        (int64_t)atomic_load(&g_arena_reserved_peak),
        atomic_load(&g_arena_used_peak), atomic_load(&g_arena_cap_at_peak),
        atomic_load(&g_arena_samples));
    for (int k = 0; k < VELO_MEMSTATS_KINDS; k++) {
        velo_text_printf(out,
                         "velo-memstats: pool.%s count_peak=%zu cap_peak=%zu "
                         "samples=%zu\n",
                         g_pool_name[k], atomic_load(&g_pool[k].count_peak),
                         atomic_load(&g_pool[k].cap_peak),
                         atomic_load(&g_pool[k].samples));
    }
    return true;
}

static void
velo_memstats_report(void)
{
    (void)velo_memstats_dump(stderr);
}
