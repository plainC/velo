/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file extern_tier.h
 * @brief Dedicated-scheduler tier for a single-core host boot (Q3b).
 *
 * The @extern runtime declarations dispatch complex and
 * never-returning externs to DEDICATED schedulers, and both .velo
 * execution paths boot their own single-core engine without ever calling
 * run_cluster — so velo_extern_pool_init never ran for the programs
 * @extern actually lives in (S5 prerequisite 2, docs/scheduler-scale.md).
 * This module is the seam that closes that: it boots `count` dedicated
 * schedulers NEXT TO a caller-owned core-0 scheduler, on their own OS
 * threads, with
 *
 *  - every bus table (core 0's included) sized to `1 + count`, so
 *    cross-core dispatch between the host and the tier works;
 *  - the Q3a lifetime split: the dedicated schedulers share ONE sync
 *    pair and PARK when idle (core 0 stays PAIRLESS on purpose — its
 *    idle drain-exit is what terminates a lang run, and the tier's pair
 *    must be the only live pair group when velo_scheduler_wake_all
 *    runs);
 *  - the free pool primed with the dedicated ids
 *    (velo_extern_pool_init(1, count)).
 *
 * The v1 seam is scoped to a FRESH single-engine process (the `velo
 * prog.velo` VM path and an emitted native binary): core 0 must hold
 * scheduler id 0 and the dedicated ids must land contiguously at
 * 1..count — both checked loudly at boot, not assumed. A host whose id
 * space is already populated (the in-process shell eval) gets no tier;
 * that is prerequisite 3's story. The same boot also sits
 * above N ordinary hosts (velo_extern_tier_boot_above: hosts at 0..N-1,
 * the tier at N..N+count-1, the pool primed with (N, count)) — the
 * `--cores N` lang cluster of velo/core/lang_cluster.h; the one-host call
 * is that with N = 1.
 *
 * Teardown mirrors run_cluster's STAGED join: the caller runs its own
 * engine to completion first, then velo_extern_tier_shutdown_join
 * requests global shutdown, joins the tier threads, and frees
 * everything including the pool. The same Q3a honesty note applies —
 * work already dispatched to a dedicated scheduler is NOT drained at
 * shutdown — and S6 inherits TWO OPEN OBLIGATIONS this tier does NOT
 * solve (review-verified against the engine, not prose):
 *
 *  1. KEEP-ALIVE: a pairless core 0 with an empty ready queue, no
 *     timer and no IO exits IDLE even while a task is parked on a
 *     future — velo_scheduler_has_future_waiters gates only the poll,
 *     never the idle exit. A caller parked on a completion future does
 *     NOT hold its engine alive today.
 *  2. THE RETURN WAKE: velo_scheduler_queue_task's cross-thread wake
 *     (cond broadcast + IO wakeup signal) fires only when the TARGET
 *     holds a sync pair — a tier thread re-queueing the caller onto
 *     pairless core 0 wakes nothing.
 *
 * Both are inert in Q3b (nothing dispatches yet); S6's dispatch design
 * must solve both, not cite this header as having done so.
 *
 * A `count` of 0 makes both calls no-ops, so a tier-less boot is
 * byte-identical to the historical single-core boot.
 */

#ifndef VELO_CORE_EXTERN_TIER_H
#define VELO_CORE_EXTERN_TIER_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/macros.h" /* VELO_MUST_CHECK */
#include "velo/types.h"

struct velo_engine;

/** The tier's bookkeeping, embedded by the booting host. Zeroed by a
 * count-0 or failed boot; all pointers owned by the tier. */
typedef struct velo_extern_tier {
    uint32_t count; /**< dedicated schedulers booted; 0 = tier absent */
    uint32_t base;  /**< first dedicated id = the host count (1 for the
                         single-core boot; N for a `--cores N` lang
                         cluster); the tier holds
                         [base, base + count) */
    uint32_t total; /**< cluster size incl. the hosts (base + count); 0
                         when absent — the host then keeps its historical
                         single-core engine shape */
    velo_scheduler_t **scheds;    /**< [count] dedicated schedulers */
    struct velo_engine **engines; /**< [count] their engines (domain 0) */
    velo_thread_t *threads;       /**< [count] their runner threads */
    velo_mutex_t *mutex;          /**< the shared sync pair (Q3a hold) */
    velo_cond_t *cond;
} velo_extern_tier_t;

/**
 * @brief Process-wide tier size for the VM boot, set by the executable.
 *
 * The `velo` CLI threads --extern-schedulers here (run_lang_file) before
 * velo_lang_run_vm boots; defaults to 0 (no tier), so an embedded VM run
 * — the shell's eval session in particular — never boots one and never
 * reaches the global-shutdown request in the teardown. An emitted native
 * binary has no velo CLI and reads VELO_EXTERN_SCHEDULERS instead (@ref
 * velo_extern_tier_count_from_env).
 */
void velo_extern_tier_set_count(uint32_t count);

/** @brief The configured tier size (see velo_extern_tier_set_count). */
uint32_t velo_extern_tier_count(void);

/**
 * @brief The one spelling of the VELO_EXTERN_SCHEDULERS env contract.
 *
 * For hosts without a velo CLI (an emitted native binary's
 * velo_cg_run_task). Unset/empty/non-numeric reads as 0; the value is
 * clamped to the boot's own ceiling (count + core 0 must fit
 * VELO_CONFIG_MAX_SCHEDULERS).
 */
uint32_t velo_extern_tier_count_from_env(void);

/**
 * @brief Boot `count` dedicated schedulers beside @p core0.
 *
 * Must run BEFORE the host creates its own engine (the host sizes that
 * engine's routing domain from tier->total) and before any tier thread
 * could be raced — the bus tables' written-once invariant. Leaves the
 * calling thread UNBOUND (the host re-attaches core0; each tier runner
 * binds itself in velo_engine_run).
 *
 * NULL-safe on @p tier (returns false), like _shutdown_join.
 *
 * @return true on success (count 0 included — @p tier zeroed); false on
 * any failure, with everything partially built torn back down, @p tier
 * zeroed, and the reason logged (NOTE an --emit-lib library's host may
 * have no log stream — velo_cg_run_task reports the refusal on stderr
 * itself). A false return leaves the host exactly
 * where a tier-less boot starts — it may proceed single-core or fail;
 * the lang boots FAIL, because silently dropping a requested tier would
 * turn an S6 dispatch into an inline call.
 */
VELO_MUST_CHECK bool velo_extern_tier_boot(velo_extern_tier_t *tier,
                                           velo_scheduler_t *core0,
                                           uint32_t count);

/**
 * @brief @ref velo_extern_tier_boot above @p host_count ORDINARY schedulers
 *        instead of one.
 *
 * @p hosts[i] must hold scheduler id @p i (the v1 contiguity contract,
 * widened from "core 0 holds id 0" and checked the same loud way); the tier
 * lands at ids [host_count, host_count + count), every host's bus table is
 * sized to the whole cluster, and the pool is primed with
 * velo_extern_pool_init(host_count, count). The hosts are NOT given the
 * tier's sync pair (the lang cluster enrols them in a termination group
 * instead, velo/termination.h). Everything else — count 0, failure
 * posture, the staged shutdown — is velo_extern_tier_boot's.
 * velo_extern_tier_boot(tier, core0, count) IS this call with one host.
 */
VELO_MUST_CHECK bool velo_extern_tier_boot_above(velo_extern_tier_t *tier,
                                                 velo_scheduler_t *const *hosts,
                                                 uint32_t host_count,
                                                 uint32_t count);

/**
 * @brief Staged shutdown: request global shutdown, join, free (pool
 * included). No-op when the tier is absent. The process-global shutdown
 * flag stays set afterwards (velo_init resets it) — acceptable only
 * because a tier boots in a fresh single-run process by contract.
 */
void velo_extern_tier_shutdown_join(velo_extern_tier_t *tier);

#endif /* VELO_CORE_EXTERN_TIER_H */
