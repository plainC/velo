/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/debug_shell.h"

#include "velo/text_out.h"

#if !defined(_WIN32)

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/linked_modules.h"
#include "velo/apps/module_command.h"
#include "velo/apps/module_stage.h" /* VELO_APPS_STAGE_CANCELLED */
#include "velo/core/thread.h"
#include "velo/lang/debuglang.h" /* the REPL request latch the verbs set */
#include "velo/lang/fault_print.h"
#include "velo/lang/loader.h"
#include "velo/lang/print_stream.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h"
#include "velo/lang/vmdebug.h"
#include "velo/task_stdio.h" /* velo_stdio_cancelled: the line's Ctrl-C */
#include "velo/timer.h"      /* velo_clock_host_ns — the handshake's deadline */

/** @brief How long a marshalled line waits for the debuggee thread (ms).
 *  Generous, because the failure it bounds is a DEBUGGEE THAT STOPPED SERVING
 *  — a thread that died between the caller's liveness check and its post — and
 *  not a slow command: an ordinary request is answered on the controller's next
 *  dispatch, i.e. in microseconds. */
#define VELO_APPS_DBG_SHELL_TIMEOUT_MS 5000u

/** @brief How long `dbg run` waits for the debuggee thread to reach its arm
 *  hook. The thread has to be scheduled, build a scheduler and an engine, and
 *  queue two tasks; the bound is for the case where it never gets there. */
#define VELO_APPS_DBG_SHELL_ARM_MS 5000u

/** @brief How long a shutdown waits for a killed debuggee to unwind (ms).
 *  A kill takes a handful of dispatches. This is the bound on it going wrong,
 *  not on it working. */
#define VELO_APPS_DBG_SHELL_QUIT_MS 5000u

/** @brief How long the poll hook idles at a stop before letting the engine
 *  tick again (ms), and the granularity it checks the handshake at.
 *
 *  IT BUYS WHAT `velo --debug`'s 50 ms `poll(stdin)` BUYS — a stopped session
 *  does not spin its core any harder than it must — but it is 20 rather than
 *  50, and the difference is MEASURED. This wait happens INSIDE a task's slice,
 *  and the cooperative watchdog's budget is 50 ms
 *  (`VELO_CONFIG_SLICE_BUDGET_NS`), so idling the CLI arm's number logged
 *  `watchdog: task 0 (type 68) overran slice: 51 ms` at every poll of every
 *  stop. The CLI arm does not trip it because a `poll()` returns the instant a
 *  byte arrives and its scripted sessions always have one waiting; a sleep
 *  cannot, which is also why the wait is SLICED into 2 ms steps rather than
 *  taken in one — a marshalled line's latency must not be the whole budget. */
#define VELO_APPS_DBG_SHELL_IDLE_MS 20u
#define VELO_APPS_DBG_SHELL_IDLE_STEP_MS 2u

/** @brief How long velo_apps_debug_shell_shutdown waits for a `dbg` line in
 *  flight to end the debuggee and return, once asked to (ms): its `quit`'s
 *  handshake, then the kill. */
#define VELO_APPS_DBG_SHELL_CLAIM_MS                                           \
    (VELO_APPS_DBG_SHELL_TIMEOUT_MS + VELO_APPS_DBG_SHELL_QUIT_MS)

/** @brief The most one reply carries, in bytes; more output rides the
 *  following wait rounds (shell_transcript_drain). */
#define VELO_APPS_DBG_SHELL_REPLY_MAX 8192

/** @brief How a `dbg` command waits for its reply: this many yields, then
 *  @ref VELO_APPS_DBG_SHELL_WAIT_STEP_MS sleeps. See shell_marshal. */
#define VELO_APPS_DBG_SHELL_SPIN_ROUNDS 256u
#define VELO_APPS_DBG_SHELL_WAIT_STEP_MS 1u

/*
 * THE HANDSHAKE, which is velo_scheduler_request_report's shape
 * (src/velo/core/scheduler.c) and for the identical reason: the operation must
 * happen where the data is coherent, and here that is the debuggee's own
 * thread. Everything the report protocol learned is reproduced:
 *
 *  - ONE SLOT, claimed by CAS, so a second requester is told BUSY rather than
 *    having its answer silently overwritten;
 *  - the servicer CLAIMS by exchange rather than reading, so a withdrawing
 *    requester's CAS is exact — if ours succeeds the servicer will never see
 *    the request, and if it fails the servicer owns it and `done` is imminent;
 *  - a TIMEOUT that WITHDRAWS, because the request lives on the requester's
 *    stack and writing into a dead frame is the bug the exchange exists to
 *    prevent;
 *  - a DRIVERLESS FAST-FAIL: `finished` going true means no poll hook will ever
 *    run again, so the wait ends there instead of burning the whole timeout.
 */
/** @brief Why a marshalled line did not come back — finding 1 of the S6 review.
 *
 *  A single `false` conflated three outcomes, and the abandon branch in
 *  @ref velo_apps_debug_shell_shutdown read all of them as "the quit was
 *  REFUSED": it then printed the DEC-D0-ABANDON message for a program that had
 *  merely finished, and — for a debuggee that had stopped answering — resumed
 *  it and waited for it forever. The verdicts are kept apart instead. */
typedef enum {
    DBG_SHELL_DELIVERED, /**< The servicer answered; read `ending`. */
    DBG_SHELL_BUSY,      /**< Another line held the slot. */
    DBG_SHELL_FINISHED,  /**< The run ended before it could be serviced. */
    DBG_SHELL_TIMED_OUT, /**< Posted, and nothing ever answered it. */
    DBG_SHELL_CANCELLED  /**< The line was cancelled before it was claimed. */
} dbg_shell_post_t;

typedef struct {
    const char *line; /**< Borrowed from the requester's frame; NULL for a
                           wait round, which dispatches nothing. */
    char reply[VELO_APPS_DBG_SHELL_REPLY_MAX];
    size_t reply_len;
    bool ending; /**< The run ended while answering: the caller should reap. */
    bool more;   /**< The debuggee still runs: a wait round follows. */
    _Atomic bool done;
} dbg_shell_req_t;

/*
 * THE DRIVER'S STATE. The split is by THREAD, and it is the whole safety
 * argument — `docs/debugger-repl.md` §1.1: the session may be touched only from
 * the poll hook, so nothing below marked "debuggee thread" is ever read or
 * written by a `dbg` command.
 */
