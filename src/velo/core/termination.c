/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file termination.c
 * @brief Cluster-wide termination detection for pairless schedulers.
 *
 * The algorithm, its proof sketch and every policy choice (DEC-449-*) are in
 * docs/scheduler-scale.md, "Q3 amended". This file holds the mechanism only:
 * per-member counters and state, the two-pass detector, and the per-member
 * wake (a private mutex/cond pair from velo/core/sync.h — portable, so the
 * Windows arm is the same code).
 *
 * MEMORY ORDER: every access to the protocol's atomics is seq_cst. The
 * producer/sleeper handshake is a Dekker pair (producer: RMW posted, load
 * sleeping; sleeper: store sleeping, load posted) that needs a single total
 * order, and the detector's correctness argument is phrased over one too.
 * The only HOT access is the producer's RMW on the target's own posted line,
 * which on x86 is the same locked instruction at any order.
 */

#include "velo/termination.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/core/sync.h"
#include "velo/core/termination_engine.h"
#include "velo/foreign_producer.h"
#include "velo/offload.h"     /* velo_offload_barrier */
#include "velo/stop_signal.h" /* velo_stop_signal_listening */
#include "velo/types.h"

/* state = (generation << 2) | TERM_RETIRED | TERM_PASSIVE. The generation
 * advances on EVERY transition the owner makes, so two reads of the same
 * value prove no transition happened between them. */
#define TERM_PASSIVE 1ull
#define TERM_RETIRED 2ull
#define TERM_GEN_SHIFT 2

/**
 * One member's slice of the protocol. `posted` is written by any producer
 * thread and is the one hot field, so a cache line of padding follows it
 * (calloc guarantees less than line alignment, so `posted` may straddle two
 * lines — the neighbours on either side are padding, never another hot
 * field: a performance property only); the
 * rest is written only by the owner (or, for `sched`, at setup/teardown).
 */
typedef struct velo_termination_member {
    /** Cross-thread events published for this member (any producer). */
    _Atomic uint64_t posted;
    char pad_posted[VELO_CACHE_LINE_SIZE - sizeof(uint64_t)];
    /** (generation << 2) | RETIRED | PASSIVE — owner-written. */
    _Atomic uint64_t state;
    /** The posted count the owner's last emptiness check covered —
     * meaningful while PASSIVE; owner-written before `state`. */
    _Atomic uint64_t seen;
    /** 1 while the owner is (about to be) blocked on `cond`. */
    atomic_int sleeping;
    /** Set once this member's engine has seen a global stop. */
    atomic_bool stopping;
    velo_mutex_t *mutex;
    velo_cond_t *cond;
    /** The member scheduler, or NULL once it was destroyed. */
    velo_scheduler_t *sched;
    struct velo_termination *group;
    char pad_tail[VELO_CACHE_LINE_SIZE];
} velo_termination_member_t;

struct velo_termination {
    uint32_t capacity;
    /** Members enrolled — the detector's quorum. Written only before any
     * member's engine thread starts. */
    uint32_t count;
    /** Members currently passive (retired ones included) — a FILTER that
     * picks which transition runs the detector, never part of the proof. */
    _Atomic uint32_t passive;
    /** Set once by a successful detection; never cleared. */
    atomic_bool done;
    /** Parked tasks the members abandoned at termination. */
    _Atomic uint32_t abandoned;
    /** The quiescence hook (velo_termination_set_quiesce_hook) and the
     * mutex that runs it once per quiescence; NULL = none. Written before
     * any member starts. */
    bool (*quiesce_hook)(void *ctx);
    void *quiesce_ctx;
    velo_mutex_t *quiesce_mutex;
    velo_termination_member_t *members;
};

velo_termination_t *
velo_termination_create(uint32_t capacity)
{
    if (capacity == 0) {
        return NULL;
    }
    velo_termination_t *group = calloc(1, sizeof(*group));
    if (group == NULL) {
        return NULL;
    }
    group->members = calloc(capacity, sizeof(*group->members));
    if (group->members == NULL) {
        free(group);
        return NULL;
    }
    group->capacity = capacity;
    return group;
}

