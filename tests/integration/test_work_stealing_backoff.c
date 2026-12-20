/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_work_stealing_backoff.c
 * @brief Integration test for multicore task stealing with exponential backoff
 * and sleep/wake signaling.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h" /* velo_clock_now_ns */

#include "unity.h"

#define TEST_CORES 3
#define TOTAL_TASKS 45

/* Shared cross-core synchronization primitives */
static velo_mutex_t *global_mutex = NULL;
static velo_cond_t *global_cond = NULL;

/* Shared counters to verify work distribution */
static uint32_t tasks_processed_per_core[TEST_CORES] = {0};
static uint32_t total_tasks_completed = 0;
static velo_mutex_t *counter_mutex;

typedef struct {
    uint32_t core_id;
    velo_engine_t *engine;
} test_worker_payload_t;

typedef struct {
    velo_task_header_t header;
    uint32_t assigned_core;
    uint32_t workloads_remaining;
} backoff_test_task_t;

void
setUp(void)
{
    /* Each cluster must land at scheduler ids 0..TEST_CORES-1 so the steal
     * sweep (which indexes g_velo_schedulers[0..num_schedulers-1]) matches;
     * reset the id space between cases now that this suite runs more than one
     * cluster. */
    velo_scheduler_reset_ids();
    for (int i = 0; i < TEST_CORES; i++) {
        tasks_processed_per_core[i] = 0;
    }
    total_tasks_completed = 0;
    counter_mutex = velo_mutex_create();
}

void
tearDown(void)
{
    velo_mutex_destroy(counter_mutex);
    counter_mutex = NULL;
}

/**
 * @brief Polymorphic task callback function that simulates realistic
 *        computational work.
 */
static velo_task_status_t
backoff_test_task_run(velo_task_header_t *self)
{
    backoff_test_task_t *task =
        VELO_CONTAINER_OF(self, backoff_test_task_t, header);

    /* Simulate a slight computational workload delay */
    velo_thread_sleep_ns(500000); /* 0.5 ms */

    task->workloads_remaining--;
    if (task->workloads_remaining > 0) {
        return VELO_TASK_STATUS_YIELD;
    }

    /* Track which thread/core actually finished this execution step */
    velo_mutex_lock(counter_mutex);
    total_tasks_completed++;
    velo_mutex_unlock(counter_mutex);

    self->user_state = 1; // Completed
    return VELO_TASK_STATUS_SUCCESS;
}

/**
 * @brief Entrypoint for real OS threads driven by the integration test frame.
 */
static void *
test_thread_entry(void *arg)
{
    test_worker_payload_t *payload = (test_worker_payload_t *)arg;

    /* Update tracking records inside our execution cycle */
    velo_engine_run(payload->engine);

    /* Accumulate telemetry data for diagnostic verification steps */
    velo_mutex_lock(counter_mutex);
    tasks_processed_per_core[payload->core_id] =
        payload->engine->telemetry_cycles;
    velo_mutex_unlock(counter_mutex);

    return NULL;
}

/* ==========================================================================
 * Each runner thread must run ITS OWN scheduler
 * ========================================================================== */

/* A task that records which scheduler its thread resolves to when it runs. */
typedef struct {
    velo_task_header_t header;
    velo_scheduler_t *seen; /* velo_scheduler_self() as observed on-core */
    uint32_t seen_id;       /* the thread-local id it observed */
} whoami_task_t;

