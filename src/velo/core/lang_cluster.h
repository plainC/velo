/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file lang_cluster.h
 * @brief The multi-core engine a `.velo` program runs on.
 *
 * A language run (the VM's velo_lang_vm_run, or an emitted binary's
 * velo_cg_run_task) boots through this module, which factors
 * run_cluster_impl's ordinary half (main.c) into the shape a lang boot
 * needs: `cores` ORDINARY
 * schedulers at ids [0, cores), the extern tier above them at
 * [cores, cores + tier), and
 *
 *  - core 0 still DRIVEN BY THE CALLER on its own engine (the VM keeps its
 *    result/diag/debugger plumbing); cores 1..cores-1 on their own OS
 *    threads, each running velo_engine_run;
 *  - every bus table sized to the whole cluster (the written-once
 *    invariant), ROUTING domain = total, STEAL domain = cores (dedicated
 *    engines never steal), the pool primed with (cores, tier);
 *  - the ordinary cores in ONE TERMINATION GROUP (velo/termination.h):
 *    an idle core parks passive instead of exiting, and
 *    every ordinary engine — core 0's included — returns together once the
 *    whole group is provably quiescent. That return IS the program's end:
 *    the caller then joins the other cores and the tier. A deadlocked
 *    program (tasks parked forever) is FINALIZED at the group's
 *    quiescence (its entry terminated, its tree drained on every core)
 *    and the join's return reports it to the host; the
 *    single-core idle exit is reported (and finalized) by
 *    velo_lang_cluster_settle_deadlock. Either way only when the ENTRY task
 *    is still parked: "anything parked" misreported programs whose `main`
 *    returned with a binding's helper task left parked.
 *
 * `cores` == 1 (the DEFAULT for every `.velo` run, DEC-447-1) boots
 * exactly the historical single-core engine: no group, no extra
 * scheduler, the tier beside core 0 — byte-identical program behaviour,
 * which every parity run and determinism pin relies on.
 *
 * PLACEMENT, NOT MIGRATION (DEC-447-2). A language child is placed ONCE,
 * at spawn, by the checker's classification (velo/lang/placement.h): a
 * remote-safe child is queued READY on the scheduler
 * velo_lang_cluster_place names (round-robin over the ordinary cores from
 * the spawner's own, deterministic given the spawn order — DEC-447-S1-2)
 * and runs its whole life there; a pinned child stays on its spawner's
 * core as before. Nothing is stolen after it starts (the INIT steal gate
 * stays), so every owner-thread contract in the runtime holds.
 *
 * The v1 seam is a FRESH single-run process (the extern tier's contract):
 * core 0 must hold id 0. An embedded VM run (the shell's eval session)
 * never sets a core count and boots single-core.
 */

#ifndef VELO_CORE_LANG_CLUSTER_H
#define VELO_CORE_LANG_CLUSTER_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/core/extern_tier.h"
#include "velo/core/thread.h"
#include "velo/macros.h" /* VELO_MUST_CHECK */
#include "velo/types.h"

struct velo_engine;
struct velo_termination;

/** The cluster's bookkeeping, embedded by the booting host. Zeroed by a
 * failed boot; every pointer owned by the cluster except `scheds[0]`,
 * which is the caller's core-0 scheduler (borrowed, destroyed by the
 * caller AFTER velo_lang_cluster_shutdown_join). */
typedef struct velo_lang_cluster {
    uint32_t cores;            /**< ordinary schedulers incl. core 0 (>= 1) */
    uint32_t total;            /**< cores + tier.count */
    velo_scheduler_t **scheds; /**< [cores]; [0] = the caller's core 0 */
    struct velo_engine **engines;   /**< [cores]; [0] = core 0's, which the
                                         caller runs (velo_engine_run) */
    velo_thread_t *threads;         /**< [cores]; [0] unused (the caller's
                                         thread drives core 0) */
    uint32_t threads_live;          /**< threads spawned (ids 1..live) */
    struct velo_termination *group; /**< the ordinary cores' termination
                                         group; NULL when cores == 1 */
    velo_extern_tier_t tier;        /**< the dedicated tier above the cores */
    /** The entry task was still PARKED when core 0's engine returned
     * (set by velo_lang_cluster_settle_deadlock): only then is
     * a parked task a deadlock the join reports. */
    bool entry_stuck;
    /** The run's ENTRY task (velo_lang_cluster_set_entry, before core 0's
     * engine runs): the quiescence hook's "the entry is parked" test. Borrowed.
     */
    velo_task_header_t *entry;
    /** The group's deadlock finalize was queued (cores > 1; written only
     * by the quiescence hook, under the group's hook mutex). */
    bool finalize_queued;
    /** The parked count on the entry's home core when the finalize ran
     * there (>= 1), else 0 — the cluster's deadlock report. Written by the
     * settler on the home thread, read by velo_lang_cluster_shutdown_join
     * after the members are joined. */
    uint32_t finalized;
    /* velo_extern_pool_noreturn_claims() at boot: a change by the shutdown
     * join means a noreturn extern thread of this run may still be running,
     * so the run is no settle proof (docs/async-terminate.md section 9.1). */
    uint32_t noreturn_claims;
} velo_lang_cluster_t;

/**
 * @brief Process-wide core count for the VM boot, set by the executable.
 *
 * The `velo` CLI threads `--cores N` (or `VELO_CORES`) here from
 * run_lang_file — ONLY when the flag was given, and never under `--debug`
 * / `--dap` (DEC-447-7); defaults to 1, so an embedded VM run never boots
 * a cluster. An emitted native binary has no velo CLI and reads the
 * `VELO_CORES` env spelling instead (@ref velo_lang_cluster_cores_from_env,
 * S1n).
 */
void velo_lang_cluster_set_cores(uint32_t cores);

/** @brief The configured core count (see velo_lang_cluster_set_cores);
 * 0 and 1 both mean the single-core boot. */
uint32_t velo_lang_cluster_cores(void);

/**
 * @brief The one spelling of the `VELO_CORES` env contract for hosts
 * without a velo CLI (an emitted native binary — S1n).
 *
 * Unset/empty reads as 1 silently; non-numeric/negative/0 reads as 1
 * with a warning (like VELO_EXTERN_SCHEDULERS; the CLI's own `--cores` /
 * `VELO_CORES` parser REFUSES 0 and treats a malformed value as not given,
 * so both spellings run single-core on bad input — the CLI loudly at
 * parse time, this one loudly at boot); a value above the scheduler
 * ceiling is clamped to it.
 */
uint32_t velo_lang_cluster_cores_from_env(void);

/**
 * @brief Boot @p cores ordinary schedulers (core 0 = @p core0, the
 *        caller's) plus @p tier_count dedicated ones above them, create
 *        every engine, and start the threads for cores 1..cores-1.
 *
 * Must run BEFORE the caller queues its entry task and BEFORE any engine
 * runs (the bus tables' written-once invariant; the group's quorum). The
 * caller's thread is left UNBOUND (re-attach core 0 afterwards, as after
 * velo_extern_tier_boot). Core 0's engine is `cluster->engines[0]`: the
 * caller runs it (velo_engine_run) and it returns when the program ends.
 *
 * @p cores 0 or 1 boots the single-core shape (the tier beside
 * core 0, no group, `engines[0]` = the one engine velo_lang_vm_run creates;
 * the ordering differences from an inline boot are named in vm.c's "THE
 * BOOT" comment). A requested cluster that cannot boot fails the run
 * (false, everything torn back down, @p cluster zeroed, the reason
 * logged) — the extern tier's no-silent-degrade rule.
 */
VELO_MUST_CHECK bool velo_lang_cluster_boot(velo_lang_cluster_t *cluster,
                                            velo_scheduler_t *core0,
                                            uint32_t cores,
                                            uint32_t tier_count);

/**
 * @brief The staged end of the run, after core 0's engine has returned:
 *        join cores 1..cores-1 (they ended with core 0 at the group's
 *        detection; a core still running — core 0 left by a stop request
 *        — is asked to stop first), then the tier's staged shutdown, then
 *        free every engine (core 0's included), the extra schedulers and
 *        the group. Leaves the caller's core-0 scheduler alive for the
 *        caller to destroy. No-op (0) on a zeroed cluster.
 * @return the CLUSTER deadlock count: the parked tasks the
 *         termination group's members abandoned at its detection
 *         (velo_termination_abandoned, read after every member's thread
 *         joined) — 0 single-core (see velo_lang_cluster_settle_deadlock),
 *         0 when the run was stopped rather than drained, and 0 unless
 *         the settle call found the entry still parked — PLUS the parked
 *         count of a deadlock the group finalized (@c finalized).
 */
uint32_t velo_lang_cluster_shutdown_join(velo_lang_cluster_t *cluster);

/**
 * @brief Name the run's ENTRY task @p entry (borrowed) — after the boot,
 *        before core 0's engine runs. The NO-RECEIVER RULE
 *        reads it: when the run is quiescent with its entry
 *        still parked, the request calls still QUEUED on the channels
 *        this run armed that no live task may still receive on are FAILED
 *        — or, when there are none, every queued call (the coarse
 *        fallback) — (velo_chan_quiesce_drop; the asker faults exactly as
 *        at a close)
 *        and the run goes on — at the termination group's detection
 *        (cores > 1, its quiescence hook) or in
 *        velo_lang_cluster_settle_deadlock (one core). Only a run with
 *        nothing left to fail is the deadlock below. NULL-safe.
 */
void velo_lang_cluster_set_entry(velo_lang_cluster_t *cluster,
                                 velo_task_header_t *entry);

/**
 * @brief THE DEADLOCK, after core 0's engine has returned and
 *        before velo_lang_cluster_shutdown_join: if the run ended with the
 *        ENTRY task @p entry still parked (its sched_state BLOCKED or
 *        BLOCKED_RECEIVE — every wake rewrites it to READY) and nobody asked
 *        it to stop, the program deadlocked: no task can run and nothing can
 *        wake one (a single core's idle exit is taken only then: no timer,
 *        no I/O waiter, no extern job in flight). The ENTRY is the test, not
 *        "anything parked": a program whose `main` returned is finished,
 *        whatever helper task a binding left parked behind it. Records the
 *        verdict for the join (@c entry_stuck).
 *        Single-core: FINALIZE it rather than abandon it — TERMINATE
 *        @p entry (velo_task_terminate_local) and run core 0's engine
 *        again, so the entry's own cleanup cancels and joins its whole task
 *        tree (every parked task reaches its terminate label and releases
 *        what it owns), exactly the path a Domain cancellation takes. The
 *        re-run engine reads as driverless for its duration (`driven` is
 *        set only at create), so a `ps` report request fast-fails then —
 *        harmless for a lang run. Returns the parked count found on core 0,
 *        at least 1 once the entry is stuck (0: no deadlock, nothing done).
 *        A cluster (cores > 1) only records the verdict and returns 0: it
 *        FINALIZED the deadlock at the group's quiescence instead (the
 *        quiescence hook queues a task on the entry's home core that
 *        terminates it there, once; the group ends after the entry's
 *        cleanup drained the tree), and its count is
 *        velo_lang_cluster_shutdown_join's. A cleanup that itself
 *        deadlocks ends the group with its tasks abandoned.
 *        Single-core, FIRST the no-receiver rule (see
 *        velo_lang_cluster_set_entry): while the stuck run has queued
 *        request calls to fail, fail them and run core 0's engine again;
 *        only a run still stuck after that is a deadlock.
 */
uint32_t velo_lang_cluster_settle_deadlock(velo_lang_cluster_t *cluster,
                                           velo_task_header_t *entry);

/**
 * @brief Where the NEXT remote-safe child goes: the
 *        ordinary scheduler a `velo__nursery_spawn_on` call should name.
 *
 * NULL — "the current scheduler", i.e. the historical local spawn — when
 * no cluster is booted or it has one core, so the single-core path never
 * changes. Otherwise round-robin over the ordinary cores [0, cores),
 * starting one past the spawner's own core and advancing a PER-THREAD
 * cursor (no lock; deterministic given the spawn order on that thread;
 * the spawner's own core takes its share like any other). Least-loaded
 * placement by `ready_count` is a later policy (S6).
 *
 * Only on a scheduler thread of the booted cluster (a spawner's home).
 */
velo_scheduler_t *velo_lang_cluster_place(void);

/**
 * @brief The BOOTED cluster's ordinary core count (what placement reads):
 *        0 or 1 when no multi-core cluster runs. Any thread.
 */
uint32_t velo_lang_cluster_booted_cores(void);

/**
 * @brief The ordinary scheduler of core @p k of the booted cluster, or NULL
 *        when @p k is past the booted cores. Any thread of the run.
 */
velo_scheduler_t *velo_lang_cluster_sched_at(uint32_t k);

#endif /* VELO_CORE_LANG_CLUSTER_H */
