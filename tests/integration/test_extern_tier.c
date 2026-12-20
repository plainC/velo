/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_extern_tier.c
 * @brief Integration: the dedicated-scheduler tier beside a single-core
 * host boot (scheduler-scale Q3b — S5 prerequisite 2).
 *
 * Drives the REAL tier boot the lang runners use (velo_extern_tier_boot):
 * dedicated schedulers on their own OS threads, parked on the shared sync
 * pair, the pool primed with their ids. The load-bearing case is
 * LIVENESS: work queued cross-thread onto a parked dedicated scheduler
 * must RUN — the wake path S6's dispatch will stand on, and exactly what
 * silently could not happen before Q3a/Q3b (the dedicated engine had
 * clean-exited ~0.3 ms after boot, so a dispatch landed on a scheduler no
 * thread would ever run again). Teeth: neutering the tier's set_sync loop
 * re-creates that world and this test's liveness assert fails on the
 * 5 s deadline (plant-verified).
 */

#include <stdatomic.h>
#include <stdlib.h>

#include "velo/core/extern_tier.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/extern_pool.h"
#include "velo/future.h" /* the S6a keep-alive pins' future parks */
#include "velo/macros.h" /* VELO_CONTAINER_OF */
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* Monotonic seconds for the liveness deadline (mirrors
 * tests/test_helpers.h's contract without pulling the whole helper in). */
#include "velo/timer.h"

typedef struct {
    velo_task_header_t header;
    atomic_bool ran; /* which probe ran — decides release vs drained */
} tier_probe_task_t;

static atomic_int g_probe_runs;

static velo_task_status_t
probe_run(velo_task_header_t *self)
{
    tier_probe_task_t *t = VELO_CONTAINER_OF(self, tier_probe_task_t, header);
    atomic_store(&t->ran, true);
    atomic_fetch_add(&g_probe_runs, 1);
    return VELO_TASK_STATUS_SUCCESS;
}

static tier_probe_task_t *
make_probe(void)
{
    tier_probe_task_t *t = calloc(1, sizeof(*t));
    TEST_ASSERT_NOT_NULL(t);
    velo_task_header_init(&t->header, 9, probe_run);
    t->header.sched_state = VELO_TASK_STATUS_READY;
    return t;
}

void
setUp(void)
{
    /* velo_init resets the scheduler id space (the tier's contiguity
     * contract). The process-global shutdown flag no longer needs it:
     * the staged teardown clears it itself on the non-noreturn path
     * (Q-TIER-RESIDUE) — which is exactly what the engine-after-
     * teardown case below runs WITHOUT velo_init to pin. */
    velo_init();
    atomic_store(&g_probe_runs, 0);
}

void
tearDown(void)
{
}

/* The full lifecycle: boot 2 dedicated schedulers beside a core-0 host,
 * prove the pool is primed, prove a PARKED dedicated engine wakes and
 * runs cross-thread work, and join everything back down. */
void
test_tier_boots_pool_primed_and_parked_engine_runs_work(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)core0->header.task_id);

    velo_extern_tier_t tier;
    TEST_ASSERT_TRUE(velo_extern_tier_boot(&tier, core0, 2));
    TEST_ASSERT_EQUAL_UINT32(2u, tier.count);
    TEST_ASSERT_EQUAL_UINT32(3u, tier.total);
    TEST_ASSERT_EQUAL_UINT32(2u, velo_extern_pool_idle_count());

    /* The pool hands out the LOWEST dedicated id first (LIFO, lowest on
     * top) — the id-order contract S6's acquire leans on. */
    int first = velo_extern_pool_acquire();
    TEST_ASSERT_EQUAL_INT(1, first);
    velo_extern_pool_release((uint32_t)first);
    TEST_ASSERT_EQUAL_UINT32(2u, velo_extern_pool_idle_count());

    /* LIVENESS: two tasks onto the SECOND dedicated scheduler, from
     * this foreign thread. The dedicated engine is parked on the tier's
     * sync pair; velo_scheduler_queue_task broadcasts the target's
     * cond, so it must wake and run both. The 50 ms delay FIRST is what
     * gives this assert its teeth (the Q3a selftest's hold, same
     * reason): an un-held dedicated engine clean-exits ~0.3 ms after
     * boot, but a queue landing within MICROseconds of boot still
     * catches it alive in its backoff ladder — planted set_sync removal
     * stayed green until this delay existed. */
    velo_thread_sleep_ns(50ull * 1000000ull);
    tier_probe_task_t *p1 = make_probe();
    tier_probe_task_t *p2 = make_probe();
    velo_scheduler_queue_task(tier.scheds[1], &p1->header);
    velo_scheduler_queue_task(tier.scheds[1], &p2->header);

    uint64_t t0 = velo_clock_now_ns();
    while (atomic_load(&g_probe_runs) < 2 &&
           velo_clock_now_ns() - t0 < 5000000000ull) {
        velo_thread_yield();
    }

    /* OBSERVE, TEAR DOWN, then assert (the recorded longjmp lesson: an
     * assert that jumps out here leaves the tier registered and aborts
     * the NEXT case's scheduler create, eating this case's own report —
     * seen exactly so under the set_sync plant). The join is also the
     * happens-before edge past the engine's post-run reference drop.
     * The ran flags are SNAPSHOTTED before the join: a probe still
     * queued at teardown is velo_task_destroy'd (freed) by the drain,
     * so its memory must not be read afterwards; a probe that runs
     * between this snapshot and the join leaks — acceptable, that path
     * is already a failing test. */
    int runs = atomic_load(&g_probe_runs);
    bool p1_ran = atomic_load(&p1->ran);
    bool p2_ran = atomic_load(&p2->ran);
    velo_extern_tier_shutdown_join(&tier);
    TEST_ASSERT_EQUAL_UINT32(0u, tier.count);
    velo_scheduler_destroy(core0);
    /* Ran to SUCCESS: the dispatch dropped the queue's reference, the
     * creation reference (refc 1) is ours — velo_task_release, never a
     * bare free of a live-refcount task (the closed #64 class;
     * review-caught here). */
    if (p1_ran) {
        velo_task_release(&p1->header);
    }
    if (p2_ran) {
        velo_task_release(&p2->header);
    }
    TEST_ASSERT_EQUAL_INT(2, runs);
}