static struct {
    /* --- the holder of `busy` only: one `dbg` line, or the shutdown --------
     */
    velo_thread_t thread;
    bool live;        /**< A debuggee thread was spawned and not yet
                           joined. */
    bool arm_failed;  /**< …and it never reached its first prompt. Every later
                           line is refused cheaply instead of paying a full
                           timeout, and the shutdown does not marshal into it
                           (review, finding 2). */
    bool reader_gone; /**< The line's output found its reader gone. */
    char path[512];   /**< What `dbg run` was given: the debuggee thread's
                           input, and `dbg`'s status line. Written before the
                           spawn publishes it, read-only afterwards. */

    /* --- shared, atomic --------------------------------------------------- */
    _Atomic(dbg_shell_req_t *) slot; /**< The one-slot handshake. */
    _Atomic bool armed;     /**< The debuggee thread reached its arm hook. */
    _Atomic bool finished;  /**< velo_lang_run_vm returned; no hook will run
                                 again. */
    _Atomic bool busy;      /**< A `dbg` line or the shutdown holds the shell
                                 side. */
    _Atomic bool abort;     /**< The shutdown asks the line in flight to end
                                 the debuggee and return. */
    _Atomic bool interrupt; /**< The line waiting on the deferred reply was
                                 cancelled: the poll hook answers it now. */

    /* --- debuggee thread only, AND the `busy` holder AFTER THE JOIN --------
     * (shell_reap drains and closes the transcript; the join is what makes
     * that safe, and it is the only place the holder may touch these) */
    velo_lang_loaded_t loaded; /**< The debuggee's program. LOADED AND FREED ON
                                    THAT THREAD — see shell_front_end for the
                                    measured reason it cannot be loaded on the
                                    shell's. */
    FILE *transcript;      /**< Where the debuggee's `print` AND every verb's
                                output land, in real order. Drained per reply. */
    char *tr_buf;          /**< open_memstream's buffer. */
    size_t tr_size;        /**< open_memstream's size. */
    size_t tr_sent;        /**< Bytes a reply has already taken. */
    bool prompting;        /**< A line is wanted: the pre-run prompt, and every
                                stop. Cleared by a resume, as in the CLI arm. */
    bool announced;        /**< The CURRENT stop has had its `where` queued. */
    bool announce_pending; /**< …and it has not been drained yet. */
    bool quitting;         /**< `quit` was accepted; the poll hook kills. */
    bool killed;           /**< …and the kill has been issued (once). */
    dbg_shell_req_t *pending; /**< A claimed line whose REPLY IS DEFERRED —
                                   see shell_service_one. */
} g_sh;

/* ------------------------------------------------------------ the transcript
 */

/* Open (or re-open) the debuggee thread's transcript and install it as this
 * thread's print stream.
 *
 * ONE STREAM FOR BOTH HALVES, which is what makes a reply readable. The
 * debuggee's own `print` resolves to velo_lang_print_stream()
 * (include/velo/lang/print_stream.h), and a dispatched verb's
 * output crosses the SAME stream because velo_apps_module_command_run installs
 * whatever it is handed for the duration of its drive. Pointing both at one
 * buffer is therefore not a convenience: it is the only way the program's
 * output and the debugger's stay in the order they happened. §1.3's
 * "captured-output drain".
 *
 * IT ASSUMES THE DEBUGGEE'S ENGINE IS SINGLE-CORE, which the tier-less boot
 * makes true: `velo_lang_run_vm` widens it only when an extern-scheduler tier
 * is configured, and `--extern-schedulers` is CLI-path-only (src/velo/main.c),
 * so a shell-hosted run never has one. A debuggee task that DID run on a tier
 * thread would print to that thread's stream — the server's console — because
 * this slot is per-thread. Unreachable today; written down so it is not
 * rediscovered.
 *
 * A FAILURE HERE IS DEGRADED, NOT FATAL: with no transcript the print stream
 * goes back to the process stdout — the server's console, i.e. the
 * process stdout — and replies lose the program's
 * half. Saying so once is better than failing a session over an allocation. */
static bool
shell_transcript_open(void)
{
    g_sh.tr_buf = NULL;
    g_sh.tr_size = 0;
    g_sh.tr_sent = 0;
    g_sh.transcript = open_memstream(&g_sh.tr_buf, &g_sh.tr_size);
    (void)velo_lang_set_print_stream(g_sh.transcript);
    return g_sh.transcript != NULL;
}

/* Close the transcript, handing its bytes to @p out first (NULL discards). */
static void
shell_transcript_close(FILE *out)
{
    if (g_sh.transcript == NULL) {
        return;
    }
    fflush(g_sh.transcript);
    if (out != NULL && g_sh.tr_size > g_sh.tr_sent) {
        fwrite(g_sh.tr_buf + g_sh.tr_sent, 1, g_sh.tr_size - g_sh.tr_sent, out);
    }
    fclose(g_sh.transcript);
    free(g_sh.tr_buf);
    g_sh.transcript = NULL;
    g_sh.tr_buf = NULL;
    g_sh.tr_size = 0;
    /* IT DOES NOT TOUCH THE PRINT STREAM, and that is what makes this callable
     * from BOTH threads (review, nit 8). The slot is the caller's, so clearing
     * it here would clear the SHELL thread's when shell_reap runs — harmless
     * today, but a statement about the wrong thread. Installing is the
     * debuggee thread's job and lives in shell_transcript_open, which every
     * re-open on that thread goes through. */
}

/* Move what was written since the last drain into @p req's reply, at most
 * the reply's size: the rest makes the reply say `more`, and the next round
 * (or the reap) takes it.
 *
 * THE STREAM STAYS OPEN for the session: a task spawned by the debuggee
 * inherited it, so it must outlive every reply. */
static void
shell_transcript_drain(dbg_shell_req_t *req)
{
    req->reply_len = 0;
    if (g_sh.transcript == NULL) {
        return;
    }
    fflush(g_sh.transcript);
    size_t n = g_sh.tr_size - g_sh.tr_sent;
    if (n > sizeof req->reply) {
        n = sizeof req->reply;
        req->more = true;
    }
    memcpy(req->reply, g_sh.tr_buf + g_sh.tr_sent, n);
    req->reply_len = n;
    g_sh.tr_sent += n;
}

/* ------------------------------------------------- the debuggee thread's REPL
 */

