/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp_session.c
 * @brief Persistent Lisp session: a long-lived heap + evaluator task.
 *
 * The heap and the task's global environment outlive any single evaluation, so
 * definitions accumulate across calls. The evaluator is driven synchronously
 * via velo_lisp_run_line (phase 3b). See docs/lisp/README.md.
 */

#include "velo/formats/lisp_session.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/lisp.h"
#include "velo/formats/lisp_eval.h"
#include "velo/macros.h"
#include "velo/mailbox.h"
#include "velo/task.h"
#include "velo/task_stdio.h"
#include "velo/types.h"

/* Work stacks are embedded in the session (which is heap-allocated), not on any
 * caller's stack; the depth is the evaluator's shared default. */
struct velo_lisp_session {
    lisp_heap_t heap;      /**< Persistent heap backing all session values. */
    velo_lisp_task_t task; /**< Reused evaluator; its env persists. */
    lisp_frame_t ctrl[VELO_LISP_DEFAULT_STACK_DEPTH];
    lisp_value_t val[VELO_LISP_DEFAULT_STACK_DEPTH];
    /**
     * One eval job drives the shared evaluator at a time. With the shell now
     * keeping jobs concurrent (backlog #14), a second eval would interleave on
     * this single evaluator and corrupt it, so a job CASes this true before
     * running and any other eval job yields and retries until it frees (so
     * back-to-back evals serialize). Atomic because jobs may run on different
     * cores (work-stealing).
     */
    atomic_bool job_active;
};

velo_lisp_session_t *
velo_lisp_session_create(void)
{
    velo_lisp_session_t *session = malloc(sizeof(*session));
    if (session == NULL) {
        return NULL;
    }
    lisp_heap_init(&session->heap);
    velo_lisp_task_init(&session->task, &session->heap, session->ctrl,
                        VELO_LISP_DEFAULT_STACK_DEPTH, session->val,
                        VELO_LISP_DEFAULT_STACK_DEPTH);
    /* A session outlives the task that made it, and a slot it inherited would
     * hold that task's pipe open past its end. It writes only to `out`. */
    velo_task_stdio_release(&session->task.header);
    atomic_init(&session->job_active, false);
    return session;
}

void
velo_lisp_session_destroy(velo_lisp_session_t *session)
{
    if (session == NULL) {
        return;
    }
    lisp_heap_destroy(&session->heap);
    free(session);
}

velo_lisp_repl_status_t
velo_lisp_session_eval(velo_lisp_session_t *session, const char *src, FILE *out,
                       uint32_t max_steps)
{
    return velo_lisp_run_line(&session->task, src, out, max_steps);
}

bool
velo_lisp_session_try_eval(velo_lisp_session_t *session, const char *src,
                           FILE *out, uint32_t max_steps,
                           velo_lisp_repl_status_t *status)
{
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(
            &session->job_active, &expected, true, memory_order_acquire,
            memory_order_relaxed)) {
        return false;
    }
    velo_lisp_repl_status_t st =
        velo_lisp_session_eval(session, src, out, max_steps);
    if (status != NULL) {
        *status = st;
    }
    atomic_store_explicit(&session->job_active, false, memory_order_release);
    return true;
}

size_t
velo_lisp_session_object_count(const velo_lisp_session_t *session)
{
    return session != NULL ? lisp_heap_object_count(&session->heap) : 0;
}

/* ========================================================================== */
/* SPAWNABLE EVAL JOB */
/* ========================================================================== */

#define VELO_LISP_JOB_SOURCE_CAP 4096
#define VELO_LISP_JOB_RESULT_CAP 1024

