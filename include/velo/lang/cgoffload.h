/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgoffload.h
 * @brief A task's call of an offload row at a FILE PARK SITE, on both
 *        backends (docs/file-api-design.md 7.1).
 *
 * The row's steps are its velo_lang_offload_ops_t (velo/lang/native.h).
 *
 * The task holds one SLOT (a native task's struct, the VM's state): the row's
 * context, and the job running its body when the call did not answer in
 * place. A task parks at most once at a time, so one slot serves every site
 * of the task. The slot is begun with the prepared context, parked on while
 * @ref velo_lang_offload_pending (or on its descriptor while
 * @ref velo_lang_offload_waits), read through its context, then ended; a
 * cancelled task abandons it unread (DEC-FILE-31).
 */
#ifndef VELO_LANG_CGOFFLOAD_H
#define VELO_LANG_CGOFFLOAD_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/future.h"  /* velo_future_is_ready */
#include "velo/offload.h" /* velo_offload_submit, _future, _release */
#include "velo/types.h"   /* velo_future_t */

/** The head every offload row's context starts with; every prepare zeroes
 *  it. */
typedef struct velo_lang_offload_head {
    bool done; /**< The prepare answered the call: no body runs. */
    /** The call waits for @c wait_fd to turn readable, then runs its body
     *  again in place, on the task's thread (a FIFO or a pipe end): no job
     *  runs it and no thread waits for it. The body sets it again while its
     *  descriptor has nothing yet. */
    bool wait_readable;
    int wait_fd; /**< The descriptor a @c wait_readable call waits on. */
} velo_lang_offload_head_t;

/** Holds the context type @p type to the contract: its first member is the
 *  head `head`, which the slot helpers below read through the context
 *  pointer (a context without one has its own fields read as the head). */
