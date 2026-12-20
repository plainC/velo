/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "lib.h"

int local_only(int value);

int
use_local(int value)
{
    return local_only(value);
}

/* A file of its own, so a static elsewhere can be told from this name. */
const step_fn g_extern_ref = local_only;
