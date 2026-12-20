/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_timer.c
 * @brief Unit tests for the timer subsystem primitives: the monotonic clock,
 * the bounded condition wait, and the per-scheduler timer min-heap.
 *
 * These exercise the building blocks directly (no engine): velo_clock_now_ns
 * advances monotonically, velo_cond_timedwait returns after its bound when
 * never signalled, and velo_task_sleep_ms arms the heap so the soonest deadline
 * is at the root, drain wakes only due timers, and the heap grows past its
 * initial size.
 */

#include <stdint.h>
#include <stdlib.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

#define MS_NS(ms) ((uint64_t)(ms) * 1000000ull)

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    /* Each test that creates a scheduler wants it to land at id 0. */
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
    /* Unity's TEST_ASSERT_* longjmps past the end of a test body, so a
     * process-wide policy set by one case must be restored HERE or it leaks
     * into every case after a failure. */
    velo_engine_set_shutdown_deadline_ms(0);
    velo_clock_set_virtual(false);
}

/* ========================================================================== */
/* Monotonic clock                                                            */
/* ========================================================================== */

void
test_clock_is_monotonic_and_advances(void)
{
    uint64_t a = velo_clock_now_ns();
    uint64_t b = velo_clock_now_ns();
    TEST_ASSERT_TRUE(b >= a);

    velo_thread_sleep_ns(MS_NS(5));
    uint64_t c = velo_clock_now_ns();
    /* Allow generous slack for scheduling, but it must have advanced. */
    TEST_ASSERT_TRUE(c - a >= MS_NS(3));
}

/* The seam: virtual time reads one clock for both readings, from the fixed
 * start, moved only forward and only by advance_to; off, the host's again. */
void
test_virtual_clock_seam(void)
{
    TEST_ASSERT_FALSE(velo_clock_is_virtual());
    velo_clock_virtual_advance_to(UINT64_MAX); /* off: a no-op */
    TEST_ASSERT_TRUE(velo_clock_now_ns() < UINT64_MAX);

    velo_clock_set_virtual(true);
    TEST_ASSERT_TRUE(velo_clock_is_virtual());
    TEST_ASSERT_EQUAL_UINT64(VELO_CLOCK_VIRTUAL_START_NS, velo_clock_now_ns());
    TEST_ASSERT_EQUAL_UINT64(VELO_CLOCK_VIRTUAL_START_NS,
                             velo_clock_realtime_ns());
    velo_thread_sleep_ns(MS_NS(2));
    TEST_ASSERT_EQUAL_UINT64(VELO_CLOCK_VIRTUAL_START_NS, velo_clock_now_ns());
    velo_clock_virtual_advance_to(VELO_CLOCK_VIRTUAL_START_NS + MS_NS(1500));
    velo_clock_virtual_advance_to(VELO_CLOCK_VIRTUAL_START_NS); /* backwards */
    TEST_ASSERT_EQUAL_UINT64(VELO_CLOCK_VIRTUAL_START_NS + MS_NS(1500),
                             velo_clock_now_ns());
    TEST_ASSERT_EQUAL_UINT64(velo_clock_now_ns(), velo_clock_realtime_ns());

    /* Switching on again restarts at the fixed instant. */
    velo_clock_set_virtual(true);
    TEST_ASSERT_EQUAL_UINT64(VELO_CLOCK_VIRTUAL_START_NS, velo_clock_now_ns());

    velo_clock_set_virtual(false);
    TEST_ASSERT_FALSE(velo_clock_is_virtual());
    uint64_t a = velo_clock_now_ns();
    velo_thread_sleep_ns(MS_NS(5));
    TEST_ASSERT_TRUE(velo_clock_now_ns() - a >= MS_NS(3));
}

/* ========================================================================== */
/* Bounded condition wait                                                     */
/* ========================================================================== */

void
test_cond_timedwait_returns_after_timeout(void)
{
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    TEST_ASSERT_NOT_NULL(mutex);
    TEST_ASSERT_NOT_NULL(cond);

    uint64_t t0 = velo_clock_now_ns();
    velo_mutex_lock(mutex);
    /* Never signalled: must return on its own after ~30 ms. */
    velo_cond_timedwait(cond, mutex, MS_NS(30));
    velo_mutex_unlock(mutex);
    uint64_t elapsed = velo_clock_now_ns() - t0;

    TEST_ASSERT_TRUE(elapsed >= MS_NS(20)); /* waited ~30 ms, allow slack */

    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
}

