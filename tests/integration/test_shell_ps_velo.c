/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_ps_velo.c
 * @brief `ps` is written in velo, and its output is BYTE-IDENTICAL to the C
 *        body it retired (shell-rewrite slice 2, completed by D0 slice 1).
 *
 * THE DEFINITION OF DONE FOR THIS PORT IS BYTES, not "looks like a listing".
 * The tests that predate it (test_shell.c, test_shell_kill.c,
 * test_shell_nursery_kill.c) grep for `SID`, `STAT` and an `<id> J` row — a
 * heuristic that a velo body with the wrong column widths, a missing trailing
 * space or a dropped "no answer" line would pass unchanged. So this file
 * builds the expected output from the RETIRED C BODY'S OWN FORMAT STRINGS,
 * copied verbatim into PS_* below, and compares the whole stream.
 *
 * THE STATE IS CONTROLLED, which is what makes an exact comparison possible at
 * all. Every case plants known tasks on a scheduler and then dispatches `ps`
 * FROM INSIDE A SLICE on that scheduler, which is:
 *   - how `ps` really runs (the REPL task and the shell server's control task
 *     both dispatch commands from inside a task), and
 *   - the only arrangement here that is deterministic, because the report is
 *     then collected INLINE rather than waiting for an engine thread. The
 *     dynamic columns stay live — cpu_ns and the ready depth are read, not
 *     faked — but a probe in the top band runs before any subject is
 *     dispatched, so the subjects have been charged nothing yet and their
 *     CPU(ms) and OVR are 0 for a reason rather than by luck.
 *
 * WHAT EACH CASE PINS, since three of them look similar:
 *   - the byte comparison itself (the port);
 *   - that `num_schedulers` comes from the DISPATCHER, not from counting live
 *     scheduler slots — the exact defect docs/debugger-core.md predicts if the
 *     command-context seam is not installed;
 *   - that an id nobody occupies is SKIPPED silently while one that does not
 *     answer is NAMED;
 *   - that repeating the command re-requests rather than reprinting a stale
 *     latch (and, under the ASan/LSan tier, that the cursor leaks nothing
 *     across request → read → re-request).
 */

#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/builtins.h"
#include "velo/config.h"
#include "velo/debug.h"
#include "velo/lang/command_ctx.h"
#include "velo/memory_budget.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"
#include "velo/types.h"

#include "shell_command.h"
#include "test_helpers.h"
#include "unity.h"

/* THE RETIRED C BODY'S FORMAT STRINGS, verbatim from src/velo/apps/builtins.c
 * as of commit 0e6b8a23 (the last tree in which `ps` had a C body). They are
 * the SPECIFICATION this port is measured against, so they are copied rather
 * than paraphrased — a "%-4s" whose trailing spaces were quietly dropped is
 * precisely the difference a reader would not notice and a byte compare will.
 */
#define PS_SCHED_HEADER "%5s %6s %-4s\n"
#define PS_SCHED_ROW "%5u %6zu %-4s\n"
#define PS_TASK_HEADER "\n%5s %-4s %-4s %-4s %10s %5s %8s\n"
#define PS_TASK_ROW "%5llu %-4c %-4c %-4s %10llu %5u %8llu\n"
#define PS_UNANSWERED_TAIL " (within %d ms)\n"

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
    velo_apps_shutdown();
}

/* ---- the harness -----------------------------------------------------------
 */

/* Append a formatted chunk to `dst`, the way the C body appended one fprintf's
 * worth. Returns the new end so callers chain. */
static char *
appendf(char *dst, const char *end, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dst, (size_t)(end - dst), fmt, ap);
    va_end(ap);
    TEST_ASSERT_TRUE_MESSAGE(n >= 0 && n < (int)(end - dst),
                             "expected-output buffer too small");
    return dst + n;
}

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

static velo_task_status_t
yielding_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_YIELD;
}

/* The command line the probe dispatches, how many schedulers it claims, and
 * where the captured bytes go. */
