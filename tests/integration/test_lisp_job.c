/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lisp_job.c
 * @brief Integration tests for the spawnable Lisp eval job (phase 3c-i).
 *
 * Each case queues a velo_lisp_job on a real single-scheduler engine and runs
 * it to completion, then reads the rendered result. This exercises the
 * refcounted task lifecycle (create → queue → scheduler drops the queue ref on
 * completion → caller reads the result → caller drops the creation ref) and the
 * cooperative drive of the session evaluator across scheduler slices.
 */

#include <stdio.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/formats/lisp_session.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/velo.h"

#include "unity.h"

static char g_result[1024];

void
setUp(void)
{
    velo_init();
}

void
tearDown(void)
{
}

/* Spawn one job for `src` against `session` on a fresh single-core engine, run
 * it to completion under the given reduction ceiling, and capture its result.
 */
static const char *
run_job_limited(velo_lisp_session_t *session, const char *src,
                uint32_t max_steps)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);

    velo_task_header_t *job = velo_lisp_job_create(session, src, max_steps);
    TEST_ASSERT_NOT_NULL(job);
    velo_scheduler_queue_task(scheduler, job);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);
    velo_engine_run(engine); /* drives the job to completion; must return */

    snprintf(g_result, sizeof(g_result), "%s", velo_lisp_job_result(job));

    velo_task_destroy(job); /* release the creation reference */
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    return g_result;
}

/* Run a job with the default ceiling. */
static const char *
run_job(velo_lisp_session_t *session, const char *src)
{
    return run_job_limited(session, src, VELO_LISP_REPL_MAX_STEPS);
}

/* A synchronous evaluation stays out of a session a job holds, on any thread:
 * the job's next slice would otherwise meet an evaluator it did not leave. */
void
test_try_eval_stays_out_of_a_jobs_session(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lisp_repl_status_t st = VELO_LISP_REPL_OK;
    TEST_ASSERT_TRUE(
        velo_lisp_session_try_eval(session, "(car 1)", out, 100, &st));
    TEST_ASSERT_EQUAL_INT(VELO_LISP_REPL_EVAL_ERROR, st);

    /* One slice takes the claim, and this form outlasts a slice. */
    velo_task_header_t *job =
        velo_lisp_job_create(session, "(define loop (lambda () (loop))) (loop)",
                             VELO_LISP_REPL_MAX_STEPS);
    TEST_ASSERT_NOT_NULL(job);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, job->run_fn(job));
    TEST_ASSERT_FALSE(velo_lisp_session_try_eval(session, "2", out, 100, NULL));

    velo_lisp_job_request_cancel(job);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, job->run_fn(job));
    TEST_ASSERT_TRUE(velo_lisp_session_try_eval(session, "3", out, 100, NULL));

    velo_task_destroy(job);
    TEST_ASSERT_EQUAL_INT(0, fclose(out));
    velo_lisp_session_destroy(session);
}

void
test_job_arithmetic(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    TEST_ASSERT_EQUAL_STRING("3", run_job(session, "(+ 1 2)"));
    velo_lisp_session_destroy(session);
}

void
test_job_recursion(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    TEST_ASSERT_EQUAL_STRING(
        "720",
        run_job(session, "(define f (lambda (n) (if (< n 2) 1 (* n (f (- "
                         "n 1)))))) (f 6)"));
    velo_lisp_session_destroy(session);
}

void
test_job_state_persists_across_jobs(void)
{
    /* Two separately-spawned jobs share one session: a define in the first is
     * visible to the second. */
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    run_job(session, "(define base 100)");
    TEST_ASSERT_EQUAL_STRING("142", run_job(session, "(+ base 42)"));
    velo_lisp_session_destroy(session);
}

void
test_job_error_is_reported(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    TEST_ASSERT_NOT_NULL(strstr(run_job(session, "(car 5)"), "error"));
    velo_lisp_session_destroy(session);
}

void
test_job_syntax_error_is_reported(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    TEST_ASSERT_NOT_NULL(strstr(run_job(session, "(+ 1 2"), "syntax error"));
    velo_lisp_session_destroy(session);
}

void
test_job_runaway_hits_step_ceiling(void)
{
    /* A non-terminating program must abort at the reduction ceiling (the
     * runaway guard) rather than spin the engine forever. A small ceiling keeps
     * it fast. */
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);
    const char *out = run_job_limited(
        session, "(define loop (lambda () (loop))) (loop)", 2000);
    TEST_ASSERT_NOT_NULL(strstr(out, "exceeded"));
    velo_lisp_session_destroy(session);
}

static void *
run_engine_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    return NULL;
}

