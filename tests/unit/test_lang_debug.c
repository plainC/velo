/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_debug.c
 * @brief Unit tests for the debugger core's execution control (vmdebug.h) —
 *        D0 slice 2, VM stop and continue.
 *
 * EVERY CASE DRIVES THE REAL TOPOLOGY, deliberately: a debug session attaches,
 * `velo_lang_run_source_vm` boots its own single-core engine, and the session's
 * controller task runs INSIDE that engine beside the debuggee. Testing the
 * pieces apart would miss the two things that actually make this work — that a
 * paused task keeps the engine alive (docs/debugger-core.md §4.3) and that the
 * continue re-enters the VM at the patched instruction and runs the displaced
 * original.
 *
 * The breakpoint's LINE is never hardcoded: each case is searched for a marker
 * statement, so editing tests/lang_cases/debug.velo moves the breakpoint with
 * it rather than silently aiming it at a neighbouring line.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/debug.h"      /* the slice-1 cursor: what `ps` sees at a stop */
#include "velo/lang/cgobj.h" /* velo_cgstr: the C backend's arm of a str row */
#include "velo/lang/debuglang.h" /* the `debug` module's rows, as `dbg` reads them */
#include "velo/lang/dtype.h" /* velo_dtype_f64_bits — exact float equality */
#include "velo/lang/par_verdict.h" /* the rewrite off, as --debug */
#include "velo/lang/type.h"        /* VELO_LT_* (a local's STATIC type kind) */
#include "velo/lang/value.h"       /* VELO_LANG_* (a local's RUNTIME tag) */
#include "velo/lang/vm.h"
#include "velo/lang/vmdebug.h"
#include "velo/scheduler.h"     /* velo_scheduler_reset_ids */
#include "velo/task_pipeline.h" /* g_velo_task_registry, velo_task_signal */
#include "velo/types.h"

#include "test_helpers.h"   /* velo_capture_stdout_begin/_end */
#include "test_velo_case.h" /* velo_case */
#include "unity.h"

/* THE DELIBERATE 67 KB LEAK (DEC-D0-ABANDON part 2, docs/debugger-core.md §7):
 * abandoning a stopped SPAWNED CHILD leaks its stack, frame array and locals
 * arena on purpose — freeing them from outside would double-free whatever the
 * entry task's own scheduler-teardown paths still run against them. The give-
 * up edge's own pin (test_lang_codegen.c's
 * test_codegen_terminate_join_structure) stays TEXT-ONLY specifically to keep
 * that class of leak out of any run this suite makes; the use-after-free half
 * fixed here can only be proven by actually RUNNING the abandon path, so the
 * one case below that does gets the leak along with it. Detected the same way
 * test_lang_codegen.c detects the sanitizer link flag, and disabled only around
 * that one call — the narrowest scope that still proves the fix. */
#if defined(__SANITIZE_ADDRESS__)
#define VELO_DBG_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VELO_DBG_TEST_ASAN 1
#endif
#endif
#ifndef VELO_DBG_TEST_ASAN
#define VELO_DBG_TEST_ASAN 0
#endif
#if VELO_DBG_TEST_ASAN
#include <sanitizer/lsan_interface.h> /* __lsan_disable/_enable */
#endif

void
setUp(void)
{
    /* Each case boots (and tears down) a single-core engine, and the global
     * scheduler-id counter only ever advances — reset it so the poll hook can
     * always enumerate scheduler 0, and so a long suite never walks past the
     * 64-scheduler ceiling. */
    velo_scheduler_reset_ids();
    /* Every case is a debug session: the program as written, as `velo
     * --debug` checks it. */
    velo_lang_par_rewrite_set(false);
}

void
tearDown(void)
{
    /* A Unity assertion failure longjmps out of a poll hook, so a case that
     * fails mid-session would leave a patched program and an attached session
     * behind for every later case. Detaching here is the belt; it is a no-op
     * for a case that finished cleanly. */
    velo_lang_debug_detach();
}

/* ---------------------------------------------------------------- fixtures */

/* The 1-based line of the first line of @p src containing @p needle, or 0. */
static uint32_t
line_containing(const char *src, const char *needle)
{
    uint32_t line = 1;
    size_t n = strlen(needle);
    for (const char *p = src; *p != '\0'; p++) {
        if (strncmp(p, needle, n) == 0) {
            return line;
        }
        if (*p == '\n') {
            line++;
        }
    }
    return 0;
}

/* What one session observed. One struct for every case, so a new assertion is a
 * field rather than a second hook pair. */
typedef struct {
    const char *marker;             /* statement to break on */
    uint32_t want_line;             /* resolved from the source */
    uint32_t got_line;              /* what break_set resolved to */
    velo_lang_debug_break_t set_rc; /* what break_set answered */
    int polls;                      /* controller dispatches consumed */
    bool saw_stop;                  /* a stop was observed */
    velo_lang_debug_stop_t ev;      /* the stop event */
    int report_state;               /* what the slice-1 cursor said, or -1 */
    int nframes_via_state_of;       /* the identity accessor's answer, or -1 */
    bool clear_refused_while_stopped; /* the un-patch fence held */
    bool resumed;                     /* resume() answered true */
    int stops_seen;                   /* stops observed; must be exactly 1 */
    int settle_from;                  /* poll count when the stop was handled */
    bool stop_gone;      /* the session's stop cleared afterwards */
    bool kill;           /* terminate instead of continuing */
    bool kill_signalled; /* velo_task_signal accepted the id */
    bool widen_targets;  /* stop in ANY registered task, not just the entry */
    bool abandon;        /* detach while the task is still stopped */
    bool retire;         /* retire the controller WITHOUT detaching, leaving
                            the stop outstanding */
    velo_lang_debug_break_t second_set_rc; /* a second set at the same line */
    /* WHAT `quit` WOULD DO AT THIS STOP (D2 slice 1). Recorded here rather
       than in a case of its own because the verdict's two answers need two
       different STOPS — the entry task's and a spawned child's — and this
       probe is what already produces both. Side-effect-free: the check is a
       policy question, and the KILL is a separate call the driver makes. */
    velo_lang_debug_quit_t quit_verdict;
} probe_t;

static void
probe_arm(const velo_lang_program_t *program, void *ctx)
{
    probe_t *p = (probe_t *)ctx;
    p->set_rc =
        velo_lang_debug_break_set(program, NULL, p->want_line, &p->got_line);
    /* The SAME line again: one patched site is one row, and a duplicate is an
     * answer rather than a second patch over the first (which would displace
     * VELO_OP_BREAK itself and lose the original for good). */
    p->second_set_rc =
        velo_lang_debug_break_set(program, NULL, p->want_line, NULL);
    if (p->widen_targets) {
        /* Every id the registry can hand out in these programs. The default
         * target is the ENTRY task alone, so a stop inside a SPAWNED child is
         * only reachable through the explicit set — which is DEC-D0-SCOPE's
         * "the API takes a SET" being used for the first time. */
        uint64_t ids[VELO_LANG_DEBUG_MAX_TARGETS];
        for (size_t i = 0; i < VELO_LANG_DEBUG_MAX_TARGETS; i++) {
            ids[i] = (uint64_t)i + 1;
        }
        (void)velo_lang_debug_targets_set(ids, VELO_LANG_DEBUG_MAX_TARGETS);
    }
}

/* Read the paused task's row out of the slice-1 enumeration cursor — the same
 * surface `ps` prints, which is what the slice's own acceptance names ("ps
 * shows it W"). Answers -1 when the scheduler refuses or the id is absent. */
static int
report_state_of(uint64_t task_id)
{
    velo_task_report_t records[VELO_DEBUG_REPORT_CAP];
    velo_debug_tasks_t cursor;
    velo_debug_tasks_init(&cursor, records, VELO_DEBUG_REPORT_CAP);
    if (!velo_debug_tasks_request(&cursor, 0, VELO_DEBUG_REPORT_TIMEOUT_MS)) {
        return -1;
    }
    for (size_t i = 0; i < velo_debug_tasks_count(&cursor); i++) {
        if (velo_debug_tasks_id(&cursor, i) == task_id) {
            return (int)velo_debug_tasks_state(&cursor, i);
        }
    }
    return -1;
}

static bool
probe_poll(void *ctx)
{
    probe_t *p = (probe_t *)ctx;
    /* A self-bound loop, because a debuggee that never reaches the breakpoint
     * would otherwise spin this controller forever and hang ctest — and it is
     * the ORDINARY exit for the no-park case, whose breakpoint is reached in a
     * context that cannot stop. The count is far past any of these programs'
     * dispatch needs. */
    if (++p->polls > 200) {
        velo_lang_debug_detach();
        return false;
    }
    velo_lang_debug_stop_t ev;
    if (velo_lang_debug_stopped(&ev)) {
        if (p->saw_stop) {
            /* THE KILL PATH NEVER RESUMES HERE, and that exclusion is what
             * gives the kill case teeth: a blanket "release whatever is
             * stopped" masked a missing stop_clear entirely — the session
             * still named the dead task, and this hook cleared it instead of
             * failing. So on the kill path a lingering stop is simply left to
             * time the controller out. */
            if (p->kill) {
                return true;
            }
            /* A SECOND stop at a site this task already served: the resume
             * record failed. Release it so the run can still finish, and let
             * the body assert on the count. */
            p->stops_seen++;
            (void)velo_lang_debug_resume(ev.task_id);
            return true;
        }
        p->stops_seen = 1;
        p->saw_stop = true;
        p->ev = ev;
        p->quit_verdict = velo_lang_debug_quit_check();
        p->report_state = report_state_of(ev.task_id);
        /* The identity test, exercised on a header resolved exactly the way
         * `kill` resolves one — through the registry, from another task in the
         * same engine. */
        velo_task_header_t *hdr = g_velo_task_registry[ev.task_id];
        p->nframes_via_state_of =
            velo_lang_debug_vm_nframes(velo_lang_debug_vm_state_of(hdr));
        /* The un-patch fence: clearing under a stopped task would strand the
         * resume record it will consume. */
        p->clear_refused_while_stopped = !velo_lang_debug_break_clear_all();
        p->settle_from = p->polls;
        if (p->abandon) {
            /* Walk away from a stopped task — the shape that used to make the
             * whole run report success with a result nobody computed. */
            velo_lang_debug_detach();
            return false;
        }
        if (p->retire) {
            /* The OTHER abandonment, and the one only the session's `stopped`
             * flag can see: retire the controller and never detach. Nothing
             * latches, the stop stays outstanding, and the engine idles out
             * from under the parked task. */
            return false;
        }
        if (p->kill) {
            /* RECORDED, NOT ASSERTED. A Unity failure longjmps to the RUN_TEST
             * frame — from inside a task dispatch that would take the engine,
             * its scheduler and its registry slot with it, and the next case's
             * velo_scheduler_create then trips the "id handed out while still
             * registered" assert. Which is how this comment got written. Every
             * check inside a hook is a field on the probe, asserted in the
             * body. */
            p->kill_signalled =
                velo_task_signal((int)ev.task_id, VELO_TASK_SIGNAL_TERMINATE);
            return true;
        }
        p->resumed = velo_lang_debug_resume(ev.task_id);
        return true;
    }
    if (p->saw_stop) {
        p->stop_gone = true;
        /* KEEP POLLING FOR A WHILE AFTER THE RESUME, and this is not padding:
         * detaching immediately UN-PATCHES the site, so the woken task would
         * run the restored original and the resume-through-the-patch path —
         * the half of the mechanism that has to execute the displaced
         * instruction — would never execute at all. Teeth-checked: with the
         * detach in the same dispatch as the resume, neutering that path left
         * every assertion here passing. */
        if (p->polls > p->settle_from + 20) {
            velo_lang_debug_detach();
            return false;
        }
    }
    return true;
}

/* Run @p src to completion with stdout captured into @p out. With no session
 * attached this is the BASELINE a debugged run must reproduce byte for byte;
 * with one attached but no stop expected, it keeps a fixture's `print` off the
 * test console. */
static velo_error_code_t
run_captured(const char *src, char *out, size_t out_sz)
{
    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, cap, out, out_sz));
    return rc;
}

/* Run @p src under a session that breaks on @p probe's marker, capturing
 * stdout into @p out. */
static velo_error_code_t
run_debugged(const char *src, probe_t *probe, char *out, size_t out_sz)
{
    probe->want_line = line_containing(src, probe->marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe->want_line);
    probe->report_state = -1;
    probe->nframes_via_state_of = -1;
    /* NO_SESSION is the "never asked" value: neither arm of the check can
       produce it from inside a poll hook, so an unset field cannot pass for an
       answer. */
    probe->quit_verdict = VELO_LANG_DEBUG_QUIT_NO_SESSION;
    velo_lang_debug_hooks_t hooks = {
        .arm = probe_arm, .poll = probe_poll, .ctx = probe};
    velo_lang_debug_attach(&hooks);

    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, cap, out, out_sz));
    velo_lang_debug_detach();
    return rc;
}

/* ------------------------------------------------------- stepping (slice 3) */

/* How many stops one stepping case may observe. Every case below takes far
 * fewer; the cap only keeps a runaway from writing past the arrays. */
#define STEP_PROBE_MAX_STOPS 8

/*
 * A stepping session, recorded rather than asserted inside the hooks — for the
 * reason the kill case's comment gives: a Unity failure longjmps out of a task
 * dispatch and takes the engine, its scheduler and its registry slot with it.
 * Every observation is a field; the body asserts.
 */
typedef struct {
    const char *marker;             /* the statement the breakpoint lands on */
    uint32_t want_line;             /* resolved from the source */
    velo_lang_debug_break_t set_rc; /* what break_set answered */
    /* One kind per step command, applied in order. `nsteps_wanted` commands are
     * issued, so a case observes up to that many + 1 stops. */
    velo_lang_debug_step_kind_t kinds[STEP_PROBE_MAX_STOPS];
    int nsteps_wanted;

    /* A breakpoint set from the poll hook AFTER the first step armed the
     * statement sites — the shadowing path, which must behave exactly like one
     * set before. */
    const char *late_marker;
    uint32_t late_line;
    velo_lang_debug_break_t late_rc;
    /* Clear every breakpoint immediately after the first step has armed the
     * statement sites — the "resume, then clear" order the header prescribes,
     * which is legal because the step's own resume dropped the stop. */
    bool clear_after_first_step;
    bool cleared;
    size_t sites_after_clear; /* must be sites_armed + 1: the cleared site is
                                 ADOPTED into the step table, not restored */
    /* Stashed by the arm hook: break_set only accepts the program the session
     * was armed on, so a hook that sets one later needs it in hand. */
    const velo_lang_program_t *program;

    int polls;
    int settle_from;
    int nstops;
    uint32_t lines[STEP_PROBE_MAX_STOPS];
    int frames[STEP_PROBE_MAX_STOPS];
    velo_lang_debug_stop_reason_t reasons[STEP_PROBE_MAX_STOPS];
    velo_lang_debug_step_t step_rc[STEP_PROBE_MAX_STOPS];
    size_t sites_armed;       /* step_site_count() after the first step */
    size_t sites_before_step; /* step_site_count() at the breakpoint stop */
    bool pending_after_step;  /* step_pending() right after issuing one */
    bool pending_at_stop;     /* step_pending() at a stop — must be false */
} step_probe_t;

static void
step_probe_arm(const velo_lang_program_t *program, void *ctx)
{
    step_probe_t *p = (step_probe_t *)ctx;
    p->program = program;
    p->set_rc = velo_lang_debug_break_set(program, NULL, p->want_line, NULL);
}

static bool
step_probe_poll(void *ctx)
{
    step_probe_t *p = (step_probe_t *)ctx;
    /* Self-bound, like the slice-2 hook's: a step that never lands (a
     * STEP_OUT at the entry depth, by design) must end the session rather than
     * spin the controller forever. */
    if (++p->polls > 300) {
        velo_lang_debug_detach();
        return false;
    }
    velo_lang_debug_stop_t ev;
    if (velo_lang_debug_stopped(&ev)) {
        int k = p->nstops;
        if (k < STEP_PROBE_MAX_STOPS) {
            p->lines[k] = ev.line;
            p->frames[k] = ev.nframes;
            p->reasons[k] = ev.reason;
        }
        /* A stop CONSUMES the step that produced it: a debugger that then
         * pressed `continue` must get a continue, not another step. */
        p->pending_at_stop = velo_lang_debug_step_pending();
        p->nstops++;
        if (k == 0) {
            p->sites_before_step = velo_lang_debug_step_site_count();
        }
        if (k < p->nsteps_wanted && k < STEP_PROBE_MAX_STOPS) {
            p->step_rc[k] = velo_lang_debug_step(ev.task_id, p->kinds[k]);
            p->pending_after_step = velo_lang_debug_step_pending();
            if (k == 0) {
                p->sites_armed = velo_lang_debug_step_site_count();
                if (p->late_marker != NULL) {
                    /* THE SHADOW PATH: every statement is patched now, so this
                     * breakpoint cannot own its site. It must still stop. */
                    p->late_rc = velo_lang_debug_break_set(p->program, NULL,
                                                           p->late_line, NULL);
                }
                if (p->clear_after_first_step) {
                    /* Legal here and only here: the step's own resume dropped
                     * the stop, so the un-patch fence no longer refuses. */
                    p->cleared = velo_lang_debug_break_clear_all();
                    p->sites_after_clear = velo_lang_debug_step_site_count();
                }
            }
            return true;
        }
        (void)velo_lang_debug_resume(ev.task_id);
        p->settle_from = p->polls;
        return true;
    }
    if (p->nstops > p->nsteps_wanted && p->polls > p->settle_from + 20) {
        velo_lang_debug_detach();
        return false;
    }
    return true;
}

/* Run @p src under a stepping session, capturing stdout into @p out. */
static velo_error_code_t
run_stepped(const char *src, step_probe_t *probe, char *out, size_t out_sz)
{
    probe->want_line = line_containing(src, probe->marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe->want_line);
    if (probe->late_marker != NULL) {
        probe->late_line = line_containing(src, probe->late_marker);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, probe->late_line);
    }
    velo_lang_debug_hooks_t hooks = {
        .arm = step_probe_arm, .poll = step_probe_poll, .ctx = probe};
    velo_lang_debug_attach(&hooks);

    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, cap, out, out_sz));
    velo_lang_debug_detach();
    return rc;
}

/* ------------------------------------------------------------------- cases */

/*
 * THE SLICE'S OWN ACCEPTANCE, whole: a program pauses at a line, the
 * enumeration surface shows it future-parked ('W'), it continues, and it
 * produces the same output as an un-paused run.
 *
 * The output equality is the load-bearing half. A patch that stopped correctly
 * but never ran the instruction it displaced would pass every other assertion
 * here and silently change what the program COMPUTES — which is the class this
 * whole mechanism must not have.
 */
static void
test_debug_breakpoint_pauses_then_continues_with_identical_output(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    probe_t probe = {.marker = "x = x + 1"};
    char debugged[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_debugged(src, &probe, debugged, sizeof debugged));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, probe.set_rc);
    TEST_ASSERT_EQUAL_UINT32(probe.want_line, probe.got_line);
    /* A second set at the same line is an ANSWER, not a second patch: patching
     * over a VELO_OP_BREAK would displace the breakpoint itself and lose the
     * original instruction for good. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_ALREADY, probe.second_set_rc);
    TEST_ASSERT_TRUE(probe.saw_stop);
    TEST_ASSERT_EQUAL_UINT32(probe.want_line, probe.ev.line);
    TEST_ASSERT_GREATER_THAN_UINT32(0, probe.ev.col);
    TEST_ASSERT_EQUAL_INT(1, probe.ev.nframes); /* stopped in main's own body */
    /* 'W' — parked on a future, which is what a debugger stop IS here. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_REPORT_FUTURE, probe.report_state);
    TEST_ASSERT_EQUAL_INT(1, probe.nframes_via_state_of);
    TEST_ASSERT_TRUE(probe.resumed);
    /* EXACTLY ONE stop. The continue re-enters the VM at the still-patched
     * instruction, so without the per-task resume record this site would stop
     * again — forever, one stop per continue. */
    TEST_ASSERT_EQUAL_INT(1, probe.stops_seen);
    TEST_ASSERT_EQUAL_STRING(plain, debugged);
    /* 42, not 41: THE DISPLACED INSTRUCTION RAN. An earlier fixture printed a
     * constant either side of the breakpoint, and a neutered patch that stopped
     * correctly but never executed what it displaced PASSED this case —
     * teeth-checked, which is how the fixture came to print the value. */
    TEST_ASSERT_EQUAL_STRING("before\n42\n", debugged);
    free(src);
}

/*
 * The un-patch fence. `break_clear_all` must REFUSE while a task is stopped:
 * the paused task resumes by re-executing the patched instruction and tells
 * "stop again" from "run through" by the pc it recorded, so restoring the
 * original under it would strand that record and swallow the next stop at the
 * same site.
 */
static void
test_debug_break_clear_all_refuses_while_a_task_is_stopped(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "x = x + 1"};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_debugged(src, &probe, out, sizeof out));
    TEST_ASSERT_TRUE(probe.saw_stop);
    TEST_ASSERT_TRUE(probe.clear_refused_while_stopped);
    /* And it succeeds once nothing is stopped — the detach at the end of the
     * run went through, so no patch survives into the next case. */
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_debug_break_count());
    free(src);
}

/*
 * `kill` on a PAUSED task. It works for free — a future park is already in
 * velo_task_apply_signal's cancel set — which is exactly why the mechanism was
 * chosen, and exactly why it needs a pin: nothing else in this slice would
 * notice if that stopped being true. The session must also FORGET the task it
 * can no longer control, rather than reporting a stop for a corpse and holding
 * its future cell forever (the ASan tier is the second half of that check).
 */
static void
test_debug_kill_of_a_paused_task_unwinds_and_clears_the_stop(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "x = x + 1", .kill = true};
    char out[512] = {0};
    (void)run_debugged(src, &probe, out, sizeof out);
    TEST_ASSERT_TRUE(probe.saw_stop);
    /* The id the stop reports is one `kill` accepts — which it is only because
     * the session HOLDS the debuggee's registration (an unregistered VM task
     * reads index 0, which velo_task_signal rejects). */
    TEST_ASSERT_GREATER_THAN_UINT64(0, probe.ev.task_id);
    TEST_ASSERT_TRUE(probe.kill_signalled);
    TEST_ASSERT_TRUE(probe.stop_gone);
    TEST_ASSERT_FALSE(velo_lang_debug_stopped(NULL));
    /* The statement after the breakpoint never ran. */
    TEST_ASSERT_EQUAL_STRING("before\n", out);
    free(src);
}

/*
 * The SET-TIME half of the no-park fence (§3.3): a `__str__` body runs in a
 * sub-VM that rejects every park, so a breakpoint there could only fault at
 * run time. Refuse it where the user asks, with a reason.
 */
static void
test_debug_break_set_refuses_a_dunder_body(void)
{
    char *src = velo_case("debug", "dunder_body");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_debug_hooks_t hooks = {0};
    velo_lang_debug_attach(&hooks);

    /* Compiling is what the arm hook would have been handed; drive it directly
     * so the assertion is about break_set and nothing else. */
    probe_t probe = {.marker = "return \"Point\""};
    probe.want_line = line_containing(src, probe.marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe.want_line);
    velo_lang_debug_hooks_t armed = {
        .arm = probe_arm, .poll = NULL, .ctx = &probe};
    velo_lang_debug_attach(&armed);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_NO_PARK, probe.set_rc);
    TEST_ASSERT_EQUAL_STRING("Point\n", out);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_debug_break_count());
    velo_lang_debug_detach();
    free(src);
}

/* gitea #719: a breakpoint IN a generator body is refused at set time
 * (fn_cannot_park's is_generator arm), like a dunder's. */
static void
test_debug_break_set_refuses_a_generator_body(void)
{
    char *src = velo_case("debug", "helper_called_from_generator");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "yield tag(i)"};
    probe.want_line = line_containing(src, probe.marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe.want_line);
    velo_lang_debug_hooks_t armed = {
        .arm = probe_arm, .poll = NULL, .ctx = &probe};
    velo_lang_debug_attach(&armed);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_NO_PARK, probe.set_rc);
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_debug_break_count());
    velo_lang_debug_detach();
    free(src);
}