static const char *g_line;
static uint32_t g_claimed_schedulers;
static char g_captured[4096];
static int g_dispatches;
static int g_dispatches_wanted;
/* Set if the command context was still installed after a dispatch returned. */
static bool g_context_leaked;

/* A task to plant BETWEEN two dispatches, and where it lands so the case can
 * free it. Set by the repeat case alone; NULL everywhere else.
 *
 * IT IS WHAT GIVES THE REPEAT CASE TEETH. Three dispatches over an unchanging
 * task set are byte-identical whether the cursor re-requests or replays its
 * latch, so the case would pass against the very defect it names. Changing the
 * state between run 1 and run 2 is the difference. */
static velo_scheduler_t *g_plant_on;
static velo_task_header_t *g_planted;

/* Dispatch `g_line` through the real builtin table from INSIDE a slice, which
 * is where a shell command really runs — and the only place the report can be
 * collected inline. */
static velo_task_status_t
dispatch_run(velo_task_header_t *self)
{
    (void)self;
    if (g_dispatches < g_dispatches_wanted) {
        g_dispatches++;
        char *buf = NULL;
        size_t sz = 0;
        FILE *mem = velo_open_memstream(&buf, &sz);
        if (mem != NULL) {
            shell_command_run(mem, g_claimed_schedulers, g_line);
            fflush(mem);
            velo_close_memstream(mem, &buf, &sz);
            snprintf(g_captured, sizeof(g_captured), "%s",
                     buf != NULL ? buf : "");
            free(buf);
        }
        /* THE COMMAND CONTEXT IS RESTORED, not left installed. Checked from
         * inside the dispatching task because that is the only place the
         * previous value is observable: the slot is per-thread and the
         * installer (run_velo_command) puts back whatever it found, which
         * outside a nested dispatch is this task's 0. A `ps` thunk that set
         * and forgot to restore would leave the next program on this thread
         * reading a finished dispatch's count. */
        if (velo_lang_command_num_schedulers() != 0) {
            g_context_leaked = true;
        }
        /* Plant the extra task AFTER the first capture, so run 2 and 3 see a
         * different scheduler than run 1 did. */
        if (g_dispatches == 1 && g_plant_on != NULL && g_planted == NULL) {
            g_planted = mock_task_alloc(yielding_run);
            if (g_planted != NULL) {
                g_planted->task_id = VELO_TASK_MAKE_ID(78, 3);
                g_planted->type = 'N';
                velo_scheduler_queue_task(g_plant_on, g_planted);
            }
        }
    }
    return VELO_TASK_STATUS_YIELD;
}

/* Run `line` as a shell command with `claimed` schedulers, `times` over, from
 * inside a slice on `sched`. The dispatcher task sits in the TOP band so it
 * runs before any planted subject is charged any CPU. */
