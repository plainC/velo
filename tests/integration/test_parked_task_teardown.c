/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_parked_task_teardown.c
 * @brief Integration test: a task PARKED at engine teardown must leave the task
 *        registry (backlog #64).
 *
 * `velo_scheduler_destroy`'s drain walks `ready_bands[]` and unregisters each
 * task it frees. A PARKED task is on no band — it lives in one of the three
 * per-scheduler registries instead — so the three finalizers
 * (`velo_scheduler_io_fini` / `_timer_fini` / `_future_fini`) are the only
 * paths that reach it. All three RELEASED the parked reference, freeing the
 * task, and none of them unregistered it: `g_velo_task_registry` was left
 * naming freed memory.
 *
 * That is not a leak, it is a dangling pointer, and every consumer that
 * dereferences a slot reads it — `velo_task_send`, `velo_task_signal`, the
 * `ps`/`proc` walks. Because ids are recycled with no generation counter, such
 * a send can resolve to a LIVE scheduler and queue freed memory to be RUN,
 * which is the hazard `scheduler.c`'s drain has always guarded against.
 *
 * NO ENGINE AND NO THREADS, deliberately. The park functions only need a
 * scheduler bound to the calling thread, so attaching one and calling a
 * `run_fn` directly reaches all three registries in a straight line. Driving
 * this through `velo_engine_run` would mean forcing an exit anyway: the engine
 * deliberately STAYS ALIVE while a timer, an fd waiter or a future waiter is
 * pending, so it does not reach this state NATURALLY.
 *
 * It is reachable in PRODUCTION, which is the point of the bug: a global
 * shutdown request or an expired shutdown deadline exits with tasks still
 * parked. This fixture reproduces that end state directly instead of arranging
 * it.
 *
 * The assertion is the SLOT, not the free. A task's reference count is not
 * observable after it is freed, and asserting on freed memory is the bug this
 * file is about.
 *
 * The JOIN-PIN cases below add a refcount assertion on top, and it is safe for
 * a stated reason, not by luck: the fixture's creation reference is never
 * handed to anyone, so the task outlives the teardown whatever the runtime
 * releases, and reading its refc afterwards reads live memory. Those cases pin
 * the OTHER teardown obligation (#60/#64 residue): an owner's own nursery
 * scope pins it (nursery->owner == self), and every "nothing can run this
 * again" site must cut that cycle via velo_nursery_teardown_scopes.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h> /* uses: memset */

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/future.h"
#include "velo/io.h"
#include "velo/ipc.h"
#include "velo/mailbox.h"
#include "velo/nursery.h"
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

/* What the parking task should park ON — one per registry the teardown must
 * reach. */
/* PARK_IO runs on both platforms (gitea #129 S2): its fixture is a
 * velo_ipc_pair, parked on through io.c's WSAPoll backend on Windows. */
typedef enum {
    PARK_TIMER,
    PARK_MAILBOX,
    PARK_IO,
    PARK_FUTURE,
    /* In TWO registries at once (future awaiter + timer heap), so teardown
     * visits the task twice — the shape that makes
     * velo_nursery_teardown_scopes' second run a REQUIRED no-op rather than a
     * comment claim. */
    PARK_FUTURE_TIMEOUT,
    /* BACKPRESSURE (gitea #45 item 5): parked by velo_task_send_wait on a
     * consumer whose mailbox is full. It reaches the SAME finalizer PARK_FUTURE
     * does — deliberately, because that reuse is the claim the primitive rests
     * on: parking on a future is what gives backpressure the terminate cancel
     * and this teardown release WITHOUT a fourth per-task park registry. The
     * claim is only worth as much as a case that reaches the site through the
     * new door, which is this one; and it carries a second registry
     * (velo_scheduler_send_fini's wake cells) through teardown alongside the
     * awaiters that name them. */
    PARK_SEND,
} park_kind_t;

static park_kind_t g_kind;
static velo_future_t *g_future;
static int g_pipe_r = -1;
static int g_pipe_w = -1;
static int g_parked; /* the run_fn actually reached its park */

/* PARK_SEND's congested consumer: a messaging task whose mailbox the fixture
 * fills, so the parking task's send is refused and it has something real to
 * wait for. A high fixed id, kept clear of the ones
 * velo_task_registration_acquire hands out below. */
#define PARK_SEND_TARGET_ID 900
static velo_messaging_task_header_t g_send_target;

/* MESSAGING tier, not the light base: a real mailbox park needs a mailbox, and
 * VELO_TASK_BLOCK_RECEIVE_CHECKED would refuse a light task outright. The base
 * sits at offset 0, so every velo_task_header_t * below is unchanged. */
typedef struct {
    velo_messaging_task_header_t header;
    /* For the JOIN-PIN cases: a nursery scope embedded the way both language
     * backends embed theirs. Inert unless the fixture inits it. */
    velo_nursery_t nursery;
} parker_task_t;

static velo_task_status_t
parker_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    g_parked = 1;
    switch (g_kind) {
    case PARK_TIMER:
        /* Long enough that it cannot fire during the test. */
        return velo_task_sleep_ms(self, 60000);
    case PARK_MAILBOX:
        /* The park with NO registry behind it — a bare BLOCK_RECEIVE registers
         * with nobody, which is what made this one unreachable at teardown. */
        VELO_TASK_BLOCK_RECEIVE(self);
    case PARK_IO:
        /* A pair nobody writes to: never readable, so never re-queued. */
        return velo__io_wait(self, g_pipe_r, VELO_IO_READ);
    case PARK_FUTURE:
        /* Never fulfilled. */
        return velo_future_await(self, g_future);
    case PARK_SEND:
        /* The consumer's mailbox is full and nothing will ever drain it, so
         * this park is as permanent as the others here. Sending first is not
         * ceremony: velo_task_send_wait is contracted to be called only after
         * a refusal, and asserting the refusal is what keeps the case from
         * silently degrading into "it yielded". */
        TEST_ASSERT_FALSE(velo_task_send(0, PARK_SEND_TARGET_ID, 0, "x", 1));
        return velo_task_send_wait(self, PARK_SEND_TARGET_ID);
    case PARK_FUTURE_TIMEOUT:
    default:
        /* Never fulfilled, and the deadline is too far to fire: the task sits
         * in BOTH the future-awaiter list and the timer heap at teardown. */
        return velo_future_await_timeout(self, g_future, 60000);
    }

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* What one run observed. Returned rather than asserted INSIDE the helper: a
 * Unity assertion longjmps out of the enclosing function, so an assert placed
 * before the teardown would skip it and leave a live scheduler registered — the
 * next case's velo_scheduler_create then trips its own id/registry assertion
 * and the real failure is buried under a cascade. Collect, clean up, then
 * assert.
 *
 * The helper does still assert on ALLOCATION failures (calloc, pipe, the
 * scheduler itself). Those are exempt deliberately: they mean the fixture could
 * not be built at all, so there is nothing to tear down and a cascade is the
 * honest outcome. Every assertion about the BEHAVIOUR under test happens after
 * the teardown. */
typedef struct {
    int parked;            /* the run_fn reached its park */
    int blocked;           /* ...and the park actually blocked */
    int registered_before; /* the premise: the slot was occupied going in */
    int slot_clear_after;  /* the thing under test */
    int refc_before;       /* JOIN-PIN cases: creation + pin (+ park ref) */
    int refc_after;        /* JOIN-PIN cases: creation only — the pin dropped */
} park_result_t;

static void
run_parked_teardown(park_kind_t kind, bool with_nursery, park_result_t *out)
{
    g_kind = kind;
    g_parked = 0;
    velo_scheduler_reset_ids();

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    /* Bind to THIS thread: the park functions arm against
     * velo_scheduler_self(), so without this they refuse and the task never
     * parks — which the g_parked + state assertions below would catch. */
    velo_worker_attach(scheduler);

    if (kind == PARK_IO) {
        int fds[2];
        TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(fds));
        g_pipe_r = fds[0];
        g_pipe_w = fds[1];
    }
    if (kind == PARK_FUTURE || kind == PARK_FUTURE_TIMEOUT) {
        g_future = velo_future_create();
        TEST_ASSERT_NOT_NULL(g_future);
    }
    if (kind == PARK_SEND) {
        /* A consumer homed on THIS scheduler (a cross-core route is declined
         * a park by contract), with its mailbox filled to refusal. */
        memset(&g_send_target, 0, sizeof g_send_target);
        g_send_target.base.task_id = VELO_TASK_MAKE_ID(
            PARK_SEND_TARGET_ID, (uint32_t)scheduler->header.task_id);
        g_send_target.base.tier = VELO_TASK_TIER_MESSAGING;
        TEST_ASSERT_TRUE(velo_task_mailbox_init(&g_send_target.mailbox));
        TEST_ASSERT_NULL(g_velo_task_registry[PARK_SEND_TARGET_ID]);
        g_velo_task_registry[PARK_SEND_TARGET_ID] = &g_send_target.base;
        while (velo_task_send(0, PARK_SEND_TARGET_ID, 0, "x", 1)) {
            /* fill to the brim */
        }
        TEST_ASSERT_TRUE(velo_task_mailbox_is_full(&g_send_target.mailbox));
    }

    parker_task_t *task = (parker_task_t *)calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_messaging_task_header_init(&task->header, 7, parker_run);

    /* TWO HOLDS, not a bare velo_task_register, and this is what makes the file
     * pin the DESIGN DECISION rather than only the symptom.
     *
     * The finalizers must take the TERMINAL clear (velo_task_unregister_task,
     * which zeroes the holder count with the slot) rather than a holder
     * release. With a bare register the count is 0 — and
     * velo_task_registration_release ALSO unregisters at a zero count, so
     * substituting it left all three cases GREEN. A future reader "fixing" the
     * terminal clear into a holder release would then ship the dangling slot
     * back under a passing suite.
     *
     * Two acquires give the #62 shape a real parked task has: a spawn's hold
     * plus a scope of the task's own. Under it a holder release leaves the slot
     * standing and these cases FAIL, which is the answer this file should be
     * giving. An acquire takes no reference on the task, so the free() below is
     * unaffected. */
    int id = velo_task_registration_acquire(&task->header.base);
    TEST_ASSERT_TRUE(id > 0);
    TEST_ASSERT_EQUAL_INT(id,
                          velo_task_registration_acquire(&task->header.base));
    task->header.base.task_id = VELO_TASK_MAKE_ID(id, 0);

    /* The JOIN-PIN shape (#60/#64 residue): the task owns an open nursery
     * scope, whose init takes a reference on its owner — a SELF-reference
     * here, since the owner is the task itself. Only the owner's `terminate:`
     * ever reached velo_nursery_fini, so before the teardown release path a
     * task parked at teardown pinned itself forever. Init AFTER the acquires
     * above so the nursery reuses the same registration rather than taking a
     * second slot. */
    if (with_nursery) {
        velo_nursery_init(&task->nursery, &task->header.base);
    }

    /* READY, not the INIT that calloc leaves: VELO_TASK_ENTRY_1 dispatches
     * READY/INFO/TERMINATING and an INIT state falls to its default arm, so the
     * body never runs. The queueing paths set this for the same reason. */
    task->header.base.sched_state = VELO_TASK_STATUS_READY;

    /* Run it straight into its park. */
    velo_task_status_t st = parker_run(&task->header.base);
    out->parked = g_parked;
    out->blocked = (st == VELO_TASK_STATUS_BLOCKED ||
                    st == VELO_TASK_STATUS_BLOCKED_RECEIVE);
    out->registered_before = (g_velo_task_registry[id] == &task->header.base);
    out->refc_before = (int)velo_ref_count(&task->header.base.refc);

    /* The teardown under test: destroy runs the three park finalizers. */
    velo_worker_detach(scheduler);
    velo_scheduler_destroy(scheduler);

    out->slot_clear_after = (g_velo_task_registry[id] == NULL);
    /* Safe to read: the fixture's creation reference (the calloc above) is
     * never handed to anyone, so the task cannot have been freed. */
    out->refc_after = (int)velo_ref_count(&task->header.base.refc);

    /* The finalizers release the PARKED reference, not the creation one, so the
     * task itself is still ours to free — and freeing it here is what keeps the
     * dangling-slot bug from also being a leak in this fixture. The mailbox
     * ring too: teardown never destroys a parked task's mailbox (that is the
     * #64 bare-free residue, deliberately), so its owner — this fixture —
     * must, or ASan charges the ring to every case here. Drain first, the
     * pair velo_task_destroy keeps: no case sends a message today, but one
     * that did would otherwise leak its envelopes silently. */
    velo_task_mailbox_drain(velo_task_mailbox_of(&task->header.base));
    velo_task_mailbox_destroy(velo_task_mailbox_of(&task->header.base));
    free(task);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    if (kind == PARK_IO) {
        velo_ipc_close(g_pipe_r);
        velo_ipc_close(g_pipe_w);
        g_pipe_r = -1;
        g_pipe_w = -1;
    }
    if (kind == PARK_FUTURE || kind == PARK_FUTURE_TIMEOUT) {
        velo_future_release(g_future);
        g_future = NULL;
    }
    if (kind == PARK_SEND) {
        g_velo_task_registry[PARK_SEND_TARGET_ID] = NULL;
        velo_task_mailbox_drain(&g_send_target.mailbox);
        velo_task_mailbox_destroy(&g_send_target.mailbox);
    }
}

/* A frame borrower's KEEPALIVE (velo_task_keepalive, gitea #967) embedded the
 * way the emitted C embeds it: in the holder's own task struct. */
typedef struct {
    parker_task_t task;
    velo_task_keepalive_t ka;
} keeper_task_t;

typedef struct {
    velo_task_header_t header;
    velo_task_keepalive_t ka;
} light_keeper_t;

static light_keeper_t *
light_keeper_create(void)
{
    light_keeper_t *k = (light_keeper_t *)calloc(1, sizeof(*k));
    if (k != NULL) {
        velo_task_header_init(&k->header, 7, parker_run);
    }
    return k;
}

/* A gated borrower that never reaches its own cleanup, torn down parked, must
 * still drop its keepalive on the task that holds its frame, so that task is
 * freed and not leaked. The holder parks on a timer; the fixture then gives up
 * its creation reference, so the finalizer's release is the holder's LAST one
 * (velo_task_release drops the keepalive there). The owner keeps the
 * fixture's own reference to read. */
static void
test_frame_keepalive_dropped_when_teardown_frees_the_holder(void)
{
    g_kind = PARK_TIMER;
    g_parked = 0;
    velo_scheduler_reset_ids();
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    velo_task_header_t *owner = velo_task_create(9, parker_run);
    TEST_ASSERT_NOT_NULL(owner);
    keeper_task_t *holder = (keeper_task_t *)calloc(1, sizeof(*holder));
    TEST_ASSERT_NOT_NULL(holder);
    velo_messaging_task_header_init(&holder->task.header, 7, parker_run);
    velo_task_header_t *hb = &holder->task.header.base;
    int id = velo_task_registration_acquire(hb);
    TEST_ASSERT_TRUE(id > 0);
    hb->task_id = VELO_TASK_MAKE_ID(id, 0);
    hb->sched_state = VELO_TASK_STATUS_READY;

    velo_task_keepalive(&holder->ka, hb, owner);
    int owner_kept = (int)velo_ref_count(&owner->refc);
    velo_task_status_t st = parker_run(hb);
    int blocked = st == VELO_TASK_STATUS_BLOCKED;
    /* Hand the holder to the runtime: its parked reference is now its last. */
    velo_task_release(hb);

    velo_worker_detach(scheduler);
    velo_scheduler_destroy(scheduler);
    int owner_after = (int)velo_ref_count(&owner->refc);
    velo_task_release(owner);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_parked, "the holder never parked");
    TEST_ASSERT_TRUE_MESSAGE(blocked, "the holder's park did not block");
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, owner_kept,
                                  "the keepalive did not take a reference");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, owner_after,
                                  "the teardown left the owner kept alive");
}

