/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file launcher.c
 * @brief The launcher process and its client (see velo/launcher.h).
 *
 * The forked side is one poll loop with its tables on the stack, and it touches
 * no runtime state, since a host may have threads when it forks. Besides system
 * calls it runs libc's snprintf, sscanf, opendir and posix_spawn, which
 * allocate: that relies on libc making malloc usable in a fork child, as glibc
 * does. It leaves by _exit.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* pipe2, O_PATH */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/launcher.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/core/launcher_hook.h"
#include "velo/core/launcher_internal.h"
#include "velo/core/thread.h"
#include "velo/ipc.h"
#include "velo/session.h"

/* A given environment travels ahead of the arguments, between two entries that
 * are this one byte; an argument list cannot start with one. */
#define LAUNCHER_ENV_MARK "\x01"
#define LAUNCHER_ENV_MARK_LEN ((size_t)2)
/* A message that starts with this entry asks for VELO_LAUNCHER_OWN_GROUP. */
#define LAUNCHER_GROUP_MARK "\x02"
#define LAUNCHER_GROUP_MARK_LEN ((size_t)2)
/* After it, one that asks for VELO_LAUNCHER_IGNORE_INT. */
#define LAUNCHER_IGNORE_MARK "\x03"
#define LAUNCHER_IGNORE_MARK_LEN ((size_t)2)
/* The largest request: the marks, an environment and the arguments. */
#define LAUNCHER_MAX_REQUEST_BYTES                                             \
    ((size_t)VELO_LAUNCHER_MAX_ARGV_BYTES + VELO_LAUNCHER_MAX_ENV_BYTES +      \
     2 * LAUNCHER_ENV_MARK_LEN + LAUNCHER_GROUP_MARK_LEN +                     \
     LAUNCHER_IGNORE_MARK_LEN)

static atomic_bool g_requested;
static const velo_launcher_hooks_t k_hooks = {velo_launcher_boot,
                                              velo_launcher_stop};

void
velo_launcher_request(void)
{
    atomic_store(&g_requested, true);
    velo_launcher_hook_install(&k_hooks);
}

int
velo_launcher_spawn(const char *argv, size_t argv_len, unsigned capture,
                    int out_fds[VELO_LAUNCHER_SLOTS])
{
    return velo_launcher_spawn_stdio(argv, argv_len, capture, NULL, out_fds);
}

int
velo_launcher_spawn_stdio(const char *argv, size_t argv_len, unsigned capture,
                          const int inherit[3],
                          int out_fds[VELO_LAUNCHER_SLOTS])
{
    return velo_launcher_spawn_in(argv, argv_len, NULL, 0, NULL, capture,
                                  inherit, out_fds);
}

int
velo_launcher_spawn_env(const char *argv, size_t argv_len, const char *env,
                        size_t env_len, unsigned capture, const int inherit[3],
                        int out_fds[VELO_LAUNCHER_SLOTS])
{
    return velo_launcher_spawn_in(argv, argv_len, env, env_len, NULL, capture,
                                  inherit, out_fds);
}

int
velo_launcher_env_check(const char *argv, size_t argv_len, const char *env,
                        size_t env_len)
{
    if (argv_len > 0 && (strcmp(argv, LAUNCHER_ENV_MARK) == 0 ||
                         strcmp(argv, LAUNCHER_GROUP_MARK) == 0 ||
                         strcmp(argv, LAUNCHER_IGNORE_MARK) == 0)) {
        return EINVAL;
    }
    if (env == NULL) {
        return 0;
    }
    if (env_len > 0 && env[env_len - 1] != '\0') {
        return EINVAL;
    }
    if (env_len > VELO_LAUNCHER_MAX_ENV_BYTES) {
        return E2BIG;
    }
    size_t count = 0;
    for (size_t off = 0; off < env_len; off += strlen(env + off) + 1) {
        const char *eq = strchr(env + off, '=');
        if (eq == NULL || eq == env + off) {
            return EINVAL;
        }
        if (++count > VELO_LAUNCHER_MAX_ARGS) {
            return E2BIG;
        }
    }
    return 0;
}

size_t
velo_launcher_quote_arg(char *out, const char *arg)
{
    size_t n = 0;
    bool quote = arg[0] == '\0' || strpbrk(arg, " \t\n\v\"") != NULL;
    if (!quote) {
        n = strlen(arg);
        memcpy(out, arg, n);
        return n;
    }
    out[n++] = '"';
    size_t slashes = 0;
    for (const char *c = arg; *c != '\0'; c++) {
        if (*c == '\\') {
            slashes++;
        } else {
            /* Backslashes are literal unless a quote follows: then each
             * doubles and the quote takes one more. */
            size_t runs = *c == '"' ? slashes + 1 : 0;
            memset(out + n, '\\', runs);
            n += runs;
            slashes = 0;
        }
        out[n++] = *c;
    }
    memset(out + n, '\\', slashes);
    n += slashes;
    out[n++] = '"';
    return n;
}

#if !defined(_WIN32) /* POSIX; Windows is launcher_win.c */

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/syscall.h>
#endif
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#if !defined(__linux__)
extern char **environ;
#endif

/* An execute-only directory must still be usable for a child's cwd. */
#if defined(O_PATH)
#define LAUNCHER_CWD_FLAGS (O_PATH | O_DIRECTORY)
#else
#define LAUNCHER_CWD_FLAGS O_RDONLY
#endif

/* Reply socket, stdin, stdout, stderr, working directory. */
#define LAUNCHER_MSG_FDS 5

/* macOS has no AF_UNIX SOCK_SEQPACKET. There the command socket is a stream:
 * each request is its length, then its bytes, the descriptors riding on the
 * first, and a sender holds g_send_lock for a whole request so that two never
 * interleave. The launcher answers each request's descriptors with one byte,
 * and the sender closes its copies only after it: macOS flushes a socket
 * whose only reference is in flight on a stream, and the launcher would take
 * the reply socket as already closed. */
#if defined(__APPLE__)
#define LAUNCHER_FRAMED 1
static pthread_mutex_t g_send_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

/* What a reply socket is polled for to see the caller stop the command: a
 * close, or a shutdown of its write side (a stop whose status the caller still
 * reads). Either is EOF, which reads as POLLIN, and the caller never writes, so
 * readable means stop. */
#define LAUNCHER_HUP_EVENTS POLLIN

/* The launcher's descriptors for the parent's process. -1 = none running. */
static atomic_int g_cmd_fd = -1;
static pid_t g_pid = -1;

typedef struct {
    pid_t pid;
    int reply_fd;
    /* Zero until SIGTERM went out; then the time SIGKILL is due. */
    int64_t kill_at_ms;
} launcher_child_t;

/* What a stop reached besides the child. A tree past the table is followed no
 * further: its parents still die. */
#define LAUNCHER_SWEEP_MAX 4096u

typedef struct {
    pid_t pid;
    uint64_t started; /* When it started (launcher_proc_read): a reused pid
                       * differs. */
    int64_t kill_at_ms;
} launcher_stray_t;

/* In the order they were stopped, so the first is the next due. */
typedef struct {
    launcher_stray_t strays[LAUNCHER_SWEEP_MAX];
    unsigned count;
} launcher_sweep_t;

/* Written by the SIGCHLD handler, read by the poll loop, where there is no
 * signalfd (launcher_sigchld_signalfd). */
static int g_sigchld_fd = -1;

static void
launcher_on_sigchld(int sig)
{
    (void)sig;
    int saved = errno;
    char byte = 0;
    ssize_t n = write(g_sigchld_fd, &byte, 1);
    (void)n; /* A full pipe already holds the wakeup. */
    errno = saved;
}

/* SIGCHLD as a readable descriptor with no handler, its signal added to
 * @p mask for the caller to block; -1 where there is none. A handler can be
 * lost: ThreadSanitizer defers one to its next interceptor, and in a process
 * forked from a multithreaded one it runs none, so a child would never be
 * reaped. */