/* Hand one line to the velo REPL, exactly as src/velo/apps/debug_repl.c does —
 * same module, same task, same lazy registration.
 *
 * THE REGISTRY WRITE IS SERIALISED BY THE HANDSHAKE, and that is worth stating
 * because velo_module_register is unsynchronised (builtins.c says so: "ONE
 * DISPATCHER TASK RUNS AT A TIME"). Under S6 there are two threads that could
 * touch the registry — but a `dbg` command is BLOCKED on its reply for the
 * whole time this runs, and it is the only thing on the shell side that
 * registers a module. **The premise that completes it** (review, nit 10):
 * module stages register theirs once, up front
 * (velo_apps_builtin_register_stages), so no stage registers one while this
 * runs. The one dispatch that is NOT inside a request is the new
 * stop's `where`, which is why that is QUEUED (announce_pending) and typed here
 * rather than the moment the stop is seen. */
static void
shell_dispatch(const char *line)
{
    (void)velo_apps_linked_module_register("dbg");
    FILE *out = g_sh.transcript != NULL ? g_sh.transcript : stdout;
    (void)velo_apps_module_command_run("dbg", "main", out, line);
}

/* Apply what the line just dispatched asked the DRIVER for — the same latch
 * src/velo/apps/debug_repl.c consumes, read through the same accessor, so the
 * two drivers cannot disagree about what `continue` or `quit` mean. */
static void
shell_apply_request(void)
{
    switch (velo_debuglang_repl_take()) {
    case VELO_DEBUGLANG_REPL_CONTINUE:
        g_sh.prompting = false;
        g_sh.announced = false;
        break;
    case VELO_DEBUGLANG_REPL_QUIT:
        g_sh.quitting = true;
        g_sh.prompting = false;
        break;
    case VELO_DEBUGLANG_REPL_NONE:
        break;
    }
}

/* Announce a new stop, drain, and hand the reply back. The LAST write is
 * `done`, and it is a release store: the requester reads the reply after
 * observing it. */
static void
shell_complete(dbg_shell_req_t *req, bool ending)
{
    /* THE NEW STOP'S `where` GOES FIRST, so a reply reads exactly like the CLI
     * arm's transcript: the announcement, then the answer to what was asked.
     * The CLI arm prints it the moment the stop is seen; there is nowhere to
     * print it to here (the shell's frames carry no event channel — §1.2), so
     * it rides out with a reply instead. */
    if (g_sh.announce_pending) {
        g_sh.announce_pending = false;
        shell_dispatch("where");
    }
    req->ending = ending;
    req->more = !ending && !g_sh.prompting && !g_sh.quitting;
    shell_transcript_drain(req);
    atomic_store_explicit(&req->done, true, memory_order_release);
}

/* Whether the transcript holds bytes no reply has taken yet. */
static bool
shell_transcript_unsent(void)
{
    if (g_sh.transcript == NULL) {
        return false;
    }
    fflush(g_sh.transcript);
    return g_sh.tr_size > g_sh.tr_sent;
}

/* Service at most one marshalled line. Returns whether there was one.
 *
 * A LINE THAT LEAVES THE PROMPT DEFERS ITS REPLY, and that is the difference
 * between a debugger and a request/response echo. `continue`, the three step
 * verbs and an accepted `quit` all say "let the debuggee run"; answering them
 * the instant they are latched would send back an EMPTY frame and leave the
 * user to guess when to ask again — MEASURED on the first spelling, where
 * `dbg continue` followed by `dbg where` reported `not stopped` because the
 * entry task had not been dispatched yet. So the request is held and completed
 * where the CLI arm would have PRINTED: at the next stop, or when the program
 * ends. The program's own output answers it too, marked `more`, and the line
 * then posts a WAIT ROUND (a NULL line, which dispatches nothing) that is held
 * the same way: so the line follows the run in the foreground, as gdb's does,
 * and the output streams while it waits. A cancelled line is answered at once
 * (`interrupt`), and the line quits.
 *
 * THE REQUESTER'S WITHDRAW STAYS EXACT because the deferral happens AFTER the
 * claim: the slot is already NULL, so a timing-out requester's CAS fails, which
 * is precisely how it learns that the servicer owns the request and will
 * complete it. Every path out of the poll hook completes a pending one. */
static bool
shell_service_one(void)
{
    if (g_sh.pending != NULL) {
        return false; /* one line at a time; the deferred one is still open */
    }
    /* CLAIM, do not read: see the handshake comment above. */
    dbg_shell_req_t *req =
        atomic_exchange_explicit(&g_sh.slot, NULL, memory_order_acquire);
    if (req == NULL) {
        return false;
    }
    if (g_sh.announce_pending) {
        g_sh.announce_pending = false;
        shell_dispatch("where");
    }
    if (req->line != NULL) {
        shell_dispatch(req->line);
        shell_apply_request();
    }
    if (!g_sh.prompting) {
        g_sh.pending = req;
        return true;
    }
    shell_complete(req, false);
    return true;
}

/* Wait up to @p budget_ms for a line, in small steps so latency is not the
 * budget. Returns whether one was serviced. */
static bool
shell_wait_and_service(uint32_t budget_ms)
{
    for (uint32_t waited = 0; waited < budget_ms;
         waited += VELO_APPS_DBG_SHELL_IDLE_STEP_MS) {
        if (shell_service_one()) {
            return true;
        }
        velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_IDLE_STEP_MS *
                             1000000ull);
    }
    return shell_service_one();
}

/*
 * THE PRE-RUN PROMPT, and it is the ARM hook for the reason S1 measured
 * (deviation 1): a poll that returns true only YIELDS the controller, and the
 * ready band is FIFO, so the entry task's first dispatch follows immediately.
 * `arm` runs before ANY task is queued, which is the only point that can hold
 * the program — and it is the only place a breakpoint can be set before the
 * debuggee's first instruction.
 *
 * WHAT DIFFERS FROM THE CLI ARM: there is no stdin to block on, so "hold the
 * program" is a loop over the handshake rather than a loop over `fgets`. The
 * `armed` publish is what `dbg run` waits for; without it a user's very first
 * `dbg break` could arrive before the session could accept it.
 */
static void
shell_arm(const velo_lang_program_t *program, void *ctx)
{
    (void)program;
    (void)ctx;
    if (!velo_lang_debug_debuggee_alive()) {
        /* The session could not address the debuggee (a full task registry).
         * Every verb would still answer and the first poll would then retire
         * the controller and let the program run UNDEBUGGED. Say so instead —
         * the CLI arm's wording, for the same reason. */
        velo_text_puts(
            "dbg: cannot address the program (the task registry is full);"
            " running it undebugged\n",
            g_sh.transcript != NULL ? g_sh.transcript : stdout);
        g_sh.prompting = false;
        atomic_store_explicit(&g_sh.armed, true, memory_order_release);
        return;
    }
    g_sh.prompting = true;
    atomic_store_explicit(&g_sh.armed, true, memory_order_release);
    while (g_sh.prompting && !g_sh.quitting) {
        (void)shell_wait_and_service(VELO_APPS_DBG_SHELL_IDLE_MS);
    }
}

