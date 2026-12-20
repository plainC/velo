/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_nursery_stack.c
 * @brief Integration test: ONE task holding SEVERAL live nurseries — the
 *        core-level half of capability (B) of the nested-nursery epic
 *        (backlog #60).
 *
 * The language cannot express this yet: `domain_body_has_nested_domain` rejects
 * a `with Domain()` inside another, because a task carries exactly one embedded
 * nursery. Sibling capability (A) — a spawned child owning a nursery — is done
 * on both backends (slices 1-3). This is the other one, and per the epic's
 * established discipline the question gets asked at the CORE level FIRST, with
 * no language involved, so the blocker is MEASURED rather than inferred from a
 * lowering attempt. That order is what corrected slice 1's diagnosis after two
 * wrong guesses.
 *
 * The shape, one task, N scopes live at once:
 *
 *     solo (messaging) opens OUTER, spawns a
 *                      opens MID,   spawns b     (three-scope cases only)
 *                      opens INNER, spawns c
 *                      closes them in a configured ORDER
 *
 * Every scope reports to the SAME registry id — velo_nursery_init reuses an
 * existing registration (measured in slice 1) — so all completions land on the
 * one mailbox, and that is what the whole file is about.
 *
 * TWO INDEPENDENT hazards live here, and writing this file BEFORE either fix
 * corrected what was expected of both — which is the whole reason for asking at
 * this level first. Both are now closed, and the cases below pin the fixes:
 *
 *   1. THE DEMUX, and its consequence was a HANG, not a wrong answer.
 *      velo_nursery_drain used to credit every envelope it popped to itself, so
 *      the first scope to close credited ALL of them, and the next one parked
 *      on a completion already consumed and never ran again. The expected
 *      failure was a mis-credited result; it was really a scope that could not
 *      close.
 *
 *      That also ruled out the tempting fix: the drain CANNOT "skip what is not
 *      mine", because a mailbox is a FIFO ring with peek/pop_discard — whoever
 *      pops an envelope owns it — and a completion left in the ring would not
 *      re-wake the task either, since the wake fires on DELIVERY and that has
 *      already happened. So the drain consumes the mailbox once and credits
 *      each completion to whichever scope owns that SENDER, handing a sibling's
 *      envelope to that sibling's pending queue. FIXED by the stack-aware drain
 *      (slice 4a).
 *
 *   2. THE REGISTRATION LIFETIME — not the demux, and the bigger one.
 *      velo_nursery_fini used to UNREGISTER the owner id. An inner scope finis
 *      while an outer one is still live, so a child that reports LATE found a
 *      NULL registry slot and could not deliver AT ALL. FIXED by refcounting
 *      the registration (backlog #62).
 *
 * The two differ in mechanism AND in the ordering that triggers them, which is
 * why they need a case each rather than two views of one run.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/mailbox.h"
#include "velo/nursery.h"
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* Scope indices, OUTERMOST first — so `scopes[i]` is opened in index order and
 * the nursery stack ends up headed by the innermost, exactly as a lexical
 * nesting would leave it. */
enum {
    SCOPE_OUTER = 0,
    SCOPE_MID = 1,
    SCOPE_INNER = 2,
    SCOPE_MAX = 3,
};

/* Distinct per-scope child results, so a mis-credited completion shows up as a
 * WRONG SUM and not merely as a wrong count — a drain that counted correctly
 * but handed the wrong envelope to on_done would otherwise pass. */
static const int g_kid_result[SCOPE_MAX] = {100, 7, 3};

/* ------------------------------------------------------------ scenario --- */

/* Which scopes to open, OUTERMOST first, and how many — a list rather than a
 * count, because the two-scope scenarios want OUTER and INNER with no MID
 * between them, and the scope indices have to keep meaning what they say. */
static int g_open[SCOPE_MAX];
static int g_open_count;
/* Which scope each close PHASE closes, in phase order; -1 = nothing. */
static int g_close_order[SCOPE_MAX];
/* Per scope: give it up (cancel + fini) instead of joining it. */
static int g_abandon[SCOPE_MAX];
/* Per scope: its child yields until *this* flag is non-zero (NULL = never
 * waits). What makes a completion arrive EARLY or LATE relative to a close, and
 * the orderings are what tell the two hazards apart. */
static const int *g_kid_gate[SCOPE_MAX];

/* ------------------------------------------------------------- results --- */

static int g_ran[SCOPE_MAX];        /* the scope's child reached its report */
static int g_terminated[SCOPE_MAX]; /* ...or was cancelled before getting there
                                     */
static int g_delivered[SCOPE_MAX];  /* ...and the report actually landed */
static int g_joined[SCOPE_MAX];     /* the scope's join completed */
static int g_credited[SCOPE_MAX];   /* completions the scope's drain credited */
static int g_saw[SCOPE_MAX];      /* payload sum the scope's drain collected */
static int g_owner_id[SCOPE_MAX]; /* the id the scope resolved to */

/* ------------------------------------------------------------- children --- */

typedef struct {
    velo_task_header_t header;
    int parent_id;
    int result;
    int scope;       /* which scope spawned it (indexes the globals) */
    const int *gate; /* wait for this flag before reporting; NULL = go now */
    int attempts;    /* bounded retries, so a refused report cannot spin */
} kid_task_t;

static velo_task_status_t
kid_run(velo_task_header_t *self)
{
    kid_task_t *k = VELO_CONTAINER_OF(self, kid_task_t, header);
    VELO_TASK_INFO_ANON();
    /* ENTRY_2, and the YIELD arm is REQUIRED, not decoration: this kid yields
     * (to wait out a gate, and to retry a refused report), and ENTRY_1
     * dispatches only READY/INFO/TERMINATING — a YIELD sched_state falls to
     * `default:` and VELO_TASK_FAILs the task.
     *
     * That is not hypothetical: with ENTRY_1 a gated kid died on its first
     * yield, the runtime reported its FAILURE to the owner, and the late-report
     * case then passed for entirely the wrong reason — it asserts "the report
     * did not land", and the report never happened because the reporter was
     * dead. Both labels enter the same code, so a resumed kid simply re-tests
     * its condition. */
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    g_ran[k->scope] = 1;
    /* Gated kids are what make a report race a close: held here, this child's
     * completion arrives AFTER some other scope has already finished. */
    if (k->gate != NULL && *k->gate == 0) {
        VELO_TASK_YIELD(self);
    }
    if (!velo_subtask_complete(self, k->parent_id, &k->result,
                               sizeof(k->result))) {
        /* BOUNDED retries. An unregistered owner can never accept the report,
         * so an unbounded retry loop would spin the engine forever and turn a
         * measurement into a hang. */
        if (++k->attempts < 64) {
            VELO_TASK_YIELD(self);
        }
        VELO_TASK_SUCCEED(self);
    }
    g_delivered[k->scope] = 1;
    VELO_TASK_SUCCEED(self);

terminate:
    /* Recorded so another kid can be GATED on this one having been cancelled —
     * which is what makes the orphaned-completion ordering deterministic rather
     * than a race between two ready kids. The runtime's terminal report goes
     * out after this returns. */
    g_terminated[k->scope] = 1;
    return VELO_TASK_STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- solo --- */

/* One task, SEVERAL nurseries. Messaging tier: a join parks on the mailbox. */
typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t scopes[SCOPE_MAX];
    kid_task_t *kids[SCOPE_MAX];
} solo_task_t;

VELO_TASK_STATES_4(SOLO_OPEN, SOLO_CLOSE_1, SOLO_CLOSE_2, SOLO_CLOSE_3);

/* One callback for every scope: the scope index rides in `ctx`, so a completion
 * credited to the wrong scope lands in the wrong counter rather than being
 * invisible. */
static void
scope_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    int scope = (int)(intptr_t)ctx;
    (void)ok;
    g_credited[scope]++;
    if (size >= sizeof(int)) {
        int v = 0;
        memcpy(&v, payload, sizeof(v));
        g_saw[scope] += v;
    }
}

/* The body of one close phase, shared by the three labels below. Returns true
 * once the phase is finished; false means its join PARKED, and the caller must
 * return from the run_fn so the wake re-enters this same label. The join macro
 * returns out of the enclosing function, which is exactly why this is a macro
 * and not a helper function. */
#define SOLO_CLOSE_PHASE(s, self, phase)                                       \
    do {                                                                       \
        int scope_ = g_close_order[(phase)];                                   \
        if (scope_ >= 0) {                                                     \
            velo_nursery_t *n_ = &(s)->scopes[scope_];                         \
            if (g_abandon[scope_]) {                                           \
                velo_nursery_cancel(n_);                                       \
                velo_nursery_fini(n_);                                         \
            } else {                                                           \
                VELO_NURSERY_JOIN(n_, (self), scope_cb,                        \
                                  (void *)(intptr_t)scope_);                   \
                velo_nursery_fini(n_);                                         \
                g_joined[scope_] = 1;                                          \
            }                                                                  \
        }                                                                      \
    } while (0)

static velo_task_status_t
solo_run(velo_task_header_t *self)
{
    solo_task_t *s = VELO_CONTAINER_OF(self, solo_task_t, header.base);
    static const velo_task_spawn_t solo_spawns[] = {
        {"stack-kid", kid_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(
        0, 1, 0, "nursery-stack", "One task holding several live nurseries",
        .flags = VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
        .spawns = solo_spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_4(self, SOLO_OPEN, SOLO_CLOSE_1, SOLO_CLOSE_2,
                            SOLO_CLOSE_3);

SOLO_OPEN_label:
    /* OUTERMOST first, so the stack ends up headed by the innermost scope —
     * the order a lexical nesting produces. Every init resolves to the SAME
     * owner id: init reuses an existing registration rather than adding a
     * second, which is exactly why the scopes share one mailbox and need a
     * demux. */
    for (int p = 0; p < g_open_count; p++) {
        int i = g_open[p];
        velo_nursery_init(&s->scopes[i], self);
        g_owner_id[i] = velo_nursery_owner_id(&s->scopes[i]);
        s->kids[i]->parent_id = g_owner_id[i];
        if (!VELO_NURSERY_SPAWN(&s->scopes[i], &s->kids[i]->header)) {
            TEST_FAIL_MESSAGE("could not spawn a scope's child");
        }
    }
    self->user_state = SOLO_CLOSE_1;
    /* fall through */

SOLO_CLOSE_1_label:
    SOLO_CLOSE_PHASE(s, self, 0);
    self->user_state = SOLO_CLOSE_2;
    /* fall through */

SOLO_CLOSE_2_label:
    SOLO_CLOSE_PHASE(s, self, 1);
    self->user_state = SOLO_CLOSE_3;
    /* fall through */

SOLO_CLOSE_3_label:
    SOLO_CLOSE_PHASE(s, self, 2);
    VELO_TASK_SUCCEED(self);

terminate:
    /* Termination Cleanup Invariant: release every scope. Cancel+fini is safe
     * on a zeroed or already-finied nursery, and with the JOIN PIN a skipped
     * fini leaks the whole task rather than just a child array. */
    for (int i = 0; i < SCOPE_MAX; i++) {
        velo_nursery_cancel(&s->scopes[i]);
        velo_nursery_fini(&s->scopes[i]);
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* ------------------------------------------------------------- harness --- */

static void
run_stack(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    solo_task_t *solo = (solo_task_t *)calloc(1, sizeof(*solo));
    TEST_ASSERT_NOT_NULL(solo);
    velo_messaging_task_header_init(&solo->header, 53, solo_run);

    for (int p = 0; p < g_open_count; p++) {
        int i = g_open[p];
        kid_task_t *k = (kid_task_t *)calloc(1, sizeof(*k));
        TEST_ASSERT_NOT_NULL(k);
        velo_task_header_init(&k->header, (uint8_t)(51 + i), kid_run);
        k->result = g_kid_result[i];
        k->scope = i;
        k->gate = g_kid_gate[i];
        solo->kids[i] = k;
    }

    solo->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &solo->header.base);
    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);

    /* The harness holds `solo`'s CREATION reference (velo_task_header_init sets
     * refc to 1 and nothing here drops it), so the scheduler's terminal path
     * never takes the count to zero and never calls velo_task_destroy — the
     * task and its mailbox are the harness's to release, whether or not the run
     * completed.
     *
     * The extra reference is taken first because velo_nursery_fini releases the
     * JOIN PIN, whose decrement could otherwise free `solo` before the mailbox
     * is reached. The finis are no-ops on a run that closed every scope; they
     * are here for a run that did not. */
    velo_ref_inc(&solo->header.base.refc);
    for (int i = 0; i < SCOPE_MAX; i++) {
        velo_nursery_fini(&solo->scopes[i]);
    }
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&solo->header.base);
    velo_task_mailbox_drain(mbox);
    velo_task_mailbox_destroy(mbox);
    free(solo);
}

/* Every registry slot must be back — nothing leaked an id. */
static void
assert_registry_drained(void)
{
    for (int i = 0; i < VELO_CONFIG_MAX_TASKS; i++) {
        TEST_ASSERT_NULL_MESSAGE(g_velo_task_registry[i],
                                 "a registry slot survived the run");
    }
}

void
setUp(void)
{
    for (int i = 0; i < SCOPE_MAX; i++) {
        g_ran[i] = 0;
        g_terminated[i] = 0;
        g_delivered[i] = 0;
        g_joined[i] = 0;
        g_credited[i] = 0;
        g_saw[i] = 0;
        g_owner_id[i] = -1;
        g_abandon[i] = 0;
        g_kid_gate[i] = NULL;
        g_close_order[i] = -1;
    }
    /* The default scenario: OUTER + INNER, closed innermost-first. */
    g_open[0] = SCOPE_OUTER;
    g_open[1] = SCOPE_INNER;
    g_open_count = 2;
    g_close_order[0] = SCOPE_INNER;
    g_close_order[1] = SCOPE_OUTER;
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* ---------------------------------------------------------------- cases --- */

/* THE STACK-AWARE DRAIN: two scopes live at once, both children reporting
 * EARLY, so the scope that closes first pops the other's completion off the
 * shared mailbox. Every crediting assertion here was FLIPPED from pinning the
 * limit — before slice 4a the inner join credited BOTH (103) and the outer join
 * hung on a completion already consumed. */
static void
test_two_live_nurseries_in_one_task(void)
{
    run_stack();

    /* Both children run and report: the SPAWN side of a stack already worked
     * before the demux did, which is worth pinning separately so a later
     * regression there is not mistaken for a demux problem. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_OUTER],
                                  "the outer child never ran");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_INNER],
                                  "the inner child never ran");

    /* ONE registry id serves every scope — init reuses the registration. That
     * is the root of both hazards, and it stays true WITH the fix (the stack
     * shares the owner's id; what changed is who owns the unregister, and who
     * each completion is credited to). */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        g_owner_id[SCOPE_OUTER], g_owner_id[SCOPE_INNER],
        "the two scopes were expected to share the owner's registry id");

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_credited[SCOPE_INNER],
                                  "the inner join should credit exactly its "
                                  "own child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        3, g_saw[SCOPE_INNER],
        "the inner join should see its own child's payload, not the outer's");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_OUTER],
        "the outer join should credit exactly its own child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        100, g_saw[SCOPE_OUTER],
        "the outer join should see its own child's payload — handed over by "
        "the inner drain, not consumed by it");

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_joined[SCOPE_INNER],
                                  "the inner join never completed");
    /* AND THE OUTER JOIN COMPLETES. This is the assertion the whole file was
     * built to flip: the pre-slice-4a failure mode was not a silent wrong
     * answer but a HANG — `outer.outstanding` stayed at 1 and its join parked
     * on a message that could never arrive, so the engine went idle with the
     * task still parked, which was the only reason this test returned at all
     * rather than blocking forever. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_joined[SCOPE_OUTER],
        "the outer join should complete: its child's completion was handed to "
        "it, not swallowed by the inner drain");

    /* And the registry drains: the owner now RUNS TO SUCCEED, so every scope
     * reaches fini in the task itself and the last hold on its registration
     * goes with them.
     *
     * Worth recording why the hung version needed the harness's manual finis,
     * because it is the epic's residue and this file no longer demonstrates it:
     * for a MAILBOX-PARKED owner nothing reaches fini. velo_scheduler_destroy
     * walks only ready_bands[], a BLOCKED_RECEIVE task is on no band and in
     * none of the three per-scheduler finalizers' registries, and nothing at
     * teardown signals TERMINATE — measured by instrumenting this task's
     * `terminate:` label, which never ran. So its slot and the whole task (its
     * JOIN PIN never dropped) leaked until process exit. The fix for that is a
     * scheduler-side registry for mailbox parks, still open under #60. */
    assert_registry_drained();
}