static int
// NOLINTNEXTLINE(readability-non-const-parameter): written on Linux
launcher_sigchld_signalfd(sigset_t *mask)
{
#if defined(__linux__)
    sigset_t chld;
    sigemptyset(&chld);
    sigaddset(&chld, SIGCHLD);
    int fd = signalfd(-1, &chld, SFD_NONBLOCK | SFD_CLOEXEC);
    if (fd >= 0) {
        sigaddset(mask, SIGCHLD);
    }
    return fd;
#else
    (void)mask;
    return -1;
#endif
}

static int64_t
launcher_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Sends the one reply line and closes the socket. A caller that has gone away
 * loses nothing it could read. */
static void
launcher_reply(int fd, long long value)
{
    char line[32];
    int n = snprintf(line, sizeof(line), "%lld\n", value);
    ssize_t sent = send(fd, line, (size_t)n, MSG_NOSIGNAL);
    (void)sent;
    close(fd);
}

/* Closes [lo, hi], @p hi an inclusive bound. */
static void
launcher_close_range(unsigned lo, unsigned hi)
{
    if (lo > hi) {
        return;
    }
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, lo, hi, 0u) == 0) {
        return;
    }
#endif
    /* Descriptors are few this early; the ceiling only bounds the loop. */
    for (unsigned fd = lo; fd <= hi && fd < 4096; fd++) {
        close((int)fd);
    }
}

/* A launcher holding the parent's stdout would keep a pipeline open. */
static void
launcher_detach_stdio(void)
{
    int null_fd = open("/dev/null", O_RDWR);
    if (null_fd >= 0) {
        dup2(null_fd, 0);
        dup2(null_fd, 1);
        dup2(null_fd, 2);
        if (null_fd > 2) {
            close(null_fd);
        }
    }
}

/* Starts one child, in the launcher's process group so that a terminal's
 * signals and foreground reads reach an inheriting child as they would any
 * command; with @p own_group, in a group of its own, which they do not reach.
 * Returns 0 or an errno. */
static int
launcher_exec(char *const *argv, char **envp, const int stdio[3], int cwd_fd,
              bool own_group, bool ignore_int, pid_t *pid_out)
{
    if (cwd_fd >= 0 && fchdir(cwd_fd) != 0) {
        return errno;
    }
    posix_spawn_file_actions_t acts;
    posix_spawnattr_t attr;
    int rc = posix_spawn_file_actions_init(&acts);
    if (rc != 0) {
        return rc;
    }
    rc = posix_spawnattr_init(&attr);
    if (rc != 0) {
        posix_spawn_file_actions_destroy(&acts);
        return rc;
    }
    for (int i = 0; i < 3 && rc == 0; i++) {
        rc = posix_spawn_file_actions_adddup2(&acts, stdio[i], i);
    }
    sigset_t all;
    sigset_t none;
    sigfillset(&all);
    sigemptyset(&none);
    /* launcher_main ignores SIGINT and SIGQUIT, so a child spawned without
     * them in the SETSIGDEF set keeps the ignore through exec; the sigaction
     * calls restate it for the length of the spawn. */
    struct sigaction ignore;
    struct sigaction was_int;
    struct sigaction was_quit;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    if (ignore_int) {
        sigdelset(&all, SIGINT);
        sigdelset(&all, SIGQUIT);
        (void)sigaction(SIGINT, &ignore, &was_int);
        (void)sigaction(SIGQUIT, &ignore, &was_quit);
    }
    if (rc == 0) {
        rc = posix_spawnattr_setsigdefault(&attr, &all);
    }
    if (rc == 0) {
        rc = posix_spawnattr_setsigmask(&attr, &none);
    }
    short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
    if (rc == 0 && own_group) {
        rc = posix_spawnattr_setpgroup(&attr, 0);
        flags |= POSIX_SPAWN_SETPGROUP;
    }
    if (rc == 0) {
        rc = posix_spawnattr_setflags(&attr, flags);
    }
    if (rc == 0 && envp == NULL) {
        rc = posix_spawnp(pid_out, argv[0], &acts, &attr, argv, environ);
    } else if (rc == 0) {
        /* posix_spawnp searches the caller's PATH, and this process has one
         * thread, so the given environment is the caller's for the call. */
        char **own = environ;
        environ = envp;
        rc = posix_spawnp(pid_out, argv[0], &acts, &attr, argv, envp);
        environ = own;
    }
    if (ignore_int) {
        (void)sigaction(SIGINT, &was_int, NULL);
        (void)sigaction(SIGQUIT, &was_quit, NULL);
    }
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&acts);
    return rc;
}

/* Splits the blob in place; @p envp is set to NULL, or to @p env_store holding
 * the environment that came ahead of the arguments. Returns 0 or an errno. */
static int
launcher_parse_argv(char *blob, size_t len, char **argv, char **env_store,
                    char ***envp, bool *own_group, bool *ignore_int)
{
    if (len == 0 || blob[len - 1] != '\0') {
        return EINVAL;
    }
    size_t off = 0;
    *envp = NULL;
    *own_group = strcmp(blob, LAUNCHER_GROUP_MARK) == 0;
    if (*own_group) {
        off = LAUNCHER_GROUP_MARK_LEN;
        if (off >= len) {
            return EINVAL;
        }
    }
    *ignore_int = strcmp(blob + off, LAUNCHER_IGNORE_MARK) == 0;
    if (*ignore_int) {
        off += LAUNCHER_IGNORE_MARK_LEN;
        if (off >= len) {
            return EINVAL;
        }
    }
    if (strcmp(blob + off, LAUNCHER_ENV_MARK) == 0) {
        size_t envc = 0;
        off += LAUNCHER_ENV_MARK_LEN;
        while (off < len && strcmp(blob + off, LAUNCHER_ENV_MARK) != 0) {
            if (envc == VELO_LAUNCHER_MAX_ARGS) {
                return E2BIG;
            }
            env_store[envc++] = blob + off;
            off += strlen(blob + off) + 1;
        }
        if (off >= len) {
            return EINVAL;
        }
        env_store[envc] = NULL;
        *envp = env_store;
        off += LAUNCHER_ENV_MARK_LEN;
        if (off >= len) {
            return EINVAL;
        }
    }
    size_t argc = 0;
    for (; off < len; off += strlen(blob + off) + 1) {
        if (argc == VELO_LAUNCHER_MAX_ARGS) {
            return E2BIG;
        }
        argv[argc++] = blob + off;
    }
    argv[argc] = NULL;
    return 0;
}

#if defined(LAUNCHER_FRAMED)
/* Reads exactly @p len bytes. False at EOF or on an error. */
static bool
launcher_read_all(int fd, char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = read(fd, buf, len);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        buf += n;
        len -= (size_t)n;
    }
    return true;
}
#endif

/* Receives one request into @p msg's buffer: its length, 0 when the parent has
 * gone, or -1 on a transient failure. */
static ssize_t
launcher_recv_request(int cmd_fd, struct msghdr *msg)
{
    ssize_t n;
#if defined(LAUNCHER_FRAMED)
    struct iovec *whole = msg->msg_iov;
    char *blob = whole[0].iov_base;
    uint32_t len = 0;
    struct iovec head = {&len, sizeof(len)};
    msg->msg_iov = &head;
    do {
        n = recvmsg(cmd_fd, msg, 0);
    } while (n < 0 && errno == EINTR);
    msg->msg_iov = whole;
    if (n <= 0) {
        return n;
    }
    /* The descriptors are this process's now: the sender may close its own.
     * It waits for this byte under its lock, so an ack that cannot go out
     * ends the launcher, and the sender reads EOF instead of waiting. */
    char ack = 0;
    while (send(cmd_fd, &ack, 1, MSG_NOSIGNAL) < 0) {
        if (errno == ENOBUFS || errno == EAGAIN) {
            (void)poll(NULL, 0, 1);
        } else if (errno != EINTR) {
            return 0;
        }
    }
    /* A frame cut short or out of bounds leaves no way to find the next one:
     * the parent is treated as gone. */
    if (!launcher_read_all(cmd_fd, (char *)&len + n, sizeof(len) - (size_t)n) ||
        len == 0 || len > LAUNCHER_MAX_REQUEST_BYTES ||
        !launcher_read_all(cmd_fd, blob, len)) {
        return 0;
    }
    n = (ssize_t)len;
#else
    do {
        n = recvmsg(cmd_fd, msg, 0);
    } while (n < 0 && errno == EINTR);
#endif
    return n;
}

