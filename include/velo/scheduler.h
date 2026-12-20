/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file velo_scheduler.h
 * @brief High-performance, zero-allocation task scheduler interface.
 *
 * This module defines the execution core and ready-queue structures for the
 * Velo runtime. It utilizes an intrusive doubly linked list pattern to manage
 * polymorphic tasks without invoking runtime dynamic heap allocations during
 * queue operations, ensuring constant-time O(1) scheduling steps.
 *
 * @note 🔒 KEEP THIS HEADER LIGHT
 *       Widely included. Only includes what it directly uses.
 *       No unnecessary <pthread.h>, <stdatomic.h> (those are in types.h).
 */

#ifndef VELO_SCHEDULER_H
#define VELO_SCHEDULER_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/ref.h"
#include "velo/task.h"
#include "velo/utils/task_list.h"

/* -------------------------------------------------------------------------- */
/*                           SCHEDULER ID FORMAT                              */
/* -------------------------------------------------------------------------- */

/**
 * @defgroup sched_id Scheduler ID
 * @{
 *
 * Each LIVE scheduler holds a unique id in @c header.task_id, drawn from a
 * space of @c VELO_CONFIG_MAX_SCHEDULERS ids. @ref velo_scheduler_create takes
 * the LOWEST FREE id, and @ref velo_scheduler_destroy RETURNS it — so what is
 * capped is the number of schedulers alive AT ONCE, not the number ever
 * created. A process may stand up and tear down schedulers indefinitely.
 *
 * @code
 *   create A → id 0      create B → id 1      destroy A → 0 is free again
 *   create C → id 0      (the lowest free id, not a fresh one)
 * @endcode
 *
 * So an id is NOT a stable name for a scheduler over time: once a scheduler is
 * destroyed, a later one may hold the same id. Nothing may key state on an id
 * across that boundary — the two registries indexed by id are both reset by the
 * scheduler that takes it (@ref velo_qsbr_online re-initialises the participant
 * slot, and @c velo_worker_attach overwrites the @c g_velo_schedulers[] slot
 * that
 * @c velo_worker_detach cleared).
 *
 * Creating schedulers on an EMPTY space yields ids 0..N-1, which is the layout
 * @c velo_scheduler_set_cluster_size / @c velo_pipeline_init and the
 * @c inbound_buses lane tables assume for a cluster.
 *
 * Because ids are small non-negative integers they can be used directly as
 * array indices into @c g_velo_schedulers[] and @c inbound_buses[] without any
 * masking or extraction.
 */

/** @} */

/* -------------------------------------------------------------------------- */
/*                                 SYSTEM API                                 */
/* -------------------------------------------------------------------------- */

/**
 * @brief Allocates and initializes a new scheduler engine instance, taking the
 *        lowest free id (see @ref sched_id).
 * @return Fully configured pointer to a velo_scheduler_t, or NULL if the
 *         allocation fails OR the id space is full — i.e.
 *         @c VELO_CONFIG_MAX_SCHEDULERS schedulers are already live. The two
 *         are not distinguished in the return value; the id-space case is
 *         reported at CRITICAL in the log.
 */
velo_scheduler_t *velo_scheduler_create(void);

/**
 * @brief Destroys the scheduler instance, releasing its internal memory
 * structures.
 * @note This will decrement the reference counter of any remaining tasks in the
 * queue.
 * @note RETURNS the scheduler's id to the id space (see @ref sched_id), after
 *       leaving the QSBR and scheduler registries — so a later
 *       @ref velo_scheduler_create may hand that id to a different scheduler.
 * @note Task headers and trie nodes retired here that another online
 *       scheduler may still read are not freed here: they are orphaned and
 *       freed by a later destroy, GC pass or velo_qsbr_orphans_reclaim once
 *       every online participant has reported quiescence past them. So a
 *       scheduler may be destroyed while others still read a trie it wrote
 *       or look up one of its tasks.
 * @param scheduler Pointer to the target scheduler instance to tear down.
 *                  No-op if NULL.
 */