/* THE SECOND HAZARD, and the one the shape above does NOT reach: an inner
 * scope's fini used to UNREGISTER the owner id while the OUTER scope was still
 * live.
 *
 * Above, both children report early, so by the time the inner scope closes
 * there is nothing left needing to address the owner. Here the outer child is
 * gated until after the inner join has finished, so it tries to report to an id
 * that used to be gone by then — velo_task_send would find a NULL slot,
 * velo_subtask_report would return false, and the child would retry until its
 * bound.
 *
 * FIXED by backlog #62: the registration is REFCOUNTED
 * (velo_task_registration_acquire/_release), so the inner scope's fini releases
 * its hold and the slot survives while the outer scope still holds one. A count
 * rather than a "last scope to close" rule, because every future holder would
 * otherwise have to re-derive that rule.
 */
static void
test_late_report_survives_an_inner_scope_closing(void)
{
    g_kid_gate[SCOPE_OUTER] = &g_joined[SCOPE_INNER];
    run_stack();

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_OUTER],
                                  "the outer child never ran");
    /* AND ITS REPORT LANDS. Teeth-checked: with the acquire/release change
     * reverted, this child's report fails every attempt. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_delivered[SCOPE_OUTER],
        "the outer child's late report should land: the inner scope's fini "
        "only RELEASES its hold on the owner's registration");

    /* AND THE OUTER SCOPE CLOSES CORRECTLY — which is what makes this a clean
     * SEPARATION of the two hazards rather than a second view of one. The demux
     * bites only when a completion arrives BEFORE another scope's join drains;
     * here the outer child reports AFTER the inner scope closed, so nothing is
     * mis-credited even by the old drain, and only the registration lifetime is
     * under test. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_joined[SCOPE_OUTER],
                                  "the outer join should complete");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_OUTER],
        "the outer scope should credit exactly its child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(100, g_saw[SCOPE_OUTER],
                                  "the outer scope should see its child's "
                                  "payload");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_INNER],
        "the inner scope should credit exactly its child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(3, g_saw[SCOPE_INNER],
                                  "the inner scope should see its child's "
                                  "payload");
    assert_registry_drained();
}

/* THE HANDOVER IN THE OTHER DIRECTION. The first case only ever has the inner
 * drain hand something OUTWARD, so it would pass just as well against a demux
 * that only ever looked one way along the stack. Here the OUTER scope closes
 * first and its drain hands the inner scope's completion INWARD. */