/* Handles one command. Returns false when the parent has gone. */
static bool
launcher_take_command(int cmd_fd, char *blob, char **argv, char **env_store,
                      launcher_child_t *children, unsigned *nchildren,
                      unsigned limit)
{
    union {
        struct cmsghdr hdr;
        char space[CMSG_SPACE(sizeof(int) * LAUNCHER_MSG_FDS)];
    } ctl;
    struct iovec iov = {blob, LAUNCHER_MAX_REQUEST_BYTES};
    struct msghdr msg = {0};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctl.space;
    msg.msg_controllen = sizeof(ctl.space);
    ssize_t n = launcher_recv_request(cmd_fd, &msg);
    if (n < 0) {
        return true; /* A transient failure; the command stays queued. */
    }
    if (n == 0) {
        return false;
    }
    /* Out of descriptors the kernel delivers fewer than were sent, maybe none.
     * Whoever got here without a reply socket can only be left to EOF. */
    int fds[LAUNCHER_MSG_FDS] = {-1, -1, -1, -1, -1};
    size_t got = 0;
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    if (c != NULL && c->cmsg_level == SOL_SOCKET &&
        c->cmsg_type == SCM_RIGHTS && c->cmsg_len >= CMSG_LEN(0)) {
        got = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        memcpy(fds, CMSG_DATA(c), got * sizeof(int));
    }
    for (size_t i = 0; i < got; i++) {
        fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    }
    if (got != LAUNCHER_MSG_FDS || (msg.msg_flags & MSG_CTRUNC) != 0) {
        for (size_t i = 1; i < got; i++) {
            close(fds[i]);
        }
        if (got > 0) {
            launcher_reply(fds[0], VELO_LAUNCHER_REPLY_SPAWN_ERROR + EMFILE);
        }
        return true;
    }
    char **envp = NULL;
    bool own_group = false;
    bool ignore_int = false;
    int rc = launcher_parse_argv(blob, (size_t)n, argv, env_store, &envp,
                                 &own_group, &ignore_int);
    pid_t pid = -1;
    if (rc == 0 && *nchildren >= limit) {
        rc = EAGAIN;
    }
    if (rc == 0) {
        rc = launcher_exec(argv, envp, &fds[1], fds[4], own_group, ignore_int,
                           &pid);
    }
    for (int i = 1; i < LAUNCHER_MSG_FDS; i++) {
        close(fds[i]);
    }
    if (rc != 0) {
        launcher_reply(fds[0], VELO_LAUNCHER_REPLY_SPAWN_ERROR + rc);
        return true;
    }
    children[(*nchildren)++] = (launcher_child_t){pid, fds[0], 0};
    return true;
}

/* The status as the reply line reports it. */
static int
launcher_status_value(int status)
{
    return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
}

/* Reaps with -1: a descendant whose parent died is this process's child now,
 * and its status is nobody's. */
static void
launcher_reap(launcher_child_t *children, unsigned *nchildren)
{
    int status;
    pid_t got;
    while ((got = waitpid(-1, &status, WNOHANG)) > 0) {
        for (unsigned i = 0; i < *nchildren; i++) {
            if (children[i].pid == got) {
                launcher_reply(children[i].reply_fd,
                               launcher_status_value(status));
                children[i] = children[--*nchildren];
                break;
            }
        }
    }
    if (got < 0 && errno == ECHILD) {
        for (unsigned i = 0; i < *nchildren; i++) {
            launcher_reply(children[i].reply_fd,
                           VELO_LAUNCHER_REPLY_SPAWN_ERROR + ECHILD);
        }
        *nchildren = 0;
    }
}

#if defined(__linux__) || defined(__APPLE__)

#if defined(__linux__)
/* @p pid's parent and start, from /proc. False once it has gone. A zombie
 * counts: its children have not moved yet. */
static bool
launcher_proc_read(pid_t pid, pid_t *parent, uint64_t *started)
{
    char path[32];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    char text[1024];
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0) {
        return false;
    }
    text[n] = '\0';
    /* The command name, field 2, may hold anything; it ends at the last ')'. */
    const char *rest = strrchr(text, ')');
    if (rest == NULL) {
        return false;
    }
    /* Past it: the state, then the parent; the start time is field 22. */
    long ppid = 0;
    unsigned long long start = 0;
    for (int field = 3; field <= 22; field++) {
        rest = strchr(rest + 1, ' ');
        if (rest == NULL) {
            return false;
        }
        if (field == 4) {
            ppid = strtol(rest + 1, NULL, 10);
        } else if (field == 22) {
            start = strtoull(rest + 1, NULL, 10);
        }
    }
    *parent = (pid_t)ppid;
    *started = start;
    return true;
}

/* Calls @p each with every pid on the host. False when it cannot list them. */
static bool
launcher_proc_each(void (*each)(pid_t pid, void *ctx), void *ctx)
{
    DIR *dir = opendir("/proc");
    if (dir == NULL) {
        return false;
    }
    struct dirent *e;
    while ((e = readdir(dir)) != NULL) {
        pid_t pid = (pid_t)strtol(e->d_name, NULL, 10);
        if (pid > 0) {
            each(pid, ctx);
        }
    }
    closedir(dir);
    return true;
}
#else
/* @p pid's parent and start (microseconds since the epoch), from the kernel's
 * process table, which lists a zombie too. False once it has gone. */
static bool
launcher_proc_read(pid_t pid, pid_t *parent, uint64_t *started)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid};
    struct kinfo_proc kp;
    size_t len = sizeof(kp);
    if (sysctl(mib, 4, &kp, &len, NULL, 0) != 0 || len < sizeof(kp)) {
        return false;
    }
    const struct timeval *tv = &kp.kp_proc.p_starttime;
    *parent = kp.kp_eproc.e_ppid;
    *started = (uint64_t)tv->tv_sec * 1000000u + (uint64_t)tv->tv_usec;
    return true;
}

/* Calls @p each with every pid on the host. False when it cannot list them. */
static bool
launcher_proc_each(void (*each)(pid_t pid, void *ctx), void *ctx)
{
    int mib[3] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    struct kinfo_proc *all = NULL;
    size_t len = 0;
    /* A tree forking fast during a stop can outgrow the sized buffer
     * (ENOMEM): size again, a few times, rather than walk a partial table. */
    for (int tries = 0; all == NULL && tries < 8; tries++) {
        if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0) {
            return false;
        }
        len += len / 4; /* room for what starts in between */
        all = malloc(len);
        if (all == NULL) {
            return false;
        }
        if (sysctl(mib, 3, all, &len, NULL, 0) != 0) {
            free(all);
            all = NULL;
            if (errno != ENOMEM) {
                return false;
            }
        }
    }
    if (all == NULL) {
        return false;
    }
    for (size_t i = 0; i < len / sizeof(*all); i++) {
        if (all[i].kp_proc.p_pid > 0) {
            each(all[i].kp_proc.p_pid, ctx);
        }
    }
    free(all);
    return true;
}
#endif

static bool
launcher_sweep_has(const launcher_sweep_t *sweep, unsigned from, pid_t pid)
{
    for (unsigned i = from; i < sweep->count; i++) {
        if (sweep->strays[i].pid == pid) {
            return true;
        }
    }
    return false;
}

/* A zombie lives here: it has not been reaped, and a reaped pid may be reused.
 */
static bool
launcher_stray_lives(const launcher_stray_t *stray)
{
    pid_t parent = 0;
    uint64_t started = 0;
    return launcher_proc_read(stray->pid, &parent, &started) &&
           started == stray->started;
}

typedef struct {
    launcher_sweep_t *sweep;
    unsigned from;
    int64_t kill_at;
    bool grew;
} launcher_follow_t;

