/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_engine.c
 * @brief Unit tests for the master runtime engine.
 *
 * White-box tests via direct source inclusion. Covers velo_init/shutdown,
 * the log-configuration helpers (level + destination from strings), engine
 * create/destroy lifecycle, tick status codes, run-to-completion, shutdown
 * requests, and work-stealing from victim scheduler queues.
 */

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "velo/core/engine.c"
#include "velo/core/ref.c"
#include "velo/core/scheduler.c"
#include "velo/core/sync.c"
#include "velo/core/task_pipeline.c"
#include "velo/utils/log.c"

#include "unity.h"

/* ========================================================================== */
/* Test task helpers                                                          */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
} test_task_t;

static velo_task_status_t
run_success(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
run_yield(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_YIELD;
}

static test_task_t *
make_task(velo_task_status_t (*fn)(velo_task_header_t *))
{
    test_task_t *t = calloc(1, sizeof(test_task_t));
    atomic_store(&t->header.refc.refcount, 1);
    t->header.run_fn = fn;
    return t;
}

/* ========================================================================== */
/* setUp / tearDown                                                           */
/* ========================================================================== */

static velo_scheduler_t *g_sched;
static velo_engine_t *g_engine;

static void
init_scheduler(void)
{
    g_sched = velo_scheduler_create();
    atomic_flag_clear(&g_sched->queue_lock);
    g_sched->global_sync_mutex = NULL;
    g_sched->global_work_cond = NULL;
    velo_worker_attach(g_sched);
}

void
setUp(void)
{
    init_scheduler();
    g_engine = velo_engine_create(g_sched, 1, 0);
    g_velo_log_stream = NULL;
    g_velo_log_level = VELO_LOG_LEVEL_DEBUG;
    g_velo_running = 0;
}

void
tearDown(void)
{
    velo_engine_destroy(g_engine);
    g_engine = NULL;
    velo_scheduler_destroy(g_sched);
    g_sched = NULL;
    if (g_velo_log_stream && g_velo_log_stream != stdout &&
        g_velo_log_stream != stderr) {
        fclose(g_velo_log_stream);
    }
    g_velo_log_stream = NULL;
    g_velo_log_level = VELO_LOG_LEVEL_DEBUG;
    g_velo_running = 0;
}

/* ========================================================================== */
/* velo_init — running flag                                                   */
/* ========================================================================== */

void
test_init_sets_running_flag(void)
{
    velo_init();
    TEST_ASSERT_EQUAL_INT(1, g_velo_running);
}

/* velo_engine_uptime_ns (gitea #57's `uptime` command): the core reader
 * velo/debug.h's velo_debug_uptime_ns wraps. Pinned here rather than
 * test_debug_tasks.c because that file deliberately runs with NO velo_init
 * (bare hand-driven schedulers; see its header comment) — this datum is
 * exactly the one thing velo_init sets. */
void
test_engine_uptime_ns_increases_after_init(void)
{
    velo_init();
    uint64_t first = velo_engine_uptime_ns();
    /* A few real milliseconds so two clock reads cannot land in the same
     * tick on a coarse monotonic clock. */
    velo_thread_sleep_ns(2000000);
    uint64_t second = velo_engine_uptime_ns();
    TEST_ASSERT_TRUE(second > first);
}

/* ========================================================================== */
/* log configuration — level and destination from strings                    */
/* ========================================================================== */

void
test_log_set_destination_stdout(void)
{
    g_velo_log_stream = NULL;
    velo_log_set_destination("stdout");
    TEST_ASSERT_EQUAL_PTR(stdout, g_velo_log_stream);
}

void
test_log_level_debug(void)
{
    velo_log_set_level_from_string("debug");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_DEBUG, g_velo_log_level);
}

void
test_log_level_info(void)
{
    velo_log_set_level_from_string("info");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_INFO, g_velo_log_level);
}

void
test_log_level_warning(void)
{
    velo_log_set_level_from_string("warning");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_WARNING, g_velo_log_level);
}

void
test_log_level_error(void)
{
    velo_log_set_level_from_string("error");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_ERROR, g_velo_log_level);
}

void
test_log_level_critical(void)
{
    velo_log_set_level_from_string("critical");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_CRITICAL, g_velo_log_level);
}

void
test_log_level_fatal(void)
{
    velo_log_set_level_from_string("fatal");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_FATAL, g_velo_log_level);
}

void
test_log_level_unknown_defaults_to_info(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_DEBUG;
    velo_log_set_level_from_string("bogus");
    TEST_ASSERT_EQUAL_INT(VELO_LOG_LEVEL_INFO, g_velo_log_level);
}

/* ========================================================================== */
/* velo_shutdown                                                              */
/* ========================================================================== */

void
test_shutdown_clears_running_flag(void)
{
    g_velo_running = 1;
    velo_shutdown();
    TEST_ASSERT_EQUAL_INT(0, g_velo_running);
}

/* ========================================================================== */
/* velo_engine_create                                                         */
/* ========================================================================== */

void
test_engine_create_null_scheduler_returns_null(void)
{
    velo_engine_t *e = velo_engine_create(NULL, 1, 0);
    TEST_ASSERT_NULL(e);
}