static void
test_outer_scope_closes_first(void)
{
    g_close_order[0] = SCOPE_OUTER;
    g_close_order[1] = SCOPE_INNER;
    run_stack();

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_OUTER],
                                  "the outer child never ran");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_INNER],
                                  "the inner child never ran");

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_joined[SCOPE_OUTER],
                                  "the outer join never completed");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_joined[SCOPE_INNER],
        "the inner join should complete: the outer drain handed its child's "
        "completion to it rather than swallowing it");

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_OUTER],
        "the outer scope should credit exactly its child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(100, g_saw[SCOPE_OUTER],
                                  "the outer scope should see its own child's "
                                  "payload");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_INNER],
        "the inner scope should credit exactly its child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(3, g_saw[SCOPE_INNER],
                                  "the inner scope should see its own child's "
                                  "payload");
    assert_registry_drained();
}

/* A SCOPE GIVEN UP WHILE HOLDING A HANDED-OVER COMPLETION.
 *
 * The handover moves ownership of a heap envelope from the mailbox into the
 * owning scope, so that scope's fini becomes the envelope's only free point —
 * the child array's situation exactly, and the same reason velo_nursery_fini is
 * that array's only free point. Here the outer scope closes first (handing the
 * inner scope's completion inward) and the inner scope is then cancelled and
 * finied WITHOUT ever draining, so nothing credits the envelope and only fini
 * can release it.
 *
 * ITS TEETH ARE A SANITIZER'S. What runs unsanitized is the weaker half — that
 * giving a scope up mid-handover neither crashes nor strands a registry slot —
 * and the leak itself is caught only under ASan (`cmake -B build-asan
 * -DCMAKE_C_FLAGS=-fsanitize=address ...`, which this file was run under).
 * Stated rather than implied, because a case whose real assertion lives in a
 * build the default ladder does not run is a case that can quietly stop pinning
 * anything. */