/* Takes @p pid into the sweep when its parent is already there. */
static void
launcher_follow_one(pid_t pid, void *ctx)
{
    launcher_follow_t *f = ctx;
    pid_t parent = 0;
    uint64_t started = 0;
    if (f->sweep->count < LAUNCHER_SWEEP_MAX &&
        !launcher_sweep_has(f->sweep, f->from, pid) &&
        launcher_proc_read(pid, &parent, &started) &&
        launcher_sweep_has(f->sweep, f->from, parent)) {
        f->sweep->strays[f->sweep->count++] =
            (launcher_stray_t){pid, started, f->kill_at};
        f->grew = true;
    }
}

/* Grows strays[from..] by every descendant of what it holds, to a fixed point.
 * Only the process table names them: a child keeps the launcher's process
 * group. */
static void
launcher_sweep_follow(launcher_sweep_t *sweep, unsigned from, int64_t kill_at)
{
    launcher_follow_t f = {sweep, from, kill_at, true};
    while (f.grew) {
        f.grew = false;
        if (!launcher_proc_each(launcher_follow_one, &f)) {
            return;
        }
    }
}

/* SIGTERM to @p pid and all it started, each noted for SIGKILL. The order is
 * load-bearing: once the parent dies nothing links its children to it. */
static void
launcher_stop_tree(launcher_sweep_t *sweep, pid_t pid, int64_t kill_at)
{
    unsigned from = sweep->count;
    uint64_t started = 0;
    pid_t parent = 0;
    if (from == LAUNCHER_SWEEP_MAX ||
        !launcher_proc_read(pid, &parent, &started)) {
        kill(pid, SIGTERM);
        return;
    }
    sweep->strays[sweep->count++] = (launcher_stray_t){pid, started, kill_at};
    launcher_sweep_follow(sweep, from, kill_at);
    for (unsigned i = from; i < sweep->count; i++) {
        kill(sweep->strays[i].pid, SIGTERM);
    }
}

/* SIGKILL to the first @p due strays that live, and to what they forked since
 * the SIGTERM. */
static void
launcher_sweep_kill(launcher_sweep_t *sweep, unsigned due)
{
    launcher_sweep_t doomed;
    doomed.count = 0;
    for (unsigned i = 0; i < due; i++) {
        if (launcher_stray_lives(&sweep->strays[i])) {
            doomed.strays[doomed.count++] = sweep->strays[i];
        }
    }
    if (doomed.count > 0) {
        launcher_sweep_follow(&doomed, 0, 0);
    }
    for (unsigned i = 0; i < doomed.count; i++) {
        kill(doomed.strays[i].pid, SIGKILL);
    }
    sweep->count -= due;
    memmove(sweep->strays, sweep->strays + due,
            sweep->count * sizeof(sweep->strays[0]));
}

static bool
launcher_sweep_alive(const launcher_sweep_t *sweep)
{
    for (unsigned i = 0; i < sweep->count; i++) {
        if (launcher_stray_lives(&sweep->strays[i])) {
            return true;
        }
    }
    return false;
}

#else /* no process table to follow: only the direct child */

static void
launcher_stop_tree(launcher_sweep_t *sweep, pid_t pid, int64_t kill_at)
{
    (void)sweep;
    (void)kill_at;
    kill(pid, SIGTERM);
}

static void
launcher_sweep_kill(launcher_sweep_t *sweep, unsigned due)
{
    (void)sweep;
    (void)due;
}

static bool
launcher_sweep_alive(const launcher_sweep_t *sweep)
{
    (void)sweep;
    return false;
}

#endif

/* Every child has been sent SIGKILL. */
static void
launcher_reap_blocking(launcher_child_t *children, unsigned *nchildren)
{
    for (unsigned i = 0; i < *nchildren; i++) {
        int status = 0;
        pid_t got;
        do {
            got = waitpid(children[i].pid, &status, 0);
        } while (got < 0 && errno == EINTR);
        launcher_reply(children[i].reply_fd,
                       got < 0 ? VELO_LAUNCHER_REPLY_SPAWN_ERROR + ECHILD
                               : launcher_status_value(status));
    }
    *nchildren = 0;
}

/* The parent is gone: every live child and all it started ends, within the
 * grace period. What a child left behind when it exited on its own stays. */
static void
launcher_finish(launcher_child_t *children, unsigned *nchildren,
                launcher_sweep_t *sweep)
{
    int64_t deadline = launcher_now_ms() + VELO_LAUNCHER_GRACE_MS;
    for (unsigned i = 0; i < *nchildren; i++) {
        if (children[i].kill_at_ms == 0) {
            launcher_stop_tree(sweep, children[i].pid, deadline);
        }
    }
    bool any = *nchildren > 0 || sweep->count > 0;
    while (any && launcher_now_ms() < deadline) {
        launcher_reap(children, nchildren);
        poll(NULL, 0, 10);
        any = *nchildren > 0 || launcher_sweep_alive(sweep);
    }
    launcher_sweep_kill(sweep, sweep->count);
    for (unsigned i = 0; i < *nchildren; i++) {
        kill(children[i].pid, SIGKILL);
    }
    launcher_reap_blocking(children, nchildren);
}

/* Sends SIGKILL where the grace ran out; returns the poll timeout. */
static int
launcher_escalate(launcher_child_t *children, unsigned nchildren,
                  launcher_sweep_t *sweep)
{
    int64_t now = launcher_now_ms();
    unsigned due = 0;
    while (due < sweep->count && sweep->strays[due].kill_at_ms <= now) {
        due++;
    }
    if (due > 0) {
        launcher_sweep_kill(sweep, due);
    }
    int64_t soonest = sweep->count > 0 ? sweep->strays[0].kill_at_ms : -1;
    for (unsigned i = 0; i < nchildren; i++) {
        int64_t at = children[i].kill_at_ms;
        if (at == 0) {
            continue;
        }
        if (at <= now) {
            kill(children[i].pid, SIGKILL);
            at = now + VELO_LAUNCHER_GRACE_MS; /* Reaped on its SIGCHLD. */
            children[i].kill_at_ms = at;
        }
        if (soonest < 0 || at < soonest) {
            soonest = at;
        }
    }
    return soonest < 0 ? -1 : (int)(soonest - now);
}

/* Each child costs the launcher one descriptor, and a command needs room for
 * its five while they are being handled. */
static unsigned
launcher_child_limit(void)
{
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0 || lim.rlim_cur == RLIM_INFINITY ||
        lim.rlim_cur >= VELO_LAUNCHER_MAX_CHILDREN + 16u) {
        return VELO_LAUNCHER_MAX_CHILDREN;
    }
    return lim.rlim_cur > 16 ? (unsigned)lim.rlim_cur - 16u : 1u;
}

static void
launcher_loop(int cmd_fd, int sigchld_rd)
{
    launcher_child_t children[VELO_LAUNCHER_MAX_CHILDREN];
    struct pollfd pfds[VELO_LAUNCHER_MAX_CHILDREN + 2];
    /* Static: the one loop of a one-thread process, and too big a frame. */
    static char blob[LAUNCHER_MAX_REQUEST_BYTES];
    char *argv[VELO_LAUNCHER_MAX_ARGS + 1];
    char *envp[VELO_LAUNCHER_MAX_ARGS + 1];
    launcher_sweep_t sweep;
    sweep.count = 0;
    unsigned nchildren = 0;
    unsigned limit = launcher_child_limit();
    for (;;) {
        int timeout = launcher_escalate(children, nchildren, &sweep);
        pfds[0] = (struct pollfd){cmd_fd, POLLIN, 0};
        pfds[1] = (struct pollfd){sigchld_rd, POLLIN, 0};
        for (unsigned i = 0; i < nchildren; i++) {
            /* Any event means the caller closed its end. A child already
             * told to stop is not asked about again. */
            int fd = children[i].kill_at_ms == 0 ? children[i].reply_fd : -1;
            pfds[i + 2] = (struct pollfd){fd, LAUNCHER_HUP_EVENTS, 0};
        }
        unsigned polled = nchildren;
        if (poll(pfds, polled + 2, timeout) < 0) {
            if (errno != EINTR) {
                poll(NULL, 0, 10); /* Out of kernel memory: do not spin. */
            }
            /* EINTR: the fallback's SIGCHLD handler ran; its byte waits. */
            continue;
        }
        for (unsigned i = 0; i < polled; i++) {
            if (pfds[i + 2].revents != 0) {
                children[i].kill_at_ms =
                    launcher_now_ms() + VELO_LAUNCHER_GRACE_MS;
                launcher_stop_tree(&sweep, children[i].pid,
                                   children[i].kill_at_ms);
            }
        }
        if (pfds[1].revents != 0) {
            /* Room for a signalfd's records too (128 bytes each). */
            char drain[512];
            ssize_t n = read(sigchld_rd, drain, sizeof(drain));
            (void)n;
            launcher_reap(children, &nchildren);
        }
        if (pfds[0].revents != 0 &&
            !launcher_take_command(cmd_fd, blob, argv, envp, children,
                                   &nchildren, limit)) {
            launcher_finish(children, &nchildren, &sweep);
            return;
        }
    }
}

