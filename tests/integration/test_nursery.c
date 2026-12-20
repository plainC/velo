/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery.c
 * @brief Integration test: structured-concurrency spawn/join via velo_nursery.
 *
 * A messaging-tier parent spawns N light child tasks, each of which yields a
 * few times (to prove they run concurrently) then reports a distinct integer
 * result with velo_subtask_complete. The parent joins by draining completion
 * messages and parking with VELO_TASK_BLOCK_RECEIVE until none are outstanding,
 * collecting every result. Drives real tasks through the engine + scheduler.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h" /* velo_task_unwind_park (FP-S2 give-up case) */

#include "unity.h"

/* ========================================================================== */
/* Child task: yield a few times, then report a result and succeed */
/* ========================================================================== */

enum {
    FAIL_NONE = 0,
    FAIL_UNCAUGHT = 1, /* return FAILURE without reporting (runtime reports) */
    FAIL_COOPERATIVE = 2, /* call velo_subtask_fail, then succeed */
};

typedef struct {
    velo_task_header_t header; /* light tier — children only send */
    int parent_id;
    int result;
    int yields_left;
    int fail_mode; /* one of FAIL_* */
} child_task_t;

static velo_task_status_t
child_run(velo_task_header_t *self)
{
    child_task_t *c = VELO_CONTAINER_OF(self, child_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (c->yields_left > 0) {
        c->yields_left--;
        VELO_TASK_YIELD(self);
    }
    if (c->fail_mode == FAIL_UNCAUGHT) {
        /* Fail without reporting: the scheduler's terminal path must still tell
         * the parent (FAIL completion) and unregister us, so the join cannot
         * hang and no dangling registry slot is left. */
        VELO_RAISE_EXCEPTION(self, 42, "child failed");
        VELO_TASK_FAIL(self);
    }
    if (c->fail_mode == FAIL_COOPERATIVE) {
        velo_subtask_fail(self, c->parent_id, NULL, 0);
        VELO_TASK_SUCCEED(self); /* reported already; no double-report */
    }
    /* Report completion to the parent; retry on a yield if its mailbox is full
     * (won't happen at these sizes, but the contract allows a transient false).
     */
    if (!velo_subtask_complete(self, c->parent_id, &c->result,
                               sizeof(c->result))) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    /* Cancelled: report a negative sentinel so the parent's join still
     * decrements for us (the terminate phase cannot yield-retry; the mailbox
     * has ample capacity for the few children here). */
    {
        int cancelled = -1;
        velo_subtask_complete(self, c->parent_id, &cancelled,
                              sizeof(cancelled));
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Parent task: spawn children, then join them all                            */
/* ========================================================================== */

#define MAX_KIDS 8

/* Yield count that outlives any test: such a child never completes on its own,
 * so it only leaves via cancellation. */
#define YIELDS_UNBOUNDED 1000000

enum {
    CANCEL_NONE = 0,
    CANCEL_IMMEDIATE = 1,   /* cancel right after spawn (no child has run) */
    CANCEL_AFTER_DRAIN = 2, /* cancel once ≥1 child has completed normally */
    CANCEL_AFTER_ALL = 3    /* cancel once nothing is outstanding (a no-op) */
};

typedef struct {
    velo_messaging_task_header_t header; /* messaging tier — owns a mailbox */
    velo_nursery_t nursery;
    int num_children;
    child_task_t *children[MAX_KIDS];
    int cancel_mode;     /* one of CANCEL_* */
    int cancel_done;     /* guards the one-shot cancel */
    int collected_sum;   /* sum of normal (non-cancelled) child results */
    int collected_count; /* number of normal completions received */
    int cancelled_count; /* number of cancelled completions received */
    int failed_count;    /* number of failure completions received */
} parent_task_t;

VELO_TASK_STATES_2(P_SPAWN, P_JOIN);

/* A child reports a negative sentinel from its terminate: path; positives are
 * normal results. !ok marks a failed child (a FAIL completion). */
static void
collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    parent_task_t *p = (parent_task_t *)ctx;
    if (!ok) {
        p->failed_count++;
        return;
    }
    if (size >= sizeof(int)) {
        int result;
        memcpy(&result, payload, sizeof(result));
        if (result < 0) {
            p->cancelled_count++;
        } else {
            p->collected_sum += result;
            p->collected_count++;
        }
    }
}

static velo_task_status_t
parent_run(velo_task_header_t *self)
{
    parent_task_t *p = VELO_CONTAINER_OF(self, parent_task_t, header.base);

    /* A BLOCKED_RECEIVE wake re-enters in READY; user_state drives the phase.
     */
    static const velo_task_spawn_t parent_spawns[] = {
        {"child", child_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "parent", "Nursery test parent",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = parent_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, P_SPAWN, P_JOIN);

P_SPAWN_label:
    for (int i = 0; i < p->num_children; i++) {
        p->children[i]->parent_id = velo_nursery_owner_id(&p->nursery);
        TEST_ASSERT_TRUE_MESSAGE(
            VELO_NURSERY_SPAWN(&p->nursery, &p->children[i]->header),
            "spawn rejected — the child cap or task registry is exhausted");
    }
    if (p->cancel_mode == CANCEL_IMMEDIATE) {
        /* Cancellation joins: signal every child, then fall into the same
         * drain/park loop until each acknowledges via its terminate: path. */
        velo_nursery_cancel(&p->nursery);
        p->cancel_done = 1;
    }
    self->user_state = P_JOIN;
    /* fall through to the join */

P_JOIN_label:
    velo_nursery_drain(&p->nursery, self, collect_cb, p);
    if (p->cancel_mode == CANCEL_AFTER_DRAIN && !p->cancel_done &&
        p->collected_count > 0) {
        /* At least one child finished normally and was forgotten by the drain;
         * cancel the rest — only still-outstanding ids are signalled, never the
         * completed child's (now recyclable) slot. */
        velo_nursery_cancel(&p->nursery);
        p->cancel_done = 1;
    }
    if (p->cancel_mode == CANCEL_AFTER_ALL && !p->cancel_done &&
        p->nursery.outstanding == 0) {
        /* Every child already completed: cancel must be a harmless no-op (no
         * outstanding ids are tracked, so nothing is signalled). */
        velo_nursery_cancel(&p->nursery);
        p->cancel_done = 1;
    }
    if (p->nursery.outstanding > 0) {
        VELO_TASK_BLOCK_RECEIVE(self); /* park; woken on the next completion */
    }
    VELO_TASK_SUCCEED(self); /* all children joined */

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness */
/* ========================================================================== */

/* Spawn `n` children with the given results, join them through a real engine,
 * and return the parent for inspection (caller frees it; children free
 * themselves on completion). The first `n - n_unbounded` children yield
 * `yields` times (so they complete); the trailing `n_unbounded` yield
 * effectively forever (so they only leave via cancellation). `cancel_mode`
 * selects the cancel timing.
 */
static parent_task_t *
run_nursery_full(int n, const int *results, int yields, int n_unbounded,
                 int cancel_mode, int first_fail_mode)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    /* The parent's lifetime is owned by this harness, not the ready queue: it
     * reaches SUCCESS while still queued (refc 2->1, never 0), so the runtime's
     * velo_task_destroy drops only the queue reference and the harness
     * bare-frees it below. (Children, by contrast, are owned by the queue and
     * self-free.) */
    parent_task_t *parent = (parent_task_t *)calloc(1, sizeof(parent_task_t));
    TEST_ASSERT_NOT_NULL(parent);
    velo_messaging_task_header_init(&parent->header, 30, parent_run);
    velo_nursery_init(&parent->nursery, &parent->header.base);
    parent->num_children = n;
    parent->cancel_mode = cancel_mode;

    for (int i = 0; i < n; i++) {
        child_task_t *child = (child_task_t *)calloc(1, sizeof(child_task_t));
        TEST_ASSERT_NOT_NULL(child);
        velo_task_header_init(&child->header, 31, child_run);
        child->result = results[i];
        child->yields_left = (i >= n - n_unbounded) ? YIELDS_UNBOUNDED : yields;
        child->fail_mode = (i == 0) ? first_fail_mode : FAIL_NONE;
        parent->children[i] = child;
    }

    parent->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &parent->header.base);
    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    velo_nursery_fini(&parent->nursery); /* owner leaves the registry */

    return parent;
}

static parent_task_t *
run_nursery(int n, const int *results, int yields)
{
    return run_nursery_full(n, results, yields, /*n_unbounded=*/0, CANCEL_NONE,
                            FAIL_NONE);
}

void
setUp(void)
{
    /* Clean scheduler-id space per case so the parent's home (assigned in
     * velo_nursery_init from the running scheduler) stays consistent. */
    velo_init();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

void
test_nursery_joins_three_children(void)
{
    const int results[3] = {10, 20, 30};
    parent_task_t *parent = run_nursery(3, results, /*yields=*/2);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(3, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(60, parent->collected_sum);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

void
test_nursery_zero_children_joins_immediately(void)
{
    parent_task_t *parent = run_nursery(0, NULL, 0);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(0, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* A child that yields 0 times completes (and may deliver its result) before the
 * parent first drains — the drain must still account it without losing the
 * join. */
void
test_nursery_child_completes_before_park(void)
{
    const int results[1] = {42};
    parent_task_t *parent = run_nursery(1, results, /*yields=*/0);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(1, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(42, parent->collected_sum);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* Cancellation joins: children that would yield effectively forever are flipped
 * to TERMINATING by velo_nursery_cancel; each runs its terminate: path, reports
 * a cancelled completion, and self-frees. The parent's drain/park loop
 * completes once every child has acknowledged. */
void
test_nursery_cancel_terminates_children(void)
{
    const int results[3] = {10, 20, 30}; /* never delivered — all cancelled */
    parent_task_t *parent =
        run_nursery_full(3, results, /*yields=*/0,
                         /*n_unbounded=*/3, CANCEL_IMMEDIATE, FAIL_NONE);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(3, parent->cancelled_count);
    TEST_ASSERT_EQUAL_INT(0, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* velo_nursery_abandon: an owner that GIVES UP waiting (its cleanup budget
 * expired) disowns its still-outstanding children instead of leaving them
 * pointing at it.
 *
 * Two things must both hold, and the second is the one that is easy to miss.
 * The child must stop reporting — the delivery-generation check
 * (velo_task_notify_owner) already refuses a completion aimed at a recycled
 * owner slot, but a refused delivery is still a wasted report and abandon's
 * contract is that a disowned child composes none. Since gitea #447 S2 the
 * disown is the child's COMPLETION RECORD moved to ABANDONED (the owner no
 * longer writes the child's header: a placed child writes that word on its
 * own core), so the fixture mints the record exactly as velo__nursery_spawn
 * does, and the child's terminal takes the record arm: no envelope reaches
 * the owner's mailbox, and the child clears its own back-link. And the child
 * must still RELEASE ITS OWN SLOT when it finishes: the no-owner path used to
 * return before its velo_task_unregister — leaving g_velo_task_registry naming
 * a freed task, one permanently-lost slot per abandoned child. */
void
test_nursery_abandon_disowns_children_without_leaking_slots(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_messaging_task_header_t owner;
    velo_messaging_task_header_init(&owner, 0, NULL);
    velo_nursery_t nursery;
    velo_nursery_init(&nursery, &owner.base);
    TEST_ASSERT_TRUE(nursery.owner_id > 0);

    /* A child registered and back-linked exactly as a spawn leaves it. */
    velo_task_header_t *child = calloc(1, sizeof(*child));
    TEST_ASSERT_NOT_NULL(child);
    velo_task_header_init(child, 0, NULL);
    int child_id = velo_task_register(child);
    /* A plain `if` bail, not only an assert: clang-analyzer cannot see that
     * Unity's TEST_ASSERT_* aborts, so the raw g_velo_task_registry[child_id]
     * reads below need an analyzer-visible range proof (the same idiom as
     * test_pipeline.c's registry_slot). */
    if (child_id <= 0 || child_id >= VELO_CONFIG_MAX_TASKS) {
        free(child);
        TEST_FAIL_MESSAGE("fixture: child registration failed");
        return;
    }
    child->task_id =
        VELO_TASK_MAKE_ID(child_id, (uint32_t)sched->header.task_id);
    child->report_to = (uint32_t)nursery.owner_id;
    child->owner_gen = g_velo_task_registry_gens[nursery.owner_id];
    TEST_ASSERT_TRUE(velo_nursery_reserve(&nursery));
    /* ...with its completion record, as velo__nursery_spawn_on attaches it
     * (gitea #447 S0/S2): the owner's reference in records[], the child's
     * through g_velo_task_credit. */
    nursery.credit = velo_credit_block_create(
        nursery.owner_id, g_velo_task_registry_gens[nursery.owner_id],
        (uint32_t)sched->header.task_id);
    TEST_ASSERT_NOT_NULL(nursery.credit);
    velo_credit_record_t *record = velo_credit_record_create(nursery.credit);
    TEST_ASSERT_NOT_NULL(record);
    atomic_store_explicit(&g_velo_task_credit[child_id], record,
                          memory_order_seq_cst);
    nursery.records[nursery.child_count] = record;
    nursery.children[nursery.child_count++] = velo_task_slot_record(child_id);
    nursery.outstanding++;

    velo_nursery_abandon(&nursery);

    /* The disown is the record (the child's own reference keeps it readable
     * until its unregister): ABANDONED, and this scope's slot released. The
     * child's header is untouched — its back-link still names the owner. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        (int)VELO_CREDIT_ABANDONED,
        (int)atomic_load_explicit(&record->state, memory_order_acquire),
        "abandon left the child's record PENDING — its terminal would credit "
        "a scope that has stopped listening");
    TEST_ASSERT_EQUAL_INT((int)nursery.owner_id, (int)child->report_to);
    TEST_ASSERT_EQUAL_INT(0, nursery.outstanding);
    TEST_ASSERT_EQUAL_INT(0, nursery.child_count);

    /* The child now finishes. Its terminal takes the record arm: no report
     * composed (the owner's mailbox stays empty), its own back-link cleared,
     * and the slot freed even though there is nobody to report to. */
    velo_task_notify_owner(child, true);
    TEST_ASSERT_TRUE_MESSAGE(
        velo_task_mailbox_is_empty(velo_task_mailbox_of(&owner.base)),
        "a disowned child still composed a completion report for an owner "
        "that is about to unregister");
    TEST_ASSERT_EQUAL_INT(0, (int)child->report_to);
    TEST_ASSERT_NULL_MESSAGE(
        g_velo_task_registry[child_id],
        "a disowned child leaked its registry slot — the slot is never reused "
        "and every consumer that walks it now reads a freed task");

    free(child);
    velo_nursery_fini(&nursery);
    velo_task_mailbox_destroy(velo_task_mailbox_of(&owner.base));
    velo_scheduler_destroy(sched);
}

/* THE OWNER-DIRECTION ABA PIN. A child's owner dies and its registry slot
 * recycles to a STRANGER before the child's terminal report goes out. Ids
 * alone cannot tell the stranger from the owner — report_to still names the
 * index, and before the delivery generation check the DONE landed in the
 * stranger's mailbox, whose own drain would credit a child it never spawned,
 * join early, and free memory its real children still hold. The generation
 * check (g_velo_task_registry_gens vs the header's owner_gen, tested in
 * velo_task_notify_owner) must refuse the delivery — and still free the
 * reporter's own slot, exactly as the disowned arm does. */
void
test_nursery_stale_report_refused_at_recycled_owner_slot(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    /* The stranger must land on the owner's EXACT index (the mis-delivery
     * needs a live mailbox at the same slot). The register cursor ROTATES —
     * it deliberately avoids handing back a just-freed slot — so the loop
     * below walks it around until the owner's index comes back. */
    velo_messaging_task_header_t owner;
    velo_messaging_task_header_init(&owner, 0, NULL);
    int owner_id = velo_task_register(&owner.base);
    TEST_ASSERT_TRUE(owner_id > 0);

    /* A child stamped exactly as a spawn leaves it: back-link + the owner
     * slot's generation at spawn time. */
    velo_task_header_t *child = calloc(1, sizeof(*child));
    TEST_ASSERT_NOT_NULL(child);
    velo_task_header_init(child, 0, NULL);
    int child_id = velo_task_register(child);
    /* A plain `if` bail, not only an assert: clang-analyzer cannot see that
     * Unity's TEST_ASSERT_* aborts, so the raw g_velo_task_registry[child_id]
     * reads below need an analyzer-visible range proof (the same idiom as
     * test_pipeline.c's registry_slot). */
    if (child_id <= 0 || child_id >= VELO_CONFIG_MAX_TASKS) {
        free(child);
        TEST_FAIL_MESSAGE("fixture: child registration failed");
        return;
    }
    child->task_id =
        VELO_TASK_MAKE_ID(child_id, (uint32_t)sched->header.task_id);
    child->report_to = (uint32_t)owner_id;
    child->owner_gen = g_velo_task_registry_gens[owner_id];

    /* The owner dies; a stranger recycles its slot — messaging tier with a
     * live mailbox at the SAME index and the same home scheduler, so absent
     * the generation check the send below would succeed. */
    velo_task_unregister(owner_id);
    velo_messaging_task_header_t stranger;
    velo_messaging_task_header_init(&stranger, 0, NULL);
    /* Bounded: the rotating cursor visits every free index once per lap, so
     * the owner's freed slot comes back within one sweep of the registry. */
    int stranger_id = -1;
    for (int spin = 0; spin < VELO_CONFIG_MAX_TASKS; spin++) {
        stranger_id = velo_task_register(&stranger.base);
        if (stranger_id == owner_id) {
            break;
        }
        velo_task_unregister(stranger_id);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        owner_id, stranger_id,
        "fixture: the stranger must recycle the owner's slot");
    stranger.base.task_id =
        VELO_TASK_MAKE_ID(stranger_id, (uint32_t)sched->header.task_id);

    velo_task_notify_owner(child, true);

    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&stranger.base);
    TEST_ASSERT_NOT_NULL(mbox);
    TEST_ASSERT_TRUE_MESSAGE(
        velo_task_mailbox_is_empty(mbox),
        "a completion aimed at a dead owner was delivered to the stranger "
        "recycling its slot — the delivery generation check did not refuse "
        "it");
    TEST_ASSERT_NULL_MESSAGE(
        g_velo_task_registry[child_id],
        "a refused report must still free the reporter's own slot, exactly "
        "as the disowned arm does");

    free(child);
    velo_task_unregister(stranger_id);
    velo_task_mailbox_destroy(velo_task_mailbox_of(&stranger.base));
    velo_task_mailbox_destroy(velo_task_mailbox_of(&owner.base));
    velo_scheduler_destroy(sched);
}

/* THE CHILD-DIRECTION ABA PIN, and the case the old back-link test was blind
 * to BY CONSTRUCTION: a child unregisters with its id still listed (the
 * past-full-mailbox shape), and the recycled slot's new occupant reports to
 * the SAME owner — so report_to == owner_id passes, and before generations
 * were the identity, velo_nursery_cancel TERMINATED the stranger. The
 * generation recorded at spawn no longer matches the slot's, so cancel must
 * skip it. */
void
test_nursery_cancel_skips_recycled_child_slot(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);

    velo_messaging_task_header_t owner;
    velo_messaging_task_header_init(&owner, 0, NULL);
    velo_nursery_t nursery;
    velo_nursery_init(&nursery, &owner.base);
    TEST_ASSERT_TRUE(nursery.owner_id > 0);

    /* A child listed exactly as a spawn leaves it... */
    velo_task_header_t child;
    velo_task_header_init(&child, 0, NULL);
    int child_id = velo_task_register(&child);
    TEST_ASSERT_TRUE(child_id > 0);
    child.task_id =
        VELO_TASK_MAKE_ID(child_id, (uint32_t)sched->header.task_id);
    child.report_to = (uint32_t)nursery.owner_id;
    child.owner_gen = g_velo_task_registry_gens[nursery.owner_id];
    TEST_ASSERT_TRUE(velo_nursery_reserve(&nursery));
    /* ...record included (gitea #447 S2: the record slot is cancel's DISOWN
     * filter, so a record-less entry would be skipped for that reason and
     * the generation would never be the thing under test). */
    nursery.credit = velo_credit_block_create(
        nursery.owner_id, g_velo_task_registry_gens[nursery.owner_id],
        (uint32_t)sched->header.task_id);
    TEST_ASSERT_NOT_NULL(nursery.credit);
    velo_credit_record_t *record = velo_credit_record_create(nursery.credit);
    TEST_ASSERT_NOT_NULL(record);
    atomic_store_explicit(&g_velo_task_credit[child_id], record,
                          memory_order_seq_cst);
    nursery.records[nursery.child_count] = record;
    nursery.children[nursery.child_count++] = velo_task_slot_record(child_id);
    nursery.outstanding++;

    /* ...which then unregisters with its id STILL LISTED (a completion is
     * forgotten only when the owner's drain pops it, and a full mailbox drops
     * the report), and a stranger recycles the slot — reporting to the SAME
     * owner, as a task this owner spawned under a later scope legitimately
     * would. */
    velo_task_unregister(child_id);
    velo_task_header_t stranger;
    velo_task_header_init(&stranger, 0, NULL);
    /* The register cursor ROTATES (it avoids handing back a just-freed
     * slot); walk it around until the child's index comes back — the
     * recycle this case is about. Bounded: one lap visits every free
     * index. */
    int stranger_id = -1;
    for (int spin = 0; spin < VELO_CONFIG_MAX_TASKS; spin++) {
        stranger_id = velo_task_register(&stranger);
        if (stranger_id == child_id) {
            break;
        }
        velo_task_unregister(stranger_id);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        child_id, stranger_id,
        "fixture: the stranger must recycle the child's slot");
    stranger.task_id =
        VELO_TASK_MAKE_ID(stranger_id, (uint32_t)sched->header.task_id);
    stranger.report_to = (uint32_t)nursery.owner_id;

    velo_nursery_cancel(&nursery);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_INIT, (int)stranger.sched_state,
        "cancel TERMINATED a stranger in a recycled child slot — its "
        "back-link matched, and only the spawn-time generation could tell "
        "them apart");

    velo_task_unregister(stranger_id);
    /* The listed id was never a completion: drop this scope's record
     * reference by hand (the child's went with its unregister) and forget. */
    velo_credit_record_release(nursery.records[0]);
    nursery.records[0] = NULL;
    nursery.child_count = 0;
    nursery.outstanding = 0;
    velo_nursery_fini(&nursery);
    velo_task_mailbox_destroy(velo_task_mailbox_of(&owner.base));
    velo_scheduler_destroy(sched);
}

/* Partial cancel: one child completes normally before the parent cancels the
 * rest. The completed child's id has already been forgotten by the drain, so
 * velo_nursery_cancel signals only the two still-outstanding children — never
 * the first child's now-recyclable registry slot. The join still completes with
 * mixed results. */
void
test_nursery_partial_cancel_mixes_results(void)
{
    /* child[0] yields 0 (completes, result 10); child[1..2] yield forever. */
    const int results[3] = {10, 20, 30};
    parent_task_t *parent =
        run_nursery_full(3, results, /*yields=*/0,
                         /*n_unbounded=*/2, CANCEL_AFTER_DRAIN, FAIL_NONE);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(1, parent->collected_count); /* child[0] finished */
    TEST_ASSERT_EQUAL_INT(10, parent->collected_sum);
    TEST_ASSERT_EQUAL_INT(2, parent->cancelled_count); /* the other two */
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* Cancelling after every child has already completed is a harmless no-op: no
 * child is terminated, and the join finishes with all normal results. */
void
test_nursery_cancel_after_all_complete_is_noop(void)
{
    const int results[3] = {10, 20, 30};
    parent_task_t *parent =
        run_nursery_full(3, results, /*yields=*/0,
                         /*n_unbounded=*/0, CANCEL_AFTER_ALL, FAIL_NONE);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(3, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(60, parent->collected_sum);
    TEST_ASSERT_EQUAL_INT(0, parent->cancelled_count); /* nobody cancelled */
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* Cancel the full MAX_KIDS fan-out at once: every child is unbounded, so all
 * are terminated and joined. Exercises the child-id tracking/forget across a
 * fuller array. */
void
test_nursery_cancel_full_fanout(void)
{
    const int results[MAX_KIDS] = {1, 2, 3, 4, 5, 6, 7, 8};
    parent_task_t *parent =
        run_nursery_full(MAX_KIDS, results, /*yields=*/0,
                         /*n_unbounded=*/MAX_KIDS, CANCEL_IMMEDIATE, FAIL_NONE);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_EQUAL_INT(MAX_KIDS, parent->cancelled_count);
    TEST_ASSERT_EQUAL_INT(0, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* The child-id array GROWS past its initial capacity — the property that makes
 * VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP a sizing hint rather than a cliff.
 * Exercised through velo_nursery_reserve directly, because reaching it via real
 * spawns would need a live scheduler and hundreds of tasks to prove one array
 * doubling.
 *
 * This replaces a test that asserted a spawn is REJECTED at the cap. That
 * rejection no longer exists: it was the condition under which spawning past
 * the cap corrupted the heap, and the fix was to stop having a cap. What still
 * needs pinning is that growth actually happens (and is freed), so nothing
 * silently reverts to a fixed 64. Run under AddressSanitizer for the free. */
void
test_nursery_child_array_grows(void)
{
    /* owner_id stays 0: reserve does not read it, and fini skips the
     * unregister for a non-positive id, so nothing has to be registered. */
    velo_nursery_t nursery = {0};

    /* Nothing is allocated until the first reserve. */
    TEST_ASSERT_NULL(nursery.children);
    TEST_ASSERT_EQUAL_INT(0, nursery.child_cap);

    /* Fill exactly the initial capacity, faking the spawn side by hand: each
     * successful reserve is worth one tracked child. */
    for (int i = 0; i < VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP; i++) {
        TEST_ASSERT_TRUE(velo_nursery_reserve(&nursery));
        /* Fill id AND generation as spawn does — the slot struct keeps
         * the pair in lock-step through the realloc by construction (the
         * former parallel arrays could desync, which is what this then
         * had to pin). */
        nursery.children[nursery.child_count] =
            (velo_task_slot_t){.id = i + 1, .gen = (uint8_t)(i + 1)};
        nursery.child_count++;
    }
    TEST_ASSERT_EQUAL_INT(VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP,
                          nursery.child_cap);

    /* One past it must GROW, not refuse. */
    TEST_ASSERT_TRUE_MESSAGE(
        velo_nursery_reserve(&nursery),
        "the initial capacity is a hint, not a ceiling — reserve must grow");
    TEST_ASSERT_GREATER_THAN_INT(VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP,
                                 nursery.child_cap);
    nursery.children[nursery.child_count] =
        (velo_task_slot_t){.id = 999, .gen = 0};
    nursery.child_count++;
    TEST_ASSERT_EQUAL_INT(VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP + 1,
                          nursery.child_count);
    /* The earlier ids AND their generations survived the realloc. */
    TEST_ASSERT_EQUAL_INT(1, nursery.children[0].id);
    TEST_ASSERT_EQUAL_INT(
        VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP,
        nursery.children[VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP - 1].id);
    TEST_ASSERT_EQUAL_UINT8(1, nursery.children[0].gen);
    TEST_ASSERT_EQUAL_UINT8(
        VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP,
        nursery.children[VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP - 1].gen);

    /* fini is the array's only free point, and leaves the nursery reusable. */
    velo_nursery_fini(&nursery);
    TEST_ASSERT_NULL(nursery.children);
    TEST_ASSERT_EQUAL_INT(0, nursery.child_cap);
    TEST_ASSERT_EQUAL_INT(0, nursery.child_count);
}

/* Spawning from a thread bound to NO scheduler must reject cleanly. The path
 * matters because the disposal is asymmetric: velo_task_register takes no
 * reference and velo_scheduler_queue_task(NULL, ...) takes none either, so
 * registering first and discovering the NULL scheduler later would run the
 * ref_dec below on a child the task registry still named — freeing it under a
 * live registry slot (a use-after-free for any later send) while the nursery
 * had already counted it, hanging the drain. So the scheduler is resolved
 * BEFORE anything is registered or counted. */
void
test_nursery_spawn_rejects_when_unbound(void)
{
    /* owner_id stays 0, as in the growth test: it is never read here (the
     * spawn is rejected before it is touched), and the fini below would
     * otherwise unregister registry slot 1 — harmless today only because that
     * slot happens to be empty. */
    velo_nursery_t nursery = {0};
    nursery.child_count = 0;
    nursery.outstanding = 0;

    child_task_t *child = (child_task_t *)calloc(1, sizeof(child_task_t));
    TEST_ASSERT_NOT_NULL(child);
    velo_task_header_init(&child->header, 31, child_run);

    uint32_t saved = tl_velo_this_thread_scheduler_id;
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
    bool admitted = velo__nursery_spawn(&nursery, &child->header);
    tl_velo_this_thread_scheduler_id = saved;
    TEST_ASSERT_FALSE_MESSAGE(admitted,
                              "an unbound-thread rejection must be reported");

    /* Nothing was registered, counted, or recorded. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, nursery.child_count,
                                  "a rejected spawn must not be counted");
    TEST_ASSERT_EQUAL_INT(0, nursery.outstanding);
    /* Intentionally no free(child): spawn took ownership on rejection.
     * fini IS needed though: the reserve runs before the scheduler check, so a
     * rejected spawn still grew the child array. */
    velo_nursery_fini(&nursery);
}

/* An *uncaught* child failure must not hang the join: child[0] returns FAILURE
 * without reporting, so the scheduler's terminal path reports it (FAIL) and
 * unregisters it. The drain accounts it, latches `failed`, and cancels the
 * siblings — so the join still completes. ASAN proves the failed child freed
 * cleanly and left no dangling registry slot. */
void
test_nursery_uncaught_failure_propagates(void)
{
    /* child[0] fails on its first slice; child[1..2] would run forever. */
    const int results[3] = {10, 20, 30};
    parent_task_t *parent =
        run_nursery_full(3, results, /*yields=*/0, /*n_unbounded=*/2,
                         CANCEL_NONE, FAIL_UNCAUGHT);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_TRUE(velo_nursery_failed(&parent->nursery));
    TEST_ASSERT_EQUAL_INT(1, parent->failed_count);    /* the failed child */
    TEST_ASSERT_EQUAL_INT(2, parent->cancelled_count); /* siblings cancelled */
    TEST_ASSERT_EQUAL_INT(0, parent->collected_count);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* A cooperative failure (velo_subtask_fail) propagates the same way: failed
 * latched, siblings cancelled, join completes. */
void
test_nursery_cooperative_failure_propagates(void)
{
    const int results[3] = {10, 20, 30};
    parent_task_t *parent =
        run_nursery_full(3, results, /*yields=*/0, /*n_unbounded=*/2,
                         CANCEL_NONE, FAIL_COOPERATIVE);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          parent->header.base.sched_state);
    TEST_ASSERT_TRUE(velo_nursery_failed(&parent->nursery));
    TEST_ASSERT_EQUAL_INT(1, parent->failed_count);
    TEST_ASSERT_EQUAL_INT(2, parent->cancelled_count);
    TEST_ASSERT_EQUAL_INT(0, parent->nursery.outstanding);

    free(parent);
}

/* ========================================================================== */
/* FP-S2 (docs/fault-propagation-design.md §5.2 item 3): give-up-edge         */
/* non-interaction with a latched fault                                      */
/* ========================================================================== */

/* Fault propagation (FP-S1) taught the ONE normal drain-join per backend (VM
 * VELO_OP_DOMAIN_JOIN, native emit_domain_drain_join) to snapshot
 * velo_nursery_failed() and raise. The shutdown-deadline give-up edge lives in
 * a DIFFERENT emitter entirely — the terminate-label cleanup join
 * (lang_vm_cleanup_join / the native terminate label's cancel+drain+park) —
 * which FP-S1 did not touch and which never checks the latch (design §2.7:
 * "cleanup drains never raise"). This pins the CORE machinery both of those
 * emitters call through (velo_task_unwind_park + velo_nursery_credit/
 * _failed): a genuinely-abandoned join behaves identically whether or not a
 * SIBLING has ALSO already failed. There is no "raise" concept at this layer
 * to double-fire — that is entirely the language backends' job, and by
 * construction they never reach it from this path — so the property under
 * test is that the failed latch is neither consulted, cleared, nor allowed to
 * change the give-up/abandon outcome.
 *
 * The "never completes" half of the scenario is modelled exactly the way
 * test_unwind_park_give_up_releases_nothing (tests/unit/test_timer.c) models
 * it: an outstanding count that never drops. A REAL cooperative child cannot
 * reproduce genuine unresponsiveness on purpose — every wait a Velo task can
 * take (sleep, recv, a future, another nursery join) is cancelled and
 * reported within a couple of scheduler slices by velo_task_apply_signal
 * (task.h's termination contract), which this file's own
 * test_nursery_uncaught_failure_propagates proves for two children yielding
 * "forever" — so only a fabricated non-reporting slot can force the deadline
 * to be the thing that ends the wait, without leaking a real heap-allocated
 * task under this file's ASan tier. The FAIL credit alongside it, by
 * contrast, is entirely real: a genuinely spawned, genuinely failing child
 * (child_run's existing FAIL_UNCAUGHT mode), so velo_nursery_failed() is
 * latched by the SAME code path a language program's cleanup join drains
 * through. */

typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    child_task_t *failer;
    uint64_t deadline;
    int parks;
    bool gave_up;        /* fell through with outstanding still > 0 */
    bool failed_latched; /* velo_nursery_failed() read after the give-up */
} giveup_fail_owner_t;

static const velo_task_spawn_t giveup_fail_owner_spawns[] = {
    {"failer", child_run, {0, 1, 0}},
};

VELO_TASK_STATES_2(GU_SPAWN, GU_JOIN);

static velo_task_status_t
giveup_fail_owner_run(velo_task_header_t *self)
{
    giveup_fail_owner_t *o =
        VELO_CONTAINER_OF(self, giveup_fail_owner_t, header.base);
    VELO_TASK_INFO(0, 1, 0, "giveup_fail_owner",
                   "FP-S2 give-up / fail-latch non-interaction owner",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = giveup_fail_owner_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, GU_SPAWN, GU_JOIN);

GU_SPAWN_label:
    /* Mirrors the emitted cleanup: take the unwinding reference, spawn what
     * this scope owns, then cancel+join exactly as a terminate-label cleanup
     * would for a scope it is closing. */
    VELO_TASK_UNWIND_BEGIN(self);
    o->failer->parent_id = velo_nursery_owner_id(&o->nursery);
    TEST_ASSERT_TRUE_MESSAGE(
        VELO_NURSERY_SPAWN(&o->nursery, &o->failer->header),
        "spawn rejected — the child cap or task registry is exhausted");
    /* The permanently-outstanding "child": see the file comment above — no
     * real task backs this slot, so nothing will ever credit it and the join
     * can only end via the give-up budget.
     *
     * Deliberately NO velo_nursery_cancel here (unlike the emitted cleanup
     * this otherwise mirrors): the failer must be left to run and fault ON
     * ITS OWN. Cancelling it before it ever gets a scheduler slice flips its
     * own dispatch to the TERMINATING arm first, and child_run's terminate:
     * label reports an ordinary (non-failing) sentinel — turning the genuine
     * FAIL this test needs into an ordinary cancelled-DONE. (Measured: with
     * the cancel here, outstanding still drops by one, but
     * velo_nursery_failed() never latches.) */
    o->nursery.outstanding++;
    self->user_state = GU_JOIN;
    /* fall through to the join */

GU_JOIN_label:
    /* Drain BEFORE checking outstanding: the failer's FAIL completion must be
     * credited (latching `failed` and decrementing outstanding) exactly as
     * both backends' cleanup joins credit it before deciding whether to park
     * or give up. */
    velo_nursery_drain(&o->nursery, self, NULL, NULL);
    if (o->nursery.outstanding > 0) {
        velo_task_status_t st;
        if (velo_task_unwind_park(self, &o->deadline, &st)) {
            o->parks++;
            /* velo_task_unwind_park already wrote *st into self->sched_state
             * (it is the mailbox park under the hood); return it as-is. */
            return st;
        }
    }
    o->gave_up = (o->nursery.outstanding > 0);
    o->failed_latched = velo_nursery_failed(&o->nursery);
    if (o->gave_up) {
        /* THE DELIBERATE LEAK, unchanged by the latched fault: abandon
         * (disown), never free, exactly as async-terminate's give-up edge
         * does — this is the property under test, not a bug to route around.
         */
        velo_nursery_abandon(&o->nursery);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    VELO_TASK_SUCCEED(self);
}

/* Drives giveup_fail_owner_run through a real engine with a short shutdown
 * deadline, exactly as test_unwind_park_give_up_releases_nothing drives its
 * fabricated owner — but here through a REAL velo_nursery_t and a REAL failed
 * child, so both DEC-FP-1 (the failed latch) and the give-up budget are live
 * at once. */
void
test_nursery_giveup_edge_survives_a_latched_failure(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(sched, mutex, cond);
    velo_worker_attach(sched);
    /* Generous rather than tight: the budget is stamped on the failer's FIRST
     * park (before the failer has even had a scheduler slice), so the whole
     * fault -> notify_owner -> wake -> drain round trip must land inside it or
     * failed_latched reads false. 200 ms costs nothing here (the give-up wait
     * IS this test's runtime) and removes the timing window entirely. */
    velo_engine_set_shutdown_deadline_ms(200);

    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    giveup_fail_owner_t *o =
        (giveup_fail_owner_t *)calloc(1, sizeof(giveup_fail_owner_t));
    TEST_ASSERT_NOT_NULL(o);
    velo_messaging_task_header_init(&o->header, 32, giveup_fail_owner_run);
    velo_nursery_init(&o->nursery, &o->header.base);

    o->failer = (child_task_t *)calloc(1, sizeof(child_task_t));
    TEST_ASSERT_NOT_NULL(o->failer);
    velo_task_header_init(&o->failer->header, 31, child_run);
    o->failer->yields_left = 0;
    o->failer->fail_mode = FAIL_UNCAUGHT;

    o->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, &o->header.base);
    velo_engine_run(engine);
    /* Restore the process-global deadline BEFORE any assertion below can
     * longjmp out of this test (Unity's TEST_ASSERT_* aborts the test on
     * failure) — otherwise a failing assertion here would leave a 200 ms
     * shutdown deadline in force for whichever case runs next. */
    velo_engine_set_shutdown_deadline_ms(0);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_SUCCESS, o->header.base.sched_state,
        "the owner did not complete — the give-up budget did not bound it");
    TEST_ASSERT_TRUE_MESSAGE(o->parks >= 1, "cleanup never parked");
    TEST_ASSERT_TRUE_MESSAGE(
        o->gave_up, "the phantom child was joined — it should never be "
                    "credited, so the only way out is give-up");
    TEST_ASSERT_TRUE_MESSAGE(
        o->failed_latched,
        "the failer's FAIL was not credited before give-up — the give-up "
        "path must still drain what already arrived");

    velo_engine_destroy(engine);
    velo_scheduler_destroy(sched);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    velo_nursery_fini(&o->nursery);
    velo_task_release(&o->header.base); /* the init reference; frees o */
}

/* The child array REFUSES to overflow (backlog #67).
 *
 * Not reachable through real use — VELO_CONFIG_MAX_TASKS bounds the children
 * long before an int can wrap — so the capacity is set by hand. That is the
 * point of the case rather than a shortcut: the guard exists precisely because
 * the bound that makes it unreachable lives in ANOTHER FILE, and a future lift
 * of the registry ceiling would remove it with nothing here noticing.
 *
 * No allocation happens: the guard returns before the realloc, which is why a
 * capacity this large is safe to fake. */
static void
test_nursery_reserve_refuses_to_overflow(void)
{
    velo_nursery_t n = {0};
    /* Just past the doubling ceiling, and already full so a grow is demanded.
     */
    n.child_cap = (1 << 20) / 2 + 1;
    n.child_count = n.child_cap;
    n.children = NULL;

    TEST_ASSERT_FALSE_MESSAGE(velo_nursery_reserve(&n),
                              "the child array doubled past its stated "
                              "ceiling instead of refusing the grow");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        (1 << 20) / 2 + 1, n.child_cap,
        "a refused grow must leave the capacity untouched");
    TEST_ASSERT_NULL_MESSAGE(n.children,
                             "a refused grow must not have allocated");
}

/* ========================================================================== */
/* THE COOPERATIVE-REPORTER ABA PIN (gitea #447 S0, review-found)             */
/* ========================================================================== */

/* A child that reports COOPERATIVELY unregisters itself on delivery and may
 * run on (it yields). Its registry index is then free, and a STRANGER —
 * another nursery's child — can be handed it, with a PENDING completion
 * record of its own in g_velo_task_credit[]. When the first child finally ends,
 * velo_task_notify_owner's terminal credit must not settle BY INDEX: that
 * would CAS the stranger's record to DONE and credit a join whose child is
 * still running — the use-after-scope the credit exists to prevent. The
 * identity guard (the slot must still name the ending task) refuses it. */

typedef struct {
    velo_task_header_t header;
    int parent_id;
    int runs;
} coop_child_t;

static velo_task_status_t
coop_child_run(velo_task_header_t *self)
{
    coop_child_t *c = VELO_CONTAINER_OF(self, coop_child_t, header);
    if (c->runs++ == 0) {
        /* Delivered locally (the owner is never full here): unregisters us
         * and marks our record REPORTED — then we keep running. A SLEEP, not
         * a yield: a yielded task is popped again within the same slice
         * (the quantum is 32), so it would end before the fixture below
         * could hand its index to a stranger. The timer wake re-queues us
         * READY at the next tick, after the stranger is in place. */
        velo_subtask_complete(self, c->parent_id, NULL, 0);
        return velo_task_sleep_ms(self, 20);
    }
    VELO_TASK_SUCCEED(self);
}

typedef struct {
    velo_task_header_t header;
} stranger_child_t;

/* Yields forever; only a cancel ends it. */
static velo_task_status_t
stranger_child_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_YIELD(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_nursery_terminal_credit_refuses_recycled_child_slot(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    velo_worker_attach(sched);
    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    /* Two owners, two scopes. Both registered BEFORE the cursor walk below
     * so their indexes do not move. */
    velo_messaging_task_header_t owner_a;
    velo_messaging_task_header_t owner_b;
    velo_messaging_task_header_init(&owner_a, 0, NULL);
    velo_messaging_task_header_init(&owner_b, 0, NULL);
    velo_nursery_t na;
    velo_nursery_t nb;
    velo_nursery_init(&na, &owner_a.base);
    velo_nursery_init(&nb, &owner_b.base);
    TEST_ASSERT_TRUE(na.owner_id > 0 && nb.owner_id > 0);

    coop_child_t *x = calloc(1, sizeof(*x));
    TEST_ASSERT_NOT_NULL(x);
    velo_task_header_init(&x->header, 31, coop_child_run);
    x->parent_id = velo_nursery_owner_id(&na);
    TEST_ASSERT_TRUE(velo__nursery_spawn(&na, &x->header));
    int xid = (int)VELO_TASK_INDEX(x->header.task_id);
    if (xid <= 0 || xid >= VELO_CONFIG_MAX_TASKS) {
        TEST_FAIL_MESSAGE("fixture: child registration failed");
        return;
    }

    /* Tick 1: X reports cooperatively, unregisters, sleeps; the tick naps
     * through the timer and returns with X re-queued but not yet run. */
    velo_engine_tick(engine);
    TEST_ASSERT_NULL_MESSAGE(g_velo_task_registry[xid],
                             "fixture: the cooperative report must have "
                             "unregistered the child");

    /* Walk the rotating register cursor around until the NEXT registration
     * lands on X's freed index: every free slot before it (in cursor order)
     * is taken by a dummy and kept. Bounded by one lap of the registry. */
    velo_task_header_t dummy;
    velo_task_header_init(&dummy, 0, NULL);
    int *held = malloc(sizeof(int) * (size_t)VELO_CONFIG_MAX_TASKS);
    TEST_ASSERT_NOT_NULL(held);
    int held_count = 0;
    bool positioned = false;
    while (held_count < VELO_CONFIG_MAX_TASKS - 1) {
        int id = velo_task_register(&dummy);
        if (id <= 0) {
            break;
        }
        held[held_count++] = id;
        if (id < xid) {
            bool gap = false;
            for (int k = id + 1; k < xid; k++) {
                if (g_velo_task_registry[k] == NULL) {
                    gap = true;
                    break;
                }
            }
            if (!gap) {
                positioned = true;
                break;
            }
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(positioned, "fixture: could not position the "
                                         "register cursor at the freed slot");

    /* The stranger: nursery B's child, recycling X's index. */
    stranger_child_t *y = calloc(1, sizeof(*y));
    TEST_ASSERT_NOT_NULL(y);
    velo_task_header_init(&y->header, 32, stranger_child_run);
    TEST_ASSERT_TRUE(velo__nursery_spawn(&nb, &y->header));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        xid, (int)VELO_TASK_INDEX(y->header.task_id),
        "fixture: the stranger must recycle the reporter's index");

    /* Tick 2: X ends — its terminal must NOT settle Y's record — and Y
     * runs and yields (either order; Y's record is PENDING throughout). */
    velo_engine_tick(engine);

    TEST_ASSERT_EQUAL_INT(0,
                          velo_nursery_drain(&na, &owner_a.base, NULL, NULL));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, velo_nursery_drain(&nb, &owner_b.base, NULL, NULL),
        "the reporter's terminal credited the STRANGER recycling its index "
        "— B's join closed with its child still running");
    TEST_ASSERT_NOT_NULL(g_velo_task_registry[xid]); /* Y, still registered */

    /* Clean up: cancel Y, join it, release the dummies. */
    velo_nursery_cancel(&nb);
    for (int spin = 0; spin < 100 && nb.outstanding > 0; spin++) {
        velo_engine_tick(engine);
        velo_nursery_drain(&nb, &owner_b.base, NULL, NULL);
    }
    TEST_ASSERT_EQUAL_INT(0, nb.outstanding);
    velo_nursery_fini(&na);
    velo_nursery_fini(&nb);
    for (int i = 0; i < held_count; i++) {
        velo_task_unregister(held[i]);
    }
    free(held);
    velo_task_mailbox_destroy(velo_task_mailbox_of(&owner_a.base));
    velo_task_mailbox_destroy(velo_task_mailbox_of(&owner_b.base));
    velo_engine_destroy(engine);
    velo_scheduler_destroy(sched);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nursery_joins_three_children);
    RUN_TEST(test_nursery_zero_children_joins_immediately);
    RUN_TEST(test_nursery_child_completes_before_park);
    RUN_TEST(test_nursery_cancel_terminates_children);
    RUN_TEST(test_nursery_abandon_disowns_children_without_leaking_slots);
    RUN_TEST(test_nursery_stale_report_refused_at_recycled_owner_slot);
    RUN_TEST(test_nursery_cancel_skips_recycled_child_slot);
    RUN_TEST(test_nursery_terminal_credit_refuses_recycled_child_slot);
    RUN_TEST(test_nursery_partial_cancel_mixes_results);
    RUN_TEST(test_nursery_cancel_after_all_complete_is_noop);
    RUN_TEST(test_nursery_cancel_full_fanout);
    RUN_TEST(test_nursery_child_array_grows);
    RUN_TEST(test_nursery_spawn_rejects_when_unbound);
    RUN_TEST(test_nursery_uncaught_failure_propagates);
    RUN_TEST(test_nursery_cooperative_failure_propagates);
    RUN_TEST(test_nursery_giveup_edge_survives_a_latched_failure);
    RUN_TEST(test_nursery_reserve_refuses_to_overflow);
    return UNITY_END();
}