void
test_engine_create_returns_non_null(void)
{
    TEST_ASSERT_NOT_NULL(g_engine);
}

void
test_engine_create_initial_state(void)
{
    TEST_ASSERT_EQUAL_PTR(g_sched, g_engine->root_scheduler);
    TEST_ASSERT_EQUAL_UINT32(0, g_engine->telemetry_cycles);
    TEST_ASSERT_FALSE(g_engine->should_terminate);
    TEST_ASSERT_EQUAL_UINT32(1, g_engine->num_schedulers);
    TEST_ASSERT_EQUAL_UINT32(0, g_engine->local_core_id);
}

/* ========================================================================== */
/* velo_engine_destroy                                                        */
/* ========================================================================== */

void
test_engine_destroy_null_is_safe(void)
{
    velo_engine_destroy(NULL);
}

/* ========================================================================== */
/* velo_engine_tick                                                           */
/* ========================================================================== */

void
test_engine_tick_null_returns_idle(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(NULL));
}

void
test_engine_tick_terminated_returns_idle(void)
{
    g_engine->should_terminate = true;
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(g_engine));
}

void
test_engine_tick_increments_telemetry(void)
{
    velo_engine_tick(
        g_engine); /* empty queue — exhausts backoff, returns IDLE */
    TEST_ASSERT_EQUAL_UINT32(1, g_engine->telemetry_cycles);
}

void
test_engine_tick_empty_single_core_returns_idle(void)
{
    /* No tasks + single core → backoff exhausted → IDLE */
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(g_engine));
}

/* THE LONE-ENGINE IDLE EXIT (gitea #524): a start -> trivial task -> stop
 * cycle on a single-core, pairless engine takes NO level-1/2 backoff pass.
 * Those three yields and four 10 us naps wait for a peer's work, and a
 * lone engine has none; under the default 50 us timer slack the naps cost
 * ~250 us per run, which was the per-run floor of every lang VM run and
 * every emitted native binary. Counted, not timed, so it holds under any
 * load, sanitizer or host. */
void
test_lone_engine_idle_exit_takes_no_light_backoff(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_engine_run(g_engine);
    TEST_ASSERT_EQUAL_UINT32(0, g_engine->light_backoffs);
    /* And the bare idle tick: straight to the pairless exit. */
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(g_engine));
    TEST_ASSERT_EQUAL_UINT32(0, g_engine->light_backoffs);
    velo_task_release(&t->header); /* the last reference */
}

/* ...while an engine WITH a peer keeps the whole ladder: seven light passes
 * (three yields, four naps) before the pairless exit, so the skip above is
 * fenced to the lone engine and the multi-core backoff is unchanged. */
void
test_peered_engine_idle_exit_keeps_light_backoff(void)
{
    velo_scheduler_t *peer = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(peer);
    atomic_flag_clear(&peer->queue_lock);
    peer->global_sync_mutex = NULL;
    peer->global_work_cond = NULL;
    velo_worker_attach(peer);
    velo_worker_attach(g_sched); /* back to the engine's own thread binding */

    uint32_t own = (uint32_t)g_sched->header.task_id;
    uint32_t other = (uint32_t)peer->header.task_id;
    uint32_t span = (own > other ? own : other) + 1u;
    velo_engine_t *engine = velo_engine_create(g_sched, span, own);
    TEST_ASSERT_NOT_NULL(engine);
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(engine));
    TEST_ASSERT_EQUAL_UINT32(7, engine->light_backoffs);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(peer);
}

#if !defined(_WIN32)
typedef struct {
    velo_task_header_t header;
    int fd;
    bool woke;
} fd_task_t;

static velo_task_status_t
run_fd_wait(velo_task_header_t *self)
{
    fd_task_t *t = VELO_CONTAINER_OF(self, fd_task_t, header);
    if (t->woke) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    t->woke = true;
    return velo__io_wait(self, t->fd, VELO_IO_READ);
}

static void *
write_late(void *arg)
{
    velo_thread_sleep_ns(5000000);
    (void)!write(*(int *)arg, "x", 1);
    return NULL;
}

/* ...and so is the peered skip fenced to an engine with fd waiters: readiness
 * is polled at the bottom of the ladder, so one parked on an fd goes straight
 * there, while the same engine's idle exit afterwards walks all seven passes.
 * Counted, not timed. */
void
test_engine_with_fd_waiter_leaves_the_ladder(void)
{
    velo_scheduler_t *peer = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(peer);
    atomic_flag_clear(&peer->queue_lock);
    peer->global_sync_mutex = NULL;
    peer->global_work_cond = NULL;
    velo_worker_attach(peer);
    velo_worker_attach(g_sched);

    uint32_t own = (uint32_t)g_sched->header.task_id;
    uint32_t other = (uint32_t)peer->header.task_id;
    uint32_t span = (own > other ? own : other) + 1u;
    velo_engine_t *engine = velo_engine_create(g_sched, span, own);
    TEST_ASSERT_NOT_NULL(engine);

    int fds[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(fds));
    static fd_task_t t;
    memset(&t, 0, sizeof t);
    velo_task_header_init(&t.header, 'f', run_fd_wait);
    t.fd = fds[0];
    velo_scheduler_queue_task(g_sched, &t.header);
    velo_thread_t writer;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&writer, write_late, &fds[1]));

    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_RUNNING, velo_engine_tick(engine));
    TEST_ASSERT_TRUE(t.woke);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(g_sched));
    TEST_ASSERT_EQUAL_UINT32(0, engine->light_backoffs);

    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(engine));
    TEST_ASSERT_EQUAL_UINT32(7, engine->light_backoffs);

    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&writer));
    close(fds[0]);
    close(fds[1]);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(peer);
}

