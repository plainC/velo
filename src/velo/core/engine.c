/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file engine.c
 * @brief Top-level master runtime engine implementation.
 *
 * Implements the master ticker loop that drives task schedulers as cooperative
 * coroutines, interleaving task blocks with system-level event processing.
 */

#include "velo/engine.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/core/cpu_topology.h"
#include "velo/core/internal.h"
#include "velo/core/sync.h"
#include "velo/core/termination_engine.h"
#include "velo/core/thread.h"
#include "velo/extern_pool.h" /* velo_extern_jobs_pending: the S6a keep-alive */
#include "velo/foreign_producer.h"
#include "velo/future.h"
#include "velo/io.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/stop_signal.h" /* velo_stop_signal_listening */
#include "velo/task_pipeline.h"
#include "velo/termination.h"
#include "velo/timer.h"
#include "velo/utils/log.h"
#include "velo/utils/task_list.h"

#include "platform.h"

int g_velo_running;

/* Process-wide graceful-shutdown request. Defaults to 0 (keep running) so code
 * that drives an engine directly — e.g. the unit/integration tests — is never
 * gated by it. Set to 1 by velo_engine_request_global_shutdown(); every engine
 * loop and tick consults it so any core can stop all cores. Reset in velo_init
 * so a re-initialised runtime starts clean — and by
 * velo_engine_clear_global_shutdown for a caller whose request targeted a
 * bounded, since-joined set of engines (the extern tier's teardown). */
static atomic_int g_velo_shutdown_requested;

/* Longest uninterrupted nap of a pairless engine waiting on a timer. */
#define STOP_POLL_SLICE_NS 2000000ull

/* The timer slack of a thread running an engine. */
#define ENGINE_TIMER_SLACK_NS 1ull

/* One level-2 pass of the idle ladder. */
#define ENGINE_LADDER_NAP_NS 10000ull

static bool
velo_shutdown_requested(void)
{
    return atomic_load_explicit(&g_velo_shutdown_requested,
                                memory_order_relaxed) != 0;
}

/* Process-wide cleanup-wait budget in ms; 0 = none (see engine.h). Written once
 * by the executable before velo_init and read by every suspending cleanup, so
 * it is atomic for the same reason the shutdown flag is — the readers are
 * scheduler threads. */
static _Atomic uint32_t g_velo_shutdown_deadline_ms;

void
velo_engine_set_shutdown_deadline_ms(uint32_t ms)
{
    atomic_store_explicit(&g_velo_shutdown_deadline_ms, ms,
                          memory_order_relaxed);
}

uint32_t
velo_engine_shutdown_deadline_ms(void)
{
    return atomic_load_explicit(&g_velo_shutdown_deadline_ms,
                                memory_order_relaxed);
}

/* Monotonic timestamp of the current runtime generation's epoch, or 0 if none
 * has been claimed yet. _Atomic for the same reason as the two fields above:
 * it can be written by whichever thread calls velo_init, and read (and, per
 * the LAZY CLAIM below, ALSO written) from any scheduler thread thereafter
 * (the `debug` module's uptime accessor, in turn the shell's `uptime`
 * command). Reset on every velo_init, like g_velo_shutdown_requested, so a
 * re-initialised runtime (the test suite) restarts the clock instead of
 * accumulating across generations.
 *
 * LAZY CLAIM: a natively compiled program's entry never calls
 * velo_init — deliberately; see codegen.c's emit_export_boot comment, which
 * calling velo_init would stomp on a host's own scheduler-id space — so this
 * field would stay 0 for the whole run and every uptime read would answer 0,
 * a silent VM/native divergence (the VM's `velo` binary always calls
 * velo_init first). velo_engine_uptime_ns claims the epoch itself, via one
 * compare-exchange, the first time it is ever read with no epoch set. That
 * keeps "uptime" meaning "time since this generation's first access" (init,
 * or else the first read) rather than "time since THIS read" — a second read
 * still moves forward from the first, on both backends. */
static _Atomic uint64_t g_velo_start_ns;

uint64_t
velo_engine_uptime_ns(void)
{
    uint64_t start =
        atomic_load_explicit(&g_velo_start_ns, memory_order_relaxed);
    if (start == 0) {
        /* Nobody has claimed this generation's epoch yet -- claim it now.
         * A CAS, not a plain store: two schedulers can race in here (two
         * threads' first-ever uptime_ns() call), and whichever loses must
         * use the WINNER's timestamp, not overwrite it with its own later
         * one, or the loser's read could see uptime go backward. The epoch
         * is one nanosecond before this read: a clock that can read the same
         * tick twice (macOS's counts in ~42 ns steps) would otherwise answer
         * the claiming read with 0. */
        uint64_t now = velo_clock_now_ns() - 1;
        uint64_t expected = 0;
        if (atomic_compare_exchange_strong_explicit(&g_velo_start_ns, &expected,
                                                    now, memory_order_relaxed,
                                                    memory_order_relaxed)) {
            start = now;
        } else {
            start = expected; /* a racing claim (or velo_init) won first */
        }
    }
    return velo_clock_now_ns() - start;
}

void
velo_init(void)
{
    // Initialize top-level runtime state. Logging is configured separately
    // (see velo_log_set_level_from_string / velo_log_set_destination), so the
    // engine does not depend on the CLI: the executable parses arguments and
    // configures logging before calling velo_init.
    g_velo_running = 1;
    atomic_store_explicit(&g_velo_shutdown_requested, 0, memory_order_relaxed);
    atomic_store_explicit(&g_velo_start_ns, velo_clock_now_ns(),
                          memory_order_relaxed);

    /* Start each runtime generation with a clean scheduler id space, so the
     * first scheduler created lands at g_velo_schedulers[0]. Without this, a
     * process that re-inits across engine lifecycles (the test suite) would see
     * ids climb and leave the live scheduler at a non-zero index. */
    velo_scheduler_reset_ids();

    VELO_INFO("Initialization completed");
}

void
velo_engine_restart_epoch(void)
{
    atomic_store_explicit(&g_velo_start_ns, velo_clock_now_ns(),
                          memory_order_relaxed);
}

void
velo_shutdown(void)
{
    // Shutdown the system.
    g_velo_running = 0;
    VELO_INFO("Shutdown complete");
}

velo_engine_t *
velo_engine_create(velo_scheduler_t *root_scheduler, uint32_t num_schedulers,
                   uint32_t local_core_id)
{
    if (!root_scheduler) {
        return NULL;
    }

    velo_engine_t *engine = (velo_engine_t *)malloc(sizeof(velo_engine_t));
    if (!engine) {
        return NULL;
    }

    /* This scheduler now HAS A DRIVER. Published at CREATE, not at run-loop
     * entry: an engine is typically created on one thread and run on another,
     * so marking it at loop entry leaves a window in which the scheduler is
     * about to be driven but reads as driverless -- and a report request in
     * that window fast-fails, which showed up as `ps` printing no rows at all
     * (Debug raced through it; ASan's slower startup lost the race every time).
     * Withdrawn when the loop exits and again at destroy, so an engine created
     * and never run does not leave the claim standing forever. */
    atomic_store_explicit(&root_scheduler->driven, true, memory_order_release);

    engine->root_scheduler = root_scheduler;
    engine->telemetry_cycles = 0;
    engine->light_backoffs = 0;
    engine->should_terminate = false;
    engine->slack_lendable = false;
    engine->saved_slack = 0;
    engine->num_schedulers = num_schedulers;
    engine->local_core_id = local_core_id;
    engine->steal_domain = num_schedulers; /* default: steal everywhere */
    engine->bind_cpu = VELO_ENGINE_CPU_NONE;
    engine->steal_last_victim = UINT32_MAX; /* no affinity yet */
    /* Deterministic per-core seed (golden-ratio constant spreads the
     * cores); the |= 1 alone is what guarantees the xorshift fixpoint 0
     * is unreachable. Determinism is a feature: a stealing pathology
     * reproduces run to run. */
    engine->steal_rng = 0x9E3779B97F4A7C15ULL * ((uint64_t)local_core_id + 1u);
    engine->steal_rng |= 1ull;

    return engine;
}