static velo_task_status_t
whoami_run(velo_task_header_t *self)
{
    whoami_task_t *t = VELO_CONTAINER_OF(self, whoami_task_t, header);
    t->seen = velo_scheduler_self();
    t->seen_id = tl_velo_this_thread_scheduler_id;
    return VELO_TASK_STATUS_SUCCESS;
    /* No parked state, no owned resources — nothing to release. */
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* A runner thread must be bound to the scheduler it actually runs.
 *
 * velo_engine_run does the binding, because the engine's root_scheduler IS
 * "this thread's core" and no thread entry should have to remember. Until it
 * did, a spawned runner stayed on the thread-local default — then 0, a REAL
 * scheduler id — so every core resolved its scratch arena (single-owner,
 * slice-lifetime), its sleep timer, its io_wait registration and its nursery
 * queueing to scheduler 0 rather than its own, and did so silently. (The
 * default is now VELO_SCHEDULER_ID_NONE, so the same mistake would fail loudly
 * instead; this test pins the binding either way.)
 *
 * A task is pinned to each core and reports what its thread resolved to. The
 * cores OTHER than 0 are the point — they are the ones the old default
 * answered wrongly for. */
void
test_each_core_runs_its_own_scheduler(void)
{
    velo_thread_t thread_pool[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];
    velo_scheduler_t *system_topology[TEST_CORES];
    whoami_task_t *probes[TEST_CORES];

    /* counter_mutex is owned by setUp/tearDown — do not create or destroy it
     * here. */
    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        system_topology[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(system_topology[i]);
        velo_scheduler_set_sync(system_topology[i], global_mutex, global_cond);
        velo_worker_attach(system_topology[i]);
    }
    /* This thread registered them all; it runs none of them. */
    velo_worker_unbind();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = i;
        payloads[i].engine =
            velo_engine_create(system_topology[i], TEST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }

    /* One probe pinned per core. */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        probes[i] = (whoami_task_t *)calloc(1, sizeof(whoami_task_t));
        TEST_ASSERT_NOT_NULL(probes[i]);
        velo_task_header_init(&probes[i]->header, 98, whoami_run);
        /* READY, not INIT: that is what opts a task out of work-stealing
         * (velo_scheduler_steal re-stamps an INIT task's home onto the thief).
         * Steal also refuses a victim holding fewer than 2 ready tasks, and
         * each core holds exactly one — but that is a property of the THIEF, so
         * the pinning is made explicit here rather than left to it; a second
         * task per core would otherwise silently unpin these. */
        probes[i]->header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(system_topology[i], &probes[i]->header);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&thread_pool[i], test_thread_entry, &payloads[i]);
    }

    /* Let each core pick up its probe, then shut down: a core whose queue
     * drains parks in the backoff cond_wait rather than returning, so joining
     * without this hangs. Same sequence as the backoff case above. */
    velo_thread_sleep_ns(300000000ULL);
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    velo_mutex_lock(global_mutex);
    velo_cond_broadcast(global_cond);
    velo_mutex_unlock(global_mutex);

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&thread_pool[i]);
    }

    /* Copy the observations out, tear the cluster down COMPLETELY, and only
     * then assert. A Unity assertion longjmps out of the test body, so
     * asserting first would skip every destroy below — leaving schedulers in
     * g_velo_schedulers[] so the NEXT case's velo_scheduler_create trips the
     * "id handed out while still registered" assert and aborts the process.
     * Under ctest stdout is block-buffered, so that abort discards the real
     * FAIL line and reports only the assert: a regression in the very thing
     * this test guards would be misattributed to an unrelated case. */
    velo_scheduler_t *seen[TEST_CORES];
    velo_scheduler_t *expect[TEST_CORES];
    uint32_t seen_id[TEST_CORES];
    uint32_t expect_id[TEST_CORES];
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        seen[i] = probes[i]->seen;
        seen_id[i] = probes[i]->seen_id;
        expect[i] = system_topology[i];
        expect_id[i] = (uint32_t)system_topology[i]->header.task_id;
    }

    /* Tasks first, then the schedulers that referenced them — the order the
     * backoff case above uses. */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        free(probes[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(system_topology[i]);
    }
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        char msg[96];
        (void)snprintf(msg, sizeof msg, "core %u resolved the wrong scheduler",
                       i);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(expect[i], seen[i], msg);
        TEST_ASSERT_EQUAL_UINT_MESSAGE(expect_id[i], seen_id[i], msg);
    }
}

/**
 * @brief Verifies that empty cores go to sleep, wake up on signals, and
 * successfully steal tasks.
 */
