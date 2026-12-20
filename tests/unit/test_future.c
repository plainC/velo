/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_future.c
 * @brief Unit tests for the futures/promises primitives (backlog §19 P1),
 * exercised directly without an engine.
 *
 * Covers the cell's write-once resolution semantics (fulfill / fail / break /
 * get) and the per-scheduler future-waiter registry: await registers a parked
 * waiter, fulfill wakes every awaiter of a future, cancel removes one entry, a
 * full registry is rejected, and teardown releases the parked references.
 */

#include <stddef.h>
#include <string.h>

#include "velo/config.h"
#include "velo/future.h"
#include "velo/region.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* The cell: write-once resolution semantics */
/* ========================================================================== */

void
test_create_is_pending_empty(void)
{
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_FALSE(velo_future_is_ready(f));
    TEST_ASSERT_FALSE(velo_future_failed(f));
    TEST_ASSERT_EQUAL_INT(0, velo_future_error(f));

    char buf[8];
    TEST_ASSERT_EQUAL_size_t(0, velo_future_get(f, buf, sizeof(buf)));

    velo_future_release(f);
}

void
test_fulfill_stores_value_and_is_write_once(void)
{
    velo_future_t *f = velo_future_create();

    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "hi", 3)); /* 'h','i','\0' */
    TEST_ASSERT_TRUE(velo_future_is_ready(f));
    TEST_ASSERT_FALSE(velo_future_failed(f));

    char buf[8] = {0};
    TEST_ASSERT_EQUAL_size_t(3, velo_future_get(f, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("hi", buf);

    /* Write-once: a second resolve is rejected and does not change the value.
     */
    TEST_ASSERT_FALSE(velo_promise_fulfill(f, "bye", 4));
    TEST_ASSERT_FALSE(velo_promise_fail(f, VELO_ERROR_TASK_NOT_FOUND));
    TEST_ASSERT_EQUAL_size_t(3, velo_future_get(f, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("hi", buf);

    velo_future_release(f);
}

/* gitea #228 S2: owned result storage (velo_promise_fulfill_owned). A
 * counting destructor proves who frees the storage, and how often. */
static int g_owned_frees;

static void
count_owned_free(void *storage)
{
    (void)storage;
    g_owned_frees++;
}

/* A second destructor, never recorded: velo_future_owned_storage_is must tell
 * it apart from count_owned_free. */
static void
other_owned_free(void *storage)
{
    (void)storage;
}

void
test_owned_storage_freed_at_last_release(void)
{
    g_owned_frees = 0;
    int storage = 1;
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_TRUE(
        velo_promise_fulfill_owned(f, "v", 2, &storage, count_owned_free));
    TEST_ASSERT_EQUAL_PTR(&storage, velo_future_owned_storage(f));
    velo_future_acquire(f);
    velo_future_release(f);
    TEST_ASSERT_EQUAL_INT(0, g_owned_frees); /* not the last reference */
    velo_future_release(f);
    TEST_ASSERT_EQUAL_INT(1, g_owned_frees);
}

void
test_owned_storage_adopt_replaces_payload_and_frees_once(void)
{
    g_owned_frees = 0;
    int storage = 1;
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_TRUE(
        velo_promise_fulfill_owned(f, "old", 4, &storage, count_owned_free));
    /* WHICH holder (gitea #72 S3a): the recorded destructor, and no other. */
    TEST_ASSERT_TRUE(velo_future_owned_storage_is(f, count_owned_free));
    TEST_ASSERT_FALSE(velo_future_owned_storage_is(f, other_owned_free));
    velo_future_adopt_owned(f, "new!", 5);
    TEST_ASSERT_FALSE(velo_future_owned_storage_is(f, count_owned_free));
    TEST_ASSERT_FALSE(velo_future_owned_storage_is(NULL, count_owned_free));
    TEST_ASSERT_EQUAL_INT(1, g_owned_frees);
    TEST_ASSERT_NULL(velo_future_owned_storage(f));
    char buf[8] = {0};
    TEST_ASSERT_EQUAL_size_t(5, velo_future_get(f, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("new!", buf);
    velo_future_adopt_owned(f, "xx", 3); /* nothing recorded: a no-op */
    TEST_ASSERT_EQUAL_size_t(5, velo_future_get(f, buf, sizeof(buf)));
    velo_future_release(f);
    TEST_ASSERT_EQUAL_INT(1, g_owned_frees); /* not again at release */
    velo_future_adopt_owned(NULL, "x", 2);   /* NULL-safe */
}

void
test_owned_storage_refused_resolve_keeps_caller_ownership(void)
{
    g_owned_frees = 0;
    int storage = 1;
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_TRUE(velo_promise_fail(f, VELO_ERROR_TASK_NOT_FOUND));
    TEST_ASSERT_FALSE(
        velo_promise_fulfill_owned(f, "v", 2, &storage, count_owned_free));
    TEST_ASSERT_NULL(velo_future_owned_storage(f));
    velo_future_release(f);
    TEST_ASSERT_EQUAL_INT(0, g_owned_frees); /* the caller still owns it */
    TEST_ASSERT_FALSE(
        velo_promise_fulfill_owned(NULL, "v", 2, &storage, count_owned_free));
}

void
test_get_clamps_to_destination_capacity(void)
{
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "abcdef", 6));

    char small_buf[3];
    TEST_ASSERT_EQUAL_size_t(3,
                             velo_future_get(f, small_buf, sizeof(small_buf)));
    TEST_ASSERT_EQUAL_INT(0, memcmp(small_buf, "abc", 3));

    velo_future_release(f);
}

void
test_fail_sets_error_and_get_is_empty(void)
{
    velo_future_t *f = velo_future_create();

    TEST_ASSERT_TRUE(velo_promise_fail(f, VELO_ERROR_TASK_NOT_FOUND));
    TEST_ASSERT_TRUE(velo_future_is_ready(f));
    TEST_ASSERT_TRUE(velo_future_failed(f));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_NOT_FOUND, velo_future_error(f));

    char buf[8];
    TEST_ASSERT_EQUAL_size_t(0, velo_future_get(f, buf, sizeof(buf)));

    velo_future_release(f);
}

/* gitea #183: a failure may carry DETAIL, read back only through
 * velo_future_fail_detail — never through velo_future_get (the value read
 * stays empty for a failed cell), and a detail-LESS failure (plain fail,
 * break) reads back as none, which is what the C backend's sync-call await
 * keys its fallback on. */
void
test_fail_detail_round_trips_and_plain_fail_has_none(void)
{
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_TRUE(
        velo_promise_fail_detail(f, VELO_ERROR_TASK_NOT_FOUND, "xyz", 3));
    TEST_ASSERT_TRUE(velo_future_failed(f));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_NOT_FOUND, velo_future_error(f));
    char buf[8] = {0};
    TEST_ASSERT_EQUAL_size_t(0, velo_future_get(f, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_size_t(3, velo_future_fail_detail(f, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_INT(0, memcmp(buf, "xyz", 3));
    /* Write-once: a second settle neither resolves nor rewrites the detail. */
    TEST_ASSERT_FALSE(
        velo_promise_fail_detail(f, VELO_ERROR_FUTURE_BROKEN, "q", 1));
    TEST_ASSERT_EQUAL_size_t(3, velo_future_fail_detail(f, buf, sizeof(buf)));
    velo_future_release(f);

    velo_future_t *g = velo_future_create();
    TEST_ASSERT_TRUE(velo_promise_fail(g, VELO_ERROR_TASK_NOT_FOUND));
    TEST_ASSERT_EQUAL_size_t(0, velo_future_fail_detail(g, buf, sizeof(buf)));
    velo_future_release(g);

    velo_future_t *h = velo_future_create();
    TEST_ASSERT_TRUE(velo_promise_break(h));
    TEST_ASSERT_EQUAL_size_t(0, velo_future_fail_detail(h, buf, sizeof(buf)));
    velo_future_release(h);

    /* A FULFILLED cell has no failure detail, whatever its value holds. */
    velo_future_t *k = velo_future_create();
    TEST_ASSERT_TRUE(velo_promise_fulfill(k, "abc", 3));
    TEST_ASSERT_EQUAL_size_t(0, velo_future_fail_detail(k, buf, sizeof(buf)));
    velo_future_release(k);
}

void
test_break_fails_pending_with_broken_code(void)
{
    velo_future_t *f = velo_future_create();

    TEST_ASSERT_TRUE(velo_promise_break(f));
    TEST_ASSERT_TRUE(velo_future_failed(f));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FUTURE_BROKEN, velo_future_error(f));

    /* Already resolved: a later break is a no-op. */
    TEST_ASSERT_FALSE(velo_promise_break(f));

    velo_future_release(f);
}

void
test_acquire_release_keeps_cell_alive(void)
{
    velo_future_t *f = velo_future_create(); /* refcount 1 */
    velo_future_acquire(f);                  /* 2 */
    velo_future_release(f);                  /* 1 — still alive */
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "ok", 3));
    velo_future_release(f); /* 0 — freed (ASAN-checked) */
}

/* THE RESULT-REGION RECLAIM HAPPENS AT THE LAST RELEASE AND AT NO EARLIER
 * ONE (backlog #41, moved into velo_future_release). The distinction is the
 * whole point of the placement, and no other case can see it: every pool-side
 * region case releases at refcount 1, so "reclaim at the last reference" and
 * "reclaim at any release" are output-identical there — measured, a build
 * that reclaimed on EVERY release ran the whole ladder green. Here the region
 * is READ between a non-final release and the final one: under ASan that
 * read is a use-after-free if the first release reclaimed early, and LSan
 * reports the region if the last one never does. This binary runs
 * instrumented on every ladder via asan_runtime_tier. */
void
test_release_reclaims_region_only_at_the_last_reference(void)
{
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    velo_region_t *r = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(r);
    velo_region_detach(r); /* BUILDING -> SEALED, as a producer publishes */
    int payload = 7;
    TEST_ASSERT_TRUE(
        velo_promise_fulfill_region(f, &payload, sizeof payload, r));

    velo_future_acquire(f);    /* two holders */
    velo_future_release(f);    /* NOT the last: the region must survive */
    (void)velo_region_used(r); /* ASan faults here if reclaimed early */
    velo_future_release(f); /* the last: reclaims the region (LSan-checked) */
}

/* ========================================================================== */
/* Per-scheduler future-waiter registry */
/* ========================================================================== */

void
test_await_registers_and_fulfill_wakes(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched); /* sets the id velo_future_await reads */

    velo_future_t *f = velo_future_create();
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await(&task, f));
    TEST_ASSERT_EQUAL_INT(1, sched->future_waiter_count);
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(sched)); /* parked, off-queue */

    /* Resolving scans the registry and re-queues the awaiter. */
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "v", 2));
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched)); /* re-queued */

    velo_scheduler_destroy(sched);
    velo_future_release(f);
}

