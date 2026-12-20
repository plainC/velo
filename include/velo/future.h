/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file future.h
 * @brief Futures / promises: one-shot, write-once awaitable value cells.
 *
 * A @ref velo_future_t is a reference-counted cell that starts *pending* and
 * transitions exactly once to *fulfilled* (carrying a value) or *failed*
 * (carrying an error code). One task — the **producer** — resolves it with
 * @ref velo_promise_fulfill / @ref velo_promise_fail; any number of
 * **consumer** tasks await it with @ref velo_future_await, parking
 * (@ref VELO_TASK_STATUS_BLOCKED) until it resolves and resuming with the
 * value. It is the async value-return primitive the mailbox (a *stream* to one
 * consumer) and the nursery (a *join* barrier) do not give directly.
 *
 * ### How it parks and wakes
 * @ref velo_future_await registers @c (task, future) in the running scheduler's
 * future-waiter registry (one reference held per parked task) and blocks. When
 * a producer resolves the future, it scans that registry and re-queues every
 * awaiter onto the scheduler's ready queue — the same wakeup path
 * @ref velo_task_sleep_ms and @ref VELO_TASK_IO_WAIT use. The woken task
 * resumes past its @ref VELO_TASK_YIELD_RESUME label and reads the result with
 * @ref velo_future_get.
 *
 * ### Lifetime (reference counting)
 * @ref velo_future_create returns a cell with one reference — the producer's
 * write handle. Hand the read end to a consumer by storing the pointer and
 * taking a reference with @ref velo_future_acquire; drop a reference with
 * @ref velo_future_release. An awaiting task is itself a holder (it keeps the
 * reference it stored across the block), so the cell always outlives the tasks
 * parked on it. The cell frees when the last reference is dropped.
 *
 * ### Scope (P2)
 * All **awaiters** of one future must share a single home scheduler (the cell
 * is single-home on the read side, like the io/timer registries — that registry
 * is single-owner and lock-free). The **producer** may run on **any**
 * scheduler:
 * @ref velo_promise_fulfill stamps the result and routes the wake to the
 * awaiters' home (claimed by the first awaiter), polling its own future-waiter
 * registry. A future that no producer ever resolves leaves its awaiters parked
 * forever — the producer's contract is to always resolve, or call
 * @ref velo_promise_break to fail outstanding awaiters when abandoning it
 * (e.g. from its own @c terminate: path).
 */

#ifndef VELO_FUTURE_H
#define VELO_FUTURE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/config.h" /* VELO_CONFIG_PAYLOAD_MAX */
#include "velo/ref.h"    /* velo_ref_t (first member) */
#include "velo/types.h"  /* velo_future_t, velo_task_header_t, status */

/** Forward-declared so the cell can hold the result REGION of a by-reference
 * value without pulling region.h into this header. Defined in velo/region.h. */
struct velo_region;

/** @brief Resolution state of a @ref velo_future_t. */
typedef enum {
    VELO_FUTURE_PENDING = 0, /**< Not yet resolved. */
    VELO_FUTURE_FULFILLED,   /**< Resolved with a value. */
    VELO_FUTURE_FAILED       /**< Resolved with an error code. */
} velo_future_state_t;

/**
 * @struct velo_future
 * @brief A one-shot, write-once awaitable value cell.
 *
 * Opaque to consumers in spirit (use the functions below), but defined here so
 * it can be embedded/allocated. @c rc is the first member by the project's
 * ref-at-offset-zero convention; the free itself lives in
 * @ref velo_future_release (velo_ref_dec frees nothing — the caller-frees
 * contract). The value is stored inline
 * (no allocation), bounded by @ref VELO_CONFIG_PAYLOAD_MAX, matching the
 * mailbox payload size.
 */
