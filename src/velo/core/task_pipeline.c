/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file task_pipeline.c
 * @brief Pipeline engine implementation providing zero-allocation message
 *        routing.
 */

#include "velo/task_pipeline.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/future.h"
#include "velo/io.h"
#include "velo/mailbox.h" /* uses: velo_task_mailbox_is_full */
#include "velo/offload.h" /* velo_offload_scheduler_gone */
#include "velo/stack_floor.h"
#include "velo/task.h"
#include "velo/task_stdio.h"
#include "velo/termination.h"
#include "velo/timer.h"
#include "velo/types.h"
#include "velo/utils/log.h"

/**
 * @brief Wakes a task that is parked waiting for an inbound message.
 *
 * Invoked on the owner scheduler's thread immediately after a message has been
 * written into @p target's private mailbox.  If the task is parked in
 * @ref VELO_TASK_STATUS_BLOCKED_RECEIVE it is transitioned to
 * @ref VELO_TASK_STATUS_READY and re-queued onto its OWN home scheduler so it
 * runs again.  Tasks in any other state are either already on a ready queue or
 * terminal, and are left untouched.
 *
 * ### Pinning to the home scheduler
 * The task is always re-queued onto the scheduler encoded in its own
 * @c task_id (via @ref VELO_TASK_SCHED_ID), never the sender's — a woken
 * receiver never migrates to another scheduler.  It is re-queued in a started
 * (non-INIT) state, which also keeps it out of the INIT-only work-stealing path
 * (@ref velo_scheduler_steal), so it stays pinned to its home core.
 *
 * ### Thread-safety
 * MUST run on the owner scheduler's thread.  Both delivery sites satisfy this:
 * the local-send shortcut only fires when the sender shares the target's
 * scheduler, and @ref velo_scheduler_dispatch_inbound runs on the draining
 * (owner) scheduler.  @c sched_state is only ever written on that thread, so
 * the @c BLOCKED_RECEIVE test is race-free and guards against double-queuing
 * when several messages arrive back-to-back.
 *
 * @param target Task that just received a message.  No-op if NULL or not parked
 *               in @c BLOCKED_RECEIVE.
 * @param front  Queue at the HEAD of the target's band rather than its tail
 *               (@ref velo_scheduler_queue_task_front): the wake a sync-call
 *               child's terminal credit gives its owner — on the
 *               VM the callee's return IS the caller's next statement, so
 *               nothing already queued may run in between. Every message
 *               delivery and every other credit passes false.
 */
static void
velo_task_wake_on_message(velo_task_header_t *target, bool front)
{
    if (!target || target->sched_state != VELO_TASK_STATUS_BLOCKED_RECEIVE) {
        return;
    }

    uint32_t home_id = VELO_TASK_SCHED_ID(target->task_id);
    if (home_id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return;
    }

    velo_scheduler_t *home = g_velo_schedulers[home_id];
    if (!home) {
        return;
    }

    /* THE OWNER-THREAD CONTRACT, CHECKED rather than merely documented.
     *
     * Everything below writes the target's header — timed_out, sched_state —
     * and the header is single-owner: only the home scheduler's thread may
     * write it. Both delivery sites satisfy that today (the local-send
     * shortcut fires only when the sender SHARES the target's scheduler, and
     * dispatch_inbound runs on the draining owner), and the doc block above
     * has always said so. Nothing enforced it.
     *
     * That gap has already cost analysis time: a TSan report naming this
     * function's write looked like a cross-thread violation and was planned as
     * one, when the write was on the owner's thread all along — the race was
     * the packed header's read-modify-write reaching a field another thread
     * legitimately reads, fixed by separating those memory locations (Q1b
     * slice 2). A checked contract makes the next such report answerable
     * without re-deriving which thread ran what.
     *
     * POSITIONED BELOW THE THREE EARLY-OUTS ON PURPOSE. Hoisted to the top of
     * the function — the natural "assert the contract first" tidy-up — it
     * fires on the LEGAL unhomed-task shortcut, where route_home_of returns
     * the sender's own id and home_id is VELO_SCHEDULER_ID_NONE. Sitting
     * after the `home_id >= VELO_CONFIG_MAX_SCHEDULERS` bail also means
     * home_id is always < MAX here, so an unattached thread's tl (which
     * initialises to NONE = 65535) can never match: no vacuous pass.
     *
     * Debug-only, and it catches a wrong-thread delivery site at the first
     * delivery TO A PARKED RECEIVER — not at the first delivery. A site that
     * only ever reaches running or READY targets returns above and stays
     * silent. That is the limit of what this position can check. The stricter
     * check lives at velo_scheduler_dispatch_inbound's entry and fires at the
     * first delivery of ANY kind; this one remains as the wake-site half. */
    assert(tl_velo_this_thread_scheduler_id == home_id &&
           "velo_task_wake_on_message writes the target's header and MUST run "
           "on its home scheduler's thread");

    /* GUARD REFERENCE — the same rule as velo_task_apply_signal below, and
     * this is the second site that needed it. velo_scheduler_timer_cancel
     * RELEASES the timer's parked reference as it removes the registration,
     * and for a task parked by velo_task_receive_timeout that is its ONLY
     * reference (a nursery child is left in exactly that state: the spawn
     * queues it and drops the creation ref). Without the guard, the cancel
     * frees the task and the sched_state write plus the queue below run on
     * freed memory. */
    velo_ref_inc(&target->refc);

    /* The message won the race: clear any timeout flag and cancel a paired
     * receive-timeout timer so it cannot also wake this now-running task (see
     * velo_task_receive_timeout). */
    target->timed_out = 0;
    velo_scheduler_timer_cancel(home, target);
    /* An fd-OR-message park (velo__io_wait_receive — a `select`
     * with a socket-readable arm) also holds an fd waiter: the message won,
     * so cancel it, or the fd would later re-queue a task already running.
     * Gated on the count so an ordinary mailbox wake never scans the IO
     * registry. */
    if (home->io_receive_waiters > 0) {
        velo_scheduler_io_cancel(home, target);
    }
    /* Likewise a future-OR-message park (velo_future_await_receive, a
     * `select` recv arm) holds a future waiter: the message won, cancel it. */
    if (home->future_receive_waiters > 0) {
        velo_scheduler_future_cancel(home, target);
    }

    /* Resume from a started state: routes the task through its
     * VELO_TASK_ENTRY_* dispatcher on re-entry and keeps it ineligible for the
     * INIT-only steal path, pinning it to its home scheduler. */
    target->sched_state = VELO_TASK_STATUS_READY;
    if (front) {
        velo_scheduler_queue_task_front(home, target);
    } else {
        velo_scheduler_queue_task(home, target);
    }
    velo_task_release(target); /* the queue holds its own now */
}

/* Is @p task the child of a SYNC CALL — the one predicate the three hand-off
 * edges read (types.h velo_credit_record_t::sync_call lists them)? Asked of
 * the task's own completion record, so a task with none (a bare spawn) is
 * never one. The acquire load of g_velo_task_credit is
 * the happens-before edge for the record's plain byte (written before the
 * seq_cst publish, types.h). */
static bool
task_is_sync_call_child(const velo_task_header_t *task)
{
    uint32_t idx = VELO_TASK_INDEX(task->task_id);
    if (idx == 0 || idx >= VELO_CONFIG_MAX_TASKS) {
        return false;
    }
    const velo_credit_record_t *record =
        atomic_load_explicit(&g_velo_task_credit[idx], memory_order_acquire);
    return record != NULL && record->sync_call != 0;
}

// Define the global routing assets
_Atomic(velo_task_header_t *) g_velo_task_registry[VELO_CONFIG_MAX_TASKS] = {0};
_Atomic uint8_t g_velo_task_registry_gens[VELO_CONFIG_MAX_TASKS] = {0};

/* One HOLDER COUNT per registry slot (backlog #62). A task can be addressable
 * for several independent reasons at once — the case that forced it is one task
 * holding two nurseries, where the inner scope's fini must not unregister the
 * owner the outer scope still needs. Parallel to g_velo_task_registry rather
 * than inside the task header, which has an asserted byte budget (limits.h) —
 * and per SLOT rather than per header, because the count belongs to the slot,
 * which outlives any one holder.
 *
 * NO ATOMICS, and the reason is narrower than "the home thread owns it": with
 * work stealing there is no single home thread a priori. The load-bearing fact
 * is that MIGRATION is INIT-GATED — velo_scheduler_steal takes only
 * never-started tasks — so once a task has run it never moves, and every
 * acquire/release for it lands on one thread. That matters more here than for
 * the registry itself: a slot is a single pointer STORE, this is a
 * read-modify-write. If the steal gate ever loosens, this array needs atomics;
 * a torn count cannot be made benign by ordering.
 *
 * velo_scheduler_queue_task's home binding also fires for a task whose home
 * reads VELO_SCHEDULER_ID_NONE; that does not weaken the argument, since a
 * task with no home has never been placed, let alone run. The steal gate
 * alone is the fact that matters. */
static _Atomic uint32_t g_task_registry_refs[VELO_CONFIG_MAX_TASKS] = {0};
_Atomic(velo_scheduler_t *) g_velo_schedulers[VELO_CONFIG_MAX_SCHEDULERS] = {0};

/* ==========================================================================
 * COMPLETION CREDIT — the counters are the truth, the
 * envelope is gone, the wake is a hint that cannot be lost.
 *
 * Before this, a nursery child's ending reached its owner ONLY as a
 * velo_task_send envelope from velo_task_notify_owner: fine on the local
 * path (a direct mailbox push), fatal across cores — a 64-slot bus lane
 * refuses when full, the report was dropped on the floor, and the join hung
 * forever (docs/multicore-runtime-design.md §2.4, measured at 2000-3000
 * children). The fix (DEC-447-3 (a)) splits the two things the envelope
 * carried: the FACT of the completion goes into per-nursery atomic counters
 * plus a per-child record — written by the child from any core, never
 * refused — and the WAKE of the owner becomes a best-effort hint that is
 * re-posted by construction (see velo_credit_post_hint). Cooperative,
 * payload-carrying reports (velo_subtask_complete/_fail) keep their envelope
 * — their retry-on-false contract already makes them reliable — and mark
 * the record REPORTED so the terminal path does not count them twice.
 * ========================================================================== */

_Atomic(velo_credit_record_t *) g_velo_task_credit[VELO_CONFIG_MAX_TASKS] = {0};

velo_credit_block_t *
velo_credit_block_create(int owner_id, uint8_t owner_gen, uint32_t owner_home)
{
    velo_credit_block_t *block =
        (velo_credit_block_t *)calloc(1, sizeof(*block));
    if (block == NULL) {
        return NULL;
    }
    /* calloc zeroes the counters, the flag and the link; _Atomic members
     * of a calloc'd block are valid zero-initialised objects on every
     * platform this runtime builds for (the same posture as the bus
     * cursors, velo_bus_lane_acquire). */
    atomic_store_explicit(&block->refc, 1u, memory_order_relaxed);
    block->owner_id = owner_id;
    block->owner_gen = owner_gen;
    block->owner_home = owner_home;
    return block;
}

