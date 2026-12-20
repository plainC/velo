/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file shell_host.h
 * @brief What `modules/shell/vsh.velo` reaches by host `@extern`.
 *
 * The velo shell's command table is `vsh.velo`'s; what stays here is the C
 * half of the rows it runs, and the process's one REPL: its line reader, its
 * status, and the Ctrl-C it takes. One REPL per process, since an `@extern` has
 * no receiver to carry a session: a session is the process, and scope 0 and
 * the job queue are its.
 *
 * A command stage's status arrives as one decimal line on a socket, in the
 * launcher's reply format, so a stage task parks on it as on a subprocess.
 *
 * A C row's body needs what only a scheduler thread has (QSBR for task headers,
 * a scheduler to answer a report) or owns the dispatcher's state, so it runs on
 * the stage's task, into a temporary file, and a thread writes the bytes. One
 * at a time in the process: two would wait on each other's schedulers, and
 * `eval` and `dbg` have one session each. A task that finds the row busy gets
 * @ref VELO_APPS_SHELL_STAGE_BUSY and parks, since a scheduler that blocked
 * here could not answer the report the running row may be waiting for.
 */
#ifndef VELO_APPS_SHELL_HOST_H
#define VELO_APPS_SHELL_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/module.h" /* VELO_HOST_EXPORT */
#include "velo/task.h"

/** What @ref velo_apps_shell_stage_start says when a C row is running. */
#define VELO_APPS_SHELL_STAGE_BUSY (-2)

/**
 * @brief Size of a shell input-line buffer, NUL included.
 *
 * ONE cap for every shell path: the REPL's stdin and a `.velosh` script's
 * reader. A longer line is REFUSED, loudly and identically on both, with
 * `velo: line too long (limit 255 bytes)`: widening one buffer only moves the
 * disagreement, and a command line is not a data channel.
 */
#define VELO_APPS_SHELL_LINE_MAX 256

/** The longest value a shell variable holds: a loop doubling one must end. */
#define VELO_APPS_SHELL_VAR_MAX ((size_t)64 * 1024)

/**
 * @brief Allocates the velo REPL task, on this process's stdin and stdout.
 *
 * However the task ends, it requests the engine's shutdown: a session ends
 * with its process.
 *
 * @param num_schedulers What `ps` and its kin are told.
 * @return The task, or NULL. It takes a task's usual creation reference.
 */
VELO_HOST_EXPORT velo_task_header_t *
velo_apps_shell_repl_create(uint32_t num_schedulers);

/**
 * @brief Allocates the task that runs one command line.
 *
 * Its streams are the slots it inherits from the caller. Its status is the last
 * stage's.
 *
 * @param line           The line. Copied.
 * @param num_schedulers What `ps` and its kin are told.
 * @return The task, or NULL.
 */
VELO_HOST_EXPORT velo_task_header_t *
velo_apps_shell_exec_create(const char *line, uint32_t num_schedulers);

/**
 * @brief Allocates the task that runs a `.velosh` script.
 * @param path           The script. Copied.
 * @param num_schedulers What `ps` and its kin are told.
 * @return The task, or NULL. Its status is the script's.
 */
VELO_HOST_EXPORT velo_task_header_t *
velo_apps_shell_script_create(const char *path, uint32_t num_schedulers);

/** @brief The status of the line that ended last: what `$?` reads. */
VELO_HOST_EXPORT int64_t velo_apps_shell_last_status(void);

/** @brief Records a line's status, for @ref velo_apps_shell_last_status. */
VELO_HOST_EXPORT void velo_apps_shell_note_status(int64_t status);

/** @brief True once a status was recorded: a line that faulted records none. */
bool velo_apps_shell_status_noted(void);

/**
 * @brief True once after a status was recorded: the REPL reads it at a line's
 *        end, since a line that faulted records none.
 */
VELO_HOST_EXPORT bool velo_apps_shell_take_line_noted(void);

/* The `@extern` surface. Each is a thin step of a loop vsh.velo owns. */