/* THE LONE ENGINE: a routing domain of one and no
 * termination group, so no peer can steal to or from it, enqueue onto it or
 * send to it. */
static bool
engine_is_lone(const velo_engine_t *engine)
{
    return engine->num_schedulers <= 1 &&
           engine->root_scheduler->term_member == NULL;
}

/* WHO SKIPS LEVELS 1-2 of the idle ladder. A lone engine has no peer for the
 * naps to catch. An engine with fd waiters must not nap blind: readiness is
 * polled only at level 3, so each nap delays the very event it serves, while
 * that poll also breaks on the wakeup pipe, which a cross-core enqueue, send
 * or resolve aimed here writes (no pipe, no skip: nothing would break the
 * poll). What it gives up is a peer's EXISTING
 * backlog after the full sweep at the boundary, as any level-3 waiter does.
 * Read by the ladder skip; the IO arm's poll-failure nap restores the delay
 * this removes, where a failing poll would otherwise spin. A mailbox owner
 * stays on the ladder: engine_ladder_nap wakes it, and leaving would cost
 * the peers' bounded probes without being any faster. */
static bool
engine_leaves_ladder(const velo_engine_t *engine)
{
    const velo_scheduler_t *sched = engine->root_scheduler;
    return engine_is_lone(engine) ||
           (velo_scheduler_has_io(sched) && sched->wakeup_pipe[0] >= 0);
}

/* THE FULL-SWEEP FALLBACK (Q2): one O(steal_domain) sweep, run ONLY at
 * the deep-sleep boundary (steal_attempts reaching 8) — the cold moment
 * where O(N) is affordable and exactly where S2's probabilistic coverage
 * needed a floor. Above num ≈ 9 the bounded probes cover each peer with
 * ~66-90% probability per backoff window, and the enqueue broadcast that
 * keeps the >9 regime live wakes sleepers only on NEW enqueues — a
 * peer's EXISTING backlog could be slept past (the residual the S2
 * record kept in view). A miss here proves no in-domain peer had
 * stealable work AT THIS INSTANT — a task enqueued to a peer after its
 * lane was swept and before this core parks is covered by the enqueue
 * broadcast, not by the sweep. The ready_count pre-screen keeps the
 * sweep off peers' hot queue_locks: at large domains a wake wave re-arms
 * every idle core to sweep, and 4095 spinlock acquisitions per sweeper
 * contend on exactly the locks the working cores need — the relaxed
 * count read is sound because velo_scheduler_steal re-checks the same
 * count under the lock, and a stale "too few" is the accepted
 * no-stealable-work-at-this-instant class. Returns the stolen task or
 * NULL. */
static velo_task_header_t *
engine_steal_full_sweep(velo_engine_t *engine)
{
    for (uint32_t i = 0; i < engine->steal_domain; i++) {
        if (i == engine->local_core_id) {
            continue;
        }
        velo_scheduler_t *victim = g_velo_schedulers[i];
        if (victim == NULL) {
            continue;
        }
        /* Never take an owner's last task; below 2 there is nothing a
         * steal could return, so skip the lock entirely. */
        if (atomic_load_explicit(&victim->ready_count, memory_order_relaxed) <
            2) {
            continue;
        }
        velo_task_header_t *stolen = velo_scheduler_steal(victim);
        if (stolen != NULL) {
            engine->steal_last_victim = i;
            return stolen;
        }
    }
    return NULL;
}

/* The bounded probe set's RING WALK (scheduler-scale S2), extracted so
 * the unit suite can pin the probe SET itself — distinctness, non-self,
 * skip honoring, and full coverage for num <= budget+1 — properties the
 * liveness pin cannot see (a wrap off-by-one or a dropped skip term kept
 * the whole suite green until this seam existed). Writes at most @p
 * budget indices into @p out, each a distinct index in [0, num) that is
 * neither @p self_id nor @p skip, walking ring order from @p start.
 * Returns how many were written. The ONE caller besides the tests is
 * velo_engine_tick's steal attempt. */
static uint32_t
engine_steal_ring_walk(uint32_t num, uint32_t self_id, uint32_t start,
                       uint32_t skip, uint32_t budget, uint32_t *out)
{
    uint32_t count = 0;
    for (uint32_t step = 0; step < num && count < budget; step++) {
        uint32_t i = start + step;
        if (i >= num) {
            i -= num;
        }
        if (i == self_id || i == skip) {
            continue;
        }
        out[count] = i;
        count++;
    }
    return count;
}

/* One bounded-probe steal ATTEMPT (scheduler-scale S2): the affinity
 * re-probe plus a budget-bounded ring walk from an rng-drawn start.
 * Advances the rng and the affinity state exactly as the tick's hot path
 * always did; returns the stolen task (NOT yet queued) or NULL.
 *
 * A full O(N) sweep per attempt is the scale blocker at the
 * ~3072-scheduler target. Probe the last SUCCESSFUL victim first
 * (temporal locality — a queue deep enough to be stolen from once
 * usually still has work), then walk the remaining budget in RING ORDER
 * from a per-attempt random start (per-engine xorshift64: no rand(), no
 * shared state). The ring walk probes DISTINCT peers by construction —
 * iid draws with replacement can waste the whole budget re-probing one
 * peer — and for num_schedulers <= K+1 (num <= 9 at the default budget)
 * it covers every peer, reproducing the pre-S2 sweep exactly (modulo
 * order); the suite's completion/participation assertions hold by
 * construction there. ABOVE that, coverage per BACKOFF WINDOW is
 * probabilistic (~66% per peer at num 64 over the 8 pre-sleep attempts)
 * — what keeps it live is that velo_scheduler_queue_task broadcasts
 * global_work_cond whenever an engine is counted parked on it
 * (velo_scheduler_cond_sleep_begin, velo/core/internal.h), and the woken core
 * resets steal_attempts and re-draws, plus the Q2 full sweep at the deep-sleep
 * boundary for a peer's EXISTING backlog. Total probes per attempt:
 * K = min(num-1, VELO_CONFIG_STEAL_PROBE_BUDGET), affinity included.
 *
 * Extracted so the S2 pin can drive the attempts DIRECTLY: at the tick
 * level the Q2 full sweep also finds any loaded victim, so a tick-level
 * pin cannot discriminate a coverage bug in THIS path — the
 * rng/walk teeth exist only against this seam. */
static velo_task_header_t *
engine_steal_bounded_probe(velo_engine_t *engine)
{
    uint32_t probes_left = 0;
    if (engine->steal_domain > 0) {
        /* Victims are [0, steal_domain); self is a peer to subtract
         * only when it sits INSIDE that range (an engine outside the
         * domain — general API use; the boot gives such engines
         * domain 0 — may probe every index). */
        uint32_t peers = engine->steal_domain;
        if (engine->local_core_id < engine->steal_domain) {
            peers--;
        }
        probes_left = (peers > VELO_CONFIG_STEAL_PROBE_BUDGET)
                          ? VELO_CONFIG_STEAL_PROBE_BUDGET
                          : peers;
    }

    uint32_t affinity = engine->steal_last_victim;
    if (probes_left > 0 && affinity < engine->steal_domain &&
        affinity != engine->local_core_id) {
        velo_task_header_t *stolen =
            velo_scheduler_steal(g_velo_schedulers[affinity]);
        if (stolen) {
            VELO_DEBUG("Core %u re-stole from affinity victim Core %u",
                       engine->local_core_id, affinity);
            return stolen;
        }
        engine->steal_last_victim = UINT32_MAX; /* affinity went dry */
        probes_left--;
    } else {
        affinity = UINT32_MAX; /* nothing pre-probed this attempt */
    }

    if (probes_left > 0) {
        uint64_t x = engine->steal_rng;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        engine->steal_rng = x;
        uint32_t start = (uint32_t)(x % engine->steal_domain);

        uint32_t probe[VELO_CONFIG_STEAL_PROBE_BUDGET];
        uint32_t n_probes =
            engine_steal_ring_walk(engine->steal_domain, engine->local_core_id,
                                   start, affinity, probes_left, probe);
        for (uint32_t k = 0; k < n_probes; k++) {
            uint32_t i = probe[k];
            velo_task_header_t *stolen =
                velo_scheduler_steal(g_velo_schedulers[i]);
            if (stolen) {
                VELO_DEBUG("Core %u successfully stole a task from Core %u",
                           engine->local_core_id, i);
                engine->steal_last_victim = i;
                return stolen;
            }
        }
    }
    return NULL;
}

