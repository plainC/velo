/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file timer.c
 * @brief Task-facing time: a monotonic clock and a per-scheduler timer
 * min-heap.
 *
 * See timer.h for the model. @ref velo_task_sleep_ms arms a one-shot timer on
 * the running scheduler; the engine drains due timers and re-queues their tasks
 * via @ref velo_scheduler_queue_task — the same wakeup path IO readiness uses.
 *
 * The heap lives inline in @ref velo_scheduler_t (the @c timers[] array +
 * @c timer_count), single-owner like the IO waiter registry, so it needs no
 * lock. Cross-platform; only @ref velo_clock_now_ns has platform-specific code.
 */

#include "velo/timer.h"

#include <ctype.h>
#include <limits.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/engine.h" /* velo_engine_shutdown_deadline_ms, _restart_epoch */
#include "velo/future.h"
#include "velo/io.h"
#include "velo/nursery.h" /* uses: velo_nursery_teardown_scopes */
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/utils/log.h" /* uses: VELO_WARNING on the give-up edge */

#include "platform.h"

#if !defined(VELO_PLATFORM_WINDOWS)
#include <time.h>
#endif

#define VELO_NS_PER_MS 1000000ull
#define VELO_NS_PER_SEC 1000000000ull

/* The virtual clock's reading, 0 while virtual time is off: one word, so the
 * seam below costs a single relaxed load when it is off. One writer at a time
 * (the single engine that jumps it, or the switch between runs); readers on
 * any thread see a value that only grows. */
static _Atomic uint64_t g_clock_virtual_ns;

uint64_t
velo_clock_now_ns(void)
{
    uint64_t v =
        atomic_load_explicit(&g_clock_virtual_ns, memory_order_relaxed);
    if (v != 0) {
        return v;
    }
    return velo_clock_host_ns();
}

void
velo_clock_set_virtual(bool on)
{
    atomic_store_explicit(&g_clock_virtual_ns,
                          on ? VELO_CLOCK_VIRTUAL_START_NS : 0,
                          memory_order_relaxed);
    /* The uptime epoch was taken on the other clock. */
    velo_engine_restart_epoch();
}

bool
velo_clock_is_virtual(void)
{
    return atomic_load_explicit(&g_clock_virtual_ns, memory_order_relaxed) != 0;
}

