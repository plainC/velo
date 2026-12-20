/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file termination_engine.h
 * @brief The ENGINE half of termination detection: the
 *        member-side passive protocol and the detector.
 *
 * @internal Private to the core layer — engine.c drives it, termination.c
 * implements it. The public half (create/add/notify/done) is
 * velo/termination.h; the algorithm and its proof sketch are in
 * docs/scheduler-scale.md ("Q3 amended").
 *
 * Every function here takes a MEMBER scheduler (term_member != NULL) and
 * runs on that member's own engine thread, except where noted.
 */

#ifndef VELO_CORE_TERMINATION_ENGINE_H
#define VELO_CORE_TERMINATION_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h"

/**
 * @brief The member's POSTED count, read FIRST by a member about to sleep
 *        or go passive — every wake source is re-checked AFTER this load,
 *        and the value is what the sleep and the passive record compare
 *        against.
 * @param member A member scheduler.
 * @return The posted count (seq_cst load).
 */
uint64_t velo_termination_posted(velo_scheduler_t *member);

/**
 * @brief Enter the PASSIVE state having observed every event up to
 *        @p seen (a value from @ref velo_termination_posted taken BEFORE the
 *        member's last emptiness check).
 * @param member A member scheduler, currently active.
 * @param seen   The posted count the emptiness check covered.
 * @return true if this member was the LAST to go passive (every member is
 *         passive now) — the caller then runs @ref velo_termination_detect.
 */
bool velo_termination_enter_passive(velo_scheduler_t *member, uint64_t seen);

/**
 * @brief Leave the passive state (woken; about to look for work again).
 * @param member A member scheduler, currently passive.
 */
void velo_termination_leave_passive(velo_scheduler_t *member);

/**
 * @brief Withdraw a member whose engine loop is stopping WITHOUT detection
 *        (a shutdown request): it counts as passive forever and its posted
 *        counter is not compared — events posted to a stopped engine
 *        are lost by the stop itself. If it was the last active member,
 *        runs detection so the rest of the group can still end.
 * @param member A member scheduler (passive or active).
 */
void velo_termination_retire(velo_scheduler_t *member);

/**
 * @brief The two-pass quiescence check over every member of @p member's
 *        group; on success, marks the group DONE and wakes every member.
 *        Safe to run concurrently from several members (it only reads
 *        member state; marking done is idempotent).
 * @param member Any member of the group (its group is checked).
 * @return true if the group is (now) terminated.
 */
bool velo_termination_detect(velo_scheduler_t *member);

/**
 * @brief Note that @p member's engine has seen a global stop. Until every
 *        member has, a sleeping peer's tasks are still unswept.
 * @param member A member scheduler.
 */
void velo_termination_stop_enter(velo_scheduler_t *member);

/**
 * @brief Under a global stop: has every member seen the stop, with all of
 *        them passive and nothing in flight at one instant? No hook runs and
 *        no foreign-producer hold counts, unlike @ref velo_termination_detect:
 *        a stop ends a run whatever its deadlock verdict or its holders. Once
 *        true it stays true, since no member is left to run a task, so a
 *        member may leave on it without waking the others.
 * @param member A member scheduler, passive.
 * @return true when the group has settled, or has terminated.
 */
bool velo_termination_stop_settled(const velo_scheduler_t *member);

/**
 * @brief Park the member on its private wake until an event is posted
 *        beyond @p seen, the group terminates, or @p timeout_ns elapses
 *        (UINT64_MAX = no timeout). Spurious returns are allowed; the
 *        caller re-checks. The caller handles QSBR offline/online.
 * @param member     A member scheduler.
 * @param seen       The posted count the caller's last emptiness check
 *                   covered.
 * @param timeout_ns Upper bound on the wait, UINT64_MAX for none.
 */
void velo_termination_sleep(velo_scheduler_t *member, uint64_t seen,
                            uint64_t timeout_ns);

/**
 * @brief Is @p member's group terminated? (@ref velo_termination_done on
 *        the member's group.)
 * @param member A member scheduler.
 * @return true once detected.
 */
bool velo_termination_member_done(const velo_scheduler_t *member);

/**
 * @brief Record @p parked tasks abandoned by @p member at termination (the
 *        deadlock diagnostic's total, see @ref velo_termination_abandoned).
 * @param member A member scheduler.
 * @param parked Its parked-task count at exit.
 */
void velo_termination_note_abandoned(velo_scheduler_t *member, uint32_t parked);

/**
 * @brief Clear the group's back-pointer to @p member's scheduler — called by
 *        velo_scheduler_destroy so a group that outlives its schedulers
 *        never touches freed memory.
 * @param member A member scheduler being destroyed.
 */
void velo_termination_detach(velo_scheduler_t *member);

#endif /* VELO_CORE_TERMINATION_ENGINE_H */