struct velo_future {
    velo_ref_t rc; /**< MUST be first; lifetime of the shared cell. */
    /** Resolution state. Atomic: a remote producer (P2) publishes it with a
     * release/seq_cst store; the awaiters' home reads it with an
     * acquire/seq_cst load. The release/acquire on @c state also publishes @c
     * value /@c size /
     * @c err (written before the store, read after the load). */
    _Atomic velo_future_state_t state;
    int err;     /**< Error code when @c state is FAILED. */
    size_t size; /**< Value byte count when FULFILLED. */
    /** Home scheduler id of the awaiters, claimed by the first awaiter. All
     * awaiters share it (single-owner registry, P1); the producer may run on
     * any scheduler and reads this to route the wake (P2). Atomic:
     * single-writer (the home thread) / multi-reader (a remote producer);
     * seq_cst on both sides closes the park/resolve lost-wakeup race. */
    _Atomic uint32_t home_sched;
    /** The result REGION this future carries, when its value crosses the task
     * boundary by reference; NULL otherwise. Set by @ref
     * velo_promise_fulfill_region BEFORE the fulfill, so the release-store on
     * @c state publishes it to the consumer along with @c value.
     *
     * OWNERSHIP LEAVES THE FUTURE when a consumer takes the value: the reader
     * takes the region with @ref velo_future_take_region (which clears this
     * in the same step) and adopts it. What remains here afterwards is
     * therefore exactly the set nobody took, which @ref velo_future_release
     * reclaims at the LAST reference (backlog #41 — the reclaim lived in the
     * lang future pool until the caller-frees velo_ref_dec gave the release a
     * last-reference arm to put it in).
     *
     * The region's SEALED/ADOPTED state is a SECOND line of defence, not the
     * discriminator: an adopter may legitimately destroy its region before
     * the last release (the per-binding slot path does exactly that each
     * iteration), so a stale record here would be read after free. The
     * clearing is what makes the reclaim safe.
     *
     * ORDERING, stated as a REQUIREMENT on the reclaimer rather than a
     * description of today's one. The producer stores this before @ref
     * velo_promise_fulfill_region resolves the cell, so it publishes with the
     * value — but a reclaimer reads it WITHOUT loading @c state, so it must
     * establish happens-before with the producer by other means. Today's one
     * reclaimer is the last @ref velo_future_release, and the edge it can
     * claim depends on who the producer is. A producer that HOLDS a
     * reference and drops it after fulfilling hands the edge over through
     * the refcount itself (its release-dec orders the fulfill writes before
     * the final dec's acquire) — and now EVERY producer
     * does: the emitted child acquires its own reference at the spawn's
     * mint and releases it after its terminate-time settle (the VM child
     * the same, lang_vm_child_finish), the extern dispatch's job always
     * did (future_pool.h). So the requirement is discharged by the refcount
     * whichever core the producer ran on — a PLACED child under
     * VELO_CORES > 1 included — with the consumer's acquire-load of
     * @c state and the nursery drain-join as the belt. A new producer must
     * keep that shape: hold-and-drop, or bring its own edge. */
    struct velo_region *result_region;
    /** OWNED result storage that is not a region: the VM's child copies a
     * by-reference result into a heap HOLDER of its own pools, and the cell
     * owns that holder until a consumer takes it
     * (@ref velo_future_adopt_owned), or frees it with
     * @c result_storage_free at the LAST @ref velo_future_release. Same
     * ownership discipline as @c result_region — what remains here is
     * exactly what nobody took — and the same ordering requirement: set by
     * @ref velo_promise_fulfill_owned BEFORE the resolve's release-store. */
    void *result_storage;
    /** Frees @c result_storage; NULL iff @c result_storage is NULL. */
    void (*result_storage_free)(void *storage);
    /** The caller of a sync call whose callee is a task of its own: the
     * callee's stream table rides back here (velo/task_stdio.h). Same
     * ordering as @c result_storage. */
    struct velo_task_stdio *result_stdio;
    bool stdio_returns; /**< the callee's table comes back */
    /** A sync call's result that can hold a TlsConn: the callee's sessions
     *  cross with it (velo/lang/handle_move.h). */
    bool sessions_return;
    bool stdio_sent; /**< @c result_stdio is its answer, NULL included */
    unsigned char value[VELO_CONFIG_PAYLOAD_MAX];
};

