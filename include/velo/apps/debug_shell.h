/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file debug_shell.h
 * @brief `dbg` as a shell command: the debug REPL's SECOND DRIVER (D2 slice 6).
 *
 * The design of record is `docs/debugger-repl.md`; DEC-D2-TOPOLOGY (b) is what
 * this file implements — **the debuggee on its own OS thread inside the shell
 * server, every session operation marshalled onto that thread through the
 * controller's poll hook**. The whole topology:
 *
 * ```
 * shell command thread                  debuggee thread
 * --------------------                  ---------------
 * `dbg run prog.velo`  --spawn------->  velo_lang_run_vm  (blocks)
 *                                         └─ debug controller task
 * `dbg break 7`  --post request-->           └─ arm/poll hook (HERE)
 *                <--reply (bytes)---              └─ dispatch the line into
 *                                                    modules/dbg/dbg.velo
 * ```
 *
 * THE VELO SOURCE IS UNCHANGED, which is the whole reason DEC-D2-TOPOLOGY
 * ruled (a)-then-(b): `modules/dbg/dbg.velo` and its fifty `debug` rows are
 * driven here exactly as `src/velo/apps/debug_repl.c` drives them. What differs
 * is only where the line comes from and where the bytes go.
 *
 * ONE THREAD MAY TOUCH THE SESSION, AND IT IS NOT THIS ONE. The session
 * (`velo/lang/vmdebug.h`, `g_dbg`) is unsynchronised process-global state,
 * documented safe only because "the poll hook is the ONLY place a debugger may
 * touch the session while a debuggee is live" (`docs/debugger-repl.md` §1.1).
 * So a `dbg` shell command NEVER calls a `velo_lang_debug_*` reader: it posts
 * the typed line into a one-slot handshake and spins on the reply, and the poll
 * hook — running on the debuggee's own thread — is what executes it. The
 * handshake is `velo_scheduler_request_report`'s shape and for the identical
 * reason: the operation must happen where the data is coherent.
 *
 * POSIX ONLY: the drain below is an `open_memstream`. On Windows every entry
 * point here answers "use `velo --debug <prog.velo>`", which is the arm that
 * does work there.
 */
#ifndef VELO_APPS_DEBUG_SHELL_H
#define VELO_APPS_DEBUG_SHELL_H

#include <stdbool.h> /* bool */
#include <stdio.h>   /* FILE */

/**
 * @brief Run one `dbg` shell command line into @p out. The handler behind
 * the `dbg` row, a C command of velo/apps/builtins.h.
 *
 * @param out  Where the reply goes: the stage's stdout, written as the reply
 *             comes (the row is `on_stage`, so this runs on the stage's own
 *             thread and may wait).
 * @param args Everything after the command word, or NULL/"" for the usage.
 * @return 1 when `dbg run` starts no debuggee (no path, already debugging, a
 *         program that cannot load, type-check or reach `main`, or a debuggee
 *         that never prompts), when another `dbg` line is running, and always
 *         on Windows; @ref VELO_APPS_STAGE_CANCELLED when the line was
 *         cancelled; else 0.
 *
 * A LINE THAT RESUMES THE DEBUGGEE FOLLOWS IT IN THE FOREGROUND, as gdb's
 * does: it returns at the next stop or the program's end, writing the
 * program's output as it comes. A cancel of the line (its stage's, see
 * @ref velo_stdio_cancelled: a Ctrl-C, or `kill` of its job), or the shutdown,
 * ends the debuggee as `quit` does, unless `quit` refuses.
 *
 * TWO KINDS OF LINE, told apart HERE rather than in velo. `run <path>` starts a
 * debuggee (there is no such verb in `dbg.velo`, and there must not be: a velo
 * command cannot own a thread). Everything else is one REPL line, marshalled
 * verbatim onto the debuggee thread — so `dbg break 7`, `dbg bt`, `dbg quit`
 * are the same verbs the `velo --debug` prompt takes, with the same bytes back.
 *
 * A `dbg quit` ends the DEBUGGEE, not the shell.
 */
int velo_apps_debug_shell_command(FILE *out, const char *args);

/**
 * @brief End a live debug session before the shell shuts down. Idempotent, and
 *        a no-op when no debuggee was ever started.
 *
 * CALLED WHEN A SESSION ENDS: at a line's `exit`, at the REPL's EOF and after
 * a run of the shell (src/velo/main.c). The shell's end requests a
 * PROCESS-GLOBAL shutdown, and that flag stops EVERY engine loop — the
 * debuggee's included, mid-stop. Tearing an engine down under a paused task
 * is `docs/debugger-core.md` §4.3's hazard, and with a stopped spawned child it
 * is the OPEN DEFECT's heap use-after-free. So the debuggee is wound down HERE,
 * before that flag is ever set.
 *
 * THE POLICY IS DEC-D2-ABANDON-POLICY's, UNCHANGED: `quit` = kill-then-detach,
 * with refuse as the fallback when the stopped task is one the program spawned.
 * A session's end has nobody to refuse TO, so the refusal falls through to the
 * same move `velo --debug` makes at EOF — resume, and let the program finish.
 * This epic does not resolve DEC-D0-ABANDON and this function must not either.
 *
 * A `dbg` LINE IN FLIGHT (one in the background) is asked to end the debuggee
 * itself and waited for, bounded; one that outlasts the bound is left to
 * @ref velo_apps_debug_shell_join.
 *
 * NO RESULT, because there is no answer a caller could act on: every outcome
 * either ends the debuggee here or hands it to
 * @ref velo_apps_debug_shell_join, and each one is already reported on stderr.
 * (An earlier spelling returned a `bool` that was true on every path — a
 * promise the implementation never kept.)
 */
void velo_apps_debug_shell_shutdown(void);

/**
 * @brief Wait for a started debuggee's run to end and join its thread. Never
 *        marshals anything.
 *
 * THE BELT BEHIND @ref velo_apps_debug_shell_shutdown, for the paths that never
 * reach an `exit`: once a process-global shutdown has been requested, the
 * debuggee's engine loop falls out on its own, so there is nothing to ask it —
 * only a thread to join before the process tears the runtime down under it.
 * Call it before `velo_shutdown()`.
 */
void velo_apps_debug_shell_join(void);

#endif /* VELO_APPS_DEBUG_SHELL_H */