/* The forked side, entered once. Never returns. */
static void
launcher_main(int cmd_fd, int parent_fd)
{
    static const int ignored[] = {SIGINT, SIGQUIT, SIGTERM,
                                  SIGHUP, SIGPIPE, SIGTSTP};
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    /* The parent's death ends the launcher, through EOF, so that the children
     * end first. A terminal's signals must not take it down early, nor its
     * Ctrl-Z stop it while the shell goes on. */
    for (size_t i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {
        sigaction(ignored[i], &sa, NULL);
    }
    /* Left open, the parent's end would keep EOF from ever arriving. */
    close(parent_fd);
    launcher_close_range(3, (unsigned)cmd_fd - 1);
    launcher_close_range((unsigned)cmd_fd + 1, ~0u);
    launcher_detach_stdio();
#if defined(__linux__)
    prctl(PR_SET_NAME, "velo-launcher");
    /* A stopped child's descendants come here, so their pids stay ours to
     * signal until the sweep is done with them. */
    prctl(PR_SET_CHILD_SUBREAPER, 1L);
#endif
    sigset_t mask;
    sigemptyset(&mask);
    int wake_rd = launcher_sigchld_signalfd(&mask);
    if (wake_rd >= 0) {
        sa.sa_handler = SIG_DFL; /* Blocked, so it is still queued. */
    } else {
        int wake[2];
        if (pipe(wake) != 0) {
            _exit(1);
        }
        fcntl(wake[0], F_SETFD, FD_CLOEXEC);
        fcntl(wake[1], F_SETFD, FD_CLOEXEC);
        fcntl(wake[0], F_SETFL, O_NONBLOCK);
        fcntl(wake[1], F_SETFL, O_NONBLOCK);
        g_sigchld_fd = wake[1];
        wake_rd = wake[0];
        sa.sa_handler = launcher_on_sigchld;
    }
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
    sigprocmask(SIG_SETMASK, &mask, NULL);
    launcher_loop(cmd_fd, wake_rd);
    _exit(0);
}

static void
launcher_close_all(int fds[], size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (fds[i] >= 0) {
            close(fds[i]);
        }
    }
}

/* Descriptors made here must be close-on-exec from their first instant: any
 * thread of this process may be forking for its own reasons. */
static int
launcher_command_type(void)
{
#if defined(LAUNCHER_FRAMED)
    int type = SOCK_STREAM;
#else
    int type = SOCK_SEQPACKET;
#endif
#if defined(SOCK_CLOEXEC)
    type |= SOCK_CLOEXEC;
#endif
    return type;
}

static int
launcher_pipe(int p[2])
{
#if defined(__linux__)
    return pipe2(p, O_CLOEXEC);
#else
    if (pipe(p) != 0) {
        return -1;
    }
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    return 0;
#endif
}

static int
launcher_reply_pair(int sv[2])
{
#if defined(SOCK_CLOEXEC)
    return socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv);
#else
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        return -1;
    }
    fcntl(sv[0], F_SETFD, FD_CLOEXEC);
    fcntl(sv[1], F_SETFD, FD_CLOEXEC);
    return 0;
#endif
}

static bool launcher_boot_locked(void);

/* Sends one request: 0, or the errno. */
static int
launcher_send_request(int cmd_fd, struct msghdr *msg)
{
    ssize_t sent;
#if defined(LAUNCHER_FRAMED)
    pthread_mutex_lock(&g_send_lock);
#endif
    do {
        sent = sendmsg(cmd_fd, msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    int rc = sent < 0 ? errno : 0;
#if defined(LAUNCHER_FRAMED)
    bool started = rc == 0;
    /* A stream may take part of it; the rest follows without descriptors. */
    msg->msg_control = NULL;
    msg->msg_controllen = 0;
    while (rc == 0) {
        while (msg->msg_iovlen > 0 && (size_t)sent >= msg->msg_iov[0].iov_len) {
            sent -= (ssize_t)msg->msg_iov[0].iov_len;
            msg->msg_iov++;
            msg->msg_iovlen--;
        }
        if (msg->msg_iovlen == 0) {
            break;
        }
        msg->msg_iov[0].iov_base = (char *)msg->msg_iov[0].iov_base + sent;
        msg->msg_iov[0].iov_len -= (size_t)sent;
        do {
            sent = sendmsg(cmd_fd, msg, MSG_NOSIGNAL);
        } while (sent < 0 && errno == EINTR);
        rc = sent < 0 ? errno : 0;
    }
    if (rc == 0) {
        char ack;
        ssize_t got;
        do {
            /* Under g_send_lock on purpose: the stream is shared, so this
             * request's ack is read before another request is sent. */
            // NOLINTNEXTLINE(clang-analyzer-unix.BlockInCriticalSection)
            got = recv(cmd_fd, &ack, 1, 0);
        } while (got < 0 && errno == EINTR);
        rc = got == 1 ? 0 : got == 0 ? ECHILD : errno;
    }
    if (rc != 0 && started) {
        /* Part of a frame, or an unread ack, leaves the stream where no
         * request can follow: both ends learn it now, and every later
         * request fails at once instead of waiting on this one. */
        (void)shutdown(cmd_fd, SHUT_RDWR);
    }
    pthread_mutex_unlock(&g_send_lock);
#endif
    return rc;
}

bool
velo_launcher_boot(void)
{
    if (!atomic_load(&g_requested)) {
        return true;
    }
    /* Two first spawns of a host that asked for nothing can meet here. */
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    bool ok = atomic_load(&g_cmd_fd) >= 0 || launcher_boot_locked();
    pthread_mutex_unlock(&lock);
    return ok;
}

static bool
launcher_boot_locked(void)
{
    /* A host's own handler stays. */
    struct sigaction pipe_was;
    if (sigaction(SIGPIPE, NULL, &pipe_was) == 0 &&
        pipe_was.sa_handler == SIG_DFL) {
        signal(SIGPIPE, SIG_IGN);
    }
    int pair[2];
    if (socketpair(AF_UNIX, launcher_command_type(), 0, pair) != 0) {
        return false;
    }
    /* A host with closed stdio hands out 0..2, which the launcher replaces and
     * a child inherits. */
    int sv[2] = {fcntl(pair[0], F_DUPFD_CLOEXEC, 3),
                 fcntl(pair[1], F_DUPFD_CLOEXEC, 3)};
    close(pair[0]);
    close(pair[1]);
    if (sv[0] < 0 || sv[1] < 0) {
        launcher_close_all(sv, 2);
        return false;
    }
#if !defined(LAUNCHER_FRAMED)
    /* One request is one packet, which must fit the sender's buffer (Linux
     * starts it near 208 KiB). Best effort: a host whose cap is lower refuses
     * a request that large with EMSGSIZE. */
    int sndbuf = (int)LAUNCHER_MAX_REQUEST_BYTES + 4096;
    (void)setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
#endif
    /* No inherited handler may run on the forked side before it replaces
     * them; launcher_main clears the mask. */
    sigset_t all;
    sigset_t was;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &was);
    /* Buffered stdio must not be flushed twice: the child leaves by _exit and
     * never touches a FILE. */
    pid_t pid = fork();
    if (pid == 0) {
        launcher_main(sv[1], sv[0]);
    }
    pthread_sigmask(SIG_SETMASK, &was, NULL);
    if (pid < 0) {
        launcher_close_all(sv, 2);
        return false;
    }
    close(sv[1]);
    g_pid = pid;
    atomic_store(&g_cmd_fd, sv[0]);
    return true;
}

static bool
launcher_fd_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && (flags & O_NONBLOCK) != 0;
}