static void
velo_credit_block_retain(velo_credit_block_t *block)
{
    atomic_fetch_add_explicit(&block->refc, 1u, memory_order_relaxed);
}

void
velo_credit_block_release(velo_credit_block_t *block)
{
    if (block == NULL) {
        return;
    }
    /* acq_rel: the last holder's free must see every other holder's prior
     * touches of the block (the counter increments are seq_cst anyway; this
     * is the textbook refcount fence). */
    if (atomic_fetch_sub_explicit(&block->refc, 1u, memory_order_acq_rel) ==
        1u) {
        /* A queued hint holds a reference, so a block on a hint stack can
         * never reach zero here. */
        assert(
            !atomic_load_explicit(&block->hint_queued, memory_order_relaxed));
        free(block);
    }
}

velo_credit_record_t *
velo_credit_record_create(velo_credit_block_t *block)
{
    if (block == NULL) {
        return NULL;
    }
    velo_credit_record_t *record =
        (velo_credit_record_t *)calloc(1, sizeof(*record));
    if (record == NULL) {
        return NULL;
    }
    atomic_store_explicit(&record->state, (uint8_t)VELO_CREDIT_PENDING,
                          memory_order_relaxed);
    atomic_store_explicit(&record->refc, 2u, memory_order_relaxed);
    velo_credit_block_retain(block);
    record->block = block;
    return record;
}

void
velo_credit_record_release(velo_credit_record_t *record)
{
    if (record == NULL) {
        return;
    }
    if (atomic_fetch_sub_explicit(&record->refc, 1u, memory_order_acq_rel) ==
        1u) {
        velo_credit_block_release(record->block);
        free(record->fail_note);
        free(record);
    }
}

void
velo_task_set_fail_note(velo_task_header_t *task, const char *text, bool weak)
{
    if (task == NULL || text == NULL) {
        return;
    }
    int my_id = (int)VELO_TASK_INDEX(task->task_id);
    if (my_id <= 0 || my_id >= VELO_CONFIG_MAX_TASKS) {
        return;
    }
    /* IDENTITY-GUARDED like velo_task_notify_owner: the slot names @p task
     * only while it has not unregistered, else the index may be a stranger's
     * (whose record this must not write). */
    if (g_velo_task_registry[my_id] != task) {
        return;
    }
    velo_credit_record_t *record =
        atomic_load_explicit(&g_velo_task_credit[my_id], memory_order_acquire);
    if (record == NULL) {
        return; /* a child without a record reports no note */
    }
    char *copy = strdup(text);
    if (copy == NULL) {
        return; /* the note is a courtesy: the failure itself still counts */
    }
    /* Only this child writes the field, and only before it settles the record
     * (velo_credit_settle_terminal's CAS is the release edge the owner's
     * acquire of @c state pairs with), so a plain store is the whole protocol.
     */
    free(record->fail_note);
    record->fail_note = copy;
    record->fail_note_weak = weak;
}

int
velo_task_cancel_code(const velo_task_header_t *task)
{
    if (task == NULL) {
        return 0;
    }
    int my_id = (int)VELO_TASK_INDEX(task->task_id);
    if (my_id <= 0 || my_id >= VELO_CONFIG_MAX_TASKS ||
        g_velo_task_registry[my_id] != task) {
        return 0; /* identity-guarded as velo_task_set_fail_note */
    }
    velo_credit_record_t *record =
        atomic_load_explicit(&g_velo_task_credit[my_id], memory_order_acquire);
    if (record == NULL) {
        return 0;
    }
    return atomic_load_explicit(&record->cancel_code, memory_order_acquire);
}

/* Post the owner's wake for a credit that just landed in `block`, from the
 * crediting thread. @p sync_child is the ending child of a sync call, whose
 * owner wakes at the head of the band the child ended in; NULL otherwise.
 *
 * LOCAL (the owner's home is this thread): the owner is resolved through
 * the registry on its own thread — the one place that is race-free — and
 * woken from a mailbox park directly. No envelope, no malloc: the counters
 * ARE the message, and velo_nursery_drain re-reads them on every wake.
 *
 * REMOTE: push the block onto the home's hint stack and call the named wake.
 * COALESCED by `hint_queued`, so a burst of N completions costs at most one
 * node per nursery per drain, and the stack cannot fill the way a bus lane
 * can.
 *
 * THE LOST-WAKEUP ARGUMENT, with the home's drain (the consumer), all four
 * operations seq_cst: a child increments the counter, then CASes the flag
 * false->true; the drain stores the flag false, then wakes the owner, whose
 * drain loads the counter — on the SAME thread, so program order. Suppose
 * a child B's increment were missed: B's CAS must have read `true` (a lost
 * CAS is the only way B posts nothing), so in the seq_cst total order B's
 * CAS precedes the drain's store of `false`, B's increment precedes B's
 * CAS, and the drain's store precedes the owner's load — hence B's
 * increment precedes the owner's load and is seen. A child whose CAS WINS
 * pushes a fresh node, and the next drain repeats the argument. */
static void
velo_credit_post_hint(velo_credit_block_t *block,
                      const velo_task_header_t *sync_child)
{
    bool front = sync_child != NULL;
    uint32_t home = block->owner_home;
    if (home >= VELO_CONFIG_MAX_SCHEDULERS) {
        return; /* an owner that was never homed cannot be woken */
    }
    velo_scheduler_t *home_sched = g_velo_schedulers[home];
    if (home_sched == NULL) {
        return; /* the home is gone; nobody is parked there to wake */
    }
    if (home == tl_velo_this_thread_scheduler_id) {
        int owner_id = block->owner_id;
        velo_task_header_t *owner = g_velo_task_registry[owner_id];
        if (owner != NULL &&
            g_velo_task_registry_gens[owner_id] == block->owner_gen) {
            if (sync_child != NULL) {
                /* The caller goes on in the band its callee ended in, as a
                 * set_priority in a VM frame re-bands the caller's task. */
                velo_scheduler_set_task_priority(
                    home_sched, owner,
                    VELO_PRIORITY_DECODE(sync_child->priority));
            }
            velo_task_wake_on_message(owner, front);
        }
        return;
    }
    /* A cross-core hint wakes at the tail: @p sync_child is a sync call's,
     * and that child never ends on another core — the hidden spawn is not
     * placed (placement.h answers PINNED), and it is queued READY, which
     * velo_scheduler_steal never takes (it pops an INIT tail only) — so this
     * arm never carries one; at N > 1 the order is class U regardless. */
    assert(sync_child == NULL &&
           "a sync-call child ends on its owner's home, never cross-core");
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(&block->hint_queued, &expected,
                                                 true, memory_order_seq_cst,
                                                 memory_order_seq_cst)) {
        return; /* a hint for this block is already queued at the home */
    }
    velo_credit_block_retain(block); /* the queued hint's hold */
    velo_credit_block_t *head =
        atomic_load_explicit(&home_sched->credit_hints, memory_order_relaxed);
    do {
        atomic_store_explicit(&block->hint_next, head, memory_order_relaxed);
    } while (!atomic_compare_exchange_weak_explicit(
        &home_sched->credit_hints, &head, block, memory_order_release,
        memory_order_relaxed));
    velo_scheduler_wake(home_sched);
}

/* Detach the record of a registry slot that is dying — the child-side
 * release, called from velo_task_unregister (the one unconditional terminal
 * clear) so that every path a task leaves the registry by gives the record
 * back: its own terminal, a cooperative report, a scheduler teardown's
 * finalizers and sweeps. A record still PENDING here was never credited —
 * the task was taken by a teardown before it ended — and is marked LOST so
 * a live owner's join on another core credits it as a failure rather than
 * waiting forever (the loud edge the design asks for: a report that could
 * not be delivered is never silent). */
static void
velo_credit_detach(int task_id)
{
    velo_credit_record_t *record = atomic_exchange_explicit(
        &g_velo_task_credit[task_id], NULL, memory_order_acq_rel);
    if (record == NULL) {
        return;
    }
    uint8_t expected = (uint8_t)VELO_CREDIT_PENDING;
    if (atomic_compare_exchange_strong_explicit(
            &record->state, &expected, (uint8_t)VELO_CREDIT_LOST,
            memory_order_acq_rel, memory_order_acquire)) {
        VELO_WARNING("task %d left the registry without ending: its nursery "
                     "is credited a LOST completion",
                     task_id);
        atomic_fetch_add_explicit(&record->block->failed, 1u,
                                  memory_order_seq_cst);
        /* ...and WAKE the owner, or a join on another core waits forever
         * for a credit that has already landed. Safe at teardown: once
         * velo_worker_detach has run, the home reads NULL and the post
         * returns. A LOST credit is a teardown's, never a return: tail. */
        velo_credit_post_hint(record->block, /*sync_child=*/NULL);
    }
    velo_credit_record_release(record);
}

/* The child's terminal credit, run on the child's home thread by
 * velo_task_notify_owner for @p task (registry id @p task_id): move its
 * record PENDING -> DONE/FAILED, bump the block's counter, post the owner's
 * wake hint.
 *
 * ORDER, and it is the memory-ordering argument of the whole credit: the
 * child's last writes (its result slot in a shared buffer) are sequenced
 * before the record's CAS (acq_rel), which is sequenced before the counter's
 * seq_cst fetch_add; the owner's drain loads the counter seq_cst, observes
 * the increment, and its acquire load of the record's state then sees every
 * write the child made before ending. The hint is posted AFTER the increment
 * so a wake can never precede what it announces.
 *
 * A CAS that loses (REPORTED by velo_subtask_complete, ABANDONED by the
 * owner) credits nothing and wakes nobody — the completion is already
 * accounted, or nobody wants it.
 *
 * Returns true if task_id has a record (the counters are its report, and the
 * caller must not also send the legacy envelope); false if it has none (a
 * bare report_to) — the envelope path stands for those. */
static bool
velo_credit_settle_terminal(const velo_task_header_t *task, int task_id,
                            bool succeeded)
{
    if (task_id <= 0 || task_id >= VELO_CONFIG_MAX_TASKS) {
        return false;
    }
    velo_credit_record_t *record = atomic_load_explicit(
        &g_velo_task_credit[task_id], memory_order_acquire);
    if (record == NULL) {
        return false;
    }
    uint8_t expected = (uint8_t)VELO_CREDIT_PENDING;
    uint8_t ended =
        (uint8_t)(succeeded ? VELO_CREDIT_DONE : VELO_CREDIT_FAILED);
    if (atomic_compare_exchange_strong_explicit(&record->state, &expected,
                                                ended, memory_order_acq_rel,
                                                memory_order_acquire)) {
        velo_credit_block_t *block = record->block;
        atomic_fetch_add_explicit(succeeded ? &block->done : &block->failed, 1u,
                                  memory_order_seq_cst);
        /* A sync-call child's end is its owner's RETURN (types.h sync_call):
         * the owner is the band's next dispatch, not its last. */
        velo_credit_post_hint(block, record->sync_call != 0 ? task : NULL);
    }
    return true;
}

