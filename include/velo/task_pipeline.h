/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file task_pipeline.h
 * @brief Zero-allocation, share-nothing task message-passing framework.
 *
 * This module implements a high-performance cross-thread communication system
 * tailored for C coroutines. It relies on a combination of cache-aligned,
 * lock-free SPSC (Single-Producer Single-Consumer) buses for cross-core
 * transport, paired with completely non-atomic localized task mailboxes to
 * maximize CPU pipeline efficiency and minimize multi-core cache invalidation
 * loops.
 *
 * ### Message delivery path
 * 1. Sender calls @ref velo_task_send with the target's task ID.
 * 2. If the target lives on the calling thread, the message is copied directly
 *    into the target's private @ref velo_task_mailbox_t (zero SPSC overhead).
 * 3. Otherwise it is stamped into a pre-allocated slot in the target
 *    scheduler's inbound @ref velo_zero_alloc_bus_t for that sender's bus lane.
 * 4. Each scheduler drains its inbound buses at the top of every scheduling
 * tick via @ref velo_scheduler_dispatch_inbound, forwarding each message to the
 *    owning task's private mailbox.
 *
 * @note KEEP THIS HEADER LIGHT — only types and function declarations.
 *       Implementation details (malloc, free, memcpy) belong in
 * task_pipeline.c.
 *
 */
#ifndef VELO_TASK_PIPELINE_H
#define VELO_TASK_PIPELINE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "velo/config.h" /* VELO_CONFIG_MAX_TASKS */
#include "velo/macros.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/types.h" /* velo_task_slot_t */

/* ========================================================================== */
/* GLOBAL ROUTING STATE                                                       */
/* ========================================================================== */

/**
 * @brief Global task registry indexed by task ID.
 *
 * Maps every live task ID (0 … VELO_CONFIG_MAX_TASKS-1) to its heap-allocated
 * @ref velo_task_header_t. A NULL slot means the ID is unoccupied. Must be
 * populated before any call to @ref velo_task_send or
 * @ref velo_scheduler_dispatch_inbound.
 *
 * Defined in task_pipeline.c.
 */
/* ATOMIC SLOTS (Q1b), like g_velo_schedulers above: registration/unregistration
 * happens on a task's own scheduler thread while `ps` (another thread in
 * the shell tests) and cross-core signal routing read the slots — the
 * plain pairs were TSan-reported. The single-thread posture (stated
 * where the consumers live — builtins.c's ps walk carried it) is RELAXED
 * to per-slot atomicity. What that buys, precisely: the DELIVERY paths
 * (send/signal) load slot-then-gen, and unregister's gen++-BEFORE-clear
 * order makes old-gen+new-occupant unobservable for them. What it does
 * NOT buy: the {slot, gen} PAIR is not coherent for gen-first readers —
 * the nursery's compound walks (slot_is_our_child, abandon) load gen
 * first and the slot repeatedly, and remain SINGLE-THREAD BY CONTRACT
 * (their own scheduler thread); making them pair-coherent is Q1b
 * slice 2's scope. */
extern _Atomic(velo_task_header_t *)
    g_velo_task_registry[VELO_CONFIG_MAX_TASKS];

/** Per-slot registration GENERATION, bumped by @ref velo_task_unregister as
 *  the slot is freed — so a slot's generation is stable while occupied, and
 *  any later occupant differs. Recorded beside every stored registry id
 *  (a child's @c owner_gen, a nursery's child generations) and compared at
 *  delivery/signal time; a mismatch means "that registration is gone",
 *  refusing the recycled-slot mis-delivery the identity-guard family used
 *  to fence site by site. uint8_t: wraps at 256 (see types.h owner_gen). */
extern _Atomic uint8_t g_velo_task_registry_gens[VELO_CONFIG_MAX_TASKS];

/**
 * @brief True iff @p slot still names the very registration it recorded.
 *
 * The companion of @ref velo_task_slot_t (types.h — the struct is passive
 * data, so it lives in the dictionary; the test needs the registry, so it
 * lives here).
 *
 * The identity test of the delivery-generation model (types.h @c owner_gen):
 * in-range id AND generation match. Callers layer their own extra filters on
 * top (the nursery adds registry occupancy and the report_to disown filter);
 * this predicate is the shared core both spell identically.
 */
static inline bool
velo_task_slot_is_current(velo_task_slot_t slot)
{
    return slot.id > 0 && slot.id < VELO_CONFIG_MAX_TASKS &&
           g_velo_task_registry_gens[slot.id] == slot.gen;
}

/**
 * @brief Record the registry id @p id and its CURRENT generation as a slot.
 */
static inline velo_task_slot_t
velo_task_slot_record(int id)
{
    velo_task_slot_t slot;
    slot.id = id;
    slot.gen = (id > 0 && id < VELO_CONFIG_MAX_TASKS)
                   ? g_velo_task_registry_gens[id]
                   : 0u;
    return slot;
}

/**
 * @brief Global scheduler array indexed by scheduler ID.
 *
 * Holds the pointer to each live @ref velo_scheduler_t (one per OS thread).
 * The index must match @c header.task_id so that
 * @ref velo_scheduler_dispatch_inbound can resolve inbound buses by scheduler
 * ID. Defined in task_pipeline.c.
 */
/* ATOMIC SLOTS (Q1b): velo_worker_attach/detach write a slot from the
 * scheduler's own thread while every other core's steal sweep, the wake
 * broadcast and the shutdown walk read it — TSan reported the plain
 * write/read pair on 10 suites. _Atomic elements make every existing
 * plain-syntax access a seq_cst load/store with no spelling change (the
 * S1 inbound_buses precedent); loads are plain MOVs on x86, and the
 * writes are cold (attach/detach). No address-of aliasing exists
 * (audited). */
