/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file launcher.h
 * @brief Starts child processes without forking the threaded runtime.
 *
 * A large multi-threaded process can neither fork safely nor cheaply, so on
 * POSIX a small launcher process is forked once, before the schedulers start,
 * and spawns on request. It never execs itself and relays no bytes: a request
 * is one atomic SOCK_SEQPACKET message carrying argv, and the descriptors of
 * the child's stdio, its working directory and a per-spawn reply socket travel
 * as SCM_RIGHTS. Any scheduler may send without a lock (macOS, which has no
 * AF_UNIX SOCK_SEQPACKET, frames each request on a stream socket and
 * serialises the senders instead), and the caller parks on
 * its own reply socket through the ordinary IO park, so nothing in the runtime
 * ever calls waitpid.
 *
 * The reply socket carries one ASCII decimal line, then EOF:
 * - `n >= 0`: the child exited with status n;
 * - `n < 0`: a signal -n killed it (POSIX only: a Windows status is the
 *   unsigned exit code, an NTSTATUS after a crash, and is never negative;
 *   STATUS_CONTROL_C_EXIT, a console program ended by Ctrl-C, is 130 as on
 *   POSIX, and no other NTSTATUS is mapped);
 * - @ref VELO_LAUNCHER_REPLY_SPAWN_ERROR + e: it never started, errno e.
 *
 * EOF with no line means the launcher was lost, or could not receive the
 * request: the outcome is unknown, never a success.
 *
 * The reply socket owns the child: closing the caller's end sends SIGTERM,
 * then SIGKILL after @ref VELO_LAUNCHER_GRACE_MS. When the parent dies, however
 * it dies, the command socket reads EOF and the launcher does the same to every
 * live child and exits.
 *
 * A stop reaches what the child started. Children stay in the launcher's
 * process group so that an inheriting child keeps the terminal, which rules out
 * a group kill: the launcher follows parent links through the process table
 * (/proc on Linux, sysctl on macOS; elsewhere only the direct child stops),
 * and on Linux it is a subreaper (on macOS an orphan goes to launchd). It
 * takes the tree the stop finds, so a process that left it first, by a double
 * fork or because its parent exited, is not reached; nor is what a child
 * leaves running when it exits on its own, which outlives the program as it
 * would a shell. On Linux the launcher reaps such a process.
 *
 * The launcher ignores SIGINT, SIGQUIT, SIGTERM and SIGHUP: a stop signal to
 * the program reaches its children by these same two routes, the reply socket
 * closing as the owning task's cleanup runs, and EOF at the program's end. A
 * terminal's signal reaches a child directly as well, since it shares the
 * group.
 *
 * A child's working directory is the running task's session's at the spawn
 * (velo/session.h), or the one a @ref velo_launcher_dir_t names; its umask and
 * resource limits, and its environment unless the caller gives one, are the
 * launcher's, fixed at the fork. A session under a file root has no usable
 * descriptor here: velo/subprocess.h refuses such a spawn first.
 *
 * Windows has no fork problem and its IO park takes sockets only, so no process
 * sits between: @ref velo_launcher_spawn_stdio calls CreateProcess itself. Each
 * captured stream's caller end is then a socket, pumped from the child's pipe
 * by a small thread, and another thread waits for the exit. The contract above
 * holds with these differences: closing the reply socket ends the child's job,
 * with no grace, so a Process stops with status 1; the environment is the
 * caller's at the spawn; a status is never negative; the live-child and
 * argument-count limits do not apply here (subprocess.c still enforces the
 * latter); a .bat or .cmd is refused (EINVAL), since cmd.exe re-parses its
 * line. Each child has a job object, so a stop or this process's death ends the
 * child and what it started, double forks included, and a child that exits on
 * its own releases what it left. A child that cannot be put in a job, or whose
 * reply socket cannot be watched, is not started (EINVAL on the reply socket),
 * since nothing could keep the stop guarantee.
 */

#ifndef VELO_LAUNCHER_H
#define VELO_LAUNCHER_H

#include <stdbool.h>
#include <stddef.h>

/** @brief Largest argv blob (NUL-terminated strings, concatenated). */
#define VELO_LAUNCHER_MAX_ARGV_BYTES 65000u
/** @brief Largest environment blob a spawn may give, beside the argv blob
 *  (`NAME=value` strings, concatenated). */
#define VELO_LAUNCHER_MAX_ENV_BYTES 131072u
/** @brief Largest argument count, the program's name included; also the
 *  largest count of environment entries. */
#define VELO_LAUNCHER_MAX_ARGS 4096u
/** @brief Most live children, lower under a small RLIMIT_NOFILE; a further
 *  spawn reports EAGAIN on its reply. */
