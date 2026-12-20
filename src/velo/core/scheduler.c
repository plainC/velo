/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file scheduler.c
 * @brief Zero-allocation task scheduler core implementation with coroutine
 * capabilities.
 *
 * Implements an O(1) round-robin scheduling loop using intrusive task pointers.
 * This implementation can run either as a blocking loop or as a cooperative
 * coroutine quantum slice managed by a higher-level engine runner.
 */

#include "velo/scheduler.h"

#include <assert.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/arena.h"
#include "velo/config.h"
#include "velo/core/internal.h"
#include "velo/core/sync.h"
#include "velo/core/termination_engine.h"
#include "velo/core/thread.h"
#include "velo/extern_pool.h"
#include "velo/future.h"
#include "velo/io.h"
#include "velo/macros.h"
#include "velo/nursery.h" /* uses: velo_nursery_teardown_scopes */
#include "velo/qsbr.h"
#include "velo/schedstats.h"
#include "velo/termination.h"

/* Reclaim the task limbo at most this often, or sooner if it grows this deep.
 * The cadence is the PRIMARY trigger; the depth is a safety valve for a churn
 * rate high enough that the cadence would let the limbo balloon.
 *
 * THE DEPTH MUST SIT WELL ABOVE cadence x per-slice churn, or it becomes the
 * primary trigger and the cadence does nothing. MEASURED at 4095 participants,
 * 16 retires/slice (Release, min of 3, idle box; baseline = before task
 * retirement = 131 ns/task):
 *   reclaim every slice          430 ns/task  (+226%)
 *   cadence 16, depth 64         406          (+209%)  <- depth fired every 4
 *   cadence 16, depth 4096       182          (+38%)
 *   cadence 64, depth 4096       175          (+33%)
 * The first tuning shipped 16/64 and was barely better than no cadence at all,
 * for exactly that reason. With these values the cost is FLAT in participant
 * count (+27-29% at hwm 1, 64, 512 and 4095 alike) instead of scaling with it,
 * which was the actual pathology. */
#define VELO_TASK_GC_SLICE_CADENCE 64u
#define VELO_TASK_GC_PENDING_HIGH 4096u
/* Most task headers one slice-boundary reclaim frees. Twice the depth valve,
 * so a limbo deep enough to fire the valve drains faster than one slice can
 * refill it; quiescence is reported between batches (velo/qsbr.h). */
#define VELO_TASK_GC_RECLAIM_MAX ((size_t)2 * VELO_TASK_GC_PENDING_HIGH)
#include "velo/ref.h"  /* uses: velo_ref_count (the park-reference assert) */
#include "velo/task.h" /* uses: velo_task_release, velo_task_destroy */
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"
#include "velo/text_out.h"
#include "velo/timer.h"
#include "velo/utils/log.h"
#include "velo/utils/task_list.h" /* uses: velo_task_list_count */

/* The scheduler-id space, as a bitmap of ids currently IN USE.
 *
 * An id is both a g_velo_schedulers[] index and a QSBR participant id, so the
 * space is small, dense, and hard-capped at VELO_CONFIG_MAX_SCHEDULERS. It is
 * allocated lowest-free and RECLAIMED on destroy — not handed out by a
 * monotonic counter, which never gives an id back: a process that stands up
 * and tears down schedulers in sequence (every velo_lang_run_vm does exactly
 * one) would run out after MAX_SCHEDULERS runs with only ONE live at a time,
 * and the failure would land nowhere near the code that consumed the space.
 *
 * Reuse is safe because an id owns no state that outlives its scheduler:
 * velo_qsbr_online re-initialises the participant slot it names (epoch +
 * online flag), and velo_worker_detach clears the registry slot.
 *
 * Lowest-free also RECOVERS the 0..N-1 layout the bus matrix assumes for a
 * cluster: on an EMPTY space, N schedulers created together get ids 0..N-1.
 * That is a property the counter lost permanently after the first teardown,
 * and it is why reset_ids existed. Note it is conditional either way — created
 * alongside a live scheduler parked at a low id, a cluster still lands on
 * non-contiguous ids, exactly as it did before.
 */
#define VELO_SCHED_ID_WORDS ((VELO_CONFIG_MAX_SCHEDULERS + 63u) / 64u)
static atomic_uint_least64_t g_scheduler_ids[VELO_SCHED_ID_WORDS];

/* Engines counted as parked on a work cond (velo_scheduler_cond_sleep_begin,
 * velo/core/internal.h). */
static _Atomic uint32_t g_cond_sleepers;

void
velo_scheduler_cond_sleep_begin(void)
{
    atomic_fetch_add_explicit(&g_cond_sleepers, 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_seq_cst); /* carries the ordering */
}

void
velo_scheduler_cond_sleep_end(void)
{
    atomic_fetch_sub_explicit(&g_cond_sleepers, 1u, memory_order_relaxed);
}

/* The lowest free id, marked in use; VELO_SCHEDULER_ID_NONE (task_pipeline.h,
 * the one owner of that constant) when the space is full — a real, reportable
 * condition, not an allocation failure. */
static uint32_t
scheduler_id_acquire(void)
{
    for (uint32_t w = 0; w < VELO_SCHED_ID_WORDS; w++) {
        uint_least64_t cur =
            atomic_load_explicit(&g_scheduler_ids[w], memory_order_relaxed);
        /* `cur != UINT64_MAX` is "some bit in this word is still clear".
         * uint_least64_t is exactly 64 bits everywhere this builds; were it
         * wider, the extra bits stay clear and the loop still terminates via
         * the >= MAX break below. */
        while (cur != UINT64_MAX) {
            unsigned bit = 0;
            while ((cur >> bit) & 1u) {
                bit++;
            }
            uint32_t id = w * 64u + bit;
            if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
                break; /* a padding bit past the cap in the last word */
            }
            uint_least64_t want = cur | ((uint_least64_t)1u << bit);
            /* On failure the CAS reloads `cur`, so the retry sees the winner's
             * bit and picks the next free one. */
            if (atomic_compare_exchange_weak_explicit(
                    &g_scheduler_ids[w], &cur, want, memory_order_acq_rel,
                    memory_order_relaxed)) {
                return id;
            }
        }
    }
    return VELO_SCHEDULER_ID_NONE;
}

/* Return @p id to the space. Called once the scheduler holding it has left both
 * registries, so the id names nothing by the time it can be handed out again.
 */
static void
scheduler_id_release(uint32_t id)
{
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return;
    }
    atomic_fetch_and_explicit(&g_scheduler_ids[id / 64u],
                              ~((uint_least64_t)1u << (id % 64u)),
                              memory_order_release);
}

void
velo_scheduler_reset_ids(void)
{
    /* The id space doubles as g_velo_schedulers[] indices, so resetting it
     * while a scheduler is still registered would alias live slots — the same
     * heap-corruption class this reset exists to prevent. Surface misuse loudly
     * rather than fail silently; the contract is "no schedulers live here". */
    for (uint32_t i = 0; i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        if (g_velo_schedulers[i] != NULL) {
            VELO_WARNING("velo_scheduler_reset_ids: scheduler %u still "
                         "registered; resetting the id space may alias slots",
                         i);
            break;
        }
    }
    for (uint32_t w = 0; w < VELO_SCHED_ID_WORDS; w++) {
        atomic_store_explicit(&g_scheduler_ids[w], 0, memory_order_relaxed);
    }
}

/* Internal function matching the task runner signature for the scheduler
 * coroutine */
static velo_task_status_t
velo_scheduler_coroutine_callback(velo_task_header_t *self);
static velo_task_status_t velo_scheduler_slice(velo_scheduler_t *scheduler,
                                               velo_task_header_t *self);

/* Is @p code a LANGUAGE FAULT -- a runtime task-kill the program's own source
 * caused (types.h category 7's VELO_ERROR_LANG_RUNTIME, the numerical guard's
 * VELO_ERROR_TRAP_NUMERIC) that the language layer reports to the user itself,
 * or VELO_ERROR_LANG_EXIT, which reports nothing at all?
 * The terminal FAILURE log below keys on it. Deliberately a short
 * allow-list: a new code is a real crash (CRITICAL) until it is added here. */
static bool
task_error_is_language_fault(int code)
{
    return code == VELO_ERROR_LANG_RUNTIME || code == VELO_ERROR_TRAP_NUMERIC ||
           code == VELO_ERROR_LANG_EXIT;
}

/* Prints a failed task's embedded exception frame to stderr. Only the scheduler
 * reports task failures, so this lives here rather than in a shared header. */
static void
velo_print_exception(velo_task_header_t *task)
{
    if (!task) {
        return;
    }
    const velo_task_error_t *exc = velo_task_exception(task);
    velo_text_printf(
        stderr,
        "\n===========================================================\n"
        "  VELO TASK EXCEPTION REPORT\n"
        "=============================================================\n"
        "  Task Address : %p\n"
        "  Task Type    : %u\n"
        "  Error Code   : %d\n"
        "  Message      : %s\n"
        "  Location     : %s:%u\n"
        "=============================================================\n\n",
        (void *)task, task->type, exc->error_code,
        velo_task_get_error_msg(task),
        exc->error_file ? exc->error_file : "Unknown File", exc->error_line);
}

velo_scheduler_t *
velo_scheduler_create(void)
{
    /* calloc: leaves global_sync_mutex/global_work_cond and the inbound_buses
     * TABLE POINTER NULL by default, so consumers that guard on these (the
     * engine backoff, the cross-core wake broadcast, the lazy lane mint)
     * behave correctly before velo_scheduler_set_sync /
     * velo_scheduler_set_cluster_size have run — an unsized scheduler
     * refuses cross-core delivery, the pre-S1 unwired posture. */
    velo_scheduler_t *scheduler =
        (velo_scheduler_t *)calloc(1, sizeof(velo_scheduler_t));
    if (!scheduler) {
        return NULL;
    }

    /* Default execution quantum: run up to 32 tasks per time-slice tick */
    scheduler->quantum_ticks = 32;

    /* Initialize the embedded task header so the scheduler itself is a
     * coroutine, and use it as the circular list sentinel for the ready queue
     */
    scheduler->header.refc.refcount = 1; /* Self-owned initial reference */
    scheduler->header.type = 0; /* Reserved type for core infrastructure */
    scheduler->header.sched_state = 0;
    scheduler->header.run_fn = velo_scheduler_coroutine_callback;

    /* Take an id from the space. Exhaustion means MAX_SCHEDULERS schedulers are
     * LIVE at once — a real limit, not a transient allocation failure — so it
     * is reported as itself. */
    uint32_t id = scheduler_id_acquire();
    /* The id space and the scheduler registry are two structures that must
     * agree, and nothing but this checks that they do: a free id must not name
     * a scheduler that is still registered. It catches the aliasing class this
     * whole allocator exists to prevent — an id released while its holder is
     * still in g_velo_schedulers[] (a destroy path that skipped detach), a
     * velo_scheduler_reset_ids() called while schedulers are live (which only
     * warns), or the allocator itself handing out an id twice. Free in release
     * (NDEBUG), and the alternative to failing here is two schedulers sharing a
     * registry slot and a QSBR participant, which fails far away from the
     * cause. */
    assert((id == VELO_SCHEDULER_ID_NONE || g_velo_schedulers[id] == NULL) &&
           "scheduler id handed out while still registered in "
           "g_velo_schedulers[]");
    if (id == VELO_SCHEDULER_ID_NONE) {
        VELO_CRITICAL("All %u scheduler ids are in use "
                      "(VELO_CONFIG_MAX_SCHEDULERS); cannot create another",
                      VELO_CONFIG_MAX_SCHEDULERS);
        free(scheduler);
        return NULL;
    }
    scheduler->header.task_id = id;

    /* Initialise each priority band's ready queue. The scheduler's own header
     * is not a list sentinel (it stays the coroutine identity); the ready
     * tasks live in these per-band lists. */
    for (int band = 0; band < VELO_CONFIG_PRIORITY_BANDS; band++) {
        velo_task_list_init(&scheduler->ready_bands[band]);
    }
    /* The mailbox-parked list: tasks this scheduler owns that are on no ready
     * band and in none of the three park registries. */
    velo_task_list_init(&scheduler->mbox_parked);

    /* Clear the ready-queue spinlock: malloc memory is indeterminate, and
     * VELO_LOCK spins forever if the flag starts life set. */
    atomic_flag_clear(&scheduler->queue_lock);

    /* Register as a QSBR participant: this scheduler's quiescent states (slice
     * boundaries) gate reclamation of data structures its tasks read. */
    velo_qsbr_online((unsigned)scheduler->header.task_id);

    /* Create the wakeup self-pipe so cross-core events can break this
     * scheduler's blocking IO poll. Degrades gracefully if it fails. */
    velo_scheduler_io_init(scheduler);

    /* Initialise the (empty) timer registry, symmetric with the IO setup. */
    velo_scheduler_timer_init(scheduler);

    /* Per-scheduler scratch arena (single-owner, reset each slice). Lazy: no
     * allocation until first use. */
    velo_arena_init(&scheduler->scratch, 0);

    /* Task-header reclamation limbo stays NULL here and is created on the
     * FIRST retire (velo_task_release). Lazy for the same reason the scratch
     * arena above is: a scheduler that never frees a task should own no heap,
     * and several tests free a scheduler struct directly rather than through
     * velo_scheduler_destroy -- an eager allocation here turns that
     * long-standing shortcut into a leak. NULL is a working state: the release
     * path falls back to an immediate free. */

    return scheduler;
}

