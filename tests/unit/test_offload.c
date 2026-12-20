/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_offload.c
 * @brief The helper pool a parking blocking call runs on (velo/offload.h):
 *        no helper before the first job, the bound, a job's two references,
 *        an abandon while the body runs, and a scheduler torn down under a
 *        parked awaiter whose job is still running.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/core/thread.h"
#include "velo/future.h"
#include "velo/offload.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* A body's context: a gate the test opens, and what the body saw. */
typedef struct {
    atomic_bool open;
    atomic_int ran;
    atomic_int *freed; /* counted by ctx_free; outlives the context */
    int64_t result;
    bool saw_abandon;
} gate_ctx_t;

static atomic_int g_freed;

void
setUp(void)
{
    atomic_store(&g_freed, 0);
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

static gate_ctx_t *
gate_new(bool open)
{
    gate_ctx_t *c = calloc(1, sizeof(*c));
    TEST_ASSERT_NOT_NULL(c);
    atomic_init(&c->open, open);
    atomic_init(&c->ran, 0);
    c->freed = &g_freed;
    return c;
}

static void
gate_free(void *ctx)
{
    gate_ctx_t *c = ctx;
    atomic_fetch_add(c->freed, 1);
    free(c);
}

static void
gate_body(velo_offload_job_t *job, void *ctx)
{
    gate_ctx_t *c = ctx;
    while (!atomic_load(&c->open)) {
        velo_thread_sleep_ns(100000);
    }
    c->saw_abandon = velo_offload_abandoned(job);
    c->result = 42;
    atomic_store(&c->ran, 1);
}

/* Waits up to ~10 s for @p cond, polling. */
#define WAIT_FOR(cond)                                                         \
    do {                                                                       \
        for (int wait_i_ = 0; wait_i_ < 100000 && !(cond); wait_i_++) {        \
            velo_thread_sleep_ns(100000);                                      \
        }                                                                      \
    } while (0)

/* Runs first: a process that has submitted nothing has started no thread. */
void
test_no_helper_before_the_first_job(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, velo_offload_helpers_started());
    velo_offload_release(NULL);     /* NULL-safe */
    velo_offload_scheduler_gone(0); /* no pool yet: nothing to do */
    velo_offload_barrier();         /* likewise */
    TEST_ASSERT_EQUAL_UINT32(0, velo_offload_helpers_started());
}

static void
set_helpers_env(const char *v)
{
#if defined(_WIN32)
    (void)_putenv_s("VELO_FILE_HELPERS", v != NULL ? v : "");
#else
    if (v != NULL) {
        (void)setenv("VELO_FILE_HELPERS", v, 1);
    } else {
        (void)unsetenv("VELO_FILE_HELPERS");
    }
#endif
}

void
test_helper_limit_is_bounded_and_overridable(void)
{
    set_helpers_env(NULL);
    uint32_t def = velo_offload_helper_limit();
    TEST_ASSERT_TRUE(def >= 2 && def <= 8);
    set_helpers_env("3");
    TEST_ASSERT_EQUAL_UINT32(3, velo_offload_helper_limit());
    /* Not a whole number in range: the default. */
    set_helpers_env("0");
    TEST_ASSERT_EQUAL_UINT32(def, velo_offload_helper_limit());
    set_helpers_env("2x");
    TEST_ASSERT_EQUAL_UINT32(def, velo_offload_helper_limit());
    set_helpers_env("-4");
    TEST_ASSERT_EQUAL_UINT32(def, velo_offload_helper_limit());
    set_helpers_env("65");
    TEST_ASSERT_EQUAL_UINT32(def, velo_offload_helper_limit());
    set_helpers_env(NULL);
}

void
test_a_job_runs_and_fulfils_its_future(void)
{
    gate_ctx_t *c = gate_new(true);
    velo_offload_job_t *job = velo_offload_submit(gate_body, c, gate_free);
    TEST_ASSERT_NOT_NULL(job);
    TEST_ASSERT_TRUE(velo_offload_helpers_started() >= 1);
    velo_future_t *f = velo_offload_future(job);
    WAIT_FOR(velo_future_is_ready(f));
    TEST_ASSERT_TRUE(velo_future_is_ready(f));
    TEST_ASSERT_FALSE(velo_future_failed(f));
    /* The context is readable after the wake, until the release. */
    TEST_ASSERT_EQUAL_INT64(42, c->result);
    TEST_ASSERT_FALSE(c->saw_abandon);
    /* The helper's reference may still be held for a moment after the
     * fulfil; the last of the two drops frees exactly once. */
    velo_offload_release(job);
    WAIT_FOR(atomic_load(&g_freed) == 1);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_freed));
}