void
velo_credit_mark_reported(int task_id)
{
    if (task_id <= 0 || task_id >= VELO_CONFIG_MAX_TASKS) {
        return;
    }
    velo_credit_record_t *record = atomic_load_explicit(
        &g_velo_task_credit[task_id], memory_order_acquire);
    if (record == NULL) {
        return;
    }
    uint8_t expected = (uint8_t)VELO_CREDIT_PENDING;
    atomic_compare_exchange_strong_explicit(
        &record->state, &expected, (uint8_t)VELO_CREDIT_REPORTED,
        memory_order_acq_rel, memory_order_acquire);
}

/* Pop the whole hint stack at once (the consumer is this scheduler alone,
 * so an exchange suffices and there is no ABA to defend). The order the
 * hints come back in does not matter: each is an independent wake. */
static velo_credit_block_t *
velo_credit_hints_take(velo_scheduler_t *self)
{
    return atomic_exchange_explicit(&self->credit_hints, NULL,
                                    memory_order_acq_rel);
}

/* Pop and apply every queued credit hint on `self`'s hint stack: clear each
 * block's coalescing flag, then wake its owner from a mailbox park if the
 * registration still matches (owner id AND generation; a recycled slot wakes
 * nobody). Runs on `self`'s own thread, from velo_scheduler_dispatch_inbound.
 * Drops the reference each hint held. */
static void
velo_scheduler_credit_hints_drain(velo_scheduler_t *self)
{
    velo_credit_block_t *block = velo_credit_hints_take(self);
    while (block != NULL) {
        velo_credit_block_t *next =
            atomic_load_explicit(&block->hint_next, memory_order_relaxed);
        /* Clear the coalescing flag BEFORE the wake (and so before the
         * owner's drain, which this thread runs later) — the ordering the
         * lost-wakeup argument at velo_credit_post_hint rests on. */
        atomic_store_explicit(&block->hint_queued, false, memory_order_seq_cst);
        int owner_id = block->owner_id;
        if (owner_id > 0 && owner_id < VELO_CONFIG_MAX_TASKS) {
            velo_task_header_t *owner = g_velo_task_registry[owner_id];
            /* GENERATION-CHECKED, like every delivery: a recycled owner
             * slot wakes nobody. And home-checked: the wake writes the
             * owner's header, which only its home thread may do. */
            if (owner != NULL &&
                g_velo_task_registry_gens[owner_id] == block->owner_gen &&
                VELO_TASK_SCHED_ID(owner->task_id) ==
                    (uint32_t)self->header.task_id) {
                velo_task_wake_on_message(owner, /*front=*/false);
            }
        }
        velo_credit_block_release(block); /* the queued hint's hold */
        block = next;
    }
}

void
velo_scheduler_credit_hints_discard(velo_scheduler_t *self)
{
    velo_credit_block_t *block = velo_credit_hints_take(self);
    while (block != NULL) {
        velo_credit_block_t *next =
            atomic_load_explicit(&block->hint_next, memory_order_relaxed);
        atomic_store_explicit(&block->hint_queued, false, memory_order_seq_cst);
        velo_credit_block_release(block);
        block = next;
    }
}
/* VELO_SCHEDULER_ID_NONE, not 0.
 *
 * 0 is a REAL scheduler id, so defaulting to it made every thread that had not
 * attached silently resolve to scheduler 0 — its arena (single-owner,
 * slice-lifetime), its timer heap, its ready queue. That is the aliasing this
 * sentinel exists to make impossible, and a default that is a valid index hides
 * missing initialisation rather than revealing it: the engine runner threads
 * went their whole life unbound, with a green suite, because 0 answered
 * plausibly for them.
 *
 * It could only become the default once nothing relied on the old one, which
 * is what binding each engine thread in velo_engine_run settled. A thread that
 * has not attached now resolves to NO scheduler: velo_scheduler_self() is NULL
 * and velo_task_send from it is refused rather than misrouted to core 0.
 */
VELO_THREAD_LOCAL uint32_t tl_velo_this_thread_scheduler_id =
    VELO_SCHEDULER_ID_NONE;

void
velo_worker_attach(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }
    uint32_t idx = (uint32_t)scheduler->header.task_id;
    /* Claiming a slot that a DIFFERENT scheduler still holds would silently
     * unregister it — both would then believe they own this id, and messages
     * for one would be routed to the other. Re-attaching the SAME scheduler is
     * fine: a thread binding itself to a scheduler the main thread already
     * registered does exactly that (test_pipeline's mock_scheduler_thread).
     * Bounds-checked as well as compared — this exists to cross-validate the
     * registry, so a hand-built scheduler carrying a garbage task_id should
     * trip it rather than read out of bounds. Free in release (NDEBUG). */
    assert(idx < VELO_CONFIG_MAX_SCHEDULERS &&
           "velo_worker_attach: scheduler id out of range");
#ifndef NDEBUG
    /* ONE load: the two reads of an atomic slot can legitimately disagree
     * now, making the old double-load assert pass or fire spuriously. */
    velo_scheduler_t *held = g_velo_schedulers[idx];
    assert((held == NULL || held == scheduler) &&
           "velo_worker_attach: id already held by a different scheduler");
#endif
    g_velo_schedulers[idx] = scheduler;
    tl_velo_this_thread_scheduler_id = idx;
    /* Native code recurses on this thread's stack from here on. */
    velo_stack_floor_init();
}

void
velo_worker_detach(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }
    uint32_t idx = (uint32_t)scheduler->header.task_id;
    /* Only clear our own slot; never disturb a scheduler reusing this id. */
    if (g_velo_schedulers[idx] == scheduler) {
        g_velo_schedulers[idx] = NULL;
        /* After the clear, a helper waking this home finds no scheduler; the
         * barrier inside waits out one that loaded it before. */
        velo_offload_scheduler_gone(idx);
    }
    /* Unbind THIS thread too, if it was the one bound to this scheduler.
     * Otherwise the thread-local id keeps naming an id that is about to be
     * handed to a different scheduler, and every task-facing API on this thread
     * would resolve to that unrelated scheduler — touching another thread's
     * arena, timer heap and ready queue. Guarded like the slot above: a thread
     * that was never bound here must keep its own binding. */
    if (tl_velo_this_thread_scheduler_id == idx) {
        tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
    }
}

void
velo_worker_unbind(void)
{
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

/* The SENDER-side lane resolver — THE one spelling of the lazy mint
 * (scheduler-scale S1). Returns target's inbound bus for lane @p sender_id,
 * creating it on first use. NULL = refuse the delivery: no target, an
 * unsized table (the old unwired posture), a lane index outside the
 * target's cluster, or an allocation failure (velo_bus_init returns NULL —
 * its old doxygen claimed it aborts; a refused delivery is the honest
 * degrade, identical to an unwired lane).
 *
 * PUBLICATION IS A CAS, ownership of the LANE is single-writer: slot [S]
 * of target T's table is produced on by the one thread whose
 * tl_velo_this_thread_scheduler_id == S — the invariant the SPSC ring
 * itself already rests on. But that "one thread per sender id" rule is a
 * PRODUCTION property (one velo_worker_attach per engine thread), not a
 * structural one — the unit suite deliberately re-binds the main thread
 * to an id another live thread also holds (test_pipeline.c's mock
 * scheduler thread), and two such producers racing a store-publish would
 * strand one bus AND every envelope already written into it. So the mint
 * publishes with compare-exchange and the loser frees its unpublished
 * bus: once per pair ever, zero steady-state cost, and the drain's
 * acquire load pairs with the release publish either way (the bus's
 * zeroed cursors are visible before its first envelope). The TABLE
 * pointer itself is still written once before any thread starts
 * (types.h) — that invariant is about the table, not the slots. */
static velo_zero_alloc_bus_t *
velo_bus_lane_acquire(velo_scheduler_t *target, uint32_t sender_id)
{
    if (target == NULL || target->inbound_buses == NULL ||
        sender_id >= target->cluster_size) {
        return NULL;
    }
    velo_zero_alloc_bus_t *bus = atomic_load_explicit(
        &target->inbound_buses[sender_id], memory_order_acquire);
    if (bus != NULL) {
        return bus;
    }
    bus = velo_bus_init();
    if (bus == NULL) {
        return NULL;
    }
    velo_zero_alloc_bus_t *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(
            &target->inbound_buses[sender_id], &expected, bus,
            memory_order_release, memory_order_acquire)) {
        /* A concurrent producer on the same sender id won the publish;
         * use its bus and drop ours (nothing was ever written into it). */
        free(bus);
        return expected;
    }
    return bus;
}

bool
velo_scheduler_set_cluster_size(velo_scheduler_t *sched, uint32_t n)
{
    if (sched == NULL || n == 0 || n > VELO_CONFIG_MAX_SCHEDULERS) {
        return false;
    }
    if (sched->inbound_buses != NULL) {
        /* WRITTEN ONCE, BEFORE ANY THREAD STARTS — the invariant that keeps
         * the per-slot single-writer argument about slots only (types.h).
         * Re-sizing to the same cluster is a no-op; a different size is a
         * caller bug and is refused rather than raced. */
        return sched->cluster_size == n;
    }
    sched->inbound_buses = calloc(n, sizeof *sched->inbound_buses);
    if (sched->inbound_buses == NULL) {
        return false;
    }
    sched->cluster_size = n;
    return true;
}

bool
velo_pipeline_init(int num_schedulers)
{
    /* TEST-FACING eager form (production boots size lazily via
     * velo_scheduler_set_cluster_size and let the producers mint pairs on
     * first use — scheduler-scale S1): sizes every table, then pre-mints
     * every pair, preserving the wired-from-the-start semantics the
     * pipeline tests were written against. */
    for (int i = 0; i < num_schedulers; i++) {
        /* ONE load per slot (Q1b): re-loading an atomic slot after the
         * NULL check could deref a slot cleared between the two reads. */
        velo_scheduler_t *sch = g_velo_schedulers[i];
        if (!sch) {
            continue;
        }
        if (!velo_scheduler_set_cluster_size(sch, (uint32_t)num_schedulers)) {
            velo_pipeline_destroy(num_schedulers);
            return false;
        }
        for (int j = 0; j < num_schedulers; j++) {
            if (i != j) {
                velo_zero_alloc_bus_t *bus = velo_bus_init();
                if (!bus) {
                    velo_pipeline_destroy(num_schedulers);
                    return false;
                }
                atomic_store_explicit(&sch->inbound_buses[j], bus,
                                      memory_order_release);
            }
        }
    }
    return true;
}