/* Count 0 is a byte-identical no-op: no pool, no threads, zeroed tier,
 * and shutdown_join safe to call. */
void
test_tier_count_zero_is_noop(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_extern_tier_t tier;
    TEST_ASSERT_TRUE(velo_extern_tier_boot(&tier, core0, 0));
    TEST_ASSERT_EQUAL_UINT32(0u, tier.count);
    TEST_ASSERT_EQUAL_UINT32(0u, tier.total);
    TEST_ASSERT_EQUAL_UINT32(0u, velo_extern_pool_idle_count());
    velo_extern_tier_shutdown_join(&tier); /* must be a no-op */
    velo_scheduler_destroy(core0);
}

/* --- S6a: the pairless host's keep-alive across an extern job --------------
 */

VELO_TASK_STATES_2(KA_AWAIT, KA_DONE);

typedef struct {
    velo_task_header_t header;
    velo_future_t *f;
    uint32_t timeout_ms; /* 0 = plain await; else await_timeout (the
                            TIMER-arm variant — a pairless nap would
                            otherwise be observed only at the deadline) */
    atomic_bool got;     /* resumed with the fulfilled value */
    atomic_bool timed;   /* velo_task_timed_out on resume */
    int64_t value;
} ka_waiter_t;

static velo_task_status_t
ka_waiter_run(velo_task_header_t *self)
{
    ka_waiter_t *w = VELO_CONTAINER_OF(self, ka_waiter_t, header);
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, KA_AWAIT, KA_DONE);

KA_AWAIT_label:
    self->user_state = KA_DONE;
    if (w->timeout_ms != 0) {
        return velo_future_await_timeout(self, w->f, w->timeout_ms);
    }
    return velo_future_await(self, w->f);

KA_DONE_label:
    atomic_store(&w->timed, velo_task_timed_out(self));
    (void)velo_future_get(w->f, &w->value, sizeof(w->value));
    atomic_store(&w->got, true);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* A stand-in tier thread: what S6's job task does, from the engine's
 * point of view — sleep (the long-running C call), fulfil the promise,
 * then END the job (the release half the engine's acquire pairs with). */
static void *
ka_resolver_main(void *arg)
{
    velo_future_t *f = (velo_future_t *)arg;
    velo_thread_sleep_ns(50ull * 1000000ull);
    int64_t v = 77;
    (void)velo_promise_fulfill(f, &v, sizeof(v));
    velo_extern_job_end();
    return NULL;
}

/* One keep-alive run: a PAIRLESS host engine — the lang boots' exact
 * core-0 shape, (sched, 2, 0) + steal domain 1 (the real boot sets it;
 * without it this pin's steal ladder probes a lane the mimicked shape
 * never touches) — with a waiter parked on a future a stand-in tier
 * thread resolves at 50 ms. Returns the waiter for the caller's
 * variant-specific asserts (released here on the got path). */
static void
ka_run_variant(uint32_t timeout_ms, bool expect_timed)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_worker_attach(core0);
    velo_engine_t *engine = velo_engine_create(core0, 2, 0);
    TEST_ASSERT_NOT_NULL(engine);
    velo_engine_set_steal_domain(engine, 1);

    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    ka_waiter_t *w = calloc(1, sizeof(*w));
    TEST_ASSERT_NOT_NULL(w);
    w->f = f;
    w->timeout_ms = timeout_ms;
    velo_task_header_init(&w->header, 9, ka_waiter_run);
    w->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(core0, &w->header);

    /* Begin BEFORE the resolver exists, as the dispatcher will: the
     * engine must already refuse to exit on its first idle pass. */
    velo_extern_job_begin();
    velo_thread_t resolver;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&resolver, ka_resolver_main, f));

    /* Runs on THIS thread, exactly as a lang boot runs its engine; must
     * return only after the waiter resumed and completed. */
    velo_engine_run(engine);

    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&resolver));
    TEST_ASSERT_TRUE(atomic_load(&w->got));
    TEST_ASSERT_EQUAL_INT(expect_timed ? 1 : 0, atomic_load(&w->timed) ? 1 : 0);
    TEST_ASSERT_EQUAL_INT64(77, w->value);
    TEST_ASSERT_EQUAL_UINT32(0u, velo_extern_jobs_pending());

    velo_task_release(&w->header);
    velo_future_release(f);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(core0);
}

