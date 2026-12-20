/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file termination.h
 * @brief Cluster-wide termination detection for PAIRLESS schedulers
 *        (design: docs/scheduler-scale.md, "Q3 amended").
 *
 * A TERMINATION GROUP is a set of pairless ("ordinary") schedulers that end
 * TOGETHER: an idle member does not exit on its own — it PARKS (passive)
 * on a private per-scheduler wake, and every member's engine loop returns
 * only once the whole group is provably quiescent: every member passive,
 * every cross-thread event posted to a member observed by it. Before this,
 * an idle ordinary core clean-exited after its backoff ladder, and a message
 * that arrived later for a task parked on it was silently lost (the #449
 * strand: 33/50 trials of a 10k-round-trip ping-pong).
 *
 * The algorithm is a shared-memory variant of Mattern's counting method
 * with a two-pass all-passive check; the proof sketch lives in the design
 * doc. In one paragraph: every producer that publishes cross-thread work for
 * a member bumps that member's POSTED counter AFTER the publish
 * (@ref velo_termination_notify); a member going passive first loads its
 * posted count, then re-checks every wake source, then records what it saw;
 * a detector reads every member's (passive, generation) state twice and
 * requires, in the second pass, posted == seen for each — equal generation
 * sums prove each member was continuously passive across a common instant,
 * and posted == seen proves no event was in flight at that instant.
 *
 * DEADLOCK POLICY: a quiescent group whose members still hold PARKED tasks
 * (a mailbox receive or a future await nothing can complete) terminates
 * too — never a hang — and each such member logs one warning naming its
 * parked-task count; the total is readable through
 * @ref velo_termination_abandoned so the embedder owns the exit policy.
 *
 * NOT MEMBERS, by design: a scheduler with a sync pair (the dedicated
 * extern tier parks on its pair and is shut down by the staged join), and
 * any thread that is not a member's engine. A NON-MEMBER producer's events
 * are still counted, but the group cannot see it as busy: work a foreign
 * thread is about to post can be outrun by termination (the "obligation 1"
 * class). Such a producer takes a FOREIGN-PRODUCER HOLD
 * (foreign_producer.h): while one is held the detector refuses to declare
 * the group quiescent.
 *
 * A member must stay PAIRLESS: give it no sync pair after adding it either
 * (velo_scheduler_set_sync asserts this in Debug).
 *
 * Lifecycle: create, add every member BEFORE any member's engine thread
 * starts, run, join every member's thread, then destroy (before or after the
 * member schedulers — either order detaches cleanly).
 */

#ifndef VELO_TERMINATION_H
#define VELO_TERMINATION_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h"

/** Opaque termination group (see the file comment). */
typedef struct velo_termination velo_termination_t;

/**
 * @brief Allocate an empty termination group with room for @p capacity
 *        members.
 * @param capacity Maximum number of members (at least 1).
 * @return The group (caller owns it; @ref velo_termination_destroy), or NULL
 *         on allocation failure or a zero capacity.
 */
velo_termination_t *velo_termination_create(uint32_t capacity);

/**
 * @brief Release a termination group. NULL-safe.
 *
 * Call only once no member engine is running. A member scheduler still alive
 * is detached (its next engine reverts to the historical pairless exit).
 * @param group The group to free.
 */
void velo_termination_destroy(velo_termination_t *group);

/**
 * @brief Make @p scheduler a member of @p group.
 *
 * Must run before ANY member's engine thread starts (the member count is
 * the detector's quorum and is read without a lock). Refused for a
 * scheduler that holds a sync pair (it parks on its pair and never takes
 * the pairless arm this replaces), one that is already a member of some
 * group, or a full group.
 * @param group     The group.
 * @param scheduler The pairless scheduler to enrol.
 * @return true on success, false if refused.
 */
bool velo_termination_add(velo_termination_t *group,
                          velo_scheduler_t *scheduler);

/**
 * @brief Give @p group a QUIESCENCE HOOK: a last word before termination.
 *
 * When the detector proves the group quiescent it calls @p hook (on the
 * detecting member's thread, once per quiescence — a second detector of
 * the same instant re-proves quiescence first and so never runs it after a
 * wake); a hook that returns true has made progress possible (it woke
 * tasks: it failed calls nobody can receive), so the group is
 * NOT terminated and every member is notified to look again. false = the
 * group terminates as before. NEVER on a stop path: once any member has
 * retired (a stop request) the hook is skipped and the group ends as
 * before (a wake homed on a stopped member would be lost). Set before any
 * member's engine starts.
 * @param group The group.
 * @param hook  The hook, or NULL to clear.
 * @param ctx   Passed to @p hook.
 * @return false on allocation failure (the group then has no hook).
 */
bool velo_termination_set_quiesce_hook(velo_termination_t *group,
                                       bool (*hook)(void *ctx), void *ctx);

/**
 * @brief Count one cross-thread event published for @p target and wake it
 *        if it is parked passive.
 *
 * THE PRODUCER HALF of the protocol. Call it AFTER the event is visible to
 * the target (bus tail released, task linked, future state stamped, flag
 * set) — counting before the publish lets a member record the count and
 * then miss the event. Called by the runtime's own cross-thread paths
 * (velo_task_send / velo_task_signal across cores, a foreign-thread
 * velo_scheduler_queue_task, a remote future resolve, a report request, the
 * shutdown and DEFERRED-reopen wakes); an embedder that wakes a member by
 * some other channel calls it too. No-op for a non-member, so it costs one
 * pointer test there. A spurious call is harmless (the member re-checks and
 * re-parks).
 * @param target The scheduler the event was published for; NULL-safe.
 */
void velo_termination_notify(velo_scheduler_t *target);

/**
 * @brief Has @p group been detected quiescent?
 *
 * Once true it stays true: every member's engine loop is returning (or has
 * returned) VELO_ENGINE_IDLE.
 * @param group The group; NULL reads false.
 * @return true once termination has been detected.
 */
bool velo_termination_done(const velo_termination_t *group);

/**
 * @brief Parked tasks the members abandoned when the group terminated.
 *
 * The deadlock count: tasks still parked on a mailbox receive or a future
 * await when quiescence was detected (nothing could ever wake them). 0 for a
 * clean drain. Complete once every member's engine thread has been joined.
 * @param group The group; NULL reads 0.
 * @return The total over all members.
 */
uint32_t velo_termination_abandoned(const velo_termination_t *group);

#endif /* VELO_TERMINATION_H */