void
velo_pipeline_destroy(int num_schedulers)
{
    (void)num_schedulers; /* the table knows its own size now */
    for (int i = 0; i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        velo_scheduler_t *sch = g_velo_schedulers[i]; /* one load (Q1b) */
        if (sch != NULL) {
            velo_scheduler_buses_fini(sch);
        }
    }
}

void
velo_scheduler_buses_fini(velo_scheduler_t *sched)
{
    /* Idempotent, and callable from BOTH owners' teardown paths — the
     * pipeline's explicit destroy and velo_scheduler_destroy's own — so a
     * lazily-minted bus can never leak whichever path runs (a hand-built
     * test scheduler freed with bare free() is the remaining leak shape;
     * the ASan tier owns it). Runs single-threaded at teardown, after
     * every engine thread joined; the relaxed loads reflect that. */
    if (sched == NULL || sched->inbound_buses == NULL) {
        return;
    }
    for (uint32_t j = 0; j < sched->cluster_size; j++) {
        velo_zero_alloc_bus_t *bus = atomic_load_explicit(
            &sched->inbound_buses[j], memory_order_relaxed);
        if (bus != NULL) {
            free(bus);
            atomic_store_explicit(&sched->inbound_buses[j], NULL,
                                  memory_order_relaxed);
        }
    }
    free((void *)sched->inbound_buses);
    sched->inbound_buses = NULL;
    sched->cluster_size = 0;
}

/* The next index velo_task_register tries FIRST. A scan that always starts
 * at 1 recycles the LOWEST free slot fastest — a spawn-heavy loop can wrap
 * slot 1's 8-bit generation (256 recycles) in seconds, which is the window
 * the delivery-generation model's counter width has to survive. Rotating
 * the start spreads recycling across the whole registry, multiplying the
 * effective wrap time by the free-slot count for zero header cost. Not
 * atomic on purpose, and the justification changed with the Q1b CAS: the
 * slot claim below is now a real compare-exchange (the authority), so a
 * torn or stale cursor read costs at most an extra probe or a CAS miss —
 * never correctness. The cursor is a pure HINT. */
/* Where the next registration scan STARTS. Atomic because velo_task_register
 * runs concurrently on different scheduler threads -- the same fact the CAS
 * below exists for -- and a plain int read/written from several threads is a
 * data race by the standard even though the effect is benign. RELAXED is the
 * right strength precisely because correctness rests on that CAS, not on this:
 * a stale or torn value only picks a worse place to begin looking. */
static _Atomic int g_task_register_cursor = 1;

/* The HIGHEST registry index ever handed out, monotone for the process.
 *
 * Exists for velo_scheduler_destroy's teardown sweep, which walks the registry
 * looking for tasks homed on the dying scheduler. That walk was
 * VELO_CONFIG_MAX_TASKS (65536) slots every time. MEASURED across the suite:
 * 19,687 sweeps reclaiming FIVE tasks in total — about 1.29 billion slot loads
 * for five reclamations — and in Release it is 42 us of a scheduler's 50.7 us
 * teardown, i.e. 83% of it.
 *
 * Bounding by this mark is BEHAVIOUR-PRESERVING BY CONSTRUCTION rather than by
 * argument: a slot at or above this mark has never been CLAIMED THROUGH
 * velo_task_register, so it is NULL and the sweep's filter would skip
 * it. (A direct store into g_velo_task_registry -- which ~50 test sites do,
 * the array being public -- is NOT tracked here.) Nothing about
 * which tasks the sweep reclaims changes.
 *
 * Monotone, and deliberately never reset: once the register cursor wraps a full
 * round the mark approaches the ceiling and the bound stops helping, exactly as
 * QSBR's participant high-water mark does. Correctness is unaffected either
 * way; only the saving decays.
 */
static _Atomic int g_task_registry_hwm = 0;

int
velo_task_registry_high_water(void)
{
    return atomic_load_explicit(&g_task_registry_hwm, memory_order_acquire);
}

int
velo_task_register(velo_task_header_t *task)
{
    if (!task) {
        return -1;
    }
    int start =
        atomic_load_explicit(&g_task_register_cursor, memory_order_relaxed);
    if (start < 1 || start >= VELO_CONFIG_MAX_TASKS) {
        start = 1;
    }
    for (int n = 0; n < VELO_CONFIG_MAX_TASKS - 1; n++) {
        int id = start + n;
        if (id >= VELO_CONFIG_MAX_TASKS) {
            id -= VELO_CONFIG_MAX_TASKS - 1; /* wrap past 0: ids are 1-based */
        }
        /* CAS, not check-then-set (Q1b review): two spawning tasks on
         * different schedulers can scan concurrently, and both observing
         * NULL both claimed the id — the loser's registration was
         * silently overwritten and either unregister then cleared the
         * other. Worse, the atomic conversion made the plain pair
         * INVISIBLE to TSan (atomic-vs-atomic is never reported), so the
         * slice that made the storage safe would have retired the only
         * detector for the one remaining unsafe write. Cold path. */
        velo_task_header_t *expected = NULL;
        if (atomic_compare_exchange_strong(&g_velo_task_registry[id], &expected,
                                           task)) {
            task->task_id =
                VELO_TASK_MAKE_ID(id, VELO_TASK_SCHED_ID(task->task_id));
            atomic_store_explicit(&g_task_register_cursor,
                                  id + 1 < VELO_CONFIG_MAX_TASKS ? id + 1 : 1,
                                  memory_order_relaxed);
            /* Raise the high-water mark, stored as a ONE-PAST-THE-END bound
             * so a walker writes `i < mark` -- the same convention and the
             * same spelling as QSBR's participant mark, which is the point:
             * two identically-shaped marks with opposite loop conventions is
             * a transplant waiting to go wrong.
             *
             * WHAT THE RELEASE ACTUALLY BUYS, stated correctly because an
             * earlier draft here claimed something ordering cannot do ("so a
             * sweep cannot see a bound that excludes a slot just published" --
             * no ordering prevents observing a stale value, and on the common
             * path where the mark is already high enough this CAS does not
             * execute at all, yet the invariant still holds). It buys this: IF
             * a sweep's bound covers this id, its acquire load synchronizes
             * with this release, so the header fields its filter reads
             * (sched_state, task_id) are visible rather than racy.
             *
             * WHY A STALE-LOW BOUND IS HARMLESS is the separate, real
             * argument: a task registered concurrently carries
             * VELO_SCHEDULER_ID_NONE as its home until it is QUEUED, so it can
             * only fail the sweep's `home != sched_id` test if someone queued
             * it onto the very scheduler being destroyed -- the pre-existing
             * concurrent-teardown hazard the sweep's block comment already
             * scopes out. */
            int hwm = atomic_load_explicit(&g_task_registry_hwm,
                                           memory_order_relaxed);
            while (hwm < id + 1 &&
                   !atomic_compare_exchange_weak_explicit(
                       &g_task_registry_hwm, &hwm, id + 1, memory_order_release,
                       memory_order_relaxed)) {
                /* hwm reloaded by the failed exchange */
            }
            return id;
        }
    }
    return -1;
}

void
velo_task_unregister(int task_id)
{
    if (task_id > 0 && task_id < VELO_CONFIG_MAX_TASKS) {
        /* The slot's NEXT occupant is a different generation: every recorded
         * id of THIS one now fails its delivery match. THE ORDER IS
         * LOAD-BEARING (Q1b review): gen++ BEFORE the slot clear means a
         * reader that loads slot-then-gen (the delivery paths: send,
         * signal) can never observe old-gen + new-occupant in the seq_cst
         * total order — observing a new occupant implies the bumped gen.
         * Readers that load GEN FIRST and the slot after (the nursery's
         * compound walks) get no such guarantee from per-slot atomicity;
         * those remain single-thread by contract (see the header). */
        /* THE COMPLETION RECORD GOES FIRST, and the order
         * is load-bearing: the slot can be re-claimed by another core's
         * velo__nursery_spawn the instant it reads NULL, and that spawn
         * stores ITS child's record into g_velo_task_credit[task_id] — a detach
         * that ran after the clear would overwrite-leak the dying child's
         * record and then mark the NEWCOMER's record LOST, crediting a
         * running child as failed (review-found). Detached while the slot
         * still names this task, nothing else can touch the entry. Here,
         * and not at the terminal path alone, for the same reason the holder
         * count is zeroed here: this is the one clear every exit from the
         * registry funnels through — a task's own ending, a cooperative
         * report, and the scheduler teardown's finalizers and sweeps, which
         * know nothing about nurseries. */
        velo_credit_detach(task_id);
        g_velo_task_registry_gens[task_id]++;
        g_velo_task_registry[task_id] = NULL;
        /* ZERO THE HOLDER COUNT with the slot, and this is load-bearing rather
         * than tidiness. This function is the UNCONDITIONAL terminal clear —
         * the task is dying, so the slot goes whatever anyone still holds — and
         * it is reached from paths that know nothing about holders
         * (velo_task_notify_owner twice, the scheduler's teardown drain).
         * Leaving a count behind would hand the next velo_task_register to
         * recycle this index a stale count > 0: its slot could then never be
         * released, the registry would fill index by index over a process
         * lifetime, and velo_nursery_init would start warning "registry full;
         * the nursery is unusable" for every later nursery. A slow-burn
         * resource bug out of an otherwise correct design, so it is closed here
         * at the source. */
        g_task_registry_refs[task_id] = 0;
    }
}

void
velo_task_unregister_task(velo_task_header_t *task)
{
    if (task == NULL) {
        return;
    }
    /* The identity guard every by-task unregister site was hand-rolling. Five
     * copies of it existed or were about to (the scheduler's teardown drain,
     * velo_task_notify_owner's abandoned-child arm, and the three per-scheduler
     * park finalizers) — one predicate the compiler cannot keep in step across
     * five copies, which is the shape this codebase turns into a named
     * function rather than a convention. */
    uint64_t idx = VELO_TASK_INDEX(task->task_id);
    if (idx > 0 && idx < (uint64_t)VELO_CONFIG_MAX_TASKS &&
        g_velo_task_registry[idx] == task) {
        velo_task_unregister((int)idx);
    }
}

int
velo_task_registration_acquire(velo_task_header_t *task)
{
    if (task == NULL) {
        return -1;
    }
    /* Reuse an existing registration rather than adding a second. That is the
     * behaviour velo_nursery_init already relied on (slice 1 measured that two
     * scopes of one task share ONE id), and it is what makes a count the right
     * shape: the holders share an index, so they must share its lifetime. */
    int idx = (int)VELO_TASK_INDEX(task->task_id);
    if (idx <= 0 || idx >= VELO_CONFIG_MAX_TASKS ||
        g_velo_task_registry[idx] != task) {
        idx = velo_task_register(task);
        if (idx <= 0) {
            return idx; /* registry full — the caller reports it */
        }
        /* register() itself is not a holder; this acquire is the first. */
        g_task_registry_refs[idx] = 0;
    }
    g_task_registry_refs[idx]++;
    return idx;
}