void
velo_engine_set_steal_domain(velo_engine_t *engine, uint32_t steal_domain)
{
    if (engine == NULL) {
        return;
    }
    if (steal_domain > engine->num_schedulers) {
        steal_domain = engine->num_schedulers; /* clamp to routing domain */
    }
    engine->steal_domain = steal_domain;
}

/* ==========================================================================
 * TERMINATION-GROUP MEMBERS (docs/scheduler-scale.md "Q3
 * amended"). A pairless engine whose scheduler is a group member does not
 * clean-exit when idle: it parks PASSIVE on its private wake and returns
 * IDLE only once the whole group is quiescent. Non-members never reach
 * these helpers, so the historical pairless arms are byte-identical for
 * them.
 * ========================================================================== */

/* Re-check every wake source AFTER the caller loaded the member's posted
 * count — the load-then-check order is what makes "the check covered
 * everything counted up to `seen`" true (a producer counts AFTER it
 * publishes). Consumes what it finds the way the backoff loop does. Returns
 * true if this scheduler has something to do. */
static bool
engine_member_has_work(velo_engine_t *engine)
{
    velo_scheduler_t *sched = engine->root_scheduler;
    velo_scheduler_dispatch_inbound(sched, (int)engine->num_schedulers);
    if (velo_scheduler_has_tasks(sched) ||
        velo_scheduler_has_report_request(sched)) {
        return true;
    }
    if (velo_scheduler_has_future_waiters(sched)) {
        velo_scheduler_future_poll(sched);
        if (velo_scheduler_has_tasks(sched)) {
            return true;
        }
    }
    if (velo_scheduler_has_send_waiters(sched)) {
        velo_scheduler_send_notify(sched);
        if (velo_scheduler_has_tasks(sched)) {
            return true;
        }
    }
    return false;
}

/* THE DEADLOCK DIAGNOSTIC (DEC-449-2/3): the group is quiescent, so a task
 * still parked here on a mailbox receive or a future await can never be
 * woken. Say so — one line per scheduler, counts only — and add the count to
 * the group's total; never a hang, and the exit status stays the embedder's
 * call (velo_termination_abandoned). Owner thread, so the walks are safe. */
static void
engine_member_report_abandoned(velo_engine_t *engine)
{
    velo_scheduler_t *sched = engine->root_scheduler;
    uint32_t on_mailbox = 0;
    uint32_t on_future = 0;
    velo_scheduler_parked_counts(sched, &on_mailbox, &on_future);
    if (on_mailbox + on_future == 0) {
        return;
    }
    VELO_WARNING("scheduler %u: cluster quiescent with %u task(s) still "
                 "parked (%u on a mailbox receive, %u on a future) -- "
                 "nothing can wake them (deadlock); abandoning",
                 (unsigned)sched->header.task_id,
                 (unsigned)(on_mailbox + on_future), (unsigned)on_mailbox,
                 (unsigned)on_future);
    velo_termination_note_abandoned(sched, on_mailbox + on_future);
}

/* AN IDLE WAIT'S TIMER MUST NOT RUN 50 US LATE: it is the latency of the next
 * message or steal. A thread's slack is lent at its first bounded wait of a
 * velo_engine_run, not at entry, so a run that never waits makes no system call
 * for it; velo_engine_run gives it back. Asked by every bounded wait: the nap,
 * the poll, the timer arm, the two holds' polls and the stop drain. The
 * cond and member-park waits have no timer to fire. Outside a run
 * (velo_engine_tick from a host) there is nobody to give it back, so nothing is
 * lent. */
static void
engine_lend_timer_slack(velo_engine_t *engine)
{
    if (engine->slack_lendable) {
        engine->slack_lendable = false;
        engine->saved_slack =
            velo_thread_set_timer_slack(ENGINE_TIMER_SLACK_NS);
    }
}

/* LEVEL 2 OF THE IDLE LADDER. A member naps on its private wake, so a message
 * or enqueue aimed at it cuts the nap short, while the timeout keeps the
 * ladder's own job of re-probing the peers. QSBR stays online, as for any
 * nap this short. `seen` before the re-check is the member protocol's order.
 * Windows keeps the plain nap: its timed cond wait rounds up to 1 ms. */
static void
engine_ladder_nap(velo_engine_t *engine, uint64_t nap_ns)
{
    engine_lend_timer_slack(engine);
#if !defined(VELO_PLATFORM_WINDOWS)
    velo_scheduler_t *sched = engine->root_scheduler;
    if (sched->term_member != NULL) {
        uint64_t seen = velo_termination_posted(sched);
        if (!engine_member_has_work(engine)) {
            velo_termination_sleep(sched, seen, nap_ns);
        }
        return;
    }
#endif
    velo_thread_sleep_ns(nap_ns);
}

/* The member's replacement for the pairless clean exit: go passive, run the
 * detector if this was the last member to do so, park until woken. Returns
 * IDLE once the group is terminated (or a stop was requested), RUNNING when
 * woken to look again. */
static velo_engine_status_t
engine_member_park(velo_engine_t *engine)
{
    velo_scheduler_t *sched = engine->root_scheduler;
    uint64_t seen = velo_termination_posted(sched);
    /* The stop flags AFTER the load: a stopper sets its flag and THEN
     * notifies, so either this read sees the flag or the notify moves
     * posted past `seen` and the sleep below does not block. */
    if (engine->should_terminate || velo_shutdown_requested()) {
        return VELO_ENGINE_IDLE;
    }
    if (engine_member_has_work(engine)) {
        return VELO_ENGINE_RUNNING;
    }
    if (velo_termination_enter_passive(sched, seen)) {
        (void)velo_termination_detect(sched);
    }
    /* QSBR offline while parked, like every other deep sleep: no task
     * pointers are held here. */
    unsigned sched_id = (unsigned)sched->header.task_id;
    velo_qsbr_offline(sched_id);
    velo_termination_sleep(sched, seen, UINT64_MAX);
    velo_qsbr_online(sched_id);
    if (velo_termination_member_done(sched)) {
        engine_member_report_abandoned(engine);
        return VELO_ENGINE_IDLE;
    }
    velo_termination_leave_passive(sched);
    return VELO_ENGINE_RUNNING;
}

/* Under virtual time a wait on a REAL descriptor took real time: the clock
 * advances by it, capped at the next timer deadline so the drain fires that
 * timer exactly, and held still while a job is in flight (the jump's rule). */
static void
engine_virtual_real_wait(velo_engine_t *engine, uint64_t host_start)
{
    if (velo_foreign_producer_holds() > 0 || velo_extern_jobs_pending() > 0) {
        return;
    }
    /* After the acquire of 0: a resolve that beat the deadline runs first. */
    if (velo_scheduler_future_any_ready(engine->root_scheduler)) {
        return;
    }
    uint64_t target = velo_clock_now_ns() + (velo_clock_host_ns() - host_start);
    uint64_t next = velo_scheduler_timer_next_ns(engine->root_scheduler);
    if (next != 0 && target > next) {
        target = next;
    }
    velo_clock_virtual_advance_to(target);
}