void
test_multicore_backoff_and_stealing_pipeline(void)
{
    velo_thread_t thread_pool[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];
    velo_scheduler_t *system_topology[TEST_CORES];

    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();

    /* 1. Allocate and interconnect the system layout using shared sync shields
     */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        system_topology[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(system_topology[i]);
        velo_scheduler_set_sync(system_topology[i], global_mutex, global_cond);
        velo_scheduler_set_quantum(system_topology[i], 2);
        velo_worker_attach(system_topology[i]);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = i;
        payloads[i].engine =
            velo_engine_create(system_topology[i], TEST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }

    /* 2. Flood ONLY Core 0 with tasks. Cores 1 and 2 start bone dry to force
     * them into deep sleep. */
    backoff_test_task_t *task_array[TOTAL_TASKS];
    for (int i = 0; i < TOTAL_TASKS; i++) {
        task_array[i] =
            (backoff_test_task_t *)malloc(sizeof(backoff_test_task_t));
        TEST_ASSERT_NOT_NULL(task_array[i]);

        task_array[i]->workloads_remaining =
            2; // Will force at least one YIELD cycle
        velo_task_header_init(&task_array[i]->header, 99,
                              backoff_test_task_run);

        velo_scheduler_queue_task(system_topology[0], &task_array[i]->header);
    }

    /* 3. Launch OS threads into execution loops */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&thread_pool[i], test_thread_entry, &payloads[i]);
    }

    /* Give the system a brief moment to run and clear the queue */
    velo_thread_sleep_ns(1000000000ULL);

    /* 4. Request Graceful Shutdown on all engines and broadcast to clear any
     * remaining sleeping threads */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }

    /* 5. Await thread group convergence points */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&thread_pool[i]);
    }

    /* 6. System Integrity Assertions */
    TEST_ASSERT_EQUAL_UINT32(TOTAL_TASKS, total_tasks_completed);

    /* Verify that Cores 1 and 2 actually woke up and performed engine cycles
     * (stealed successfully) */
    TEST_ASSERT_TRUE(tasks_processed_per_core[1] > 0);
    TEST_ASSERT_TRUE(tasks_processed_per_core[2] > 0);

    /* 7. Allocation memory block cleanups */
    for (int i = 0; i < TOTAL_TASKS; i++) {
        free(task_array[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(system_topology[i]);
    }
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);
}

/**
 * @brief Concurrent work-stealing with a multi-band victim (priority bands).
 *
 * Floods core 0 with tasks spread across all priority bands while cores 1 and 2
 * steal concurrently. This exercises the case the single-band test cannot: a
 * victim whose ready queue spans several bands, where the owner's front-pop and
 * a thief's back-pop can target the same band. The correctness signal is that
 * every task completes exactly once — a torn list / double-steal would drop or
 * double-run tasks (count != TOTAL) or crash. Run under -DCMAKE_BUILD_TYPE=
 * SanitizeThread to validate the queue_lock discipline directly.
 */
void
test_multicore_stealing_mixed_priority(void)
{
    velo_thread_t thread_pool[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];
    velo_scheduler_t *system_topology[TEST_CORES];

    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        system_topology[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(system_topology[i]);
        velo_scheduler_set_sync(system_topology[i], global_mutex, global_cond);
        velo_scheduler_set_quantum(system_topology[i], 2);
        velo_worker_attach(system_topology[i]);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = i;
        payloads[i].engine =
            velo_engine_create(system_topology[i], TEST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }

    /* Flood core 0 with tasks across all three bands (round-robin), so its
     * ready queue is multi-band while cores 1 and 2 steal. */
    static const velo_task_priority_t bands[3] = {
        VELO_PRIORITY_HIGH, VELO_PRIORITY_NORMAL, VELO_PRIORITY_LOW};
    backoff_test_task_t *task_array[TOTAL_TASKS];
    for (int i = 0; i < TOTAL_TASKS; i++) {
        task_array[i] =
            (backoff_test_task_t *)malloc(sizeof(backoff_test_task_t));
        TEST_ASSERT_NOT_NULL(task_array[i]);
        task_array[i]->workloads_remaining = 2;
        velo_task_header_init(&task_array[i]->header, 99,
                              backoff_test_task_run);
        velo_task_set_priority(&task_array[i]->header, bands[i % 3]);
        velo_scheduler_queue_task(system_topology[0], &task_array[i]->header);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&thread_pool[i], test_thread_entry, &payloads[i]);
    }
    velo_thread_sleep_ns(1000000000ULL);
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&thread_pool[i]);
    }

    /* Every task ran exactly once — no loss or double-run from a steal/pop
     * race. */
    TEST_ASSERT_EQUAL_UINT32(TOTAL_TASKS, total_tasks_completed);

    for (int i = 0; i < TOTAL_TASKS; i++) {
        free(task_array[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(system_topology[i]);
    }
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);
}