extern _Atomic(velo_scheduler_t *)
    g_velo_schedulers[VELO_CONFIG_MAX_SCHEDULERS];

/**
 * @brief A scheduler id that names no scheduler.
 *
 * Deliberately OUT OF RANGE for @c g_velo_schedulers[] / @c inbound_buses[], so
 * a bounds check rejects it instead of aliasing a real scheduler — which id 0,
 * being a perfectly valid id, would not. It carries two compatible meanings:
 *
 * - as a thread's id, "this thread is bound to no scheduler" — what
 *   @ref velo_worker_detach restores;
 * - as an allocation result, "the id space is full" (see @c
 * velo_scheduler_create).
 *
 * It IS the initial value of @ref tl_velo_this_thread_scheduler_id, so a thread
 * that has not attached resolves to no scheduler at all rather than aliasing
 * scheduler 0 (which a default of 0, a real id, would do). It is also
 * the initial HOME of a task (@ref velo_task_header_init) and of a future
 * (@c FUTURE_HOME_UNCLAIMED in future.c) — one value for one concept, which is
 * the point of the paragraph below.
 *
 * 16 BITS, NOT UINT32_MAX, and the width is load-bearing. A task's home lives
 * in the upper 16 bits of @c task_id (@ref VELO_TASK_SCHED_ID /
 * @ref VELO_TASK_MAKE_ID), so a UINT32_MAX sentinel could not be STORED there —
 * it truncated to 0xFFFF, and every `== VELO_SCHEDULER_ID_NONE` on an extracted
 * home was false forever. Resizing the sentinel to fit the field it must live
 * in keeps ONE spelling at every comparison site and costs nothing at run time;
 * the alternative (an accessor that widens 0xFFFF back out) would have put a
 * compare-and-select on every extraction, including the hot send-routing path.
 *
 * HEADROOM: schedulers are one per OS thread, and the ceiling this project
 * targets is on the order of 1024 cores x a small multiplier — far under
 * 0xFFFF, which the 16-bit field caps at anyway. If that ever binds, WIDEN THE
 * FIELD (the registry index has room to spare in its 48 bits) rather than
 * reclaim this value.
 */
#define VELO_SCHEDULER_ID_NONE 0xFFFFu

/**
 * @brief Thread-local scheduler ID of the current OS thread.
 *
 * Its initial value is @ref VELO_SCHEDULER_ID_NONE: a thread is bound to no
 * scheduler until it says otherwise. Each OS thread sets it to its scheduler's
 * @c header.task_id before entering its dispatch loop — @ref velo_engine_run
 * does that for the thread it runs on. @ref velo_task_send reads it to decide
 * whether a delivery is local (mailbox shortcut) or cross-core (SPSC bus).
 * @ref velo_worker_detach and @ref velo_worker_unbind restore the sentinel.
 *
 * Do NOT index @c g_velo_schedulers[] with it directly — it may be out of
 * range.
 * @c velo_scheduler_self() is the one resolver, and it bounds-checks.
 *
 * Defined in task_pipeline.c.
 */
extern VELO_THREAD_LOCAL uint32_t tl_velo_this_thread_scheduler_id;

/* ========================================================================== */
/* PIPELINE API                                                               */
/* ========================================================================== */

/**
 * @brief Registers a scheduler instance to a calling OS thread.
 *
 * In Velo, each scheduler (one per OS thread) represents a single ready queue
 * and task dispatcher. This function writes @p scheduler into @c
 * g_velo_schedulers[] at the slot matching @c scheduler->header.task_id, then
 * sets the thread-local @c tl_velo_this_thread_scheduler_id to the same value.
 *
 * Call this once at the top of every thread entry function, before entering
 * the dispatch loop.  It is idempotent — calling it from both a setup thread
 * (to pre-populate @c g_velo_schedulers[]) and from the worker thread itself
 * (to set the thread-local) is safe.
 *
 * @param scheduler The scheduler bound to the calling OS thread.  No-op if
 * NULL.
 */
void velo_worker_attach(velo_scheduler_t *scheduler);

/**
 * @brief Removes a scheduler from the global @c g_velo_schedulers[] registry.
 *
 * The inverse of @ref velo_worker_attach: clears the slot at
 * @c scheduler->header.task_id so the registry never retains a pointer to a
 * scheduler that is about to be freed. Called by @ref velo_scheduler_destroy.
 * Without this, a process that creates and destroys schedulers across multiple
 * engine lifecycles (e.g. a test harness) leaves dangling pointers that a later
 * @ref velo_engine_request_global_shutdown would dereference.
 *
 * Only clears the slot if it still points at @p scheduler, so it never disturbs
 * a different scheduler that may occupy the same id. No-op if NULL.
 *
 * ALSO UNBINDS THE CALLING THREAD, if that thread was the one bound to @p
 * scheduler — guarded the same way and for the same reason. Ids are reused, so
 * a thread left naming a departed scheduler's id would resolve it to whichever
 * scheduler takes it next.
 *
 * The whole of the binding state machine, in one place:
 *
 * | | registry slot | calling thread |
 * |---|---|---|
 * | (initial) | empty | unbound |
 * | @ref velo_worker_attach | set | bound |
 * | @ref velo_worker_detach | cleared | unbound (if it was this one) |
 * | @ref velo_worker_unbind | untouched | unbound |
 *
 * @param scheduler The scheduler to unregister.
 */
