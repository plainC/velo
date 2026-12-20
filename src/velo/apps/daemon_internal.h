/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon_internal.h
 * @brief What the daemon and its client share (POSIX only): the socket's
 *        directory and its checks, the build identity, the peer's uid and the
 *        framing (docs/daemon-design.md, "The protocol").
 *
 * A message is a 4-byte little-endian body length, a 1-byte type, the body.
 * The RUN message carries four descriptors as SCM_RIGHTS on its first byte:
 * stdin, stdout, stderr and the cwd.
 */
#ifndef VELO_APPS_DAEMON_INTERNAL_H
#define VELO_APPS_DAEMON_INTERNAL_H

#if !defined(_WIN32)

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/** @brief Bumped on any change to a message's layout. */
#define VELO_DAEMON_PROTOCOL 2u

/** @brief The HELLO body's fixed head, before the identity. */
#define VELO_DAEMON_HELLO_HEAD 12u

/** @brief A HELLO flag of the daemon's: each run is in a memory cage. */
#define VELO_DAEMON_HELLO_CAGED 1u

/** @brief An EXIT flag: the memory cage killed the run. */
#define VELO_DAEMON_EXIT_CAGED 1u

/** @brief The EXIT body's size. */
#define VELO_DAEMON_EXIT_BODY 16u

/** @brief Largest message body: the argv and environment of a RUN. */
#define VELO_DAEMON_MAX_BODY ((size_t)1 << 20)

/** @brief The RUN message's descriptors, in order. */
enum {
    VELO_DAEMON_FD_STDIN = 0,
    VELO_DAEMON_FD_STDOUT,
    VELO_DAEMON_FD_STDERR,
    VELO_DAEMON_FD_CWD,
    VELO_DAEMON_RUN_FDS
};

/** @brief Message types. */
enum {
    VELO_DAEMON_MSG_HELLO = 'H',   /**< u32 protocol, u32 flags (the
                                        daemon's: @ref VELO_DAEMON_HELLO_CAGED),
                                        u32 the cage's limit in MiB, then the
                                        identity. */
    VELO_DAEMON_MSG_RUN = 'R',     /**< u32 argc, u32 envc, u32 umask, the
                                        rlimit table, then the strings, each
                                        NUL-terminated. */
    VELO_DAEMON_MSG_STARTED = 'S', /**< u32 the child's pid. */
    VELO_DAEMON_MSG_EXIT = 'X',    /**< i64 status, the launcher's encoding:
                                        n >= 0 exited n, n < 0 signal -n;
                                        u32 flags (@ref
                                        VELO_DAEMON_EXIT_CAGED); u32 the cage's
                                        limit in MiB. */
    VELO_DAEMON_MSG_SIGNAL = 'G',  /**< u32 a signal to forward. */
    VELO_DAEMON_MSG_ERROR = 'E'    /**< Why a request ends unrun: text. */
};

/** @brief How many resource limits a RUN carries: @ref velo_daemon_rlimits. */
#define VELO_DAEMON_RLIMITS 7

/** @brief A RUN body's fixed head: the three u32 fields, then per limit of
 *         @ref velo_daemon_rlimits a u64 soft and a u64 hard value. */
#define VELO_DAEMON_RUN_FIXED (12 + VELO_DAEMON_RLIMITS * 16)

/** @brief The RLIMIT_* resources a RUN carries, in table order. */
extern const int velo_daemon_rlimits[VELO_DAEMON_RLIMITS];

/** @brief Room for a socket directory or file path. */
#define VELO_DAEMON_PATH_MAX 512

/**
 * @brief Finds this user's daemon directory: `$XDG_RUNTIME_DIR/velo`, else
 *        `$TMPDIR/velo-<uid>`, else `/tmp/velo-<uid>`.
 *
 * With @p create a missing directory is made 0700. Either way it must then
 * pass the ownership check, by lstat: a real directory (no symlink), owned by
 * this uid, with no group or other permission bits. A failure is never
 * repaired.
 *
 * @param err Receives a one-line reason on failure.
 * @return true with the path in @p out.
 */
bool velo_daemon_dir(bool create, char *out, size_t cap, char *err,
                     size_t errcap);

/**
 * @brief `<dir>/<name>`, refused when it would not fit a sockaddr_un.
 */