#define VELO_LAUNCHER_MAX_CHILDREN 1024u
/** @brief How long SIGTERM has before SIGKILL. */
#define VELO_LAUNCHER_GRACE_MS 2000u
/** @brief Replies at or above this are a failure to start, plus errno. Above
 *  every 32-bit exit code. */
#define VELO_LAUNCHER_REPLY_SPAWN_ERROR 4294967296LL

/** @brief A @c capture bit: the child leads a process group of its own
 *  (POSIX), so a terminal's Ctrl-C and Ctrl-Z, sent to the terminal's group,
 *  do not reach it. The shell's background jobs ask for it. No effect on
 *  Windows. */
#define VELO_LAUNCHER_OWN_GROUP (1u << 8)

/** @brief A @c capture bit: the child starts with SIGINT and SIGQUIT ignored
 *  (POSIX), as sh starts an asynchronous list when it is not interactive. Its
 *  own program may set them again. The shell's background jobs ask for it in a
 *  script, `--shell-cmd` and `-c`. No effect on Windows. */
#define VELO_LAUNCHER_IGNORE_INT (1u << 9)

/** @brief Slots of @ref velo_launcher_spawn's @c out_fds. */
enum {
    VELO_LAUNCHER_SLOT_STDIN = 0, /**< Write end of the child's stdin. */
    VELO_LAUNCHER_SLOT_STDOUT,    /**< Read end of the child's stdout. */
    VELO_LAUNCHER_SLOT_STDERR,    /**< Read end of the child's stderr. */
    VELO_LAUNCHER_SLOT_REPLY,     /**< The reply socket. */
    VELO_LAUNCHER_SLOTS
};

/**
 * @brief Asks for a launcher at the next @ref velo_launcher_boot.
 *
 * Called before the run by a host whose program reaches `subprocess`. It also
 * installs the hooks through which the language cluster boots a launcher and
 * the stop signal stops it, so a program that never calls it links no
 * launcher and starts no process.
 */
void velo_launcher_request(void);

/**
 * @brief Forks the launcher if one was requested and none runs.
 *
 * Runs at the top of the language cluster boot, before any scheduler thread,
 * through the hook velo_launcher_request installs.
 * Also ignores SIGPIPE in the requesting process: a child that closes its stdin
 * early must surface as a failed write. Idempotent. A host that already has
 * threads may call it too: launcher.c says what its forked side relies on.
 *
 * @return false when a requested launcher could not start. The run goes on and
 *         every spawn reports the failure.
 */
bool velo_launcher_boot(void);

/**
 * @brief Starts a child.
 *
 * The child's stream @c i is a new pipe when bit @c i of @p capture is set, its
 * caller end in @c out_fds[i] (non-blocking, close-on-exec); otherwise the
 * child inherits this process's stream and @c out_fds[i] is -1. Each returned
 * descriptor is the caller's; release with velo_ipc_close. Failure of the
 * program itself to start arrives on the reply socket, not here.
 *
 * A full command queue blocks the send until the launcher drains it. That is
 * the backpressure of a spawn burst, and it is short: the launcher blocks on
 * nothing but posix_spawn.
 *
 * @param argv     The arguments as concatenated NUL-terminated strings. The
 *                 first names the program, searched on PATH.
 * @param argv_len Bytes in @p argv, the last NUL included.
 * @param capture  Bit mask over the VELO_LAUNCHER_SLOT_STD* slots, and
 *                 the VELO_LAUNCHER_OWN_GROUP and VELO_LAUNCHER_IGNORE_INT
 * bits.
 * @param out_fds  Receives @ref VELO_LAUNCHER_SLOTS descriptors on success.
 * @return 0 or a positive errno (ECHILD when no launcher runs, EINVAL for an
 *         empty @p argv, E2BIG over @ref VELO_LAUNCHER_MAX_ARGV_BYTES). An
 *         argument count over @ref VELO_LAUNCHER_MAX_ARGS is reported on the
 *         reply socket.
 */
int velo_launcher_spawn(const char *argv, size_t argv_len, unsigned capture,
                        int out_fds[VELO_LAUNCHER_SLOTS]);