static void
test_abandoned_scope_frees_its_handed_over_completions(void)
{
    g_close_order[0] = SCOPE_OUTER;
    g_close_order[1] = SCOPE_INNER;
    g_abandon[SCOPE_INNER] = 1;
    run_stack();

    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_OUTER],
                                  "the outer child never ran");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[SCOPE_INNER],
                                  "the inner child never ran");

    /* The outer scope still closes correctly: giving up on a sibling is not
     * supposed to cost this scope its own result. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_joined[SCOPE_OUTER],
                                  "the outer join never completed");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_OUTER],
        "the outer scope should credit exactly its child");
    TEST_ASSERT_EQUAL_INT_MESSAGE(100, g_saw[SCOPE_OUTER],
                                  "the outer scope should see its own child's "
                                  "payload");

    /* And the abandoned scope credits nothing — it never drained. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, g_credited[SCOPE_INNER],
        "the abandoned scope should credit nothing: it never drained");
    assert_registry_drained();
}

/* THREE SCOPES, AND THE MIDDLE ONE CLOSES FIRST — the case that makes the
 * nursery stack a STACK rather than a pair, and the only shape in this file
 * that can catch a fini which unlinks by POPPING THE HEAD instead of walking
 * the chain.
 *
 * Why nothing shallower reaches it: a head-popping unlink only corrupts the
 * chain when the nursery being removed is NOT the head, and the damage is only
 * observable if some LATER drain then has to walk the chain to place an
 * envelope. Two scopes cannot produce both — after the non-head scope closes,
 * the one scope left resolves its own children without ever walking (the demux
 * tests `self` first). PLANTED AND MEASURED: a head-popping unlink passes all
 * four cases above and fails this one.
 *
 * The ordering is built to force exactly that sequence:
 *   - MID closes first, unlinking from the MIDDLE of the stack (head is INNER);
 *   - INNER's child is gated until MID has closed, and OUTER's child until
 *     INNER's report has LANDED — so when OUTER finally drains, the inner
 *     child's completion is sitting in the mailbox AHEAD of its own, and
 *     placing it requires walking a chain the mid-close has just edited;
 *   - INNER closes last and must find that completion waiting for it.
 *
 * With a head-popping unlink, MID's fini drops both INNER and OUTER off the
 * stack, OUTER's drain finds no scope claiming the inner child, credits itself
 * twice (103 instead of 100) and the inner join never completes. */