struct velo_lisp_job {
    velo_task_header_t header;    /**< MUST be first; scheduled + refcounted. */
    velo_lisp_session_t *session; /**< Borrowed; supplies heap + environment. */
    const char *cursor;           /**< Read position within @c source. */
    bool session_acquired; /**< Won exclusive use of the session evaluator. */
    bool mid_form;         /**< A form is currently being evaluated. */
    bool produced;         /**< At least one form has completed. */
    uint32_t max_steps;    /**< Reduction ceiling (for the diagnostic). */
    uint64_t slices_left;  /**< Cooperative-slice ceiling (runaway guard).*/
    lisp_value_t last_result; /**< Value of the most recently finished form.*/
    /**
     * Set (release) on every terminal path; read (acquire) by a poller on
     * another core. This is the cross-core completion signal: the
     * release/acquire pair publishes @c result_text written just before it.
     */
    atomic_bool completed;
    /**
     * Cooperative cancellation: set (relaxed) by velo_lisp_job_request_cancel
     * from another task/core; polled by the job each slice. An atomic flag is
     * used rather than sched_state because the job overwrites sched_state with
     * YIELD every slice, which would clobber an externally-set TERMINATING.
     */
    atomic_bool cancel_requested;
    char source[VELO_LISP_JOB_SOURCE_CAP];      /**< Owned copy of the input. */
    char result_text[VELO_LISP_JOB_RESULT_CAP]; /**< Rendered
                                                   result/diagnostic.*/
};

/*
 * Publish the result and COMPLETE (return SUCCESS), leaving the job's
 * memory to its owner's creation reference.
 *
 * It must not park BLOCKED: the owner may destroy the moment the completed
 * store lands, so the window between the publish and the park's scheduler
 * callback could strip the creation reference and fire the parked-task
 * keeper assert (scheduler.c, refc >= 2 — nothing sanctions this park: no
 * registration, no JOIN PIN, no unwind ref), and the post-publish park write
 * would race the owner's destroy.
 *
 * Why SUCCESS is safe in EITHER destruction order — and the part a future
 * job type must re-earn: the scheduler's SUCCESS arm runs
 * velo_task_notify_owner (ownerless here: unregister + return) and then
 * velo_task_destroy, whose gut is idempotent only SEQUENTIALLY (storage
 * release is read-then-NULL, not atomic). What makes the overlap harmless
 * for THIS job is that it is LIGHT tier (velo_task_mailbox_of -> NULL),
 * declares NO storage in its VELO_TASK_INFO, and its result lives in the
 * embedded result_text buffer the gut never touches — so every concurrent
 * gut step is a no-op read, and refc goes 2 -> 1 -> 0 with the free on
 * whoever drops last. A job type that adds .storage does NOT inherit this
 * safety. The release store pairs with the poller's acquire load to
 * publish result_text.
 *
 * CLASS CLOSED, census 2026-08-18: after this fix and njob_finish's twin,
 * a tree-wide sweep found NO remaining publish-then-park site, and the
 * bare-park macro itself (VELO_TASK_BLOCK) was then REMOVED from task.h —
 * the class is unwritable now, not just extinct. No
 * VELO_TASK_BLOCK_RECEIVE follows a completion publish. A future job type
 * that publishes completion must return SUCCESS, not park.
 */
#define JOB_DONE(job_ptr)                                                      \
    do {                                                                       \
        /* Only the holder touches the session: GC its garbage (the env is     \
         * the sole live root now, keeping the session bounded across evals)   \
         * and release it for the next eval job. A job that ended before       \
         * acquiring (e.g. cancelled while waiting) must not release a lock    \
         * it never held. */                                                   \
        if ((job_ptr)->session_acquired) {                                     \
            lisp_gc_maybe_collect(&(job_ptr)->session->heap,                   \
                                  &(job_ptr)->session->task.global_env, 1);    \
            atomic_store_explicit(&(job_ptr)->session->job_active, false,      \
                                  memory_order_release);                       \
        }                                                                      \
        atomic_store_explicit(&(job_ptr)->completed, true,                     \
                              memory_order_release);                           \
        /* SUCCESS, never a park — full rationale in the block above. */       \
        return VELO_TASK_STATUS_SUCCESS;                                       \
    } while (0)

/* Renders the final result (or empty text for a formless line) into the job. */
static void
job_finalize_result(velo_lisp_job_t *job)
{
    if (job->produced) {
        lisp_format(job->result_text, sizeof(job->result_text),
                    job->last_result);
    } else {
        job->result_text[0] = '\0';
    }
}

/*
 * Cooperative job coroutine: read the next form, drive the session's evaluator
 * one slice (it yields on its own budget), record the result, repeat. Borrows
 * the session's heap/env; mutates only its own embedded state plus the
 * session's evaluator (hence one job per session at a time).
 */
