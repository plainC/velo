/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_debug_tasks.c
 * @brief The debugger core's task-enumeration cursor (D0 slice 1).
 *
 * velo/debug.h is a CONSUMER-SIDE WRAPPER over the scheduler report protocol,
 * so these cases pin two different kinds of thing and it is worth saying which
 * is which:
 *
 *  - THE ARMS OF THE PROTOCOL still reach a caller through the cursor. The
 *    protocol's own arms are pinned by test_pipeline.c; what is pinned HERE is
 *    that the wrapper does not swallow, invert or misreport any of them —
 *    own-scheduler inline (whose loss is a DEADLOCK, not a wrong answer), the
 *    busy refusal, the timeout withdraw, and the fast-fail for an id nobody
 *    occupies. The setup is test_pipeline's, including both vacuity traps it
 *    records: ATTACH (an unregistered scheduler fast-fails at
 *    velo_scheduler_by_id and never reaches the path under test) and CLAIM A
 *    DRIVER (a scheduler whose `driven` is false fast-fails too).
 *
 *  - THE CURSOR'S OWN CONTRACT, which is new here: the accessors are TOTAL (an
 *    out-of-range index is 0, never an out-of-bounds read), the priority column
 *    is DECODED, the id column is the REGISTRY INDEX rather than the composite
 *    id, and — the sharp one — an UNANSWERED REQUEST EMPTIES THE LATCH. That
 *    last one is the only failure this shape could have that a consumer cannot
 *    detect from the outside: a wedged scheduler's previous answer served as
 *    its current one is a wrong answer that looks exactly like a right one.
 *
 * EVERY ANSWERING CASE ASKS FROM INSIDE A run_fn, and that is not decoration.
 * There is no engine in this file, so the ONLY way a request can be answered is
 * the inline own-scheduler arm — and a thread is the scheduler's DRIVER only
 * while a slice is on its stack. Asking after `velo_scheduler_as_coroutine_run`
 * returns takes the transport path and times out, which is exactly the mistake
 * this comment exists to stop the next author repeating.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/debug.h"
#include "velo/macros.h"
#include "velo/memory_budget.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"
#include "velo/timer.h" /* velo_clock_now_ns: the busy-wait below */
#include "velo/types.h"

#include "unity.h"

/* NO velo_init() HERE. These cases create bare schedulers on this thread and
 * drive them by hand; velo_init boots the process-wide runtime and registers a
 * scheduler of its own, which collides with the first velo_scheduler_create
 * below (its assert names exactly that: "scheduler id handed out while still
 * registered"). Ids are reset per case instead, the way the multi-core
 * integration tests do, so each case lands at id 0 whatever the previous one
 * left behind. */
/* CLEAR ANY SLOT A FAILED CASE LEFT BEHIND. A Unity TEST_ASSERT aborts the
 * case body, so a failing case never reaches its own teardown and leaves its
 * scheduler registered — and the NEXT velo_scheduler_create then trips the
 * "scheduler id handed out while still registered" assert and takes the whole
 * binary down. That turns one visible failure into one visible failure plus a
 * silent loss of every case after it, which is exactly what a suite must not
 * do. In a passing run every slot is already NULL and this does nothing; on a
 * failing one it leaks the abandoned scheduler, which is the right trade
 * against hiding the rest of the file. */
static void
clear_stale_scheduler_slots(void)
{
    for (uint32_t i = 0; i < 8 && i < VELO_CONFIG_MAX_SCHEDULERS; i++) {
        g_velo_schedulers[i] = NULL;
    }
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
    velo_scheduler_reset_ids();
}

void
setUp(void)
{
    clear_stale_scheduler_slots();
}

void
tearDown(void)
{
    tl_velo_this_thread_scheduler_id = VELO_SCHEDULER_ID_NONE;
}

/* A LIGHT-tier header the collector can find on a ready band. Light on
 * purpose: a ready-band walk sees mostly these, and the cursor must not care
 * which tier a row came from. */
static velo_task_header_t *
mock_task_alloc(velo_task_status_t (*run)(velo_task_header_t *))
{
    velo_task_header_t *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    velo_task_header_init(t, 0, run);
    return t;
}

/* Stays on a ready band forever, so the collector sees it there. */
static velo_task_status_t
yielding_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_YIELD;
}