static bool
shell_poll(void *ctx)
{
    (void)ctx;

    const bool alive = velo_lang_debug_debuggee_alive();

    /* SEE THE STOP FIRST, because everything below keys on it: a deferred
     * reply is completed by it, and the prompt state is what the idle pacing
     * reads. `announced` is per-STOP, cleared when the session reports none,
     * which is what makes the next one announce itself. */
    if (alive && velo_lang_debug_stopped(NULL)) {
        if (!g_sh.announced) {
            g_sh.announced = true;
            g_sh.announce_pending = true;
            g_sh.prompting = true;
        }
    } else {
        g_sh.announced = false;
    }

    /* ANSWER A DEFERRED LINE THE MOMENT THERE IS SOMETHING TO SAY — a new stop,
     * the end of the run, the program's output, or the line's cancel. BEFORE
     * the arms below, which is what guarantees the completion: both of them
     * stop this hook from ever running again, and a request left claimed there
     * would hang its caller for as long as the shell lives. An accepted `quit`
     * is answered only once the debuggee is gone, which is what tells the
     * shutdown an accepted quit from a refused one; its output waits. */
    bool say = !g_sh.quitting && g_sh.pending != NULL &&
               (atomic_exchange_explicit(&g_sh.interrupt, false,
                                         memory_order_acquire) ||
                shell_transcript_unsent());
    if (g_sh.pending != NULL && (!alive || g_sh.announce_pending || say)) {
        shell_complete(g_sh.pending, !alive);
        g_sh.pending = NULL;
    }

    if (g_sh.quitting) {
        /* THE KILL IS ISSUED HERE, not where `quit` was typed: this is a task
         * dispatch, so velo_task_signal has a scheduler to route through. Once,
         * then wait — the signalled task unwinds on a later dispatch and clears
         * its own stop on the way out. Detaching before that happens would
         * LATCH abandonment and fail a run the user deliberately ended. */
        if (!g_sh.killed) {
            g_sh.killed = true;
            (void)velo_lang_debug_kill_debuggee();
        }
        if (alive) {
            return true;
        }
        velo_lang_debug_detach();
        return false;
    }

    if (!alive) {
        /* THE PROGRAM FINISHED. Returning false retires the controller, after
         * which the engine idles and velo_engine_run returns. The detach cannot
         * latch abandonment here for the reason src/velo/apps/debug_repl.c
         * states in full: a stopped task clears its own stop on its terminate
         * and unwind edges, so there is none left by the time the entry task is
         * gone. */
        velo_lang_debug_detach();
        return false;
    }

    if (shell_service_one()) {
        return true;
    }
    if (g_sh.prompting && g_sh.pending == NULL) {
        /* Idle at a stop. Pacing it is DEC-D2-PROMPT (a) in this topology: the
         * debuggee's children, timers and senders share this thread's engine,
         * so the hook must come back rather than sit here — it just need not
         * come back as fast as it can. */
        (void)shell_wait_and_service(VELO_APPS_DBG_SHELL_IDLE_MS);
    }
    return true;
}

/* BORROWED BY THE SESSION for its lifetime, per velo_lang_debug_attach's
 * contract, so it outlives the function that installs it. */
static const velo_lang_debug_hooks_t g_shell_hooks = {
    .arm = shell_arm, .poll = shell_poll, .ctx = NULL};

/* ------------------------------------------------------------- the thread */

static bool shell_front_end(const char *path, FILE *out);

/* The debuggee thread. Everything it touches is either thread-local (the print
 * stream), its own (the transcript), or the session — which nothing else may
 * touch while it runs. */
static void *
shell_thread_main(void *arg)
{
    (void)arg;
    (void)shell_transcript_open();

    if (!shell_front_end(g_sh.path,
                         g_sh.transcript != NULL ? g_sh.transcript : stdout)) {
        /* The program did not compile. Nothing was armed, so there is no
         * session to end and no request to answer — the diagnostics are in the
         * transcript and `dbg run` drains them when it reaps. */
        fflush(g_sh.transcript != NULL ? g_sh.transcript : stdout);
        atomic_store_explicit(&g_sh.finished, true, memory_order_release);
        return NULL;
    }

    velo_lang_cell_t result = velo_lang_cell_none();
    velo_lang_type_kind_t result_kind = VELO_LT_NONE;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_run_vm(g_sh.loaded.merged, "main", &result,
                                            &result_kind, &diag);
    (void)result;
    (void)result_kind;
    velo_lang_loaded_free(&g_sh.loaded);
    memset(&g_sh.loaded, 0, sizeof g_sh.loaded);

    /* THE BELT UNDER THE POLL HOOK's COMPLETION. Every arm there answers a
     * deferred line before it stops running, but a run that ends without ever
     * reaching a poll (no session could be armed, an immediate fault) leaves
     * one claimed — and a claimed request is exactly the one its caller cannot
     * withdraw. Answering it here costs nothing and closes the class. */
    if (g_sh.pending != NULL) {
        shell_complete(g_sh.pending, true);
        g_sh.pending = NULL;
    }

    FILE *out = g_sh.transcript != NULL ? g_sh.transcript : stdout;
    if (g_sh.quitting) {
        /* THE USER ENDED THE SESSION, so the program has no result to report —
         * the same fact `run_lang_file` prints for the CLI arm, and for the
         * same reason: a killed task's zero-initialised result reads as an
         * ANSWER for a program that never reached its `return`. */
        velo_text_puts("dbg: session ended; the program did not finish\n", out);
    } else if (rc != VELO_SUCCESS) {
        velo_lang_fault_print(out, diag.path, diag.line, diag.col, diag.msg);
    } else {
        velo_text_puts("dbg: the program finished\n", out);
    }
    fflush(out);

    /* PUBLISHED LAST, and it is what every waiter on the shell side keys on:
     * once this is true no hook will run again, so a request posted after it
     * would wait out its whole timeout. */
    (void)velo_lang_set_print_stream(NULL); /* the thread's seed goes with it */
    atomic_store_explicit(&g_sh.finished, true, memory_order_release);
    return NULL;
}

/* --------------------------------------------------------- the shell side */