void velo_scheduler_destroy(velo_scheduler_t *scheduler);

/**
 * @brief Marks the whole scheduler id space free, so the next created scheduler
 *        gets id 0.
 *
 * Not needed to avoid EXHAUSTION — @ref velo_scheduler_destroy returns each id
 * as it goes. This is about starting a runtime generation from a known space:
 * @ref velo_init calls it so a process running several engine lifecycles (the
 * test suite re-inits between cases) begins each one at id 0 regardless of what
 * an earlier generation left behind.
 *
 * Only call when no schedulers are live (e.g. at @ref velo_init); resetting
 * while schedulers exist would alias their registry slots. That is reported
 * here, and in a debug build the next @ref velo_scheduler_create then trips an
 * assertion — the aliasing is caught, just at the create rather than here.
 */
void velo_scheduler_reset_ids(void);

/**
 * @brief Submits a task to the tail of the scheduler's ready execution queue.
 * @note This operation increments the internal task reference counter.
 * @param scheduler Pointer to the active scheduler instance. No-op if NULL.
 * @param task      Pointer to the polymorphic task header being queued.
 *                  No-op if NULL.
 */
void velo_scheduler_queue_task(velo_scheduler_t *scheduler,
                               velo_task_header_t *task);

/**
 * @brief @ref velo_scheduler_queue_task, but at the HEAD of the task's
 *        priority band: the task is the band's next dispatch, ahead of
 *        every task already queued there.
 *
 * The HAND-OFF primitive: a sync-called callee is,
 * on the VM, frames of its caller — no scheduling event separates the call
 * from the callee's first statement, or the callee's return from the
 * caller's next statement. Natively the callee is a child task, and the
 * three edges that join the pair (the owner spawning it, the owner's cancel
 * signalling it, its terminal credit waking the owner) each queue the other
 * half here, so the pair runs as one unit at `--cores 1` and nothing already
 * queued interleaves (docs/lang/execution-order.md D2). Every other queue
 * stays FIFO (D1). Same reference and same band accounting as the tail
 * queue — one body, @c scheduler_queue_task_at.
 *
 * @param scheduler Pointer to the active scheduler instance. No-op if NULL.
 * @param task      Pointer to the polymorphic task header being queued.
 *                  No-op if NULL.
 */
void velo_scheduler_queue_task_front(velo_scheduler_t *scheduler,
                                     velo_task_header_t *task);

/**
 * @brief Move a task that is ALREADY on one of @p scheduler's ready bands
 *        to the HEAD of that band; a no-op for a task on no list (running,
 *        parked, or terminal).
 *
 * The hand-off's third shape: a TERMINATE signal to a
 * sync-called callee that is READY rather than parked — a coop-yielding
 * callee, or one woken but not yet run — must still run its cancel chain
 * before anything already queued, as the VM cuts the caller's innermost
 * frames inline. Counts are untouched (a move is neither a push nor a
 * pop). MUST run on @p scheduler's own thread (velo_task_apply_signal's
 * contract), which is also what makes the "linked means on its band" test
 * sound: only this thread links or unlinks its bands.
 *
 * @param scheduler The task's home scheduler. No-op if NULL.
 * @param task      The task to move. No-op if NULL or not on a list.
 */
void velo_scheduler_move_task_front(velo_scheduler_t *scheduler,
                                    velo_task_header_t *task);