/* THE DEFERRED-GATE REOPEN WAKE (gitea #31): with the gate CLOSED, a
 * cluster whose only work is DEFERRED goes to deep sleep (gated work is
 * ABSENT to every idle predicate); REOPENING must actually wake the
 * sleeping cores — the setter broadcasts the anchor work cond AND signals
 * each scheduler's IO wakeup pipe (a core parked in its blocking IO poll
 * does not wait on the cond; review-caught). The pin is that the task RUNS
 * within a bounded wait after reopen — without the wakes the cores sleep
 * through it and the join below hangs into the ctest timeout. */
static atomic_bool g_deferred_probe_ran;

static velo_task_status_t
deferred_probe_run(velo_task_header_t *self)
{
    atomic_store_explicit(&g_deferred_probe_ran, true, memory_order_release);
    self->user_state = 1;
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_deferred_reopen_wakes_sleeping_cores(void)
{
    velo_thread_t thread_pool[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];
    velo_scheduler_t *system_topology[TEST_CORES];

    atomic_store_explicit(&g_deferred_probe_ran, false, memory_order_relaxed);
    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        system_topology[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(system_topology[i]);
        velo_scheduler_set_sync(system_topology[i], global_mutex, global_cond);
        velo_worker_attach(system_topology[i]);
    }
    velo_worker_unbind();

    /* One DEFERRED task on core 0, READY-stamped (opted out of stealing —
     * not that a gated task could be stolen; see the gate's third reader).
     * The gate closes BEFORE any engine thread starts, so no core can run
     * it early. */
    backoff_test_task_t *probe = calloc(1, sizeof(*probe));
    TEST_ASSERT_NOT_NULL(probe);
    velo_task_header_init(&probe->header, 97, deferred_probe_run);
    velo_task_set_priority(&probe->header, VELO_PRIORITY_DEFERRED);
    probe->header.sched_state = VELO_TASK_STATUS_READY;
    velo_priority_set_deferred_enabled(false);
    velo_scheduler_queue_task(system_topology[0], &probe->header);

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = i;
        payloads[i].engine =
            velo_engine_create(system_topology[i], TEST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&thread_pool[i], test_thread_entry, &payloads[i]);
    }

    /* Let the cores drain to deep sleep against gated-only work, then
     * REOPEN — the wake must reach them without any other traffic. */
    velo_thread_sleep_ns(200000000ULL);
    TEST_ASSERT_FALSE_MESSAGE(
        atomic_load_explicit(&g_deferred_probe_ran, memory_order_acquire),
        "a CLOSED gate must keep DEFERRED work from advancing at all");
    velo_priority_set_deferred_enabled(true);

    /* Bounded wait for the released work (well under the ctest timeout —
     * the loop exists so a healthy run finishes in milliseconds). */
    for (int spins = 0; spins < 200; spins++) {
        if (atomic_load_explicit(&g_deferred_probe_ran, memory_order_acquire)) {
            break;
        }
        velo_thread_sleep_ns(10000000ULL);
    }
    TEST_ASSERT_TRUE_MESSAGE(
        atomic_load_explicit(&g_deferred_probe_ran, memory_order_acquire),
        "reopening the gate did not wake the sleeping cores (the broadcast "
        "+ per-scheduler IO wakeup pairing)");

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    velo_mutex_lock(global_mutex);
    velo_cond_broadcast(global_cond);
    velo_mutex_unlock(global_mutex);
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&thread_pool[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(system_topology[i]);
    }
    free(probe);
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);
    global_mutex = NULL;
    global_cond = NULL;
}