void
velo_clock_virtual_advance_to(uint64_t ns)
{
    uint64_t cur =
        atomic_load_explicit(&g_clock_virtual_ns, memory_order_relaxed);
    while (cur != 0 && cur < ns) {
        if (atomic_compare_exchange_weak_explicit(&g_clock_virtual_ns, &cur, ns,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {
            return;
        }
    }
}

/* Case-insensitive equality with a lowercase @p word. */
static bool
clock_env_word(const char *s, const char *word)
{
    for (; *s != '\0' && *word != '\0'; s++, word++) {
        if (tolower((unsigned char)*s) != *word) {
            return false;
        }
    }
    return *s == '\0' && *word == '\0';
}

bool
velo_clock_virtual_from_env(void)
{
    /* Plain getenv: this is velo_core (lang_cluster.c's note). The true words
     * are the CLI's BOOL env words (cli.c's cli_parse_bool). */
    const char *raw = getenv("VELO_VIRTUAL_TIME");
    return raw != NULL &&
           (clock_env_word(raw, "1") || clock_env_word(raw, "true") ||
            clock_env_word(raw, "yes") || clock_env_word(raw, "on"));
}

uint64_t
velo_clock_host_ns(void)
{
#if defined(VELO_PLATFORM_WINDOWS)
    /* The performance-counter frequency is fixed at boot; cache it so the hot
     * path is a single QueryPerformanceCounter call. A benign race on first use
     * just recomputes the same value. */
    static uint64_t cached_freq = 0;
    if (cached_freq == 0) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        cached_freq = (uint64_t)freq.QuadPart;
    }
    LARGE_INTEGER ctr;
    QueryPerformanceCounter(&ctr);
    /* Split the conversion into whole-second and fractional parts so the
     * intermediate ticks*1e9 never overflows a 64-bit counter. */
    uint64_t f = cached_freq;
    uint64_t c = (uint64_t)ctr.QuadPart;
    return (c / f) * VELO_NS_PER_SEC + (c % f) * VELO_NS_PER_SEC / f;
#elif defined(VELO_PLATFORM_MACOS)
    /* macOS's CLOCK_MONOTONIC ticks in whole microseconds; CLOCK_UPTIME_RAW
     * is the nanosecond counter, and like Linux's CLOCK_MONOTONIC it stops
     * while the machine sleeps. */
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * VELO_NS_PER_SEC + (uint64_t)ts.tv_nsec;
#endif
}

uint64_t
velo_clock_realtime_ns(void)
{
    /* Under virtual time the wall clock is the virtual clock: both start at
     * VELO_CLOCK_VIRTUAL_START_NS, a Unix-epoch instant. */
    uint64_t v =
        atomic_load_explicit(&g_clock_virtual_ns, memory_order_relaxed);
    if (v != 0) {
        return v;
    }
#if defined(VELO_PLATFORM_WINDOWS)
    /* FILETIME is 100-ns ticks since 1601-01-01; the Unix epoch is
     * 11644473600 seconds (= 116444736000000000 ticks) later. Subtract that,
     * then scale ticks (100 ns) to nanoseconds. */
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (ticks - 116444736000000000ull) * 100ull;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * VELO_NS_PER_SEC + (uint64_t)ts.tv_nsec;
#endif
}

/* ========================================================================== */
/* Binary min-heap over scheduler->timers[] keyed on (wake_ns, seq)           */
/* ========================================================================== */

/* The heap order: sooner deadline first; EQUAL deadlines in ARM order (the
 * per-scheduler seq, taken at each arm, so a re-arm gets a fresh one). Without
 * the tie-break equal wake times fire in heap order -- on a coarse clock
 * (Windows) or for several zero-delay parks armed in one tick that is an
 * arbitrary permutation. seq is a uint64 counter that cannot wrap in practice.
 */
static bool
timer_before(const velo_timer_entry_t *a, const velo_timer_entry_t *b)
{
    if (a->wake_ns != b->wake_ns) {
        return a->wake_ns < b->wake_ns;
    }
    return a->seq < b->seq;
}

/* Grow the timer heap if full (single-owner — only this scheduler's thread
 * touches it, so no lock). First arm allocates VELO_CONFIG_MAX_TIMERS slots and
 * it doubles beyond, so a typical load never reallocs but the count is no
 * longer a hard ceiling. false on OOM. */
static bool
timers_reserve(velo_scheduler_t *sched)
{
    if (sched->timer_count < sched->timer_cap) {
        return true;
    }
    int newcap =
        sched->timer_cap == 0 ? VELO_CONFIG_MAX_TIMERS : sched->timer_cap * 2;
    velo_timer_entry_t *grown =
        realloc(sched->timers, (size_t)newcap * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    sched->timers = grown;
    sched->timer_cap = newcap;
    return true;
}

static void
timer_heap_push(velo_scheduler_t *sched, uint64_t wake_ns,
                velo_task_header_t *task)
{
    int i = sched->timer_count++;
    sched->timers[i].wake_ns = wake_ns;
    sched->timers[i].seq = sched->timer_seq++;
    sched->timers[i].task = task;

    /* Sift up while the new entry is sooner than its parent. */
    while (i > 0) {
        int parent = (i - 1) / 2;
        if (!timer_before(&sched->timers[i], &sched->timers[parent])) {
            break;
        }
        velo_timer_entry_t tmp = sched->timers[parent];
        sched->timers[parent] = sched->timers[i];
        sched->timers[i] = tmp;
        i = parent;
    }
}

static void
timer_heap_pop(velo_scheduler_t *sched)
{
    int n = --sched->timer_count;
    if (n == 0) {
        return;
    }

    /* Move the last entry to the root and sift it down. */
    sched->timers[0] = sched->timers[n];
    int i = 0;
    for (;;) {
        int left = 2 * i + 1;
        int right = 2 * i + 2;
        int smallest = i;
        if (left < n &&
            timer_before(&sched->timers[left], &sched->timers[smallest])) {
            smallest = left;
        }
        if (right < n &&
            timer_before(&sched->timers[right], &sched->timers[smallest])) {
            smallest = right;
        }
        if (smallest == i) {
            break;
        }
        velo_timer_entry_t tmp = sched->timers[smallest];
        sched->timers[smallest] = sched->timers[i];
        sched->timers[i] = tmp;
        i = smallest;
    }
}

/* ========================================================================== */
/* Public API                                                                 */
/* ========================================================================== */

bool
velo_scheduler_timer_try_arm(velo_scheduler_t *scheduler,
                             velo_task_header_t *task, uint32_t ms)
{
    return velo_scheduler_timer_arm_at(
        scheduler, task, velo_clock_now_ns() + (uint64_t)ms * VELO_NS_PER_MS);
}

bool
velo_scheduler_timer_arm_at(velo_scheduler_t *scheduler,
                            velo_task_header_t *task, uint64_t wake_ns)
{
    if (!scheduler || !task) {
        return false;
    }
    if (!timers_reserve(scheduler)) {
        return false; /* OOM growing the heap */
    }

    /* Hold a reference while parked: the scheduler drops the pop reference when
     * a task returns BLOCKED, so without this the task could be freed before
     * its timer fires. velo_scheduler_timer_drain (on wake),
     * velo_scheduler_timer_cancel (on a rival wake), and
     * velo_scheduler_timer_fini (at teardown) each drop it again. */
    velo_ref_inc(&task->refc);
    timer_heap_push(scheduler, wake_ns, task);
    return true;
}

velo_task_status_t
velo_task_sleep_ms(velo_task_header_t *self, uint32_t ms)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Arm on the scheduler whose thread is running this task — the one the
     * engine drives and drains. Same rationale as velo__io_wait. */
    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_task_sleep_ms: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    if (!velo_scheduler_timer_try_arm(sched, self, ms)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_TIMERS_FULL,
                             "velo_task_sleep_ms: timer heap OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    self->sched_state = VELO_TASK_STATUS_BLOCKED;
    return VELO_TASK_STATUS_BLOCKED;
}

velo_task_status_t
velo_task_receive_timeout(velo_task_header_t *self, uint32_t timeout_ms)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Receiving requires a mailbox: a light task can never be a message target,
     * so a timed receive on one is a programming error, not a silent forever.
     */
    if (velo_task_mailbox_of(self) == NULL) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_task_receive_timeout: task has no mailbox");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_task_receive_timeout: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    if (!velo_scheduler_timer_try_arm(sched, self, timeout_ms)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_TIMERS_FULL,
                             "velo_task_receive_timeout: timer heap OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Park for a message; a delivery cancels the timer
     * (velo_task_wake_on_message → velo_scheduler_timer_cancel), the timer
     * firing wakes us with timed_out set and leaves the BLOCKED_RECEIVE state
     * behind so a late message is a no-op wake. */
    self->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
    return VELO_TASK_STATUS_BLOCKED_RECEIVE;
}

bool
velo_task_timed_out(const velo_task_header_t *self)
{
    return self != NULL && self->timed_out;
}

bool
velo_task_unwind_park(velo_task_header_t *self, uint64_t *deadline_ns,
                      velo_task_status_t *out)
{
    if (self == NULL || out == NULL) {
        return false;
    }
    uint32_t budget_ms = velo_engine_shutdown_deadline_ms();
    if (budget_ms == 0 || deadline_ns == NULL) {
        /* No deadline: byte-for-byte the old unbounded park. Nothing is armed,
         * so a program that never opts in pays nothing — not even a timer
         * registry slot. */
        self->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
        *out = VELO_TASK_STATUS_BLOCKED_RECEIVE;
        return true;
    }
    uint64_t now = velo_clock_now_ns();
    if (*deadline_ns == 0) {
        /* First suspension of this cleanup: stamp the TOTAL budget. Doing it
         * here rather than at VELO_TASK_UNWIND_BEGIN means the clock starts
         * when cleanup actually has to wait, so a long straight-line release
         * never eats the budget for the wait that follows it. */
        *deadline_ns = now + (uint64_t)budget_ms * 1000000ULL;
    }
    if (now >= *deadline_ns) {
        VELO_WARNING("cleanup deadline expired for task %llu; abandoning the "
                     "wait and releasing what it can",
                     (unsigned long long)self->task_id);
        return false;
    }
    uint64_t remain_ms = (*deadline_ns - now) / 1000000ULL;
    /* Round a sub-millisecond remainder up to one tick. (0 would NOT mean "no
     * timeout" — it arms a timer due immediately, which the drain fires on the
     * next tick anyway — so this only avoids overshooting into a same-tick wake
     * that has no time to receive anything.) */
    if (remain_ms == 0) {
        remain_ms = 1;
    }
    if (remain_ms > UINT32_MAX) {
        remain_ms = UINT32_MAX;
    }
    *out = velo_task_receive_timeout(self, (uint32_t)remain_ms);
    if (*out != VELO_TASK_STATUS_BLOCKED_RECEIVE) {
        /* A refused park (no scheduler, no mailbox, timer registry full) is a
         * FAILURE status, not a park — returning true would tell the caller to
         * suspend a task that is not suspended. Give up instead, so cleanup
         * still releases what it can. receive_timeout has already raised on the
         * task; nobody reads that exception on this path, so say it out loud —
         * abandoning cleanup because the timer heap is full is at least as
         * newsworthy as abandoning it because the budget ran out. */
        VELO_WARNING("cleanup wait could not be armed for task %llu (%d); "
                     "abandoning it and releasing what it can",
                     (unsigned long long)self->task_id, (int)*out);
        return false;
    }
    return true;
}

void
velo_scheduler_timer_init(velo_scheduler_t *scheduler)
{
    if (scheduler) {
        scheduler->timer_count = 0;
        scheduler->timer_seq = 0;
    }
}

void
velo_scheduler_timer_fini(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }

    /* Release the references held for tasks still parked on a timer. They are
     * off every ready queue, so this is their only release path at teardown. */
    for (int i = 0; i < scheduler->timer_count; i++) {
        velo_task_header_t *task = scheduler->timers[i].task;
        /* Registry first — the dec below may FREE the task, and the guard
         * inside reads its task_id. See the note in velo_scheduler_io_fini
         * (backlog #64). */
        velo_task_unregister_task(task);
        /* Cut the JOIN-PIN cycle before the releases below: a nursery owner
         * parked here (a bounded Domain's timed join, a sleep inside a scope)
         * is pinned by its own nursery, and nothing can ever run its
         * `terminate:` to fini it. Safe at this position — the park reference
         * dropped below still holds the memory through the walk. */
        velo_nursery_teardown_scopes(task);
        /* A task torn down mid-cleanup also holds its unwinding reference, and
         * this is the only path that can release it (velo_task_destroy is never
         * called on a parked task). */
        velo_task_release_unwinding(task);
        velo_task_release(task);
    }
    free(scheduler->timers);
    scheduler->timers = NULL;
    scheduler->timer_count = 0;
    scheduler->timer_cap = 0;
}