/* The single release: the holder's own drop (its terminate) releases the
 * owner once, and its later last release finds nothing left to drop. */
static void
test_frame_keepalive_released_exactly_once(void)
{
    velo_task_header_t *owner = velo_task_create(9, parker_run);
    light_keeper_t *holder = light_keeper_create();
    TEST_ASSERT_NOT_NULL(owner);
    TEST_ASSERT_NOT_NULL(holder);
    velo_task_keepalive(&holder->ka, &holder->header, owner);
    int kept = (int)velo_ref_count(&owner->refc);
    velo_task_keepalive_drop(&holder->header);
    int dropped = (int)velo_ref_count(&owner->refc);
    velo_task_keepalive_drop(&holder->header);
    velo_task_release(&holder->header);
    int after = (int)velo_ref_count(&owner->refc);
    velo_task_release(owner);
    TEST_ASSERT_EQUAL_INT(2, kept);
    TEST_ASSERT_EQUAL_INT(1, dropped);
    TEST_ASSERT_EQUAL_INT(1, after);
}

/* One holder with several keepalives (a frame borrow's and one per
 * destination a hidden spawn hands it, gitea #2104): one on a task and three
 * on another. One drop releases every one exactly once; a second drop and the
 * holder's last release find nothing left. */
typedef struct {
    velo_task_header_t header;
    velo_task_keepalive_t ka[4];
} multi_keeper_t;

