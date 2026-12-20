/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file trap.c
 * @brief The numerical guard's ONE piece of state.
 *
 * Everything else about the guard is `static inline` in velo/lang/trap.h, so
 * that the emitted C's element-store path reads the flag rather than calling
 * through to it. What cannot be a header is the OBJECT: the VM, the runtime and
 * every emitted translation unit have to agree on one flag, and a definition in
 * a header would give each of them its own.
 *
 * DISARMED AT PROCESS START, which is the whole default posture of the feature:
 * a guard that costs a branch is only defensible if a program that never asks
 * for it pays nothing else.
 */

#include "velo/lang/trap.h"

#include <stdatomic.h> /* atomic_bool */
#include <stdbool.h>   /* false */

atomic_bool velo_lang_trap_numeric_on = false;
