/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file task.h
 * @brief Polymorphic cooperative tasking primitives and state abstractions.
 *
 * This module establishes the structural foundations for the Velo cooperative
 * multitasking subsystem. It defines the abstract task status codes, layout
 * metrics, and object lifecycle bindings necessary to facilitate low-overhead,
 * run-to-completion coroutine executions.
 *
 * All task subclasses inherit their scheduling identity by embedding the
 * forward-declared `velo_task_header_t` as their first field, enabling
 * zero-cost inheritance casting via container pointer arithmetic.
 *
 * @note 🔒 KEEP THIS HEADER LIGHT
 *       Core header included widely. Non-hot-path functions (init, error
 * handling) are in task.c to avoid pulling in <stdio.h>, <stdlib.h>,
 * <string.h>.
 *
 * @note Field ordering is cache-line sensitive; do not reorder without
 * evaluation.
 */
#ifndef VELO_TASK_H
#define VELO_TASK_H

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/macros.h"
#include "velo/mailbox.h"
#include "velo/ref.h" /* uses: velo_ref_inc (VELO_TASK_UNWIND_BEGIN) */
#include "velo/types.h"
#include "velo/version.h"

struct velo_task {
    velo_task_header_t header;
};

/**
 * @brief Recovers a task's private mailbox, or NULL if it has none.
 *
 * The single seam through which the runtime reaches a task's mailbox
 * polymorphically. Returns the embedded mailbox only for tasks at
 * @ref VELO_TASK_TIER_MESSAGING or above (those built on
 * @ref velo_messaging_task_header_t); returns NULL for light tasks, which is
 * how messaging code detects that a target cannot receive messages.
 *
 * @param hdr Task header (the base, as passed to a @c run_fn). May be NULL.
 * @return Pointer to the task's mailbox, or NULL if the task is below the
 *         messaging tier (or @p hdr is NULL).
 */
static inline velo_task_mailbox_t *
velo_task_mailbox_of(velo_task_header_t *hdr)
{
    if (hdr == NULL || hdr->tier < VELO_TASK_TIER_MESSAGING) {
        return NULL;
    }
    return &VELO_CONTAINER_OF(hdr, velo_messaging_task_header_t, base)->mailbox;
}

/**
 * @brief Recovers the head SLOT of a task's nursery stack, or NULL if it can
 *        have none.
 *
 * The nursery counterpart of @ref velo_task_mailbox_of, and the single seam
 * through which the runtime reaches a task's live nurseries polymorphically.
 * Returns the ADDRESS of the head pointer (so a caller can push and unlink),
 * which is non-NULL exactly for tasks at @ref VELO_TASK_TIER_MESSAGING or
 * above; the stack itself is empty (`*result == NULL`) for the overwhelming
 * majority of them.
 *
 * A light task can never own a nursery — @ref velo_nursery_init rejects one,
 * since its join would park on a mailbox it does not have — so NULL here means
 * "this task cannot be a nursery owner", never "it has no scopes open".
 *
 * @param hdr Task header (the base, as passed to a @c run_fn). May be NULL.
 * @return Address of the task's nursery-stack head, or NULL if the task is
 *         below the messaging tier (or @p hdr is NULL).
 */
static inline struct velo_nursery **
velo_task_nurseries_of(velo_task_header_t *hdr)
{
    if (hdr == NULL || hdr->tier < VELO_TASK_TIER_MESSAGING) {
        return NULL;
    }
    return &VELO_CONTAINER_OF(hdr, velo_messaging_task_header_t, base)
                ->nurseries;
}

/**
 * @brief Initialises a task header to a clean, ready-to-queue state.
 *
 * Zeroes all fields, sets the reference count to 1 (caller owns one
 * reference), stores @p type and @p run_fn, and marks the scheduling state
 * as @ref VELO_TASK_STATUS_INIT.  Call @ref velo_task_mailbox_init
 * separately if the task needs to receive messages.
 *
 * @note @p run_fn must not be NULL. Passing a NULL function pointer will result
 *       in undefined behavior when the task is executed.
 *
 * @param hdr    Pointer to the header embedded as the first member of the
 *               concrete task struct. No-op if NULL.
 * @param type   8-bit discriminator identifying the concrete task subclass.
 * @param run_fn Polymorphic execution callback; must not be NULL.
 */
void velo_task_header_init(velo_task_header_t *hdr, uint8_t type,
                           velo_task_status_t (*run_fn)(velo_task_header_t *));

/**
 * @brief Sets a task's scheduling priority band (@ref velo_task_priority_t).
 *
 * The priority is read when the task is enqueued, so set it BEFORE the first
 * @ref velo_scheduler_queue_task. A running task may change its own priority;
 * the new band takes effect on its next requeue (yield / wake). Out-of-range
 * values clamp to the NEAREST band — below -4 to CRITICAL (the highest;
 * its reservation is convention, not enforcement), above +3 to DEFERRED.
 * No-op if @p hdr is NULL.
 *
 * @warning Must run on the task's home scheduler thread (set-before-queue, or a
 * task re-prioritising itself). @c priority is a non-atomic bitfield sharing
 * a 32-bit word with state the runtime writes while the task is live (the
 * exact packing is types.h's business — see the layout comment there), so a
 * read-modify-write from another thread would race that word.
 *
 * @param hdr      Task header. No-op if NULL.
 * @param priority Desired band; clamped to [-4, +3] (the signed 8-band
 *                 ladder, types.h).
 */
void velo_task_set_priority(velo_task_header_t *hdr,
                            velo_task_priority_t priority);

/**
 * @brief Initialises a messaging-tier task header and allocates its mailbox.
 *
 * Initialises the embedded base header via @ref velo_task_header_init, marks
 * the task's tier as @ref VELO_TASK_TIER_MESSAGING, and allocates the mailbox
 * storage via @ref velo_task_mailbox_init. After this call the task can receive
 * messages (@ref velo_task_send) and @ref velo_task_mailbox_of returns its
 * mailbox.
 *
 * The matching teardown is @ref velo_task_destroy, which drains and frees the
 * mailbox eagerly on the terminal path; a holder's own
 * @ref velo_task_release repeats the gut as a net at the last reference.
 *
 * @param hdr    Pointer to the messaging header embedded as the first member of
 *               the concrete task struct. No-op if NULL.
 * @param type   8-bit discriminator identifying the concrete task subclass.
 * @param run_fn Polymorphic execution callback; must not be NULL.
 */
void velo_messaging_task_header_init(
    velo_messaging_task_header_t *hdr, uint8_t type,
    velo_task_status_t (*run_fn)(velo_task_header_t *));

/**
 * @brief Promotes an already-initialised LIGHT task to the messaging tier,
 *        allocating its mailbox now.
 *
 * For a task that embeds @ref velo_messaging_task_header_t but only *sometimes*
 * needs the mailbox: initialise it light (@ref velo_task_header_init on
 * @c &hdr->base) and call this at the point the capability is actually
 * required, so the ring (@ref VELO_CONFIG_MBOX_CAPACITY pointers — kilobytes)
 * is paid for only where it is used. The storage for the mailbox *struct* is
 * already there; this fills it in and raises @c tier, after which @ref
 * velo_task_mailbox_of returns it and @ref velo_task_send accepts the task.
 * Idempotent: a call on a task that is already messaging-tier succeeds and
 * changes nothing.
 *
 * CONTRACT — the task promotes ITSELF, from its own @c run_fn:
 * - @p hdr must be the messaging header embedded as the concrete task's first
 *   member (the same pointer @ref velo_messaging_task_header_init would take),
 *   zero-initialised or light-initialised. Promoting a header that is *not*
 *   embedded in one writes past the base header.
 * - Only the running task may promote itself. @c tier is a plain field that the
 *   delivery path reads, so a cross-thread promotion would race it.
 * - No message can be lost by promoting late: a light task REJECTS sends
 *   (@ref velo_task_send consults @ref velo_task_mailbox_of), so nothing was
 *   ever queued for the mailbox that did not exist.
 * - **Promote before the task becomes a discoverable send target.** A sender
 *   reads @c tier from ITS own thread (@ref velo_task_send → @ref
 *   velo_task_mailbox_of), so a remote sender racing the promotion is a plain
 *   data race on that field. Late promotion is therefore safe only while
 * nothing can address the task — for a task that is reachable by registry id
 * from another thread, promote it before registering it.
 *
 * @param hdr Messaging header to promote. No-op (returns false) if NULL.
 * @return true if the task is messaging-tier on return; false if the mailbox
 *         allocation failed, in which case the task is left LIGHT and
 * unchanged.
 */
bool velo_task_promote_messaging(velo_messaging_task_header_t *hdr);

/**
 * @brief Allocates and initializes a simple task header.
 *
 * Calls malloc(sizeof(velo_task_header_t)), initializes it via
 * @ref velo_task_header_init, and returns the pointer. Equivalent to calling
 * velo_task_header_init on a freshly allocated header.
 *
 * @param type   8-bit discriminator identifying the task type.
 * @param run_fn Polymorphic execution callback. If NULL, the task may not be
 *               executed by the scheduler.
 *
 * @return Pointer to the newly allocated and initialized task header, or NULL
 *         if malloc failed. The caller owns the returned pointer and must call
 *         @ref velo_task_destroy when finished.
 */
velo_task_header_t *
velo_task_create(uint8_t type,
                 velo_task_status_t (*run_fn)(velo_task_header_t *));

