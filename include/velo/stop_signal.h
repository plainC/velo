/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file stop_signal.h
 * @brief Turns a terminating signal into a graceful stop of a program.
 *
 * A program's entry (the `velo` driver, the native main) installs this around
 * its run. A library, an embedder and an --emit-lib host do not: the host owns
 * its signals. On POSIX it takes SIGINT, SIGTERM and SIGHUP; on Windows a
 * console control handler takes Ctrl-C, Ctrl-Break and the console's close,
 * which count as the same three signals in that order. A signal this process
 * inherited as ignored stays ignored (`nohup`), and a handler a host set stays.
 *
 * THE FIRST SIGNAL requests the global engine stop: every task gets TERMINATE,
 * so a parked task's defers run, and the run returns. @ref
 * velo_stop_signal_finish then gives the program's exit status, 128 plus the
 * signal. A SECOND signal ends the process at once with that same status, and
 * prints nothing.
 *
 * THE DEADLINE. A stop with no `--shutdown-deadline-ms` budget takes a total
 * drain of @ref VELO_CONFIG_STOP_SIGNAL_DRAIN_MS. @ref
 * VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS after the drain's bound the process
 * exits whatever it is doing, with the same status. That is the only end for
 * what a TERMINATE cannot reach, since it arrives at a task's next park: a
 * thread inside a blocking @extern, a `print` waiting in place on a full pipe,
 * a loop that never parks. Unfinished cleanups are abandoned.
 *
 * THE MECHANISM. The handler only reads an atomic and writes a byte to a pipe,
 * or calls _exit on a second signal. A dedicated thread does the stop and holds
 * the deadline, since every scheduler may be the thread that is stuck. Windows
 * runs its handler on a thread of its own and posts to the same watcher.
 *
 * NO ENGINE. The handlers go in once the boot has built what a stop's wake
 * walks, so a signal during the front end or the early boot takes the default
 * action: no cleanup is owed there. A signal after the cluster's teardown began
 * stops nothing and still sets the status.
 *
 * A HOST THAT TAKES THE SIGNAL. @ref velo_stop_signal_set_taker is the seam for
 * a shell, whose Ctrl-C ends the foreground job and not the shell: a taken
 * signal starts no stop and is not a first signal.
 *
 * A PROGRAM THAT TAKES A SIGNAL. @ref velo_stop_signal_listen registers a
 * channel for SIGINT or SIGTERM (the `signals` module's `catch`): the signal,
 * or its Windows console event, is then sent to it as its number instead of
 * stopping the program. The listeners are asked before the taker. A signal
 * that finds every channel taking it still holding the previous one is a
 * program that is not listening: a Ctrl-C then ends the process at once, 130;
 * a SIGTERM is the default stop above, defers run, 143. SIGHUP and the
 * console's close always stop. A channel stops listening when it is freed (its
 * minting task ended) or by @ref velo_stop_signal_unlisten.
 * docs/async-terminate.md section 11.
 *
 * SIGUSR1 (POSIX) is never a stop. Its handler goes in while a channel takes
 * it and the previous action comes back when the last one goes (after a stop
 * began, at the end of the run), so a program that takes none keeps the
 * default action (the process ends). A SIGUSR1 no
 * channel hears is dropped, and so is one during a stop.
 */

#ifndef VELO_STOP_SIGNAL_H
#define VELO_STOP_SIGNAL_H

#include <stdbool.h>
#include <stdint.h>

struct velo_chan;

/** @brief The numbers a stop is counted in, on every platform. */
enum {
    VELO_STOP_SIGNAL_HUP = 1,   /**< SIGHUP; the console's close on Windows. */
    VELO_STOP_SIGNAL_INT = 2,   /**< SIGINT; Ctrl-C on Windows. */
    VELO_STOP_SIGNAL_USR1 = 10, /**< SIGUSR1, POSIX only; never a stop. */
    VELO_STOP_SIGNAL_TERM = 15  /**< SIGTERM; Ctrl-Break on Windows. */
};

/**
 * @brief What a host does with a signal instead of a stop.
 *
 * Called on the watcher thread, never in a signal handler, so it may lock and
 * allocate; it must not block, since the next signal waits for it. It must not
 * touch a task: a scheduler thread owns those. Post to one instead (a channel
 * send through a thread-safe path, a flag a task reads).
 *
 * @param signo A VELO_STOP_SIGNAL_* number.
 * @param ctx   As given to @ref velo_stop_signal_set_taker.
 * @return true when the host took the signal; false to stop the program.
 */
typedef bool (*velo_stop_signal_taker_fn)(int signo, void *ctx);

/**
 * @brief Prepares the arrangement for this run. Changes no signal yet.
 *
 * Call before the run, after velo_init (which clears a stop request). Starts no
 * thread: the launcher forks later, and the language boot grows the descriptor
 * table, and both want this process single-threaded.
 *
 * @return false when it could not: the signals keep their default action.
 */
bool velo_stop_signal_install(void);

/**
 * @brief Starts the watcher thread and sets the handlers, if installed and not
 *        yet watching.
 *
 * The language cluster's boot calls it once all a stop's wake walks exists and
 * before any core runs. A host with no such boot calls it itself, at the same
 * point, and calls @ref velo_stop_signal_engines_gone before its schedulers
 * die. If the thread cannot start the signals keep their default action.
 */