/**
 * @brief Re-band a task of @p scheduler: set its priority and, if it is
 *        READY on one of the ready bands, move it to the HEAD of its new
 *        band (no move when the band is unchanged).
 *
 * The hand-back of a sync call (task_pipeline.c velo_credit_post_hint): a
 * sync-called callee's `set_priority` re-bands its caller, as on the VM the
 * callee is frames of the caller's task, so the caller resumes in the band
 * the callee ended in, parked or already woken (a READY task whose band is
 * unchanged keeps its place). MUST run on @p scheduler's
 * own thread, which is the one writer of the task's header and the one
 * thread that links or unlinks its bands.
 *
 * @param scheduler The task's home scheduler. No-op if NULL.
 * @param task      The task to re-band; never the running one. No-op if NULL.
 * @param priority  Its new band, clamped as @ref velo_task_set_priority does.
 */
void velo_scheduler_set_task_priority(velo_scheduler_t *scheduler,
                                      velo_task_header_t *task,
                                      velo_task_priority_t priority);

/**
 * @brief Pops the next available task header from the front of the ready queue.
 * @param scheduler Pointer to the active scheduler instance. Returns NULL if
 * NULL.
 * @return Pointer to the task header at the front of the line, or NULL if
 * empty or scheduler is NULL.
 */
velo_task_header_t *velo_scheduler_pop_next(velo_scheduler_t *scheduler);

/**
 * @brief Executes the blocking, continuous round-robin task dispatch loop.
 *
 * This loop continues driving task execution cycles until all registered tasks
 * within the queue return a completion state (SUCCESS or FAILURE).
 *
 * @param scheduler Pointer to the active scheduler instance to drive.
 *                  No-op if NULL.
 */
void velo_scheduler_run(velo_scheduler_t *scheduler);

/**
 * @brief Checks if the scheduler has active work remaining.
 *
 * ONE-SIDED BY DESIGN, and every caller's correctness rests on which side.
 * Since Q1b slice 2 this answers from per-band atomic counters rather than by
 * walking the ready lists (which an enqueuer mutates under `queue_lock`, so
 * the old unlocked walk was a data race). The counters are updated inside the
 * same critical section as the link, but read without the lock, so:
 *
 *   - it MAY transiently return TRUE for a task mid-enqueue or mid-dequeue on
 *     another thread — the caller takes one extra tick and re-checks;
 *   - it NEVER returns FALSE while a task is queued and dispatchable, which is
 *     the direction that would matter: that would be an engine deciding it is
 *     idle with work pending.
 *
 * GATED WORK IS ABSENT from the answer (reader 2 of 3 of
 * @ref velo_priority_band_runnable): a scheduler holding only DEFERRED work
 * while the gate is closed correctly reports false.
 *
 * @param scheduler Pointer to the active scheduler instance. Returns false if
 * NULL.
 * @return true if dispatchable tasks are (or may momentarily be) waiting;
 *         false if no dispatchable task is queued, or the scheduler is NULL.
 */
bool velo_scheduler_has_tasks(const velo_scheduler_t *scheduler);

/**
 * @brief Tasks parked on @p scheduler where a registry can see them: on a
 *        mailbox receive (@p out_mailbox) and on a future await
 *        (@p out_future) — the DEADLOCK census (the member and
 *        single-core diagnostics). A bare self-arranged
 *        VELO_TASK_STATUS_BLOCKED park is in no registry and is not counted,
 *        nor is the GC task parked on its wake (it waits by design).
 *        Owner thread only (the registries are single-owner). NULL-safe
 *        (zeros).
 */
void velo_scheduler_parked_counts(const velo_scheduler_t *scheduler,
                                  uint32_t *out_mailbox, uint32_t *out_future);

/**
 * @brief Send TERMINATE to every task @p scheduler holds: the ready bands and
 *        the four park sources (mailbox-parked list, io, future and timer
 *        registries). A parked task is re-queued to its terminate: path; a
 *        queued one is marked TERMINATING under the queue lock and meets it at
 *        dispatch. The engine's stop path (velo_engine_run) calls this and
 *        then drains, so cleanup runs before teardown. Not reached: a bare
 *        self-arranged BLOCKED park (in no source), and work in a GATED band
 *        is marked but not run by the drain; teardown releases both.
 *        Runner thread only (@ref velo_scheduler_self_owned). NULL-safe.
 * @return the number of signals sent (a task in two sources counts twice).
 */