/* Join a finished debuggee thread and hand back whatever it wrote after the
 * last reply — its final output, its fault, or its `dbg: the program finished`.
 *
 * THE JOIN IS THE SYNCHRONISATION. Before it the transcript belongs to the
 * debuggee thread and this one may not read it; after it, that thread has
 * provably stopped and everything it wrote is visible here. */
static void
shell_reap(FILE *out)
{
    if (!g_sh.live) {
        return;
    }
    (void)velo_thread_join(&g_sh.thread);
    g_sh.live = false;
    shell_transcript_close(out);
    if (velo_lang_debug_attached()) {
        /* Normally already done from inside the poll hook. This covers a run
         * that never reached one (a program with no runnable `main`), where
         * leaving a session attached would make the NEXT `dbg run` inherit it.
         */
        velo_lang_debug_detach();
    }
    atomic_store_explicit(&g_sh.armed, false, memory_order_relaxed);
    atomic_store_explicit(&g_sh.finished, false, memory_order_relaxed);
    g_sh.arm_failed = false;
    g_sh.path[0] = '\0';
}

/* Reap first if the debuggee has ended on its own since the last command: a
 * program that ran to completion between two `dbg` lines must not leave the
 * next one marshalling into a thread that is gone. */
static void
shell_reap_if_finished(FILE *out)
{
    if (g_sh.live &&
        atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        shell_reap(out);
    }
}

/* Whether the `dbg` line in flight should end the debuggee and return: its
 * stage was cancelled (a Ctrl-C, or `kill` of its job), its reader went, or
 * the shutdown asks. */
static bool
shell_line_cancelled(void)
{
    return g_sh.reader_gone || velo_stdio_cancelled() ||
           atomic_load_explicit(&g_sh.abort, memory_order_acquire);
}

/* Post one line (NULL: a wait round) onto the debuggee thread, wait for its
 * reply and write it to @p out. @p timeout_ms bounds the wait for the claim, 0
 * for none. With @p more, the line watches its cancel: one before the claim
 * withdraws the request (DBG_SHELL_CANCELLED), one after it has the poll hook
 * answer at once; `*more` says the debuggee still runs. */
static dbg_shell_post_t
shell_marshal(const char *line, FILE *out, uint32_t timeout_ms, bool *ending,
              bool *more)
{
    dbg_shell_req_t req;
    req.line = line;
    req.reply_len = 0;
    req.ending = false;
    req.more = false;
    atomic_store_explicit(&req.done, false, memory_order_relaxed);
    if (ending != NULL) {
        *ending = false;
    }
    if (more != NULL) {
        *more = false;
    }

    dbg_shell_req_t *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&g_sh.slot, &expected, &req,
                                                 memory_order_release,
                                                 memory_order_relaxed)) {
        velo_text_puts("dbg: busy (another debug command is in flight)\n", out);
        return DBG_SHELL_BUSY;
    }

    uint64_t deadline = timeout_ms == 0 ? UINT64_MAX
                                        : velo_clock_host_ns() +
                                              (uint64_t)timeout_ms * 1000000ull;
    uint32_t spins = 0;
    bool asked = false;
    while (!atomic_load_explicit(&req.done, memory_order_acquire)) {
        bool expired = velo_clock_host_ns() >= deadline;
        /* THE DRIVERLESS FAST-FAIL, the report protocol's own arm: `finished`
         * means no poll hook will ever run again, so nothing will service this.
         * Without it every line typed after a program ended would cost the
         * whole timeout. */
        bool dead = atomic_load_explicit(&g_sh.finished, memory_order_acquire);
        bool cancelled = more != NULL && !asked && shell_line_cancelled();
        if (expired || dead || cancelled) {
            /* WITHDRAW IF IT IS STILL OURS. The request lives on this frame; a
             * servicer that claimed it after we gave up would write into a dead
             * one — the exact use-after-free the exchange in shell_service_one
             * exists to make impossible. If the CAS fails the servicer owns it
             * and `done` is imminent (a cancel asks the poll hook for it), so
             * wait that one service out. */
            dbg_shell_req_t *mine = &req;
            if (atomic_compare_exchange_strong_explicit(&g_sh.slot, &mine, NULL,
                                                        memory_order_acq_rel,
                                                        memory_order_relaxed)) {
                if (dead && !expired) {
                    return DBG_SHELL_FINISHED; /* the caller reaps and reports
                                                */
                }
                if (cancelled) {
                    return DBG_SHELL_CANCELLED;
                }
                velo_text_puts("dbg: the debuggee did not answer\n", out);
                return DBG_SHELL_TIMED_OUT;
            }
            if (more == NULL) {
                while (!atomic_load_explicit(&req.done, memory_order_acquire)) {
                    velo_thread_sleep_ns(
                        (uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                        1000000ull);
                }
                break;
            }
            /* Claimed and held: the line keeps watching its cancel, which
             * asks the poll hook for the answer. */
            deadline = UINT64_MAX;
            if (cancelled) {
                asked = true;
                atomic_store_explicit(&g_sh.interrupt, true,
                                      memory_order_release);
            }
        }
        /* YIELD FIRST, THEN SLEEP. An ordinary line is answered on the
         * controller's next dispatch, so the first moments are worth spinning
         * for; a DEFERRED one (a `continue` into long work) may be seconds
         * away, and spinning that out burns a core for the whole of it. The
         * switch costs a fast reply at most one step of latency. */
        if (spins < VELO_APPS_DBG_SHELL_SPIN_ROUNDS) {
            spins++;
            velo_thread_yield();
        } else {
            velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                                 1000000ull);
        }
    }

    /* Answered: an interrupt the poll hook did not take is not the next
     * line's. */
    atomic_store_explicit(&g_sh.interrupt, false, memory_order_relaxed);
    if (req.reply_len > 0) {
        velo_stdio_write_begin();
        bool failed =
            fwrite(req.reply, 1, req.reply_len, out) != req.reply_len ||
            fflush(out) != 0;
        if (failed && velo_stdio_write_broke(errno)) {
            g_sh.reader_gone = true;
        }
    }
    if (ending != NULL) {
        *ending = req.ending;
    }
    if (more != NULL) {
        *more = req.more;
    }
    return DBG_SHELL_DELIVERED;
}