/* ========================================================================== */
/* Timer min-heap: arm / soonest-at-root / drain only-due                     */
/* ========================================================================== */

void
test_sleep_arms_heap_and_drain_wakes_only_due(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched); /* sets the thread id velo_task_sleep_ms reads */

    velo_task_header_t due_a;
    velo_task_header_t due_b;
    velo_task_header_t distant;
    velo_task_header_init(&due_a, 1, noop_run);
    velo_task_header_init(&due_b, 1, noop_run);
    velo_task_header_init(&distant, 1, noop_run);

    TEST_ASSERT_FALSE(velo_scheduler_has_timers(sched));
    TEST_ASSERT_EQUAL_INT(-1, velo_scheduler_timer_ms_until_next(sched));

    /* Two timers due immediately, one distant in the future. The min (a due
     * one, ms == 0) must sit at the heap root regardless of insertion order. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_task_sleep_ms(&distant, 100000));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_task_sleep_ms(&due_a, 0));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo_task_sleep_ms(&due_b, 0));

    TEST_ASSERT_TRUE(velo_scheduler_has_timers(sched));
    TEST_ASSERT_EQUAL_INT(0, velo_scheduler_timer_ms_until_next(sched));

    /* Drain at "now": the two 0-ms timers fire; the distant one stays parked.
     */
    velo_scheduler_timer_drain(sched, velo_clock_now_ns());

    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(sched)); /* the two were queued */
    TEST_ASSERT_TRUE(
        velo_scheduler_has_timers(sched)); /* distant one remains */
    TEST_ASSERT_TRUE(velo_scheduler_timer_ms_until_next(sched) > 1000);

    velo_scheduler_destroy(sched); /* drops queued + parked refs (no frees) */
}

/* ========================================================================== */
/* Timer heap grows past its initial capacity                                 */
/* ========================================================================== */

void
test_sleep_grows_past_initial_capacity(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    /* Arm well past the initial heap size: it grows (single-owner, no lock)
     * instead of rejecting — the count is no longer a hard cap. */
    enum { N = VELO_CONFIG_MAX_TIMERS + 8 };
    static velo_task_header_t tasks[N];
    for (int i = 0; i < N; i++) {
        velo_task_header_init(&tasks[i], 1, noop_run);
        TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                              velo_task_sleep_ms(&tasks[i], 100000));
    }

    velo_scheduler_destroy(sched); /* timer_fini drops parked refs + frees */
}

/* ========================================================================== */
/* Cancel removes a specific entry and keeps the heap ordered */
/* ========================================================================== */

void
test_timer_cancel_removes_specific_entry(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_task_header_t a;
    velo_task_header_t b;
    velo_task_header_t c;
    velo_task_header_init(&a, 1, noop_run);
    velo_task_header_init(&b, 1, noop_run);
    velo_task_header_init(&c, 1, noop_run);

    /* b is the soonest, so it sits at the root. */
    TEST_ASSERT_TRUE(velo_scheduler_timer_try_arm(sched, &a, 100));
    TEST_ASSERT_TRUE(velo_scheduler_timer_try_arm(sched, &b, 50));
    TEST_ASSERT_TRUE(velo_scheduler_timer_try_arm(sched, &c, 200));

    int ms = velo_scheduler_timer_ms_until_next(sched);
    TEST_ASSERT_TRUE(ms > 0 && ms <= 50);

    /* Cancel the root: the next-soonest (a, ~100 ms) must rise to the root. */
    velo_scheduler_timer_cancel(sched, &b);
    ms = velo_scheduler_timer_ms_until_next(sched);
    TEST_ASSERT_TRUE(ms > 50 && ms <= 100);

    /* Cancelling an already-cancelled task is a no-op. */
    velo_scheduler_timer_cancel(sched, &b);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(sched));

    velo_scheduler_timer_cancel(sched, &a);
    velo_scheduler_timer_cancel(sched, &c);
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(sched));

    velo_scheduler_destroy(sched);
}

/* ========================================================================== */
/* Equal deadlines fire in ARM order (gitea #689)                             */
/* ========================================================================== */

/* Pop the queued tasks off the ready band in queue order. */
static int
drain_order(velo_scheduler_t *sched, velo_task_header_t **tasks, int n,
            int *order)
{
    int got = 0;
    velo_task_header_t *t;
    while (got < n && (t = velo_scheduler_pop_next(sched)) != NULL) {
        for (int i = 0; i < n; i++) {
            if (tasks[i] == t) {
                order[got++] = i;
            }
        }
    }
    return got;
}