void
velo_termination_destroy(velo_termination_t *group)
{
    if (group == NULL) {
        return;
    }
    for (uint32_t i = 0; i < group->count; i++) {
        velo_termination_member_t *m = &group->members[i];
        if (m->sched != NULL) {
            m->sched->term_member = NULL; /* outlived by its scheduler */
        }
    }
    /* An offload helper wakes a member under the pool lock: once the barrier
     * returns, none still holds a member read before the clear above. */
    velo_offload_barrier();
    for (uint32_t i = 0; i < group->count; i++) {
        velo_cond_destroy(group->members[i].cond);
        velo_mutex_destroy(group->members[i].mutex);
    }
    velo_mutex_destroy(group->quiesce_mutex);
    free(group->members);
    free(group);
}

bool
velo_termination_set_quiesce_hook(velo_termination_t *group,
                                  bool (*hook)(void *ctx), void *ctx)
{
    if (group == NULL) {
        return false;
    }
    if (hook != NULL && group->quiesce_mutex == NULL) {
        group->quiesce_mutex = velo_mutex_create();
        if (group->quiesce_mutex == NULL) {
            group->quiesce_hook = NULL;
            return false;
        }
    }
    group->quiesce_hook = hook;
    group->quiesce_ctx = ctx;
    return true;
}

bool
velo_termination_add(velo_termination_t *group, velo_scheduler_t *scheduler)
{
    if (group == NULL || scheduler == NULL || group->count >= group->capacity ||
        scheduler->term_member != NULL ||
        scheduler->global_sync_mutex != NULL ||
        scheduler->global_work_cond != NULL) {
        return false;
    }
    velo_termination_member_t *m = &group->members[group->count];
    m->mutex = velo_mutex_create();
    m->cond = velo_cond_create();
    if (m->mutex == NULL || m->cond == NULL) {
        velo_cond_destroy(m->cond);
        velo_mutex_destroy(m->mutex);
        m->mutex = NULL;
        m->cond = NULL;
        return false;
    }
    /* posted / seen / sleeping start at 0 and state at generation 0,
     * ACTIVE — calloc'd in create, and a refused add above leaves the slot
     * untouched. No engine thread can see the slot before this returns. */
    m->sched = scheduler;
    m->group = group;
    scheduler->term_member = m;
    group->count++;
    return true;
}

void
velo_termination_notify(velo_scheduler_t *target)
{
    if (target == NULL) {
        return;
    }
    velo_termination_member_t *m = target->term_member;
    if (m == NULL) {
        return;
    }
    /* Count AFTER the caller's publish (the contract), then the Dekker
     * half: if the owner's `sleeping` store precedes this load in the total
     * order, its posted re-check may have run before our RMW, so it may be
     * waiting — signal under its mutex (it holds the mutex from that store
     * until the wait releases it, so the signal cannot slip in between).
     * Otherwise its re-check sees our RMW and it never waits. */
    atomic_fetch_add(&m->posted, 1);
    if (atomic_load(&m->sleeping) != 0) {
        velo_mutex_lock(m->mutex);
        velo_cond_signal(m->cond);
        velo_mutex_unlock(m->mutex);
    }
}

bool
velo_termination_done(const velo_termination_t *group)
{
    return group != NULL && atomic_load(&group->done);
}

uint32_t
velo_termination_abandoned(const velo_termination_t *group)
{
    return group != NULL ? atomic_load(&group->abandoned) : 0u;
}

/* ---- the engine half (termination_engine.h) ------------------------------ */

uint64_t
velo_termination_posted(velo_scheduler_t *member)
{
    return atomic_load(&member->term_member->posted);
}

bool
velo_termination_enter_passive(velo_scheduler_t *member, uint64_t seen)
{
    velo_termination_member_t *m = member->term_member;
    uint64_t st = atomic_load(&m->state);
    /* `seen` before `state`: a detector that reads this passive state reads
     * the matching seen (and re-reads state after to reject a newer one). */
    atomic_store(&m->seen, seen);
    uint64_t gen = (st >> TERM_GEN_SHIFT) + 1u;
    atomic_store(&m->state, (gen << TERM_GEN_SHIFT) | TERM_PASSIVE);
    uint32_t now = atomic_fetch_add(&m->group->passive, 1) + 1u;
    return now == m->group->count;
}