/* One spawn's relays (LAUNCHER_RELAY); none on Linux. */
typedef struct launcher_relay launcher_relay_t;

#if !defined(__linux__)
/* Off Linux a pipe has no second open: a child handed a pipe end of this
 * process would share its description, O_NONBLOCK included. Its stdout and
 * stderr reach such an end through a relay instead, a pipe of the child's own
 * that a thread here copies to the end. stdin stays shared: a relay would read
 * ahead of the child, taking what this process or a later command was to
 * read (a shell's next lines). A non-blocking stdin pipe is shared as a
 * blocking one for the child's life instead (a stdin lease). */
#define LAUNCHER_RELAY 1
#endif

#if defined(LAUNCHER_RELAY)

#define LAUNCHER_RELAY_BUF 4096

/* A pipe description held blocking while a child reads it, though it was
 * non-blocking: per pipe, the leases out and nothing else. */
typedef struct {
    ino_t ino;
    dev_t dev;
    unsigned count;
} launcher_lease_t;

#define LAUNCHER_LEASES 16

static pthread_mutex_t g_lease_lock = PTHREAD_MUTEX_INITIALIZER;
static launcher_lease_t g_leases[LAUNCHER_LEASES];

typedef struct {
    int end;  /* A dup of the caller's end, so its description. */
    int pipe; /* This side of the child's pipe, non-blocking; -1 once over. */
    int slot;
    dev_t dev; /* Which pipe the end is: stderr joins a stdout relay of it. */
    ino_t ino;
    /* After the exit: the bytes the child left in the pipe, still to pass. */
    size_t owed;
    size_t off;
    size_t len;
    char buf[LAUNCHER_RELAY_BUF];
} launcher_relay_stream_t;

/* One spawn's relays. The caller's reply socket is the relay's too: the line
 * passes on once all the child wrote has, and the caller closing its end, or
 * shutting down its write side, reaches the launcher as a stop. */
struct launcher_relay {
    launcher_relay_stream_t streams[3];
    unsigned count;
    int launcher; /* The launcher answers here; -1 after its EOF. */
    int caller;   /* The peer of the caller's reply socket; -1 once done. */
    int lease;    /* A dup of the stdin pipe held blocking; -1 when none. */
    dev_t lease_dev;
    ino_t lease_ino;
    bool exited;
    bool stopped; /* The caller's EOF went on to the launcher. */
    size_t line_len;
    char line[32];
};

static void
launcher_relay_end(launcher_relay_stream_t *s)
{
    if (s->pipe >= 0) {
        close(s->pipe);
        close(s->end);
    }
    s->pipe = -1;
    s->end = -1;
    s->owed = 0;
    s->off = 0;
    s->len = 0;
}

/* Gives the stdin pipe back: the last lease of a pipe makes it non-blocking
 * again, as its holder here had it. */
