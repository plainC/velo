/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_gc.c
 * @brief Integration test: the scheduler's GC task (gitea #1017) on a real
 *        scheduler.
 *
 * A writer on a scheduler it owns retires displaced trie nodes into the
 * scheduler's limbo; the scheduler's one @ref velo_ptrie_gc_task_t reclaims
 * it. The cases pin what makes it a real task: it drains the limbo, it PARKS
 * while the limbo is empty (no slice spent), a retire wakes it, a writer past
 * the high-water mark pays for its own reclaim, and a teardown with a full
 * limbo or after terminating a parked GC task leaks nothing (run under ASan).
 * And the G1 follow-ups (gitea #1029): the first retire starts a GC task, a
 * participant that never quiesces does not keep a lone engine from its idle
 * exit, and trie churn stays out of the slice-boundary reclaim. And a
 * writer that never yields clears its own limbo (gitea #1049).
 */

#include <stdint.h>
#include <stdio.h>

#include "velo/collections/ptrie.h"
#include "velo/collections/ptrie_gc.h"
#include "velo/engine.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* uses: velo_task_terminate_local */
#include "velo/timer.h"         /* uses: velo_clock_now_ns */

#include "unity.h"

#define KEYS 500
#define ITERS 5000

/* A QSBR participant id no scheduler of this test takes: online and never
 * quiescent, it holds every grace period open. */
#define STALL_ID 60u

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uintptr_t
val_of(uint64_t key)
{
    return (uintptr_t)(key ^ 0x9e3779b97f4a7c15ull) | 1u;
}

static velo_scheduler_t *
sched_up(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_scheduler_set_quantum(sched, 1); /* one task per slice */
    /* Bind to this thread so it OWNS the scheduler: its inserts retire into
     * the scheduler's limbo and wake the GC task. */
    velo_worker_attach(sched);
    return sched;
}

static void
sched_down(velo_scheduler_t *sched)
{
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched); /* drains the limbo */
}

static void
slices(velo_scheduler_t *sched, int n)
{
    for (int i = 0; i < n; i++) {
        velo_scheduler_as_coroutine_run(&sched->header);
    }
}

/* Queues @p gc and runs one slice, so it holds the GC role before any write
 * could start one of its own. */
static void
gc_up(velo_scheduler_t *sched, velo_ptrie_gc_task_t *gc)
{
    velo_ptrie_gc_task_init(gc);
    gc->header.task_id = VELO_TASK_MAKE_ID(0, (uint32_t)sched->header.task_id);
    velo_scheduler_queue_task(sched, &gc->header);
    slices(sched, 1);
}

static size_t
limbo_of(velo_scheduler_t *sched)
{
    return velo_qsbr_pending(sched->gc_domain);
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

void
test_gc_task_reclaims_under_scheduler(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);

    uint64_t keys[KEYS];
    for (unsigned i = 0; i < KEYS; i++) {
        keys[i] = splitmix64(i + 1);
        velo_ptrie_insert(trie, keys[i], val_of(keys[i]));
    }

    /* The writer (this thread, the scheduler's owner) overwrites keys; each
     * slice runs the GC task or reports the scheduler quiescent. */
    size_t max_pending = 0;
    for (int i = 0; i < ITERS; i++) {
        uint64_t k = keys[i % KEYS];
        velo_ptrie_insert(trie, k, val_of(k) + (uintptr_t)(i & 1));
        slices(sched, 1);
        size_t pending = limbo_of(sched);
        if (pending > max_pending)
            max_pending = pending;
    }
    slices(sched, 8);

    size_t own = velo_ptrie_pending(trie);
    size_t left = limbo_of(sched);
    unsigned found = 0;
    for (unsigned i = 0; i < KEYS; i++)
        found += velo_ptrie_find(trie, keys[i], 0) != 0;
    velo_ptrie_destroy(trie);
    sched_down(sched);

    /* Nodes went to the scheduler's limbo, not the trie's own domain. */
    TEST_ASSERT_EQUAL_UINT(0, own);
    TEST_ASSERT_EQUAL_UINT(0, left);
    TEST_ASSERT_TRUE(max_pending < (size_t)ITERS);
    TEST_ASSERT_EQUAL_UINT(KEYS, found);
}

/* An idle scheduler's GC task is parked: it spends no slice. Then a retire on
 * its scheduler wakes it and it drains the limbo. */
void
test_idle_gc_parks_and_a_retire_wakes_it(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);

    /* Collect, tear down, then assert: an assert before the teardown would
     * leave a live scheduler registered for the next case. */
    slices(sched, 4);
    uint64_t passes = gc.passes;
    uint32_t parked = gc.header.sched_state;
    slices(sched, 200);
    uint64_t idle_passes = gc.passes - passes;
    uint32_t still = gc.header.sched_state;

    for (unsigned i = 0; i < 64; i++) {
        velo_ptrie_insert(trie, splitmix64(i + 1), 1);
        velo_ptrie_insert(trie, splitmix64(i + 1), 3); /* displaces a path */
    }
    size_t retired = limbo_of(sched);
    uint32_t woken = gc.header.sched_state;
    slices(sched, 16);
    uint64_t woke_passes = gc.passes - passes - idle_passes;
    size_t left = limbo_of(sched);
    uint32_t reparked = gc.header.sched_state;

    velo_ptrie_destroy(trie);
    sched_down(sched);

    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_STATUS_BLOCKED, parked);
    TEST_ASSERT_EQUAL_UINT64(0, idle_passes);
    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_STATUS_BLOCKED, still);
    TEST_ASSERT_TRUE(retired > 0);
    TEST_ASSERT_NOT_EQUAL_UINT32(VELO_TASK_STATUS_BLOCKED, woken);
    TEST_ASSERT_TRUE(woke_passes > 0);
    TEST_ASSERT_EQUAL_UINT(0, left);
    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_STATUS_BLOCKED, reparked);
}