void velo_worker_detach(velo_scheduler_t *scheduler);

/**
 * @brief Undo the THREAD-LOCAL half of @ref velo_worker_attach for the calling
 *        thread; the scheduler registry is left untouched.
 *
 * For a thread that registers schedulers it does not itself run: a cluster's
 * setup loop attaches each core so the registry is populated before any core
 * starts, and would otherwise be left claiming the last one it registered while
 * a spawned thread actually runs it. Two threads believing they are the same
 * scheduler is exactly the aliasing @ref VELO_SCHEDULER_ID_NONE exists to make
 * impossible.
 *
 * @note After this the thread is on no scheduler, so anything resolving through
 *       @c velo_scheduler_self() yields NULL and @ref velo_task_send from this
 *       thread is refused (its sender id is out of range). Call it only from a
 *       thread that goes on to queue through explicit scheduler handles, as a
 *       cluster's setup does — NOT from one that later runs tasks or shell
 *       commands.
 * @note Named for the @c velo_worker_attach / @c velo_worker_detach family it
 *       completes. New names otherwise say @e scheduler (see the terminology
 *       note in CLAUDE.md); staying with the family it belongs to is the
 *       deliberate exception here.
 */
void velo_worker_unbind(void);

/**
 * @brief Allocates the full NxN inbound bus matrix for all registered
 * schedulers.
 *
 * For every pair of schedulers (i, j) where i ≠ j, allocates a
 * @ref velo_zero_alloc_bus_t and stores it in
 * @c g_velo_schedulers[i]->inbound_buses[j].  Slots where i == j are left NULL
 * (same-scheduler delivery uses the mailbox shortcut and never touches a bus).
 *
 * TEST-FACING EAGER WIRING (scheduler-scale S1): sizes every scheduler's
 * bus table AND pre-mints every pair — the wired-from-the-start semantics
 * the pipeline tests were written against. The production boot
 * (`run_cluster` in main.c) does NOT call this: it sizes each table via
 * @ref velo_scheduler_set_cluster_size and lets each lane mint on first
 * cross-core contact. (The boot wired NOTHING for the project's first two
 * years — cross-core send/signal refused in every shipped binary while
 * the tests, each wiring the pipeline themselves, stayed green; found by
 * the scheduler-scale design review, 2026-08-18. --xcore-selftest is the
 * pin that fails if the boot ever loses its wiring again.)
 *
 * Call after all schedulers have been created and attached via
 * @ref velo_worker_attach, and before starting any OS threads.
 *
 * @param num_schedulers Number of active schedulers; must equal the number of
 * valid entries in @c g_velo_schedulers[].
 * @return true on success; false if a bus allocation failed, in which case
 * every partially-created bus has been freed and cross-core delivery will
 * refuse (the caller decides whether that is fatal — the production boot
 * treats it as fatal rather than running silently un-wired).
 */
VELO_MUST_CHECK bool velo_pipeline_init(int num_schedulers);

/**
 * @brief Size @p sched's inbound bus TABLE to the cluster (scheduler-scale
 * S1) — the LAZY half's setup: the table is allocated (all lanes NULL) and
 * the producers mint each pair's bus on its first cross-core send/signal.
 *
 * MUST run before any engine thread starts, and at most once per scheduler
 * (re-sizing to the same n is a no-op; a different n is refused) — the
 * written-once-before-threads invariant is about the TABLE pointer; slot
 * publication is a CAS (see velo_bus_lane_acquire). The production boot
 * (`run_cluster`) calls this per scheduler and never pre-mints a bus; the
 * test-facing @ref velo_pipeline_init sizes AND pre-mints (the eager
 * wired-from-the-start semantics the pipeline tests were written against).
 *
 * @return true on success; false on a NULL/oversized request, a size
 * mismatch with an earlier call, or allocation failure — the caller
 * decides whether that is fatal (the boot treats it so).
 */
VELO_MUST_CHECK bool velo_scheduler_set_cluster_size(velo_scheduler_t *sched,
                                                     uint32_t n);

/**
 * @brief Free @p sched's bus table and every lane in it. Idempotent;
 * called from BOTH velo_scheduler_destroy and velo_pipeline_destroy so a
 * lazily-minted bus cannot leak whichever teardown path runs. Teardown
 * only — single-threaded, after every engine thread joined.
 */
void velo_scheduler_buses_fini(velo_scheduler_t *sched);

/**
 * @brief Frees every scheduler's bus TABLE and all lanes in it — eager or
 * lazily minted alike.
 *
 * Walks all @c VELO_CONFIG_MAX_SCHEDULERS registry slots (not a caller
 * count) and runs @ref velo_scheduler_buses_fini on each live scheduler,
 * so it also tears down a scheduler sized only by
 * @ref velo_scheduler_set_cluster_size. Safe to call even if
 * @ref velo_pipeline_init was only partially completed. NOTE the widened
 * walk depends on registry hygiene: a stale @c g_velo_schedulers[k] naming an
 * already-freed scheduler would be dereferenced here — clear the slot
 * before freeing, as every test fixture does.
 *
 * @param num_schedulers Ignored (the table knows its own size); kept for
 * call-site compatibility.
 */
void velo_pipeline_destroy(int num_schedulers);

/**
 * @brief Allocates and initialises a new zero-allocation SPSC bus.
 *
 * Heap-allocates one @ref velo_zero_alloc_bus_t, zeroes its cursors, and
 * returns the pointer. Should only be called once per sender–receiver pair
 * during system initialisation, before any worker threads are started.
 *
 * @return the new bus, or NULL on allocation failure — the lazy producers
 * refuse the delivery, identical to an unwired lane (the old doxygen
 * claimed an abort; the implementation never did).
 */
