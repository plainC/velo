/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file mangle_reserved.c
 * @brief The identifier reservations (see mangle_reserved.h).
 */
#include "velo/lang/mangle_reserved.h"

#include <string.h>

bool
velo_mangle_contains_sep(const char *s, uint32_t len)
{
    if (len < VELO_MANGLE_SEP_LEN) {
        return false;
    }
    for (uint32_t i = 0; i + VELO_MANGLE_SEP_LEN <= len; i++) {
        if (memcmp(s + i, VELO_MANGLE_SEP, VELO_MANGLE_SEP_LEN) == 0) {
            return true;
        }
    }
    return false;
}

bool
velo_mangle_has_runtime_prefix(const char *s, uint32_t len)
{
    return len >= VELO_MANGLE_RUNTIME_PREFIX_LEN &&
           memcmp(s, VELO_MANGLE_RUNTIME_PREFIX,
                  VELO_MANGLE_RUNTIME_PREFIX_LEN) == 0;
}