/* ---- the in-dispatch probe -------------------------------------------------
 *
 * The body a test wants executed while this thread is the scheduler's driver.
 * A function pointer rather than a fixed request, because two of the cases
 * below need a SEQUENCE (latch an answer, then fail a request) and both halves
 * have to happen inside the same dispatch to reach the inline arm at all. */
static void (*g_probe_body)(void);
static bool g_probe_ran;

static velo_task_status_t
probe_run(velo_task_header_t *self)
{
    (void)self;
    if (!g_probe_ran) {
        g_probe_ran = true;
        if (g_probe_body != NULL) {
            g_probe_body();
        }
    }
    return VELO_TASK_STATUS_YIELD;
}

/* Queue a probe task, then drive slices until it has run its body once.
 *
 * The probe is OFF the ready band while it runs (it was popped to be
 * dispatched), so it never appears in the answer it collects — which is what
 * makes the row counts below exact rather than "one more than the subjects".
 * The bound is generous and finite: a probe that never runs must fail the test,
 * not hang it. Returns the probe header, which the caller frees. */
static velo_task_header_t *
run_probe(velo_scheduler_t *sched, uint32_t wid, void (*body)(void))
{
    g_probe_body = body;
    g_probe_ran = false;

    velo_task_header_t *probe = mock_task_alloc(probe_run);
    TEST_ASSERT_NOT_NULL(probe);
    probe->task_id = VELO_TASK_MAKE_ID(999, wid);
    /* THE PROBE RUNS IN THE TOP BAND, or a subject planted in a higher one
     * starves it forever: dispatch is STRICT priority, so a yielding CRITICAL
     * task is re-queued ahead of a NORMAL probe on every slice and the probe
     * never gets one. (Measured: the priority case below hung its slice budget
     * out and failed with "the probe never got a slice".) Within a band the
     * queue is FIFO, so the subject still runs first and is back on its band
     * before the probe looks. */
    velo_task_set_priority(probe, VELO_PRIORITY_CRITICAL);
    velo_scheduler_queue_task(sched, probe);

    for (int slice = 0; slice < 256 && !g_probe_ran; slice++) {
        velo_scheduler_as_coroutine_run(&sched->header);
    }
    TEST_ASSERT_TRUE_MESSAGE(g_probe_ran,
                             "the probe never got a slice — the request under "
                             "test was never issued");
    return probe;
}

/* Release the scheduler AND the registry/thread-local state it published, the
 * way test_pipeline's report cases do: these tests create schedulers outside an
 * engine, so nothing else clears the slot. */
static void
drop_scheduler(velo_scheduler_t *sched, uint32_t wid)
{
    velo_scheduler_destroy(sched);
    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
    tl_velo_this_thread_scheduler_id = 0;
}

/* Drain every ready band so destroy does not walk headers this file owns. */
static void
drain_ready(velo_scheduler_t *sched)
{
    while (velo_scheduler_pop_next(sched) != NULL) {
    }
}

/* ---- the cursor's own contract --------------------------------------------
 */

/* AN UNINITIALISED CURSOR ANSWERS, it does not crash. The language binding
 * hands these accessors an index straight out of a velo `int`, so "total" is
 * not politeness — it is what makes an unvalidated index safe. */
void
test_cursor_accessors_are_total(void)
{
    velo_task_report_t records[4];
    velo_debug_tasks_t cursor;
    velo_debug_tasks_init(&cursor, records, 4);

    TEST_ASSERT_EQUAL_UINT(0, (unsigned)velo_debug_tasks_count(&cursor));
    TEST_ASSERT_EQUAL_UINT(0, (unsigned)velo_debug_tasks_truncated(&cursor));

    /* Nothing latched, so EVERY index is out of range — including one that is
     * inside the ARRAY, which is the distinction that matters: the bound is
     * the latched count, not the capacity. */
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_id(&cursor, 0));
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_id(&cursor, 3));
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_id(&cursor, SIZE_MAX));
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_cpu_ns(&cursor, SIZE_MAX));
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_mem_bytes(&cursor, SIZE_MAX));
    TEST_ASSERT_EQUAL_UINT(0, velo_debug_tasks_type(&cursor, SIZE_MAX));
    TEST_ASSERT_EQUAL_UINT(0, velo_debug_tasks_overruns(&cursor, SIZE_MAX));
    TEST_ASSERT_EQUAL_INT((int)VELO_TASK_REPORT_READY,
                          (int)velo_debug_tasks_state(&cursor, SIZE_MAX));
    TEST_ASSERT_EQUAL_INT((int)VELO_PRIORITY_NORMAL,
                          (int)velo_debug_tasks_priority(&cursor, SIZE_MAX));

    /* A NULL cursor is an ordinary answer too — the binding's first call on a
     * thread could otherwise be a null deref. */
    TEST_ASSERT_EQUAL_UINT(0, (unsigned)velo_debug_tasks_count(NULL));
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_id(NULL, 0));
    velo_debug_tasks_init(NULL, records, 4); /* no-op, not a crash */
}