void
test_await_already_resolved_requeues_without_registering(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_future_t *f = velo_future_create();
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "v", 2));

    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);

    /* Already resolved: no waiter is registered; the task is re-queued for a
     * fresh dispatch instead. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await(&task, f));
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched));

    velo_scheduler_destroy(sched);
    velo_future_release(f);
}

void
test_multi_waiter_all_woken_by_one_fulfill(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_future_t *f = velo_future_create();
    velo_task_header_t a;
    velo_task_header_t b;
    velo_task_header_init(&a, 1, noop_run);
    velo_task_header_init(&b, 1, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED, velo_future_await(&a, f));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED, velo_future_await(&b, f));
    TEST_ASSERT_EQUAL_INT(2, sched->future_waiter_count);

    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "v", 2));
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count); /* both woken */

    velo_scheduler_destroy(sched);
    velo_future_release(f);
}

void
test_cancel_removes_only_that_awaiter(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_future_t *f = velo_future_create();
    velo_task_header_t a;
    velo_task_header_t b;
    velo_task_header_init(&a, 1, noop_run);
    velo_task_header_init(&b, 1, noop_run);

    velo_future_await(&a, f);
    velo_future_await(&b, f);
    TEST_ASSERT_EQUAL_INT(2, sched->future_waiter_count);

    /* Cancel a's await (the terminate-path mirror): only a is removed. */
    velo_scheduler_future_cancel(sched, &a);
    TEST_ASSERT_EQUAL_INT(1, sched->future_waiter_count);
    TEST_ASSERT_EQUAL_PTR(&b, sched->future_waiters[0].task);

    /* Fulfilling now wakes only b; a was already cancelled. */
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "v", 2));
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);

    velo_scheduler_destroy(sched);
    velo_future_release(f);
}

