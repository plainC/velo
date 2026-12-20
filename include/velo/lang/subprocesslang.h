/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file subprocesslang.h
 * @brief The `subprocess` stdlib module's string natives at velo's boundary
 *        types.
 *
 * velo/subprocess.h takes NUL-terminated strings; a velo `str` is a span, so
 * each is copied to a C string first. The module refuses a string holding a
 * NUL before it gets here. The `_bytes` form is what the
 * VM's registry row calls; the `velo_cgstr` form is what the emitted C calls,
 * so both backends run one C core. The module's other rows call
 * velo/subprocess.h directly.
 */
#ifndef VELO_LANG_SUBPROCESSLANG_H
#define VELO_LANG_SUBPROCESSLANG_H

#include <stddef.h>
#include <stdint.h>

struct velo_cgstr;

/** @brief Appends argument @p arg (@p len bytes) to spawn @p id.
 *  @return 0, or a positive errno (ENOMEM when the copy fails). */
int64_t velo_subprocesslang_arg_bytes(int64_t id, const char *arg, size_t len);

/** @brief `subprocess._arg`: see @ref velo_subprocesslang_arg_bytes. */
int64_t velo_subprocesslang_arg(int64_t id, struct velo_cgstr *arg);

/** @brief velo_subprocess_cwd over a span.
 *  @return An IoError code (VELO_ERROR_OUT_OF_MEMORY when the copy fails). */
int64_t velo_subprocesslang_cwd_bytes(int64_t id, const char *path, size_t len);

/** @brief `subprocess._cwd`: see @ref velo_subprocesslang_cwd_bytes. */
int64_t velo_subprocesslang_cwd(int64_t id, struct velo_cgstr *path);

/** @brief velo_subprocess_setenv over two spans.
 *  @return 0, or a positive errno (ENOMEM when a copy fails). */
int64_t velo_subprocesslang_setenv_bytes(int64_t id, const char *name,
                                         size_t name_len, const char *value,
                                         size_t value_len);

/** @brief `subprocess._setenv`: see @ref velo_subprocesslang_setenv_bytes. */
int64_t velo_subprocesslang_setenv(int64_t id, struct velo_cgstr *name,
                                   struct velo_cgstr *value);

/** @brief velo_subprocess_unsetenv over a span.
 *  @return 0, or a positive errno (ENOMEM when the copy fails). */
int64_t velo_subprocesslang_unsetenv_bytes(int64_t id, const char *name,
                                           size_t len);

/** @brief `subprocess._unsetenv`: see
 *  @ref velo_subprocesslang_unsetenv_bytes. */
int64_t velo_subprocesslang_unsetenv(int64_t id, struct velo_cgstr *name);

#endif /* VELO_LANG_SUBPROCESSLANG_H */