/**
 * @brief @ref velo_launcher_spawn, with a child's streams chosen by the caller.
 *
 * Stream @c i, when not captured, is a dup of @c inherit[i]; -1 there, or a
 * NULL @p inherit, means this process's stream @c i. The descriptors stay the
 * caller's, and a non-blocking pipe reaches the child as @ref
 * velo_ipc_blocking_view leaves it, since no program expects EAGAIN on stdout.
 * Sharing a pipe or a file this way gives the child the caller's backpressure,
 * EOF and file offset: no byte passes through this process. Off Linux there
 * is no second open of a pipe, so an inherited pipe, or this process's own
 * stream once non-blocking, reaches the child's stdout and stderr through a
 * relay instead: a pipe of the child's own, which a thread of this process
 * copies to the end, and the reply line comes once what the child wrote has
 * passed. Its stdin there shares the end, as a relay would read ahead of
 * it: a non-blocking pipe is held blocking until the child has exited, so
 * the child's read of it waits, and is non-blocking again then. This
 * process's own reads of the pipe block meanwhile, a non-blocking bind of it
 * ends the hold early, and a grandchild outliving the child meets EAGAIN.
 *
 * @param inherit Three descriptors, or NULL.
 * @return As @ref velo_launcher_spawn, or the errno of a view that failed.
 */
int velo_launcher_spawn_stdio(const char *argv, size_t argv_len,
                              unsigned capture, const int inherit[3],
                              int out_fds[VELO_LAUNCHER_SLOTS]);

/**
 * @brief @ref velo_launcher_spawn_stdio, with the child's environment given.
 *
 * @p env holds `NAME=value` entries as concatenated NUL-terminated strings, and
 * is then the child's whole environment, an empty one when @p env_len is 0. A
 * NULL @p env is the launcher's own, as for velo_launcher_spawn_stdio. On POSIX
 * a `PATH` among the entries is the one the program is searched on.
 *
 * @return As velo_launcher_spawn_stdio; EINVAL for an entry with no name or no
 *         `=`, and E2BIG when the entries pass @ref VELO_LAUNCHER_MAX_ENV_BYTES
 *         or @ref VELO_LAUNCHER_MAX_ARGS.
 */
int velo_launcher_spawn_env(const char *argv, size_t argv_len, const char *env,
                            size_t env_len, unsigned capture,
                            const int inherit[3],
                            int out_fds[VELO_LAUNCHER_SLOTS]);

/** @brief A child's working directory, opened by the caller before the spawn
 *  (POSIX: a held directory descriptor; Windows: its absolute path). */
typedef struct velo_launcher_dir velo_launcher_dir_t;

/**
 * @brief Opens @p path as a child's working directory, resolved against the
 *        running task's session's cwd (velo/session.h).
 *
 * NULL or "" is the session's cwd itself. Opening it here, not in the
 * launcher, is what makes a missing or non-directory path a failure of the
 * call that names it, not of the child.
 *
 * @param out Receives the directory on success; free it with
 *            @ref velo_launcher_dir_close.
 * @return 0, or an errno: ENOENT, ENOTDIR, EACCES, ENAMETOOLONG and ENOMEM,
 *         or on POSIX whatever else `openat` reports (ELOOP, EMFILE, ...).
 */
int velo_launcher_dir_open(const char *path, velo_launcher_dir_t **out);

/** @brief Frees a directory from @ref velo_launcher_dir_open. NULL-safe. */
void velo_launcher_dir_close(velo_launcher_dir_t *dir);

/**
 * @brief @ref velo_launcher_spawn_env, in the working directory @p dir.
 *
 * A NULL @p dir is the session's cwd at the call. A program name holding a
 * separator resolves against the child's directory on every platform: POSIX
 * changes to it before the search, Windows joins the two (adding `.exe` when
 * the name has no extension), since CreateProcess would resolve it against
 * this process's directory. A bare name is searched on PATH.
 *
 * @return As velo_launcher_spawn_env; E2BIG when the entries pass
 *         @ref VELO_LAUNCHER_MAX_ENV_BYTES; with a NULL @p dir also what
 *         @ref velo_launcher_dir_open reports (a session cwd since removed).
 */
int velo_launcher_spawn_in(const char *argv, size_t argv_len, const char *env,
                           size_t env_len, const velo_launcher_dir_t *dir,
                           unsigned capture, const int inherit[3],
                           int out_fds[VELO_LAUNCHER_SLOTS]);

/**
 * @brief Writes @p arg as the MSVCRT argv rules read it back.
 *
 * Windows has one command-line string, not a vector. Pure, so that every
 * platform pins it.
 *
 * @param out Receives the text, unterminated; room for 2 * strlen(arg) + 3.
 * @param arg The argument.
 * @return The bytes written.
 */
size_t velo_launcher_quote_arg(char *out, const char *arg);

/**
 * @brief Ends the launcher and waits for it, as the parent's death would.
 *
 * Blocks up to the grace period, so it is for teardown and tests, never a
 * scheduler. A later request and boot start a new launcher.
 */
void velo_launcher_stop(void);

#endif /* VELO_LAUNCHER_H */
