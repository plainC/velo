/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file oslang.h
 * @brief The `os` module's C side (docs/os-api-design.md 7.1): sessions as
 *        ids a velo `os.Session` holds, and the current session's cwd.
 *
 * A velo program names a session (velo/session.h) by an id into one process
 * registry (DEC-OS-44 (a)): the registry's slot holds the value's reference,
 * which @ref velo_oslang_session_close drops; a binding (a task's table)
 * holds a reference of its own. Id 0 is the default session and never
 * closes. A closed id names nothing: its slot's next id carries another
 * generation. Both backends call these: the VM through the `os` rows
 * (native_os.c), emitted C directly. Any thread.
 */
#ifndef VELO_LANG_OSLANG_H
#define VELO_LANG_OSLANG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: a result string's arena */

struct velo_cgstr;
struct velo_nursery;
struct velo_session;

/** What @ref velo_oslang_domain_bind did. */
typedef enum velo_oslang_bind {
    VELO_OSLANG_BIND_OK,     /**< bound for the scope's length */
    VELO_OSLANG_BIND_CLOSED, /**< the id names no session: nothing bound */
    VELO_OSLANG_BIND_OOM     /**< out of memory, or an unusable scope (its
                                  owner unregistered): nothing bound */
} velo_oslang_bind_t;

/** Registers @p session, taking over the caller's reference: its new id, or
 *  a negated VELO_ERROR_OUT_OF_MEMORY (the reference then dropped). */
int64_t velo_oslang_session_register(struct velo_session *session);

/** A reference on the session @p id names, taken under the registry's lock
 *  (release it with velo_session_release): the default for 0, NULL for an
 *  id that names none (closed, or never made). */
struct velo_session *velo_oslang_session_take(int64_t id);

/** `with Domain(session=s)`: binds the session @p id names to @p nursery's
 *  owner until the scope closes (velo_nursery_set_session), right after the
 *  open. A closed id binds NOTHING, so the body never runs under the default
 *  session by mistake; the caller faults. Both backends call this one copy. */
velo_oslang_bind_t velo_oslang_domain_bind(struct velo_nursery *nursery,
                                           int64_t id);

/** A new session on the current one's cwd, moved to @p cwd (@p len bytes;
 *  empty: the current cwd), resolved against it.
 *  @return its id (> 0), or minus the IoError code. */
int64_t velo_oslang_session_new_bytes(const char *cwd, size_t len);

/** `os._session_new`: see @ref velo_oslang_session_new_bytes. */
int64_t velo_oslang_session_new(struct velo_cgstr *cwd);

/** The current session's id: 0 for the default, else a NEW id holding a
 *  reference of its own, which the caller closes as a new session's.
 *  Minus VELO_ERROR_OUT_OF_MEMORY when a slot cannot be made. */
int64_t velo_oslang_session_current(void);

/** Drops the value reference @p id holds; a no-op for 0 and a dead id. */
void velo_oslang_session_close(int64_t id);

/** Moves the current session's cwd to @p p (@p len bytes).
 *  @return 0, or the IoError code. */
int64_t velo_oslang_chdir_bytes(const char *p, size_t len);

/** `os._chdir`: see @ref velo_oslang_chdir_bytes. */
int64_t velo_oslang_chdir(struct velo_cgstr *p);

/** The current session's cwd, malloc'd; NULL on OOM. */
char *velo_oslang_getcwd_text(void);

/** `os._getcwd`: the current session's cwd, "" on OOM. */
struct velo_cgstr *velo_oslang_getcwd(velo_arena_t *velo__arena);

/* The environment table (velo/session.h). @p id names the session: -1 the
 * current one, else a registry id; an id that names none reads as an empty
 * table and refuses a change (VELO_ERROR_INVALID_ARGUMENT). */

/** @p name's value, malloc'd with its length in *out_len: "" when unset,
 *  else `=` and the value, so an empty value differs from none. NULL on
 *  OOM. A name holding a NUL is unset. */
char *velo_oslang_env_get_text(int64_t id, const char *name, size_t len,
                               size_t *out_len);

/** The table as `NAME=value` entries in name order, each ending in a NUL,
 *  malloc'd with its length in *out_len; NULL on OOM. */
char *velo_oslang_env_list_text(int64_t id, size_t *out_len);

/** Sets @p name to @p value.
 *  @return 0, VELO_ERROR_INVALID_ARGUMENT for a name that is empty or holds
 *          `=` or a NUL, or a value holding a NUL; VELO_ERROR_OUT_OF_MEMORY. */
int64_t velo_oslang_env_set_bytes(int64_t id, const char *name, size_t name_len,
                                  const char *value, size_t value_len);

/** Removes @p name; unsetting what is unset does nothing.
 *  @return As @ref velo_oslang_env_set_bytes. */
int64_t velo_oslang_env_unset_bytes(int64_t id, const char *name, size_t len);

/** Empties the table. @return 0, VELO_ERROR_INVALID_ARGUMENT or
 *  VELO_ERROR_OUT_OF_MEMORY. */
int64_t velo_oslang_env_clear(int64_t id);

/** `os.fd_limit`: see @ref velo_os_fd_limit. */
int64_t velo_oslang_fd_limit(void);

/** `os._env_get`: see @ref velo_oslang_env_get_text, minted in @p velo__arena
 *  ("" on OOM). */
struct velo_cgstr *velo_oslang_env_get(velo_arena_t *velo__arena, int64_t id,
                                       struct velo_cgstr *name);

/** `os._env_list`: see @ref velo_oslang_env_list_text. */
struct velo_cgstr *velo_oslang_env_list(velo_arena_t *velo__arena, int64_t id);

/** `os._env_set`: see @ref velo_oslang_env_set_bytes. */
int64_t velo_oslang_env_set(int64_t id, struct velo_cgstr *name,
                            struct velo_cgstr *value);

/** `os._env_unset`: see @ref velo_oslang_env_unset_bytes. */
int64_t velo_oslang_env_unset(int64_t id, struct velo_cgstr *name);

#endif /* VELO_LANG_OSLANG_H */