static void
test_keepalive_several_per_holder(void)
{
    velo_task_header_t *a = velo_task_create(9, parker_run);
    velo_task_header_t *b = velo_task_create(9, parker_run);
    multi_keeper_t *holder = (multi_keeper_t *)calloc(1, sizeof(*holder));
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(holder);
    velo_task_header_init(&holder->header, 7, parker_run);
    velo_task_keepalive(&holder->ka[0], &holder->header, a);
    velo_task_keepalive(&holder->ka[1], &holder->header, b);
    velo_task_keepalive(&holder->ka[2], &holder->header, b);
    velo_task_keepalive(&holder->ka[3], &holder->header, b);
    int a_kept = (int)velo_ref_count(&a->refc);
    int b_kept = (int)velo_ref_count(&b->refc);
    velo_task_keepalive_drop(&holder->header);
    int a_dropped = (int)velo_ref_count(&a->refc);
    int b_dropped = (int)velo_ref_count(&b->refc);
    velo_task_keepalive_drop(&holder->header);
    velo_task_release(&holder->header);
    int a_after = (int)velo_ref_count(&a->refc);
    int b_after = (int)velo_ref_count(&b->refc);
    velo_task_release(a);
    velo_task_release(b);
    TEST_ASSERT_EQUAL_INT(2, a_kept);
    TEST_ASSERT_EQUAL_INT(4, b_kept);
    TEST_ASSERT_EQUAL_INT(1, a_dropped);
    TEST_ASSERT_EQUAL_INT(1, b_dropped);
    TEST_ASSERT_EQUAL_INT(1, a_after);
    TEST_ASSERT_EQUAL_INT(1, b_after);
}

