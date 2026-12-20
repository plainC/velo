/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_nursery_kill.c
 * @brief Cancelling a structured-concurrency nursery job, and the retiring of
 *        task headers that makes a registry read from another thread safe.
 *
 * A nursery job (a parent that spawns child tasks under a velo_nursery and runs
 * until cancelled) is queued on a real engine thread; from this thread — the
 * control-task analogue — `ps` lists it and
 * @ref velo_nursery_job_request_cancel cancels it, as a host does. The job then
 * cooperatively cancels and joins its children and reports a "cancelled"
 * result. The shell's `kill` is POSIX's and no longer reaches a task by id.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/builtins.h"
#include "velo/apps/nursery_job.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/qsbr.h" /* uses: velo_qsbr_pending */
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h" /* uses: velo_scheduler_t::task_gc */
#include "velo/velo.h"

#include "shell_command.h"
#include "test_helpers.h"
#include "unity.h"

void
setUp(void)
{
    velo_init();
}

void
tearDown(void)
{
}

static void *
engine_thread(void *arg)
{
    velo_engine_t *engine = (velo_engine_t *)arg;
    /* Bind this OS thread's scheduler id so the job's nursery_init/cancel
     * resolve to the core it runs on. */
    velo_worker_attach(engine->root_scheduler);
    velo_engine_run(engine);
    return NULL;
}

/* Run one command through the builtin table, capturing its output into `dst`.
 */
static void
run_cmd(const char *line, char *dst, size_t cap)
{
    char *buf = NULL;
    size_t sz = 0;
    FILE *mem = velo_open_memstream(&buf, &sz);
    TEST_ASSERT_NOT_NULL(mem);
    shell_command_run(mem, 1, line);
    fflush(mem);
    velo_close_memstream(mem, &buf, &sz);
    snprintf(dst, cap, "%s", buf);
    free(buf);
}

void
test_ps_lists_nursery_job_and_cancel_stops_it(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);

    /* A nursery of 3 children that never finish on their own. */
    velo_task_header_t *job = velo_nursery_job_create(3);
    TEST_ASSERT_NOT_NULL(job);
    int id =
        velo_task_register(job); /* the control task registers spawned jobs */
    TEST_ASSERT_GREATER_THAN_INT(0, id);
    velo_scheduler_queue_task(scheduler, job);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    velo_thread_t thread;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&thread, engine_thread, engine));

    /* ps lists the running job by id and type ('N'). */
    char buf[512];
    char row[24];
    snprintf(row, sizeof(row), "%d N", id);
    /* The job spawns its children on its first slice; give it a moment, then
     * confirm it is listed and genuinely still running. */
    const char *running = NULL;
    for (int spin = 0; spin < 5000; spin++) {
        run_cmd("ps", buf, sizeof(buf));
        running = velo_nursery_job_poll_result(job);
        if (strstr(buf, row) != NULL) {
            break;
        }
        velo_thread_sleep_ns(1000ULL * 1000ULL); /* 1 ms */
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, row), "job id+type row missing");
    TEST_ASSERT_NULL_MESSAGE(running, "job finished before the cancel");

    /* Cancel it, as a host holding the job does. */
    velo_nursery_job_request_cancel(job);

    /* The job cancels and joins its children, then reports a cancelled result
     * (lands within a few slices of the cancel). */
    const char *result = NULL;
    for (int spin = 0; spin < 5000 && result == NULL; spin++) {
        result = velo_nursery_job_poll_result(job);
        if (result == NULL) {
            velo_thread_sleep_ns(1000ULL * 1000ULL); /* 1 ms */
        }
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(result, "job did not stop after the cancel");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(result, "cancelled"),
                                 "job not reported cancelled");
    /* All three children were joined as they unwound. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(result, "3"),
                                 "expected all 3 children joined");

    /* Join the engine BEFORE touching the registry slot: the job's SUCCESS
     * path unregisters from the scheduler thread (velo_task_notify_owner),
     * and the un-atomic registry arrays demand every access land on one
     * thread (task_pipeline.c). The destroy is refcount-safe in either
     * order (see njob_finish), but the raw unregister is not. */
    velo_engine_request_global_shutdown();
    velo_thread_join(&thread);
    velo_task_unregister(id);
    velo_task_destroy(job);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
}

