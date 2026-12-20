/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file builtins.h
 * @brief The C half of the shell's commands.
 *
 * The command table is `modules/shell/vsh.velo`'s: every name, alias, usage
 * line and summary, and what kind of body each has; `help` is generated from
 * it. A row whose body is a module's `main` names that module here
 * (@ref velo_apps_builtin_stage_module), and a row whose body is C has its
 * handler here (@ref velo_apps_builtin_find). `vsh.velo` reaches both through
 * @ref velo_apps_shell_stage_start.
 */
#ifndef VELO_APPS_BUILTINS_H
#define VELO_APPS_BUILTINS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/task.h"

/**
 * @struct velo_apps_command_t
 * @brief A command whose body is C.
 *
 * @var velo_apps_command_t::name    The primary name `vsh.velo`'s table gives.
 * @var velo_apps_command_t::run     Writes the command's text to @p out and
 *                                   returns the command's exit status (0 when
 *                                   it succeeded). It runs on a scheduler
 *                                   thread, inside a task, since what it reads
 *                                   may need one; its text is captured and
 *                                   written once it returns. With @c on_stage
 *                                   it runs on a stage's thread instead.
 * @var velo_apps_command_t::info_fn The run_fn of the task that backs the
 *                                   command, or NULL. Only queried for its
 *                                   @ref velo_task_info_t `help`, never run as
 *                                   a task. Must be an info-aware run_fn.
 * @var velo_apps_command_t::on_stage True for a body that waits on something
 *                                   outside the shell (`dbg`): it runs on a
 *                                   stage's thread of its own, where it may
 *                                   block, its text streams to the stage's
 *                                   stdout as it writes it, and it watches
 *                                   @ref velo_stdio_cancelled for the line's
 *                                   Ctrl-C (velo/apps/module_stage.h). This
 *                                   table is the one place that decides it.
 */
typedef struct {
    const char *name;
    int (*run)(FILE *out, uint32_t num_schedulers, const char *args);
    velo_task_status_t (*info_fn)(velo_task_header_t *self);
    bool on_stage;
} velo_apps_command_t;

/** @brief The C command @p name, or NULL. */
const velo_apps_command_t *velo_apps_builtin_find(const char *name);

/**
 * @brief The @p i th command the C side knows, its C rows first and then its
 *        stage modules; NULL past the last. What a test holds `vsh.velo`'s
 *        table against.
 */
const char *velo_apps_builtin_name(size_t i);

/**
 * @brief The module whose `main` is the command @p name, or NULL when there is
 *        none. A stage runs it on a thread of its own.
 */
const char *velo_apps_builtin_stage_module(const char *name);

/**
 * @brief Runs the command @p name, a C row or a stage module, on this thread
 *        into @p out.
 *
 * A module's `main` runs here rather than on a thread of its own, through
 * @ref velo_apps_module_command_report, so a C caller (a test) can read the
 * command's text from a stream. The shell itself starts a stage instead
 * (@ref velo_apps_shell_stage_start).
 *
 * @return false when there is no such command.
 */
bool velo_apps_builtin_run(FILE *out, uint32_t num_schedulers, const char *name,
                           const char *args);

/**
 * @brief Registers every module @ref velo_apps_builtin_stage_module names.
 *
 * Stages start on any scheduler, so they cannot share a dispatcher's
 * register-on-first-use. Safe from any thread; once done, stages only read.
 */
void velo_apps_builtin_register_stages(void);

/**
 * @brief Releases process-wide state owned by the builtin commands.
 *
 * Currently destroys the lazily-created Lisp session backing `eval`. Safe to
 * call when no state was created (no-op), and safe to call more than once. The
 * executable invokes it during shutdown; tests that run `eval` directly should
 * call it to avoid leaking the session.
 */
void velo_apps_shutdown(void);

#endif /* VELO_APPS_BUILTINS_H */
