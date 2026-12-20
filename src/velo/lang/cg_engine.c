/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/cg_engine.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* the boot-refusal stderr report (a host may have no log stream) */

#include "velo/core/cpu_topology.h" /* VELO_CPU_AFFINITY */
#include "velo/core/extern_tier.h"  /* velo_extern_tier_count_from_env */
#include "velo/core/lang_cluster.h" /* the --cores boot */
#include "velo/engine.h"
#include "velo/lang/fault_print.h" /* velo_lang_fault_print */
#include "velo/lang/faultmsg.h"    /* the deadlock report */
#include "velo/scheduler.h"
#include "velo/task.h"          /* velo_task_settle_set_proved */
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/text_out.h"
#include "velo/timer.h" /* the VELO_VIRTUAL_TIME switch */
#include "velo/types.h"

velo_scheduler_t *
velo_cg_place(void)
{
    return velo_lang_cluster_place();
}

velo_error_code_t
velo_cg_run_task(struct velo_task_header *task)
{
    /* Drive on an engine, not a bare scheduler: only the engine's tick loop
     * drains the timer heap, which is what wakes a `sleep`-parked task.
     *
     * THE BOOT is velo_lang_vm_run's (vm.c, "THE BOOT"):
     * VELO_CORES ordinary schedulers — this one at id 0, driven by THIS
     * thread; the rest on their own threads in one termination group —
     * with the dedicated-scheduler tier (Q3b) above them. An emitted
     * native binary has no velo CLI, so both counts come from their one
     * env spelling, parsed in core (velo_lang_cluster_cores_from_env,
     * velo_extern_tier_count_from_env); the emitted main() parses no
     * option. Unset = 1 core and no tier = the historical single-core
     * engine, the same create call with the same arguments (the
     * cluster's single-core arm), so parity stays byte-identical.
     *
     * NO SYNC PAIR, EVER. Single-core and tier-less there is nothing to
     * wake ("sync configured == multicore", velo_scheduler_queue_task);
     * beside a tier core 0 stays PAIRLESS (its idle drain-exit is the
     * run's termination; the tier's pair must be the only live pair
     * group); with VELO_CORES > 1 the ordinary cores are pairless members
     * of a termination group (velo/termination.h). lang_cluster.c owns
     * that cross-reference.
     *
     * A REQUESTED cluster or tier that fails to boot FAILS the run, and
     * the refusal is reported on STDERR HERE, not only via VELO_FATAL: an
     * --emit-lib library's host may configure no log stream, so a log call
     * in the boot may be silently discarded — the review measured a failed
     * 100-scheduler tier printing the calloc'd zero result with exit 0, a
     * silent wrong answer. */
    velo_scheduler_t *sched = velo_scheduler_create();
    uint32_t cores_req = sched != NULL ? velo_lang_cluster_cores_from_env() : 1;
    /* VELO_VIRTUAL_TIME is --virtual-time's spelling here; it runs one core
     * (the boot clamps), said as the CLI says it. */
    if (velo_clock_virtual_from_env()) {
        velo_clock_set_virtual(true);
        if (cores_req > 1) {
            velo_text_printf(stderr,
                             "velo runtime: virtual time runs the program on "
                             "one core (VELO_CORES=%u ignored)\n",
                             cores_req);
            cores_req = 1;
        }
    }
    uint32_t tier_req = sched != NULL ? velo_extern_tier_count_from_env() : 0;
    velo_cpu_affinity_set(velo_cpu_affinity_from_env());
    velo_lang_cluster_t cluster = {0}; /* zeroed: the join below is a no-op
                                          when no scheduler could be made */
    bool boot_ok = sched != NULL &&
                   velo_lang_cluster_boot(&cluster, sched, cores_req, tier_req);
    if (sched != NULL && !boot_ok) {
        velo_text_printf(
            stderr,
            "velo runtime: engine boot failed (%u cores requested via "
            "VELO_CORES, %u dedicated schedulers via "
            "VELO_EXTERN_SCHEDULERS)\n",
            cores_req, tier_req);
    }
    velo_engine_t *engine = NULL;
    if (boot_ok) {
        velo_worker_attach(sched);
        /* Core 0's engine, created by the boot with the cluster's domains
         * (single-core tier-less: the historical velo_engine_create(sched,
         * 1, 0); otherwise routing = the whole cluster, steal domain = the
         * ordinary cores, or 1 beside a bare tier). */
        engine = cluster.engines[0];
    }
    uint32_t deadlocked = 0;
    if (engine != NULL) {
        /* The no-receiver rule's entry test. */
        velo_lang_cluster_set_entry(&cluster, task);
        velo_scheduler_queue_task(sched, task);
        /* Returns at the program's end: the single core's idle exit, or
         * the termination group's detection with VELO_CORES > 1. */
        velo_engine_run(engine);
        /* THE DEADLOCK, single-core: cancel the entry and
         * drain its tree (velo_lang_vm_run's twin). */
        deadlocked = velo_lang_cluster_settle_deadlock(&cluster, task);
    }
    /* Joins cores 1..N-1 and the tier, then frees every engine (core 0's
     * included) — before core 0's scheduler dies (bus-lane peers). The
     * return is the cluster's deadlock count. */
    deadlocked += velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(sched);
    /* The run's tasks are all released: its settle proof ends here. */
    velo_task_settle_set_proved(NULL, 0);
    if (engine != NULL && deadlocked > 0) {
        /* REPORTED HERE, like the boot refusal above (a host may have no
         * log stream), through the renderer main_lang.c uses for the VM's
         * position-less fault, so tools/parity.sh's
         * fault-line comparison compares one function's output. The driver
         * exits 1 without reading the (unfinished) entry's result. */
        velo_lang_fault_print(stderr, NULL, 0, 0,
                              velo_lang_fault_text(VELO_LANG_FAULT_DEADLOCK));
        return VELO_ERROR_LANG_DEADLOCK;
    }
    /* On failure the caller's task was never queued and stays the
     * caller's to destroy (codegen_driver.c does). A boot refusal is
     * NOT out-of-memory — the driver's check needs a return that reads
     * honestly (the stderr line above carries the detail). */
    if (engine != NULL) {
        return VELO_SUCCESS;
    }
    return sched == NULL ? VELO_ERROR_OUT_OF_MEMORY : VELO_ERROR_GENERIC;
}
