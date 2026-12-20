/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file version.h
 * @brief Velo version components and the major.minor.patch triplet type.
 *
 * The numeric components live in config.h (the single source of truth); this
 * header only needs @c <stdint.h>, so the future plugin loader can read
 * versions without pulling in the task ABI. The task self-description records
 * that carry these versions (@ref velo_task_info_t and friends) live in
 * types.h, since they reference task types.
 */
#ifndef VELO_VERSION_H
#define VELO_VERSION_H

#include <stdint.h>

#include "velo/config.h" /* VELO_VERSION_MAJOR/MINOR/PATCH (single source) */

/** @brief A major.minor.patch version triplet (each component 0..65535). */
typedef struct {
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
} velo_version_t;

/**
 * @brief Brace-initializer for the Velo version the translation unit is built
 *        against. Auto-fills @ref velo_task_info_t::velo.
 */
#define VELO_VERSION_CURRENT                                                   \
    {VELO_VERSION_MAJOR, VELO_VERSION_MINOR, VELO_VERSION_PATCH}

#endif /* VELO_VERSION_H */