velo_engine_status_t
velo_engine_tick(velo_engine_t *engine)
{
    if (!engine || engine->should_terminate || velo_shutdown_requested()) {
        return VELO_ENGINE_IDLE;
    }

    engine->telemetry_cycles++;

    /* 0. Drain inbound cross-core buses: deliver pending messages into local
     * mailboxes and re-queue any BLOCKED_RECEIVE task that received one onto
     * this (its home) scheduler before we run the slice. */
    velo_scheduler_dispatch_inbound(engine->root_scheduler,
                                    (int)engine->num_schedulers);

    /* 0.5 Wake any timers due now, re-queueing their tasks (same path as IO and
     * messages) so a slept task runs this slice alongside other ready work. */
    if (velo_scheduler_has_timers(engine->root_scheduler)) {
        velo_scheduler_timer_drain(engine->root_scheduler, velo_clock_now_ns());
    }

    /* 0.6 Wake any awaiter whose future a (possibly remote) producer resolved.
     * The producer stamped the future's state and signalled this scheduler; the
     * registry is the source of truth, so polling it each tick delivers the
     * wake even if the cross-core signal was coalesced. */
    if (velo_scheduler_has_future_waiters(engine->root_scheduler)) {
        velo_scheduler_future_poll(engine->root_scheduler);
    }

    /* 1. Drive our local scheduler queue first */
    velo_task_status_t sched_status =
        velo_scheduler_as_coroutine_run(&engine->root_scheduler->header);

    /* 1b. Service IO readiness once per tick (non-blocking). This wakes any
     * fd-blocked task whose descriptor is ready into the ready queue, so IO
     * makes progress even while other tasks keep the queue busy — not just when
     * the queue drains into the idle backoff below. */
    if (velo_scheduler_has_io(engine->root_scheduler)) {
        velo_scheduler_io_poll(engine->root_scheduler, 0);
    }

    /* 2. If our queue has run bone-dry, go hunting for work with an active
     * backoff strategy */
    uint32_t steal_attempts = 0;
    while (sched_status == VELO_TASK_STATUS_SUCCESS &&
           !velo_scheduler_has_tasks(engine->root_scheduler)) {
        if (engine->should_terminate || velo_shutdown_requested()) {
            return VELO_ENGINE_IDLE;
        }

        /* A remote send (including one that woke us from the cond_wait below)
         * may have parked a message on our inbound bus for a local
         * BLOCKED_RECEIVE task.  Drain it before stealing: it can hand us work
         * without touching another core's queue. */
        velo_scheduler_dispatch_inbound(engine->root_scheduler,
                                        (int)engine->num_schedulers);
        /* A pending REPORT REQUEST is work too: it is answered at the slice
         * boundary in the scheduler coroutine, which only runs if we leave
         * this backoff loop and tick again. Without this term an idle core
         * stays in the loop and the requester times out. */
        if (velo_scheduler_has_tasks(engine->root_scheduler) ||
            velo_scheduler_has_report_request(engine->root_scheduler)) {
            return VELO_ENGINE_RUNNING;
        }

        /* A timer may have come due during backoff; fire it (same re-queue path
         * as IO/messages) and run it this cycle rather than continuing to wait.
         */
        if (velo_scheduler_has_timers(engine->root_scheduler)) {
            velo_scheduler_timer_drain(engine->root_scheduler,
                                       velo_clock_now_ns());
            if (velo_scheduler_has_tasks(engine->root_scheduler)) {
                return VELO_ENGINE_RUNNING;
            }
        }

        /* A remote producer may have resolved a future during backoff (the wake
         * that broke our cond_wait / poll below). Poll the registry and run the
         * woken awaiter this cycle rather than continuing to wait. */
        if (velo_scheduler_has_future_waiters(engine->root_scheduler)) {
            velo_scheduler_future_poll(engine->root_scheduler);
            if (velo_scheduler_has_tasks(engine->root_scheduler)) {
                return VELO_ENGINE_RUNNING;
            }
        }

        /* THE SEND-SPACE REGISTRY NEEDS AN IDLE PROBE FOR THE SAME REASON THE
         * THREE ABOVE DO. Its production wake lives in the dispatch loop's
         * per-task tail, and velo_scheduler_slice returns before that loop
         * when the ready bands are empty — so on this path a producer parked
         * on a full mailbox has nobody to notice that its target became
         * un-parkable. That transition is reachable without a slice: a
         * work-steal re-homes an INIT-state task (velo_scheduler_steal), and
         * a messaging task can be filled to refusal before it ever runs, so
         * the target of a live park can migrate away; an out-of-dispatch
         * registration release does the same. Without this probe the producer
         * is stranded for good — a hang, not a slow wake — which is why the
         * cheap belt goes in rather than an argument about how narrow the
         * window is. Mirrors the future arm exactly, guard included, so an
         * uncongested run pays one count test per backoff pass. */
        if (velo_scheduler_has_send_waiters(engine->root_scheduler)) {
            velo_scheduler_send_notify(engine->root_scheduler);
            if (velo_scheduler_has_tasks(engine->root_scheduler)) {
                return VELO_ENGINE_RUNNING;
            }
        }

        /* Bounded probe set (scheduler-scale S2): one attempt — affinity
         * re-probe plus a budget-bounded random-start ring walk (see
         * engine_steal_bounded_probe). A failed attempt falls into the
         * existing backoff ladder unchanged. */
        velo_task_header_t *bounded = engine_steal_bounded_probe(engine);
        if (bounded != NULL) {
            velo_scheduler_queue_task(engine->root_scheduler, bounded);
            return VELO_ENGINE_RUNNING; /* Instantly reset engine loop to
                                           process work */
        }

        /* 3. If we reached here, this stealing sweep completely failed.
         * Initiate backoff levels. */
        steal_attempts++;

        /* A LONE ENGINE SKIPS THE LADDER. Levels 1-2 (three
         * yields, four 10 us naps) exist to catch work a PEER produces —
         * a steal, a cross-core enqueue or send — before the deep arms
         * commit. An engine whose routing domain is itself alone and that
         * is no termination-group member has no peer: nothing a deep arm
         * would not equally miss can arrive during those naps (the deep
         * arms handle IO, timers, the extern-job poll and the pairless
         * exit). A non-member producer outside the tier (the #450 class)
         * is not covered by the ladder either: the naps only narrowed
         * that race, they never closed it. They were pure delay, and not
         * 40 us of it: each 10 us request costs ~63 us under the default
         * 50 us timer slack, so EVERY single-core run (each lang VM run, each
         * emitted native binary) paid a ~250 us floor at its idle exit.
         * engine_leaves_ladder adds the engine with fd waiters. */
        if (steal_attempts < 8 &&
            (engine_leaves_ladder(engine) || velo_clock_is_virtual())) {
            steal_attempts = 8;
        }

        /* Crossing into the deep arms (nap -> poll/cond/exit): one full
         * sweep first (Q2 — see engine_steal_full_sweep). Exactly once
         * per descent: a hit resets the ladder, a miss proves no
         * in-domain peer had stealable work at this instant, and the
         * broadcast covers anything enqueued after. Domain > 0, not > 1:
         * only a dedicated engine (domain 0) never steals — an engine
         * OUTSIDE a domain of 1 still has a real peer at lane 0. */
        if (steal_attempts == 8 && engine->steal_domain > 0) {
            velo_task_header_t *swept = engine_steal_full_sweep(engine);
            if (swept != NULL) {
                VELO_DEBUG("Core %u full-sweep stole from Core %u",
                           engine->local_core_id, engine->steal_last_victim);
                velo_scheduler_queue_task(engine->root_scheduler, swept);
                return VELO_ENGINE_RUNNING;
            }
        }

        /* Milliseconds until this scheduler's next timer is due, or -1 if none.
         * Bounds the blocking waits below so a slept task wakes on time rather
         * than being slept past (IO poll) or abandoned (single-core exit). */
        int timer_ms =
            velo_scheduler_timer_ms_until_next(engine->root_scheduler);

        if (steal_attempts < 4) {
            /* Level 1 Backoff: Light yield. Let other OS threads on this core
             * pass. */
            engine->light_backoffs++;
            velo_thread_yield();
        } else if (steal_attempts < 8) {
            /* Level 2 Backoff: Micro-nap. Sleep for 10 microseconds to cool
             * down CPU cache. */
            engine->light_backoffs++;
            engine_ladder_nap(engine, ENGINE_LADDER_NAP_NS);
        } else if (velo_scheduler_has_io(engine->root_scheduler)) {
            /* Level 3 Backoff with pending IO: block in poll() until a real
             * event rather than deep-sleeping on the work cond (which would not
             * wake on fd readiness) or exiting. The poll set includes the
             * scheduler's wakeup pipe, which velo_scheduler_io_wakeup_signal
             * writes on a cross-core task enqueue, a cross-core message
             * delivery, or shutdown — so a -1 (indefinite) timeout is safe and
             * such events break the poll instantly (no 50ms interim). When a
             * timer is also pending, bound the poll by its deadline so it is
             * not slept past; the next loop drains the now-due timer. A
             * wakeup-pipe or timeout break returns woke==0; we fall through to
             * re-run dispatch_inbound and the shutdown check on the next loop
             * pass.
             *
             * Park QSBR-offline like the cond_wait path below: this thread
             * holds no task pointers here, so a blocked poll must not freeze
             * the grace epoch for cores still doing work. */
            engine_lend_timer_slack(engine);
            unsigned sched_id =
                (unsigned)engine->root_scheduler->header.task_id;
            velo_qsbr_offline(sched_id);
            uint64_t poll_start = velo_clock_host_ns();
            int woke = velo_scheduler_io_poll(engine->root_scheduler, timer_ms);
            velo_qsbr_online(sched_id);
            if (velo_clock_is_virtual()) {
                engine_virtual_real_wait(engine, poll_start);
            }
            if (woke > 0 || velo_scheduler_has_tasks(engine->root_scheduler)) {
                return VELO_ENGINE_RUNNING;
            }
            if (woke < 0) {
                /* A FAILED POLL, OOM included: the reset below would
                 * otherwise re-poll at once, since an engine with fd waiters
                 * skips levels 1-2 — it would spin at full CPU. Sleep off
                 * the four naps the ladder would have taken. */
                velo_thread_sleep_ns(4u * ENGINE_LADDER_NAP_NS);
            }
            steal_attempts = 0; /* re-check shutdown / steal / IO next pass */
        } else if (timer_ms >= 0) {
            /* Level 3 Backoff with a pending timer but no IO: wait until the
             * deadline rather than exiting or deep-sleeping forever. On
             * multicore a timed cond wait also wakes on a cross-core enqueue
             * (the work-cond broadcast); single-core just sleeps. Either way
             * the next loop drains the now-due timer. Park QSBR-offline while
             * blocked (no task pointers held here). */
            engine_lend_timer_slack(engine);
            unsigned sched_id =
                (unsigned)engine->root_scheduler->header.task_id;
            uint64_t timer_ns = (uint64_t)timer_ms * 1000000ull;
            if (engine->num_schedulers > 1 &&
                engine->root_scheduler->global_sync_mutex) {
                velo_mutex_lock(engine->root_scheduler->global_sync_mutex);
                /* cond_parked is set and fenced BEFORE the predicates (a
                 * Dekker pair with future_wake_remote, which stamps the future,
                 * fences, then broadcasts only if it reads the flag set): a
                 * resolve that raced this wait is either seen by
                 * future_any_ready here or finds the flag and broadcasts, never
                 * slept past to the timer deadline (which would spuriously time
                 * out a velo_future_await_timeout). has_inbound is the belt for
                 * a cross-core send that stamped the bus after this core's last
                 * dispatch_inbound: its sender still broadcasts under this
                 * mutex unconditionally. */
                atomic_store_explicit(&engine->root_scheduler->cond_parked, 1,
                                      memory_order_seq_cst);
                velo_scheduler_cond_sleep_begin(); /* fences */
                if (!engine->should_terminate && !velo_shutdown_requested() &&
                    !velo_scheduler_has_tasks(engine->root_scheduler) &&
                    !velo_scheduler_has_inbound(engine->root_scheduler) &&
                    !velo_scheduler_has_report_request(
                        engine->root_scheduler) &&
                    !velo_scheduler_future_any_ready(engine->root_scheduler)) {
                    velo_qsbr_offline(sched_id);
                    velo_cond_timedwait(
                        engine->root_scheduler->global_work_cond,
                        engine->root_scheduler->global_sync_mutex, timer_ns);
                    velo_qsbr_online(sched_id);
                }
                atomic_store_explicit(&engine->root_scheduler->cond_parked, 0,
                                      memory_order_relaxed);
                velo_scheduler_cond_sleep_end();
                velo_mutex_unlock(engine->root_scheduler->global_sync_mutex);
            } else {
                uint64_t bounded_ns = timer_ns;
                if (velo_clock_is_virtual()) {
                    /* VIRTUAL TIME'S JUMP (velo_clock_set_virtual): nothing
                     * here can run, so the next thing that happens is this
                     * timer; move the clock to its exact deadline and fire
                     * it instead of sleeping. A job in flight (an offload,
                     * an @extern, a foreign producer's send) HOLDS the clock:
                     * it finishes in zero virtual time, so poll it in short
                     * real naps, never jump past it. A member never jumps
                     * (the boots run one core under virtual time). */
                    bool held = velo_foreign_producer_holds() > 0 ||
                                velo_extern_jobs_pending() > 0;
                    if (!held && engine->root_scheduler->term_member == NULL) {
                        /* RE-CHECK AFTER THE ACQUIRE OF 0, as the exit arm
                         * does: a job that resolved and ended after this
                         * pass's dispatch and future poll is visible now and
                         * must run before the jump, never be timed out. */
                        velo_scheduler_dispatch_inbound(
                            engine->root_scheduler,
                            (int)engine->num_schedulers);
                        if (velo_scheduler_has_tasks(engine->root_scheduler) ||
                            (velo_scheduler_has_future_waiters(
                                 engine->root_scheduler) &&
                             velo_scheduler_future_any_ready(
                                 engine->root_scheduler))) {
                            return VELO_ENGINE_RUNNING;
                        }
                        velo_clock_virtual_advance_to(
                            velo_scheduler_timer_next_ns(
                                engine->root_scheduler));
                        velo_scheduler_timer_drain(engine->root_scheduler,
                                                   velo_clock_now_ns());
                        steal_attempts = 0;
                        continue;
                    }
                    if (bounded_ns > 500000ull) {
                        bounded_ns = 500000ull;
                    }
                }
                if (bounded_ns > 500000ull &&
                    (velo_foreign_producer_holds() > 0 ||
                     (velo_extern_jobs_pending() > 0 &&
                      velo_scheduler_has_future_waiters(
                          engine->root_scheduler)))) {
                    /* An extern resolve during a pairless timer nap would
                     * otherwise be observed only at the DEADLINE — and the
                     * drain order (timers before the future poll) would
                     * then fire a spurious timeout on an await_timeout the
                     * resolve actually beat. Bound the nap while a job is
                     * in flight (S6a; same poll rationale as the idle
                     * arm's), and while a foreign producer holds the
                     * engine (its send wakes no pairless nap). */
                    bounded_ns = 500000ull;
                }
                if (engine->root_scheduler->term_member != NULL) {
                    /* A termination-group member: the same
                     * bounded wait, but on its private wake, so a
                     * cross-core event cuts it short instead of waiting out
                     * the timer. Load, re-check, then wait — the member
                     * protocol's order. */
                    uint64_t seen =
                        velo_termination_posted(engine->root_scheduler);
                    if (engine_member_has_work(engine)) {
                        continue;
                    }
                    velo_qsbr_offline(sched_id);
                    velo_termination_sleep(engine->root_scheduler, seen,
                                           bounded_ns);
                    velo_qsbr_online(sched_id);
                } else if (bounded_ns == timer_ns &&
                           velo_stop_signal_listening()) {
                    /* A Ctrl-C listener's send wakes the pipe: wait on it,
                     * bounded by the timer. A stop wakes it too. */
                    velo_qsbr_offline(sched_id);
                    (void)velo_scheduler_io_wait_wakeup(engine->root_scheduler,
                                                        timer_ms);
                    velo_qsbr_online(sched_id);
                } else {
                    /* No wake path reaches this nap, so it is taken in
                     * slices that re-read the stop flags: a stop request
                     * is noticed within one slice, not at the deadline. */
                    velo_qsbr_offline(sched_id);
                    uint64_t nap_end = velo_clock_host_ns() + bounded_ns;
                    for (;;) {
                        uint64_t now = velo_clock_host_ns();
                        if (now >= nap_end || engine->should_terminate ||
                            velo_shutdown_requested()) {
                            break;
                        }
                        uint64_t left = nap_end - now;
                        velo_thread_sleep_ns(left < STOP_POLL_SLICE_NS
                                                 ? left
                                                 : STOP_POLL_SLICE_NS);
                    }
                    velo_qsbr_online(sched_id);
                }
            }
            steal_attempts = 0;
        } else {
            /* Level 3 Backoff: Only drop into a Deep Sleep if we are in a
             * multicore setup! */
            if (engine->num_schedulers > 1 &&
                engine->root_scheduler->global_sync_mutex) {
                velo_mutex_lock(engine->root_scheduler->global_sync_mutex);

                /* cond_parked is set and fenced BEFORE the predicates (the
                 * Dekker pair with future_wake_remote): a remote resolve either
                 * is seen by future_any_ready here or reads the flag set and
                 * broadcasts, so this never commits to the unbounded cond_wait
                 * while a resolved future sits unhandled in the registry.
                 * has_inbound is the belt for the BUS: a cross-core producer
                 * stamps the tail (release) before broadcasting under this
                 * mutex, so either the stamp is seen here or the broadcast
                 * finds us waiting — never a stranded envelope under an
                 * unbounded wait (measured stranded 2 s without this term).
                 */
                atomic_store_explicit(&engine->root_scheduler->cond_parked, 1,
                                      memory_order_seq_cst);
                velo_scheduler_cond_sleep_begin(); /* fences */
                if (!engine->should_terminate && !velo_shutdown_requested() &&
                    !velo_scheduler_has_tasks(engine->root_scheduler) &&
                    !velo_scheduler_has_inbound(engine->root_scheduler) &&
                    !velo_scheduler_has_report_request(
                        engine->root_scheduler) &&
                    !velo_scheduler_future_any_ready(engine->root_scheduler)) {
                    VELO_DEBUG("Core %u queue exhausted, sleeping",
                               engine->local_core_id);
                    /* About to block with an empty queue: this thread holds no
                     * task pointers, so leave the QSBR registry while parked.
                     * Otherwise a sleeping core would freeze the grace epoch
                     * and stall reclamation for the cores still doing work. We
                     * rejoin at the current epoch on wake. */
                    unsigned sched_id =
                        (unsigned)engine->root_scheduler->header.task_id;
                    velo_qsbr_offline(sched_id);
                    velo_cond_wait(engine->root_scheduler->global_work_cond,
                                   engine->root_scheduler->global_sync_mutex);
                    velo_qsbr_online(sched_id);
                }

                atomic_store_explicit(&engine->root_scheduler->cond_parked, 0,
                                      memory_order_relaxed);
                velo_scheduler_cond_sleep_end();
                velo_mutex_unlock(engine->root_scheduler->global_sync_mutex);
                steal_attempts = 0;
            } else {
                /* The PAIRLESS exit arm. Reached by ANY engine without a
                 * sync pair — the lang boots' single core AND every
                 * ordinary core of run_cluster's cluster (only the
                 * DEDICATED schedulers get a pair, Q3a) — not only by a
                 * literally single-threaded setup, so "no one can wake us"
                 * is about the missing cond, not about other cores
                 * existing. Normally: exit, and let the engine loop
                 * terminate cleanly — except a TERMINATION-GROUP MEMBER
                 * (run_cluster's ordinary cores), which
                 * parks passive below and ends with its group instead. */
                /* A FOREIGN-PRODUCER HOLD (foreign_producer.h): a thread
                 * the runtime does not drive may still send here, and no
                 * cond exists for it to wake. Poll like an extern job,
                 * ONLINE for QSBR for the reason the S6a arm gives, members
                 * included (they must not go passive while held). After
                 * a 0, drain the inbound lanes once more: the 0 is an
                 * ACQUIRE of the release that followed the producer's
                 * last send, so a send this pass's dispatch missed is
                 * visible now and wakes its parked receiver. A drain, not
                 * a has_inbound test: an envelope backed off a full
                 * mailbox stays on its lane and must not turn this exit
                 * into a spin. The drain runs with no hold too: a send
                 * landing between the tick's dispatch and this exit is
                 * delivered instead of stranded. */
                if (velo_foreign_producer_holds() > 0) {
                    engine_lend_timer_slack(engine);
                    velo_thread_sleep_ns(500000);
                    return VELO_ENGINE_RUNNING;
                }
                velo_scheduler_dispatch_inbound(engine->root_scheduler,
                                                (int)engine->num_schedulers);
                if (velo_scheduler_has_tasks(engine->root_scheduler)) {
                    return VELO_ENGINE_RUNNING;
                }
                /* EXCEPT while an extern job is IN FLIGHT (S6a): its
                 * resolver runs on a DEDICATED tier thread, and a pairless
                 * host exiting IDLE would abandon the caller parked on the
                 * job's future (extern_tier.h obligation 1). POLL instead —
                 * the resolve is observed by the next pass's future poll,
                 * which is also what discharges obligation 2 (no cond
                 * exists on a pairless target for the tier thread to
                 * broadcast). 500 us bounds the wake latency of a call that
                 * is long-running by declaration; with no job in flight the
                 * historical clean exit (deadlocked awaits included) is
                 * byte-identical. The counter is PROCESS-GLOBAL, so during
                 * some other core's extern job an unrelated pairless core
                 * with its own future waiter over-polls instead of exiting
                 * — the per-scheduler has_future_waiters term is the
                 * blast-radius fence (waiterless cores keep the clean
                 * exit), and for the caller's own core the hold is exactly
                 * the completion join the staged shutdown asks S6 for. The
                 * future_any_ready disjunct closes the resolve-vs-exit
                 * race: job_end is a RELEASE and the pending read an
                 * ACQUIRE, so a 0 observed here carries the fulfil, and
                 * the ready future routes to the poll instead of the
                 * exit — skipping the nap, since the wake it would wait
                 * for has already landed. */
                if (velo_scheduler_has_future_waiters(engine->root_scheduler)) {
                    if (velo_extern_jobs_pending() > 0) {
                        /* Deliberately ONLINE for QSBR: this arm ticks (a
                         * RUNNING return re-enters the coroutine callback,
                         * which reports quiescent every pass), unlike the
                         * offline deep sleeps above. */
                        engine_lend_timer_slack(engine);
                        velo_thread_sleep_ns(500000);
                        return VELO_ENGINE_RUNNING;
                    }
                    /* ORDER IS LOAD-BEARING: any_ready is read only AFTER
                     * the pending load returned 0 — that acquire is what
                     * makes a fulfil preceding the final job_end visible
                     * here. Read the registry first and a resolve could
                     * land between the two reads, exiting with a resolved
                     * future (the exact race the release/acquire pair
                     * closes). No nap on this path: the wake it would
                     * wait for has already landed. */
                    if (velo_scheduler_future_any_ready(
                            engine->root_scheduler)) {
                        return VELO_ENGINE_RUNNING;
                    }
                }
                /* A SIGNAL LISTENER (velo_stop_signal_listen): the watcher
                 * thread may still send to a channel a task here waits on,
                 * and its wake signals this scheduler's pipe. Wait on that
                 * alone rather than exit. A member waits in its group
                 * instead (velo_termination_detect keeps it open). */
                if (engine->root_scheduler->term_member == NULL &&
                    velo_stop_signal_listening() &&
                    velo_scheduler_has_future_waiters(engine->root_scheduler)) {
                    if (!velo_scheduler_future_any_ready(
                            engine->root_scheduler)) {
                        unsigned sched_id =
                            (unsigned)engine->root_scheduler->header.task_id;
                        velo_qsbr_offline(sched_id);
                        int woke = velo_scheduler_io_wait_wakeup(
                            engine->root_scheduler, -1);
                        velo_qsbr_online(sched_id);
                        if (woke < 0) {
                            /* A failed poll must not spin. */
                            velo_thread_sleep_ns(4u * ENGINE_LADDER_NAP_NS);
                        }
                    }
                    return VELO_ENGINE_RUNNING;
                }
                /* A TERMINATION-GROUP MEMBER does not exit here (gitea
                 * #449): an idle member parks passive until the whole
                 * group is quiescent, so a message that arrives later for
                 * a task parked on it is delivered instead of stranded. */
                if (engine->root_scheduler->term_member != NULL) {
                    return engine_member_park(engine);
                }
                return VELO_ENGINE_IDLE;
            }
        }
    }

    return VELO_ENGINE_RUNNING;
}

