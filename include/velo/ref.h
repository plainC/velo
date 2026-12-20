/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ref.h
 * @brief Atomic reference counting engine for object lifecycle management.
 *
 * This module provides lightweight, lock-free reference counting primitives
 * designed to safely manage shared memory across multi-threaded applications.
 * It utilizes atomic instructions with tailored memory ordering guarantees.
 */

#ifndef VELO_REF_H
#define VELO_REF_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "velo/macros.h" /* VELO_MUST_CHECK */

/**
 * @brief Opaque or embedded structure tracking object ownership.
 *
 * Must be placed as the FIRST member of any struct using polymorphism
 * to guarantee zero-offset pointer casting compatibility.
 */
typedef struct {
    atomic_uint_fast32_t refcount;
} velo_ref_t;

/**
 * @brief Increments the object reference count by one.
 *
 * @note Uses relaxed memory ordering. This operation is thread-safe but does
 *       not synchronize memory access across threads by itself.
 *
 * @param[in,out] obj Pointer to the target reference structure. No-op if NULL.
 */
void velo_ref_inc(velo_ref_t *obj);

/**
 * @brief Decrements the object reference count by one.
 *
 * Uses acquire-release memory ordering to guarantee that all memory
 * modifications made to the object are fully synchronized and visible to the
 * thread performing the final cleanup.
 *
 * FREES NOTHING — the CALLER destroys. The return value says whether this
 * decrement was the LAST reference; on true the caller owns the memory
 * exclusively and must run the object's real teardown (for a task,
 * @ref velo_task_release wraps this pair; for a future,
 * @ref velo_future_release does). This is the documented contract
 * ("safe to be freed or recycled by the caller"); a bare `free()` would
 * release only the header allocation, never an embedded mailbox ring or task
 * storage. The must-check return is the enforcement:
 * a dropped result is a diagnostic on every strict-warnings target, so every
 * dec site is forced to say what happens at zero.
 *
 * @param[in,out] obj Pointer to the target reference structure. NULL is a
 *                    no-op and returns false.
 * @return true when this call released the LAST reference.
 */
VELO_MUST_CHECK bool velo_ref_dec(velo_ref_t *obj);

/**
 * @brief Reads the current reference count.
 *
 * A relaxed load: the value is a SNAPSHOT, so it may already be stale by the
 * time the caller acts on it. That makes it useful for exactly two things —
 * diagnostics, and an ASSERTION about a count the calling thread controls (e.g.
 * "something other than my own reference is holding this object"). Never branch
 * production logic on it; use @ref velo_ref_dec's own release semantics to
 * decide when an object dies.
 *
 * @param[in] obj Pointer to the target reference structure.
 * @return The count, or 0 for a NULL @p obj.
 */
uint32_t velo_ref_count(const velo_ref_t *obj);

#endif // VELO_REF_H