/* The holder's LAST release drops every keepalive it still holds. */
static void
test_keepalive_several_dropped_at_last_release(void)
{
    velo_task_header_t *a = velo_task_create(9, parker_run);
    velo_task_header_t *b = velo_task_create(9, parker_run);
    multi_keeper_t *holder = (multi_keeper_t *)calloc(1, sizeof(*holder));
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(holder);
    velo_task_header_init(&holder->header, 7, parker_run);
    velo_task_keepalive(&holder->ka[0], &holder->header, a);
    velo_task_keepalive(&holder->ka[1], &holder->header, b);
    velo_task_release(&holder->header);
    int a_after = (int)velo_ref_count(&a->refc);
    int b_after = (int)velo_ref_count(&b->refc);
    velo_task_release(a);
    velo_task_release(b);
    TEST_ASSERT_EQUAL_INT(1, a_after);
    TEST_ASSERT_EQUAL_INT(1, b_after);
}

/* THE SETTLE RELEASE (docs/async-terminate.md 9.1) runs at a task's last
 * reference only while the settle proof is set, once, and only for a run_fn
 * that registered one: without the proof a child may still be running, and
 * the release would free what it borrows. */
static int g_settle_calls;

static velo_task_status_t
settle_probe_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
settle_unregistered_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

static void
settle_count(velo_task_header_t *task)
{
    (void)task;
    g_settle_calls++;
}

static void
test_settle_release_runs_only_under_the_proof(void)
{
    g_settle_calls = 0;
    TEST_ASSERT_TRUE(velo_task_settle_register(settle_probe_run, settle_count));
    TEST_ASSERT_TRUE(velo_task_settle_register(settle_probe_run, settle_count));
    TEST_ASSERT_FALSE(velo_task_settle_proved());

    velo_task_header_t *live = velo_task_create(9, settle_probe_run);
    TEST_ASSERT_NOT_NULL(live);
    velo_task_release(live);
    int unproved = g_settle_calls;

    /* A scheduler stand-in homed at id 3; the tasks below are homed there,
     * and `stray` on another scheduler gets no release. */
    static velo_scheduler_t proved_sched;
    proved_sched.header.task_id = 3;
    velo_scheduler_t *proved_list[1] = {&proved_sched};
    velo_task_settle_set_proved(proved_list, 1);
    velo_task_header_t *kept = velo_task_create(9, settle_probe_run);
    velo_task_header_t *other = velo_task_create(9, settle_unregistered_run);
    velo_task_header_t *stray = velo_task_create(9, settle_probe_run);
    TEST_ASSERT_NOT_NULL(kept);
    TEST_ASSERT_NOT_NULL(other);
    TEST_ASSERT_NOT_NULL(stray);
    kept->task_id = VELO_TASK_MAKE_ID(1, 3);
    other->task_id = VELO_TASK_MAKE_ID(2, 3);
    stray->task_id = VELO_TASK_MAKE_ID(3, 4);
    velo_ref_inc(&kept->refc);
    velo_task_release(kept);
    int before_last = g_settle_calls;
    velo_task_release(kept);
    velo_task_release(other);
    velo_task_release(stray);
    int proved = g_settle_calls;
    velo_task_settle_set_proved(NULL, 0);
    TEST_ASSERT_FALSE(velo_task_settle_proved());

    TEST_ASSERT_EQUAL_INT_MESSAGE(0, unproved,
                                  "the settle release ran with no proof set");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, before_last,
                                  "the settle release ran before the last "
                                  "reference");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, proved,
                                  "the settle release did not run exactly "
                                  "once, for the registered task homed on "
                                  "the proved scheduler alone");
}

/* The list is process-wide and a holder's last release may run on any
 * thread: KEEPALIVE_THREADS threads each take a keepalive on one shared owner
 * for their own holders, then each releases ANOTHER thread's holders (half by
 * an explicit drop, half by the last release alone). Every reference comes
 * back exactly once. */
#define KEEPALIVE_THREADS 4
#define KEEPALIVE_PER_THREAD 500

typedef struct {
    velo_task_header_t *owner;
    light_keeper_t *mine[KEEPALIVE_PER_THREAD];
    light_keeper_t **theirs;
    int failed;
} keepalive_worker_t;

static void *
keepalive_take(void *arg)
{
    keepalive_worker_t *w = arg;
    for (int i = 0; i < KEEPALIVE_PER_THREAD; i++) {
        w->mine[i] = light_keeper_create();
        if (w->mine[i] == NULL) {
            w->failed = 1;
            return NULL;
        }
        velo_task_keepalive(&w->mine[i]->ka, &w->mine[i]->header, w->owner);
    }
    return NULL;
}

static void *
keepalive_give_back(void *arg)
{
    keepalive_worker_t *w = arg;
    for (int i = 0; i < KEEPALIVE_PER_THREAD; i++) {
        if (w->theirs[i] == NULL) {
            continue;
        }
        if (i % 2 == 0) {
            velo_task_keepalive_drop(&w->theirs[i]->header);
        }
        velo_task_release(&w->theirs[i]->header);
    }
    return NULL;
}