void
velo_scheduler_set_quantum(velo_scheduler_t *scheduler, uint32_t ticks)
{
    if (scheduler && ticks >= 1) {
        scheduler->quantum_ticks = ticks;
    }
}

void
velo_scheduler_set_sync(velo_scheduler_t *scheduler, struct velo_mutex *mutex,
                        struct velo_cond *cond)
{
    if (scheduler) {
        /* A termination-group member must stay PAIRLESS: with a
         * pair its idle engine parks on the cond and never goes passive, so
         * its group could never terminate. velo_termination_add refuses the
         * other order; this is the same rule from this side. */
        assert((scheduler->term_member == NULL || mutex == NULL) &&
               "velo_scheduler_set_sync: a termination-group member must "
               "stay pairless");
        scheduler->global_sync_mutex = mutex;
        scheduler->global_work_cond = cond;
    }
}

void
velo_scheduler_destroy(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }

    /* EMPTY THE MAILBOX-PARKED LIST FIRST — before ANYTHING that can free a
     * parked task. That ordering is the whole correctness of this loop, and
     * getting it wrong is a use-after-free rather than a missed cleanup.
     *
     * Why it must be here and not lower: a task parked by
     * velo_task_receive_timeout is BLOCKED_RECEIVE *and* in the timer heap, so
     * it is on this list AND holds a timer registration. velo_scheduler_
     * timer_fini below drops that registration's reference, which can be the
     * task's LAST — it frees. A clear loop running after the finalizers then
     * walks and splices through freed memory (reproduced under ASan:
     * heap-use-after-free in velo_task_list_del, freed by velo_task_free via
     * timer_fini). The io/future finalizers and velo_nursery_teardown_scopes'
     * join-pin release are the same shape.
     *
     * Why the loop is needed at all: the head lives IN this scheduler and is
     * about to be freed. A parked task that SURVIVES teardown — an external
     * holder keeps the memory; the #64b sweep below only takes back the id —
     * would otherwise keep next/prev pointing into freed scheduler memory, and
     * its next velo_scheduler_queue_task would take the unlink branch and write
     * through them. velo_task_list_del NULLs both links, which is the state a
     * task off every list must be in.
     *
     * Nothing between here and free(scheduler) can re-link: every link happens
     * in the dispatch loop's BLOCKED_RECEIVE arm, and this scheduler dispatches
     * nothing again. */
    while (!velo_task_list_empty(&scheduler->mbox_parked)) {
        velo_task_list_del(scheduler->mbox_parked.next);
    }

    /* Leave the QSBR registry so a torn-down scheduler never holds back
     * reclamation for the data structures other schedulers still use. */
    /* Read the id ONCE, before anything can free the block it lives in: the
     * mailbox-park sweep below needs it, and so does the id release at the end.
     */
    int sched_id = (int)scheduler->header.task_id;

    /* The bus table and any lazily-minted lanes die with their scheduler
     * (idempotent with velo_pipeline_destroy's walk — whichever runs first
     * frees, the other sees NULL). */
    velo_scheduler_buses_fini(scheduler);

    /* A termination group may outlive its member schedulers:
     * drop the group's back-pointer so its destroy never writes here. */
    velo_termination_detach(scheduler);

    velo_qsbr_offline((unsigned)scheduler->header.task_id);

    /* Leave the scheduler registry too, so g_velo_schedulers[] never retains a
     * pointer to this about-to-be-freed scheduler (otherwise a later
     * velo_engine_request_global_shutdown could dereference freed memory). */
    velo_worker_detach(scheduler);

    /* Completion-credit hints posted for owners on this scheduler (gitea
     * #447 S0) — AFTER the detach, like the report request: a remote child
     * finds the home by id, and once the slot is empty no new hint can
     * land. Each queued hint holds a block reference; nobody will drain
     * them now, so give the references back without waking anyone. */
    velo_scheduler_credit_hints_discard(scheduler);

    /* Drain AFTER the detach, not before: the scheduler leaves
     * g_velo_schedulers[] in the detach, so draining earlier leaves a window in
     * which a requester can still find it by id and CAS into the slot — that
     * request would then never be answered, and its withdraw CAS would run
     * against freed memory. Draining here means the slot cannot be re-armed
     * once it is empty. (Residual, inherent without refcounting the scheduler:
     * a requester that loaded `target` BEFORE the detach. Stated in
     * request_report's doc.) */
    velo_scheduler_drain_report_request(scheduler);

    /* Release IO state: drop the references held for tasks still parked on fd
     * readiness (off every ready queue, so the drain below would miss them) and
     * close the wakeup pipe. */
    velo_scheduler_io_fini(scheduler);

    /* Release the references held for tasks still parked on a timer (also off
     * every ready queue, so the drain below would miss them). */
    velo_scheduler_timer_fini(scheduler);

    /* Free the send-space wake cells. Unlike the three finalizers around it
     * this one owns NO task references and has no join-pin to cut — it drops
     * only this scheduler's own reference on each cell; the producers parked
     * on those cells belong to the future-waiter registry below.
     *
     * ORDER AGAINST future_fini DOES NOT MATTER, and saying so is worth more
     * than a plausible rule: this table holds a reference of its own on every
     * cell it names, so future_fini can only ever take a cell from 1+N
     * references to 1 — it cannot drop the last one — and send_fini resolves
     * nothing, so it cannot wake a task onto a scheduler being destroyed
     * either way. (An earlier version of this comment asserted the opposite;
     * a review swapped the two calls, rebuilt under ASan and found all three
     * park suites green with no leak and no use-after-free.) */
    velo_scheduler_send_fini(scheduler);

    /* Release the references held for tasks still parked awaiting a future
     * (likewise off every ready queue). */
    velo_scheduler_future_fini(scheduler);

    /* Finalize remaining tasks across every priority band: drain mailboxes and
     * drop references. */
    velo_task_header_t *pos;
    velo_task_header_t *n;
    for (int band = 0; band < VELO_CONFIG_PRIORITY_BANDS; band++) {
        velo_task_list_for_each_safe(pos, n, &scheduler->ready_bands[band])
        {
            /* Leave the task registry BEFORE freeing — only a task that exits
             * under its own power unregisters itself, so one still QUEUED here
             * would leave g_velo_task_registry naming freed memory. The
             * identity guard and the rest of the reasoning live on
             * velo_task_unregister_task. */
            velo_task_unregister_task(pos);
            /* Cut the JOIN-PIN cycle before the destroy: a nursery owner
             * still QUEUED at teardown (spawned children, never got its
             * slice) is pinned by its own scope, and velo_task_destroy knows
             * nothing about nurseries. Safe here — the ready queue's
             * reference, the one destroy drops, holds the memory through the
             * walk. */
            velo_nursery_teardown_scopes(pos);
            velo_task_destroy(pos);
        }
    }

    /* THE MAILBOX-PARK SWEEP (backlog #64b), and it must run AFTER everything
     * above.
     *
     * A task parked on its MAILBOX is in none of the three per-scheduler
     * registries — a bare VELO_TASK_BLOCK_RECEIVE registers with nobody — and
     * it is on no ready band either, so until now NOTHING at teardown reached
     * it: not the three finalizers, not the drain. Its registry slot survived
     * the scheduler that owned it, and every consumer that dereferences a slot
     * then reads a task whose home is gone (velo_task_send resolves the home
     * scheduler out of it; ids are recycled with no generation counter).
     *
     * The rule is NOT "such a task is unreachable" — that would be false, and
     * the park invariant asserted below says so: a mailbox park REQUIRES an
     * external keeper (a nursery join pin, an unwinding reference, or a
     * creator's reference). The true and sufficient statement is weaker:
     * NOTHING CAN EVER RUN IT AGAIN, because its home scheduler is going away,
     * so its SLOT must not outlive that scheduler. The holder keeps the memory;
     * this only takes back the id. That weaker claim is also exactly what
     * justifies not deccing below.
     *
     * Keyed on the HOME, and on nothing else — a bare BLOCKED park registers
     * with nobody just as a BLOCK_RECEIVE does, and enumerating park states is
     * the census that has come up short repeatedly in this area.
     *
     * Home alone is enough: the home bits are stamped when a task is QUEUED,
     * and an unqueued task carries VELO_SCHEDULER_ID_NONE, so it fails this
     * comparison on its own (a home of 0 would alias scheduler 0 and
     * unregister a live task somebody else owned).
     *
     * A task with home == this scheduler was queued here,
     * and a queued task is on a ready band — where the drain loop above reaches
     * it first and unregisters it, so this sweep never sees it. The one residue
     * is the transient work-steal window (a thief has popped the task but not
     * yet re-queued it), which is a concurrent-teardown hazard.
     *
     * AFTER the drain, because the drain unregisters what it frees, and after
     * the three finalizers for the same reason (#64a) — so what remains here is
     * exactly what nothing else could reach.
     *
     * A LINEAR SWEEP of the registry, which is affordable only because this is
     * teardown: once per scheduler, never on a dispatch path.
     *
     * THE JOIN-PIN CYCLE IS CUT HERE TOO (backlog #60/#64 residue, closed).
     * An owner-child parked on its own join holds a SELF-REFERENCE — its
     * nursery pins its owner, and the owner is itself — so for a long time
     * this sweep could only reclaim the SLOT and had to leave the task
     * pinned forever, "because the scheduler cannot know where a task's
     * nursery lives". That premise EXPIRED when the nursery stack moved onto
     * the messaging task header: velo_task_nurseries_of hands teardown the
     * whole stack, and velo_nursery_teardown_scopes below abandons and finis
     * every scope, dropping each pin. The transient reference around it is
     * this sweep's substitute for the park reference the three finalizers
     * hold: the sweep holds nothing of its own, and both the scope walk and
     * the unwinding release need the memory alive — so the wrap makes the
     * final dec the ONE place the task can free, exactly when the dropped
     * pins were its last references. A task some external holder still
     * references is untouched by that dec: the holder keeps the memory, as
     * this sweep always promised. */
    /* BOUNDED BY THE REGISTRY HIGH-WATER MARK, not by the ceiling. A slot above
     * the highest index ever registered has never been written, so it is NULL
     * and the filter below would skip it — the bound changes nothing about
     * which tasks this reclaims. MEASURED: the unbounded walk was 42 us of a
     * scheduler's 50.7 us teardown in Release, and across the whole suite it
     * was 19,687 sweeps of 65,535 slots to reclaim FIVE tasks. */
    const int sweep_bound = velo_task_registry_high_water();
    for (int i = 1; i < sweep_bound; i++) {
        velo_task_header_t *stray = g_velo_task_registry[i];
        if (stray == NULL || stray->sched_state == VELO_TASK_STATUS_INIT ||
            VELO_TASK_SCHED_ID(stray->task_id) != (uint32_t)sched_id) {
            continue;
        }
        velo_task_unregister_task(stray);
        /* NO net reference drop HERE (the inc/release pair below cancels
         * out), and that asymmetry with the three finalizers is the whole
         * point: each of them drops the reference IT TOOK when the task parked
         * (io.c/timer.c/future.c each velo_ref_inc at park). A bare
         * VELO_TASK_BLOCK_RECEIVE takes NONE — registering with nobody is
         * exactly what makes this park unreachable — so there is no park
         * reference here to give back, and deccing one anyway frees a task
         * somebody else still owns. Measured: a double free, immediately.
         *
         * What IS released: every nursery scope's JOIN PIN (the cycle cut, see
         * the block comment above) and an UNWINDING reference — taken by
         * VELO_TASK_UNWIND_BEGIN in the task's own cleanup, which a cleanup
         * parked on its mailbox will never resume to release; the call is
         * guarded on the unwinding flag, so it is a no-op for an ordinary
         * park. Both releases can drop the LAST reference, and each reads the
         * task after (the scope walk through `head`, the unwinding release
         * through the flag), so the pair is wrapped in a transient reference
         * whose dec is the one place the free can happen — and the last touch
         * of `stray`. */
        velo_ref_inc(&stray->refc);
        velo_nursery_teardown_scopes(stray);
        velo_task_release_unwinding(stray);
        velo_task_release(stray);
    }

    /* Free the scratch arena's chunks (single-threaded: scheduler is offline).
     */
    velo_arena_fini(&scheduler->scratch);

    /* Retired task headers and trie nodes: another scheduler may still be
     * reading them (a registry lookup, a trie written here), so what is
     * still within a grace period is orphaned, freed by a later destroy or
     * GC pass once every online participant has passed it. */
    velo_qsbr_domain_destroy_deferred(scheduler->task_gc,
                                      VELO_SCHEDULER_ID_NONE);
    scheduler->task_gc = NULL;
    velo_qsbr_domain_destroy_deferred(scheduler->gc_domain,
                                      VELO_SCHEDULER_ID_NONE);
    scheduler->gc_domain = NULL;
    (void)velo_qsbr_orphans_reclaim(VELO_SCHEDULER_ID_NONE);
    /* A wake still armed: its awaiter's references went with
     * velo_scheduler_future_fini; this is the scheduler's own. */
    velo_future_release(scheduler->gc_wake);
    scheduler->gc_wake = NULL;
    scheduler->gc_task = NULL;

    /* Give the id back LAST — after qsbr_offline and worker_detach above, so it
     * names nothing in either registry by the time another scheduler can take
     * it. Read before the free, since it lives in the block being released. */
    free(scheduler);
    scheduler_id_release((uint32_t)sched_id);
}