/**
 * @brief Allocate a pending future with one reference (the producer's handle).
 * @return A new cell, or NULL on allocation failure. Release with
 *         @ref velo_future_release (or hand-offs balanced by
 *         @ref velo_future_acquire).
 */
velo_future_t *velo_future_create(void);

/** @brief Take an additional reference (when sharing the cell with a holder).
 */
void velo_future_acquire(velo_future_t *future);

/** @brief Drop a reference; frees the cell when the last one is released. */
void velo_future_release(velo_future_t *future);

/**
 * @brief Resolve @p future with a value and wake every awaiter. Write-once.
 *
 * Copies up to @ref VELO_CONFIG_PAYLOAD_MAX bytes of @p data into the cell,
 * transitions it to @ref VELO_FUTURE_FULFILLED, and wakes every task parked on
 * it. A second resolve (already fulfilled/failed) is rejected.
 *
 * May be called from the producer's @c run_fn on **any** scheduler (P2): if the
 * awaiters' home is another scheduler, the wake is routed there (its engine
 * polls its future-waiter registry); a same-home resolve wakes inline.
 *
 * @param future The cell to resolve. No-op (false) if NULL.
 * @param data   Result payload (may be NULL iff @p size is 0).
 * @param size   Byte count; clamped to @ref VELO_CONFIG_PAYLOAD_MAX.
 * @return true if this call resolved the future; false if it was already
 *         resolved.
 */
bool velo_promise_fulfill(velo_future_t *future, const void *data, size_t size);

/**
 * @brief Fulfil @p future with a by-reference value carried in @p region.
 *
 * Exactly @ref velo_promise_fulfill, plus recording the region the payload
 * points into. Recording it is what lets a future whose value is never read
 * still reclaim that region (@ref velo_region_destroy_if_unadopted) instead of
 * orphaning it — the losing arm of a multi-case `select` being the case that
 * forced it.
 *
 * ONE CALL rather than a setter beside the fulfil, and that is an ordering
 * requirement rather than convenience: the region must be visible to the
 * consumer no later than the value is, so it is stored BEFORE the release-store
 * on @c state that publishes the fulfilment. A separate setter could be called
 * after, and a remote consumer would then see a fulfilled future with a NULL
 * region.
 *
 * @param future The cell to resolve.
 * @param value  Payload bytes, as @ref velo_promise_fulfill.
 * @param size   Payload length.
 * @param region The region the payload's pointers refer into; may be NULL.
 * @return As @ref velo_promise_fulfill.
 */
bool velo_promise_fulfill_region(velo_future_t *future, const void *value,
                                 size_t size, struct velo_region *region);

/* NOTE the write-once precondition it inherits from velo_promise_fulfill: the
 * region is recorded even when the resolve is REFUSED because the cell is
 * already settled, so a second fulfil would overwrite (and orphan) the first
 * record. One fulfil per producer is the contract; nothing in the emitted C
 * fulfils twice. */

/**
 * @brief The consumer has TAKEN the result region: stop recording it here.
 *
 * Called by a reader immediately after @ref velo_region_adopt. From this point
 * the adopter is the region's sole owner and the future must not name it — an
 * adopter is free to destroy it (the per-binding region slot does so on each
 * re-adopt), and a stale record would be read after free at the future's last
 * release, where the reclaim now lives. NULL-safe.
 *
 * No emitted reader calls this any more: the by-ref read site uses @ref
 * velo_future_take_region, which reads and clears in one step.
 * Retained for a transport that must drop the record without reading it.
 */
void velo_future_forget_region(velo_future_t *future);