static atomic_bool g_nap_over;

static void *
notify_until_the_nap_ends(void *arg)
{
    while (!atomic_load(&g_nap_over)) {
        velo_thread_sleep_ns(1000000);
        velo_termination_notify((velo_scheduler_t *)arg);
    }
    return NULL;
}

/* A member's ladder nap ends on a notify, not on its timeout: that wake is
 * what a message to a parked owner rides. The notifier repeats, so a nap that
 * starts late still gets one; a plain sleep runs out the whole timeout. */
void
test_member_ladder_nap_ends_on_a_notify(void)
{
    velo_termination_t *group = velo_termination_create(1);
    TEST_ASSERT_NOT_NULL(group);
    TEST_ASSERT_TRUE(velo_termination_add(group, g_sched));
    atomic_store(&g_nap_over, false);
    velo_thread_t notifier;
    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn(&notifier, notify_until_the_nap_ends, g_sched));

    uint64_t start = velo_clock_now_ns();
    uint64_t nap_ns = 30000000000ull;
    engine_ladder_nap(g_engine, nap_ns);
    uint64_t elapsed = velo_clock_now_ns() - start;
    atomic_store(&g_nap_over, true);

    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&notifier));
    TEST_ASSERT_LESS_THAN_UINT64(nap_ns, elapsed);
    velo_termination_destroy(group);
}
#endif

void
test_engine_tick_with_task_returns_running(void)
{
    /* A permanently-yielding task keeps the queue non-empty after the quantum
     */
    test_task_t *t = make_task(run_yield);
    velo_scheduler_queue_task(g_sched, &t->header);

    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_RUNNING, velo_engine_tick(g_engine));

    /* Drain: swap to success and let the engine finish */
    t->header.run_fn = run_success;
    velo_engine_run(g_engine);
    velo_task_release(&t->header); /* the last reference — never a bare free
                                      (the closed #64 class) */
}

/* ========================================================================== */
/* velo_engine_run                                                            */
/* ========================================================================== */

void
test_engine_run_null_is_safe(void)
{
    velo_engine_run(NULL);
}

void
test_engine_run_completes_success_task(void)
{
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    velo_engine_run(g_engine);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    free(t);
}

/* ========================================================================== */
/* velo_engine_request_shutdown                                               */
/* ========================================================================== */

void
test_engine_request_shutdown_null_is_safe(void)
{
    velo_engine_request_shutdown(NULL);
}

void
test_engine_request_shutdown_sets_terminate(void)
{
    TEST_ASSERT_FALSE(g_engine->should_terminate);
    velo_engine_request_shutdown(g_engine);
    TEST_ASSERT_TRUE(g_engine->should_terminate);
}

void
test_engine_run_stops_on_shutdown_request(void)
{
    test_task_t *t = make_task(run_yield);
    velo_scheduler_queue_task(g_sched, &t->header);

    velo_engine_request_shutdown(g_engine);
    velo_engine_run(g_engine); /* must return immediately, not hang — if it
                                  hangs, ctest's default timeout fails the
                                  case; reaching here IS
                                  the pass. (TEST_PASS() stood here and is
                                  TEST_ABORT() — a longjmp that made every
                                  line below DEAD CODE, leaking the task the
                                  "manual cleanup" claimed to free; the ASan
                                  runtime tier measured it.) */

    /* Manual cleanup: task still in queue with refcount 2 */
    velo_engine_destroy(g_engine);
    g_engine = NULL;
    velo_scheduler_destroy(g_sched); /* ref_dec: 2 → 1, no free */
    g_sched = NULL;
    free(t);
    /* tearDown will safely call destroy(NULL) for both */
}

/* ========================================================================== */
/* velo_scheduler_steal                                                       */
/* ========================================================================== */

void
test_steal_null_victim_returns_null(void)
{
    TEST_ASSERT_NULL(velo_scheduler_steal(NULL));
}

void
test_steal_empty_queue_returns_null(void)
{
    TEST_ASSERT_NULL(velo_scheduler_steal(g_sched));
}

void
test_steal_single_task_returns_null(void)
{
    /* Must not steal the last task to avoid racing with the owner */
    test_task_t *t = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t->header);
    TEST_ASSERT_NULL(velo_scheduler_steal(g_sched));
    velo_scheduler_run(g_sched);
    free(t);
}