velo_task_status_t
velo_lisp_job_run(velo_task_header_t *self)
{
    velo_lisp_job_t *job = VELO_CONTAINER_OF(self, velo_lisp_job_t, header);
    velo_lisp_task_t *task = NULL;

    /* Keep the builtin/special-form lists in sync with lisp_eval.c: the
     * register_builtin block (~line 734) and step_combination's special-form
     * dispatch (~line 416). */
    VELO_TASK_INFO(
        0, 1, 0, "lisp-job", "Lisp session eval job",
        .help =
            "Built-in functions: cons car cdr list + - * < = eq null not\n"
            "Special forms:      quote if define set! cond let lambda begin");
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    /* Deref the session only after the dispatch: an info-query runs this run_fn
     * with a light query header (see velo_task_request_info). */
    task = &job->session->task;
    for (;;) {
        if (atomic_load_explicit(&job->cancel_requested,
                                 memory_order_relaxed)) {
            snprintf(job->result_text, sizeof(job->result_text),
                     "eval: interrupted");
            JOB_DONE(job);
        }
        /* Serialize on the shared session evaluator: only one eval job drives
         * it at a time (a second would interleave and corrupt the single
         * evaluator). If another job holds it, yield and retry next slice
         * rather than running concurrently or failing — back-to-back evals just
         * queue. Released on every terminal path (JOB_DONE / terminate). */
        if (!job->session_acquired) {
            bool expected = false;
            if (!atomic_compare_exchange_strong_explicit(
                    &job->session->job_active, &expected, true,
                    memory_order_acquire, memory_order_relaxed)) {
                VELO_TASK_YIELD(self);
            }
            job->session_acquired = true;
        }
        if (!job->mid_form) {
            lisp_value_t form;
            lisp_status_t rs = lisp_read(&job->session->heap, job->cursor,
                                         &job->cursor, &form);
            if (rs == LISP_END) {
                job_finalize_result(job);
                JOB_DONE(job);
            }
            if (rs != LISP_OK) {
                snprintf(job->result_text, sizeof(job->result_text), "eval: %s",
                         rs == LISP_ERR_OOM ? "out of memory" : "syntax error");
                JOB_DONE(job);
            }
            velo_lisp_task_set_expr(task, form);
            job->mid_form = true;
        }

        velo_task_status_t st = task->header.run_fn(&task->header);
        if (st == VELO_TASK_STATUS_YIELD) {
            /* Charge the reduction ceiling on the evaluator's own budget yields
             * (the per-form fairness yield below does not count: the cap bounds
             * reductions, and a form count is bounded by the source length). */
            if (--job->slices_left == 0) {
                snprintf(job->result_text, sizeof(job->result_text),
                         "eval: evaluation exceeded %u steps", job->max_steps);
                JOB_DONE(job);
            }
            VELO_TASK_YIELD(self);
        }
        if (st == VELO_TASK_STATUS_FAILURE) {
            const char *msg = velo_task_get_error_msg(&task->header);
            snprintf(job->result_text, sizeof(job->result_text),
                     "eval: error: %s",
                     (msg != NULL && *msg != '\0') ? msg : "evaluation failed");
            JOB_DONE(job);
        }

        /* The current form completed successfully. */
        job->last_result = velo_lisp_task_result(task);
        job->produced = true;
        job->mid_form = false;
        VELO_TASK_YIELD(self); /* fairness: one form per slice boundary */
    }

terminate:
    /* Externally terminated (e.g. the shell winding down on `exit`): render the
     * result of any form that already completed so a quick eval's value still
     * reaches the owner, release the session if we held it, publish completion
     * so the owner stops polling, and return SUCCESS — never a park; the
     * full rationale (and the publish-then-park race it closed) is
     * JOB_DONE's doc block. A form still mid-evaluation has no result yet
     * (result_text stays empty / a prior diagnostic). */
    if (!job->mid_form) {
        job_finalize_result(job);
    }
    if (job->session_acquired) {
        atomic_store_explicit(&job->session->job_active, false,
                              memory_order_release);
    }
    atomic_store_explicit(&job->completed, true, memory_order_release);
    return VELO_TASK_STATUS_SUCCESS;
}

