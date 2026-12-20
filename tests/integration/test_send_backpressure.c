/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_send_backpressure.c
 * @brief End-to-end park-until-space: a producer outrunning its consumer
 *        parks and is woken BY THE DISPATCH LOOP (gitea #45 item 5).
 *
 * The unit cases in `tests/unit/test_pipeline.c` drive
 * @ref velo_scheduler_send_notify by hand, so they pin the primitive but say
 * nothing about the WIRING — that a real dispatch pass calls it at all. That
 * is the hole this file closes, and it is the one that would hang rather than
 * fail loudly, so every case here is bounded by a pass budget: a wake that
 * never comes exhausts the budget and the assertion names it.
 *
 * Deliberately NO THREADS anywhere in this file. The park is a
 * same-scheduler mechanism by construction (a cross-core route is declined a
 * park — see @ref velo_task_send_wait), and what the cross-core cases test is
 * which ROUTING BRANCH is taken, which the thread-local scheduler id decides.
 * A real cluster would add scheduling noise without adding coverage and would
 * trade deterministic cases for contended ones.
 *
 * Three fixtures, one per wiring the primitive depends on:
 * - the first three drive `velo_scheduler_as_coroutine_run` a slice at a time
 *   (one scheduler), which is what pins the DISPATCH-loop wake and makes the
 *   producer/consumer interleave observable;
 * - the next two use two schedulers on this one thread — a target homed on
 *   `home`, a producer speaking as `away`, and the real SPSC lane between
 *   them — for the cross-core decline and the bus-to-mailbox bound;
 * - the last drives `velo_engine_tick` with EMPTY ready bands, the one state
 *   in which no slice runs, which is what pins the engine's idle probe.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/engine.h"
#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* A SMALL mailbox, so the producer meets the wall in a couple of sends rather
 * than a thousand. The capacity is process-global and is restored in
 * tearDown — a stray 8-slot default would silently starve every later case. */
#define BP_MAILBOX_CAP 8
/* Values to push through. Comfortably more than the mailbox holds, so the
 * producer must park, be woken, and park again — one park would not prove the
 * cell is re-armed. */
#define BP_VALUES 20
/* Bounds every drive loop. Generous (the honest run needs well under half),
 * because its job is to turn a missing wake into a FAILED assertion instead of
 * a hung suite. */
#define BP_MAX_PASSES 400

#define BP_CONSUMER_ID 61
#define BP_PRODUCER_ID 62

/* ---------------------------------------------------------------------- */

typedef struct {
    velo_messaging_task_header_t header; /* messaging tier: it must receive */
    int wanted;                          /* stop after this many values */
    int taken;                           /* values actually consumed */
    int sum;                             /* what came through, in order */
} bp_consumer_t;

/* ONE value per slice, on purpose: a consumer that drained the whole mailbox
 * in a single slice would free every slot at once and the producer would park
 * at most once. One-at-a-time is what makes the park/wake cycle repeat. */
static velo_task_status_t
bp_consumer_run(velo_task_header_t *self)
{
    bp_consumer_t *c = VELO_CONTAINER_OF(self, bp_consumer_t, header.base);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);

    if (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
        int value = 0;
        memcpy(&value, env->payload, sizeof value);
        velo_task_mailbox_pop_discard(mbox);
        free(env);
        c->sum += value;
        c->taken++;
    }
    if (c->taken >= c->wanted) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    /* YIELD rather than BLOCK_RECEIVE: this test is about the SEND side, and
     * a receive park would bring the message-wake path into the interleave. */
    return VELO_TASK_STATUS_YIELD;
}

typedef struct {
    velo_task_header_t header; /* light: it only sends */
    int next;                  /* next value to offer */
    int last;                  /* stop after offering this many */
    int parks;                 /* how often it had to wait for a slot */
    int spins;                 /* refusals it was told to retry, not park */
} bp_producer_t;

/* The documented caller shape: offer, and on a refusal RETURN the park. No
 * resume state is needed because the retry is idempotent — `next` is the whole
 * state, and a wake means "there may be room", never "your value went in".
 */