void
test_equal_deadlines_fire_in_arm_order(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    enum { N = 40 };
    static velo_task_header_t tasks[N];
    velo_task_header_t *ptrs[N] = {0};
    uint64_t when = velo_clock_now_ns() + MS_NS(1000);
    /* Arm in a scrambled order of identities, but always the same wake_ns: the
     * firing order must be the ARM order, whatever the heap shape. */
    for (int i = 0; i < N; i++) {
        velo_task_header_init(&tasks[i], 1, noop_run);
        ptrs[i] = &tasks[i];
    }
    for (int k = 0; k < N; k++) {
        TEST_ASSERT_TRUE(
            velo_scheduler_timer_arm_at(sched, &tasks[(k * 7) % N], when));
    }

    velo_scheduler_timer_drain(sched, when);
    int order[N] = {0};
    TEST_ASSERT_EQUAL_INT(N, drain_order(sched, ptrs, N, order));
    for (int k = 0; k < N; k++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE((k * 7) % N, order[k],
                                      "equal deadlines must fire in arm order");
    }
    velo_scheduler_destroy(sched);
}

void
test_rearm_takes_a_new_sequence(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);

    velo_task_header_t a;
    velo_task_header_t b;
    velo_task_header_t c;
    velo_task_header_init(&a, 1, noop_run);
    velo_task_header_init(&b, 1, noop_run);
    velo_task_header_init(&c, 1, noop_run);
    velo_task_header_t *ptrs[3] = {&a, &b, &c};
    uint64_t when = velo_clock_now_ns() + MS_NS(1000);

    TEST_ASSERT_TRUE(velo_scheduler_timer_arm_at(sched, &a, when));
    TEST_ASSERT_TRUE(velo_scheduler_timer_arm_at(sched, &b, when));
    TEST_ASSERT_TRUE(velo_scheduler_timer_arm_at(sched, &c, when));
    /* Cancel and re-arm a: it is now the LAST armed at that deadline. */
    velo_scheduler_timer_cancel(sched, &a);
    TEST_ASSERT_TRUE(velo_scheduler_timer_arm_at(sched, &a, when));

    velo_scheduler_timer_drain(sched, when);
    int order[3] = {0};
    TEST_ASSERT_EQUAL_INT(3, drain_order(sched, ptrs, 3, order));
    TEST_ASSERT_EQUAL_INT(1, order[0]);
    TEST_ASSERT_EQUAL_INT(2, order[1]);
    TEST_ASSERT_EQUAL_INT(0, order[2]);
    velo_scheduler_destroy(sched);
}

/* ========================================================================== */
/* The timed_out accessor                                                     */
/* ========================================================================== */

void
test_timed_out_accessor(void)
{
    velo_task_header_t task;
    velo_task_header_init(&task, 1, noop_run);

    TEST_ASSERT_FALSE(velo_task_timed_out(&task));
    task.timed_out = 1;
    TEST_ASSERT_TRUE(velo_task_timed_out(&task));
    task.timed_out = 0;
    TEST_ASSERT_FALSE(velo_task_timed_out(&task));
    TEST_ASSERT_FALSE(velo_task_timed_out(NULL));
}

/* ========================================================================== */
/* receive_timeout rejects a light (mailbox-less) task */
/* ========================================================================== */

void
test_receive_timeout_requires_mailbox(void)
{
    /* A light task can never be a message target, so a timed receive on one is
     * a programming error, not a silent forever-block. The mailbox check fires
     * before any scheduler lookup, so no scheduler is needed here. */
    velo_task_header_t light;
    velo_task_header_init(&light, 1, noop_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          velo_task_receive_timeout(&light, 100));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_task_exception(&light)->error_code);
}

/* velo_task_unwind_park is the ONE seam a suspending `terminate:` cleanup waits
 * through, so the shutdown-deadline policy lives there instead of in every
 * caller — notably the C backend, whose emitted owners call it and never learn
 * what a deadline is.
 *
 * The default is the load-bearing case: with no deadline configured the park
 * must be byte-for-byte the old unbounded one and must arm NOTHING. Every
 * generated Domain owner reaches this, so a timer armed here would be a timer
 * armed by every native program with a `with Domain()`. */
