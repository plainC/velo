/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ptrie_gc.h
 * @brief The scheduler's cooperative QSBR garbage-collection task.
 *
 * One per scheduler: it reclaims the scheduler's GC limbo
 * (@ref velo_scheduler_gc_domain), where every trie written on that
 * scheduler retires its displaced nodes. The first such retire starts one
 * (@ref velo_ptrie_gc_wake); a task may also be queued by hand, and a second
 * one on the same scheduler ends at once.
 *
 * Each run is one bounded pass (@ref VELO_PTRIE_GC_PASS_MAX frees, reporting
 * the scheduler quiescent between batches), then:
 * - it freed some and nodes remain (more may clear soon, or the pass hit
 *   its bound): it yields;
 * - the limbo is empty: it PARKS until a retire on its own scheduler wakes it
 *   (@ref velo_ptrie_gc_wake), so an idle scheduler spends no slice on it;
 * - nodes remain but none has cleared: it sleeps, the fallback for a grace
 *   period that ends on another scheduler, from @ref VELO_PTRIE_GC_RETRY_MS
 *   doubling to @ref VELO_PTRIE_GC_RETRY_MAX_MS while nothing clears; past
 *   that it parks as if empty, so a participant that never quiesces cannot
 *   keep a timer armed and hold a lone engine from its idle exit. The next
 *   retire wakes it; any pass that frees resets the backoff.
 *
 * Its wake park is no deadlock: velo_scheduler_parked_counts leaves it out.
 * It is still a future waiter to velo_scheduler_has_future_waiters, so a
 * pairless core holding it naps on the extern-job hold while another core's
 * job runs, rather than exiting at once: a CPU cost only.
 *
 * Both parks are existing registrations (a future await, a timer): TERMINATE
 * cancels them and the scheduler's finalizers drop them. The task drains
 * nothing at shutdown: velo_scheduler_destroy drains the limbo.
 *
 * The task is defined in its own header so the core trie (@ref ptrie.h) stays
 * free of the task/scheduler dependency.
 */
#ifndef VELO_COLLECTIONS_PTRIE_GC_H
#define VELO_COLLECTIONS_PTRIE_GC_H

#include <stddef.h>
#include <stdint.h>

#include "velo/qsbr.h" /* uses: VELO_QSBR_RECLAIM_BATCH */
#include "velo/task.h"
#include "velo/types.h" /* uses: velo_scheduler_t */

/** @brief Task discriminator stamped into the GC task's @c header.type. */
#define VELO_PTRIE_GC_TASK_TYPE 0x47 /* 'G' */

/** @brief Most frees in one GC pass: four reclaim batches, a few hundred
 *  microseconds of glibc frees, so a pass never holds the scheduler long. */
#define VELO_PTRIE_GC_PASS_MAX ((size_t)4 * VELO_QSBR_RECLAIM_BATCH)

/** @brief The first timer retry while nodes wait on another grace period. */
#define VELO_PTRIE_GC_RETRY_MS 1u

/** @brief The longest timer retry; the backoff parks rather than exceed it
 *  (1 + 2 + ... + 32 = 63 ms of retries without progress). */
#define VELO_PTRIE_GC_RETRY_MAX_MS 32u

/**
 * @struct velo_ptrie_gc_task_t
 * @brief Embeddable cooperative reclamation task for one scheduler.
 *
 * Embeds @ref velo_task_header_t as its first member so the scheduler can drive
 * it polymorphically.
 */
typedef struct {
    velo_task_header_t header; /* MUST be first member */
    velo_scheduler_t *home;    /* the scheduler it reclaims for; set on claim */
    uint64_t passes;           /* reclaim passes run; a parked GC adds none */
    uint32_t retry_ms;         /* the last timer retry, 0 after progress */
} velo_ptrie_gc_task_t;

/**
 * @brief Initialises (does not allocate) a GC task.
 *
 * The caller owns @p task's storage (embed or stack-allocate it). Queue it on
 * the scheduler whose limbo it is to reclaim.
 *
 * @param task GC task to initialise. No-op if NULL.
 */
void velo_ptrie_gc_task_init(velo_ptrie_gc_task_t *task);

/**
 * @brief Call after retiring into @ref velo_scheduler_gc_domain: wakes the
 *        owned scheduler's GC task, first starting one if it has none.
 *
 * A started task is allocated and queued on the owned scheduler, which owns
 * it from then on (it ends at TERMINATE or teardown, and is freed with its
 * last reference). A failed allocation starts nothing; the next call tries
 * again, and writer backpressure still bounds the limbo meanwhile. No-op with
 * no owned scheduler. Owner thread only, like the domain.
 */
void velo_ptrie_gc_wake(void);

#endif /* VELO_COLLECTIONS_PTRIE_GC_H */