void
velo_termination_leave_passive(velo_scheduler_t *member)
{
    velo_termination_member_t *m = member->term_member;
    uint64_t st = atomic_load(&m->state);
    uint64_t gen = (st >> TERM_GEN_SHIFT) + 1u;
    atomic_store(&m->state, gen << TERM_GEN_SHIFT);
    atomic_fetch_sub(&m->group->passive, 1);
}

void
velo_termination_retire(velo_scheduler_t *member)
{
    velo_termination_member_t *m = member->term_member;
    uint64_t st = atomic_load(&m->state);
    if ((st & TERM_RETIRED) != 0) {
        return;
    }
    uint64_t gen = (st >> TERM_GEN_SHIFT) + 1u;
    atomic_store(&m->state,
                 (gen << TERM_GEN_SHIFT) | TERM_RETIRED | TERM_PASSIVE);
    if ((st & TERM_PASSIVE) == 0) {
        uint32_t now = atomic_fetch_add(&m->group->passive, 1) + 1u;
        if (now == m->group->count) {
            (void)velo_termination_detect(member);
        }
    }
}

/* One pass over every member: false at the first non-passive one, else the
 * generation sum. PASS 2 additionally requires posted == seen for every
 * member still taking events, read between two loads of an UNCHANGED state
 * (a member that re-entered passive between the reads would hand us a
 * newer `seen` than the state we summed). */
static bool
termination_pass(const velo_termination_t *group, bool second, uint64_t *sum)
{
    uint64_t total = 0;
    for (uint32_t i = 0; i < group->count; i++) {
        velo_termination_member_t *m = &group->members[i];
        uint64_t st = atomic_load(&m->state);
        if ((st & TERM_PASSIVE) == 0) {
            return false;
        }
        if (second && (st & TERM_RETIRED) == 0) {
            uint64_t seen = atomic_load(&m->seen);
            uint64_t posted = atomic_load(&m->posted);
            if (posted != seen || atomic_load(&m->state) != st) {
                return false;
            }
        }
        total += st >> TERM_GEN_SHIFT;
    }
    *sum = total;
    return true;
}

/* The two passes (see velo_termination_detect). */
static bool
termination_quiescent(const velo_termination_t *group)
{
    uint64_t sum1 = 0;
    uint64_t sum2 = 0;
    return termination_pass(group, false, &sum1) &&
           termination_pass(group, true, &sum2) && sum1 == sum2;
}

void
velo_termination_stop_enter(velo_scheduler_t *member)
{
    atomic_store(&member->term_member->stopping, true);
}

bool
velo_termination_stop_settled(const velo_scheduler_t *member)
{
    const velo_termination_t *group = member->term_member->group;
    if (atomic_load(&group->done)) {
        return true;
    }
    for (uint32_t i = 0; i < group->count; i++) {
        const velo_termination_member_t *m = &group->members[i];
        if (!atomic_load(&m->stopping) &&
            (atomic_load(&m->state) & TERM_RETIRED) == 0) {
            return false;
        }
    }
    return termination_quiescent(group);
}

/* THE QUIESCENCE HOOK. Under the hook mutex, so ONE detector
 * runs it per quiescence: a second detector that proved the same instant
 * waits here and RE-PROVES quiescence before running it — the first hook's
 * wakes have advanced posted past seen, so the re-proof fails and it
 * returns without running the hook on a group that is live again. True =
 * the hook made progress: every member is notified (a wake the hook issued
 * on the detecting member's own home queues inline and counts no event, so
 * without the notify that member would sleep beside a ready task). */
static bool
termination_run_hook(velo_termination_t *group)
{
    /* NEVER ON A STOP PATH: a retired member (a stop request) runs no more
     * tasks, so a wake the hook homed on it would be lost — the group ends
     * as before instead. */
    for (uint32_t i = 0; i < group->count; i++) {
        if ((atomic_load(&group->members[i].state) & TERM_RETIRED) != 0) {
            return false;
        }
    }
    velo_mutex_lock(group->quiesce_mutex);
    bool progressed = false;
    if (!atomic_load(&group->done)) {
        if (!termination_quiescent(group)) {
            progressed = true; /* live again: not ours to end */
        } else if (group->quiesce_hook(group->quiesce_ctx)) {
            progressed = true;
            for (uint32_t i = 0; i < group->count; i++) {
                velo_termination_member_t *m = &group->members[i];
                if (m->sched != NULL) {
                    velo_termination_notify(m->sched);
                }
            }
        }
    }
    velo_mutex_unlock(group->quiesce_mutex);
    return progressed;
}

