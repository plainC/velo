/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ref.c
 * @brief Thread-safe reference counting implementation for core objects.
 *
 * This module implements a lightweight, atomic reference counting engine using
 * C11 lock-free primitives (<stdatomic.h>). It provides explicit memory
 * barriers to guarantee that modifications to an object's life cycle are safely
 * synchronized across thread boundaries without the overhead of mutexes.
 *
 * @note This implementation relies on atomic_uint_fast32_t to provide the
         optimal atomic integer width native to the target CPU architecture.
 *
 * @attention White-box testing applies to this module; private static helper
 *            functions are exposed directly to the test runners via source
 *            inclusion.
 */

#include "velo/ref.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Increments the object reference count by one.
 *
 * @note Uses relaxed memory ordering. This operation is thread-safe but does
 *       not synchronize memory access across threads by itself.
 *
 * @param[in,out] obj A valid pointer to the target reference structure.
 */
void
velo_ref_inc(velo_ref_t *obj)
{
    if (!obj) {
        return;
    }

    // Safe cross-core increment using atomic hardware operations
    atomic_fetch_add_explicit(&obj->refcount, 1, memory_order_relaxed);
}

/**
 * @brief Decrements the object reference count by one.
 *
 * Uses acquire-release memory ordering to guarantee that all memory
 * modifications made to the object are fully synchronized and visible to the
 * thread performing the final cleanup.
 *
 * @param[in,out] obj A valid pointer to the target reference structure.
 *
 * FREES NOTHING (see ref.h): the return value tells the caller it now owns
 * the memory exclusively, and the caller runs the object's real teardown.
 * The old body freed here — a bare `free()` that could not know about an
 * embedded mailbox ring or task storage, which is exactly why the free moved
 * out to typed release paths (velo_task_release, velo_future_release).
 */
bool
velo_ref_dec(velo_ref_t *obj)
{
    if (obj) {
        // Safe cross-core decrement with memory synchronization visibility
        if (atomic_fetch_sub_explicit(&obj->refcount, 1,
                                      memory_order_acq_rel) == 1) {
            return true;
        }
    }
    return false;
}

uint32_t
velo_ref_count(const velo_ref_t *obj)
{
    if (obj == NULL) {
        return 0;
    }
    /* RELAXED on purpose: the caller is told this is a snapshot, so there is
     * nothing to synchronise with. A stronger ordering would imply a guarantee
     * the contract does not make. */
    /* Narrowed from atomic_uint_fast32_t (64-bit on LP64) to uint32_t: a count
     * that needs more than 2^32 holders is not a count, it is a bug, and the
     * narrower type keeps the accessor's signature honest about what a
     * reference count is. */
    return (uint32_t)atomic_load_explicit(&obj->refcount, memory_order_relaxed);
}