velo_task_header_t *
velo_lisp_job_create(velo_lisp_session_t *session, const char *src,
                     uint32_t max_steps)
{
    velo_lisp_job_t *job = malloc(sizeof(*job));
    if (job == NULL) {
        return NULL;
    }
    velo_task_header_init(&job->header, VELO_TASK_TYPE_LISP_JOB,
                          velo_lisp_job_run);
    job->session = session;

    if (src == NULL) {
        src = "";
    }
    size_t len = strlen(src);
    if (len >= sizeof(job->source)) {
        len = sizeof(job->source) - 1;
    }
    memcpy(job->source, src, len);
    job->source[len] = '\0';
    job->cursor = job->source;

    job->session_acquired = false;
    job->mid_form = false;
    job->produced = false;
    job->last_result = LISP_NIL;
    job->result_text[0] = '\0';
    job->max_steps = max_steps;
    atomic_init(&job->completed, false);
    atomic_init(&job->cancel_requested, false);

    uint32_t budget = session->task.step_budget;
    job->slices_left = ((uint64_t)max_steps + budget - 1) / budget;
    if (job->slices_left == 0) {
        job->slices_left = 1;
    }

    job->header.sched_state = VELO_TASK_STATUS_READY;
    return &job->header;
}

const char *
velo_lisp_job_result(velo_task_header_t *job_header)
{
    velo_lisp_job_t *job =
        VELO_CONTAINER_OF(job_header, velo_lisp_job_t, header);
    return job->result_text;
}

const char *
velo_lisp_job_poll_result(velo_task_header_t *job_header)
{
    velo_lisp_job_t *job =
        VELO_CONTAINER_OF(job_header, velo_lisp_job_t, header);
    if (!atomic_load_explicit(&job->completed, memory_order_acquire)) {
        return NULL; /* still running */
    }
    return job->result_text;
}

void
velo_lisp_job_request_cancel(velo_task_header_t *job_header)
{
    velo_lisp_job_t *job =
        VELO_CONTAINER_OF(job_header, velo_lisp_job_t, header);
    atomic_store_explicit(&job->cancel_requested, true, memory_order_relaxed);
}

/* ========================================================================== */
/* STREAMING EVAL TASK (phase 6c)                                             */
/* ========================================================================== */

/* Units of GC work (mark traces or sweep visits) per scheduler slice, so a
 * collection yields rather than pausing the scheduler for the whole heap. */
#define VELO_LISP_GC_STEP_BUDGET 2048

struct velo_lisp_stream {
    velo_messaging_task_header_t header; /**< MUST be first; carries the
                                            mailbox. */
    velo_lisp_session_t *session;        /**< Borrowed: heap + evaluator. */
    lisp_reader_t *reader;    /**< Owned: incremental source reader. */
    bool evaluating;          /**< A form is currently mid-evaluation. */
    bool collecting;          /**< An incremental GC is in progress. */
    bool failed;              /**< Parsing or evaluation raised an error. */
    bool done;                /**< The stream reached a terminal state. */
    lisp_value_t last_result; /**< Value of the most recent finished form. */
};

/*
 * Cooperative streaming evaluator. Re-entrant from the top (no resume label):
 * every entry drains the mailbox into the reader, then advances reading and
 * evaluation. It returns YIELD while a form is mid-eval (the evaluator spent
 * its slice budget), BLOCK_RECEIVE while waiting for more source (the runtime
 * re-queues it when a message lands), and SUCCESS once the input is finished
 * and drained. This mirrors the ptrie_writer mailbox-consumer pattern: drain
 * via the public API, frame on message_type, copy bytes out (never alias
 * envelope memory), and park with BLOCK_RECEIVE.
 */
