/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file timer.h
 * @brief Task-facing time: a monotonic clock and per-scheduler sleep timers.
 *
 * A task that needs to wait for a duration calls @ref velo_task_sleep_ms, which
 * arms a one-shot timer on the scheduler currently running the task and
 * suspends it (@ref VELO_TASK_STATUS_BLOCKED). The engine drains due timers at
 * the top of every tick (and again before it idles), transitioning each expired
 * task to
 * @ref VELO_TASK_STATUS_READY and re-queueing it on its scheduler — the same
 * wakeup path @ref VELO_TASK_IO_WAIT uses. The woken task resumes past its
 * @ref VELO_TASK_YIELD_RESUME label.
 *
 * Timers also keep an otherwise-empty scheduler alive: the engine treats a
 * scheduler with pending timers as "not idle" and bounds its blocking waits
 * (poll / deep-sleep) by the time until the next deadline, so a sleeping task
 * is never slept past or abandoned.
 *
 * The registry is a per-scheduler binary min-heap keyed on the wake deadline,
 * single-owner (only the scheduler's own thread touches it, like the IO waiter
 * registry) and so needs no lock. Cross-platform: the clock is the only
 * platform-specific part (monotonic via clock_gettime /
 * QueryPerformanceCounter).
 */

#ifndef VELO_TIMER_H
#define VELO_TIMER_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h"

/**
 * @brief Monotonic clock reading in nanoseconds.
 *
 * A steady, never-decreasing count from an unspecified epoch — suitable for
 * measuring durations and computing deadlines, not wall-clock time. Linux uses
 * @c CLOCK_MONOTONIC, macOS @c CLOCK_UPTIME_RAW (its @c CLOCK_MONOTONIC ticks
 * in microseconds); Windows uses @c QueryPerformanceCounter.
 *
 * THE CLOCK SEAM: under virtual time (@ref velo_clock_set_virtual) this reads
 * the virtual clock instead; every task-facing deadline (a sleep, a receive or
 * socket timeout, a Domain deadline, `datetime.monotonic_ns`) reads it here,
 * on both backends. Off, the cost is one relaxed load and a branch.
 *
 * @return Nanoseconds since the monotonic epoch.
 */
uint64_t velo_clock_now_ns(void);

/**
 * @brief Wall-clock (calendar) time in nanoseconds since the Unix epoch.
 *
 * Unlike @ref velo_clock_now_ns (a steady counter from an arbitrary epoch, for
 * durations), this reads the system's real-time clock: nanoseconds since
 * 1970-01-01T00:00:00 UTC. It can jump backwards or forwards when the clock is
 * adjusted (NTP, a manual set), so it is for calendar time — the `datetime`
 * standard-library module — not for measuring an interval. POSIX uses
 * @c CLOCK_REALTIME; Windows uses @c GetSystemTimePreciseAsFileTime. Under
 * virtual time it reads the virtual clock, which starts at
 * @ref VELO_CLOCK_VIRTUAL_START_NS.
 *
 * @return Nanoseconds since 1970-01-01 UTC.
 */
uint64_t velo_clock_realtime_ns(void);

/**
 * @brief The host's monotonic clock, never virtual.
 *
 * What @ref velo_clock_now_ns reads when virtual time is off. Runtime plumbing
 * that measures or bounds REAL time (a backoff nap, a stop drain's give-up,
 * CPU accounting, a unique temporary name) reads this one, so it keeps working
 * while the virtual clock stands still.
 *
 * @return Nanoseconds since the host's monotonic epoch.
 */
uint64_t velo_clock_host_ns(void);

/** @brief Where both clocks start under virtual time:
 * 2000-01-01T00:00:00Z in nanoseconds since the Unix epoch. */
#define VELO_CLOCK_VIRTUAL_START_NS 946684800000000000ull

/**
 * @brief Switch virtual time on or off for the process.
 *
 * On, @ref velo_clock_now_ns and @ref velo_clock_realtime_ns both read one
 * virtual clock, starting at @ref VELO_CLOCK_VIRTUAL_START_NS (each switch-on
 * restarts it there). It stands still while any task can run; the engine moves
 * it to the next timer deadline when every task waits, so a sleep or a timeout
 * costs no real time (docs/timer-subsystem.md, "Virtual time").
 *
 * Call it between runs, never while an engine runs. Deterministic on a
 * single-scheduler engine only: a paired scheduler on a multi-scheduler
 * engine, or one in a termination group, never jumps the clock, so its
 * timers never come due (a sync-pair scheduler waits them out in real time
 * and re-waits, a member naps in 0.5 ms steps); the lang boots run one core
 * while it is on.
 *
 * @param on true for virtual time, false for the host clocks.
 */
void velo_clock_set_virtual(bool on);

/** @brief True while virtual time is on (@ref velo_clock_set_virtual). */
bool velo_clock_is_virtual(void);