uint32_t velo_scheduler_terminate_tasks(velo_scheduler_t *scheduler);

/** The cleanup work a scheduler still holds (velo_scheduler_cleanup_census).
 */
typedef struct {
    uint32_t owed_ready; /**< queued TERMINATING, or resumed mid-cleanup */
    uint32_t queued;     /**< every queued (runnable-band) task */
    uint32_t owed_timed; /**< cleanups parked on a timer (a deadline park) */
} velo_scheduler_cleanup_census_t;

/**
 * @brief Count the tasks @p scheduler holds that are still owed their
 *        cleanup, for the engine's stop drain: queued TERMINATING or resumed
 *        inside a suspending cleanup (unwinding), and cleanups parked on a
 *        timer (a park bounded by the shutdown deadline). Own thread only.
 *        NULL-safe (zeros).
 */
void velo_scheduler_cleanup_census(velo_scheduler_t *scheduler,
                                   velo_scheduler_cleanup_census_t *out);

/**
 * @brief THE DEFERRED-BAND GATE: while disabled, tasks queued at
 *        @ref VELO_PRIORITY_DEFERRED may not advance AT ALL — the band is
 *        invisible to dispatch (@ref velo_scheduler_pop_next), to the idle
 *        predicates (@ref velo_scheduler_has_tasks) and to work-stealing
 *        (@ref velo_scheduler_steal), all three through the ONE predicate
 *        @ref velo_priority_band_runnable. Default: enabled.
 *
 * Re-enabling BROADCASTS the global work cond, so multicore engines parked
 * in deep sleep wake and run the released work. A SINGLE-core engine whose
 * only work is gated exits cleanly instead (nothing else in the process
 * could ever reopen the gate); its gated tasks are freed by scheduler
 * teardown like any still-queued task. The driving use is externally-
 * conditioned bulk work (the electricity-price example) — the caller flips
 * the gate as conditions change.
 */
void velo_priority_set_deferred_enabled(bool enabled);
/** @brief Read the DEFERRED gate (see the setter). */
bool velo_priority_deferred_enabled(void);
/**
 * @brief True when @p band may run right now — every band except a gated
 *        @ref VELO_PRIORITY_DEFERRED. THE ONE COPY of the gate rule; its
 *        three readers are velo_scheduler_pop_next,
 *        velo_scheduler_has_tasks and velo_scheduler_steal (engine.c) — a
 *        fourth reader must call this, never re-spell the test.
 */
bool velo_priority_band_runnable(velo_task_priority_t band);

/**
 * @brief Sets the maximum number of tasks the scheduler executes per coroutine
 *        slice before yielding back to the engine.
 * @param scheduler Pointer to the scheduler instance to configure.
 *                  No-op if NULL.
 * @param ticks     Quantum depth; must be >= 1.
 */
void velo_scheduler_set_quantum(velo_scheduler_t *scheduler, uint32_t ticks);

/**
 * @brief Attaches shared cross-core synchronization primitives to a scheduler.
 *
 * When set, the scheduler broadcasts on @p cond whenever a new task is queued,
 * allowing idle cores to wake and steal work.
 *
 * @note Both @p mutex and @p cond must be non-NULL together or both NULL to
 *       detach synchronization. Passing mismatched values (one NULL, one
 *       non-NULL) will result in undefined behavior.
 *
 * @param scheduler Pointer to the scheduler instance to configure.
 *                  No-op if NULL.
 * @param mutex     Shared mutex that guards the condition variable.
 * @param cond      Shared condition variable broadcast on task arrival.
 */
void velo_scheduler_set_sync(velo_scheduler_t *scheduler,
                             struct velo_mutex *mutex, struct velo_cond *cond);