static velo_task_status_t
bp_producer_run(velo_task_header_t *self)
{
    bp_producer_t *p = VELO_CONTAINER_OF(self, bp_producer_t, header);

    while (p->next < p->last) {
        if (!velo_task_send(BP_PRODUCER_ID, BP_CONSUMER_ID, 0, &p->next,
                            sizeof p->next)) {
            velo_task_status_t st = velo_task_send_wait(self, BP_CONSUMER_ID);
            if (st == VELO_TASK_STATUS_BLOCKED) {
                p->parks++;
            } else {
                p->spins++;
            }
            return st;
        }
        p->next++;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* ---------------------------------------------------------------------- */

static size_t g_saved_mailbox_cap;

void
setUp(void)
{
    velo_scheduler_reset_ids();
    g_saved_mailbox_cap = velo_task_mailbox_capacity();
    velo_task_mailbox_set_capacity(BP_MAILBOX_CAP);
}

void
tearDown(void)
{
    velo_task_mailbox_set_capacity(g_saved_mailbox_cap);
    g_velo_task_registry[BP_CONSUMER_ID] = NULL;
    g_velo_task_registry[BP_PRODUCER_ID] = NULL;
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

/* Everything one case needs, plus what it observed — collected rather than
 * asserted inside the driver, so the scheduler is always destroyed (a Unity
 * assertion longjmps out of the enclosing function). */
typedef struct {
    int passes;   /* dispatch passes the run actually took */
    int taken;    /* values the consumer received */
    int sum;      /* their total */
    int parks;    /* producer parks */
    int spins;    /* producer retry-without-park answers */
    int finished; /* the consumer reached its target inside the budget */
} bp_result_t;

static void
bp_run(int values, bp_result_t *out)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    bp_consumer_t *consumer = calloc(1, sizeof *consumer);
    TEST_ASSERT_NOT_NULL(consumer);
    velo_messaging_task_header_init(&consumer->header, 0, bp_consumer_run);
    consumer->header.base.task_id = VELO_TASK_MAKE_ID(BP_CONSUMER_ID, wid);
    consumer->wanted = values;
    g_velo_task_registry[BP_CONSUMER_ID] = &consumer->header.base;

    bp_producer_t *producer = calloc(1, sizeof *producer);
    TEST_ASSERT_NOT_NULL(producer);
    velo_task_header_init(&producer->header, 0, bp_producer_run);
    producer->header.task_id = VELO_TASK_MAKE_ID(BP_PRODUCER_ID, wid);
    producer->last = values;
    g_velo_task_registry[BP_PRODUCER_ID] = &producer->header;

    /* Queue the CONSUMER first so the very first pass leaves it ready to
     * drain; the producer then fills the mailbox and meets the wall. */
    velo_scheduler_queue_task(sched, &consumer->header.base); /* takes a ref */
    velo_scheduler_queue_task(sched, &producer->header);
    /* KEEP the creation reference across the run. A task that returns SUCCESS
     * is destroyed by the dispatch loop, and every counter this case reads
     * lives INSIDE that task — releasing here would make the loop condition
     * below (and the collection after it) a use-after-free the moment the
     * consumer finishes. Released once the results are out. */

    int passes = 0;
    /* The BUDGET is the whole point of this loop: the failure mode of a
     * missing wake is a producer parked forever, which without a bound is a
     * hung test rather than a failing one. */
    while (passes < BP_MAX_PASSES && consumer->taken < values) {
        velo_scheduler_as_coroutine_run(&sched->header);
        passes++;
    }

    out->passes = passes;
    out->taken = consumer->taken;
    out->sum = consumer->sum;
    out->parks = producer->parks;
    out->spins = producer->spins;
    out->finished = consumer->taken >= values;

    g_velo_task_registry[BP_CONSUMER_ID] = NULL;
    g_velo_task_registry[BP_PRODUCER_ID] = NULL;
    velo_scheduler_destroy(sched);
    /* Now the counters have been copied out, drop the creation references
     * held across the run; whichever is the last frees the task (and the
     * consumer's mailbox with it). */
    velo_task_release(&consumer->header.base);
    velo_task_release(&producer->header);
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

/**
 * The whole loop, through the real dispatch path: a producer that outruns a
 * one-value-per-slice consumer parks on the full mailbox, the dispatch loop's
 * post-slice notify wakes it once a slot frees, and every value arrives.
 *
 * TEETH: delete the `velo_scheduler_send_notify` call from the dispatch loop
 * and this fails on `finished` — the producer parks on the first full mailbox
 * and nothing ever re-queues it, so `taken` stalls at the mailbox's capacity
 * and the pass budget runs out.
 */
void
test_producer_parks_and_the_dispatch_loop_wakes_it(void)
{
    bp_result_t r = {0};
    bp_run(BP_VALUES, &r);

    TEST_ASSERT_TRUE_MESSAGE(r.finished,
                             "the producer was never woken: it parked on a "
                             "full mailbox and the dispatch loop's "
                             "send-notify did not re-queue it");
    TEST_ASSERT_EQUAL_INT(BP_VALUES, r.taken);
    /* Every value, exactly once, in one number: 0+1+...+(N-1). */
    TEST_ASSERT_EQUAL_INT(BP_VALUES * (BP_VALUES - 1) / 2, r.sum);
    TEST_ASSERT_LESS_THAN_INT(BP_MAX_PASSES, r.passes);
}

/**
 * The producer really did WAIT, repeatedly — the assertion the value check
 * above cannot make. An unbounded queue delivers the same total with zero
 * parks, so without this the case would pass against no backpressure at all
 * (the "correct values cannot see a lost interleave" lesson from #52).
 *
 * More than one park is the load-bearing part: it proves the shared wake cell
 * is RE-ARMED. A future is write-once, so a resolved cell handed to a second
 * producer would let its park sail straight through and the producer would
 * spin. What actually re-arms it is velo_scheduler_send_notify RETIRING the
 * entry in the same pass it fulfils, so the next park finds no entry and
 * mints a fresh cell — not send_waiter_cell's replace-when-ready branch,
 * which a review showed is unreachable today (notify is the only fulfiller,
 * so the table never holds a ready cell) and is defence against a second
 * fulfiller being added later.
 */
void
test_the_producer_parks_more_than_once(void)
{
    bp_result_t r = {0};
    bp_run(BP_VALUES, &r);

    TEST_ASSERT_TRUE(r.finished);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(
        1, r.parks,
        "a bounded mailbox must make the producer wait more than once");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, r.spins,
        "every refusal here is a full LOCAL mailbox, so every one of them "
        "must have parked — a retry-without-park answer means the route was "
        "misclassified");
}

/**
 * A run that never fills the mailbox never parks and never touches the
 * registry: the primitive costs a program that does not need it nothing at
 * all. Also the control for the case above — it shows `parks` is measuring
 * something, not always positive.
 */
void
test_a_producer_within_the_bound_never_parks(void)
{
    bp_result_t r = {0};
    bp_run(BP_MAILBOX_CAP - 2, &r);

    TEST_ASSERT_TRUE(r.finished);
    TEST_ASSERT_EQUAL_INT(0, r.parks);
    TEST_ASSERT_EQUAL_INT(0, r.spins);
}

/**
 * The CROSS-CORE half, through the real SPSC lane rather than a contrived
 * home: fill the bus to capacity, and the refusal that follows is answered
 * with the retry posture, never a park. Then drain the lane and watch the
 * producer make progress.
 *
 * This is the case that says the decline is COMPLETE. The unit suite's
 * `test_send_wait_declines_a_cross_core_route` classifies an unroutable
 * target; this one takes the path a real cross-core producer takes — the
 * bus-full return in `velo_task_send` — and pins that it too refuses to park.
 * A park here would be a wake nobody on this thread can deliver, and the
 * failure mode would be a hang, not a wrong answer.
 *
 * Two schedulers, ONE thread, driven by hand. The point is which BRANCH the
 * routing takes, and that is decided by the thread-local scheduler id, so
 * threads would add scheduling noise without adding coverage — and this stays
 * deterministic, which a bus-contention race would not.
 */
void
test_a_cross_core_producer_is_never_parked(void)
{
    velo_scheduler_t *home = velo_scheduler_create(); /* the target's core */
    TEST_ASSERT_NOT_NULL(home);
    velo_scheduler_t *away = velo_scheduler_create(); /* the producer's */
    TEST_ASSERT_NOT_NULL(away);
    uint32_t home_id = (uint32_t)home->header.task_id;
    uint32_t away_id = (uint32_t)away->header.task_id;
    TEST_ASSERT_NOT_EQUAL_UINT32(home_id, away_id);
    /* BOTH must be in g_velo_schedulers[], not merely created: the cross-core
     * send resolves its target scheduler out of that table, and an unattached
     * one makes every send refuse for the WRONG reason — which the
     * accepted-count assertion below catches rather than tolerates. Attaching
     * `away` last leaves this thread speaking as the producer's core. */
    velo_worker_attach(home);
    velo_worker_attach(away);
    /* The lane the producer will use is minted lazily out of this table. */
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(home, away_id + 1u));

    velo_messaging_task_header_t *target = calloc(1, sizeof *target);
    TEST_ASSERT_NOT_NULL(target);
    velo_messaging_task_header_init(target, 0, bp_consumer_run);
    target->base.task_id = VELO_TASK_MAKE_ID(BP_CONSUMER_ID, home_id);
    g_velo_task_registry[BP_CONSUMER_ID] = &target->base;

    velo_task_header_t *producer = calloc(1, sizeof *producer);
    TEST_ASSERT_NOT_NULL(producer);
    velo_task_header_init(producer, 0, bp_producer_run);
    producer->task_id = VELO_TASK_MAKE_ID(BP_PRODUCER_ID, away_id);
    g_velo_task_registry[BP_PRODUCER_ID] = producer;

    /* Speak as the AWAY core: every send from here takes the bus. */
    tl_velo_this_thread_scheduler_id = away_id;
    int value = 0;
    int accepted = 0;
    while (velo_task_send(BP_PRODUCER_ID, BP_CONSUMER_ID, 0, &value,
                          sizeof value)) {
        accepted++;
        TEST_ASSERT_LESS_THAN_INT(1 << 20, accepted);
    }
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(
        0, accepted,
        "the lane never accepted anything, so the refusal below "
        "is not the bus-full one this case is about");

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_YIELD,
        (int)velo_task_send_wait(producer, BP_CONSUMER_ID),
        "a cross-core route must be declined a park");
    TEST_ASSERT_FALSE(velo_scheduler_has_send_waiters(away));
    TEST_ASSERT_FALSE(velo_scheduler_has_send_waiters(home));
    TEST_ASSERT_EQUAL_INT(0, away->future_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, home->future_waiter_count);

    /* The retry posture pays off: the home core drains its lane and the very
     * next offer lands. THIS is what the producer was told to wait for, and
     * the point of declining to park was that it can still get here. */
    tl_velo_this_thread_scheduler_id = home_id;
    velo_scheduler_dispatch_inbound(home, (int)(away_id + 1u));
    tl_velo_this_thread_scheduler_id = away_id;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_task_send(BP_PRODUCER_ID, BP_CONSUMER_ID, 0, &value, sizeof value),
        "the drained lane still refuses — the producer "
        "would retry forever");

    g_velo_task_registry[BP_CONSUMER_ID] = NULL;
    g_velo_task_registry[BP_PRODUCER_ID] = NULL;
    tl_velo_this_thread_scheduler_id = away_id;
    velo_scheduler_destroy(away);
    tl_velo_this_thread_scheduler_id = home_id;
    velo_scheduler_destroy(home);
    velo_task_release(&target->base);
    velo_task_release(producer);
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

