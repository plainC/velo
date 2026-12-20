/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file builtins.c
 * @brief The C half of the shell's commands: the handlers of the rows whose
 *        body is C, and the modules of the rows whose body is a module's
 *        `main`. The table itself is `modules/shell/vsh.velo`'s.
 */

#include "velo/apps/builtins.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/debug_shell.h"
#include "velo/apps/linked_modules.h"
#include "velo/apps/live_view.h"
#include "velo/apps/module_command.h"
#include "velo/debug.h" /* VELO_DEBUG_REPORT_CAP/_TIMEOUT_MS: one home (D0 s1) */
#include "velo/formats/lisp_eval.h"
#include "velo/formats/lisp_repl.h"
#include "velo/formats/lisp_session.h"
#include "velo/lang/command_ctx.h" /* the num_schedulers install (D0 slice 1) */
#include "velo/macros.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/text_out.h"
#include "velo/types.h"

/* `dbg` IS THE DEBUG REPL, AND IT IS NOT A STAGE MODULE (D2 slice 6). A
 * module's `main` runs to completion and is done; `dbg`'s debuggee is a whole
 * program on its own OS thread, and the debug session it asks about may be
 * touched only from that thread's controller poll hook
 * (`docs/debugger-repl.md` §1.1). So the row's work is a HANDSHAKE, and it
 * lives in src/velo/apps/debug_shell.c, which registers `modules/dbg/dbg.velo`
 * on first use from the other thread.
 *
 * NO COMMAND CONTEXT and no `num_schedulers`, deliberately, for the reason
 * src/velo/apps/debug_repl.c states: that context answers "how much of the
 * cluster is this command about", and a debugger asks about a TASK. A `dbg`
 * line's `debug.num_schedulers()` therefore reads 0 on both drivers, and
 * `tasks` uses `debug.debuggee_scheduler()` instead. */
static int
cmd_dbg(FILE *out, uint32_t num_schedulers, const char *args)
{
    (void)num_schedulers;
    return velo_apps_debug_shell_command(out, args);
}

/*
 * Print a /proc/sched/<id>-style detail block for one scheduler. Status: 0,
 * 2 for no operand, 1 for an id that names no scheduler. Like `ps`, the
 * ready depth comes from the lock-free ready_count snapshot; quantum and the
 * sync wiring are set once at startup and stable thereafter.
 */
static int
cmd_proc(FILE *out, uint32_t num_schedulers, const char *args)
{
    if (args == NULL || *args == '\0') {
        velo_text_puts("proc: usage: proc <scheduler-id>\n", out);
        return 2;
    }

    char *parse_end;
    long sched_id = strtol(args, &parse_end, 10);
    if (parse_end == args || *parse_end != '\0' || sched_id < 0 ||
        (uint32_t)sched_id >= num_schedulers ||
        velo_scheduler_by_id((uint32_t)sched_id) == NULL) {
        velo_text_printf(out, "proc: %s: no such scheduler\n", args);
        return 1;
    }

    /* Second load tolerated here deliberately: proc is a diagnostic on
     * the shell's own thread, and a scheduler slot never transitions
     * NULL->live->NULL mid-command in any supported flow; a one-load
     * refactor would need restructuring the parse-error disjunction. */
    velo_scheduler_t *scheduler = velo_scheduler_by_id((uint32_t)sched_id);
    size_t depth =
        atomic_load_explicit(&scheduler->ready_count, memory_order_relaxed);
    /* Sum on-CPU time and watchdog overruns over the tasks this scheduler
     * OWNS, asked of the scheduler itself. Identical reasoning to `ps`: the
     * registry walk this replaces read cpu_ns and overruns out of foreign
     * headers, which is a use-after-free whenever a task completes between the
     * slot load and the field read.
     *
     * A scheduler that does not answer reports its totals as unavailable
     * rather than as zero -- a zero here is indistinguishable from an idle
     * scheduler, which is exactly the silent-partial this API removes. */
    velo_task_report_t records[VELO_DEBUG_REPORT_CAP];
    velo_scheduler_report_req_t req = {0};
    req.records = records;
    req.capacity = VELO_DEBUG_REPORT_CAP;
    bool answered = velo_scheduler_request_report((uint32_t)sched_id, &req,
                                                  VELO_DEBUG_REPORT_TIMEOUT_MS);
    uint64_t cpu_total_ns = 0;
    unsigned overruns_total = 0;
    size_t counted = 0;
    size_t missed = 0;
    if (answered) {
        counted = atomic_load_explicit(&req.count, memory_order_relaxed);
        missed = atomic_load_explicit(&req.truncated, memory_order_relaxed);
        for (size_t r = 0; r < counted; r++) {
            cpu_total_ns += records[r].cpu_ns;
            overruns_total += records[r].overruns;
        }
    }
    velo_text_printf(out, "Sched:    %ld\n", sched_id);
    velo_text_printf(out, "State:    %s\n",
                     depth > 0 ? "R (runnable)" : "S (idle)");
    velo_text_printf(out, "Ready:    %zu\n", depth);
    velo_text_printf(out, "Quantum:  %u\n", scheduler->quantum_ticks);
    velo_text_printf(out, "Sync:     %s\n",
                     scheduler->global_sync_mutex ? "wired" : "none");
    if (answered) {
        velo_text_printf(out, "Tasks:    %zu%s\n", counted,
                         missed > 0 ? " (+more, over report capacity)" : "");
        velo_text_printf(out, "CPU(ms):  %llu\n",
                         (unsigned long long)(cpu_total_ns / 1000000ull));
        velo_text_printf(out, "Overruns: %u\n", overruns_total);
    } else {
        velo_text_printf(out, "Tasks:    (no answer within %d ms)\n",
                         VELO_DEBUG_REPORT_TIMEOUT_MS);
        velo_text_printf(out, "CPU(ms):  (no answer)\n");
        velo_text_printf(out, "Overruns: (no answer)\n");
    }
    return 0;
}