void
velo_task_registration_release(int task_id, velo_task_header_t *task)
{
    if (task_id <= 0 || task_id >= VELO_CONFIG_MAX_TASKS) {
        return;
    }
    /* Identity-guarded, like every sibling unregister site: a holder releasing
     * after the task already reported itself and unregistered is naming a slot
     * that may since have been recycled, and clearing THAT would hand a
     * stranger's id away. */
    if (g_velo_task_registry[task_id] != task) {
        return;
    }
    /* One RMW, tested on its PRIOR value (Q1b review): the old
     * read/--/read let two concurrent releasers both reach unregister.
     * Production is same-thread by contract (shell_jobs.c); this makes
     * the code self-evidently right rather than contractually right. A
     * prior value of 0 (release without acquire) leaves the count alone
     * and unregisters, preserving the old semantics. */
    uint32_t prior = atomic_load(&g_task_registry_refs[task_id]);
    if (prior > 0) {
        prior = atomic_fetch_sub(&g_task_registry_refs[task_id], 1u);
    }
    if (prior <= 1u) {
        velo_task_unregister(task_id);
    }
}

/**
 * @brief Instantiates and registers a new inter-thread SPSC queue structure.
 *
 * @return zero_alloc_bus_t* Memory reference pointing to the initialized
 *         cache-aligned bus block.
 * @note This function should be called exclusively during the system
 *       initialization phase.
 */
velo_zero_alloc_bus_t *
velo_bus_init(void)
{
    velo_zero_alloc_bus_t *bus = malloc(sizeof(velo_zero_alloc_bus_t));
    if (!bus) {
        return NULL;
    }
    bus->head = 0;
    bus->tail = 0;
    return bus;
}

/* The scheduler a delivery for @p target must be routed to.
 *
 * Its stamped home — or, for a task that HAS NO HOME YET, the caller's own
 * scheduler. A home is stamped when a task is first QUEUED, so a task that has
 * been registered but never run has none, and the first send to it is precisely
 * what queues it: the caller's scheduler is where it lands, so that is where
 * the delivery must go.
 *
 * "No home" is its own value (VELO_SCHEDULER_ID_NONE), never 0: a home of 0
 * is a real id, and every send to an unqueued task would route to scheduler 0
 * whoever sent it — on a scheduler that need not even exist.
 *
 * Returns the sentinel unchanged if the CALLER is homeless too — an unattached
 * thread has no scheduler to adopt, and the range checks at the call sites
 * refuse it, which is the honest answer.
 *
 * AN OBLIGATION COMES WITH ADOPTING. velo_task_send then always takes the LOCAL
 * shortcut for a homeless target, so the CALLING thread writes the target's
 * mailbox ring — non-atomic, and owned by whichever scheduler later queues the
 * task. Two different threads doing those two things have no happens-before
 * between them. It is unreachable in production because every registration site
 * stamps a home from tl_velo_this_thread_scheduler_id immediately after taking
 * the index (nursery.c, the shell's job table), so a
 * production-registered task is never homeless; the callers that can be are
 * single-threaded tests. A future path that registers WITHOUT stamping would
 * inherit this silently — so stamp at registration, or keep such a task on one
 * thread. */
static uint32_t
route_home_of(const velo_task_header_t *target)
{
    uint32_t home = VELO_TASK_SCHED_ID(target->task_id);
    return home == VELO_SCHEDULER_ID_NONE ? tl_velo_this_thread_scheduler_id
                                          : home;
}

/**
 * @brief Core Routing API: Enqueues a message using the zero-allocation
 *        pipeline.
 *
 * This function automatically resolves the target task's location. If the
 * target task is local to the current thread, it bypasses the cross-core bus
 * entirely for instant delivery. If the target is on a remote thread, it safely
 * deposits the data into the remote thread's inbound SPSC bus using strict
 * release-acquire memory barriers.
 *
 * @param sender_id  The global unique identifier of the sending task.
 * @param target_id  The global unique identifier of the destination task.
 * @param message_type   Application-defined integer identifier tag for data
 *                   classification.
 * @param data       Pointer pointing to the continuous data block to replicate.
 * @param size       Size in bytes of the target payload
 *                   (Must be <= VELO_CONFIG_PAYLOAD_MAX).
 *
 * @return bool      Returns true on a successful delivery, or false if a target
 *                   queue or bus is full.
 */
bool
velo_task_send(int sender_id, int target_id, int message_type, const void *data,
               size_t size)
{
    // 1. Instantly find the task's home
    if (target_id < 0 || target_id >= VELO_CONFIG_MAX_TASKS) {
        VELO_WARNING("Invalid target task ID %d (valid range: 0-%d)", target_id,
                     VELO_CONFIG_MAX_TASKS - 1);
        return false;
    }

    velo_task_header_t *target = g_velo_task_registry[target_id];
    if (!target || size > VELO_CONFIG_PAYLOAD_MAX) {
        return false;
    }

    /* Reject delivery to a light (non-messaging) task: it owns no mailbox, so
     * there is nowhere to put the message. This is the messaging framework's
     * tier check — a light task can be created and scheduled freely, but cannot
     * be a message target. */
    velo_task_mailbox_t *target_mbox = velo_task_mailbox_of(target);
    if (target_mbox == NULL) {
        VELO_WARNING("Cannot send to task %d: not a messaging-tier task",
                     target_id);
        return false;
    }

    uint32_t target_worker = route_home_of(target);
    uint32_t my_worker_id = tl_velo_this_thread_scheduler_id;

    if (target_worker >= VELO_CONFIG_MAX_SCHEDULERS ||
        my_worker_id >= VELO_CONFIG_MAX_SCHEDULERS) {
        VELO_WARNING(
            "Invalid scheduler index: target_worker=%u, my_worker_id=%u "
            "(max=%d)",
            target_worker, my_worker_id, VELO_CONFIG_MAX_SCHEDULERS - 1);
        return false;
    }

    // 2. Local-delivery shortcut (Bypass SPSC entirely)
    if (target_worker == my_worker_id) {
        velo_task_mailbox_t *mb = target_mbox;
        if (mb->storage == NULL) {
            return false; // Mailbox not initialised; nowhere to deliver
        }
        /* THE one spelling of full (mailbox.h). velo_task_send_wait parks a
         * producer on exactly this condition and velo_scheduler_send_notify
         * wakes it when exactly this condition clears — an inline copy here
         * could drift from theirs and park a producer permanently. */
        if (velo_task_mailbox_is_full(mb)) {
            return false; // Local mailbox full
        }

        // Allocate an ephemeral stack envelope to pass into the local mailbox
        velo_message_envelope_t *local_env =
            malloc(sizeof(velo_message_envelope_t));
        if (!local_env) {
            return false;
        }

        local_env->target_task_id = target_id;
        local_env->sender_task_id = sender_id;
        local_env->message_type = message_type;
        local_env->payload_size = size;
        if (size > 0) {
            /* A zero-length payload-only message (e.g. a terminal-status
             * report) may pass data==NULL; memcpy declares both pointers
             * non-null, so skip the copy rather than invoke UB. */
            memcpy(local_env->payload, data, size);
        }

        mb->storage[mb->tail & mb->mask] = local_env;
        mb->tail++;

        /* Runs on the target's own scheduler thread (local shortcut): wake the
         * task if it was parked in BLOCKED_RECEIVE.  Plain BLOCKED tasks
         * arrange their own wakeup and are deliberately left untouched. */
        velo_task_wake_on_message(target, /*front=*/false);
        return true;
    }

    // 3. Cross-Core delivery via SPSC Envelope Buffer
    /* The target's registry slot can be EMPTY — velo_worker_detach clears it
     * when a scheduler goes away, while the task's stamped home id lives on in
     * its task_id — and its bus for this sender may never have been wired. The
     * signal path below guards both; this one did not, and dereferenced a NULL
     * scheduler. Refusing the send is the same answer the signal path gives. */
    velo_scheduler_t *target_sched = g_velo_schedulers[target_worker];
    velo_zero_alloc_bus_t *bus =
        velo_bus_lane_acquire(target_sched, my_worker_id);
    if (bus == NULL) {
        return false;
    }

    size_t current_tail =
        atomic_load_explicit(&bus->tail, memory_order_relaxed);
    size_t current_head =
        atomic_load_explicit(&bus->head, memory_order_acquire);

    if ((current_tail + 1 - current_head) > VELO_CONFIG_BUS_CAPACITY) {
        return false; // Cross-core bus full, retry later
    }

    // Zero Allocation: Borrow a slot already residing inside the ring buffer
    // matrix
    velo_message_envelope_t *slot =
        &bus->slots[current_tail & VELO_CONFIG_BUS_MASK];
    slot->target_task_id = target_id;
    slot->sender_task_id = sender_id;
    slot->message_type = message_type;
    slot->payload_size = size;
    if (size > 0) {
        /* See the local path: skip the copy for a NULL/empty payload. */
        memcpy(slot->payload, data, size);
    }

    // Release slot control to remote scheduler
    atomic_store_explicit(&bus->tail, current_tail + 1, memory_order_release);

    /* Wake the target core from whichever park it is in (the backoff
     * cond_wait, or a blocking IO poll), so it drains this inbound bus and
     * re-queues any BLOCKED_RECEIVE task. Without this a sleeping core would
     * never observe the bus stamp. The bus tail was released before this,
     * so the woken pass's dispatch_inbound observes the stamped envelope.
     * Reuses the pointer validated above rather than re-reading the slot, so
     * the whole send sees one consistent view of the target. ONE copy of the
     * wake, shared with velo_task_signal and the completion-credit hint; it
     * also counts the envelope for a termination-group member,
     * AFTER the tail release (the notify contract). */
    velo_scheduler_wake(target_sched);
    return true;
}

/* ==========================================================================
 * BACKPRESSURE — park a producer until its target's mailbox has room
 *
 * The whole mechanism is a wake CELL per congested target plus
 * velo_future_await; see velo_task_send_wait's contract in task_pipeline.h
 * for why that reuse (rather than a fourth per-task park registry) is what
 * discharges the termination-cleanup obligations, and why a cross-core route
 * is declined a park instead of being given a racy one.
 * ========================================================================== */

/** Where a send to @p target_id stands from THIS thread, right now — the one
 * classifier both the park and the wake read, so they cannot disagree about
 * which sends are parkable. */
