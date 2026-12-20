/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file nursery_job.c
 * @brief A cancellable structured-concurrency job (see nursery_job.h).
 *
 * Built on velo_nursery: the job is the parent, its children run forever, and a
 * cross-thread atomic cancel flag (flipped by `kill`) drives
 * velo_nursery_cancel on the job's own scheduler thread. The shell-job lifetime
 * contract mirrors the Lisp eval job: poll the result, owner is the sole
 * destroyer.
 */

#include "velo/apps/nursery_job.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/nursery.h"
#include "velo/task.h"

/** Bounds the embedded child-pointer array; well under the nursery's own cap.
 */
#define NJOB_MAX_CHILDREN 16
#define NJOB_RESULT_CAP 96

/* A child that never finishes on its own: it yields forever, and only leaves
 * via cancellation, reporting a completion from its terminate: path so the
 * parent's join accounts for it. */
typedef struct {
    velo_task_header_t header; /* light tier — children only send */
    int parent_id;
} njob_child_t;

static velo_task_status_t
njob_child_run(velo_task_header_t *self)
{
    njob_child_t *child = VELO_CONTAINER_OF(self, njob_child_t, header);

    VELO_TASK_INFO(0, 1, 0, "nursery-child", "Cancellable nursery demo child");
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_YIELD(self); /* run forever; only cancellation ends us */

terminate: {
    int done = 1;
    velo_subtask_complete(self, child->parent_id, &done, sizeof(done));
}
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    velo_messaging_task_header_t header; /* messaging: receives completions */
    velo_nursery_t nursery;
    int num_children;
    int joined_count;             /* children that have reported back */
    bool cancel_sent;             /* velo_nursery_cancel issued once */
    atomic_bool cancel_requested; /* set cross-thread by `kill` */
    atomic_bool completed;        /* release-stored on the terminal path */
    njob_child_t *children[NJOB_MAX_CHILDREN];
    char result_text[NJOB_RESULT_CAP];
} nursery_job_t;

static void
njob_collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    (void)ok;
    (void)payload;
    (void)size;
    nursery_job_t *job = (nursery_job_t *)ctx;
    job->joined_count++;
}

/*
 * Publish the result and COMPLETE (return SUCCESS — the twin of the lisp
 * job; a BLOCKED park would race identically): the
 * owner may destroy the moment the release store below lands, so a park
 * here races that destroy against the parked-task keeper assert — the
 * JOIN PIN is already gone (velo_nursery_fini above) so nothing sanctions
 * the park (planted 2 ms window: 5/5 aborts at scheduler.c's refc>=2
 * assert). SUCCESS is safe in either destruction order because
 * velo_task_destroy is idempotent-gut + ref-drop. NOTE this job is
 * MESSAGING tier (its gut drains/destroys the mailbox, read-then-NULL, not
 * atomic), so it is NOT the lisp job's light-tier argument: it is safe
 * because its owner queues it READY on the owner's own scheduler
 * (stealing takes only INIT tasks), so the owner's reap and
 * this SUCCESS arm run one after the other on one thread. result_text is
 * an embedded buffer, kept readable by the owner's creation reference
 * (see lisp_session.c's JOB_DONE for the full rationale). The release
 * store pairs with the poller's acquire load to publish result_text.
 */