/**
 * @brief Drop ONE reference to a task; when it is the last, free the task
 *        through the one teardown path — drain the mailbox (freeing any
 *        unconsumed envelopes), destroy the mailbox storage, release the
 *        task storage, free the allocation.
 *
 * The task-typed pairing of @ref velo_ref_dec's caller-frees contract: dec
 * says "that was the last reference", and this is the caller that knows what
 * a task's teardown IS. Use it wherever a holder lets go of a task — a
 * creation-reference drop, a park reference at a finalizer, a canary in a
 * test. Never free a task any other way: a bare `free()` on a
 * messaging-tier task leaks its ring and storage (the #64 bare-free class
 * this function closed).
 *
 * A release guts nothing until it is the LAST one: a holder releasing while
 * others still hold leaves the mailbox intact for them. (The TERMINAL path,
 * @ref velo_task_destroy, additionally guts eagerly — see there for why a
 * stack task needs that.)
 *
 * @param task Task to release. No-op if NULL.
 *
 * THE FREE IS DEFERRED, not immediate. A last reference retires the task into
 * the RETIRING thread's scheduler QSBR limbo; the memory is returned at a later
 * slice boundary, or by velo_scheduler_destroy. That is what lets a consumer
 * dereference a header it resolved through g_velo_task_registry (the shell's
 * kill and info) without racing the owner's free. An immediate free remains the
 * fallback on a thread with no scheduler, and when the retire cannot allocate.
 *
 * THE PRECONDITION THAT MAKES THE DEFERRAL WORTH ANYTHING: a task's REGISTRY
 * SLOT MUST BE CLEARED BEFORE ITS LAST RELEASE. The terminal path does this
 * (velo_task_notify_owner unregisters, then destroys), and it is why observing
 * a non-NULL slot implies the observer's epoch precedes the retire. Retiring a
 * task whose slot is still set is a use-after-free as soon as the grace period
 * elapses, and nothing enforces the ordering mechanically -- it is a contract.
 *
 * Only the HEADER block is protected in general; see task_gc_free in task.c.
 */
void velo_task_release(velo_task_header_t *task);

/**
 * @brief A KEEPALIVE: one task (the holder) keeping another (the kept) alive
 *        by a reference it drops exactly once, at whichever comes first of
 *        @ref velo_task_keepalive_drop or the holder's own last release.
 *
 * Embedded in the holder's task struct (no allocation, so taking one cannot
 * fail). The emitted C uses it for a frame borrower, which keeps alive the
 * task whose struct holds the arena and pools it borrows, so that task cannot
 * be freed under it when it gives up on the borrower first, and one per
 * long-lived destination a hidden spawn hands its child, keeping the task
 * whose struct holds that region. The holder's last
 * @ref velo_task_release drops the keepalive before the holder is retired,
 * so a teardown path that never runs the holder's own cleanup (a finalizer,
 * a ready-band drain, a registry sweep) still drops the reference.
 *
 * Zero-initialise and pass to @ref velo_task_keepalive; the links are the
 * runtime's. The holder may read @c kept on its own thread while it runs (it
 * changes only when the keepalive is dropped).
 */
typedef struct velo_task_keepalive {
    /** The task whose struct embeds this record; NULL once dropped. */
    velo_task_header_t *holder;
    /** The task kept alive (one reference held); NULL once dropped. */
    velo_task_header_t *kept;
    /** Process-wide list links, owned by the runtime. */
    struct velo_task_keepalive *prev;
    struct velo_task_keepalive *next;
} velo_task_keepalive_t;

/** How many keepalives one holder may hold at once: a frame borrow's and one
 *  per long-lived destination a hidden spawn hands its child. */
#define VELO_TASK_KEEPALIVES_PER_HOLDER_MAX 32

/**
 * @brief Keep @p kept alive for @p holder: takes a reference on @p kept and
 *        links @p ka (embedded in @p holder) into the process-wide list. A
 *        holder may hold several (each record taken once, and at most
 *        @ref VELO_TASK_KEEPALIVES_PER_HOLDER_MAX: asserted in debug builds),
 *        all dropped together.
 */
void velo_task_keepalive(velo_task_keepalive_t *ka, velo_task_header_t *holder,
                         velo_task_header_t *kept);

/**
 * @brief Drop every keepalive @p holder still has: unlinks each and, after
 *        the list's lock is released, releases each kept task's reference.
 *        Idempotent; NULL-safe; any thread.
 */
void velo_task_keepalive_drop(velo_task_header_t *holder);

/**
 * @brief What a task type releases when it is torn down after a PROVED
 *        settle (@ref velo_task_settle_set_proved): the memory the task owns
 *        outside its struct that a child may borrow (docs/async-terminate.md
 *        section 9.1). Runs at the task's last reference, on the releasing
 *        thread, with no scheduler running; must free only the task's own
 *        separately-allocated memory and be idempotent.
 */
typedef void (*velo_task_settle_release_fn_t)(velo_task_header_t *task);

/**
 * @brief Register @p release for every task whose run_fn is @p run_fn. A
 *        second registration of @p run_fn replaces its release (last writer
 *        wins: a library unloaded and another loaded at the same address must
 *        not keep a stale one). The table lives for the process. Returns
 *        false when the table is full; such a task's memory is not released
 *        at a settle.
 */
bool velo_task_settle_register(velo_task_run_fn_t run_fn,
                               velo_task_settle_release_fn_t release);

/**
 * @brief Set the SETTLE PROOF for the @p n schedulers in @p scheds: only once
 *        a run's settle has proved that no task homed on them can run again
 *        (the run drained on its own, its member threads are joined, and no
 *        noreturn extern thread of it is still running). While set, the last
 *        @ref velo_task_release of a registered task homed on one of them runs
 *        its release first; a task homed elsewhere (another engine in the
 *        process) gets none. `(NULL, 0)` clears it. The language cluster sets
 *        it at its shutdown join; the host clears it after its teardown, and
 *        the next boot clears it again.
 */
void velo_task_settle_set_proved(velo_scheduler_t *const *scheds, uint32_t n);

/** @brief Is the settle proof set for any scheduler? */
bool velo_task_settle_proved(void);

/**
 * @brief Terminal teardown: EAGERLY drain and destroy the mailbox and release
 *        the task storage, then release the task's unwinding reference if it
 *        holds one (@ref velo_task_release_unwinding), then the caller's
 *        reference (@ref velo_task_release).
 *
 * So this drops TWO references for a task that ran a suspending cleanup, and
 * one otherwise. Both are the task's own, never the caller's.
 *
 * The resource gut is eager HERE and repeated as a net at the last release
 * (both halves are idempotent): destroy is the terminal path, and "the
 * runtime releases what it provisioned when the task terminates" must hold
 * for a STACK or EMBEDDED task too — one whose count never reaches zero
 * because its memory belongs to its frame, not to a reference. Deferring the
 * gut to the last release alone was tried and leaked exactly that class.
 *
 * Use this whenever a task reaches a terminal state (SUCCESS, FAILURE) or is
 * forcibly evicted from a queue.
 *
 * @param task Pointer to the task header to destroy. No-op if NULL.
 */
void velo_task_destroy(velo_task_header_t *task);

/**
 * @brief Drives a task to completion by re-entering its @c run_fn while it
 * yields — the engine-level primitive for running a task WITHOUT a scheduler.
 *
 * Promotes a pre-start task once (@c INIT → @c READY, what a creator does
 * before queuing — the scheduler does NOT rewrite @c sched_state on re-queue,
 * so a yielded task re-enters in YIELD exactly as it would under the
 * scheduler) and calls @c run_fn until it returns a status other than
 * @ref VELO_TASK_STATUS_YIELD. Replaces the hand-rolled
 * `do { st = run_fn(task); } while (st == YIELD)` loops.
 *
 * CONTRACT — the task must be drivable: its only suspension may be the
 * cooperative yield. A driven task has no scheduler, so nothing can ever wake
 * it: if @c run_fn returns @ref VELO_TASK_STATUS_BLOCKED or
 * @ref VELO_TASK_STATUS_BLOCKED_RECEIVE (or any other non-terminal,
 * non-yield status), that is a contract violation — the driver raises
 * @ref VELO_ERROR_TASK_BLOCKED and returns @ref VELO_TASK_STATUS_FAILURE
 * rather than spin or hang.
 *
 * Like scheduler dispatch, the driver installs the driven task's own storage
 * and exception frame in the thread-locals for the duration of each entry and
 * restores the caller's afterwards (a run_fn may nest a drive). It does no
 * @c cpu_ns accounting and takes no ownership — the caller keeps its
 * reference and calls @ref velo_task_destroy afterwards, exactly as with a
 * hand-rolled loop.
 *
 * ABANDONING a driven task (after a budget-exhausted YIELD, or a refusal)
 * without running it to completion skips its `terminate:` cleanup. To abandon
 * one, set @c sched_state to @ref VELO_TASK_STATUS_TERMINATING and re-enter
 * once (`task->run_fn(task)`) so the terminate label releases what the task
 * owns, then @ref velo_task_destroy it.
 *
 * That single re-entry suffices only for a STRAIGHT-LINE terminate. A task
 * whose cleanup can SUSPEND (see the termination contract below) may answer the
 * re-entry with a non-terminal status, leaving the rest of its cleanup unrun —
 * and a driver is exactly the context that cannot wake it, which is what the
 * @ref VELO_ERROR_TASK_BLOCKED refusal is about. Do not hand a suspending-
 * cleanup task to a driver expecting to abandon it cleanly.
 *
 * @param task      The task to drive. NULL (or a NULL @c run_fn) raises
 *                  @ref VELO_ERROR_INVALID_ARGUMENT and returns FAILURE.
 * @param max_steps Re-entry budget; 0 means unbounded. If the budget is
 *                  exhausted while the task still yields, returns
 *                  @ref VELO_TASK_STATUS_YIELD with the task resumable — a
 *                  later call continues where it left off.
 * @return The terminal status (@ref VELO_TASK_STATUS_SUCCESS or
 *         @ref VELO_TASK_STATUS_FAILURE), or YIELD on budget exhaustion.
 */
velo_task_status_t velo_task_drive(velo_task_header_t *task,
                                   uint64_t max_steps);

/**
 * @brief Records an exception into an error frame without a message string.
 *
 * Used by @ref VELO_RAISE_EXCEPTION when @c VELO_CONFIG_TINY is set. Writes
 * only the error code and source location; the message field is absent in that
 * build configuration.
 *
 * @param err   Pointer to the exception frame embedded in the task header.
 * @param code  Application error code (@ref velo_error_code_t or raw int32_t).
 * @param file  Source file name, typically @c __FILE__.
 * @param line  Source line number, typically @c __LINE__.
 */