velo_scheduler_t *
velo_scheduler_self(void)
{
    /* The ONE place that turns this thread's id into a scheduler. It is a
     * bounds check as much as a lookup: the id is VELO_SCHEDULER_ID_NONE on a
     * thread that never attached or has since detached, and indexing
     * g_velo_schedulers[] with it would read out of bounds. Every caller must
     * treat NULL as "not on a scheduler thread". */
    uint32_t id = tl_velo_this_thread_scheduler_id;
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return NULL;
    }
    return g_velo_schedulers[id];
}

velo_arena_t *
velo_scheduler_arena(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_self();
    return scheduler != NULL ? &scheduler->scratch : NULL;
}

/* THE one body of velo_scheduler_queue_task and its _front twin: @p front
 * picks the band's head over its tail, everything else (the home stamp, the
 * parked-list unlink, the counts, the cross-core wake) is shared, so the
 * two cannot drift on any rule but the link position. */
static void
scheduler_queue_task_at(velo_scheduler_t *scheduler, velo_task_header_t *task,
                        bool front)
{
    if (!scheduler || !task) {
        return;
    }

    VELO_LOCK(&scheduler->queue_lock);
    velo_ref_inc(&task->refc);
    /* Bind the home scheduler ONLY on first placement or work-steal migration
     * (see velo_scheduler_steal).  Once a task has started, its home bits are
     * stable and must not be rewritten: a requeue (yield, or a BLOCKED_RECEIVE
     * wakeup) runs on the home thread while remote senders concurrently read
     * task_id to route messages, so an unconditional write here would be a data
     * race on a non-atomic field.
     *
     * "FIRST PLACEMENT" IS ASKED DIRECTLY — has this task no home yet — and the
     * INIT test is kept only for the steal path. INIT alone would be a PROXY
     * for the same question and miss a task queued in any other state (a
     * caller that sets READY before queueing, as
     * tests/integration/test_timer_timeout.c's rcv_init does), which would
     * never be stamped and work only by luck on scheduler 0. */
    if (task->sched_state == VELO_TASK_STATUS_INIT ||
        VELO_TASK_SCHED_ID(task->task_id) == VELO_SCHEDULER_ID_NONE) {
        task->task_id = VELO_TASK_MAKE_ID(VELO_TASK_INDEX(task->task_id),
                                          scheduler->header.task_id);
    }
    /* Enqueue into the task's priority band: DECODE the signed band bits,
     * then index (band+4) — a zeroed header decodes to NORMAL and lands
     * mid-array. Total by construction: every 3-bit pattern decodes to
     * -4..+3 and indexes 0..7, and VELO_CONFIG_PRIORITY_BANDS is exactly
     * 1<<3 (static-asserted in types.h), so the old defensive clamp had no
     * value left to catch. */
    uint32_t band = (uint32_t)VELO_PRIORITY_BAND_INDEX(
        VELO_PRIORITY_DECODE(task->priority));
    /* UNLINK FROM THE MAILBOX-PARKED LIST, if this task was on it. ONE copy
     * of the rule, here rather than at each waker, because EVERY path that
     * revives a parked task funnels through this function: a message wake
     * (velo_task_wake_on_message), a receive-timeout firing (timer.c's drain),
     * and a TERMINATE signal re-queueing a parked task to reach its terminate:
     * label. Three sites would be three chances to forget, and a forgotten
     * unlink leaves a freed task chained into its scheduler's list.
     *
     * BOTH links are tested, not just `next`: they are always set and cleared
     * as a PAIR, but nothing states that to the static analyser, which proves
     * velo_task_list_del dereferences a possibly-NULL `prev` from a
     * next-only guard. Testing both is the honest spelling of the pairing.
     *
     * `next != NULL` means "on SOME list", and it is sound only because the
     * one list a task can be on here is the PARKED one: every removal path
     * (velo_task_list_del, pop_front, pop_back) NULLs both links, header init
     * zeroes them, and a task is on at most one list at a time. It is NOT a
     * check that the task is parked — if a task on a READY BAND were ever
     * re-queued, this would silently unlink it from that band and re-add it
     * with NO matching ready_count/ready_band_count decrement, breaking the
     * invariant types.h calls load-bearing (every count update inside the same
     * queue_lock section as its link mutation). No caller does that today; the
     * debug assert below is what keeps it that way. */
    /* The walk is O(K) in the number of PARKED tasks, and it is the only part
     * of this feature that scales: MEASURED on this box at the worst case (the
     * woken task at the list tail), Debug 331 ns/wake at K=1 -> 7096 at K=500
     * -> 75969 at K=4000 (229x), while Release stays flat at ~145-158 ns. The
     * whole ctest suite and the ASan tier are Debug builds, and a scheduler
     * holding MANY parked tasks is precisely the regime this list exists to
     * report on — so the cost lands exactly where the feature is meant to be
     * used. Hence its own switch, default on: a scale or soak run can drop the
     * walk without giving up every other assert in the build. */
#if !defined(VELO_DEBUG_PARK_LIST_SCAN)
#define VELO_DEBUG_PARK_LIST_SCAN 1
#endif
#if VELO_DEBUG_PARK_LIST_SCAN
    assert((task->next == NULL ||
            velo_task_list_contains(&scheduler->mbox_parked, task)) &&
           "queue_task's unlink assumes a linked task is on the PARKED list; "
           "re-queueing a task that is on a ready band would drop its count");
#endif
    if (task->next != NULL && task->prev != NULL) {
        velo_task_list_del(task);
    }

    /* Count BEFORE the link (types.h: ready_band_count's order rule) — a torn
     * reader must see a phantom task, never miss a real one. */
    atomic_fetch_add_explicit(&scheduler->ready_band_count[band], 1,
                              memory_order_relaxed);
    if (front) {
        velo_task_list_add_head(&scheduler->ready_bands[band], task);
    } else {
        velo_task_list_add_tail(&scheduler->ready_bands[band], task);
    }
    atomic_fetch_add_explicit(&scheduler->ready_count, 1, memory_order_relaxed);
    if (velo_schedstats_enabled()) {
        /* Opt-in latency report (VELO_SCHEDSTATS): the wait's
         * start (consumed by the dispatcher after its pop). */
        velo_schedstats_note_enqueue(VELO_TASK_INDEX(task->task_id));
    }
    VELO_UNLOCK(&scheduler->queue_lock);

    /* NEW SIGNAL TRIGGER: If we have a synchronization channel, broadcast to
     * sleeping cores. The same condition (sync configured == multicore) gates
     * the IO wakeup: only another thread can enqueue to a scheduler that is
     * parked in its blocking IO poll, so single-core enqueue needs neither. */
    if (scheduler->global_sync_mutex && scheduler->global_work_cond) {
        /* Wake every core parked on the cond so it can steal; a core not
         * counted (the fenced count, the Dekker pair in velo/core/internal.h)
         * is awake and finds the task itself. */
        atomic_thread_fence(memory_order_seq_cst);
        if (atomic_load_explicit(&g_cond_sleepers, memory_order_seq_cst) != 0) {
            velo_mutex_lock(scheduler->global_sync_mutex);
            velo_cond_broadcast(scheduler->global_work_cond);
            velo_mutex_unlock(scheduler->global_sync_mutex);
        }

        /* Also break the target's blocking IO poll: a core parked on fd
         * readiness does not wait on the cond above, so the broadcast alone
         * would not wake it. The task is already on the ready list (published
         * above), so the woken poll's next loop pass sees it. */
        velo_scheduler_io_wakeup_signal(scheduler);
    } else if (scheduler->term_member != NULL &&
               tl_velo_this_thread_scheduler_id !=
                   (uint32_t)scheduler->header.task_id) {
        /* A PAIRLESS termination-group member fed from ANOTHER
         * thread: count the event and wake the member if it parked passive.
         * After the publish above (the notify contract). The thread test
         * keeps the owner's own re-queues — every yield — off the atomic;
         * an owner-thread enqueue needs no count because the owner is
         * active and re-checks its queue before it can go passive. Also
         * break a blocking IO poll, exactly as the paired arm does. */
        velo_termination_notify(scheduler);
        velo_scheduler_io_wakeup_signal(scheduler);
    }
}