/**
 * @brief Wake every parked engine, both park kinds (work cond + IO pipes).
 *
 * The one spelling of the release-side wake-up: a broadcast on the shared
 * work condition through an ANCHOR (the first registered scheduler holding
 * a sync pair — see the invariant at the definition), then a wakeup-pipe
 * signal to every registered scheduler. Callers:
 * velo_engine_request_global_shutdown and the DEFERRED-band reopen.
 */
void velo_scheduler_wake_all(void);

/**
 * @brief Wake ONE scheduler's engine from whichever park it is in, so its next
 *        pass drains what a remote producer has just posted for it.
 *
 * THE named remote-wake seam: every park an engine can be
 * in, in one place — a broadcast on the target's work condition (a PAIRED
 * engine in its cond_wait), a write to its wakeup pipe (a blocking IO poll),
 * and @c velo_termination_notify (a PAIRLESS termination-group member parked
 * passive; a no-op for a non-member). Callers: velo_task_send
 * and velo_task_signal after their bus stamp, and the nursery
 * completion-credit hint (@c velo_credit_post_hint). A new kind of park is
 * added HERE, not at the callers.
 *
 * Lost-wakeup posture is the caller's: it must publish what it posted (a
 * release store, a seq_cst RMW) BEFORE calling — the notify contract — and
 * the engine re-checks its has_* predicates (under the sync mutex, or
 * against the posted count) before committing to a wait.
 *
 * @param target The scheduler to wake. No-op if NULL.
 */
void velo_scheduler_wake(velo_scheduler_t *target);

/**
 * @brief Run the scheduler's coroutine entry point once.
 *
 * Exposed for the engine, which drives the root scheduler as a task. Defined in
 * scheduler.c; declared here rather than via an ad-hoc extern in the consumer.
 */
velo_task_status_t velo_scheduler_as_coroutine_run(velo_task_header_t *self);

/**
 * @brief The scheduler bound to the CALLING thread, or NULL when the thread is
 *        not on one.
 *
 * The single place that resolves @ref tl_velo_this_thread_scheduler_id into a
 * scheduler, and the only one that may index @c g_velo_schedulers[] with it.
 * That id is @ref VELO_SCHEDULER_ID_NONE on a thread that never attached and on
 * one that has since detached, and it is deliberately out of range — so this is
 * what turns either into NULL rather than an out-of-bounds read.
 *
 * NULL is an ordinary answer, not an error — it means "not a scheduler thread",
 * and every caller must handle it rather than assume a scheduler exists.
 */
velo_scheduler_t *velo_scheduler_self(void);

/**
 * @brief The calling thread's scheduler IF this thread may mutate its
 *        single-owner state, else NULL.
 *
 * Stricter than @ref velo_scheduler_self, which answers which scheduler this
 * thread ATTACHED. Attaching does not make a thread the owner: the binding
 * contract (velo_worker_attach) lets a SETUP thread attach a scheduler and
 * then hand it to an engine thread to run, and the setup thread still resolves
 * it through velo_scheduler_self(). Mutating single-owner state from there is
 * a data race with the runner (the task limbo, retired into by a
 * shell command run on a test's setup thread while the engine thread
 * reclaimed it).
 *
 * The owner is: the thread RUNNING the scheduler's engine loop
 * (@ref velo_scheduler_set_runner), the thread DRIVING a slice of it, or --
 * when no engine claims it (the scheduler's @c driven flag, published at
 * velo_engine_create and withdrawn at loop exit / engine destroy) -- the bound
 * thread itself, which is then the only one using it (a test or a
 * single-threaded owner). A bound thread whose scheduler an engine claims gets
 * NULL and must take its no-scheduler fallback.
 *
 * Race-free for the setup thread UNDER THE USUAL TOPOLOGY: the engine is
 * created before its runner thread starts (so @c driven is published before
 * the runner exists), run once, and withdrawn with release ordering after the
 * runner's last loop-time access. Outside it the predicate is not a lock: an
 * engine created ON the runner thread while another thread is bound, or run a
 * second time (@c driven is set only at create), and a runner thread that
 * keeps releasing tasks after its loop returned while a bound setup thread
 * does too, can each make two threads owners at once. No caller does any of
 * those today.
 */