static void
test_frame_keepalive_across_threads(void)
{
    velo_task_header_t *owner = velo_task_create(9, parker_run);
    TEST_ASSERT_NOT_NULL(owner);
    static keepalive_worker_t w[KEEPALIVE_THREADS];
    velo_thread_t th[KEEPALIVE_THREADS];
    memset(w, 0, sizeof w);
    for (int t = 0; t < KEEPALIVE_THREADS; t++) {
        w[t].owner = owner;
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&th[t], keepalive_take, &w[t]));
    }
    for (int t = 0; t < KEEPALIVE_THREADS; t++) {
        velo_thread_join(&th[t]);
    }
    int kept = (int)velo_ref_count(&owner->refc);
    for (int t = 0; t < KEEPALIVE_THREADS; t++) {
        w[t].theirs = w[(t + 1) % KEEPALIVE_THREADS].mine;
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[t], keepalive_give_back, &w[t]));
    }
    for (int t = 0; t < KEEPALIVE_THREADS; t++) {
        velo_thread_join(&th[t]);
    }
    int after = (int)velo_ref_count(&owner->refc);
    velo_task_release(owner);
    for (int t = 0; t < KEEPALIVE_THREADS; t++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, w[t].failed, "a holder alloc failed");
    }
    TEST_ASSERT_EQUAL_INT(1 + KEEPALIVE_THREADS * KEEPALIVE_PER_THREAD, kept);
    TEST_ASSERT_EQUAL_INT(1, after);
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The premise assertions every case shares: without them the slot-clear check
 * passes on a task that never parked or was never registered. */
static void
assert_premises(const park_result_t *r)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, r->parked,
                                  "the task never reached a park");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, r->blocked,
                                  "the park did not block — the registration "
                                  "it should have left behind was never made");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r->registered_before, "the task was not registered before teardown");
}

/* The MAILBOX park (backlog #64b): the one that is in none of the three
 * registries, so neither the finalizers nor the ready-band drain could reach
 * it. Its slot is reclaimed by velo_scheduler_destroy's home-keyed sweep. */
static void
test_mailbox_parked_task_leaves_the_registry(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_MAILBOX, false, &r);
    assert_premises(&r);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r.slot_clear_after,
        "a MAILBOX-parked task survived teardown with its registry slot still "
        "naming it — nothing frees or unregisters it (backlog #64b)");
}

static void
test_timer_parked_task_leaves_the_registry(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_TIMER, false, &r);
    assert_premises(&r);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r.slot_clear_after,
        "a TIMER-parked task was freed at teardown with its registry slot "
        "still naming it (velo_scheduler_timer_fini)");
}

static void
test_io_parked_task_leaves_the_registry(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_IO, false, &r);
    assert_premises(&r);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r.slot_clear_after,
        "an FD-parked task was freed at teardown with its registry slot still "
        "naming it (velo_scheduler_io_fini)");
}

static void
test_future_parked_task_leaves_the_registry(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_FUTURE, false, &r);
    assert_premises(&r);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r.slot_clear_after,
        "a FUTURE-parked task was freed at teardown with its registry slot "
        "still naming it (velo_scheduler_future_fini)");
}

/* THE JOIN-PIN CYCLE (#60/#64 residue, now closed): the parked task owns an
 * open nursery scope, whose init pinned its owner — the task itself. Teardown
 * must cut that cycle (velo_nursery_teardown_scopes) or the task pins itself
 * forever; the refc_after assertion is the discriminator. One case per
 * teardown site that must call the release path: the MAILBOX case exercises
 * the registry sweep, TIMER/IO/FUTURE the three park finalizers, and the
 * queued case below the ready-band drain — a helper proven at one site says
 * nothing about the others.
 *
 * refc_before pins the premise: creation (1) + the scope's JOIN PIN (1) + the
 * park reference where the park takes one (timer/io/future do, a bare mailbox
 * BLOCK_RECEIVE does not). Without it, refc_after == 1 would also pass if the
 * pin was never taken at all. */
static void
assert_join_pin_released(const park_result_t *r, int refc_before)
{
    assert_premises(r);
    TEST_ASSERT_EQUAL_INT_MESSAGE(refc_before, r->refc_before,
                                  "the fixture's premise is off: the JOIN PIN "
                                  "(or the park reference) was never taken, so "
                                  "the release assertion below proves nothing");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r->refc_after,
        "the nursery's JOIN PIN survived teardown — the owner pins itself "
        "(nursery->owner == self) and nothing cut the cycle "
        "(velo_nursery_teardown_scopes)");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, r->slot_clear_after,
                                  "the pinned owner's registry slot survived "
                                  "teardown");
}

static void
test_join_pinned_owner_mailbox_park_releases_the_pin(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_MAILBOX, true, &r);
    assert_join_pin_released(&r, 2);
}

static void
test_join_pinned_owner_timer_park_releases_the_pin(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_TIMER, true, &r);
    assert_join_pin_released(&r, 3);
}

static void
test_join_pinned_owner_io_park_releases_the_pin(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_IO, true, &r);
    assert_join_pin_released(&r, 3);
}

static void
test_join_pinned_owner_future_park_releases_the_pin(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_FUTURE, true, &r);
    assert_join_pin_released(&r, 3);
}

/* PARK_SEND, the backpressure door onto the same finalizer. Kept as its own
 * pair rather than folded into the PARK_FUTURE cases because the route in is
 * what is under test: if velo_task_send_wait ever stopped parking on a future
 * — a bare park, a fourth registry, a yield-instead — these two would fail
 * while the PARK_FUTURE pair stayed green, which is exactly the "a helper
 * proven at one site says nothing about the others" rule this file is built
 * on. They also carry the send-space registry through teardown: its cells and
 * the future registry's awaiters are released by two different finalizers, in
 * either order (the table holds a reference of its own, so neither can drop a
 * cell's last one), and this pair is what exercises both together. */
static void
test_send_parked_task_leaves_the_registry(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_SEND, false, &r);
    assert_premises(&r);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, r.slot_clear_after,
        "a task parked on a full mailbox (velo_task_send_wait) was freed at "
        "teardown with its registry slot still naming it");
}

static void
test_join_pinned_owner_send_park_releases_the_pin(void)
{
    park_result_t r = {0};
    /* 3, the same premise as the future park: creation + the join pin + the
     * one park reference. A different number here would mean the send park
     * took a reference of its OWN on top of the future's — the fourth
     * registration this design exists to avoid. */
    run_parked_teardown(PARK_SEND, true, &r);
    assert_join_pin_released(&r, 3);
}

/* A timed await sits in TWO registries (future awaiter + timer heap), so both
 * finalizers visit the task and velo_nursery_teardown_scopes runs TWICE. The
 * pin must drop exactly once — refc lands on 1, not 0 (a UAF) or 2 (a leak) —
 * pinning the second run as a strict no-op. refc_before is 4: creation + pin
 * + one park reference PER registry. */