#define VELO_LANG_OFFLOAD_CTX_CHECK(type)                                      \
    _Static_assert(offsetof(type, head) == 0 &&                                \
                       sizeof(((type *)0)->head) ==                            \
                           sizeof(velo_lang_offload_head_t),                   \
                   #type " starts with its velo_lang_offload_head_t")

/** Lets the call's own object (the File of `fs.read_at`) hold the job
 *  (@p job), or let go of it (NULL): a holder settles a job its task
 *  abandoned before its next operation, so a cancelled call never lands
 *  after one that follows it. */
typedef void (*velo_lang_offload_hold_fn)(void *ctx, velo_offload_job_t *job);

/** A task's offload call in flight: zeroed when there is none. */
typedef struct velo_lang_offload_slot {
    velo_offload_job_t *job; /**< The job running the body, or NULL. */
    void *ctx;               /**< The row's context, or NULL. */
    velo_offload_free_fn free;
    velo_lang_offload_hold_fn hold; /**< The job's holder, or NULL. */
} velo_lang_offload_slot_t;

/** Take @p ctx (NULL: the prepare ran out of memory) into the empty slot
 *  @p s and queue its body, unless the prepare answered; @p hold (NULL for
 *  none) then holds the job. With no pool the body runs here, in place,
 *  with a NULL job. */
static inline void
velo_lang_offload_begin(velo_lang_offload_slot_t *s, void *ctx,
                        velo_offload_body_fn body,
                        velo_offload_free_fn ctx_free,
                        velo_lang_offload_hold_fn hold)
{
    s->ctx = ctx;
    s->free = ctx_free;
    s->job = NULL;
    s->hold = NULL;
    const velo_lang_offload_head_t *h = ctx;
    if (h == NULL || h->done || h->wait_readable) {
        return;
    }
    s->job = velo_offload_submit(body, ctx, ctx_free);
    if (s->job == NULL) {
        body(NULL, ctx);
    } else if (hold != NULL) {
        hold(ctx, s->job);
        s->hold = hold;
    }
}

/** One quantum of a row that STEPS on its task's own thread instead of
 *  running a body on the pool (velo_lang_offload_ops_t::step): true once
 *  the call is answered. */
typedef bool (*velo_lang_offload_step_fn)(void *ctx);

/** Take @p ctx (NULL: the prepare ran out of memory) into the empty slot
 *  @p s for a row that steps: no job runs it, the task does, a quantum at
 *  a time (@ref velo_lang_offload_step), yielding between two. */
static inline void
velo_lang_offload_begin_steps(velo_lang_offload_slot_t *s, void *ctx,
                              velo_offload_free_fn ctx_free)
{
    s->ctx = ctx;
    s->free = ctx_free;
    s->job = NULL;
    s->hold = NULL;
}

/** Run one quantum of the stepping slot @p s: true while the call is not
 *  yet answered, so its task yields and steps again when it resumes. */
static inline bool
velo_lang_offload_step(const velo_lang_offload_slot_t *s,
                       velo_lang_offload_step_fn step)
{
    return s->ctx != NULL && !step(s->ctx);
}

/** Does the slot's call wait for a descriptor to turn readable? Its task
 *  parks on @ref velo_lang_offload_wait_fd for READ while it does, and
 *  calls @ref velo_lang_offload_resume when it wakes. */
static inline bool
velo_lang_offload_waits(const velo_lang_offload_slot_t *s)
{
    return s->ctx != NULL &&
           ((const velo_lang_offload_head_t *)s->ctx)->wait_readable;
}

/** The descriptor a waiting slot's task parks on. */
static inline int
velo_lang_offload_wait_fd(const velo_lang_offload_slot_t *s)
{
    return ((const velo_lang_offload_head_t *)s->ctx)->wait_fd;
}

/** A waiting slot's task woke: run its body (@p body) once more in place,
 *  which reads what is there and waits again or answers the call. */
static inline void
velo_lang_offload_resume(velo_lang_offload_slot_t *s, velo_offload_body_fn body)
{
    ((velo_lang_offload_head_t *)s->ctx)->wait_readable = false;
    body(NULL, s->ctx);
}

/** Is the slot's body still running? The task parks on
 *  @ref velo_lang_offload_future while it is. */
static inline bool
velo_lang_offload_pending(const velo_lang_offload_slot_t *s)
{
    return s->job != NULL && !velo_future_is_ready(velo_offload_future(s->job));
}

/** The future a pending slot's task parks on. */
static inline velo_future_t *
velo_lang_offload_future(const velo_lang_offload_slot_t *s)
{
    return velo_offload_future(s->job);
}

/** Empty a slot whose result the task has read: the holder lets go and the
 *  job is released (or a context with no job freed). */
static inline void
velo_lang_offload_end(velo_lang_offload_slot_t *s)
{
    if (s->job != NULL) {
        if (s->hold != NULL) {
            s->hold(s->ctx, NULL);
        }
        velo_offload_release(s->job);
    } else if (s->ctx != NULL && s->free != NULL) {
        s->free(s->ctx);
    }
    s->job = NULL;
    s->ctx = NULL;
    s->free = NULL;
    s->hold = NULL;
}

/** Empty a slot its task gives up on (a cancel, a teardown): a held job is
 *  left to its holder, which settles or releases it; any other is
 *  abandoned (it frees the context at its end). Touches neither the holder
 *  nor a held job, which may be gone. Idempotent; every terminate path of a
 *  task with a slot calls it. */
static inline void
velo_lang_offload_abandon(velo_lang_offload_slot_t *s)
{
    if (s->job != NULL && s->hold == NULL) {
        velo_offload_release(s->job);
    } else if (s->job == NULL && s->ctx != NULL && s->free != NULL) {
        s->free(s->ctx);
    }
    s->job = NULL;
    s->ctx = NULL;
    s->free = NULL;
    s->hold = NULL;
}

#endif /* VELO_LANG_CGOFFLOAD_H */