/* ---- the columns, collected through the inline arm -------------------------
 */

static velo_debug_tasks_t g_cursor;
static velo_task_report_t g_records[VELO_DEBUG_REPORT_CAP];
static uint32_t g_sid;
static bool g_answered;
static bool g_answered_again;

static void
probe_request_once(void)
{
    g_answered = velo_debug_tasks_request(&g_cursor, g_sid, 20);
}

/* THE INLINE OWN-SCHEDULER PATH survives the wrapper, and every column arrives
 * as the record wrote it. The short deadline is the teeth: nothing else can
 * service this request, so a false return or a 20 ms stall both mean the
 * inline arm was not taken. */
void
test_columns_arrive_through_the_inline_path(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(task);
    /* A NON-ZERO SCHEDULER FIELD in the composite id, on purpose: the index and
     * the raw id agree for scheduler 0, so an id column that forgot to mask
     * would pass against a task minted on it. */
    task->task_id = VELO_TASK_MAKE_ID(52, 3);
    task->type = 'J';
    /* A PLANTED FLOOR, not an exact value: the subject really is dispatched
     * while the probe waits for its own slice, so the scheduler charges it
     * real time on top of this. 3 ms of planted base with a one-second ceiling
     * pins both the SCALE (nanoseconds, unrescaled) and that the planted value
     * reached the column. */
    task->cpu_ns = 3000000;
    task->overruns = 2;
    /* Bytes charged to its Domain budget while it runs reach the row. */
    velo_memory_budget_t *budget = velo_memory_budget_create(1 << 30, NULL);
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(task, budget));
    velo_task_header_t *was = velo_task_running_swap(task);
    TEST_ASSERT_TRUE(velo_memory_budget_charge(budget, 3 << 20));
    (void)velo_task_running_swap(was);
    velo_scheduler_queue_task(sched, task);

    velo_debug_tasks_init(&g_cursor, g_records, VELO_DEBUG_REPORT_CAP);
    g_sid = wid;
    velo_task_header_t *probe = run_probe(sched, wid, probe_request_once);

    TEST_ASSERT_TRUE_MESSAGE(g_answered,
                             "asking about the scheduler this task runs on "
                             "must be answered INLINE — waiting for a slice "
                             "boundary that cannot arrive is a deadlock");
    TEST_ASSERT_EQUAL_UINT(1, (unsigned)velo_debug_tasks_count(&g_cursor));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(
        52, velo_debug_tasks_id(&g_cursor, 0),
        "tasks_id must report VELO_TASK_INDEX, not the composite task_id");
    TEST_ASSERT_EQUAL_UINT('J', velo_debug_tasks_type(&g_cursor, 0));
    uint64_t cpu_ns = velo_debug_tasks_cpu_ns(&g_cursor, 0);
    TEST_ASSERT_TRUE_MESSAGE(cpu_ns >= 3000000 && cpu_ns < 3000000 + 1000000000,
                             "cpu_ns must arrive in NANOSECONDS, carrying the "
                             "planted base and no rescaling");
    TEST_ASSERT_EQUAL_UINT(2, velo_debug_tasks_overruns(&g_cursor, 0));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(
        (uint64_t)3 << 20, velo_debug_tasks_mem_bytes(&g_cursor, 0),
        "mem_bytes must carry what the task charged to its budget");
    TEST_ASSERT_EQUAL_INT((int)VELO_TASK_REPORT_READY,
                          (int)velo_debug_tasks_state(&g_cursor, 0));
    /* DECODED, not the encoded word: `velo.TaskPriority`'s members ARE these
     * numbers, and a consumer cannot apply a C bit rule of its own. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        (int)VELO_PRIORITY_NORMAL, (int)velo_debug_tasks_priority(&g_cursor, 0),
        "tasks_priority must report the DECODED band");
    /* One past the single latched row is out of range again. */
    TEST_ASSERT_EQUAL_UINT64(0, velo_debug_tasks_id(&g_cursor, 1));

    drain_ready(sched);
    velo_task_stdio_release(task);
    velo_memory_budget_release(budget);
    free(task);
    free(probe);
    drop_scheduler(sched, wid);
}

