/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file nursery_job.h
 * @brief A cancellable structured-concurrency job for the shell.
 *
 * A long-running task that spawns N child tasks under a @ref velo_nursery_t and
 * keeps joining them — the children never finish on their own, so the job runs
 * until it is cancelled. It follows the same shell-job contract as the Lisp
 * eval job (@ref velo/formats/lisp_session.h): an atomic cancel flag is flipped
 * by
 * @ref velo_nursery_job_request_cancel from another thread (e.g. the `kill`
 * command), the job polls it each slice and — on its own scheduler thread,
 * where it is race-free — runs @ref velo_nursery_cancel to terminate and join
 * its children, then publishes a result the owner reads via
 * @ref velo_nursery_job_poll_result. Demonstrates nursery cancellation end to
 * end through the shell.
 */

#ifndef VELO_APPS_NURSERY_JOB_H
#define VELO_APPS_NURSERY_JOB_H

#include "velo/task.h" /* velo_task_header_t */

/** @brief Task discriminator stamped into a nursery job's @c header.type
 *         (shown by `ps`, matched by `kill`). */
#define VELO_TASK_TYPE_NURSERY_JOB 0x4E /* 'N' */

/** @brief Task discriminator for a nursery job's child tasks. */
#define VELO_TASK_TYPE_NURSERY_CHILD 0x6E /* 'n' */

/**
 * @brief Create a nursery job that spawns @p num_children long-running
 * children.
 *
 * The returned task is ready to queue (scheduling state READY). Queue it on a
 * scheduler; it spawns its children on the scheduler it first runs on and joins
 * them, running until @ref velo_nursery_job_request_cancel is called. The owner
 * holds the creation reference and is the sole destroyer (the job completes
 * with SUCCESS; the creation reference outlives it, since parking BLOCKED
 * after publishing completion raced the owner's destroy) — call
 * @ref velo_task_destroy once
 * @ref velo_nursery_job_poll_result reports a result.
 *
 * @param num_children Children to spawn (clamped to a sane internal maximum).
 * @return Newly allocated nursery job task header, or NULL on allocation
 * failure.
 */
velo_task_header_t *velo_nursery_job_create(int num_children);

/**
 * @brief Non-blocking poll for the job's final result.
 *
 * Safe to call from another thread than the one running the job: it
 * acquire-loads the completion flag the job release-stores on its terminal
 * path.
 *
 * @param job_header A task from @ref velo_nursery_job_create.
 * @return The result string once the job has finished, else NULL while running.
 */
const char *velo_nursery_job_poll_result(velo_task_header_t *job_header);

/**
 * @brief Request cooperative cancellation of the job from another thread.
 *
 * Sets an atomic flag; the job observes it on its next slice and cancels/joins
 * its children on its own thread. Thread-safe and idempotent.
 *
 * @param job_header A task from @ref velo_nursery_job_create.
 */
void velo_nursery_job_request_cancel(velo_task_header_t *job_header);

#endif /* VELO_APPS_NURSERY_JOB_H */