velo_zero_alloc_bus_t *velo_bus_init(void);

/**
 * @brief Drains all inbound SPSC buses and delivers messages to local tasks.
 *
 * Called by each scheduler at the start of its scheduling tick. For every peer
 * scheduler, it reads new slots from @c self->inbound_buses[peer_id] and copies
 * them into the owning task's private mailbox, then marks the task READY.
 *
 * If a target task was work-stolen to a different scheduler since the message
 * was enqueued, the message is forwarded to the task's current home via
 * @ref velo_task_send. The bus slot is only consumed once the forward succeeds.
 *
 * MUST BE CALLED ON THE THREAD BOUND TO @p self (see
 * @ref velo_worker_attach). Delivering a message can wake a receiver, which
 * writes that task's header — a single-owner structure — so a call from
 * another thread is a data race. Debug builds assert it at THIS function's
 * entry, so the first call from a wrong thread aborts — not only one that
 * happens to reach a parked receiver. (A weaker check at the wake site
 * remains, and stays silent for a caller whose targets are all running or
 * READY; that is how 22 wrong-thread callers once lived in the suite
 * undetected.)
 *
 * @param self           Pointer to the calling scheduler.
 * @param num_schedulers Total number of active schedulers in the system.
 *                       Must equal the number of valid entries in @c
 * g_velo_schedulers.
 */
void velo_scheduler_dispatch_inbound(velo_scheduler_t *self,
                                     int num_schedulers);

/**
 * @brief Whether any inbound bus lane holds an undrained envelope.
 *
 * A read-only poll of the SPSC cursors (no locks, no consumption) for the
 * engine's deep-sleep predicates: the cond broadcast a cross-core producer
 * sends after stamping the bus tail can only be HEARD by a core already
 * waiting, so a consumer that passed its dispatch_inbound and then takes
 * the sync mutex must re-check the buses under it — exactly the role
 * velo_scheduler_future_any_ready plays for remote future resolves.
 * Without this term a message could strand on the bus while the engine
 * commits to an unbounded wait (measured in the scheduler-scale Q3
 * review: a parked dedicated engine slept 2 s past a stamped envelope).
 * The tail load is the ACQUIRE half of the producer's release stamp.
 */
bool velo_scheduler_has_inbound(const velo_scheduler_t *self);

/* -------------------------------------------------------------------------- */
/*            COMPLETION CREDIT — a child's ending cannot be lost */
/* -------------------------------------------------------------------------- */

/**
 * @brief Per-registry-slot completion record of a nursery child, or NULL.
 *
 * The child-side half of the credit (the structs are in
 * types.h). Indexed like @ref g_velo_task_registry: @c velo__nursery_spawn
 * stores the record for the child's id BEFORE the child is queued (the target's
 * queue lock is the publish edge), the child's terminal path loads it on its
 * own core (@ref velo_credit_settle_terminal), and @ref velo_task_unregister
 * exchanges it out as the slot dies — the one unconditional terminal clear,
 * reached by every teardown path, so a record can neither outlive its slot
 * nor leak. A parallel array rather than a header field because the task
 * header's 64-byte budget has zero slack (types.h) and a registry index is
 * the one name a child has that every core can read. 512 KiB of BSS at the
 * default VELO_CONFIG_MAX_TASKS, untouched pages until used.
 */
extern _Atomic(velo_credit_record_t *)
    g_velo_task_credit[VELO_CONFIG_MAX_TASKS];

/**
 * @brief Create a nursery's credit block with ONE reference (the nursery's).
 *
 * @param owner_id   The owner's registry id children will be credited to.
 * @param owner_gen  Its generation now (@ref g_velo_task_registry_gens).
 * @param owner_home The owner's home scheduler id — where the wake goes.
 * @return The block, or NULL on allocation failure.
 */
velo_credit_block_t *velo_credit_block_create(int owner_id, uint8_t owner_gen,
                                              uint32_t owner_home);

/** @brief Drop one reference on @p block; frees it on the last. NULL-safe. */
void velo_credit_block_release(velo_credit_block_t *block);

/**
 * @brief Create a child's record under @p block: state PENDING, TWO
 *        references (the child's, dropped by @ref velo_task_unregister, and
 *        the owner's, dropped by the nursery when it credits or forgets the
 *        child), and one reference taken on @p block for the record's life.
 * @return The record, or NULL on allocation failure.
 */
velo_credit_record_t *velo_credit_record_create(velo_credit_block_t *block);

/** @brief Drop one reference on @p record; the last frees it and releases its
 *  block reference. NULL-safe. */
void velo_credit_record_release(velo_credit_record_t *record);

/**
 * @brief Attach a one-line account of a FAILING child to its completion record,
 *       so the owner's join can say WHICH child failed and why.
 *
 * Called by the child's own terminal path (the language layer's, for a spawned
 * task that faulted) on its home thread, BEFORE the scheduler's terminal
 * switch settles the record FAILED -- that settle is the release edge the
 * owner's read pairs with. Copies @p text (the caller keeps ownership); the
 * latest call wins. A no-op for a task without a record (a bare spawn), for a
 * NULL @p text or on an allocation failure: the note is a courtesy and the
 * failure counts without it. The owner reads it through
 * @ref velo_nursery_fail_note.
 */
void velo_task_set_fail_note(velo_task_header_t *task, const char *text,
                             bool weak);