/* THE S6a KEEP-ALIVE PIN (extern_tier.h obligations 1 + 2): the engine
 * must NOT exit while an extern job is in flight and its caller is
 * parked on the job's future, and must OBSERVE the resolve with no cond
 * to broadcast on (the poll IS the return wake). Without the S6a idle
 * arm velo_engine_run returns immediately (queue empty, waiter parked)
 * and the waiter is abandoned — the `got` assert fails. The 50 ms
 * resolver delay is ~100 poll periods, so a pass proves the engine
 * genuinely held on. */
void
test_pairless_host_keeps_alive_across_extern_job(void)
{
    ka_run_variant(0, false);
}

/* THE TIMER-ARM variant (review-required — the plain-await pin never
 * enters the timer arm, so the 500 us nap bound shipped unpinned): an
 * await_timeout(3 s) waiter resolved at 50 ms. With the bound, the
 * resolve is observed in ~50 ms and timed_out is false; with the bound
 * neutered the pairless nap sleeps to the DEADLINE and the timer drain
 * (which runs before the future poll) fires a spurious timeout the
 * resolve actually beat — measured 3000 ms / timed_out=1 by the review,
 * which is what the expect_timed=false assert catches. */
void
test_pairless_host_timer_nap_bounded_by_extern_job(void)
{
    ka_run_variant(3000, false);
}

/* The v1 seam refuses a populated id space: a host scheduler that is not
 * id 0 fails the boot LOUDLY (priming the pool with wrong ids would hand
 * S6 a scheduler someone else owns). */
void
test_tier_refuses_nonzero_host_id(void)
{
    velo_scheduler_t *s0 = velo_scheduler_create();
    velo_scheduler_t *s1 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s0);
    TEST_ASSERT_NOT_NULL(s1);
    TEST_ASSERT_EQUAL_UINT32(1u, (uint32_t)s1->header.task_id);

    velo_extern_tier_t tier;
    TEST_ASSERT_FALSE(velo_extern_tier_boot(&tier, s1, 1));
    TEST_ASSERT_EQUAL_UINT32(0u, tier.count);
    TEST_ASSERT_EQUAL_UINT32(0u, velo_extern_pool_idle_count());

    velo_scheduler_destroy(s1);
    velo_scheduler_destroy(s0);
}

/* Q-TIER-RESIDUE, the FFI-INDEPENDENT pin (the unit-suite pin lives in
 * test_lang_vm behind VELO_LANG_HAVE_FFI, but the bug is not an FFI
 * bug): the staged teardown requests the PROCESS-GLOBAL shutdown to
 * stop its own engines, and before the clear existed the request
 * outlived the join — the next engine in the process idle-exited
 * without running anything, and a status never written read
 * 0 == VELO_SUCCESS with a zeroed result. So: boot a tier, tear it
 * down, then — deliberately WITHOUT velo_init, which would mask the
 * bug by resetting the flag — attach, build an engine, queue a probe,
 * and assert it RAN. Teeth verified by neutering the clear: FALSE. */
void
test_engine_after_tier_teardown_still_runs(void)
{
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)core0->header.task_id);
    velo_extern_tier_t tier;
    TEST_ASSERT_TRUE(velo_extern_tier_boot(&tier, core0, 1));
    velo_extern_tier_shutdown_join(&tier);
    velo_scheduler_destroy(core0);

    /* The next generation, sans velo_init. */
    velo_scheduler_reset_ids();
    velo_scheduler_t *next = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(next);
    velo_worker_attach(next);
    velo_engine_t *engine = velo_engine_create(next, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);
    tier_probe_task_t *p = make_probe();
    velo_scheduler_queue_task(next, &p->header);
    velo_engine_run(engine);
    /* OBSERVE, TEAR DOWN, then assert (this file's recorded longjmp
     * lesson). */
    bool ran = atomic_load(&p->ran);
    velo_task_release(&p->header);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(next);
    TEST_ASSERT_TRUE(ran);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tier_boots_pool_primed_and_parked_engine_runs_work);
    RUN_TEST(test_tier_count_zero_is_noop);
    RUN_TEST(test_tier_refuses_nonzero_host_id);
    RUN_TEST(test_pairless_host_keeps_alive_across_extern_job);
    RUN_TEST(test_pairless_host_timer_nap_bounded_by_extern_job);
    RUN_TEST(test_engine_after_tier_teardown_still_runs);
    return UNITY_END();
}