/* A task parked on the job's future is re-queued by the helper's fulfil
 * through the remote wake, and its scheduler's registry empties. */
void
test_a_parked_awaiter_is_woken_by_the_helper(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    gate_ctx_t *c = gate_new(false);
    velo_offload_job_t *job = velo_offload_submit(gate_body, c, gate_free);
    TEST_ASSERT_NOT_NULL(job);
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await(&task, velo_offload_future(job)));
    TEST_ASSERT_EQUAL_INT(1, sched->future_waiter_count);

    atomic_store(&c->open, true);
    WAIT_FOR(velo_future_is_ready(velo_offload_future(job)));
    velo_scheduler_future_poll(sched);
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched));
    TEST_ASSERT_EQUAL_INT64(42, c->result);

    velo_offload_release(job);
    velo_scheduler_destroy(sched);
    WAIT_FOR(atomic_load(&g_freed) == 1);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_freed));
}

/* DEC-FILE-31: a release while the body runs abandons the job. The body runs
 * to its end on the helper, sees the abandon, and the helper's drop frees the
 * context once (LSan and ASan judge the rest). */
void
test_a_release_in_flight_abandons_the_job(void)
{
    gate_ctx_t *c = gate_new(false);
    velo_offload_job_t *job = velo_offload_submit(gate_body, c, gate_free);
    TEST_ASSERT_NOT_NULL(job);
    TEST_ASSERT_FALSE(velo_offload_abandoned(job));
    velo_offload_release(job); /* the submitter is gone: c is the job's now */
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_freed));
    atomic_store(&c->open, true);
    WAIT_FOR(atomic_load(&g_freed) == 1);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_freed));
}

static atomic_int g_abandon_seen;

static void
abandon_probe_free(void *ctx)
{
    gate_ctx_t *c = ctx;
    if (c->saw_abandon) {
        atomic_store(&g_abandon_seen, 1);
    }
    gate_free(ctx);
}

/* A scheduler torn down while its task is parked on a running job: the
 * detach abandons the job under the pool lock, so the helper finishing
 * afterwards wakes nothing (ASan sees any touch of the freed scheduler). */
void
test_a_scheduler_torn_down_under_a_running_job(void)
{
    atomic_store(&g_abandon_seen, 0);
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    gate_ctx_t *c = gate_new(false);
    velo_offload_job_t *job =
        velo_offload_submit(gate_body, c, abandon_probe_free);
    TEST_ASSERT_NOT_NULL(job);
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await(&task, velo_offload_future(job)));

    velo_scheduler_destroy(sched); /* detaches: the job is orphaned */
    TEST_ASSERT_TRUE(velo_offload_abandoned(job));
    atomic_store(&c->open, true);
    WAIT_FOR(atomic_load(&c->ran) == 1);
    /* The task's own reference, which its terminate path would drop. */
    velo_offload_release(job);
    WAIT_FOR(atomic_load(&g_freed) == 1);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_freed));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_abandon_seen));
}

/* More jobs than helpers: all complete, and the pool never grows past its
 * bound. */
void
test_many_jobs_share_the_bounded_pool(void)
{
    enum { N = 48 };
    velo_offload_job_t *jobs[N];
    gate_ctx_t *ctxs[N];
    for (int i = 0; i < N; i++) {
        ctxs[i] = gate_new(true);
        jobs[i] = velo_offload_submit(gate_body, ctxs[i], gate_free);
        TEST_ASSERT_NOT_NULL(jobs[i]);
    }
    for (int i = 0; i < N; i++) {
        WAIT_FOR(velo_future_is_ready(velo_offload_future(jobs[i])));
        TEST_ASSERT_TRUE(velo_future_is_ready(velo_offload_future(jobs[i])));
        TEST_ASSERT_EQUAL_INT64(42, ctxs[i]->result);
        velo_offload_release(jobs[i]);
    }
    WAIT_FOR(atomic_load(&g_freed) == N);
    TEST_ASSERT_EQUAL_INT(N, atomic_load(&g_freed));
    TEST_ASSERT_TRUE(velo_offload_helpers_started() <= 8);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_helper_before_the_first_job);
    RUN_TEST(test_helper_limit_is_bounded_and_overridable);
    RUN_TEST(test_a_job_runs_and_fulfils_its_future);
    RUN_TEST(test_a_parked_awaiter_is_woken_by_the_helper);
    RUN_TEST(test_a_release_in_flight_abandons_the_job);
    RUN_TEST(test_a_scheduler_torn_down_under_a_running_job);
    RUN_TEST(test_many_jobs_share_the_bounded_pool);
    return UNITY_END();
}