/* THE PRIORITY COLUMN DECODES EVERY BAND, not just the default. NORMAL is 0 and
 * encodes to 0, so a decode that did nothing at all would pass the case above;
 * a band at each end of the signed range is what has teeth. */
void
test_priority_column_is_decoded(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *low = mock_task_alloc(yielding_run);
    velo_task_header_t *high = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(low);
    TEST_ASSERT_NOT_NULL(high);
    low->task_id = VELO_TASK_MAKE_ID(7, 3);
    high->task_id = VELO_TASK_MAKE_ID(8, 3);
    /* BACKGROUND rather than DEFERRED for the low end: DEFERRED is the
     * conditions-gated band and this test is about the decode, not the gate. */
    velo_task_set_priority(low, VELO_PRIORITY_BACKGROUND);
    velo_task_set_priority(high, VELO_PRIORITY_CRITICAL);
    velo_scheduler_queue_task(sched, low);
    velo_scheduler_queue_task(sched, high);

    velo_debug_tasks_init(&g_cursor, g_records, VELO_DEBUG_REPORT_CAP);
    g_sid = wid;
    velo_task_header_t *probe = run_probe(sched, wid, probe_request_once);
    TEST_ASSERT_TRUE(g_answered);

    /* Matched by id rather than by walk order, which is the scheduler's
     * business and not this test's. */
    bool saw_low = false;
    bool saw_high = false;
    size_t n = velo_debug_tasks_count(&g_cursor);
    for (size_t i = 0; i < n; i++) {
        uint64_t id = velo_debug_tasks_id(&g_cursor, i);
        int band = (int)velo_debug_tasks_priority(&g_cursor, i);
        if (id == 7) {
            saw_low = true;
            TEST_ASSERT_EQUAL_INT((int)VELO_PRIORITY_BACKGROUND, band);
        } else if (id == 8) {
            saw_high = true;
            TEST_ASSERT_EQUAL_INT((int)VELO_PRIORITY_CRITICAL, band);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw_low && saw_high,
                             "both banded tasks must be enumerated");

    drain_ready(sched);
    free(low);
    free(high);
    free(probe);
    drop_scheduler(sched, wid);
}

/* TRUNCATION IS COUNTED, not silently dropped: a cursor smaller than the task
 * set reports how many did not fit, which is what makes "... and N more" an
 * answer rather than a guess. */
enum { PLANTED = 5, ROOM = 2 };
static velo_task_report_t g_small_records[ROOM];

static void
probe_request_small(void)
{
    velo_debug_tasks_init(&g_cursor, g_small_records, ROOM);
    g_answered = velo_debug_tasks_request(&g_cursor, g_sid, 20);
}

void
test_truncation_is_counted(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *tasks[PLANTED];
    for (int i = 0; i < PLANTED; i++) {
        tasks[i] = mock_task_alloc(yielding_run);
        TEST_ASSERT_NOT_NULL(tasks[i]);
        tasks[i]->task_id = VELO_TASK_MAKE_ID((uint64_t)(100 + i), 3);
        velo_scheduler_queue_task(sched, tasks[i]);
    }

    g_sid = wid;
    velo_task_header_t *probe = run_probe(sched, wid, probe_request_small);
    TEST_ASSERT_TRUE(g_answered);

    TEST_ASSERT_EQUAL_UINT(ROOM, (unsigned)velo_debug_tasks_count(&g_cursor));
    TEST_ASSERT_EQUAL_UINT_MESSAGE(
        PLANTED - ROOM, (unsigned)velo_debug_tasks_truncated(&g_cursor),
        "every task that did not fit must be counted");

    drain_ready(sched);
    for (int i = 0; i < PLANTED; i++) {
        free(tasks[i]);
    }
    free(probe);
    drop_scheduler(sched, wid);
}

/* ---- the refusal arms ------------------------------------------------------
 */

/* AN UNKNOWN SCHEDULER IS REFUSED IMMEDIATELY, not after the deadline. The
 * fast-fail is the protocol's; what is pinned here is that the wrapper passes
 * it through as false rather than as an empty success — `ps` tells the two
 * apart to skip an absent id silently and NAME a wedged one. */
void
test_request_refuses_an_unoccupied_scheduler_id(void)
{
    velo_task_report_t records[4];
    velo_debug_tasks_t cursor;
    velo_debug_tasks_init(&cursor, records, 4);

    TEST_ASSERT_FALSE(velo_debug_tasks_request(
        &cursor, VELO_CONFIG_MAX_SCHEDULERS - 1, VELO_DEBUG_REPORT_TIMEOUT_MS));
    TEST_ASSERT_EQUAL_UINT(0, (unsigned)velo_debug_tasks_count(&cursor));

    /* And the scheduler-level answer for the same id is -1, not 0: an absent
     * scheduler and an idle one are different things and a depth of 0 cannot
     * say which. */
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_debug_scheduler_ready_count(VELO_CONFIG_MAX_SCHEDULERS - 1));
}