static void
test_three_scopes_with_the_middle_one_closing_first(void)
{
    g_open[0] = SCOPE_OUTER;
    g_open[1] = SCOPE_MID;
    g_open[2] = SCOPE_INNER;
    g_open_count = 3;
    g_close_order[0] = SCOPE_MID;
    g_close_order[1] = SCOPE_OUTER;
    g_close_order[2] = SCOPE_INNER;
    g_kid_gate[SCOPE_INNER] = &g_joined[SCOPE_MID];
    g_kid_gate[SCOPE_OUTER] = &g_delivered[SCOPE_INNER];
    run_stack();

    for (int i = 0; i < SCOPE_MAX; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ran[i], "a scope's child never ran");
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_joined[i],
                                      "a scope's join never completed");
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            1, g_credited[i], "a scope credited other than exactly one child");
        TEST_ASSERT_EQUAL_INT_MESSAGE(g_kid_result[i], g_saw[i],
                                      "a scope saw the wrong child's payload");
    }
    /* All three scopes share the one registry id, as every scope of one owner
     * does — the demux, not a second registration, is what tells them apart. */
    TEST_ASSERT_EQUAL_INT(g_owner_id[SCOPE_OUTER], g_owner_id[SCOPE_MID]);
    TEST_ASSERT_EQUAL_INT(g_owner_id[SCOPE_OUTER], g_owner_id[SCOPE_INNER]);
    assert_registry_drained();
}

