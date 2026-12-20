/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file extern_tier.c
 * @brief Dedicated-scheduler tier beside a single-core host boot (Q3b).
 *
 * See extern_tier.h for the contract. The boot mirrors run_cluster_impl's
 * dedicated half step for step (schedulers -> bus tables -> sync pair ->
 * engines -> pool -> threads), and the teardown mirrors its staged join —
 * one behavior per concern, two hosts (run_cluster keeps its own copy
 * because its ordinary half is interleaved with the same steps; the
 * SHAPES are shared via the Q3a primitives: velo_scheduler_set_sync,
 * velo_engine_set_steal_domain, velo_engine_request_global_shutdown).
 */

#include "velo/core/extern_tier.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/decimal.h"
#include "velo/engine.h"
#include "velo/extern_pool.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"
#include "velo/utils/log.h"

/* Written once by the executable before the run, read by the VM boot;
 * plain (not atomic) because both ends are the main thread. */
static uint32_t g_extern_tier_count;

/* What a noreturn tier thread still runs on (engine, scheduler, the shared
 * pair), held in a process-lifetime list: the thread parked inside its C call
 * is the only other owner, and a stack scan is not a reliable proof of
 * reachability. The leak is deliberate and stays reachable. */
typedef struct tier_leak {
    struct tier_leak *next;
    struct velo_engine *engine;
    velo_scheduler_t *sched;
    velo_mutex_t *mutex;
    velo_cond_t *cond;
} tier_leak_t;

static _Atomic(tier_leak_t *) g_tier_leaks;

static void
tier_leak_hold(struct velo_engine *engine, velo_scheduler_t *sched,
               velo_mutex_t *mutex, velo_cond_t *cond)
{
    tier_leak_t *n = malloc(sizeof *n);
    if (n == NULL) {
        return;
    }
    n->engine = engine;
    n->sched = sched;
    n->mutex = mutex;
    n->cond = cond;
    n->next = atomic_load_explicit(&g_tier_leaks, memory_order_relaxed);
    while (!atomic_compare_exchange_weak_explicit(&g_tier_leaks, &n->next, n,
                                                  memory_order_release,
                                                  memory_order_relaxed)) {
    }
}

void
velo_extern_tier_set_count(uint32_t count)
{
    g_extern_tier_count = count;
}

uint32_t
velo_extern_tier_count(void)
{
    return g_extern_tier_count;
}

uint32_t
velo_extern_tier_count_from_env(void)
{
    /* Plain libc getenv, NOT velo_os_getenv: that wrapper lives in
     * velo_lib and this file is velo_core — the upward reach fails to
     * link by design (the layer enforcement broke this file's first
     * draft on test_lang_codegen's link line). */
    const char *raw = getenv("VELO_EXTERN_SCHEDULERS");
    if (raw == NULL || raw[0] == '\0') {
        return 0;
    }
    /* A leading '-' gets its own message; the digits-only parse refuses it,
     * '+' and blanks, as the CLI does. */
    if (raw[0] == '-') {
        VELO_WARNING("VELO_EXTERN_SCHEDULERS=\"%s\" is negative; "
                     "booting no dedicated schedulers",
                     raw);
        return 0;
    }
    uint32_t parsed = 0;
    if (!velo_parse_decimal(raw, &parsed)) {
        VELO_WARNING("VELO_EXTERN_SCHEDULERS=\"%s\" is not a number; "
                     "booting no dedicated schedulers",
                     raw);
        return 0;
    }
    unsigned long v = parsed;
    if (v > VELO_CONFIG_MAX_SCHEDULERS - 1u) {
        VELO_WARNING("VELO_EXTERN_SCHEDULERS=%lu clamped to %u "
                     "(core 0 + tier must fit %u schedulers)",
                     v, VELO_CONFIG_MAX_SCHEDULERS - 1u,
                     VELO_CONFIG_MAX_SCHEDULERS);
        v = VELO_CONFIG_MAX_SCHEDULERS - 1u;
    }
    return (uint32_t)v;
}

static void *
tier_thread_main(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    return NULL;
}

/* Free everything @p tier holds, joining any threads already spawned.
 * Safe on every partial-boot state (calloc'd arrays; creation order is
 * the field order). */
