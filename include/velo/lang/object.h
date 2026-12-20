/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file object.h
 * @brief Common prefix shared by every heap compound runtime value.
 *
 * A domain.velo runtime value (@ref velo_lang_value_t) that is not an inline
 * scalar borrows a pointer to a pool-owned heap object: a list, struct, dict,
 * set, string, range, file, socket, or closure. Each of those carries its
 * minting pool — its ownership / lifetime domain, used for copy-on-write across
 * a task boundary — and, crucially, declares it as its **first** field.
 *
 * This header is that common prefix. Reading @c owner through a
 * @ref velo_lang_obj_header pointer recovers any compound's lifetime domain
 * without a per-kind switch on the runtime tag — the first step toward a
 * tagless value (the tag will name only whether a value is a pointer at all,
 * from its static type, not which pointer). Each compound static-asserts
 * `offsetof(..., owner) == 0` so the prefix stays valid.
 */
#ifndef VELO_LANG_OBJECT_H
#define VELO_LANG_OBJECT_H

/** The shared leading field of every heap compound value: its minting pool. */
typedef struct velo_lang_obj_header {
    const void *owner; /**< Ownership / lifetime domain (the minting pool). */
} velo_lang_obj_header_t;

#endif /* VELO_LANG_OBJECT_H */