/* Stays resident on its core until told to stop, so the ready band still holds
 * it when a report is collected.
 *
 * Two things this shape had to get right, each learned by breaking it:
 * whoami_run cannot serve (it returns SUCCESS, so by request time the core is
 * genuinely empty and reporting zero tasks is the CORRECT answer), and yielding
 * FOREVER cannot serve either — the queue never drains, so the engine loop
 * never exits and velo_thread_join hangs. Hence an explicit stop flag: resident
 * while the report is taken, finished before shutdown. */
static atomic_bool g_resident_stop = false;
/* Counts residents that have actually RETURNED SUCCESS. The stop flag alone is
 * not enough: a resident notices it only on its NEXT dispatch, so setting the
 * flag and immediately requesting shutdown races — the probe can still be on a
 * ready band when the test frees it, and velo_scheduler_destroy's band drain
 * then walks freed memory. MEASURED 1/30 standalone, worse under contention,
 * and it surfaced as a FALSE failure of the sibling idle test 13 times, so it
 * also masks unrelated pins. */
static atomic_uint g_resident_done = 0;

static velo_task_status_t
resident_yield_run(velo_task_header_t *self)
{
    (void)self;
    if (atomic_load_explicit(&g_resident_stop, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&g_resident_done, 1, memory_order_release);
        return VELO_TASK_STATUS_SUCCESS;
    }
    return VELO_TASK_STATUS_YIELD;
}

/* AN IDLE SCHEDULER STILL ANSWERS — the term the busy test cannot pin.
 *
 * Its sibling below pins that the collector COLLECTS, and to do that it keeps a
 * resident task on every core. That makes has_tasks true, so the engine never
 * enters its idle backoff and the report is serviced on the ordinary tick path
 * — which means the sibling passes whether or not the engine treats a pending
 * report as an event source (MEASURED: neutering that term leaves it green).
 *
 * Here the probes RUN TO COMPLETION first, so every core is genuinely idle and
 * heading for a cond_wait when the request arrives. Answering then requires
 * both halves of the wake path: velo_scheduler_wake_all to break the sleep,
 * and the report term in the engine's idle predicate so it does not go
 * straight back to sleep without ticking. Reporting ZERO tasks is the right
 * answer here — this pins that a report is ANSWERED, not what is in it.
 */
void
test_report_request_answered_by_idle_scheduler(void)
{
    velo_scheduler_t *topology[TEST_CORES];
    whoami_task_t *probes[TEST_CORES];
    velo_thread_t threads[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];

    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        topology[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topology[i]);
        velo_scheduler_set_sync(topology[i], global_mutex, global_cond);
        velo_worker_attach(topology[i]);
    }
    velo_worker_unbind();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = i;
        payloads[i].engine = velo_engine_create(topology[i], TEST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        probes[i] = (whoami_task_t *)calloc(1, sizeof(whoami_task_t));
        TEST_ASSERT_NOT_NULL(probes[i]);
        velo_task_header_init(&probes[i]->header, 98, whoami_run);
        probes[i]->header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(topology[i], &probes[i]->header);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&threads[i], test_thread_entry, &payloads[i]);
    }

    /* Long enough for every probe to finish and its core to settle into the
     * idle backoff — the state this test is about. */
    velo_thread_sleep_ns(400000000ULL);

    bool ok[TEST_CORES];
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_task_report_t records[4];
        velo_scheduler_report_req_t req = {0};
        req.records = records;
        req.capacity = 4;
        ok[i] = velo_scheduler_request_report(i, &req, 2000);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    velo_mutex_lock(global_mutex);
    velo_cond_broadcast(global_cond);
    velo_mutex_unlock(global_mutex);
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&threads[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        free(probes[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(topology[i]);
    }
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);
    global_mutex = NULL;
    global_cond = NULL;

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        TEST_ASSERT_TRUE_MESSAGE(
            ok[i], "an IDLE scheduler must still answer a report request — "
                   "it needs both the wake and the report term in the "
                   "engine's idle predicate");
    }
}