/**
 * @brief The reason the owner gave when it cancelled @p task: the error code
 *        its signal walk stored on the task's completion record
 *        (@c VELO_ERROR_DEADLINE from @ref velo_nursery_expire), or 0.
 *
 * Read by a CANCELLED child's own terminal path, after the TERMINATE it
 * received (that signal is the edge the owner's store happened before). 0 for
 * a plain cancel, a task without a record, or a NULL @p task.
 */
int velo_task_cancel_code(const velo_task_header_t *task);

/**
 * @brief Mark @p task_id's record REPORTED: the child delivered (or settled
 *        forever) a cooperative report, whose envelope carries the
 *        completion, so the terminal path must not count it again. No-op
 *        without a record or once the state has left PENDING.
 */
void velo_credit_mark_reported(int task_id);

/**
 * @brief Teardown counterpart of the drain: drop every queued hint's
 *        reference without waking anyone. Called by velo_scheduler_destroy.
 */
void velo_scheduler_credit_hints_discard(velo_scheduler_t *self);

/**
 * @brief Registers a task in the global routing table and assigns it a unique
 * ID.
 *
 * Finds the first free slot in @ref g_velo_task_registry, writes the task
 * pointer there, and writes the assigned index into the lower 48 bits of
 * @c task->task_id via @ref VELO_TASK_MAKE_ID, preserving any scheduler ID
 * already stored in the upper 16 bits.  Must be called before any thread
 * invokes @ref velo_task_send targeting this task.  Not thread-safe — call
 * during single-threaded system initialisation only.
 *
 * @param task Pointer to an initialised task header (see @ref
 * velo_task_header_init).
 * @return The assigned task ID (≥ 1), or -1 if the registry is full.
 */
int velo_task_register(velo_task_header_t *task);

/**
 * @brief ONE PAST the highest registry index ever claimed, for bounding a scan.
 *
 * A walker of @c g_velo_task_registry writes `for (i = 1; i < high_water();
 * i++)` instead of scanning to @ref VELO_CONFIG_MAX_TASKS. EXCLUSIVE,
 * deliberately matching QSBR's participant mark in both convention and
 * spelling: two identically-shaped marks with opposite loop conventions is a
 * transplant waiting to go wrong.
 *
 * A slot at or above the mark has never been claimed THROUGH
 * @ref velo_task_register, so it is NULL and a filter would skip it — which is
 * what makes such a bound behaviour-preserving by construction rather than by
 * an argument about what the walker seeks. Note the qualifier: @c
 * g_velo_task_registry is public and a direct store into it is NOT tracked
 * here, so a walker that must see hand-placed entries cannot use this bound.
 *
 * MONOTONE, and it MUST NEVER BE RESET. Lowering it silently leaks every slot
 * above the new value — that is the one and only way to turn this into a bug.
 * Rising too far is harmless: once the register cursor has wrapped a full round
 * the mark sits near the ceiling and simply stops saving anything.
 *
 * @return One past the highest claimed index; 0 when nothing has registered.
 */
int velo_task_registry_high_water(void);

/**
 * @brief Removes a task from the global routing table.
 *
 * Clears the slot at @p task_id in @ref g_velo_task_registry.  Does not free
 * the task.  After this call, messages addressed to @p task_id will be dropped
 * by
 * @ref velo_task_send.
 *
 * @param task_id ID returned by @ref velo_task_register.
 */
void velo_task_unregister(int task_id);

/**
 * @brief Removes @p task from the global routing table — but only while the
 *        table still names @p task.
 *
 * The BY-TASK form of @ref velo_task_unregister, and the one to reach for
 * whenever a task is about to be FREED. Every such site needs the same identity
 * guard, for the same reason: an id can outlive the task that held it, and ids
 * are recycled with no generation counter, so clearing a slot that has since
 * been handed to somebody else unregisters a STRANGER. Guarded, this is a
 * no-op in exactly that case.
 *
 * Skipping it is the worse half of the same coin, and the hazard is not a leak:
 * @c g_velo_task_registry is left naming freed memory, and every consumer that
 * dereferences a slot — @ref velo_task_send, @ref velo_task_signal, the
 * @c ps / @c proc walks — then reads a dead task. Because ids are reused, such
 * a send can resolve to a LIVE scheduler and queue freed memory to be RUN.
 *
 * A TERMINAL clear, like @ref velo_task_unregister: it zeroes the holder count
 * rather than decrementing it. Note a holder's BOOKKEEPING routinely does
 * outlive the freed task — the parent nursery's @c children[], a shell
 * session's job slots — so the justification is not "no holder survives" but
 * this pair: every @ref velo_task_registration_release is identity-guarded on
 * the task POINTER, so a surviving holder's later release is a no-op; and a
 * hold that outlives the task can never be released at all, so decrementing
 * here would pin the slot for the life of the process. Use
 * @ref velo_task_registration_release instead when a HOLDER is merely letting
 * go and the task lives on.
 *
 * NULL-safe. Reads @c task->task_id, so it must run BEFORE whatever frees the
 * task — an unregister appended after the @ref velo_task_release that drops
 * the last reference dereferences freed memory inside its own guard.
 *
 * @param task The task leaving the table; may be NULL.
 */
void velo_task_unregister_task(velo_task_header_t *task);