/* A writer task retiring far more per slice than the GC task and the
 * slice-boundary reclaim free together: past the high-water mark each commit
 * pays for a bounded batch itself, so the limbo stays near the mark. */
#define LOAD_KEYS 20000u
#define LOAD_PER_RUN 8000u
#define LOAD_RUNS 100u

typedef struct {
    velo_task_header_t header;
    velo_ptrie_t *trie;
    unsigned runs;
    uint64_t next;
} writer_task_t;

static velo_task_status_t
writer_run(velo_task_header_t *self)
{
    writer_task_t *w = VELO_CONTAINER_OF(self, writer_task_t, header);
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING ||
        w->runs == LOAD_RUNS) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    for (unsigned i = 0; i < LOAD_PER_RUN; i++) {
        uint64_t k = splitmix64(w->next++ % LOAD_KEYS + 1);
        velo_ptrie_insert(w->trie, k, (uintptr_t)w->next | 1u);
    }
    w->runs++;
    VELO_TASK_YIELD(self);
}

void
test_write_load_holds_limbo_near_the_mark(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);
    for (unsigned i = 0; i < LOAD_KEYS; i++)
        velo_ptrie_insert(trie, splitmix64(i + 1), 1);

    writer_task_t w = {.trie = trie, .runs = 0, .next = 0};
    velo_task_header_init(&w.header, 0x57, writer_run);
    w.header.task_id = VELO_TASK_MAKE_ID(1, (uint32_t)sched->header.task_id);
    velo_scheduler_queue_task(sched, &w.header);

    size_t peak = 0;
    for (unsigned i = 0; i < 4 * LOAD_RUNS && w.runs < LOAD_RUNS; i++) {
        slices(sched, 1);
        size_t p = limbo_of(sched);
        if (p > peak)
            peak = p;
    }
    unsigned runs = w.runs;
    slices(sched, 64);
    velo_ptrie_destroy(trie);
    sched_down(sched);

    /* The mark, plus at most one run's retires (a path is at most 14 nodes)
     * before the next commit's reclaim can catch up. */
    size_t bound = (size_t)VELO_QSBR_PENDING_HIGH + (size_t)LOAD_PER_RUN * 14;
    printf("write load: limbo peak %zu (bound %zu)\n", peak, bound);
    TEST_ASSERT_EQUAL_UINT(LOAD_RUNS, runs);
    TEST_ASSERT_LESS_THAN_UINT64(bound, peak);
}