static void
test_join_pinned_owner_dual_registry_park_releases_the_pin(void)
{
    park_result_t r = {0};
    run_parked_teardown(PARK_FUTURE_TIMEOUT, true, &r);
    assert_join_pin_released(&r, 4);
}

/* The READY-BAND DRAIN's copy of the same obligation: a nursery owner still
 * QUEUED at teardown (it spawned a scope but never got its slice) is pinned
 * exactly like a parked one, and velo_task_destroy knows nothing about
 * nurseries — the drain must cut the cycle itself before destroying. */
static void
test_join_pinned_owner_queued_at_teardown_releases_the_pin(void)
{
    velo_scheduler_reset_ids();

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    parker_task_t *task = (parker_task_t *)calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_messaging_task_header_init(&task->header, 7, parker_run);

    /* The scope registers the owner itself and takes the pin (refc 1 -> 2);
     * queueing takes the ready queue's reference (-> 3). */
    velo_nursery_init(&task->nursery, &task->header.base);
    int id = velo_nursery_owner_id(&task->nursery);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(scheduler, &task->header.base);
    int refc_before = (int)velo_ref_count(&task->header.base.refc);

    velo_worker_detach(scheduler);
    velo_scheduler_destroy(scheduler);

    /* Collect, clean up, then assert — same discipline as the fixture. The
     * ring is this holder's to release: resource teardown runs at the LAST
     * reference (velo_task_free), and that reference is the fixture's. */
    int refc_after = (int)velo_ref_count(&task->header.base.refc);
    int slot_clear = (g_velo_task_registry[id] == NULL);
    velo_task_mailbox_drain(velo_task_mailbox_of(&task->header.base));
    velo_task_mailbox_destroy(velo_task_mailbox_of(&task->header.base));
    free(task);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);

    TEST_ASSERT_EQUAL_INT_MESSAGE(3, refc_before,
                                  "the fixture's premise is off: creation + "
                                  "pin + queue reference expected");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, refc_after,
        "a QUEUED nursery owner's JOIN PIN survived teardown — the ready-band "
        "drain did not cut the cycle (velo_nursery_teardown_scopes)");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, slot_clear, "the queued owner's registry slot survived teardown");
}

/* THE BARE-FREE CLASS IS CLOSED (the #64 residue, structural item B): when
 * the RUNTIME drops a task's LAST reference, the free now runs the one
 * teardown path (velo_task_free behind velo_task_release) — the mailbox
 * ring, any undelivered envelopes and the task storage go with the header.
 * Before the must-check velo_ref_dec, that final drop was a bare free()
 * inside ref.c, which could not know a ring exists, so this exact shape
 * leaked the ring AND the parked envelope.
 *
 * The shape: a task asleep on a timer (BLOCKED, not BLOCKED_RECEIVE, so a
 * send parks its envelope in the ring WITHOUT waking it), whose creation
 * reference the fixture hands back before teardown — the timer's park
 * reference is then the last one, and velo_scheduler_timer_fini's release
 * frees the task.
 *
 * THE TEETH ARE LSAN'S, stated plainly: after the free nothing is observable
 * in-binary, so this case passes vacuously in a plain build and bites only
 * under ASan/LSan (run the build-asan binary). Verified by neutering
 * velo_task_free to a bare free() in a scratch copy: LSan reports the ring
 * and the envelope, exactly the pre-B leak. */
static void
test_runtime_last_release_frees_ring_and_envelopes(void)
{
    g_kind = PARK_TIMER;
    g_parked = 0;
    velo_scheduler_reset_ids();

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    parker_task_t *task = (parker_task_t *)calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_messaging_task_header_init(&task->header, 7, parker_run);
    int id = velo_task_registration_acquire(&task->header.base);
    TEST_ASSERT_TRUE(id > 0);
    task->header.base.task_id = VELO_TASK_MAKE_ID(id, 0);
    task->header.base.sched_state = VELO_TASK_STATUS_READY;

    velo_task_status_t st = parker_run(&task->header.base);
    TEST_ASSERT_EQUAL_INT(1, g_parked);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED, st);

    /* An undelivered envelope: the sleeper is BLOCKED, not BLOCKED_RECEIVE,
     * so the send lands in the ring and wakes nothing. Self-addressed — the
     * sender id only routes, and this task is the one registered here. */
    uint64_t payload = 42;
    TEST_ASSERT_TRUE(velo_task_send(id, id, 1, &payload, sizeof payload));

    /* Hand the creation reference to the runtime: the timer's park reference
     * is now the LAST one, so teardown's release must free EVERYTHING. */
    velo_task_release(&task->header.base);
    task = NULL; /* the runtime owns it; the fixture must not touch it again */

    velo_worker_detach(scheduler);
    velo_scheduler_destroy(scheduler);

    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
}

/* THE WALK, not just the head: every fixture case above opens exactly ONE
 * scope, so a teardown that only ever released the innermost nursery would
 * pass all of them. Three scopes on one stack (sharing one registration, each
 * taking its own pin) make velo_nursery_teardown_scopes' loop load-bearing. */
static void
test_join_pinned_owner_three_scopes_all_release(void)
{
    typedef struct {
        velo_messaging_task_header_t header;
        velo_nursery_t scopes[3];
    } multi_scope_task_t;

    g_kind = PARK_MAILBOX;
    g_parked = 0;
    velo_scheduler_reset_ids();

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);

    multi_scope_task_t *task = (multi_scope_task_t *)calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_messaging_task_header_init(&task->header, 7, parker_run);

    /* Innermost last, the order a task opening nested `with Domain()` blocks
     * produces. All three reuse one registration (init's acquire) and each
     * takes its own JOIN PIN: refc 1 -> 4. */
    for (int i = 0; i < 3; i++) {
        velo_nursery_init(&task->scopes[i], &task->header.base);
    }
    int id = velo_nursery_owner_id(&task->scopes[0]);
    TEST_ASSERT_TRUE(id > 0);

    task->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_task_status_t st = parker_run(&task->header.base);
    int parked = g_parked;
    int blocked = (st == VELO_TASK_STATUS_BLOCKED_RECEIVE);
    int refc_before = (int)velo_ref_count(&task->header.base.refc);

    velo_worker_detach(scheduler);
    velo_scheduler_destroy(scheduler);

    int refc_after = (int)velo_ref_count(&task->header.base.refc);
    int slot_clear = (g_velo_task_registry[id] == NULL);
    velo_task_mailbox_drain(velo_task_mailbox_of(&task->header.base));
    velo_task_mailbox_destroy(velo_task_mailbox_of(&task->header.base));
    free(task);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, parked, "the task never reached its park");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, blocked, "the park did not block");
    TEST_ASSERT_EQUAL_INT_MESSAGE(4, refc_before,
                                  "the fixture's premise is off: creation + "
                                  "THREE pins expected");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, refc_after,
        "a multi-scope owner kept a JOIN PIN through teardown — "
        "velo_nursery_teardown_scopes released the head scope but not the "
        "whole stack");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, slot_clear,
        "the multi-scope owner's registry slot survived "
        "teardown");
}

