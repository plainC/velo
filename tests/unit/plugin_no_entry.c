/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file plugin_no_entry.c
 * @brief Test fixture: a valid loadable shared object that deliberately does
 *        NOT export velo_module_entry, so the loader's "no entry point → skip"
 *        path can be exercised. References no velo_* symbols, so it links and
 *        dlopens standalone.
 */

int
plugin_no_entry_marker(void)
{
    return 0;
}