bool
velo_termination_detect(velo_scheduler_t *member)
{
    velo_termination_t *group = member->term_member->group;
    if (atomic_load(&group->done)) {
        return true;
    }
    /* A stop ends the group through velo_termination_stop_settled and the
     * retires: a member that missed the flag and went passive beside peers
     * already stopping must not end it before that member has swept. */
    for (uint32_t i = 0; i < group->count; i++) {
        const velo_termination_member_t *m = &group->members[i];
        if (atomic_load(&m->stopping) &&
            (atomic_load(&m->state) & TERM_RETIRED) == 0) {
            return false;
        }
    }
    /* Generations only grow, so equal SUMS mean every member's generation
     * is unchanged: each was continuously passive from its pass-1 read to
     * its pass-2 read, an interval that contains the instant between the
     * passes. Proof that nothing was in flight at that instant: the doc. */
    if (!termination_quiescent(group)) {
        return false;
    }
    /* A FOREIGN-PRODUCER HOLD makes the group non-quiescent (a non-member
     * thread may still send). The release notifies no one, so wake ONE live
     * member: its passive sleep returns, it polls the hold from the engine's
     * idle arm and re-runs this detector after the release. The detecting
     * member when it is live; on the stop path (a retiring detector) the
     * first live member instead, or the exiting engine would take the only
     * poller with it. With every member retired nobody can poll: end. */
    if (velo_foreign_producer_holds() > 0) {
        if ((atomic_load(&member->term_member->state) & TERM_RETIRED) == 0) {
            velo_termination_notify(member);
            return false;
        }
        for (uint32_t i = 0; i < group->count; i++) {
            velo_termination_member_t *m = &group->members[i];
            if ((atomic_load(&m->state) & TERM_RETIRED) == 0 &&
                m->sched != NULL) {
                velo_termination_notify(m->sched);
                return false;
            }
        }
    }
    /* A CTRL-C LISTENER keeps the group open with no poll: the watcher's send
     * resolves a parked receiver's future, whose remote wake notifies that
     * receiver's member. A stop clears it (velo_stop_signal_listening). */
    if (velo_stop_signal_listening()) {
        return false;
    }
    if (group->quiesce_hook != NULL && termination_run_hook(group)) {
        return false;
    }
    atomic_store(&group->done, true);
    /* Wake every member. Under each member's mutex, so a member between its
     * `done` check and its wait cannot miss it (it holds the mutex across
     * both); unconditional — this runs once per group. */
    for (uint32_t i = 0; i < group->count; i++) {
        velo_termination_member_t *m = &group->members[i];
        velo_mutex_lock(m->mutex);
        velo_cond_signal(m->cond);
        velo_mutex_unlock(m->mutex);
    }
    return true;
}

void
velo_termination_sleep(velo_scheduler_t *member, uint64_t seen,
                       uint64_t timeout_ns)
{
    velo_termination_member_t *m = member->term_member;
    velo_mutex_lock(m->mutex);
    atomic_store(&m->sleeping, 1);
    /* The Dekker re-check (see velo_termination_notify) plus `done`, both
     * under the mutex every waker takes before it signals. */
    if (atomic_load(&m->posted) == seen && !atomic_load(&m->group->done)) {
        if (timeout_ns == UINT64_MAX) {
            velo_cond_wait(m->cond, m->mutex);
        } else {
            velo_cond_timedwait(m->cond, m->mutex, timeout_ns);
        }
    }
    atomic_store(&m->sleeping, 0);
    velo_mutex_unlock(m->mutex);
}

bool
velo_termination_member_done(const velo_scheduler_t *member)
{
    return atomic_load(&member->term_member->group->done);
}

void
velo_termination_note_abandoned(velo_scheduler_t *member, uint32_t parked)
{
    atomic_fetch_add(&member->term_member->group->abandoned, parked);
}

void
velo_termination_detach(velo_scheduler_t *member)
{
    if (member->term_member != NULL) {
        member->term_member->sched = NULL;
        member->term_member = NULL;
        velo_offload_barrier(); /* as in velo_termination_destroy */
    }
}