/*
 * The RUN-TIME half, and the reason the set-time fence cannot be the whole
 * answer: `no_park` belongs to the execution CONTEXT, not to the function, so
 * an ordinary task called from `__str__` is perfectly breakable at set time and
 * un-pausable when it runs. The hit must be counted, not silently dropped — and
 * the program must still produce its right answer.
 */
static void
test_debug_a_hit_in_a_no_park_context_is_counted_not_stopped(void)
{
    char *src = velo_case("debug", "helper_called_from_dunder");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "return \"Point\""};
    probe.want_line = line_containing(src, probe.marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe.want_line);
    velo_lang_debug_hooks_t hooks = {
        .arm = probe_arm, .poll = probe_poll, .ctx = &probe};
    velo_lang_debug_attach(&hooks);

    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, cap, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, probe.set_rc);
    TEST_ASSERT_FALSE(probe.saw_stop);
    TEST_ASSERT_GREATER_THAN_UINT64(0, velo_lang_debug_unpausable_hits());
    TEST_ASSERT_EQUAL_STRING("Point\n", out);
    velo_lang_debug_detach();
    free(src);
}

/*
 * The same belt over a GENERATOR's frame (gitea #719; #568 S6 replaced the
 * sub-VM with a frame the consumer pushes, on the consumer's own vm_state, but
 * the run still sets `no_park`). A helper the generator body calls is
 * breakable at set time and un-pausable when it runs: the hit is counted, the
 * task is not stopped, the program's answer is unchanged.
 */
static void
test_debug_a_hit_above_a_generator_floor_is_counted_not_stopped(void)
{
    char *src = velo_case("debug", "helper_called_from_generator");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "return n + 1"};
    probe.want_line = line_containing(src, probe.marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe.want_line);
    velo_lang_debug_hooks_t hooks = {
        .arm = probe_arm, .poll = probe_poll, .ctx = &probe};
    velo_lang_debug_attach(&hooks);

    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, cap, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, probe.set_rc);
    TEST_ASSERT_FALSE(probe.saw_stop);
    TEST_ASSERT_GREATER_THAN_UINT64(0, velo_lang_debug_unpausable_hits());
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    velo_lang_debug_detach();
    free(src);
}

/*
 * A breakpoint reached only by a SPAWNED CHILD. The arm exists because an
 * outcome without one does not suspend — it falls through to the DONE path and
 * resolves the child's future with a zero result (#60's lesson, which the arm's
 * own comment quotes) — and it is reachable only through an explicit target
 * set, since the default target is the entry task alone. So this case pins
 * DEC-D0-SCOPE's "the API takes a SET" as well as the child arm.
 */
static void
test_debug_a_spawned_child_stops_at_its_own_breakpoint(void)
{
    char *src = velo_case("debug", "pause_in_a_spawned_child");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    probe_t probe = {.marker = "m: int = n + 1", .widen_targets = true};
    char debugged[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_debugged(src, &probe, debugged, sizeof debugged));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, probe.set_rc);
    TEST_ASSERT_TRUE(probe.saw_stop);
    /* The CHILD, not the entry task: a different registry id, and its own frame
     * stack one deep. */
    TEST_ASSERT_NOT_EQUAL_UINT64(0, probe.ev.task_id);
    TEST_ASSERT_EQUAL_UINT32(probe.want_line, probe.ev.line);
    TEST_ASSERT_EQUAL_INT(1, probe.ev.nframes);
    TEST_ASSERT_EQUAL_INT(1, probe.nframes_via_state_of);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_REPORT_FUTURE, probe.report_state);
    TEST_ASSERT_TRUE(probe.resumed);
    TEST_ASSERT_EQUAL_INT(1, probe.stops_seen);
    /* D2 slice 1, DEC-D2-ABANDON-POLICY's (a) FALLBACK: a REPL's `quit` is
       REFUSED over a stopped task the program spawned. That shape is the OPEN
       DEFECT's reproducer — abandoning it is a heap use-after-free under ASan,
       and force-clearing the slot trades that for a 67 KB leak — and
       DEC-D0-ABANDON is unruled, so D2 routes around it rather than answering
       it. The refusal is a VERDICT, not an act: nothing is signalled, the
       child resumes below, and the program runs to its end. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_QUIT_SPAWNED_CHILD,
                          probe.quit_verdict);
    TEST_ASSERT_EQUAL_STRING(plain, debugged);
    TEST_ASSERT_EQUAL_STRING("42\n", debugged);
    free(src);
}

/*
 * ABANDONING A STOPPED TASK MUST NOT LOOK LIKE SUCCESS. A debugger that
 * detaches (or whose poll retires the controller) while a task is paused leaves
 * an engine that idles out from under a parked task — and the run used to
 * report VELO_SUCCESS with the task's zero-initialised result, i.e. an answer
 * for a program that never reached its `return`. A host would have printed it.
 */
static void
test_debug_detaching_under_a_stopped_task_fails_the_run(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "x = x + 1", .abandon = true};
    char out[512] = {0};
    velo_error_code_t rc = run_debugged(src, &probe, out, sizeof out);
    TEST_ASSERT_TRUE(probe.saw_stop);
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
    /* And nothing past the breakpoint ran, which is what makes a SUCCESS here
     * a lie rather than merely an imprecision. */
    TEST_ASSERT_EQUAL_STRING("before\n", out);
    free(src);
}

/*
 * THE SECOND ABANDONMENT SHAPE, and the pin for the guard's FIRST term. A poll
 * hook that simply returns false retires the controller without detaching, so
 * the session is still `stopped` and nothing was ever latched — which is
 * exactly the case `velo_lang_debug_abandoned()` cannot see. Deleting
 * `velo_lang_debug_stopped(NULL)` from the guard leaves every other case in
 * this file passing; only this one fails.
 */
static void
test_debug_a_retired_controller_over_a_stopped_task_fails_the_run(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "x = x + 1", .retire = true};
    char out[512] = {0};
    velo_error_code_t rc = run_debugged(src, &probe, out, sizeof out);
    TEST_ASSERT_TRUE(probe.saw_stop);
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("before\n", out);
    free(src);
}

/*
 * DEC-D0-ABANDON part 1's REPRODUCER AND PIN: abandoning a STOPPED SPAWNED
 * CHILD used to be a heap use-after-free (docs/debugger-core.md §7). The
 * OPEN DEFECT's shape is exactly `test_debug_a_spawned_child_stops_at_its_own_
 * breakpoint` with `.abandon = true` added — the child stops at its own
 * breakpoint (only reachable via `widen_targets`, since the default target is
 * the entry task alone), and the probe detaches instead of resuming it.
 *
 * The freed block was the ENTRY task, not the child: `velo_nursery_init`
 * (for `with Domain()`) had already acquired a SECOND share of the entry's
 * own registration, and `velo_lang_debug_disarm`'s release only drops the
 * debugger's share — the nursery's is dropped at scope fini, which never runs
 * because the child never rejoins. Before the fix this aborts under ASan
 * (a double-free via the scheduler-teardown stray sweep) reliably, and is a
 * silent heap corruption without it. Passing proves only that force-clearing
 * the entry's slot removed the double-free — the 67 KB leak of the abandoned
 * child's own VM state is DELIBERATE (see the file-level comment) and is not
 * what this case is checking.
 */
static void
test_debug_abandoning_a_stopped_spawned_child_force_clears_the_entry_slot(void)
{
    char *src = velo_case("debug", "pause_in_a_spawned_child");
    TEST_ASSERT_NOT_NULL(src);

    probe_t probe = {
        .marker = "m: int = n + 1", .widen_targets = true, .abandon = true};
    char out[512] = {0};
#if VELO_DBG_TEST_ASAN
    __lsan_disable(); /* see the file-level comment: the leak is deliberate */
#endif
    velo_error_code_t rc = run_debugged(src, &probe, out, sizeof out);
#if VELO_DBG_TEST_ASAN
    __lsan_enable();
#endif

    TEST_ASSERT_TRUE(probe.saw_stop);
    /* The CHILD stopped, not the entry — same identity check the sibling case
     * makes, and what makes this the spawned-child shape rather than the
     * entry-task abandon already pinned above. */
    TEST_ASSERT_NOT_EQUAL_UINT64(0, probe.ev.task_id);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_QUIT_SPAWNED_CHILD,
                          probe.quit_verdict);
    /* Abandonment fails the run (rule 9) — and nothing past the breakpoint
     * ever ran: `total = await h` never returns, so `print(total)` is
     * unreached and stdout is empty. */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("", out);
    free(src);
}

/* A line past the end of every module has no position row: say so rather than
 * patch the nearest thing. */
static void
test_debug_break_set_reports_a_missing_line(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    probe_t probe = {.marker = "x = x + 1"};
    probe.want_line = 100000;
    velo_lang_debug_hooks_t hooks = {
        .arm = probe_arm, .poll = NULL, .ctx = &probe};
    velo_lang_debug_attach(&hooks);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_NO_LINE, probe.set_rc);
    velo_lang_debug_detach();
    free(src);
}

/* A breakpoint may only be set through a session — nothing patches bytecode
 * behind the debugger's back. */
static void
test_debug_break_set_needs_a_session(void)
{
    TEST_ASSERT_FALSE(velo_lang_debug_attached());
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_NO_SESSION,
                          velo_lang_debug_break_set(NULL, NULL, 1, NULL));
}

static velo_task_status_t
foreign_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        tl_velo_task_info = &velo__task_info;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/*
 * Identity by run_fn is the whole of the "is this debuggable" test, and its
 * NEGATIVE half is the one that matters: a C task, a shell task or an emitted
 * native task must answer NULL rather than be misread as a VM task — a
 * container-of on the wrong struct would hand a debugger a vm_state at the
 * wrong offset. (The positive half is asserted at a real stop, in the pause
 * case above, where nframes is a number only a live VM state can supply.)
 */
static void
test_debug_vm_state_of_answers_only_for_a_vm_task(void)
{
    TEST_ASSERT_NULL(velo_lang_debug_vm_state_of(NULL));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_debug_vm_nframes(NULL));
    velo_task_header_t *foreign = velo_task_create('X', foreign_run);
    TEST_ASSERT_NOT_NULL(foreign);
    TEST_ASSERT_NULL(velo_lang_debug_vm_state_of(foreign));
    velo_task_destroy(foreign);
}

/* The target SET is bounded, and an empty one is the entry task rather than
 * "every task" (DEC-D0-SCOPE). */
static void
test_debug_targets_set_is_bounded(void)
{
    uint64_t ids[VELO_LANG_DEBUG_MAX_TARGETS + 1] = {0};
    TEST_ASSERT_TRUE(velo_lang_debug_targets_set(ids, 1));
    TEST_ASSERT_TRUE(
        velo_lang_debug_targets_set(ids, VELO_LANG_DEBUG_MAX_TARGETS));
    TEST_ASSERT_FALSE(
        velo_lang_debug_targets_set(ids, VELO_LANG_DEBUG_MAX_TARGETS + 1));
    TEST_ASSERT_TRUE(velo_lang_debug_targets_set(NULL, 0));
}

/* Assert stop @p k landed on the line holding @p marker, at depth @p depth,
 * for reason @p reason. The line is resolved from the source, never hardcoded,
 * exactly as the breakpoint's is. */
static void
assert_stop(const step_probe_t *p, const char *src, int k, const char *marker,
            int depth, velo_lang_debug_stop_reason_t reason)
{
    TEST_ASSERT_GREATER_THAN_INT(k, p->nstops);
    uint32_t want = line_containing(src, marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, want);
    TEST_ASSERT_EQUAL_UINT32(want, p->lines[k]);
    TEST_ASSERT_EQUAL_INT(depth, p->frames[k]);
    TEST_ASSERT_EQUAL_INT((int)reason, (int)p->reasons[k]);
}

/*
 * STEP INTO, the slice's own acceptance: from a stop, each step lands on the
 * next STATEMENT — the next position-table row — wherever that is. Into the
 * callee (depth 2), through it, and back out to the caller's next statement
 * when the callee returns.
 *
 * The output equality is the load-bearing half, exactly as it is for the
 * breakpoint case: a step patches EVERY statement of the program, so a patch
 * that stopped correctly but lost the instruction it displaced would rewrite
 * what the program computes at every line rather than at one.
 */
static void
test_debug_step_into_walks_statement_by_statement_through_a_call(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    step_probe_t p = {
        .marker = "a: int = 20",
        .nsteps_wanted = 4,
        .kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO}};
    char stepped[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_stepped(src, &p, stepped, sizeof stepped));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(5, p.nstops);
    assert_stop(&p, src, 0, "a: int = 20", 1, VELO_LANG_DEBUG_STOP_BREAKPOINT);
    assert_stop(&p, src, 1, "b: int = twice(a)", 1, VELO_LANG_DEBUG_STOP_STEP);
    /* INTO the callee: a NEW frame, which is the whole difference from OVER. */
    assert_stop(&p, src, 2, "t: int = n * 2", 2, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 3, "return t", 2, VELO_LANG_DEBUG_STOP_STEP);
    /* THE RETURN BOUNDARY: the next statement after a returning frame is the
     * CALLER's, one level shallower. Nothing special is done to make that
     * happen — it is what "the next position row" means. */
    assert_stop(&p, src, 4, "print(b)", 1, VELO_LANG_DEBUG_STOP_STEP);

    /* Sites are armed by the FIRST step, not by attaching. */
    TEST_ASSERT_EQUAL_size_t(0, p.sites_before_step);
    /* Six statement rows in this fixture, minus the one the breakpoint already
     * owns: arming must SKIP an already-patched site, or it would save
     * VELO_OP_BREAK as that site's "original" and lose it for good. */
    TEST_ASSERT_EQUAL_size_t(5, p.sites_armed);
    TEST_ASSERT_TRUE(p.pending_after_step);
    /* And the stop CONSUMED it, so a following `continue` is a continue. */
    TEST_ASSERT_FALSE(p.pending_at_stop);
    TEST_ASSERT_EQUAL_STRING(plain, stepped);
    TEST_ASSERT_EQUAL_STRING("40\n", stepped);
    free(src);
}

/*
 * STEP OVER runs a call through: the same four commands that walked into
 * `twice` above stay at depth 1 and reach the entry task's `return` instead.
 * The predicate is the only difference, which is what "over and out reduce to a
 * frame-count comparison" means.
 */
