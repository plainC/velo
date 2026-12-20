/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file qsbr.h
 * @brief Quiescent-state-based reclamation (QSBR) for safe deferred frees.
 *
 * QSBR lets a writer free memory that lock-free readers may still be
 * traversing, without locks or per-read fences. It exploits the fact that a
 * cooperative reader periodically reaches a point where it holds no shared
 * pointers — a *quiescent state* (in Velo, a task yield / scheduler tick
 * boundary). Once every participant has passed through a quiescent state after
 * an object was unlinked, no reader can still reference it, so it is safe to
 * free.
 *
 * ### Two pieces
 * 1. A process-global **participant registry** indexed by scheduler id. Each
 *    reader/owner thread announces its quiescent states here; this state is
 *    shared across all data structures, so a thread announces quiescence once
 *    per cycle rather than once per structure.
 * 2. A **reclamation domain** (@ref velo_qsbr_domain_t): a single-owner limbo
 *    list of deferred frees. A data structure retires displaced nodes into its
 *    domain and periodically reclaims the ones whose grace period has elapsed.
 *
 * ### Contracts
 * - Registry calls for a given @p id come from that participant's own thread,
 *   at quiescent points.
 * - All calls on a single @ref velo_qsbr_domain_t come from one thread at a
 *   time: its owner (typically the structure's writer / its GC task), or
 *   callers serialized by a lock. The registry, by
 *   contrast, is safe to call concurrently across distinct ids.
 * - A participant must NOT hold any domain-protected pointer across a call to
 *   @ref velo_qsbr_quiescent (that is what makes the announcement meaningful).
 * - A reclaimer holds no protected pointer while it frees: a record is freed
 *   only after its grace period, and its free function must not keep any
 *   protected pointer past its return. That is what lets
 *   @ref velo_qsbr_reclaim_quiescent report quiescence between batches.
 *
 * ### Bounded reclaim
 * No reclaim call frees more than its bound. An unbounded call that frees a
 * long eligible prefix without reporting quiescence stalls every other
 * participant's grace period, and their limbo, retired meanwhile, comes due
 * in one longer call: a convoy that grows each round when frees are costly.
 * A reclaimer that keeps up with a heavy retire rate either calls
 * @ref velo_qsbr_reclaim_quiescent with a larger bound, or checks
 * @ref velo_qsbr_over_high_water and reclaims before retiring more.
 */
#ifndef VELO_QSBR_H
#define VELO_QSBR_H

#include <stdbool.h>
#include <stddef.h>

/* -------------------------------------------------------------------------- */
/*                          PARTICIPANT REGISTRY */
/* -------------------------------------------------------------------------- */

/**
 * @brief Brings participant @p id online at the current epoch.
 *
 * Until online, a participant is excluded from grace-period detection. Call at
 * a quiescent point (the caller holds no protected pointers). Out-of-range ids
 * are ignored.
 *
 * @param id Scheduler id in [0, VELO_CONFIG_MAX_SCHEDULERS) (defined in
 *           velo/config.h). Out-of-range ids are ignored.
 */
void velo_qsbr_online(unsigned id);

/**
 * @brief Takes participant @p id offline.
 *
 * An offline participant does not hold back reclamation. Call only at a
 * quiescent point. Out-of-range ids are ignored.
 *
 * @param id Scheduler id.
 */
void velo_qsbr_offline(unsigned id);

/**
 * @brief Announces that participant @p id currently holds no protected
 * pointers.
 *
 * This is the quiescent-state report that lets retired objects become
 * reclaimable. Out-of-range ids are ignored.
 *
 * @param id Scheduler id.
 */
void velo_qsbr_quiescent(unsigned id);

/* -------------------------------------------------------------------------- */
/*                            RECLAMATION DOMAIN */
/* -------------------------------------------------------------------------- */

/** @brief Most records one @ref velo_qsbr_reclaim call frees, and the batch
 *  between two quiescent reports in @ref velo_qsbr_reclaim_quiescent. */
#define VELO_QSBR_RECLAIM_BATCH 2048u

/** @brief Pending count at which @ref velo_qsbr_over_high_water answers true:
 *  the limbo depth past which a writer should reclaim before retiring more. */
#define VELO_QSBR_PENDING_HIGH 65536u

/** @brief Deferred-free callback applied to a retired pointer. */
typedef void (*velo_qsbr_free_fn)(void *ptr);

/** @brief Opaque single-owner limbo list of deferred frees. */
typedef struct velo_qsbr_domain velo_qsbr_domain_t;

/**
 * @brief Allocates an empty reclamation domain.
 * @return New domain (caller owns; release with @ref velo_qsbr_domain_destroy),
 *         or NULL on allocation failure.
 */
velo_qsbr_domain_t *velo_qsbr_domain_create(void);

/**
 * @brief Frees the domain and immediately runs every pending deferred free.
 *
 * Call only once no reader or writer is still using the protected structure
 * (e.g. at shutdown), since it bypasses grace-period detection. No-op if NULL.
 *
 * @param domain Domain to destroy.
 */
void velo_qsbr_domain_destroy(velo_qsbr_domain_t *domain);

/**
 * @brief Destroys a domain whose records other participants may still read.
 *
 * For an owner torn down while other threads may still hold pointers to what
 * it retired (a scheduler destroyed while other schedulers still read a trie
 * it wrote). Frees every record whose grace period has elapsed, counting
 * every online participant but @p self; the domain and the rest go to a
 * process-wide ORPHAN list, freed by a later call of this function or of
 * @ref velo_qsbr_orphans_reclaim once their grace periods elapse. With no
 * participant but @p self online, everything is freed now. Safe to call from
 * several threads at once (the orphan list is locked); a free function run
 * here must not call either function. Orphans still pending at exit (a
 * participant stayed online) are held, not leaked: never free them while a
 * participant may still be reading. No-op if NULL.
 *
 * @param domain Domain to destroy; the caller must not use it again.
 * @param self   The calling thread's participant id, left out of the grace
 *               check (it holds no protected pointer here), or an
 *               out-of-range id to count every participant.
 */
void velo_qsbr_domain_destroy_deferred(velo_qsbr_domain_t *domain,
                                       unsigned self);

/**
 * @brief Frees the orphaned records whose grace period has elapsed.
 *
 * @param self As for @ref velo_qsbr_domain_destroy_deferred.
 * @return Records freed.
 */
size_t velo_qsbr_orphans_reclaim(unsigned self);

/** @brief Orphaned records not yet freed (a snapshot). */
size_t velo_qsbr_orphans_pending(void);

/**
 * @brief Reserves room for @p extra additional retirements.
 *
 * After a successful call the next @p extra @ref velo_qsbr_retire calls cannot
 * fail on allocation. Lets a caller move the only failure point of a write
 * ahead of the irreversible step, so retirement after a commit is infallible.
 *
 * @param domain Owner domain. Returns false if NULL.
 * @param extra  Number of additional retirements to guarantee capacity for.
 * @return true on success, false on allocation failure.
 */
bool velo_qsbr_reserve(velo_qsbr_domain_t *domain, size_t extra);

/**
 * @brief Defers freeing @p ptr until its grace period elapses.
 *
 * The pointer is stamped with the current epoch and parked; it is released by a
 * later reclaim (or by @ref velo_qsbr_domain_destroy) once every
 * online participant has gone quiescent since this call.
 *
 * @p ptr must already be unreachable for a reader that loads after this call:
 * unlinked by a store sequenced before it.
 *
 * @param domain  Owner domain.
 * @param ptr     Pointer to hand to @p free_fn later (may be NULL: ignored).
 * @param free_fn Callback that releases @p ptr. Required.
 * @return 0 on success, negative on allocation failure (the object is NOT
 *         retired and the caller still owns it).
 */
int velo_qsbr_retire(velo_qsbr_domain_t *domain, void *ptr,
                     velo_qsbr_free_fn free_fn);

/**
 * @brief Frees one bounded batch of retired objects whose grace period has
 * elapsed.
 *
 * Advances the global epoch, then releases, oldest first, at most
 * @ref VELO_QSBR_RECLAIM_BATCH objects retired strictly before the oldest
 * epoch any online participant might still be observing. It reports no
 * quiescence, so it is legal anywhere on the owner thread. Called from inside
 * a free function of the same domain it frees nothing.
 *
 * @param domain Owner domain. Returns 0 if NULL.
 * @return Number of objects freed (at most @ref VELO_QSBR_RECLAIM_BATCH).
 */
size_t velo_qsbr_reclaim(velo_qsbr_domain_t *domain);

/**
 * @brief Frees up to @p max eligible objects in batches, reporting participant
 * @p id quiescent at the start of each batch.
 *
 * Each batch opens a new epoch, reports @p id quiescent at it, and frees at
 * most @ref VELO_QSBR_RECLAIM_BATCH objects. The report between batches lets
 * every other participant's grace period advance while this caller frees, so
 * a long reclaim does not stall them; the report after the epoch opens means
 * the caller's own slot never holds back what it retired before the call.
 * Stops early once a batch finds no more eligible objects.
 *
 * The caller must be at a quiescent point for @p id for the whole call: the
 * same precondition as @ref velo_qsbr_quiescent (it holds no protected
 * pointer). Called from inside a free function of the same domain it frees
 * nothing.
 *
 * @param domain Owner domain. Returns 0 if NULL.
 * @param id     The calling thread's participant (scheduler) id.
 * @param max    Most objects to free in this call.
 * @return Number of objects freed (at most @p max).
 */
size_t velo_qsbr_reclaim_quiescent(velo_qsbr_domain_t *domain, unsigned id,
                                   size_t max);

/**
 * @brief Returns the number of retired-but-not-yet-reclaimed objects.
 * @param domain Domain to inspect. Returns 0 if NULL.
 */
size_t velo_qsbr_pending(const velo_qsbr_domain_t *domain);

/**
 * @brief Frees an EMPTY domain's record array; the next retire or reserve
 *        grows it again.
 *
 * Lets an owner that retires in bursts (a trie written by a thread with no
 * scheduler) give the array back between them. A no-op while any object is
 * pending, and when called from inside a free function of the same domain.
 *
 * @param domain Domain to trim. NULL is a no-op.
 */
void velo_qsbr_trim(velo_qsbr_domain_t *domain);

/**
 * @brief Returns how many records the domain's array holds room for.
 * @param domain Domain to inspect. Returns 0 if NULL, before the first
 *               retire or reserve, and after @ref velo_qsbr_trim until the
 *               next one.
 */
size_t velo_qsbr_capacity(const velo_qsbr_domain_t *domain);

/**
 * @brief Reports whether the limbo is at or over @ref VELO_QSBR_PENDING_HIGH.
 *
 * The backpressure query: a writer that sees true reclaims (a bounded call)
 * before it retires more. Retire never reclaims by itself.
 *
 * @param domain Domain to inspect. Returns false if NULL.
 */
bool velo_qsbr_over_high_water(const velo_qsbr_domain_t *domain);

#endif /* VELO_QSBR_H */