void
test_steal_two_tasks_steals_tail(void)
{
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);

    /* steal takes from the tail; t2 was enqueued last. make_task uses calloc
     * and does not call velo_task_header_init, so the priority BITS are 0 —
     * which the signed encoding decodes to VELO_PRIORITY_NORMAL (the whole
     * point of the signed model: a zeroed header sits mid-ladder, never in
     * the highest band). Both tasks live in NORMAL's ready list — indexed
     * by BAND_INDEX, since bands are signed and a raw band would index out
     * of the array. */
    velo_task_header_t *stolen = velo_scheduler_steal(g_sched);
    TEST_ASSERT_EQUAL_PTR(&t2->header, stolen);
    TEST_ASSERT_NULL(stolen->next);
    TEST_ASSERT_NULL(stolen->prev);
    TEST_ASSERT_EQUAL_PTR(
        &t1->header,
        g_sched->ready_bands[VELO_PRIORITY_BAND_INDEX(VELO_PRIORITY_NORMAL)]
            .next);
    TEST_ASSERT_EQUAL_size_t(
        1, atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    /* Balance queue_task's refcount on the stolen task, then free it */
    velo_task_release(&t2->header);
    free(t2);
    velo_scheduler_run(g_sched);
    free(t1);
}

void
test_steal_decrements_victim_count(void)
{
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    velo_scheduler_queue_task(g_sched, &t1->header);
    velo_scheduler_queue_task(g_sched, &t2->header);

    size_t before =
        atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed);
    velo_task_header_t *stolen = velo_scheduler_steal(g_sched);
    TEST_ASSERT_EQUAL_size_t(
        before - 1,
        atomic_load_explicit(&g_sched->ready_count, memory_order_relaxed));

    /* stolen = t2 (tail); balance its queue refcount and free it */
    velo_task_release(stolen);
    free(VELO_CONTAINER_OF(stolen, test_task_t, header));
    velo_scheduler_run(g_sched);
    free(t1);
}

/* ========================================================================== */
/* Bounded-probe stealing (scheduler-scale S2)                                */
/* ========================================================================== */

/* Twelve schedulers put the one loaded victim beyond a single attempt's
 * 8-probe budget on many rng draws; retried attempts of the random-start
 * ring walk must still find it (the liveness the bounded probe set
 * owes), and the hit must be recorded as the affinity victim. The test
 * drives the extracted attempt (engine_steal_bounded_probe) DIRECTLY,
 * exactly the 8 pre-sleep windows the tick grants: at the tick level the
 * Q2 full sweep also finds any loaded victim, so a tick-level assert
 * can no longer see a coverage bug in the rng/walk path (Q2's review
 * re-planted the dead rng — fixed start 0 — and the tick-level form
 * stayed green off the sweep's rescue; this form fails it).
 * Deterministic: the per-core xorshift seed is fixed, so a coverage bug
 * is a NULL after 8 attempts, not a flake. Single-threaded: the victims
 * are bare schedulers with no OS thread. */
void
test_bounded_probe_finds_far_victim_and_records_affinity(void)
{
    enum { CLUSTER = 12 };
    velo_scheduler_t *extra[CLUSTER - 1];
    for (int i = 0; i < CLUSTER - 1; i++) {
        extra[i] = velo_scheduler_create();
        atomic_flag_clear(&extra[i]->queue_lock);
        extra[i]->global_sync_mutex = NULL;
        extra[i]->global_work_cond = NULL;
        velo_worker_attach(extra[i]);
    }
    /* The probe space is INDICES [0, CLUSTER); ids are lowest-free-recycled
     * (scheduler.c), so a fresh per-test world lands at 0..CLUSTER-1. If a
     * future fixture change breaks that, fail here — BEFORE the engine and
     * the victim load exist, so the longjmp out leaks as little as
     * possible. */
    TEST_ASSERT_TRUE((uint32_t)g_sched->header.task_id < CLUSTER);
    TEST_ASSERT_TRUE((uint32_t)extra[CLUSTER - 2]->header.task_id < CLUSTER);

    /* g_sched (id 0 of this case's world) is the thief's root; its engine
     * from setUp is sized 1, so build one sized to the cluster. */
    uint32_t thief_id = (uint32_t)g_sched->header.task_id;
    velo_engine_t *engine = velo_engine_create(g_sched, CLUSTER, thief_id);
    TEST_ASSERT_NOT_NULL(engine);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, engine->steal_last_victim);

    /* Two tasks on ONE far victim — a one-task queue refuses stealing
     * (never take the owner's last task), so two make the tail stealable.
     * The LAST extra (the highest id in the cluster) on purpose: a broken
     * walk that never wraps, or an rng that never advances from a low
     * fixed start, misses the top lane and turns this test into a hang. */
    velo_scheduler_t *victim = extra[CLUSTER - 2];
    uint32_t victim_id = (uint32_t)victim->header.task_id;
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    velo_scheduler_queue_task(victim, &t1->header);
    velo_scheduler_queue_task(victim, &t2->header);

    velo_task_header_t *stolen = NULL;
    for (int attempt = 0; attempt < 8 && stolen == NULL; attempt++) {
        stolen = engine_steal_bounded_probe(engine);
    }
    TEST_ASSERT_NOT_NULL(stolen);

    /* The hit set the affinity probe; hand the loot to the thief's queue
     * exactly as the tick's call site does. */
    TEST_ASSERT_EQUAL_UINT32(victim_id, engine->steal_last_victim);
    velo_scheduler_queue_task(g_sched, stolen);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(g_sched));

    /* The stolen task (t2, the victim's tail) now runs on the thief. */
    velo_scheduler_run(g_sched);
    free(t2);
    velo_scheduler_run(victim);
    free(t1);

    velo_engine_destroy(engine);
    for (int i = 0; i < CLUSTER - 1; i++) {
        velo_scheduler_destroy(extra[i]); /* detach clears its registry slot */
    }
    /* Re-bind the thread to the fixture scheduler for the tests after us
     * (each attach above rebound tl_velo_this_thread_scheduler_id). */
    velo_worker_attach(g_sched);
}