/** @brief True when a line is ready, after at most a short wait. */
VELO_HOST_EXPORT int64_t velo_apps_shell_input_ready(void);
/**
 * @brief Reads a line of stdin for @ref velo_apps_shell_line.
 *
 * A line of more than @ref VELO_APPS_SHELL_LINE_MAX - 1 bytes is refused on
 * stdout and drained, never cut, so no part of it runs.
 *
 * @return 0 a line, 1 at EOF, 2 refused.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_read_line(void);
/**
 * @brief True when the running task's stdin is this process's and a Windows
 *        console, which no task can park on: `read` then takes its lines from
 *        @ref velo_apps_shell_input_ready and @ref velo_apps_shell_read_line,
 *        whose read runs on a thread of its own. Always false on POSIX.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_stdin_console(void);
/**
 * @brief Gives the running task a stdin of its own when its stdin is this
 *        process's terminal: a second open of it, so that a read, which makes
 *        its open file non-blocking, leaves the terminal the process shares
 *        with stdout and with its parent as it was. POSIX; nothing on Windows,
 *        or when the slot is already set or no second open can be had.
 */
VELO_HOST_EXPORT void velo_apps_shell_private_terminal(void);
/** @brief The line @ref velo_apps_shell_read_line left. */
VELO_HOST_EXPORT const char *velo_apps_shell_line(void);
/**
 * @brief Hands the next @ref velo_apps_shell_read_line its answer: @p state
 *        (0 a line, 1 EOF, 2 refused: a Ctrl-C dropped it) and, for a line,
 *        @p text, which the line editor read. A text over the line limit is
 *        refused as a typed one is.
 */
VELO_HOST_EXPORT void velo_apps_shell_give_line(const char *text,
                                                int64_t state);
/**
 * @brief True when no read of the console is pending (Windows: one a
 *        cancelled `read` left), so the line editor may read the terminal.
 *        Always true on POSIX.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_reader_idle(void);
/** @brief Marks the session as a REPL at a terminal, whose prompt and error
 *         lines may be coloured. On Windows it also clears an inherited
 *         ignore of Ctrl-C, so the session and its programs take it. */
VELO_HOST_EXPORT void velo_apps_shell_set_interactive(int64_t on);
/** @brief Marks the session as a REPL for the process's life, which takes a
 *         Ctrl-C as its line's
 *         (@ref velo_apps_shell_take_interrupt); with none set the process is
 *         a script's or `--shell-cmd`'s, and a signal is its stop. */
VELO_HOST_EXPORT void velo_apps_shell_set_repl(int64_t on);
/** @brief True after @ref velo_apps_shell_set_repl marked it so. */
VELO_HOST_EXPORT int64_t velo_apps_shell_repl(void);
/** @brief True after @ref velo_apps_shell_set_interactive marked it so. */
VELO_HOST_EXPORT int64_t velo_apps_shell_interactive(void);

/** The most lines the history keeps (shell_history.c). */
#define VELO_APPS_SHELL_HISTORY_MAX 1000
/**
 * @brief Opens the history: names its file (VELO_HISTFILE, else under
 *        $XDG_STATE_HOME or ~/.local/state, %LOCALAPPDATA% on Windows),
 *        making its directory, and reads its last lines back. Once.
 * @return The lines it holds.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_history_open(void);
/**
 * @brief Keeps @p line, appending it to the file: not an empty one, one that
 *        starts with a blank, or the same as the last.
 * @return 1 when it was kept.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_history_add(const char *line);
/** @brief The lines the history holds. */
VELO_HOST_EXPORT int64_t velo_apps_shell_history_count(void);
/** @brief Line @p i, oldest first; "" outside the history. */
VELO_HOST_EXPORT const char *velo_apps_shell_history_get(int64_t i);
/** @brief Requests the engine's shutdown: the REPL's session is over. */
VELO_HOST_EXPORT void velo_apps_shell_finish(void);
/** @brief Flushes the process's stdout, where the C commands' text waits. */
VELO_HOST_EXPORT void velo_apps_shell_flush(void);
/**
 * @brief Makes SIGINT this process's foreground line's, not a stop of it.
 *
 * Installs a @ref velo_stop_signal_set_taker that takes SIGINT and leaves the
 * other signals their stop. A task reads what it took with
 * @ref velo_apps_shell_take_interrupt.
 */