/**
 * @brief TAKE the result region a consumer is about to adopt: return it and
 *        stop recording it here, in one step. NULL when the cell carries none
 *        — a by-value result, an @c extern handle, or a region an EARLIER read
 *        of this same cell already took.
 *
 * The consumer reads the region from the CELL, never from the payload's
 * region field, and that is what makes a second await of one future sound. The
 * payload is an immutable copy the cell keeps answering with, so its region
 * field names the region on EVERY read; the cell's record names it only until
 * the first taker clears it. Adopting the payload's field instead adopted an
 * already-ADOPTED region on the second read (an assertion abort, and in a
 * release build a second track of one region — a double destroy at terminate).
 * With the take, the second read gets NULL — adopt, track and the slot store
 * are all NULL-safe — and its value points into the region the FIRST taker
 * owns, exactly the VM's cache-in-the-cell model (vm_cow.inc
 * result_holder_adopt): both awaits observe one value.
 *
 * Subsumes @ref velo_future_forget_region at the read site. Not atomic: the
 * consumer is the cell's one reader thread (its home scheduler), and the
 * producer's store happened-before the consumer's acquire of the resolved
 * state. NULL-safe (NULL).
 */
struct velo_region *velo_future_take_region(velo_future_t *future);

/**
 * @brief Fulfil @p future with a value whose pointers refer into @p storage,
 *        which the cell OWNS until a consumer takes it.
 *
 * Exactly @ref velo_promise_fulfill, plus recording @p storage and its
 * destructor @p storage_free BEFORE the resolve (the ordering argument of
 * @ref velo_promise_fulfill_region). A cell nobody ever takes — never awaited,
 * a `select` loser, a cancelled owner — frees the storage at its last
 * @ref velo_future_release. The VM's child results ride this: the child copies
 * its by-reference result into a holder the FUTURE owns rather than into the
 * parent's pools, so a finishing child never writes the parent's storage while
 * the parent is parked.
 *
 * @param future       The cell to resolve.
 * @param value        Payload bytes, as @ref velo_promise_fulfill.
 * @param size         Payload length.
 * @param storage      What the payload points into; may be NULL.
 * @param storage_free Its destructor; must be non-NULL when @p storage is.
 * @return As @ref velo_promise_fulfill. On a REFUSED resolve (an already
 *         settled cell, or one that owns storage) the storage is NOT recorded
 *         and the caller still owns it.
 */
bool velo_promise_fulfill_owned(velo_future_t *future, const void *value,
                                size_t size, void *storage,
                                void (*storage_free)(void *storage));

/**
 * @brief @ref velo_promise_fulfill_region and @ref velo_promise_fulfill_owned
 *        at once: the value lives in @p region and the cell also owns
 *        @p storage. Each is taken or reclaimed by its own rule.
 * @return false when the cell was settled or owns storage: the caller keeps
 *         both.
 */
bool velo_promise_fulfill_region_owned(velo_future_t *future, const void *data,
                                       size_t size, struct velo_region *region,
                                       void *storage,
                                       void (*storage_free)(void *storage));

/**
 * @brief Records @p storage on a PENDING cell before its settle, for a producer
 *        whose settle is a plain or region fulfill. The settle publishes it. A
 *        failed cell frees it at the last release too.
 * @return false when the cell is settled or owns storage: the caller keeps it.
 */
bool velo_promise_own_storage(velo_future_t *future, void *storage,
                              void (*storage_free)(void *storage));

/** @brief The cell's owned result storage, or NULL (none, or already taken).
 */
void *velo_future_owned_storage(const velo_future_t *future);

/** @brief Whether the cell's owned result storage was recorded with
 *  destructor @p storage_free -- WHICH kind of holder its producer left
 *  (@ref velo_promise_fulfill_owned), for a consumer that reads more than
 *  one kind. False when no storage is recorded (none, or already taken).
 *  NULL-safe. */
bool velo_future_owned_storage_is(const velo_future_t *future,
                                  void (*storage_free)(void *storage));

/**
 * @brief The consumer has copied the owned result OUT: free the storage now
 *        and make @p value the cell's payload, so a later reader of the same
 *        cell sees the consumer's copy rather than freed storage. A NULL
 *        @p value keeps the payload, for storage it does not point into.
 *
 * Valid only on a FULFILLED cell, from the cell's single consuming task (the
 * producer's last touch was the resolve; nothing else writes the payload
 * after it). A no-op when no storage is recorded. NULL-safe.
 */