bool
velo_scheduler_has_timers(const velo_scheduler_t *scheduler)
{
    return scheduler != NULL && scheduler->timer_count > 0;
}

void
velo_scheduler_timer_drain(velo_scheduler_t *scheduler, uint64_t now_ns)
{
    if (!scheduler) {
        return;
    }

    while (scheduler->timer_count > 0 &&
           scheduler->timers[0].wake_ns <= now_ns) {
        velo_task_header_t *task = scheduler->timers[0].task;
        timer_heap_pop(scheduler);
        /* The timeout won the race: flag it so a timeout-bearing block can tell
         * "timed out" from "event arrived", and cancel any paired wait (an fd
         * waiter and/or a future await) so it cannot also wake this now-running
         * task. */
        task->timed_out = 1;
        velo_scheduler_io_cancel(scheduler, task);
        velo_scheduler_future_cancel(scheduler, task);
        task->sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(scheduler, task); /* takes its own ref */
        velo_task_release(task);                    /* drop the parked ref */
    }
}

void
velo_scheduler_timer_cancel(velo_scheduler_t *scheduler,
                            velo_task_header_t *task)
{
    if (!scheduler || !task || scheduler->timer_count == 0) {
        return;
    }

    /* Linear scan: a task has at most one armed timer, and the registry is
     * small. Remove it by moving the last entry into the hole and restoring the
     * heap (sift up or down from there), then drop the parked reference. */
    for (int i = 0; i < scheduler->timer_count; i++) {
        if (scheduler->timers[i].task != task) {
            continue;
        }

        int last = --scheduler->timer_count;
        if (i != last) {
            scheduler->timers[i] = scheduler->timers[last];
            /* The moved entry may belong above or below i; try both directions
             * (only one does work). Sift up: */
            int j = i;
            while (j > 0) {
                int parent = (j - 1) / 2;
                if (!timer_before(&scheduler->timers[j],
                                  &scheduler->timers[parent])) {
                    break;
                }
                velo_timer_entry_t tmp = scheduler->timers[parent];
                scheduler->timers[parent] = scheduler->timers[j];
                scheduler->timers[j] = tmp;
                j = parent;
            }
            /* Sift down (a no-op if the sift-up above moved it). */
            for (;;) {
                int left = 2 * j + 1;
                int right = 2 * j + 2;
                int smallest = j;
                if (left < scheduler->timer_count &&
                    timer_before(&scheduler->timers[left],
                                 &scheduler->timers[smallest])) {
                    smallest = left;
                }
                if (right < scheduler->timer_count &&
                    timer_before(&scheduler->timers[right],
                                 &scheduler->timers[smallest])) {
                    smallest = right;
                }
                if (smallest == j) {
                    break;
                }
                velo_timer_entry_t tmp = scheduler->timers[smallest];
                scheduler->timers[smallest] = scheduler->timers[j];
                scheduler->timers[j] = tmp;
                j = smallest;
            }
        }
        velo_task_release(task); /* drop the parked ref */
        return;
    }
}

uint64_t
velo_scheduler_timer_next_ns(const velo_scheduler_t *scheduler)
{
    if (!scheduler || scheduler->timer_count == 0) {
        return 0;
    }
    return scheduler->timers[0].wake_ns;
}

int
velo_scheduler_timer_ms_until_next(const velo_scheduler_t *scheduler)
{
    if (!scheduler || scheduler->timer_count == 0) {
        return -1;
    }

    uint64_t now = velo_clock_now_ns();
    uint64_t wake = scheduler->timers[0].wake_ns;
    if (wake <= now) {
        return 0;
    }

    /* Round up so the engine never wakes a hair early and immediately
     * re-sleeps.
     */
    uint64_t ms = (wake - now + VELO_NS_PER_MS - 1) / VELO_NS_PER_MS;
    if (ms > (uint64_t)INT_MAX) {
        return INT_MAX;
    }
    return (int)ms;
}