void
test_await_grows_past_initial_capacity(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_future_t *f = velo_future_create();
    /* Register well past the initial registry size: it grows (single-owner,
     * no lock) instead of rejecting — the count is no longer a hard cap. */
    enum { N = VELO_CONFIG_MAX_FUTURE_WAITERS + 8 };
    static velo_task_header_t tasks[N];
    for (int i = 0; i < N; i++) {
        velo_task_header_init(&tasks[i], 1, noop_run);
        TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                              velo_future_await(&tasks[i], f));
    }

    velo_scheduler_destroy(sched); /* future_fini drops parked refs + frees */
    velo_future_release(f);
}

/* ========================================================================== */
/* await_timeout: paired future-waiter + timer, symmetric cancellation */
/* ========================================================================== */

/* A timed await registers BOTH a future waiter and a timer; resolving the
 * future wakes the awaiter and cancels its timer (the value won the race). */
void
test_await_timeout_registers_both_and_value_cancels_timer(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_future_t *f = velo_future_create();
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await_timeout(&task, f, 1000));
    TEST_ASSERT_EQUAL_INT(1, sched->future_waiter_count);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(sched));

    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "v", 2));
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(sched)); /* timer cancelled */
    TEST_ASSERT_FALSE(velo_task_timed_out(&task));

    velo_scheduler_destroy(sched);
    velo_future_release(f);
}

