/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file nursery.c
 * @brief Structured concurrency primitive: spawn child tasks and join them.
 *
 * See nursery.h for the model. Built entirely on existing primitives: the task
 * registry and messaging (for cooperative, payload-carrying completions), the
 * completion credit (task_pipeline.h velo_credit_*: the atomic per-nursery
 * counters a child's terminal path bumps from any core),
 * reference counting (for fire-and-forget child ownership), and the scheduler
 * ready queue.
 */

#include "velo/nursery.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/macros.h"
#include "velo/mailbox.h"
#include "velo/memory_budget.h"
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/session.h"
#include "velo/stop_signal.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h" /* the owner's and a child's budget */
#include "velo/types.h"
#include "velo/utils/log.h"

/* Remove `nursery` from the chain rooted at `head`, if it is on it. BY POINTER,
 * walking the chain, rather than popping the head: scopes normally close
 * innermost-first, but a `terminate:` path finis whatever it holds in whatever
 * order it holds it, and an unlink that assumed LIFO would corrupt the chain
 * for the scopes that remain.
 *
 * Reads nothing THROUGH `nursery` until it has been found on the chain, so it
 * is safe to call on a nursery whose own fields are still garbage — which is
 * what lets velo_nursery_init use it as a re-init guard. Not finding it is a
 * no-op (a hand-built nursery was never pushed). */
static void
velo_nursery_stack_unlink_from(struct velo_nursery **head,
                               velo_nursery_t *nursery)
{
    struct velo_nursery **slot = head;
    while (*slot != NULL) {
        if (*slot == nursery) {
            *slot = nursery->enclosing;
            return;
        }
        slot = &(*slot)->enclosing;
    }
}

void
velo_nursery_init(velo_nursery_t *nursery, velo_task_header_t *owner)
{
    if (!nursery || !owner) {
        return;
    }

    /* Children address the parent by its registry index. ACQUIRE it rather than
     * registering: an owner may hold SEVERAL nurseries at once (a task with
     * nested `with Domain()` scopes), and they share one index, so they must
     * share its lifetime. Acquire reuses an existing registration and counts
     * this holder; the matching release is in velo_nursery_fini.
     *
     * Before the count (backlog #62), the INNER scope's fini unregistered the
     * owner while the OUTER scope was still live, so a child reporting late
     * found a NULL slot and could not deliver at all — measured in
     * tests/integration/test_nursery_stack.c. */
    int idx = velo_task_registration_acquire(owner);

    if (idx <= 0) {
        /* Registry full: children cannot address this owner, so its join would
         * deadlock. Surface it loudly; owner_id stays -1 (an unusable nursery).
         */
        VELO_WARNING("velo_nursery_init: owner registration failed (registry "
                     "full); the nursery is unusable");
    } else if (velo_task_mailbox_of(owner) == NULL) {
        /* A LIGHT owner can never join: velo_nursery_drain returns
         * `outstanding` without draining for a task with no mailbox, so the
         * join parks on a mailbox that does not exist and NOTHING can wake it.
         * A hang is the worst outcome available, and nursery.h has always
         * stated "the owner must be a messaging-tier task" as an unenforced
         * precondition — enforce it here, where the contract lives, rather than
         * at each park.
         *
         * Rejected the same way as the two conditions below rather than by
         * returning a status: init has no error channel, and a nursery with
         * owner_id <= 0 is the established "unusable" signal that both backends
         * already check before draining. Caught HERE it also covers a
         * hand-rolled drain+park loop, which guarding only VELO_NURSERY_JOIN
         * would not. */
        VELO_WARNING(
            "velo_nursery_init: owner is not messaging-tier; it has no "
            "mailbox to join on, so the nursery is unusable");
        /* GIVE THE HOLD BACK before disowning the id. This is the one arm that
         * acquires and then decides the nursery is unusable, and an unusable
         * nursery leaves `owner` NULL — so velo_nursery_fini's release, which
         * is guarded on that pointer, never runs and the hold would be stranded
         * until something terminal zeroed the count. Released here, the acquire
         * and its release stay paired on every path out of init. */
        velo_task_registration_release(idx, owner);
        idx = -1;
    } else if (velo_scheduler_self() == NULL) {
        /* No scheduler on this thread means no home to stamp: the id would
         * carry the out-of-range sentinel, every child's completion report
         * would fail to route, and the drain would wait for reports that never
         * arrive. Say so here rather than hang later. (The spawn paths reject
         * the same condition; this is the one site in the family that only
         * warns, because a nursery with no children is still harmless.) */
        VELO_WARNING("velo_nursery_init: not on a scheduler thread; children "
                     "could not report home");
    } else {
        /* Bind the owner's home to the scheduler it is being set up on (and
         * runs on), so a child's completion reaches it via the local-delivery
         * path. */
        owner->task_id =
            VELO_TASK_MAKE_ID(idx, tl_velo_this_thread_scheduler_id);
    }

    nursery->owner_id = idx;
    /* JOIN PIN: a nursery owner parks its join with a bare
     * VELO_TASK_BLOCK_RECEIVE, which registers with nobody — so an owner whose
     * only reference is the ready queue's (every nursery-spawned CHILD) is
     * freed the instant it parks, and its child's completion lands on freed
     * memory. Pin the owner for the nursery's lifetime; released in
     * velo_nursery_fini. Same model as VELO_TASK_UNWIND_BEGIN's cleanup pin.
     * Set together with owner_id above: the pin is taken exactly when the id
     * is usable, so the two cannot drift apart. */
    if (idx > 0) {
        velo_ref_inc(&owner->refc);
        nursery->owner = owner;
    } else {
        nursery->owner = NULL;
    }
    nursery->outstanding = 0;
    nursery->children = NULL; /* grown on the first spawn */
    nursery->child_count = 0;
    nursery->child_cap = 0;
    nursery->failed = false;
    nursery->fail_note = NULL;
    nursery->fail_note_weak = false;
    nursery->isolate = false;
    nursery->contained_faults = 0;
    /* The budget the children are charged to: the owner's at the open, until
     * velo_nursery_set_memory_budget gives the scope one of its own. */
    nursery->budget = velo_memory_budget_retain(velo_task_memory_budget(owner));
    nursery->budget_saved = NULL;
    nursery->budget_installed = false;
    nursery->session_saved = NULL;
    nursery->session_installed = false;
    nursery->sync_call = (velo_task_slot_t){0, 0};
    nursery->pending = NULL; /* grown on the first deferral, if ever */
    nursery->pending_count = 0;
    nursery->pending_cap = 0;
    /* The completion credit is minted on the FIRST SPAWN (a scope that
     * spawns nothing allocates nothing), with the owner's id, generation and
     * home exactly as stamped above — so init cannot fail on it and the
     * block is bound to the registration the children will be credited to.
     * records[] grows with children[] (velo_nursery_reserve). */
    nursery->credit = NULL;
    nursery->records = NULL;
    nursery->done_seen = 0;
    nursery->failed_seen = 0;
    nursery->signal_pending = false;
    nursery->signal_spare_sync_call = false;
    nursery->sweep_parent = NULL;
    /* `enclosing` is deliberately NOT reset here with the rest — every path
     * below writes it exactly once, and clearing it first BREAKS the re-init
     * guard: the unlink walk splices whatever `enclosing` holds, so a
     * pre-zeroed one makes a re-init cut the chain at this nursery and drop
     * every scope enclosing it.
     *
     * MEASURED both ways with a probe over `init outer; init inner; re-init
     * inner`: pre-zeroed, the chain goes from `INNER OUTER` to `INNER` and the
     * outer scope is gone; as written, it survives. So a pre-zero turns this
     * guard into the very hang it exists to prevent — the orphaned scopes'
     * completions are then claimed by nobody, and a join that is never credited
     * never closes. */

    /* Push onto the owner's NURSERY STACK, innermost first, so a drain can tell
     * this scope's completions from a sibling's — every scope of one task
     * reports to the one id acquired above, hence to the one mailbox.
     *
     * Last, and only for a usable nursery: the fields the push links into are
     * set above, and an unusable one must not be linked, because
     * velo_nursery_fini would then have to unlink a nursery whose owner it
     * deliberately does not touch. (Such a scope CAN still have children —
     * velo__nursery_spawn queues and counts them regardless, and vm.c's cleanup
     * relies on that to cancel them — but they carry report_to = 0 and never
     * send, so there is nothing to demux.)
     *
     * UNLINK FIRST, and this is a guard, not bookkeeping. Re-initialising a
     * still-linked nursery would otherwise splice it in front of ITSELF
     * (`enclosing = *head` where `*head` is this very nursery), and a
     * self-cycle makes the demux walk NEVER TERMINATE. nursery.h forbids the
     * double init, but codegen_async.c records that it has happened, and the
     * cost of getting it wrong has risen from a leaked array to a hang. */
    /* Non-NULL by construction for a usable nursery: the messaging-tier check
     * above rejects every owner for which this seam returns NULL. */
    struct velo_nursery **head =
        (idx > 0) ? velo_task_nurseries_of(owner) : NULL;
    if (head != NULL) {
        velo_nursery_stack_unlink_from(head, nursery);
        nursery->enclosing = *head;
        *head = nursery;
    } else {
        nursery->enclosing = NULL;
    }
}

/* Unlink a nursery from its own owner's stack. */
static void
velo_nursery_stack_unlink(velo_nursery_t *nursery)
{
    struct velo_nursery **head = velo_task_nurseries_of(nursery->owner);
    if (head != NULL) {
        velo_nursery_stack_unlink_from(head, nursery);
    }
    nursery->enclosing = NULL;
}

void
velo_nursery_fini(velo_nursery_t *nursery)
{
    if (!nursery) {
        return;
    }

    /* Leave the owner's nursery stack FIRST, while nursery->owner still names
     * it: everything below drops the owner (the release may clear the slot, the
     * pin dec may free the task outright), and unlinking after that would reach
     * through a pointer this function has just invalidated. */
    velo_nursery_stack_unlink(nursery);

    /* Give the owner back the budget the open replaced, on every edge that
     * closes the scope, while nursery->owner still pins the owner. */
    if (nursery->budget_installed && nursery->owner != NULL) {
        velo_task_memory_budget_restore(nursery->owner, nursery->budget_saved);
    }
    nursery->budget_installed = false;
    if (nursery->session_installed && nursery->owner != NULL) {
        velo_task_session_restore(nursery->owner, nursery->session_saved);
    }
    nursery->session_installed = false;
    velo_session_release(nursery->session_saved);
    nursery->session_saved = NULL;
    velo_memory_budget_release(nursery->budget_saved);
    nursery->budget_saved = NULL;
    velo_memory_budget_release(nursery->budget);
    nursery->budget = NULL;

    /* Completions a sibling scope's drain handed over that this scope never
     * drained — a scope torn down or abandoned mid-flight. They are heap
     * envelopes this nursery took ownership of, so this is their only free
     * point. */
    for (int i = 0; i < nursery->pending_count; i++) {
        free(nursery->pending[i]);
    }
    /* The cast is required, not decorative: this is an array OF POINTERS, and
     * `T **` -> `void *` is an implicit multilevel conversion that clang-tidy
     * rejects (bugprone-multi-level-implicit-pointer-conversion). */
    free((void *)nursery->pending);
    nursery->pending = NULL;
    nursery->pending_count = 0;
    nursery->pending_cap = 0;

    /* RELEASE this scope's hold on the owner's registration; the slot is
     * cleared only when the last holder lets go, so a sibling scope that is
     * still live keeps its children addressable. Identity-guarded inside
     * release, for the reason every sibling unregister site is: an owner-child
     * that reported before fini has already unregistered this id via
     * velo_subtask_report, and the slot may since have been recycled.
     *
     * The NULL-owner arm keeps working for a hand-built nursery that never went
     * through init (owner unset, id filled in by hand): it never acquired, so
     * it releases nothing — and it never had a pin to drop either. Such a
     * nursery is responsible for its own id, as it always was. */
    if (nursery->owner != NULL) {
        velo_task_registration_release(nursery->owner_id, nursery->owner);
    }
    /* Release the JOIN PIN taken by velo_nursery_init — via the stored
     * pointer, never a registry lookup: an owner-child that reported before
     * fini has already unregistered, and its recycled slot could name a
     * stranger. The dec may free the owner, so this must be fini's last touch
     * of it. */
    if (nursery->owner != NULL) {
        velo_task_release(nursery->owner);
        nursery->owner = NULL;
    }
    nursery->owner_id = -1;
    nursery->outstanding = 0;
    /* The child-id array is grown on demand, so this is its only free point.
     * Zeroed as well as freed: a nursery is routinely re-initialised (a task
     * that opens a second `with Domain()` block reuses the same one), and a
     * dangling pointer here would be reallocated on the next spawn.
     *
     * Records still tracked here belong to children this scope never
     * credited — a scope torn down with children in flight that went through
     * neither the join nor velo_nursery_abandon. Drop the owner's reference on
     * each (the child's own, and the block's, outlive this scope by design:
     * the child's terminal may still run on another core). */
    for (int i = 0; i < nursery->child_count; i++) {
        velo_credit_record_release(nursery->records[i]);
    }
    free(nursery->children);
    nursery->children = NULL;
    /* An array of pointers: the cast is the multilevel-conversion rule the
     * pending array above explains. */
    free((void *)nursery->records);
    nursery->records = NULL;
    nursery->child_count = 0;
    nursery->child_cap = 0;
    /* Last: the scope's own hold on its credit block. The block lives on
     * while any child's record or a queued hint still holds it. */
    velo_credit_block_release(nursery->credit);
    nursery->credit = NULL;
    nursery->done_seen = 0;
    nursery->failed_seen = 0;
    /* The first failing child's note: the owner copies it out
     * before closing the scope, so this is its only free point. */
    free(nursery->fail_note);
    nursery->fail_note = NULL;
}

/* The ceiling both nursery arrays saturate at (backlog #67). Stated HERE rather
 * than inferred from VELO_CONFIG_MAX_TASKS, which is what actually bounds them
 * today: that bound lives in another file and a lift of it must not silently
 * remove this one. Well above any real fan-out — a nursery with 2^20 live
 * children is a design error long before it is an allocation one. */
#define VELO_NURSERY_MAX_CAP (1 << 20)

/* Double @p cap (or start it at @p initial), refusing to overflow.
 *
 * ONE HELPER FOR BOTH DOUBLINGS — the child-id array and the
 * deferred-completion queue — because they are the same expression on the same
 * struct, and fixing one alone leaves a reader assuming the other was
 * considered and rejected (backlog #67).
 *
 * The guard is not reachable today: VELO_CONFIG_MAX_TASKS bounds the children
 * long before an int can overflow, and the pending queue is bounded by them in
 * turn. It is written anyway because THAT SAFETY LIVES IN ANOTHER FILE — a
 * future lift of the registry ceiling (backlog #22 names it as the next real
 * target) would remove it without anything here noticing. A cap this code
 * states itself cannot be invalidated from a distance.
 *
 * @return the new capacity, or 0 if it would exceed VELO_NURSERY_MAX_CAP (the
 *         caller reports it and fails the grow, exactly as it does for OOM). */
static int
velo_nursery_grown_cap(int cap, int initial)
{
    if (cap <= 0) {
        return initial;
    }
    if (cap > VELO_NURSERY_MAX_CAP / 2) {
        return 0;
    }
    return cap * 2;
}

/* Grow the child-id array if full (single-owner — only the owner's thread
 * touches a nursery, so no lock). The first spawn allocates
 * VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP slots and it doubles beyond, so a
 * typical Domain never reallocs but the constant is not a hard ceiling.
 * false on OOM, or at the growth ceiling. Mirrors io_waiters_reserve / the
 * timer and future-waiter registries. */
bool
velo_nursery_reserve(velo_nursery_t *nursery)
{
    if (nursery == NULL) {
        return false;
    }
    /* One doubling per call, so this only ever yields room for ONE more child —
     * which is all it promises, and all any caller needs. io_waiters_reserve
     * makes the same assumption but is static; this one is public, so state it:
     * count never exceeds cap, because the only writer increments by one after
     * a successful reserve and forget_child only decrements. */
    assert(nursery->child_count <= nursery->child_cap);
    if (nursery->child_count < nursery->child_cap) {
        return true;
    }
    int newcap = velo_nursery_grown_cap(nursery->child_cap,
                                        VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP);
    if (newcap == 0) {
        VELO_WARNING("velo_nursery_reserve: child array cannot grow past %d",
                     VELO_NURSERY_MAX_CAP);
        return false;
    }
    velo_task_slot_t *grown = (velo_task_slot_t *)realloc(
        nursery->children, (size_t)newcap * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    nursery->children = grown;
    /* records[] is PARALLEL to children[] and grows in the same step. On a
     * failed second realloc the first stands at the new capacity with the
     * old count — harmless, since child_cap is only raised once both exist.
     * The casts: an array OF POINTERS (see velo_nursery_fini's note). */
    velo_credit_record_t **grown_records = (velo_credit_record_t **)realloc(
        (void *)nursery->records, (size_t)newcap * sizeof(*grown_records));
    if (grown_records == NULL) {
        return false;
    }
    /* NULL the new slots: the fields are public and a HAND-BUILT entry
     * (test_nursery.c lists a child it registered itself) fills children[]
     * without a record — every reader treats a NULL record as "no credit,
     * envelope-reported", so the realloc's garbage must not reach them. */
    for (int i = nursery->child_cap; i < newcap; i++) {
        grown_records[i] = NULL;
    }
    nursery->records = grown_records;
    nursery->child_cap = newcap;
    return true;
}

int
velo_nursery_owner_id(const velo_nursery_t *nursery)
{
    return nursery ? nursery->owner_id : -1;
}

/* Is @p child the nursery's in-flight SYNC-CALL child — the one
 * a sibling's fault spares? A NAMED PREDICATE because two sites read the
 * record: velo_nursery_signal_children (the spare itself, on the first-fault
 * cancel only) and velo_nursery_forget_child (which clears the record when
 * the call's completion is credited). Identity is the whole slot, id AND
 * generation, so a recycled id is never mistaken for the call. */
static bool
velo_nursery_is_sync_call(const velo_nursery_t *nursery, velo_task_slot_t child)
{
    return nursery->sync_call.id > 0 && child.id == nursery->sync_call.id &&
           child.gen == nursery->sync_call.gen;
}

/* Drop a completed child's registry id from the tracking array (swap-remove).
 * Only outstanding children remain, so velo_nursery_cancel never signals a
 * stale id whose registry slot may since have been recycled by
 * velo_task_register. */
static void
velo_nursery_forget_child_at(velo_nursery_t *nursery, int i)
{
    /* The sync call has ended: drop its record with its slot, so a recycled
     * id can never inherit the exemption. */
    if (velo_nursery_is_sync_call(nursery, nursery->children[i])) {
        nursery->sync_call = (velo_task_slot_t){0, 0};
    }
    /* The owner's reference on the child's completion record goes with the
     * slot: a forgotten child is a credited (or disowned) one, and the
     * record is never read here again. */
    velo_credit_record_release(nursery->records[i]);
    --nursery->child_count;
    nursery->children[i] = nursery->children[nursery->child_count];
    nursery->records[i] = nursery->records[nursery->child_count];
}

/* By id — the envelope path's spelling (the sender id is all an envelope
 * carries). The settle walk, which already stands at the index, forgets by
 * index instead: O(1) per credit rather than a second O(n) search, and the
 * exact slot it read rather than the first entry with that id. */
static void
velo_nursery_forget_child(velo_nursery_t *nursery, int child_id)
{
    for (int i = 0; i < nursery->child_count; i++) {
        if (nursery->children[i].id == child_id) {
            velo_nursery_forget_child_at(nursery, i);
            return;
        }
    }
}

bool
velo__nursery_spawn(velo_nursery_t *nursery, velo_task_header_t *child)
{
    return velo__nursery_spawn_on(nursery, child, NULL);
}

/* THE one body of velo__nursery_spawn_on and velo__nursery_spawn_sync_call:
 * @p sync_call marks the child's completion record and queues it at the
 * HEAD of its band (types.h velo_credit_record_t::sync_call names all three
 * hand-off edges); everything else is shared. Such a child is never placed
 * (@p sched is the spawner's own), so the flag's reader is this thread.
 * A sync-call child queued in DEFERRED is queued in BACKGROUND instead, with
 * its record's gate_pass set, so its first dispatch is never gated. */
static bool
nursery_spawn_on(velo_nursery_t *nursery, velo_task_header_t *child,
                 velo_scheduler_t *sched, bool sync_call)
{
    if (!nursery || !child) {
        return false;
    }

    /* Ownership is taken unconditionally: on any rejection below we drop the
     * caller's creation reference (freeing the child), so spawn never leaks and
     * the caller never has to clean up after a failed spawn.
     *
     * REJECTION IS REPORTED, not only logged. This returned bool is the whole
     * point of the signature: a dropped child is invisible to the caller
     * otherwise, and a caller that assumes success proceeds to await a result
     * that will never arrive. Both language backends did exactly that, which
     * turned a rejection below into heap corruption instead of a clean error.
     *
     * The reserve grows, so a rejection here means an allocation failure, not
     * "too many children". */
    if (!velo_nursery_reserve(nursery)) {
        VELO_WARNING("velo__nursery_spawn: cannot grow the child registry; "
                     "child dropped");
        velo_task_release(child);
        return false;
    }

    /* The child's budget is the Domain's it is spawned into; a sync call's
     * callee runs as its caller's frames would, under the caller's (today
     * the same record: a sync call spawns into the innermost scope, whose
     * budget is the owner's current one; the arm keeps it so if that
     * changes). The table copy the child was born with never carries one. */
    velo_memory_budget_t *budget = sync_call && nursery->owner != NULL
                                       ? velo_task_memory_budget(nursery->owner)
                                       : nursery->budget;
    if (!velo_task_memory_budget_set(child, budget)) {
        VELO_WARNING("velo__nursery_spawn: cannot record the child's memory "
                     "budget; child dropped");
        velo_task_release(child);
        return false;
    }

    /* Resolve the scheduler BEFORE registering. velo_scheduler_self() is NULL
     * on a thread bound to no scheduler, and queueing onto NULL is a no-op that
     * takes no reference — so reaching the ref_dec below would free the child
     * while the task registry still named it (a use-after-free for any later
     * send) and while the nursery had already counted it, hanging the drain.
     * Reject here instead, the same shape as the cap and registry-full arms.
     *
     * PLACEMENT: a caller may name another scheduler to
     * queue the child on; the spawner must still be ON a scheduler thread
     * (its own home is what the nursery was bound to), and the target must
     * be a registered scheduler, since the child's home bits are read back
     * through g_velo_schedulers[] by every delivery and signal. */
    velo_scheduler_t *self_sched = velo_scheduler_self();
    if (self_sched == NULL) {
        VELO_WARNING("velo__nursery_spawn: not on a scheduler thread; child "
                     "dropped");
        velo_task_release(child);
        return false;
    }
    if (sched == NULL) {
        sched = self_sched;
    }
    uint32_t target_home = (uint32_t)sched->header.task_id;
    if (target_home >= VELO_CONFIG_MAX_SCHEDULERS ||
        g_velo_schedulers[target_home] != sched) {
        VELO_WARNING("velo__nursery_spawn_on: target scheduler is not "
                     "registered; child dropped");
        velo_task_release(child);
        return false;
    }

    /* Register the child so the nursery can address it for cancellation
     * (velo_task_signal routes by registry id).
     *
     * ACQUIRE, not a bare register: being alive-and-spawned is itself a HOLD on
     * the slot, and it has to be counted or a scope of the CHILD's own can
     * release the last one. That is not hypothetical — it was measured. A child
     * that opens and closes a `with Domain()` acquires (0 -> 1 with a bare
     * register here, since register "is not a holder") and its fini releases
     * (1 -> 0), unregistering a task that is still running. The slot went NULL,
     * so velo_nursery_slot_is_our_child answered false for it and the parent's
     * `d.cancel()` SKIPPED it: the child ran its full 5s sleep while the owner
     * waited, instead of being terminated in 50ms. Both backends, and parity
     * cannot see it — they agree, both wrongly.
     *
     * This hold is never released here. It is cleared TERMINALLY, by the
     * velo_task_unregister in velo_subtask_report / velo_task_notify_owner,
     * which zeroes the count with the slot by design. Releasing it from
     * velo_nursery_forget_child instead is not available: release is
     * identity-guarded on the child POINTER, the nursery keeps only ids, and a
     * registry lookup to recover the pointer would make that guard tautological
     * — it would decrement whatever stranger had been given the recycled slot.
     */
    int idx = velo_task_registration_acquire(child);
    if (idx <= 0) {
        VELO_WARNING("velo__nursery_spawn: registry full; child dropped");
        velo_task_release(child);
        return false;
    }

    /* THE COMPLETION RECORD, attached BEFORE the child is
     * published: the block is minted on the first spawn with the owner's
     * registration and home as velo_nursery_init stamped them; the record is
     * the child's, reached through g_velo_task_credit[idx] from whatever core
     * it ends on. Only for a USABLE nursery — an unusable one's children carry
     * no back-link and never report (vm.c relies on them still being counted
     * and cancellable, which the arms below keep). Allocation failure is a
     * rejection like the others, and the registration taken above is given
     * back first: a child dropped here must not leave a slot behind. */
    velo_credit_record_t *record = NULL;
    if (nursery->owner_id > 0) {
        if (nursery->credit == NULL) {
            /* A hand-built nursery (owner unset, id filled in by hand) has
             * no owner to read a home from: its hints then no-op. */
            nursery->credit = velo_credit_block_create(
                nursery->owner_id, g_velo_task_registry_gens[nursery->owner_id],
                nursery->owner != NULL
                    ? VELO_TASK_SCHED_ID(nursery->owner->task_id)
                    : VELO_SCHEDULER_ID_NONE);
        }
        record = (nursery->credit != NULL)
                     ? velo_credit_record_create(nursery->credit)
                     : NULL;
        if (record == NULL) {
            VELO_WARNING("velo__nursery_spawn: cannot allocate the child's "
                         "completion record; child dropped");
            velo_task_unregister(idx);
            velo_task_release(child);
            return false;
        }
        /* Before the seq_cst publish below — the release edge every reader
         * of the record acquire-loads through g_velo_task_credit (types.h). */
        record->sync_call = sync_call ? 1u : 0u;
        if (sync_call &&
            VELO_PRIORITY_DECODE(child->priority) == VELO_PRIORITY_DEFERRED) {
            /* The callee runs in its caller's slice on the VM, past the gate
             * that slice already passed (types.h gate_pass). */
            record->gate_pass = 1u;
            velo_task_set_priority(child, VELO_PRIORITY_BACKGROUND);
            sched->gate_passes++;
        }
        atomic_store_explicit(&g_velo_task_credit[idx], record,
                              memory_order_seq_cst);
    }

    /* Bind the child's home to the scheduler it is queued on (and runs on), so
     * a same-core cancellation signal applies locally — and so a PLACED
     * child's signals and completion credit route to the right core. */
    child->task_id = VELO_TASK_MAKE_ID(idx, target_home);
    nursery->records[nursery->child_count] = record;
    nursery->children[nursery->child_count++] = velo_task_slot_record(idx);

    /* Back-link to the owner so the scheduler's terminal path reports this
     * child to us however it ends (including an uncaught FAILURE), keeping the
     * join from hanging. Cleared by velo_subtask_complete/_fail if the child
     * reports itself first. (0 = none; owner_id is > 0 for a usable nursery.)
     */
    child->report_to =
        (nursery->owner_id > 0) ? (uint32_t)nursery->owner_id : 0u;
    /* ...and the GENERATION of that registration, checked at delivery: a
     * report routed to a RECYCLED owner slot fails the match and delivers
     * nowhere — the structural replacement for the identity-guard family
     * (see types.h owner_gen). */
    child->owner_gen = (nursery->owner_id > 0)
                           ? g_velo_task_registry_gens[nursery->owner_id]
                           : 0u;

    /* First run dispatches from READY (the entry dispatcher rejects INIT) —
     * and READY is also what keeps a PLACED child where it was put: only
     * INIT tasks are stealable (velo_scheduler_steal). */
    child->sched_state = VELO_TASK_STATUS_READY;

    /* Takes the queue's reference. Legal from a foreign thread for a task
     * with NULL list links (types.h, mbox_parked): the target's queue lock
     * is the release edge for every field written above, and the child's
     * first dispatch on its home is the acquire.
     *
     * A SYNC CALL's child goes to the band's HEAD: the
     * owner parks on its result at once, and on the VM the callee's first
     * statement follows the call with no scheduling event between — a
     * sibling spawned earlier and still queued must not run first. */
    if (sync_call) {
        velo_scheduler_queue_task_front(sched, child);
    } else {
        velo_scheduler_queue_task(sched, child);
    }

    /* Transfer ownership to the scheduler queue: drop the creation reference so
     * the child frees itself when it returns SUCCESS (the scheduler's terminal
     * velo_task_destroy then takes the count to zero). */
    velo_task_release(child);

    nursery->outstanding++;
    return true;
}

bool
velo__nursery_spawn_on(velo_nursery_t *nursery, velo_task_header_t *child,
                       velo_scheduler_t *sched)
{
    return nursery_spawn_on(nursery, child, sched, /*sync_call=*/false);
}

bool
velo__nursery_spawn_sync_call(velo_nursery_t *nursery,
                              velo_task_header_t *child)
{
    /* The child runs in its caller's band, as the VM's inline frames run in
     * the caller's task. Set before it is queued; the owner is the running
     * spawner, so its band is its own to read. */
    if (nursery != NULL && nursery->owner != NULL && child != NULL) {
        velo_task_set_priority(child,
                               VELO_PRIORITY_DECODE(nursery->owner->priority));
    }
    if (!nursery_spawn_on(nursery, child, NULL, /*sync_call=*/true)) {
        return false;
    }
    /* nursery_spawn_on appended the child's slot last, and nothing ran in
     * between (the child is only queued). */
    nursery->sync_call = nursery->children[nursery->child_count - 1];
    return true;
}

bool
velo__nursery_spawn_checked(const velo_task_info_t *info,
                            velo_nursery_t *nursery, velo_task_header_t *child)
{
    /* Enforce the spawn manifest: a task may only spawn kinds it declared in
     * its VELO_TASK_INFO. A violation is a programming error (assert in debug);
     * in release we warn and still spawn, so ownership semantics are unchanged.
     */
    bool declared =
        (child == NULL) || velo_task_spawn_declared(info, child->run_fn);
    if (!declared) {
        VELO_WARNING("VELO_NURSERY_SPAWN: child run_fn is not a declared spawn "
                     "target of \"%s\"",
                     (info != NULL && info->name != NULL) ? info->name : "?");
        assert(declared && "spawn target not declared in VELO_TASK_INFO");
    }
    return velo__nursery_spawn(nursery, child);
}

/* Is the child recorded at position @p i still OURS — the identity test both
 * velo_nursery_cancel and velo_nursery_abandon must pass before they touch its
 * slot.
 *
 * A recorded slot can outlive a child (past a full mailbox a child
 * unregisters and frees with its id still listed), and the registry recycles
 * ids. Touching a STRANGER in a recycled slot means killing an unrelated
 * task (cancel) or orphaning a live child from its real owner (abandon). The
 * GENERATION is the identity since the delivery-generation model landed —
 * velo_task_slot_is_current (task_pipeline.h) is the shared core: the slot
 * records its generation at spawn (velo_task_slot_record),
 * velo_task_unregister bumps it as the registry slot frees, so a match means
 * the very registration this scope spawned — where the old report_to
 * back-link test was partial (a recycled slot whose new occupant reports to
 * the SAME owner passed it, un-pinnably).
 *
 * An UNUSABLE nursery (owner_id <= 0) minted no completion records, so
 * there is nothing of ours to test and this answers false for all of its
 * children. That is the right answer for the caller that WRITES to the slot
 * (abandon) and the wrong one for the caller that merely signals it — see
 * the exemption in velo_nursery_signal_children.
 *
 * NO CROSS-THREAD HEADER READ. The DISOWN filter must not
 * layer the child header's `report_to` back-link on top of the generation.
 * `report_to` is a bitfield in a
 * non-atomic word the CHILD writes on ITS core (`unwinding`, `timed_out`,
 * its own `report_to = 0` at its terminal) — a data race against a PLACED
 * child, and a torn read of a word that is not even the back-link. The
 * disown filter is the nursery's OWN record slot: velo_nursery_abandon
 * NULLs `records[i]` as it moves the record to ABANDONED, so "still ours"
 * is "the generation matches and this scope still holds the record" —
 * owner-thread memory only, and the registry's atomic occupancy load. */
static bool
velo_nursery_slot_is_our_child(const velo_nursery_t *nursery, int slot)
{
    /* slot is an INDEX into children[], not a registry id — the two types
     * collide on `int`, and an id passed here would read out of the array's
     * bounds. */
    assert(slot >= 0 && slot < nursery->child_count);
    velo_task_slot_t child = nursery->children[slot];
    /* velo_task_slot_is_current is the shared GENERATION identity (types.h
     * owner_gen): current iff the registry slot still holds the very
     * registration this scope spawned. Layered on top: occupancy (an atomic
     * pointer load), and the record — the disown filter (above). */
    return nursery->owner_id > 0 && velo_task_slot_is_current(child) &&
           atomic_load_explicit(&g_velo_task_registry[child.id],
                                memory_order_acquire) != NULL &&
           nursery->records[slot] != NULL;
}

/* Signal the nursery's children TERMINATE — the body of velo_nursery_cancel,
 * shared with velo_nursery_credit's first-fault cancel, which passes
 * @p spare_sync_call: a sibling's fault does not cut a sync call in flight, so
 * that one cancel skips the nursery's sync-call child. Every other cancel (a
 * deadline, the owner's own unwinding, `d.cancel()`) goes through
 * velo_nursery_cancel and spares none.
 *
 * A SIGNAL THAT CANNOT BE SENT IS RETRIED, NEVER DROPPED.
 * velo_task_signal to a PLACED child rides a 64-slot bus lane and answers
 * false when the lane is full — one lane per (owner core, target core), so
 * a cancel of more than 64 children on one remote core, or one during other
 * cross-core traffic, would lose the excess silently if dropped: a `d.cancel()`
 * or a Domain deadline would only half stop the server's handlers, the join
 * then waiting on their own timeouts. The owner's thread cannot park inside
 * this walk, so a refused signal is remembered on the child's completion
 * record (`signal_state` = PENDING, owner-only memory) and the nursery's
 * `signal_pending` latch; velo_nursery_drain re-walks the pending ones on
 * every later wake (the children whose signals DID land end and credit,
 * which wakes the owner and frees lane slots), until none is left. WAKE-
 * DRIVEN, so one corner stays open (review-named, DEC-447-S2-6): a walk
 * whose EVERY signal is refused — the lane full of other traffic before
 * this walk began — leaves nothing to wake the owner but a child ending on
 * its own; the join then waits for that. A bounded park at the join would
 * close it; today's shapes (one scope cancelling at most a few hundred
 * children, the lanes otherwise idle) never reach it. The sent/unsent
 * memory also keeps a re-walk from signalling a child twice (harmless at
 * the target — apply_signal is idempotent — but a wasted slot).
 * @p retry_only is that re-walk: only PENDING records are sent.
 * @p cancel_code (0 = none) is stored on each record the walk signals first,
 * a sync-call child's excepted (types.h cancel_code); a re-walk passes 0 and
 * keeps the code its first walk stored. */
static void
velo_nursery_signal_children(velo_nursery_t *nursery, bool spare_sync_call,
                             bool retry_only, int cancel_code)
{
    /* children[] holds only still-running children — a completion is forgotten
     * the moment ANY of the owner's scopes pops it off the shared mailbox,
     * whether that drain credits it or hands it to us. They are routed to their
     * terminate: label; the parent keeps draining/parking until all
     * acknowledge — cancellation joins.
     *
     * "Only still-running" is the intent, NOT a guarantee, which is why the
     * slot's identity is tested here exactly as velo_nursery_abandon tests
     * it — generation equality, with the record kept as the disown filter
     * (see velo_nursery_slot_is_our_child): an id can outlive its child past
     * a full mailbox, and signalling TERMINATE at a recycled slot would kill
     * an unrelated task.
     *
     * An UNUSABLE nursery (owner_id <= 0) takes a WEAKER test, not none. Its
     * children carry no record to match, and vm.c's cleanup deliberately
     * cancels them anyway — "those children's registry ids are valid either
     * way, so they can at least be terminated rather than left running against
     * a parent that has stopped waiting" — so the strict predicate would
     * silently take that away. But staleness is the NORM there rather than the
     * exception: no completion ever arrives, so velo_nursery_forget_child never
     * runs, while the children do finish and unregister through
     * velo_task_notify_owner's report_to == 0 branch. Requiring the slot to be
     * occupied AND STILL RECORD-LESS (g_velo_task_credit, an atomic load — no
     * header is read) keeps vm.c's intent and still rules out the likeliest
     * recycle victim — a task that by now belongs to somebody's nursery.
     * Such a child has no record to remember a refusal on, so its signal is
     * fire-and-forget as it always was (a degraded shape to begin with).
     *
     * Both tests live at the call site rather than inside the predicate, so the
     * predicate keeps ONE meaning ("still our child") for its other caller,
     * velo_nursery_abandon, which WRITES to the slot and must have the strict
     * one. */
    bool pending = false;
    for (int i = 0; i < nursery->child_count; i++) {
        int id = nursery->children[i].id;
        velo_credit_record_t *record = nursery->records[i];
        bool signalable;
        if (nursery->owner_id > 0) {
            signalable = velo_nursery_slot_is_our_child(nursery, i);
        } else {
            signalable = id > 0 && id < VELO_CONFIG_MAX_TASKS &&
                         atomic_load_explicit(&g_velo_task_registry[id],
                                              memory_order_acquire) != NULL &&
                         atomic_load_explicit(&g_velo_task_credit[id],
                                              memory_order_acquire) == NULL;
        }
        if (spare_sync_call &&
            velo_nursery_is_sync_call(nursery, nursery->children[i])) {
            signalable = false;
        }
        if (record != NULL) {
            if (record->signal_state == VELO_CREDIT_SIGNAL_SENT ||
                (retry_only &&
                 record->signal_state != VELO_CREDIT_SIGNAL_PENDING)) {
                signalable = false;
            }
        } else if (retry_only) {
            signalable = false;
        }
        if (!signalable) {
            continue;
        }
        if (record != NULL && cancel_code != 0 && record->sync_call == 0u &&
            record->signal_state == VELO_CREDIT_SIGNAL_NONE) {
            atomic_store_explicit(&record->cancel_code, cancel_code,
                                  memory_order_release);
        }
        if (velo_task_signal(id, VELO_TASK_SIGNAL_TERMINATE)) {
            if (record != NULL) {
                record->signal_state = VELO_CREDIT_SIGNAL_SENT;
            }
        } else if (record != NULL) {
            record->signal_state = VELO_CREDIT_SIGNAL_PENDING;
            pending = true;
        }
    }
    nursery->signal_pending = pending;
    if (pending || !retry_only) {
        nursery->signal_spare_sync_call = spare_sync_call;
    }
}

/* The task behind @p nursery's in-flight SYNC-CALL child, if the cancel
 * walk below is about to signal it AND its nursery stack is this thread's to
 * read; else NULL. The tests are the signal walk's own for that
 * child (velo_nursery_slot_is_our_child, a record not already SENT), so a
 * child this returns is exactly one velo_nursery_signal_children will signal
 * — the descent never reaches below a callee the sweep then skips. The home
 * test is velo_task_signal's local-route test: a sync-call child is never
 * placed, so it holds in practice; it is checked rather than assumed because
 * the descent reads the child's nursery-stack head, owner-thread memory of
 * a task the home thread alone runs. */
static velo_task_header_t *
velo_nursery_live_sync_child(const velo_nursery_t *nursery)
{
    if (nursery->owner_id <= 0 || nursery->sync_call.id <= 0) {
        return NULL;
    }
    for (int i = 0; i < nursery->child_count; i++) {
        if (!velo_nursery_is_sync_call(nursery, nursery->children[i])) {
            continue;
        }
        const velo_credit_record_t *record = nursery->records[i];
        if (!velo_nursery_slot_is_our_child(nursery, i) || record == NULL ||
            record->signal_state == VELO_CREDIT_SIGNAL_SENT) {
            return NULL;
        }
        velo_task_header_t *task =
            atomic_load_explicit(&g_velo_task_registry[nursery->children[i].id],
                                 memory_order_acquire);
        if (task == NULL || VELO_TASK_SCHED_ID(task->task_id) !=
                                tl_velo_this_thread_scheduler_id) {
            return NULL;
        }
        return task;
    }
    return NULL;
}

/* The first scope on @p head's chain (innermost first) with a live sync-call
 * child, or NULL: where the descent continues. In practice the chain's head
 * — a task makes its sync call from its innermost open scope — but the walk
 * asks every scope rather than assume it. */
static velo_nursery_t *
velo_nursery_stack_continuation(velo_nursery_t *head,
                                velo_task_header_t **child_out)
{
    for (velo_nursery_t *n = head; n != NULL; n = n->enclosing) {
        velo_task_header_t *child = velo_nursery_live_sync_child(n);
        if (child != NULL) {
            *child_out = child;
            return n;
        }
    }
    return NULL;
}

/* velo_nursery_cancel and velo_nursery_expire: one walk, @p cancel_code
 * stored on every record it signals (velo_nursery_signal_children). */
static void
velo_nursery_cancel_walk(velo_nursery_t *nursery, int cancel_code)
{
    if (!nursery) {
        return;
    }
    /* NESTED SCOPES FIRST: descend the chain of
     * in-flight sync calls, linking each callee's innermost scope (a LEVEL)
     * to the level above through `sweep_parent`, then signal the levels from
     * the deepest back up — each level's whole stack innermost first — and
     * this scope last. Iterative, so a deep recursive chain cannot exhaust
     * the C stack; both loops are bounded (the descent by the registry size,
     * the signalling walk by the levels the descent linked), so a corrupted
     * chain cannot spin. Nothing runs between the signals (a local signal
     * only re-queues), so the walk fixes the SIGNAL order: a deeper scope's
     * children, then the callee itself, then an outer scope's children. The
     * callee, re-queued at its band's head (velo_task_apply_signal), then
     * runs its terminate first, finds its scopes' records already SENT and
     * parks on its join while the children it had spawned unwind in the
     * order signalled. Every velo_nursery_signal_children call below is a
     * full cancel of that scope — exactly the one its owner's own terminate
     * path makes later, which then resends nothing. */
    velo_nursery_t *deepest = NULL;
    int levels = 0;
    velo_task_header_t *child = velo_nursery_live_sync_child(nursery);
    for (; child != NULL && levels < VELO_CONFIG_MAX_TASKS; levels++) {
        struct velo_nursery **head = velo_task_nurseries_of(child);
        if (head == NULL || *head == NULL) {
            break;
        }
        (*head)->sweep_parent = deepest;
        deepest = *head;
        child = NULL;
        if (velo_nursery_stack_continuation(deepest, &child) == NULL) {
            levels++;
            break;
        }
    }
    velo_nursery_t *level = deepest;
    for (int i = 0; i < levels && level != NULL; i++) {
        for (velo_nursery_t *n = level; n != NULL; n = n->enclosing) {
            velo_nursery_signal_children(n, /*spare_sync_call=*/false,
                                         /*retry_only=*/false, cancel_code);
        }
        level = level->sweep_parent;
    }
    assert(level == NULL);
    velo_nursery_signal_children(nursery, /*spare_sync_call=*/false,
                                 /*retry_only=*/false, cancel_code);
}

void
velo_nursery_cancel(velo_nursery_t *nursery)
{
    velo_nursery_cancel_walk(nursery, 0);
}

void
velo_nursery_expire(velo_nursery_t *nursery)
{
    velo_nursery_cancel_walk(nursery, VELO_ERROR_DEADLINE);
}

void
velo_nursery_abandon(velo_nursery_t *nursery)
{
    if (!nursery) {
        return;
    }

    /* Disown each child through its COMPLETION RECORD:
     * PENDING -> ABANDONED is the one transition the owner may make, raced
     * by CAS against the child's own ending on whatever core it runs —
     * whoever wins, the loser does nothing. A disowned child then neither
     * bumps the counters nor posts a wake for a scope that has stopped
     * listening (the owner is about to unregister, and its id will be
     * recycled); a child that had ALREADY ended stays credited in the
     * block, which nobody reads again. Then this scope's reference goes,
     * and the NULLed slot is what velo_nursery_slot_is_our_child reads as
     * "not ours".
     *
     * THE CHILD'S HEADER IS NOT WRITTEN. Clearing the child's
     * `report_to` back-link here (as a fast path to the no-owner branch of
     * velo_task_notify_owner) would write a bitfield word a PLACED child
     * is itself writing on its core (`unwinding`, `timed_out`): a lost
     * update, besides the race. The record is enough: a
     * child with a record takes the record arm of velo_task_notify_owner
     * whatever the record's state (velo_credit_settle_terminal answers true
     * for an existing record, settled or not), clears its OWN back-link
     * there and unregisters; it composes no report, so nothing reaches the
     * recycled owner slot — and were it to, the generation check at delivery
     * refuses it. A child without a record (an unusable nursery's) carries
     * report_to 0 already. */
    for (int i = 0; i < nursery->child_count; i++) {
        velo_credit_record_t *record = nursery->records[i];
        if (record != NULL) {
            uint8_t expected = (uint8_t)VELO_CREDIT_PENDING;
            atomic_compare_exchange_strong_explicit(
                &record->state, &expected, (uint8_t)VELO_CREDIT_ABANDONED,
                memory_order_acq_rel, memory_order_acquire);
            velo_credit_record_release(record);
            nursery->records[i] = NULL;
        }
    }
    /* Forget them: nothing may drain against these ids again. */
    nursery->child_count = 0;
    nursery->outstanding = 0;
}

void
velo_nursery_teardown_scopes(velo_task_header_t *owner)
{
    struct velo_nursery **head = velo_task_nurseries_of(owner);
    if (head == NULL || *head == NULL) {
        return;
    }
    /* Keep the owner alive across the walk. Each fini below drops one JOIN
     * PIN, and for the task this function exists for — an owner whose pins are
     * its LAST references — the final drop would free the owner while `head`
     * still points into it, so the loop condition would read freed memory. */
    velo_ref_inc(&owner->refc);
    while (*head != NULL) {
        velo_nursery_t *scope = *head;
        /* Disown, then release. Fini unlinks `scope` from the stack as its
         * first act, so `*head` advances and the loop terminates. */
        velo_nursery_abandon(scope);
        velo_nursery_fini(scope);
        /* Progress is an invariant, not a given: fini unlinks through
         * scope->owner, so a scope whose owner is not this task (impossible by
         * construction — init pushes onto its own owner's head only) would
         * never leave the head and this loop would spin FOREVER, turning a leak
         * into a teardown hang. Assert first, then degrade to the leak rather
         * than the hang: Debug aborts, Release leaks. */
        assert(*head != scope);
        if (*head == scope) {
            break;
        }
    }
    /* May free the owner — the last touch, per fini's own rule. */
    velo_task_release(owner);
}

/* Account one completion to `nursery`: hand the payload to its on_done, drop it
 * from the outstanding count and the tracking array, and propagate a failure.
 * Shared by the deferred queue, the mailbox walk AND the counter settle so
 * the three paths cannot drift — a completion must be credited identically
 * whether it arrived as a cooperative envelope (whichever scope's drain
 * popped it off the shared mailbox) or as a terminal credit record. */
static void
velo_nursery_credit(velo_nursery_t *nursery, int child_id, int child_index,
                    bool ok, const void *payload, size_t payload_size,
                    velo_nursery_on_done_t on_done, void *ctx, char *note)
{
    if (on_done) {
        on_done(ctx, ok, payload, payload_size);
    }
    if (nursery->outstanding > 0) {
        nursery->outstanding--;
    }
    /* Stop tracking the completing child so a later cancel never signals
     * its now-free (possibly recycled) slot: by `child_index` when the
     * caller stands at it (the settle walk), else by `child_id` — the
     * envelope's sender, its registry index (child_index < 0). */
    if (child_index >= 0) {
        velo_nursery_forget_child_at(nursery, child_index);
    } else {
        velo_nursery_forget_child(nursery, child_id);
    }

    /* Failure propagation: the first failed child aborts the scope — cancel
     * the remaining siblings (cancellation still joins, so the join
     * completes once they unwind). Latch `failed` for the owner. An
     * ISOLATED scope takes neither action: the fault is
     * observed (the child's own terminal report already logged it — see
     * scheduler.c's terminal switch) and counted, never latched, so
     * siblings run undisturbed and the join never raises. */
    if (!ok) {
        /* An exit() ends the program whatever scope its child sat in. */
        int exit_code;
        if (nursery->isolate && !velo_stop_signal_exit_status(&exit_code)) {
            nursery->contained_faults++;
            /* A CONTAINED fault is reported by nobody else (the join does
             * not raise), so it stays visible at the default log level: a
             * WARNING naming the child and its fault, the text the join would
             * have carried. */
            VELO_WARNING("contained child fault: %s",
                         note != NULL ? note : "(no detail)");
        } else if (!nursery->failed) {
            nursery->failed = true;
            /* The first failure's note is the scope's: ownership
             * moves to the nursery (freed at fini). */
            nursery->fail_note = note;
            note = NULL;
            /* ...sparing a sync call in flight: the owner is
             * suspended in it, and the fault surfaces at its next await of
             * the failed child or at the block join, as on the VM. */
            velo_nursery_signal_children(nursery, /*spare_sync_call=*/true,
                                         /*retry_only=*/false, 0);
        }
    }
    free(note); /* a later failure's, or an isolated scope's: not latched */
}

/* THE SETTLE: credit every tracked child whose completion
 * record has moved, after the mailbox walk. The counters are the trigger
 * and the proof — two seq_cst loads say whether anything ended since the
 * last settle, and a drain that finds them unmoved walks nothing — while
 * the records carry the detail (which child, how it ended). The walk is
 * O(tracked children) and runs once per wake that brought a credit.
 *
 * WHY THE COUNTERS ARE READ FIRST, and remembered BEFORE the walk: a child
 * stores its record (release) and THEN increments (seq_cst); the owner's
 * seq_cst load of the counter therefore implies the acquire load of that
 * record sees the ending. The converse slip — a record visible whose
 * increment is not yet — only makes this walk credit it a wake EARLY; the
 * increment then arrives, the counters move past done_seen, and the next
 * walk finds nothing new. Never a double credit (the record is forgotten
 * on the first), never a miss (velo_credit_post_hint's lost-wakeup
 * argument covers the wake).
 *
 * A record left PENDING by the walk is a child still running (or one that
 * reported cooperatively and whose envelope is on its way — REPORTED —
 * which the mailbox walk credits by sender id). LOST is a child a teardown
 * took before it ended: credited as a failure so this join cannot wait for
 * it forever (task_pipeline.c velo_credit_detach warned already). */
static void
velo_nursery_settle(velo_nursery_t *nursery, velo_nursery_on_done_t on_done,
                    void *ctx)
{
    velo_credit_block_t *block = nursery->credit;
    if (block == NULL) {
        return;
    }
    uint32_t done = atomic_load_explicit(&block->done, memory_order_seq_cst);
    uint32_t failed =
        atomic_load_explicit(&block->failed, memory_order_seq_cst);
    if (done == nursery->done_seen && failed == nursery->failed_seen) {
        return;
    }
    nursery->done_seen = done;
    nursery->failed_seen = failed;
    for (int i = 0; i < nursery->child_count;) {
        velo_credit_record_t *record = nursery->records[i];
        uint8_t state =
            (record != NULL)
                ? atomic_load_explicit(&record->state, memory_order_acquire)
                : (uint8_t)VELO_CREDIT_PENDING;
        if (state == VELO_CREDIT_DONE || state == VELO_CREDIT_FAILED ||
            state == VELO_CREDIT_LOST) {
            /* Credits AND forgets: children[i] is now the former tail, so
             * the index stays put. The failure propagation inside may
             * signal every remaining sibling — the same walk the envelope
             * path has always run from here. */
            /* A FAILED child's note travels with its record:
             * taken here, after the acquire load of the state above, and
             * handed to the credit, which keeps the first one. */
            char *note = NULL;
            if (record != NULL && state == VELO_CREDIT_FAILED) {
                note = record->fail_note;
                record->fail_note = NULL;
                bool weak = record->fail_note_weak;
                if (!nursery->failed) {
                    nursery->fail_note_weak = weak;
                } else if (nursery->fail_note_weak && !weak && note != NULL) {
                    /* A reader that left says less than a real fault does. */
                    free(nursery->fail_note);
                    nursery->fail_note = note;
                    nursery->fail_note_weak = false;
                    note = NULL;
                }
            }
            velo_nursery_credit(nursery, nursery->children[i].id, i,
                                state == VELO_CREDIT_DONE, NULL, 0, on_done,
                                ctx, note);
            continue;
        }
        i++;
    }
}

/* Does this scope track `child_id` as an outstanding child? */
static bool
velo_nursery_tracks(const velo_nursery_t *nursery, int child_id)
{
    for (int i = 0; i < nursery->child_count; i++) {
        if (nursery->children[i].id == child_id) {
            return true;
        }
    }
    return false;
}

/* THE DEMUX. Which of the owner's live scopes owns this sender — `self`, a
 * sibling on the nursery stack, or none?
 *
 * `self` is tested first, both because it is the answer for every single-scope
 * owner (the overwhelming majority, and the whole walk is skipped for them once
 * it hits) and because a scope must always credit itself in preference to a
 * stale entry elsewhere. NULL means no scope claims it: the caller then falls
 * back to crediting `self`, which is exactly what this function's absence used
 * to do for every envelope. */
static velo_nursery_t *
velo_nursery_owning(velo_nursery_t *self, velo_task_header_t *owner,
                    int sender_id)
{
    if (velo_nursery_tracks(self, sender_id)) {
        return self;
    }
    struct velo_nursery **head = velo_task_nurseries_of(owner);
    if (head == NULL) {
        return NULL;
    }
    for (velo_nursery_t *n = *head; n != NULL; n = n->enclosing) {
        if (n != self && velo_nursery_tracks(n, sender_id)) {
            return n;
        }
    }
    return NULL;
}

/* Hand a completion envelope over to the scope that owns it, to be credited
 * when that scope drains. Takes ownership of `env` on success. false only on an
 * allocation failure. */
static bool
velo_nursery_defer(velo_nursery_t *target, velo_message_envelope_t *env)
{
    if (target->pending_count == target->pending_cap) {
        int newcap = velo_nursery_grown_cap(
            target->pending_cap, VELO_CONFIG_NURSERY_INITIAL_PENDING_CAP);
        if (newcap == 0) {
            VELO_WARNING("velo_nursery_defer: pending queue cannot grow "
                         "past %d",
                         VELO_NURSERY_MAX_CAP);
            return false;
        }
        /* Both casts are required: see the note in velo_nursery_fini on the
         * multilevel pointer conversion an array of pointers forces. */
        velo_message_envelope_t **grown = (velo_message_envelope_t **)realloc(
            (void *)target->pending, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        target->pending = grown;
        target->pending_cap = newcap;
    }
    target->pending[target->pending_count++] = env;
    return true;
}

int
velo_nursery_drain(velo_nursery_t *nursery, velo_task_header_t *owner,
                   velo_nursery_on_done_t on_done, void *ctx)
{
    if (!nursery) {
        return 0;
    }

    /* The demux resolves the scope stack from the @p owner PARAMETER, not from
     * nursery->owner, because the stack that matters is the one sharing the
     * mailbox being drained. They are the same task at every call site; assert
     * it rather than leave the coincidence unstated, since a divergence would
     * hand envelopes to another task's scopes. (A hand-built nursery that never
     * went through init has no owner pointer to compare.) */
    assert(nursery->owner == NULL || nursery->owner == owner);

    /* Deferred completions FIRST. They reached the mailbox before anything
     * still in it — a sibling scope's drain merely moved them out of the ring —
     * so taking them first is what keeps this scope's view FIFO. */
    for (int i = 0; i < nursery->pending_count; i++) {
        velo_message_envelope_t *env = nursery->pending[i];
        velo_nursery_credit(nursery, env->sender_task_id, -1,
                            env->message_type == VELO_TASK_DONE_MSG_TYPE,
                            env->payload, env->payload_size, on_done, ctx,
                            NULL);
        free(env);
    }
    nursery->pending_count = 0;

    velo_task_mailbox_t *mbox = velo_task_mailbox_of(owner);
    if (!mbox) {
        /* Nothing to walk, but the counters still count (a hand-built
         * nursery on a light owner cannot be woken, yet a drain that is
         * polled must still see its children end). */
        velo_nursery_settle(nursery, on_done, ctx);
        return nursery->outstanding;
    }

    /* Mailbox-consumer contract: drain everything, copy payloads out before
     * discarding, free each heap-owned envelope. See docs/mailbox-consumer.md.
     * "Everything" is literal and load-bearing here: a completion left in the
     * ring would not re-wake this task (the wake fires when a message is
     * DELIVERED, and this one already was), so the join would park on a message
     * it had itself declined to take. That is why a foreign completion is
     * handed to its scope rather than left in place.
     */
    while (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
        /* Pop before deciding: whoever peeks a FIFO ring must take the slot to
         * make progress, so this drain owns the envelope from here on and every
         * arm below either frees it or transfers that ownership. */
        velo_task_mailbox_pop_discard(mbox);

        bool is_done = env->message_type == VELO_TASK_DONE_MSG_TYPE;
        bool is_fail = env->message_type == VELO_TASK_FAIL_MSG_TYPE;
        if (is_done || is_fail) {
            velo_nursery_t *scope =
                velo_nursery_owning(nursery, owner, env->sender_task_id);
            if (scope != NULL && scope != nursery) {
                if (velo_nursery_defer(scope, env)) {
                    /* Stop TRACKING the child right here, in the scope that
                     * owns it — not when that scope finally credits the
                     * envelope. The two facts are separate: `outstanding` is
                     * "completions I have not accounted yet" and waits for the
                     * credit, but `children[]` is "children I may still have to
                     * CANCEL", and this child is provably finished. Leaving it
                     * listed would break the invariant velo_nursery_cancel and
                     * velo_nursery_abandon both rely on — that every id there
                     * addresses a LIVE child — so a cancel during the handover
                     * window could signal TERMINATE to whatever unrelated task
                     * had since been given that recycled registry slot. */
                    velo_nursery_forget_child(scope, env->sender_task_id);
                    continue; /* the owning scope holds it now */
                }
                /* Out of memory. Credit the sibling's ACCOUNTING anyway and
                 * lose only the payload: a scope that never learns its child
                 * finished can never close, and a hang is a strictly worse
                 * outcome than a dropped result. Its on_done belongs to its own
                 * join and is not ours to call, hence NULL. */
                VELO_WARNING("velo_nursery_drain: cannot hand child %d's "
                             "completion to its own scope on task %d; "
                             "crediting it without its payload",
                             env->sender_task_id, nursery->owner_id);
                velo_nursery_credit(scope, env->sender_task_id, -1, is_done,
                                    NULL, 0, NULL, NULL, NULL);
            } else if (scope == NULL) {
                /* ORPHANED: no live scope of this owner tracks the sender, so
                 * there is nobody it can honestly be credited to. Crediting
                 * whichever scope happens to be draining would be a real
                 * defect: the shape that reaches it is giving a scope up
                 * (cancel + fini) while a child still runs — cancel leaves the
                 * child's report_to intact, so its terminal report lands after
                 * its scope has gone — and the stray then satisfies a LIVE join
                 * with a payload-less completion, closes it early, and strands
                 * that scope's own child, whose report arrives to find the
                 * owner unregistered.
                 *
                 * Safe because a tracked child is the ONLY thing that can
                 * produce a completion addressed here: both report paths
                 * (velo_subtask_report and the runtime's
                 * velo_task_notify_owner) stamp sender = the child's registry
                 * index, which is what velo__nursery_spawn recorded. */
                VELO_DEBUG("velo_nursery_drain: dropping an orphaned "
                           "completion from child %d — no live scope of task "
                           "%d tracks it",
                           env->sender_task_id, nursery->owner_id);
            } else {
                velo_nursery_credit(nursery, env->sender_task_id, -1, is_done,
                                    env->payload, env->payload_size, on_done,
                                    ctx, NULL);
            }
        } else {
            /* The owner's mailbox is expected to be nursery-dedicated; a
             * foreign message is freed here but uncounted, so flag the protocol
             * mix. */
            VELO_DEBUG("velo_nursery_drain: dropping non-completion message "
                       "type %d on a nursery owner's mailbox",
                       env->message_type);
        }

        free(env);
    }

    /* ENVELOPES BEFORE RECORDS, and the order is load-bearing: a cooperative
     * child's record reads REPORTED, which the settle leaves alone, and its
     * envelope — already in the mailbox on the local path — is what credits
     * and forgets it above. Settling first would be harmless for it (the
     * settle credits only DONE/FAILED/LOST) but the drain would then return
     * with the counters unread for the children that DID end terminally. */
    velo_nursery_settle(nursery, on_done, ctx);

    /* A cancel the bus refused is retried on every wake (the
     * contract is at velo_nursery_signal_children): the children whose
     * signals landed end and credit — that is the wake — and their lane
     * slots are free again. Only the PENDING records are sent. */
    if (nursery->signal_pending) {
        velo_nursery_signal_children(nursery, nursery->signal_spare_sync_call,
                                     /*retry_only=*/true, 0);
    }

    return nursery->outstanding;
}

/* Shared body for the success/failure cooperative reports. */
static bool
velo_subtask_report(velo_task_header_t *self, int parent_id, int message_type,
                    const void *data, size_t size)
{
    if (!self) {
        return false;
    }

    int my_id = (int)VELO_TASK_INDEX(self->task_id);
    /* THE GENERATION CHECK (types.h owner_gen): a recycled parent slot means
     * this completion is undeliverable FOREVER, not retryable — send would
     * hand it to a stranger. Report nowhere, clear the back-link so the
     * terminal path does not retry against the same stale slot, unregister,
     * and tell the caller the report is settled (returning false would spin
     * its retry loop for a parent that cannot exist again).
     *
     * GATED ON report_to == parent_id, the field owner_gen is DEFINED
     * against (types.h): owner_gen is the generation of the registration
     * report_to names, and parent_id is a caller-supplied argument. A caller
     * reporting to a live parent that never stamped this child (the public
     * velo_subtask_complete with a hand-arranged parent) must not have its
     * delivery silently refused-as-settled by comparing a gen the child
     * never recorded. */
    if (parent_id > 0 && parent_id == (int)self->report_to &&
        parent_id < VELO_CONFIG_MAX_TASKS &&
        g_velo_task_registry_gens[parent_id] != self->owner_gen) {
        self->report_to = 0;
        /* Settled forever counts as reported: the record must not read
         * PENDING when the unregister below detaches it, or it would be
         * marked LOST and warned about. */
        velo_credit_mark_reported(my_id);
        velo_task_unregister(my_id);
        return true;
    }
    bool delivered = velo_task_send(my_id, parent_id, message_type, data, size);

    /* Leave the registry only once the completion is actually delivered: until
     * then the child is still outstanding and must stay addressable (a failed
     * send is retried). Clearing report_to stops the scheduler's terminal path
     * from reporting us a second time — and marking the completion record
     * REPORTED stops it from CREDITING us a second time: the
     * envelope carries this completion, so the counters must not. Marked
     * before the unregister, which detaches the record.
     *
     * RAW rather than the guarded velo_task_unregister_task, for the same
     * reason as velo_task_notify_owner's: a task unregistering ITSELF while
     * running cannot be naming a recycled id. */
    if (delivered) {
        self->report_to = 0;
        velo_credit_mark_reported(my_id);
        velo_task_unregister(my_id);
    }

    return delivered;
}

bool
velo_subtask_complete(velo_task_header_t *self, int parent_id, const void *data,
                      size_t size)
{
    return velo_subtask_report(self, parent_id, VELO_TASK_DONE_MSG_TYPE, data,
                               size);
}

bool
velo_subtask_fail(velo_task_header_t *self, int parent_id, const void *data,
                  size_t size)
{
    return velo_subtask_report(self, parent_id, VELO_TASK_FAIL_MSG_TYPE, data,
                               size);
}

bool
velo_nursery_failed(const velo_nursery_t *nursery)
{
    return nursery != NULL && nursery->failed;
}

const char *
velo_nursery_fail_note(const velo_nursery_t *nursery)
{
    return nursery != NULL && nursery->failed ? nursery->fail_note : NULL;
}

void
velo_nursery_set_isolate(velo_nursery_t *nursery, bool isolate)
{
    if (!nursery) {
        return;
    }
    nursery->isolate = isolate;
}

bool
velo_nursery_set_memory_budget(velo_nursery_t *nursery, int64_t limit)
{
    if (nursery == NULL || limit <= 0 || nursery->budget_installed) {
        return true;
    }
    velo_memory_budget_t *own =
        velo_memory_budget_create(limit, nursery->budget);
    if (own == NULL) {
        return false;
    }
    if (nursery->owner != NULL) {
        velo_memory_budget_t *saved =
            velo_memory_budget_retain(velo_task_memory_budget(nursery->owner));
        if (!velo_task_memory_budget_set(nursery->owner, own)) {
            velo_memory_budget_release(saved);
            velo_memory_budget_release(own);
            return false;
        }
        nursery->budget_saved = saved;
        nursery->budget_installed = true;
    }
    velo_memory_budget_release(nursery->budget);
    nursery->budget = own;
    return true;
}

bool
velo_nursery_set_session(velo_nursery_t *nursery, velo_session_t *session)
{
    if (nursery == NULL || nursery->owner == NULL ||
        nursery->session_installed) {
        return true;
    }
    velo_session_t *saved =
        velo_session_retain(velo_task_session(nursery->owner));
    if (!velo_task_session_set(nursery->owner, session)) {
        velo_session_release(saved);
        return false;
    }
    nursery->session_saved = saved;
    nursery->session_installed = true;
    return true;
}

uint32_t
velo_nursery_contained_faults(const velo_nursery_t *nursery)
{
    return nursery != NULL ? nursery->contained_faults : 0;
}
