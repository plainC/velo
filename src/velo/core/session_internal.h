/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file session_internal.h
 * @brief The seam between session.c (the session and its cwd) and
 *        session_env.c (its environment table). Private to those two.
 */
#ifndef VELO_CORE_SESSION_INTERNAL_H
#define VELO_CORE_SESSION_INTERNAL_H

#include <stdatomic.h>
#include <stdbool.h>

#include "velo/session.h"
#include "velo/world.h" /* velo_world_t */

struct velo_session {
    atomic_uint refs;
    atomic_bool lock; /* held for a load and a count, or a swap */
    bool immortal;
    _Atomic(velo_session_cwd_t *) cwd; /* NULL: the process record */
    _Atomic(velo_session_env_t *) env; /* NULL: the startup table */
    velo_world_t *world; /* set at creation, a reference; NULL: none */
};

/** Takes and drops @p s's spinlock (session.c): one load and one count, or
 *  one swap, never a system call. */
void velo_session_spin_lock(velo_session_t *s);
void velo_session_spin_unlock(velo_session_t *s);

/** A reference on @p s's table for a new session to hold: NULL for the
 *  startup table (session_env.c). */
velo_session_env_t *velo_session_env_share(velo_session_t *s);

/** Drops a table reference; the startup table and NULL ignore it. */
void velo_session_env_release(velo_session_env_t *env);

#endif /* VELO_CORE_SESSION_INTERNAL_H */