void velo_internal_raise_tiny(velo_task_error_t *err, int32_t code,
                              const char *file, uint32_t line);

#if !VELO_CONFIG_TINY
/**
 * @brief Records an exception into an error frame including a message string.
 *
 * Used by @ref VELO_RAISE_EXCEPTION in standard (non-tiny) builds. Copies
 * @p msg into the fixed-size @c error_msg buffer via formatted string copy,
 * ensuring the string is always NUL-terminated even if truncated.
 *
 * @param err   Pointer to the exception frame embedded in the task header.
 * @param code  Application error code (@ref velo_error_code_t or raw int32_t).
 * @param file  Source file name, typically @c __FILE__.
 * @param line  Source line number, typically @c __LINE__.
 * @param msg   Human-readable description of the failure. May be NULL.
 */
void velo_internal_raise_full(velo_task_error_t *err, int32_t code,
                              const char *file, uint32_t line, const char *msg);
#endif

/**
 * @brief Safely retrieves the error message from a task's exception frame.
 *
 * @param task Pointer to the task header. Returns empty string if NULL.
 * @return Pointer to the error message (may be empty). Never returns NULL.
 */
const char *velo_task_get_error_msg(velo_task_header_t *task);

/**
 * @brief Where the running task's active exception frame is cached.
 *
 * The scheduler points this at a task's retained frame (if it declared
 * @c .storage.exception) before dispatch, or leaves it NULL so the per-thread
 * fallback is used. Defined in task.c; reached through @ref
 * velo_task_exception_frame, not directly.
 */
extern VELO_THREAD_LOCAL velo_task_error_t *tl_velo_exception_frame;

/**
 * @brief The active exception frame to WRITE — @ref tl_velo_exception_frame, or
 *        a per-thread fallback when none is set (e.g. a directly-driven task).
 *
 * Never NULL. Used by @ref VELO_RAISE_EXCEPTION / @ref VELO_TASK_SET_ERROR so a
 * raise always has somewhere to land. The exception frame is not embedded
 * in the task header.
 */
velo_task_error_t *velo_task_exception_frame(void);

/**
 * @brief The exception frame to READ for @p task: its retained frame if it
 *        declared one, else the active frame (@ref velo_task_exception_frame).
 *
 * Never NULL. The retained frame survives the run (post-mortem inspectable);
 * the active frame is valid while/just after the task runs.
 */
velo_task_error_t *velo_task_exception(velo_task_header_t *task);

/**
 * @brief Records a system exception state onto an active task context.
 *
 * @details Captures precise diagnostic telemetry (__FILE__ and __LINE__)
 * alongside an internal error code. This macro dynamically modifies its
 * behavior and binary footprint based on the project's build profile:
 *
 * - **Standard Mode** (VELO_CONFIG_TINY=0): Captures full debugging telemetry,
 *   including the descriptive message string via an internal string copy
 * pipeline.
 * - **Tiny Mode** (VELO_CONFIG_TINY=1): Erases the string literal parameter at
 *   compile-time to save critical SRAM/Flash storage. The trailing argument is
 *   safely discarded.
 *
 * @param task_hdr Pointer to the task tracking header object.
 * @param code     Application-specific diagnostic error enumeration code
 * (int32_t).
 * @param ...      [Standard Profile Only] Descriptive failure message string
 * literal.
 */
/* Writes the ACTIVE exception frame (velo_task_exception_frame): the running
 * task's retained frame if it declared one, else the per-thread fallback. The
 * @c task_hdr argument is evaluated (for any side effects) but does not name
 * the frame — the frame is not in the header (see docs/task-storage-spec.md).
 */
#if VELO_CONFIG_TINY
/* TINY Profile: The msg string argument is accepted but entirely erased */
#define VELO_RAISE_EXCEPTION(task_hdr, code, ...)                              \
    ((void)(task_hdr), velo_internal_raise_tiny(velo_task_exception_frame(),   \
                                                (code), __FILE__, __LINE__))
#else
/* Standard Profile: Maps arguments directly to the full string-copy logic */
#define VELO_RAISE_EXCEPTION(task_hdr, code, message_str)                      \
    ((void)(task_hdr),                                                         \
     velo_internal_raise_full(velo_task_exception_frame(), (code), __FILE__,   \
                              __LINE__, (message_str)))
#endif

/* ========================================================================== */
/* TASK EXECUTION RETURN CONVENIENCE MACROS                                   */
/* ========================================================================== */

/**
 * @brief Convenience macro for task functions to yield control back to the
 * scheduler.
 *
 * Updates the task header's scheduling state to YIELD and returns the status
 * code. The task resumes from the beginning (after the VELO_TASK_ENTRY dispatch
 * point). Use this when your task has more work to do but wants to allow other
 * tasks a chance to run. If you need to resume from a specific point instead of
 * restarting, use VELO_TASK_YIELD_RESUME.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 */
#define VELO_TASK_YIELD(self)                                                  \
    do {                                                                       \
        (self)->sched_state = VELO_TASK_STATUS_YIELD;                          \
        return VELO_TASK_STATUS_YIELD;                                         \
    } while (0)

/**
 * @brief Record a task's resume state, asserting it fits the field.
 *
 * `user_state` is 10 bits (0..1023, narrowed in Q1b slice 2 — see types.h for
 * why those bits were affordable). A value above the ceiling TRUNCATES, and a
 * task then resumes at the WRONG dispatch label: the worst failure this header
 * can produce, and a silent one. This asserts in debug builds so it is not.
 *
 * PARTIAL NET, deliberately named as such: many tasks assign `user_state`
 * directly rather than through a macro, and those bypass this check. It is
 * still worth having — the two unbounded producers are covered elsewhere and
 * better: emitted C is refused at VELO_CG_MAX_TASK_STATES (1023) by the
 * codegen gate, and hand-written state machines use small dispatch labels (the
 * largest in the tree is 60). Prefer this macro in new code.
 */
#define VELO_TASK_SET_USER_STATE(self, st)                                     \
    do {                                                                       \
        /* BOUND ONCE: the assert vanishes under NDEBUG, so evaluating `st`    \
         * twice would run a caller's side effect once in Release and twice    \
         * in Debug. */                                                        \
        unsigned velo__st = (unsigned)(st);                                    \
        assert(velo__st <= VELO_TASK_USER_STATE_MAX &&                         \
               "user_state is 10 bits: a larger value truncates and the task " \
               "resumes at the wrong label");                                  \
        (self)->user_state = velo__st;                                         \
    } while (0)

/**
 * @brief Yield and save a resumption point for stackless coroutine dispatch.
 *
 * Like VELO_TASK_YIELD, but saves the current resumption point so execution can
 * continue from this exact location on the next entry, instead of restarting
 * from the READY: label.
 *
 * The macro itself defines the label `<resume_state>_label` directly after its
 * embedded return statement — do NOT write the label manually (that would be a
 * duplicate-label compile error). Code following the macro is the resume point:
 *
 *   // ... work before the yield ...
 *   VELO_TASK_YIELD_RESUME(self, STATE_NAME);
 *   // Execution resumes here on re-entry (dispatcher jumps to the label
 *   // the macro defined above)
 *
 * This works in tandem with VELO_TASK_READY_ENTRY_*, which dispatches on the
 * saved user_state and jumps to the matching label.
 *
 * LOOPING: a state may appear in only one VELO_TASK_YIELD_RESUME per function
 * (one label definition). To yield again and resume at the SAME point, use
 * plain VELO_TASK_YIELD(self) — user_state still holds the state, so the
 * dispatcher returns to the same label on re-entry. See the loop idiom in the
 * yield-resume documentation section below.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 * @param resume_state Identifier for the resumption point (creates a label).
 */
#define VELO_TASK_YIELD_RESUME(self, resume_state)                             \
    do {                                                                       \
        (self)->sched_state = VELO_TASK_STATUS_YIELD;                          \
        VELO_TASK_SET_USER_STATE(self, resume_state);                          \
        return VELO_TASK_STATUS_YIELD;                                         \
        resume_state##_label :;                                                \
    } while (0)

/* VELO_TASK_BLOCK (a bare "park until somebody else re-queues me") was
 * REMOVED (2026-08-18) after the publish-then-park census: it parked
 * registering with NOBODY, so its contract (a keeper reference plus a
 * hand-arranged wake) was unsatisfiable for ordinary code, every
 * production use it ever had was the keeper-assert race, and every
 * legitimate parking need has a registered primitive — velo_io_wait,
 * velo_task_sleep_ms, velo_future_await, VELO_TASK_BLOCK_RECEIVE, the
 * nursery join pin, VELO_TASK_UNWIND_BEGIN. The BLOCKED status itself
 * remains (the runtime's park arm; tests exercise it by returning it
 * directly). A job that publishes completion returns SUCCESS. */

/**
 * @brief Convenience macro for task functions to block waiting for a message.
 *
 * Updates the task header's scheduling state to BLOCKED_RECEIVE and returns it.
 * Use this when your task has drained its mailbox and wants to suspend until a
 * new message arrives.
 *
 * Unlike a bare BLOCKED park, the runtime re-queues this task AUTOMATICALLY
 * when a message is delivered into its mailbox — onto its own home scheduler —
 * so you do NOT need to arrange your own wakeup.  Simply return to this state
 * whenever the mailbox is empty.  See @ref VELO_TASK_STATUS_BLOCKED_RECEIVE.
 *
 * CONTRACT, and this is THE park that gets it wrong: the task must be held by a
 * reference other than the ready queue's, which the scheduler ASSERTS in debug
 * builds. A mailbox park registers with NOBODY — unlike a timer/fd/future park,
 * which enrols in a per-scheduler registry that takes a reference — so a task
 * whose only reference is the queue's (every nursery-spawned CHILD) is freed
 * the instant it parks. Take @ref velo_nursery_init's owner pin (an owner
 * joining) or
 * @ref VELO_TASK_UNWIND_BEGIN's reference (a cleanup that suspends) first. This
 * cost backlog #60 two wrong diagnoses before a refcount probe named it.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 */
