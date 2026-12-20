/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sync.h
 * @brief Portable mutex and condition-variable abstractions.
 *
 * Wraps the platform-native synchronization primitives (POSIX pthreads on
 * Linux/macOS, CRITICAL_SECTION + CONDITION_VARIABLE on Windows) behind a
 * single unified API. All objects are heap-allocated so callers only ever
 * hold opaque pointers, keeping platform headers out of consuming code.
 *
 * ### Ownership model
 * - @ref velo_mutex_create and @ref velo_cond_create allocate and initialise
 *   the object; the caller owns the pointer.
 * - @ref velo_mutex_destroy and @ref velo_cond_destroy release the underlying
 *   primitive and free the pointer. Do not use the pointer after destroy.
 *
 * @internal This header is included only by scheduler.c and engine.c. Do not
 * expose it through public headers.
 */
#ifndef VELO_SYNC_H
#define VELO_SYNC_H

#include <stdint.h>

#include "platform.h"

/* ========================================================================== */
/* PLATFORM-SPECIFIC STRUCT BODIES                                            */
/* ========================================================================== */

/**
 * @struct velo_mutex
 * @brief Opaque mutual-exclusion lock.
 *
 * On Linux/macOS the body holds a POSIX @c pthread_mutex_t. On Windows it
 * holds a @c CRITICAL_SECTION, which is lighter-weight than a Win32 mutex for
 * intra-process locking.
 */
struct velo_mutex {
#if defined(VELO_PLATFORM_WINDOWS)
    CRITICAL_SECTION handle;
#else
    pthread_mutex_t handle;
#endif
};

typedef struct velo_mutex velo_mutex_t;

/**
 * @struct velo_cond
 * @brief Opaque condition variable for blocking a thread until signalled.
 *
 * Must always be used together with a @ref velo_mutex_t. On Linux/macOS wraps
 * @c pthread_cond_t; on Windows wraps @c CONDITION_VARIABLE.
 */
struct velo_cond {
#if defined(VELO_PLATFORM_WINDOWS)
    CONDITION_VARIABLE handle;
#else
    pthread_cond_t handle;
#endif
};

typedef struct velo_cond velo_cond_t;

/* ========================================================================== */
/* MUTEX API                                                                  */
/* ========================================================================== */

/**
 * @brief Allocates and initialises a new mutex.
 *
 * @return Pointer to the initialised mutex. Aborts on allocation failure.
 */
velo_mutex_t *velo_mutex_create(void);

/**
 * @brief Acquires the mutex, blocking until it is available.
 *
 * @param mutex Mutex to lock. Must have been created with @ref
 * velo_mutex_create and not yet destroyed.
 */
void velo_mutex_lock(velo_mutex_t *mutex);

/**
 * @brief Releases an acquired mutex.
 *
 * @param mutex Mutex to unlock. Must be currently owned by the calling thread.
 */
void velo_mutex_unlock(velo_mutex_t *mutex);

/**
 * @brief Destroys the mutex and frees its memory.
 *
 * The mutex must not be locked when this is called. Passing NULL is safe.
 *
 * @param mutex Mutex to destroy.
 */
void velo_mutex_destroy(velo_mutex_t *mutex);

/* ========================================================================== */
/* CONDITION VARIABLE API                                                     */
/* ========================================================================== */

/**
 * @brief Allocates and initialises a new condition variable.
 *
 * @return Pointer to the initialised condition variable. Aborts on failure.
 */
velo_cond_t *velo_cond_create(void);

/**
 * @brief Destroys the condition variable and frees its memory.
 *
 * No threads may be waiting on @p cond when this is called.
 *
 * @param cond Condition variable to destroy.
 */
void velo_cond_destroy(velo_cond_t *cond);

/**
 * @brief Atomically releases @p mutex and blocks until @p cond is signalled.
 *
 * On return the calling thread re-acquires @p mutex before proceeding. Callers
 * must re-check their predicate in a loop to handle spurious wake-ups.
 *
 * @param cond  Condition variable to wait on.
 * @param mutex Mutex to release while waiting; must be locked by the caller.
 */
void velo_cond_wait(velo_cond_t *cond, velo_mutex_t *mutex);

/**
 * @brief Like @ref velo_cond_wait, but returns after at most @p rel_ns
 * nanoseconds even if @p cond is never signalled.
 *
 * Atomically releases @p mutex and blocks until @p cond is signalled or the
 * relative timeout elapses; re-acquires @p mutex on return. Callers must
 * re-check their predicate (the timeout is a bound, not a result — the engine
 * re-checks the monotonic timer deadline after waking). Bounds the
 * multicore deep-sleep backoff by the next timer deadline.
 *
 * @param cond   Condition variable to wait on.
 * @param mutex  Mutex to release while waiting; must be locked by the caller.
 * @param rel_ns Maximum time to wait, in nanoseconds.
 */
void velo_cond_timedwait(velo_cond_t *cond, velo_mutex_t *mutex,
                         uint64_t rel_ns);

/**
 * @brief Wakes exactly one thread blocked on @p cond.
 *
 * If no threads are currently waiting, the signal is lost. Use
 * @ref velo_cond_broadcast when all waiting threads must be unblocked.
 *
 * @param cond Condition variable to signal.
 */
void velo_cond_signal(velo_cond_t *cond);

/**
 * @brief Wakes all threads currently blocked on @p cond.
 *
 * @param cond Condition variable to broadcast on.
 */
void velo_cond_broadcast(velo_cond_t *cond);

#endif /* VELO_SYNC_H */