VELO_HOST_EXPORT void velo_apps_shell_catch_interrupts(void);
/** @brief True once for the SIGINTs taken since the last call. */
VELO_HOST_EXPORT bool velo_apps_shell_take_interrupt(void);
/**
 * @brief Vouches for one Ctrl-C that has not reached this process yet.
 *
 * A terminal's SIGINT goes to a program and to this process alike, and the
 * program's death can be seen before this process's copy has been taken. A line
 * a program's SIGINT ended calls this, unless @ref
 * velo_apps_shell_take_interrupt already returned the copy: it clears a copy
 * not yet read, or else the next copy taken is dropped (one per call, up to 7)
 * instead of becoming the next line's. The vouchers lapse @p ms after the last
 * call, so a SIGINT that was sent to the program alone costs a Ctrl-C at most
 * that long.
 */
VELO_HOST_EXPORT void velo_apps_shell_owe_interrupt(int64_t ms);
/**
 * @brief Whether a script that saw a program end 130 should wait for the
 *        stop a terminal's Ctrl-C brings: true once per program started since
 *        the count @p started, so that the lines that pass the status up do
 *        not wait again.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_claim_wait(int64_t started);
/** @brief How many foreground programs this process has started, for telling
 *  whether a line ran one. */
VELO_HOST_EXPORT int64_t velo_apps_shell_programs_started(void);
/** @brief @ref velo_apps_stage_cancel_foreground: the foreground line's
 *  stages, never a job's; true while one is still up. */
VELO_HOST_EXPORT bool velo_apps_shell_cancel_stages(void);
/** @brief Asks the stages job @p job started to end, as
 *  @ref velo_apps_shell_cancel_stages does for the foreground's; true while
 *  one is up. */
VELO_HOST_EXPORT bool velo_apps_shell_cancel_job_stages(int64_t job);
/**
 * @brief Sends signal @p sig to process @p pid (`kill pid`); 0 is the existence
 *        probe. Returns 0, or the errno-like code: 1 not permitted, 3 no such
 *        process, 22 a signal this platform cannot send.
 *
 * POSIX: `kill(2)`. Windows has no signals to one process: 9 and 15 end it with
 * `TerminateProcess` (exit code 128 + @p sig), 0 only probes, and the rest
 * (INT included: a console event reaches every process on the console) are 22.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_kill_pid(int64_t pid, int64_t sig);

/**
 * @brief The shell's number for host signal @p sig: the shell numbers signals
 *        as Linux does on every platform (`kill -s`, `128 + n`), so a status
 *        reads the same everywhere. The identity on Linux; @p sig itself for
 *        a signal with no Linux number.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_signal_of_host(int64_t sig);

/** @brief Winds down what `exit` winds down, and records that a line ran it. */
VELO_HOST_EXPORT void velo_apps_shell_note_exit(void);
/** @brief True once after @ref velo_apps_shell_note_exit. */
VELO_HOST_EXPORT bool velo_apps_shell_take_exit(void);
/** @brief The schedulers the session was given: what `top` asks. */
VELO_HOST_EXPORT int64_t velo_apps_shell_num_schedulers(void);
/** @brief @ref VELO_APPS_SHELL_LINE_MAX, for a script's reader. */
VELO_HOST_EXPORT int64_t velo_apps_shell_line_max(void);
/**
 * @brief The long help of the C command @p name, from its task's
 *        @ref velo_task_info_t; empty when it has none.
 */
VELO_HOST_EXPORT const char *velo_apps_shell_command_help(const char *name);
/* Scopes, walks and jobs (shell_scope.c). A scope is what a subshell copies;
 * scope 0 is the process's, made from the environment at its first use, every
 * name of which it exports. One task at a time runs in a scope, so a string one
 * returns stays valid until that task changes the scope. */