velo_scheduler_t *velo_scheduler_self_owned(void);

/**
 * @brief When the slice running on this thread started, on
 *        velo_clock_host_ns()'s clock: the reading the watchdog times the
 *        slice from. A cooperative loop reads it to yield on time
 *        (velo/lang/coop_tick.h).
 * @return The start in ns, or 0 when no scheduler slice is running here.
 */
uint64_t velo_scheduler_slice_start_ns(void);

/**
 * @brief The task-header QSBR domain of the scheduler this thread OWNS
 *        (@ref velo_scheduler_self_owned), created on first use.
 *
 * Retired task headers wait here. It is reclaimed at slice boundaries, and
 * velo_scheduler_destroy drains it. NULL with no owned scheduler, or once
 * creating it has failed: the caller then frees or retires elsewhere. Owner
 * thread only (the domain is single-owner).
 */
velo_qsbr_domain_t *velo_scheduler_qsbr_domain(void);

/**
 * @brief The GC task's QSBR domain of the scheduler this thread OWNS, created
 *        on first use: where a trie written on this thread retires its nodes.
 *
 * Kept apart from @ref velo_scheduler_qsbr_domain so trie churn never fires
 * the slice-boundary reclaim. Reclaimed by the scheduler's GC task
 * (velo/collections/ptrie_gc.h) and by writer backpressure;
 * velo_scheduler_destroy drains it. NULL as @ref velo_scheduler_qsbr_domain.
 * Owner thread only.
 */
velo_qsbr_domain_t *velo_scheduler_gc_domain(void);

/**
 * @brief Wakes the owned scheduler's GC task if it is parked on an empty
 *        limbo: the low-level half of velo_ptrie_gc_wake
 *        (velo/collections/ptrie_gc.h), which a writer calls after retiring
 *        into @ref velo_scheduler_gc_domain and which also starts the task.
 *
 * One load when no GC task is parked. Never crosses a thread: the waker and
 * the GC task share the scheduler.
 */
void velo_scheduler_gc_wake(void);

/**
 * @brief Claims the owned scheduler's GC role for @p self.
 * @return true if @p self holds it (now or already); false with no owned
 *         scheduler or when another task holds it.
 */
bool velo_scheduler_gc_claim(velo_task_header_t *self);

/**
 * @brief Parks @p self, the scheduler's GC task (@ref velo_scheduler_gc_claim),
 *        until the next @ref velo_scheduler_gc_wake.
 *
 * Tail-return it from the run_fn like velo_future_await, which it uses: the
 * park is the existing future-await registration, so TERMINATE cancels it
 * (velo_task_apply_signal) and velo_scheduler_future_fini drops it at
 * teardown. The scheduler owns the wake future.
 *
 * @return As velo_future_await; FAILURE also when @p self does not hold the
 *         GC role or the future cannot be allocated.
 */
velo_task_status_t velo_scheduler_gc_park(velo_task_header_t *self);

/**
 * @brief Gives up the GC role @p self holds on @p scheduler, releasing a wake
 *        it armed and never received. The GC task's terminate and failure
 *        paths. Takes the scheduler explicitly, unlike the claim, because it
 *        must also run for a task that never claimed (@p scheduler NULL: a
 *        no-op). NULL-safe.
 */
void velo_scheduler_gc_unclaim(velo_scheduler_t *scheduler,
                               velo_task_header_t *self);