static void
test_debug_step_over_runs_a_call_through(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {.marker = "a: int = 20",
                      .nsteps_wanted = 3,
                      .kinds = {VELO_LANG_DEBUG_STEP_OVER,
                                VELO_LANG_DEBUG_STEP_OVER,
                                VELO_LANG_DEBUG_STEP_OVER}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(4, p.nstops);
    assert_stop(&p, src, 0, "a: int = 20", 1, VELO_LANG_DEBUG_STOP_BREAKPOINT);
    assert_stop(&p, src, 1, "b: int = twice(a)", 1, VELO_LANG_DEBUG_STOP_STEP);
    /* NOT `t: int = n * 2` — the call ran to completion inside this step. */
    assert_stop(&p, src, 2, "print(b)", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 3, "return b", 1, VELO_LANG_DEBUG_STOP_STEP);
    TEST_ASSERT_EQUAL_STRING("40\n", out);
    free(src);
}

/*
 * STEP OUT from inside the callee lands in the CALLER, skipping the rest of the
 * callee's statements. Two INTOs to get there; the third command is the one
 * under test.
 */
static void
test_debug_step_out_returns_to_the_caller(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {.marker = "a: int = 20",
                      .nsteps_wanted = 3,
                      .kinds = {VELO_LANG_DEBUG_STEP_INTO,
                                VELO_LANG_DEBUG_STEP_INTO,
                                VELO_LANG_DEBUG_STEP_OUT}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(4, p.nstops);
    assert_stop(&p, src, 2, "t: int = n * 2", 2, VELO_LANG_DEBUG_STOP_STEP);
    /* `return t` is at depth 2 and is SKIPPED — an OUT wants strictly
     * shallower, which is what tells it from an OVER at the same site. */
    assert_stop(&p, src, 3, "print(b)", 1, VELO_LANG_DEBUG_STOP_STEP);
    TEST_ASSERT_EQUAL_STRING("40\n", out);
    free(src);
}

/*
 * STEP OUT AT THE ENTRY DEPTH NEVER LANDS, and the program finishes normally.
 * There is no frame shallower than the entry task's body, so the predicate is
 * unsatisfiable — the honest outcome is "the program ran to its end", not a
 * hang and not a fabricated stop. Recorded because a debugger will do this by
 * accident, and because it is the one step command that cannot complete.
 */
static void
test_debug_step_out_of_the_entry_frame_runs_to_completion(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {.marker = "a: int = 20",
                      .nsteps_wanted = 1,
                      .kinds = {VELO_LANG_DEBUG_STEP_OUT}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(1, p.nstops); /* the breakpoint, and nothing after */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_STEP_OK, p.step_rc[0]);
    TEST_ASSERT_EQUAL_STRING("40\n", out);
    free(src);
}

/*
 * A STATEMENT CAN OWN MORE THAN ONE POSITION ROW, and stepping shows it.
 * MEASURED, and pinned rather than filtered: an `if`/`else` emits its
 * jump-over-the-else at the `if`'s own restored position, so stepping the taken
 * branch visits that line again on the way out. A same-line filter would tidy
 * this away — and would also swallow the second iteration of a loop, which is a
 * stop a user very much wants.
 */
static void
test_debug_step_revisits_a_line_that_owns_two_position_rows(void)
{
    char *src = velo_case("debug", "step_through_a_branch");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {
        .marker = "mut n: int = 1",
        .nsteps_wanted = 4,
        .kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(5, p.nstops);
    assert_stop(&p, src, 1, "if n > 0:", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 2, "n = n + 1", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 3, "if n > 0:", 1, VELO_LANG_DEBUG_STOP_STEP);
    /* The `else` arm never ran, so nothing in it is visited. */
    assert_stop(&p, src, 4, "print(n)", 1, VELO_LANG_DEBUG_STOP_STEP);
    TEST_ASSERT_EQUAL_STRING("2\n", out);
    free(src);
}

/*
 * A STEP PASSING THROUGH A NO-PARK CONTEXT IS NOT COUNTED, and this is why the
 * counter needed the breakpoint/step distinction at all. Stepping over
 * `print(p)` walks a `__str__` sub-VM, which calls an ordinary task whose
 * statements ARE patched — the belt refuses every one of those stops. Counting
 * them would bury the one thing
 * @ref velo_lang_debug_unpausable_hits answers ("the breakpoint you set was
 * reached somewhere nothing can stop") under hits nobody asked for: a single
 * `print` of a struct produces them.
 *
 * The step still completes, at the next statement that CAN stop.
 */
static void
test_debug_a_step_through_a_no_park_context_is_not_counted(void)
{
    char *src = velo_case("debug", "helper_called_from_dunder");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {
        .marker = "p: Point = Point(1)",
        .nsteps_wanted = 2,
        .kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(3, p.nstops);
    assert_stop(&p, src, 1, "print(p)", 1, VELO_LANG_DEBUG_STOP_STEP);
    /* Through the dunder and out the other side — `return \"Point\"` inside
     * `tag()` was reached and refused, not stopped at. */
    assert_stop(&p, src, 2, "return 7", 1, VELO_LANG_DEBUG_STOP_STEP);
    TEST_ASSERT_EQUAL_UINT64(0, velo_lang_debug_unpausable_hits());
    TEST_ASSERT_EQUAL_STRING("Point\n", out);
    free(src);
}

/*
 * A STEP over a generator pull shows only the consumer's frames: a step walks
 * the `for` header and the loop body, never a statement of the generator or
 * of a helper above its floor (those are refused, and a step does not count
 * them -- the dunder case's rule), and a suspended instance is a record, not a
 * frame, so no backtrace ever lists one.
 */
static void
test_debug_a_step_over_a_generator_pull_never_enters_the_generator(void)
{
    char *src = velo_case("debug", "helper_called_from_generator");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {
        .marker = "s: int = 0",
        .nsteps_wanted = 4,
        .kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(5, p.nstops);
    /* The loop header and body, twice -- every stop one frame deep: neither
     * `gen`'s statements nor `tag`'s (above the floor) are ever visited. */
    assert_stop(&p, src, 1, "for v in gen(2):", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 2, "s += v", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 3, "for v in gen(2):", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 4, "s += v", 1, VELO_LANG_DEBUG_STOP_STEP);
    TEST_ASSERT_EQUAL_UINT64(0, velo_lang_debug_unpausable_hits());
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    free(src);
}

/*
 * A BREAKPOINT SET AFTER A STEP ARMED THE SITES STILL STOPS — and when the step
 * lands on it, the stop reports BREAKPOINT.
 *
 * Two things at once, deliberately, because they are the same mechanism: once
 * stepping has patched every statement, a new breakpoint CANNOT own its
 * site — patching over the VELO_OP_BREAK would save the breakpoint itself as
 * "the original" and lose the instruction for good. It is recorded as a
 * shadowing row instead and recognised by SITE, so a breakpoint set after a
 * step behaves exactly like one set before. If that recognition were missing,
 * this stop would report STEP.
 */
static void
test_debug_a_breakpoint_set_after_a_step_still_wins_the_stop(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {.marker = "a: int = 20",
                      .late_marker = "b: int = twice(a)",
                      .nsteps_wanted = 1,
                      .kinds = {VELO_LANG_DEBUG_STEP_INTO}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.late_rc);
    TEST_ASSERT_EQUAL_INT(2, p.nstops);
    /* Both the step and the breakpoint want this instruction; there is one
     * stop, and the breakpoint names it. */
    assert_stop(&p, src, 1, "b: int = twice(a)", 1,
                VELO_LANG_DEBUG_STOP_BREAKPOINT);
    TEST_ASSERT_EQUAL_STRING("40\n", out);
    free(src);
}

/* A step is a RESUME with a landing condition, so it needs a session and a
 * stopped task — and the task the caller named, not whichever one is stopped.
 */
static void
test_debug_step_needs_a_session_and_a_stopped_task(void)
{
    TEST_ASSERT_FALSE(velo_lang_debug_attached());
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_STEP_NO_SESSION,
                          velo_lang_debug_step(1, VELO_LANG_DEBUG_STEP_INTO));
    velo_lang_debug_hooks_t hooks = {0};
    velo_lang_debug_attach(&hooks);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_STEP_NOT_STOPPED,
                          velo_lang_debug_step(1, VELO_LANG_DEBUG_STEP_INTO));
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_debug_step_site_count());
    TEST_ASSERT_FALSE(velo_lang_debug_step_pending());
    velo_lang_debug_detach();
}

/*
 * CLEARING A BREAKPOINT WHILE STEPPING IS ARMED MUST NOT DELETE THAT STATEMENT
 * FROM THE STEP WALK. Found by review and REPRODUCED before the fix: the step
 * arm skips a site because a breakpoint already holds it, so a
 * `break_clear_all` that simply restored the original left the statement
 * neither a breakpoint nor a step site — and, since arming is one-way, stepping
 * never visited it again. A loop body cleared this way ran three more times and
 * was stepped onto zero.
 *
 * That is the swallowed-stop class this whole mechanism refuses elsewhere,
 * arriving from the direction the "never un-patch" argument did not consider —
 * and it is the SAFE half of the un-patch problem, because the clear already
 * refuses while a task is stopped, so no recorded resume pc can be stranded.
 * The fix hands the site TO the step table, which the site count shows.
 */
static void
test_debug_clearing_a_breakpoint_keeps_its_statement_steppable(void)
{
    char *src = velo_case("debug", "step_after_clearing_a_breakpoint");
    TEST_ASSERT_NOT_NULL(src);
    step_probe_t p = {
        .marker = "i = i + 1",
        .clear_after_first_step = true,
        .nsteps_wanted = 7,
        .kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_stepped(src, &p, out, sizeof out));

    TEST_ASSERT_TRUE(p.cleared);
    /* ADOPTED, not restored: exactly one site more than the arm produced. */
    TEST_ASSERT_EQUAL_size_t(p.sites_armed + 1, p.sites_after_clear);
    TEST_ASSERT_EQUAL_INT(8, p.nstops);
    assert_stop(&p, src, 0, "i = i + 1", 1, VELO_LANG_DEBUG_STOP_BREAKPOINT);
    /* THE ASSERTIONS THAT FAIL WITHOUT THE FIX. The loop body is visited on
     * every iteration after the breakpoint on it was cleared — as a STEP now,
     * since no breakpoint is installed anywhere. (The `while` line owns two
     * rows, the condition test and the back-jump, which is why it appears
     * twice per turn — the same multi-row property the branch case pins.) */
    assert_stop(&p, src, 3, "i = i + 1", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 6, "i = i + 1", 1, VELO_LANG_DEBUG_STOP_STEP);
    assert_stop(&p, src, 1, "while i < 3:", 1, VELO_LANG_DEBUG_STOP_STEP);
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    free(src);
}

/* ------------------------------------------------- a frame's locals (slice 4)
 */

/* How many slots one snapshot may hold, and how many stops one locals case may
 * observe. Both are far past what the fixtures need; they only keep a runaway
 * from writing past the arrays (the same discipline STEP_PROBE_MAX_STOPS has).
 */
#define LOCALS_PROBE_MAX_SLOTS 24
#define LOCALS_PROBE_MAX_STOPS 8
#define LOCALS_PROBE_TEXT 32

/* One frame's whole slot table, read through the slice-4 accessors. Copied out
 * rather than pointed at, for the reason every other probe field is: the hooks
 * run inside a task dispatch, and nothing read there may outlive the stop. */
typedef struct {
    int nslots;
    char names[LOCALS_PROBE_MAX_SLOTS][LOCALS_PROBE_TEXT];
    bool anon[LOCALS_PROBE_MAX_SLOTS]; /* the accessor answered NULL */
    bool defined[LOCALS_PROBE_MAX_SLOTS];
    int type_kind[LOCALS_PROBE_MAX_SLOTS]; /* -1 = no static type recorded */
    char type_sname[LOCALS_PROBE_MAX_SLOTS][LOCALS_PROBE_TEXT]; /* struct */
    int val_kind[LOCALS_PROBE_MAX_SLOTS];
    int64_t ival[LOCALS_PROBE_MAX_SLOTS];
    double fval[LOCALS_PROBE_MAX_SLOTS];
    bool bval[LOCALS_PROBE_MAX_SLOTS];
    char sval[LOCALS_PROBE_MAX_SLOTS][LOCALS_PROBE_TEXT];
    size_t slen[LOCALS_PROBE_MAX_SLOTS];
} locals_snap_t;

typedef struct {
    const char *marker;             /* the statement the breakpoint lands on */
    uint32_t want_line;             /* resolved from the source */
    velo_lang_debug_break_t set_rc; /* what break_set answered */
    velo_lang_debug_step_kind_t kinds[LOCALS_PROBE_MAX_STOPS];
    int nsteps_wanted;

    int polls;
    int settle_from;
    int nstops;
    int nframes[LOCALS_PROBE_MAX_STOPS];
    uint32_t lines[LOCALS_PROBE_MAX_STOPS];
    locals_snap_t inner[LOCALS_PROBE_MAX_STOPS]; /* the stopping frame */
    locals_snap_t outer[LOCALS_PROBE_MAX_STOPS]; /* frame 0, the entry body */
    /* Read once, from the innermost frame of the FIRST stop, to pin that the
     * accessors answer neutrally rather than trapping off the ends. */
    int oob_count_high_frame;
    int oob_count_negative_frame;
    const char *oob_name_high_slot;
    bool oob_defined_high_slot;
    const velo_lang_type_t *oob_type_high_slot;
    int oob_kind_high_slot;
} locals_probe_t;

/* Copy frame @p frame's whole slot table out of @p vm. */
static void
snap_frame(const struct vm_state_s *vm, int frame, locals_snap_t *out)
{
    memset(out, 0, sizeof(*out));
    out->nslots = velo_lang_debug_frame_locals(vm, frame);
    if (out->nslots > LOCALS_PROBE_MAX_SLOTS) {
        out->nslots = LOCALS_PROBE_MAX_SLOTS;
    }
    for (int i = 0; i < out->nslots; i++) {
        uint32_t len = 0;
        const char *name = velo_lang_debug_local_name(vm, frame, i, &len);
        out->anon[i] = name == NULL;
        if (name != NULL && len < LOCALS_PROBE_TEXT) {
            memcpy(out->names[i], name, len);
            out->names[i][len] = '\0';
        }
        out->defined[i] = velo_lang_debug_local_defined(vm, frame, i);
        const velo_lang_type_t *t = velo_lang_debug_local_type(vm, frame, i);
        out->type_kind[i] = t != NULL ? (int)t->kind : -1;
        if (t != NULL && t->sdecl != NULL &&
            t->sdecl->text_len < LOCALS_PROBE_TEXT) {
            memcpy(out->type_sname[i], t->sdecl->text, t->sdecl->text_len);
        }
        out->val_kind[i] = (int)velo_lang_debug_local_kind(vm, frame, i);
        out->ival[i] = velo_lang_debug_local_int(vm, frame, i);
        out->fval[i] = velo_lang_debug_local_float(vm, frame, i);
        out->bval[i] = velo_lang_debug_local_bool(vm, frame, i);
        out->slen[i] = velo_lang_debug_local_str(vm, frame, i, out->sval[i],
                                                 LOCALS_PROBE_TEXT);
    }
}

/* The slot named @p name in @p s, or -1. Names are what a debugger indexes by;
 * a slot NUMBER would hardcode the compiler's allocation order and turn every
 * unrelated lowering change into a test edit. */
static int
snap_find(const locals_snap_t *s, const char *name)
{
    for (int i = 0; i < s->nslots; i++) {
        if (strcmp(s->names[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

/* Bind @p var to @p nm's slot in @p snap, failing the case when there is no
 * such local. The explicit `return` is not decoration: a bare
 * TEST_ASSERT_GREATER_OR_EQUAL_INT leaves the index unconstrained as far as
 * static analysis is concerned, and every use of it then reads as a possible
 * negative subscript (clang-analyzer-security.ArrayBound says so). */
#define SNAP_SLOT(var, snap, nm)                                               \
    int var = snap_find((snap), (nm));                                         \
    if ((var) < 0) {                                                           \
        TEST_FAIL_MESSAGE("no local named " nm);                               \
        return;                                                                \
    }

static void
locals_probe_arm(const velo_lang_program_t *program, void *ctx)
{
    locals_probe_t *p = (locals_probe_t *)ctx;
    p->set_rc = velo_lang_debug_break_set(program, NULL, p->want_line, NULL);
}

static bool
locals_probe_poll(void *ctx)
{
    locals_probe_t *p = (locals_probe_t *)ctx;
    if (++p->polls > 400) {
        velo_lang_debug_detach();
        return false;
    }
    velo_lang_debug_stop_t ev;
    if (velo_lang_debug_stopped(&ev)) {
        if (p->nstops >= LOCALS_PROBE_MAX_STOPS) {
            (void)velo_lang_debug_resume(ev.task_id);
            return true;
        }
        int k = p->nstops++;
        p->lines[k] = ev.line;
        velo_task_header_t *hdr = g_velo_task_registry[ev.task_id];
        struct vm_state_s *vm = velo_lang_debug_vm_state_of(hdr);
        int nf = velo_lang_debug_vm_nframes(vm);
        p->nframes[k] = nf;
        snap_frame(vm, nf - 1, &p->inner[k]);
        snap_frame(vm, 0, &p->outer[k]);
        if (k == 0) {
            /* Off the ends, once: a frame past the depth, a negative frame,
             * and a slot past the table. Recorded, never asserted in a hook. */
            p->oob_count_high_frame = velo_lang_debug_frame_locals(vm, nf);
            p->oob_count_negative_frame = velo_lang_debug_frame_locals(vm, -1);
            int past = p->inner[0].nslots;
            p->oob_name_high_slot =
                velo_lang_debug_local_name(vm, nf - 1, past, NULL);
            p->oob_defined_high_slot =
                velo_lang_debug_local_defined(vm, nf - 1, past);
            p->oob_type_high_slot =
                velo_lang_debug_local_type(vm, nf - 1, past);
            p->oob_kind_high_slot =
                (int)velo_lang_debug_local_kind(vm, nf - 1, past);
        }
        if (k < p->nsteps_wanted) {
            (void)velo_lang_debug_step(ev.task_id, p->kinds[k]);
        } else {
            (void)velo_lang_debug_resume(ev.task_id);
            p->settle_from = p->polls;
        }
        return true;
    }
    if (p->settle_from > 0 && p->polls > p->settle_from + 20) {
        velo_lang_debug_detach();
        return false;
    }
    return true;
}

static velo_error_code_t
run_locals(const char *src, locals_probe_t *p, char *out, size_t out_sz)
{
    p->want_line = line_containing(src, p->marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, p->want_line);
    velo_lang_debug_hooks_t hooks = {
        .arm = locals_probe_arm, .poll = locals_probe_poll, .ctx = p};
    velo_lang_debug_attach(&hooks);
    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, cap, out, out_sz));
    velo_lang_debug_detach();
    return rc;
}

/* gitea #769: a retype BACK to an earlier kind rebinds the earlier row, so the
 * row that answers the name at a stop is the one bound LATEST before the pc,
 * not the one created last -- the created-last rule named the str row holding
 * "s" while the program's `v` was 3. Exactly one row answers `v`. */
void
test_debug_locals_retype_restore_names_the_rebound_row(void)
{
    char *src = velo_case("debug", "locals_retype_restore");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "print(v)"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    const locals_snap_t *s = &p.inner[0];
    int named = 0;
    for (int i = 0; i < s->nslots; i++) {
        if (strcmp(s->names[i], "v") == 0) {
            named++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, named);
    SNAP_SLOT(v, s, "v");
    TEST_ASSERT_TRUE(s->defined[v]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[v]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, s->val_kind[v]);
    TEST_ASSERT_EQUAL_INT64(3, s->ival[v]);
    free(src);
}

/* gitea #640: a comprehension's renamed binder (`k___C___<n>`, the parser's
 * hygiene rename, gitea #626) is listed under the name the programmer wrote.
 * No row of the stopped frame carries the joint, and the binder answers `k`. */
void
test_debug_locals_comprehension_binder_shows_the_source_name(void)
{
    char *src = velo_case("debug", "locals_comprehension_binder");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "print(kept)"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    const locals_snap_t *s = &p.inner[0];
    for (int i = 0; i < s->nslots; i++) {
        TEST_ASSERT_NULL_MESSAGE(strstr(s->names[i], "___"), s->names[i]);
    }
    SNAP_SLOT(k, s, "k");
    (void)k;
    SNAP_SLOT(kept, s, "kept");
    TEST_ASSERT_EQUAL_INT64(9, s->ival[kept]);
    free(src);
}

/* gitea #640 review: with a real `k` beside the binder, one `k` is listed and
 * it is the real one. */
void
test_debug_locals_comprehension_binder_hidden_by_real_local(void)
{
    char *src = velo_case("debug", "locals_comprehension_binder_shadowed");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "print(total)"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    const locals_snap_t *s = &p.inner[0];
    int named = 0;
    for (int i = 0; i < s->nslots; i++) {
        if (strcmp(s->names[i], "k") == 0) {
            named++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, named);
    SNAP_SLOT(k, s, "k");
    TEST_ASSERT_EQUAL_INT64(10, s->ival[k]);
    free(src);
}

/* gitea #769 review: a match capture at a parameter's class reuses the
 * parameter's row; the row's STORE site, not its implicit parameter binding,
 * decides which row answers `p` -- else the dead str capture row (an earlier
 * STORE) named `p` with no value while the live int 3 hid in the parameter's
 * row. */
void
test_debug_locals_capture_reusing_a_param_row_names_it(void)
{
    char *src = velo_case("debug", "locals_capture_reuses_param_row");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "print(p + 1)"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    const locals_snap_t *s = &p.inner[0];
    int named = 0;
    for (int i = 0; i < s->nslots; i++) {
        if (strcmp(s->names[i], "p") == 0) {
            named++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, named);
    SNAP_SLOT(pv, s, "p");
    TEST_ASSERT_TRUE(s->defined[pv]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[pv]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, s->val_kind[pv]);
    TEST_ASSERT_EQUAL_INT64(3, s->ival[pv]);
    free(src);
}

/* gitea #777: the static type label of a REUSED row follows the binding site
 * of its latest store. `v` shares one struct row across Circle, Sq and Circle
 * again (a str binding between gets its own row); the row's own type is the
 * first binding's (Circle), which labelled the Sq stop wrongly. */
static void
check_reused_row_type(const char *marker, const char *want)
{
    char *src = velo_case("debug", "locals_reused_row_static_type");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = marker};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    const locals_snap_t *s = &p.inner[0];
    int named = 0;
    for (int i = 0; i < s->nslots; i++) {
        if (strcmp(s->names[i], "v") == 0) {
            named++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, named);
    SNAP_SLOT(v, s, "v");
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRUCT, s->type_kind[v]);
    TEST_ASSERT_EQUAL_STRING(want, s->type_sname[v]);
    free(src);
}

void
test_debug_a_reused_rows_type_label_follows_its_latest_store(void)
{
    check_reused_row_type("print(v.s)", "Sq");
    check_reused_row_type("print(v.r + 1)", "Circle");
}

/* THE SLICE'S OWN ACCEPTANCE, end to end: a task pauses, and every kind of
 * local it has declared so far is named, typed and readable — while the one
 * declared BELOW the stop is not yet defined. */
void
test_debug_locals_of_a_stopped_frame_are_named_typed_and_readable(void)
{
    char *src = velo_case("debug", "locals_of_a_frame");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "print(total + sum)"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    /* main -> inspect: the stop is in the CALLEE, one frame deep. */
    TEST_ASSERT_EQUAL_INT(2, p.nframes[0]);
    const locals_snap_t *s = &p.inner[0];

    /* A PARAMETER is slot 0 and is defined from the frame's first
     * instruction — the case the `pc >= first_defined_at` comparison gets
     * wrong if it is written with a strict `>`. */
    SNAP_SLOT(seed, s, "seed");
    TEST_ASSERT_EQUAL_INT(0, seed); /* a parameter is slot 0 */
    TEST_ASSERT_TRUE(s->defined[seed]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[seed]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, s->val_kind[seed]);
    TEST_ASSERT_EQUAL_INT64(41, s->ival[seed]);

    /* One row per scalar shape: annotated int, float, bool, str, and an
     * INFERRED binding (`total = n * 2`), whose type comes from the
     * initializer because the checker stamps no type on a new assign target. */
    SNAP_SLOT(n, s, "n");
    TEST_ASSERT_TRUE(s->defined[n]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[n]);
    TEST_ASSERT_EQUAL_INT64(42, s->ival[n]);

    SNAP_SLOT(f, s, "f");
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, s->type_kind[f]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, s->val_kind[f]);
    TEST_ASSERT_EQUAL_FLOAT(0.5f, (float)s->fval[f]);

    /* THE ANNOTATION WINS OVER THE INITIALIZER. `widened: float = 3` records
     * an INT on its initializer and a FLOAT on its annotation; reading the
     * initializer first would report the local as an int, which is the one
     * ordering the two sources can disagree about. The runtime tag agrees with
     * the annotation because the checker's implicit int->float widening has
     * already converted the value. */
    SNAP_SLOT(widened, s, "widened");
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, s->type_kind[widened]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, s->val_kind[widened]);
    TEST_ASSERT_EQUAL_FLOAT(3.0f, (float)s->fval[widened]);

    SNAP_SLOT(flag, s, "flag");
    TEST_ASSERT_EQUAL_INT(VELO_LT_BOOL, s->type_kind[flag]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, s->val_kind[flag]);
    TEST_ASSERT_TRUE(s->bval[flag]);

    SNAP_SLOT(label, s, "label");
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, s->type_kind[label]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRING, s->val_kind[label]);
    TEST_ASSERT_EQUAL_size_t(2, s->slen[label]);
    TEST_ASSERT_EQUAL_STRING("hi", s->sval[label]);

    SNAP_SLOT(total, s, "total");
    TEST_ASSERT_TRUE(s->defined[total]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[total]);
    TEST_ASSERT_EQUAL_INT64(84, s->ival[total]);

    /* A LOOP VARIABLE: its name lives in the FOR node itself, so its type is
     * the one place the checker had to be taught to record one. It holds the
     * LAST element, the loop having finished before this statement. */
    SNAP_SLOT(step, s, "step");
    TEST_ASSERT_TRUE(s->defined[step]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[step]);
    TEST_ASSERT_EQUAL_INT64(2, s->ival[step]);

    SNAP_SLOT(sum, s, "sum");
    TEST_ASSERT_EQUAL_INT64(3, s->ival[sum]);

    /* THE POINT OF `first_defined_at`. `later` is declared BELOW the stop, so
     * its slot exists and reads None — the whole flat-table problem — and the
     * row's pc is what tells a debugger not to show it. Its STATIC type is
     * known even so, which is the divergence the two columns exist to
     * express. */
    SNAP_SLOT(later, s, "later");
    TEST_ASSERT_FALSE(s->defined[later]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, s->type_kind[later]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, s->val_kind[later]);

    /* A COMPILER TEMPORARY is a row like any other and answers a NULL name —
     * NOT an empty slice, which a debugger would print as a nameless variable.
     * The chain `0 < n + 0 < 100` allocates one for its computed middle
     * operand, so the table is wider than the names. */
    int anon = 0;
    for (int i = 0; i < s->nslots; i++) {
        if (s->anon[i]) {
            anon++;
        } else {
            TEST_ASSERT_TRUE(s->names[i][0] != '\0');
        }
    }
    TEST_ASSERT_GREATER_THAN_INT(0, anon);

    /* Off the ends: neutral answers, never a trap. */
    TEST_ASSERT_EQUAL_INT(0, p.oob_count_high_frame);
    TEST_ASSERT_EQUAL_INT(0, p.oob_count_negative_frame);
    TEST_ASSERT_NULL(p.oob_name_high_slot);
    TEST_ASSERT_FALSE(p.oob_defined_high_slot);
    TEST_ASSERT_NULL(p.oob_type_high_slot);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.oob_kind_high_slot);

    TEST_ASSERT_EQUAL_STRING("87\n", out);
    free(src);
}

/* A CALLER'S PENDING BINDING IS NOT DEFINED WHILE THE CALLEE RUNS. `a: int =
 * pick(7)`'s slot is created at its STORE, which is after the CALL — so the
 * outer frame's resume pc is BELOW the row's pc and the local reads correctly
 * as not-yet-bound. That is the whole reason `defined` compares against the
 * FRAME's pc rather than the stop's. */
void
test_debug_a_callers_pending_binding_is_not_yet_defined(void)
{
    char *src = velo_case("debug", "locals_in_a_generic_clone");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "    kept: T = v"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    TEST_ASSERT_EQUAL_INT(2, p.nframes[0]);
    const locals_snap_t *caller = &p.outer[0];
    SNAP_SLOT(a, caller, "a");
    TEST_ASSERT_FALSE(caller->defined[a]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, caller->type_kind[a]);
    free(src);
}

/* EACH MONOMORPHIZED CLONE CARRIES ITS OWN TABLE. One `[T]` body compiles once
 * per instantiation, into its own chunk — so the int clone's `v` is an int and
 * the float clone's is a float, from one line of source. A breakpoint resolves
 * to ONE chunk, so the two clones are reached by STEPPING (which patches every
 * statement of every function, both clones included). */
void
test_debug_each_generic_clone_carries_its_own_locals_table(void)
{
    char *src = velo_case("debug", "locals_in_a_generic_clone");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {
        .marker = "    a: int = pick(7, None)",
        .nsteps_wanted = 4,
        .kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO,
                  VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_INTO}};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(5, p.nstops);

    /* Stop 1 is the breakpoint in `main`; stop 2 is inside the INT clone. */
    TEST_ASSERT_EQUAL_INT(1, p.nframes[0]);
    TEST_ASSERT_EQUAL_INT(2, p.nframes[1]);
    SNAP_SLOT(vi, &p.inner[1], "v");
    /* A PARAMETER IS IN SCOPE AT THE BODY'S FIRST INSTRUCTION. This stop is
     * that instruction, so the frame's pc has moved past nothing — and `seen`
     * was passed None, so neither the pc term nor the "the slot holds a value"
     * term can carry it. It is the one shape that isolates the row's "0 = bound
     * by the caller" category; `v` alone would pass on its value. */
    SNAP_SLOT(seen, &p.inner[1], "seen");
    TEST_ASSERT_TRUE(p.inner[1].defined[seen]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.inner[1].val_kind[seen]);
    TEST_ASSERT_TRUE(p.inner[1].defined[vi]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, p.inner[1].type_kind[vi]);
    TEST_ASSERT_EQUAL_INT64(7, p.inner[1].ival[vi]);

    /* Stop 5 is inside the FLOAT clone — the same source line, a different
     * chunk, a different recorded type. A shared table would report int here.
     */
    TEST_ASSERT_EQUAL_INT(2, p.nframes[4]);
    SNAP_SLOT(vf, &p.inner[4], "v");
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, p.inner[4].type_kind[vf]);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, (float)p.inner[4].fval[vf]);

    /* The two stops are the SAME source line, which is what makes the point:
     * only the per-chunk table can tell them apart. */
    TEST_ASSERT_EQUAL_UINT32(p.lines[1], p.lines[4]);
    free(src);
}

/* A LOCAL BECOMES DEFINED AS EXECUTION REACHES IT, which one program stopped
 * at two positions is the only way to show. Stepping from the stop above onto
 * the `return later` line flips `later` from unbound to 99. */
void
test_debug_a_local_becomes_defined_as_execution_reaches_it(void)
{
    char *src = velo_case("debug", "locals_of_a_frame");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "    later: int = 99",
                        .nsteps_wanted = 1,
                        .kinds = {VELO_LANG_DEBUG_STEP_INTO}};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(2, p.nstops);
    SNAP_SLOT(before, &p.inner[0], "later");
    SNAP_SLOT(after, &p.inner[1], "later");
    TEST_ASSERT_FALSE(p.inner[0].defined[before]);
    TEST_ASSERT_TRUE(p.inner[1].defined[after]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.inner[0].val_kind[before]);
    TEST_ASSERT_EQUAL_INT64(99, p.inner[1].ival[after]);
    free(src);
}

/* THE ACCESSORS ANSWER FOR A NON-VM STATE AT ALL, which every caller reaches
 * through velo_lang_debug_vm_state_of — and that returns NULL for a C task. A
 * NULL here must be an empty frame stack, not a dereference. */
void
test_debug_locals_of_a_null_vm_are_empty(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_lang_debug_frame_locals(NULL, 0));
    TEST_ASSERT_NULL(velo_lang_debug_local_name(NULL, 0, 0, NULL));
    TEST_ASSERT_FALSE(velo_lang_debug_local_defined(NULL, 0, 0));
    TEST_ASSERT_NULL(velo_lang_debug_local_type(NULL, 0, 0));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE,
                          velo_lang_debug_local_kind(NULL, 0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_lang_debug_local_int(NULL, 0, 0));
    TEST_ASSERT_EQUAL_FLOAT(0.0f,
                            (float)velo_lang_debug_local_float(NULL, 0, 0));
    TEST_ASSERT_FALSE(velo_lang_debug_local_bool(NULL, 0, 0));
    char buf[8] = "junk";
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_debug_local_str(NULL, 0, 0, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("", buf);
    /* A zero-sized destination is legal and writes nothing. */
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_debug_local_str(NULL, 0, 0, NULL, 0));
}

