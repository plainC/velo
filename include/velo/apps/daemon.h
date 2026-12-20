/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon.h
 * @brief The velo daemon (`--serve`) and its client (`--attach`), phase 1:
 *        one user, one machine, an AF_UNIX socket (docs/daemon-design.md).
 *
 * The daemon is single-threaded and runs no user code. Each request forks a
 * child that takes the client's stdio, cwd, environment and umask, leads a
 * session of its own and runs the ordinary velo main path on the request's
 * argv; the client exits with the child's status. No byte of output passes
 * through the daemon.
 *
 * Both halves are POSIX only. On Windows @ref velo_apps_daemon_serve refuses
 * and the driver runs an `--attach` request in its own process.
 */
#ifndef VELO_APPS_DAEMON_H
#define VELO_APPS_DAEMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief The client's status when it cannot reach a daemon, or loses it. */
#define VELO_DAEMON_EXIT_UNREACHABLE 125

/** @brief The velo main path a request's child runs; returns its status. */
typedef int (*velo_daemon_main_fn)(int argc, char **argv);

/**
 * @brief Runs the daemon in the foreground until SIGTERM, SIGINT or SIGHUP.
 *
 * Takes this user's socket directory (created 0700 when absent, refused when
 * it is not this user's alone), its lock, and the socket (0600). Each child
 * calls @p child_main on the request's argv and exits with its result.
 *
 * Each run is held to @p memory_mb MiB: a cgroup v2 leaf on Linux, when the
 * daemon has a cgroup of its own to build in (else every run is uncaged, and
 * the start line says so); on macOS the footprint of its process group and
 * its descendants. A run
 * the cage killed ends its client with status 137 and a line saying so.
 *
 * A program process (the cache) still front-ending after @p
 * front_end_deadline_ms is killed; the requests it held run uncached.
 *
 * @return The process exit status: 0 after a stop, 1 when it could not start.
 */
int velo_apps_daemon_serve(velo_daemon_main_fn child_main, uint32_t memory_mb,
                           uint32_t front_end_deadline_ms);

/**
 * @brief Runs one request in this user's daemon and waits for it.
 *
 * Sends @p argv (the client's own, `--attach` already removed), the
 * environment, the umask, stdin, stdout, stderr and the cwd; forwards
 * SIGINT, SIGTERM, SIGHUP and SIGQUIT to the run. With @p require_cage a
 * daemon whose runs have no memory cage is refused before anything is sent
 * but the HELLO.
 *
 * @return The run's exit status. A run a signal killed makes this process
 *         die of the same signal (a caller that must outlive it does not
 *         attach in its own process). @ref VELO_DAEMON_EXIT_UNREACHABLE, with a
 *         line on stderr, when no daemon answers, the socket's directory or
 *         peer is not this user's, the daemon is another build, or it is lost.
 */
int velo_apps_daemon_attach(int argc, char **argv, bool require_cage);

/**
 * @brief Makes this process's HELLO name the build of the velo binary
 *        @p velo_exe instead of its own: a client that is not velo (the
 *        bench harness) attaches as that binary's own `--attach` would.
 *        Before the first attach. False when @p velo_exe is no regular file,
 *        and on Windows. The identity is this process's version with that
 *        file's: the caller vouches that its own client code is that
 *        build's protocol.
 */
bool velo_apps_daemon_client_identity(const char *velo_exe);

/**
 * @brief Whether this process is one of the daemon's program processes: it
 *        front-ends one program for the cache (docs/daemon-design.md, "The
 *        program cache"). False on Windows.
 */
bool velo_apps_daemon_program_active(void);

/**
 * @brief In a program process: this request is not cached. Exits; the daemon
 *        runs it the uncached way. A no-op where there is no daemon.
 */
#if defined(_MSC_VER)
__declspec(noreturn)
#else
_Noreturn
#endif
void velo_apps_daemon_program_decline(void);

/**
 * @brief In a program process, after the front end and the compile: hands
 *        the program to the daemon and serves its runs. Returns only in a
 *        run's child, with that run's own program arguments (after the
 *        program's path) in @p run_prog_argc / @p run_prog_argv and the front
 *        end's stderr already replayed; the program process itself never
 *        returns (it declines when the program cannot be cached).
 *
 * @param prog_argc How many argv strings belong to the program (after its
 *        path): the rest decided the front end and must match for a run to
 *        reuse it.
 * @param paths Each file of the module graph, as the front end opened it
 *        (embedded modules left out), with @p sources / @p lens the bytes it
 *        read; all borrowed for the process's life.
 * @param nabsent Of the front end's module-search probes that found nothing,
 *        @p absent_paths (borrowed likewise) with @p absent_dirs telling a
 *        probed package directory from a module file: a run is refused as
 *        stale once any of them exists.
 */
void velo_apps_daemon_program_serve(int prog_argc, size_t nfiles,
                                    const char *const *paths,
                                    const char *const *sources,
                                    const size_t *lens, size_t nabsent,
                                    const char *const *absent_paths,
                                    const bool *absent_dirs, int *run_prog_argc,
                                    char ***run_prog_argv);

#endif /* VELO_APPS_DAEMON_H */