/* Teardown while the limbo is full and nothing can clear (a participant
 * holds every grace period open): the GC task sits on its timer fallback and
 * velo_scheduler_destroy orphans the limbo, which the participant could
 * still be reading; once it is offline the orphans are freed. ASan/LSan
 * clean. */
void
test_teardown_with_full_limbo(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_qsbr_online(STALL_ID);
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);
    for (unsigned r = 0; r < 4; r++) {
        for (unsigned i = 0; i < 4000; i++)
            velo_ptrie_insert(trie, splitmix64(i + 1), r + 1);
        slices(sched, 2);
    }
    size_t full = limbo_of(sched);
    uint64_t passes = gc.passes;
    uint32_t state = gc.header.sched_state;

    velo_ptrie_destroy(trie); /* its displaced nodes stay in the limbo */
    sched_down(sched);
    size_t orphaned = velo_qsbr_orphans_pending();
    velo_qsbr_offline(STALL_ID);
    size_t freed = velo_qsbr_orphans_reclaim(VELO_SCHEDULER_ID_NONE);

    TEST_ASSERT_TRUE(full > 4000);
    TEST_ASSERT_GREATER_THAN_size_t(0, orphaned);
    TEST_ASSERT_LESS_OR_EQUAL_size_t(full, orphaned);
    TEST_ASSERT_EQUAL_size_t(orphaned, freed);
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_orphans_pending());
    TEST_ASSERT_TRUE(passes > 0);
    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_STATUS_BLOCKED, state);
}

/* Terminating the GC task while it is parked on an empty limbo, then tearing
 * down: the wake future is released (ASan/LSan clean) and the role is free. */
void
test_terminate_parked_gc_then_teardown(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);
    slices(sched, 4);
    uint32_t parked = gc.header.sched_state;
    int armed = sched->gc_wake != NULL;

    velo_task_terminate_local(&gc.header);
    slices(sched, 4);
    int wake_clear = sched->gc_wake == NULL;
    int role_clear = sched->gc_task == NULL;
    sched_down(sched);

    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_STATUS_BLOCKED, parked);
    TEST_ASSERT_TRUE(armed);
    TEST_ASSERT_TRUE(wake_clear);
    TEST_ASSERT_TRUE(role_clear);
}

/* Teardown with the GC task still parked on its wake: the scheduler releases
 * the wake future it owns (ASan/LSan clean). */
void
test_teardown_with_parked_gc(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);
    slices(sched, 4);
    int armed = sched->gc_wake != NULL;
    sched_down(sched);
    TEST_ASSERT_TRUE(armed);
}

/* One GC task per scheduler: a second one ends at once. */
void
test_second_gc_task_ends(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_gc_task_t gc;
    velo_ptrie_gc_task_t extra;
    gc_up(sched, &gc);
    slices(sched, 2);
    velo_ptrie_gc_task_init(&extra);
    extra.header.task_id =
        VELO_TASK_MAKE_ID(2, (uint32_t)sched->header.task_id);
    velo_scheduler_queue_task(sched, &extra.header);
    slices(sched, 4);
    int holds = sched->gc_task == &gc.header;
    sched_down(sched);
    TEST_ASSERT_TRUE(holds);
    TEST_ASSERT_EQUAL_UINT64(0, extra.passes);
}

/* ========================================================================== */
/* G1 follow-ups (gitea #1029)                                                */
/* ========================================================================== */

/* A write with no GC task on its scheduler starts one: it holds the role
 * before its first slice, then drains the limbo and parks. Torn down while
 * parked, it is freed with the scheduler (ASan/LSan clean). */
void
test_first_retire_starts_a_gc_task(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    int none_before = sched->gc_task == NULL;
    for (unsigned i = 0; i < 64; i++) {
        velo_ptrie_insert(trie, splitmix64(i + 1), 1);
        velo_ptrie_insert(trie, splitmix64(i + 1), 3);
    }
    velo_task_header_t *started = sched->gc_task;
    size_t retired = limbo_of(sched);
    slices(sched, 8);
    int same = sched->gc_task == started;
    size_t left = limbo_of(sched);
    int parked = sched->gc_wake != NULL;
    /* Parked by design, so the deadlock census does not count it. */
    uint32_t on_mailbox = 0;
    uint32_t on_future = 0;
    velo_scheduler_parked_counts(sched, &on_mailbox, &on_future);

    velo_ptrie_destroy(trie);
    sched_down(sched);

    TEST_ASSERT_TRUE(none_before);
    TEST_ASSERT_NOT_NULL(started);
    TEST_ASSERT_TRUE(retired > 0);
    TEST_ASSERT_TRUE(same);
    TEST_ASSERT_EQUAL_UINT(0, left);
    TEST_ASSERT_TRUE(parked);
    TEST_ASSERT_EQUAL_UINT32(0, on_future);
}