void
velo_scheduler_queue_task(velo_scheduler_t *scheduler, velo_task_header_t *task)
{
    scheduler_queue_task_at(scheduler, task, /*front=*/false);
}

void
velo_scheduler_queue_task_front(velo_scheduler_t *scheduler,
                                velo_task_header_t *task)
{
    scheduler_queue_task_at(scheduler, task, /*front=*/true);
}

void
velo_scheduler_move_task_front(velo_scheduler_t *scheduler,
                               velo_task_header_t *task)
{
    if (!scheduler || !task) {
        return;
    }
    VELO_LOCK(&scheduler->queue_lock);
    if (task->next != NULL && task->prev != NULL) {
        uint32_t band = (uint32_t)VELO_PRIORITY_BAND_INDEX(
            VELO_PRIORITY_DECODE(task->priority));
        /* A move is neither a push nor a pop: the counts stay. The one
         * list a READY/YIELD task with both links set can be on is its
         * ready band (queue_task's unlink rule names the parked list as
         * the only other list, and a parked task is never READY). */
#if VELO_DEBUG_PARK_LIST_SCAN
        assert(velo_task_list_contains(&scheduler->ready_bands[band], task) &&
               "move_task_front: a linked READY task must be on its band");
#endif
        velo_task_list_del(task);
        velo_task_list_add_head(&scheduler->ready_bands[band], task);
    }
    VELO_UNLOCK(&scheduler->queue_lock);
}

void
velo_scheduler_set_task_priority(velo_scheduler_t *scheduler,
                                 velo_task_header_t *task,
                                 velo_task_priority_t priority)
{
    if (!scheduler || !task) {
        return;
    }
    assert(tl_velo_this_thread_scheduler_id ==
               (uint32_t)scheduler->header.task_id &&
           "velo_scheduler_set_task_priority writes the task's header and "
           "MUST run on its home scheduler's thread");
    VELO_LOCK(&scheduler->queue_lock);
    /* Linked and not mailbox-parked = on its ready band (the two lists a task
     * can be on; queue_task's unlink rule). */
    bool on_band = task->next != NULL && task->prev != NULL &&
                   task->sched_state != VELO_TASK_STATUS_BLOCKED_RECEIVE;
    uint32_t from = (uint32_t)VELO_PRIORITY_BAND_INDEX(
        VELO_PRIORITY_DECODE(task->priority));
    velo_task_set_priority(task, priority);
    uint32_t to = (uint32_t)VELO_PRIORITY_BAND_INDEX(
        VELO_PRIORITY_DECODE(task->priority));
    if (on_band && from != to) {
#if VELO_DEBUG_PARK_LIST_SCAN
        assert(velo_task_list_contains(&scheduler->ready_bands[from], task) &&
               "set_task_priority: a linked READY task must be on its band");
#endif
        /* The new band's count first, the old one's last (types.h:
         * ready_band_count's order rule): a torn reader sees a phantom
         * task, never misses the real one. */
        atomic_fetch_add_explicit(&scheduler->ready_band_count[to], 1,
                                  memory_order_relaxed);
        velo_task_list_del(task);
        velo_task_list_add_head(&scheduler->ready_bands[to], task);
        atomic_fetch_sub_explicit(&scheduler->ready_band_count[from], 1,
                                  memory_order_relaxed);
    }
    VELO_UNLOCK(&scheduler->queue_lock);
}

/*
 * The scheduler this thread is CURRENTLY DRIVING, or NULL.
 *
 * Distinct from tl_velo_this_thread_scheduler_id, and the difference is
 * load-bearing for the report API. That id says which scheduler this thread
 * ATTACHED; it survives handing the scheduler to another thread to run, so a
 * thread that registered a scheduler and then spawned an engine thread for it
 * still answers velo_scheduler_self() with that scheduler while a DIFFERENT
 * thread dispatches it. Basing "may I collect inline?" on that is a race
 * (test_shell_kill has exactly this topology and caught it).
 *
 * This marker is set only while a dispatch is on THIS thread's stack, which is
 * precisely the condition that makes an inline collect both safe and necessary.
 */
static VELO_THREAD_LOCAL velo_scheduler_t *tl_driving_scheduler = NULL;

/* The thread RUNNING a scheduler's engine loop -- the lifetime sibling of
 * tl_driving_scheduler's per-slice fact. Thread-local, so reading it is never a
 * race. Set and cleared by velo_engine_run (velo_scheduler_set_runner). */
static VELO_THREAD_LOCAL velo_scheduler_t *tl_running_scheduler = NULL;

/* The running slice's start (velo_scheduler_slice_start_ns); 0 outside one. */
static VELO_THREAD_LOCAL uint64_t tl_slice_start_ns = 0;

uint64_t
velo_scheduler_slice_start_ns(void)
{
    return tl_slice_start_ns;
}

velo_scheduler_t *
velo_scheduler_set_runner(velo_scheduler_t *scheduler)
{
    velo_scheduler_t *prev = tl_running_scheduler;
    tl_running_scheduler = scheduler;
    return prev;
}

velo_scheduler_t *
velo_scheduler_self_owned(void)
{
    velo_scheduler_t *self = velo_scheduler_self();
    if (self == NULL) {
        return NULL;
    }
    if (tl_running_scheduler == self || tl_driving_scheduler == self) {
        return self;
    }
    /* Acquire pairs with velo_engine_run's release on loop exit: a false here
     * either predates every engine (driven is published at create, before a
     * runner thread can exist) or orders all of the runner's accesses before
     * ours. An engine-claimed scheduler is NOT this thread's to mutate. */
    if (!atomic_load_explicit(&self->driven, memory_order_acquire)) {
        return self;
    }
    return NULL;
}

velo_qsbr_domain_t *
velo_scheduler_qsbr_domain(void)
{
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self == NULL) {
        return NULL;
    }
    if (self->task_gc == NULL && !self->task_gc_failed) {
        self->task_gc = velo_qsbr_domain_create();
        /* One shot. Retrying on every retire would mean a malloc per free
         * exactly while malloc is failing; the caller's fallback is right. */
        self->task_gc_failed = (self->task_gc == NULL);
    }
    return self->task_gc;
}

velo_qsbr_domain_t *
velo_scheduler_gc_domain(void)
{
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self == NULL) {
        return NULL;
    }
    if (self->gc_domain == NULL && !self->gc_domain_failed) {
        self->gc_domain = velo_qsbr_domain_create();
        self->gc_domain_failed = (self->gc_domain == NULL);
    }
    return self->gc_domain;
}

void
velo_scheduler_gc_wake(void)
{
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self == NULL || self->gc_wake == NULL) {
        return;
    }
    velo_future_t *wake = self->gc_wake;
    self->gc_wake = NULL;
    (void)velo_promise_fulfill(wake, NULL, 0);
    velo_future_release(wake);
}

bool
velo_scheduler_gc_claim(velo_task_header_t *self)
{
    velo_scheduler_t *sched = velo_scheduler_self_owned();
    if (sched == NULL || self == NULL) {
        return false;
    }
    if (sched->gc_task == NULL) {
        sched->gc_task = self;
    }
    return sched->gc_task == self;
}

velo_task_status_t
velo_scheduler_gc_park(velo_task_header_t *self)
{
    velo_scheduler_t *sched = velo_scheduler_self_owned();
    if (sched == NULL || self == NULL || sched->gc_task != self) {
        if (self != NULL) {
            VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                                 "velo_scheduler_gc_park: not the GC task");
            self->sched_state = VELO_TASK_STATUS_FAILURE;
        }
        return VELO_TASK_STATUS_FAILURE;
    }
    if (sched->gc_wake == NULL) {
        sched->gc_wake = velo_future_create();
        if (sched->gc_wake == NULL) {
            VELO_RAISE_EXCEPTION(self, VELO_ERROR_OUT_OF_MEMORY,
                                 "velo_scheduler_gc_park: no wake future");
            self->sched_state = VELO_TASK_STATUS_FAILURE;
            return VELO_TASK_STATUS_FAILURE;
        }
    }
    return velo_future_await(self, sched->gc_wake);
}

void
velo_scheduler_gc_unclaim(velo_scheduler_t *scheduler, velo_task_header_t *self)
{
    if (scheduler == NULL || self == NULL || scheduler->gc_task != self) {
        return;
    }
    velo_future_release(scheduler->gc_wake);
    scheduler->gc_wake = NULL;
    scheduler->gc_task = NULL;
}

/*
 * True if @p task is parked in one of the three registries the TIMER heap can
 * overlap with.
 *
 * The overlap is exact and small: a task parks in AT MOST ONE of mailbox / io /
 * future, and a parked task is on no ready band -- so those four are mutually
 * exclusive. (Two exceptions, handled at the io and future walks in
 * velo_scheduler_collect_report: an fd-OR-message park, velo__io_wait_receive
 * for a `select` readable arm, is on the mailbox list AND in the io registry,
 * and a future-OR-message park, velo_future_await_receive for a `select` recv
 * arm, is on it AND in the future registry; each reports once, as MAILBOX.)
 * Only a `*_timeout` park puts a task in two places at once
 * (velo_task_receive_timeout, velo_io_wait_timeout, velo_future_await_timeout
 * each add a TIMER alongside), which is why this is asked only of timer entries
 * rather than of every push.
 *
 * Deliberately NOT a general dedup over what has been collected so far: that
 * needs a key, and the two available keys are both wrong. `task_id` is not
 * unique -- velo_task_header_init stamps index 0 and velo_task_create does not
 * register, so every unregistered task shares it and N of them would collapse
 * into one row. A pointer key would mean either scratch storage this function
 * has no way to allocate (no VLA on MSVC, no malloc here) or a task POINTER in
 * the record, which would undo the property that makes the whole snapshot safe.
 */
static bool
task_parked_elsewhere(const velo_scheduler_t *scheduler,
                      const velo_task_header_t *task)
{
    const velo_task_header_t *head = &scheduler->mbox_parked;
    for (const velo_task_header_t *p = head->next; p != head && p != NULL;
         p = p->next) {
        if (p == task) {
            return true;
        }
    }
    for (int i = 0; i < scheduler->io_waiter_count; i++) {
        if (scheduler->io_waiters[i].task == task) {
            return true;
        }
    }
    for (int i = 0; i < scheduler->future_waiter_count; i++) {
        if (scheduler->future_waiters[i].task == task) {
            return true;
        }
    }
    return false;
}