/** Calls and subshells deeper than this are refused: a recursion must end. */
#define VELO_APPS_SHELL_DEPTH_MAX 200u
/** @ref velo_apps_shell_var_set: no memory, or a value over the bound. */
#define VELO_APPS_SHELL_VAR_TOO_LONG (-1)
/** @ref velo_apps_shell_var_set and _unset: the name is readonly. */
#define VELO_APPS_SHELL_VAR_READONLY (-2)
/** The flags of @ref velo_apps_shell_var_mark. */
#define VELO_APPS_SHELL_MARK_EXPORT 1
#define VELO_APPS_SHELL_MARK_READONLY 2
/** @ref velo_apps_shell_job_status of a job still running, and of none. */
#define VELO_APPS_SHELL_JOB_RUNNING (-1)
#define VELO_APPS_SHELL_JOB_UNKNOWN (-2)
/** The status of a job its run's end stopped: 128 + SIGTERM. */
#define VELO_APPS_SHELL_JOB_STOPPED 143
/** @ref velo_apps_shell_job_state: no such job, running, stopped (Ctrl-Z),
 *  ended. */
#define VELO_APPS_SHELL_JOB_NONE 0
#define VELO_APPS_SHELL_JOB_ACTIVE 1
#define VELO_APPS_SHELL_JOB_HALTED 2
#define VELO_APPS_SHELL_JOB_ENDED 3

/**
 * @brief A copy of @p scope, for a subshell or a job; -1 out of memory or
 *        too deep.
 * @param own_session Nonzero for a session of its own, copied from the
 *        current one (velo/session.h), so its `cd` ends with it (a subshell);
 *        zero to share the current session (a job, whose `cd` stays).
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_scope_fork(int64_t scope,
                                                    int64_t own_session);
/** @brief Frees a scope @ref velo_apps_shell_scope_fork made. */
VELO_HOST_EXPORT void velo_apps_shell_scope_free(int64_t scope);
/** @brief Binds @p scope's session to the running task, and so to every
 *  task it spawns, until @ref velo_apps_shell_scope_leave: 0, or -1 out of
 *  memory or already entered. Once per scope at a time; a scope with no
 *  session is a no-op. */
VELO_HOST_EXPORT int64_t velo_apps_shell_scope_enter(int64_t scope);
/** @brief Puts back the binding @ref velo_apps_shell_scope_enter replaced,
 *  on the task it bound. */
VELO_HOST_EXPORT void velo_apps_shell_scope_leave(int64_t scope);
/** @brief What `$0` reads. Copied. */
VELO_HOST_EXPORT void velo_apps_shell_scope_name(const char *name);
/** @brief A variable's value, empty when unset. */
VELO_HOST_EXPORT const char *velo_apps_shell_var_get(int64_t scope,
                                                     const char *name);
/** @brief True when @p name holds a value, an empty one included. */
VELO_HOST_EXPORT int64_t velo_apps_shell_var_isset(int64_t scope,
                                                   const char *name);
/**
 * @brief Assigns a variable.
 * @return 0, @ref VELO_APPS_SHELL_VAR_TOO_LONG or
 *         @ref VELO_APPS_SHELL_VAR_READONLY.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_var_set(int64_t scope,
                                                 const char *name,
                                                 const char *value);
/**
 * @brief `name=value cmd`: assigns and exports @p name for the command's run,
 *        keeping what it was for @ref velo_apps_shell_var_pop. A record is
 *        kept whatever the result, so a pop per push always matches.
 * @return As @ref velo_apps_shell_var_set.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_var_push(int64_t scope,
                                                  const char *name,
                                                  const char *value);
/** @brief Puts back the last @p count variables pushed. */
VELO_HOST_EXPORT void velo_apps_shell_var_pop(int64_t scope, int64_t count);
/** @brief Unsets a variable, which also ends its export; 0 or
 *  @ref VELO_APPS_SHELL_VAR_READONLY. */
VELO_HOST_EXPORT int64_t velo_apps_shell_var_unset(int64_t scope,
                                                   const char *name);
/** @brief Sets a VELO_APPS_SHELL_MARK_ flag on @p name, unset or not; 0 or
 *  @ref VELO_APPS_SHELL_VAR_TOO_LONG out of memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_var_mark(int64_t scope,
                                                  const char *name,
                                                  int64_t flag);
/** @brief `export -p` or `readonly -p`: one line per marked name, sorted. */
VELO_HOST_EXPORT const char *velo_apps_shell_var_list(int64_t scope,
                                                      int64_t flag);