/* AN ORPHANED COMPLETION MUST NOT SATISFY A LIVE SCOPE'S JOIN.
 *
 * Giving a scope up with cancel + fini does NOT disown its children —
 * velo_nursery_abandon is the call that clears their back-links, and the
 * give-up path here deliberately does not use it — so a cancelled child's
 * terminal report still lands on the owner's mailbox, addressed to an id whose
 * scope no longer exists. The drain used to credit that stray to whichever
 * scope happened to be draining.
 *
 * The ordering is forced, not raced: the inner scope is given up in the first
 * close phase, before any child has run at all, and the outer child is gated
 * until the cancelled inner child has reached its `terminate:`, so the stray is
 * guaranteed into the mailbox first. Both then arrive in ONE drain pass, and
 * what betrays the old behaviour is the COUNT — the outer scope credits two
 * completions while owning one child (its payload sum still comes out right,
 * which is exactly why the count is asserted separately).
 *
 * A worse outcome exists and is what first exposed this: with the stray alone
 * in the mailbox for a pass, the outer join is satisfied by a payload-less
 * completion, closes, finis, and unregisters the owner — and its own child's
 * report then arrives to find no slot. That ordering cannot be forced from here
 * without a gate that deadlocks once the bug is fixed, so this case pins the
 * rule through the ordering it can make deterministic.
 *
 * The fix is that a scope credits only what it TRACKS, and an unclaimed
 * completion is dropped. That is safe because a tracked child is the only thing
 * that can address a completion here — both report paths stamp the sender as
 * the child's registry index, which is exactly what the spawn recorded — and it
 * was measured against the whole suite, not argued: all 100 tests stay green,
 * so nothing was relying on the loose credit. */
