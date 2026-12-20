/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file stack_floor.h
 * @brief How deep the calling thread's C stack may go before a call refuses.
 *
 * Native code recurses on the C stack of the scheduler thread it runs on. A
 * call that may recurse asks @ref velo_stack_floor_reached first and, when it
 * answers true, faults instead of calling: the fault then unwinds by returns,
 * on the margin left below the floor. The floor is per thread, set by
 * @ref velo_stack_floor_init (every scheduler thread runs it as it binds,
 * velo_worker_attach). On a thread that never set it the floor is 0 and
 * nothing is refused.
 */
#ifndef VELO_STACK_FLOOR_H
#define VELO_STACK_FLOOR_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/macros.h" /* VELO_THREAD_LOCAL */

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h> /* _AddressOfReturnAddress */
#endif

/** @brief The margin kept below the floor: the most a refusal and the code
 *         between two guarded calls may use. A stack under four times this
 *         keeps a quarter of itself instead. */
#define VELO_STACK_FLOOR_MARGIN_BYTES ((uintptr_t)256 * 1024)

/** @brief The calling thread's floor: an address its frames may not go below
 *         and still call on. 0 = unknown, nothing is refused. */
extern VELO_THREAD_LOCAL uintptr_t tl_velo_stack_floor;

/**
 * @brief Sets the calling thread's floor from its stack's bounds, which the
 *        OS reports: the low end plus the margin. Once per thread; a later
 *        call keeps the first answer. A platform that cannot say leaves 0.
 */
void velo_stack_floor_init(void);

/**
 * @brief The calling frame's address: the frame, never a local's (an
 *        instrumented build may move locals off the stack).
 */
static inline uintptr_t
velo_stack_frame_address(void)
{
#if defined(_MSC_VER) && !defined(__clang__)
    return (uintptr_t)_AddressOfReturnAddress();
#else
    return (uintptr_t)__builtin_frame_address(0);
#endif
}

/** @brief Is the calling frame below the floor? */
static inline bool
velo_stack_floor_reached(void)
{
    return velo_stack_frame_address() < tl_velo_stack_floor;
}

#endif /* VELO_STACK_FLOOR_H */