/*
 * Record one task into the report, keeping the FIRST source that claimed it.
 *
 * The dedup is not defensive tidiness: every `*_timeout` park registers a task
 * in TWO of the five sources at once (velo_task_receive_timeout -> the parked
 * list AND the timer heap; velo_io_wait_timeout and velo_future_await_timeout
 * likewise), so without this a ps row appears twice for exactly the tasks that
 * are hardest to reason about. Precedence is the enum's order, and the walk
 * below visits the sources in that order, so "first wins" needs no comparison.
 *
 * Linear in what has been collected so far. That is O(n^2) over a scheduler's
 * task count, and it is the right trade at this size: n is bounded by the
 * caller's capacity (a screen of ps rows), the alternative is a side table or
 * a header bit, and this runs only when someone asks for a report.
 */
static void
report_push(velo_task_report_t *out, size_t cap, size_t *count,
            size_t *truncated, const velo_task_header_t *task,
            velo_task_report_state_t state)
{
    if (*count >= cap) {
        (*truncated)++;
        return;
    }
    out[*count].task_id = task->task_id;
    out[*count].cpu_ns = task->cpu_ns;
    out[*count].mem_bytes = (uint64_t)velo_task_memory_bytes(task);
    out[*count].type = task->type;
    out[*count].priority = task->priority;
    out[*count].overruns = (uint8_t)task->overruns;
    out[*count].state = (uint8_t)state;
    (*count)++;
}

velo_scheduler_t *
velo_scheduler_by_id(uint32_t id)
{
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return NULL; /* covers VELO_SCHEDULER_ID_NONE, which is out of range */
    }
    return atomic_load_explicit(&g_velo_schedulers[id], memory_order_acquire);
}

size_t
velo_scheduler_collect_report(velo_scheduler_t *scheduler,
                              velo_task_report_t *out, size_t cap,
                              size_t *truncated)
{
    size_t count = 0;
    size_t dropped = 0;

    if (scheduler == NULL || (out == NULL && cap > 0)) {
        if (truncated != NULL) {
            *truncated = 0;
        }
        return 0;
    }

    /* OWN-THREAD ONLY, and this assert is the whole safety argument in one
     * line: every field read below belongs to a task this scheduler owns, and
     * only this thread can free one. Called from any other thread the reads
     * would be exactly the use-after-free this API exists to remove. */
    /* Two safe callers, one unsafe. Safe: this thread is DRIVING the
     * scheduler (a task asking about its own), or NO thread is dispatching it
     * (a test or single-threaded owner holding it privately). Unsafe: another
     * thread is mid-slice -- which is what merely having ATTACHED the
     * scheduler looks like after handing it to an engine thread, and is why
     * this cannot be written as velo_scheduler_self() == scheduler
     * (test_shell_kill has exactly that topology). */
    assert((tl_driving_scheduler == scheduler ||
            !atomic_load_explicit(&scheduler->dispatching,
                                  memory_order_relaxed)) &&
           "velo_scheduler_collect_report must run on the thread driving this "
           "scheduler, or on one holding it with no slice in flight");

    /* Ready bands under queue_lock: a work-stealer pops from another thread,
     * and types.h calls the count-with-link invariant load-bearing. */
    VELO_LOCK(&scheduler->queue_lock);
    for (int b = 0; b < VELO_CONFIG_PRIORITY_BANDS; b++) {
        const velo_task_header_t *head = &scheduler->ready_bands[b];
        for (const velo_task_header_t *t = head->next; t != head && t != NULL;
             t = t->next) {
            report_push(out, cap, &count, &dropped, t, VELO_TASK_REPORT_READY);
        }
    }
    VELO_UNLOCK(&scheduler->queue_lock);

    /* The remaining four are single-owner: only this thread mutates them, and
     * this thread is here. No lock, and none available to take. */
    {
        const velo_task_header_t *head = &scheduler->mbox_parked;
        for (const velo_task_header_t *t = head->next; t != head && t != NULL;
             t = t->next) {
            report_push(out, cap, &count, &dropped, t,
                        VELO_TASK_REPORT_MAILBOX);
        }
    }
    for (int i = 0; i < scheduler->io_waiter_count; i++) {
        if (velo_io_waiter_is_receive(&scheduler->io_waiters[i])) {
            /* An fd-OR-message park (velo__io_wait_receive) is
             * on the mailbox-parked list too, already reported above. */
            continue;
        }
        report_push(out, cap, &count, &dropped, scheduler->io_waiters[i].task,
                    VELO_TASK_REPORT_IO);
    }
    for (int i = 0; i < scheduler->future_waiter_count; i++) {
        if (scheduler->future_waiters[i].or_receive) {
            /* A future-OR-message park (velo_future_await_receive) is on
             * the mailbox-parked list too, already reported above. */
            continue;
        }
        report_push(out, cap, &count, &dropped,
                    scheduler->future_waiters[i].task, VELO_TASK_REPORT_FUTURE);
    }
    /* Timers LAST: a *_timeout task is here as well as in one of the sources
     * above, and the source above is the more informative answer. */
    for (int i = 0; i < scheduler->timer_count; i++) {
        const velo_task_header_t *t = scheduler->timers[i].task;
        if (task_parked_elsewhere(scheduler, t)) {
            continue; /* a *_timeout park: the other source is more informative
                       */
        }
        report_push(out, cap, &count, &dropped, t, VELO_TASK_REPORT_TIMER);
    }

    if (truncated != NULL) {
        *truncated = dropped;
    }
    return count;
}

/* Contract in scheduler.h: a report is an EVENT SOURCE, so the engine's idle
 * predicate carries a term for it. Acquire, to pair with the requester's
 * release publish. */
bool
velo_scheduler_has_report_request(const velo_scheduler_t *scheduler)
{
    return scheduler != NULL &&
           atomic_load_explicit(&scheduler->report_req, memory_order_acquire) !=
               NULL;
}

void
velo_scheduler_drain_report_request(velo_scheduler_t *scheduler)
{
    if (scheduler == NULL) {
        return;
    }
    /* Same claim-then-publish protocol as the slice boundary: exchange the slot
     * out so a withdrawing requester's CAS stays exact, then publish an EMPTY
     * answer. Empty-and-done, not silently dropped -- the requester is spinning
     * on `done` and would otherwise wait out its whole timeout and then CAS
     * against memory this scheduler may have stopped owning. */
    velo_scheduler_report_req_t *pending = atomic_exchange_explicit(
        &scheduler->report_req, NULL, memory_order_acquire);
    if (pending == NULL) {
        return;
    }
    atomic_store_explicit(&pending->count, 0, memory_order_relaxed);
    atomic_store_explicit(&pending->truncated, 0, memory_order_relaxed);
    atomic_store_explicit(&pending->done, true, memory_order_release);
}

/*
 * Answer a pending report request, if there is one. Runs at the slice boundary,
 * on the scheduler's own thread -- no task run_fn is on the stack there, so the
 * set of tasks it sees is coherent by construction rather than by luck.
 *
 * Zero cost when unused: one atomic exchange that finds NULL.
 */
static void
scheduler_service_report(velo_scheduler_t *scheduler)
{
    /* CLAIM the request, do not merely read it. The exchange is what makes the
     * requester's timeout withdraw EXACT: if its CAS succeeds we will never see
     * the request; if it fails we own it and `done` is imminent.
     *
     * Reading without claiming (relaxed load, fill, then clear) was a
     * use-after-free: the slot still equalled `req` for the whole collect -- a
     * locked band walk plus the overlap checks -- so a withdrawing requester's
     * CAS succeeded mid-collect, its stack frame died, and this function then
     * wrote count/truncated/done into it. The trailing clear could also WIPE a
     * successor's request, stranding that requester until its own timeout. */
    velo_scheduler_report_req_t *req = atomic_exchange_explicit(
        &scheduler->report_req, NULL, memory_order_acquire);
    if (req == NULL) {
        return;
    }

    size_t truncated = 0;
    size_t n = velo_scheduler_collect_report(scheduler, req->records,
                                             req->capacity, &truncated);
    atomic_store_explicit(&req->count, n, memory_order_relaxed);
    atomic_store_explicit(&req->truncated, truncated, memory_order_relaxed);

    /* `done` is the LAST write to the request, and a release store because the
     * requester reads count/truncated after observing it. No slot clear: the
     * exchange at the top already took it. */
    atomic_store_explicit(&req->done, true, memory_order_release);
}

bool
velo_scheduler_request_report(uint32_t sched_id,
                              velo_scheduler_report_req_t *req,
                              uint32_t timeout_ms)
{
    if (req == NULL || (req->records == NULL && req->capacity > 0)) {
        return false;
    }
    velo_scheduler_t *target = velo_scheduler_by_id(sched_id);
    if (target == NULL) {
        return false;
    }

    atomic_store_explicit(&req->count, 0, memory_order_relaxed);
    atomic_store_explicit(&req->truncated, 0, memory_order_relaxed);
    atomic_store_explicit(&req->done, false, memory_order_relaxed);

    /* OWN SCHEDULER: collect inline. This is not an optimisation -- it is the
     * only correct answer. A task asking about the scheduler it is running on
     * would otherwise wait for a slice boundary that cannot arrive until the
     * task returns, which is a deadlock, and cmd_ps runs inside a task. */
    if (tl_driving_scheduler == target) {
        size_t truncated = 0;
        size_t n = velo_scheduler_collect_report(target, req->records,
                                                 req->capacity, &truncated);
        atomic_store_explicit(&req->count, n, memory_order_relaxed);
        atomic_store_explicit(&req->truncated, truncated, memory_order_relaxed);
        atomic_store_explicit(&req->done, true, memory_order_release);
        return true;
    }

    /* NOBODY DRIVES IT: fail fast instead of burning the whole timeout. A
     * scheduler whose engine has returned stays registered — before gitea
     * #449 that was every idle ordinary cluster core, and `ps` paid
     * (N-1) * timeout_ms for a false "no answer" alarm. (An idle ordinary
     * core now parks passive in its termination group and stays DRIVEN; the
     * notify below wakes it to answer.) */
    if (!atomic_load_explicit(&target->driven, memory_order_acquire)) {
        return false;
    }

    /* One slot: claim it by CAS so a concurrent requester is told BUSY rather
     * than having its answer silently overwritten. */
    velo_scheduler_report_req_t *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&target->report_req, &expected,
                                                 req, memory_order_release,
                                                 memory_order_relaxed)) {
        return false;
    }

    /* Wake ONLY the target. velo_scheduler_wake_all sweeps
     * VELO_CONFIG_MAX_SCHEDULERS twice plus a global broadcast, and cmd_ps asks
     * once PER scheduler -- O(N * 4096) slot loads per `ps`. It also carries a
     * per-CALL-SITE precondition (at most one sync-pair group live, Debug
     * asserted) that a shell asking about an arbitrary cluster cannot argue.
     * Targeting the one scheduler removes both the cost and the question.
     * Lost-wakeup safe: the claim CAS above is a release store and the engine
     * re-checks velo_scheduler_has_report_request under global_sync_mutex,
     * which this also takes. */
    if (target->global_sync_mutex != NULL && target->global_work_cond != NULL) {
        velo_mutex_lock(target->global_sync_mutex);
        velo_cond_broadcast(target->global_work_cond);
        velo_mutex_unlock(target->global_sync_mutex);
    }
    velo_scheduler_io_wakeup_signal(target);
    /* A termination-group member stays DRIVEN while parked passive (gitea
     * #449), so it must be woken to answer; after the claim CAS above. */
    velo_termination_notify(target);

    const uint64_t deadline =
        velo_clock_host_ns() + (uint64_t)timeout_ms * 1000000ull;
    while (!atomic_load_explicit(&req->done, memory_order_acquire)) {
        if (velo_clock_host_ns() >= deadline) {
            /* GIVE UP HONESTLY. Withdraw the request if it is still ours: the
             * scheduler may be about to service it, and it would then write
             * into a request whose owner has moved on. If the CAS fails the
             * scheduler has already claimed it, so wait out that one service
             * -- it cannot block, and abandoning here is the write-to-dead-
             * frame bug in the other direction. */
            velo_scheduler_report_req_t *mine = req;
            if (atomic_compare_exchange_strong_explicit(
                    &target->report_req, &mine, NULL, memory_order_acq_rel,
                    memory_order_relaxed)) {
                return false;
            }
            while (!atomic_load_explicit(&req->done, memory_order_acquire)) {
                velo_thread_yield();
            }
            return true;
        }
        velo_thread_yield();
    }
    return true;
}