/* A LOCAL BOUND INSIDE A LOOP BODY STAYS DEFINED ACROSS THE BACK EDGE. Its row
 * sits ABOVE the body's top, so on the second turn the frame's pc is BELOW it
 * and a pc-only visibility test reports "not yet defined" for a slot holding
 * the previous iteration's value (measured: `defined 0` beside a value of 10,
 * then 20). "A variable assigned in a loop, inspected on the next iteration" is
 * one of the commonest things a debugger is pointed at, so the answer is about
 * the SLOT — a non-None slot was written by a STORE — and not about the control
 * flow that reached it. */
void
test_debug_a_local_bound_in_a_loop_stays_defined_across_the_back_edge(void)
{
    char *src = velo_case("debug", "locals_across_a_loop_back_edge");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "        acc = acc + i"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(3, p.nstops);

    /* Turn one: never reached, so genuinely unbound — the row's pc is still
     * doing its job, and this half fails if the fix is a blanket `true`. */
    SNAP_SLOT(first, &p.inner[0], "inner");
    TEST_ASSERT_FALSE(p.inner[0].defined[first]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.inner[0].val_kind[first]);

    /* Turns two and three: bound, with the PREVIOUS turn's value. */
    SNAP_SLOT(second, &p.inner[1], "inner");
    TEST_ASSERT_TRUE(p.inner[1].defined[second]);
    TEST_ASSERT_EQUAL_INT64(10, p.inner[1].ival[second]);
    SNAP_SLOT(third, &p.inner[2], "inner");
    TEST_ASSERT_TRUE(p.inner[2].defined[third]);
    TEST_ASSERT_EQUAL_INT64(20, p.inner[2].ival[third]);

    /* The loop variable itself is bound on every turn, back edge or not. */
    SNAP_SLOT(i2, &p.inner[1], "i");
    TEST_ASSERT_TRUE(p.inner[1].defined[i2]);
    TEST_ASSERT_EQUAL_INT64(2, p.inner[1].ival[i2]);

    TEST_ASSERT_EQUAL_STRING("66\n", out);
    free(src);
}

/* A LOCAL BOUND TO None INSIDE A LOOP BODY IS DEFINED ON THE NEXT TURN (gitea
 * #72 S3c, DEC-72-R4 (a)). The back-edge term asks the frame's WRITTEN bitmap,
 * which OP_STORE sets: a slot written WITH None was still written. The term it
 * replaced ("the slot is not None") answered false on turns two and three. The
 * kind is the value's, NONE, by the struct slot's null payload; a sum local's
 * is its cell's tag. */
void
test_debug_a_local_bound_to_none_in_a_loop_is_defined(void)
{
    char *src = velo_case("debug", "locals_none_bound_in_a_loop");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "        acc = acc + i"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(3, p.nstops);

    /* Turn one: never reached, so unbound. */
    SNAP_SLOT(first, &p.inner[0], "inner");
    TEST_ASSERT_FALSE(p.inner[0].defined[first]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.inner[0].val_kind[first]);

    /* Turns two and three: bound, to None. */
    SNAP_SLOT(second, &p.inner[1], "inner");
    TEST_ASSERT_TRUE(p.inner[1].defined[second]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.inner[1].val_kind[second]);
    SNAP_SLOT(third, &p.inner[2], "inner");
    TEST_ASSERT_TRUE(p.inner[2].defined[third]);

    /* A sum (CELL kind) local: the kind is the value's own tag, the one tag
     * read the debugger keeps (velo_lang_debug_local_kind's cell arm). */
    SNAP_SLOT(tree, &p.inner[0], "tree");
    TEST_ASSERT_TRUE(p.inner[0].defined[tree]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, p.inner[0].val_kind[tree]);

    TEST_ASSERT_EQUAL_STRING("9\n", out);
    free(src);
}

/* AN `@extern` HANDLE LOCAL READS AS EXTERN (gitea #752). Its static type
 * is the extern STRUCT (the row's type, which the debugger still reports),
 * but its slot is the bare HANDLE kind: the kind accessor answers by the
 * SLOT kind, so a handle is EXTERN -- before #752 it answered STRUCT, the
 * kind whose readers treat the payload as a velo struct -- and a NULL one is
 * None. PLANT: read t->kind instead of velo_lang_slot_kind_of_type(t) in
 * velo_lang_debug_local_kind (vm.c) -> `hit` reports STRUCT. */
void
test_debug_an_extern_handle_local_reads_as_extern(void)
{
#if defined(VELO_LANG_HAVE_FFI) && !defined(_WIN32)
    char *src = velo_case("debug", "locals_extern_handle");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "    if miss == None:"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    SNAP_SLOT(hit, &p.inner[0], "hit");
    TEST_ASSERT_TRUE(p.inner[0].defined[hit]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRUCT, p.inner[0].type_kind[hit]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_EXTERN, p.inner[0].val_kind[hit]);
    SNAP_SLOT(miss, &p.inner[0], "miss");
    TEST_ASSERT_TRUE(p.inner[0].defined[miss]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, p.inner[0].val_kind[miss]);
    TEST_ASSERT_EQUAL_STRING("6\n", out);
    free(src);
#else
    TEST_IGNORE_MESSAGE("needs libffi and libc by soname (POSIX)");
#endif
}

/* A NAME REBOUND AT ANOTHER KIND IS READ BY ITS VALUE (gitea #72 S3c review).
 * The VM accepts `s` bound as a str and then as an int in one function; the
 * slot's recorded type is the FIRST binding's, so reading the int slot by it
 * reported STRING and handed the int to the string reader (a segfault), and
 * `q` (a struct first) reported STRUCT with ival 0. local_define marks such a
 * row (`mixed_kinds`) and the kind takes the value's own tag. */
void
test_debug_a_local_rebound_at_another_kind_reads_its_value(void)
{
    char *src = velo_case("debug", "locals_rebound_at_another_kind");
    TEST_ASSERT_NOT_NULL(src);
    locals_probe_t p = {.marker = "    acc = acc + s + q"};
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_locals(src, &p, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    SNAP_SLOT(s, &p.inner[0], "s");
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, p.inner[0].val_kind[s]);
    TEST_ASSERT_EQUAL_INT64(5, p.inner[0].ival[s]);
    SNAP_SLOT(q, &p.inner[0], "q");
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, p.inner[0].val_kind[q]);
    TEST_ASSERT_EQUAL_INT64(7, p.inner[0].ival[q]);
    TEST_ASSERT_EQUAL_STRING("16\n", out);
    free(src);
}

/* ------------------------------------------------ the debug REPL (D2 s1) */

/*
 * THE VM ARM OF THE `debug` MODULE'S REPL ROWS, and the C surface under them.
 *
 * WHY THESE EXIST AT ALL, stated because a codegen-parity case looks like it
 * would cover them and cannot: DEC-D2-BINDING (c) makes every row an ordinary
 * `@native` whose two backends call ONE C core, so a shared WRONG answer is
 * invisible to parity by construction (the `bits`/`velo.version()` lesson). The
 * pin has to be an ABSOLUTE expectation, made once per backend — here for the
 * VM, and in tests/system/run_tests.py's byte-exact `velo --debug` transcripts
 * for the natively compiled `dbg` module.
 *
 * WHY THE ROWS ARE READ HERE RATHER THAN IN A test_debuglang.c OF THEIR OWN:
 * every one of them answers about a STOPPED TASK, and this file is where a
 * stopped task exists. A sibling file would have to reproduce the whole
 * attach/engine/controller topology to ask a single accessor anything but its
 * neutral answer — which is the same argument the file header already makes
 * for driving the real topology instead of the pieces.
 */

/** How many slots one D2 snapshot may hold; the fixtures use far fewer. */
#define D2_MAX_SLOTS 24
/** Bytes of a name or a string value one snapshot keeps. */
#define D2_TEXT_MAX 64

/** Frames one D2_MODE_FRAMES snapshot keeps (D2 slice 3). */
#define D2_MAX_FRAMES 8

typedef enum {
    D2_MODE_INSPECT, /**< read every row at the stop, then repl_continue(). */
    D2_MODE_KILL,    /**< quit_check() + kill_debuggee(), then poll to death. */
    /** Resume EVERY stop, so a breakpoint in a loop body gives a window in
        which the task is registered, running, and carries a stop event that has
        already been resumed — the one state in which the stopped-task shim's
        `is it stopped` term does work its registry lookup does not. */
    D2_MODE_LOOP,
    /** Walk a scripted sequence of step verbs through their ROWS (D2 slice 2),
        recording where each one landed. */
    D2_MODE_STEP,
    /** Read every frame's NAME and POSITION at a stop, exercise the selected-
        frame pair, then step OUT once so a SECOND stop can show the selection
        was cleared by the resume (D2 slice 3). */
    D2_MODE_FRAMES,
    /** Walk the nine ARRAY rows over a base block, two views of it and two
        float formats, plus the three refusals (D2 slice 4). */
    D2_MODE_ARRAY,
    /** Enumerate the debuggee's tasks through the slice-1 cursor, walk the six
        picker rows over the set, then install one target and resume so a
        SECOND breakpoint can say whether that task still stops (D2 slice 5). */
    D2_MODE_PICK
} d2_mode_t;

/** The locals D2_MODE_ARRAY inspects, in the order the case asserts them.
 * BY NAME, like every other snapshot here: a slot NUMBER would hardcode the
 * compiler's allocation order. */
#define D2_MAX_ARRAYS 6

/** What the nine array rows answered about ONE slot. A struct rather than nine
 * parallel arrays on the probe: the probe already sits at clang-tidy's padding
 * ceiling, and nine members that must be indexed in lockstep are nine chances
 * to assert about the wrong one. */
typedef struct {
    char dtype[D2_TEXT_MAX];    /**< through the VM's bytes arm. */
    char dtype_cg[D2_TEXT_MAX]; /**< …and through the C backend's symbol. */
    double min;
    double max;
    double mean;
    int64_t rc;
    int64_t count;
    int64_t nan_count;
    int64_t ndim;
    int64_t dims[2];
    int64_t dim_oob;      /**< an axis past the rank: 0, never a neighbour. */
    int64_t dtype_cg_len; /**< the cgstr's own length, beside its bytes. */
} d2_array_row_t;

/** How many step verbs one D2_MODE_STEP walk may issue. */
#define D2_MAX_STEPS 4

/** How many enumerated task rows a D2_MODE_PICK snapshot keeps. The fixture
 *  has three live tasks at its stop; the extra room is what turns "a fourth
 *  appeared" into a visible count rather than a silent truncation. */
#define D2_MAX_TASK_ROWS 6

/** What the picker rows answered at one stop (D2 slice 5). A struct for
 *  d2_array_row_t's reason: the probe sits at clang-tidy's padding ceiling, and
 *  members read in lockstep belong together rather than as parallel fields. */
typedef struct {
    /** The ENUMERATION, which is D0 slice 1's cursor reached through the same
        rows `modules/dbg/dbg.velo` calls — the "reuses the shipped cursor
        unchanged" claim, verified rather than asserted. */
    int64_t sched;
    int64_t rows;
    int64_t ids[D2_MAX_TASK_ROWS];
    int64_t states[D2_MAX_TASK_ROWS];
    int64_t stopped_id; /**< the stop event's task, to read the rows against. */
    int64_t child_id;   /**< the first enumerated id that is not it. */
    /** The SET, walked in the order a `target` line walks it. */
    int64_t set_rc;
    int64_t count_after_set;
    int64_t id_after_set;
    int64_t id_past_set; /**< targets_id(1) with one installed: 0. */
    int64_t set_zero_rc; /**< targets_set(0): the RANGE guard, not a session. */
    int64_t count_after_zero; /**< a refused set installs nothing. */
    int64_t default_rc;
    int64_t count_after_default; /**< 0, which MEANS the entry task. */
    int64_t set_final_rc; /**< the id left installed across the resume. */
    /** The SECOND stop: whether the set survived the resume, which is the
        contrast with the frame selection that every resume clears. */
    int64_t count_at_second;
    int64_t id_at_second;
    bool has_entry_before; /**< the default targets the entry task… */
    bool has_child_before; /**< …and only it. */
    bool has_child_after;
    bool has_entry_after;         /**< false: an explicit set REPLACES. */
    bool has_entry_after_default; /**< true again. */
} d2_pick_t;

/*
 * RECORDED, NEVER ASSERTED IN A HOOK — the rule this file's kill case learned
 * the hard way: a Unity failure longjmps out of a task dispatch and takes the
 * engine, its scheduler and its registry slot with it.
 */
typedef struct {
    const char *marker;
    /** A SECOND breakpoint site (D2 slice 5), reached by the ENTRY task after
        the first. Whether it stops is the picker's whole measurement. */
    const char *second_marker;
    d2_mode_t mode;
    uint32_t want_line;
    uint32_t second_line;

    /* the ARM hook: the pre-run point, where the REPL's first prompt lives */
    velo_lang_debug_break_t arm_break_rc; /* velo_lang_debug_break_at */
    uint32_t arm_break_line;
    velo_lang_debug_break_t second_break_rc;
    /** debuggee_scheduler() at the ARM hook: -1, because the controller has not
        been queued and no scheduler exists yet (D2 slice 5). */
    int64_t arm_sched;
    bool arm_alive; /* the debuggee is addressable before it runs */
    /** Install the CHILD rather than the entry task before resuming, so the
        second breakpoint is filtered instead of taken. The two runs of one
        case are what make either answer evidence (D2 slice 5). */
    bool pick_skip;

    /* the POLL hook */
    int polls;
    bool saw_stop;
    bool retired_on_dead_debuggee; /* the run ended via debuggee_alive() */
    bool alive_at_stop;
    bool vm_at_stop;          /* stopped_vm() != NULL while stopped */
    bool vm_matches_registry; /* …and it is the stopped task's own */
    bool vm_when_running;     /* stopped_vm() after the resume: must be false */
    velo_lang_debug_quit_t quit_verdict;
    bool kill_accepted;
    /* THE SELECTED-FRAME SETTER's THREE VERDICTS (D2 slice 3), parked HERE
     * rather than beside the rest of the frame block far below. This struct
     * sits at clang-tidy's padding ceiling — the Padding check is a gating
     * error here (.clang-tidy's WarningsAsErrors) — and there is a THREE-BYTE
     * HOLE between `kill_accepted` and `stops` that exactly fits them, where
     * any other placement costs five bytes and trips the gate. Measured, both
     * ways. `set_frame(0)` at a multi-frame stop, then the two refusals. */
    bool sel_set_ok;
    bool sel_set_neg;
    bool sel_set_past;
    int stops; /* stops observed (LOOP mode expects several) */

    /* the `debug` module's rows, read exactly as modules/dbg/dbg.velo reads
       them — through the shims, never through vmdebug.h directly */
    bool row_attached;
    bool row_stopped;
    int64_t row_task_id;
    int64_t row_line;
    int64_t row_col;
    int64_t row_nframes;
    int64_t row_reason;
    char row_path[D2_TEXT_MAX];
    int64_t row_break_bad;    /* break_set("not a line") */
    int64_t row_break_absent; /* break_set on a line past the file */
    int64_t row_break_count;
    int64_t row_str_cap;
    int64_t row_unpausable;
    int64_t row_frame_locals;
    char row_names[D2_MAX_SLOTS][D2_TEXT_MAX];
    bool row_defined[D2_MAX_SLOTS];
    int64_t row_kinds[D2_MAX_SLOTS];
    int64_t row_ints[D2_MAX_SLOTS];
    char row_strs[D2_MAX_SLOTS][D2_TEXT_MAX];
    /* THE ONE SLOT WHOSE STRING IS LONGER THAN THE CAP, and the two bytes
       either side of the boundary. Recorded here rather than asserted against a
       literal, because the property is a RELATION — the cap the row reports has
       to be the cap the byte accessor enforces — and comparing the macro to a
       function that returns the same macro pins nothing at all (review). */
    int long_slot;
    int64_t long_full;
    int64_t long_at_last;
    int64_t long_at_cap;
    int64_t row_repl_quit;
    int repl_take_after_quit;
    int64_t row_repl_continue;
    int repl_take_after_continue;

    /* --- the step rows (D2 slice 2) ------------------------------------- */
    /** A step issued from the ARM hook, i.e. at the pre-run prompt: a session
        is attached and nothing is stopped, so the row must REFUSE and latch
        nothing. Recorded for every mode — it costs a call and proves the row is
        inert before the program runs. */
    int64_t arm_step_rc;
    int arm_step_take;
    /** The scripted sequence, one verb per stop. */
    velo_lang_debug_step_kind_t step_kinds[D2_MAX_STEPS];
    int nsteps_wanted;
    int nsteps;
    int64_t step_rc[D2_MAX_STEPS];
    int step_take[D2_MAX_STEPS];
    /** Where each stop was, read through the ROWS — one more than the number of
        steps, since the first stop is the breakpoint that started the walk. */
    int nstops_seen;
    int64_t stop_line_at[D2_MAX_STEPS + 1];
    int64_t stop_frames_at[D2_MAX_STEPS + 1];
    int64_t stop_reason_at[D2_MAX_STEPS + 1];

    /* --- the frame rows (D2 slice 3) ------------------------------------
     *
     * GROUPED BY WIDTH — the char arrays (each a multiple of 8 bytes), then the
     * int64s, then the bools — rather than by topic. This struct is already
     * near clang-tidy's padding ceiling, and a `bool` between two `int64_t`s
     * costs 7 bytes every time (the first spelling of this block put three
     * there and tripped the gate). */
    /** One row per frame of the FIRST stop, read exactly as `bt` reads them. */
    char frame_names[D2_MAX_FRAMES][D2_TEXT_MAX];
    /** Frame 0's name through the C BACKEND's symbol — the `velo_cgstr` arm of
        the same row, minted in a real arena. Recorded beside the VM's bytes so
        the two representations can be compared rather than assumed equal. */
    char frame_name_cg[D2_TEXT_MAX];
    /** The innermost frame's name at the SECOND stop (see sel_after_resume). */
    char name_after_resume[D2_TEXT_MAX];
    int64_t frame_lines[D2_MAX_FRAMES];
    int64_t frame_cols[D2_MAX_FRAMES];
    int64_t frame_path_lens[D2_MAX_FRAMES];
    int64_t frame_name_cg_len;
    /** The name and line of a frame that does not exist: empty and 0, never a
        neighbour's. */
    int64_t frame_name_len_oob;
    int64_t frame_line_oob;
    /** The selected-frame pair, in the order a session uses it. */
    int64_t sel_default;   /**< frame() before anything selects. */
    int64_t sel_after_set; /**< frame() after set_frame(0). */
    int64_t sel_after_bad; /**< frame() after two refusals: unmoved. */
    /** The SECOND stop, reached by a step OUT from the first: the selection
        must be gone, so frame() reports the new innermost frame. */
    int64_t sel_after_resume;
    int64_t nframes_after_resume;
    int64_t line_after_resume;

    /* --- the array rows (D2 slice 4) ------------------------------------ */
    /** One row per name in `d2_array_names`, same order. */
    d2_array_row_t arrays[D2_MAX_ARRAYS];
    /** The three refusals: a slot that is not an Array, one whose binding the
        frame has not reached, and an index past the frame's slot table. */
    int64_t arr_rc_not_array;
    int64_t arr_rc_unbound;
    int64_t arr_rc_no_slot;
    /** The columns read AFTER a refusal, which is the latch's whole safety
        property: an emptied latch must not serve the previous request's
        numbers as this one's. */
    int64_t arr_count_after_refusal;
    int64_t arr_ndim_after_refusal;
    int64_t arr_dtype_len_after_refusal;
    double arr_min_after_refusal;

    /* --- the picker rows (D2 slice 5) -----------------------------------
     *
     * ONLY THE AGGREGATE LIVES HERE. Its five scalar companions are placed up
     * in the blocks their WIDTHS belong to rather than beside it, which is the
     * rule this struct already carries twice (the selected-frame verdicts, the
     * frame block's "grouped by width, not by topic"): the Padding check is a
     * gating error, and a pointer, a uint32, an enum, an int64 and a bool
     * appended in topic order cost 10 bytes of holes and tripped it. Measured,
     * both ways. */
    d2_pick_t pick;
} d2_probe_t;

/* Copy a borrowed name slice into a fixed buffer, the way a caller of the
 * bytes arm must. */
static void
d2_copy_bytes(char *dst, size_t dstsz, const char *bytes, size_t len)
{
    if (bytes == NULL || len > dstsz - 1) {
        len = bytes == NULL ? 0 : dstsz - 1;
    }
    if (bytes != NULL && len > 0) {
        memcpy(dst, bytes, len);
    }
    dst[len] = '\0';
}

/* Index of the slot named @p name in the snapshot, or -1. Names are what a
 * debugger indexes by; a slot NUMBER would hardcode the compiler's allocation
 * order and turn every unrelated lowering change into a test edit. */
