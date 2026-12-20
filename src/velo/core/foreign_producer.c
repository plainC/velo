/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/foreign_producer.h"

#include <assert.h>
#include <stdatomic.h>

/* Atomic and lifecycle-free: the holder is a foreign thread and the readers
 * are engine threads, so no lock is wanted on the engine's idle path. */
static _Atomic uint32_t g_foreign_producer_holds;

void
velo_foreign_producer_hold(void)
{
    atomic_fetch_add_explicit(&g_foreign_producer_holds, 1u,
                              memory_order_seq_cst);
}

void
velo_foreign_producer_release(void)
{
    /* RELEASE pairs with the readers' ACQUIRE: an engine that reads the
     * count this decrement produced also sees every send the producer
     * published before it, so its re-check of the inbound lanes finds it. */
    uint32_t prev = atomic_fetch_sub_explicit(&g_foreign_producer_holds, 1u,
                                              memory_order_release);
    assert(prev > 0 && "foreign producer release without a hold");
    (void)prev;
}

uint32_t
velo_foreign_producer_holds(void)
{
    return atomic_load_explicit(&g_foreign_producer_holds,
                                memory_order_acquire);
}