static void
launcher_relay_unlease(launcher_relay_t *r)
{
    if (r->lease < 0) {
        return;
    }
    pthread_mutex_lock(&g_lease_lock);
    for (int i = 0; i < LAUNCHER_LEASES; i++) {
        launcher_lease_t *l = &g_leases[i];
        if (l->count > 0 && l->dev == r->lease_dev && l->ino == r->lease_ino) {
            if (--l->count == 0) {
                (void)velo_ipc_set_nonblocking(r->lease);
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_lease_lock);
    close(r->lease);
    r->lease = -1;
}

static void
launcher_relay_free(launcher_relay_t *r)
{
    if (r == NULL) {
        return;
    }
    launcher_relay_unlease(r);
    for (unsigned i = 0; i < r->count; i++) {
        launcher_relay_end(&r->streams[i]);
    }
    if (r->launcher >= 0) {
        close(r->launcher);
    }
    if (r->caller >= 0) {
        close(r->caller);
    }
    free(r);
}

/* Moves what @p s holds into @p fd, which poll found writable. A sink that
 * may block takes PIPE_BUF at most, which a writable pipe has room for.
 * Returns false once its reader has gone. */
static bool
launcher_relay_put(launcher_relay_stream_t *s, int fd)
{
    size_t n = s->len - s->off;
    if (n > PIPE_BUF && !launcher_fd_nonblocking(fd)) {
        n = PIPE_BUF;
    }
    ssize_t w = write(fd, s->buf + s->off, n);
    if (w < 0) {
        return errno == EAGAIN || errno == EINTR;
    }
    s->off += (size_t)w;
    if (s->off == s->len) {
        s->off = 0;
        s->len = 0;
    }
    return true;
}

/* Fills @p s from @p fd, the relay's own non-blocking end. Returns false at
 * EOF. */
static bool
launcher_relay_take(launcher_relay_stream_t *s, int fd)
{
    ssize_t n = read(fd, s->buf, sizeof(s->buf));
    if (n < 0) {
        return errno == EAGAIN || errno == EINTR;
    }
    s->len = (size_t)n;
    s->owed = s->owed > s->len ? s->owed - s->len : 0;
    return n > 0;
}

/* The child has exited: what it wrote is in its pipes, and is owed to the
 * ends before the line. */
static void
launcher_relay_exited(launcher_relay_t *r)
{
    r->exited = true;
    launcher_relay_unlease(r);
    for (unsigned i = 0; i < r->count; i++) {
        launcher_relay_stream_t *s = &r->streams[i];
        int pending = 0;
        if (s->pipe >= 0 && ioctl(s->pipe, FIONREAD, &pending) == 0) {
            s->owed = pending > 0 ? (size_t)pending : 0;
        }
    }
}

static void
launcher_relay_reply(launcher_relay_t *r)
{
    for (unsigned i = 0; i < r->count; i++) {
        if (r->streams[i].pipe >= 0 &&
            (r->streams[i].owed > 0 || r->streams[i].len > 0)) {
            return;
        }
    }
    if (r->line_len > 0) {
        ssize_t sent = send(r->caller, r->line, r->line_len, MSG_NOSIGNAL);
        (void)sent; /* A caller that has gone lost nothing it could read. */
    }
    close(r->caller);
    r->caller = -1;
}

static void
launcher_relay_stream_step(launcher_relay_stream_t *s, const struct pollfd *p)
{
    if (p->revents == 0) {
        return;
    }
    if (s->len > 0 ? !launcher_relay_put(s, s->end)
                   : !launcher_relay_take(s, s->pipe)) {
        launcher_relay_end(s);
    }
}

static void
launcher_relay_reply_step(launcher_relay_t *r, const struct pollfd *p)
{
    if (p->revents == 0) {
        return;
    }
    if (p->fd == r->caller) {
        /* The caller's EOF: a stop, passed on as the same half-close, so the
         * launcher's line still comes back for a caller that waits for it. */
        (void)shutdown(r->launcher, SHUT_WR);
        r->stopped = true;
        return;
    }
    char *at = r->line + r->line_len;
    ssize_t n = read(r->launcher, at, sizeof(r->line) - r->line_len);
    if (n > 0) {
        r->line_len += (size_t)n;
        return;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
        return;
    }
    close(r->launcher);
    r->launcher = -1;
    launcher_relay_exited(r);
}

static void *
launcher_relay_main(void *arg)
{
    velo_thread_set_name("velo-relay");
    launcher_relay_t *r = arg;
    for (;;) {
        if (r->exited && r->caller >= 0) {
            launcher_relay_reply(r);
        }
        struct pollfd pfds[5];
        launcher_relay_stream_t *of[5];
        nfds_t n = 0;
        if (r->launcher >= 0) {
            of[n] = NULL;
            pfds[n++] = (struct pollfd){r->launcher, POLLIN, 0};
            of[n] = NULL;
            pfds[n++] = (struct pollfd){r->stopped ? -1 : r->caller,
                                        LAUNCHER_HUP_EVENTS, 0};
        }
        for (unsigned i = 0; i < r->count; i++) {
            launcher_relay_stream_t *s = &r->streams[i];
            if (s->pipe < 0) {
                continue;
            }
            bool sending = s->len > 0;
            of[n] = s;
            pfds[n++] = (struct pollfd){sending ? s->end : s->pipe,
                                        sending ? POLLOUT : POLLIN, 0};
        }
        if (n == 0) {
            break;
        }
        if (poll(pfds, n, -1) < 0) {
            if (errno != EINTR) {
                poll(NULL, 0, 10); /* Out of kernel memory: do not spin. */
            }
            continue;
        }
        for (nfds_t i = 0; i < n; i++) {
            if (of[i] != NULL) {
                launcher_relay_stream_step(of[i], &pfds[i]);
            } else if (r->launcher >= 0) {
                launcher_relay_reply_step(r, &pfds[i]);
            }
        }
    }
    launcher_relay_free(r);
    return NULL;
}

/* Makes the spawn's relay when it has none yet. */
static int
launcher_relay_get(launcher_relay_t **relay)
{
    if (*relay == NULL) {
        *relay = calloc(1, sizeof(**relay));
        if (*relay == NULL) {
            return ENOMEM;
        }
        (*relay)->launcher = -1;
        (*relay)->caller = -1;
        (*relay)->lease = -1;
    }
    return 0;
}

/* The child's stdin is the pipe @p fd: held blocking until the child has
 * exited, so that its read of an empty pipe waits and sees no EAGAIN. While it
 * is held, this process's own reads of that pipe block too, and a later
 * non-blocking bind of it ends the lease early. A table full of leases, or a
 * description already non-blocking again, leaves the pipe shared non-blocking.
 */
static int
launcher_relay_lease(launcher_relay_t **relay, int fd, const struct stat *st)
{
    if (*relay != NULL && (*relay)->lease >= 0) {
        return 0;
    }
    bool nonblocking = launcher_fd_nonblocking(fd);
    int dup = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    if (dup < 0) {
        return errno;
    }
    launcher_lease_t *slot = NULL;
    pthread_mutex_lock(&g_lease_lock);
    for (int i = 0; i < LAUNCHER_LEASES; i++) {
        launcher_lease_t *l = &g_leases[i];
        if (l->count > 0 && l->dev == st->st_dev && l->ino == st->st_ino) {
            /* Another description of the pipe is not the one held. */
            if (!nonblocking) {
                l->count++;
                slot = l;
            }
            goto found;
        }
    }
    if (nonblocking) {
        for (int i = 0; i < LAUNCHER_LEASES; i++) {
            if (g_leases[i].count == 0) {
                if (velo_ipc_set_blocking(fd) == 0) {
                    slot = &g_leases[i];
                    slot->dev = st->st_dev;
                    slot->ino = st->st_ino;
                    slot->count = 1;
                }
                break;
            }
        }
    }
found:
    pthread_mutex_unlock(&g_lease_lock);
    if (slot == NULL) {
        close(dup);
        return 0;
    }
    int rc = launcher_relay_get(relay);
    if (rc != 0) {
        launcher_relay_t tmp = {
            .lease = dup, .lease_dev = st->st_dev, .lease_ino = st->st_ino};
        launcher_relay_unlease(&tmp);
        return rc;
    }
    (*relay)->lease = dup;
    (*relay)->lease_dev = st->st_dev;
    (*relay)->lease_ino = st->st_ino;
    return 0;
}

/* Gives output slot @p slot a pipe of the child's own, relayed to @p from. */
static int
launcher_relay_add(launcher_relay_t **relay, int slot, int from,
                   const struct stat *st, const int child[3], int *child_end)
{
    *child_end = -1;
    int made = launcher_relay_get(relay);
    if (made != 0) {
        return made;
    }
    launcher_relay_t *r = *relay;
    for (unsigned i = 0; i < r->count; i++) {
        const launcher_relay_stream_t *s = &r->streams[i];
        if (s->dev == st->st_dev && s->ino == st->st_ino) {
            /* 2>&1: one relay keeps the two streams in the child's order. */
            *child_end = fcntl(child[s->slot], F_DUPFD_CLOEXEC, 3);
            return *child_end >= 0 ? 0 : errno;
        }
    }
    int p[2];
    if (launcher_pipe(p) != 0) {
        return errno;
    }
    int end = fcntl(from, F_DUPFD_CLOEXEC, 3);
    if (end < 0) {
        int err = errno;
        launcher_close_all(p, 2);
        return err;
    }
    launcher_relay_stream_t *s = &r->streams[r->count++];
    memset(s, 0, sizeof(*s));
    s->slot = slot;
    s->end = end;
    s->pipe = p[0];
    s->dev = st->st_dev;
    s->ino = st->st_ino;
    velo_ipc_set_nonblocking(s->pipe);
    *child_end = p[1];
    return 0;
}

/* The caller's reply socket becomes the relay's: @p reply, the launcher's
 * peer, is kept here, and the caller gets a new one. */
static int
launcher_relay_wire(launcher_relay_t *r, int *reply)
{
    int sv[2];
    if (launcher_reply_pair(sv) != 0) {
        return errno;
    }
    r->launcher = *reply;
    r->caller = sv[1];
    velo_ipc_set_nonblocking(sv[0]);
    *reply = sv[0];
    return 0;
}

static int
launcher_relay_start(launcher_relay_t *r)
{
    /* No signal of the host's is the relay's to take. A write to an end whose
     * reader left still raises SIGPIPE on the process (macOS signals the
     * process, not the thread), as the host's own write there would:
     * velo_launcher_boot ignores it unless the host has a handler. */
    sigset_t all;
    sigset_t was;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &was);
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc == 0) {
        pthread_t thread;
        (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        rc = pthread_create(&thread, &attr, launcher_relay_main, r);
        pthread_attr_destroy(&attr);
    }
    pthread_sigmask(SIG_SETMASK, &was, NULL);
    return rc;
}

#endif /* LAUNCHER_RELAY */

/* What the launcher gets for slot @p slot: @p child_end goes to it, and @p mine
 * stays here for a captured stream. @p made says @p child_end is ours to close.
 * A pipe off Linux is relayed: @p relay is made at the first, and @p child
 * holds the slots before this one.
 */
static int
launcher_stream(int slot, unsigned capture, int inherit, const int child[3],
                launcher_relay_t **relay, int *child_end, int *mine, bool *made)
{
    *mine = -1;
    *made = false;
#if !defined(LAUNCHER_RELAY)
    (void)child;
    (void)relay;
#endif
    if ((capture & (1u << slot)) == 0) {
        *child_end = slot; /* SCM_RIGHTS dups it; never ours to close. */
        /* This process's own stream too, once a task's read has made it
         * non-blocking (velo_lang_file_bind_fd): shared as it is, it would
         * hand the program EAGAIN for its first read. */
#if defined(LAUNCHER_RELAY)
        struct stat in_st;
        int in_fd = inherit >= 0 ? inherit : slot;
        if (slot == VELO_LAUNCHER_SLOT_STDIN && fstat(in_fd, &in_st) == 0 &&
            S_ISFIFO(in_st.st_mode)) {
            int rc = launcher_relay_lease(relay, in_fd, &in_st);
            if (rc != 0) {
                return rc;
            }
        }
#endif
        int from = inherit;
        if (from < 0 && launcher_fd_nonblocking(slot)) {
            from = slot;
        }
        if (from >= 0) {
#if defined(LAUNCHER_RELAY)
            struct stat st;
            if (slot != VELO_LAUNCHER_SLOT_STDIN && fstat(from, &st) == 0 &&
                S_ISFIFO(st.st_mode)) {
                *made = true;
                return launcher_relay_add(relay, slot, from, &st, child,
                                          child_end);
            }
#endif
            *child_end = velo_ipc_blocking_view(from);
            *made = true;
            if (*child_end < 0 && inherit < 0) {
                /* No second open: the stream itself, non-blocking or not. */
                *child_end = slot;
                *made = false;
                return 0;
            }
            if (*child_end < 0) {
                /* No /proc in a chroot: ENOENT would name the program. */
                return errno == ENOENT ? ENOTSUP : errno;
            }
            return 0;
        }
        return 0;
    }
    int p[2];
    if (launcher_pipe(p) != 0) {
        return errno;
    }
    *child_end = slot == VELO_LAUNCHER_SLOT_STDIN ? p[0] : p[1];
    *mine = slot == VELO_LAUNCHER_SLOT_STDIN ? p[1] : p[0];
    velo_ipc_set_nonblocking(*mine);
    *made = true;
    return 0;
}

struct velo_launcher_dir {
    int fd;
};

int
velo_launcher_dir_open(const char *path, velo_launcher_dir_t **out)
{
    velo_session_path_t sp;
    bool named = path != NULL && path[0] != '\0';
    int err = 0;
    velo_error_code_t began =
        velo_session_path_begin(&sp, NULL, named ? path : ".", 0);
    if (began != VELO_SUCCESS) {
        err = began == VELO_ERROR_OUT_OF_MEMORY ? ENOMEM : ENAMETOOLONG;
    }
    int fd = err == 0 ? openat(sp.dirfd, sp.path,
                               LAUNCHER_CWD_FLAGS | O_DIRECTORY | O_CLOEXEC)
                      : -1;
    if (err == 0 && fd < 0) {
        err = errno;
    }
    velo_session_path_end(&sp);
    velo_launcher_dir_t *dir = err == 0 ? malloc(sizeof(*dir)) : NULL;
    if (err == 0 && dir == NULL) {
        err = ENOMEM;
    }
    if (err != 0) {
        if (fd >= 0) {
            close(fd);
        }
        return err;
    }
    dir->fd = fd;
    *out = dir;
    return 0;
}

void
velo_launcher_dir_close(velo_launcher_dir_t *dir)
{
    if (dir != NULL) {
        close(dir->fd);
        free(dir);
    }
}

int
velo_launcher_spawn_in(const char *argv, size_t argv_len, const char *env,
                       size_t env_len, const velo_launcher_dir_t *dir,
                       unsigned capture, const int inherit[3],
                       int out_fds[VELO_LAUNCHER_SLOTS])
{
    int cmd_fd = atomic_load(&g_cmd_fd);
    if (cmd_fd < 0) {
        return ECHILD;
    }
    if (argv_len == 0) {
        return EINVAL;
    }
    if (argv_len > VELO_LAUNCHER_MAX_ARGV_BYTES) {
        return E2BIG;
    }
    int checked = velo_launcher_env_check(argv, argv_len, env, env_len);
    if (checked != 0) {
        return checked;
    }
    size_t whole =
        argv_len + (env != NULL ? env_len + 2 * LAUNCHER_ENV_MARK_LEN : 0);
    size_t marks = 0;
    if ((capture & VELO_LAUNCHER_OWN_GROUP) != 0) {
        marks += LAUNCHER_GROUP_MARK_LEN;
    }
    if ((capture & VELO_LAUNCHER_IGNORE_INT) != 0) {
        marks += LAUNCHER_IGNORE_MARK_LEN;
    }
    if (whole + marks > LAUNCHER_MAX_REQUEST_BYTES) {
        return E2BIG;
    }
    int mine[VELO_LAUNCHER_SLOTS] = {-1, -1, -1, -1};
    int child[3] = {-1, -1, -1};
    int child_owned[3] = {-1, -1, -1};
    int reply[2] = {-1, -1};
    velo_launcher_dir_t *own_dir = NULL;
    int rc = 0;
    launcher_relay_t *relay = NULL;
    for (int i = 0; i < 3 && rc == 0; i++) {
        bool made = false;
        rc = launcher_stream(i, capture, inherit != NULL ? inherit[i] : -1,
                             child, &relay, &child[i], &mine[i], &made);
        if (rc == 0 && made) {
            child_owned[i] = child[i];
        }
    }
    if (rc == 0 && launcher_reply_pair(reply) != 0) {
        rc = errno;
    } else if (rc == 0) {
        velo_ipc_set_nonblocking(reply[0]);
        mine[VELO_LAUNCHER_SLOT_REPLY] = reply[0];
#if defined(LAUNCHER_RELAY)
        if (relay != NULL) {
            rc = launcher_relay_wire(relay, &mine[VELO_LAUNCHER_SLOT_REPLY]);
        }
#endif
        if (rc == 0 && dir == NULL) {
            rc = velo_launcher_dir_open(NULL, &own_dir);
            dir = own_dir;
        }
    }
    if (rc == 0) {
        int fds[LAUNCHER_MSG_FDS] = {reply[1], child[0], child[1], child[2],
                                     dir->fd};
        union {
            struct cmsghdr hdr;
            char space[CMSG_SPACE(sizeof(fds))];
        } ctl;
        memset(&ctl, 0, sizeof(ctl));
        struct iovec iov[7];
        int parts = 0; /* msg_iovlen is an int on macOS, a size_t on Linux. */
#if defined(LAUNCHER_FRAMED)
        uint32_t frame = (uint32_t)(whole + marks);
        iov[parts++] = (struct iovec){&frame, sizeof(frame)};
#endif
        if ((capture & VELO_LAUNCHER_OWN_GROUP) != 0) {
            iov[parts++] = (struct iovec){(void *)LAUNCHER_GROUP_MARK,
                                          LAUNCHER_GROUP_MARK_LEN};
        }
        if ((capture & VELO_LAUNCHER_IGNORE_INT) != 0) {
            iov[parts++] = (struct iovec){(void *)LAUNCHER_IGNORE_MARK,
                                          LAUNCHER_IGNORE_MARK_LEN};
        }
        if (env != NULL) {
            struct iovec mark = {(void *)LAUNCHER_ENV_MARK,
                                 LAUNCHER_ENV_MARK_LEN};
            iov[parts++] = mark;
            iov[parts++] = (struct iovec){(void *)env, env_len};
            iov[parts++] = mark;
        }
        iov[parts++] = (struct iovec){(void *)argv, argv_len};
        struct msghdr msg = {0};
        msg.msg_iov = iov;
        msg.msg_iovlen = parts;
        msg.msg_control = ctl.space;
        msg.msg_controllen = sizeof(ctl.space);
        struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(fds));
        memcpy(CMSG_DATA(c), fds, sizeof(fds));
        rc = launcher_send_request(cmd_fd, &msg);
    }
    if (mine[VELO_LAUNCHER_SLOT_REPLY] >= 0) {
        close(reply[1]);
    }
    velo_launcher_dir_close(own_dir);
    launcher_close_all(child_owned, 3);
#if defined(LAUNCHER_RELAY)
    if (rc == 0 && relay != NULL) {
        rc = launcher_relay_start(relay);
        if (rc == 0) {
            relay = NULL; /* The thread's now. */
        }
    }
    /* Its launcher end closing stops a child that started. */
    launcher_relay_free(relay);
#endif
    if (rc != 0) {
        launcher_close_all(mine, VELO_LAUNCHER_SLOTS);
        return rc;
    }
    memcpy(out_fds, mine, sizeof(mine));
    return 0;
}

void
velo_launcher_stop(void)
{
#if defined(LAUNCHER_FRAMED)
    /* Never closed under a sender still waiting for its ack: the number
     * could be reused while it reads. */
    pthread_mutex_lock(&g_send_lock);
#endif
    int cmd_fd = atomic_exchange(&g_cmd_fd, -1);
    if (cmd_fd >= 0) {
        close(cmd_fd);
    }
#if defined(LAUNCHER_FRAMED)
    pthread_mutex_unlock(&g_send_lock);
#endif
    if (cmd_fd < 0) {
        return;
    }
    while (waitpid(g_pid, NULL, 0) < 0 && errno == EINTR) {
    }
    g_pid = -1;
}

#endif /* !_WIN32 */