static int
d2_slot(const d2_probe_t *p, const char *name)
{
    for (int64_t i = 0; i < p->row_frame_locals && i < D2_MAX_SLOTS; i++) {
        if (strcmp(p->row_names[i], name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Assemble `n` bytes into @p dst the way modules/dbg/dbg.velo does, one row
 * call per byte — the shape forced by there being no `str`-returning row. */
static void
d2_take_name(d2_probe_t *p, int slot, int64_t frame, int64_t index)
{
    int64_t n = velo_debuglang_local_name_len(frame, index);
    if (n > (int64_t)sizeof p->row_names[slot] - 1) {
        n = (int64_t)sizeof p->row_names[slot] - 1;
    }
    for (int64_t i = 0; i < n; i++) {
        p->row_names[slot][i] =
            (char)velo_debuglang_local_name_byte(frame, index, i);
    }
    p->row_names[slot][n] = '\0';
}

static void
d2_take_str(d2_probe_t *p, int slot, int64_t frame, int64_t index)
{
    int64_t n = velo_debuglang_local_str_len(frame, index);
    if (n > (int64_t)sizeof p->row_strs[slot] - 1) {
        n = (int64_t)sizeof p->row_strs[slot] - 1;
    }
    for (int64_t i = 0; i < n; i++) {
        p->row_strs[slot][i] =
            (char)velo_debuglang_local_str_byte(frame, index, i);
    }
    p->row_strs[slot][n] = '\0';
}

static void
d2_arm(const velo_lang_program_t *program, void *ctx)
{
    d2_probe_t *p = (d2_probe_t *)ctx;
    (void)program; /* THE POINT of the shim: the armed program is the session's,
                      so a caller cannot name the wrong one. */
    p->arm_break_rc =
        velo_lang_debug_break_at(NULL, p->want_line, &p->arm_break_line);
    /* Addressable BEFORE the first instruction — which is what makes the
     * pre-run prompt a real place to set a breakpoint. */
    p->arm_alive = velo_lang_debug_debuggee_alive();
    /* AND A STEP HERE HAS NOWHERE TO START FROM (D2 slice 2). The pre-run
     * prompt is the one place a user meets this, and the row's refusal is what
     * keeps the prompt up: a latched request would drop out of the prompt and
     * start the program on a command that did nothing. */
    p->arm_step_rc = velo_debuglang_repl_step_into();
    p->arm_step_take = (int)velo_debuglang_repl_take();
    /* THE PRE-RUN PROMPT HAS NO CLUSTER TO ENUMERATE (D2 slice 5). The arm hook
     * runs before velo_lang_vm_run creates a scheduler, so the locator answers
     * -1 — which is what the `tasks` verb reports rather than asking the report
     * protocol about a plausible 0. */
    p->arm_sched = velo_debuglang_debuggee_scheduler();
    if (p->second_marker != NULL) {
        p->second_break_rc =
            velo_lang_debug_break_at(NULL, p->second_line, NULL);
    }
}

/* Read the picker rows at a stop (D2 slice 5): the enumeration first, then the
 * target set, then whichever id this run leaves installed across the resume. */
static void
d2_snapshot_pick(d2_probe_t *p)
{
    d2_pick_t *k = &p->pick;
    velo_lang_debug_stop_t ev;
    (void)velo_lang_debug_stopped(&ev);
    k->stopped_id = (int64_t)ev.task_id;
    /* THE CURSOR, UNCHANGED — reached through the same `tasks_*` rows `ps` and
     * `modules/dbg/dbg.velo` call, so what is measured here is that D0 slice
     * 1's enumeration answers from inside a debug session, about the scheduler
     * the locator names. */
    k->sched = velo_debuglang_debuggee_scheduler();
    k->rows = velo_debuglang_tasks_request(k->sched);
    k->child_id = 0;
    for (int64_t i = 0; i < k->rows && i < D2_MAX_TASK_ROWS; i++) {
        k->ids[i] = velo_debuglang_tasks_id(i);
        k->states[i] = velo_debuglang_tasks_state(i);
        if (k->child_id == 0 && k->ids[i] != k->stopped_id) {
            k->child_id = k->ids[i];
        }
    }
    k->has_entry_before = velo_debuglang_targets_has(k->stopped_id);
    k->has_child_before = velo_debuglang_targets_has(k->child_id);
    k->set_rc = velo_debuglang_targets_set(k->child_id);
    k->count_after_set = velo_debuglang_targets_count();
    k->id_after_set = velo_debuglang_targets_id(0);
    k->id_past_set = velo_debuglang_targets_id(1);
    k->has_child_after = velo_debuglang_targets_has(k->child_id);
    k->has_entry_after = velo_debuglang_targets_has(k->stopped_id);
    /* THE RANGE GUARD, issued AFTER a successful set so that "a refusal
     * installs nothing" is a different number from "nothing was ever
     * installed" — the ordering lesson slice 4 paid for with its latch pin. */
    k->set_zero_rc = velo_debuglang_targets_set(0);
    k->count_after_zero = velo_debuglang_targets_count();
    k->default_rc = velo_debuglang_targets_default();
    k->count_after_default = velo_debuglang_targets_count();
    k->has_entry_after_default = velo_debuglang_targets_has(k->stopped_id);
    k->set_final_rc =
        velo_debuglang_targets_set(p->pick_skip ? k->child_id : k->stopped_id);
}

static void
d2_snapshot_rows(d2_probe_t *p)
{
    p->row_attached = velo_debuglang_attached();
    p->row_stopped = velo_debuglang_stopped();
    p->row_task_id = velo_debuglang_stop_task_id();
    p->row_line = velo_debuglang_stop_line();
    p->row_col = velo_debuglang_stop_col();
    p->row_nframes = velo_debuglang_stop_nframes();
    p->row_reason = velo_debuglang_stop_reason();
    int64_t plen = velo_debuglang_stop_path_len();
    if (plen > (int64_t)sizeof p->row_path - 1) {
        plen = (int64_t)sizeof p->row_path - 1;
    }
    for (int64_t i = 0; i < plen; i++) {
        p->row_path[i] = (char)velo_debuglang_stop_path_byte(i);
    }
    p->row_path[plen] = '\0';
    /* The spec parser's two refusals, asked THROUGH the row rather than of the
     * parser: a spec with no line at all, and a well-formed line past the end
     * of the file. Neither installs anything, so the count below still reads
     * the one the arm hook set. */
    p->row_break_bad = velo_debuglang_break_set_bytes("nope", 4);
    p->row_break_absent = velo_debuglang_break_set_bytes(" 99999 ", 7);
    p->row_break_count = velo_debuglang_break_count();
    p->row_str_cap = velo_debuglang_local_str_cap();
    p->row_unpausable = velo_debuglang_unpausable_hits();

    int64_t frame = p->row_nframes - 1;
    p->row_frame_locals = velo_debuglang_frame_locals(frame);
    for (int64_t i = 0; i < p->row_frame_locals && i < D2_MAX_SLOTS; i++) {
        d2_take_name(p, (int)i, frame, i);
        p->row_defined[i] = velo_debuglang_local_defined(frame, i);
        p->row_kinds[i] = velo_debuglang_local_kind(frame, i);
        p->row_ints[i] = velo_debuglang_local_int(frame, i);
        d2_take_str(p, (int)i, frame, i);
        int64_t full = velo_debuglang_local_str_len(frame, i);
        if (full > p->row_str_cap) {
            p->long_slot = (int)i;
            p->long_full = full;
            p->long_at_last =
                velo_debuglang_local_str_byte(frame, i, p->row_str_cap - 1);
            p->long_at_cap =
                velo_debuglang_local_str_byte(frame, i, p->row_str_cap);
        }
    }
}

/* EXACT float equality, by BIT PATTERN — Unity's double assertions are
 * compiled out in this build (`UNITY_EXCLUDE_DOUBLE`), and `TEST_ASSERT_
 * EQUAL_FLOAT` would narrow both sides to binary32 and stop being able to see
 * a mean accumulated in the wrong width. Every expectation in the array case
 * is an exact value, so the encodings are the honest comparison — and
 * `tests/unit/test_tensorkern.c` already reaches for this spelling, for the
 * same reason. */
#define D2_EQ_F(expected, actual, msg)                                         \
    TEST_ASSERT_EQUAL_HEX64_MESSAGE(velo_dtype_f64_bits(expected),             \
                                    velo_dtype_f64_bits(actual), msg)

/* The locals D2_MODE_ARRAY walks, in the order the case asserts them. */
static const char *const d2_array_names[D2_MAX_ARRAYS] = {
    "t", "flipped", "col", "f", "half", "wide"};

/* +Inf from the BITS, for D2_EQ_F's reason: <math.h>'s INFINITY is a macro
 * nothing else in this file needs, and the binary64 pattern is exact. */
static double
d2_inf(void)
{
    return velo_dtype_f64_from_bits(UINT64_C(0x7ff0000000000000));
}

/* THE NINE ARRAY ROWS over each of those locals, plus the three refusals and
 * the state of the latch after one (D2 slice 4).
 *
 * READ THROUGH THE ROWS, never through velo/lang/vmdebug.h directly, which is
 * this file's rule for the whole D2 surface: what is unpinned by the
 * transcripts is the BINDING between a row and the C it names, and only a
 * caller that goes the way `modules/dbg/dbg.velo` goes can see it. */
static void
d2_snapshot_arrays(d2_probe_t *p)
{
    int64_t frame = velo_debuglang_stop_nframes() - 1;
    p->row_nframes = frame + 1;
    p->row_frame_locals = velo_debuglang_frame_locals(frame);
    for (int64_t i = 0; i < p->row_frame_locals && i < D2_MAX_SLOTS; i++) {
        d2_take_name(p, (int)i, frame, i);
    }
    for (int a = 0; a < D2_MAX_ARRAYS; a++) {
        d2_array_row_t *row = &p->arrays[a];
        int slot = d2_slot(p, d2_array_names[a]);
        row->rc = -1;
        if (slot < 0) {
            continue; /* the body fails on it; a hook never asserts */
        }
        row->rc = velo_debuglang_array_request(frame, slot);
        row->count = velo_debuglang_array_count();
        row->nan_count = velo_debuglang_array_nan_count();
        row->min = velo_debuglang_array_min();
        row->max = velo_debuglang_array_max();
        row->mean = velo_debuglang_array_mean();
        row->ndim = velo_debuglang_array_ndim();
        row->dims[0] = velo_debuglang_array_dim(0);
        row->dims[1] = velo_debuglang_array_dim(1);
        row->dim_oob = velo_debuglang_array_dim(row->ndim);
        size_t len = 0;
        const char *bytes = velo_debuglang_array_dtype_bytes(&len);
        d2_copy_bytes(row->dtype, sizeof row->dtype, bytes, len);
        /* THE C BACKEND'S ARM OF THE SAME ROW, over an arena of the test's
         * own — the caller's storage by contract. The two symbols are the only
         * place a `str` row can disagree with itself: the emitted `dbg.gen.c`
         * calls this one and the VM's `fn` calls the bytes one above. */
        velo_arena_t arena;
        velo_arena_init(&arena, 256);
        velo_cgstr *cg = velo_debuglang_array_dtype(&arena);
        row->dtype_cg_len = cg != NULL ? cg->velo__len : -1;
        d2_copy_bytes(row->dtype_cg, sizeof row->dtype_cg,
                      cg != NULL ? cg->velo__bytes : NULL,
                      cg != NULL ? (size_t)cg->velo__len : 0);
        velo_arena_fini(&arena);
    }
    /* A REFUSAL EMPTIES THE LATCH, AND THIS IS THE ONLY SEQUENCE THAT CAN SAY
     * SO — measured, because the obvious one cannot. It has to be a refusal
     * that returns BEFORE the array accessor (an out-of-range SLOT does; a
     * wrong-kind slot does not, since that accessor writes the neutral
     * description on its own false arm), issued IMMEDIATELY AFTER a success.
     * Any other order leaves the accessor's own neutral write in the latch, so
     * the columns read empty even with the clear deleted: planting exactly
     * that in a scratch copy left the whole suite green. The loop above ended
     * on `half`, so the numbers this must NOT see are F16's. */
    p->arr_rc_no_slot =
        velo_debuglang_array_request(frame, p->row_frame_locals);
    p->arr_count_after_refusal = velo_debuglang_array_count();
    p->arr_ndim_after_refusal = velo_debuglang_array_ndim();
    p->arr_min_after_refusal = velo_debuglang_array_min();
    size_t dlen = 0;
    (void)velo_debuglang_array_dtype_bytes(&dlen);
    p->arr_dtype_len_after_refusal = (int64_t)dlen;
    /* THE OTHER TWO REFUSALS. `later`'s slot is BOTH unbound and not-an-Array
     * (an unreached slot reads as None), so its answer is what proves 3
     * outranks 4 rather than the reverse. */
    int not_array = d2_slot(p, "n");
    int unbound = d2_slot(p, "later");
    p->arr_rc_not_array =
        not_array < 0 ? -1 : velo_debuglang_array_request(frame, not_array);
    p->arr_rc_unbound =
        unbound < 0 ? -1 : velo_debuglang_array_request(frame, unbound);
}

/*
 * THE WINDOW IN WHICH THE STOPPED-TASK SHIM'S `is it stopped` TERM DOES WORK,
 * and it is one instant wide: the resume above has cleared the session's
 * `stopped` flag but left the stop EVENT resolved, and the task is re-queued
 * and still registered. A shim that only looked the task up would hand back a
 * live VM's frames here, whose innermost `pc` is written back only at a suspend
 * (velo/lang/vmdebug.h's own warning) — memory-safe, and a torn snapshot.
 *
 * IT HAS TO BE READ HERE RATHER THAN ON A LATER POLL, which is a measured fact
 * about the topology and not a convenience: a VM task runs until it parks, so
 * between two hits of a breakpoint in a loop body the controller never gets a
 * dispatch at all. A check written for "some poll while it runs" was silently
 * never evaluated — it passed with the term deleted.
 */
static void
d2_note_running_vm(d2_probe_t *p)
{
    if (velo_lang_debug_stopped_vm() != NULL) {
        p->vm_when_running = true;
    }
}

/*
 * ONE STOP OF A STEP WALK, driven exactly as a `dbg` line drives it: read where
 * the ROWS say the task is, then issue the next scripted verb through its row
 * and consume the latch the way the driver does.
 *
 * WHY THIS IS NOT A SECOND COPY OF D0 SLICE 3's PINS. Those drive
 * velo_lang_debug_step directly and own the step SEMANTICS — which statement
 * each kind lands on. This owns the BINDING: that `repl_step_into` is wired to
 * INTO and not to OVER, that an accepted step latches "leave the prompt" and a
 * refused one latches nothing, and that the rows report the walk through
 * stop_line/stop_nframes/stop_reason rather than through vmdebug.h. A wire
 * crossed between two of the three rows passes every D0 case.
 */
static void
d2_step_at_stop(d2_probe_t *p)
{
    if (p->nstops_seen <
        (int)(sizeof p->stop_line_at / sizeof *p->stop_line_at)) {
        p->stop_line_at[p->nstops_seen] = velo_debuglang_stop_line();
        p->stop_frames_at[p->nstops_seen] = velo_debuglang_stop_nframes();
        p->stop_reason_at[p->nstops_seen] = velo_debuglang_stop_reason();
    }
    p->nstops_seen++;
    p->stops++;
    p->saw_stop = true;
    if (p->nsteps >= p->nsteps_wanted || p->nsteps >= D2_MAX_STEPS) {
        /* The walk is over: run on, so the program finishes normally and the
         * run's own result is still the one the fixture computes. */
        (void)velo_debuglang_repl_continue();
        (void)velo_debuglang_repl_take();
        return;
    }
    int i = p->nsteps++;
    switch (p->step_kinds[i]) {
    case VELO_LANG_DEBUG_STEP_INTO:
        p->step_rc[i] = velo_debuglang_repl_step_into();
        break;
    case VELO_LANG_DEBUG_STEP_OVER:
        p->step_rc[i] = velo_debuglang_repl_step_over();
        break;
    case VELO_LANG_DEBUG_STEP_OUT:
        p->step_rc[i] = velo_debuglang_repl_step_out();
        break;
    }
    p->step_take[i] = (int)velo_debuglang_repl_take();
}

/*
 * EVERY FRAME's NAME AND POSITION at this stop, plus the selected-frame pair
 * (D2 slice 3). Read through the ROWS, never through vmdebug.h directly, so
 * this asserts the same surface `modules/dbg/dbg.velo` calls.
 */
static void
d2_snapshot_frames(d2_probe_t *p)
{
    int64_t n = velo_debuglang_stop_nframes();
    /* Shared with the INSPECT snapshot's field rather than a second one: the
     * depth is the depth, and two members for it is how a reader comes to
     * assert about the wrong one. */
    p->row_nframes = n;
    p->row_line = velo_debuglang_stop_line();
    for (int64_t f = 0; f < n && f < D2_MAX_FRAMES; f++) {
        size_t len = 0;
        const char *bytes = velo_debuglang_frame_name_bytes(f, &len);
        d2_copy_bytes(p->frame_names[f], sizeof p->frame_names[f], bytes, len);
        p->frame_lines[f] = velo_debuglang_frame_line(f);
        p->frame_cols[f] = velo_debuglang_frame_col(f);
        (void)velo_debuglang_frame_path_bytes(f, &len);
        p->frame_path_lens[f] = (int64_t)len;
    }
    /* THE C BACKEND's ARM OF THE SAME ROW, over a real arena. The two symbols
     * are the only place a `str` row can disagree with itself — the emitted C
     * calls this one and the VM calls the bytes one above — so the pin is that
     * they hand back the same object's bytes. An OWN arena rather than the
     * debuggee's: this is the caller's storage by contract, and a test that
     * borrowed the paused task's would be asserting something else. */
    velo_arena_t arena;
    velo_arena_init(&arena, 1024);
    velo_cgstr *cg = velo_debuglang_frame_name(&arena, 0);
    p->frame_name_cg_len = cg != NULL ? cg->velo__len : -1;
    d2_copy_bytes(p->frame_name_cg, sizeof p->frame_name_cg,
                  cg != NULL ? cg->velo__bytes : NULL,
                  cg != NULL ? (size_t)cg->velo__len : 0);
    velo_arena_fini(&arena);

    /* A frame that does not exist answers empty / zero rather than a
     * neighbour's row — the family's totality rule, checked at the boundary
     * because an off-by-one in the bounds test is exactly what it hides. */
    size_t oob = 0;
    (void)velo_debuglang_frame_name_bytes(n, &oob);
    p->frame_name_len_oob = (int64_t)oob;
    p->frame_line_oob = velo_debuglang_frame_line(n);

    p->sel_default = velo_debuglang_frame();
    p->sel_set_ok = velo_debuglang_set_frame(0);
    p->sel_after_set = velo_debuglang_frame();
    p->sel_set_neg = velo_debuglang_set_frame(-1);
    p->sel_set_past = velo_debuglang_set_frame(n);
    p->sel_after_bad = velo_debuglang_frame();
}

static bool
d2_poll(void *ctx)
{
    d2_probe_t *p = (d2_probe_t *)ctx;
    if (++p->polls > 200) {
        /* The same self-bound the other probes carry: a debuggee that never
         * reaches its breakpoint would otherwise spin the controller forever
         * and hang ctest. Reaching it is a FAILURE here — the point of these
         * cases is that debuggee_alive() ends the run, and the body asserts
         * that it was what did. */
        velo_lang_debug_detach();
        return false;
    }
    if (!velo_lang_debug_debuggee_alive()) {
        /* THE DRIVER'S OWN TERMINATION RULE. Without it the controller keeps
         * velo_scheduler_has_tasks true and velo_engine_run never returns. */
        p->retired_on_dead_debuggee = true;
        velo_lang_debug_detach();
        return false;
    }
    if (velo_lang_debug_stopped(NULL)) {
        if (p->mode == D2_MODE_STEP) {
            /* BEFORE the saw_stop gate: a step walk is defined by its
             * SEQUENCE of stops, so every one of them is an event here rather
             * than only the first. */
            d2_step_at_stop(p);
            return true;
        }
        if (p->mode == D2_MODE_FRAMES && p->saw_stop) {
            /* THE SECOND STOP, reached by the step OUT the first one issued.
             * Everything here is about the RESUME having cleared the selection:
             * frame() must name this stack's innermost frame, not the 0 that
             * was selected a moment ago — which is a different number only
             * because the step made the stack shallower. */
            p->sel_after_resume = velo_debuglang_frame();
            p->nframes_after_resume = velo_debuglang_stop_nframes();
            p->line_after_resume =
                velo_debuglang_frame_line(p->sel_after_resume);
            size_t len = 0;
            const char *bytes =
                velo_debuglang_frame_name_bytes(p->sel_after_resume, &len);
            d2_copy_bytes(p->name_after_resume, sizeof p->name_after_resume,
                          bytes, len);
            (void)velo_debuglang_repl_continue();
            (void)velo_debuglang_repl_take();
            return true;
        }
        if (p->mode == D2_MODE_PICK && p->saw_stop) {
            /* THE SECOND STOP, reached only when the task that reaches it is
             * still a target. Both halves are measured: this run installed the
             * entry task, and the sibling run installed the child and never
             * gets here. The set is read again because it must have SURVIVED
             * the resume — the contrast with the frame selection, which every
             * resume clears. */
            p->stops++;
            p->pick.count_at_second = velo_debuglang_targets_count();
            p->pick.id_at_second = velo_debuglang_targets_id(0);
            (void)velo_debuglang_repl_continue();
            (void)velo_debuglang_repl_take();
            return true;
        }
        if (p->saw_stop) {
            if (p->mode == D2_MODE_LOOP) {
                velo_lang_debug_stop_t again;
                (void)velo_lang_debug_stopped(&again);
                p->stops++;
                (void)velo_lang_debug_resume(again.task_id);
                d2_note_running_vm(p);
            }
            return true; /* the kill mode's stop lingers until it unwinds */
        }
        p->stops++;
        p->saw_stop = true;
        p->alive_at_stop = velo_lang_debug_debuggee_alive();
        struct vm_state_s *vm = velo_lang_debug_stopped_vm();
        p->vm_at_stop = vm != NULL;
        velo_lang_debug_stop_t ev;
        (void)velo_lang_debug_stopped(&ev);
        p->vm_matches_registry =
            vm != NULL &&
            vm == velo_lang_debug_vm_state_of(g_velo_task_registry[ev.task_id]);
        p->quit_verdict = velo_lang_debug_quit_check();
        if (p->mode == D2_MODE_KILL) {
            p->kill_accepted = velo_lang_debug_kill_debuggee();
            return true;
        }
        if (p->mode == D2_MODE_LOOP) {
            (void)velo_lang_debug_resume(ev.task_id);
            d2_note_running_vm(p);
            return true;
        }
        if (p->mode == D2_MODE_FRAMES) {
            d2_snapshot_frames(p);
            /* OUT rather than a plain resume: it reaches a SECOND stop one
             * frame shallower, which is what makes the cleared selection
             * observable — the innermost frame is a different NUMBER there. */
            p->step_rc[0] = velo_debuglang_repl_step_out();
            p->step_take[0] = (int)velo_debuglang_repl_take();
            return true;
        }
        if (p->mode == D2_MODE_ARRAY) {
            d2_snapshot_arrays(p);
            (void)velo_debuglang_repl_continue();
            (void)velo_debuglang_repl_take();
            return true;
        }
        if (p->mode == D2_MODE_PICK) {
            d2_snapshot_pick(p);
            (void)velo_debuglang_repl_continue();
            (void)velo_debuglang_repl_take();
            return true;
        }
        if (p->mode == D2_MODE_INSPECT) {
            d2_snapshot_rows(p);
            /* The REPL's own state pair, exercised in the order a `dbg` line
             * uses it: the verb latches, the driver consumes. */
            p->row_repl_quit = velo_debuglang_repl_quit();
            p->repl_take_after_quit = (int)velo_debuglang_repl_take();
            p->row_repl_continue = velo_debuglang_repl_continue();
            p->repl_take_after_continue = (int)velo_debuglang_repl_take();
            return true;
        }
        (void)velo_lang_debug_resume(ev.task_id);
        return true;
    }
    return true;
}

static velo_error_code_t
run_d2(const char *src, d2_probe_t *probe, char *out, size_t out_sz)
{
    probe->want_line = line_containing(src, probe->marker);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, probe->want_line);
    if (probe->second_marker != NULL) {
        probe->second_line = line_containing(src, probe->second_marker);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, probe->second_line);
    }
    probe->quit_verdict = VELO_LANG_DEBUG_QUIT_NO_SESSION;
    probe->long_slot = -1;
    /* 0 is a real scheduler id, so an unwritten field would pass for the arm
       hook's answer. -2 is not one the row can produce. */
    probe->arm_sched = -2;
    velo_lang_debug_hooks_t hooks = {
        .arm = d2_arm, .poll = d2_poll, .ctx = probe};
    velo_lang_debug_attach(&hooks);

    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, cap, out, out_sz));
    velo_lang_debug_detach();
    return rc;
}

/* Bind @p var to @p nm's slot, failing the case when there is none. The
 * explicit `return` is not decoration — it is SNAP_SLOT's own reason above: a
 * bare TEST_ASSERT leaves the index unconstrained as far as static analysis is
 * concerned, and every use of it then reads as a possible negative subscript
 * (clang-analyzer-security.ArrayBound says so, and did). */
#define D2_SLOT(var, probe, nm)                                                \
    int var = d2_slot((probe), (nm));                                          \
    if ((var) < 0) {                                                           \
        TEST_FAIL_MESSAGE("no local named " nm);                               \
        return;                                                                \
    }

/*
 * THE SESSION SHIMS AND EVERY ROW A SLICE-1 VERB READS, against a stop whose
 * values are known. This is the VM half of DEC-D2-BINDING (c)'s cost.
 */
