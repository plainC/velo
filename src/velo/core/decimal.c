/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/decimal.h"

#include <stddef.h>

bool
velo_parse_decimal(const char *text, uint32_t *out)
{
    if (text == NULL || text[0] == '\0') {
        return false;
    }
    uint64_t v = 0;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        if (v <= UINT32_MAX) {
            v = v * 10u + (uint64_t)(*p - '0');
        }
    }
    *out = (v > UINT32_MAX) ? UINT32_MAX : (uint32_t)v;
    return true;
}
