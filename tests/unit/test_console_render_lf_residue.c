/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_console_render_lf_residue.c
 * @brief The runtime's messages on a Windows VT console with no auto return, a
 *        row of its own. See test_console_render.c.
 */

#define CONSOLE_RENDER_LF_RESIDUE
#include "test_console_render.c"