static velo_task_header_t *
dispatch_from_a_slice(velo_scheduler_t *sched, uint32_t wid, const char *line,
                      uint32_t claimed, int times)
{
    g_line = line;
    g_claimed_schedulers = claimed;
    g_captured[0] = '\0';
    g_dispatches = 0;
    g_dispatches_wanted = times;
    g_context_leaked = false;

    velo_task_header_t *runner = mock_task_alloc(dispatch_run);
    TEST_ASSERT_NOT_NULL(runner);
    runner->task_id = VELO_TASK_MAKE_ID(900, wid);
    velo_task_set_priority(runner, VELO_PRIORITY_CRITICAL);
    velo_scheduler_queue_task(sched, runner);

    for (int slice = 0; slice < 512 && g_dispatches < times; slice++) {
        velo_scheduler_as_coroutine_run(&sched->header);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(times, g_dispatches,
                                  "the dispatcher never got its slices");
    TEST_ASSERT_FALSE_MESSAGE(g_context_leaked,
                              "run_velo_command must RESTORE the command "
                              "context, not leave its value installed");
    return runner;
}

static void
drain_ready(velo_scheduler_t *sched)
{
    while (velo_scheduler_pop_next(sched) != NULL) {
    }
}

static void
drop_scheduler(velo_scheduler_t *sched, uint32_t wid)
{
    velo_scheduler_destroy(sched);
    if (wid < VELO_CONFIG_MAX_SCHEDULERS) {
        g_velo_schedulers[wid] = NULL;
    }
}

/* ---- the cases -------------------------------------------------------------
 */

/* THE PORT ITSELF: with a known task set, the velo `ps` emits exactly the bytes
 * the C body's fprintf sequence would have. */
void
test_ps_output_is_byte_identical_to_the_retired_c_body(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    /* Three subjects, distinguishable in the columns that are DECODED in velo:
     * a printable type, another, and an UNPRINTABLE one (which must render as
     * `?` rather than corrupt the line); and a band that is not the default, so
     * the PRIO column proves it decodes rather than always printing "no".
     *
     * THE ROW ORDER IS THE COLLECTOR'S: it walks the ready bands highest
     * first, so the BACKGROUND subject is last. That is the scheduler's
     * contract, not this test's choice, and pinning it here is deliberate —
     * `ps` prints rows in whatever order the report hands them over. */
    enum { SUBJECTS = 3 };
    static const uint64_t ids[SUBJECTS] = {11, 12, 13};
    static const uint8_t types[SUBJECTS] = {'J', 'N', 0x01};
    static const velo_task_priority_t bands[SUBJECTS] = {
        VELO_PRIORITY_NORMAL, VELO_PRIORITY_NORMAL, VELO_PRIORITY_BACKGROUND};
    static const char *const band_names[SUBJECTS] = {"no", "no", "bg"};
    velo_task_header_t *subjects[SUBJECTS];
    for (int i = 0; i < SUBJECTS; i++) {
        subjects[i] = mock_task_alloc(yielding_run);
        TEST_ASSERT_NOT_NULL(subjects[i]);
        /* A NON-ZERO SCHEDULER FIELD in the composite id: the TID column is the
         * registry INDEX, and on scheduler 0 an unmasked composite would look
         * identical. */
        subjects[i]->task_id = VELO_TASK_MAKE_ID(ids[i], 3);
        subjects[i]->type = types[i];
        velo_task_set_priority(subjects[i], bands[i]);
        velo_scheduler_queue_task(sched, subjects[i]);
    }
    /* The second subject holds 5 MB on a Domain budget: MEM(KB) reads 5120. */
    velo_memory_budget_t *budget = velo_memory_budget_create(1 << 30, NULL);
    TEST_ASSERT_TRUE(velo_task_memory_budget_set(subjects[1], budget));
    velo_task_header_t *was = velo_task_running_swap(subjects[1]);
    TEST_ASSERT_TRUE(velo_memory_budget_charge(budget, (int64_t)5 << 20));
    (void)velo_task_running_swap(was);

    velo_task_header_t *runner = dispatch_from_a_slice(sched, wid, "ps", 1, 1);

    char expected[4096];
    char *p = expected;
    const char *end = expected + sizeof(expected);
    p = appendf(p, end, PS_SCHED_HEADER, "SID", "TASKS", "STAT");
    /* The dispatcher is OFF the ready band while it runs, so the depth is
     * exactly the planted subjects. */
    p = appendf(p, end, PS_SCHED_ROW, (unsigned)wid, (size_t)SUBJECTS, "R");
    p = appendf(p, end, PS_TASK_HEADER, "TID", "TYPE", "STAT", "PRIO",
                "CPU(ms)", "OVR", "MEM(KB)");
    for (int i = 0; i < SUBJECTS; i++) {
        int shown = (types[i] >= 0x20 && types[i] < 0x7f) ? types[i] : '?';
        p = appendf(p, end, PS_TASK_ROW, (unsigned long long)ids[i], shown, 'R',
                    band_names[i], 0ULL, 0u, i == 1 ? 5120ULL : 0ULL);
    }
    *p = '\0';

    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        expected, g_captured,
        "the velo `ps` must emit the retired C body's bytes exactly");

    drain_ready(sched);
    velo_task_stdio_release(subjects[1]);
    velo_memory_budget_release(budget);
    for (int i = 0; i < SUBJECTS; i++) {
        free(subjects[i]);
    }
    free(runner);
    drop_scheduler(sched, wid);
}

