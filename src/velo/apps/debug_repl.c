/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/debug_repl.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#if defined(_WIN32)
/* No <unistd.h> on MSVC at all, and the descriptor calls are `_`-prefixed in
 * <io.h> — the recurring portability class CLAUDE.md names. MinGW ships
 * <unistd.h> and would hide a bare include from both the Linux ladder AND the
 * cross build, so the split is on the platform, not on the toolchain. */
#include <io.h>
#define VELO_APPS_DBG_ISATTY _isatty
/* MSVC declares the bare POSIX `fileno` too, but DEPRECATES it — the
 * `_`-prefixed spelling is the one that stays warning-free (the rule
 * tests/test_helpers.h states). MinGW would hide a bare call from both the
 * Linux ladder AND the cross build, so this is spelled per platform. */
#define VELO_APPS_DBG_FILENO _fileno
#else
#include <poll.h>
#include <unistd.h>
#define VELO_APPS_DBG_ISATTY isatty
#define VELO_APPS_DBG_FILENO fileno
#endif

#include "velo/apps/linked_modules.h"
#include "velo/apps/module_command.h"
#include "velo/lang/debuglang.h" /* the REPL request latch the verbs set */
#include "velo/lang/vmdebug.h"
#include "velo/text_out.h"

/** @brief How long a prompt waits for a line before the controller yields (ms).
 *  The shell REPL's own number (`VELO_SHELL_POLL_TIMEOUT_MS`), because this is
 *  the same trade in the same shape: it paces the prompt so an idle one does
 *  not spin its core any harder than it must. */
#define VELO_APPS_DBG_POLL_TIMEOUT_MS 50

/** @brief The typed line's buffer. Larger than the shell's 256-byte frame on
 *  purpose: a `dbg` line never crosses the shell's length-capped wire, so there
 *  is no cap to agree with — and a `break` spec carries a module PATH. */
#define VELO_APPS_DBG_LINE_MAX 512

/** @brief The prompt. `velo> ` is the shell's; this is its debugger sibling. */
#define VELO_APPS_DBG_PROMPT "dbg> "

/*
 * THE DRIVER'S STATE, which is everything the REPL remembers that is not the
 * SESSION's. The split matters: `modules/dbg/dbg.velo` is a fresh task per
 * line and remembers nothing, the session (velo/lang/vmdebug.h) owns the
 * breakpoints and the stop, and what is left — am I at a prompt, has this stop
 * been announced, am I waiting for a killed debuggee — is here. A file-static
 * because the session is one per process and so is its driver.
 */
static struct {
    FILE *in;
    FILE *out;
    /** A line is wanted. True from the first poll (the pre-run prompt, which is
        where breakpoints are set) and again at every stop. */
    bool prompting;
    /** The prompt for the line being waited on is already on screen — so a
        poll that times out does not print a second one. */
    bool prompt_shown;
    /** The CURRENT stop has had its `where` typed for it. Cleared when the
        session reports no stop, which is what makes the next one announce. */
    bool announced;
    /** `quit` was accepted: the poll hook must kill the debuggee (once) and
        then wait for it to finish unwinding. */
    bool quitting;
    /** The kill for that quit has been issued. It is NOT issued where the user
        typed `quit`: velo_task_signal routes through the caller's own
        scheduler id, and the pre-run prompt runs before any scheduler is
        attached, so a kill from there would silently fail and the program
        would run anyway. */
    bool killed;
    /** stdin reached EOF. Latched so the synthetic `quit` it becomes is issued
        ONCE — an un-latched EOF re-reads as EOF forever, and a refused quit
        would then print its refusal in a loop. */
    bool eof;
    /** Input is a terminal, which has ALREADY ECHOED what the user typed. A
        SCRIPTED session (a pipe) echoes nothing, so the driver echoes the line
        itself — which is what makes a piped transcript readable, and what lets
        the byte-exact pin show which command produced which reply. */
    bool tty;
    /** The last read refused an over-long line. Reported by the caller, after
        the echo, so it lands where every other reply does. */
    bool line_too_long;
    char line[VELO_APPS_DBG_LINE_MAX];
} g_repl;

/* Close the prompt line: echo what was typed when nothing else did. */
static void
repl_echo(const char *line)
{
    if (g_repl.tty) {
        return; /* the terminal echoed it, newline and all */
    }
    velo_text_printf(g_repl.out, "%s\n", line);
}