void velo_stop_signal_watch(void);

/**
 * @brief Ends the arrangement at the end of a run; reports a stop.
 *
 * With no stop it restores the handlers and joins the watcher. After a stop
 * both stay (unless the stop raced this call, when only the launcher's own
 * grace bounds the wait below), so a second signal and the deadline still hold
 * through what the process does next, and it waits for the launcher's children
 * to end (up to
 * @ref VELO_LAUNCHER_GRACE_MS, which moves the deadline out by as much): a
 * subprocess does not outlive the stop.
 *
 * @return The exit status the program must end with (128 + signal), or 0 when
 *         nothing stopped it. 0 when never installed.
 */
int velo_stop_signal_finish(void);

/**
 * @brief The language's `exit(code)`: end the whole process after cleanup.
 *
 * Records @p code (masked to 0..255; the first call wins) and requests the
 * global engine stop, so every task gets TERMINATE and runs its cleanup within
 * the shutdown budget (the signal path's, when none is set). Works without
 * @ref velo_stop_signal_install: no watcher thread is involved. The caller
 * unwinds itself (the language faults it with VELO_ERROR_LANG_EXIT); the
 * driver then reads @ref velo_stop_signal_exit_status.
 */
void velo_stop_signal_request_exit(int code);

/** @brief Did @ref velo_stop_signal_request_exit run? Fills @p code if so. */
bool velo_stop_signal_exit_status(int *code);

/**
 * @brief Forget a previous exit request and its stop, for a process that runs
 *        another program after one that called `exit` (a test harness, an
 *        embedder). A run's entry calls it; a no-op when nothing exited. One
 *        program at a time: two concurrent in-process runs would clear each
 *        other's request.
 */
void velo_stop_signal_exit_clear(void);

/**
 * @brief Withdraws everything and forgets a stop, for a test or a host that
 *        goes on after one: the global stop request and a budget the stop set
 *        are taken back, so a later install and run start clean.
 */
void velo_stop_signal_uninstall(void);

/**
 * @brief Sets the host's taker, or NULL for the default stop.
 *
 * Any time, installed or not. @p ctx must outlive the watcher: nothing says
 * when a replaced taker has returned. A taker in place does not protect a stop
 * already under way: the second signal still ends the process. On Windows a
 * taken console close still ends the process, about 5 s later, with no stop:
 * the system's doing.
 */
void velo_stop_signal_set_taker(velo_stop_signal_taker_fn taker, void *ctx);

/**
 * @brief Acts as though @p signo had arrived. Async-signal-safe.
 *
 * What the POSIX handler and the Windows control handler both call. No-op with
 * no watcher.
 *
 * @param signo A VELO_STOP_SIGNAL_* number.
 */
void velo_stop_signal_deliver(int signo);

/**
 * @brief The engines are going away: a later signal must not reach for them.
 *
 * Called by the language cluster's teardown before any scheduler dies, and
 * waits out a stop request in flight. It pairs with @ref
 * velo_stop_signal_watch: a cluster inside another's run, as a shell's `dbg`
 * boots, leaves the outer one stoppable. No-op when not installed.
 */
void velo_stop_signal_engines_gone(void);

/**
 * @brief Sends this process's signal @p signo to @p chan from now on, as the
 *        value @p signo, instead of stopping the program.
 *
 * Any thread; idempotent; one channel may take several signals. @p signo is
 * 64-bit because the language passes its `int` as it is. On the watcher
 * thread a signal goes to every channel taking it that holds no value; when
 * each one still holds one, a Ctrl-C ends the process at once with status 130
 * and a SIGTERM is the default stop. The channel's free withdraws it, as
 * @ref velo_stop_signal_unlisten_all does; a closed channel counts as
 * withdrawn.
 *
 * @return false, registering nothing, for a signal other than
 *         @ref VELO_STOP_SIGNAL_INT, @ref VELO_STOP_SIGNAL_TERM and (POSIX)
 *         @ref VELO_STOP_SIGNAL_USR1, or when no stop-signal arrangement is
 *         installed (a library, an embedder, the debugger): the signal then
 *         means whatever the host says.
 */
bool velo_stop_signal_listen(struct velo_chan *chan, int64_t signo);

/** @brief Withdraws @p chan from the listeners for @p signo; the signal stops
 *         the program again once no channel takes it. Any thread; no-op when
 *         not listening. Waits out a send to it in flight. */
void velo_stop_signal_unlisten(struct velo_chan *chan, int64_t signo);

/** @brief Withdraws @p chan from every signal it takes: a channel's close and
 *         free call it. Any thread; no-op when not listening. Waits out a send
 *         to it in flight. */
void velo_stop_signal_unlisten_all(struct velo_chan *chan);

/**
 * @brief Whether a channel takes a signal while a watcher runs: an idle engine
 *        with a task parked must then wait for the watcher's send instead of
 *        taking its idle exit. False under a stop request.
 *
 * Whatever the parked task waits on: while this holds no run is reported
 * deadlocked and no unreceivable call is failed, since a signal may still
 * come. A program stuck elsewhere waits for a signal.
 */
bool velo_stop_signal_listening(void);

#endif /* VELO_STOP_SIGNAL_H */