/* Load and check a .velo program, reporting every compile-time diagnostic into
 * @p out.
 *
 * IT IS CALLED ON THE DEBUGGEE'S OWN THREAD, AND THAT IS NOT A PREFERENCE — it
 * is a MEASURED requirement. `velo_lang_load_file_diags` reads the source
 * through `velo_file_read_all`, which BOOTS A PRIVATE SCHEDULER AND ENGINE and
 * attaches that scheduler to whatever thread called it; its teardown then
 * detaches, and on a thread that was already running a scheduler the caller
 * comes back UNBOUND. Loading from inside the `dbg` command — i.e. on a shell
 * core — left that core with no scheduler, and its next dispatch raised
 * `velo__io_wait: no running scheduler` and then tripped
 * `velo_scheduler_dispatch_inbound`'s own-thread assert. (`velo_file_read_all`
 * now restores the caller's binding, so the corruption is closed at both ends;
 * the placement here is still the right one, because it is also what keeps
 * the shell core out of the whole compile-and-run, exactly as `velo prog.velo`
 * keeps a compile off its scheduler; the compile itself hops to the compiler's
 * stack, velo/lang/front_stack.h.)
 *
 * THE DIAGNOSTICS STILL REACH THE USER SYNCHRONOUSLY: they go into the
 * transcript, and a load that fails ends the run — so `dbg run` reaps and
 * drains the transcript into its own reply before returning.
 *
 * It is the same two-phase report `src/velo/main_lang.c` does for the CLI — the
 * loader raises import diagnostics, the checker the rest, both into one list so
 * the order is source order. No policy is applied: the shell has no
 * --warnings-as-errors to apply. */
static bool
shell_front_end(const char *path, FILE *out)
{
    const velo_lang_diag_policy_t policy = {.warnings_as_errors = false,
                                            .notes_as_errors = false};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_eval_diag_t diag = {0};

    velo_error_code_t rc =
        velo_lang_load_file_diags(path, &g_sh.loaded, &diags, &diag);
    if (rc == VELO_SUCCESS) {
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_diags(g_sh.loaded.merged, &diag, &diags,
                                       &policy, &types);
        velo_lang_typeinfo_free(types);
    }
    velo_lang_diag_report(&diags, &policy, path, out);
    bool in_list = velo_lang_diag_has_error(&diags);
    velo_lang_diag_list_destroy(&diags);
    if (rc != VELO_SUCCESS) {
        if (!in_list && diag.msg[0] != '\0') {
            velo_lang_diag_print(out, path, VELO_LANG_SEVERITY_ERROR, diag.line,
                                 diag.col, diag.msg);
        }
        velo_lang_loaded_free(&g_sh.loaded);
        memset(&g_sh.loaded, 0, sizeof g_sh.loaded);
        return false;
    }
    return true;
}

/* `dbg run <path>` — load the program, attach the session, start the thread,
 * and wait for it to reach the pre-run prompt. 1 when this call started no
 * debuggee.
 */
static int
shell_run(const char *path, FILE *out)
{
    if (g_sh.live) {
        velo_text_printf(out, "dbg: already debugging %s (`dbg quit` first)\n",
                         g_sh.path);
        return 1;
    }
    if (path == NULL || *path == '\0') {
        velo_text_puts("dbg: usage: dbg run <program.velo>\n", out);
        return 1;
    }
    /* EVERY PER-RUN FLAG IS RESET HERE, on the thread that owns them and before
     * the one that reads them exists. */
    g_sh.prompting = false;
    g_sh.announced = false;
    g_sh.announce_pending = false;
    g_sh.quitting = false;
    g_sh.killed = false;
    g_sh.arm_failed = false;
    g_sh.pending = NULL;
    g_sh.transcript = NULL;
    g_sh.tr_buf = NULL;
    g_sh.tr_size = 0;
    atomic_store_explicit(&g_sh.slot, NULL, memory_order_relaxed);
    atomic_store_explicit(&g_sh.armed, false, memory_order_relaxed);
    atomic_store_explicit(&g_sh.finished, false, memory_order_relaxed);
    snprintf(g_sh.path, sizeof g_sh.path, "%s", path);

    /* ATTACHED FROM HERE, BEFORE THE THREAD EXISTS, which is the one moment at
     * which touching the session from this thread is safe: there is no debuggee
     * yet, and the spawn below is what publishes it. velo_lang_run_vm arms the
     * session from inside its own call, so a session attached later would miss
     * both the arm and the controller. */
    velo_lang_debug_attach(&g_shell_hooks);

    if (velo_thread_spawn(&g_sh.thread, shell_thread_main, NULL) != 0) {
        velo_lang_debug_detach();
        g_sh.path[0] = '\0';
        velo_text_puts("dbg: cannot start the debuggee thread\n", out);
        return 1;
    }
    g_sh.live = true;

    const uint64_t deadline = velo_clock_host_ns() +
                              (uint64_t)VELO_APPS_DBG_SHELL_ARM_MS * 1000000ull;
    while (!atomic_load_explicit(&g_sh.armed, memory_order_acquire) &&
           !atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        if (velo_clock_host_ns() >= deadline) {
            /* RECORDED, NOT JUST REPORTED (review, finding 2). Returning with
             * `live` true and `armed` false would make every later line pay a
             * full 5 s timeout and would send the shutdown down the unbounded
             * abandon path. The flag is what lets both refuse cheaply. */
            g_sh.arm_failed = true;
            velo_text_puts("dbg: the debuggee did not reach its first prompt\n",
                           out);
            return 1;
        }
        velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                             1000000ull);
    }
    if (atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        /* It ended before it ever stopped — no `main`, or a program that armed
         * undebuggable. Its own words are in the transcript. */
        shell_reap(out);
        return 1;
    }
    velo_text_printf(
        out,
        "dbg: debugging %s — set breakpoints, then `dbg continue`\n"
        "dbg: every other `dbg <line>` is one REPL line "
        "(`dbg help` lists them)\n",
        g_sh.path);
    return 0;
}

/* Wait for `finished`, bounded. Returns whether it arrived. */
static bool
shell_wait_finished(uint32_t timeout_ms)
{
    const uint64_t deadline =
        velo_clock_host_ns() + (uint64_t)timeout_ms * 1000000ull;
    while (!atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        if (velo_clock_host_ns() >= deadline) {
            return false;
        }
        /* SLEEP, NOT YIELD: a tight yield loop burns a core for the whole
         * wait, and the shutdown's wait runs on a scheduler. */
        velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                             1000000ull);
    }
    return true;
}

/* A cancelled line ends the debuggee, as a Ctrl-C ends any foreground
 * program: the `quit` a user would type, so its check and its kill are the
 * verb's own. A refused quit (a stopped task the program spawned) leaves it at
 * its stop. */