static velo_task_status_t
velo_lisp_stream_run(velo_task_header_t *self)
{
    velo_lisp_stream_t *stream =
        VELO_CONTAINER_OF(self, velo_lisp_stream_t, header.base);
    velo_lisp_task_t *evaluator = &stream->session->task;
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);

    /* 1. Drain the mailbox on every entry and every path (including shutdown):
     * the envelopes are heap-owned by this task and must be freed. Their bytes
     * are copied into the reader, which owns them thereafter — no pointer alias
     * into envelope memory, so a form may span any number of envelopes. */
    while (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
        if (env->message_type == VELO_LISP_MSG_EOF) {
            lisp_reader_finish(stream->reader);
        } else {
            lisp_reader_feed(stream->reader, env->payload, env->payload_size);
        }
        velo_task_mailbox_pop_discard(mbox);
        free(env);
    }

    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    if (stream->done) {
        return VELO_TASK_STATUS_SUCCESS;
    }

    /* 2. Alternate between collecting garbage, evaluating the current form, and
     * reading the next. */
    for (;;) {
        if (stream->collecting) {
            /* Drive the incremental collection a slice at a time. The heap is
             * single-owner and we are not evaluating while collecting, so it
             * stays quiescent across the yields — no write barrier needed. */
            if (!lisp_gc_step(&stream->session->heap,
                              VELO_LISP_GC_STEP_BUDGET)) {
                VELO_TASK_YIELD(self);
            }
            stream->collecting = false; /* collection complete */
            continue;
        }
        if (stream->evaluating) {
            velo_task_status_t st =
                evaluator->header.run_fn(&evaluator->header);
            if (st == VELO_TASK_STATUS_YIELD) {
                /* Evaluator spent its slice; resume it on the next entry. */
                VELO_TASK_YIELD(self);
            }
            stream->evaluating = false;
            if (st == VELO_TASK_STATUS_SUCCESS) {
                stream->last_result = velo_lisp_task_result(evaluator);
                /* Safe point: the evaluator's stacks are empty and the reader
                 * is between forms (no in-progress frames). If a collection is
                 * due, start it and drive it cooperatively (above) instead of
                 * stop-the-world. Root the session env AND the form's result —
                 * the result may be a fresh heap value (e.g. (cons 1 2)) not
                 * yet reachable from the env, and it is the stream's public
                 * output. */
                if (lisp_gc_collect_needed(&stream->session->heap)) {
                    lisp_value_t roots[2] = {stream->session->task.global_env,
                                             stream->last_result};
                    lisp_gc_start(&stream->session->heap, roots, 2);
                    stream->collecting = true;
                }
                continue;
            }
            /* Reaching the end of the stream is the task's success; a per-form
             * evaluation error is reported out-of-band via the `failed` flag
             * (mirrors the job, which surfaces eval errors as result text
             * rather than task FAILURE). */
            stream->failed = true;
            stream->done = true;
            VELO_TASK_SUCCEED(self);
        }

        lisp_value_t form;
        lisp_status_t rs = lisp_reader_next(stream->reader, &form);
        if (rs == LISP_OK) {
            velo_lisp_task_set_expr(evaluator, form);
            stream->evaluating = true;
            continue;
        }
        if (rs == LISP_INCOMPLETE) {
            /* Need more source; park until a message is delivered. */
            VELO_TASK_BLOCK_RECEIVE(self);
        }
        if (rs == LISP_END) {
            stream->done = true; /* input finished and fully evaluated */
            VELO_TASK_SUCCEED(self);
        }
        /* Reader error (syntax / depth / OOM): completion is still success; the
         * error is reported out-of-band via the `failed` flag. */
        stream->failed = true;
        stream->done = true;
        VELO_TASK_SUCCEED(self);
    }
}

velo_lisp_stream_t *
velo_lisp_stream_create(velo_lisp_session_t *session)
{
    velo_lisp_stream_t *stream = malloc(sizeof(*stream));
    if (stream == NULL) {
        return NULL;
    }
    velo_messaging_task_header_init(&stream->header, VELO_TASK_TYPE_LISP_STREAM,
                                    velo_lisp_stream_run);
    stream->reader = lisp_reader_create(&session->heap);
    if (stream->reader == NULL) {
        velo_task_mailbox_destroy(&stream->header.mailbox);
        free(stream);
        return NULL;
    }
    stream->session = session;
    stream->evaluating = false;
    stream->collecting = false;
    stream->failed = false;
    stream->done = false;
    stream->last_result = LISP_NIL;
    stream->header.base.sched_state = VELO_TASK_STATUS_READY;
    return stream;
}

void
velo_lisp_stream_destroy(velo_lisp_stream_t *stream)
{
    if (stream == NULL) {
        return;
    }
    lisp_reader_destroy(stream->reader);
    velo_task_mailbox_drain(&stream->header.mailbox);
    velo_task_mailbox_destroy(&stream->header.mailbox);
    free(stream);
}

velo_task_header_t *
velo_lisp_stream_header(velo_lisp_stream_t *stream)
{
    return &stream->header.base;
}

lisp_value_t
velo_lisp_stream_result(const velo_lisp_stream_t *stream)
{
    return stream->last_result;
}

bool
velo_lisp_stream_failed(const velo_lisp_stream_t *stream)
{
    return stream->failed;
}
