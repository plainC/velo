/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_par_fill.c
 * @brief velo_par_fill on a booted four-core lang cluster (gitea #2041 AP3,
 *        velo/lang/par_fill.h).
 *
 *   1. FILL: every element written once with its own value, some of them on
 *      another core (the job fanned out), a chunk never fanning out again
 *      (velo_par_may_fan_out is false inside one), and of two faulting
 *      elements the LOWER index's fault returned.
 *   2. LATE HELPERS: the other cores are held busy while the caller runs
 *      every chunk itself and frees the env it filled from; the helpers run
 *      only afterwards, find the counter exhausted and end without opening
 *      a worker (an ASan build sees a use-after-free otherwise), and the job
 *      they kept alive is freed by the last of them (LSan sees a leak
 *      otherwise).
 *   3. A STOPPED RUN: the same, but the run is stopped instead of the
 *      cores released; a stopping core still dispatches the helpers queued
 *      on it (measured), so they end as late helpers do. A helper freed
 *      without ever running drops its job reference in its last release
 *      (velo_task_keepalive), which no public path here can reach.
 *   4. A NEVER-RUN HELPER: a two-core cluster whose core 0 never runs; the
 *      caller on core 1 queues its one helper there and fills alone, and
 *      the scheduler's teardown frees the helper unrun. The job stays
 *      alive only through the helper's keepalive, which the helper's last
 *      release drops: an ASan/LSan build sees the job leak if it does not.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/lang_cluster.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/lang/par_fill.h"
#include "velo/macros.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/timer.h"

#include "test_helpers.h"
#include "unity.h"

#define PF_CORES 4
#define PF_COUNT 20000

typedef struct {
    int64_t *out;
    uint32_t *core_of;
    int64_t fault_a; /* faulting indices, -1 none */
    int64_t fault_b;
    atomic_int nested_fanout; /* a chunk saw velo_par_may_fan_out() true */
    atomic_int opens;         /* helpers that opened a worker */
} pf_env_t;

/* About a microsecond of work per element: enough to fan out. */
static int64_t
pf_value(int64_t i)
{
    int64_t a = i;
    for (int k = 0; k < 400; k++) {
        a = (a * 1103515245 + 12345) % 2147483647;
    }
    return a;
}

static bool
pf_run(void *worker, int64_t lo, int64_t hi, velo_par_fault_t *fault)
{
    pf_env_t *e = worker;
    if (velo_par_may_fan_out()) {
        atomic_store(&e->nested_fanout, 1);
    }
    velo_scheduler_t *s = velo_scheduler_self();
    for (int64_t i = lo; i < hi; i++) {
        if (i == e->fault_a || i == e->fault_b) {
            memset(fault, 0, sizeof *fault);
            fault->code = 1;
            fault->line = (uint32_t)i; /* the test's own index tag */
            return false;
        }
        e->out[i] = pf_value(i);
        e->core_of[i] = s != NULL ? (uint32_t)s->header.task_id : 99u;
    }
    return true;
}

static void *
pf_open(void *env)
{
    /* Reads the caller's env: after the caller returned it is freed (case
     * 2), so a helper opening late is a use-after-free under ASan. */
    pf_env_t *e = env;
    atomic_fetch_add(&e->opens, 1);
    return e->out != NULL ? env : NULL;
}

static void
pf_close(void *worker)
{
    (void)worker;
}

static const velo_par_ops_t pf_ops = {pf_run, pf_open, pf_close};

/* ------------------------------------------------------------- caller --- */

typedef struct {
    bool ok;
    velo_par_fault_t fault;
} pf_result_t;

typedef struct {
    velo_task_header_t header;
    pf_env_t *env;
    pf_result_t *res;
    atomic_int *done;
    bool heap_env;       /* run on a heap copy of env, freed at once after */
    atomic_int *release; /* set once the fill returned (NULL: none) */
    bool global_stop;    /* then request the global shutdown */
} caller_t;

static velo_task_status_t
caller_run(velo_task_header_t *self)
{
    caller_t *c = VELO_CONTAINER_OF(self, caller_t, header);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);