/** @brief Gives spawn @p id the scope's exported variables as its whole
 *  environment (velo_subprocess_env); 0 or nonzero. */
VELO_HOST_EXPORT int64_t velo_apps_shell_spawn_env(int64_t scope, int64_t id);
/** @brief `$#`. */
VELO_HOST_EXPORT int64_t velo_apps_shell_arg_count(int64_t scope);
/** @brief `$i`, `$0` included; empty past the last. */
VELO_HOST_EXPORT const char *velo_apps_shell_arg(int64_t scope, int64_t i);
/** @brief Adds a word to the parameters the next enter or replace installs;
 *  0, or -1 out of memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_args_push(int64_t scope,
                                                   const char *word);
/** @brief A function call: the pushed words become the parameters until the
 *  matching leave. 0, or -1 too deep or out of memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_args_enter(int64_t scope);
/** @brief Puts back the parameters the matching enter replaced. */
VELO_HOST_EXPORT void velo_apps_shell_args_leave(int64_t scope);
/** @brief `set -- word...`: the pushed words replace the parameters. */
VELO_HOST_EXPORT int64_t velo_apps_shell_args_replace(int64_t scope);
/** @brief `shift n`; 0, or 1 when there are fewer than @p n. */
VELO_HOST_EXPORT int64_t velo_apps_shell_args_shift(int64_t scope, int64_t n);
/** @brief Defines a function, whose body is its source text; 0 or -1. */
VELO_HOST_EXPORT int64_t velo_apps_shell_func_set(int64_t scope,
                                                  const char *name,
                                                  const char *body);
/** @brief True when @p name is a function. */
VELO_HOST_EXPORT int64_t velo_apps_shell_func_has(int64_t scope,
                                                  const char *name);
/** @brief A function's body, empty for none. */
VELO_HOST_EXPORT const char *velo_apps_shell_func_body(int64_t scope,
                                                       const char *name);
/** @brief `unset -f`; 0. */
VELO_HOST_EXPORT int64_t velo_apps_shell_func_unset(int64_t scope,
                                                    const char *name);
/** @brief True while `set -o pipefail` holds in @p scope. */
VELO_HOST_EXPORT int64_t velo_apps_shell_pipefail(int64_t scope);
/** @brief Sets what @ref velo_apps_shell_pipefail says. */
VELO_HOST_EXPORT void velo_apps_shell_set_pipefail(int64_t scope, int64_t on);
/** @brief `$!`: the last job started, -1 for none. */
VELO_HOST_EXPORT int64_t velo_apps_shell_last_job(int64_t scope);
/** @brief Sets what @ref velo_apps_shell_last_job says. */
VELO_HOST_EXPORT void velo_apps_shell_set_last_job(int64_t scope, int64_t job);
/** @brief The status of the scope's last `$(...)`, an assignment's status. */
VELO_HOST_EXPORT int64_t velo_apps_shell_subst_status(int64_t scope);
/** @brief Sets what @ref velo_apps_shell_subst_status says. */
VELO_HOST_EXPORT void velo_apps_shell_set_subst_status(int64_t scope,
                                                       int64_t status);
/** @brief A walk, for the `for` and `case` words of one run; -1 out of
 *  memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_walk_new(void);
/** @brief Frees a walk and its words. */
VELO_HOST_EXPORT void velo_apps_shell_walk_free(int64_t walk);
/** @brief Empties the word list of the `for` at loop @p depth; 0, or -1 out of
 *  memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_for_begin(int64_t walk, int64_t depth);
/** @brief Adds a word to that list; 0, or -1 out of memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_for_push(int64_t walk, int64_t depth,
                                                  const char *word);
/**
 * @brief Assigns @p name the list's next word.
 * @return 1, 0 at the list's end, or what @ref velo_apps_shell_var_set refused
 *         it with.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_for_next(int64_t walk, int64_t depth,
                                                  int64_t scope,
                                                  const char *name);
/** @brief Keeps the word of the `case` at @p depth; 0, or -1 out of memory. */
VELO_HOST_EXPORT int64_t velo_apps_shell_case_set(int64_t walk, int64_t depth,
                                                  const char *word);