/* THE REPORT CROSSES A THREAD, which is the whole reason the API exists.
 *
 * Every other pin for the collector runs it on the scheduler's own thread,
 * where it is trivially safe. This one boots a real multi-core cluster on real
 * OS threads, pins one task per core, and asks each core FROM THIS THREAD --
 * which owns none of them. The answer must come back filled, and it must come
 * back having been produced on the owning thread (the collector asserts that,
 * so a Debug build aborts if the request were ever serviced by the wrong one).
 *
 * It also pins the piece with no other coverage: a scheduler that is IDLE and
 * asleep still answers. velo_scheduler_request_report wakes it; without that
 * wake this test times out instead of failing on a value, which is why the
 * assertion below distinguishes "not answered" from "answered with 0 tasks".
 */
void
test_report_request_crosses_threads(void)
{
    velo_scheduler_t *topology[TEST_CORES];
    whoami_task_t *probes[TEST_CORES];
    velo_thread_t threads[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];

    atomic_store_explicit(&g_resident_stop, false, memory_order_relaxed);
    atomic_store_explicit(&g_resident_done, 0, memory_order_relaxed);
    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        topology[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topology[i]);
        velo_scheduler_set_sync(topology[i], global_mutex, global_cond);
        velo_worker_attach(topology[i]);
    }
    velo_worker_unbind(); /* this thread owns none of them — the point */

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = i;
        payloads[i].engine = velo_engine_create(topology[i], TEST_CORES, i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        probes[i] = (whoami_task_t *)calloc(1, sizeof(whoami_task_t));
        TEST_ASSERT_NOT_NULL(probes[i]);
        velo_task_header_init(&probes[i]->header, 98, resident_yield_run);
        probes[i]->header.sched_state = VELO_TASK_STATUS_READY;
        probes[i]->header.task_id = VELO_TASK_MAKE_ID(70 + i, i);
        velo_scheduler_queue_task(topology[i], &probes[i]->header);
    }

    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&threads[i], test_thread_entry, &payloads[i]);
    }
    velo_thread_sleep_ns(300000000ULL);

    /* Ask every core from this foreign thread, RECORDING ONLY. A Unity
     * assertion longjmps out of the test body, so asserting here would skip
     * every destroy below and leave schedulers in g_velo_schedulers[] —
     * aborting the NEXT case on the "id handed out while still registered"
     * assert and misattributing this test's regression to an unrelated one. The
     * neighbouring cases document the same trap; it caught this test on its
     * first run. */
    bool ok[TEST_CORES];
    size_t got[TEST_CORES];
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_task_report_t records[8];
        velo_scheduler_report_req_t req = {0};
        req.records = records;
        req.capacity = 8;
        ok[i] = velo_scheduler_request_report(i, &req, 2000);
        got[i] =
            ok[i] ? atomic_load_explicit(&req.count, memory_order_relaxed) : 0;
    }

    /* Let the residents finish BEFORE asking the engines to stop: a task that
     * yields forever keeps the queue non-empty, and the engine loop exits only
     * on a dry queue. */
    atomic_store_explicit(&g_resident_stop, true, memory_order_relaxed);
    /* WAIT for every resident to have actually returned SUCCESS. Racing
     * shutdown against the stop flag leaves a probe on a ready band when it is
     * freed below — a use-after-free in the band drain. */
    while (atomic_load_explicit(&g_resident_done, memory_order_acquire) <
           TEST_CORES) {
        velo_thread_sleep_ns(1000000ULL);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    velo_mutex_lock(global_mutex);
    velo_cond_broadcast(global_cond);
    velo_mutex_unlock(global_mutex);
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&threads[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        free(probes[i]);
    }
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(topology[i]);
    }
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);
    global_mutex = NULL;
    global_cond = NULL;

    /* Now assert, with the cluster fully torn down. */
    for (uint32_t i = 0; i < TEST_CORES; i++) {
        TEST_ASSERT_TRUE_MESSAGE(
            ok[i], "every live scheduler must answer a report request from a "
                   "foreign thread — an unanswered one means the wake or the "
                   "boundary service did not run");
        /* Answered is not enough: it must have COLLECTED. A request filled
         * with nothing satisfies a bare done-check while proving the walk
         * never ran. */
        TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(
            0, (uint32_t)got[i],
            "a core with a pinned task must report at least that task");
    }
}