/* `num_schedulers` COMES FROM THE DISPATCHER, not from counting live slots.
 *
 * THE EXACT DEFECT THE DESIGN PREDICTS if the command-context seam is missing
 * or ignored. Two schedulers are live; the dispatcher claims ONE; only SID 0
 * may appear. A `ps` that counted `g_velo_schedulers[]` would print a second
 * row (and ask a second scheduler for tasks) — an honest answer to a different
 * question, and a changed output. A `ps` whose seam was never installed reads
 * 0 and prints no rows at all, which the byte compare also catches. */
void
test_ps_honours_the_dispatchers_num_schedulers(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    /* A SECOND LIVE SCHEDULER this thread is not attached to. Registering it
     * without attaching is what makes the two questions differ. */
    velo_scheduler_t *other = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(other);
    uint32_t other_id = (uint32_t)other->header.task_id;
    TEST_ASSERT_NOT_EQUAL(wid, other_id);
    g_velo_schedulers[other_id] = other;

    velo_task_header_t *runner = dispatch_from_a_slice(sched, wid, "ps", 1, 1);

    char expected[1024];
    char *p = expected;
    const char *end = expected + sizeof(expected);
    p = appendf(p, end, PS_SCHED_HEADER, "SID", "TASKS", "STAT");
    p = appendf(p, end, PS_SCHED_ROW, (unsigned)wid, (size_t)0, "S");
    p = appendf(p, end, PS_TASK_HEADER, "TID", "TYPE", "STAT", "PRIO",
                "CPU(ms)", "OVR", "MEM(KB)");
    *p = '\0';

    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        expected, g_captured,
        "a dispatcher that named ONE scheduler must get one scheduler's rows, "
        "however many are live");

    drain_ready(sched);
    free(runner);
    g_velo_schedulers[other_id] = NULL;
    velo_scheduler_destroy(other);
    drop_scheduler(sched, wid);
}

/* AN UNOCCUPIED ID IS SKIPPED SILENTLY; ONE THAT DOES NOT ANSWER IS NAMED.
 *
 * Two different things that a single false from the report protocol cannot
 * tell apart, which is why the surface answers "does this scheduler exist"
 * separately. The dispatcher claims three schedulers: id 0 is this thread's
 * (answered inline), id 1 is live and marked driven but has no engine to
 * service anything (so it times out and is NAMED), id 2 is nobody (skipped
 * with no row and no complaint). */
void
test_ps_skips_absent_ids_and_names_unanswered_ones(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        0, wid, "this case is written against a scheduler at id 0");

    velo_scheduler_t *wedged = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(wedged);
    uint32_t wedged_id = (uint32_t)wedged->header.task_id;
    g_velo_schedulers[wedged_id] = wedged;
    /* DRIVEN, or the request fast-fails instead of timing out — and this case
     * is about the timeout arm reaching `ps`'s "no answer" line. */
    atomic_store_explicit(&wedged->driven, true, memory_order_release);

    velo_task_header_t *runner =
        dispatch_from_a_slice(sched, wid, "ps", wedged_id + 2, 1);

    char expected[1024];
    char *p = expected;
    const char *end = expected + sizeof(expected);
    p = appendf(p, end, PS_SCHED_HEADER, "SID", "TASKS", "STAT");
    p = appendf(p, end, PS_SCHED_ROW, (unsigned)wid, (size_t)0, "S");
    p = appendf(p, end, PS_SCHED_ROW, (unsigned)wedged_id, (size_t)0, "S");
    p = appendf(p, end, PS_TASK_HEADER, "TID", "TYPE", "STAT", "PRIO",
                "CPU(ms)", "OVR", "MEM(KB)");
    p = appendf(p, end, "no answer from scheduler %u", (unsigned)wedged_id);
    p = appendf(p, end, PS_UNANSWERED_TAIL, VELO_DEBUG_REPORT_TIMEOUT_MS);
    *p = '\0';

    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        expected, g_captured,
        "an absent id is skipped in silence; a wedged one is named");

    drain_ready(sched);
    free(runner);
    g_velo_schedulers[wedged_id] = NULL;
    velo_scheduler_destroy(wedged);
    drop_scheduler(sched, wid);
}

