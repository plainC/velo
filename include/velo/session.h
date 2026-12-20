/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file session.h
 * @brief A session: the working directory a part of a program resolves its
 *        relative paths against (docs/os-api-design.md 7.1).
 *
 * The process cwd is one per process and is never changed by velo after
 * startup; a session holds a cwd of its own instead. Every task runs under
 * one: the session bound in its per-task table (velo/task_stdio.h, copied to
 * every child it spawns), or the DEFAULT session when none is bound.
 *
 * THE CWD RECORD. A session's cwd is an immutable, reference-counted record
 * that @ref velo_session_chdir replaces: on POSIX a held directory
 * descriptor and its path text, on Windows the absolute path text, and under
 * an active --file-root a ROOT-RELATIVE view ("" is the root itself), joined
 * into a path before the open beneath the root. The default session starts
 * on the PROCESS record (the process cwd, or the root), which needs no
 * descriptor and is never freed. A record's text is the descriptor's own path
 * on Linux; elsewhere the lexical join of the old text and the argument, so
 * after a `link/..` (or an ancestor's rename, anywhere) the text and the
 * descriptor can name two directories: opens follow the descriptor, getcwd
 * and an AF_UNIX path the text. A record made before a root was set or
 * after it was cleared is read as the process record: setting or clearing
 * the root moves every session back to it.
 *
 * AN OPERATION CAPTURES THE RECORD ONCE. @ref velo_session_path_begin takes
 * a reference on the current record for the length of one operation, so a
 * chdir meanwhile cannot redirect it. An offload job runs on its submitter's
 * record (velo/offload.h), installed on the helper thread with
 * @ref velo_session_cwd_install. @ref velo_session_chdir and
 * @ref velo_session_getcwd with a NULL session act on the thread's session,
 * not on an installed record, so an offload body does not call them.
 *
 * THE ENVIRONMENT. A session holds an environment table too
 * (docs/os-api-design.md 4.4): `NAME=value` entries that getenv, setenv and
 * a child's environment read and write, so libc's `environ` is never written
 * after startup. A new session shares its parent's table until either
 * changes; the default session starts on the startup table. Like the cwd it
 * is an immutable record a change replaces.
 *
 * LIFETIME. A session is reference counted: each binding (a task table, a
 * nursery's saved binding) holds one, and its maker one. The default session
 * is never freed. Any thread.
 */
#ifndef VELO_SESSION_H
#define VELO_SESSION_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/file.h"   /* velo_file_base_t */
#include "velo/macros.h" /* VELO_MUST_CHECK */
#include "velo/types.h"  /* velo_error_code_t */

typedef struct velo_session velo_session_t;
typedef struct velo_session_cwd velo_session_cwd_t;
struct velo_world;

/** The default session, borrowed: a task with no binding runs under it. */
velo_session_t *velo_session_default(void);

/** The running task's session (its binding, or the default), borrowed. */
velo_session_t *velo_session_current(void);

/** A new session on @p from's cwd (NULL: the current session's), in its World
 *  (velo/world.h) if it has one. One reference for the caller; NULL on OOM. */
velo_session_t *velo_session_create(velo_session_t *from);

/** As @ref velo_session_create, the new session in @p world (velo/world.h;
 *  it takes a reference): every task bound to it runs in that World. */
velo_session_t *velo_session_create_world(velo_session_t *from,
                                          struct velo_world *world);

/** @p session's World, borrowed; NULL for none (and for a NULL session). */
struct velo_world *velo_session_world(const velo_session_t *session);

/** Takes one more reference; answers @p session. NULL-safe. */
velo_session_t *velo_session_retain(velo_session_t *session);

/** Drops one reference; the last frees it. NULL-safe; the default session
 *  ignores it. */
void velo_session_release(velo_session_t *session);

/**
 * @brief Moves @p session's cwd (NULL: the current session's) to @p path,
 *        resolved against its cwd.
 *
 * The directory is opened (POSIX) or its full path taken (Windows) and a new
 * record published; operations already holding the old one finish on it.
 * Under an active root the view is the clamped join of the old view and
 * @p path (no `..` climbs above the root), and an absolute @p path is
 * VELO_ERROR_FILE_DENIED, as is a view the root refuses.
 *
 * @return VELO_SUCCESS, or an IoError code: VELO_ERROR_FILE_NOT_FOUND,
 *         VELO_ERROR_FILE_NOT_DIR, VELO_ERROR_FILE_PERMISSION,
 *         VELO_ERROR_FILE_DENIED; VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_session_chdir(velo_session_t *session, const char *path);

/** A flag of @ref velo_session_chdir_flags: under an active root, a `..`
 *  that would climb above the root stops at the root (the shell's `cd`)
 *  instead of refusing the move. */
#define VELO_SESSION_CHDIR_CLAMP 1u

/** @ref velo_session_chdir with @p flags, VELO_SESSION_CHDIR_* bits. */
velo_error_code_t velo_session_chdir_flags(velo_session_t *session,
                                           const char *path, unsigned flags);

/** Makes @p cwd (borrowed: a record from @ref velo_session_cwd_acquire, or
 *  NULL for the process cwd, the root under one) @p session's cwd again
 *  (NULL: the current session's), as it was when taken, even if its
 *  directory has since gone. NULL is a bare `cd`'s move back to the start;
 *  a record puts back a cwd its caller took before moving on. */
void velo_session_cwd_restore(velo_session_t *session, velo_session_cwd_t *cwd);

/** @p session's cwd as text (NULL: the current session's), malloc'd: the
 *  absolute path, or under a root `/` and the view. NULL on OOM. */
char *velo_session_getcwd(velo_session_t *session);

/** A reference on the cwd record an operation started now resolves against:
 *  the thread's installed record, else the current session's. Never NULL. */
velo_session_cwd_t *velo_session_cwd_acquire(void);

/** Drops a reference from @ref velo_session_cwd_acquire. NULL-safe. */
void velo_session_cwd_release(velo_session_cwd_t *cwd);

/** Makes @p cwd (borrowed; NULL for none) what this thread's operations
 *  resolve against, ahead of any session, until it is installed back;
 *  answers the record it replaced. For a thread that runs work on another
 *  task's behalf (an offload helper). */
velo_session_cwd_t *velo_session_cwd_install(velo_session_cwd_t *cwd);

/** @p cwd's absolute path text (malloc'd), the process cwd's for the process
 *  record; NULL under an active root (a root-relative view) or on OOM. */
char *velo_session_cwd_text(const velo_session_cwd_t *cwd);

/**
 * @brief One relative path made ready for a `velo_file_*` entry point.
 *
 * @c path is what the entry point opens: the caller's own, or a joined copy
 * (Windows; a view under a root; @ref VELO_SESSION_PATH_TEXT). On POSIX with
 * no root, @c dirfd is the descriptor it resolves against (`AT_FDCWD` for
 * the process cwd) and @c base the same cwd as a velo_file_base_t, NULL for
 * the process cwd. An absolute path is left as it is.
 */
typedef struct velo_session_path {
    const char *path;
    int dirfd;
    const velo_file_base_t *base;
    velo_file_base_t own_base;
    char *joined;
    velo_session_cwd_t *cwd;
} velo_session_path_t;

/** A flag of @ref velo_session_path_begin: the caller needs the path as
 *  text (an AF_UNIX address), so POSIX joins the cwd's text too. */
#define VELO_SESSION_PATH_TEXT 1u

/**
 * @brief Readies @p path against @p cwd (NULL: a reference taken now with
 *        @ref velo_session_cwd_acquire), for one operation. Pair with
 *        @ref velo_session_path_end on every path, success or not.
 * @return VELO_SUCCESS; VELO_ERROR_INVALID_ARGUMENT for a NULL @p path;
 *         VELO_ERROR_OUT_OF_MEMORY or VELO_ERROR_FILE_OPEN (a join past
 *         VELO_FILE_PATH_MAX).
 */
velo_error_code_t velo_session_path_begin(velo_session_path_t *sp,
                                          velo_session_cwd_t *cwd,
                                          const char *path, unsigned flags);

/** Releases what @ref velo_session_path_begin took. */
void velo_session_path_end(velo_session_path_t *sp);

/** A session's environment table (session_env.c). */
typedef struct velo_session_env velo_session_env_t;

/**
 * @brief (Re)builds the startup table from libc's environment as it is now
 *        (Windows: GetEnvironmentStringsW, as UTF-8) and puts the default
 *        session back on it, as a new process starts.
 *
 * velo_os_set_args calls it where a run starts; without a call the first read
 * builds the table. libc's environment is never written by velo, so the table
 * is what every later read and child sees. PRECONDITION: no scheduler thread
 * runs and no other velo_session_*env call is in flight: the reset is not
 * ordered against a change to the default session.
 */
void velo_session_env_init(void);

/**
 * @brief @p name's value in @p session's table (NULL: the current session's),
 *        malloc'd into *value; NULL there when unset.
 *
 * Names compare as the platform does: case-insensitively on Windows.
 * @return VELO_SUCCESS or VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_session_getenv(velo_session_t *session, const char *name,
                                      char **value);

/** Sets @p name to @p value in @p session's table (NULL: the current one's).
 *  @return VELO_SUCCESS; VELO_ERROR_INVALID_ARGUMENT for a name that is empty
 *          or holds `=`; VELO_ERROR_OUT_OF_MEMORY. */
velo_error_code_t velo_session_setenv(velo_session_t *session, const char *name,
                                      const char *value);

/** Removes @p name from @p session's table (NULL: the current one's); a name
 *  it does not hold is no error.
 *  @return As @ref velo_session_setenv. */
velo_error_code_t velo_session_unsetenv(velo_session_t *session,
                                        const char *name);

/** Empties @p session's table (NULL: the current one's).
 *  @return VELO_SUCCESS or VELO_ERROR_OUT_OF_MEMORY. */
velo_error_code_t velo_session_clearenv(velo_session_t *session);

/** Whether @p session's table (NULL: the current one's) differs from the
 *  process's startup one, so a child needs it sent. */
bool velo_session_env_changed(velo_session_t *session);

/**
 * @brief @p session's table (NULL: the current one's) as `NAME=value` entries
 *        in name order, concatenated NUL-terminated strings, malloc'd.
 * @return VELO_SUCCESS or VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_session_environ(velo_session_t *session, char **blob,
                                       size_t *len);

/** The length of @p s's absolute root marker (`/`; on Windows also `\`,
 *  `C:` and `C:\`), 0 for a relative path. */
size_t velo_path_root_prefix_len(const char *s);

/**
 * @brief The clamped lexical join of @p rel onto @p base into @p out: `.`
 *        and empty segments dropped, `..` pops a segment and never climbs
 *        above @p base's root (or above the start of a relative @p base).
 *
 * An absolute @p base keeps its root marker (`/`; on Windows `\`, `C:` or
 * `C:\` too). An empty result is `.` (relative) or the root.
 *
 * @return false when @p out does not hold the whole join (more than 128
 *         segments, a segment that does not fit the work buffer, or @p outsz
 *         too small): @p out is then a prefix and a caller refuses.
 */
VELO_MUST_CHECK bool velo_path_join_clamped(const char *base, const char *rel,
                                            char *out, size_t outsz);

#endif /* VELO_SESSION_H */