/* Hand one line to the velo REPL. The module is registered on FIRST USE, the
 * same lazy dance src/velo/apps/builtins.c's run_velo_command does for `echo`,
 * `version` and `ps` — and with the same consequence, stated there in full: a
 * module registered after velo_module_init_all() gets neither hook, which is
 * safe only because `--emit-module` emits neither.
 *
 * NO COMMAND CONTEXT is installed, unlike run_velo_command's copy: that context
 * carries `num_schedulers` for `ps`, and the debug REPL asks about a task, not
 * about a cluster. `debug.num_schedulers()` from a `dbg` line therefore reads 0
 * — correct by contract rather than by accident, and MEASURED to be what S5's
 * `tasks` verb has to route around: `tasks_request` takes a scheduler id and
 * that 0 is the only row that could have supplied one, so the picker asks
 * `debug.debuggee_scheduler()` (the session's own, stamped where the controller
 * is queued) instead of a cluster this command was never dispatched into.
 *
 * The drive's own failures are reported by the bridge into @p out; a velo-side
 * FAULT is not (a module task latches it and still returns SUCCESS), which is
 * why `dbg.velo` keeps its body free of fallible operations. */
static void
repl_dispatch(const char *line)
{
    (void)velo_apps_linked_module_register("dbg");
    (void)velo_apps_module_command_run("dbg", "main", g_repl.out, line);
    /* FLUSHED HERE, not left to the next prompt's flush: a reply that appears
     * only when the following prompt is printed is invisible on the LAST line
     * of a session (a `quit`), and reaches an interactive user a command late
     * whenever the debuggee prints in between. */
    fflush(g_repl.out);
}

/*
 * True when a line can be read without blocking. The shell REPL's own shape
 * (shell.c's shell_input_ready), and DEC-D2-PROMPT (a): the debuggee, its
 * children and its timers share this thread's single-core engine, so a blocking
 * read would freeze all of them while a prompt is up.
 *
 * POLLHUP is reported as ready so the read below observes EOF and the session
 * ends, instead of polling a closed pipe forever — which is precisely the
 * scripted case (DEC-D2-SCRIPT (a)).
 *
 * Windows has no poll() on a console handle, so it falls through to a blocking
 * read there, exactly as the shell does. That costs the §4.2 promise on that
 * platform and nothing else; a stopped VM task's siblings simply do not advance
 * while a Windows prompt is up.
 */
static bool
repl_input_ready(void)
{
#if !defined(_WIN32)
    struct pollfd pfd = {
        .fd = fileno(g_repl.in), .events = POLLIN, .revents = 0};
    int ready = poll(&pfd, 1, VELO_APPS_DBG_POLL_TIMEOUT_MS);
    return ready > 0 && (pfd.revents & (POLLIN | POLLHUP)) != 0;
#else
    return true;
#endif
}

/* Read one line into g_repl.line, trimmed of its terminator. False on EOF.
 *
 * An over-long line is DRAINED and refused rather than split: leaving the tail
 * in the stream is how a refusal turns into "the second half ran as a command",
 * which the shell's own reader (velo_apps_shell_read_line) prevents the same
 * way. That reader is the shell REPL's, on its fixed line buffer, and a `dbg`
 * line has no cap to agree with. */
static bool
repl_read_line(void)
{
    g_repl.line_too_long = false;
    if (fgets(g_repl.line, (int)sizeof g_repl.line, g_repl.in) == NULL) {
        return false;
    }
    size_t n = strlen(g_repl.line);
    if (n > 0 && g_repl.line[n - 1] != '\n') {
        int c = fgetc(g_repl.in);
        if (c != '\n' && c != EOF) {
            while (c != '\n' && c != EOF) {
                c = fgetc(g_repl.in);
            }
            /* REPORTED BY THE CALLER, not here: every other reply is
             * printed AFTER the line's echo, and a message emitted from
             * inside the reader landed before it — leaving a stray blank
             * line where the echo then went. The truncated line is handed
             * back as the empty line it will be dispatched as. */
            g_repl.line[0] = '\0';
            g_repl.line_too_long = true;
            return true;
        }
    }
    g_repl.line[strcspn(g_repl.line, "\r\n")] = '\0';
    return true;
}

/* Apply what the line just dispatched asked the DRIVER for. The verbs are in
 * velo and cannot reach this state, so they set a latch that this consumes —
 * the R7-shaped pair docs/debugger-repl.md §1.4 predicted a fresh-task-per-line
 * REPL would need. */
static void
repl_apply_request(void)
{
    switch (velo_debuglang_repl_take()) {
    case VELO_DEBUGLANG_REPL_CONTINUE:
        g_repl.prompting = false;
        g_repl.prompt_shown = false;
        /* The resume has already cleared the session's stop, so the next stop
         * — this one again on the next iteration of a loop, or another site —
         * announces itself. */
        g_repl.announced = false;
        break;
    case VELO_DEBUGLANG_REPL_QUIT:
        g_repl.quitting = true;
        g_repl.prompting = false;
        g_repl.prompt_shown = false;
        break;
    case VELO_DEBUGLANG_REPL_NONE:
        break;
    }
}