/* The deadline firing wakes the awaiter with timed_out set and cancels its
 * future-waiter entry, so a later resolve cannot re-wake it. */
void
test_await_timeout_timer_fires_cancels_future_waiter(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_future_t *f = velo_future_create(); /* never resolved */
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await_timeout(&task, f, 0));
    TEST_ASSERT_EQUAL_INT(1, sched->future_waiter_count);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(sched));

    velo_scheduler_timer_drain(sched, velo_clock_now_ns());
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count); /* future cancelled */
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(sched));
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched)); /* re-queued */
    TEST_ASSERT_TRUE(velo_task_timed_out(&task));

    velo_scheduler_destroy(sched);
    velo_future_release(f);
}

/* ========================================================================== */
/* Cross-scheduler resolution (P2): producer on another scheduler routes home */
/* ========================================================================== */

/* An awaiter parks on scheduler A; a producer "running on scheduler B" resolves
 * the future. The resolve must NOT touch B's view — it routes the wake to A
 * (the awaiters' home), where A's engine poll drains it. Driven by hand (two
 * scheduler ids, no engine) so the routing is checked deterministically. */
void
test_cross_scheduler_resolve_routes_to_home(void)
{
    velo_scheduler_t *a = velo_scheduler_create(); /* id 0: awaiter home */
    velo_scheduler_t *b = velo_scheduler_create(); /* id 1: producer */
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    velo_worker_attach(a); /* run "on A": velo_future_await registers here */

    velo_future_t *f = velo_future_create();
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_future_await(&task, f));
    TEST_ASSERT_EQUAL_INT(1, a->future_waiter_count); /* parked on A */

    /* Resolve "on B": stamps the value and routes the wake to A, but does not
     * itself drain A's registry (B never owns it). */
    velo_worker_attach(b);
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, "xc", 3));
    TEST_ASSERT_EQUAL_INT(1, a->future_waiter_count); /* still parked... */
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(a));
    TEST_ASSERT_TRUE(velo_scheduler_future_any_ready(a)); /* ...but resolved */

    /* A's engine poll delivers the wake: the awaiter is re-queued on A and the
     * registry drained. */
    velo_scheduler_future_poll(a);
    TEST_ASSERT_EQUAL_INT(0, a->future_waiter_count);
    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(a));
    TEST_ASSERT_FALSE(velo_scheduler_future_any_ready(a));

    velo_scheduler_destroy(a);
    velo_scheduler_destroy(b);
    velo_future_release(f);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_create_is_pending_empty);
    RUN_TEST(test_fulfill_stores_value_and_is_write_once);
    RUN_TEST(test_get_clamps_to_destination_capacity);
    RUN_TEST(test_fail_sets_error_and_get_is_empty);
    RUN_TEST(test_fail_detail_round_trips_and_plain_fail_has_none);
    RUN_TEST(test_owned_storage_freed_at_last_release);
    RUN_TEST(test_owned_storage_adopt_replaces_payload_and_frees_once);
    RUN_TEST(test_owned_storage_refused_resolve_keeps_caller_ownership);
    RUN_TEST(test_break_fails_pending_with_broken_code);
    RUN_TEST(test_acquire_release_keeps_cell_alive);
    RUN_TEST(test_release_reclaims_region_only_at_the_last_reference);
    RUN_TEST(test_await_registers_and_fulfill_wakes);
    RUN_TEST(test_await_already_resolved_requeues_without_registering);
    RUN_TEST(test_multi_waiter_all_woken_by_one_fulfill);
    RUN_TEST(test_cancel_removes_only_that_awaiter);
    RUN_TEST(test_await_grows_past_initial_capacity);
    RUN_TEST(test_await_timeout_registers_both_and_value_cancels_timer);
    RUN_TEST(test_await_timeout_timer_fires_cancels_future_waiter);
    RUN_TEST(test_cross_scheduler_resolve_routes_to_home);
    return UNITY_END();
}