/* THE DEFERRED-BAND GATE. A single
 * process-wide atomic: the gate models an EXTERNAL condition (electricity
 * price), which is global by nature — a per-scheduler gate would let one
 * core run work the condition forbids. Default open. */
static atomic_bool g_deferred_enabled = true;

bool
velo_priority_deferred_enabled(void)
{
    return atomic_load_explicit(&g_deferred_enabled, memory_order_acquire);
}

bool
velo_priority_band_runnable(velo_task_priority_t band)
{
    return band != VELO_PRIORITY_DEFERRED || velo_priority_deferred_enabled();
}

void
velo_priority_set_deferred_enabled(bool enabled)
{
    atomic_store_explicit(&g_deferred_enabled, enabled, memory_order_release);
    if (!enabled) {
        return;
    }
    /* Reopening releases work that every idle predicate has been reporting
     * ABSENT — a deep-sleeping multicore engine will not poll for it, so
     * wake everyone exactly as a shutdown request does. */
    velo_scheduler_wake_all();
}

void
velo_scheduler_wake_all(void)
{
    /* The one spelling of "wake every parked engine, BOTH park kinds"
     * (readers: velo_engine_request_global_shutdown, the DEFERRED reopen
     * above). Cond half first, via an ANCHOR: the PRECONDITION is that at
     * most one pair GROUP is live when this runs — every scheduler that
     * currently holds a sync pair shares the anchor's mutex/cond. That is
     * a per-call-site property, not a registry-wide one: disjoint pairs
     * DO coexist in the tree (each lang boot mints its own; a teardown
     * test registers two at once), but no path calls this while two
     * groups are live — and the Debug assert below checks it at the only
     * moment it matters, so a second live group fails loudly instead of
     * silently receiving nothing. The anchor is the FIRST REGISTERED
     * SCHEDULER WITH A PAIR, not g_velo_schedulers[0]: in a run_cluster boot
     * the ordinary schedulers deliberately have no pair (they park in their
     * termination group instead; a pair would make the
     * drain-join wait forever),
     * so anchoring at index 0 would broadcast into nothing and leave
     * every dedicated engine parked through shutdown. If a future design
     * needs two live groups, this must broadcast on each. */
    velo_scheduler_t *anchor = NULL;
    for (uint32_t i = 0; i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        velo_scheduler_t *sch = g_velo_schedulers[i]; /* one load (Q1b) */
        if (sch == NULL || sch->global_sync_mutex == NULL ||
            sch->global_work_cond == NULL) {
            continue;
        }
        if (anchor == NULL) {
            anchor = sch;
            velo_mutex_lock(anchor->global_sync_mutex);
            velo_cond_broadcast(anchor->global_work_cond);
            velo_mutex_unlock(anchor->global_sync_mutex);
#ifdef NDEBUG
            break; /* release: first group broadcast, done */
#endif
        }
        /* Debug: the walk continues so the one-group precondition is
         * CHECKED, not aspirational. */
        assert(sch->global_sync_mutex == anchor->global_sync_mutex);
    }
    /* A core parked in its blocking IO poll does not wait on the cond, and
     * each has its own wakeup pipe — the SAME pairing
     * velo_scheduler_queue_task carries (review: a core with a pending fd
     * waiter plus gated DEFERRED work would otherwise stall the released
     * work indefinitely, squarely the advertised bulk-work-plus-IO use). */
    for (uint32_t i = 0; i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        velo_scheduler_t *sch = g_velo_schedulers[i]; /* one load (Q1b) */
        if (sch != NULL) {
            velo_scheduler_io_wakeup_signal(sch);
            /* ...and the THIRD park kind: a termination-group member parked
             * passive on its private wake. No-op for others. */
            velo_termination_notify(sch);
        }
    }
}

void
velo_scheduler_wake(velo_scheduler_t *target)
{
    if (target == NULL) {
        return;
    }
    /* The cond half: heard only by a PAIRED engine parked in its cond_wait
     * (a termination-group member has no pair; its wake is
     * velo_termination_notify). Under the mutex, so a waiter that has taken it
     * and re-checked its predicates cannot be slipped past. */
    if (target->global_sync_mutex != NULL && target->global_work_cond != NULL) {
        velo_mutex_lock(target->global_sync_mutex);
        velo_cond_broadcast(target->global_work_cond);
        velo_mutex_unlock(target->global_sync_mutex);
    }
    /* The pipe half: a core parked on fd readiness does not wait on the cond,
     * and the poll set includes its wakeup pipe. */
    velo_scheduler_io_wakeup_signal(target);
    /* The termination-group half: a PAIRLESS member has neither
     * park above — it parks passive on its private wake. Count the event and
     * wake it if parked. The caller published BEFORE calling (the notify
     * contract), and this is one pointer test for a non-member. */
    velo_termination_notify(target);
}

/* A sync-call child of a DEFERRED caller was queued in BACKGROUND so that
 * its first dispatch passes the DEFERRED gate, as the VM's callee runs in its
 * caller's slice (types.h velo_credit_record_t::gate_pass). At that dispatch
 * it takes its caller's band back, before its first statement, so its yields,
 * wakes and the caller's re-band at its end all read DEFERRED. */
static void
scheduler_take_gate_pass(velo_scheduler_t *scheduler, velo_task_header_t *task)
{
    uint64_t idx = VELO_TASK_INDEX(task->task_id);
    if (idx == 0 || idx >= VELO_CONFIG_MAX_TASKS) {
        return;
    }
    velo_credit_record_t *record =
        atomic_load_explicit(&g_velo_task_credit[idx], memory_order_acquire);
    if (record == NULL || record->gate_pass == 0) {
        return;
    }
    record->gate_pass = 0;
    scheduler->gate_passes--;
    velo_task_set_priority(task, VELO_PRIORITY_DEFERRED);
}

velo_task_header_t *
velo_scheduler_pop_next(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return NULL;
    }
    /* Strict priority: take the front (oldest) task of the highest non-empty
     * band. Bands are scanned low index (highest priority) to high.
     *
     * Hold queue_lock for the pop: a work-stealer (velo_scheduler_steal) pops
     * the BACK of a band under the same lock, and with priority bands the front
     * and back of a single-node band are the same node — popping front and back
     * concurrently would corrupt the list and hand the same task to two cores.
     * Locking the front pop too makes the two mutually exclusive (and keeps
     * ready_count exact for the stealer's "leave one task" gate). */
    velo_task_header_t *task = NULL;
    int popped_band = 0;
    VELO_LOCK(&scheduler->queue_lock);
    for (int band = 0; band < VELO_CONFIG_PRIORITY_BANDS; band++) {
        if (!velo_priority_band_runnable(VELO_PRIORITY_FROM_INDEX(band))) {
            continue; /* the DEFERRED gate — reader 1 of 3, scheduler.h */
        }
        task = velo_task_list_pop_front(&scheduler->ready_bands[band]);
        if (task) {
            popped_band = band;
            break;
        }
    }
    if (task) {
        atomic_fetch_sub_explicit(&scheduler->ready_count, 1,
                                  memory_order_relaxed);
        atomic_fetch_sub_explicit(&scheduler->ready_band_count[popped_band], 1,
                                  memory_order_relaxed);
    }
    VELO_UNLOCK(&scheduler->queue_lock);
    return task;
}

/**
 * @brief Coroutine entry point called by the master engine.
 *
 * Executes a fixed quantum slice of tasks, then cleanly yields control back
 * to the engine if more tasks are pending in the underlying ready queue [1].
 *
 * TERMINATION: This scheduler task is itself a task and will respond to the
 * VELO_TASK_STATUS_TERMINATING state by returning SUCCESS immediately,
 * allowing the engine to cleanly shut down. Any pending tasks in the queue
 * are drained via velo_scheduler_destroy() after the scheduler yields.
 */
static velo_task_status_t
velo_scheduler_coroutine_callback(velo_task_header_t *self)
{
    velo_scheduler_t *scheduler =
        VELO_CONTAINER_OF(self, velo_scheduler_t, header);
    /* Mark this thread the DRIVER for the slice. Set here, not in the
     * as_coroutine_run wrapper: header.run_fn IS this callback, so
     * velo_scheduler_run -> velo_task_drive reaches it without the wrapper.
     * Marking only in the wrapper left that public driver unmarked, which made
     * a task asking about its OWN scheduler take the transport path and block
     * for the whole timeout -- the exact deadlock the inline path exists to
     * prevent -- and reduced the collector's assert to its vacuous disjunct.
     * Both saved and restored: nesting is not expected, but a flat clear on the
     * way out would be a lie if it ever happened. */
    velo_scheduler_t *prev_driver = tl_driving_scheduler;
    bool prev_dispatching =
        atomic_load_explicit(&scheduler->dispatching, memory_order_relaxed);
    tl_driving_scheduler = scheduler;
    atomic_store_explicit(&scheduler->dispatching, true, memory_order_relaxed);
    velo_task_status_t slice_status = velo_scheduler_slice(scheduler, self);

    atomic_store_explicit(&scheduler->dispatching, prev_dispatching,
                          memory_order_relaxed);
    tl_driving_scheduler = prev_driver;
    return slice_status;
}

/* The slice body. Split out so the driver markers above have exactly ONE
 * restore point: this body has several returns, and a marker restored on some
 * of them is worse than one restored on none. */