/* A started GC task terminated before its first slice gives the role back,
 * and the next write starts another (ASan/LSan clean). */
void
test_started_gc_terminated_before_its_slice(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_insert(trie, 1, 1);
    velo_ptrie_insert(trie, 1, 2);
    velo_task_header_t *first = sched->gc_task;
    if (first != NULL) {
        velo_task_terminate_local(first);
    }
    slices(sched, 2);
    int role_clear = sched->gc_task == NULL;
    velo_ptrie_insert(trie, 1, 3);
    int restarted = sched->gc_task != NULL;
    slices(sched, 4);
    size_t left = limbo_of(sched);

    velo_ptrie_destroy(trie);
    sched_down(sched);

    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_TRUE(role_clear);
    TEST_ASSERT_TRUE(restarted);
    TEST_ASSERT_EQUAL_UINT(0, left);
}

/* One run of trie writes, then done. */
typedef struct {
    velo_task_header_t header;
    velo_ptrie_t *trie;
} burst_task_t;

static velo_task_status_t
burst_run(velo_task_header_t *self)
{
    burst_task_t *b = VELO_CONTAINER_OF(self, burst_task_t, header);
    if (self->sched_state != VELO_TASK_STATUS_TERMINATING) {
        for (unsigned i = 0; i < 256; i++) {
            velo_ptrie_insert(b->trie, splitmix64(i + 1), 1);
            velo_ptrie_insert(b->trie, splitmix64(i + 1), 3);
        }
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* A lone engine whose limbo can never clear (a participant that never
 * quiesces) still reaches its idle exit: the GC task backs off and then parks
 * instead of keeping a timer armed. Driven tick by tick under a wall-clock
 * bound, so the old every-millisecond retry fails here instead of hanging. */
#define IDLE_EXIT_BOUND_NS (10ull * 1000000000ull)

/* A long-lived reader that keeps reporting quiescence, and schedulers that
 * come and go writing tries (shell sessions, debugger runs): each teardown
 * orphans only what the reader may still hold, and frees every earlier
 * teardown's orphans, so the orphan list never grows past one teardown's. */
void
test_orphans_stay_bounded_across_scheduler_churn(void)
{
    velo_qsbr_online(STALL_ID);
    for (unsigned cycle = 0; cycle < 50; cycle++) {
        velo_scheduler_t *sched = sched_up();
        velo_ptrie_t *trie = velo_ptrie_create();
        for (unsigned i = 0; i < 500; i++)
            velo_ptrie_insert(trie, splitmix64(i + 1), cycle + 1);
        velo_ptrie_destroy(trie);
        size_t full = limbo_of(sched);
        sched_down(sched);
        size_t orphaned = velo_qsbr_orphans_pending();
        TEST_ASSERT_GREATER_THAN_size_t(0, orphaned);
        TEST_ASSERT_LESS_OR_EQUAL_size_t(full, orphaned);
        velo_qsbr_quiescent(STALL_ID);
    }
    velo_qsbr_offline(STALL_ID);
    TEST_ASSERT_GREATER_THAN_size_t(
        0, velo_qsbr_orphans_reclaim(VELO_SCHEDULER_ID_NONE));
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_orphans_pending());
}

void
test_lone_engine_exits_with_a_stalled_participant(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);
    velo_qsbr_online(STALL_ID);
    velo_ptrie_t *trie = velo_ptrie_create();
    burst_task_t b = {.trie = trie};
    velo_task_header_init(&b.header, 0x42, burst_run);
    velo_scheduler_queue_task(sched, &b.header);

    uint64_t start = velo_clock_now_ns();
    velo_engine_status_t st = VELO_ENGINE_RUNNING;
    while (st == VELO_ENGINE_RUNNING &&
           velo_clock_now_ns() - start < IDLE_EXIT_BOUND_NS) {
        st = velo_engine_tick(engine);
    }
    uint64_t took_ms = (velo_clock_now_ns() - start) / 1000000u;
    size_t left = limbo_of(sched);
    int parked = sched->gc_task != NULL && sched->gc_wake != NULL;

    velo_engine_destroy(engine);
    velo_ptrie_destroy(trie);
    sched_down(sched);
    velo_qsbr_offline(STALL_ID);
    (void)velo_qsbr_orphans_reclaim(VELO_SCHEDULER_ID_NONE);
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_orphans_pending());

    printf("stalled lone engine: idle exit after %llu ms\n",
           (unsigned long long)took_ms);
    TEST_ASSERT_EQUAL_INT(VELO_ENGINE_IDLE, st);
    TEST_ASSERT_TRUE(left > 0); /* nothing could clear */
    TEST_ASSERT_TRUE(parked);
}

