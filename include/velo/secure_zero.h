/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file secure_zero.h
 * @brief Zeroing the compiler may not drop: the wipe of a SENSITIVE span
 *        (velo_arena_alloc_sensitive, a VM Array marked sensitive) and of a
 *        secret's scratch copy.
 *
 * A plain `memset` before a `free` or a cursor move is a dead store the
 * optimiser is entitled to delete; this one is not (docs/sodium-design.md
 * section 4, DEC-SODIUM-5).
 */
#ifndef VELO_SECURE_ZERO_H
#define VELO_SECURE_ZERO_H

#include <stddef.h>

/**
 * @brief Zero @p n bytes at @p p with a write no optimisation removes.
 *        NULL-safe; @p n may be 0.
 */
void velo_secure_zero(void *p, size_t n);

#endif /* VELO_SECURE_ZERO_H */