/* The probe SET itself (the property the liveness pin above cannot see:
 * the review planted a wrap off-by-one and a dropped skip term and the
 * whole suite stayed green). Sweeps cluster size x self x start x skip
 * over the extracted walk and asserts: exactly K probes, every one
 * in-range, never self, never the skip peer, no duplicates — and for
 * num <= budget+1 with no skip, EVERY peer probed (the coverage that
 * today's participation assertions rest on). */
void
test_steal_ring_walk_probe_set(void)
{
    for (uint32_t num = 2; num <= 12; num++) {
        for (uint32_t self_id = 0; self_id < num; self_id++) {
            for (uint32_t start = 0; start < num; start++) {
                /* skip == num means "no skip" (UINT32_MAX in production —
                 * any non-index value behaves identically). */
                for (uint32_t skip = 0; skip <= num; skip++) {
                    uint32_t real_skip = (skip == num) ? UINT32_MAX : skip;
                    uint32_t peers = num - 1;
                    if (real_skip != UINT32_MAX && real_skip != self_id) {
                        peers--;
                    }
                    uint32_t budget = num - 1;
                    if (budget > VELO_CONFIG_STEAL_PROBE_BUDGET) {
                        budget = VELO_CONFIG_STEAL_PROBE_BUDGET;
                    }
                    uint32_t expect = (peers < budget) ? peers : budget;

                    uint32_t out[VELO_CONFIG_STEAL_PROBE_BUDGET];
                    uint32_t n = engine_steal_ring_walk(num, self_id, start,
                                                        real_skip, budget, out);
                    TEST_ASSERT_EQUAL_UINT32(expect, n);

                    bool seen[13] = {false};
                    for (uint32_t k = 0; k < n; k++) {
                        TEST_ASSERT_TRUE(out[k] < num);
                        TEST_ASSERT_TRUE(out[k] != self_id);
                        TEST_ASSERT_TRUE(out[k] != real_skip);
                        TEST_ASSERT_FALSE(seen[out[k]]); /* distinct */
                        seen[out[k]] = true;
                    }

                    /* Full coverage in the exact-reproduction regime. */
                    if (num <= VELO_CONFIG_STEAL_PROBE_BUDGET + 1 &&
                        real_skip == UINT32_MAX) {
                        for (uint32_t i = 0; i < num; i++) {
                            if (i != self_id) {
                                TEST_ASSERT_TRUE(seen[i]);
                            }
                        }
                    }
                }
            }
        }
    }
}

/* The STEAL-DOMAIN fence (scheduler-scale S4): victims live only in
 * [0, steal_domain). A loaded scheduler ABOVE the domain (a dedicated
 * extern scheduler) must never be stolen from — its queued extern jobs
 * are its own — and a DEDICATED engine (domain 0) must never steal at
 * all. The cond-less fixture makes the failed hunt terminate: the deep
 * sleep arm exits when global_work_cond is NULL, so an un-stolen victim
 * surfaces as IDLE, deterministically. */