/**
 * @brief Mark (or, with NULL, unmark) the calling thread as the one RUNNING
 *        @p scheduler's engine loop; returns the previous mark.
 *
 * @internal Engine-internal (declared here for engine.c and its pin):
 * velo_engine_run brackets its loop with it, which is what lets
 * @ref velo_scheduler_self_owned answer the runner thread BETWEEN slices
 * (timer, future and IO polling), while the scheduler's @c driven flag
 * excludes every other thread bound to it.
 *
 * SAVE AND RESTORE, never "set then clear": an engine may be run NESTED on a
 * thread that is already running one (file.c, cg_engine.c and vm.c's private
 * engines -- the debugger's `dbg run` does it on the shell's runner thread),
 * and a flat clear at the inner loop's exit would strip the outer runner's
 * claim, turning its remaining releases into immediate frees.
 */
velo_scheduler_t *velo_scheduler_set_runner(velo_scheduler_t *scheduler);

/**
 * @brief The scheduler registered under @p id, or NULL if there is none.
 *
 * The bounds-checked way to reach one scheduler by id, for callers that
 * enumerate schedulers rather than ask for their own (@ref velo_scheduler_self
 * is that question). An out-of-range id -- including
 * @ref VELO_SCHEDULER_ID_NONE, which is deliberately out of range -- is NULL,
 * not an out-of-bounds read, so a caller may pass an unvalidated id.
 *
 * NULL is an ordinary answer: ids are not dense while a cluster is starting or
 * shutting down, so an enumerating caller SKIPS a NULL rather than stopping.
 *
 * The slot load is atomic (a scheduler publishes itself from its own thread),
 * so the pointer is safe to hold for the duration of a call; the scheduler it
 * names may still shut down afterwards, exactly as with any other id lookup.
 *
 * NOTE core's own hot paths (engine.c's steal loops, task_pipeline.c's routing)
 * still index @c g_velo_schedulers[] directly -- converting them is a
 * mechanical sweep of its own, not a rider on the first caller that wanted
 * this.
 */
velo_scheduler_t *velo_scheduler_by_id(uint32_t id);

/**
 * @brief Copy this scheduler's own live tasks into @p out. OWN THREAD ONLY.
 *
 * The snapshot half of the scheduler report API. Walks all FIVE places a
 * scheduler holds tasks -- the ready bands, the mailbox-parked list, the io
 * waiters, the future waiters and the timer heap -- and copies a scalar record
 * per task. A task registered in two of them (every `*_timeout` park is) is
 * reported ONCE, under the first source in @ref velo_task_report_state_t order.
 *
 * WHY OWN-THREAD-ONLY IS THE POINT, not a limitation. QSBR-retired task frees
 * (see velo_task_release) make a cross-thread registry walk memory-safe, so
 * memory safety is not what justifies this API. Two things do: a cross-thread
 * walk reads fields the owner rewrites every slice, so it reports torn and
 * stale values; and the registry cannot show a task's PARK STATE at all, since
 * that lives in the owner's five sources. Snapshot consistency, not memory
 * safety, is the reason this stays own-thread.
 *
 * The result is a SNAPSHOT: accurate as of when this scheduler looked, not as
 * of when the caller reads it. Records are scalars and hold no task pointer,
 * so a task dying afterwards costs the reader nothing.
 *
 * @param scheduler The scheduler; must be the calling thread's own.
 * @param out       Caller-owned record array (may be NULL only if @p cap is 0).
 * @param cap       Records @p out can hold.
 * @param truncated If non-NULL, receives the number of tasks that did NOT fit.
 *                  A count, never a silent drop -- "and 12 more" is an answer.
 * @return Records written (<= @p cap).
 */
size_t velo_scheduler_collect_report(velo_scheduler_t *scheduler,
                                     velo_task_report_t *out, size_t cap,
                                     size_t *truncated);