/* THE HOME KEY, and the two things it must get right — neither of which the
 * cases above can see, because they run one scheduler whose id is 0.
 *
 * (a) A task parked with home 1 must SURVIVE scheduler 0's teardown. Delete the
 *     home term from the sweep and this fails; without this case the sweep
 *     could take every registered task at every teardown and the suite stays
 *     green (measured).
 * (b) A registered task that was NEVER QUEUED must survive too. velo_task_
 *     header_init leaves task_id 0, and the home bits are stamped only on
 *     queueing, so such a task reads as home 0 — indistinguishable from
 *     scheduler 0. That alias made destroying scheduler 0 unregister a live
 *     task somebody else owned; the INIT skip is what separates them. */
static void
test_sweep_takes_only_this_schedulers_tasks(void)
{
    velo_scheduler_reset_ids();

    velo_scheduler_t *s0 = velo_scheduler_create();
    velo_scheduler_t *s1 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s0);
    TEST_ASSERT_NOT_NULL(s1);
    velo_mutex_t *m0 = velo_mutex_create();
    velo_cond_t *c0 = velo_cond_create();
    velo_mutex_t *m1 = velo_mutex_create();
    velo_cond_t *c1 = velo_cond_create();
    velo_scheduler_set_sync(s0, m0, c0);
    velo_scheduler_set_sync(s1, m1, c1);

    /* (a) parked, homed on s1 — but never run, so mark it started by hand: the
     * sweep must key on the HOME, not on this task being unrunnable. */
    parker_task_t *homed = (parker_task_t *)calloc(1, sizeof(*homed));
    TEST_ASSERT_NOT_NULL(homed);
    velo_messaging_task_header_init(&homed->header, 7, parker_run);
    int hid = velo_task_register(&homed->header.base);
    TEST_ASSERT_TRUE(hid > 0);
    homed->header.base.task_id =
        VELO_TASK_MAKE_ID(hid, (uint32_t)s1->header.task_id);
    homed->header.base.sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;

    /* (b) registered, never queued: task_id keeps its INIT state and home 0. */
    parker_task_t *unqueued = (parker_task_t *)calloc(1, sizeof(*unqueued));
    TEST_ASSERT_NOT_NULL(unqueued);
    velo_messaging_task_header_init(&unqueued->header, 8, parker_run);
    int uid = velo_task_register(&unqueued->header.base);
    TEST_ASSERT_TRUE(uid > 0);

    velo_scheduler_destroy(s0);

    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        &homed->header.base, g_velo_task_registry[hid],
        "scheduler 0's teardown took a task homed on scheduler 1 — the sweep "
        "is not keyed on the home");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        &unqueued->header.base, g_velo_task_registry[uid],
        "scheduler 0's teardown took a REGISTERED BUT NEVER QUEUED task: its "
        "unstamped home reads as 0, so the INIT skip is what tells them apart");

    /* ...and s1's own teardown does take the one homed on it. */
    velo_scheduler_destroy(s1);
    TEST_ASSERT_NULL_MESSAGE(g_velo_task_registry[hid],
                             "scheduler 1's teardown left its own parked "
                             "task's slot behind");

    velo_task_unregister_task(&unqueued->header.base);
    velo_task_mailbox_destroy(velo_task_mailbox_of(&homed->header.base));
    velo_task_mailbox_destroy(velo_task_mailbox_of(&unqueued->header.base));
    free(homed);
    free(unqueued);
    velo_mutex_destroy(m0);
    velo_cond_destroy(c0);
    velo_mutex_destroy(m1);
    velo_cond_destroy(c1);
}

/* ========================================================================== */
/* The MAILBOX-PARKED LIST at teardown                                        */
/* ========================================================================== */

static velo_task_status_t
recv_timeout_run(velo_task_header_t *self)
{
    /* BLOCKED_RECEIVE *and* a timer registration: this task is on its
     * scheduler's mailbox-parked list AND in the timer heap, which is the
     * combination the teardown ordering turns on. */
    return velo_task_receive_timeout(self, 60000);
}

/* A task parked by velo_task_receive_timeout must not be walked after the
 * timer finalizer frees it.
 *
 * THE BUG THIS PINS, which every existing gate reported green — including
 * asan_runtime_tier: the mailbox-parked list was cleared AFTER
 * velo_scheduler_timer_fini. That finalizer drops the timer's park reference,
 * which for this shape is the task's LAST, so it frees; the clear loop then
 * spliced through freed memory (ASan: heap-use-after-free in
 * velo_task_list_del). The fix is ordering — the clear runs before anything
 * that can free a parked task.
 *
 * DISPATCHED FOR REAL, not by calling the run_fn directly as the shared
 * fixture above does. The link happens in the scheduler's BLOCKED_RECEIVE
 * dispatch arm, so a hand-called run_fn never reaches it and this case would
 * pass with the list permanently empty — the exact reason the existing
 * teardown coverage could not see the defect. */
