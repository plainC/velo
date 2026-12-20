/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file secure_zero.c
 * @brief velo_secure_zero (velo/secure_zero.h).
 */
#include "velo/secure_zero.h"

#include <stddef.h>
#include <string.h>

/* Read through a volatile object at every call, so the compiler cannot know
 * it is memset and drop the store as dead (libsodium's portable fallback). */
static void *(*const volatile secure_memset)(void *, int, size_t) = memset;

void
velo_secure_zero(void *p, size_t n)
{
    if (p == NULL || n == 0) {
        return;
    }
    secure_memset(p, 0, n);
#if defined(__GNUC__) || defined(__clang__)
    /* The bytes are observed: no later pass may treat the store as dead. */
    __asm__ __volatile__("" : : "r"(p) : "memory");
#endif
}
