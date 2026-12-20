/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file logginglang.h
 * @brief The `logging` stdlib module's natives at velo's boundary types.
 *
 * The channel itself is velo/utils/log.h's `velo_logging_*`; these take a
 * velo `str` (a span, not NUL-terminated) and mint the C backend's result
 * strings in its arena. The VM's registry rows call the same channel through
 * the bytes forms, so both backends render and write with one C core.
 */
#ifndef VELO_LANG_LOGGINGLANG_H
#define VELO_LANG_LOGGINGLANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: the result string's arena */

struct velo_cgstr;

/** @brief `logging._enabled`: would a record at @p level be written? */
bool velo_logginglang_enabled(int64_t level);

/** @brief `logging._enabled_for`: would the logger @p name write a record
 *  at @p level? */
bool velo_logginglang_enabled_for(int64_t level, struct velo_cgstr *name);

/** @brief `logging._set_level`: the logger @p name's own level (NOTSET
 *  removes it; out of memory leaves it unset). */
void velo_logginglang_set_level(int64_t level, struct velo_cgstr *name);

/** @brief `logging._level`: the logger @p name's own level, NOTSET when it
 *  has none. */
int64_t velo_logginglang_level(struct velo_cgstr *name);

/** @brief `logging._record`: write one record at @p level when enabled. */
void velo_logginglang_record(int64_t level, struct velo_cgstr *name,
                             struct velo_cgstr *msg);

/** @brief `logging._configure` / `_configure_force`: "" when configured
 *  (or ignored, a later unforced call), else why it failed.
 *  @p max_message is the record message bound (0: none). */
struct velo_cgstr *velo_logginglang_configure(
    velo_arena_t *velo__arena, int64_t level, struct velo_cgstr *format,
    struct velo_cgstr *datefmt, struct velo_cgstr *filename,
    struct velo_cgstr *filemode, int64_t max_message);
struct velo_cgstr *velo_logginglang_configure_force(
    velo_arena_t *velo__arena, int64_t level, struct velo_cgstr *format,
    struct velo_cgstr *datefmt, struct velo_cgstr *filename,
    struct velo_cgstr *filemode, int64_t max_message);

/**
 * @brief The bytes core both configure forms (and the VM's rows) share.
 *
 * Copies each span to a NUL-terminated string, configures, and writes the
 * failure reason (or "") to @p why.
 */
void velo_logginglang_configure_bytes(int64_t level, const char *format,
                                      size_t format_len, const char *datefmt,
                                      size_t datefmt_len, const char *filename,
                                      size_t filename_len, const char *filemode,
                                      size_t filemode_len, int64_t max_message,
                                      bool force, char *why, size_t why_cap);

#endif /* VELO_LANG_LOGGINGLANG_H */