/* Trie churn stays out of the slice-boundary reclaim: displaced nodes go to
 * the GC domain, so the task-header limbo's depth valve does not fire and
 * the cadence counter runs undisturbed. */
#define CHURN_SLICES 32u

void
test_trie_churn_leaves_the_slice_reclaim_alone(void)
{
    velo_scheduler_t *sched = sched_up();
    TEST_ASSERT_NOT_NULL(velo_scheduler_qsbr_domain()); /* the header limbo */
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_gc_task_t gc;
    gc_up(sched, &gc);
    for (unsigned i = 0; i < LOAD_KEYS; i++)
        velo_ptrie_insert(trie, splitmix64(i + 1), 1);

    writer_task_t w = {.trie = trie, .runs = 0, .next = 0};
    velo_task_header_init(&w.header, 0x57, writer_run);
    w.header.task_id = VELO_TASK_MAKE_ID(1, (uint32_t)sched->header.task_id);
    velo_scheduler_queue_task(sched, &w.header);

    sched->task_gc_slices = 0;
    slices(sched, (int)CHURN_SLICES);
    uint32_t counted = sched->task_gc_slices;
    size_t headers = velo_qsbr_pending(sched->task_gc);
    unsigned runs = w.runs;
    velo_task_terminate_local(&w.header);
    slices(sched, 64);
    velo_ptrie_destroy(trie);
    sched_down(sched);

    TEST_ASSERT_TRUE(runs > 0);
    TEST_ASSERT_EQUAL_UINT32(CHURN_SLICES, counted);
    TEST_ASSERT_EQUAL_UINT(0, headers);
}

static velo_task_status_t
idle_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* A started GC task is queued READY, so a peer cannot steal it before its
 * first slice (velo_scheduler_steal takes only an INIT tail): a stolen one
 * would leave this scheduler's role naming a task that reclaims another's
 * limbo, and this limbo with no GC at all. */
void
test_started_gc_is_not_stealable(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_task_header_t other;
    velo_task_header_init(&other, 0x49, idle_run);
    velo_scheduler_queue_task(sched, &other); /* the GC is not the only task */
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_insert(trie, 1, 1);
    velo_ptrie_insert(trie, 1, 2);
    velo_task_header_t *started = sched->gc_task;
    velo_task_header_t *stolen = velo_scheduler_steal(sched);
    if (stolen != NULL) {
        velo_scheduler_queue_task(sched, stolen); /* give it back */
        velo_task_release(stolen);
    }
    slices(sched, 8);
    size_t left = limbo_of(sched);

    velo_ptrie_destroy(trie);
    sched_down(sched);

    TEST_ASSERT_NOT_NULL(started);
    TEST_ASSERT_TRUE(stolen != started);
    TEST_ASSERT_EQUAL_UINT(0, left);
}

/* A writer that never yields (gitea #1049): one slice of NY_KEYS inserts,
 * so no slice boundary and no GC slice reports its scheduler quiescent. The
 * writer reports it itself every batch of retires, after a commit, so its
 * own limbo clears inside the loop: the peak stays near one batch instead
 * of every node the loop displaced (about three per insert). */
#define NY_KEYS 100000u
#define NY_ATTEMPTS 25000u
#define NY_PER_ATTEMPT 4u
#define NY_BOUND (3u * VELO_QSBR_RECLAIM_BATCH)