/**
 * @brief Acquires a registration for @p task, refcounted.
 *
 * Returns the task's registry index, registering it if it is not registered yet
 * and otherwise reusing the SAME index — and either way records one more
 * holder. Pair every call with @ref velo_task_registration_release.
 *
 * The index is stable only WHILE the registration is live. After an intervening
 * terminal unregister (e.g. @ref velo_subtask_report on a delivered completion)
 * a later acquire may return a DIFFERENT index, and an earlier holder's stored
 * id is then stale — which is why every release is identity-guarded rather than
 * trusting a remembered id.
 *
 * WHY REFCOUNTED. A task can have several independent reasons to be addressable
 * at once, and the count is what lets them not know about each other. The case
 * that forced it (backlog #62, measured in
 * `tests/integration/test_nursery_stack.c`): a task holding TWO nurseries had
 * the inner scope's @ref velo_nursery_fini unregister the owner while the OUTER
 * scope was still live, so a child reporting late found a NULL slot and could
 * not deliver at all. The alternative — "the last scope to close unregisters" —
 * is a rule every future holder would have to re-derive; a count is the same
 * rule expressed once.
 *
 * @return The registry index (> 0), or <= 0 if the registry is full.
 */
int velo_task_registration_acquire(velo_task_header_t *task);

/**
 * @brief Releases one registration acquired by
 *        @ref velo_task_registration_acquire; clears the slot at zero.
 *
 * IDENTITY-GUARDED, like every unregister site in this file: a holder that
 * released late may be naming a slot the registry has since recycled to
 * somebody else, and clearing that would hand a stranger's id away. A release
 * against a slot that does not name @p task is a no-op — which is the
 * ordinary case for a task that already reported itself and unregistered on the
 * way past.
 *
 * @param task_id The index @ref velo_task_registration_acquire returned.
 * @param task    The task that acquired it (the identity guard).
 */
void velo_task_registration_release(int task_id, velo_task_header_t *task);

/**
 * @brief Sends a message from one task to another, crossing thread boundaries
 *        if necessary.
 *
 * Resolves the target task's home scheduler from @ref g_velo_task_registry. If
 * the target is local, the message is written directly into its mailbox (O(1),
 * no atomic operations). If the target is remote, the message is stamped into
 * the target scheduler's SPSC inbound bus for the calling thread's lane using
 * release–acquire memory barriers.
 *
 * @param sender_id  Task ID of the sending task.
 * @param target_id  Task ID of the receiving task.
 * @param message_type   Application-defined message type tag.
 * @param data       Pointer to the payload bytes to copy.
 * @param size       Number of bytes to copy (must be ≤ @ref
 * VELO_CONFIG_PAYLOAD_MAX).
 *
 * @return true on successful delivery; false if the target is unknown, @p size
 *         exceeds the payload limit, or the destination queue is full (caller
 *         should retry with a pause).
 */
bool velo_task_send(int sender_id, int target_id, int message_type,
                    const void *data, size_t size);

/* -------------------------------------------------------------------------- */
/*                    BACKPRESSURE — PARK UNTIL THERE IS SPACE */
/* -------------------------------------------------------------------------- */

/**
 * @brief Park the calling task until @p target_id's mailbox has room, instead
 *        of burning slices re-offering a refused @ref velo_task_send.
 *
 * @ref velo_task_send never blocks: a full queue is refused, and the caller's
 * only recourse has been to yield and re-offer next slice (the posture
 * `chan_host.c` and `test_ptrie_writer_xthread.c` document). That is a poll —
 * a producer outrunning its consumer is dispatched, does nothing, and yields,
 * once per slice, forever. This is the park: the producer leaves the ready
 * bands entirely and is re-queued when the consumer's drain actually frees a
 * slot.
 *
 * ### How to call it
 * Only after a @ref velo_task_send refused the delivery, and by RETURNING it —
 * it is a park, so it ends the slice. Record a resume state first and re-offer
 * the send when the task runs again; a wake means "there was room", not "your
 * message is in", because several parked producers share one wake and one of
 * them wins the slot (the wake-all protocol of @c chan.h's per-home
 * `send_waiters[]`).
 *
 * @code
 * case ST_SEND:
 *     if (velo_task_send(me, peer, TYPE, &v, sizeof v)) {
 *         goto next;
 *     }
 *     VELO_TASK_SET_USER_STATE(self, ST_SEND);
 *     return velo_task_send_wait(self, peer);
 * @endcode
 *
 * ### What it does NOT do — a cross-core route does not park
 * A park is only offered where the wake is CHEAP AND SOUND: a target whose
 * home is the calling scheduler. There the producer, the consumer and the
 * registry are all one thread, so freeing a slot and waking the producer are
 * the same thread's work. A target on ANOTHER scheduler is refused a park and
 * gets @ref VELO_TASK_STATUS_YIELD — the documented retry posture, unchanged.
 * The reason is reclamation, not effort: the wake cell would have to live in
 * the SPSC lane, published by the producer core and consumed by the target
 * core, and a lock-free hand-off of a REFCOUNTED cell needs deferred
 * reclamation (QSBR) that @c velo_future_release does not have — without it
 * the consumer's fulfil races the producer's release on the same cell. Named
 * follow-up (`docs/channel-lifetime.md`), deliberately not guessed at here.
 *
 * ### Termination
 * The park is @ref velo_future_await underneath, so this adds NO fourth
 * per-task park registration: the parked producer is in the FUTURE-waiter
 * registry, and the terminate-time @ref velo_scheduler_future_cancel, the
 * @ref velo_scheduler_future_fini teardown finalizer and its
 * @ref velo_nursery_teardown_scopes call all already cover it (see the
 * termination-cleanup contract in @c task.h). This module's own table holds
 * only the shared wake cells; @ref velo_scheduler_send_fini frees those.
 *
 * A target that is unregistered while producers are parked on it wakes them
 * (see @ref velo_scheduler_send_notify), so a dead consumer turns into a
 * refused re-offer rather than a permanent park. A LIVE consumer that simply
 * never drains is the caller's own deadlock, exactly as with a channel — use
 * @ref velo_task_send_wait_timeout when the caller cannot vouch for it.
 *
 * @param self      The calling task (parked on success).
 * @param target_id Registry id of the full target.
 *
 * @return @ref VELO_TASK_STATUS_BLOCKED — parked; re-queued at the next slice
 *         boundary, or the next idle backoff pass, on the target's home
 *         scheduler (both drive @ref velo_scheduler_send_notify).
 * @return @ref VELO_TASK_STATUS_YIELD — no park was made and none is needed:
 *         the route is cross-core, the mailbox turned out to have room, or the
 *         target cannot be parked on. Re-offer the send next slice.
 * @return @ref VELO_TASK_STATUS_FAILURE — @p self is NULL, there is no running
 *         scheduler, or the registry could not grow
 *         (@ref VELO_ERROR_SEND_WAITERS_FULL); the exception frame carries the
 *         reason. Not a ceiling — the table doubles — so this is a real OOM.
 */