/* A CURSOR WITH NO RECORDS IS REFUSED BEFORE IT ASKS. Otherwise a zero-capacity
 * request would occupy a scheduler's one request slot to learn nothing. */
void
test_request_refuses_a_cursor_with_no_records(void)
{
    velo_debug_tasks_t cursor;
    velo_debug_tasks_init(&cursor, NULL, 0);
    TEST_ASSERT_FALSE(velo_debug_tasks_request(&cursor, 0, 20));
    TEST_ASSERT_FALSE(velo_debug_tasks_request(NULL, 0, 20));
}

/* THE TIMEOUT WITHDRAW REACHES THE CALLER AS false, and leaves the slot clear.
 *
 * This is the one answering-shaped case that must NOT run inside a dispatch:
 * attaching without driving is what forces the transport path, and claiming
 * `driven` is what stops the request fast-failing before it gets there. Both
 * traps are test_pipeline's, and both were found by neutering rather than by
 * the suite. */
void
test_request_times_out_and_leaves_the_slot_clear(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;
    atomic_store_explicit(&sched->driven, true, memory_order_release);

    velo_task_report_t records[4];
    velo_debug_tasks_t cursor;
    velo_debug_tasks_init(&cursor, records, 4);

    TEST_ASSERT_FALSE_MESSAGE(velo_debug_tasks_request(&cursor, wid, 20),
                              "a scheduler nobody drives cannot answer; the "
                              "cursor must time out, not hang");
    TEST_ASSERT_NULL_MESSAGE(
        atomic_load_explicit(&sched->report_req, memory_order_acquire),
        "a withdrawn request must leave the slot empty");
    TEST_ASSERT_EQUAL_UINT(0, (unsigned)velo_debug_tasks_count(&cursor));

    drop_scheduler(sched, wid);
}

/* A FAILED REQUEST EMPTIES A PREVIOUSLY LATCHED ANSWER.
 *
 * THE SHARPEST CASE IN THIS FILE. A cursor that kept its previous answer when a
 * request failed would serve one scheduler's rows as another's — from outside,
 * indistinguishable from a correct answer, and exactly the silent partial the
 * report protocol was built to remove. `ps` walks the ids in order, so "a good
 * answer followed by a failed one" is not a corner case: it is the second
 * iteration of the loop whenever a slot is empty or a scheduler is wedged.
 *
 * The failing request asks about an id nobody occupies rather than planting a
 * BUSY slot, and the reason is a real property worth recording: the
 * own-scheduler arm collects INLINE and never consults the request slot at all,
 * so a squatter planted in it cannot refuse a request about the scheduler this
 * thread drives. The busy arm belongs to the transport path and is pinned where
 * it lives, in test_pipeline.c.
 *
 * Both halves run inside one dispatch because only the first could be answered
 * at all otherwise. */