void
test_steal_domain_fences_dedicated_schedulers(void)
{
    enum { CLUSTER = 4, ORDINARY = 2 };
    velo_scheduler_t *extra[CLUSTER - 1];
    for (int i = 0; i < CLUSTER - 1; i++) {
        extra[i] = velo_scheduler_create();
        atomic_flag_clear(&extra[i]->queue_lock);
        extra[i]->global_sync_mutex = NULL;
        extra[i]->global_work_cond = NULL;
        velo_worker_attach(extra[i]);
    }
    TEST_ASSERT_TRUE((uint32_t)g_sched->header.task_id < CLUSTER);
    TEST_ASSERT_TRUE((uint32_t)extra[CLUSTER - 2]->header.task_id < CLUSTER);
    /* The fence's own precondition: the "dedicated" victim really sits
     * ABOVE the steal domain. */
    TEST_ASSERT_TRUE((uint32_t)extra[CLUSTER - 2]->header.task_id >= ORDINARY);

    /* BACK TO THE THIEF'S OWN THREAD. The attach loop above rebound
     * tl_velo_this_thread_scheduler_id to the LAST extra scheduler, while
     * every velo_engine_tick below drives an engine rooted at g_sched -- so
     * each tick drained g_sched's inbound bus while claiming to be a different
     * scheduler. It reached no parked receiver today, which is the only reason
     * nothing caught it. */
    velo_worker_attach(g_sched);

    uint32_t thief_id = (uint32_t)g_sched->header.task_id;
    velo_engine_t *engine = velo_engine_create(g_sched, CLUSTER, thief_id);
    TEST_ASSERT_NOT_NULL(engine);
    /* Default: the whole cluster; the clamp holds the routing bound. */
    TEST_ASSERT_EQUAL_UINT32(CLUSTER, engine->steal_domain);
    velo_engine_set_steal_domain(engine, CLUSTER + 7);
    TEST_ASSERT_EQUAL_UINT32(CLUSTER, engine->steal_domain);
    velo_engine_set_steal_domain(engine, ORDINARY);

    /* Load the DEDICATED scheduler (index 3, above the domain). */
    velo_scheduler_t *dedicated = extra[CLUSTER - 2];
    test_task_t *d1 = make_task(run_success);
    test_task_t *d2 = make_task(run_success);
    velo_scheduler_queue_task(dedicated, &d1->header);
    velo_scheduler_queue_task(dedicated, &d2->header);

    /* The ordinary thief must NOT take it: the hunt fails and the
     * cond-less backoff exits IDLE, with the dedicated queue intact. */
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(engine));
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(g_sched));
    TEST_ASSERT_EQUAL_size_t(
        2, atomic_load_explicit(&dedicated->ready_count, memory_order_relaxed));

    /* A victim INSIDE the domain is stolen exactly as before. */
    test_task_t *o1 = make_task(run_success);
    test_task_t *o2 = make_task(run_success);
    velo_scheduler_queue_task(extra[0], &o1->header);
    velo_scheduler_queue_task(extra[0], &o2->header);
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_RUNNING, velo_engine_tick(engine));
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(g_sched));

    /* A DEDICATED engine (domain 0) never steals, whatever is loaded. */
    velo_engine_t *ded_engine = velo_engine_create(
        dedicated, CLUSTER, (uint32_t)dedicated->header.task_id);
    TEST_ASSERT_NOT_NULL(ded_engine);
    velo_engine_set_steal_domain(ded_engine, 0);
    /* This engine's root is `dedicated`, so its tick belongs to THAT
     * scheduler's thread -- the binding follows the engine being driven, not
     * the test. */
    velo_worker_attach(dedicated);
    /* extra[0] still holds o1; give it a second task so it is stealable
     * by ANY engine allowed to. */
    test_task_t *o3 = make_task(run_success);
    velo_scheduler_queue_task(extra[0], &o3->header);
    /* The dedicated engine's own queue has d1/d2, so its tick RUNS them
     * rather than hunting; drain them first to force the hunt. */
    velo_scheduler_run(dedicated);
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, velo_engine_tick(ded_engine));
    velo_worker_attach(g_sched); /* back for the teardown drive below */
    TEST_ASSERT_EQUAL_size_t(
        2, atomic_load_explicit(&extra[0]->ready_count, memory_order_relaxed));

    /* Teardown: run everything left where it sits, then free. */
    velo_scheduler_run(g_sched);
    velo_scheduler_run(extra[0]);
    free(d1);
    free(d2);
    free(o1);
    free(o2);
    free(o3);
    velo_engine_destroy(ded_engine);
    velo_engine_destroy(engine);
    for (int i = 0; i < CLUSTER - 1; i++) {
        velo_scheduler_destroy(extra[i]);
    }
    velo_worker_attach(g_sched);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

/* THE Q2 FULL-SWEEP FALLBACK, pinned at the helper: exhaustiveness (any
 * loaded in-domain lane is found) and the domain-0 fence. Victim at the
 * TOP lane so a bounded walk shape cannot satisfy it by accident. The
 * WIRING (the == 8 deep-sleep-boundary trigger) has its own pin below —
 * test_full_sweep_wired_at_deep_sleep_boundary — at a cluster size
 * where the bounded walk provably cannot reach the victim. */
void
test_full_sweep_finds_any_backlog(void)
{
    enum { CLUSTER = 12 };
    velo_scheduler_t *extra[CLUSTER - 1];
    for (int i = 0; i < CLUSTER - 1; i++) {
        extra[i] = velo_scheduler_create();
        atomic_flag_clear(&extra[i]->queue_lock);
        extra[i]->global_sync_mutex = NULL;
        extra[i]->global_work_cond = NULL;
        velo_worker_attach(extra[i]);
    }
    TEST_ASSERT_TRUE((uint32_t)g_sched->header.task_id < CLUSTER);
    TEST_ASSERT_TRUE((uint32_t)extra[CLUSTER - 2]->header.task_id < CLUSTER);

    velo_engine_t *engine =
        velo_engine_create(g_sched, CLUSTER, (uint32_t)g_sched->header.task_id);
    TEST_ASSERT_NOT_NULL(engine);

    velo_scheduler_t *victim = extra[CLUSTER - 2];
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    velo_scheduler_queue_task(victim, &t1->header);
    velo_scheduler_queue_task(victim, &t2->header);

    velo_task_header_t *swept = engine_steal_full_sweep(engine);
    TEST_ASSERT_NOT_NULL(swept);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)victim->header.task_id,
                             engine->steal_last_victim);
    /* swept = t2 (steal takes the tail) — the free() below and the later
     * free(t1) are disjoint ONLY because of this; assert it so a change
     * at the steal end becomes a failed assert, not a double free. */
    TEST_ASSERT_EQUAL_PTR(&t2->header, swept);
    velo_task_release(swept);
    free(VELO_CONTAINER_OF(swept, test_task_t, header));

    /* A DEDICATED engine (domain 0) sweeps nothing, whatever is loaded. */
    velo_engine_set_steal_domain(engine, 0);
    TEST_ASSERT_NULL(engine_steal_full_sweep(engine));

    velo_scheduler_run(victim);
    free(t1);
    velo_engine_destroy(engine);
    for (int i = 0; i < CLUSTER - 1; i++) {
        velo_scheduler_destroy(extra[i]);
    }
    velo_worker_attach(g_sched);
}