/*
 * Process-wide Lisp session backing the `eval` command, created lazily on first
 * use and torn down by velo_apps_shutdown(). One session is correct for the
 * current single-client shell (the in-process REPL, or the server's single
 * control task); per-connection sessions arrive with the task-spawning shell
 * (phase 3c), which can thread a session through a handler context.
 */
static velo_lisp_session_t *g_lisp_session;

/* Lazily create the process-wide eval session. Returns NULL on OOM. */
static velo_lisp_session_t *
ensure_lisp_session(void)
{
    if (g_lisp_session == NULL) {
        g_lisp_session = velo_lisp_session_create();
    }
    return g_lisp_session;
}

/*
 * `eval`: drive the line to completion against the persistent session and
 * print the result, bounded by the REPL's step limit. `define`s survive across
 * lines, and multiple forms on one line share state.
 */
static int
cmd_eval(FILE *out, uint32_t num_schedulers, const char *args)
{
    (void)num_schedulers;
    if (args == NULL || *args == '\0') {
        velo_text_puts("eval: usage: eval <expr>\n", out);
        return 2;
    }
    if (ensure_lisp_session() == NULL) {
        velo_text_puts("eval: out of memory\n", out);
        return 1;
    }
    velo_lisp_repl_status_t status = VELO_LISP_REPL_OK;
    if (!velo_lisp_session_try_eval(g_lisp_session, args, out,
                                    VELO_LISP_REPL_MAX_STEPS, &status)) {
        velo_text_puts("eval: a job holds the session\n", out);
        return 1;
    }
    /* sh's convention: 1 for a line that failed (read, evaluation or step
     * limit), 0 for a result or a line with no forms. */
    return status == VELO_LISP_REPL_OK || status == VELO_LISP_REPL_EMPTY ? 0
                                                                         : 1;
}

void
velo_apps_shutdown(void)
{
    velo_lisp_session_destroy(g_lisp_session);
    g_lisp_session = NULL;
}

static const velo_apps_command_t k_c_commands[] = {
    {"stats", velo_apps_cmd_stats, velo_apps_stats_info, false},
    {"dbg", cmd_dbg, NULL, true},
    {"proc", cmd_proc, NULL, false},
    {"eval", cmd_eval, velo_lisp_job_run, false},
};

#define K_C_COMMAND_COUNT (sizeof(k_c_commands) / sizeof(k_c_commands[0]))

/* The commands whose body is a module's `main`, which a stage's thread can
 * run; each names a linked module (velo/apps/linked_modules.h). `dbg` is one
 * too, but its session is the process's, so it is a C row on a stage. */
static const char *const k_stage_modules[] = {
    "echo", "version", "ps",   "date", "uptime", "ping", "ls",  "cd",
    "pwd",  "cat",     "head", "tail", "wc",     "grep", "sed",
};

#define K_STAGE_MODULE_COUNT                                                   \
    (sizeof(k_stage_modules) / sizeof(k_stage_modules[0]))

const velo_apps_command_t *
velo_apps_builtin_find(const char *name)
{
    for (size_t i = 0; i < K_C_COMMAND_COUNT; i++) {
        if (strcmp(name, k_c_commands[i].name) == 0) {
            return &k_c_commands[i];
        }
    }
    return NULL;
}

const char *
velo_apps_builtin_name(size_t i)
{
    if (i < K_C_COMMAND_COUNT) {
        return k_c_commands[i].name;
    }
    i -= K_C_COMMAND_COUNT;
    return i < K_STAGE_MODULE_COUNT ? k_stage_modules[i] : NULL;
}

const char *
velo_apps_builtin_stage_module(const char *name)
{
    for (size_t i = 0; i < K_STAGE_MODULE_COUNT; i++) {
        if (strcmp(name, k_stage_modules[i]) == 0) {
            return k_stage_modules[i];
        }
    }
    return NULL;
}

void
velo_apps_builtin_register_stages(void)
{
    static atomic_flag lock = ATOMIC_FLAG_INIT;
    static atomic_bool done;
    if (atomic_load_explicit(&done, memory_order_acquire)) {
        return;
    }
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {
    }
    for (size_t i = 0; i < K_STAGE_MODULE_COUNT; i++) {
        (void)velo_apps_linked_module_register(k_stage_modules[i]);
    }
    atomic_store_explicit(&done, true, memory_order_release);
    atomic_flag_clear_explicit(&lock, memory_order_release);
}

bool
velo_apps_builtin_run(FILE *out, uint32_t num_schedulers, const char *name,
                      const char *args)
{
    const velo_apps_command_t *row = velo_apps_builtin_find(name);
    if (row != NULL) {
        (void)row->run(out, num_schedulers, args);
        return true;
    }
    if (velo_apps_builtin_stage_module(name) == NULL) {
        return false;
    }
    velo_apps_builtin_register_stages();
    /* `num_schedulers` is the caller's statement of how much of the cluster
     * the command is about, and a velo body has no other way to see it
     * (velo/lang/command_ctx.h). Saved and restored: the slot is per-thread
     * and outlives this call. */
    uint32_t prev = velo_lang_set_command_num_schedulers(num_schedulers);
    (void)velo_apps_module_command_report(name, "main", out, args);
    (void)velo_lang_set_command_num_schedulers(prev);
    return true;
}