typedef enum {
    /** Local target, mailbox full: parking is sound and worth it. */
    SEND_SPACE_PARKABLE,
    /** Local target with room: nothing to wait for, re-offer the send. */
    SEND_SPACE_AVAILABLE,
    /** No park is possible: the target is unknown, light (no mailbox), has an
     * uninitialised mailbox, or lives on ANOTHER scheduler. A parked producer
     * whose target reaches this state must be WOKEN, not left waiting — its
     * re-offer then fails honestly. */
    SEND_SPACE_UNPARKABLE
} send_space_t;

/* @p sched_id is the SCHEDULER WHOSE TABLE IS BEING SERVED, passed in rather
 * than read from tl_velo_this_thread_scheduler_id — the two are equal only by
 * convention, and the slice loop next door says so outright ("the TL is only
 * equal by convention and tests rebind it freely"). The hazard is not
 * hypothetical here: the park keys on this identity and the wake keys on the
 * scheduler that owns the table, so a disagreement classifies every entry
 * UNPARKABLE and wakes every producer spuriously — silently restoring the
 * per-slice poll this primitive exists to remove. One parameter makes the two
 * callers name the same scheduler by construction. */
static send_space_t
send_space_probe(int target_id, uint32_t sched_id)
{
    if (target_id < 0 || target_id >= VELO_CONFIG_MAX_TASKS) {
        return SEND_SPACE_UNPARKABLE;
    }
    velo_task_header_t *target = g_velo_task_registry[target_id];
    if (target == NULL) {
        return SEND_SPACE_UNPARKABLE;
    }
    velo_task_mailbox_t *mb = velo_task_mailbox_of(target);
    if (mb == NULL || mb->storage == NULL) {
        return SEND_SPACE_UNPARKABLE;
    }
    /* THE SAME ROUTING QUESTION velo_task_send asks, through the same
     * function: park only where that send would have taken the LOCAL
     * shortcut. Anywhere else the slot is freed by another thread and the
     * wake would have to cross cores — declined (see the header). */
    if (route_home_of(target) != sched_id) {
        return SEND_SPACE_UNPARKABLE;
    }
    return velo_task_mailbox_is_full(mb) ? SEND_SPACE_PARKABLE
                                         : SEND_SPACE_AVAILABLE;
}

/* Grow the send-space registry if full. Single-owner (this scheduler's own
 * thread only), so no lock — the same discipline as io_waiters_reserve, and
 * the same growth shape: a seed allocation that then doubles, so the seed is
 * not a ceiling. false on OOM. */
