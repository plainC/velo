/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file internal.h
 * @brief Private synchronization primitives and macros for the Velo engine
 * core.
 *
 * @attention INTERNAL ONLY. This header contains private architecture
 * implementation details. It must **only** be included inside core
 * implementation files (e.g., `scheduler.c`, `engine.c`). Do **NOT** include
 * this file inside public header files or user-facing application layers.
 *
 * This module consolidates underlying lock-free spinning constructs and atomic
 * memory ordering barriers to prevent duplication across internal source files.
 */

#ifndef VELO_INTERNAL_H
#define VELO_INTERNAL_H

#include <stdatomic.h>

#include "velo/core/thread.h" /* velo_spin_lock_wait */
#include "velo/task.h"

/**
 * @brief Low-latency atomic spinlock acquisition primitive.
 *
 * Utilizes an acquire memory barrier (`memory_order_acquire`) to ensure that
 * subsequent memory operations (like pointer swapping) cannot be reordered
 * before this lock lock-step. An uncontended take is one test-and-set; a held
 * lock is waited for by velo_spin_lock_wait (pause, then yield, then sleep).
 *
 * @param flag A pointer to the `atomic_flag` structure acting as the
 * gatekeeper.
 */
#define VELO_LOCK(flag)                                                        \
    do {                                                                       \
        if (atomic_flag_test_and_set_explicit((flag), memory_order_acquire)) { \
            velo_spin_lock_wait((flag));                                       \
        }                                                                      \
    } while (0)

/**
 * @brief Low-latency atomic spinlock release primitive.
 *
 * Utilizes a release memory barrier (`memory_order_release`) to ensure that
 * prior memory mutations are completely flushed and visible to other CPU cores
 * before the lock drops.
 *
 * @param flag A pointer to the `atomic_flag` structure acting as the
 * gatekeeper.
 */
#define VELO_UNLOCK(flag) atomic_flag_clear_explicit(flag, memory_order_release)

/**
 * @brief Safely initializes a task structure directly onto the CPU stack frame.
 *
 * This helper enforces an initial reference count of 2. This prevents the
 * core scheduling engine from ever dropping the counter down to 0 upon task
 * completion, ensuring the scheduler bypasses heap deallocation wrappers (free)
 * on local thread stacks.
 *
 * @warning Tasks initialized with this macro MUST complete execution before
 *          the enclosing C scope/function returns. Exiting the scope early
 *          will invalidate the memory line and cause an instant crash.
 *
 * @param task_ptr   A pointer to your concrete task structure instance.
 * @param task_type  An 8-bit identifier integer denoting the subclass type.
 * @param target_fn  The polymorphic execution callback function pointer.
 */
#define VELO_INIT_STACK_TASK(task_ptr, task_type, target_fn)                   \
    do {                                                                       \
        (task_ptr)->header.refc.refcount = 2;                                  \
        (task_ptr)->header.type = (task_type);                                 \
        (task_ptr)->header.sched_state = VELO_TASK_STATUS_INIT;                \
        (task_ptr)->header.run_fn = (target_fn);                               \
        (task_ptr)->header.next = NULL;                                        \
        (task_ptr)->header.prev = NULL;                                        \
        (task_ptr)->header.storage = NULL;                                     \
    } while (0)

/**
 * @brief Count the calling engine in among those parked on (or about to wait
 *        on) a cluster's work cond, then fence: call it BEFORE the predicates
 *        of the wait.
 *
 * The count spans every cluster, and an enqueue broadcasts the cond only
 * while it is not 0: the enqueue publishes the task, fences, then reads the
 * count (scheduler.c), so a waiter either sees the task in its predicates or
 * is counted and woken (a Dekker pair). A stale count costs one spurious
 * broadcast, never a lost wake.
 */
void velo_scheduler_cond_sleep_begin(void);

/** Count the calling engine out, after its wait (under the sync mutex). */
void velo_scheduler_cond_sleep_end(void);

#endif /* VELO_INTERNAL_H */