typedef struct {
    velo_task_header_t header;
    velo_ptrie_t *trie;
    velo_scheduler_t *sched;
    size_t peak;
    unsigned runs;
} ny_writer_t;

static velo_task_status_t
ny_writer_run(velo_task_header_t *self)
{
    ny_writer_t *w = VELO_CONTAINER_OF(self, ny_writer_t, header);
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    for (unsigned i = 0; i < NY_KEYS; i++) {
        uint64_t k = splitmix64(i + 1);
        velo_ptrie_insert(w->trie, k, val_of(k));
        size_t p = limbo_of(w->sched);
        if (p > w->peak)
            w->peak = p;
    }
    w->runs++;
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_non_yielding_writer_clears_its_own_limbo(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    ny_writer_t w = {.trie = trie, .sched = sched, .peak = 0, .runs = 0};
    velo_task_header_init(&w.header, 0x4e, ny_writer_run);
    w.header.task_id = VELO_TASK_MAKE_ID(1, (uint32_t)sched->header.task_id);
    velo_scheduler_queue_task(sched, &w.header);
    slices(sched, 1);
    unsigned runs = w.runs;
    size_t count = velo_ptrie_count(trie);
    slices(sched, 8);
    velo_ptrie_destroy(trie);
    sched_down(sched);

    printf("non-yielding writer: limbo peak %zu (bound %u)\n", w.peak,
           NY_BOUND);
    TEST_ASSERT_EQUAL_UINT(1, runs);
    TEST_ASSERT_EQUAL_UINT(NY_KEYS, count);
    TEST_ASSERT_LESS_THAN_UINT64(NY_BOUND, w.peak);
}

/* The same through attempts: a commit leaves the attempt holding nothing,
 * so it reclaims there too. Driven from the owning thread with no slice. */
void
test_non_yielding_attempts_clear_their_own_limbo(void)
{
    velo_scheduler_t *sched = sched_up();
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    size_t peak = 0;
    int bad = 0;
    for (unsigned i = 0; i < NY_ATTEMPTS; i++) {
        bad |= velo_ptrie_attempt_begin(a) != 0;
        for (unsigned j = 0; j < NY_PER_ATTEMPT; j++) {
            uint64_t k = splitmix64((uint64_t)i * NY_PER_ATTEMPT + j + 1);
            bad |= velo_ptrie_attempt_insert(a, k, val_of(k)) < 0;
        }
        bad |= velo_ptrie_attempt_commit(a) != VELO_PTRIE_COMMITTED;
        size_t p = limbo_of(sched);
        if (p > peak)
            peak = p;
    }
    size_t count = velo_ptrie_count(trie);
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
    sched_down(sched);

    printf("non-yielding attempts: limbo peak %zu (bound %u)\n", peak,
           NY_BOUND);
    TEST_ASSERT_FALSE(bad);
    TEST_ASSERT_EQUAL_UINT(NY_ATTEMPTS * NY_PER_ATTEMPT, count);
    TEST_ASSERT_LESS_THAN_UINT64(NY_BOUND, peak);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_gc_task_reclaims_under_scheduler);
    RUN_TEST(test_idle_gc_parks_and_a_retire_wakes_it);
    RUN_TEST(test_write_load_holds_limbo_near_the_mark);
    RUN_TEST(test_teardown_with_full_limbo);
    RUN_TEST(test_terminate_parked_gc_then_teardown);
    RUN_TEST(test_teardown_with_parked_gc);
    RUN_TEST(test_second_gc_task_ends);
    RUN_TEST(test_first_retire_starts_a_gc_task);
    RUN_TEST(test_started_gc_terminated_before_its_slice);
    RUN_TEST(test_started_gc_is_not_stealable);
    RUN_TEST(test_lone_engine_exits_with_a_stalled_participant);
    RUN_TEST(test_orphans_stay_bounded_across_scheduler_churn);
    RUN_TEST(test_trie_churn_leaves_the_slice_reclaim_alone);
    RUN_TEST(test_non_yielding_writer_clears_its_own_limbo);
    RUN_TEST(test_non_yielding_attempts_clear_their_own_limbo);

    return UNITY_END();
}