bool velo_daemon_path(const char *dir, const char *name, char *out, size_t cap,
                      char *err, size_t errcap);

/**
 * @brief This binary's identity: the version and the executable file's
 *        device, inode, size and modification time, so a rebuilt velo never
 *        reaches a daemon of the old build. Read once and cached.
 */
const char *velo_daemon_identity(void);

/**
 * @brief Whether @ref velo_daemon_identity names this executable's file; false
 *        when it could not be read and the identity is the version alone,
 *        which another build of that version would share.
 */
bool velo_daemon_identity_exact(void);

/**
 * @brief Makes this process's identity that of the velo binary @p exe, for a
 *        client that is not that binary itself; false when @p exe is no
 *        regular file.
 */
bool velo_daemon_identity_of(const char *exe);

/**
 * @brief This process's executable as an absolute path with no symlink;
 *        false when it cannot be found or does not fit @p cap.
 */
bool velo_daemon_exe_path(char *out, size_t cap);

/** @brief The uid on the other end of a connected AF_UNIX socket. */
bool velo_daemon_peer_uid(int fd, uid_t *out);

/** @brief Writes one whole message; the descriptors ride its first byte.
 *         false on any failure, EPIPE and a full non-blocking socket included,
 *         after which the connection's framing is unknown: drop it. */
bool velo_daemon_send(int fd, int type, const void *body, size_t len,
                      const int *fds, int nfds);

/** @brief A message being read, possibly across several reads. */
typedef struct velo_daemon_inbox {
    unsigned char *buf;               /**< Header and body; heap. */
    size_t len;                       /**< Bytes held. */
    size_t cap;                       /**< Bytes allocated. */
    int fds[VELO_DAEMON_RUN_FDS + 4]; /**< Descriptors received, in order. */
    int nfds;                         /**< How many. */
    bool overflow; /**< More descriptors came than fit (all closed). */
} velo_daemon_inbox_t;

/** @brief An empty inbox. */
void velo_daemon_inbox_init(velo_daemon_inbox_t *in);

/** @brief Frees the buffer and closes every descriptor still held. */
void velo_daemon_inbox_destroy(velo_daemon_inbox_t *in);

/** @brief What @ref velo_daemon_inbox_read found. */
typedef enum velo_daemon_read {
    VELO_DAEMON_READ_AGAIN, /**< No whole message yet. */
    VELO_DAEMON_READ_READY, /**< A whole message: @ref velo_daemon_inbox_take.
                             */
    VELO_DAEMON_READ_EOF,   /**< The peer closed. */
    VELO_DAEMON_READ_ERROR  /**< A read failed, or the length is over
                                 @ref VELO_DAEMON_MAX_BODY. */
} velo_daemon_read_t;

/**
 * @brief Reads what @p fd has (once when it is non-blocking, until a whole
 *        message otherwise) into @p in, keeping any descriptors that arrive.
 */
velo_daemon_read_t velo_daemon_inbox_read(int fd, velo_daemon_inbox_t *in);

/**
 * @brief The whole message at the front of @p in: its type, body and length.
 *        The body stays valid until @ref velo_daemon_inbox_drop.
 * @return false when no whole message is held.
 */
bool velo_daemon_inbox_take(const velo_daemon_inbox_t *in, int *type,
                            const unsigned char **body, size_t *len);

/** @brief Drops the front message, keeping any bytes after it. */
void velo_daemon_inbox_drop(velo_daemon_inbox_t *in);

/**
 * @brief Sets up the per-request memory cage (daemon_cage.c): on Linux a
 *        cgroup v2 leaf per run under the daemon's own cgroup, which must be
 *        its alone and writable; on macOS a footprint watch of the run's
 *        process group and its descendants.
 * @param why Receives the reason when there is no cage.
 * @return Whether requests run caged.
 */
bool velo_daemon_cage_init(uint32_t limit_mb, char *why, size_t whycap);

/** @brief Whether requests run caged. */
bool velo_daemon_cage_on(void);

/**
 * @brief Makes a run's cgroup leaf (Linux, caged), its path in @p leaf; an
 *        empty @p leaf when there is none to make.
 * @return false when a leaf was needed and could not be made.
 */
bool velo_daemon_cage_prepare(char *leaf, size_t cap);