/**
 * @brief Move the virtual clock forward to @p ns, never backwards.
 *
 * The engine's jump and its real-I/O advance. A no-op when virtual time is
 * off or @p ns is not later than the clock.
 *
 * @param ns The new reading, in @ref velo_clock_now_ns terms.
 */
void velo_clock_virtual_advance_to(uint64_t ns);

/**
 * @brief Whether the environment asks for virtual time.
 *
 * True when @c VELO_VIRTUAL_TIME is 1, true, yes or on (any case): the env
 * spelling of the CLI's @c --virtual-time, and how an emitted native binary,
 * which parses no option, is put in virtual time.
 *
 * @return true when the variable asks for it.
 */
bool velo_clock_virtual_from_env(void);

/**
 * @brief Park @p self for @p ms milliseconds, then resume it.
 *
 * Arms a one-shot timer on @p self's running scheduler for `now + ms` and
 * suspends. Tail-return this from a task's @c run_fn; use a
 * @ref VELO_TASK_YIELD_RESUME label to continue past the sleep:
 *
 * @code
 *   self->user_state = WOKE;
 *   return velo_task_sleep_ms(self, 100);
 * WOKE_label:
 *   // resumes here after ~100 ms
 * @endcode
 *
 * MUST be called from the task's own @c run_fn on its scheduler's thread (the
 * registry is single-owner). The registry holds one reference on the task while
 * it is parked. An @p ms of 0 wakes the task on the next tick.
 *
 * @param self The calling task header.
 * @param ms   Milliseconds to sleep.
 * @return @ref VELO_TASK_STATUS_BLOCKED on success; @ref
 * VELO_TASK_STATUS_FAILURE (with the task exception set) if there is no running
 * scheduler or the timer registry is full (@ref VELO_ERROR_TIMERS_FULL).
 */
velo_task_status_t velo_task_sleep_ms(velo_task_header_t *self, uint32_t ms);

/**
 * @brief Block until a message arrives OR @p timeout_ms elapses, whichever
 * comes first.
 *
 * The messaging-tier equivalent of @ref VELO_TASK_BLOCK_RECEIVE with a
 * deadline: arms a timer for `now + timeout_ms` and parks the task in
 * @ref VELO_TASK_STATUS_BLOCKED_RECEIVE. The runtime wakes it when a message is
 * delivered (cancelling the timer) or when the timer fires (whichever first).
 * On resume, call @ref velo_task_timed_out to tell the two apart, then drain
 * the mailbox as usual. Tail-return this from a task's @c run_fn behind a
 * @ref VELO_TASK_YIELD_RESUME label, like @ref velo_task_sleep_ms.
 *
 * @param self       The calling task header. MUST be a messaging-tier task (it
 *                   carries a mailbox); a light task is rejected.
 * @param timeout_ms Milliseconds to wait for a message.
 * @return @ref VELO_TASK_STATUS_BLOCKED_RECEIVE on success; @ref
 * VELO_TASK_STATUS_FAILURE (with the task exception set) if there is no running
 * scheduler, the task has no mailbox, or the timer registry is full.
 */
velo_task_status_t velo_task_receive_timeout(velo_task_header_t *self,
                                             uint32_t timeout_ms);

/**
 * @brief Whether @p self was last woken by a timeout rather than its event.
 *
 * Valid to read on resume from a timeout-bearing block (@ref
 * velo_task_sleep_ms, @ref VELO_TASK_IO_WAIT_TIMEOUT, @ref
 * velo_task_receive_timeout): true if the deadline fired, false if the
 * fd/message arrived first.
 *
 * @param self The task header. Returns false if NULL.
 */
bool velo_task_timed_out(const velo_task_header_t *self);

/**
 * @brief Park a suspending `terminate:` cleanup, bounded by the shutdown
 *        deadline if one is configured.
 *
 * The single seam through which cleanup waits, so the deadline policy lives
 * HERE rather than in every caller — notably the C backend, whose emitted
 * owners call this and never learn what a deadline is.
 *
 * With NO deadline (the default) this is exactly a plain
 * @ref VELO_TASK_BLOCK_RECEIVE: unbounded, and no timer is armed. With one, the
 * park is a @ref velo_task_receive_timeout for the budget REMAINING, and
 * @p deadline_ns is stamped on the first call so the budget is total for this
 * cleanup rather than per-wait.
 *
 * @param self        The cleaning-up task. Must be messaging-tier to park —
 *                    a light task cannot receive, so with a deadline set its
 *                    wait is refused outright rather than left unbounded.
 *                    Every generated Domain owner is messaging-tier.
 * @param deadline_ns Caller-owned slot holding the absolute expiry in
 *                    @ref velo_clock_now_ns terms; must be 0 when cleanup
 *                    begins. Ignored when no deadline is configured — and NULL
 *                    disables bounding even when one is, since there is nowhere
 *                    to keep the budget.
 * @param out         Receives the status to return from the run_fn. Written
 *                    when the function returns true, and on the arm-failure
 *                    refusal (where it holds the status that made the park
 *                    impossible). NOT written when the budget simply expired,
 *                    nor for a NULL @p self — a caller must read it only
 *                    after a true return.
 *
 * @return true if the task parked — the caller must `return *out` immediately,
 *         having persisted whatever it needs to resume. false if the budget is
 *         exhausted: the caller must ABANDON the wait and fall through to
 *         release what it can. A warning is logged on that edge.
 */