static bool
send_waiters_reserve(velo_scheduler_t *sched)
{
    if (sched->send_waiter_count < sched->send_waiter_cap) {
        return true;
    }
    int newcap = sched->send_waiter_cap == 0 ? VELO_CONFIG_SEND_WAITERS_SEED
                                             : sched->send_waiter_cap * 2;
    velo_send_waiter_t *grown =
        realloc(sched->send_waiters, (size_t)newcap * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    sched->send_waiters = grown;
    sched->send_waiter_cap = newcap;
    return true;
}

/* The wake cell every producer parked on @p target_id shares: find it, or
 * mint it.
 *
 * The replace-when-ready branch is DEFENCE, NOT THE LIVE MECHANISM, and
 * saying which is which matters: today velo_scheduler_send_notify is the only
 * fulfiller and it retires an entry in the same pass it fulfils, so the table
 * never holds a ready cell and this branch is unreachable (verified by
 * planting an assert in it — the whole suite passes without entering it).
 * What re-arms the cell in practice is that retirement plus the fresh mint on
 * the not-found path below. The branch stays because a future is write-once:
 * if a SECOND fulfiller is ever added, a producer handed a resolved cell
 * would sail past its park and spin, silently. (velo_chan_send_future keys
 * the same idiom by channel; there the replace IS live.) NULL on OOM. */
static velo_future_t *
send_waiter_cell(velo_scheduler_t *sched, int target_id)
{
    for (int i = 0; i < sched->send_waiter_count; i++) {
        if (sched->send_waiters[i].target_id != target_id) {
            continue;
        }
        velo_future_t *cur = sched->send_waiters[i].future;
        if (!velo_future_is_ready(cur)) {
            return cur;
        }
        velo_future_t *fresh = velo_future_create();
        if (fresh == NULL) {
            return NULL;
        }
        velo_future_release(cur); /* this table's reference on the old cell */
        sched->send_waiters[i].future = fresh;
        return fresh;
    }

    if (!send_waiters_reserve(sched)) {
        return NULL;
    }
    velo_future_t *fresh = velo_future_create();
    if (fresh == NULL) {
        return NULL;
    }
    int slot = sched->send_waiter_count++;
    sched->send_waiters[slot].target_id = target_id;
    sched->send_waiters[slot].future = fresh;
    return fresh;
}

/* The body of both public entry points; @p timeout_ms is honoured only when
 * @p bounded. Kept as one function because the park DECISION — probe, cell,
 * park-or-yield — is the whole primitive, and two copies of it is exactly the
 * duplicated-condition drift the named-predicate rule forbids. */
static velo_task_status_t
send_wait_common(velo_task_header_t *self, int target_id, bool bounded,
                 uint32_t timeout_ms)
{
    if (self == NULL) {
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Register on the scheduler whose thread is running this task, as
     * velo__io_wait and velo_future_await do. */
    velo_scheduler_t *sched = velo_scheduler_self();
    if (sched == NULL) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_task_send_wait: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    if (send_space_probe(target_id, (uint32_t)sched->header.task_id) !=
        SEND_SPACE_PARKABLE) {
        /* Nothing to wait for, or nothing this thread can be woken by: fall
         * back to the documented retry posture rather than parking on a wake
         * that would never come. */
        self->sched_state = VELO_TASK_STATUS_YIELD;
        return VELO_TASK_STATUS_YIELD;
    }

    velo_future_t *cell = send_waiter_cell(sched, target_id);
    if (cell == NULL) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_SEND_WAITERS_FULL,
                             "velo_task_send_wait: send-waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* From here the FUTURE registry owns the park: it takes the reference that
     * keeps this task alive, terminate cancels it, teardown finalizes it. */
    return bounded ? velo_future_await_timeout(self, cell, timeout_ms)
                   : velo_future_await(self, cell);
}

velo_task_status_t
velo_task_send_wait(velo_task_header_t *self, int target_id)
{
    return send_wait_common(self, target_id, false, 0);
}

velo_task_status_t
velo_task_send_wait_timeout(velo_task_header_t *self, int target_id,
                            uint32_t timeout_ms)
{
    return send_wait_common(self, target_id, true, timeout_ms);
}

bool
velo_scheduler_has_send_waiters(const velo_scheduler_t *scheduler)
{
    return scheduler != NULL && scheduler->send_waiter_count > 0;
}

void
velo_scheduler_send_notify(velo_scheduler_t *scheduler)
{
    if (scheduler == NULL || scheduler->send_waiter_count == 0) {
        return;
    }

    /* Stable forward compaction, as velo_scheduler_io_poll does: resolved
     * entries drop out, the rest copy down to a write cursor. */
    int w = 0;
    for (int i = 0; i < scheduler->send_waiter_count; i++) {
        velo_send_waiter_t entry = scheduler->send_waiters[i];
        if (send_space_probe(entry.target_id,
                             (uint32_t)scheduler->header.task_id) ==
            SEND_SPACE_PARKABLE) {
            if (w != i) {
                scheduler->send_waiters[w] = entry;
            }
            w++;
            continue;
        }
        /* There is room now, or the target cannot be parked on at all
         * (gone, unregistered, migrated). Both wake every producer: the retry
         * either lands or refuses, and a refusal the producer can SEE beats a
         * park nothing will ever end. */
        if (!velo_future_is_ready(entry.future)) {
            (void)velo_promise_fulfill(entry.future, NULL, 0);
        }
        velo_future_release(entry.future);
    }
    scheduler->send_waiter_count = w;
}

void
velo_scheduler_send_fini(velo_scheduler_t *scheduler)
{
    if (scheduler == NULL) {
        return;
    }
    /* Drop this table's reference and nothing else. The cells are NOT
     * resolved here: waking a producer at teardown would queue a task onto a
     * scheduler that is being destroyed, and it is unnecessary — every
     * awaiter holds its own reference (velo_future_await), so the cell
     * outlives this loop and velo_scheduler_future_fini releases the awaiters
     * and the task references with them.
     *
     * That is also why the ORDER against future_fini is free rather than
     * load-bearing: the table's own reference means future_fini can never
     * take a cell to zero, and resolving nothing here means neither call can
     * wake anybody. Do not add an ordering rule back — it would be a false
     * invariant, and the next author would preserve it at cost. */
    for (int i = 0; i < scheduler->send_waiter_count; i++) {
        velo_future_release(scheduler->send_waiters[i].future);
    }
    free(scheduler->send_waiters);
    scheduler->send_waiters = NULL;
    scheduler->send_waiter_count = 0;
    scheduler->send_waiter_cap = 0;
}

bool
velo_task_terminate_mark_queued(velo_task_header_t *target)
{
    if (target == NULL) {
        return false;
    }
    uint32_t st = target->sched_state;
    if (st == VELO_TASK_STATUS_TERMINATING || st == VELO_TASK_STATUS_SUCCESS ||
        st == VELO_TASK_STATUS_FAILURE || st == VELO_TASK_STATUS_BLOCKED ||
        st == VELO_TASK_STATUS_BLOCKED_RECEIVE || target->unwinding) {
        return false;
    }
    target->sched_state = VELO_TASK_STATUS_TERMINATING;
    return task_is_sync_call_child(target);
}

void
velo_task_terminate_front(velo_task_header_t *target)
{
    if (target == NULL) {
        return;
    }
    /* A SYNC-CALL child that is READY — a coop-yielding callee, or one woken
     * but not yet run — is moved to the HEAD of its band: its chain, like a
     * parked one's, must run before a sibling signalled by the same sweep. A
     * running task (the signal aimed at the dispatching task itself) is on no
     * list: no-op. */
    uint32_t home = VELO_TASK_SCHED_ID(target->task_id);
    velo_scheduler_t *hs =
        home < VELO_CONFIG_MAX_SCHEDULERS ? g_velo_schedulers[home] : NULL;
    velo_scheduler_move_task_front(hs, target);
}

/* Apply a control signal to @p target. MUST run on the target's home scheduler
 * thread (inline local send, or dispatch_inbound) so the non-atomic state is
 * touched without a race. */
static void
velo_task_apply_signal(velo_task_header_t *target, int signal)
{
    if (signal != VELO_TASK_SIGNAL_TERMINATE) {
        return; /* forward-compatible: unknown signals are ignored */
    }

    uint32_t st = target->sched_state;
    /* Idempotent: a task already unwinding or terminal is left alone.
     *
     * The `unwinding` term is not redundant with the TERMINATING one: cleanup
     * may PARK (see the termination contract in task.h), and parking overwrites
     * sched_state with BLOCKED_RECEIVE — the wake then overwrites THAT with
     * READY. So a task suspended inside its own terminate presents as an
     * ordinary parked task, and the sched_state test alone would wave a second
     * TERMINATE signal through: it would cancel the wait the cleanup is parked
     * on and re-queue the task to the TOP of its terminate label, running the
     * whole cleanup a second time over resources the first pass had already
     * released. The flag is the only thing that survives both overwrites. */
    if (st == VELO_TASK_STATUS_TERMINATING || st == VELO_TASK_STATUS_SUCCESS ||
        st == VELO_TASK_STATUS_FAILURE || target->unwinding) {
        return;
    }

    bool was_parked = (st == VELO_TASK_STATUS_BLOCKED ||
                       st == VELO_TASK_STATUS_BLOCKED_RECEIVE);

    /* A queued task (READY/YIELD) will be dispatched to its terminate: label on
     * its own. A parked task is off the ready list, so re-queue it to run. */
    if (!was_parked) {
        if (velo_task_terminate_mark_queued(target)) {
            velo_task_terminate_front(target);
        }
        return;
    }
    target->sched_state = VELO_TASK_STATUS_TERMINATING;
    if (was_parked) {
        uint32_t home = VELO_TASK_SCHED_ID(target->task_id);
        velo_scheduler_t *hs = /* one load (Q1b): five uses below */
            home < VELO_CONFIG_MAX_SCHEDULERS ? g_velo_schedulers[home] : NULL;
        if (hs != NULL) {
            /* GUARD REFERENCE, and it is load-bearing. Each cancel below drops
             * the PARKED reference its registry held (velo_scheduler_io_cancel,
             * _timer_cancel and _future_cancel all end in velo_task_release). A
             * parked task is off every ready band, so that parked ref can be
             * its LAST — in which case the first cancel releases the task and
             * the remaining cancels, the queue below, and the dispatch that
             * follows all run on freed memory.
             *
             * The symptom was not a crash at the free but a corrupted
             * sched_state: the task was re-queued with garbage where
             * TERMINATING had just been written, so the dispatch fell to the
             * run_fn's `default:` arm and the task NEVER REACHED its terminate
             * label — never releasing its own resources, never settling a
             * future its owner was waiting on. That is what made a Domain
             * owner's fault path unable to free its future pool safely (the
             * pool leak deferred to 0.2.0): "every child reported" did not
             * imply "every child settled".
             *
             * velo_scheduler_timer_drain gets this for FREE, and the
             * difference is worth naming: timer_heap_pop removes the entry
             * WITHOUT releasing, so the timer's own parked reference survives
             * to cover its cancels and its queue. The *_cancel API instead
             * releases as it removes, so there is no reference to inherit —
             * take an explicit one. velo_task_wake_on_message above needs it
             * for the same reason. */
            velo_ref_inc(&target->refc);
            /* Cancel any wait the task was parked on (an fd waiter, a timer,
             * and/or a future await) before re-queueing: otherwise that
             * registration would later fire on the now-terminating task,
             * re-queueing it after it has run its terminate path. */
            velo_scheduler_io_cancel(hs, target);
            velo_scheduler_timer_cancel(hs, target);
            velo_scheduler_future_cancel(hs, target);
            /* A SYNC-CALL child's chain runs BEFORE anything already queued:
             * on the VM it is the caller's innermost frames,
             * cut inline by the very cancel that reached the caller, so a
             * sibling signalled by the same sweep must not print first. A
             * child already READY took the move above. */
            if (task_is_sync_call_child(target)) {
                velo_scheduler_queue_task_front(hs, target);
            } else {
                velo_scheduler_queue_task(hs, target);
            }
            velo_task_release(target); /* the queue holds its own now */
        }
    }
}

void
velo_task_terminate_local(velo_task_header_t *target)
{
    if (target != NULL) {
        velo_task_apply_signal(target, VELO_TASK_SIGNAL_TERMINATE);
    }
}

/* The registry id of the outermost caller of a sync-call chain, 0 when @p self
 * has none. A sync-call child is a frame of its caller. */
static int
task_outermost_caller(const velo_task_header_t *self)
{
    const velo_task_header_t *t = self;
    int caller = 0;
    while (task_is_sync_call_child(t) && t->report_to != 0) {
        caller = (int)t->report_to;
        t = atomic_load_explicit(&g_velo_task_registry[caller],
                                 memory_order_acquire);
        if (t == NULL) {
            break;
        }
    }
    return caller;
}

void
velo_task_terminate_self(velo_task_header_t *self)
{
    /* The task that ends is the outermost caller, whose cancel chain joins this
     * child like any cancel. */
    velo_task_apply_signal(self, VELO_TASK_SIGNAL_TERMINATE);
    int caller = task_outermost_caller(self);
    velo_stdio_note_broken(
        caller != 0 ? atomic_load_explicit(&g_velo_task_registry[caller],
                                           memory_order_acquire)
                    : self);
    if (caller != 0) {
        (void)velo_task_signal(caller, VELO_TASK_SIGNAL_TERMINATE);
    }
}

bool
velo_task_signal(int target_id, int signal)
{
    if (signal < VELO_TASK_SIGNAL_BASE) {
        return false;
    }
    if (target_id <= 0 || target_id >= VELO_CONFIG_MAX_TASKS) {
        return false;
    }

    velo_task_header_t *target = g_velo_task_registry[target_id];
    if (!target) {
        return false; /* target already completed and unregistered */
    }

    uint32_t target_worker = route_home_of(target);
    uint32_t my_worker_id = tl_velo_this_thread_scheduler_id;
    if (target_worker >= VELO_CONFIG_MAX_SCHEDULERS) {
        return false;
    }

    /* Home thread: apply inline (the common, nursery case). */
    if (target_worker == my_worker_id) {
        velo_task_apply_signal(target, signal);
        return true;
    }

    /* Remote: stamp a control envelope (no payload) onto the target scheduler's
     * inbound bus; its next dispatch_inbound applies it on the home thread. */
    velo_scheduler_t *target_sched = g_velo_schedulers[target_worker];
    if (my_worker_id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return false;
    }
    velo_zero_alloc_bus_t *bus =
        velo_bus_lane_acquire(target_sched, my_worker_id);
    if (bus == NULL) {
        return false;
    }

    size_t tail = atomic_load_explicit(&bus->tail, memory_order_relaxed);
    size_t head = atomic_load_explicit(&bus->head, memory_order_acquire);
    if ((tail + 1 - head) > VELO_CONFIG_BUS_CAPACITY) {
        return false; /* bus full, retry later */
    }

    velo_message_envelope_t *slot = &bus->slots[tail & VELO_CONFIG_BUS_MASK];
    slot->target_task_id = target_id;
    slot->sender_task_id = (int)my_worker_id;
    slot->message_type = signal;
    slot->payload_size = 0;
    atomic_store_explicit(&bus->tail, tail + 1, memory_order_release);

    /* The SAME wake as a cross-core send (the design's §2.3
     * (b)), through the one helper: the wakeup pipe, the termination notify
     * and a PAIRED target's work cond are all reached by one call. It is the
     * one-copy rule, not a measured latency, that puts the helper here. */
    velo_scheduler_wake(target_sched);
    return true;
}

void
velo_task_notify_owner(velo_task_header_t *task, bool succeeded)
{
    if (!task) {
        return;
    }
    int my_id = (int)VELO_TASK_INDEX(task->task_id);

    /* A NURSERY CHILD REPORTS THROUGH ITS CREDIT RECORD,
     * never through an envelope: the counters cannot be refused the way a
     * full cross-core bus lane refuses a send (the join-hang of
     * docs/multicore-runtime-design.md §2.4), and the owner's wake is a
     * hint the credit re-posts by construction. Settle first, then leave
     * the registry — the unregister below detaches the record, so the
     * credit must land while the record is still ours. The envelope path
     * that follows is kept for the children without a record (a
     * hand-arranged report_to). */
    /* IDENTITY-GUARDED, like velo_task_unregister_task: a child that
     * reported COOPERATIVELY unregistered itself on delivery and may have run
     * on (yields) while a stranger — another nursery's child, registered on
     * another core — was handed its index with a PENDING record of its own.
     * Settling by index alone would CAS the stranger's record to DONE and
     * credit a join whose child is still running (review-found). The slot
     * names `task` only while this thread has not unregistered it, so the
     * test is race-free. */
    if (my_id > 0 && my_id < VELO_CONFIG_MAX_TASKS &&
        g_velo_task_registry[my_id] == task &&
        velo_credit_settle_terminal(task, my_id, succeeded)) {
        task->report_to = 0; /* one report only */
        velo_task_unregister(my_id);
        return;
    }

    if (task->report_to == 0) {
        /* No owner to tell — but the task is still about to be freed, so its
         * registry slot must not survive it. THREE states reach here:
         *
         *  - never had an owner (a bare spawn, or a child of a nursery whose
         *    velo_nursery_init could not register the owner);
         *  - already reported itself through velo_subtask_complete/_fail, which
         *    unregistered on its way past;
         *  - DISOWNED by velo_nursery_abandon — registered, live, ownerless.
         *
         * Returning early for the third would leave g_velo_task_registry
         * naming freed memory: the slot is never reused (velo_task_register
         * skips non-NULL entries, so each abandoned child costs one
         * permanently) and every consumer that dereferences a slot —
         * velo_task_send, velo_task_signal, the ps/proc walks — reads a dead
         * task. That is the hazard scheduler.c already warns about, where a
         * stale slot can resolve to a live scheduler and RUN freed memory.
         *
         * Guarded on identity because the second state's slot may since have
         * been recycled to somebody else, and unregistering that would hand a
         * stranger's id away. */
        velo_task_unregister_task(task);
        return;
    }

    int owner_id = (int)task->report_to;
    task->report_to = 0; /* one report only */

    /* THE GENERATION CHECK — the delivery-side half of owner_gen (types.h).
     * A recycled owner slot fails the match, so the report goes NOWHERE
     * rather than into a stranger's drain (whose nursery would credit a
     * child it never spawned, join early, and free under its real
     * children). Before this check that mis-delivery was fenced only by the
     * give-up edge's disown-before-unregister ORDERING — an obligation every
     * teardown path had to re-remember; now the stale report simply does not
     * match, whatever order the teardown ran in.
     *
     * BOUNDS-CHECKED like every other read of this field: report_to is
     * 17-bit (0..131071) and the gens array is VELO_CONFIG_MAX_TASKS long —
     * velo_task_send below range-checks its target for exactly this reason,
     * and an out-of-range owner is as undeliverable as a recycled one. */
    if (owner_id >= VELO_CONFIG_MAX_TASKS ||
        g_velo_task_registry_gens[owner_id] != task->owner_gen) {
        velo_task_unregister(my_id);
        return;
    }

    /* Stamp the completion (sender = this task's id, so the owner's drain can
     * forget the child); no payload — just the success/fail status.
     *
     * The argument order is right: velo_task_send(sender, target, …), and this
     * task is the SENDER reporting TO its owner. (A name-similarity check reads
     * my_id/owner_id against sender_id/target_id and guesses they are swapped.)
     */
    // NOLINTNEXTLINE(readability-suspicious-call-argument)
    velo_task_send(
        my_id, owner_id,
        succeeded ? VELO_TASK_DONE_MSG_TYPE : VELO_TASK_FAIL_MSG_TYPE, NULL, 0);

    /* Unregister regardless of send success: the task is about to be freed, so
     * the registry must not keep a dangling slot. (A dropped report can only
     * happen if the owner's mailbox is full, which the nursery's
     * outstanding-<=-capacity rule precludes.)
     *
     * RAW, not velo_task_unregister_task, and deliberately: this is a task
     * unregistering ITSELF while running, so the slot provably still names it —
     * there is no recycled-id window for the guard to close. The guarded form
     * is for a THIRD PARTY clearing somebody else's slot. */
    velo_task_unregister(my_id);
}

/**
 * @brief Scheduler API: Drains inbound buses and dispatches messages to local
 *        tasks.
 *
 * This function is executed by each scheduler at the start of its
 * scheduling cycle. It scans all inbound SPSC buses from peer schedulers, sorts
 * incoming messages, and pushes them directly into local tasks' private
 * mailboxes.
 *
 * If a message's target task was stolen by another thread mid-flight, this
 * function handles the edge case by forwarding the message to the task's new
 * home scheduler.
 *
 * @param self           Pointer to the context block of the calling scheduler.
 * @param num_schedulers Total number of active schedulers initialized in
 *                       the system.
 */
bool
velo_scheduler_has_inbound(const velo_scheduler_t *self)
{
    /* Mirror of the drain loop below, cursors only: bounded by
     * cluster_size (the mint's own authority), per-lane acquire load of
     * the slot then of the tail (pairing with the producer's release
     * stamp). head is this core's own cursor — relaxed, as in the drain.
     * Read-only: consumption stays with dispatch_inbound. */
    for (uint32_t i = 0; i < self->cluster_size; i++) {
        if (i == (uint32_t)self->header.task_id) {
            continue;
        }
        velo_zero_alloc_bus_t *bus =
            atomic_load_explicit(&self->inbound_buses[i], memory_order_acquire);
        if (bus == NULL) {
            continue;
        }
        size_t head = atomic_load_explicit(&bus->head, memory_order_relaxed);
        size_t tail = atomic_load_explicit(&bus->tail, memory_order_acquire);
        if (head != tail) {
            return true;
        }
    }
    /* A queued completion-credit hint is inbound work too:
     * the child pushed it (release) before calling velo_scheduler_wake, so
     * either this load sees it or the broadcast finds the engine waiting —
     * the same belt the lanes above wear. */
    return atomic_load_explicit(&self->credit_hints, memory_order_acquire) !=
           NULL;
}

void
velo_scheduler_dispatch_inbound(velo_scheduler_t *self, int num_schedulers)
{
    if (num_schedulers < 0 || num_schedulers > VELO_CONFIG_MAX_SCHEDULERS) {
        VELO_WARNING("Invalid num_schedulers %d (valid range: 0-%d)",
                     num_schedulers, VELO_CONFIG_MAX_SCHEDULERS);
        return;
    }

    /* THE DRAIN IS THE HOME SCHEDULER'S OWN JOB, checked at every delivery.
     *
     * Its twin in velo_task_wake_on_message can only fire at the first delivery
     * TO A PARKED RECEIVER: a wrong-thread site whose targets are all running
     * or READY returns above it and stays silent. This one fires at the first
     * delivery of ANY kind, which is the difference between a contract that is
     * checked and one that is merely usually-true.
     *
     * It could not be added until the suite was clean: 22 live wrong-thread
     * callers existed (test_engine's steal-domain and deep-sleep cases ticked
     * an engine rooted at g_sched while bound to an extra scheduler;
     * test_pipeline's two cross-core signal cases set tl to the SENDER to force
     * the remote path and never restored it). All four were fixed first —
     * none had reached a parked receiver, which is the only reason the older
     * assert never caught them.
     *
     * NULL self gets its OWN assert rather than a disjunct here. An earlier
     * draft wrote `self == NULL || ...` on the reasoning that the loop below
     * tolerates NULL — it does NOT: the next statement dereferences
     * self->cluster_size unconditionally, and a NULL call segfaults (measured).
     * The disjunct bought nothing but silence one line before the crash. */
    assert(self != NULL && "velo_scheduler_dispatch_inbound: NULL scheduler");
    assert(tl_velo_this_thread_scheduler_id == (uint32_t)self->header.task_id &&
           "velo_scheduler_dispatch_inbound applies inbound work to the "
           "target's header and MUST run on that scheduler's own thread");

    /* Bound by the TABLE's own size and nothing else — the mint admits
     * any lane < cluster_size, so the drain must read the SAME authority
     * or a minted lane could fill and never drain (silent message loss).
     * An unsized scheduler has cluster_size 0 and no lanes. Each slot
     * read is the ACQUIRE half of the lazy mint's release publish — the
     * pairing that makes the bus's zeroed cursors visible before its
     * first envelope (scheduler-scale S1). */
    for (uint32_t i = 0; i < self->cluster_size; i++) {
        if (i == (uint32_t)self->header.task_id) {
            continue;
        }

        velo_zero_alloc_bus_t *bus =
            atomic_load_explicit(&self->inbound_buses[i], memory_order_acquire);
        if (bus == NULL) {
            continue;
        }

        size_t current_head =
            atomic_load_explicit(&bus->head, memory_order_relaxed);
        size_t current_tail =
            atomic_load_explicit(&bus->tail, memory_order_acquire);

        // Process all available messages sequentially
        while (current_head != current_tail) {
            velo_message_envelope_t *slot =
                &bus->slots[current_head & VELO_CONFIG_BUS_MASK];

            if (slot->target_task_id < 0 ||
                slot->target_task_id >= VELO_CONFIG_MAX_TASKS) {
                VELO_WARNING(
                    "Message with invalid target task ID %d (valid range: "
                    "0-%d)",
                    slot->target_task_id, VELO_CONFIG_MAX_TASKS - 1);
                current_head++;
                continue;
            }

            velo_task_header_t *target =
                g_velo_task_registry[slot->target_task_id];

            if (!target) {
                current_head++;
                continue;
            }

            uint32_t actual_home = VELO_TASK_SCHED_ID(target->task_id);

            /* Control signal: never a mailbox message. If we are the home,
             * apply it (no mailbox required — this is how a light task is
             * cancelled). If the target migrated, re-route via the signal path
             * — never via velo_task_send below, which is for data messages and
             * rejects a mailbox-less target. */
            if (slot->message_type >= VELO_TASK_SIGNAL_BASE) {
                if (actual_home == (uint32_t)self->header.task_id) {
                    velo_task_apply_signal(target, slot->message_type);
                    current_head++;
                    continue;
                }
                if (velo_task_signal(slot->target_task_id,
                                     slot->message_type)) {
                    current_head++;
                    continue;
                }
                break; /* re-route bus choked; back off and retry next loop */
            }

            if (actual_home == (uint32_t)self->header.task_id) {
                // Task is local! Copy slot directly to its private queue
                velo_task_mailbox_t *mb = velo_task_mailbox_of(target);
                if (!mb) {
                    // Target is a light task with no mailbox; drop the message.
                    VELO_WARNING("Dropping message for task %d: not a "
                                 "messaging-tier task",
                                 slot->target_task_id);
                    current_head++;
                    continue;
                }

                /* THE MAILBOX IS BOUNDED HERE TOO. This push must refuse
                 * a full mailbox as velo_task_send's LOCAL path does — one
                 * queue, one answer; an unconditional push is not merely
                 * lossy: past capacity the ring wraps onto live slots, so the
                 * overwritten envelopes leak AND the same pointer ends up at
                 * several logical positions, which velo_task_mailbox_drain then
                 * frees more than once (ASan: `attempting double-free`). A
                 * larger mailbox only takes more lanes or ticks to reach it.
                 *
                 * Backing off is the whole answer, and it is the mechanism
                 * chan_host.h already describes: the slot stays in the bus
                 * (current_head is NOT advanced), the lane backs up, and
                 * velo_task_send starts refusing the remote producer — so the
                 * consumer's backpressure reaches the sender end to end
                 * instead of being absorbed by corrupting its mailbox. Same
                 * shape as the OOM and re-route-choked breaks around it: this
                 * lane is retried on the next drain, and only THIS lane —
                 * the outer loop still drains the others.
                 *
                 * ONE DOWNSTREAM CONSEQUENCE: a lane can stay
                 * non-empty indefinitely, and velo_scheduler_has_inbound is a
                 * term in both of the engine's deep-sleep predicates
                 * (engine.c). A PAIRED scheduler whose only pending work is
                 * such a lane therefore skips the cond_wait and spins its
                 * backoff ladder instead of parking. It needs a full mailbox
                 * AND a target that is not runnable, and the timer/IO arms
                 * bound their own waits — narrow, and strictly better than a
                 * double free. */
                if (velo_task_mailbox_is_full(mb)) {
                    break;
                }

                velo_message_envelope_t *private_msg =
                    malloc(sizeof(velo_message_envelope_t));
                if (!private_msg) {
                    break;
                }

                memcpy(private_msg, slot, sizeof(velo_message_envelope_t));

                mb->storage[mb->tail & mb->mask] = private_msg;
                mb->tail++;

                /* We are the task's home (owner) scheduler: wake it if it was
                 * parked in BLOCKED_RECEIVE, re-queuing it onto our own ready
                 * queue.  Plain BLOCKED tasks arrange their own wakeup. */
                velo_task_wake_on_message(target, /*front=*/false);

                current_head++; // Consume slot
            } else {
                // WORK STEALING EDGE CASE: Task migrated mid-flight.
                // Forward it to its new scheduler home.
                int forwarded = velo_task_send(
                    slot->sender_task_id, slot->target_task_id,
                    slot->message_type, slot->payload, slot->payload_size);
                if (forwarded) {
                    current_head++; // Safe to advance only if forward target
                                    // accepted it
                } else {
                    break; // Target bus choked, back off and resolve next loop
                }
            }
        }
        // Save consumed slots back to the bus memory boundary
        atomic_store_explicit(&bus->head, current_head, memory_order_release);
    }

    /* Completion-credit hints last: each wakes a nursery
     * owner parked on its join, on this thread, exactly as a delivered
     * envelope would have — and unlike one, it was never at risk of being
     * refused. Independent of cluster_size: a hint is pushed by address,
     * not through a lane. */
    velo_scheduler_credit_hints_drain(self);
}
