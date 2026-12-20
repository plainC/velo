/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file offload.h
 * @brief A bounded pool of helper threads that run blocking calls as JOBS a
 *        task parks on (docs/file-api-design.md 7.1).
 *
 * A regular file is always "ready", so the readiness park cannot wait on one.
 * A task hands the blocking call to a helper instead and parks on the job's
 * future with @ref velo_future_await; the helper runs the body and fulfils
 * the future, whose remote wake re-queues the task on its home scheduler. The
 * future-waiter registry is already in the cancel set and the finalizer set,
 * so a job adds no per-task registration.
 *
 * OWNERSHIP. A job holds two references, the submitter's and the helper's.
 * The helper fulfils the future, then drops its own; the submitter reads the
 * context after its wake, then drops its own with @ref velo_offload_release.
 * A release before the job has finished ABANDONS it: the body runs to its
 * end, nobody is woken, and the last release frees the job, its future and
 * its context. So a cancelled task never waits for a helper, and neither side
 * can touch freed memory.
 *
 * A body therefore owns everything it touches for the whole run (its context
 * holds copies of its arguments, a duplicate descriptor, its result buffer);
 * never a pointer into a task's frame, arena or pools.
 *
 * A job counts as an in-flight extern job (velo_extern_job_begin) from its
 * submit until its fulfil, so an engine whose only work is the awaiter's
 * future polls instead of exiting idle.
 *
 * TEARDOWN. A helper fulfils, remote wake included, only under the pool lock.
 * A teardown first unpublishes what the wake reads (the scheduler's registry
 * slot, its termination member), then passes the lock
 * (@ref velo_offload_barrier), so no helper still holds the old pointer. A
 * scheduler's detach also abandons every job whose awaiter is homed on it.
 *
 * The helpers start lazily at the first submit (a process that never submits
 * starts none), at most min(8, max(2, usable CPUs)), or `VELO_FILE_HELPERS`
 * when it holds a whole number from 1 to 64. They are detached, so a hung
 * call holds up neither a cancelled task nor process exit.
 */

#ifndef VELO_OFFLOAD_H
#define VELO_OFFLOAD_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h" /* velo_future_t */

/** A job: opaque, shared by its submitter and its helper. */
typedef struct velo_offload_job velo_offload_job_t;

/** A job's body: runs on a helper with the job's context. A long body may
 *  poll @ref velo_offload_abandoned between steps and stop early. */
typedef void (*velo_offload_body_fn)(velo_offload_job_t *job, void *ctx);

/** Frees a job's context at the job's last release. */
typedef void (*velo_offload_free_fn)(void *ctx);

/**
 * @brief Queue @p body over @p ctx on the pool.
 *
 * On success the job owns @p ctx (freed through @p ctx_free, which may be
 * NULL) and the caller holds one reference. Await
 * @ref velo_offload_future, read @p ctx after the wake, then
 * @ref velo_offload_release.
 *
 * @return The job, or NULL when it could not be queued (no memory, or no
 *         helper could ever be started); @p ctx then still belongs to the
 *         caller, who runs the call in place.
 */
velo_offload_job_t *velo_offload_submit(velo_offload_body_fn body, void *ctx,
                                        velo_offload_free_fn ctx_free);

/** The future the job fulfils when its body has returned: borrowed, alive
 *  while the caller holds its reference. */
velo_future_t *velo_offload_future(const velo_offload_job_t *job);

/** Whether the job's submitter has let go of it, or its awaiter's scheduler
 *  has gone: the body's result will be dropped. */
bool velo_offload_abandoned(const velo_offload_job_t *job);

/**
 * @brief Drop the submitter's reference. NULL-safe.
 *
 * A job whose body has not finished is abandoned: it runs to its end on the
 * helper, which then frees it. A cancelled write or rename may therefore
 * still happen.
 */
void velo_offload_release(velo_offload_job_t *job);

/** Block the calling THREAD until @p job's body has returned: for a caller
 *  that cannot park and must not lose what the job did (a read in place
 *  after a cancelled park). The future is fulfilled by then unless the job
 *  was abandoned. NULL-safe. */
void velo_offload_wait(velo_offload_job_t *job);

/** Abandon every job whose awaiter is homed on scheduler @p scheduler_id:
 *  called by @ref velo_worker_detach before the scheduler can be freed. */
void velo_offload_scheduler_gone(uint32_t scheduler_id);

/** Waits out any helper inside a fulfil: call after unpublishing a pointer
 *  the remote wake reads, before freeing what it pointed to. */
void velo_offload_barrier(void);

/** How many helper threads have been started so far (a test seam: a program
 *  that never submits must read 0). */
uint32_t velo_offload_helpers_started(void);

/** The most helpers the pool will start: the bound described above. */
uint32_t velo_offload_helper_limit(void);

#endif /* VELO_OFFLOAD_H */