void
velo_engine_destroy(velo_engine_t *engine)
{
    if (engine) {
        /* Withdraw the driver claim taken in create. Idempotent with the
         * run-loop exit: an engine that ran has already cleared it, one that
         * never ran clears it here. */
        if (engine->root_scheduler != NULL) {
            atomic_store_explicit(&engine->root_scheduler->driven, false,
                                  memory_order_release);
            velo_scheduler_drain_report_request(engine->root_scheduler);
        }
        free(engine);
    }
}

/* How long a member with nothing owed sleeps between looks at its peers. */
#define ENGINE_STOP_SETTLE_POLL_NS 1000000ull

/* A MEMBER STAYS UNTIL ITS PEERS ARE SETTLED: under a global stop a core still
 * running a task may spawn onto this one, or send it the cancel of a child that
 * lives here, and a core gone by then strands that join to the deadline. @p
 * seen is the posted count taken before the caller's emptiness checks. True
 * when no member can run anything more. */
static bool
engine_stop_settled(velo_scheduler_t *sched, uint64_t seen)
{
    (void)velo_termination_enter_passive(sched, seen);
    velo_scheduler_drain_report_request(sched);
    bool settled = velo_termination_stop_settled(sched);
    if (!settled) {
        unsigned sched_id = (unsigned)sched->header.task_id;
        velo_qsbr_offline(sched_id);
        velo_termination_sleep(sched, seen, ENGINE_STOP_SETTLE_POLL_NS);
        velo_qsbr_online(sched_id);
        settled = velo_termination_stop_settled(sched);
    }
    velo_termination_leave_passive(sched);
    return settled;
}

