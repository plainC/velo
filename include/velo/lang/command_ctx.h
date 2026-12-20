/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file command_ctx.h
 * @brief What a velo-written SHELL COMMAND knows about the dispatch that ran
 *        it, as a per-thread install/restore slot (D0 slice 1).
 *
 * The second member of the pattern @ref velo/lang/print_stream.h established:
 * a shell command's handler is handed context by its dispatcher that a velo
 * program has no other way to reach, so the apps layer INSTALLS it on this
 * thread for the duration of the drive and RESTORES it afterwards, and the
 * program reads it through a stdlib native. The stream a command's `print`
 * writes to was the first such datum; how many schedulers the dispatcher named
 * is the second.
 *
 * WHY NOT JUST COUNT THE LIVE SCHEDULERS. Because that is a DIFFERENT
 * QUESTION, and answering it would change `ps`'s output. `num_schedulers` is a
 * PARAMETER of a command's run (@ref velo_apps_command_t) — the shell's
 * statement of how much of the cluster this command is about — and there is no
 * global to read it from. The shell's integration tests pass 1 against
 * processes that have several live schedulers, so a native that walked
 * `g_velo_schedulers[]` would answer honestly and print rows the C command
 * never printed.
 *
 * SAVE AND RESTORE, never "set then clear". The slot is per-thread and
 * outlives any one command; leaving a value installed would hand the NEXT
 * program on this thread a count that belongs to a dispatch that has finished.
 * Restoring the previous value also makes the install NEST, which a
 * clear-to-zero would not.
 *
 * ZERO IS THE UNSET VALUE, and it is honest rather than a sentinel: a program
 * that was not run as a shell command has no dispatcher and therefore no
 * cluster to enumerate, so `debug.num_schedulers()` reporting 0 makes a
 * standalone `velo ps.velo` print its headers and no rows — which is exactly
 * what a `ps` with nothing to look at should print.
 *
 * SAME THREAD-CONFINEMENT CAVEAT AS THE PRINT STREAM, and for the same reason:
 * a task that moved its work to another thread would read THAT thread's slot.
 * For the one consumer this has, that cannot arise — `--emit-module` refuses a
 * `main` that spawns, awaits or parks, so the task runs to completion on the
 * thread that installed the value.
 */
#ifndef VELO_LANG_COMMAND_CTX_H
#define VELO_LANG_COMMAND_CTX_H

#include <stdint.h>

/**
 * @brief How many schedulers the dispatcher told THIS thread's command about.
 * @return 0 when nothing has been installed (see the file comment).
 */
uint32_t velo_lang_command_num_schedulers(void);

/**
 * @brief Install @p count for this thread's command; returns the previous.
 *
 * @param count The dispatcher's `num_schedulers` argument.
 * @return What was installed before — pass it back to restore, which is the
 *         only correct way to nest.
 */
uint32_t velo_lang_set_command_num_schedulers(uint32_t count);

#endif /* VELO_LANG_COMMAND_CTX_H */