static velo_task_status_t
velo_scheduler_slice(velo_scheduler_t *scheduler, velo_task_header_t *self)
{
    /* Slice boundary: no task run_fn is on this thread's stack, so the thread
     * holds no data-structure pointers. Report quiescent so QSBR reclamation on
     * any thread can advance past garbage retired before this point. */
    velo_qsbr_quiescent((unsigned)self->task_id);

    /* Same boundary: reclaim retired task headers -- but on a CADENCE, not
     * every slice. Cheap when idle either way (an empty limbo returns 0 without
     * touching the epoch), and the cadence is what keeps it cheap when BUSY:
     * see the measurements on task_gc_slices in types.h. Whichever comes first,
     * a fixed number of slices or a limbo deep enough to be worth a sweep. */
    if (scheduler->task_gc != NULL) {
        scheduler->task_gc_slices++;
        if (scheduler->task_gc_slices >= VELO_TASK_GC_SLICE_CADENCE ||
            velo_qsbr_pending(scheduler->task_gc) >=
                VELO_TASK_GC_PENDING_HIGH) {
            scheduler->task_gc_slices = 0;
            (void)velo_qsbr_reclaim_quiescent(scheduler->task_gc,
                                              (unsigned)self->task_id,
                                              VELO_TASK_GC_RECLAIM_MAX);
        }
    }

    /* Same boundary: nothing holds a scratch-arena pointer, so rewind it to
     * empty for the upcoming slice (keeps chunks; no malloc/free). */
    velo_arena_reset(&scheduler->scratch);

    /* Same boundary, same reason: no task run_fn is on this thread's stack, so
     * a report taken here sees a coherent set of tasks. Before the
     * has_tasks early-out below -- an IDLE scheduler must still answer, and it
     * is the one most likely to be asked about. */
    scheduler_service_report(scheduler);

    /* Respond to graceful termination signal */
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }

    if (!velo_scheduler_has_tasks(scheduler)) {
        return VELO_TASK_STATUS_SUCCESS;
    }

    uint32_t executed_this_slice = 0;

    /* Process tasks until queue empties or we hit our allocated quantum limit
     */
    while (velo_scheduler_has_tasks(scheduler) &&
           executed_this_slice < scheduler->quantum_ticks) {
        velo_task_header_t *task = velo_scheduler_pop_next(scheduler);
        if (!task) {
            continue;
        }

        /* Execute the abstract task callback, charging the slice's wall time to
         * the task (per-task CPU accounting, #16). Accumulate before the switch
         * below, which may destroy the task on SUCCESS/FAILURE. */
        /* Cache the task's provisioned storage in the thread-local for the
         * duration of its run_fn so its arena/stacks are reached cheaply (see
         * docs/task-storage-spec.md). Save/restore rather than clear: a run_fn
         * may nest (e.g. an info-probe), and the outer task's pointer must
         * survive. On a task's first run task->storage is NULL here; its ENTRY
         * dispatch provisions it and refreshes the thread-local. */
        velo_task_storage_block_t *prev_storage = tl_velo_task_storage;
        tl_velo_task_storage = task->storage;
        /* Point the active exception frame at the task's retained frame (NULL ⇒
         * the per-thread fallback) for the duration of its run. Save/restore
         * for per-task isolation; velo_task_storage_ensure refreshes it after a
         * first-run provision. Restored AFTER the status switch below so the
         * FAILURE logging still observes this task's frame. */
        velo_task_error_t *prev_exc = tl_velo_exception_frame;
        tl_velo_exception_frame =
            task->storage != NULL ? task->storage->exception : NULL;
        uint64_t enqueue_ns =
            velo_schedstats_enabled()
                ? velo_schedstats_take_enqueue(VELO_TASK_INDEX(task->task_id))
                : 0;
        uint64_t slice_start_ns = velo_clock_host_ns();
        scheduler->dispatch_count++; /* owner-thread, see types.h */
        if (scheduler->gate_passes != 0) {
            scheduler_take_gate_pass(scheduler, task);
        }
        velo_task_header_t *prev_running = velo_task_running_swap(task);
        uint64_t prev_slice_start_ns = tl_slice_start_ns;
        tl_slice_start_ns = slice_start_ns;
        velo_task_status_t status = task->run_fn(task);
        tl_slice_start_ns = prev_slice_start_ns;
        (void)velo_task_running_swap(prev_running);
        uint64_t slice_ns = velo_clock_host_ns() - slice_start_ns;
        tl_velo_task_storage = prev_storage;
        task->cpu_ns += slice_ns;

        /* Cooperative watchdog: a slice that ran longer than the budget hogged
         * its core (we cannot preempt it, but we surface it). Flag the task
         * with a saturating overrun count and log a warning. */
        bool overran =
            VELO_CONFIG_SLICE_BUDGET_NS != 0 &&
            slice_ns > VELO_CONFIG_SLICE_BUDGET_NS &&
            /* R4: not on a DEDICATED scheduler — its whole purpose is to
             * block inside a declared long-running extern, so the budget
             * does not apply and both the warning and the count would
             * cry wolf. The identity is the RUNNING scheduler's own id
             * (as the QSBR report above uses), not the thread-local —
             * the TL is only equal by convention and tests rebind it
             * freely (review). Checked only on an overrun (>= the 50 ms
             * budget just elapsed), so the pool mutex is off the hot
             * path. */
            !velo_extern_pool_id_dedicated((uint32_t)scheduler->header.task_id);
        if (velo_schedstats_enabled()) {
            /* Reuses the two clock reads above; the overrun predicate is the
             * watchdog's own (dedicated schedulers excused). */
            velo_schedstats_note_slice((uint32_t)scheduler->header.task_id,
                                       enqueue_ns, slice_start_ns, slice_ns,
                                       overran);
        }
        if (overran) {
            /* Saturate at the field's ceiling, READ FROM ONE SPELLING. This
             * comparison held a literal 63 while the field narrowed to 3 bits
             * (Q1b slice 2), so the 8th overrun wrapped to 0 and the whole
             * suite stayed green — hence the named constant. */
            if (task->overruns < VELO_TASK_OVERRUNS_MAX) {
                task->overruns++;
            }
            /* Warn only when the slice held the core while another task sat
             * ready on this scheduler (work that became due DURING the slice,
             * a timer or fd or inbound message, is not seen here). Throttled
             * to powers of two (1, 2, 4, ...) so a task that overruns every
             * slice cannot flood the log; the saturating counter (and
             * ps/proc) still records every overrun. */
            if ((task->overruns & (task->overruns - 1)) == 0 &&
                velo_scheduler_has_tasks(scheduler)) {
                VELO_WARNING("watchdog: task %llu (type %u) overran slice: "
                             "%llu ms > %llu ms budget (overruns=%u)",
                             (unsigned long long)VELO_TASK_INDEX(task->task_id),
                             (unsigned)task->type,
                             (unsigned long long)(slice_ns / 1000000ull),
                             (unsigned long long)(VELO_CONFIG_SLICE_BUDGET_NS /
                                                  1000000ull),
                             (unsigned)task->overruns);
            }
        }
        executed_this_slice++;

        switch (status) {
        case VELO_TASK_STATUS_INIT:
        case VELO_TASK_STATUS_READY:
            /*
             * CRITICAL STATE VIOLATION: A task function pointer returned a
             * passive state variable. We catch this illegal transition, convert
             * it to an explicit engine exception, and drop it from the ready
             * queues permanently to protect the runtime.
             */
            VELO_RAISE_EXCEPTION(task, 500, "Illegal State Transition");
            velo_print_exception(task);
            task->sched_state = VELO_TASK_STATUS_FAILURE;
            velo_task_notify_owner(task, false);
            velo_task_destroy(task);
            break;
        case VELO_TASK_STATUS_YIELD:
            /* Volunteer to yield: put it back at the tail */
            velo_scheduler_queue_task(scheduler, task);
            velo_task_release(task); /* Balance the pop reference drop */
            break;
        case VELO_TASK_STATUS_BLOCKED:
        case VELO_TASK_STATUS_BLOCKED_RECEIVE:
            /* Task suspended itself.  We only drop the pop reference here; the
             * mailbox is kept alive so in-flight messages can land.
             *
             * BLOCKED: the runtime does NOT re-queue it from here — a park
             * PRIMITIVE (io/timer/future) enrolled this task in a
             * per-scheduler registry that holds a reference and will
             * re-queue it. Hand-arranging a wake is not a supported caller
             * shape (the bare-park macro was removed); the assert below is
             * the fence.
             *
             * BLOCKED_RECEIVE: the pipeline re-queues it automatically when a
             * message arrives (see velo_task_wake_on_message); no action needed
             * here beyond dropping the pop reference. */
            /* THE PARK MUST NOT BE THE LAST REFERENCE. Dropping the pop
             * reference below frees the task if nothing else holds it — and the
             * task is PARKED, so the free happens while the runtime still names
             * it: its registry slot, its mailbox, a back-link from a child.
             * What lands there next is a use-after-free, and the reads it
             * produces look like plausible task state, which is why this class
             * has been diagnosed wrong three times in this codebase (the
             * nested-nursery epic, #60, spent two hypotheses on "the wake path"
             * before a refcount probe named it in one run).
             *
             * So assert the invariant HERE, at the one line that can violate
             * it, rather than trusting each parking site to have arranged a
             * keeper.
             *
             * The rule is UNIFORM, and seeing it whole is why the assert covers
             * both arms of this case: every park either registers the task
             * somewhere that holds a reference, or must have arranged a pin.
             * The plain-BLOCKED parks all register — velo_io_wait,
             * velo_task_sleep_ms and velo_future_await each velo_ref_inc as
             * they enrol the task in a per-scheduler registry — so they satisfy
             * this for free. The MAILBOX park is the one that registers with
             * NOBODY, which is exactly what makes it the dangerous one, and its
             * two sanctioned keepers are:
             *   - velo_nursery_init's JOIN PIN, for an owner parking its join;
             *   - VELO_TASK_UNWIND_BEGIN's unwinding reference, for a cleanup
             *     that suspends.
             * A task whose only reference is the ready queue's — every
             * nursery-spawned child — needs one of them before it may park.
             *
             * Debug-only, and deliberately not a runtime check: in release the
             * drop stands as before, because a false positive that killed a
             * production task would be worse than the leak-vs-UAF trade this
             * assert exists to expose during development. */
            assert(velo_ref_count(&task->refc) >= 2 &&
                   "a parked task must be held by something other than the "
                   "ready queue (a registry enrolment, the JOIN PIN, or "
                   "VELO_TASK_UNWIND_BEGIN)");
            /* MEASUREMENT PROTOTYPE: chain a MAILBOX-parked task so its owner
             * can enumerate it. Only this arm — a plain BLOCKED task is already
             * in a per-scheduler registry. next/prev are free here (off every
             * ready band), so this costs no header bytes. */
            if (status == VELO_TASK_STATUS_BLOCKED_RECEIVE) {
                velo_task_list_add_tail(&scheduler->mbox_parked, task);
            }
            /* NOTE the link now PRECEDES a release that can free the task. If
             * this release is the last reference — a contract violation the
             * velo_ref_count >= 2 assert above catches in Debug only — the task
             * is freed while still chained into its scheduler, and
             * velo_scheduler_destroy's clear loop splices through freed memory.
             * Before the parked list the same violation only dangled the
             * registry slot and the mailbox; it is a UAF now. */
            velo_task_release(task);
            VELO_DEBUG("[Scheduler Core] Suspended task %p (Type %u)\n",
                       (void *)task, task->type);
            break;
        case VELO_TASK_STATUS_SUCCESS:
            /* Notify an owner (e.g. a nursery) before tear-down — this also
             * unregisters the task, closing the window a dangling registry slot
             * would otherwise leave. No-op if the task already reported itself.
             */
            velo_task_notify_owner(task, true);
            velo_task_destroy(task);
            break;
        case VELO_TASK_STATUS_FAILURE:
            /* A LANGUAGE FAULT (a runtime task-kill the program's own source
             * caused: divide by zero, an index out of range, a numerical
             * guard) is reported by the language layer on the program's
             * stderr -- at the join (`a spawned task failed`) or the await --
             * so the engine's line is a second, position-less report of the
             * same event (a fault CONTAINED by an isolate=True scope is
             * reported by the nursery's credit as a WARNING instead). It
             * stays visible at --verbose. Every other failure -- an
             * out-of-memory, a task written in C that raised, an unsupported
             * construct -- is a real crash and stays CRITICAL. */
            if (task_error_is_language_fault(
                    velo_task_exception(task)->error_code)) {
                VELO_DEBUG("Exception caught in task type %u! Error %d: %s\n",
                           task->type, velo_task_exception(task)->error_code,
                           velo_task_get_error_msg(task));
            } else {
                VELO_CRITICAL(
                    "Exception caught in task type %u! Error %d: %s\n",
                    task->type, velo_task_exception(task)->error_code,
                    velo_task_get_error_msg(task));
            }
            velo_task_notify_owner(task, false);
            velo_task_destroy(task);
            break;
        default:
            /* Unknown status: treat as task failure to prevent DoS.
             * A malicious or buggy task should not crash the scheduler. */
            VELO_ERROR("Task type %u returned invalid status code %d",
                       task->type, status);
            velo_task_notify_owner(task, false);
            velo_task_destroy(task);
            break;
        }
        /* Restore the active exception frame now that this task's terminal
         * logging is done (its retained frame may have been freed by
         * velo_task_destroy above). */
        tl_velo_exception_frame = prev_exc;

        /* BACKPRESSURE WAKE. A mailbox only ever drains inside its owner's
         * run_fn, so the end of a slice is the earliest — and the only —
         * moment a slot can have freed. AFTER the status switch, deliberately:
         * that switch is also where a finishing task unregisters and is
         * destroyed, and a producer parked on a target that just died must be
         * woken to see the refusal rather than left waiting on a mailbox that
         * does not exist.
         *
         * Cost to a run with no congested consumer: one predicate call whose
         * whole body is a count test, per slice — and the registry is never
         * allocated at all, because only a park allocates it. */
        if (velo_scheduler_has_send_waiters(scheduler)) {
            velo_scheduler_send_notify(scheduler);
        }
    }

    /* If tasks are left in the queue, yield back to the main runner loop */
    return velo_scheduler_has_tasks(scheduler) ? VELO_TASK_STATUS_YIELD
                                               : VELO_TASK_STATUS_SUCCESS;
}

