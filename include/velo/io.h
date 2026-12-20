/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file io.h
 * @brief Cooperative IO multiplexing: park a task on fd readiness.
 *
 * A task that needs to wait for a file descriptor to become readable or
 * writable calls @ref VELO_TASK_IO_WAIT, which registers @c (fd, events, self)
 * on the scheduler currently running the task and suspends it
 * (@ref VELO_TASK_STATUS_BLOCKED). The engine @c poll()s the registry whenever
 * a scheduler would otherwise go idle (see @ref velo_scheduler_io_poll); when
 * an fd is ready the parked task is set @ref VELO_TASK_STATUS_READY and
 * re-queued onto that scheduler. The woken task resumes and performs the actual
 * @c read()/@c write() itself — this is a *readiness* model, not completion.
 *
 * This is what lets a server/REPL task block on a socket without busy-polling
 * (the @ref velo_ipc_poll_in spin) and without the engine treating an
 * fd-blocked-but-otherwise-empty scheduler as idle and exiting.
 *
 * @note Both platforms: POSIX polls with @c poll(2) over a
 *       self-pipe wakeup; Windows with @c WSAPoll over a @ref velo_ipc_pair
 *       loopback wakeup pair. On Windows only SOCKETs can be parked (the int
 *       fd is a truncated SOCKET, see velo/ipc.h): a non-socket fd is refused
 *       at registration with VELO_ERROR_INVALID_ARGUMENT, and a socket closed
 *       underneath a parked task wakes that task (POSIX's POLLNVAL wake).
 */

#ifndef VELO_IO_H
#define VELO_IO_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h"

/** @brief Wait for the fd to become readable. */
#define VELO_IO_READ 0x1
/** @brief Wait for the fd to become writable. */
#define VELO_IO_WRITE 0x2

/**
 * @brief Internal raw fd wait — use @ref VELO_TASK_IO_WAIT instead.
 *
 * Parks @p self until @p fd is ready for @p events, then resumes it: registers
 * the waiter on @p self's home scheduler and suspends. The task is re-queued
 * (and its @c run_fn re-entered) once @p fd is ready; use a
 * @ref VELO_TASK_YIELD_RESUME label to continue past the wait and do the
 * read/write. POLLHUP/POLLERR also wake the task, so the resumed read observes
 * EOF/errors normally.
 *
 * MUST be called from the task's own @c run_fn on its scheduler's thread (the
 * registry is single-owner). The registry holds one reference on the task while
 * it is parked. This is the unchecked primitive; tasks wait through
 * @ref VELO_TASK_IO_WAIT, which first enforces the task's declared I/O
 * manifest.
 *
 * @param self   The calling task header.
 * @param fd     File descriptor to wait on (must be >= 0).
 * @param events Bitwise-OR of @ref VELO_IO_READ / @ref VELO_IO_WRITE.
 * @return @ref VELO_TASK_STATUS_BLOCKED on success; @ref
 * VELO_TASK_STATUS_FAILURE (with the task exception set) on a bad fd (on
 * Windows also a non-socket fd), no running scheduler, or a full registry
 * (VELO_ERROR_IO_WAITERS_FULL).
 */
velo_task_status_t velo__io_wait(velo_task_header_t *self, int fd, int events);

/**
 * @brief Internal raw fd wait with timeout — use @ref
 * VELO_TASK_IO_WAIT_TIMEOUT.
 *
 * Like @ref velo__io_wait, but also wakes after @p timeout_ms if the fd never
 * becomes ready. Registers the fd waiter AND arms a timer; whichever fires
 * first wakes the task and cancels the other. On resume, call @ref
 * velo_task_timed_out to tell a timeout from readiness before performing the
 * read/write.
 *
 * @param self       The calling task header.
 * @param fd         File descriptor to wait on (must be >= 0).
 * @param events     Bitwise-OR of @ref VELO_IO_READ / @ref VELO_IO_WRITE.
 * @param timeout_ms Milliseconds before giving up and waking with timed_out
 * set.
 * @return @ref VELO_TASK_STATUS_BLOCKED on success; @ref
 * VELO_TASK_STATUS_FAILURE (with the task exception set) on a bad fd, no
 * running scheduler, or a full IO/timer registry.
 */
velo_task_status_t velo__io_wait_timeout(velo_task_header_t *self, int fd,
                                         int events, uint32_t timeout_ms);

/**
 * @brief Internal fd-OR-message wait — use @ref VELO_TASK_IO_WAIT_RECEIVE.
 *
 * Parks @p self until the FIRST of: @p fd becomes ready for @p events, a
 * message lands in the task's mailbox, or (when @p timeout_ms is nonzero)
 * @p timeout_ms elapses. Whichever source wins wakes the task and cancels the
 * others (the fd waiter, the timer, the mailbox park), exactly as the paired
 * waits of @ref velo__io_wait_timeout and @ref velo_task_receive_timeout do.
 * This is what a `select` with a socket-readable arm parks on:
 * the arm's fd, the Domain children whose completion messages wake the
 * owner, and the select's own deadline, in one park.
 *
 * Unlike @ref velo_task_receive_timeout, @p timeout_ms 0 means NO timer (an
 * unbounded wait), not "due now": a bounded caller always rounds a remainder
 * up to at least 1 ms.
 *
 * A LIGHT task has no mailbox, so nothing could ever message it: the park
 * degrades to the plain fd wait (@ref VELO_TASK_STATUS_BLOCKED, a registry
 * entry without the receive half) rather than failing.
 *
 * Cancellation and teardown need nothing new: the parked task is in the IO
 * registry (one reference, released by @ref velo_scheduler_io_cancel or
 * @ref velo_scheduler_io_fini), optionally in the timer heap, and — like a
 * @ref velo_task_receive_timeout park — on the scheduler's mailbox-parked
 * list, all of which the existing cancel set and finalizers already cover.
 * The one new edge is the MESSAGE wake, which now also cancels the fd waiter
 * (velo_task_wake_on_message, gated on a per-scheduler count of such
 * waiters so an ordinary mailbox wake pays no registry scan).
 *
 * @return @ref VELO_TASK_STATUS_BLOCKED_RECEIVE (a messaging task) or
 *         @ref VELO_TASK_STATUS_BLOCKED (a light one) on success; @ref
 *         VELO_TASK_STATUS_FAILURE (with the task exception set) on a bad fd,
 *         no running scheduler, or a full IO/timer registry.
 */
velo_task_status_t velo__io_wait_receive(velo_task_header_t *self, int fd,
                                         int events, uint32_t timeout_ms);

/**
 * @brief Checked fd wait backing @ref VELO_TASK_IO_WAIT — verifies @p events
 * are within @p info's declared I/O manifest, then delegates to
 *        @ref velo__io_wait.
 *
 * On a manifest violation it logs a warning (and asserts in debug); otherwise
 * behaves exactly like @ref velo__io_wait. Prefer the @ref VELO_TASK_IO_WAIT
 * macro, which supplies @p info from the calling task's @ref VELO_TASK_INFO.
 */
velo_task_status_t velo__io_wait_checked(const velo_task_info_t *info,
                                         velo_task_header_t *self, int fd,
                                         int events);

/** @brief Checked counterpart of @ref velo__io_wait_timeout (see
 *         @ref velo__io_wait_checked); backs @ref VELO_TASK_IO_WAIT_TIMEOUT. */
velo_task_status_t velo__io_wait_timeout_checked(const velo_task_info_t *info,
                                                 velo_task_header_t *self,
                                                 int fd, int events,
                                                 uint32_t timeout_ms);

/** @brief Checked counterpart of @ref velo__io_wait_receive (see
 *         @ref velo__io_wait_checked); backs @ref VELO_TASK_IO_WAIT_RECEIVE. */
velo_task_status_t velo__io_wait_receive_checked(const velo_task_info_t *info,
                                                 velo_task_header_t *self,
                                                 int fd, int events,
                                                 uint32_t timeout_ms);

/**
 * @brief Park the calling task on @p fd readiness, enforcing its I/O manifest.
 *
 * The sanctioned way for a task to wait on an fd: it verifies @p events are
 * covered by the I/O capabilities the task declared in its @ref VELO_TASK_INFO
 * (via @ref velo_task_io_allowed) before delegating to the internal raw wait.
 * Tail-return it from the task's @c run_fn:
 * @code
 *   return VELO_TASK_IO_WAIT(self, fd, VELO_IO_READ);
 * @endcode
 * Expands to use the in-scope @c velo__task_info, so the enclosing @c run_fn
 * must declare one (with an @c .io manifest). Use @ref velo__io_wait directly
 * only from runtime internals that legitimately bypass the manifest.
 */
#define VELO_TASK_IO_WAIT(self, fd, events)                                    \
    velo__io_wait_checked(&velo__task_info, (self), (fd), (events))

/** @brief Like @ref VELO_TASK_IO_WAIT but with a timeout (see
 *         @ref velo__io_wait_timeout). */
#define VELO_TASK_IO_WAIT_TIMEOUT(self, fd, events, timeout_ms)                \
    velo__io_wait_timeout_checked(&velo__task_info, (self), (fd), (events),    \
                                  (timeout_ms))

/** @brief Park on fd readiness OR a mailbox message OR (nonzero @p timeout_ms)
 *         a deadline, whichever comes first (see @ref velo__io_wait_receive).
 *         Enforces the I/O manifest like @ref VELO_TASK_IO_WAIT. */
#define VELO_TASK_IO_WAIT_RECEIVE(self, fd, events, timeout_ms)                \
    velo__io_wait_receive_checked(&velo__task_info, (self), (fd), (events),    \
                                  (timeout_ms))

/**
 * @brief Cancel @p task's pending fd waiter, if any, dropping the parked
 * reference.
 *
 * The IO-side mirror of @ref velo_scheduler_timer_cancel: called when a task is
 * woken by a different source (its timer fired, or it was terminated) so a
 * stale fd waiter cannot also wake the now-running task. No-op if @p task is
 * not parked on an fd. Call only from @p scheduler's own thread.
 *
 * @warning This RELEASES the parked reference the registry held, which may be
 *          the task's LAST — a parked task is off every ready band. Hold your
 *          own (@ref velo_ref_inc) if you touch @p task afterwards;
 *          @c velo_task_apply_signal and @c velo_task_wake_on_message both do.
 */
void velo_scheduler_io_cancel(velo_scheduler_t *scheduler,
                              velo_task_header_t *task);

/**
 * @brief Whether @p waiter is an fd-OR-message park (@ref
 *        velo__io_wait_receive) — a task that is ALSO on its scheduler's
 *        mailbox-parked list, so a walk over both sees it twice. NULL-safe
 *        (false).
 */
bool velo_io_waiter_is_receive(const velo_io_waiter_t *waiter);

/**
 * @brief Whether @p scheduler has any tasks parked on fd readiness.
 *
 * The engine treats a scheduler with pending IO as "not idle" so it does not
 * exit while a task waits on an fd. Returns false if @p scheduler is NULL.
 */
bool velo_scheduler_has_io(const velo_scheduler_t *scheduler);

/**
 * @brief Create @p scheduler's wakeup self-pipe. Call once at scheduler setup.
 *
 * The wakeup pipe lets a cross-core event break this scheduler's blocking IO
 * @c poll() (see @ref velo_scheduler_io_wakeup_signal). On failure it logs and
 * leaves the pipe unset; @ref velo_scheduler_io_poll then degrades to a bounded
 * timeout rather than blocking forever. On Windows the "pipe" is a
 * @ref velo_ipc_pair loopback socket pair (and this starts Winsock).
 */
void velo_scheduler_io_init(velo_scheduler_t *scheduler);

/**
 * @brief Release @p scheduler's IO state: drop the references held for any
 * tasks still parked on fd readiness, and close the wakeup pipe.
 *
 * Call from @ref velo_scheduler_destroy. Parked waiters are off every ready
 * queue, so this is their only release path at teardown. No-op-safe on NULL.
 */
void velo_scheduler_io_fini(velo_scheduler_t *scheduler);

/**
 * @brief Wake @p scheduler if it is blocked in its IO @c poll().
 *
 * Writes one byte to the scheduler's wakeup pipe so a @c poll() in
 * @ref velo_scheduler_io_poll returns promptly. Call this wherever work is made
 * visible to a scheduler that may be IO-parked — task enqueue, cross-core
 * message delivery, shutdown — *after* the work is published. Thread-safe
 * (callable from any thread); a no-op if the pipe is unset. Coalesced on every
 * platform: while a byte is pending (not yet drained by a poll) a signal
 * writes none, so a signal costs a syscall only once per drain.
 */
void velo_scheduler_io_wakeup_signal(velo_scheduler_t *scheduler);

/**
 * @brief Poll @p scheduler's IO registry and re-queue every ready waiter.
 *
 * Builds a @c pollfd set from the registry, calls @c poll() with @p timeout_ms
 * (0 = non-blocking, >0 = block up to that many ms; @c EINTR is retried), and
 * for each ready fd transitions the task to @ref VELO_TASK_STATUS_READY,
 * re-queues it on @p scheduler, and removes the registration.
 *
 * Call only from @p scheduler's own thread (single-owner registry).
 *
 * Without a wakeup pipe (@ref velo_scheduler_io_init failed) a timeout above
 * VELO_CONFIG_IO_POLL_TIMEOUT_MS, or none, is capped to it: nothing else
 * breaks the poll for a task another thread queues here.
 *
 * @param scheduler  Scheduler whose registry to poll. No-op (returns 0) if
 * NULL.
 * @param timeout_ms poll() timeout in milliseconds.
 * @return Number of tasks woken (>= 0), or -1 if @c poll() failed.
 */
int velo_scheduler_io_poll(velo_scheduler_t *scheduler, int timeout_ms);

/**
 * @brief Block until @p scheduler's wakeup pipe is signalled or @p timeout_ms
 *        passes, with no fd in the set.
 *
 * The idle wait of an engine that a thread outside the runtime may still wake
 * (velo_stop_signal_listening): a remote future resolve signals this pipe.
 * Drains it. Without a pipe the wait is bounded by
 * VELO_CONFIG_IO_POLL_TIMEOUT_MS. Call only from @p scheduler's own thread.
 *
 * @param timeout_ms As for @ref velo_scheduler_io_poll (-1 = no bound).
 * @return >0 when signalled, 0 on timeout, -1 on error.
 */
int velo_scheduler_io_wait_wakeup(velo_scheduler_t *scheduler, int timeout_ms);

#endif /* VELO_IO_H */