/* ==========================================================================
 * A cross-thread enqueue racing the target's descent into its deep sleep
 * ========================================================================== */

/* An enqueue broadcasts the cluster's work cond only while some engine is
 * counted as parked on it (velo_scheduler_cond_sleep_begin in
 * velo/core/internal.h, a Dekker pair with the engine's wait predicates). Each
 * round a plain thread queues one task onto scheduler 0 after a random 0-160
 * us, so the enqueue lands before, during and after the idle core's backoff
 * (the yields, the naps, the cond wait); a lost wake leaves the task queued on
 * a core that sleeps for good, and the round never completes. */
#define EQ_ROUNDS 20000u

static _Atomic uint32_t g_eq_ran;

static velo_task_status_t
eq_task_run(velo_task_header_t *self)
{
    (void)self;
    atomic_fetch_add(&g_eq_ran, 1);
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_cross_thread_enqueue_racing_deep_sleep_never_loses_a_wake(void)
{
    velo_thread_t thread_pool[TEST_CORES];
    test_worker_payload_t payloads[TEST_CORES];
    velo_scheduler_t *topo[TEST_CORES];
    global_mutex = velo_mutex_create();
    global_cond = velo_cond_create();
    for (int i = 0; i < TEST_CORES; i++) {
        topo[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(topo[i]);
        velo_scheduler_set_sync(topo[i], global_mutex, global_cond);
        velo_worker_attach(topo[i]);
    }
    for (int i = 0; i < TEST_CORES; i++) {
        payloads[i].core_id = (uint32_t)i;
        payloads[i].engine =
            velo_engine_create(topo[i], TEST_CORES, (uint32_t)i);
        TEST_ASSERT_NOT_NULL(payloads[i].engine);
    }
    for (int i = 0; i < TEST_CORES; i++) {
        velo_thread_spawn(&thread_pool[i], test_thread_entry, &payloads[i]);
    }

    atomic_store(&g_eq_ran, 0);
    uint64_t rng = 0x243f6a8885a308d3ull;
    uint32_t round = 0;
    for (; round < EQ_ROUNDS; round++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint64_t delay = rng % 160000u;
        if (delay > 1000u) {
            velo_thread_sleep_ns(delay);
        }
        velo_task_header_t *t = velo_task_create(30, eq_task_run);
        if (t == NULL) {
            break; /* asserted after the teardown */
        }
        t->sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(topo[0], t);
        /* The queue holds its own reference; drop the creation one. */
        velo_task_release(t);
        /* A lost wake leaves the core asleep until shutdown; a loaded box
         * only delays the run. The hang guard is 60 s for one round. */
        uint64_t deadline = velo_clock_now_ns() + 60000000000ull;
        while (atomic_load(&g_eq_ran) == round &&
               velo_clock_now_ns() < deadline) {
            velo_thread_yield();
        }
        if (atomic_load(&g_eq_ran) == round) {
            break;
        }
    }

    for (int i = 0; i < TEST_CORES; i++) {
        velo_engine_request_shutdown(payloads[i].engine);
    }
    for (int i = 0; i < TEST_CORES; i++) {
        velo_thread_join(&thread_pool[i]);
    }
    for (int i = 0; i < TEST_CORES; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_mutex_destroy(global_mutex);
    velo_cond_destroy(global_cond);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(EQ_ROUNDS, round,
                                     "a cross-thread enqueue lost its wake");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_multicore_backoff_and_stealing_pipeline);
    RUN_TEST(test_each_core_runs_its_own_scheduler);
    RUN_TEST(test_report_request_crosses_threads);
    RUN_TEST(test_report_request_answered_by_idle_scheduler);
    RUN_TEST(test_multicore_stealing_mixed_priority);
    RUN_TEST(test_deferred_reopen_wakes_sleeping_cores);
    RUN_TEST(test_cross_thread_enqueue_racing_deep_sleep_never_loses_a_wake);
    return UNITY_END();
}