static velo_task_status_t
njob_finish(nursery_job_t *job, velo_task_header_t *self)
{
    (void)self;
    velo_nursery_fini(&job->nursery);
    if (job->cancel_sent) {
        snprintf(job->result_text, sizeof(job->result_text),
                 "nursery: cancelled %d children", job->joined_count);
    } else {
        snprintf(job->result_text, sizeof(job->result_text),
                 "nursery: %d children completed", job->joined_count);
    }
    atomic_store_explicit(&job->completed, true, memory_order_release);
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
njob_run(velo_task_header_t *self)
{
    nursery_job_t *job = VELO_CONTAINER_OF(self, nursery_job_t, header.base);

    /* The only task kind this job spawns; VELO_NURSERY_SPAWN enforces it. */
    static const velo_task_spawn_t njob_spawns[] = {
        {"nursery-child", njob_child_run, {0, 1, 0}},
    };

    /* The job yields each slice, so it re-enters at YIELD; READY runs once (the
     * spawn) and falls through into the run/poll loop. */
    VELO_TASK_INFO(
        0, 1, 0, "nursery-job", "Structured-concurrency nursery demo job",
        .flags = VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
        .spawns = njob_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
    /* Bind the nursery to the scheduler we actually run on, then spawn the
     * children there. */
    velo_nursery_init(&job->nursery, self);
    for (int i = 0; i < job->num_children; i++) {
        job->children[i]->parent_id = velo_nursery_owner_id(&job->nursery);
        /* Ignored DELIBERATELY, and safe here specifically: the core already
         * warned, a rejected child is never counted so the drain below joins
         * exactly the admitted ones, and children[] is not read again after
         * this loop (its only other use is the creation-path OOM rollback,
         * which runs before any spawn). The job simply runs fewer children. */
        bool spawned =
            VELO_NURSERY_SPAWN(&job->nursery, &job->children[i]->header);
        (void)spawned; /* a (void) cast alone does not satisfy GCC here */
    }
    /* fall through into the loop */

YIELD:
    velo_nursery_drain(&job->nursery, self, njob_collect_cb, job);

    /* Observe a cross-thread cancel request and act on it here, on our own
     * thread, where signalling the children is race-free. */
    if (!job->cancel_sent &&
        atomic_load_explicit(&job->cancel_requested, memory_order_relaxed)) {
        velo_nursery_cancel(&job->nursery);
        job->cancel_sent = true;
    }

    if (job->nursery.outstanding > 0) {
        /* Actively poll (yield) rather than park, so the cancel flag is seen
         * promptly and the drain keeps accounting unwinding children. */
        VELO_TASK_YIELD(self);
    }
    return njob_finish(job, self);

terminate:
    /* Engine-level termination (e.g. shutdown): cancel/join best-effort and
     * publish so a poller stops waiting. */
    if (!job->cancel_sent) {
        velo_nursery_cancel(&job->nursery);
        job->cancel_sent = true;
    }
    return njob_finish(job, self);
}

velo_task_header_t *
velo_nursery_job_create(int num_children)
{
    if (num_children < 1) {
        num_children = 1;
    }
    if (num_children > NJOB_MAX_CHILDREN) {
        num_children = NJOB_MAX_CHILDREN;
    }

    nursery_job_t *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        return NULL;
    }
    velo_messaging_task_header_init(&job->header, VELO_TASK_TYPE_NURSERY_JOB,
                                    njob_run);
    job->num_children = num_children;
    atomic_init(&job->cancel_requested, false);
    atomic_init(&job->completed, false);

    for (int i = 0; i < num_children; i++) {
        njob_child_t *child = calloc(1, sizeof(*child));
        if (child == NULL) {
            for (int j = 0; j < i; j++) {
                free(job->children[j]);
            }
            /* Messaging tier: header_init malloc'd the mailbox storage, so tear
             * down through velo_task_destroy (drains+frees the mailbox, then
             * frees the base) rather than a bare free that would leak it. */
            velo_task_destroy(&job->header.base);
            return NULL;
        }
        velo_task_header_init(&child->header, VELO_TASK_TYPE_NURSERY_CHILD,
                              njob_child_run);
        job->children[i] = child;
    }

    job->header.base.sched_state = VELO_TASK_STATUS_READY;
    return &job->header.base;
}

const char *
velo_nursery_job_poll_result(velo_task_header_t *job_header)
{
    if (job_header == NULL) {
        return NULL;
    }
    nursery_job_t *job =
        VELO_CONTAINER_OF(job_header, nursery_job_t, header.base);
    if (atomic_load_explicit(&job->completed, memory_order_acquire)) {
        return job->result_text;
    }
    return NULL;
}

void
velo_nursery_job_request_cancel(velo_task_header_t *job_header)
{
    if (job_header == NULL) {
        return;
    }
    nursery_job_t *job =
        VELO_CONTAINER_OF(job_header, nursery_job_t, header.base);
    atomic_store_explicit(&job->cancel_requested, true, memory_order_relaxed);
}
