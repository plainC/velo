/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file subprocess.h
 * @brief The host side of the `subprocess` stdlib module.
 *
 * `subprocess.velo` builds a spawn through builtin-registry `@native` rows:
 * new, one arg per argument, start. The ids name a process-wide table, because
 * a task may move between schedulers between two calls. After a start the
 * module takes each descriptor out as a Socket and frees the id, so the table
 * holds nothing while a child runs.
 */

#ifndef VELO_SUBPROCESS_H
#define VELO_SUBPROCESS_H

#include <stdint.h>

/**
 * @brief Opens a spawn.
 * @return Its id (opaque: a 31-bit generation and a 32-bit slot, so the id of a
 *         freed spawn stays refused after its slot is reused), or -1 out of
 *         memory.
 */
int64_t velo_subprocess_new(void);

/**
 * @brief Appends an argument; the first names the program.
 * @return 0, or a positive errno (E2BIG over the launcher's limits).
 */
int64_t velo_subprocess_arg(int64_t id, const char *arg);

/**
 * @brief Gives the child an environment entry, `NAME=value`.
 *
 * The first call makes the child's environment exactly the entries given, not
 * this process's: an empty @p entry adds none, so it alone gives an empty one.
 *
 * @return 0, EINVAL for an entry with no name or no `=`, or E2BIG past
 *         VELO_LAUNCHER_MAX_ENV_BYTES or VELO_LAUNCHER_MAX_ARGS entries.
 */
int64_t velo_subprocess_env(int64_t id, const char *entry);

/**
 * @brief Gives the child @p name = @p value on top of the session's
 *        environment (or of an empty one after @ref velo_subprocess_clear_env).
 *
 * The base is the running task's session's environment table
 * (velo/session.h), read at the start. A later call for the same name
 * wins. This and the other changes are
 * ignored when @ref velo_subprocess_env gives the whole environment, in
 * whichever order the calls come.
 *
 * @return 0, EINVAL for an empty @p name or one holding `=`, or E2BIG past
 *         VELO_LAUNCHER_MAX_ENV_BYTES.
 */
int64_t velo_subprocess_setenv(int64_t id, const char *name, const char *value);

/**
 * @brief Leaves @p name out of the child's environment (on Windows ASCII
 *        case-insensitively, as `env` replaces too); a name it does not hold
 *        is no error.
 * @return As @ref velo_subprocess_setenv.
 */
int64_t velo_subprocess_unsetenv(int64_t id, const char *name);

/**
 * @brief Starts the child's environment from empty instead of from this
 *        process's; @ref velo_subprocess_setenv still adds to it.
 * @return 0, or EINVAL for a bad id.
 */
int64_t velo_subprocess_clear_env(int64_t id);

/**
 * @brief Gives the child the working directory @p path, resolved against the
 *        running task's session's cwd (velo/session.h) and opened now.
 *
 * Without it the child starts in the session's cwd at the start. Opening it
 * here is what makes a missing directory this call's failure.
 *
 * @return An IoError code, not an errno: VELO_SUCCESS,
 *         VELO_ERROR_FILE_NOT_FOUND, VELO_ERROR_FILE_NOT_DIR,
 *         VELO_ERROR_FILE_PERMISSION, VELO_ERROR_FILE_DENIED (under
 *         `--file-root`, which refuses every child),
 *         VELO_ERROR_OUT_OF_MEMORY, VELO_ERROR_INVALID_ARGUMENT for a bad id.
 */
int64_t velo_subprocess_cwd(int64_t id, const char *path);

/**
 * @brief Asks the launcher for the child.
 *
 * Refused with EACCES under `--file-root` or `VELO_FILE_ROOT`, whose sandbox a
 * child would otherwise walk out of. A launcher is a process forked before the
 * threads, so nothing starts one here: on POSIX a host that wants commands
 * calls velo_launcher_request and velo_launcher_boot before it has threads, and
 * a host that did not gets ECHILD (@ref velo_subprocess_code says
 * VELO_ERROR_SUBPROCESS_NO_LAUNCHER). A language run does this itself.
 *
 * A stream not captured inherits the running task's slot: a file, a pipe or the
 * process's own stream. A borrowed `FILE *` with no descriptor, such as a
 * memory stream, is EBADF.
 *
 * In a World (velo/world.h) nothing starts: the spawn is refused and
 * journaled.
 *
 * @param capture Bit mask over the VELO_LAUNCHER_SLOT_STD* slots.
 * @return 0, a positive errno, or VELO_ERROR_FILE_SIMULATED in a World.
 */
int64_t velo_subprocess_start(int64_t id, int64_t capture);

/**
 * @brief The `velo_error_code_t` an IoError carries for a start failure.
 * @param err An errno, from this API or the launcher's reply.
 */
int64_t velo_subprocess_code(int64_t err);

/**
 * @brief Takes a started spawn's descriptor; the caller owns it.
 * @return The descriptor, or -1 for an uncaptured or already-taken slot.
 */
int velo_subprocess_take(int64_t id, int64_t slot);

/**
 * @brief Puts a descriptor in a slot of a new spawn, for velo_subprocess_take.
 *
 * What lets a stage that is no process report in a launcher's reply format: the
 * module takes it as a Socket as it takes a child's.
 *
 * @return 0, or EINVAL for a bad id or slot. The id owns @p fd on success.
 */
int64_t velo_subprocess_adopt(int64_t id, int64_t slot, int fd);

/**
 * @brief The descriptor a child would inherit for @p slot of the running task.
 *
 * Flushes what a `FILE *` over it holds first.
 *
 * @param slot A velo_stdio_slot_t.
 * @param out  The descriptor, untouched for the process's own stream.
 * @return 0 or EBADF for a stream with no descriptor.
 */
int velo_subprocess_slot_fd(int slot, int *out);

/**
 * @brief Frees an id, closing every descriptor nobody took. Accepts -1.
 */
void velo_subprocess_free(int64_t id);

#endif /* VELO_SUBPROCESS_H */