void velo_future_adopt_owned(velo_future_t *future, const void *value,
                             size_t size);

/**
 * @brief The consumer MOVED the value its payload points into: make
 *        @p value (at most the cell's payload capacity) the payload, so a
 *        later reader of the same cell reads the moved copy.
 *
 * Valid only on a FULFILLED cell with no owned storage left, from the cell's
 * single consuming task, under the same rule as
 * @ref velo_future_adopt_owned. A no-op otherwise. NULL-safe.
 */
void velo_future_replace_value(velo_future_t *future, const void *value,
                               size_t size);

/**
 * @brief Resolve @p future as failed with error code @p err and wake awaiters.
 *        Write-once, mirroring @ref velo_promise_fulfill.
 *
 * @param future The cell to resolve. No-op (false) if NULL.
 * @param err    A velo error code (see @ref velo_error_code_t) describing the
 *               failure; read back with @ref velo_future_error.
 * @return true if this call resolved the future; false if already resolved.
 */
bool velo_promise_fail(velo_future_t *future, int err);

/**
 * @brief Resolve @p future as failed, like @ref velo_promise_fail, and carry
 *        @p size bytes of failure DETAIL beside the code.
 *
 * The detail rides in the cell's inline value storage, which a failed future
 * otherwise leaves unused, and is published by the same release-store on the
 * state that publishes the code. It is opaque to the runtime: producer and
 * consumer agree on its layout (the C backend's first user is the fault
 * position + message a sync-call-to-async callee hands its caller, gitea
 * #183). Bounded by @ref VELO_CONFIG_PAYLOAD_MAX exactly like a fulfilled
 * value; read back with @ref velo_future_fail_detail. A plain
 * @ref velo_promise_fail / @ref velo_promise_break carries NONE, which is
 * what lets a consumer tell "the producer said why" from "it did not".
 *
 * @return true if this call resolved the future; false if already resolved.
 */
bool velo_promise_fail_detail(velo_future_t *future, int err,
                              const void *detail, size_t size);

/**
 * @brief Abandon @p future: if still pending, fail it with
 *        @ref VELO_ERROR_FUTURE_BROKEN so awaiters do not hang.
 *
 * The producer's escape hatch when it cannot resolve a future it promised —
 * e.g. from its @c terminate: path. A no-op if the future is already resolved.
 * Equivalent to @ref velo_promise_fail with the broken-promise code.
 *
 * @return true if this call broke a pending future; false if already resolved.
 */
bool velo_promise_break(velo_future_t *future);

/**
 * @brief Park the calling task until @p future is resolved.
 *
 * Registers @p self as an awaiter on the running scheduler and blocks
 * (@ref VELO_TASK_STATUS_BLOCKED). Tail-return it from the task's @c run_fn
 * behind a @ref VELO_TASK_YIELD_RESUME label, like @ref velo_task_sleep_ms:
 * @code
 *   self->user_state = GOT_RESULT;
 *   return velo_future_await(self, f);
 * GOT_RESULT_label:
 *   char buf[32];
 *   size_t n = velo_future_get(f, buf, sizeof buf);
 * @endcode
 *
 * If @p future is **already resolved**, this still suspends for one slice (it
 * re-queues @p self immediately rather than parking), so the resume label
 * always runs on a fresh dispatch — like @c velo_task_sleep_ms(self, 0) wakes
 * on the next tick (here via a self-requeue, not a timer).
 *
 * MUST be called from the task's own @c run_fn on its scheduler's thread (the
 * registry is single-owner). The registry holds one reference on @p self while
 * it is parked.
 *
 * @param self   The calling task header (light or messaging tier — futures need
 *               no mailbox).
 * @param future The future to await.
 * @return @ref VELO_TASK_STATUS_BLOCKED on success; @ref
 * VELO_TASK_STATUS_FAILURE (with the task exception set) if there is no running
 * scheduler or the future-waiter registry is full
 * (@ref VELO_ERROR_FUTURE_AWAITERS_FULL).
 */