static void
test_an_orphaned_completion_does_not_close_a_live_scope(void)
{
    g_close_order[0] = SCOPE_INNER;
    g_close_order[1] = SCOPE_OUTER;
    g_abandon[SCOPE_INNER] = 1;
    g_kid_gate[SCOPE_OUTER] = &g_terminated[SCOPE_INNER];
    run_stack();

    /* The inner child never reaches its body: it is cancelled before its first
     * dispatch, so it enters at `terminate:`. Its terminal report is the stray
     * this case is about. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_terminated[SCOPE_INNER],
                                  "the inner child was never cancelled, so no "
                                  "orphaned completion was produced");

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_credited[SCOPE_OUTER],
        "the outer scope should credit exactly its own child — never the "
        "orphaned completion of a scope that has gone");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        100, g_saw[SCOPE_OUTER],
        "the outer scope closed on a payload that was not its child's");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, g_delivered[SCOPE_OUTER],
        "the outer child's own report never landed — the shape of a scope that "
        "closed early on the stray and unregistered the owner");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_joined[SCOPE_OUTER],
                                  "the outer join never completed");
    assert_registry_drained();
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_two_live_nurseries_in_one_task);
    RUN_TEST(test_late_report_survives_an_inner_scope_closing);
    RUN_TEST(test_outer_scope_closes_first);
    RUN_TEST(test_abandoned_scope_frees_its_handed_over_completions);
    RUN_TEST(test_three_scopes_with_the_middle_one_closing_first);
    RUN_TEST(test_an_orphaned_completion_does_not_close_a_live_scope);
    return UNITY_END();
}
