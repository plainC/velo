/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_kill.c
 * @brief Integration test for `ps` task listing and the cancellation of a Lisp
 *        job (`velo_lisp_job_request_cancel`).
 *
 * Registers a long-running eval job, runs it on a real engine thread, then from
 * this thread lists it with `ps` and cancels it through the library call a host
 * makes, verifying the job stops with an "interrupted" result. The shell's
 * `kill` is POSIX's and touches jobs, not tasks (docs/shell.md); the system
 * rows of tests/system/systest/shell.py pin it. The registry is touched only
 * here (the control-task analogue); the job thread uses only its atomic flags,
 * so the cancellation is race-free.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/builtins.h"
#include "velo/config.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/formats/lisp_session.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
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
    velo_apps_shutdown();
}

static void *
engine_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    return NULL;
}

/* Run a command through the builtin table, capturing its output into `dst`. */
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
test_ps_lists_job_and_cancel_stops_it(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);

    /* A non-terminating eval, with the ceiling set high enough that it cannot
     * finish on its own before we cancel it. */
    velo_task_header_t *job = velo_lisp_job_create(
        session, "(define loop (lambda () (loop))) (loop)", UINT32_MAX);
    TEST_ASSERT_NOT_NULL(job);
    int id =
        velo_task_register(job); /* the control task registers spawned jobs */
    TEST_ASSERT_GREATER_THAN_INT(0, id);
    velo_scheduler_queue_task(scheduler, job);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    velo_thread_t thread;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&thread, engine_thread, engine));

    /* ps lists the running job by id and type ('J'). */
    char buf[512];
    run_cmd("ps", buf, sizeof(buf));
    /* Pin the "<id> J" row (id followed by the type column), not a bare "J". */
    char row[24];
    snprintf(row, sizeof(row), "%d J", id);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, row), "job id+type row missing");

    /* It is genuinely still running. */
    TEST_ASSERT_NULL(velo_lisp_job_poll_result(job));

    /* Cancel it, as a host holding the job does. */
    velo_lisp_job_request_cancel(job);

    /* The job stops cooperatively with an interrupted result (lands within a
     * slice of the cancel; poll with a short sleep rather than hot-spinning).
     */
    const char *result = NULL;
    for (int spin = 0; spin < 5000 && result == NULL; spin++) {
        result = velo_lisp_job_poll_result(job);
        if (result == NULL) {
            velo_thread_sleep_ns(1000ULL * 1000ULL); /* 1 ms */
        }
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(result, "job did not stop after the cancel");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(result, "interrupted"),
                                 "job not reported interrupted");

    /* Join the engine BEFORE touching the registry slot: the job's SUCCESS
     * path unregisters from the scheduler thread (velo_task_notify_owner),
     * and the un-atomic registry arrays demand every access land on one
     * thread (task_pipeline.c). */
    velo_engine_request_global_shutdown();
    velo_thread_join(&thread);
    velo_task_unregister(id);
    velo_task_destroy(job);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_lisp_session_destroy(session);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ps_lists_job_and_cancel_stops_it);
    return UNITY_END();
}