/** @brief The word @ref velo_apps_shell_case_set kept. */
VELO_HOST_EXPORT const char *velo_apps_shell_case_word(int64_t walk,
                                                       int64_t depth);
/** @brief Opens the job queue for a run: a subprocess id whose reply slot is
 *  the doorbell, a byte per job; -1 when it cannot be made. */
VELO_HOST_EXPORT int64_t velo_apps_shell_jobs_open(void);
/** @brief Closes the doorbell, which its reader takes as EOF. */
VELO_HOST_EXPORT void velo_apps_shell_jobs_close(void);
/** @brief After the holder's jobs have ended: a job they stopped running is
 *  done, with @ref VELO_APPS_SHELL_JOB_STOPPED, so a later `wait` returns. */
VELO_HOST_EXPORT void velo_apps_shell_jobs_end(void);
/** @brief The highest job id issued so far; a bare number at or below it is
 *  never a pid for `kill`, even once its job is forgotten. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_high_water(void);
/** @brief Queues a job: @p text runs in @p scope, which the job then owns, with
 *  @p prior as `$?`. Its id, from 1; -1 when no run takes jobs. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_submit(const char *text,
                                                    int64_t scope,
                                                    int64_t prior);
/** @brief The next job not yet started, marked started; 0 for none. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_take(void);
/** @brief A job's text. */
VELO_HOST_EXPORT const char *velo_apps_shell_job_text(int64_t id);
/** @brief A job's scope. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_scope(int64_t id);
/** @brief A job's `$?`. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_prior(int64_t id);
/** @brief Records how a job ended. */
VELO_HOST_EXPORT void velo_apps_shell_job_done(int64_t id, int64_t status);
/** @brief A job's status, @ref VELO_APPS_SHELL_JOB_RUNNING or
 *  @ref VELO_APPS_SHELL_JOB_UNKNOWN. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_status(int64_t id);
/** @brief Forgets a job: `wait` took its status. */
VELO_HOST_EXPORT void velo_apps_shell_job_forget(int64_t id);
/**
 * @brief `kill`: asks job @p id to stop with @p sig (a positive number).
 *
 * The job's own task reads it with @ref velo_apps_shell_job_signal and stops
 * the job. A job that has ended is left as it is, as a process that has ended
 * and is not yet waited for is.
 * @return 1 when there is such a job, 0 when there is none (forgotten or
 *         never started); @p sig 0 only asks.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_kill(int64_t id, int64_t sig);
/** @brief The signal @ref velo_apps_shell_job_kill left for a job that has
 *  not ended, 0 for none. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_signal(int64_t id);
/** @brief The job the scope runs in (a copy of it inherits), 0 for none. */
int64_t velo_apps_shell_scope_job(int64_t scope);
/** @brief The first job after @p after that is not forgotten, 0 for none. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_next(int64_t after);

/* Job control (docs/shell.md, *Job control*). A REPL line Ctrl-Z stopped is a
 * job too, held by the REPL's frame at @p depth, the prompt it ran at. */

/** @brief A job for the line at REPL depth @p depth, which Ctrl-Z stopped;
 *  -1 when none can be made. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_adopt(const char *text,
                                                   int64_t depth);
/** @brief A job's state, a VELO_APPS_SHELL_JOB_NONE..ENDED. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_state(int64_t id);
/** @brief Marks a line job stopped, or running again. */
VELO_HOST_EXPORT void velo_apps_shell_job_set_stopped(int64_t id, int64_t on);
/** @brief The REPL depth of a line job; -1 for a job `&` started. */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_depth(int64_t id);
/** @brief True once a job's end was told (or for none). */
VELO_HOST_EXPORT int64_t velo_apps_shell_job_reported(int64_t id);
/** @brief Marks a job's end told: `wait`, `jobs` and the prompt do. */
VELO_HOST_EXPORT void velo_apps_shell_job_set_reported(int64_t id);
/** @brief The innermost line job, the only one `fg` and `bg` can reach; 0. */
VELO_HOST_EXPORT int64_t velo_apps_shell_line_top(void);
/** @brief The job of the line at REPL depth @p depth, 0 while none stopped. */
VELO_HOST_EXPORT int64_t velo_apps_shell_line_job(int64_t depth);
/** @brief Says whether the line at @p depth goes on behind the prompt (`bg`):
 *  its end is then a job's, not the session's. */
