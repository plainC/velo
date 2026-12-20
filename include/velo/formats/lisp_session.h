/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp_session.h
 * @brief A persistent Lisp session: state that survives across evaluations.
 *
 * A session owns a long-lived heap and an evaluator task whose global
 * environment persists between calls, so `define`s made in one
 * @ref velo_lisp_session_eval are visible to the next — the building block for
 * a stateful REPL. See docs/lisp/README.md, "Shell integration" (phase 3b).
 *
 * @note No garbage collector yet: a session's heap grows monotonically as
 *       values are allocated, and is reclaimed only by
 *       @ref velo_lisp_session_destroy. Long-running sessions are bounded by
 *       memory until the planned collector lands.
 */
#ifndef VELO_LISP_SESSION_H
#define VELO_LISP_SESSION_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/formats/lisp.h"
#include "velo/formats/lisp_repl.h"
#include "velo/task.h"

/** @brief Opaque persistent evaluation session (heap + evaluator + state). */
typedef struct velo_lisp_session velo_lisp_session_t;

/**
 * @brief Allocates and initialises a session with a fresh heap and builtins.
 * @return A new session, or NULL on allocation failure. Caller owns it and must
 *         release it with @ref velo_lisp_session_destroy.
 */
velo_lisp_session_t *velo_lisp_session_create(void);

/** @brief Releases a session and everything its heap owns. NULL-safe. */
void velo_lisp_session_destroy(velo_lisp_session_t *session);

/**
 * @brief Number of live collectable objects in the session's heap.
 *
 * A diagnostic, exposed for tests of the garbage collector: it should stay
 * bounded across many evaluations rather than growing with their count.
 */
size_t velo_lisp_session_object_count(const velo_lisp_session_t *session);

/**
 * @brief Evaluates a source line against the session, printing the result.
 *
 * Equivalent to @ref velo_lisp_eval_to_stream but against the session's
 * persistent heap and environment, so definitions accumulate across calls.
 *
 * @param session   The session to evaluate against.
 * @param src       NUL-terminated source text (zero or more forms).
 * @param out       Stream for the result or diagnostics. Must not be NULL.
 * @param max_steps Upper bound on total reductions before aborting.
 * @return The outcome of the line (see @ref velo_lisp_repl_status_t).
 */
velo_lisp_repl_status_t velo_lisp_session_eval(velo_lisp_session_t *session,
                                               const char *src, FILE *out,
                                               uint32_t max_steps);

/**
 * @brief @ref velo_lisp_session_eval, unless a job drives the session.
 *
 * For a caller on another thread than a job may run on: the claim is the one
 * jobs serialise on, so the evaluation and a job never overlap.
 *
 * @param status    Receives the line's outcome when it ran; may be NULL.
 * @return false when a job holds the session, and nothing ran.
 */
bool velo_lisp_session_try_eval(velo_lisp_session_t *session, const char *src,
                                FILE *out, uint32_t max_steps,
                                velo_lisp_repl_status_t *status);

/* ========================================================================== */
/* SPAWNABLE EVAL JOB (phase 3c)                                              */
/* ========================================================================== */

/**
 * @brief A spawnable, cooperative evaluation of a source line in a session.
 *
 * A job is a small refcounted task that *borrows* a session's heap and
 * environment and drives the session's evaluator one scheduler slice at a time,
 * so a long evaluation yields and shares cores instead of blocking. It owns
 * nothing external (source and result live in embedded buffers), so the generic
 * task-completion path frees it cleanly. The job's result is read with
 * @ref velo_lisp_job_result once it has completed.
 *
 * @warning The job mutates the session's evaluator state, so at most one job
 * per session may be in flight at a time (the session heap is not
 *          concurrency-safe). Serialise jobs that share a session.
 */
typedef struct velo_lisp_job velo_lisp_job_t;

/**
 * @brief Creates a spawnable eval job for @p src against @p session.
 *
 * The returned task is READY to queue with @c velo_scheduler_queue_task. Its
 * creation reference is owned by the caller: after it completes, read its
 * result with @ref velo_lisp_job_result, then release it with @c
 * velo_task_destroy. The session must outlive the job.
 *
 * @param session   Session the job evaluates against (borrowed; must outlive
 *                  it).
 * @param src       NUL-terminated source line (copied; over-long input is
 *                  truncated). NULL is treated as empty.
 * @param max_steps Upper bound on total reductions before the job aborts with a
 *                  diagnostic, guarding against non-terminating programs.
 * @return The job's task header, ready to queue, or NULL on allocation failure.
 */
velo_task_header_t *velo_lisp_job_create(velo_lisp_session_t *session,
                                         const char *src, uint32_t max_steps);

/**
 * @brief The Lisp job task's run_fn — exported so a shell command can name it
 * as its info/help source (the `info_fn` of its row in velo/apps/builtins.h).
 *
 * Info-aware: its @ref VELO_TASK_INFO carries the eval command's long-form
 * `help` (the built-in functions and special forms). Querying it with
 * @ref velo_task_request_info is safe even on a stub header, since the INFO
 * path never dereferences the concrete job instance.
 */
velo_task_status_t velo_lisp_job_run(velo_task_header_t *self);

/**
 * @brief Returns the rendered result (or diagnostic) of a completed job.
 *
 * Valid once the job has reached a terminal state. The returned pointer is
 * owned by the job and stays valid until the job is destroyed.
 *
 * @param job_header A header returned by @ref velo_lisp_job_create.
 * @return NUL-terminated result text (empty if the line held no forms).
 */