/* Wrapper wrapper for external files/engines to directly trigger the callback
 */
velo_task_status_t
velo_scheduler_as_coroutine_run(velo_task_header_t *self)
{
    return velo_scheduler_coroutine_callback(self);
}

void
velo_scheduler_run(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }

    /* Traditional blocking fallback: the scheduler coroutine is itself a
     * drivable task (header.run_fn is the coroutine callback), so the core
     * driver runs it to completion. */
    (void)velo_task_drive(&scheduler->header, 0);
}

void
velo_scheduler_parked_counts(const velo_scheduler_t *scheduler,
                             uint32_t *out_mailbox, uint32_t *out_future)
{
    uint32_t mbox = 0;
    uint32_t fut = 0;
    if (scheduler != NULL) {
        mbox = (uint32_t)velo_task_list_count(&scheduler->mbox_parked);
        /* A future-OR-message park is counted once, as a mailbox park. */
        fut = scheduler->future_waiter_count > 0
                  ? (uint32_t)(scheduler->future_waiter_count -
                               scheduler->future_receive_waiters)
                  : 0u;
        /* The GC task parked on its wake is no stuck task: it waits by
         * design, and a run that ends with it parked is no deadlock. Asked
         * of the registry itself, so a cancelled park is not subtracted. */
        for (int i = 0;
             scheduler->gc_wake != NULL && i < scheduler->future_waiter_count;
             i++) {
            if (scheduler->future_waiters[i].future == scheduler->gc_wake) {
                fut--;
                break;
            }
        }
    }
    *out_mailbox = mbox;
    *out_future = fut;
}

bool
velo_scheduler_has_tasks(const velo_scheduler_t *scheduler)
{
    if (scheduler == NULL) {
        return false;
    }
    for (int band = 0; band < VELO_CONFIG_PRIORITY_BANDS; band++) {
        if (!velo_priority_band_runnable(VELO_PRIORITY_FROM_INDEX(band))) {
            continue; /* gated work is ABSENT to idle/exit decisions —
                         reader 2 of 3, scheduler.h */
        }
        /* The COUNT, not the list: walking `ready_bands[]` here read links an
         * enqueuer mutates under queue_lock, with no lock held (Q1b slice 2,
         * TSan-reported). A relaxed load answers the same question without
         * taking the lock in the engine's backoff loop, where an acquire
         * would contend with the enqueuers on the handoff path itself. */
        if (atomic_load_explicit(&scheduler->ready_band_count[band],
                                 memory_order_relaxed) > 0) {
            return true;
        }
    }
    return false;
}

/* Append @p task (with a reference) to the growable @p v; false on OOM. */
static bool
terminate_push(velo_task_header_t ***v, size_t *n, size_t *cap,
               velo_task_header_t *task)
{
    if (*n == *cap) {
        size_t ncap = *cap > 0 ? *cap * 2 : 16;
        velo_task_header_t **nv =
            (velo_task_header_t **)realloc((void *)*v, ncap * sizeof(*nv));
        if (nv == NULL) {
            return false;
        }
        *v = nv;
        *cap = ncap;
    }
    velo_ref_inc(&task->refc);
    (*v)[(*n)++] = task;
    return true;
}

/* The queued half of velo_scheduler_terminate_tasks, under queue_lock:
 * mark each queued task TERMINATING and collect (with a reference) the
 * sync-call children into @p v, which holds @p cap. False when @p v filled
 * before the bands were walked (the caller grows it and calls again). */
static bool
mark_queued_locked(velo_scheduler_t *scheduler, velo_task_header_t **v,
                   size_t cap, size_t *n, uint32_t *signalled)
{
    bool fits = true;
    VELO_LOCK(&scheduler->queue_lock);
    for (int b = 0; b < VELO_CONFIG_PRIORITY_BANDS && fits; b++) {
        velo_task_header_t *head = &scheduler->ready_bands[b];
        for (velo_task_header_t *t = head->next; t != head && t != NULL;
             t = t->next) {
            if (*n == cap) {
                fits = false;
                break;
            }
            uint32_t before = t->sched_state;
            if (velo_task_terminate_mark_queued(t)) {
                velo_ref_inc(&t->refc);
                v[(*n)++] = t;
            }
            if (t->sched_state != before) {
                (*signalled)++;
            }
        }
    }
    VELO_UNLOCK(&scheduler->queue_lock);
    return fits;
}

uint32_t
velo_scheduler_terminate_tasks(velo_scheduler_t *scheduler)
{
    if (scheduler == NULL) {
        return 0;
    }
    /* It cancels registrations and writes task state: only the thread that
     * OWNS the scheduler may, not merely one between its slices. */
    assert(velo_scheduler_self_owned() == scheduler &&
           "velo_scheduler_terminate_tasks must run on the scheduler's "
           "runner thread");

    velo_task_header_t **v = NULL;
    size_t n = 0;
    size_t cap = 0;
    bool ok = true;
    uint32_t signalled = 0;

    /* QUEUED tasks are marked under queue_lock: a thief reads sched_state
     * there before it re-homes a task, so the write must not race it. Only a
     * sync-call child needs more (a move to the band head, which takes the
     * lock itself), so only those are collected, the array grown outside the
     * spinlock: reserve the counted size, retry if a remote enqueue outgrew
     * it (an already-marked task is skipped by the retry). */
    size_t need = 0;
    for (int b = 0; b < VELO_CONFIG_PRIORITY_BANDS; b++) {
        need += atomic_load_explicit(&scheduler->ready_band_count[b],
                                     memory_order_relaxed);
    }
    for (;;) {
        if (need > cap) {
            velo_task_header_t **nv =
                (velo_task_header_t **)realloc((void *)v, need * sizeof(*nv));
            if (nv == NULL) {
                ok = false;
                break;
            }
            v = nv;
            cap = need;
        }
        bool fits = mark_queued_locked(scheduler, v, cap, &n, &signalled);
        if (fits) {
            break;
        }
        need = cap * 2 + 16;
    }
    for (size_t i = 0; i < n; i++) {
        velo_task_terminate_front(v[i]);
        velo_task_release(v[i]);
    }
    n = 0;

    /* PARKED tasks: collect first, then signal — a TERMINATE cancels the
     * task's registrations, mutating the very arrays being walked. Each
     * collected task carries a reference so a cancel dropping its park
     * reference cannot free it under the walk. A task in two sources (every
     * *_timeout park) is collected twice; the signal is idempotent. */
    {
        velo_task_header_t *head = &scheduler->mbox_parked;
        for (velo_task_header_t *t = head->next; ok && t != head && t != NULL;
             t = t->next) {
            ok = terminate_push(&v, &n, &cap, t);
        }
    }
    for (int i = 0; ok && i < scheduler->io_waiter_count; i++) {
        ok = terminate_push(&v, &n, &cap, scheduler->io_waiters[i].task);
    }
    for (int i = 0; ok && i < scheduler->future_waiter_count; i++) {
        ok = terminate_push(&v, &n, &cap, scheduler->future_waiters[i].task);
    }
    for (int i = 0; ok && i < scheduler->timer_count; i++) {
        ok = terminate_push(&v, &n, &cap, scheduler->timers[i].task);
    }
    if (!ok) {
        VELO_WARNING("scheduler %u: out of memory collecting tasks to "
                     "terminate; the rest are released at teardown",
                     (unsigned)scheduler->header.task_id);
    }

    for (size_t i = 0; i < n; i++) {
        velo_task_terminate_local(v[i]);
    }
    for (size_t i = 0; i < n; i++) {
        velo_task_release(v[i]);
    }
    free((void *)v);
    return signalled + (uint32_t)n;
}

/* A task that is still owed its cleanup: signalled and not yet run, or
 * resumed inside a suspending cleanup. */
static bool
task_in_cleanup(const velo_task_header_t *t)
{
    return t->sched_state == VELO_TASK_STATUS_TERMINATING || t->unwinding;
}

void
velo_scheduler_cleanup_census(velo_scheduler_t *scheduler,
                              velo_scheduler_cleanup_census_t *out)
{
    out->owed_ready = 0;
    out->queued = 0;
    out->owed_timed = 0;
    if (scheduler == NULL) {
        return;
    }
    assert(velo_scheduler_self_owned() == scheduler &&
           "velo_scheduler_cleanup_census must run on the scheduler's "
           "runner thread");
    VELO_LOCK(&scheduler->queue_lock);
    for (int b = 0; b < VELO_CONFIG_PRIORITY_BANDS; b++) {
        if (!velo_priority_band_runnable(VELO_PRIORITY_FROM_INDEX(b))) {
            continue;
        }
        const velo_task_header_t *head = &scheduler->ready_bands[b];
        for (const velo_task_header_t *t = head->next; t != head && t != NULL;
             t = t->next) {
            out->queued++;
            if (task_in_cleanup(t)) {
                out->owed_ready++;
            }
        }
    }
    VELO_UNLOCK(&scheduler->queue_lock);
    for (int i = 0; i < scheduler->timer_count; i++) {
        if (task_in_cleanup(scheduler->timers[i].task)) {
            out->owed_timed++;
        }
    }
}