velo_task_status_t velo_future_await(velo_task_header_t *self,
                                     velo_future_t *future);

/**
 * @brief Await @p future, but wake after @p timeout_ms if it has not resolved.
 *
 * The deadline-bearing form of @ref velo_future_await, mirroring
 * @ref velo_task_receive_timeout: arms a timer alongside the future-await park.
 * Whichever fires first wakes the task and cancels the other — a resolve
 * cancels the timer, the timer cancels the await. On resume, call @ref
 * velo_task_timed_out to tell them apart before reading: true means the
 * deadline fired and @p future is still unresolved (so @ref velo_future_get
 * yields nothing); false means it resolved in time. Tail-return it from the
 * task's
 * @c run_fn behind a @ref VELO_TASK_YIELD_RESUME label, like
 * @ref velo_future_await.
 *
 * If @p future is **already resolved**, this delivers immediately (never timed
 * out), re-queuing @p self for a fresh dispatch like @ref velo_future_await.
 *
 * @param self       The calling task header.
 * @param future     The future to await.
 * @param timeout_ms Milliseconds to wait before waking with timed_out set.
 * @return @ref VELO_TASK_STATUS_BLOCKED on success; @ref
 * VELO_TASK_STATUS_FAILURE (with the task exception set) if there is no running
 * scheduler, or the future-waiter (@ref VELO_ERROR_FUTURE_AWAITERS_FULL) or
 * timer (@ref VELO_ERROR_TIMERS_FULL) registry is full.
 */
velo_task_status_t velo_future_await_timeout(velo_task_header_t *self,
                                             velo_future_t *future,
                                             uint32_t timeout_ms);

/**
 * @brief Await @p future OR a mailbox message, with an optional deadline.
 *
 * The future-side twin of velo__io_wait_receive, for a `select` that
 * waits on a channel's wake future and on its children (whose completions are
 * messages) at once. The task parks in @ref VELO_TASK_STATUS_BLOCKED_RECEIVE,
 * enrolled in the future-waiter registry and, when @p timeout_ms is not 0, the
 * timer heap. Whichever comes first wakes it and cancels the others: a resolve
 * of @p future, a message (velo_task_wake_on_message cancels the future
 * entry), or the timer (sets timed_out; @ref velo_task_timed_out). On resume
 * the caller re-polls what it waits on: none of the three says which fired
 * except a timeout.
 *
 * If @p future is already resolved this re-queues @p self at once, like
 * @ref velo_future_await. A LIGHT task (no mailbox) degrades to
 * @ref velo_future_await / @ref velo_future_await_timeout. A parked task is
 * covered by the terminate-time cancels and the teardown finalizers as any
 * future or timer park is, and reports once, as a mailbox park.
 *
 * @param self       The calling task header.
 * @param future     The future to await.
 * @param timeout_ms Milliseconds before waking with timed_out set; 0 = none.
 * @return @ref VELO_TASK_STATUS_BLOCKED_RECEIVE when parked,
 * @ref VELO_TASK_STATUS_BLOCKED when re-queued at once (or degraded), or
 * @ref VELO_TASK_STATUS_FAILURE (with the task exception set) on a NULL
 * future, no running scheduler, or a full registry or timer heap.
 */
velo_task_status_t velo_future_await_receive(velo_task_header_t *self,
                                             velo_future_t *future,
                                             uint32_t timeout_ms);

/** @brief Whether @p future has resolved (fulfilled or failed). False if
 * NULL.*/
bool velo_future_is_ready(const velo_future_t *future);

/** @brief Whether @p future resolved as failed. False if pending, fulfilled, or
 *         NULL. */
bool velo_future_failed(const velo_future_t *future);

/** @brief The error code of a failed @p future (0 if not failed or NULL). */
int velo_future_error(const velo_future_t *future);