/* Echo the line that was just read, report a refusal against it, and hand it
 * to the velo REPL — the ONE order in which a reply reads correctly, shared by
 * both prompts so the two cannot drift. */
static void
repl_echo_and_dispatch(void)
{
    repl_echo(g_repl.line);
    if (g_repl.line_too_long) {
        velo_text_printf(g_repl.out, "dbg: line too long (limit %d bytes)\n",
                         (int)(sizeof g_repl.line - 1));
        return; /* nothing usable to dispatch */
    }
    repl_dispatch(g_repl.line);
    repl_apply_request();
}

/*
 * THE PRE-RUN PROMPT, and it has to be the ARM hook rather than the first poll.
 *
 * MEASURED, and the first spelling got it wrong: the poll hook cannot hold the
 * program. `arm` runs once, before ANY task is queued, but a poll that returns
 * true only YIELDS the controller — and the ready band is FIFO, so the entry
 * task's first dispatch follows immediately. A prompt printed from the first
 * poll therefore reads one line while the debuggee runs to completion beside
 * it: the program ran undebugged and every command after the first was
 * dispatched into a session with nothing left to debug.
 *
 * So the pre-run prompt lives HERE, where there is provably nothing to race:
 * no scheduler exists yet, no engine, no task. That also makes a BLOCKING read
 * correct at this one prompt — DEC-D2-PROMPT (a)'s whole concern is that a
 * blocking read freezes the debuggee's engine, and there is no engine yet. The
 * stop prompt, in the poll hook, polls with a timeout as (a) requires.
 *
 * It is the only place a breakpoint can be set before the debuggee's first
 * instruction, which is why `continue` here means "start it".
 */
static void
repl_arm(const velo_lang_program_t *program, void *ctx)
{
    (void)program;
    (void)ctx;
    if (!velo_lang_debug_debuggee_alive()) {
        /* THE SESSION COULD NOT ADDRESS THE DEBUGGEE — velo_lang_debug_arm's
         * registration acquire failed (a full registry). Every verb below would
         * still answer, and the first poll would then retire the controller and
         * let the program run UNDEBUGGED, after a prompt had already said
         * `breakpoint at line N (1 set)`. Say so instead of prompting into a
         * session that cannot stop anything. */
        velo_text_puts(
            "dbg: cannot address the program (the task registry is full);"
            " running it undebugged\n",
            g_repl.out);
        fflush(g_repl.out);
        g_repl.prompting = false;
        return;
    }
    for (;;) {
        velo_text_puts(VELO_APPS_DBG_PROMPT, g_repl.out);
        fflush(g_repl.out);
        if (!repl_read_line()) {
            /* EOF before the program started. A `quit` here can never be
             * refused — the refusal needs a STOPPED spawned task and nothing
             * has run — so this always ends the session. */
            velo_text_putc('\n', g_repl.out);
            g_repl.eof = true;
            repl_dispatch("quit");
            repl_apply_request();
            return;
        }
        repl_echo_and_dispatch();
        if (!g_repl.prompting || g_repl.quitting) {
            return;
        }
    }
}