velo_task_status_t velo_task_send_wait(velo_task_header_t *self, int target_id);

/**
 * @brief @ref velo_task_send_wait bounded by a deadline, mirroring
 *        @ref velo_future_await_timeout / @ref velo_task_receive_timeout.
 *
 * Wakes on space OR on @p timeout_ms, whichever comes first;
 * @ref velo_task_timed_out tells them apart. Since a wake never promises the
 * slot anyway, the two resume the same way — re-offer the send — so the
 * timeout is for a producer that must make progress (report, give up, take
 * another path) rather than trust a consumer it does not own.
 *
 * @param self       The calling task.
 * @param target_id  Registry id of the full target.
 * @param timeout_ms Deadline in milliseconds.
 * @return As @ref velo_task_send_wait.
 */
velo_task_status_t velo_task_send_wait_timeout(velo_task_header_t *self,
                                               int target_id,
                                               uint32_t timeout_ms);

/**
 * @brief True when @p scheduler has producers parked on a full mailbox.
 *
 * The cheap guard the dispatch loop reads before calling
 * @ref velo_scheduler_send_notify, so a run with no backpressure pays one
 * comparison per slice. Mirrors @ref velo_scheduler_has_io /
 * @ref velo_scheduler_has_timers. NULL-safe.
 */
bool velo_scheduler_has_send_waiters(const velo_scheduler_t *scheduler);

/**
 * @brief Wake producers whose target now has mailbox room (or has gone away).
 *
 * Called from TWO places, and it needs both. The dispatch loop calls it after
 * every slice, because a mailbox only ever drains inside its owner's
 * @c run_fn — so "a slice just ended on this scheduler" is the earliest
 * moment space can have appeared. The ENGINE's idle backoff loop calls it
 * too, because the dispatch loop does not run at all once the ready bands are
 * empty, and a target can stop being parkable with no slice in sight (a
 * work-steal re-homes it, a holder unregisters it). Without the second call
 * that producer is stranded permanently rather than woken late. The three
 * sibling registries are re-driven from that same loop for the same reason.
 *
 * Re-checks @ref velo_task_mailbox_is_full — the same predicate the park was
 * taken on, which is why that predicate has one spelling.
 *
 * A producer TERMINATED while parked leaves its cell behind (the terminate
 * path cancels the awaiter, not the cell), so a one-entry table can outlive
 * every producer that named it. That is bounded and self-clearing — the next
 * pass in which the target has room or has gone retires it — not a leak.
 *
 * A target that has left the registry, lost its mailbox, or moved to another
 * home also resolves its cell: the woken producer's re-offer then fails
 * honestly instead of the producer parking on a slot that will never free.
 *
 * @param scheduler The scheduler whose registry to service.
 */
void velo_scheduler_send_notify(velo_scheduler_t *scheduler);

/**
 * @brief Release @p scheduler's send-space registry at teardown.
 *
 * Frees the wake cells and the table. Unlike @ref velo_scheduler_io_fini /
 * @ref velo_scheduler_timer_fini / @ref velo_scheduler_future_fini this
 * finalizer has no parked TASKS to release and no
 * @ref velo_nursery_teardown_scopes obligation: the producers parked through
 * it are held by the future-waiter registry, which runs its own finalizer.
 *
 * Its order against @ref velo_scheduler_future_fini is FREE, which is a
 * stronger property than a rule to remember: this table holds a reference of
 * its own on every cell it names, so the future finalizer can never drop a
 * cell's last reference, and this one resolves nothing, so it can never wake
 * a task onto a scheduler being destroyed. NULL-safe and idempotent.
 *
 * @param scheduler The scheduler being destroyed.
 */
void velo_scheduler_send_fini(velo_scheduler_t *scheduler);

/* -------------------------------------------------------------------------- */
/*                         CONTROL SIGNALS */
/* -------------------------------------------------------------------------- */

/**
 * @brief Reserved @c message_type range for control signals (vs data messages).
 *
 * Unlike a data message, a control signal is **applied by the home scheduler**
 * and needs no mailbox, so it reaches light (mailbox-less) tasks too. Values at
 * or above @ref VELO_TASK_SIGNAL_BASE are signals; @ref
 * velo_scheduler_dispatch_ inbound routes them to the apply path instead of a
 * mailbox.
 */