static velo_task_status_t
inert_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* THE #455 RACE, PINNED DETERMINISTICALLY (no second thread needed).
 *
 * The case above runs `ps` on a SETUP thread that is still bound to the
 * scheduler an engine thread runs (velo_worker_attach's contract allows it).
 * The `ps` command task's last release then retired into THAT scheduler's
 * task limbo -- a single-owner QSBR domain the engine thread reclaims at its
 * slice boundaries -- so two threads mutated one domain's list (TSan: a write
 * in velo_task_release against velo_scheduler_slice's read, 6/6 runs).
 *
 * The decision is made from this thread alone, so it is pinnable without
 * racing: once an engine CLAIMS the scheduler (velo_engine_create), a release
 * on the bound setup thread must leave the limbo untouched (immediate free),
 * while the runner thread (velo_engine_run's claim, modelled here with the
 * same velo_scheduler_set_runner call it makes) and an unclaimed bound thread
 * still retire. Before the fix the first assertion failed: the limbo was
 * created and held the task. */
void
test_bound_setup_thread_never_retires_into_an_engine_claimed_limbo(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    /* Setup thread, engine-claimed scheduler: NOT this thread's limbo. */
    velo_task_header_t *t = velo_task_create(1, inert_run);
    TEST_ASSERT_NOT_NULL(t);
    velo_task_release(t);
    TEST_ASSERT_NULL_MESSAGE(scheduler->task_gc,
                             "a bound setup thread retired into the limbo of "
                             "a scheduler an engine claims (#455)");

    /* The runner thread keeps the deferral while the claim stands. */
    velo_scheduler_t *prev = velo_scheduler_set_runner(scheduler);
    t = velo_task_create(1, inert_run);
    TEST_ASSERT_NOT_NULL(t);
    velo_task_release(t);
    (void)velo_scheduler_set_runner(prev);
    TEST_ASSERT_NOT_NULL_MESSAGE(scheduler->task_gc,
                                 "the runner must still retire, not free");
    TEST_ASSERT_EQUAL_UINT32(1,
                             (uint32_t)velo_qsbr_pending(scheduler->task_gc));

    /* Claim withdrawn: the bound thread is the sole user again and retires. */
    velo_engine_destroy(engine);
    t = velo_task_create(1, inert_run);
    TEST_ASSERT_NOT_NULL(t);
    velo_task_release(t);
    TEST_ASSERT_EQUAL_UINT32(2,
                             (uint32_t)velo_qsbr_pending(scheduler->task_gc));

    velo_scheduler_destroy(scheduler); /* frees the limbo's pending tasks */
}

/* A NESTED ENGINE RUN HANDS THE OUTER RUNNER ITS CLAIM BACK (#455 review).
 *
 * file.c, cg_engine.c and vm.c run a private engine on the calling thread --
 * the debugger's `dbg run` does it on the shell's runner thread. If the inner
 * velo_engine_run CLEARED the runner mark at its exit instead of restoring it,
 * the outer runner would lose ownership for the rest of its loop and every
 * release between slices would become an immediate free (the registry-reader
 * use-after-free window the limbo exists to close). Modelled on this thread:
 * claim the outer scheduler as its runner, run an inner engine to idle, re-bind
 * the outer one as those callers do, and ask whether we still own it. */
void
test_nested_engine_run_restores_the_outer_runner_claim(void)
{
    velo_scheduler_t *outer = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(outer);
    velo_worker_attach(outer);
    velo_engine_t *outer_engine = velo_engine_create(outer, 1, 0);
    TEST_ASSERT_NOT_NULL(outer_engine);
    velo_scheduler_t *prev = velo_scheduler_set_runner(outer);
    TEST_ASSERT_EQUAL_PTR(outer, velo_scheduler_self_owned());

    velo_scheduler_t *inner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(inner);
    velo_worker_attach(inner);
    velo_task_header_t *t = velo_task_create(1, inert_run);
    TEST_ASSERT_NOT_NULL(t);
    velo_scheduler_queue_task(inner, t);
    velo_task_release(t); /* the queue holds its own now */
    velo_engine_t *inner_engine = velo_engine_create(inner, 1, 0);
    TEST_ASSERT_NOT_NULL(inner_engine);
    velo_engine_run(inner_engine); /* returns once idle */
    velo_engine_destroy(inner_engine);
    velo_scheduler_destroy(inner);
    velo_worker_attach(outer); /* the nested callers re-bind the outer one */

    TEST_ASSERT_EQUAL_PTR_MESSAGE(outer, velo_scheduler_self_owned(),
                                  "a nested engine run stripped the outer "
                                  "runner's claim on its scheduler");

    (void)velo_scheduler_set_runner(prev);
    velo_engine_destroy(outer_engine);
    velo_scheduler_destroy(outer);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ps_lists_nursery_job_and_cancel_stops_it);
    RUN_TEST(
        test_bound_setup_thread_never_retires_into_an_engine_claimed_limbo);
    RUN_TEST(test_nested_engine_run_restores_the_outer_runner_claim);
    return UNITY_END();
}