static void
test_unwind_park_unbounded_by_default_arms_no_timer(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    velo_engine_set_shutdown_deadline_ms(0); /* the default */

    velo_messaging_task_header_t m;
    velo_messaging_task_header_init(&m, 1, noop_run);
    m.base.task_id = VELO_TASK_MAKE_ID(21, (uint32_t)sched->header.task_id);

    uint64_t deadline = 0;
    velo_task_status_t st = VELO_TASK_STATUS_INIT;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_task_unwind_park(&m.base, &deadline, &st),
        "the default park must suspend, exactly as BLOCK_RECEIVE did");
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, (int)st);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                          (int)m.base.sched_state);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, sched->timer_count,
        "an unbounded cleanup wait must arm no timer — this runs in every "
        "generated Domain owner");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(
        0, deadline, "no deadline configured must leave the slot untouched");

    velo_task_mailbox_destroy(velo_task_mailbox_of(&m.base));
    velo_scheduler_destroy(sched);
    tl_velo_this_thread_scheduler_id = 0;
}

/* With a deadline the park is bounded, and the budget is TOTAL: the slot is
 * stamped once, on the first suspension, so repeated parks share one budget
 * rather than each getting a fresh one (which a trickle of progress could
 * extend forever). Once spent, the park REFUSES so cleanup falls through and
 * releases what it can instead of waiting. */
static void
test_unwind_park_bounded_stamps_a_total_budget_then_gives_up(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    velo_engine_set_shutdown_deadline_ms(50);

    velo_messaging_task_header_t m;
    velo_messaging_task_header_init(&m, 1, noop_run);
    m.base.task_id = VELO_TASK_MAKE_ID(22, (uint32_t)sched->header.task_id);

    uint64_t deadline = 0;
    velo_task_status_t st = VELO_TASK_STATUS_INIT;
    TEST_ASSERT_TRUE(velo_task_unwind_park(&m.base, &deadline, &st));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE, (int)st);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, sched->timer_count,
                                  "a bounded cleanup wait must arm a timer");
    TEST_ASSERT_TRUE_MESSAGE(deadline != 0,
                             "the first park must stamp the budget's expiry");

    /* A second park shares the stamp — it is one budget, not one per wait. */
    uint64_t first = deadline;
    velo_scheduler_timer_cancel(sched, &m.base);
    TEST_ASSERT_TRUE(velo_task_unwind_park(&m.base, &deadline, &st));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(
        first, deadline,
        "re-parking must not restamp — that would make the budget per-wait");
    velo_scheduler_timer_cancel(sched, &m.base);

    /* Spent budget: refuse, so the caller abandons the wait and releases. */
    deadline = velo_clock_now_ns();
    st = VELO_TASK_STATUS_INIT;
    TEST_ASSERT_FALSE_MESSAGE(
        velo_task_unwind_park(&m.base, &deadline, &st),
        "an expired budget must refuse to park, or cleanup waits forever — "
        "which is the hang the deadline exists to prevent");

    velo_engine_set_shutdown_deadline_ms(0); /* restore the default */
    velo_task_mailbox_destroy(velo_task_mailbox_of(&m.base));
    velo_scheduler_destroy(sched);
    tl_velo_this_thread_scheduler_id = 0;
}

/* THE GIVE-UP EDGE, end to end through a real park and a real timer wake.
 *
 * The two cases above test the seam in isolation; this tests what the CALLER
 * does after it returns false, which is where the danger lives. When the budget
 * expires the wait is abandoned with children STILL LIVE, and they still borrow
 * the owner's memory — so cleanup must release NOTHING on that edge. Freeing
 * would trade a hang for heap corruption, which is a strictly worse deal than
 * the leak this feature exists to make.
 *
 * The child here RESISTS: it is modelled by an `outstanding` count that never
 * drops, which is exactly the "cancelled child that itself waits" chain the
 * budget exists for. A cooperative child cannot reproduce it — velo_task_apply_
 * signal routes a normal task straight to its terminate. */
static int g_giveup_released;
static bool g_giveup_thought_it_joined;

typedef struct {
    velo_messaging_task_header_t header;
    uint64_t deadline;
    int outstanding; /* a child that never reports */
    int parks;
} giveup_owner_t;