/* THE Q2 WIRING pin: the sweep must fire at the deep-sleep boundary
 * (steal_attempts == 8), deterministically discriminated from the
 * retrying bounded walk. 80 cond-less schedulers: the tick grants 8
 * pre-sleep windows of at most 8 probes each — 64 < 79 peers — so
 * REPLAYING those windows with the SAME extracted walk from the
 * engine's own seed provably yields a peer NONE of them touches. Load
 * only that peer: the bounded attempts cannot find it, so RUNNING can
 * come only from the sweep. Neutering the wiring, or moving the trigger
 * to == 9, exits IDLE off the cond-less fixture (Expected 0 Was 1).
 * Only the three-line xorshift is duplicated here; the probe set comes
 * from the production helper. */
void
test_full_sweep_wired_at_deep_sleep_boundary(void)
{
    enum { CLUSTER = 80 };
    velo_scheduler_t *extra[CLUSTER - 1];
    for (int i = 0; i < CLUSTER - 1; i++) {
        extra[i] = velo_scheduler_create();
        atomic_flag_clear(&extra[i]->queue_lock);
        extra[i]->global_sync_mutex = NULL;
        extra[i]->global_work_cond = NULL;
        velo_worker_attach(extra[i]);
    }
    TEST_ASSERT_TRUE((uint32_t)g_sched->header.task_id < CLUSTER);
    TEST_ASSERT_TRUE((uint32_t)extra[CLUSTER - 2]->header.task_id < CLUSTER);

    /* BACK TO THE THIEF'S OWN THREAD: the attach loop above left
     * tl_velo_this_thread_scheduler_id on the last extra scheduler, while
     * every tick below drives an engine rooted at g_sched. */
    velo_worker_attach(g_sched);

    uint32_t thief_id = (uint32_t)g_sched->header.task_id;
    velo_engine_t *engine = velo_engine_create(g_sched, CLUSTER, thief_id);
    TEST_ASSERT_NOT_NULL(engine);

    /* Replay the 8 pre-sleep windows and pick an unprobed peer. */
    bool covered[CLUSTER] = {false};
    uint64_t x = engine->steal_rng;
    for (int a = 0; a < 8; a++) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        uint32_t probe[VELO_CONFIG_STEAL_PROBE_BUDGET];
        uint32_t n = engine_steal_ring_walk(
            CLUSTER, thief_id, (uint32_t)(x % CLUSTER), UINT32_MAX,
            VELO_CONFIG_STEAL_PROBE_BUDGET, probe);
        for (uint32_t k = 0; k < n; k++) {
            covered[probe[k]] = true;
        }
    }
    uint32_t unprobed = UINT32_MAX;
    for (uint32_t i = 0; i < CLUSTER; i++) {
        if (i != thief_id && !covered[i]) {
            unprobed = i;
            break;
        }
    }
    TEST_ASSERT_TRUE(unprobed < CLUSTER);
    velo_scheduler_t *victim = NULL;
    for (int i = 0; i < CLUSTER - 1; i++) {
        if ((uint32_t)extra[i]->header.task_id == unprobed) {
            victim = extra[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(victim);

    /* Two tasks so the tail is stealable (never take the last task). */
    test_task_t *t1 = make_task(run_success);
    test_task_t *t2 = make_task(run_success);
    velo_scheduler_queue_task(victim, &t1->header);
    velo_scheduler_queue_task(victim, &t2->header);

    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_RUNNING, velo_engine_tick(engine));
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(g_sched));
    TEST_ASSERT_EQUAL_UINT32(unprobed, engine->steal_last_victim);

    /* The sweep took t2 (the tail) onto the thief; t1 stays home. */
    velo_scheduler_run(g_sched);
    free(t2);
    velo_scheduler_run(victim);
    free(t1);

    velo_engine_destroy(engine);
    for (int i = 0; i < CLUSTER - 1; i++) {
        velo_scheduler_destroy(extra[i]);
    }
    velo_worker_attach(g_sched);
}

/* THE WAKE-ALL ANCHOR pin (scheduler-scale Q3): the broadcast must reach
 * a pair that does NOT hang off g_velo_schedulers[0] — in the run_cluster
 * boot the ordinary schedulers are deliberately pairless, so an index-0
 * anchor broadcasts into nothing and every parked dedicated engine
 * sleeps through shutdown (system-level plant: 20/20 hang). Fixture:
 * g_sched at index 0 PAIRLESS, an extra scheduler at index 1 holding the
 * pair, and a real waiter thread committed to cond_wait before wake_all
 * runs (the waiter holds the mutex from the waiting-stamp until
 * cond_wait's atomic release, so once the stamp is visible AND wake_all
 * acquires the mutex, the waiter is provably inside the wait — no lost-
 * wakeup window). Failure mode is a deterministic hang (ctest timeout),
 * not a flake: with the anchor wrong the broadcast provably never
 * happens. */