static void
tier_teardown(velo_extern_tier_t *tier, uint32_t n_scheds, uint32_t n_engines,
              uint32_t n_threads, bool pool_live)
{
    bool any_noreturn = false;
    if (n_threads > 0) {
        velo_engine_request_global_shutdown();
        for (uint32_t i = 0; i < n_threads; i++) {
            if (velo_extern_pool_id_noreturn(tier->base + i)) {
                /* A runtime="noreturn" extern holds this thread inside a
                 * C call that BY DECLARATION never returns — joining it
                 * would hang the teardown forever. The thread dies with
                 * the process: a DELIBERATE leak, the same posture as the
                 * async-terminate give-up edge. Its engine, its
                 * scheduler and the shared pair are leaked with it below,
                 * so a MISLABELED symbol that returns runs those against
                 * live memory, logs, and parks. The extern DESCRIPTOR
                 * the job reads (and its libffi cache + dlopen handle)
                 * is program-owned: the VM RETAINS that program when a
                 * run claimed a noreturn id (vm.c's
                 * run_vm_teardown, keyed on
                 * velo_extern_pool_noreturn_claims). */
                any_noreturn = true;
                continue;
            }
            (void)velo_thread_join(&tier->threads[i]);
        }
        for (uint32_t i = 0; i < n_threads; i++) {
            if (velo_extern_pool_id_noreturn(tier->base + i)) {
                tier_leak_hold(i < n_engines ? tier->engines[i] : NULL,
                               i < n_scheds ? tier->scheds[i] : NULL,
                               tier->mutex, tier->cond);
            }
        }
        if (!any_noreturn) {
            /* The request above targeted THIS tier's engines, now
             * joined — clear it, or every later engine in the process
             * idle-exits with a zeroed result read as success
             * (Q-TIER-RESIDUE; found by the free= pin, which is the
             * regression pin, running AFTER the tier case). The
             * noreturn path keeps the flag: those leaked engines'
             * posture — run against live memory, log, park — was
             * reviewed WITH shutdown pending. "The process is exiting
             * anyway" is an ASSUMPTION there, not an invariant (an
             * embedding could run a noreturn extern and continue) —
             * recorded in docs/scheduler-scale.md's residue notes. */
            velo_engine_clear_global_shutdown();
        }
    }
    for (uint32_t i = 0; i < n_engines; i++) {
        if (velo_extern_pool_id_noreturn(tier->base + i)) {
            continue; /* leaked with its thread (see above) */
        }
        velo_engine_destroy(tier->engines[i]);
    }
    for (uint32_t i = 0; i < n_scheds; i++) {
        if (velo_extern_pool_id_noreturn(tier->base + i)) {
            continue; /* leaked with its thread (see above) */
        }
        velo_scheduler_destroy(tier->scheds[i]);
    }
    if (!any_noreturn) {
        velo_cond_destroy(tier->cond);
        velo_mutex_destroy(tier->mutex);
    } /* else: the pair is shared with a leaked thread's scheduler */
    if (pool_live) {
        velo_extern_pool_fini();
    }
    free(tier->threads);
    free((void *)tier->engines);
    free((void *)tier->scheds);
    memset(tier, 0, sizeof(*tier));
}

bool
velo_extern_tier_boot(velo_extern_tier_t *tier, velo_scheduler_t *core0,
                      uint32_t count)
{
    return velo_extern_tier_boot_above(tier, &core0, 1, count);
}