const char *velo_lisp_job_result(velo_task_header_t *job_header);

/**
 * @brief Polls a job for completion, returning its result once finished.
 *
 * Cross-core safe: a job may run on a different scheduler than the poller, so
 * this reads an atomic completion flag with acquire ordering that publishes the
 * result text. Intended as the shell's @c poll_result hook for a spawned
 * `eval`.
 *
 * @param job_header A header returned by @ref velo_lisp_job_create.
 * @return The rendered result (possibly empty) once the job has completed, or
 *         NULL while it is still running.
 */
const char *velo_lisp_job_poll_result(velo_task_header_t *job_header);

/**
 * @brief Requests cooperative cancellation of a running job.
 *
 * Sets an atomic flag the job polls each scheduler slice; the job then
 * finalizes with an "interrupted" result and completes normally (so the owner
 * still reaps it via @ref velo_lisp_job_poll_result and @c velo_task_destroy).
 * Safe to call from another task/core. No-op-safe to call on an
 * already-finished job.
 *
 * @param job_header A header returned by @ref velo_lisp_job_create.
 */
void velo_lisp_job_request_cancel(velo_task_header_t *job_header);

/* ========================================================================== */
/* STREAMING EVAL TASK (phase 6c)                                             */
/* ========================================================================== */

/**
 * @brief Task type discriminator for a streaming eval task.
 */
#define VELO_TASK_TYPE_LISP_STREAM 0x53 /* 'S' */

/**
 * @brief @c message_type of an envelope carrying Lisp source bytes.
 *
 * The envelope payload is the raw source chunk (need not be a whole form — it
 * may split a form anywhere). Any envelope that is not @ref VELO_LISP_MSG_EOF
 * is treated as source.
 */
#define VELO_LISP_MSG_SOURCE 0x4C01 /* 'L', 1 */

/**
 * @brief @c message_type of the end-of-input marker (no more source will come).
 *
 * On receipt the reader is finished: a trailing atom is terminated, a partial
 * list/string becomes a syntax error, and the task completes once the buffered
 * forms are drained. The payload is ignored.
 */
#define VELO_LISP_MSG_EOF 0x4C02 /* 'L', 2 */

/**
 * @brief A cooperative task that evaluates Lisp source streamed to its mailbox.
 *
 * The canonical Velo mailbox-consumer (cf. @c ptrie_writer): it drains its
 * mailbox through the public API, copies each envelope's bytes into a streaming
 * @ref lisp_reader_t (so a form may span any number of envelopes with no
 * lifetime coupling to envelope memory), evaluates forms against a borrowed
 * session as they complete, and parks with @c BLOCK_RECEIVE when it needs more
 * input. Source arrives as @ref VELO_LISP_MSG_SOURCE envelopes; a
 * @ref VELO_LISP_MSG_EOF envelope ends the stream.
 *
 * @note Like the borrowed-session model elsewhere, only one stream (or job) per
 * session may be in flight at a time — the session evaluator and heap are
 * single-owner.
 *
 * ### Ownership
 * @ref velo_lisp_stream_create returns a heap-allocated task that is driven by
 * calling its @c run_fn (obtain the header with @ref velo_lisp_stream_header).
 * The caller owns it and frees it with @ref velo_lisp_stream_destroy once the
 * run loop has reported completion (@c VELO_TASK_STATUS_SUCCESS).
 *
 * @warning Drive it directly — do **not** hand it to @c
 * velo_scheduler_queue_task. It is a plain @c malloc allocation (not
 * refcounted) and completes with @c VELO_TASK_STATUS_SUCCESS, so the
 * scheduler's completion path would call @c velo_task_destroy on it and then
 * the owner's
 * @ref velo_lisp_stream_destroy would double-free. (This is the deliberate
 * difference from the spawnable job, which is LIGHT tier with no storage, so
 * its SUCCESS-arm destroy is harmless beside the owner's — making the job
 * queue-safe.) A queue-safe
 * streaming variant is a later addition.
 */
typedef struct velo_lisp_stream velo_lisp_stream_t;

/**
 * @brief Creates a streaming eval task bound to @p session (borrowed).
 * @return A new stream, or NULL on allocation failure. The session must outlive
 *         it. Release with @ref velo_lisp_stream_destroy.
 */
velo_lisp_stream_t *velo_lisp_stream_create(velo_lisp_session_t *session);

/** @brief Releases a stream, its reader and mailbox. NULL-safe. */
void velo_lisp_stream_destroy(velo_lisp_stream_t *stream);

/**
 * @brief Returns the task header — drive its @c run_fn and deliver source to
 * its mailbox (e.g. via @c velo_task_send with the message types above).
 */
velo_task_header_t *velo_lisp_stream_header(velo_lisp_stream_t *stream);

/**
 * @brief Returns the value of the most recently completed form.
 *
 * Valid after at least one form has been evaluated; @ref LISP_NIL otherwise.
 */
lisp_value_t velo_lisp_stream_result(const velo_lisp_stream_t *stream);

/** @brief True if evaluation or parsing ended in an error. */
bool velo_lisp_stream_failed(const velo_lisp_stream_t *stream);

#endif /* VELO_LISP_SESSION_H */