static void
shell_quit_cancelled(FILE *out)
{
    if (!g_sh.live || g_sh.arm_failed ||
        atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        return;
    }
    bool ending = false;
    if (shell_marshal("quit", out, VELO_APPS_DBG_SHELL_TIMEOUT_MS, &ending,
                      NULL) == DBG_SHELL_DELIVERED &&
        ending) {
        (void)shell_wait_finished(VELO_APPS_DBG_SHELL_QUIT_MS);
    }
}

static int
shell_command(FILE *out, const char *args)
{
    /* A program that finished between two commands is collected first, so its
     * tail output reaches the user and the next line is not marshalled into a
     * thread that is gone. */
    shell_reap_if_finished(out);

    const char *line = args != NULL ? args : "";
    while (*line == ' ' || *line == '\t') {
        line++;
    }

    if (*line == '\0') {
        if (g_sh.live) {
            velo_text_printf(out, "dbg: debugging %s\n", g_sh.path);
        } else {
            velo_text_puts("dbg: no debuggee\n", out);
        }
        velo_text_puts("usage: dbg run <program.velo> | dbg <repl-line>\n",
                       out);
        return 0;
    }

    if (strncmp(line, "run", 3) == 0 &&
        (line[3] == '\0' || line[3] == ' ' || line[3] == '\t')) {
        const char *path = line + 3;
        while (*path == ' ' || *path == '\t') {
            path++;
        }
        int rc = shell_run(path, out);
        if (shell_line_cancelled()) {
            shell_quit_cancelled(out);
            shell_reap_if_finished(out);
            return VELO_APPS_STAGE_CANCELLED;
        }
        return rc;
    }

    if (g_sh.live && g_sh.arm_failed) {
        /* It never reached its first prompt, so nothing will service a line.
         * Refusing here is what keeps every subsequent `dbg` from paying the
         * whole handshake timeout (review, finding 2). */
        velo_text_puts("dbg: the debuggee never reached its first prompt; "
                       "`exit` and start the shell again\n",
                       out);
        return 0;
    }

    if (!g_sh.live) {
        /* REFUSED HERE RATHER THAN IN velo, which is what keeps the velo source
         * unchanged: `dbg.velo`'s own "no debug session" message names
         * `velo --debug`, the CLI arm, and would be wrong advice at a shell
         * prompt. Nothing is dispatched, so that line stays unreachable from
         * this driver. */
        velo_text_puts("dbg: no debuggee — `dbg run <program.velo>` first\n",
                       out);
        return 0;
    }

    /* THE LINE FOLLOWS THE RUN, gdb's foreground wait: a line that resumes
     * the debuggee holds the shell until the next stop, the program's end or
     * the line's cancel, writing the program's output as it comes. */
    bool ending = false;
    bool more = false;
    dbg_shell_post_t posted = shell_marshal(
        line, out, VELO_APPS_DBG_SHELL_TIMEOUT_MS, &ending, &more);
    while (posted == DBG_SHELL_DELIVERED && more && !ending &&
           !shell_line_cancelled()) {
        posted = shell_marshal(NULL, out, 0, &ending, &more);
    }
    bool cancelled = shell_line_cancelled();
    if (cancelled && !ending) {
        shell_quit_cancelled(out);
    }
    /* A `quit`, a `continue` that ran the program out, or a step that ended it
     * all leave the thread finishing. `ending` is the servicer SAYING so, which
     * is what makes the reply and the program's tail arrive together: the
     * `finished` flag is published later — after the engine has returned and
     * the run has had its last word — so polling it here would usually miss by
     * a few microseconds and hand the tail to the NEXT command instead. */
    if (ending) {
        (void)shell_wait_finished(VELO_APPS_DBG_SHELL_QUIT_MS);
    }
    if (atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        shell_reap(out);
    }
    return cancelled ? VELO_APPS_STAGE_CANCELLED : 0;
}

/* Take the shell side for one `dbg` line or the shutdown. With @p wait_ms, a
 * line in flight is asked to end the debuggee and return (`abort`), and is
 * waited for that long; 0 takes it only when free. */
static bool
shell_claim(uint32_t wait_ms)
{
    if (wait_ms == 0) {
        return !atomic_exchange_explicit(&g_sh.busy, true,
                                         memory_order_acquire);
    }
    const uint64_t deadline =
        velo_clock_host_ns() + (uint64_t)wait_ms * 1000000ull;
    while (atomic_exchange_explicit(&g_sh.busy, true, memory_order_acquire)) {
        if (velo_clock_host_ns() >= deadline) {
            atomic_store_explicit(&g_sh.abort, false, memory_order_release);
            return false;
        }
        atomic_store_explicit(&g_sh.abort, true, memory_order_release);
        velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                             1000000ull);
    }
    atomic_store_explicit(&g_sh.abort, false, memory_order_release);
    return true;
}

static void
shell_release(void)
{
    atomic_store_explicit(&g_sh.busy, false, memory_order_release);
}

int
velo_apps_debug_shell_command(FILE *out, const char *args)
{
    /* ONE LINE AT A TIME: a line runs on a stage's thread of its own, so a
     * second one (a `dbg` in the background, then another) would race it. */
    if (!shell_claim(0)) {
        velo_text_puts("dbg: busy (another `dbg` line is running)\n", out);
        return 1;
    }
    g_sh.reader_gone = false;
    int rc = shell_command(out, args);
    if (g_sh.reader_gone) {
        rc = VELO_EXIT_BROKEN_PIPE;
    }
    shell_release();
    return rc;
}