static void
test_receive_timeout_parked_task_survives_teardown(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);

    velo_messaging_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    /* NO explicit velo_task_mailbox_init: the messaging header init already
     * allocates the ring, and a second init overwrites the pointer and leaks
     * it (ASan caught exactly that). test_pipeline's mock does NOT init, which
     * is why the explicit call is right there and wrong here. */
    velo_messaging_task_header_init(task, 'p', recv_timeout_run);
    task->base.sched_state = VELO_TASK_STATUS_READY;

    velo_scheduler_queue_task(scheduler, &task->base);
    /* Hand the creation reference to the runtime: after the park, the timer's
     * registration holds the only remaining one, so timer_fini's release is
     * what frees the task. */
    velo_task_release(&task->base);

    velo_scheduler_as_coroutine_run(&scheduler->header);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_TASK_STATUS_BLOCKED_RECEIVE, task->base.sched_state,
        "the task must actually have parked, or this pins nothing");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        1, (uint32_t)velo_task_list_count(&scheduler->mbox_parked),
        "a receive-timeout park must be on the mailbox-parked list");

    /* The teardown under test. With the clear misordered this is a
     * heap-use-after-free that only ASan reports; the assertions above are
     * what make the case reach it at all. */
    velo_scheduler_destroy(scheduler);
}

/* Parks on its mailbox, so it is exactly what the teardown sweep reclaims. */
static velo_task_status_t
hwm_parker_run(velo_task_header_t *self)
{
    /* The macro, not a bare return: it sets sched_state AND returns the
     * status. Returning the status alone leaves sched_state READY, so the
     * task never reads as parked (measured — this pin failed on it). */
    VELO_TASK_BLOCK_RECEIVE(self);
}

/* THE SWEEP BOUND COVERS THE HIGHEST REGISTERED SLOT.
 *
 * velo_scheduler_destroy's teardown sweep no longer walks all
 * VELO_CONFIG_MAX_TASKS slots; it stops at velo_task_registry_high_water().
 * That mark is ONE PAST the highest claimed index, so the walk is `i < mark`.
 * Get either half of that pair wrong -- store the index instead of one past
 * it, or make the loop inclusive against a one-past mark -- and the sweep
 * silently skips the top slot. The symptom is a leaked registry slot and a
 * leaked task: nothing fails, nothing warns.
 *
 * Three existing cases in this file happen to catch the off-by-one today,
 * purely because their parked task is the highest index registered at that
 * moment. Any future case that registers one more task afterwards silences
 * all three at once. This one arranges the condition deliberately.
 *
 * COST: cycling the register cursor a full round is O(1) per call (the scan
 * finds the cursor slot free on its first probe), MEASURED at ~2.9 ms.
 *
 * RUNS LAST IN THIS FILE ON PURPOSE: it leaves the high-water mark at the
 * ceiling, so every later teardown in this binary would walk the whole
 * registry again -- harmless, but it would remove the incidental teeth the
 * three cases above still provide.
 */
void
test_sweep_bound_covers_the_highest_registered_slot(void)
{
    /* Cycle the cursor so the next claim lands at the TOP usable index. */
    velo_task_header_t spin;
    memset(&spin, 0, sizeof(spin));
    velo_task_header_init(&spin, 0, hwm_parker_run);
    int last = 0;
    for (int n = 0; n < VELO_CONFIG_MAX_TASKS; n++) {
        int id = velo_task_register(&spin);
        if (id <= 0) {
            break;
        }
        velo_task_unregister(id);
        last = id;
        if (id == VELO_CONFIG_MAX_TASKS - 2) {
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_CONFIG_MAX_TASKS - 2, last,
                                  "premise: the cursor must have cycled to the "
                                  "top usable index, or this pins nothing");

    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_messaging_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_messaging_task_header_init(task, 'h', hwm_parker_run);
    task->base.sched_state = VELO_TASK_STATUS_READY;

    int tid = velo_task_register(&task->base);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_CONFIG_MAX_TASKS - 1, tid,
        "premise: this task must occupy the TOP slot");
    task->base.task_id = VELO_TASK_MAKE_ID(tid, wid);

    /* Park it for real, so it is on the mailbox-parked list and is exactly the
     * shape the sweep exists to reclaim. */
    velo_scheduler_queue_task(sched, &task->base);
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                          task->base.sched_state);

    velo_scheduler_destroy(sched);

    TEST_ASSERT_NULL_MESSAGE(g_velo_task_registry[tid],
                             "the sweep's bound skipped the HIGHEST registered "
                             "slot — the mark is one-past-the-end and the walk "
                             "must be `i < mark`");

    /* THE TEST STILL HOLDS THE CREATION REFERENCE, and must drop it. The sweep
     * reclaims the SLOT and releases only what it took: its inc/release pair is
     * deliberately net-zero, because a mailbox park registers with nobody and
     * so leaves no park reference to give back. Its own comment states the
     * consequence — "a task some external holder still references is untouched
     * by that dec: the holder keeps the memory". Here that holder is this test,
     * and LeakSanitizer said so. */
    velo_task_release(&task->base);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_timer_parked_task_leaves_the_registry);
    RUN_TEST(test_frame_keepalive_dropped_when_teardown_frees_the_holder);
    RUN_TEST(test_frame_keepalive_released_exactly_once);
    RUN_TEST(test_keepalive_several_per_holder);
    RUN_TEST(test_keepalive_several_dropped_at_last_release);
    RUN_TEST(test_settle_release_runs_only_under_the_proof);
    RUN_TEST(test_frame_keepalive_across_threads);
    RUN_TEST(test_mailbox_parked_task_leaves_the_registry);
    RUN_TEST(test_sweep_takes_only_this_schedulers_tasks);
    RUN_TEST(test_io_parked_task_leaves_the_registry);
    RUN_TEST(test_future_parked_task_leaves_the_registry);
    RUN_TEST(test_send_parked_task_leaves_the_registry);
    RUN_TEST(test_join_pinned_owner_mailbox_park_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_timer_park_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_io_park_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_future_park_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_send_park_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_dual_registry_park_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_queued_at_teardown_releases_the_pin);
    RUN_TEST(test_join_pinned_owner_three_scopes_all_release);
    RUN_TEST(test_runtime_last_release_frees_ring_and_envelopes);
    RUN_TEST(test_receive_timeout_parked_task_survives_teardown);
    /* LAST: it leaves the high-water mark at the ceiling (see its comment). */
    RUN_TEST(test_sweep_bound_covers_the_highest_registered_slot);
    return UNITY_END();
}