/**
 * The BUS -> MAILBOX handoff is bounded too (a defect found by the case
 * above, pre-existing and fixed in this slice).
 *
 * `velo_scheduler_dispatch_inbound` used to push into the target's mailbox
 * unconditionally, while `velo_task_send`'s local path refused a full one —
 * one queue, two answers. Past capacity the ring wraps onto live slots: the
 * overwritten envelopes leak, and the same pointer occupies several logical
 * positions, so `velo_task_mailbox_drain` frees it more than once.
 *
 * TWO assertions, because they fail in different builds. The occupancy check
 * is visible in a PLAIN build — an overrun leaves `tail - head` past the
 * ring's capacity, which is arithmetic anyone can see. The double free needs
 * ASan, and this binary is in the instrumented tier, so the two together
 * cover the class whichever build a future reader runs. The un-drained
 * remainder staying in the BUS is the third assertion and the point of the
 * fix: backing off is not dropping.
 */
void
test_the_drain_respects_the_mailbox_bound(void)
{
    velo_scheduler_t *home = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(home);
    velo_scheduler_t *away = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(away);
    uint32_t home_id = (uint32_t)home->header.task_id;
    uint32_t away_id = (uint32_t)away->header.task_id;
    velo_worker_attach(home);
    velo_worker_attach(away);
    TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(home, away_id + 1u));

    bp_consumer_t *consumer = calloc(1, sizeof *consumer);
    TEST_ASSERT_NOT_NULL(consumer);
    velo_messaging_task_header_init(&consumer->header, 0, bp_consumer_run);
    consumer->header.base.task_id = VELO_TASK_MAKE_ID(BP_CONSUMER_ID, home_id);
    consumer->wanted = 1 << 30; /* never finishes on its own */
    g_velo_task_registry[BP_CONSUMER_ID] = &consumer->header.base;

    /* Fill the lane from the away core: far more than the 8-slot mailbox. */
    tl_velo_this_thread_scheduler_id = away_id;
    int value = 7;
    int accepted = 0;
    while (velo_task_send(BP_PRODUCER_ID, BP_CONSUMER_ID, 0, &value,
                          sizeof value)) {
        accepted++;
    }
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(
        BP_MAILBOX_CAP, accepted,
        "the lane must hold more than the mailbox can, or there is no overrun "
        "to guard against and this case proves nothing");

    tl_velo_this_thread_scheduler_id = home_id;
    velo_scheduler_dispatch_inbound(home, (int)(away_id + 1u));

    velo_task_mailbox_t *mbox = &consumer->header.mailbox;
    size_t occupancy = mbox->tail - mbox->head;
    /* EQUALITY, not `<=`. The break fires exactly at tail-head == mask, so the
     * bound is a two-sided fact and asserting only the upper half would also
     * pass against a drain that delivered NOTHING — a back-off that had turned
     * into a stall. */
    TEST_ASSERT_EQUAL_size_t_MESSAGE(mbox->mask, occupancy,
                                     "the drain either overran the mailbox "
                                     "ring (leaked envelopes, one pointer in "
                                     "several slots, a double free at drain "
                                     "time) or stopped short of filling it");

    /* Backed off, not dropped: the rest is still in the bus, and a drained
     * slot lets the next batch through. */
    TEST_ASSERT_TRUE_MESSAGE(velo_scheduler_has_inbound(home),
                             "the undelivered remainder was dropped instead "
                             "of left in the lane");
    velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
    velo_task_mailbox_pop_discard(mbox);
    free(env);
    velo_scheduler_dispatch_inbound(home, (int)(away_id + 1u));
    TEST_ASSERT_EQUAL_size_t_MESSAGE(mbox->mask, mbox->tail - mbox->head,
                                     "the freed slot was not refilled from "
                                     "the lane, or refilling overran again");

    g_velo_task_registry[BP_CONSUMER_ID] = NULL;
    tl_velo_this_thread_scheduler_id = away_id;
    velo_scheduler_destroy(away);
    tl_velo_this_thread_scheduler_id = home_id;
    velo_scheduler_destroy(home);
    velo_task_release(&consumer->header.base);
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