static void
test_debug_repl_rows_answer_the_session_at_a_stop(void)
{
    char *src = velo_case("debug", "locals_of_a_frame");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    d2_probe_t p = {.marker = "print(total + sum)", .mode = D2_MODE_INSPECT};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));

    /* The break_at shim resolved on the ARMED program — no program pointer was
     * ever named, which is what makes break_set's wrong-program refusal
     * unreachable from a velo binding. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.arm_break_rc);
    TEST_ASSERT_EQUAL_UINT32(p.want_line, p.arm_break_line);
    /* The debuggee is addressable before it runs AND while it is stopped, and
     * the run ended because it stopped being so. */
    TEST_ASSERT_TRUE(p.arm_alive);
    TEST_ASSERT_TRUE(p.alive_at_stop);
    TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
    TEST_ASSERT_TRUE(p.saw_stop);
    /* The stopped-task shim: non-NULL only while stopped, and the same state
     * the registry route reaches. */
    TEST_ASSERT_TRUE(p.vm_at_stop);
    TEST_ASSERT_TRUE(p.vm_matches_registry);

    /* --- the rows, as `dbg` reads them ---------------------------------- */
    TEST_ASSERT_TRUE(p.row_attached);
    TEST_ASSERT_TRUE(p.row_stopped);
    TEST_ASSERT_GREATER_THAN_INT64(0, p.row_task_id);
    TEST_ASSERT_EQUAL_INT64((int64_t)p.want_line, p.row_line);
    TEST_ASSERT_GREATER_THAN_INT64(0, p.row_col);
    /* `inspect` called from `main`: two frames, and the locals below are the
     * INNERMOST one's — which is the frame `locals` and `print` default to. */
    TEST_ASSERT_EQUAL_INT64(2, p.row_nframes);
    TEST_ASSERT_EQUAL_INT64((int64_t)VELO_LANG_DEBUG_STOP_BREAKPOINT,
                            p.row_reason);
    /* A source compiled from a BUFFER has no module path, which is exactly the
     * "the file being compiled" case the row reports as absent. */
    TEST_ASSERT_EQUAL_INT64(0, (int64_t)strlen(p.row_path));
    /* The spec parser's refusals, and neither installed anything. */
    TEST_ASSERT_EQUAL_INT64(-6, p.row_break_bad);
    TEST_ASSERT_EQUAL_INT64(-1, p.row_break_absent);
    TEST_ASSERT_EQUAL_INT64(1, p.row_break_count);
    TEST_ASSERT_GREATER_THAN_INT64(0, p.row_str_cap);
    TEST_ASSERT_EQUAL_INT64(0, p.row_unpausable);

    /* Named, typed and valued through the byte rows — the assembly
     * modules/dbg/dbg.velo performs, performed here in C so the two agree. */
    TEST_ASSERT_GREATER_THAN_INT64(0, p.row_frame_locals);
    D2_SLOT(n, &p, "n");
    TEST_ASSERT_TRUE(p.row_defined[n]);
    TEST_ASSERT_EQUAL_INT64((int64_t)VELO_LANG_INT, p.row_kinds[n]);
    TEST_ASSERT_EQUAL_INT64(42, p.row_ints[n]);
    D2_SLOT(label, &p, "label");
    TEST_ASSERT_EQUAL_INT64((int64_t)VELO_LANG_STRING, p.row_kinds[label]);
    TEST_ASSERT_EQUAL_STRING("hi", p.row_strs[label]);
    /* Declared BELOW the stop: the slot exists and is NOT yet defined, which is
     * the answer to "why is `later` None". */
    D2_SLOT(later, &p, "later");
    TEST_ASSERT_FALSE(p.row_defined[later]);
    /* A COMPILER TEMPORARY HAS NO NAME, which is the only thing that lets
     * `locals` tell one from a variable — and this fixture is chosen partly
     * because its chain's computed middle operand costs an anonymous slot, so
     * the empty answer is exercised rather than assumed. */
    int anonymous = 0;
    for (int64_t i = 0; i < p.row_frame_locals && i < D2_MAX_SLOTS; i++) {
        if (p.row_names[i][0] == '\0') {
            anonymous++;
        }
    }
    TEST_ASSERT_GREATER_THAN_INT(0, anonymous);

    /* The REPL-state pair. `repl_quit` LATCHES and does not kill (the driver
     * does, from a task dispatch); `repl_continue` resumes AND latches. */
    TEST_ASSERT_EQUAL_INT64(0, p.row_repl_quit);
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_QUIT,
                          p.repl_take_after_quit);
    TEST_ASSERT_EQUAL_INT64(1, p.row_repl_continue);
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_CONTINUE,
                          p.repl_take_after_continue);

    /* And the program still produced its own output, unchanged. */
    TEST_ASSERT_EQUAL_STRING(plain, out);
    free(src);
}

/*
 * THE DISPLAY CAP THE ROW REPORTS IS THE CAP THE BYTE ACCESSOR ENFORCES.
 *
 * Asserting `local_str_cap() == VELO_DEBUGLANG_STR_MAX` would be `X == X` — the
 * row returns that macro, and a test in the same TU reads the same one — so it
 * pins nothing (review). The property that is real is a RELATION, and it needs
 * a string LONGER than the cap to be visible at all: the length row reports the
 * full 600 bytes (so a caller can say "truncated"), the byte row answers inside
 * the cap and stops answering at it.
 */
static void
test_debug_repl_a_long_string_local_reports_full_length_and_stops_at_the_cap(
    void)
{
    char *src = velo_case("debug", "locals_with_a_long_string");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "print(len(s))", .mode = D2_MODE_INSPECT};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));

    TEST_ASSERT_TRUE(p.saw_stop);
    /* The fixture's own answer, so the two numbers below are anchored to a
     * length the PROGRAM computed rather than to one the test asserts twice. */
    TEST_ASSERT_EQUAL_STRING("600\n", out);
    TEST_ASSERT_NOT_EQUAL_INT(-1, p.long_slot);
    TEST_ASSERT_EQUAL_STRING("s", p.row_names[p.long_slot]);
    TEST_ASSERT_EQUAL_INT64(600, p.long_full);
    TEST_ASSERT_GREATER_THAN_INT64(p.row_str_cap, p.long_full);
    /* The last byte inside the cap is readable; the first one past it is not —
     * which is what makes the reported cap the enforced one. */
    TEST_ASSERT_NOT_EQUAL_INT64(0, p.long_at_last);
    TEST_ASSERT_EQUAL_INT64(0, p.long_at_cap);
    free(src);
}

/*
 * A DETACHED SESSION ANSWERS NEUTRALLY, every row of it. `dbg` is a module like
 * any other and can be run outside a debug session (`velo modules/dbg/dbg.velo`
 * does exactly that), so "no session" has to be an ANSWER rather than a
 * dereference of a stop that does not exist.
 */
static void
test_debug_repl_rows_are_total_without_a_session(void)
{
    TEST_ASSERT_FALSE(velo_debuglang_attached());
    TEST_ASSERT_FALSE(velo_debuglang_stopped());
    TEST_ASSERT_FALSE(velo_lang_debug_debuggee_alive());
    TEST_ASSERT_NULL(velo_lang_debug_stopped_vm());
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_QUIT_NO_SESSION,
                          velo_lang_debug_quit_check());
    TEST_ASSERT_FALSE(velo_lang_debug_kill_debuggee());
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_NO_SESSION,
                          velo_lang_debug_break_at(NULL, 1, NULL));
    TEST_ASSERT_EQUAL_INT64(-5, velo_debuglang_break_set_bytes("1", 1));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_break_count());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_stop_task_id());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_stop_line());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_stop_col());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_stop_nframes());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_stop_path_len());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_stop_path_byte(0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_frame_locals(0));
    TEST_ASSERT_FALSE(velo_debuglang_local_defined(0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_kind(0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_int(0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_name_len(0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_name_byte(0, 0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_str_len(0, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_str_byte(0, 0, 0));
    /* Negative indices too: a velo `int` is signed, and every accessor is
     * TOTAL over one rather than indexing backwards from a frame. */
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_frame_locals(-1));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_local_name_byte(-1, -1, -1));
    /* The frame rows (D2 slice 3), including the str ones on BOTH arms: the
     * bytes form answers NULL/0 and the `velo_cgstr` form the EMPTY STRING,
     * which is what `frame_name(0)` must evaluate to in a velo program run
     * outside a session — never a NULL a caller would then take len() of. */
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_frame_line(0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_frame_col(0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_frame_line(-1));
    size_t nolen = 7;
    TEST_ASSERT_NULL(velo_debuglang_frame_name_bytes(0, &nolen));
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)nolen);
    nolen = 7;
    TEST_ASSERT_NULL(velo_debuglang_frame_path_bytes(0, &nolen));
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)nolen);
    velo_arena_t nosess;
    velo_arena_init(&nosess, 256);
    velo_cgstr *empty = velo_debuglang_frame_name(&nosess, 0);
    TEST_ASSERT_NOT_NULL(empty);
    TEST_ASSERT_EQUAL_INT64(0, empty->velo__len);
    empty = velo_debuglang_frame_path(&nosess, 0);
    TEST_ASSERT_NOT_NULL(empty);
    TEST_ASSERT_EQUAL_INT64(0, empty->velo__len);
    velo_arena_fini(&nosess);
    /* The ARRAY rows (D2 slice 4). 1 is "nothing is stopped", and every column
     * then reports the EMPTY description rather than a plausible one: a zero
     * count and rank, `""` for the format on BOTH arms, and NaN — not 0.0 —
     * for the three numbers, because "there was no element to answer about" is
     * not the same claim as "the elements were all zero". Read BEFORE any
     * request too, so the untouched thread-local is covered as well as the
     * cleared one. */
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_count());
    TEST_ASSERT_TRUE(velo_debuglang_array_min() != velo_debuglang_array_min());
    TEST_ASSERT_EQUAL_INT64(1, velo_debuglang_array_request(0, 0));
    TEST_ASSERT_EQUAL_INT64(1, velo_debuglang_array_request(-1, -1));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_count());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_nan_count());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_ndim());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_dim(0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_dim(-1));
    /* BOTH HALVES OF THE BOUND, and the upper one is the half that matters:
     * `array_dim` is an ordinary `debug` row any velo program may call, and
     * `shape` is a fixed VELO_TENSOR_MAX_RANK array inside the latch — so
     * without the `>= ndim` term a large axis reads past the struct. The
     * axis-at-the-rank case does NOT pin it (the walk zero-fills `shape`, so
     * that slot answers 0 either way, and the neuter survives); these two
     * reach the members after it and then off the object entirely. MEASURED:
     * with the upper term deleted the whole suite stayed green until these
     * were added (review). */
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_dim(VELO_TENSOR_MAX_RANK));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_array_dim(1000));
    /* A NaN is the one value that is not equal to itself, which is the only
     * portable way to say "this is a NaN" without <math.h>. */
    TEST_ASSERT_TRUE(velo_debuglang_array_min() != velo_debuglang_array_min());
    TEST_ASSERT_TRUE(velo_debuglang_array_max() != velo_debuglang_array_max());
    TEST_ASSERT_TRUE(velo_debuglang_array_mean() !=
                     velo_debuglang_array_mean());
    size_t dtlen = 7;
    TEST_ASSERT_NULL(velo_debuglang_array_dtype_bytes(&dtlen));
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)dtlen);
    velo_arena_t nodt;
    velo_arena_init(&nodt, 256);
    velo_cgstr *nofmt = velo_debuglang_array_dtype(&nodt);
    TEST_ASSERT_NOT_NULL(nofmt);
    TEST_ASSERT_EQUAL_INT64(0, nofmt->velo__len);
    velo_arena_fini(&nodt);
    /* The selected-frame pair with nothing stopped: -1 is the documented "no
     * frame", and a selection cannot be made against a stack that is not
     * there. */
    TEST_ASSERT_FALSE(velo_debuglang_set_frame(0));
    TEST_ASSERT_EQUAL_INT64(-1, velo_debuglang_frame());
    /* `repl_quit` outside a session reports it rather than latching. */
    TEST_ASSERT_EQUAL_INT64(2, velo_debuglang_repl_quit());
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_NONE,
                          (int)velo_debuglang_repl_take());
    /* And so does every step verb (D2 slice 2): 2 is "no session", and the
     * latch stays clear — a refused step must not tell the driver to leave a
     * prompt. Checked after each, because a latch set by the first would be
     * consumed by the take and hide the second. */
    TEST_ASSERT_EQUAL_INT64(2, velo_debuglang_repl_step_into());
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_NONE,
                          (int)velo_debuglang_repl_take());
    TEST_ASSERT_EQUAL_INT64(2, velo_debuglang_repl_step_over());
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_NONE,
                          (int)velo_debuglang_repl_take());
    TEST_ASSERT_EQUAL_INT64(2, velo_debuglang_repl_step_out());
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_NONE,
                          (int)velo_debuglang_repl_take());
    /* The picker rows (D2 slice 5). -1 for the scheduler is the same "there is
       none" a pre-run prompt gets, and both WRITERS refuse with 1 — which is
       what makes the readers assertable: a `targets_set` that installed
       anything anyway would move the count off 0. */
    TEST_ASSERT_EQUAL_INT64(-1, velo_debuglang_debuggee_scheduler());
    TEST_ASSERT_EQUAL_INT64(1, velo_debuglang_targets_set(1));
    TEST_ASSERT_EQUAL_INT64(1, velo_debuglang_targets_default());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_targets_count());
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_targets_id(0));
    TEST_ASSERT_EQUAL_INT64(0, velo_debuglang_targets_id(-1));
    /* The DEFAULT set answers false with no armed entry task, which is the
       "never id 0" guard: entry_task_id is 0 here, and a default that matched
       it would target every UNREGISTERED task at once. */
    TEST_ASSERT_FALSE(velo_debuglang_targets_has(1));
    TEST_ASSERT_FALSE(velo_debuglang_targets_has(0));
    TEST_ASSERT_FALSE(velo_debuglang_targets_has(-1));
}

/*
 * THE THREE STEP ROWS DRIVE THE THREE KINDS (D2 slice 2).
 *
 * EVERY STEP BELOW IS ISSUED WHERE THE THREE KINDS LAND IN THREE DIFFERENT
 * PLACES, and that is the design of this case rather than a detail: three rows
 * differing only by an enumerator is exactly the shape a crossed wire hides in,
 * and a step taken at a statement with NO CALL IN IT lands in the same place
 * under all three kinds — so a walk built out of those pins nothing. MEASURED,
 * on the first version of this case: crossing `repl_step_over` to INTO left it
 * passing, and the system transcript with it.
 *
 * The discriminating site is `b: int = twice(a)`, the fixture's only call:
 * INTO enters `twice` (the frame count GROWS), OVER runs it through and reaches
 * `print(b)` at the same depth, and OUT — issued at the ENTRY depth — never
 * lands at all. Separating three kinds on a fixture with one call therefore
 * takes TWO WALKS from that one breakpoint, which is what this is.
 *
 * D0 slice 3 owns the step SEMANTICS, driving velo_lang_debug_step directly.
 * This owns the BINDING, which those pins cannot see: a `repl_step_over` wired
 * to INTO passes every one of them.
 */
static void
test_debug_repl_step_rows_drive_the_three_kinds(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    /* WALK A — INTO, then OUT from inside the callee. */
    d2_probe_t a = {
        .marker = "b: int = twice(a)",
        .mode = D2_MODE_STEP,
        .nsteps_wanted = 2,
        .step_kinds = {VELO_LANG_DEBUG_STEP_INTO, VELO_LANG_DEBUG_STEP_OUT}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &a, out, sizeof out));

    /* A step at the PRE-RUN prompt refuses and latches nothing. */
    TEST_ASSERT_EQUAL_INT64(1, a.arm_step_rc);
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_NONE, a.arm_step_take);

    /* Two steps, three stops: the breakpoint, then one per verb. */
    TEST_ASSERT_EQUAL_INT(3, a.nstops_seen);
    for (int i = 0; i < 2; i++) {
        /* Accepted, and each latched "leave the prompt" — a step is a resume
         * with a landing condition, so the driver's job is a `continue`'s. */
        TEST_ASSERT_EQUAL_INT64(0, a.step_rc[i]);
        TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_CONTINUE,
                              a.step_take[i]);
    }
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "b: int = twice(a)"),
                            a.stop_line_at[0]);
    TEST_ASSERT_EQUAL_INT64(1, a.stop_frames_at[0]);
    TEST_ASSERT_EQUAL_INT64((int64_t)VELO_LANG_DEBUG_STOP_BREAKPOINT,
                            a.stop_reason_at[0]);
    /* INTO the callee: a NEW frame. An OVER here reaches `print(b)` at depth 1
     * and an OUT ends the program, so only the INTO wire lands here. */
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "t: int = n * 2"),
                            a.stop_line_at[1]);
    TEST_ASSERT_EQUAL_INT64(2, a.stop_frames_at[1]);
    /* OUT from inside `twice`: `return t` is at depth 2 and is SKIPPED, which
     * is what tells an OUT from an OVER or an INTO at this site. */
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "print(b)"),
                            a.stop_line_at[2]);
    TEST_ASSERT_EQUAL_INT64(1, a.stop_frames_at[2]);
    for (int i = 1; i < 3; i++) {
        /* Reported as a STEP, which is what the REPL's `where` prints. */
        TEST_ASSERT_EQUAL_INT64((int64_t)VELO_LANG_DEBUG_STOP_STEP,
                                a.stop_reason_at[i]);
    }
    /* And the program still ran to its own answer, unchanged by the walk. */
    TEST_ASSERT_TRUE(a.retired_on_dead_debuggee);
    TEST_ASSERT_EQUAL_STRING(plain, out);
    TEST_ASSERT_EQUAL_STRING("40\n", out);

    /* WALK B — the same breakpoint, one OVER. The call runs THROUGH: the next
     * stop is the caller's next statement at the SAME depth, where an INTO
     * would have entered `twice` and an OUT would have ended the program. */
    velo_scheduler_reset_ids();
    d2_probe_t b = {.marker = "b: int = twice(a)",
                    .mode = D2_MODE_STEP,
                    .nsteps_wanted = 1,
                    .step_kinds = {VELO_LANG_DEBUG_STEP_OVER}};
    char out_b[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &b, out_b, sizeof out_b));

    TEST_ASSERT_EQUAL_INT(2, b.nstops_seen);
    TEST_ASSERT_EQUAL_INT64(0, b.step_rc[0]);
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_CONTINUE, b.step_take[0]);
    /* WHERE THE WALK STARTED, asserted here as well as in walk A: without it
     * this walk would still pass if the breakpoint moved, and "the call ran
     * through" is a claim about the site as much as about the landing. */
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "b: int = twice(a)"),
                            b.stop_line_at[0]);
    TEST_ASSERT_EQUAL_INT64(1, b.stop_frames_at[0]);
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "print(b)"),
                            b.stop_line_at[1]);
    TEST_ASSERT_EQUAL_INT64(1, b.stop_frames_at[1]);
    TEST_ASSERT_EQUAL_INT64((int64_t)VELO_LANG_DEBUG_STOP_STEP,
                            b.stop_reason_at[1]);
    TEST_ASSERT_TRUE(b.retired_on_dead_debuggee);
    TEST_ASSERT_EQUAL_STRING("40\n", out_b);
    free(src);
}

/*
 * `finish` AT THE ENTRY DEPTH ENDS THE PROGRAM, and the REPL has to survive it.
 *
 * There is no frame shallower than the entry body, so the step is ACCEPTED and
 * then never lands — the debuggee runs to completion instead of stopping again.
 * That is the one step command that cannot complete, and the shape the driver
 * meets as "the debuggee is gone" rather than as "a new stop": exactly the arm
 * velo_lang_debug_debuggee_alive exists for. Pinned at the ROW level because a
 * REPL that treated a non-landing step as an error, or that kept prompting
 * afterwards, would pass every semantic pin D0 slice 3 has.
 */
static void
test_debug_repl_finish_at_the_entry_depth_runs_to_completion(void)
{
    char *src = velo_case("debug", "step_over_a_call");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "a: int = 20",
                    .mode = D2_MODE_STEP,
                    .nsteps_wanted = 1,
                    .step_kinds = {VELO_LANG_DEBUG_STEP_OUT}};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));

    /* The breakpoint, and NOTHING after it. */
    TEST_ASSERT_EQUAL_INT(1, p.nstops_seen);
    /* Accepted — "it never landed" is not a refusal, and the row says so. */
    TEST_ASSERT_EQUAL_INT64(0, p.step_rc[0]);
    TEST_ASSERT_EQUAL_INT((int)VELO_DEBUGLANG_REPL_CONTINUE, p.step_take[0]);
    /* The run ended because the DEBUGGEE finished, which is the driver's own
     * exit path — not because the controller's self-bound tripped. */
    TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
    TEST_ASSERT_LESS_THAN_INT(200, p.polls);
    TEST_ASSERT_FALSE(velo_lang_debug_stopped(NULL));
    TEST_ASSERT_EQUAL_STRING("40\n", out);
    free(src);
}

/*
 * EVERY FRAME HAS A NAME AND A PLACE (D2 slice 3) — the VM arm of what the
 * scripted `bt` transcript pins natively, and the arm parity cannot reach: both
 * backends call this one C core, so a shared wrong answer is invisible there by
 * construction (DEC-D2-BINDING (c)).
 *
 * THE FIXTURE IS THE PIN. Three frames whose names AND lines all differ is what
 * makes the accessors assertable: over a stack that shared either, a row
 * reading the wrong frame — or the name and position accessors crossed —
 * answers correctly by accident. That is the generalised form of what slice 2's
 * step walk learned (a command issued where the alternatives agree is evidence
 * about nothing), applied to a reader rather than to a verb.
 *
 * AND EACH CALLER HAS A TAIL, so that "the caller is at its call" is a
 * DIFFERENT LINE from "the caller is one statement on" and the assertions below
 * can tell them apart at all. Note what that does NOT buy, measured rather than
 * assumed: it does not discriminate the accessor's `pc - 1` step-back, which is
 * inert over today's emitter for the reason `velo/lang/vmdebug.h` records.
 */
static void
test_debug_repl_frame_rows_name_and_place_every_frame(void)
{
    char *src = velo_case("debug", "three_frames_with_a_tail_after_each_call");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "return z", .mode = D2_MODE_FRAMES};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));

    TEST_ASSERT_TRUE(p.saw_stop);
    TEST_ASSERT_EQUAL_INT64(3, p.row_nframes);

    /* --- the NAMES, outermost first (the family's indexing) ------------- */
    TEST_ASSERT_EQUAL_STRING("main", p.frame_names[0]);
    TEST_ASSERT_EQUAL_STRING("middle", p.frame_names[1]);
    TEST_ASSERT_EQUAL_STRING("inner", p.frame_names[2]);

    /* --- the POSITIONS: each caller at its CALL, not at the tail -------- */
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "x: int = middle(3)"),
                            p.frame_lines[0]);
    TEST_ASSERT_EQUAL_INT64(
        (int64_t)line_containing(src, "y: int = inner(j + 1)"),
        p.frame_lines[1]);
    /* The innermost frame is at the stop itself — and the stop event's own line
     * says so, which is the cross-check the `bt` transcript makes visible by
     * printing the row next to `where`. */
    TEST_ASSERT_EQUAL_INT64((int64_t)p.want_line, p.frame_lines[2]);
    TEST_ASSERT_EQUAL_INT64(p.row_line, p.frame_lines[2]);
    /* Not the tails. This does NOT pin the accessor's `pc - 1` step-back —
     * MEASURED: dropping that leaves this case and both transcripts green,
     * because positions are stamped per STATEMENT and no statement form ends
     * with its CALL, so the resume point shares the call's row
     * (velo/lang/vmdebug.h carries the probe). It pins the weaker, still
     * worthwhile property that a caller is reported at its call and not one
     * line on, whatever the cause would be. */
    TEST_ASSERT_NOT_EQUAL_INT64((int64_t)line_containing(src, "return x"),
                                p.frame_lines[0]);
    TEST_ASSERT_NOT_EQUAL_INT64((int64_t)line_containing(src, "return y + 1"),
                                p.frame_lines[1]);
    for (int f = 0; f < 3; f++) {
        TEST_ASSERT_GREATER_THAN_INT64(0, p.frame_cols[f]);
        /* Compiled from a BUFFER, so every frame reports "the file being
         * compiled" — the same absent path the stop event carries. */
        TEST_ASSERT_EQUAL_INT64(0, p.frame_path_lens[f]);
    }

    /* --- ONE OBJECT, TWO REPRESENTATIONS -------------------------------- */
    TEST_ASSERT_EQUAL_INT64(4, p.frame_name_cg_len);
    TEST_ASSERT_EQUAL_STRING(p.frame_names[0], p.frame_name_cg);

    /* --- totality at the boundary --------------------------------------- */
    TEST_ASSERT_EQUAL_INT64(0, p.frame_name_len_oob);
    TEST_ASSERT_EQUAL_INT64(0, p.frame_line_oob);

    /* --- the selected-frame pair ---------------------------------------- */
    TEST_ASSERT_EQUAL_INT64(2, p.sel_default); /* the innermost, by default */
    TEST_ASSERT_TRUE(p.sel_set_ok);
    TEST_ASSERT_EQUAL_INT64(0, p.sel_after_set);
    TEST_ASSERT_FALSE(p.sel_set_neg);
    TEST_ASSERT_FALSE(p.sel_set_past);
    TEST_ASSERT_EQUAL_INT64(0, p.sel_after_bad); /* a refusal changes nothing */

    /* --- and the RESUME cleared it -------------------------------------- */
    TEST_ASSERT_EQUAL_INT64(0, p.step_rc[0]);
    TEST_ASSERT_EQUAL_INT64(2, p.nframes_after_resume);
    /* 1, not the 0 that was selected: the step made the stack shallower, so a
     * selection that SURVIVED and one that was cleared are different numbers
     * here. That is the whole reason the second stop is reached by an OUT. */
    TEST_ASSERT_EQUAL_INT64(1, p.sel_after_resume);
    TEST_ASSERT_EQUAL_STRING("middle", p.name_after_resume);
    /* `middle` is now the INNERMOST frame, so it is positioned at its own pc —
     * the tail after the call — where a moment ago the same frame was at the
     * call. One accessor, both arms. */
    TEST_ASSERT_EQUAL_INT64((int64_t)line_containing(src, "return y + 1"),
                            p.line_after_resume);

    TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
    TEST_ASSERT_EQUAL_STRING("10\n", out);
    free(src);
}