/* THE CURSOR IS RE-REQUESTED, NOT REPLAYED, and its lifecycle leaks nothing.
 *
 * Running the command three times over exercises request → read → re-request on
 * the one thread-local latch, and THE STATE CHANGES BETWEEN RUN 1 AND RUN 2 —
 * which is the whole of what gives this case teeth. Three dispatches over an
 * unchanging task set produce byte-identical output whether the cursor asks
 * again or serves its latch, so the case would have passed against exactly the
 * defect it names. A second task planted from inside the dispatcher after the
 * first capture makes a replay visible: the final bytes carry two rows, and a
 * replayed latch carries one.
 *
 * Under the ASan/LSan tier the same case is the leak pin: an allocated latch
 * that was reallocated per request, or never freed, shows up there and nowhere
 * else.
 *
 * NOTE the planted subject is never itself dispatched — the runner is in the
 * top band and yields, so strict priority keeps every NORMAL task off the CPU
 * for the whole case. Its CPU(ms) is 0 by starvation, which is deterministic
 * and is why the expectation can name it. */
void
test_repeated_ps_re_requests_and_leaks_nothing(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    uint32_t wid = (uint32_t)sched->header.task_id;

    velo_task_header_t *subject = mock_task_alloc(yielding_run);
    TEST_ASSERT_NOT_NULL(subject);
    subject->task_id = VELO_TASK_MAKE_ID(77, 3);
    subject->type = 'J';
    velo_scheduler_queue_task(sched, subject);

    g_plant_on = sched;
    g_planted = NULL;
    velo_task_header_t *runner = dispatch_from_a_slice(sched, wid, "ps", 1, 3);
    TEST_ASSERT_NOT_NULL_MESSAGE(g_planted,
                                 "the between-runs task was never planted, so "
                                 "a replayed latch would be invisible here");

    char expected[1024];
    char *p = expected;
    const char *end = expected + sizeof(expected);
    p = appendf(p, end, PS_SCHED_HEADER, "SID", "TASKS", "STAT");
    p = appendf(p, end, PS_SCHED_ROW, (unsigned)wid, (size_t)2, "R");
    p = appendf(p, end, PS_TASK_HEADER, "TID", "TYPE", "STAT", "PRIO",
                "CPU(ms)", "OVR", "MEM(KB)");
    p = appendf(p, end, PS_TASK_ROW, 77ULL, 'J', 'R', "no", 0ULL, 0u, 0ULL);
    p = appendf(p, end, PS_TASK_ROW, 78ULL, 'N', 'R', "no", 0ULL, 0u, 0ULL);
    *p = '\0';

    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        expected, g_captured,
        "the third run must describe the CURRENT state — a latch replayed from "
        "the first run would still show one row");

    drain_ready(sched);
    free(subject);
    free(g_planted);
    free(runner);
    g_plant_on = NULL;
    g_planted = NULL;
    drop_scheduler(sched, wid);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ps_output_is_byte_identical_to_the_retired_c_body);
    RUN_TEST(test_ps_honours_the_dispatchers_num_schedulers);
    RUN_TEST(test_ps_skips_absent_ids_and_names_unanswered_ones);
    RUN_TEST(test_repeated_ps_re_requests_and_leaks_nothing);
    return UNITY_END();
}