/* The deterministic pin for the SUCCESS-completion protocol (no timing
 * dependence): register the job, drive one scheduler to completion, and
 * assert the registry slot is CLEARED. The scheduler's SUCCESS arm runs
 * velo_task_notify_owner, which unregisters; the old publish-then-park
 * protocol never reached it, so at HEAD the slot stays occupied and this
 * assertion fails — the single-threaded teeth the planted-window
 * reproduction cannot provide in-tree. */
void
test_job_completion_unregisters(void)
{
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);

    velo_task_header_t *job =
        velo_lisp_job_create(session, "(+ 1 2)", VELO_LISP_REPL_MAX_STEPS);
    TEST_ASSERT_NOT_NULL(job);
    int id = velo_task_register(job);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(scheduler, job);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);
    velo_engine_run(engine);

    TEST_ASSERT_EQUAL_STRING("3", velo_lisp_job_result(job));
    /* Observe FIRST, assert LAST: a failing assert longjmps out of the
     * case, and a leaked live scheduler aborts the NEXT test on the
     * id-reuse assert — which masks this pin's own report (seen in the
     * teeth run). */
    velo_task_header_t *slot_after = g_velo_task_registry[id];
    /* No-op on the fixed protocol (the SUCCESS arm already cleared the
     * slot); under the old parking protocol this is what keeps the
     * scheduler-teardown park sweep off a freed job so the pin can FAIL
     * cleanly instead of segfaulting. */
    velo_task_unregister(id);

    velo_task_destroy(job); /* the creation reference */
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_lisp_session_destroy(session);

    TEST_ASSERT_NULL(slot_after); /* SUCCESS arm unregistered it */
}

void
test_job_multicore_completion_is_race_free(void)
{
    /* Exercise the cross-core completion path: run the job on a 2-core engine
     * (so it may be work-stolen), then poll + destroy it from this thread,
     * concurrently with the scheduler's completion handling. The job returns
     * SUCCESS on completion, so this destroy CAN overlap the scheduler's
     * terminal destroy — safe in either order because the job is light-tier
     * with no declared storage (JOB_DONE's doc block); this case is the live
     * net for that claim. Run under TSan/ASan to catch a regression. */
    enum { CORES = 2 };
    velo_lisp_session_t *session = velo_lisp_session_create();
    TEST_ASSERT_NOT_NULL(session);

    velo_scheduler_t *sched[CORES];
    velo_engine_t *engine[CORES];
    velo_thread_t threads[CORES];
    for (int i = 0; i < CORES; i++) {
        sched[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(sched[i]);
        velo_worker_attach(sched[i]);
    }
    for (int i = 0; i < CORES; i++) {
        engine[i] = velo_engine_create(sched[i], CORES, (uint32_t)i);
        TEST_ASSERT_NOT_NULL(engine[i]);
    }

    velo_task_header_t *job = velo_lisp_job_create(
        session,
        "(define f (lambda (n) (if (< n 2) 1 (* n (f (- n 1)))))) (f 8)",
        VELO_LISP_REPL_MAX_STEPS);
    TEST_ASSERT_NOT_NULL(job);
    velo_scheduler_queue_task(sched[0], job);

    for (int i = 0; i < CORES; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&threads[i], run_engine_thread, engine[i]));
    }

    const char *result = NULL;
    for (int spin = 0; spin < 100000000 && result == NULL; spin++) {
        result = velo_lisp_job_poll_result(job);
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(result, "job did not complete");
    TEST_ASSERT_EQUAL_STRING("40320", result); /* 8! */
    /* Refcount-safe against the scheduler's terminal destroy in either
     * order (the job returns SUCCESS after publishing; it no longer parks,
     * which is what used to make this destroy a race against the
     * parked-task keeper assert). */
    velo_task_destroy(job);

    velo_engine_request_global_shutdown();
    for (int i = 0; i < CORES; i++) {
        velo_thread_join(&threads[i]);
    }
    for (int i = 0; i < CORES; i++) {
        velo_engine_destroy(engine[i]);
        velo_scheduler_destroy(sched[i]);
    }
    velo_lisp_session_destroy(session);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_job_arithmetic);
    RUN_TEST(test_job_recursion);
    RUN_TEST(test_job_state_persists_across_jobs);
    RUN_TEST(test_job_error_is_reported);
    RUN_TEST(test_job_syntax_error_is_reported);
    RUN_TEST(test_try_eval_stays_out_of_a_jobs_session);
    RUN_TEST(test_job_runaway_hits_step_ceiling);
    RUN_TEST(test_job_completion_unregisters);
    RUN_TEST(test_job_multicore_completion_is_race_free);
    return UNITY_END();
}
