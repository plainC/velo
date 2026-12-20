/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/collections/ptrie_gc.h"

#include <stddef.h>
#include <stdlib.h>

#include "velo/macros.h"
#include "velo/qsbr.h" /* uses: velo_qsbr_reclaim_quiescent, _orphans_reclaim */
#include "velo/scheduler.h"
#include "velo/timer.h"

/* Stateless between runs: every wake re-enters at the top, so no user_state
 * is recorded before a park. The quiescing reclaim is legal here because a
 * task's run_fn is entered with no other run_fn on the stack and no task
 * holds a protected pointer across a yield (the slice-boundary report rests
 * on the same fact). */
/* A park that fails drops the task without running its terminate path, so
 * give the role back first or the scheduler loses its GC for good. */
static velo_task_status_t
gc_park_status(velo_ptrie_gc_task_t *task, velo_task_status_t st)
{
    if (st == VELO_TASK_STATUS_FAILURE) {
        velo_scheduler_gc_unclaim(task->home, &task->header);
    }
    return st;
}

static velo_task_status_t
velo_ptrie_gc_run(velo_task_header_t *self)
{
    /* An info probe runs on a stack query header: never reach the task. */
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    velo_ptrie_gc_task_t *task =
        VELO_CONTAINER_OF(self, velo_ptrie_gc_task_t, header);

    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        goto terminate;
    }
    if (!velo_scheduler_gc_claim(self)) {
        return VELO_TASK_STATUS_SUCCESS; /* not the scheduler's one GC task */
    }
    task->home = velo_scheduler_self_owned();
    /* Torn-down schedulers' orphaned nodes: one load when there are none. */
    (void)velo_qsbr_orphans_reclaim((unsigned)task->home->header.task_id);

    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    if (velo_qsbr_pending(limbo) == 0) {
        task->retry_ms = 0;
        return gc_park_status(task, velo_scheduler_gc_park(self));
    }
    task->passes++;
    size_t freed = velo_qsbr_reclaim_quiescent(
        limbo, (unsigned)task->home->header.task_id, VELO_PTRIE_GC_PASS_MAX);
    if (velo_qsbr_pending(limbo) == 0) {
        task->retry_ms = 0;
        return gc_park_status(task, velo_scheduler_gc_park(self));
    }
    if (freed > 0) {
        /* Grace periods are moving: look again next slice. */
        task->retry_ms = 0;
        VELO_TASK_YIELD(self);
    }
    /* Nodes wait on another participant's grace period: back off, and past
     * the cap park until the next retire, so an armed timer never holds the
     * engine's idle exit for a participant that may never quiesce. */
    uint32_t next =
        task->retry_ms == 0 ? VELO_PTRIE_GC_RETRY_MS : task->retry_ms * 2u;
    if (next > VELO_PTRIE_GC_RETRY_MAX_MS) {
        task->retry_ms = 0;
        return gc_park_status(task, velo_scheduler_gc_park(self));
    }
    task->retry_ms = next;
    return gc_park_status(task, velo_task_sleep_ms(self, next));

terminate:
    velo_scheduler_gc_unclaim(task->home, self);
    return VELO_TASK_STATUS_SUCCESS;
}

void
velo_ptrie_gc_task_init(velo_ptrie_gc_task_t *task)
{
    if (!task) {
        return;
    }
    velo_task_header_init(&task->header, VELO_PTRIE_GC_TASK_TYPE,
                          velo_ptrie_gc_run);
    task->home = NULL;
    task->passes = 0;
    task->retry_ms = 0;
}

void
velo_ptrie_gc_wake(void)
{
    velo_scheduler_t *sched = velo_scheduler_self_owned();
    if (sched == NULL) {
        return;
    }
    if (sched->gc_task == NULL) {
        velo_ptrie_gc_task_t *task = calloc(1, sizeof(*task));
        if (task != NULL) {
            velo_ptrie_gc_task_init(task);
            /* Claimed before it is queued, so the next write does not start
             * a second one while this one waits for its first slice; home is
             * set with it, so a TERMINATE before that slice unclaims. */
            (void)velo_scheduler_gc_claim(&task->header);
            task->home = sched;
            /* READY, not INIT: velo_scheduler_steal takes only INIT tails,
             * and a stolen GC would leave this scheduler's role naming a
             * task that reclaims another scheduler's limbo. */
            task->header.sched_state = VELO_TASK_STATUS_READY;
            velo_scheduler_queue_task(sched, &task->header);
            velo_task_release(&task->header); /* the queue holds its own */
        }
    }
    velo_scheduler_gc_wake();
}