#define VELO_TASK_BLOCK_RECEIVE(self)                                          \
    do {                                                                       \
        (self)->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;                \
        return VELO_TASK_STATUS_BLOCKED_RECEIVE;                               \
    } while (0)

/**
 * @brief @ref VELO_TASK_BLOCK_RECEIVE, but checks the TIER first and RAISES
 *        instead of parking a task that has no mailbox.
 *
 * A mailbox park has two preconditions. The scheduler asserts the first (the
 * task must be held by something other than the ready queue's reference — see
 * @ref VELO_TASK_BLOCK_RECEIVE). This macro enforces the second: the task must
 * actually HAVE a mailbox.
 *
 * Getting it wrong is the worst outcome available — a HANG. A light task's
 * mailbox park registers with nobody and nothing can ever wake it; worse, a
 * light nursery owner's @ref velo_nursery_drain returns `outstanding` without
 * draining, so its join never even observes a completion. That is not
 * hypothetical: a case-less `select` in a spawned VM child reached a mailbox
 * park on a light task and freed it — an ASan-confirmed use-after-free (backlog
 * #60 slice 2).
 *
 * USE THIS WHEREVER THE TIER IS A RUNTIME PROPERTY, which is now a real
 * category:
 * @ref velo_task_promote_messaging raises a task's tier when a capability is
 * first needed, so "is this task messaging?" is not answerable by
 * construction at every park site. Plain @ref VELO_TASK_BLOCK_RECEIVE stays
 * correct for a task that is messaging from birth.
 *
 * A MACRO, not a bare function, and deliberately: it mirrors a macro that
 * RETURNS from the @c run_fn, so a caller who copies that usage and writes a
 * function call as a bare statement would fall straight through into the code
 * after the intended park — silently running past a park, which is the very
 * class this guard exists to prevent. Both spellings behave identically here.
 *
 * On a tier violation it raises @ref VELO_ERROR_TASK_NOT_MESSAGING into the
 * task's exception frame and returns FAILURE — a raise rather than a bare
 * status, because a violation that fails with no frame is about as hard to
 * locate as the hang it replaces.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 */