/* A path-less `break N` is a request against the user's source: the prelude
 * and every imported standard-library module add executable rows, on lines of
 * their own that overlap the source's, and none of them may answer it. The
 * probe asks for each of the first lines a standard-library row sits on,
 * without a path, and looks for a patched instruction in any such function
 * afterwards. */
typedef struct {
    int asked;          /* break_set calls made */
    int landed_prelude; /* breakpoints found patched into a prelude row */
} prelude_break_probe_t;

static bool
path_is_stdlib(const char *path)
{
    size_t n = path != NULL ? strlen(path) : 0;
    return n >= 2 && path[0] == '<' && path[n - 1] == '>';
}

static bool
chunk_has_prelude_row(const velo_chunk_t *chunk)
{
    for (size_t r = 0; r < chunk->npositions; r++) {
        const velo_pos_entry_t *row = &chunk->positions[r];
        if (path_is_stdlib(row->path) && row->at < chunk->count &&
            chunk->code[row->at].op == (uint8_t)VELO_OP_BREAK) {
            return true;
        }
    }
    return false;
}

static void
prelude_break_arm(const velo_lang_program_t *program, void *ctx)
{
    prelude_break_probe_t *p = (prelude_break_probe_t *)ctx;
    for (size_t i = 0; i < program->count; i++) {
        const velo_chunk_t *chunk = &program->functions[i].chunk;
        for (size_t r = 0; r < chunk->npositions && p->asked < 40; r++) {
            const velo_pos_entry_t *row = &chunk->positions[r];
            if (!path_is_stdlib(row->path)) {
                continue;
            }
            (void)velo_lang_debug_break_set(program, NULL, row->line, NULL);
            p->asked++;
            for (size_t f = 0; f < program->count; f++) {
                if (chunk_has_prelude_row(&program->functions[f].chunk)) {
                    p->landed_prelude++;
                }
            }
            (void)velo_lang_debug_break_clear_all();
        }
    }
}

static bool
prelude_break_poll(void *ctx)
{
    (void)ctx;
    velo_lang_debug_detach();
    return false;
}

static void
pathless_break_probe(const char *case_name)
{
    char *src = velo_case("debug", case_name);
    TEST_ASSERT_NOT_NULL(src);
    prelude_break_probe_t probe = {0};

    velo_lang_debug_hooks_t hooks = {
        .arm = prelude_break_arm, .poll = prelude_break_poll, .ctx = &probe};
    velo_lang_debug_attach(&hooks);
    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    char out[512] = {0};
    velo_lang_cell_t value;
    (void)velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, cap, out, sizeof out));
    velo_lang_debug_detach();

    /* The premise: the program carries prelude rows to ask about. */
    TEST_ASSERT_GREATER_THAN_INT(0, probe.asked);
    TEST_ASSERT_EQUAL_INT(0, probe.landed_prelude);
    free(src);
}

static void
test_debug_a_pathless_break_never_lands_in_the_prelude(void)
{
    pathless_break_probe("key_task_called_from_the_prelude");
}

static void
test_debug_a_pathless_break_never_lands_in_an_imported_stdlib_module(void)
{
    pathless_break_probe("key_stdlib_import");
}

/* A PRELUDE FRAME KEEPS ITS POSITION in the debugger: a fault skips it
 * (corollary 8 of the position rule), a backtrace does not. */
static void
test_debug_repl_a_prelude_frame_keeps_its_position(void)
{
    char *src = velo_case("debug", "key_task_called_from_the_prelude");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "return w", .mode = D2_MODE_FRAMES};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));

    TEST_ASSERT_TRUE(p.saw_stop);
    TEST_ASSERT_EQUAL_INT64(3, p.row_nframes);
    TEST_ASSERT_EQUAL_STRING("main", p.frame_names[0]);
    TEST_ASSERT_EQUAL_STRING("k", p.frame_names[2]);
    TEST_ASSERT_GREATER_THAN_INT64(0, p.frame_lines[1]);
    TEST_ASSERT_GREATER_THAN_INT64(0, p.frame_cols[1]);
    TEST_ASSERT_EQUAL_INT64((int64_t)strlen("<prelude>"), p.frame_path_lens[1]);
    free(src);
}

/*
 * THE ARRAY ROWS REDUCE A BLOCK AND ITS VIEWS (D2 slice 4, DEC-D2-STATS (a)) —
 * the VM arm of what the scripted `inspect` transcripts pin natively, and the
 * arm parity cannot reach: both backends call this one C core, so a shared
 * wrong answer is invisible there by construction (DEC-D2-BINDING (c)).
 *
 * THE FIXTURE IS THE PIN, and the obvious fixture is not the right one. §7 S4
 * named "a base array and a TRANSPOSED view" — but a transpose visits exactly
 * the same element SET as its base, and `count`, `min`, `max` and `nan_count`
 * do not depend on the order it visits them in. Measured on the emitter's own
 * numbers: base and transpose agree in all five columns, so a flat scan passes
 * that pair. The discriminating view is `col`, a SLICE OF THE TRANSPOSE:
 * `{3, 6, 9}`, a stride apart, which a flat read from the block's base reports
 * as `{1, 2, 3}` and one from the view's own offset as `{3, 4, 5}`. Both
 * differ here in `max` and `mean`. `flipped` is kept beside it because "a view
 * and its base agree" is a real property, not because it discriminates.
 *
 * That is slice 2's rule applied to a READER: a command issued — or a datum
 * read — where the alternatives would answer the same is evidence about
 * nothing.
 */
static void
test_debug_repl_array_rows_reduce_a_block_and_its_views(void)
{
    char *src = velo_case("debug", "arrays_and_views_at_a_stop");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "print(n)", .mode = D2_MODE_ARRAY};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));
    TEST_ASSERT_TRUE(p.saw_stop);

    /* WHAT EACH LOCAL MUST REDUCE TO, hand-computed from the fixture rather
     * than from a second implementation — the tensorkern.h rule, for the same
     * reason: an expectation the code produced is not an expectation. `t` is
     * 1..9 row-major; `flipped` is its transpose (the same nine elements);
     * `col` is row 2 of that transpose, i.e. t's third COLUMN, `{3, 6, 9}`.
     * `f` is `{1.5, -2.5, NaN, 4.0}`, whose range and mean are over the three
     * finite elements alone and whose NaN is counted beside them. `half` is
     * F16, so it only reaches a statistic through the widening accessor.
     * `wide` holds an INFINITY (1e40 overflows binary32) and is the pin for
     * the clause that says an Inf is NOT excluded: it is an ordering extreme,
     * so it IS the max and it carries the mean, and it is not a NaN. */
    const struct {
        const char *name;
        const char *dtype;
        int64_t count;
        int64_t nan_count;
        int64_t ndim;
        int64_t dims[2];
        double min;
        double max;
        double mean;
    } want[D2_MAX_ARRAYS] = {
        {"t", "I32", 9, 0, 2, {3, 3}, 1.0, 9.0, 5.0},
        {"flipped", "I32", 9, 0, 2, {3, 3}, 1.0, 9.0, 5.0},
        {"col", "I32", 3, 0, 2, {1, 3}, 3.0, 9.0, 6.0},
        {"f", "F32", 4, 1, 1, {4, 0}, -2.5, 4.0, 1.0},
        {"half", "F16", 2, 0, 1, {2, 0}, 0.5, 2.5, 1.5},
        /* NOT `static`, because of this row: +Inf has no constant expression
         * without <math.h>, and the bit pattern comes from a call. */
        {"wide", "F32", 3, 0, 1, {3, 0}, -2.0, d2_inf(), d2_inf()},
    };
    for (int a = 0; a < D2_MAX_ARRAYS; a++) {
        const d2_array_row_t *got = &p.arrays[a];
        TEST_ASSERT_EQUAL_INT64_MESSAGE(0, got->rc, want[a].name);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want[a].dtype, got->dtype,
                                         want[a].name);
        /* BOTH C SYMBOLS OF THE `str` ROW hand back the same bytes. The
         * transcripts exercise the `velo_cgstr` arm (they run `dbg.gen.c`) and
         * the VM's `fn` the bytes arm, which leaves "the two agree" unpinned
         * in the middle — the very thing two symbols per row exist to
         * guarantee. */
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want[a].dtype, got->dtype_cg,
                                         want[a].name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE((int64_t)strlen(want[a].dtype),
                                        got->dtype_cg_len, want[a].name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(want[a].count, got->count,
                                        want[a].name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(want[a].nan_count, got->nan_count,
                                        want[a].name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(want[a].ndim, got->ndim, want[a].name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(want[a].dims[0], got->dims[0],
                                        want[a].name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(want[a].dims[1], got->dims[1],
                                        want[a].name);
        /* An axis past the rank is 0, never a neighbour's extent. */
        TEST_ASSERT_EQUAL_INT64_MESSAGE(0, got->dim_oob, want[a].name);
        /* EXACT, not within a tolerance: every value in the fixture is exactly
         * representable in binary64 and in its own storage format, so a mean
         * that only agreed to a few digits would mean the accumulation is
         * wrong somewhere the printed transcript cannot show. */
        D2_EQ_F(want[a].min, got->min, want[a].name);
        D2_EQ_F(want[a].max, got->max, want[a].name);
        D2_EQ_F(want[a].mean, got->mean, want[a].name);
    }
    /* THE COLUMN VIEW IS NOT ITS BASE, spelled as a relation rather than left
     * implicit in the table: this is the whole reason the fixture has a `col`,
     * and a future edit that made the two agree would silently remove the
     * slice's only teeth against a flat scan. */
    TEST_ASSERT_NOT_EQUAL_INT64(p.arrays[0].count, p.arrays[2].count);
    TEST_ASSERT_TRUE(p.arrays[0].mean != p.arrays[2].mean);
    /* …and a TRANSPOSE is: same elements, another order. */
    TEST_ASSERT_EQUAL_INT64(p.arrays[0].count, p.arrays[1].count);
    D2_EQ_F(p.arrays[0].mean, p.arrays[1].mean, "transpose");

    /* THE THREE REFUSALS. `later` is bound below the stop, so its slot is both
     * unbound and not-an-Array; 3 outranking 4 is what this asserts. */
    TEST_ASSERT_EQUAL_INT64(4, p.arr_rc_not_array);
    TEST_ASSERT_EQUAL_INT64(3, p.arr_rc_unbound);
    TEST_ASSERT_EQUAL_INT64(2, p.arr_rc_no_slot);
    /* AND THE LATCH IS EMPTY AFTERWARDS, which is its whole safety property: a
     * column that kept the last SUCCESS's numbers would report `half`'s
     * statistics under a name that has none. */
    TEST_ASSERT_EQUAL_INT64(0, p.arr_count_after_refusal);
    TEST_ASSERT_EQUAL_INT64(0, p.arr_ndim_after_refusal);
    TEST_ASSERT_EQUAL_INT64(0, p.arr_dtype_len_after_refusal);
    TEST_ASSERT_TRUE(p.arr_min_after_refusal != p.arr_min_after_refusal);

    TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
    TEST_ASSERT_EQUAL_STRING("7\n", out);
    free(src);
}

/*
 * THE PICKER ROWS ENUMERATE AND FILTER (D2 slice 5) — the VM arm of what the
 * scripted `tasks` / `target` transcripts pin natively, and, as for every other
 * D2 row, the arm parity cannot reach: both backends call this one C core, so a
 * shared wrong answer is invisible there by construction (DEC-D2-BINDING (c)).
 *
 * TWO RUNS OF ONE FIXTURE, and the pairing is the design rather than a
 * duplication. §7 S5's claim is that a `target` makes a breakpoint stop one
 * task and NOT another, and neither half is evidence alone: a run that stops
 * proves nothing about filtering, and a run that does not stop proves nothing
 * unless the same site demonstrably stops under the other target. So the two
 * runs differ in exactly one call — which id `d2_snapshot_pick` leaves
 * installed before it resumes — and assert opposite outcomes at the SAME
 * second breakpoint. That is S2 deviation 10's rule ("place the command where
 * the alternatives would answer differently") applied to a filter.
 *
 * THE ENUMERATION HALF IS THE "CURSOR UNCHANGED" CLAIM, VERIFIED. §7 S5 says
 * S5 "reuses the shipped slice-1 cursor unchanged", which is true of the rows
 * and NOT of the caller: `tasks_request` takes a scheduler id, and the only
 * row that could have supplied one — `num_schedulers()` — reports what a shell
 * DISPATCHER installed and is 0 inside a `velo --debug` line. What this case
 * pins is that `debuggee_scheduler()` names a scheduler the cursor answers
 * about, and that the answer contains the stopped task parked on the
 * debugger's future beside children still on the ready band.
 */
static void
test_debug_repl_picker_rows_enumerate_and_filter(void)
{
    char *src = velo_case("debug", "two_children_at_a_stop");
    TEST_ASSERT_NOT_NULL(src);

    for (int skip = 0; skip < 2; skip++) {
        d2_probe_t p = {.marker = "total = await a + await b",
                        .second_marker = "print(total)",
                        .second_line = 0,
                        .mode = D2_MODE_PICK,
                        .pick_skip = skip != 0};
        char out[256] = {0};
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));
        const d2_pick_t *k = &p.pick;

        TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.arm_break_rc);
        TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.second_break_rc);
        TEST_ASSERT_TRUE(p.saw_stop);
        /* Before any scheduler exists — the pre-run prompt's own answer. */
        TEST_ASSERT_EQUAL_INT64(-1, p.arm_sched);

        /* --- the enumeration ------------------------------------------- */
        /* NOT compared to a literal 0: the id a scheduler gets depends on how
         * many this file's earlier cases created, so the property is that the
         * locator names one the CURSOR answers about. */
        TEST_ASSERT_GREATER_OR_EQUAL_INT64(0, k->sched);
        TEST_ASSERT_EQUAL_INT64(3, k->rows);
        /* THE ROWS DIFFER IN BOTH VISIBLE COLUMNS, which is what makes them
         * evidence: two children still on the ready band and the entry task
         * parked on the debugger's future. Over rows that agreed, a column
         * that read the wrong index would answer correctly by accident. */
        int seen_stopped = 0;
        int seen_ready = 0;
        for (int64_t i = 0; i < k->rows; i++) {
            TEST_ASSERT_NOT_EQUAL_INT64(0, k->ids[i]);
            if (k->ids[i] == k->stopped_id) {
                seen_stopped++;
                TEST_ASSERT_EQUAL_INT64(VELO_TASK_REPORT_FUTURE, k->states[i]);
            } else {
                seen_ready++;
                TEST_ASSERT_EQUAL_INT64(VELO_TASK_REPORT_READY, k->states[i]);
            }
        }
        TEST_ASSERT_EQUAL_INT(1, seen_stopped);
        TEST_ASSERT_EQUAL_INT(2, seen_ready);
        TEST_ASSERT_NOT_EQUAL_INT64(0, k->child_id);
        TEST_ASSERT_NOT_EQUAL_INT64(k->stopped_id, k->child_id);

        /* --- the target set -------------------------------------------- */
        /* The DEFAULT is the entry task ALONE, which is the two bools
         * together: one of them alone would pass a filter that admitted
         * everything or nothing. */
        TEST_ASSERT_TRUE(k->has_entry_before);
        TEST_ASSERT_FALSE(k->has_child_before);
        TEST_ASSERT_EQUAL_INT64(0, k->set_rc);
        TEST_ASSERT_EQUAL_INT64(1, k->count_after_set);
        TEST_ASSERT_EQUAL_INT64(k->child_id, k->id_after_set);
        TEST_ASSERT_EQUAL_INT64(0, k->id_past_set);
        /* AN EXPLICIT SET REPLACES rather than adds, which is what makes the
         * verb a PICKER — and the entry task losing its default place is the
         * only way to see it. */
        TEST_ASSERT_TRUE(k->has_child_after);
        TEST_ASSERT_FALSE(k->has_entry_after);
        /* The RANGE guard, issued after a success so that "installs nothing"
         * is a different reading from "nothing was installed". */
        TEST_ASSERT_EQUAL_INT64(2, k->set_zero_rc);
        TEST_ASSERT_EQUAL_INT64(1, k->count_after_zero);
        TEST_ASSERT_EQUAL_INT64(0, k->default_rc);
        TEST_ASSERT_EQUAL_INT64(0, k->count_after_default);
        TEST_ASSERT_TRUE(k->has_entry_after_default);
        TEST_ASSERT_EQUAL_INT64(0, k->set_final_rc);

        /* --- and what the filter then did ------------------------------ */
        if (skip == 0) {
            /* The entry task is the installed target, so the second
             * breakpoint stops it — and the set is still there, which is the
             * contrast with the SELECTED FRAME that every resume clears. */
            TEST_ASSERT_EQUAL_INT(2, p.stops);
            TEST_ASSERT_EQUAL_INT64(1, k->count_at_second);
            TEST_ASSERT_EQUAL_INT64(k->stopped_id, k->id_at_second);
        } else {
            /* THE SKIP. The same site, reached by the same task on the same
             * fixture, with only the installed id changed: no second stop. */
            TEST_ASSERT_EQUAL_INT(1, p.stops);
            TEST_ASSERT_EQUAL_INT64(0, k->count_at_second);
        }
        TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
        TEST_ASSERT_EQUAL_STRING("13\n", out);
    }
    free(src);
}

/*
 * THE STOPPED-TASK SHIM ANSWERS ONLY WHILE A TASK IS STOPPED, and this is the
 * one shape that can say so. Between two hits of a breakpoint in a LOOP the
 * task is registered, RUNNING, and still carries a resolved stop event — so a
 * shim that looked the task up without asking whether it is stopped would hand
 * back a live VM's frames, whose innermost `pc` is written back only at a
 * suspend (velo/lang/vmdebug.h's own warning). Memory-safe, and a torn
 * snapshot, which is the worse kind of wrong answer.
 *
 * The window is what makes it pinnable at all: after the LAST stop the task
 * finishes and its registry slot goes, so the lookup answers NULL for the
 * ordinary reason and the term stops doing any work.
 */
static void
test_debug_stopped_vm_is_silent_while_the_task_runs(void)
{
    char *src = velo_case("debug", "locals_across_a_loop_back_edge");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "inner: int = i * 10", .mode = D2_MODE_LOOP};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d2(src, &p, out, sizeof out));

    /* Three turns of the loop, so at least two windows between stops. */
    TEST_ASSERT_GREATER_THAN_INT(1, p.stops);
    TEST_ASSERT_TRUE(p.vm_at_stop);
    TEST_ASSERT_TRUE(p.vm_matches_registry);
    TEST_ASSERT_FALSE(p.vm_when_running);
    TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
    TEST_ASSERT_EQUAL_STRING("66\n", out);
    free(src);
}

/*
 * `quit` = KILL THE DEBUGGEE (DEC-D2-ABANDON-POLICY (c)). The teeth are the
 * ABSENCE: the statement after the breakpoint never runs, so the program's
 * second line of output is missing — and the session is left with no stop to
 * abandon, which is the whole reason this is safe where a detach is not.
 */
static void
test_debug_repl_quit_kills_the_entry_task(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);

    d2_probe_t p = {.marker = "x = x + 1", .mode = D2_MODE_KILL};
    char out[512] = {0};
    (void)run_d2(src, &p, out, sizeof out);

    TEST_ASSERT_TRUE(p.saw_stop);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_QUIT_OK, p.quit_verdict);
    TEST_ASSERT_TRUE(p.kill_accepted);
    /* The run ended because the DEBUGGEE died, not because the controller's
     * self-bound tripped — which is what makes the wait bounded rather than
     * lucky. */
    TEST_ASSERT_TRUE(p.retired_on_dead_debuggee);
    TEST_ASSERT_LESS_THAN_INT(200, p.polls);
    TEST_ASSERT_FALSE(velo_lang_debug_stopped(NULL));
    /* Killed at the breakpoint: `print(x)` never ran. */
    TEST_ASSERT_EQUAL_STRING("before\n", out);
    free(src);
}

/*
 * THE LOCATOR ANSWERS "NONE" BEFORE THE FIRST ATTACH IN THE PROCESS, and this
 * case has to run FIRST for that to mean anything (D2 slice 5, review).
 *
 * `velo_lang_debug_debuggee_scheduler` has two belts on one field: the
 * `attached` term, and the `-1` that `velo_lang_debug_detach` and
 * `velo_lang_debug_disarm` write. Only the second is pinned by the picker case
 * — and once ANY case in this file has attached and detached, the field holds
 * -1 whether or not the `attached` term is there, so the totality case twenty
 * rungs down passes with it deleted. MEASURED: dropping the term left this
 * file, test_lang_codegen, the system suite and both generated-unit gates
 * green, while a session-free program reported scheduler 0 — a REAL id, which
 * is exactly what the term exists to prevent, because a zero-initialised
 * session's field IS 0.
 *
 * So the only place the term can be seen is here: before anything in this
 * process has attached, with the aggregate still as the loader left it.
 */
static void
test_debug_debuggee_scheduler_is_none_before_the_first_attach(void)
{
    TEST_ASSERT_FALSE(velo_lang_debug_attached());
    TEST_ASSERT_EQUAL_INT64(-1, velo_debuglang_debuggee_scheduler());
}

/*
 * N13, AND THE SLICE THAT MADE IT REACHABLE IS D2 S6.
 *
 * `velo_lang_debug_disarm` clears the recorded debuggee scheduler, and D2 slice
 * 5 shipped that line on the review's prescription with the finding "measured
 * INERT": under DEC-D2-TOPOLOGY (a) the controller is gone by the time anything
 * could ask, and the `attached` term in
 * @ref velo_lang_debug_debuggee_scheduler covers the rest, because that
 * topology's driver detaches from inside the poll hook before the run ever
 * disarms. So the field could hold a destroyed scheduler's id with nothing able
 * to read it.
 *
 * THE SHELL ARM IS THE SHAPE THAT REACHES IT — one session, several runs, a
 * REPL the retired controller does not drive — and the answer would not be
 * merely stale but WRONG in a specific way: `tasks` calls
 * `tasks_request(debuggee_scheduler())`, and in a shell server the ids below
 * the debuggee's belong to the SHELL's own cluster, so a stale id enumerates
 * the shell's tasks under the heading `scheduler N` as though they were the
 * program's.
 *
 * PINNED HERE RATHER THAN THROUGH THE SHELL, because this is where it can be
 * made exact: the sequence is attach → record → disarm → still attached, which
 * a driver reaches only by accident and a case reaches on purpose. Deleting the
 * clear in `velo_lang_debug_disarm` fails the second assertion.
 */