/* THE STOP PATH'S CANCEL CHAIN (contract on velo_engine_run). Drives the
 * root scheduler after the TERMINATE sweep, ignoring the stop flags that
 * ended the loop, while a task is still owed its cleanup
 * (velo_scheduler_cleanup_census): one queued, or one parked on a timer (a
 * cleanup bounded by the shutdown deadline parks on one and must reach its
 * give-up edge). Inbound is polled each pass: a child on another core may
 * report to a cleanup parked here. A task placed here after the sweep gets a
 * sweep of its own. The whole drain is bounded by the shutdown deadline plus
 * VELO_CONFIG_STOP_DRAIN_GRACE_MS, so a cleanup that never settles (yields on,
 * sleeps) delays a stop, never hangs it. */
static void
engine_stop_drain(velo_engine_t *engine)
{
    velo_scheduler_t *sched = engine->root_scheduler;
    bool with_peers = sched->term_member != NULL && velo_shutdown_requested();
    if (with_peers) {
        velo_termination_stop_enter(sched);
    }
    /* No early exit on a zero count: a task already TERMINATING is owed its
     * cleanup though this sweep signals nothing new; the census decides. */
    (void)velo_scheduler_terminate_tasks(sched);
    uint64_t budget_ms = (uint64_t)velo_engine_shutdown_deadline_ms() +
                         VELO_CONFIG_STOP_DRAIN_GRACE_MS;
    uint64_t give_up = velo_clock_host_ns() + budget_ms * 1000000ull;
    unsigned sched_id = (unsigned)sched->header.task_id;
    for (;;) {
        uint64_t seen = with_peers ? velo_termination_posted(sched) : 0;
        velo_scheduler_dispatch_inbound(sched, (int)engine->num_schedulers);
        if (velo_scheduler_has_timers(sched)) {
            velo_scheduler_timer_drain(sched, velo_clock_now_ns());
        }
        if (velo_scheduler_has_future_waiters(sched)) {
            velo_scheduler_future_poll(sched);
        }
        if (velo_scheduler_has_send_waiters(sched)) {
            velo_scheduler_send_notify(sched);
        }
        if (velo_scheduler_has_io(sched)) {
            velo_scheduler_io_poll(sched, 0);
        }
        velo_scheduler_cleanup_census_t c;
        velo_scheduler_cleanup_census(sched, &c);
        if (c.queued > c.owed_ready) {
            (void)velo_scheduler_terminate_tasks(sched);
            velo_scheduler_cleanup_census(sched, &c);
        }
        bool expired = velo_clock_host_ns() >= give_up;
        if (c.owed_ready == 0 && c.owed_timed == 0) {
            if (!with_peers || expired || engine_stop_settled(sched, seen)) {
                return;
            }
            continue;
        }
        if (expired) {
            VELO_WARNING("scheduler %u: stop drain gave up after %llu ms with "
                         "%u cleanup(s) unfinished; teardown releases them",
                         sched_id, (unsigned long long)budget_ms,
                         c.owed_ready + c.owed_timed);
            return;
        }
        if (c.owed_ready > 0) {
            (void)velo_scheduler_as_coroutine_run(&sched->header);
            continue;
        }
        /* Under virtual time a timed cleanup's deadline comes by the jump,
         * as in the tick's idle arm; the give-up above stays real time. */
        if (velo_clock_is_virtual() && sched->term_member == NULL &&
            velo_foreign_producer_holds() == 0 &&
            velo_extern_jobs_pending() == 0 &&
            velo_scheduler_timer_next_ns(sched) != 0) {
            /* Re-checked after the acquire of 0, as the tick's jump is. */
            if (velo_scheduler_future_any_ready(sched)) {
                continue;
            }
            velo_clock_virtual_advance_to(velo_scheduler_timer_next_ns(sched));
            continue;
        }
        /* At most 1 ms per nap, so an inbound report is not slept past;
         * QSBR-offline like every backoff sleep (no task pointers held). */
        int timer_ms = velo_scheduler_timer_ms_until_next(sched);
        engine_lend_timer_slack(engine);
        velo_qsbr_offline(sched_id);
        velo_thread_sleep_ns(timer_ms > 0 ? 1000000ull : 100000ull);
        velo_qsbr_online(sched_id);
    }
}