static velo_mutex_t *g_wake_mutex;
static velo_cond_t *g_wake_cond;
static atomic_bool g_wake_flag;
static atomic_bool g_wake_waiting;

static void *
wake_waiter_main(void *arg)
{
    (void)arg;
    velo_mutex_lock(g_wake_mutex);
    atomic_store(&g_wake_waiting, true);
    while (!atomic_load(&g_wake_flag)) {
        velo_cond_wait(g_wake_cond, g_wake_mutex);
    }
    velo_mutex_unlock(g_wake_mutex);
    return NULL;
}

void
test_wake_all_anchors_on_first_pair_holder(void)
{
    /* The anchor property under test NEEDS index 0 pairless and the pair
     * at a higher index; fail the fixture premise loudly if id recycling
     * ever changes. */
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)g_sched->header.task_id);
    velo_scheduler_t *holder = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(holder);
    TEST_ASSERT_EQUAL_UINT32(1u, (uint32_t)holder->header.task_id);
    velo_worker_attach(holder);

    g_wake_mutex = velo_mutex_create();
    g_wake_cond = velo_cond_create();
    TEST_ASSERT_NOT_NULL(g_wake_mutex);
    TEST_ASSERT_NOT_NULL(g_wake_cond);
    velo_scheduler_set_sync(holder, g_wake_mutex, g_wake_cond);
    atomic_store(&g_wake_flag, false);
    atomic_store(&g_wake_waiting, false);

    velo_thread_t waiter;
    TEST_ASSERT_EQUAL_INT(0,
                          velo_thread_spawn(&waiter, wake_waiter_main, NULL));
    while (!atomic_load(&g_wake_waiting)) {
        velo_thread_yield();
    }
    atomic_store(&g_wake_flag, true);
    velo_scheduler_wake_all();
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&waiter));

    velo_scheduler_destroy(holder);
    velo_mutex_destroy(g_wake_mutex);
    velo_cond_destroy(g_wake_cond);
    g_wake_mutex = NULL;
    g_wake_cond = NULL;
    velo_worker_attach(g_sched);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_sets_running_flag);
    RUN_TEST(test_engine_uptime_ns_increases_after_init);
    RUN_TEST(test_log_set_destination_stdout);
    RUN_TEST(test_log_level_debug);
    RUN_TEST(test_log_level_info);
    RUN_TEST(test_log_level_warning);
    RUN_TEST(test_log_level_error);
    RUN_TEST(test_log_level_critical);
    RUN_TEST(test_log_level_fatal);
    RUN_TEST(test_log_level_unknown_defaults_to_info);
    RUN_TEST(test_shutdown_clears_running_flag);

    RUN_TEST(test_engine_create_null_scheduler_returns_null);
    RUN_TEST(test_engine_create_returns_non_null);
    RUN_TEST(test_engine_create_initial_state);

    RUN_TEST(test_engine_destroy_null_is_safe);

    RUN_TEST(test_engine_tick_null_returns_idle);
    RUN_TEST(test_engine_tick_terminated_returns_idle);
    RUN_TEST(test_engine_tick_increments_telemetry);
    RUN_TEST(test_engine_tick_empty_single_core_returns_idle);
    RUN_TEST(test_lone_engine_idle_exit_takes_no_light_backoff);
    RUN_TEST(test_peered_engine_idle_exit_keeps_light_backoff);
#if !defined(_WIN32)
    RUN_TEST(test_engine_with_fd_waiter_leaves_the_ladder);
    RUN_TEST(test_member_ladder_nap_ends_on_a_notify);
#endif
    RUN_TEST(test_engine_tick_with_task_returns_running);

    RUN_TEST(test_engine_run_null_is_safe);
    RUN_TEST(test_engine_run_completes_success_task);

    RUN_TEST(test_engine_request_shutdown_null_is_safe);
    RUN_TEST(test_engine_request_shutdown_sets_terminate);
    RUN_TEST(test_engine_run_stops_on_shutdown_request);

    RUN_TEST(test_steal_null_victim_returns_null);
    RUN_TEST(test_steal_empty_queue_returns_null);
    RUN_TEST(test_steal_single_task_returns_null);
    RUN_TEST(test_steal_two_tasks_steals_tail);
    RUN_TEST(test_steal_decrements_victim_count);
    RUN_TEST(test_bounded_probe_finds_far_victim_and_records_affinity);
    RUN_TEST(test_steal_ring_walk_probe_set);
    RUN_TEST(test_steal_domain_fences_dedicated_schedulers);
    RUN_TEST(test_full_sweep_finds_any_backlog);
    RUN_TEST(test_full_sweep_wired_at_deep_sleep_boundary);
    RUN_TEST(test_wake_all_anchors_on_first_pair_holder);

    return UNITY_END();
}