static void
test_debug_disarm_clears_the_debuggee_scheduler(void)
{
    static const velo_lang_debug_hooks_t quiet = {
        .arm = NULL, .poll = NULL, .ctx = NULL};
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);

    velo_lang_debug_attach(&quiet);
    velo_lang_debug_controller_queue(sched);
    TEST_ASSERT_EQUAL_INT64((int64_t)sched->header.task_id,
                            velo_debuglang_debuggee_scheduler());

    /* THE SESSION SURVIVES THE DISARM, which is the whole point: a disarm ends
     * a RUN, a detach ends a SESSION, and the field is a per-run fact. */
    velo_lang_debug_disarm();
    TEST_ASSERT_TRUE(velo_lang_debug_attached());
    TEST_ASSERT_EQUAL_INT64(-1, velo_debuglang_debuggee_scheduler());

    velo_lang_debug_detach();
    velo_scheduler_destroy(sched);
}

/* ------------------------------------------------- D3-S2: pause + breakpoints
 *
 * (a) `interrupt` — the DAP `pause`: stop a RUNNING target at its next
 * statement, reason PAUSE. (b) the breakpoint surface a DAP replace-set needs:
 * enumeration (break_line/break_path) and clear-while-stopped-minus-the-active-
 * site (break_clear_others). Recorded-not-asserted inside the hooks for the
 * longjmp reason the kill case's comment gives; the body asserts.
 */
typedef struct {
    /* config */
    const char *bp_marker;       /* a breakpoint to set in arm, or NULL */
    const char *bp_marker2;      /* a second one, or NULL */
    bool interrupt_first_poll;   /* arm a pause at the first RUNNING poll */
    bool double_interrupt;       /* issue interrupt() twice at that poll */
    bool interrupt_when_stopped; /* issue interrupt() at the first stop */
    bool clear_others_at_stop;   /* break_clear_others() at the first stop */
    bool clear_others_in_arm;    /* break_clear_others() with nothing stopped */

    /* resolved + arm results */
    uint32_t bp_line, bp_line2;
    velo_lang_debug_break_t set_rc, set_rc2;
    /* an enumeration snapshot the arm takes over the installed set */
    int64_t enum_count;
    int64_t enum_line0, enum_line1;
    int64_t enum_path0_len, enum_path1_len;
    int64_t enum_line_oob; /* break_line past the count — 0 */

    /* running observations */
    int polls;
    int settle_from;
    bool interrupt_issued;
    int64_t interrupt_rc;  /* the row's answer, first call */
    int64_t interrupt_rc2; /* second call (double, or when-stopped) */
    int nstops;
    velo_lang_debug_stop_reason_t reasons[8];
    uint32_t lines[8];
    int64_t clear_rc;          /* break_clear_others() return */
    int64_t count_after_clear; /* break_count() after it */
} d3_probe_t;

static void
d3_arm(const velo_lang_program_t *program, void *ctx)
{
    d3_probe_t *p = (d3_probe_t *)ctx;
    if (p->bp_marker != NULL) {
        p->set_rc = velo_lang_debug_break_set(program, NULL, p->bp_line, NULL);
    }
    if (p->bp_marker2 != NULL) {
        p->set_rc2 =
            velo_lang_debug_break_set(program, NULL, p->bp_line2, NULL);
    }
    /* THE ENUMERATION SNAPSHOT, through the ROW symbols dap.velo will call. */
    p->enum_count = velo_debuglang_break_count();
    p->enum_line0 = velo_debuglang_break_line(0);
    p->enum_line1 = velo_debuglang_break_line(1);
    size_t l0 = 0;
    size_t l1 = 0;
    (void)velo_lang_debug_break_path(0, &l0);
    (void)velo_lang_debug_break_path(1, &l1);
    p->enum_path0_len = (int64_t)l0;
    p->enum_path1_len = (int64_t)l1;
    p->enum_line_oob = velo_debuglang_break_line(p->enum_count);
    if (p->clear_others_in_arm) {
        /* NOTHING IS STOPPED HERE (the arm runs before any task). So
         * break_clear_others clears EVERY breakpoint and keeps none — the same
         * as break_clear_all — which is what lets the program below run clean
         * with no stop to strand it. */
        p->clear_rc = (int64_t)velo_lang_debug_break_clear_others();
        p->count_after_clear = velo_debuglang_break_count();
    }
}

static bool
d3_poll(void *ctx)
{
    d3_probe_t *p = (d3_probe_t *)ctx;
    if (++p->polls > 300) {
        velo_lang_debug_detach();
        return false;
    }
    velo_lang_debug_stop_t ev;
    if (velo_lang_debug_stopped(&ev)) {
        int k = p->nstops;
        if (k < 8) {
            p->reasons[k] = ev.reason;
            p->lines[k] = ev.line;
        }
        p->nstops++;
        if (k == 0) {
            if (p->interrupt_when_stopped) {
                /* A pause while a task is stopped is the defined no-op. */
                p->interrupt_rc = velo_debuglang_interrupt();
            }
            if (p->clear_others_at_stop) {
                p->clear_rc = (int64_t)velo_lang_debug_break_clear_others();
                p->count_after_clear = velo_debuglang_break_count();
            }
        }
        (void)velo_lang_debug_resume(ev.task_id);
        p->settle_from = p->polls;
        return true;
    }
    /* RUNNING: the window a pause is armed in. The controller is queued ahead
     * of the entry task (FIFO), so the first poll runs before the debuggee's
     * first statement — arming here lands the pause on that first statement. */
    if (p->interrupt_first_poll && !p->interrupt_issued) {
        p->interrupt_issued = true;
        p->interrupt_rc = velo_debuglang_interrupt();
        if (p->double_interrupt) {
            p->interrupt_rc2 = velo_debuglang_interrupt();
        }
        return true;
    }
    /* KEEP POLLING A WHILE AFTER A STOP so the resume-through-the-patch runs
     * (the slice-2 lesson: detaching in the resume's own dispatch un-patches
     * the site before the woken task executes it). Otherwise retire once the
     * debuggee has finished, so the engine can exit rather than spin. */
    if (p->nstops > 0 && p->polls <= p->settle_from + 20) {
        return true;
    }
    if (!velo_lang_debug_debuggee_alive()) {
        velo_lang_debug_detach();
        return false;
    }
    return true;
}

static velo_error_code_t
run_d3(const char *src, d3_probe_t *p, char *out, size_t out_sz)
{
    if (p->bp_marker != NULL) {
        p->bp_line = line_containing(src, p->bp_marker);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, p->bp_line);
    }
    if (p->bp_marker2 != NULL) {
        p->bp_line2 = line_containing(src, p->bp_marker2);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, p->bp_line2);
    }
    velo_lang_debug_hooks_t hooks = {.arm = d3_arm, .poll = d3_poll, .ctx = p};
    velo_lang_debug_attach(&hooks);
    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    velo_error_code_t rc =
        velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, cap, out, out_sz));
    velo_lang_debug_detach();
    return rc;
}

/*
 * (a) `interrupt` — the DAP pause. Armed from a RUNNING state (the first poll,
 * before the entry task's first dispatch), it stops the debuggee at its very
 * next statement with reason PAUSE, and — the load-bearing half — the program
 * then produces the SAME output an un-paused run does: a pause changes WHEN a
 * program runs, never WHAT it computes.
 */
static void
test_debug_interrupt_pauses_a_running_target_at_its_next_statement(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    d3_probe_t p = {.interrupt_first_poll = true};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d3(src, &p, out, sizeof out));

    TEST_ASSERT_TRUE(p.interrupt_issued);
    TEST_ASSERT_EQUAL_INT64(0, p.interrupt_rc); /* armed */
    /* Exactly one stop, and it is a PAUSE — no breakpoint, no step. */
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    TEST_ASSERT_EQUAL_INT((int)VELO_LANG_DEBUG_STOP_PAUSE, (int)p.reasons[0]);
    /* At the FIRST statement — the next one the running target reached. */
    TEST_ASSERT_EQUAL_UINT32(line_containing(src, "print(\"before\")"),
                             p.lines[0]);
    /* Identical output: the displaced instruction ran, and the sites the pause
     * patched all run through once it is consumed. */
    TEST_ASSERT_EQUAL_STRING(plain, out);
    TEST_ASSERT_EQUAL_STRING("before\n42\n", out);
    free(src);
}

/*
 * A pause while a task is STOPPED is the defined no-op — there is nothing to
 * pause. The debuggee is stopped at a breakpoint; interrupt() answers 1 and
 * changes nothing, so the continue below runs to the end with no second stop.
 */
static void
test_debug_interrupt_while_stopped_is_a_no_op(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    d3_probe_t p = {.bp_marker = "x = x + 1", .interrupt_when_stopped = true};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d3(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT64(1, p.interrupt_rc); /* STOPPED: no-op */
    /* One stop only — the breakpoint. The no-op armed no pause, so nothing
     * stopped the statement after the resume. */
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    TEST_ASSERT_EQUAL_INT((int)VELO_LANG_DEBUG_STOP_BREAKPOINT,
                          (int)p.reasons[0]);
    TEST_ASSERT_EQUAL_STRING("before\n42\n", out);
    free(src);
}

/*
 * A SECOND interrupt while one is already outstanding is the defined no-op: the
 * first arms the pause (0), the second answers 2 and re-arms the identical
 * landing. The result is still one PAUSE stop at the next statement.
 */
static void
test_debug_a_second_interrupt_while_pending_is_a_no_op(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);
    d3_probe_t p = {.interrupt_first_poll = true, .double_interrupt = true};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d3(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT64(0, p.interrupt_rc);  /* armed */
    TEST_ASSERT_EQUAL_INT64(2, p.interrupt_rc2); /* PENDING: no-op */
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    TEST_ASSERT_EQUAL_INT((int)VELO_LANG_DEBUG_STOP_PAUSE, (int)p.reasons[0]);
    TEST_ASSERT_EQUAL_STRING("before\n42\n", out);
    free(src);
}

/*
 * (b) THE ENUMERATION ROWS, plus break_clear_others with NOTHING stopped. Two
 * breakpoints on known lines: break_count is 2, break_line reports each line in
 * slot order, break_path is empty for this single-file program (its path is the
 * file being compiled, which the position table records as absent), and an
 * index past the count reads 0. With no task stopped, break_clear_others clears
 * everything and returns 0 — equivalent to break_clear_all.
 */
static void
test_debug_break_rows_enumerate_and_clear_others_with_nothing_stopped(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);

    d3_probe_t p = {.bp_marker = "print(\"before\")",
                    .bp_marker2 = "print(x)",
                    .clear_others_in_arm = true};
    char out[512] = {0};
    /* The arm sets two breakpoints, snapshots the enumeration, then clears them
     * (nothing is stopped), so the program runs clean to completion. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d3(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc2);
    TEST_ASSERT_EQUAL_INT64(2, p.enum_count);
    TEST_ASSERT_EQUAL_INT64((int64_t)p.bp_line, p.enum_line0);
    TEST_ASSERT_EQUAL_INT64((int64_t)p.bp_line2, p.enum_line1);
    /* A single-file program's every breakpoint is in the file being compiled,
     * whose path the table records as NULL — so break_path is empty. */
    TEST_ASSERT_EQUAL_INT64(0, p.enum_path0_len);
    TEST_ASSERT_EQUAL_INT64(0, p.enum_path1_len);
    /* An index past the count is total: 0, not past the array. */
    TEST_ASSERT_EQUAL_INT64(0, p.enum_line_oob);
    /* break_clear_others with nothing stopped clears everything, returns 0. */
    TEST_ASSERT_EQUAL_INT64(0, p.clear_rc);
    TEST_ASSERT_EQUAL_INT64(0, p.count_after_clear);
    /* Program ran clean once the breakpoints were cleared. */
    TEST_ASSERT_EQUAL_STRING("before\n42\n", out);
    free(src);
}

/*
 * THE S2-HAZARD BOUNDARY, PROVEN. A loop whose body carries a breakpoint, plus
 * a second breakpoint after the loop. The task stops at the loop-body site (the
 * ACTIVE site — the pc it will resume through); break_clear_others clears the
 * OTHER breakpoint and KEEPS the active one, returning 1. The continue then
 * works AND the active site keeps stopping every iteration — proving the active
 * patch survived the clear uncorrupted, and the swallowed-stop hazard did not
 * fire. The teeth: neutering the active-site skip un-patches the active site
 * under the stopped task, the loop finishes without re-stopping, and nstops
 * collapses from 3 to 1.
 */
static void
test_debug_break_clear_others_keeps_the_active_site_and_continue_works(void)
{
    char *src = velo_case("debug", "step_after_clearing_a_breakpoint");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    d3_probe_t p = {.bp_marker = "i = i + 1",
                    .bp_marker2 = "print(i)",
                    .clear_others_at_stop = true};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d3(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc2);
    /* clear_others KEPT exactly the active site (the loop-body breakpoint) and
     * removed the other (print(i)). */
    TEST_ASSERT_EQUAL_INT64(1, p.clear_rc);
    TEST_ASSERT_EQUAL_INT64(1, p.count_after_clear);
    /* The active site kept stopping — three loop iterations, every one at the
     * loop-body line, every one a breakpoint. A swallowed stop would show fewer
     * (the teeth: with the active-site guard neutered this is 1). */
    TEST_ASSERT_EQUAL_INT(3, p.nstops);
    uint32_t body = line_containing(src, "i = i + 1");
    for (int k = 0; k < 3; k++) {
        TEST_ASSERT_EQUAL_UINT32(body, p.lines[k]);
        TEST_ASSERT_EQUAL_INT((int)VELO_LANG_DEBUG_STOP_BREAKPOINT,
                              (int)p.reasons[k]);
    }
    /* print(i)'s breakpoint was cleared, so the run finished it without a stop,
     * and the output is byte-identical to an un-debugged run. */
    TEST_ASSERT_EQUAL_STRING(plain, out);
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    free(src);
}

/*
 * THE OTHER HALF OF THE S2 BOUNDARY: when the stop is NOT at a breakpoint — a
 * PAUSE here (a step behaves identically) — NO breakpoint is the active site,
 * so break_clear_others clears EVERY breakpoint and returns 0. The resume site
 * is a step-table patch this never touches, so the continue still completes.
 * This pins active_owning_bp_slot's reason gate, which the keep-the-active-site
 * case cannot reach (that one always stops AT a breakpoint).
 */
static void
test_debug_break_clear_others_clears_all_after_a_non_breakpoint_stop(void)
{
    char *src = velo_case("debug", "pause_and_continue");
    TEST_ASSERT_NOT_NULL(src);

    char plain[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_captured(src, plain, sizeof plain));
    velo_scheduler_reset_ids();

    /* Two breakpoints on LATER statements, and a pause that lands FIRST — at
     * `print("before")`, which is not a breakpoint. So the stop's active site
     * is a step-table patch, not a breakpoint. */
    d3_probe_t p = {.bp_marker = "x = x + 1",
                    .bp_marker2 = "print(x)",
                    .interrupt_first_poll = true,
                    .clear_others_at_stop = true};
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_d3(src, &p, out, sizeof out));

    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_DEBUG_BREAK_OK, p.set_rc2);
    TEST_ASSERT_EQUAL_INT64(0, p.interrupt_rc); /* armed */
    /* The one stop is a PAUSE at the first statement — not a breakpoint. */
    TEST_ASSERT_EQUAL_INT(1, p.nstops);
    TEST_ASSERT_EQUAL_INT((int)VELO_LANG_DEBUG_STOP_PAUSE, (int)p.reasons[0]);
    TEST_ASSERT_EQUAL_UINT32(line_containing(src, "print(\"before\")"),
                             p.lines[0]);
    /* No breakpoint is the active site, so clear_others cleared BOTH and kept
     * none — the reason gate's != BREAKPOINT branch. */
    TEST_ASSERT_EQUAL_INT64(0, p.clear_rc);
    TEST_ASSERT_EQUAL_INT64(0, p.count_after_clear);
    /* The continue still completed: the resume site (a step patch) was never
     * touched, and the cleared breakpoints never stopped it. */
    TEST_ASSERT_EQUAL_STRING(plain, out);
    TEST_ASSERT_EQUAL_STRING("before\n42\n", out);
    free(src);
}

/* DEC-DC-9 (a) on the VM, gitea #154 S4: a TERMINATE of the ENTRY task runs
 * its cancel chain. Nothing in the language TERMINATEs `main`; a debug
 * session's kill can, from its poll hook (an ordinary task dispatch). No
 * breakpoint — the task is parked in its `sleep`, not stopped, so this is
 * the `kill` / supervisor / engine-shutdown shape, not the debugger's own
 * (a STOPPED task runs no chain, S2). The native twin is test_lang_codegen's
 * SIGNAL_DRIVER run of the same case; the absolute output is the pin. */
typedef struct {
    int polls;
    bool killed;
    bool kill_accepted;
    bool retired_on_dead_debuggee;
} kill_probe_t;

static bool
kill_probe_poll(void *ctx)
{
    kill_probe_t *p = (kill_probe_t *)ctx;
    p->polls++;
    if (!p->killed && p->polls >= 10) {
        /* By the tenth poll `main` and `kid` have both run to their parks:
         * the controller was queued first, then each parks in one slice. */
        p->killed = true;
        p->kill_accepted = velo_lang_debug_kill_debuggee();
        return true;
    }
    if (p->killed && !velo_lang_debug_debuggee_alive()) {
        p->retired_on_dead_debuggee = true;
        velo_lang_debug_detach();
        return false;
    }
    if (p->polls > 50000000) {
        velo_lang_debug_detach(); /* a bound, never the ordinary exit */
        return false;
    }
    return true;
}

void
test_debug_kill_of_a_parked_entry_runs_its_cancel_chain(void)
{
    char *src = velo_case("codegen", "defer_on_cancel_top_level_terminate");
    TEST_ASSERT_NOT_NULL(src);
    kill_probe_t probe = {0};
    velo_lang_debug_hooks_t hooks = {.poll = kill_probe_poll, .ctx = &probe};
    velo_lang_debug_attach(&hooks);
    char out[512] = {0};
    int saved_fd = -1;
    FILE *cap = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(cap);
    velo_lang_cell_t value;
    (void)velo_lang_run_source_vm(src, strlen(src), "main", &value, NULL);
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, cap, out, sizeof out));
    velo_lang_debug_detach();
    free(src);
    TEST_ASSERT_TRUE(probe.kill_accepted);
    TEST_ASSERT_TRUE(probe.retired_on_dead_debuggee);
    TEST_ASSERT_EQUAL_STRING("OWNER\nKID\nmain block defer ran\n"
                             "kid defer ran\nmain top defer ran\n",
                             out);
}

int
main(void)
{
    UNITY_BEGIN();
    /* FIRST, and the case's own comment says why: after any attach/detach the
     * reset makes it pass either way. */
    RUN_TEST(test_debug_debuggee_scheduler_is_none_before_the_first_attach);
    /* SECOND, and for the same reason: it asserts about a NEVER-RUN session,
     * so a case that has already left one attached would mask it. */
    RUN_TEST(test_debug_disarm_clears_the_debuggee_scheduler);
    RUN_TEST(test_debug_breakpoint_pauses_then_continues_with_identical_output);
    RUN_TEST(test_debug_break_clear_all_refuses_while_a_task_is_stopped);
    RUN_TEST(test_debug_kill_of_a_paused_task_unwinds_and_clears_the_stop);
    RUN_TEST(test_debug_break_set_refuses_a_dunder_body);
    RUN_TEST(test_debug_break_set_refuses_a_generator_body);
    RUN_TEST(test_debug_a_hit_in_a_no_park_context_is_counted_not_stopped);
    RUN_TEST(test_debug_a_hit_above_a_generator_floor_is_counted_not_stopped);
    RUN_TEST(
        test_debug_a_step_over_a_generator_pull_never_enters_the_generator);
    RUN_TEST(test_debug_a_spawned_child_stops_at_its_own_breakpoint);
    RUN_TEST(test_debug_detaching_under_a_stopped_task_fails_the_run);
    RUN_TEST(test_debug_a_retired_controller_over_a_stopped_task_fails_the_run);
    RUN_TEST(
        test_debug_abandoning_a_stopped_spawned_child_force_clears_the_entry_slot);
    RUN_TEST(test_debug_break_set_reports_a_missing_line);
    RUN_TEST(test_debug_break_set_needs_a_session);
    RUN_TEST(test_debug_vm_state_of_answers_only_for_a_vm_task);
    RUN_TEST(test_debug_targets_set_is_bounded);
    RUN_TEST(test_debug_step_into_walks_statement_by_statement_through_a_call);
    RUN_TEST(test_debug_step_over_runs_a_call_through);
    RUN_TEST(test_debug_step_out_returns_to_the_caller);
    RUN_TEST(test_debug_step_out_of_the_entry_frame_runs_to_completion);
    RUN_TEST(test_debug_step_revisits_a_line_that_owns_two_position_rows);
    RUN_TEST(test_debug_a_step_through_a_no_park_context_is_not_counted);
    RUN_TEST(test_debug_a_breakpoint_set_after_a_step_still_wins_the_stop);
    RUN_TEST(test_debug_step_needs_a_session_and_a_stopped_task);
    RUN_TEST(test_debug_clearing_a_breakpoint_keeps_its_statement_steppable);
    RUN_TEST(test_debug_locals_of_a_stopped_frame_are_named_typed_and_readable);
    RUN_TEST(test_debug_locals_retype_restore_names_the_rebound_row);
    RUN_TEST(test_debug_locals_comprehension_binder_shows_the_source_name);
    RUN_TEST(test_debug_locals_comprehension_binder_hidden_by_real_local);
    RUN_TEST(test_debug_locals_capture_reusing_a_param_row_names_it);
    RUN_TEST(test_debug_a_reused_rows_type_label_follows_its_latest_store);
    RUN_TEST(test_debug_a_callers_pending_binding_is_not_yet_defined);
    RUN_TEST(test_debug_each_generic_clone_carries_its_own_locals_table);
    RUN_TEST(test_debug_a_local_becomes_defined_as_execution_reaches_it);
    RUN_TEST(
        test_debug_a_local_bound_in_a_loop_stays_defined_across_the_back_edge);
    RUN_TEST(test_debug_a_local_bound_to_none_in_a_loop_is_defined);
    RUN_TEST(test_debug_an_extern_handle_local_reads_as_extern);
    RUN_TEST(test_debug_a_local_rebound_at_another_kind_reads_its_value);
    RUN_TEST(test_debug_locals_of_a_null_vm_are_empty);
    RUN_TEST(test_debug_repl_rows_answer_the_session_at_a_stop);
    RUN_TEST(
        test_debug_repl_a_long_string_local_reports_full_length_and_stops_at_the_cap);
    RUN_TEST(test_debug_repl_rows_are_total_without_a_session);
    RUN_TEST(test_debug_repl_step_rows_drive_the_three_kinds);
    RUN_TEST(test_debug_repl_finish_at_the_entry_depth_runs_to_completion);
    RUN_TEST(test_debug_repl_frame_rows_name_and_place_every_frame);
    RUN_TEST(test_debug_repl_a_prelude_frame_keeps_its_position);
    RUN_TEST(test_debug_a_pathless_break_never_lands_in_the_prelude);
    RUN_TEST(
        test_debug_a_pathless_break_never_lands_in_an_imported_stdlib_module);
    RUN_TEST(test_debug_repl_array_rows_reduce_a_block_and_its_views);
    RUN_TEST(test_debug_repl_picker_rows_enumerate_and_filter);
    RUN_TEST(test_debug_stopped_vm_is_silent_while_the_task_runs);
    RUN_TEST(test_debug_repl_quit_kills_the_entry_task);
    /* D3-S2: the DAP pause + the breakpoint surface a replace-set needs. */
    RUN_TEST(
        test_debug_interrupt_pauses_a_running_target_at_its_next_statement);
    RUN_TEST(test_debug_interrupt_while_stopped_is_a_no_op);
    RUN_TEST(test_debug_a_second_interrupt_while_pending_is_a_no_op);
    RUN_TEST(test_debug_kill_of_a_parked_entry_runs_its_cancel_chain);
    RUN_TEST(
        test_debug_break_rows_enumerate_and_clear_others_with_nothing_stopped);
    RUN_TEST(
        test_debug_break_clear_others_keeps_the_active_site_and_continue_works);
    RUN_TEST(
        test_debug_break_clear_others_clears_all_after_a_non_breakpoint_stop);
    return UNITY_END();
}