bool
velo_extern_tier_boot_above(velo_extern_tier_t *tier,
                            velo_scheduler_t *const *hosts, uint32_t host_count,
                            uint32_t count)
{
    if (tier == NULL) {
        return false; /* same NULL posture as _shutdown_join */
    }
    memset(tier, 0, sizeof(*tier));
    /* The id the tier starts at, set BEFORE any teardown can run: every
     * tier_teardown arm asks the pool about `base + i`. */
    tier->base = host_count;
    if (count == 0) {
        return true;
    }
    if (hosts == NULL || host_count == 0) {
        VELO_FATAL("extern tier: no host scheduler");
        return false;
    }
    if (host_count >= VELO_CONFIG_MAX_SCHEDULERS ||
        count > VELO_CONFIG_MAX_SCHEDULERS - host_count) {
        VELO_FATAL("extern tier: %u dedicated schedulers + %u host core(s) "
                   "exceed the %u-scheduler ceiling",
                   count, host_count, VELO_CONFIG_MAX_SCHEDULERS);
        return false;
    }
    /* The v1 seam is a FRESH process: the hosts at ids 0..host_count-1
     * (one host at id 0 for the single-core boot), the tier landing
     * contiguously above them (the pool and the bus lanes are both
     * indexed by scheduler id). Checked, not assumed — a populated id
     * space (the shell's eval session) must fail loudly here rather than
     * prime the pool with wrong ids. */
    for (uint32_t i = 0; i < host_count; i++) {
        if (hosts[i] == NULL) {
            VELO_FATAL("extern tier: host scheduler %u is NULL", i);
            return false;
        }
        if ((uint32_t)hosts[i]->header.task_id != i) {
            VELO_FATAL("extern tier: host scheduler holds id %u, not %u — a "
                       "dedicated tier boots only in a fresh process whose "
                       "hosts hold the first ids (see extern_tier.h)",
                       (uint32_t)hosts[i]->header.task_id, i);
            return false;
        }
    }

    uint32_t total = host_count + count;
    tier->scheds = (velo_scheduler_t **)calloc(count, sizeof(*tier->scheds));
    tier->engines =
        (struct velo_engine **)calloc(count, sizeof(*tier->engines));
    tier->threads = calloc(count, sizeof(*tier->threads));
    if (tier->scheds == NULL || tier->engines == NULL ||
        tier->threads == NULL) {
        VELO_FATAL("extern tier: bookkeeping allocation failed");
        tier_teardown(tier, 0, 0, 0, false);
        return false;
    }

    uint32_t n_scheds = 0;
    for (uint32_t i = 0; i < count; i++) {
        tier->scheds[i] = velo_scheduler_create();
        if (tier->scheds[i] == NULL) {
            VELO_FATAL("extern tier: dedicated scheduler %u creation "
                       "failed (id space full or out of memory)",
                       host_count + i);
            tier_teardown(tier, n_scheds, 0, 0, false);
            return false;
        }
        n_scheds++;
        velo_worker_attach(tier->scheds[i]);
        if ((uint32_t)tier->scheds[i]->header.task_id != host_count + i) {
            VELO_FATAL("extern tier: dedicated scheduler landed at id %u, "
                       "expected %u (non-contiguous id space)",
                       (uint32_t)tier->scheds[i]->header.task_id,
                       host_count + i);
            tier_teardown(tier, n_scheds, 0, 0, false);
            return false;
        }
    }
    /* The attach loop above populates the registry; this thread runs
     * none of these schedulers (each runner binds itself in
     * velo_engine_run, run_cluster's own idiom). The HOST re-attaches
     * its core0 after this returns. */
    velo_worker_unbind();

    /* Bus tables sized BEFORE any tier thread exists (the written-once
     * invariant) — every host's included, or host->tier dispatch would be
     * refused while tier->host worked. */
    for (uint32_t i = 0; i < host_count; i++) {
        if (!velo_scheduler_set_cluster_size(hosts[i], total)) {
            VELO_FATAL("extern tier: host bus-table sizing failed");
            tier_teardown(tier, n_scheds, 0, 0, false);
            return false;
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!velo_scheduler_set_cluster_size(tier->scheds[i], total)) {
            VELO_FATAL("extern tier: bus-table sizing failed for "
                       "dedicated scheduler %u",
                       host_count + i);
            tier_teardown(tier, n_scheds, 0, 0, false);
            return false;
        }
    }

    /* The Q3a hold: one shared pair on the DEDICATED schedulers only
     * (the hosts stay pairless — a single host's idle drain-exit, or a
     * lang cluster's termination group, is the host run's termination,
     * and this pair must be the sole live pair group for
     * velo_scheduler_wake_all's anchor). */
    tier->mutex = velo_mutex_create();
    tier->cond = velo_cond_create();
    if (tier->mutex == NULL || tier->cond == NULL) {
        VELO_FATAL("extern tier: sync-pair allocation failed");
        tier_teardown(tier, n_scheds, 0, 0, false);
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        velo_scheduler_set_sync(tier->scheds[i], tier->mutex, tier->cond);
    }

    uint32_t n_engines = 0;
    for (uint32_t i = 0; i < count; i++) {
        tier->engines[i] =
            velo_engine_create(tier->scheds[i], total, host_count + i);
        if (tier->engines[i] == NULL) {
            VELO_FATAL("extern tier: engine %u creation failed",
                       host_count + i);
            tier_teardown(tier, n_scheds, n_engines, 0, false);
            return false;
        }
        n_engines++;
        /* Dedicated: never steals — dispatched jobs are its only work. */
        velo_engine_set_steal_domain(tier->engines[i], 0);
    }

    if (!velo_extern_pool_init(host_count, count)) {
        VELO_FATAL("extern tier: pool init failed (already initialised?)");
        tier_teardown(tier, n_scheds, n_engines, 0, false);
        return false;
    }

    uint32_t n_threads = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (velo_thread_spawn_sized(&tier->threads[i], tier_thread_main,
                                    tier->engines[i],
                                    VELO_CONFIG_SCHEDULER_STACK_BYTES) != 0) {
            VELO_FATAL("extern tier: thread spawn failed for dedicated "
                       "scheduler %u (the realistic refusal: thread or "
                       "memory limits)",
                       host_count + i);
            tier_teardown(tier, n_scheds, n_engines, n_threads, true);
            return false;
        }
        n_threads++;
    }

    tier->count = count;
    tier->total = total;
    /* The system row's discrimination line (review: a row matching only
     * the program's output certified NOTHING about the wiring — a
     * neutered set_count stayed green). INFO tier so --log-level info
     * surfaces it without touching a quiet run. */
    VELO_INFO("extern tier: booted %u dedicated schedulers", count);
    return true;
}

void
velo_extern_tier_shutdown_join(velo_extern_tier_t *tier)
{
    if (tier == NULL || tier->count == 0) {
        return;
    }
    /* The staged join's dedicated half (Q3a): the host's own engine has
     * already drained and returned, so nothing can ORIGINATE a dispatch;
     * already-dispatched work is not drained (the S6 completion-join
     * obligation — see extern_tier.h). */
    tier_teardown(tier, tier->count, tier->count, tier->count, true);
}
