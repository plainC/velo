/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_task_park.c
 * @brief Times the MAILBOX PARK/WAKE cycle, to price scheduler bookkeeping.
 *
 * The question this exists to answer: a per-scheduler list of mailbox-parked
 * tasks would close the one hole in a scheduler's view of its own tasks (such
 * a task is on no ready band and in none of the three per-scheduler
 * registries), which is what `ps`, and any future debug/profile/trace, needs
 * in order to read task state WITHOUT dereferencing another thread's headers.
 * It costs two pointer writes on park and two on unpark. Is that measurable?
 *
 * The cycle here is the real one: a receiver returns BLOCKED_RECEIVE, the
 * sender's local-send shortcut wakes it through velo_task_wake_on_message
 * (timer cancel, ref inc, re-queue), the scheduler dispatches it again. If the
 * bookkeeping is lost in that, it is free.
 *
 * NON-VACUITY: the receiver counts the messages it actually consumed and the
 * harness FAILS if that count is not N — a park loop that never parked, or a
 * send that never landed, would otherwise time an empty loop and report a
 * flattering number.
 *
 * Usage: bench_task_park [N cycles]   (default 200000)
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"

/* velo_clock_now_ns is the core-layer seam for exactly this (CLAUDE.md's
 * portability rule): it already hides the QueryPerformanceCounter /
 * clock_gettime split, and the bench links velo_core anyway. The two older
 * benches hand-roll this because they predate the rule. */
static double
now_s(void)
{
    return (double)velo_clock_now_ns() / 1e9;
}

typedef struct {
    velo_messaging_task_header_t header;
    uint64_t consumed;
    uint64_t want;
} recv_task_t;

static velo_task_status_t
recv_run(velo_task_header_t *self)
{
    recv_task_t *t = VELO_CONTAINER_OF(self, recv_task_t, header.base);
    velo_task_mailbox_t *mb = velo_task_mailbox_of(self);
    for (;;) {
        if (velo_task_mailbox_is_empty(mb)) {
            if (t->consumed >= t->want) {
                return VELO_TASK_STATUS_SUCCESS;
            }
            /* The park under measurement. */
            self->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
            return VELO_TASK_STATUS_BLOCKED_RECEIVE;
        }
        /* pop_discard does NOT free the envelope (mailbox.h: "the caller is
         * responsible") — the first cut of this harness leaked every one,
         * growing ~76 MB of live heap INSIDE the timed region and inflating
         * the result by ~35% (228 ns -> 146 ns once fixed). The comparison
         * survived it, but the absolute number did not. */
        free(velo_task_mailbox_peek(mb));
        velo_task_mailbox_pop_discard(mb);
        t->consumed++;
    }
}

int
main(int argc, char **argv)
{
    uint64_t n = argc > 1 ? strtoull(argv[1], NULL, 10) : 200000ull;

    velo_scheduler_t *s = velo_scheduler_create();
    if (s == NULL) {
        fprintf(stderr, "scheduler_create failed\n");
        return 1;
    }
    velo_worker_attach(s);

    recv_task_t rt;
    memset(&rt, 0, sizeof rt);
    velo_messaging_task_header_init(&rt.header, 'r', recv_run);
    rt.want = n;
    int rid = velo_task_register(&rt.header.base);
    if (rid < 0) {
        fprintf(stderr, "register failed\n");
        return 1;
    }
    rt.header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(s, &rt.header.base);

    char payload[8] = {0};
    double t0 = now_s();
    for (uint64_t i = 0; i < n; i++) {
        /* Drive the receiver so it parks, then wake it with a send. */
        velo_scheduler_as_coroutine_run(&s->header);
        (void)velo_task_send(0, rid, 1, payload, sizeof payload);
    }
    velo_scheduler_as_coroutine_run(&s->header);
    double t1 = now_s();

    if (rt.consumed != n) {
        fprintf(stderr,
                "VACUOUS: consumed %llu of %llu — the loop did not park/wake "
                "as intended; the timing below would be meaningless\n",
                (unsigned long long)rt.consumed, (unsigned long long)n);
        /* Still registered on THIS path: the task never completed, so the
         * dispatch loop's notify_owner(SUCCESS) unregister never ran. */
        velo_task_unregister(rid);
        velo_scheduler_destroy(s);
        return 2;
    }

    double total = t1 - t0;
    printf("park/wake cycles : %llu\n", (unsigned long long)n);
    printf("total            : %.4f s\n", total);
    printf("per cycle        : %.1f ns\n", total * 1e9 / (double)n);

    /* NO unregister here: the task ran to SUCCESS, so the dispatch loop's
     * velo_task_notify_owner(task, true) already released the slot.
     * velo_task_unregister is not identity-guarded, so a second call clears
     * whatever the slot holds NOW — the shape shell_job_reap_slot warns about.
     * Harmless in a one-task bench, wrong as an example. */
    velo_scheduler_destroy(s);
    return 0;
}