READY:
    if (c->heap_env) {
        pf_env_t *e = malloc(sizeof *e);
        if (e == NULL) {
            VELO_TASK_SUCCEED(self);
        }
        e->out = c->env->out;
        e->core_of = c->env->core_of;
        e->fault_a = -1;
        e->fault_b = -1;
        atomic_init(&e->nested_fanout, 0);
        atomic_init(&e->opens, 0);
        c->res->ok = velo_par_fill(PF_COUNT, &pf_ops, e, e, &c->res->fault);
        free(e);
    } else {
        c->res->ok =
            velo_par_fill(PF_COUNT, &pf_ops, c->env, c->env, &c->res->fault);
    }
    atomic_store(c->done, 1);
    if (c->release != NULL) {
        atomic_store(c->release, 1);
    }
    if (c->global_stop) {
        velo_engine_request_global_shutdown();
    }
    VELO_TASK_SUCCEED(self);
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* Holds its core until @c release is set or the run is stopping. */
typedef struct {
    velo_task_header_t header;
    atomic_int *release;
    atomic_int *started;
} blocker_t;

static velo_task_status_t
blocker_run(velo_task_header_t *self)
{
    blocker_t *b = VELO_CONTAINER_OF(self, blocker_t, header);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);
READY:
    atomic_fetch_add(b->started, 1);
    while (atomic_load(b->release) == 0 &&
           !velo_engine_global_shutdown_requested()) {
        velo_thread_sleep_ns(1000000ull);
    }
    VELO_TASK_SUCCEED(self);
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    velo_init();
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

static void
pf_queue(velo_scheduler_t *s, velo_task_header_t *t)
{
    t->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(s, t);
    velo_task_release(t);
}

static void
test_par_fill_fans_out(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, PF_CORES, 0));
    velo_worker_attach(core0);

    static int64_t out[PF_COUNT];
    static uint32_t core_of[PF_COUNT];
    pf_env_t env = {
        .out = out, .core_of = core_of, .fault_a = -1, .fault_b = -1};
    atomic_init(&env.nested_fanout, 0);
    atomic_int done;
    atomic_init(&done, 0);
    caller_t *c = calloc(1, sizeof *c);
    TEST_ASSERT_NOT_NULL(c);
    velo_task_header_init(&c->header, 40, caller_run);
    pf_result_t res = {0};
    c->env = &env;
    c->res = &res;
    c->done = &done;
    pf_queue(core0, &c->header);
    velo_engine_run(cluster.engines[0]);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&done));
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);

    TEST_ASSERT_TRUE(res.ok);
    uint32_t elsewhere = 0;
    for (int64_t i = 0; i < PF_COUNT; i++) {
        TEST_ASSERT_EQUAL_INT64(pf_value(i), out[i]);
        if (core_of[i] != 0) {
            elsewhere++;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(elsewhere > 0, "no element ran on another core");
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&env.nested_fanout));
}

static void
test_par_fill_returns_the_lowest_fault(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, PF_CORES, 0));
    velo_worker_attach(core0);

    static int64_t out[PF_COUNT];
    static uint32_t core_of[PF_COUNT];
    pf_env_t env = {
        .out = out, .core_of = core_of, .fault_a = 15000, .fault_b = 6000};
    atomic_init(&env.nested_fanout, 0);
    atomic_int done;
    atomic_init(&done, 0);
    pf_result_t res = {0};
    caller_t *c = calloc(1, sizeof *c);
    TEST_ASSERT_NOT_NULL(c);
    velo_task_header_init(&c->header, 40, caller_run);
    c->env = &env;
    c->res = &res;
    c->done = &done;
    pf_queue(core0, &c->header);
    velo_engine_run(cluster.engines[0]);
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);

    TEST_ASSERT_EQUAL_INT(1, atomic_load(&done));
    TEST_ASSERT_FALSE(res.ok);
    TEST_ASSERT_EQUAL_UINT32(6000u, res.fault.line);
    for (int64_t i = 0; i < 6000; i++) {
        TEST_ASSERT_EQUAL_INT64(pf_value(i), out[i]);
    }
}

/* Hold cores 1..N-1 busy while the caller fills alone from a heap env it
 * frees at once; then release them (@p stop false: the helpers run late) or
 * stop the run (@p stop true: the run is stopped; the stopping cores still
 * dispatch the queued helpers, which end as late helpers do). */