/**
 * The ENGINE's idle probe wakes a parked producer when no slice will.
 *
 * The dispatch-loop hook that the first case pins runs per TASK, and
 * `velo_scheduler_slice` returns before that loop once the ready bands are
 * empty — so on an idle core it never runs at all. That matters because a
 * target can stop being parkable with no slice in sight (a work-steal
 * re-homes an INIT-state task, a holder unregisters it), and the producer
 * would then be stranded for good rather than woken late. The three sibling
 * park registries are each re-driven from the engine's backoff loop for
 * exactly this reason; this case is why the send registry is too.
 *
 * The idle state is arranged, not waited for: the consumer is never queued,
 * so parking the producer empties the ready bands, and the registry is then
 * cleared out from under it — the "target went away without a slice"
 * transition in its purest form.
 *
 * TEETH: remove the `velo_scheduler_send_notify` arm from `velo_engine_tick`'s
 * backoff loop and the producer is still parked after the tick.
 */
void
test_the_engine_idle_probe_wakes_a_stranded_producer(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    /* A congested consumer that is NEVER QUEUED: nothing will run a slice. */
    bp_consumer_t *consumer = calloc(1, sizeof *consumer);
    TEST_ASSERT_NOT_NULL(consumer);
    velo_messaging_task_header_init(&consumer->header, 0, bp_consumer_run);
    consumer->header.base.task_id = VELO_TASK_MAKE_ID(BP_CONSUMER_ID, wid);
    consumer->wanted = 1 << 30;
    g_velo_task_registry[BP_CONSUMER_ID] = &consumer->header.base;

    int value = 1;
    while (velo_task_send(BP_PRODUCER_ID, BP_CONSUMER_ID, 0, &value,
                          sizeof value)) {
        /* fill to refusal */
    }

    velo_task_header_t *producer = calloc(1, sizeof *producer);
    TEST_ASSERT_NOT_NULL(producer);
    velo_task_header_init(producer, 0, bp_producer_run);
    producer->task_id = VELO_TASK_MAKE_ID(BP_PRODUCER_ID, wid);
    g_velo_task_registry[BP_PRODUCER_ID] = producer;

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          (int)velo_task_send_wait(producer, BP_CONSUMER_ID));
    TEST_ASSERT_FALSE_MESSAGE(velo_scheduler_has_tasks(sched),
                              "the ready bands must be EMPTY, or the dispatch "
                              "loop's own hook would do the waking and this "
                              "case would pin nothing");
    TEST_ASSERT_TRUE(velo_scheduler_has_send_waiters(sched));

    /* The consumer goes away with no slice in between. */
    g_velo_task_registry[BP_CONSUMER_ID] = NULL;

    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);
    (void)velo_engine_tick(engine);

    TEST_ASSERT_TRUE_MESSAGE(velo_scheduler_has_tasks(sched),
                             "the engine went idle with a producer parked on "
                             "a target that no longer exists — nothing will "
                             "ever wake it");
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, (int)producer->sched_state);
    TEST_ASSERT_FALSE(velo_scheduler_has_send_waiters(sched));

    velo_engine_destroy(engine);
    g_velo_task_registry[BP_PRODUCER_ID] = NULL;
    velo_scheduler_destroy(sched);
    velo_task_release(&consumer->header.base);
    velo_task_release(producer);
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_producer_parks_and_the_dispatch_loop_wakes_it);
    RUN_TEST(test_the_producer_parks_more_than_once);
    RUN_TEST(test_a_producer_within_the_bound_never_parks);
    RUN_TEST(test_a_cross_core_producer_is_never_parked);
    RUN_TEST(test_the_drain_respects_the_mailbox_bound);
    RUN_TEST(test_the_engine_idle_probe_wakes_a_stranded_producer);
    return UNITY_END();
}
