/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The archive that lives under a path with a space (CMakeLists.txt). */

int velo_space_probe(void);

int
velo_space_probe(void)
{
    return 42;
}