static velo_task_status_t
giveup_owner_run(velo_task_header_t *self)
{
    giveup_owner_t *t = VELO_CONTAINER_OF(self, giveup_owner_t, header.base);
    switch (self->sched_state) {
    case VELO_TASK_STATUS_INIT:
    case VELO_TASK_STATUS_READY:
    case VELO_TASK_STATUS_TERMINATING:
        break;
    default:
        return VELO_TASK_STATUS_FAILURE;
    }
    /* Mirrors the emitted owner: cancel, then drain-park until joined. */
    VELO_TASK_UNWIND_BEGIN(self);
    if (t->outstanding > 0) {
        velo_task_status_t st;
        if (velo_task_unwind_park(self, &t->deadline, &st)) {
            t->parks++;
            self->user_state = 1;
            return st;
        }
    }
    /* Fell through: either joined, or the budget is spent. The snapshot the
     * emitter takes is this same test — release only if we actually joined. */
    g_giveup_thought_it_joined = (t->outstanding == 0);
    if (g_giveup_thought_it_joined) {
        g_giveup_released++;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

static void
test_unwind_park_give_up_releases_nothing(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    velo_engine_set_shutdown_deadline_ms(5);
    g_giveup_released = 0;
    g_giveup_thought_it_joined = true;

    giveup_owner_t *t = calloc(1, sizeof *t);
    TEST_ASSERT_NOT_NULL(t);
    velo_messaging_task_header_init(&t->header, 1, giveup_owner_run);
    t->outstanding = 1; /* the resisting child */
    t->header.base.task_id =
        VELO_TASK_MAKE_ID(31, (uint32_t)sched->header.task_id);

    /* Slice 1: cleanup starts and parks, bounded by the budget. */
    t->header.base.sched_state = VELO_TASK_STATUS_TERMINATING;
    /* Two references, and both are needed. The queue takes its own, so the
     * CREATION one must be dropped (the spawn idiom) or the terminal
     * velo_task_destroy can never reach zero and the task leaks. But the
     * assertions below read t->parks AFTER the task has completed, so the test
     * must hold a reference of its own or those reads land on freed memory —
     * dropping the creation reference alone turns the leak into a
     * use-after-free. */
    velo_ref_inc(&t->header.base.refc); /* the test's, released last */
    velo_scheduler_queue_task(sched, &t->header.base);
    velo_task_release(&t->header.base); /* the creation reference */
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, t->parks, "cleanup did not park");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, sched->timer_count,
                                  "a bounded cleanup wait must arm a timer");

    /* Let the budget expire, then fire the timer exactly as the engine does. */
    velo_thread_sleep_ns(MS_NS(20));
    velo_scheduler_timer_drain(sched, velo_clock_now_ns());
    TEST_ASSERT_TRUE_MESSAGE(velo_scheduler_has_tasks(sched),
                             "the timer did not re-queue the parked cleanup");

    /* Slice 2: the budget is spent, so the park refuses and cleanup finishes.
     */
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, t->parks,
        "cleanup re-parked instead of giving up — the budget did "
        "not bound it, which is the hang it exists to prevent");
    TEST_ASSERT_FALSE_MESSAGE(
        g_giveup_thought_it_joined,
        "cleanup believed it had joined when the child never reported");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, g_giveup_released,
        "cleanup RELEASED on the give-up edge — those resources are still "
        "borrowed by the live child, so this is heap corruption, not a leak");

    velo_scheduler_destroy(sched);
    velo_task_release(&t->header.base); /* the test's; frees */
    tl_velo_this_thread_scheduler_id = 0;
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_clock_is_monotonic_and_advances);
    RUN_TEST(test_virtual_clock_seam);
    RUN_TEST(test_cond_timedwait_returns_after_timeout);
    RUN_TEST(test_sleep_arms_heap_and_drain_wakes_only_due);
    RUN_TEST(test_sleep_grows_past_initial_capacity);
    RUN_TEST(test_timer_cancel_removes_specific_entry);
    RUN_TEST(test_equal_deadlines_fire_in_arm_order);
    RUN_TEST(test_rearm_takes_a_new_sequence);
    RUN_TEST(test_timed_out_accessor);
    RUN_TEST(test_receive_timeout_requires_mailbox);
    RUN_TEST(test_unwind_park_unbounded_by_default_arms_no_timer);
    RUN_TEST(test_unwind_park_bounded_stamps_a_total_budget_then_gives_up);
    RUN_TEST(test_unwind_park_give_up_releases_nothing);
    return UNITY_END();
}