#define VELO_TASK_BLOCK_RECEIVE_CHECKED(self)                                  \
    do {                                                                       \
        if (velo_task_mailbox_of(self) == NULL) {                              \
            VELO_RAISE_EXCEPTION((self), VELO_ERROR_TASK_NOT_MESSAGING,        \
                                 "a light task cannot park on a mailbox");     \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        (self)->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;                \
        return VELO_TASK_STATUS_BLOCKED_RECEIVE;                               \
    } while (0)

/**
 * @brief Convenience macro for task functions to signal successful completion.
 *
 * Updates the task header's scheduling state to SUCCESS and returns the status
 * code. Use this when your task has finished all its work successfully and is
 * ready to be cleaned up and removed from the scheduler.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 */
#define VELO_TASK_SUCCEED(self)                                                \
    do {                                                                       \
        (self)->sched_state = VELO_TASK_STATUS_SUCCESS;                        \
        return VELO_TASK_STATUS_SUCCESS;                                       \
    } while (0)

/**
 * @brief Convenience macro for task functions to signal completion with
 * failure.
 *
 * Updates the task header's scheduling state to FAILURE and returns the status
 * code. Use this when your task encounters an unrecoverable error. Before
 * returning, consider using VELO_RAISE_EXCEPTION() to record diagnostic
 * information.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 */
#define VELO_TASK_FAIL(self)                                                   \
    do {                                                                       \
        (self)->sched_state = VELO_TASK_STATUS_FAILURE;                        \
        return VELO_TASK_STATUS_FAILURE;                                       \
    } while (0)

/**
 * @brief Mark the task as unwinding. Place it at the top of `terminate:`.
 *
 * Required ONLY of a task whose cleanup can SUSPEND (park on its children, on
 * its own writer, …). A straight-line terminate may omit it and behaves exactly
 * as before.
 *
 * Why a flag rather than @c sched_state: cleanup that parks loses TERMINATING.
 * @ref VELO_TASK_BLOCK_RECEIVE overwrites @c sched_state with BLOCKED_RECEIVE,
 * and the wake overwrites that with READY — which is precisely what lets a
 * suspended cleanup RESUME (the READY entry arm restores locals and dispatches
 * on @c user_state, landing back at the park point inside terminate). The cost
 * of that convenience is that "I am unwinding" has nowhere to live, so a second
 * @ref VELO_TASK_SIGNAL_TERMINATE would re-enter cleanup from the TOP and run
 * it twice. This macro is what @c velo_task_apply_signal consults to refuse.
 *
 * It also takes the task's UNWINDING REFERENCE (obligation (a) in the
 * termination contract below relies on this for LIVENESS, not just for the
 * double-terminate guard), and that is what makes a
 * suspending cleanup safe to write at all. A parked task is off every ready
 * band, so it is kept alive by whatever registry it parked on — and a bare
 * VELO_TASK_BLOCK_RECEIVE registers with nobody. For a task whose only other
 * reference is the ready queue's (a nursery child: velo_nursery_spawn drops the
 * creation reference after queuing), the scheduler's pop-reference drop would
 * take the count to ZERO and free the task at the very moment its cleanup
 * suspends. Holding a reference for the whole cleanup phase closes that by
 * construction, for every wait, instead of once per park primitive.
 *
 * Idempotent — running it twice takes one reference, not two. The reference is
 * released by @ref velo_task_release_unwinding, which @ref velo_task_destroy
 * calls and which each scheduler-teardown finalizer calls for the tasks still
 * parked on it. Both halves are required: a parked task is in no ready band, so
 * the scheduler's drain loop never reaches it and `velo_task_destroy` is never
 * called on it — the finalizer is its only release path. This is the
 * termination-cleanup invariant below, applied to a reference instead of a
 * registration.
 *
 * CAUTION: this macro removes the escape a TERMINATE signal would otherwise be
 * — a second signal cannot force the straight-line path. The escape is the
 * cleanup-wait budget (@ref velo_engine_set_shutdown_deadline_ms), and it is
 * OPT-IN and PER PROCESS: unset, a cleanup that waits forever still hangs the
 * task unrecoverably. Obligation (c) in the termination contract below is
 * therefore still a rule and not advice — the budget bounds the damage, it does
 * not license waiting on something you cannot cancel.
 *
 * @param self Pointer to the task header (velo_task_header_t*). Required.
 */
#define VELO_TASK_UNWIND_BEGIN(self)                                           \
    do {                                                                       \
        if (!(self)->unwinding) {                                              \
            (self)->unwinding = 1;                                             \
            velo_ref_inc(&(self)->refc);                                       \
        }                                                                      \
    } while (0)

/**
 * @brief Whether @p self has entered its `terminate:` cleanup phase.
 *
 * True from the moment the task ran @ref VELO_TASK_UNWIND_BEGIN, INCLUDING
 * while it is parked mid-cleanup. NULL-safe (returns false).
 *
 * THREAD RULE: read it on the target's HOME scheduler thread. The bit shares a
 * non-atomic 32-bit word with @c tier / @c report_to / @c owner_gen /
 * @c priority (types.h's layout comment is the authority), and its writers
 * (this task's own run_fn, and the check in velo_task_apply_signal) are
 * home-thread-only by the same rule. A cross-thread read is a data race.
 */
bool velo_task_is_unwinding(const velo_task_header_t *self);

/**
 * @brief Release the unwinding reference taken by @ref VELO_TASK_UNWIND_BEGIN,
 * if @p task holds one. NULL-safe, and a no-op on a task that never unwound.
 *
 * Idempotent by clearing the flag, which is required rather than defensive: a
 * task parked on BOTH a timer and an fd waiter is reached by two finalizers,
 * and `velo_task_destroy` runs twice on a task whose creator keeps a reference.
 *
 * RUNTIME AUTHORS: every path that can release a PARKED task must call this
 * BEFORE dropping its own reference — the scheduler finalizers do
 * (velo_scheduler_timer_fini / _io_fini / _future_fini). A parked task is off
 * every ready band, so nothing else will.
 *
 * The "before" is not style. This helper DEREFERENCES the task to test the
 * flag, so it must run while the task is still alive. For a parked task that is
 * NOT unwinding, the finalizer's own velo_task_release is the last
 * reference — call it first and this reads freed memory. The trap is quiet
 * because the ordering
 * is genuinely free in the unwinding case (two references are outstanding, so
 * neither decrement can be last).
 *
 * Note the flag-clear leaves @ref velo_task_is_unwinding reporting false for a
 * task released this way, even though its cleanup never finished. Harmless
 * today — only teardown clears it, and nothing runs afterwards — but a future
 * caller that resurrects such a task would find its double-terminate guard
 * disarmed.
 */
void velo_task_release_unwinding(velo_task_header_t *task);

/* ========================================================================== */
/* TASK TERMINATION CONTRACT */
/* ========================================================================== */

/**
 * @defgroup TaskTermination Task Termination and Graceful Shutdown
 * @brief Mandatory termination contract for all task implementations.
 * @{
 *
 * MANDATORY REQUIREMENT: Every task function MUST define a `terminate:` label
 * where it can cleanly shut down and release resources.
 *
 * RATIONALE:
 * Tasks may run indefinitely (yield loops, message waits). External contexts
 * (the scheduler, the engine, administrator commands) may need to terminate a
 * task immediately to:
 * - Shut down the entire runtime gracefully
 * - Recover from cascading failures
 * - Implement resource limits or timeouts
 * - Respond to user-initiated shutdown signals
 *
 * CONTRACT:
 * When a task's sched_state is set to VELO_TASK_STATUS_TERMINATING (by an
 * external actor), the scheduler's next dispatch will route the task to its
 * `terminate:` label. The task MUST:
 *
 * 1. Release all resources IT owns (heap buffers it allocated, file descriptors
 *    it opened, mailbox payloads it still holds, etc.)
 * 2. Perform safe cleanup without assumptions about scheduler state
 * 3. Return either VELO_TASK_SUCCEED() or VELO_TASK_FAIL() to signal completion
 *
 * What the task does NOT clean up — the RUNTIME does it automatically before
 * the terminate label runs: any per-scheduler registration the task was parked
 * on is cancelled by velo_task_apply_signal when it re-queues a parked task —
 * specifically its timer (velo_task_sleep_ms / *_timeout, see timer.h) and its
 * fd waiter (VELO_TASK_IO_WAIT / *_TIMEOUT, see io.h). So a terminated task
 * never leaves a stale timer or fd waiter behind, and its terminate label must
 * not try to cancel them (they are already gone). NOTE FOR RUNTIME AUTHORS: any
 * *new* per-scheduler, per-task registration (a future watchdog slot, a
 * priority-queue entry, …) MUST be added to velo_task_apply_signal's cancel set
 * AND released in the scheduler-teardown finalizer (there are THREE:
 * velo_scheduler_io_fini / velo_scheduler_timer_fini / velo_scheduler_future_
 * fini), or a terminated/torn-down task will leak or dangle. This is the
 * termination-cleanup invariant.
 *
 * COUNTING THE CALLS IN velo_scheduler_destroy GIVES FOUR, and the extra one
 * is not a fourth per-task registration: velo_scheduler_send_fini (the
 * backpressure wake cells, task_pipeline.h) holds FUTURES, never tasks. That
 * is the whole reason velo_task_send_wait parks through velo_future_await
 * instead of inventing a registry — the producer it parks IS a future
 * awaiter, so the cancel set and the finalizer set above already cover it,
 * and send_fini has no task reference to release and no
 * velo_nursery_teardown_scopes obligation. So the rule still reads "THREE
 * per-task finalizers"; a reader who counts four is looking at one that
 * registers no task.
 *
 * THE MAILBOX-PARKED LIST IS A FOURTH REGISTRATION AND FOLLOWS NEITHER HALF OF
 * THE RULE ABOVE, so do not derive its shape from the three: (a) its CANCEL is
 * discharged by velo_scheduler_queue_task rather than by apply_signal's cancel
 * set, which is sound because every revival of a BLOCKED_RECEIVE task funnels
 * there (message wake, TERMINATE, receive-timeout fire — all three end in
 * queue_task); and (b) its teardown release is an inline loop in
 * velo_scheduler_destroy that MUST RUN BEFORE ALL THREE FINALIZERS, because
 * timer_fini frees a receive-timeout task that is on the parked list AND the
 * timer heap — clearing afterwards reads freed memory. That ordering is the
 * one thing a reader following this contract would not derive; it is pinned by
 * test_receive_timeout_parked_task_survives_teardown, and the pin is only
 * visible under ASan (a plain Debug build passes with the order reversed). It
 * governs a new per-task REFERENCE just as much as a new registration —
 * velo_task_release_unwinding is exactly that case and had to be wired into all
 * three finalizers.
 *
 * GUARANTEE:
 * Once the terminate label is entered, the task's lifecycle is in its final
 * phase: no NEW work starts. The task's reference count is managed by the
 * scheduler; cleanup code should NOT call velo_task_destroy() — only release
 * owned resources.
 *
 * CLEANUP MAY SUSPEND. Terminate is not required to be straight-line: it may
 * park (VELO_TASK_BLOCK_RECEIVE) and resume where it left off, which is how a
 * task joins children it has cancelled before releasing what they borrow.
 *
 * Be precise about what the RUNTIME guarantees there, because it is less than
 * it looks: only that a second VELO_TASK_SIGNAL_TERMINATE becomes a no-op once
 * the task is unwinding. Nothing else distinguishes a cleanup resume from a
 * body resume — ANY wake (a message, a timer, an fd) routes through the same
 * velo_task_wake_on_message → READY → entry dispatch → user_state path. What
 * keeps a woken task inside its cleanup is the task's OWN user_state
 * bookkeeping, nothing more. Hence three obligations on a suspending cleanup,
 * all load-bearing:
 *
 * a. Run VELO_TASK_UNWIND_BEGIN at the top of `terminate:`. Parking overwrites
 *    sched_state, so TERMINATING does not survive the suspension; without the
 *    flag a second VELO_TASK_SIGNAL_TERMINATE re-enters cleanup at the TOP and
 *    runs it twice over already-released resources.
 * b. Record a cleanup-phase user_state BEFORE parking, and give it a resume
 *    label. A wake resumes at whatever user_state the task last recorded — an
 *    unrecorded one lands on the dispatch's `default:`, which fails the task.
 * c. Wait only on something the task itself ARRANGED and can itself CANCEL
 *    (its own children, its own writer). Waiting on anything else makes the
 *    hang unbounded — nothing else is obliged to finish so this task can exit.
 *    (Keeping the task ALIVE across the park is already handled: obligation (a)
 *    takes the unwinding reference. A bare VELO_TASK_BLOCK_RECEIVE registers
 *    with nobody, so without it a task whose last reference is the ready
 *    queue's — every nursery child — is freed as its cleanup suspends.)
 *
 * A straight-line terminate owes none of these and is unaffected. See
 * docs/async-terminate.md.
 *
 * EXAMPLE:
 * ```c
 * static velo_task_status_t my_task(velo_task_header_t *self) {
 *     my_task_t *task = VELO_CONTAINER_OF(self, my_task_t, header);
 *
 *     VELO_TASK_ENTRY_2(self, INIT, RUNNING);
 *
 *   INIT:
 *     task->buffer = malloc(4096);
 *     if (!task->buffer)
 *         VELO_TASK_FAIL(self);
 *     task->header.sched_state = VELO_TASK_STATUS_RUNNING;
 *     // fall through
 *
 *   RUNNING:
 *     // ... do work, yield if needed ...
 *     VELO_TASK_YIELD(self);
 *
 *   terminate:
 *     // Always clean up, even if partially initialized
 *     if (task->buffer) {
 *         free(task->buffer);
 *         task->buffer = NULL;
 *     }
 *     VELO_TASK_SUCCEED(self);
 * }
 * ```
 *
 * @see VELO_TASK_ENTRY_2, VELO_TASK_ENTRY_3, ... VELO_TASK_ENTRY_8
 * @}
 */

/* ========================================================================== */
/* TASK SELF-DESCRIPTION (info-query seam, backlog #8) */
/* ========================================================================== */

/**
 * @brief Where a queried task leaves a pointer to its @ref velo_task_info_t.
 *
 * Thread-local, like @c tl_velo_this_thread_scheduler_id. The @c INFO case of a
 * @c VELO_TASK_ENTRY_* dispatch stores the address of the task's
 * @ref VELO_TASK_INFO record here. @ref velo_task_request_info resets it to
 * NULL before the query and returns it after, so NULL means "the task reported
 * no info". Defined in task.c.
 */
extern VELO_THREAD_LOCAL const velo_task_info_t *tl_velo_task_info;

/**
 * @brief Declare a task's self-description record.
 *
 * Place as the FIRST statement of a task's @c run_fn, before its
 * @c VELO_TASK_ENTRY_* dispatch — the dispatch's @c INFO case reports the
 * record this macro declares. Because the @c ENTRY macros name @c
 * velo__task_info, a task that uses an @c ENTRY macro MUST declare it (omitting
 * this is a compile error), so every dispatched task self-describes.
 *
 * The Velo version built against and @c sizeof are filled in automatically; the
 * caller supplies its own major.minor.patch (each 0..65535), name, and
 * description.
 *
 * Optional @ref velo_task_info_t fields are set through the trailing variadic
 * arguments as designated initializers, so adding a field never disturbs
 * existing call sites:
 * @code
 *   VELO_TASK_INFO(0, 1, 0, "fib", "Fibonacci generator",
 *                  .flags = VELO_TASK_FLAG_SPAWNS_TASKS);
 * @endcode
 * Omitted optional fields are zero-initialised. New fields must be APPENDED to
 * the struct (never reordered) so @c struct_bytes stays a valid forward-compat
 * marker.
 *
 * @param maj  This task's own major version.
 * @param min  This task's own minor version.
 * @param pat  This task's own patch version.
 * @param nm   Short task name (string literal or static @c const char*).
 * @param desc One-line description (string literal or static @c const char*).
 * @param ...  Optional designated initialisers for further
 *             @ref velo_task_info_t fields.
 *
 * @note Invoked through a forwarding macro that appends an EMPTY trailing
 *       argument, so the inner `...` always receives at least one argument —
 *       ISO C requires that (C11 6.10.3p4), and the bare five-argument form
 *       would otherwise be a GNU extension `-Wpedantic` reports. That reaches
 *       past the library: the C backend emits a @c VELO_TASK_INFO with no
 *       optional fields into EVERY generated program, and the generated C is
 *       compiled by whatever compiler the user brings.
 */
#define VELO_TASK_INFO(...) VELO_EXPAND_(VELO_TASK_INFO_(__VA_ARGS__, ))
#define VELO_TASK_INFO_(maj, min, pat, nm, desc, ...)                          \
    static const velo_task_info_t velo__task_info = {                          \
        .struct_bytes = (uint16_t)sizeof(velo_task_info_t),                    \
        .velo = VELO_VERSION_CURRENT,                                          \
        .own = {(uint16_t)(maj), (uint16_t)(min), (uint16_t)(pat)},            \
        .name = (nm),                                                          \
        .description = (desc),                                                 \
        __VA_ARGS__}

/**
 * @brief Declare an anonymous (unversioned, unnamed) self-description.
 *
 * Shorthand for tasks that must satisfy the mandatory @ref VELO_TASK_INFO but
 * have nothing meaningful to report (e.g. throwaway test tasks): version 0.0.0,
 * empty name and description.
 */
#define VELO_TASK_INFO_ANON() VELO_TASK_INFO(0, 0, 0, "", "")

/**
 * @brief Ask a task to report its @ref velo_task_info_t.
 *
 * Resets @ref tl_velo_task_info, invokes @p task's @c run_fn with a light query
 * task whose @c sched_state is @ref VELO_TASK_STATUS_INFO, and returns the
 * reported record (or NULL). A task built with @c VELO_TASK_INFO +
 * @c VELO_TASK_ENTRY_* answers from its dispatch and returns BEFORE touching
 * its own state.
 *
 * CONTRACT: only safe on info-aware tasks (those using @c VELO_TASK_INFO with a
 * @c VELO_TASK_ENTRY_* dispatch). A @c run_fn that dereferences its own
 * concrete task before the @c ENTRY dispatch — or that does not use one at all
 * — would run its body against the light query header and corrupt memory. Call
 * on the task's own thread (the result is thread-local). NULL task or a NULL @c
 * run_fn yields NULL.
 *
 * @param task Task whose @c run_fn is queried.
 * @return The task's info record, or NULL if it reported none.
 */
const velo_task_info_t *velo_task_request_info(velo_task_header_t *task);

/**
 * @brief True if @p run_fn is one of the spawn targets declared in @p info.
 *
 * Linear scan of @c info->spawns by @c run_fn identity — the runtime membership
 * check behind @ref VELO_NURSERY_SPAWN, which lets a task choose its spawn
 * target dynamically among the kinds it declared in @ref VELO_TASK_INFO. NULL
 * @p info or @p run_fn yields false.
 *
 * @param info   A task's self-description (its @c spawns manifest).
 * @param run_fn Candidate child entry point.
 * @return Whether @p run_fn is a declared spawn target.
 */
bool velo_task_spawn_declared(const velo_task_info_t *info,
                              velo_task_run_fn_t run_fn);

/**
 * @brief True if @p events are covered by the I/O capabilities declared in
 *        @p info.
 *
 * The runtime check behind @ref VELO_TASK_IO_WAIT: every requested event bit
 * (@c VELO_IO_READ / @c VELO_IO_WRITE) must be permitted by the union of the
 * task's declared @c io access masks. Enforcement is by access mode, not fd.
 * NULL @p info or an empty manifest yields false.
 *
 * @param info   A task's self-description (its @c io manifest).
 * @param events Requested I/O events.
 * @return Whether the wait is within the declared I/O capabilities.
 */
bool velo_task_io_allowed(const velo_task_info_t *info, int events);

/* ========================================================================== */
/* TASK STORAGE (spec-driven; see docs/task-storage-spec.md) */
/* ========================================================================== */

/**
 * @brief Where the running task's provisioned storage block is cached.
 *
 * Thread-local, like @ref tl_velo_task_info. The scheduler sets it from
 * @c task->storage around each dispatch (save/restore), and @ref
 * velo_task_storage_ensure refreshes it on the first run after provisioning, so
 * the running task reaches its own storage cheaply (one TLS read at entry).
 * NULL when the current task declared no storage. Defined in task.c.
 */
extern VELO_THREAD_LOCAL velo_task_storage_block_t *tl_velo_task_storage;

/**
 * @brief Provision @p self's storage from @p info on first run, and cache it in
 *        @ref tl_velo_task_storage.
 *
 * Folded into the @c VELO_TASK_ENTRY_* dispatch (where @c velo__task_info is in
 * scope), so only info-aware tasks provision — safely. Skips entirely when @c
 * sched_state is @ref VELO_TASK_STATUS_INFO, so the info-probe never provisions
 * onto its light query header. Provisions once (when @c self->storage is NULL),
 * then only refreshes the thread-local.
 */
void velo_task_storage_ensure(velo_task_header_t *self,
                              const velo_task_info_t *info);

/**
 * @brief Free @p task's provisioned storage block and clear the pointer.
 *
 * NULL-safe and idempotent. The runtime calls this on a task's terminal path
 * (via @ref velo_task_destroy). Call it directly only to reclaim a
 * caller-owned task that the runtime never destroys — the storage analogue of
 * @ref velo_task_mailbox_destroy (e.g. a stack-allocated task driven by hand in
 * a test).
 */
void velo_task_storage_release(velo_task_header_t *task);

/**
 * @brief The calling task's own task-lifetime arena, or NULL if it declared
 *        none.
 *
 * Reads @ref tl_velo_task_storage, so it is valid only inside a `run_fn` on a
 * scheduler thread. Unlike @ref velo_scheduler_arena (slice-reset, shared),
 * this arena persists across the task's yields and is private to the task — use
 * it for state that must outlive a yield, with `velo_arena_mark`/`_rewind` for
 * per-`run_fn` scratch within it.
 */
velo_arena_t *velo_task_arena_self(void);

/**
 * @brief The calling task's @p index-th declared stack, or NULL if it has none.
 *
 * Indexes the running task's provisioned stacks in @ref velo_task_storage_t
 * declaration order. The @c VELO_TASK_STORE_* macros use this; callers normally
 * use the macros, not this directly. Valid only inside a `run_fn`. Inline so
 * the hot push/pop path is a TLS read + array index (no call).
 */
static inline velo_task_stack_t *
velo_task_stack(unsigned index)
{
    if (tl_velo_task_storage == NULL ||
        index >= tl_velo_task_storage->stack_count) {
        return NULL;
    }
    return &tl_velo_task_storage->stacks[index];
}

/**
 * @brief Grow @p stack (double its slots) from the calling task's arena.
 *
 * The overflow path behind @c VELO_TASK_STORE_PUSH: allocates a larger buffer
 * from the task arena, copies the contents, and re-points base/top/max — so a
 * raw pointer INTO the stack is invalidated (copy values out, never hold a slot
 * pointer across a push). Returns false on allocation failure.
 */
bool velo_task_stack_grow(velo_task_stack_t *stack);

/* ========================================================================== */
/* TASK STORAGE STACKS (typed, growable; see docs/task-storage-spec.md) */
/* ========================================================================== */

/**
 * @brief Push @p val (of @p type) onto the @p idx-th declared stack of @p self.
 *
 * Grows the stack from the task arena on overflow (no fixed cap); only an
 * allocation failure raises @c VELO_ERROR_STACK_OVERFLOW (an unknown @p idx
 * raises @c VELO_ERROR_INVALID_ARGUMENT), returning FAILURE from the calling
 * `run_fn`. @p type must match the declared @c element_size — debug-asserted.
 */
#define VELO_TASK_STORE_PUSH(self, idx, type, val)                             \
    do {                                                                       \
        velo_task_stack_t *velo__s = velo_task_stack(idx);                     \
        if (velo__s == NULL) {                                                 \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_INVALID_ARGUMENT);          \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        assert(velo__s->element_size == sizeof(type));                         \
        if (velo__s->top + sizeof(type) > velo__s->max) {                      \
            if (!velo_task_stack_grow(velo__s)) {                              \
                VELO_TASK_SET_ERROR((self), VELO_ERROR_STACK_OVERFLOW);        \
                return VELO_TASK_STATUS_FAILURE;                               \
            }                                                                  \
        }                                                                      \
        *(type *)velo__s->top = (val);                                         \
        velo__s->top += sizeof(type);                                          \
    } while (0)

/**
 * @brief Pop the top of the @p idx-th stack into @p out (an lvalue of @p type).
 *
 * Underflow raises @c VELO_ERROR_STACK_UNDERFLOW and an unknown @p idx raises
 * @c VELO_ERROR_INVALID_ARGUMENT; both return FAILURE from the calling
 * `run_fn`.
 */
#define VELO_TASK_STORE_POP(self, idx, type, out)                              \
    do {                                                                       \
        velo_task_stack_t *velo__s = velo_task_stack(idx);                     \
        if (velo__s == NULL) {                                                 \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_INVALID_ARGUMENT);          \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        assert(velo__s->element_size == sizeof(type));                         \
        if (velo__s->top <= velo__s->base) {                                   \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_STACK_UNDERFLOW);           \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        velo__s->top -= sizeof(type);                                          \
        (out) = *(type *)velo__s->top;                                         \
    } while (0)

/**
 * @brief Copy the top of the @p idx-th stack into @p out without popping.
 *        Underflow / unknown @p idx raise @c VELO_ERROR_STACK_UNDERFLOW /
 *        @c VELO_ERROR_INVALID_ARGUMENT and return FAILURE.
 */
#define VELO_TASK_STORE_PEEK(self, idx, type, out)                             \
    do {                                                                       \
        velo_task_stack_t *velo__s = velo_task_stack(idx);                     \
        if (velo__s == NULL) {                                                 \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_INVALID_ARGUMENT);          \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        assert(velo__s->element_size == sizeof(type));                         \
        if (velo__s->top <= velo__s->base) {                                   \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_STACK_UNDERFLOW);           \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        (out) = *(type *)(velo__s->top - sizeof(type));                        \
    } while (0)

/**
 * @brief Discard the top of the @p idx-th stack (pop without reading).
 *
 * Uses the declared @c element_size, so no type argument. Underflow raises
 * @c VELO_ERROR_STACK_UNDERFLOW and an unknown @p idx raises
 * @c VELO_ERROR_INVALID_ARGUMENT; both return FAILURE from the calling
 * `run_fn`.
 */
#define VELO_TASK_STORE_DROP(self, idx)                                        \
    do {                                                                       \
        velo_task_stack_t *velo__s = velo_task_stack(idx);                     \
        if (velo__s == NULL) {                                                 \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_INVALID_ARGUMENT);          \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        if (velo__s->top <= velo__s->base) {                                   \
            VELO_TASK_SET_ERROR((self), VELO_ERROR_STACK_UNDERFLOW);           \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        velo__s->top -= velo__s->element_size;                                 \
    } while (0)

/* Single-eval, NULL-safe backings for the query macros below: an unknown index
 * reads as empty / size 0 rather than dereferencing the accessor's NULL. */
static inline bool
velo_task_store_is_empty(unsigned index)
{
    velo_task_stack_t *s = velo_task_stack(index);
    return s == NULL || s->top == s->base;
}

static inline size_t
velo_task_store_count(unsigned index, size_t element_size)
{
    velo_task_stack_t *s = velo_task_stack(index);
    return (s == NULL) ? 0 : (size_t)(s->top - s->base) / element_size;
}

/** @brief True if the @p idx-th stack is empty (or @p idx is unknown). */
#define VELO_TASK_STORE_IS_EMPTY(idx) velo_task_store_is_empty(idx)

/** @brief Number of @p type-sized elements on the @p idx-th stack (0 if @p idx
 *         is unknown). */
#define VELO_TASK_STORE_SIZE(idx, type)                                        \
    velo_task_store_count((idx), sizeof(type))

/**
 * @brief True if the running Velo is new enough to load the task @p info
 *        describes.
 *
 * Genuine ABI-floor negotiation (unlike the advisory @c requested_caps): the
 * task declares the minimum Velo it needs (@c info->min_velo), and this
 * compares it against the *authoritative* runtime version (@ref
 * VELO_VERSION_CURRENT) — a value the task cannot forge. Compatible iff the
 * runtime version is >= the declared floor (lexicographic major.minor.patch),
 * so a @c 0.0.0 floor accepts any runtime. A future plugin loader rejects a
 * task for which this is false.
 *
 * @param info A task's self-description (its @c min_velo floor).
 * @return Whether the running Velo satisfies the floor. NULL @p info → false.
 */
bool velo_task_abi_compatible(const velo_task_info_t *info);

/* ========================================================================== */
/* TASK ENTRY DISPATCH MACROS (Stackless Coroutine Resume Points) */
/* ========================================================================== */

/**
 * @brief Generates a dispatch switch that resumes a task at a labeled entry
 * point based on its last-known sched_state.
 *
 * For stackless coroutine patterns: task returns with a state value, and on
 * re-entry, the dispatcher jumps to the label corresponding to that state.
 *
 * The macro expands to:
 * ```c
 * switch((self)->sched_state) {
 *     case VELO_TASK_STATUS_STATE1: goto STATE1;
 *     case VELO_TASK_STATUS_STATE2: goto STATE2;
 *     ...
 *     default: VELO_TASK_FAIL(self);
 * }
 * ```
 *
 * The caller must define labels matching each state name (e.g., `STATE1:`,
 * `STATE2:`).
 *
 * Available variants: VELO_TASK_ENTRY_2() through VELO_TASK_ENTRY_8()
 * for 2 through 8 resume points respectively.
 *
 * @param self Pointer to task header. All state names must be valid labels
 *             (identifiers) and correspond to VELO_TASK_STATUS_* enum values
 *             (macro token-pastes `VELO_TASK_STATUS_` prefix).
 *
 * @example
 * ```c
 * static velo_task_status_t my_task(velo_task_header_t *self) {
 *     my_task_t *task = VELO_CONTAINER_OF(self, my_task_t, header);
 *
 *     VELO_TASK_ENTRY_3(self, INIT, RUNNING, CLEANUP);
 *
 *   INIT:
 *     task->value = 0;
 *     task->header.sched_state = VELO_TASK_STATUS_RUNNING;
 *     // fall through
 *
 *   RUNNING:
 *     task->value++;
 *     if (task->value < 10)
 *         VELO_TASK_YIELD(self);
 *     task->header.sched_state = VELO_TASK_STATUS_CLEANUP;
 *     // fall through
 *
 *   CLEANUP:
 *     VELO_TASK_SUCCEED(self);
 * }
 * ```
 */

#define VELO_TASK_ENTRY_1(self, s1)                                            \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_2(self, s1, s2)                                        \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_3(self, s1, s2, s3)                                    \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_##s3:                                            \
            goto s3;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_4(self, s1, s2, s3, s4)                                \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_##s3:                                            \
            goto s3;                                                           \
        case VELO_TASK_STATUS_##s4:                                            \
            goto s4;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_5(self, s1, s2, s3, s4, s5)                            \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_##s3:                                            \
            goto s3;                                                           \
        case VELO_TASK_STATUS_##s4:                                            \
            goto s4;                                                           \
        case VELO_TASK_STATUS_##s5:                                            \
            goto s5;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_6(self, s1, s2, s3, s4, s5, s6)                        \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_##s3:                                            \
            goto s3;                                                           \
        case VELO_TASK_STATUS_##s4:                                            \
            goto s4;                                                           \
        case VELO_TASK_STATUS_##s5:                                            \
            goto s5;                                                           \
        case VELO_TASK_STATUS_##s6:                                            \
            goto s6;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_7(self, s1, s2, s3, s4, s5, s6, s7)                    \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_##s3:                                            \
            goto s3;                                                           \
        case VELO_TASK_STATUS_##s4:                                            \
            goto s4;                                                           \
        case VELO_TASK_STATUS_##s5:                                            \
            goto s5;                                                           \
        case VELO_TASK_STATUS_##s6:                                            \
            goto s6;                                                           \
        case VELO_TASK_STATUS_##s7:                                            \
            goto s7;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_ENTRY_8(self, s1, s2, s3, s4, s5, s6, s7, s8)                \
    do {                                                                       \
        velo_task_storage_ensure((self), &velo__task_info);                    \
        switch ((self)->sched_state) {                                         \
        case VELO_TASK_STATUS_##s1:                                            \
            goto s1;                                                           \
        case VELO_TASK_STATUS_##s2:                                            \
            goto s2;                                                           \
        case VELO_TASK_STATUS_##s3:                                            \
            goto s3;                                                           \
        case VELO_TASK_STATUS_##s4:                                            \
            goto s4;                                                           \
        case VELO_TASK_STATUS_##s5:                                            \
            goto s5;                                                           \
        case VELO_TASK_STATUS_##s6:                                            \
            goto s6;                                                           \
        case VELO_TASK_STATUS_##s7:                                            \
            goto s7;                                                           \
        case VELO_TASK_STATUS_##s8:                                            \
            goto s8;                                                           \
        case VELO_TASK_STATUS_INFO:                                            \
            tl_velo_task_info = &velo__task_info;                              \
            return VELO_TASK_STATUS_SUCCESS;                                   \
        case VELO_TASK_STATUS_TERMINATING:                                     \
            goto terminate;                                                    \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_1(self, s1)                                      \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_2(self, s1, s2)                                  \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_3(self, s1, s2, s3)                              \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        case s3:                                                               \
            goto s3##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_4(self, s1, s2, s3, s4)                          \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        case s3:                                                               \
            goto s3##_label;                                                   \
        case s4:                                                               \
            goto s4##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_5(self, s1, s2, s3, s4, s5)                      \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        case s3:                                                               \
            goto s3##_label;                                                   \
        case s4:                                                               \
            goto s4##_label;                                                   \
        case s5:                                                               \
            goto s5##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_6(self, s1, s2, s3, s4, s5, s6)                  \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        case s3:                                                               \
            goto s3##_label;                                                   \
        case s4:                                                               \
            goto s4##_label;                                                   \
        case s5:                                                               \
            goto s5##_label;                                                   \
        case s6:                                                               \
            goto s6##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_7(self, s1, s2, s3, s4, s5, s6, s7)              \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        case s3:                                                               \
            goto s3##_label;                                                   \
        case s4:                                                               \
            goto s4##_label;                                                   \
        case s5:                                                               \
            goto s5##_label;                                                   \
        case s6:                                                               \
            goto s6##_label;                                                   \
        case s7:                                                               \
            goto s7##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

#define VELO_TASK_READY_ENTRY_8(self, s1, s2, s3, s4, s5, s6, s7, s8)          \
    do {                                                                       \
        switch ((self)->user_state) {                                          \
        case s1:                                                               \
            goto s1##_label;                                                   \
        case s2:                                                               \
            goto s2##_label;                                                   \
        case s3:                                                               \
            goto s3##_label;                                                   \
        case s4:                                                               \
            goto s4##_label;                                                   \
        case s5:                                                               \
            goto s5##_label;                                                   \
        case s6:                                                               \
            goto s6##_label;                                                   \
        case s7:                                                               \
            goto s7##_label;                                                   \
        case s8:                                                               \
            goto s8##_label;                                                   \
        default:                                                               \
            VELO_TASK_FAIL(self);                                              \
        }                                                                      \
    } while (0)

/* ========================================================================== */
/* STACKLESS COROUTINE YIELD-RESUME PATTERN                                   */
/* ========================================================================== */

/**
 * @defgroup velo_task_yield_resume Stackless Coroutine Yield-Resume
 * @ingroup velo_task
 *
 * @brief Pattern for resuming task execution from a specific yield point.
 *
 * **When to use this pattern:**
 *
 * By default, when a task yields with VELO_TASK_YIELD(), it restarts from the
 * READY: label on the next entry. This is suitable for most tasks that process
 * work incrementally and can restart their flow each time.
 *
 * Use VELO_TASK_YIELD_RESUME and VELO_TASK_READY_ENTRY_* when you need to
 * resume execution from the exact point where you yielded, preserving local
 * state across yields (e.g., multi-step parsing, stateful streaming, or
 * resumable algorithms like the Fibonacci example below).
 *
 * **Pattern Overview:**
 *
 * 1. **Define user states** — Use VELO_TASK_STATES_N (or an enum) for each
 *    resumption point:
 *
 *    ```c
 *    VELO_TASK_STATES_3(STATE_PARSE, STATE_VALIDATE, STATE_FINALIZE);
 *    ```
 *
 * 2. **Dispatch sched_state, then user_state** — Under the real scheduler a
 *    yielded task is re-queued WITHOUT resetting sched_state, so re-entries
 *    arrive in the YIELD state, not READY. Route both into one user-state
 *    dispatcher:
 *
 *    ```c
 *    VELO_TASK_ENTRY_2(self, READY, YIELD);
 *
 *  READY:
 *  YIELD:
 *    VELO_TASK_READY_ENTER_3(self, STATE_PARSE, STATE_VALIDATE,
 * STATE_FINALIZE);
 *
 *  STATE_PARSE_label:   // first state only: write this label manually,
 *    // ...             // since no yield below defines it
 *    ```
 *
 * 3. **Yield and save the next resumption state** — VELO_TASK_YIELD_RESUME()
 *    saves the state and DEFINES the label itself; the code following the
 *    macro is the resume point. Never write `NAME_label:` by hand for a
 *    state that is yielded to (duplicate-label compile error):
 *
 *    ```c
 *    // ... parsing work ...
 *    VELO_TASK_YIELD_RESUME(self, STATE_VALIDATE);
 *    // ... validation work — execution resumes here on next entry ...
 *    ```
 *
 * **Looping (resuming at the same point repeatedly):**
 *
 * Each state may be the target of only one VELO_TASK_YIELD_RESUME per
 * function, because the macro defines that state's label. To yield again and
 * resume at the SAME point — one loop iteration per scheduler entry — use
 * plain VELO_TASK_YIELD(self): user_state still holds the state, so the
 * dispatcher returns to the same label on re-entry:
 *
 * ```c
 * VELO_TASK_YIELD_RESUME(self, STATE_STEP);  // defines STATE_STEP_label
 * // one iteration of work...
 * if (!done)
 *     VELO_TASK_YIELD(self);   // loop: re-enters at STATE_STEP_label
 * VELO_TASK_SUCCEED(self);
 * ```
 *
 * **Complete Example** (verified in tests/integration/test_fib_yield_resume.c):
 *
 * ```c
 * typedef struct {
 *     velo_task_header_t header;
 *     uint32_t n, i;
 *     uint64_t a, b;   // preserved across yields; result ends up in b
 * } fib_task_t;
 *
 * VELO_TASK_STATES_2(FIB_INIT, FIB_STEP);
 *
 * static velo_task_status_t
 * fib_run(velo_task_header_t *self)
 * {
 *     fib_task_t *task = VELO_CONTAINER_OF(self, fib_task_t, header);
 *
 *     VELO_TASK_ENTRY_2(self, READY, YIELD);
 *
 *   READY:
 *   YIELD:
 *     VELO_TASK_READY_ENTER_2(self, FIB_INIT, FIB_STEP);
 *
 *   FIB_INIT_label:
 *     task->a = 0;
 *     task->b = 1;
 *     task->i = 1;
 *     if (task->n <= 1) {
 *         task->b = task->n;
 *         VELO_TASK_SUCCEED(self);
 *     }
 *     VELO_TASK_YIELD_RESUME(self, FIB_STEP);  // defines FIB_STEP_label
 *
 *     // One addition per scheduler entry; resumes here while
 *     // user_state == FIB_STEP.
 *     uint64_t next = task->a + task->b;
 *     task->a = task->b;
 *     task->b = next;
 *     if (++task->i < task->n)
 *         VELO_TASK_YIELD(self);  // loop back to FIB_STEP_label
 *
 *     VELO_TASK_SUCCEED(self);    // Fib(n) is in task->b
 *
 *   terminate:
 *     return VELO_TASK_STATUS_SUCCESS;
 * }
 * ```
 *
 * **Key Points:**
 *
 * - User states are arbitrary integers; use VELO_TASK_STATES_N for clarity.
 * - VELO_TASK_YIELD_RESUME(self, NAME) defines NAME_label itself; only the
 *   first state's label (never yielded to) is written manually.
 * - Each state may appear in at most one VELO_TASK_YIELD_RESUME per function;
 *   loop back to an existing resume point with plain VELO_TASK_YIELD(self).
 * - The scheduler re-queues yielded tasks with sched_state still YIELD, so
 *   the sched_state dispatcher needs both READY and YIELD entries feeding the
 *   user-state dispatcher.
 * - velo_task_header_init() leaves sched_state at INIT; set it to
 *   VELO_TASK_STATUS_READY before queuing, or the entry dispatch fails.
 * - Do not list TERMINATING in VELO_TASK_ENTRY_N — every variant already
 *   handles it (goto terminate); listing it is a duplicate-case error.
 *
 * **Ensuring State Consistency:**
 *
 * To prevent mismatches between enum definitions and dispatcher arguments, use
 * paired macros `VELO_TASK_STATES_N` and `VELO_TASK_READY_ENTER_N`:
 *
 * ```c
 * // Define states with explicit values (prevents accidental reordering)
 * VELO_TASK_STATES_3(STATE_INIT, STATE_RUN, STATE_DONE);
 *
 * // In task function at READY: label
 * VELO_TASK_READY_ENTER_3(self, STATE_INIT, STATE_RUN, STATE_DONE);
 * ```
 *
 * The numbered variant ensures you use matching count (3 states → ENTER_3).
 *
 * @see VELO_TASK_YIELD_RESUME
 * @see VELO_TASK_READY_ENTRY_1, VELO_TASK_READY_ENTRY_2, ...
 * VELO_TASK_READY_ENTRY_8
 * @see VELO_TASK_READY_ENTER_1, VELO_TASK_READY_ENTER_2, ...
 * VELO_TASK_READY_ENTER_8
 * @see VELO_TASK_STATES_1, VELO_TASK_STATES_2, ... VELO_TASK_STATES_8
 * @see VELO_TASK_ENTRY_*
 * @{
 */

/* ========================================================================== */
/* State definition and dispatcher pairing macros                             */
/* ========================================================================== */

/**
 * @brief Define task states with explicit values (0, 1, 2, ...).
 *
 * Use paired with VELO_TASK_READY_ENTER_N to ensure state names are consistent
 * between enum definition and dispatcher. Example:
 *
 *   VELO_TASK_STATES_3(STATE_INIT, STATE_PROCESS, STATE_DONE);
 *
 *   // In task function:
 *   VELO_TASK_READY_ENTER_3(self, STATE_INIT, STATE_PROCESS, STATE_DONE);
 */

// The arguments are enumerator NAMES in an enum body: an identifier cannot be
// parenthesised, so bugprone-macro-parentheses is a false positive for the
// whole VELO_TASK_STATES_N family.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define VELO_TASK_STATES_1(s1) enum { s1 = 0 }

#define VELO_TASK_STATES_2(s1, s2) enum { s1 = 0, s2 = 1 }

#define VELO_TASK_STATES_3(s1, s2, s3) enum { s1 = 0, s2 = 1, s3 = 2 }

#define VELO_TASK_STATES_4(s1, s2, s3, s4)                                     \
    enum { s1 = 0, s2 = 1, s3 = 2, s4 = 3 }

#define VELO_TASK_STATES_5(s1, s2, s3, s4, s5)                                 \
    enum { s1 = 0, s2 = 1, s3 = 2, s4 = 3, s5 = 4 }

#define VELO_TASK_STATES_6(s1, s2, s3, s4, s5, s6)                             \
    enum { s1 = 0, s2 = 1, s3 = 2, s4 = 3, s5 = 4, s6 = 5 }

#define VELO_TASK_STATES_7(s1, s2, s3, s4, s5, s6, s7)                         \
    enum { s1 = 0, s2 = 1, s3 = 2, s4 = 3, s5 = 4, s6 = 5, s7 = 6 }

#define VELO_TASK_STATES_8(s1, s2, s3, s4, s5, s6, s7, s8)                     \
    enum { s1 = 0, s2 = 1, s3 = 2, s4 = 3, s5 = 4, s6 = 5, s7 = 6, s8 = 7 }
// NOLINTEND(bugprone-macro-parentheses)

/**
 * @brief Dispatcher paired with VELO_TASK_STATES_N.
 *
 * Use at READY: label in task function. The numbered variant (_1, _2, ..., _8)
 * must match the count used in VELO_TASK_STATES_N. Example:
 *
 *   VELO_TASK_STATES_3(STATE_INIT, STATE_PROCESS, STATE_DONE);
 *
 *   static velo_task_status_t task_run(velo_task_header_t *self) {
 *       VELO_TASK_ENTRY_1(self, READY);
 *     READY:
 *       VELO_TASK_READY_ENTER_3(self, STATE_INIT, STATE_PROCESS, STATE_DONE);
 *       STATE_INIT_label:
 *       // ...
 *   }
 */

#define VELO_TASK_READY_ENTER_1(self, s1) VELO_TASK_READY_ENTRY_1(self, s1)

#define VELO_TASK_READY_ENTER_2(self, s1, s2)                                  \
    VELO_TASK_READY_ENTRY_2(self, s1, s2)

#define VELO_TASK_READY_ENTER_3(self, s1, s2, s3)                              \
    VELO_TASK_READY_ENTRY_3(self, s1, s2, s3)

#define VELO_TASK_READY_ENTER_4(self, s1, s2, s3, s4)                          \
    VELO_TASK_READY_ENTRY_4(self, s1, s2, s3, s4)

#define VELO_TASK_READY_ENTER_5(self, s1, s2, s3, s4, s5)                      \
    VELO_TASK_READY_ENTRY_5(self, s1, s2, s3, s4, s5)

#define VELO_TASK_READY_ENTER_6(self, s1, s2, s3, s4, s5, s6)                  \
    VELO_TASK_READY_ENTRY_6(self, s1, s2, s3, s4, s5, s6)

#define VELO_TASK_READY_ENTER_7(self, s1, s2, s3, s4, s5, s6, s7)              \
    VELO_TASK_READY_ENTRY_7(self, s1, s2, s3, s4, s5, s6, s7)

#define VELO_TASK_READY_ENTER_8(self, s1, s2, s3, s4, s5, s6, s7, s8)          \
    VELO_TASK_READY_ENTRY_8(self, s1, s2, s3, s4, s5, s6, s7, s8)

/* The families stop at 8 deliberately: a hand-written coroutine with more
 * resume states than that should write its dispatch as a plain
 * `switch (self->user_state)` of `goto`s (the exact expansion of these
 * macros), which has no arg-count step. The C backend's emitted code does the
 * same — it builds each task's dispatch switch directly from its own state
 * walk, so the once-generated velo/task_states.h (_9.._127 variants) is gone.
 */

/**
 * @}
 */

#endif // VELO_TASK_H