/**
 * @brief Copy a fulfilled future's value out into @p out.
 *
 * Copies @c min(future->size, cap) bytes; never aliases the cell's storage
 * (copy the payload out, per the mailbox-consumer contract). Returns 0 if @p
 * future is not fulfilled (pending or failed) or NULL.
 *
 * @param out Destination buffer (may be NULL iff @p cap is 0).
 * @param cap Destination capacity in bytes.
 * @return Number of bytes copied.
 */
size_t velo_future_get(const velo_future_t *future, void *out, size_t cap);

/**
 * @brief Copy a FAILED future's detail (@ref velo_promise_fail_detail) out
 *        into @p out — the failure-side twin of @ref velo_future_get.
 *
 * @return Number of bytes copied: 0 when @p future is not failed, is NULL, or
 *         was failed with no detail (@ref velo_promise_fail,
 *         @ref velo_promise_break).
 */
size_t velo_future_fail_detail(const velo_future_t *future, void *out,
                               size_t cap);

/* -------------------------------------------------------------------------- */
/*  Scheduler-side registry plumbing (runtime internals — mirrors io/timer).  */
/* -------------------------------------------------------------------------- */

/**
 * @brief Wake every task in @p scheduler's registry whose future has resolved.
 *
 * The poll side of cross-scheduler resolution (P2): a remote producer stamps a
 * future's @c state and wakes this scheduler; its engine calls this each tick
 * (and in the idle backoff) to scan the future-waiter registry and re-queue
 * every awaiter of a now-resolved future — the same wakeup path as a same-home
 * @ref velo_promise_fulfill. The registry is the source of truth, so a lost
 * wake is impossible. Drops the parked task and future references for each
 * waiter woken. Call only from @p scheduler's own thread.
 */
void velo_scheduler_future_poll(velo_scheduler_t *scheduler);

/**
 * @brief Whether @p scheduler has any task parked awaiting a future. False if
 * NULL. Mirrors @ref velo_scheduler_has_io / @ref velo_scheduler_has_timers;
 * the engine uses it to gate @ref velo_scheduler_future_poll.
 */
bool velo_scheduler_has_future_waiters(const velo_scheduler_t *scheduler);

/**
 * @brief Whether any awaiter in @p scheduler's registry has a future that has
 * already resolved (read-only; wakes nothing).
 *
 * The engine folds this into its idle wait predicate: a remote producer
 * publishes a future's @c state before broadcasting the work cond, so checking
 * it under the same mutex closes the lost-wakeup race — the home never commits
 * to an unbounded @c cond_wait while a resolved future is sitting in its
 * registry. Call only from @p scheduler's own thread. False if NULL.
 */
bool velo_scheduler_future_any_ready(const velo_scheduler_t *scheduler);

/**
 * @brief Cancel @p task's pending future-await, if any, dropping the parked
 * reference.
 *
 * The future-side mirror of @ref velo_scheduler_io_cancel /
 * @ref velo_scheduler_timer_cancel: called from the task-terminate path so a
 * later @ref velo_promise_fulfill cannot wake a task that has already run its
 * @c terminate:. A task may have at most one outstanding await. No-op if @p
 * task is not awaiting. Call only from @p scheduler's own thread.
 *
 * @warning This RELEASES the parked reference the registry held, which may be
 *          the task's LAST — a parked task is off every ready band. Hold your
 *          own (@ref velo_ref_inc) if you touch @p task afterwards;
 *          @c velo_task_apply_signal and @c velo_task_wake_on_message both do.
 */
void velo_scheduler_future_cancel(velo_scheduler_t *scheduler,
                                  velo_task_header_t *task);

/**
 * @brief Release @p scheduler's future-waiter registry: drop the reference held
 * for every task still parked awaiting a future.
 *
 * Call from @ref velo_scheduler_destroy. Parked awaiters are off every ready
 * queue, so this is their only release path at teardown. No-op-safe on NULL.
 */
void velo_scheduler_future_fini(velo_scheduler_t *scheduler);

#endif /* VELO_FUTURE_H */