VELO_HOST_EXPORT void velo_apps_shell_line_background(int64_t depth,
                                                      int64_t on);
/** @brief A REPL line's end: @p status and an `exit` are the session's, or the
 *  job's for a line `bg` sent on. */
VELO_HOST_EXPORT void velo_apps_shell_line_ended(int64_t depth, int64_t status,
                                                 int64_t exited);
/** The status of a REPL line that faulted: a shell's "cannot execute". */
#define VELO_APPS_SHELL_LINE_FAULTED 126
/** @brief The line at @p depth has ended: when `bg` sent it on and it did not
 *  record its end, it faulted, and its job ends with
 *  @ref VELO_APPS_SHELL_LINE_FAULTED. */
VELO_HOST_EXPORT void velo_apps_shell_line_faulted(int64_t depth);
/** @brief The line at @p depth is over: its job is forgotten, unless it is an
 *  end still to be told. */
VELO_HOST_EXPORT void velo_apps_shell_line_release(int64_t depth);
/** @brief `fg` asks the REPL frame holding line job @p id to take it back. */
VELO_HOST_EXPORT void velo_apps_shell_fg_request(int64_t id);
/** @brief True once when `fg` asked for line job @p id. */
VELO_HOST_EXPORT int64_t velo_apps_shell_take_fg(int64_t id);
/**
 * @brief Takes the terminal's Ctrl-Z for the REPL (POSIX): SIGTSTP leaves a
 *        flag rather than stopping this process, while the programs a line
 *        runs, in this process group, stop. Nothing on Windows.
 */
VELO_HOST_EXPORT void velo_apps_shell_catch_suspend(void);
/** @brief True once for the Ctrl-Z taken since the last call. */
VELO_HOST_EXPORT bool velo_apps_shell_take_suspend(void);
/** @brief Continues every stopped process in this process group: a stopped
 *  line's programs (POSIX; nothing on Windows). */
VELO_HOST_EXPORT void velo_apps_shell_continue_stopped(void);
/** @brief Counts a program a foreground line (job 0) of @p scope runs, by
 *  @p delta: +1 as it starts, -1 as it ends. */
VELO_HOST_EXPORT void velo_apps_shell_count_program(int64_t scope,
                                                    int64_t delta);
/** @brief The programs foreground lines are running, stopped ones included. */
VELO_HOST_EXPORT int64_t velo_apps_shell_fg_programs(void);
/** @brief The launcher capture bits a program of @p scope starts with (POSIX):
 *  for a job's program, its own process group at a terminal and SIGINT and
 *  SIGQUIT ignored otherwise, as sh starts an asynchronous list; 0 for a
 *  foreground line's. */
VELO_HOST_EXPORT int64_t velo_apps_shell_spawn_flags(int64_t scope);
/**
 * @brief `test`'s file operator @p op (its letter) on @p path, which a file
 *        root fences as it fences `open`: true or false.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_file_test(const char *op,
                                                   const char *path);

/**
 * @brief Starts the command @p name, a stage module's or a C row's (its
 *        primary name: `vsh.velo` resolves an alias), on the running task's
 *        slots. A C row runs here, before this returns. The stage belongs to
 *        the job @p scope runs in (see @ref velo_apps_shell_cancel_job_stages).
 * @return A subprocess id holding the reply socket, for `subprocess_socket`;
 *         -1 when it could not start; @ref VELO_APPS_SHELL_STAGE_BUSY to try
 *         again after a park.
 */
VELO_HOST_EXPORT int64_t velo_apps_shell_stage_start(const char *name,
                                                     const char *args,
                                                     int64_t scope);

#endif /* VELO_APPS_SHELL_HOST_H */