/** @brief In the child: moves this process into @p leaf (no-op if empty). */
bool velo_daemon_cage_enter(const char *leaf);

/**
 * @brief After the run is reaped: whether its cgroup killed it for memory;
 *        removes the leaf (one still busy is killed and kept for a retry).
 */
bool velo_daemon_cage_finish(const char *leaf);

/** @brief Retries the leaves a finish could not remove. */
void velo_daemon_cage_retry(void);

/** @brief Whether leaves wait for a retry. */
bool velo_daemon_cage_pending(void);

/** @brief macOS: whether run @p run (its process group and every descendant
 *         of it) is over the limit; one that is has each process SIGKILLed. */
bool velo_daemon_cage_over(pid_t run);

/** @brief Messages between the daemon and a program process (the program
 *         cache). */
enum {
    VELO_DAEMON_PMSG_RUN = 'R',     /**< To it: u32 id, the run's cgroup leaf
                                         (NUL-ended), the client's RUN body;
                                         the RUN's four descriptors. */
    VELO_DAEMON_PMSG_DRAIN = 'Q',   /**< To it: take no run; exit after the
                                         last live one. */
    VELO_DAEMON_PMSG_REAP = 'P',    /**< To it: u32 id; the daemon has the
                                         run's EXIT and signals it no more:
                                         reap it. */
    VELO_DAEMON_PMSG_READY = 'Y',   /**< From it: u32 how many leading argv
                                         strings decided its front end. */
    VELO_DAEMON_PMSG_STARTED = 'S', /**< From it: u32 id, u32 the run's pid. */
    VELO_DAEMON_PMSG_EXIT = 'X',    /**< From it: u32 id, i64 the status (the
                                         EXIT message's encoding). The run
                                         stays unreaped, its pid held, until
                                         REAP. */
    VELO_DAEMON_PMSG_STALE = 'T',   /**< From it: u32 id; a file of the module
                                         graph changed, the run did not start
                                         and the process drains. */
    VELO_DAEMON_PMSG_ERROR = 'E'    /**< From it: u32 id, why the run did not
                                         start. */
};

/** @brief How many threads this process has; 1 is the only count a fork may
 *         see. -1 when it cannot tell. */
int velo_daemon_thread_count(void);

/** @brief Signals @p pid's process group, or @p pid alone before it leads
 *         one. */
void velo_daemon_kill_group(pid_t pid, int sig);

/**
 * @brief In a request's child: takes the request (a RUN body and its four
 *        descriptors) as the client's own process would have it. Enters
 *        @p leaf, leads a session, enters the client's directory, makes the
 *        client's stdio 0-2, closes every other descriptor, dies with
 *        @p parent, and takes the umask, the resource limits, the argv and
 *        the environment (less VELO_ATTACH). Exits 125 when it cannot.
 */
void velo_daemon_child_setup(const unsigned char *run, const int *fds,
                             const char *leaf, pid_t parent, int *argc,
                             char ***argv);

/**
 * @brief In a new program process: enters @p leaf, leads a session, enters
 *        the request's directory, keeps @p sock as descriptor 3 and nothing
 *        of the client's (stdin is /dev/null, stdout and stderr are captured
 *        for the runs), and takes the request's argv, environment and umask
 *        (not its resource limits: those are the run's). The caller then runs
 *        the velo main path on @p argv, which reaches
 *        velo_apps_daemon_program_serve or exits (a decline).
 */
void velo_daemon_program_start(const unsigned char *run, const int *fds,
                               const char *leaf, int sock, pid_t daemon,
                               int *argc, char ***argv);

/** @brief macOS: whether process @p pid alone is over the limit; one that is
 *         is SIGKILLed. */
bool velo_daemon_cage_process_over(pid_t pid);

/** @brief Little-endian field helpers. */
void velo_daemon_put_u32(unsigned char *p, uint32_t v);
uint32_t velo_daemon_get_u32(const unsigned char *p);
void velo_daemon_put_i64(unsigned char *p, int64_t v);
int64_t velo_daemon_get_i64(const unsigned char *p);
void velo_daemon_put_u64(unsigned char *p, uint64_t v);
uint64_t velo_daemon_get_u64(const unsigned char *p);

#endif /* !_WIN32 */

#endif /* VELO_APPS_DAEMON_INTERNAL_H */