static bool
repl_poll(void *ctx)
{
    (void)ctx;

    if (g_repl.quitting) {
        /* THE KILL IS ISSUED HERE, not where `quit` was typed: this is a task
         * dispatch, so velo_task_signal has a scheduler to route through and
         * the entry task has a home. Once, then wait — the signalled task is
         * re-queued and unwinds on a later dispatch, clearing its own stop on
         * the way out. Detaching before that happens would LATCH abandonment
         * and fail a run the user deliberately ended. */
        if (!g_repl.killed) {
            g_repl.killed = true;
            (void)velo_lang_debug_kill_debuggee();
        }
        if (velo_lang_debug_debuggee_alive()) {
            return true;
        }
        velo_lang_debug_detach();
        return false;
    }

    if (!velo_lang_debug_debuggee_alive()) {
        /* THE PROGRAM FINISHED. Returning false retires the controller, after
         * which the engine idles normally and velo_engine_run returns. Without
         * this the controller keeps velo_scheduler_has_tasks true forever and
         * the run never terminates — which is why
         * velo_lang_debug_debuggee_alive exists at all.
         *
         * THE DETACH CANNOT LATCH ABANDONMENT HERE, and that is worth saying
         * because detaching over a stop is exactly what does (and fails a run
         * that succeeded). What carries it is that a stopped task CLEARS ITS
         * OWN STOP on the way out: the terminate and unwind edges of a VM task
         * call `velo_lang_debug_stop_clear` (src/velo/lang/vm.c), and a cleanup
         * join CANCELS its children before it can complete — so by the time the
         * entry task is gone, `velo_lang_debug_stopped()` is already false.
         *
         * RE-ARGUED FOR D2 SLICE 5, which is what slice 1 recorded as owing.
         * Slice 1's argument had two halves and `target <id>` destroys the
         * first ("the entry task is the only stop target this slice ever
         * sets"). The second half — "a stopped spawned task is one the entry
         * task is awaiting, because `spawn` needs a `with Domain()` and that
         * block joins" — is TRUE OF THE ORDINARY PATH AND NOT OF ALL OF THEM:
         * `--shutdown-deadline-ms` makes a cleanup join give up and ABANDON
         * live children (velo/engine.h's bounded shutdown), so the owner can
         * die under one. The cancel-and-clear above is what still holds there,
         * and it is the durable reason (review, which probed the deadline path
         * and could not produce a detach over a stop).
         *
         * NO GUARD IS ADDED for a shape that cannot occur: an unreachable arm
         * here could not be pinned, and if the reasoning is ever wrong the
         * failure is LOUD (the run reports "the debugger detached while the
         * task was stopped") rather than a silent success with a result nobody
         * computed. A stop that could outlive its task's terminate edge is what
         * would change this. */
        velo_lang_debug_detach();
        return false;
    }

    if (velo_lang_debug_stopped(NULL)) {
        if (!g_repl.announced) {
            /* Type `where` for the user, which is what a debugger prints when
             * it stops. Doing it as a DISPATCHED LINE rather than as a
             * formatter here is what keeps every byte of presentation in
             * modules/dbg/dbg.velo — including for the shell arm (S6), whose
             * whole argument is that the velo source does not change. */
            g_repl.announced = true;
            g_repl.prompting = true;
            g_repl.prompt_shown = false;
            repl_dispatch("where");
        }
    } else {
        g_repl.announced = false;
    }

    if (!g_repl.prompting) {
        return true;
    }
    if (g_repl.eof) {
        /* STDIN IS ALREADY GONE and the quit it became was REFUSED (the only
         * way this state is reachable — see the EOF arm below). Prompting a
         * stream with nothing left in it would print the same refusal at every
         * subsequent stop, so take the way out the refusal names, silently. */
        repl_dispatch("continue");
        repl_apply_request();
        return true;
    }
    if (!g_repl.prompt_shown) {
        velo_text_puts(VELO_APPS_DBG_PROMPT, g_repl.out);
        fflush(g_repl.out);
        g_repl.prompt_shown = true;
    }
    if (!repl_input_ready()) {
        return true;
    }
    if (repl_read_line()) {
        g_repl.prompt_shown = false;
        repl_echo_and_dispatch();
        return true;
    }

    /* EOF IS A QUIT (DEC-D2-SCRIPT (a)), issued exactly once. */
    velo_text_putc('\n', g_repl.out);
    g_repl.eof = true;
    g_repl.prompt_shown = false;
    repl_dispatch("quit");
    repl_apply_request();
    if (!g_repl.quitting) {
        /* The quit was REFUSED — the stopped task is one the program spawned,
         * the shape DEC-D2-ABANDON-POLICY's (a) fallback covers. There is no
         * one left to type anything, so the honest remaining move is the
         * SAFE half of (b): resume and let the program finish. Abandoning it
         * instead is the open defect's heap use-after-free, and looping on a
         * stream that is already at EOF is not a choice at all. */
        velo_text_puts(
            "dbg: end of input with a spawned task stopped — continuing so "
            "the program can finish.\n",
            g_repl.out);
        repl_dispatch("continue");
        repl_apply_request();
    }
    return true;
}

/* BORROWED BY THE SESSION for its lifetime, per velo_lang_debug_attach's
 * contract, so it outlives this function rather than living on its stack. */
static const velo_lang_debug_hooks_t g_repl_hooks = {
    .arm = repl_arm, .poll = repl_poll, .ctx = NULL};

void
velo_apps_debug_repl_attach(FILE *in, FILE *out)
{
    memset(&g_repl, 0, sizeof g_repl);
    g_repl.in = in != NULL ? in : stdin;
    g_repl.out = out != NULL ? out : stdout;
    g_repl.tty = VELO_APPS_DBG_ISATTY(VELO_APPS_DBG_FILENO(g_repl.in)) != 0;
    /* PROMPTING is what the arm hook loops on, and it is cleared by the
     * `continue` that starts the program. The poll hook sets it again at every
     * stop. */
    g_repl.prompting = true;
    velo_lang_debug_attach(&g_repl_hooks);
}

bool
velo_apps_debug_repl_quit_requested(void)
{
    return g_repl.quitting;
}

void
velo_apps_debug_repl_detach(void)
{
    if (velo_lang_debug_attached()) {
        velo_lang_debug_detach();
    }
    g_repl.in = NULL;
    g_repl.out = NULL;
}