/**
 * @brief Ask scheduler @p sched_id to report its tasks, and wait for it.
 *
 * The transport half. The scheduler answers ON ITS OWN THREAD at its next
 * slice boundary, filling @p req -- so no caller ever dereferences a task
 * header it does not own. Answers are SNAPSHOTS: accurate as of when that
 * scheduler looked.
 *
 * Asking about THE CALLER'S OWN scheduler collects inline. That is required,
 * not an optimisation: a task waiting for its own scheduler's next slice
 * boundary waits for something that cannot happen until the task returns.
 *
 * BOUNDED AND HONEST. There is one request slot per scheduler; a second
 * concurrent requester gets false rather than a corrupted answer. A scheduler
 * that never answers (wedged, or shut down mid-request) costs @p timeout_ms
 * and then false -- a caller reports WHICH schedulers did not answer rather
 * than printing a silent partial.
 *
 * BLOCKS THE CALLING THREAD, by spinning with velo_thread_yield. When called
 * from inside a task that stalls the caller's own scheduler for the duration,
 * which is what the synchronous shell command API forces; a velo-facing async
 * form (send, then receive with a timeout) layers on top when the shell moves
 * into velo.
 *
 * LIFETIME, and it qualifies velo_scheduler_by_id's "safe to hold for the
 * duration of a call": this call holds @p sched_id's scheduler AND WRITES
 * THROUGH IT for up to @p timeout_ms. A scheduler destroyed in that window
 * drains the request on its way out (velo_scheduler_drain_report_request after
 * the detach), so a requester already in the slot is answered rather than
 * stranded. The residual — a requester that resolved the pointer just BEFORE
 * that detach — is inherent without refcounting the scheduler.
 *
 * @param sched_id   Scheduler to ask. Unknown, unoccupied, or DRIVERLESS ids
 *                   return false immediately rather than after the timeout.
 * @param req        Caller-owned request; its records/capacity must be set.
 *                   Its count/truncated/done are reset here.
 * @param timeout_ms How long to wait for an answer.
 * @return true if @p req was answered (read count/truncated); false on a bad
 *         request, an unknown scheduler, a busy slot, or a timeout.
 */
bool velo_scheduler_request_report(uint32_t sched_id,
                                   velo_scheduler_report_req_t *req,
                                   uint32_t timeout_ms);

/**
 * @brief True if a report request is waiting for this scheduler to answer.
 *
 * A REPORT IS AN EVENT SOURCE, and the engine's idle predicate must carry a
 * term for it exactly as it does for ready tasks, inbound messages and
 * resolved futures. Without this term an IDLE scheduler sleeps through a
 * request and answers only when something else happens to wake it -- which is
 * the case a report is most often asked about, and the one that showed up as a
 * timeout the first time this API met a real cluster.
 */
bool velo_scheduler_has_report_request(const velo_scheduler_t *scheduler);

/**
 * @brief Answer any pending report request as EMPTY, and clear the slot.
 *
 * The give-up edge of the report protocol, for the two points where a
 * scheduler learns it will never service a request: its engine thread leaving
 * its run loop, and velo_scheduler_destroy. Publishes an empty answer rather
 * than dropping the request, because the requester is spinning on `done` and
 * would otherwise wait out its whole timeout and then CAS against memory this
 * scheduler may have stopped owning.
 *
 * NULL-safe. Idempotent: a second call finds an empty slot and does nothing.
 */
void velo_scheduler_drain_report_request(velo_scheduler_t *scheduler);

/**
 * @brief The calling scheduler's scratch arena, or NULL when there is none.
 *
 * Resolves the thread's scheduler through @ref velo_scheduler_self, so it
 * returns NULL for BOTH reasons that does: the thread is bound to no scheduler
 * (never attached, or detached — see @ref velo_worker_detach), or the id it is
 * bound to has no scheduler registered.
 *
 * The arena is single-owner and slice-lifetime, so it belongs to the scheduler
 * thread that owns it: off such a thread this returns NULL rather than another
 * scheduler's arena.
 */
velo_arena_t *velo_scheduler_arena(void);

#endif /* VELO_SCHEDULER_H */