void
velo_engine_set_cpu(velo_engine_t *engine, int32_t cpu)
{
    engine->bind_cpu = cpu;
}

void
velo_engine_run(velo_engine_t *engine)
{
    if (!engine) {
        return;
    }

    /* Core 0 of a lang run is the caller's own thread, which outlives the
     * engine: the binding ends with the run. */
    velo_thread_affinity_t saved_mask;
    bool bound = engine->bind_cpu != VELO_ENGINE_CPU_NONE &&
                 velo_cpu_affinity_bind(engine->bind_cpu, &saved_mask);

    /* The caller's thread outlives the run, like the binding, so a slack lent
     * during it comes back at the end. */
    engine->slack_lendable = true;
    engine->saved_slack = 0;

    /* Bind THIS thread to the scheduler it is about to run. The engine's
     * root_scheduler is by definition "this thread's local ready-queue core",
     * so this is the one place that fact is known — and binding here fixes it
     * for every caller at once instead of asking each thread entry to remember.
     *
     * Without it a spawned runner thread never binds at all, so nothing it does
     * resolves to a scheduler: velo_scheduler_self() is NULL, and its scratch
     * arena, its velo_task_sleep_ms timer, its velo_io_wait registration and
     * its nursery queueing all fail rather than land somewhere. (A
     * default of 0, a real id, would be worse and quieter: every core of a
     * multi-core cluster would silently operate on scheduler 0's.)
     *
     * The registry half of attach is idempotent here — the slot already holds
     * this scheduler, which the attach assert checks — and it must ALREADY be
     * populated for every core before any of them runs, because work-stealing
     * and shutdown walk g_velo_schedulers[] directly. So the cluster still
     * registers up front; only the per-thread binding belongs here. */
    velo_worker_attach(engine->root_scheduler);
    /* ...and claim its SINGLE-OWNER state for this thread for the loop's
     * duration (velo_scheduler_self_owned). Binding alone cannot say that: a
     * setup thread may still be bound to this scheduler, and it must keep its
     * hands off the state while we run it. */
    velo_scheduler_t *prev_runner =
        velo_scheduler_set_runner(engine->root_scheduler);

    while (!engine->should_terminate && !velo_shutdown_requested()) {
        velo_engine_status_t status = velo_engine_tick(engine);

        if (status == VELO_ENGINE_IDLE) {
            /* Exit gracefully when there are no more active tasks to schedule
             */
            break;
        }
    }

    /* Before the retire below: a cleanup may still report to a member. */
    if (engine->should_terminate || velo_shutdown_requested()) {
        engine_stop_drain(engine);
    }

    /* A termination-group member leaving for any reason OTHER than
     * detection (a stop request) withdraws from the quorum, so the rest of
     * the group can still terminate instead of waiting for it forever. */
    if (engine->root_scheduler->term_member != NULL &&
        !velo_termination_member_done(engine->root_scheduler)) {
        velo_termination_retire(engine->root_scheduler);
    }

    /* Answer any request still pending before withdrawing: the requester is
     * waiting on THIS scheduler and nothing else will ever service it. Order is
     * the same protocol the slice boundary and destroy use -- claim, then
     * publish done last. The runner claim goes first: once driven reads
     * false a bound setup thread may take the state over, and the release
     * store is what orders this loop's accesses before its. RESTORED, not
     * cleared: a nested run (a private engine on a thread already running
     * one) must hand the outer runner its claim back. */
    (void)velo_scheduler_set_runner(prev_runner);
    atomic_store_explicit(&engine->root_scheduler->driven, false,
                          memory_order_release);
    velo_scheduler_drain_report_request(engine->root_scheduler);

    engine->slack_lendable = false;
    if (engine->saved_slack != 0) {
        (void)velo_thread_set_timer_slack(engine->saved_slack);
    }
    if (bound) {
        velo_thread_affinity_restore(&saved_mask);
    }
}

