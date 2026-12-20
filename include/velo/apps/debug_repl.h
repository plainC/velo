/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file debug_repl.h
 * @brief `velo --debug prog.velo`: the debug REPL's DRIVER (D2 slice 1).
 *
 * The design of record is `docs/debugger-repl.md`; DEC-D2-TOPOLOGY (a) is what
 * this file implements — **one process, one thread, the REPL driven from the
 * debug controller's poll hook**. The whole topology in four lines:
 *
 * ```
 * velo_lang_vm_run  (blocks in velo_engine_run on the calling thread)
 *   └─ the debug controller task, queued AHEAD of the entry task
 *        └─ poll hook (HERE): stopped? read one line from stdin
 *             └─ velo_apps_module_command_run("dbg", "main", out, line)
 *                  └─ modules/dbg/dbg.velo — the verbs
 * ```
 *
 * WHY THE VERBS ARE NOT HERE. This file knows how to read a line, when to
 * prompt, and when the debuggee has finished; it knows nothing about `break` or
 * `locals`. That split is the whole argument for shipping (a) before the shell
 * arm (S6): the shell arm is a SECOND DRIVER for the same velo source, not a
 * rewrite. The one thing this file does type for the user is `where` at a new
 * stop — which is what a debugger prints when it stops, and exactly what the
 * user would have typed next.
 *
 * THE PROMPT POLLS RATHER THAN BLOCKS (DEC-D2-PROMPT (a)), the same 50 ms
 * `poll(stdin)` the shell REPL uses (`src/velo/shell/shell.c`). The debuggee,
 * its children, its timers and the controller all share ONE single-core engine,
 * so a blocking read here would freeze every one of them for as long as the
 * user is thinking — silently contradicting `docs/debugger-core.md` §4.2's
 * promise that a paused task's siblings keep running. The cost is a busy core
 * while a prompt is up, which is what the shell REPL already spends.
 *
 * A SCRIPTED SESSION IS THE SAME PATH (DEC-D2-SCRIPT (a)): stdin is read the
 * same way whether it is a tty or a pipe, so `printf 'break 7\ncontinue\n' |
 * velo --debug prog.velo` works and is how the native arm of the binding is
 * pinned at all. EOF is a `quit`.
 */
#ifndef VELO_APPS_DEBUG_REPL_H
#define VELO_APPS_DEBUG_REPL_H

#include <stdbool.h> /* bool */
#include <stdio.h>   /* FILE — the REPL's own two streams */

/**
 * @brief Attach the REPL as THE debug session, reading @p in and writing
 *        @p out. Replaces any previous session.
 *
 * CALL IT BEFORE `velo_lang_run_vm`, which is the only window there is: the VM
 * arms the session and queues the controller from inside that call, and a
 * session attached later would miss both.
 *
 * THE FIRST PROMPT COMES UP BEFORE THE PROGRAM RUNS, and that is not a
 * courtesy — it is the only place a breakpoint can be set. The controller is
 * queued AHEAD of the entry task, so its first poll precedes the debuggee's
 * first instruction; `continue` there means "start it".
 *
 * @param in  Where lines are read; NULL means `stdin`.
 * @param out Where the prompt, the verbs' output and any driver diagnostic go;
 *            NULL means `stdout`. The DEBUGGEE's own `print` is not redirected
 *            here — it goes to this thread's print stream — so pass a stream
 *            that interleaves correctly with it (i.e. `stdout`) unless a test
 *            wants only the REPL's half.
 */
void velo_apps_debug_repl_attach(FILE *in, FILE *out);

/**
 * @brief Did the session end by a `quit` (or an EOF, which is one) rather than
 *        by the program finishing?
 *
 * A HOST MUST ASK, and the reason is the one `docs/debugger-core.md` §9 states
 * about abandonment: a killed debuggee leaves `velo_lang_run_vm` reporting
 * SUCCESS with the task's zero-initialised result, so `velo prog.velo` would
 * print `0` and exit 0 for a program that never reached its `return`. That
 * arm's own guard cannot see this case — a killed task unwinds properly and
 * clears its own stop, which is exactly NOT abandonment — so the fact lives
 * here, where the driver knows it.
 *
 * True after the pre-run EOF too, where the program never started at all.
 */
bool velo_apps_debug_repl_quit_requested(void);

/**
 * @brief Detach the REPL, if it is still attached. Safe to call after the run
 *        whether or not the session ended itself.
 *
 * A quit, an EOF and a finished program all detach from inside the poll hook —
 * which is the supported place to do it — so this is normally a no-op. It
 * exists for the paths that never reach a poll at all (a program that fails to
 * compile), where leaving a session attached would make the NEXT run in the
 * same process debugged by a REPL nobody asked for.
 */
void velo_apps_debug_repl_detach(void);

#endif /* VELO_APPS_DEBUG_REPL_H */