/* The shutdown, holding the shell side. */
static void
shell_shutdown(void)
{
    if (!g_sh.live) {
        return;
    }
    if (atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        shell_reap(NULL);
        return;
    }
    if (g_sh.arm_failed) {
        /* Nothing is serving the handshake, so a `quit` would only burn its
         * timeout. The thread is still inside velo_lang_run_vm; the global
         * shutdown that follows this call is what ends it, and the join is
         * what waits (review, finding 2). */
        velo_text_puts(
            "dbg: the debuggee never reached its first prompt; leaving it to"
            " the shutdown\n",
            stderr);
        if (shell_wait_finished(VELO_APPS_DBG_SHELL_QUIT_MS)) {
            shell_reap(NULL);
        }
        return;
    }

    /* SAID OUT LOUD, and it is the POSITIVE half of the disconnect pin. The
     * warning in velo_apps_debug_shell_join proves the wind-down did not
     * happen; its absence alone would also be satisfied by a server that
     * crashed on the way out, which is exactly the failure this path exists to
     * prevent. So the success says so too, on stderr, where a client that is
     * already gone can still be replaced by a test reading the server's. */
    velo_text_puts("dbg: winding down the debuggee before the shell exits\n",
                   stderr);

    /* THE RULED POLICY, ISSUED WITH NOBODY WATCHING. `quit` is a `dbg.velo`
     * verb, so it is marshalled like any other line: the velo half decides
     * (velo_lang_debug_quit_check), the poll hook kills, and the refusal — a
     * stopped task the program SPAWNED, the OPEN DEFECT's shape — comes back as
     * text nobody will read.
     *
     * THE VERDICT IS THE POST's, NOT THE TEXT's (review, finding 1). An
     * accepted `quit` leaves the prompt, so its reply is DEFERRED and arrives
     * only once the debuggee is gone — which is what `ending` says. A REFUSAL
     * is the one outcome that comes back DELIVERED with `ending` false;
     * everything else (a busy slot, a debuggee that stopped answering, a run
     * that ended first) is a different fact and must not be read as one, or
     * the branch below resumes a debuggee nobody refused and waits for it
     * forever. */
    bool ending = false;
    dbg_shell_post_t posted = shell_marshal(
        "quit", stderr, VELO_APPS_DBG_SHELL_TIMEOUT_MS, &ending, NULL);
    if (posted == DBG_SHELL_FINISHED ||
        (posted == DBG_SHELL_DELIVERED && ending)) {
        (void)shell_wait_finished(VELO_APPS_DBG_SHELL_QUIT_MS);
        shell_reap(NULL);
        return;
    }
    if (posted != DBG_SHELL_DELIVERED) {
        /* IT IS NOT ANSWERING, which is not a refusal — so it does not get the
         * refusal's remedy. Resuming a debuggee that never took the `quit`
         * would be acting on a ruling nobody gave, and the unbounded wait that
         * follows one would hang the shell. Bound it, say so, and let the
         * global shutdown and the join finish the job. */
        velo_text_puts("dbg: the debuggee is not answering; leaving it to the "
                       "shutdown\n",
                       stderr);
        if (shell_wait_finished(VELO_APPS_DBG_SHELL_QUIT_MS)) {
            shell_reap(NULL);
        }
        return;
    }

    /* THE QUIT WAS REFUSED, and there is no one to tell. This is exactly the
     * position `velo --debug` is in at EOF with a spawned task stopped, and the
     * answer is the same one: RESUME, and let the program finish. Abandoning it
     * instead is the open defect's heap use-after-free (DEC-D0-ABANDON is
     * unruled and this epic must not answer it), and the shell's shutdown is
     * about to stop every engine in the process — including the debuggee's,
     * mid-stop — which is that same abandonment arriving from the other end.
     *
     * SO THE WAIT IS UNBOUNDED, deliberately, and it is the CLI arm's own
     * posture rather than a new one: `velo --debug prog.velo < script` with a
     * refused quit waits for the program too. A user with a runaway debuggee
     * therefore waits for it here as well — loudly, which is the part that can
     * be improved without a ruling. */
    velo_text_puts(
        "dbg: the stopped task is one the program spawned, which cannot be "
        "killed safely (docs/debugger-core.md, DEC-D0-ABANDON); resuming and "
        "waiting for the program to finish before shutting down\n",
        stderr);
    (void)shell_marshal("continue", stderr, VELO_APPS_DBG_SHELL_TIMEOUT_MS,
                        NULL, NULL);
    while (!atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                             1000000ull);
    }
    shell_reap(NULL);
}

void
velo_apps_debug_shell_shutdown(void)
{
    /* A `dbg` line in flight (one in the background, or one whose Ctrl-C
     * outlived its line) ends the debuggee itself once asked; one that does
     * not within the bound is left to velo_apps_debug_shell_join. */
    if (!shell_claim(VELO_APPS_DBG_SHELL_CLAIM_MS)) {
        velo_text_puts("dbg: a `dbg` line is still running; leaving it to the"
                       " shutdown\n",
                       stderr);
        return;
    }
    shell_shutdown();
    shell_release();
}

void
velo_apps_debug_shell_join(void)
{
    if (!shell_claim(VELO_APPS_DBG_SHELL_CLAIM_MS)) {
        /* A line that outlasted the bound: the process shutdown ends its run,
         * and every wait in it keys on `finished`, so it returns; the shell
         * side is taken only then. */
        while (!atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
            velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                                 1000000ull);
        }
        while (
            atomic_exchange_explicit(&g_sh.busy, true, memory_order_acquire)) {
            velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                                 1000000ull);
        }
    }
    if (!g_sh.live) {
        shell_release();
        return;
    }
    /* FINDING A LIVE DEBUGGEE HERE IS ITSELF THE DIAGNOSTIC, and it is what the
     * disconnect pin asserts the ABSENCE of. Every ordinary way a session ends
     * runs velo_apps_debug_shell_shutdown first — a line's `exit`, and the end
     * of a run of the shell, at an EOF or a stop (src/velo/main.c) — so `live`
     * is already false by the time this is called. Still true means the
     * debuggee was torn down BY the process-global shutdown instead of wound
     * down before it: docs/debugger-core.md §4.3's
     * engine-teardown-under-a-paused-task hazard, which with a stopped spawned
     * child is the OPEN DEFECT's heap use-after-free. Loud rather than silent,
     * because the alternative is a corruption nobody can see from a green
     * ladder.
     *
     * NOTHING IS ASKED OF IT either way. By here the shutdown flag has stopped
     * the debuggee's engine loop and velo_lang_run_vm is returning; all that is
     * left is to be sure the thread has RETURNED before the runtime it was
     * using is torn down under it. */
    velo_text_puts(
        "dbg: a debuggee was still running when the shell exited; it was torn"
        " down by the process shutdown rather than wound down\n",
        stderr);
    while (!atomic_load_explicit(&g_sh.finished, memory_order_acquire)) {
        velo_thread_sleep_ns((uint64_t)VELO_APPS_DBG_SHELL_WAIT_STEP_MS *
                             1000000ull);
    }
    shell_reap(NULL);
    shell_release();
}

#else /* _WIN32: the shell arm is POSIX-only (its drain is open_memstream). */

#include <stdio.h>

int
velo_apps_debug_shell_command(FILE *out, const char *args)
{
    (void)args;
    velo_text_puts("dbg: the shell debug arm is POSIX-only; "
                   "use `velo --debug <program.velo>`\n",
                   out);
    return 1;
}

void
velo_apps_debug_shell_shutdown(void)
{
}

void
velo_apps_debug_shell_join(void)
{
}

#endif /* _WIN32 */