void
velo_engine_request_shutdown(velo_engine_t *engine)
{
    if (engine) {
        engine->should_terminate = true;

        /* Force a broadcast to wake this engine up if it is currently trapped
         * in pthread_cond_wait */
        if (engine->root_scheduler->global_sync_mutex &&
            engine->root_scheduler->global_work_cond) {
            velo_mutex_lock(engine->root_scheduler->global_sync_mutex);
            velo_cond_broadcast(engine->root_scheduler->global_work_cond);
            velo_mutex_unlock(engine->root_scheduler->global_sync_mutex);
        }

        /* If this engine is instead parked in its blocking IO poll, the cond
         * broadcast misses it — break the poll so it observes should_terminate.
         */
        velo_scheduler_io_wakeup_signal(engine->root_scheduler);
        /* ...or, as a termination-group member, on its private wake (gitea
         * #449). After the flag store, per the notify contract. */
        velo_termination_notify(engine->root_scheduler);
    }
}

void
velo_engine_request_global_shutdown(void)
{
    /* Signal every engine loop to exit on its next cycle. Each engine's run
     * loop and tick consult this flag, so setting it here stops all cores
     * regardless of which one the caller is running on. */
    atomic_store_explicit(&g_velo_shutdown_requested, 1, memory_order_relaxed);

    /* Cores with an empty queue may be parked in velo_cond_wait (deep-sleep
     * backoff) or a blocking IO poll. velo_scheduler_wake_all is the one
     * spelling of the both-park-kinds wake (its ANCHOR walk carries the
     * shared-pair invariant — since run_cluster wires a pair across its
     * DEDICATED schedulers only, the anchor is the first PAIR-HOLDING
     * scheduler, not index 0). Woken cores re-check the shutdown flag and
     * fall out of their tick. */
    velo_scheduler_wake_all();
}

bool
velo_engine_global_shutdown_requested(void)
{
    return velo_shutdown_requested();
}

void
velo_engine_clear_global_shutdown(void)
{
    /* Contract in engine.h. The part it cannot carry: the measured
     * symptom of a MISSING clear is rc SUCCESS with a zeroed result —
     * an unwritten status reads 0 == VELO_SUCCESS, so a poisoned
     * engine's idle exit is a silent wrong answer, not an error
     * (Q-TIER-RESIDUE). */
    atomic_store_explicit(&g_velo_shutdown_requested, 0, memory_order_relaxed);
}

velo_task_header_t *
velo_scheduler_steal(velo_scheduler_t *victim)
{
    if (!victim) {
        return NULL;
    }

    VELO_LOCK(&victim->queue_lock);

    /* Leave at least one ready task with the victim (across all bands).
     * ready_count INCLUDES gated DEFERRED tasks, so 1 gated + 1 runnable
     * passes this fast-gate and the victim can be left with nothing
     * dispatchable — codified by the gate test; the count is a cheap
     * screen, not the dispatchability truth. */
    if (atomic_load_explicit(&victim->ready_count, memory_order_relaxed) < 2) {
        VELO_UNLOCK(&victim->queue_lock);
        return NULL;
    }

    /* Steal the lowest-priority stealable work, so the victim keeps its
     * latency-sensitive tasks: scan bands from lowest priority (highest index)
     * to highest, and take the back (oldest-queued) task of the first band
     * whose tail is still INIT. Only never-started tasks are stealable — once a
     * task leaves INIT its task_id home bits are stable and must not be
     * rewritten by a concurrent scheduler. */
    for (int band = VELO_CONFIG_PRIORITY_BANDS - 1; band >= 0; band--) {
        if (!velo_priority_band_runnable(VELO_PRIORITY_FROM_INDEX(band))) {
            /* A conditions-gated band must not be stolen INTO EXECUTION
             * — reader 3 of 3 of the gate, scheduler.h. */
            continue;
        }
        velo_task_header_t *list = &victim->ready_bands[band];
        if (velo_task_list_empty(list)) {
            continue;
        }
        if (list->prev->sched_state != VELO_TASK_STATUS_INIT) {
            continue;
        }
        velo_task_header_t *stolen = velo_task_list_pop_back(list);
        atomic_fetch_sub_explicit(&victim->ready_count, 1,
                                  memory_order_relaxed);
        /* The steal is a POP too — the per-band count must follow it, or the
         * victim keeps looking busy in its own idle predicate forever. */
        atomic_fetch_sub_explicit(&victim->ready_band_count[band], 1,
                                  memory_order_relaxed);
        VELO_UNLOCK(&victim->queue_lock);
        return stolen;
    }

    VELO_UNLOCK(&victim->queue_lock);
    return NULL;
}