static void
probe_latch_then_fail(void)
{
    velo_debug_tasks_init(&g_cursor, g_records, VELO_DEBUG_REPORT_CAP);
    g_answered = velo_debug_tasks_request(&g_cursor, g_sid, 20);
    g_answered_again =
        velo_debug_tasks_request(&g_cursor, VELO_CONFIG_MAX_SCHEDULERS - 1, 20);
}

void
test_a_failed_request_empties_a_previously_latched_answer(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *task = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(task);
    task->task_id = VELO_TASK_MAKE_ID(31, 3);
    velo_scheduler_queue_task(sched, task);

    g_sid = wid;
    g_answered = false;
    g_answered_again = true;
    velo_task_header_t *probe = run_probe(sched, wid, probe_latch_then_fail);

    TEST_ASSERT_TRUE_MESSAGE(g_answered,
                             "the first request must be answered inline, or "
                             "there is no latched answer to lose");
    TEST_ASSERT_FALSE_MESSAGE(g_answered_again,
                              "an unoccupied scheduler id must be refused");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(
        0, (unsigned)velo_debug_tasks_count(&g_cursor),
        "a refused request must EMPTY the latch — serving the previous "
        "request's rows as this one's is a wrong answer nothing can see");
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(
        0, velo_debug_tasks_id(&g_cursor, 0),
        "no row may be readable after a refused request");
    TEST_ASSERT_EQUAL_UINT(0, (unsigned)velo_debug_tasks_truncated(&g_cursor));

    drain_ready(sched);
    free(task);
    free(probe);
    drop_scheduler(sched, wid);
}

/* THE SCHEDULER-LEVEL COLUMN reports the published ready count, and tells an
 * empty scheduler apart from an absent one. */
void
test_scheduler_ready_count_reports_depth_and_absence(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        0, velo_debug_scheduler_ready_count(wid),
        "a live but empty scheduler has depth 0, not -1");

    velo_task_header_t *task = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(task);
    task->task_id = VELO_TASK_MAKE_ID(11, 3);
    velo_scheduler_queue_task(sched, task);
    TEST_ASSERT_EQUAL_INT64(1, velo_debug_scheduler_ready_count(wid));

    drain_ready(sched);
    free(task);
    drop_scheduler(sched, wid);

    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        -1, velo_debug_scheduler_ready_count(wid),
        "an id whose scheduler is gone is -1, not 0");
}

/* `debug.uptime_ns()`'s LAZY EPOCH (gitea #252) — the reason this file's own
 * header comment matters here: NO velo_init() ANYWHERE in this binary, so
 * velo_debug_uptime_ns (velo/engine.h's velo_engine_uptime_ns underneath) has
 * only ever the lazy claim to reach for. Before #252 this answered a
 * permanent 0 — exactly the natively compiled program's bug this file's
 * "bare, hand-driven" posture happens to already reproduce for free. Two
 * reads must still show real, increasing time, not a stuck 0. */
void
test_uptime_ns_claims_epoch_lazily_without_velo_init(void)
{
    uint64_t first = velo_debug_uptime_ns();

    /* A portable "wait for real time to move" — this file avoids the
     * private src/velo/core/thread.h (@ref velo_thread_sleep_ns) the way it
     * avoids velo_init, so it busy-waits on the same monotonic clock
     * velo_engine_uptime_ns itself reads instead. */
    uint64_t clock_start = velo_clock_now_ns();
    while (velo_clock_now_ns() == clock_start) {
    }

    uint64_t second = velo_debug_uptime_ns();
    TEST_ASSERT_TRUE_MESSAGE(
        second > first,
        "uptime_ns must claim its own epoch and advance with no velo_init");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cursor_accessors_are_total);
    RUN_TEST(test_columns_arrive_through_the_inline_path);
    RUN_TEST(test_priority_column_is_decoded);
    RUN_TEST(test_truncation_is_counted);
    RUN_TEST(test_request_refuses_an_unoccupied_scheduler_id);
    RUN_TEST(test_request_refuses_a_cursor_with_no_records);
    RUN_TEST(test_request_times_out_and_leaves_the_slot_clear);
    RUN_TEST(test_a_failed_request_empties_a_previously_latched_answer);
    RUN_TEST(test_scheduler_ready_count_reports_depth_and_absence);
    RUN_TEST(test_uptime_ns_claims_epoch_lazily_without_velo_init);
    return UNITY_END();
}