#define VELO_TASK_SIGNAL_BASE 0x7F000000

/** @brief Cooperatively terminate the target: it is flipped to
 *         @ref VELO_TASK_STATUS_TERMINATING and routed to its @c terminate:
 *         label on its next dispatch (re-queued first if it was parked). */
#define VELO_TASK_SIGNAL_TERMINATE (VELO_TASK_SIGNAL_BASE + 1)

/**
 * @brief Ends the RUNNING task as a cancellation would.
 *
 * Its run_fn then returns VELO_TASK_STATUS_YIELD and the next dispatch is its
 * terminate path, with the park it stood at as the resume point.
 */
void velo_task_terminate_self(velo_task_header_t *self);

/**
 * @brief Deliver a control signal to a task by registry id.
 *
 * The signal is applied on the target's home scheduler thread, so the task's
 * (non-atomic) scheduler state is touched without a data race. Works for tasks
 * with no mailbox. Local targets are applied inline; remote targets are stamped
 * onto the home scheduler's inbound bus and applied by its next
 * @ref velo_scheduler_dispatch_inbound.
 *
 * @param target_id Registry index of the target task.
 * @param signal    A @c VELO_TASK_SIGNAL_* value.
 * @return true if the signal was delivered/applied; false if the target is gone
 *         (already completed and unregistered) or @p signal is not a signal
 * value.
 */
bool velo_task_signal(int target_id, int signal);

/**
 * @brief Apply @ref VELO_TASK_SIGNAL_TERMINATE to @p target BY POINTER, on
 *        the calling thread, which must be the target's HOME scheduler
 *        thread. For a host that holds its own (possibly UNREGISTERED) task
 *        — a lang run's entry task, whose registry id may be 0 — and so
 *        cannot name it to @ref velo_task_signal. The same idempotent apply:
 *        a parked target is un-parked (every registration cancelled) and
 *        queued to its terminate label; a terminal or unwinding one is left
 *        alone. NULL-safe.
 */
void velo_task_terminate_local(velo_task_header_t *target);

/**
 * @brief The QUEUED half of a TERMINATE: mark a non-parked @p target
 *        TERMINATING so its next dispatch runs its terminate label. Leaves a
 *        parked, terminal, TERMINATING or unwinding target alone (returns
 *        false). For a caller that must write the state under the target's
 *        queue_lock (a thief reads it there); home thread only. NULL-safe
 *        (false).
 * @return true when the target is a sync-call child the caller must then
 *         move to the head of its band (@ref velo_task_terminate_front,
 *         outside the lock).
 */
bool velo_task_terminate_mark_queued(velo_task_header_t *target);

/**
 * @brief Move a sync-call child @p target, marked by
 *        @ref velo_task_terminate_mark_queued, to the head of its home band.
 *        Takes the home scheduler's queue_lock. NULL-safe.
 */
void velo_task_terminate_front(velo_task_header_t *target);

/* -------------------------------------------------------------------------- */
/*                       TERMINAL OWNER NOTIFICATION */
/* -------------------------------------------------------------------------- */

/**
 * @brief Completion message tags the runtime stamps when a task with a
 *        @c report_to owner terminates.
 *
 * @ref velo_task_notify_owner sends one of these to the owner's mailbox; the
 * sender id is the terminating task's registry index. Consumed by
 * @ref velo_nursery_drain (DONE = ended successfully, FAIL = ended with a
 * failure / illegal state). @ref velo_subtask_complete and
 * @ref velo_subtask_fail send the same tags for a cooperative, result-carrying
 * report.
 */
#define VELO_TASK_DONE_MSG_TYPE 0x4E44 /* "ND" */
#define VELO_TASK_FAIL_MSG_TYPE 0x4E45 /* "NE" */

/**
 * @brief Notify a terminating task's owner and unregister it. Runs on the
 * task's home scheduler thread (the scheduler's terminal path).
 *
 * A NURSERY CHILD — one with a completion record in @ref g_velo_task_credit
 * — settles through that record: its state moves to
 * DONE/FAILED, the nursery's counter is bumped, the owner's wake hint is
 * posted, and NO envelope is sent; identity-guarded (the slot must still
 * name @p task), so a cooperatively-reported child that ran on cannot settle
 * a stranger's record. Then @c report_to is cleared and the task
 * unregistered.
 *
 * Otherwise — a record-less @c report_to, e.g. a hand-arranged one — the
 * envelope path stands: no-op if @p task has no owner (@c report_to == 0,
 * e.g. it already reported itself via @ref velo_subtask_complete); else it
 * sends the owner a @ref VELO_TASK_DONE_MSG_TYPE (when @p succeeded) or
 * @ref VELO_TASK_FAIL_MSG_TYPE completion (no payload, sender = this task's
 * id), clears @c report_to, and unregisters the task from
 * @ref g_velo_task_registry — so the registry never retains a slot pointing at
 * the about-to-be-freed task, and the owner's join accounts for the child
 * however it ended.
 *
 * A STALE owner delivers nothing: when the registration @c report_to names
 * has been recycled since spawn (the slot's generation in
 * @ref g_velo_task_registry_gens does not match the header's @c owner_gen —
 * see types.h), the report is refused rather than handed to the slot's new
 * occupant, and the task is still unregistered.
 *
 * @param task      The terminating task.
 * @param succeeded True if it ended in SUCCESS, false on FAILURE/illegal state.
 */
void velo_task_notify_owner(velo_task_header_t *task, bool succeeded);

#endif // VELO_TASK_PIPELINE_H