bool velo_task_unwind_park(velo_task_header_t *self, uint64_t *deadline_ns,
                           velo_task_status_t *out);

/**
 * @brief Initialise @p scheduler's timer registry. Call once at scheduler
 * setup.
 *
 * No-op-safe on NULL. (The scheduler is calloc'd, so this only documents the
 * lifecycle symmetry with @ref velo_scheduler_timer_fini.)
 */
void velo_scheduler_timer_init(velo_scheduler_t *scheduler);

/**
 * @brief Release @p scheduler's timer registry: drop the reference held for
 * every task still parked on a timer.
 *
 * Call from @ref velo_scheduler_destroy. Parked tasks are off every ready
 * queue, so this is their only release path at teardown. No-op-safe on NULL.
 */
void velo_scheduler_timer_fini(velo_scheduler_t *scheduler);

/**
 * @brief Whether @p scheduler has any tasks parked on a timer.
 *
 * The engine treats a scheduler with pending timers as "not idle" so it does
 * not exit while a task sleeps. Returns false if @p scheduler is NULL.
 */
bool velo_scheduler_has_timers(const velo_scheduler_t *scheduler);

/**
 * @brief Wake every timer due at or before @p now_ns.
 *
 * Pops each entry with `wake_ns <= now_ns` from the heap, transitions its task
 * to @ref VELO_TASK_STATUS_READY, re-queues it on @p scheduler, and drops the
 * parked reference. Call only from @p scheduler's own thread.
 *
 * @param scheduler Scheduler whose timers to drain. No-op if NULL.
 * @param now_ns    Current monotonic time (see @ref velo_clock_now_ns).
 */
void velo_scheduler_timer_drain(velo_scheduler_t *scheduler, uint64_t now_ns);

/**
 * @brief Arm a timer on @p scheduler for @p task, due in @p ms milliseconds.
 *
 * The shared building block behind @ref velo_task_sleep_ms and the timeout
 * blocking variants: pushes a heap entry and takes one reference on @p task
 * (released when the timer fires or is cancelled). Does NOT change the task's
 * @c sched_state — the caller decides whether it is BLOCKED, BLOCKED_RECEIVE,
 * etc. Call only from @p scheduler's own thread.
 *
 * @return true if armed; false if the registry is full (no exception raised —
 * the caller reports the failure in its own terms).
 */
bool velo_scheduler_timer_try_arm(velo_scheduler_t *scheduler,
                                  velo_task_header_t *task, uint32_t ms);

/**
 * @brief Arm a timer on @p scheduler for @p task at the ABSOLUTE monotonic time
 * @p wake_ns. @ref velo_scheduler_timer_try_arm is this with `now + ms`.
 *
 * Timers with EQUAL @p wake_ns fire in ARM order (each arm takes the next
 * per-scheduler sequence number; a re-armed task gets a new one). Same
 * ownership and threading contract as @ref velo_scheduler_timer_try_arm.
 */
bool velo_scheduler_timer_arm_at(velo_scheduler_t *scheduler,
                                 velo_task_header_t *task, uint64_t wake_ns);

/**
 * @brief Cancel @p task's pending timer, if any, dropping the parked reference.
 *
 * @warning That reference may be the task's LAST — a parked task is off
 *          every ready band. Hold your own (@ref velo_ref_inc) if you touch
 *          @p task after this call; @c velo_task_apply_signal and
 *          @c velo_task_wake_on_message both do.
 *
 * Called when a task is woken by a different source (an fd became ready, a
 * message arrived, or it was terminated) so a paired timer does not fire on an
 * already-woken task. No-op if @p task has no armed timer. Call only from
 * @p scheduler's own thread.
 */
void velo_scheduler_timer_cancel(velo_scheduler_t *scheduler,
                                 velo_task_header_t *task);

/**
 * @brief Milliseconds until @p scheduler's soonest timer is due.
 *
 * Bounds the engine's blocking waits so a sleeping task wakes on time.
 *
 * @param scheduler Scheduler to query.
 * @return Milliseconds until the next deadline (rounded up), 0 if one is
 * already due, or -1 if no timer is pending (or @p scheduler is NULL).
 */
int velo_scheduler_timer_ms_until_next(const velo_scheduler_t *scheduler);

/**
 * @brief The exact deadline of @p scheduler's soonest timer.
 *
 * What a virtual-time jump moves the clock to (no millisecond rounding).
 *
 * @param scheduler Scheduler to query.
 * @return The soonest wake time in @ref velo_clock_now_ns terms, or 0 when no
 * timer is pending (or @p scheduler is NULL).
 */
uint64_t velo_scheduler_timer_next_ns(const velo_scheduler_t *scheduler);

#endif /* VELO_TIMER_H */
