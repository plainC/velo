/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file module_stage.h
 * @brief A module's task as a stage of a pipeline: on its own thread, its
 *        streams on descriptors.
 *
 * @ref velo_apps_module_command_run drives a task on the caller's thread and
 * into a `FILE *`. That is no use to a stage, whose print blocks on a full pipe
 * and whose read blocks on an empty one: the caller would stop behind its own
 * pipeline. A stage therefore gets a thread where blocking is allowed, and its
 * descriptors go in the task's slots (velo/task_stdio.h), so a child it spawns
 * and a subprocess it starts inherit them.
 *
 * The task runs as a synchronous command does, without an engine. One that
 * declares it suspends is refused, by the same rule and message: a stage is
 * not a way to park. Such a module runs as a task on the host's engine, with
 * @ref velo_stdio_stream_of_fd and @ref velo_stdio_set around its spawn.
 *
 * Windows: a slot is a CRT descriptor or a pipe end of `velo_ipc_pipe`, which
 * stays non-blocking, so a stage waits in place at its writes and reads.
 */
#ifndef VELO_APPS_MODULE_STAGE_H
#define VELO_APPS_MODULE_STAGE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/** The status of a stage refused or never run: a shell's "cannot execute". */
#define VELO_APPS_STAGE_REFUSED 126

/**
 * The status of a stage a cancel ended: 128 + SIGINT. See
 * @ref velo_apps_stage_cancel_foreground and @ref velo_apps_stage_cancel_job.
 */
#define VELO_APPS_STAGE_CANCELLED 130

typedef struct velo_apps_stage velo_apps_stage_t;
struct velo_session;

/**
 * What @ref velo_apps_stage_start_reply runs: one of a module's task, bytes to
 * write to the stage's stdout, or a C body. A C command's text arrives as
 * those bytes, since its body needs a scheduler thread (shell_host.c) and this
 * thread is no scheduler and no QSBR participant. Such a stage ends with the
 * spec's @c text_status once the text is written whole, else with the
 * broken-pipe status when its reader went, or 1 when its output failed
 * otherwise. A C body that needs no scheduler and may wait (@c body) runs on
 * this thread instead, writing to the stage's stdout as it goes; it watches
 * @ref velo_stdio_cancelled, which a cancel sets, and ends with its own status.
 */
typedef struct velo_apps_stage_spec {
    const char *module; /**< NULL for @p text and @p body. */
    const char *task;   /**< The module's task. */
    const char *text;   /**< What to write; NULL for a module or a body. */
    int text_status;    /**< What a text stage ends with once it wrote it. */
    /** A C body run on the stage's thread, or NULL; @c args is its line. */
    int (*body)(FILE *out, uint32_t num_schedulers, const char *args);
    const char *args;        /**< May be NULL. */
    int stdio[3];            /**< As velo_apps_stage_start. */
    uint32_t num_schedulers; /**< What `ps` and its kin are told. */
    int64_t job;             /**< The shell job it belongs to, 0 for none. */
    /** The session (velo/session.h) a module's task runs under, borrowed
     *  (the stage takes its own reference); NULL for the default. */
    struct velo_session *session;
} velo_apps_stage_spec_t;

/**
 * @brief Starts @p task of module @p module on a thread of its own.
 *
 * @param stdio The stage's stdin, stdout and stderr, or -1 for the process's.
 *              Borrowed: the stage takes a view of each
 *              (@ref velo_ipc_blocking_view), so close your copy, or its reader
 *              will wait for an EOF only you can give.
 * @param diag  Where a refusal or a fault's line goes; must outlive the join.
 * @return The stage, for @ref velo_apps_stage_join; NULL when a view or the
 *         thread could not be made.
 */
velo_apps_stage_t *velo_apps_stage_start(const char *module, const char *task,
                                         const char *args, const int stdio[3],
                                         FILE *diag);

/**
 * @brief Starts a stage that frees itself and reports on a descriptor.
 *
 * For a caller that must not block: nothing joins this stage. When it ends it
 * writes its status to @p reply as one decimal line, a launcher's reply format
 * (velo/launcher.h), and closes it. A refusal or a fault's line goes to the
 * stage's stderr. The strings are copied.
 *
 * @param reply Owned on success; a failure leaves it to the caller.
 * @return false when a view or the thread could not be made.
 */
bool velo_apps_stage_start_reply(const velo_apps_stage_spec_t *spec, int reply);

/** @brief A temporary stream, deleted at its close; NULL when none can be made.
 *  On Windows it lives in the user's temporary directory, not a drive's root.
 */
FILE *velo_apps_stage_tmpfile(void);

/**
 * @brief Asks every running stage of no shell job (a foreground line's) to
 *        end; a job's stages are left to @ref velo_apps_stage_cancel_job, as a
 *        job's programs are out of reach of the terminal's Ctrl-C.
 *
 * A stage's thread takes no TERMINATE. Its next read or write fails instead, as
 * at a gone reader, so the task ends by its usual fault edge and the stage
 * reports @ref VELO_APPS_STAGE_CANCELLED. A wait in the kernel is interrupted,
 * but that wake can land just before the wait begins: call this again until the
 * stages are gone. Any thread. Windows has no such signal: a wait on a pipe
 * end looks at the flag every 50 ms, and a blocking read of a CRT descriptor (a
 * console, a disk file) ends only when it returns. No Windows caller exists,
 * since `--shell` is the only one.
 *
 * @return true while one of them is still up: call again until it is not.
 */
bool velo_apps_stage_cancel_foreground(void);

/**
 * @brief @ref velo_apps_stage_cancel_foreground for the stages of shell job
 *        @p job.
 * @return true while one of them is still up: call again until it is not.
 */
bool velo_apps_stage_cancel_job(int64_t job);

/** @brief The stages started and not yet ended, in this process. */
int velo_apps_stage_live(void);

/**
 * @brief Waits for the stage, closes its descriptors and frees it.
 * @return The task's status (its `main`'s int, 1 for a fault), @ref
 *         VELO_EXIT_BROKEN_PIPE when its reader went away, @ref
 *         VELO_APPS_STAGE_REFUSED when it did not run.
 */
int velo_apps_stage_join(velo_apps_stage_t *stage);

#endif /* VELO_APPS_MODULE_STAGE_H */