static void
pf_run_with_busy_cores(bool stop)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, PF_CORES, 0));
    velo_worker_attach(core0);

    atomic_int release;
    atomic_int started;
    atomic_init(&release, 0);
    atomic_init(&started, 0);
    for (uint32_t k = 1; k < PF_CORES; k++) {
        blocker_t *b = calloc(1, sizeof *b);
        TEST_ASSERT_NOT_NULL(b);
        velo_task_header_init(&b->header, 41, blocker_run);
        b->release = &release;
        b->started = &started;
        pf_queue(cluster.scheds[k], &b->header);
    }
    while (atomic_load(&started) < PF_CORES - 1) {
        velo_thread_sleep_ns(1000000ull);
    }

    static int64_t out[PF_COUNT];
    static uint32_t core_of[PF_COUNT];
    memset(core_of, 0xff, sizeof core_of);
    pf_env_t env = {
        .out = out, .core_of = core_of, .fault_a = -1, .fault_b = -1};
    atomic_init(&env.nested_fanout, 0);
    atomic_int done;
    atomic_init(&done, 0);
    caller_t *c = calloc(1, sizeof *c);
    TEST_ASSERT_NOT_NULL(c);
    velo_task_header_init(&c->header, 40, caller_run);
    pf_result_t res = {0};
    c->env = &env;
    c->res = &res;
    c->done = &done;
    c->heap_env = true;
    c->release = stop ? NULL : &release;
    c->global_stop = stop;
    pf_queue(core0, &c->header);
    velo_engine_run(cluster.engines[0]);
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);
    velo_engine_clear_global_shutdown();

    TEST_ASSERT_EQUAL_INT(1, atomic_load(&done));
    TEST_ASSERT_TRUE(res.ok);
    for (int64_t i = 0; i < PF_COUNT; i++) {
        TEST_ASSERT_EQUAL_UINT32(0u, core_of[i]); /* the caller ran them all */
        TEST_ASSERT_EQUAL_INT64(pf_value(i), out[i]);
    }
}

static void
test_par_fill_late_helpers_touch_nothing(void)
{
    pf_run_with_busy_cores(false);
}

static void
test_par_fill_stopped_run_ends_its_helpers(void)
{
    pf_run_with_busy_cores(true);
}

static void
test_par_fill_never_run_helper_frees_its_job(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 2, 0));
    velo_worker_attach(core0);

    static int64_t out[PF_COUNT];
    static uint32_t core_of[PF_COUNT];
    pf_env_t env = {
        .out = out, .core_of = core_of, .fault_a = -1, .fault_b = -1};
    atomic_init(&env.nested_fanout, 0);
    atomic_init(&env.opens, 0);
    atomic_int done;
    atomic_init(&done, 0);
    caller_t *c = calloc(1, sizeof *c);
    TEST_ASSERT_NOT_NULL(c);
    velo_task_header_init(&c->header, 40, caller_run);
    pf_result_t res = {0};
    c->env = &env;
    c->res = &res;
    c->done = &done;
    /* Core 0's engine never runs: the helper queued there is never
     * dispatched, and core 1 cannot steal a lone ready task. */
    pf_queue(cluster.scheds[1], &c->header);
    for (int i = 0; i < 30000 && atomic_load(&done) == 0; i++) {
        velo_thread_sleep_ns(1000000ull);
    }
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&done));
    TEST_ASSERT_TRUE(res.ok);
    TEST_ASSERT_EQUAL_UINT64(1u, (uint64_t)atomic_load(&core0->ready_count));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&env.opens));
    for (int64_t i = 0; i < PF_COUNT; i++) {
        TEST_ASSERT_EQUAL_UINT32(1u, core_of[i]);
        TEST_ASSERT_EQUAL_INT64(pf_value(i), out[i]);
    }

    /* Core 0's engine never ran, so the join's settle proof is vacuous: the
     * helper owns no arena or pool, so nothing leans on it. */
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0); /* drains the helper unrun */
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&env.opens));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_par_fill_fans_out);
    RUN_TEST(test_par_fill_returns_the_lowest_fault);
    RUN_TEST(test_par_fill_late_helpers_touch_nothing);
    RUN_TEST(test_par_fill_stopped_run_ends_its_helpers);
    RUN_TEST(test_par_fill_never_run_helper_frees_its_job);
    return UNITY_END();
}
