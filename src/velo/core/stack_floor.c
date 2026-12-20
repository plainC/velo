/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* pthread_getattr_np */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/stack_floor.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform.h"

#if !defined(VELO_PLATFORM_WINDOWS)
#include <pthread.h>
#endif

VELO_THREAD_LOCAL uintptr_t tl_velo_stack_floor;

/* The OS was asked on this thread: a failed query is not repeated (on Linux
 * it reads /proc/self/maps, and a thread attaches per file read). */
static VELO_THREAD_LOCAL bool tl_stack_floor_asked;

/* The calling thread's stack as [*lo, *hi). False when the platform cannot
 * say. */
static bool
stack_bounds(uintptr_t *lo, uintptr_t *hi)
{
#if defined(VELO_PLATFORM_WINDOWS)
    /* The reservation's base is the lowest page the stack may grow into; the
     * thread block names its top. */
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((LPCVOID)velo_stack_frame_address(), &mbi, sizeof(mbi)) ==
        0) {
        return false;
    }
    *lo = (uintptr_t)mbi.AllocationBase;
    *hi = (uintptr_t)((NT_TIB *)NtCurrentTeb())->StackBase;
    return *lo != 0 && *hi > *lo;
#elif defined(__APPLE__)
    pthread_t self = pthread_self();
    *hi = (uintptr_t)pthread_get_stackaddr_np(self);
    size_t size = pthread_get_stacksize_np(self);
    *lo = *hi - size;
    return size != 0 && *hi > size;
#elif defined(__linux__)
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) != 0) {
        return false;
    }
    void *addr = NULL;
    size_t size = 0;
    int rc = pthread_attr_getstack(&attr, &addr, &size);
    (void)pthread_attr_destroy(&attr);
    if (rc != 0 || addr == NULL || size == 0) {
        return false;
    }
    *lo = (uintptr_t)addr;
    *hi = *lo + size;
    return true;
#else
    (void)lo;
    (void)hi;
    return false;
#endif
}

void
velo_stack_floor_init(void)
{
    if (tl_stack_floor_asked) {
        return;
    }
    tl_stack_floor_asked = true;
    uintptr_t lo = 0;
    uintptr_t hi = 0;
    if (!stack_bounds(&lo, &hi)) {
        return;
    }
    uintptr_t margin = (hi - lo) / 4;
    if (margin > VELO_STACK_FLOOR_MARGIN_BYTES) {
        margin = VELO_STACK_FLOOR_MARGIN_BYTES;
    }
    tl_velo_stack_floor = lo + margin;
}
