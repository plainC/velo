/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon.c
 * @brief `velo --serve` (velo/apps/daemon.h, docs/daemon-design.md).
 *
 * One poll loop on one thread. The daemon must be single-threaded at every
 * fork, so it boots no engine, loads nothing and runs no user code; a check
 * counts its threads before each fork and refuses rather than fork a threaded
 * process. A child closes every descriptor of the daemon's before it runs: a
 * fork without exec keeps them all, close-on-exec or not.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* accept4 */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/apps/daemon.h"

#include <stdio.h>

#include "velo/text_out.h"

#if !defined(_WIN32)

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "velo/apps/daemon_internal.h"

/** Connections held at once; one more is accepted and closed. */
#define DAEMON_MAX_CONNS 256
/** How long a client has to send its HELLO and RUN. */
#define DAEMON_REQUEST_MS 5000
/** SIGTERM's head start over SIGKILL, as the launcher gives a child. */
#define DAEMON_GRACE_MS 2000
/** How often macOS's cage samples a run's footprint. */
#define DAEMON_FOOTPRINT_MS 2
/** How often a busy cgroup leaf is tried again. */
#define DAEMON_LEAF_RETRY_MS 100
/** Messages one connection may have handled per poll round. */
#define DAEMON_MSGS_PER_ROUND 64
/** Limits on a RUN's string counts. */
#define DAEMON_MAX_ARGS 4096u
#define DAEMON_MAX_ENV 65536u

/** Programs the cache holds front-ended; past it the least recently used
 *  one drains. */
#define DAEMON_CACHE_MAX 16
/** Program processes at once, draining ones included. */
#define DAEMON_PROCS 64
/** Largest RUN sent to a program process: one in flight fits its socket. */
#define DAEMON_PROC_RUN_MAX ((size_t)64 << 10)
/** The socket buffer of a program process's connection. */
#define DAEMON_PROC_SOCKBUF (256 << 10)

typedef enum {
    CONN_FREE = 0,
    CONN_HELLO,   /* waiting for HELLO */
    CONN_RUN,     /* waiting for RUN */
    CONN_QUEUED,  /* a valid RUN, waiting for a free child slot */
    CONN_PROGRAM, /* waiting on a program process: its READY, or STARTED */
    CONN_RUNNING, /* a child runs it */
} conn_phase_t;

typedef struct {
    conn_phase_t phase;
    int fd; /* -1 once the client has gone (a child may still run) */
    velo_daemon_inbox_t in;
    int64_t request_deadline;        /* ns; HELLO and RUN only */
    int64_t kill_at;                 /* ns; SIGKILL after a SIGTERM; 0 = none */
    bool caged_kill;                 /* the memory cage killed the run */
    char leaf[VELO_DAEMON_PATH_MAX]; /* its cgroup leaf (Linux); "" = none */
    pid_t pid;
    unsigned char *run; /* the RUN body */
    size_t run_len;
    int fds[VELO_DAEMON_RUN_FDS]; /* the RUN's descriptors; -1 when closed */
    uint32_t id;     /* the slot and a generation: a program process's
                        answers name it */
    bool counted;    /* holds one of the max_running slots */
    int proc;        /* the program process serving it; -1 = an
                        uncached run */
    bool sent;       /* its RUN went to that process */
    bool retried;    /* a program process died under it once */
    int pending_sig; /* forwarded once the run has started; 0 = none */
    uint64_t seq;    /* routing order */
} conn_t;

typedef enum {
    PROC_FREE = 0,
    PROC_BUILDING, /* running the front end */
    PROC_READY,    /* cached: serves runs */
    PROC_DRAINING, /* out of the cache: exits after its last run */
} proc_phase_t;

/* A program process and its key: the build is this daemon's (HELLO), the
 * request's directory (device, inode), the leading argv strings that decided
 * the front end (all of them while it builds, then the count its READY
 * gives) and the VELO_ environment (env_keyed), byte for byte. The process
 * itself compares the module graph's files before each run. */
typedef struct {
    proc_phase_t phase;
    pid_t pid; /* 0 once reaped */
    int fd;    /* -1 once closed */
    velo_daemon_inbox_t in;
    char leaf[VELO_DAEMON_PATH_MAX];
    bool caged_kill;
    dev_t cwd_dev;
    ino_t cwd_ino;
    uint32_t key_argc;
    unsigned char *key_argv; /* key_argc NUL-ended strings */
    size_t key_argv_len;
    uint32_t key_envc;
    unsigned char *key_env; /* key_envc NUL-ended strings (env_keyed) */
    size_t key_env_len;
    uint64_t used;          /* LRU tick */
    int64_t build_deadline; /* ns; killed if still building then */
    bool reaped;            /* its pid is free: never signal it */
    int out;                /* the connection whose RUN it holds; -1 = none */
    unsigned starts;        /* runs it started */
} proc_t;

static struct {
    velo_daemon_main_fn child_main;
    int listen_fd;
    int lock_fd;
    int sig_pipe[2];
    char sock_path[VELO_DAEMON_PATH_MAX];
    dev_t sock_dev;
    ino_t sock_ino;
    pid_t self;
    int running;
    int max_running;
    uint32_t memory_mb;
    int64_t build_ns;     /* how long a program process may front-end */
    bool watch_footprint; /* macOS: the cage is the poll loop's sampling */
    bool stopping;
    uint32_t gen;
    uint64_t tick;
    conn_t conns[DAEMON_MAX_CONNS];
    proc_t procs[DAEMON_PROCS];
} g_daemon;

static int64_t
now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void __attribute__((format(printf, 1, 2)))
say(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    velo_text_printf(stderr, "velo --serve: %s\n", line);
}

static void
on_signal(int sig)
{
    int saved = errno;
    unsigned char b = (unsigned char)sig;
    ssize_t n = write(g_daemon.sig_pipe[1], &b, 1);
    (void)n; /* a full pipe already holds the wakeup */
    errno = saved;
}

static void
set_flags(int fd, bool nonblock)
{
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (nonblock) {
        int fl = fcntl(fd, F_GETFL);
        if (fl >= 0) {
            (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        }
    }
}

/* Descriptors 0-2 open, so no socket or received descriptor lands there and
 * a child's dup2 onto them never closes one of its own. */
static void
ensure_std_fds(void)
{
    for (int fd = 0; fd < 3; fd++) {
        if (fcntl(fd, F_GETFD) < 0 && errno == EBADF) {
            (void)open("/dev/null", O_RDWR);
        }
    }
}

static void
close_run_fds(conn_t *c)
{
    for (int i = 0; i < VELO_DAEMON_RUN_FDS; i++) {
        if (c->fds[i] >= 0) {
            close(c->fds[i]);
            c->fds[i] = -1;
        }
    }
}

static void
conn_reset(conn_t *c)
{
    memset(c, 0, sizeof *c);
    c->fd = -1;
    c->proc = -1;
    for (int i = 0; i < VELO_DAEMON_RUN_FDS; i++) {
        c->fds[i] = -1;
    }
}

static void
conn_free(conn_t *c)
{
    if (c->fd >= 0) {
        close(c->fd);
    }
    if (c->counted) {
        g_daemon.running--;
    }
    close_run_fds(c);
    velo_daemon_inbox_destroy(&c->in);
    free(c->run);
    conn_reset(c);
}

/* Whether program process @p p has not died: not reaped here, and not a
 * zombie waiting to be. A stopped process is alive (macOS's waitid reports a
 * stop under WEXITED too, so the code is read, not just the pid). */
static bool
proc_alive(const proc_t *p)
{
    if (p->reaped || p->pid <= 0) {
        return false;
    }
    siginfo_t info;
    memset(&info, 0, sizeof info);
    if (waitid(P_PID, (id_t)p->pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0) {
        return false;
    }
    return info.si_pid == 0 ||
           (info.si_code != CLD_EXITED && info.si_code != CLD_KILLED &&
            info.si_code != CLD_DUMPED);
}

/* Whether run @p c's pid is still its own. An uncached run is this daemon's
 * child, reaped only in reap(). A cached run is its program process's child,
 * which reports its end without reaping it and reaps it at this daemon's
 * REAP; so while that process lives, the pid (and the group's id) cannot
 * have been reused. Once it has died (its zombie unreaped here) its runs were
 * orphaned and are not signalled. Left: the process dying between this check
 * and the signal, and the run's pid coming round in that instant. */
static bool
run_pid_held(const conn_t *c)
{
    return c->proc < 0 || proc_alive(&g_daemon.procs[c->proc]);
}

/* Sends @p sig to run @p c's group while that pid is surely still the run's. */
static void
run_signal(const conn_t *c, int sig)
{
    if (run_pid_held(c)) {
        velo_daemon_kill_group(c->pid, sig);
    }
}

/* The client has gone, or broke the protocol. A connection whose child runs,
 * or whose RUN a program process holds, is never freed here: the child is
 * stopped (SIGTERM, then SIGKILL after the grace) and its slot stays until
 * its status is in. */
static void
client_gone(conn_t *c)
{
    if (c->phase != CONN_RUNNING && !(c->phase == CONN_PROGRAM && c->sent)) {
        conn_free(c);
        return;
    }
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    if (c->phase == CONN_RUNNING && c->kill_at == 0) {
        run_signal(c, SIGTERM);
        c->kill_at = now_ns() + (int64_t)DAEMON_GRACE_MS * 1000000;
    }
}

/* Ends a connection with a reason the client prints. */
static void
conn_error(conn_t *c, const char *text)
{
    if (c->fd >= 0) {
        (void)velo_daemon_send(c->fd, VELO_DAEMON_MSG_ERROR, text, strlen(text),
                               NULL, 0);
    }
    client_gone(c);
}

/* The run has its status: the client is told, the leaf goes. */
static void
conn_finish(conn_t *c, int64_t code)
{
    bool caged = velo_daemon_cage_finish(c->leaf) || c->caged_kill;
    unsigned char body[VELO_DAEMON_EXIT_BODY];
    velo_daemon_put_i64(body, code);
    velo_daemon_put_u32(body + 8, caged ? VELO_DAEMON_EXIT_CAGED : 0u);
    velo_daemon_put_u32(body + 12, g_daemon.memory_mb);
    if (caged) {
        say("run %ld passed its memory cage (%u MiB)", (long)c->pid,
            (unsigned)g_daemon.memory_mb);
    }
    if (c->fd >= 0) {
        (void)velo_daemon_send(c->fd, VELO_DAEMON_MSG_EXIT, body, sizeof body,
                               NULL, 0);
    }
    conn_free(c);
}

/* The run has started (its pid is known): the client hears so, and a client
 * that left meanwhile, a signal it forwarded or a stop reaches it now. */
static void
conn_started(conn_t *c, pid_t pid)
{
    c->pid = pid;
    c->phase = CONN_RUNNING;
    close_run_fds(c);
    unsigned char body[4];
    velo_daemon_put_u32(body, (uint32_t)pid);
    if (c->fd >= 0 && !velo_daemon_send(c->fd, VELO_DAEMON_MSG_STARTED, body,
                                        sizeof body, NULL, 0)) {
        client_gone(c);
    }
    if (c->pending_sig != 0) {
        run_signal(c, c->pending_sig);
        c->pending_sig = 0;
    }
    if ((c->fd < 0 || g_daemon.stopping) && c->kill_at == 0) {
        run_signal(c, SIGTERM);
        c->kill_at = now_ns() + (int64_t)DAEMON_GRACE_MS * 1000000;
    }
}

/* Forks with every signal blocked: until the child has reset its
 * dispositions, its handler would write into the daemon's signal pipe and a
 * SIGTERM meant for the child would stop the daemon. 0 in the child. */
static pid_t
fork_blocked(int *fork_errno)
{
    (void)fflush(NULL);
    sigset_t all;
    sigset_t old;
    sigfillset(&all);
    (void)sigprocmask(SIG_SETMASK, &all, &old);
    pid_t pid = fork();
    if (pid == 0) {
        return 0;
    }
    *fork_errno = errno;
    (void)sigprocmask(SIG_SETMASK, &old, NULL);
    return pid;
}

/* ---- the child ---------------------------------------------------------- */

static void __attribute__((noreturn))
child_run(conn_t *mine)
{
    int argc;
    char **argv;
    velo_daemon_child_setup(mine->run, mine->fds, mine->leaf, g_daemon.self,
                            &argc, &argv);
    exit(g_daemon.child_main(argc, argv));
}

/* ---- the daemon --------------------------------------------------------- */

/* The uncached way: a child of the daemon's runs the whole main path. */
static void
start_child(conn_t *c)
{
    c->proc = -1;
    c->sent = false;
    int threads = velo_daemon_thread_count();
    if (threads != 1) {
        say("refusing to fork: %d threads", threads);
        conn_error(c, "the daemon is not single-threaded; refusing to fork");
        return;
    }
    if (!velo_daemon_cage_prepare(c->leaf, sizeof c->leaf)) {
        say("cannot make a cgroup leaf: %s", strerror(errno));
        conn_error(c, "the daemon could not make the run's memory cage");
        return;
    }
    int fork_errno = 0;
    pid_t pid = fork_blocked(&fork_errno);
    if (pid == 0) {
        child_run(c);
    }
    if (pid < 0) {
        (void)velo_daemon_cage_finish(c->leaf);
        c->leaf[0] = '\0';
        conn_error(c, strerror(fork_errno));
        return;
    }
    conn_started(c, pid);
}

/* ---- the program cache (docs/daemon-design.md, "The program cache") ----- */

/* The offset just past @p n NUL-ended strings from @p at (the body passed
 * run_body_ok, so each is there). */
static size_t
strings_end(const unsigned char *body, size_t at, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        at += strlen((const char *)body + at) + 1;
    }
    return at;
}

/* Whether a RUN may be a plain run, which only a program process can tell
 * (it parses the argv as velo does): the first argument not starting with a
 * dash names a .velo file, and no option before it names a mode, a log or a
 * root the cache does not keep apart. A false yes costs one fork; a false no
 * runs the request uncached. */
static bool
cache_candidate(const conn_t *c)
{
    static const char *const k_modes[] = {
        "--emit",    "--dump",    "--why",     "--check", "--debug",
        "--dap",     "--shell",   "--outline", "--slice", "--facts",
        "--uses",    "--callers", "--match",   "--ast",   "--include",
        "--link",    "--plugin",  "--file",    "--log",   "--syslog",
        "--stderr",  "--xcore",   "--version", "--help",  "--trace",
        "--decline", "--json",    "--in",      "--limit", "--count"};
    if (c->run_len > DAEMON_PROC_RUN_MAX) {
        return false;
    }
    uint32_t argc = velo_daemon_get_u32(c->run);
    size_t at = strings_end(c->run, VELO_DAEMON_RUN_FIXED, 1);
    for (uint32_t i = 1; i < argc; i++) {
        const char *a = (const char *)c->run + at;
        size_t n = strlen(a);
        at += n + 1;
        if (a[0] != '-') {
            return n > 5 && strcmp(a + n - 5, ".velo") == 0;
        }
        if (a[1] != '-' || strcmp(a, "--") == 0) {
            return false;
        }
        for (size_t k = 0; k < sizeof k_modes / sizeof k_modes[0]; k++) {
            if (strncmp(a, k_modes[k], strlen(k_modes[k])) == 0) {
                return false;
            }
        }
    }
    return false;
}

static int
proc_index(const proc_t *p)
{
    return (int)(p - g_daemon.procs);
}

static conn_t *
conn_by_id(uint32_t id)
{
    conn_t *c = &g_daemon.conns[id % DAEMON_MAX_CONNS];
    return c->phase != CONN_FREE && c->id == id ? c : NULL;
}

/* Whether environment string @p e is in a program process's key: every
 * VELO_ variable, which is every variable the front end and the main path
 * before the run read (VELO_ATTACH aside: no run sees it). The rest reaches
 * each run, not the front end: a per-invocation variable (a systemd scope's
 * INVOCATION_ID) must not defeat the cache. */
static bool
env_keyed(const char *e)
{
    return strncmp(e, "VELO_", 5) == 0 && strncmp(e, "VELO_ATTACH=", 12) != 0;
}

/* The keyed environment of RUN body @p run (its env strings from @p at)
 * equals @p key (@p keyc strings, @p key_len bytes). */
static bool
env_key_equal(const unsigned char *run, size_t at, uint32_t envc,
              const unsigned char *key, size_t key_len, uint32_t keyc)
{
    size_t k = 0;
    uint32_t seen = 0;
    for (uint32_t i = 0; i < envc; i++) {
        const char *e = (const char *)run + at;
        size_t n = strlen(e) + 1;
        at += n;
        if (!env_keyed(e)) {
            continue;
        }
        if (++seen > keyc || n > key_len - k || memcmp(key + k, e, n) != 0) {
            return false;
        }
        k += n;
    }
    return seen == keyc && k == key_len;
}

/* Whether request @p c is the one @p p front-ended: same directory, same
 * keyed environment, and the argv strings that decided the front end. */
static bool
proc_matches(const proc_t *p, const conn_t *c, const struct stat *cwd)
{
    if ((p->phase != PROC_BUILDING && p->phase != PROC_READY) ||
        p->cwd_dev != cwd->st_dev || p->cwd_ino != cwd->st_ino) {
        return false;
    }
    uint32_t argc = velo_daemon_get_u32(c->run);
    uint32_t envc = velo_daemon_get_u32(c->run + 4);
    if (p->phase == PROC_BUILDING ? argc != p->key_argc : argc < p->key_argc) {
        return false;
    }
    size_t a0 = VELO_DAEMON_RUN_FIXED;
    size_t a1 = strings_end(c->run, a0, p->key_argc);
    size_t e0 = strings_end(c->run, a1, argc - p->key_argc);
    return a1 - a0 == p->key_argv_len &&
           memcmp(c->run + a0, p->key_argv, p->key_argv_len) == 0 &&
           env_key_equal(c->run, e0, envc, p->key_env, p->key_env_len,
                         p->key_envc);
}

/* Puts the connections waiting on @p p back in the queue (a connection
 * whose client has gone is dropped). A RUN already sent stays bound unless
 * @p sent_too (the process is dead): the process may still start it, and
 * its STARTED, STALE or ERROR, or its death, settles it. */
static void
proc_requeue(proc_t *p, bool sent_too)
{
    int idx = proc_index(p);
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        conn_t *c = &g_daemon.conns[i];
        if (c->phase != CONN_PROGRAM || c->proc != idx ||
            (c->sent && !sent_too)) {
            continue;
        }
        if (c->leaf[0] != '\0') {
            (void)velo_daemon_cage_finish(c->leaf);
            c->leaf[0] = '\0';
        }
        c->proc = -1;
        c->sent = false;
        c->phase = CONN_QUEUED;
        if (g_daemon.stopping) {
            conn_error(c, "the daemon is stopping");
        } else if (c->fd < 0) {
            conn_free(c);
        }
    }
    if (sent_too) {
        p->out = -1;
    }
}

/* Takes @p p out of the cache: it exits after its last run. */
static void
proc_drain(proc_t *p)
{
    if (p->phase == PROC_READY && p->fd >= 0 &&
        !velo_daemon_send(p->fd, VELO_DAEMON_PMSG_DRAIN, NULL, 0, NULL, 0) &&
        !p->reaped) {
        velo_daemon_kill_group(p->pid, SIGKILL);
    }
    p->phase = PROC_DRAINING;
    proc_requeue(p, false);
}

/* A program process that broke the protocol is killed (its runs with it). */
static void
proc_kill(proc_t *p, const char *why)
{
    say("program process %ld: %s; killed", (long)p->pid, why);
    if (p->pid > 0 && !p->reaped) {
        (void)kill(p->pid, SIGKILL);
    }
    p->phase = PROC_DRAINING;
    proc_requeue(p, false);
}

/* Sends @p p the oldest RUN waiting on it, when it is ready and holds none:
 * one in flight at a time, which its socket always has room for. */
static void
proc_pump(proc_t *p)
{
    while (p->phase == PROC_READY && p->out < 0 && p->fd >= 0) {
        int idx = proc_index(p);
        conn_t *next = NULL;
        for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
            conn_t *c = &g_daemon.conns[i];
            if (c->phase == CONN_PROGRAM && c->proc == idx && !c->sent &&
                (next == NULL || c->seq < next->seq)) {
                next = c;
            }
        }
        if (next == NULL) {
            return;
        }
        if (!velo_daemon_cage_prepare(next->leaf, sizeof next->leaf)) {
            say("cannot make a cgroup leaf: %s", strerror(errno));
            conn_error(next, "the daemon could not make the run's memory cage");
            continue;
        }
        size_t leaf_len = strlen(next->leaf) + 1;
        size_t len = 4 + leaf_len + next->run_len;
        unsigned char *msg = malloc(len);
        if (msg == NULL) {
            (void)velo_daemon_cage_finish(next->leaf);
            next->leaf[0] = '\0';
            conn_error(next, "out of memory");
            continue;
        }
        velo_daemon_put_u32(msg, next->id);
        memcpy(msg + 4, next->leaf, leaf_len);
        memcpy(msg + 4 + leaf_len, next->run, next->run_len);
        bool sent = velo_daemon_send(p->fd, VELO_DAEMON_PMSG_RUN, msg, len,
                                     next->fds, VELO_DAEMON_RUN_FDS);
        free(msg);
        if (!sent) {
            proc_kill(p, "its socket refused a run");
            return;
        }
        next->sent = true;
        p->out = (int)(next - g_daemon.conns);
    }
}

/* Forks a program process for request @p c into @p p; false when it cannot
 * (the request then runs uncached). */
static bool
proc_spawn(proc_t *p, conn_t *c, const struct stat *cwd)
{
    uint32_t argc = velo_daemon_get_u32(c->run);
    uint32_t envc = velo_daemon_get_u32(c->run + 4);
    size_t a0 = VELO_DAEMON_RUN_FIXED;
    size_t a1 = strings_end(c->run, a0, argc);
    memset(p, 0, sizeof *p);
    p->fd = -1;
    p->out = -1;
    p->key_argv = malloc(a1 - a0);
    p->key_env = malloc(c->run_len - a1 + 1);
    int sv[2] = {-1, -1};
    if (p->key_argv == NULL || p->key_env == NULL ||
        velo_daemon_thread_count() != 1 ||
        socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        goto fail;
    }
    set_flags(sv[0], true);
    set_flags(sv[1], false);
    int buf = DAEMON_PROC_SOCKBUF;
    (void)setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &buf, sizeof buf);
    (void)setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
    if (!velo_daemon_cage_prepare(p->leaf, sizeof p->leaf)) {
        say("cannot make a cgroup leaf: %s", strerror(errno));
        goto fail;
    }
    int fork_errno = 0;
    pid_t pid = fork_blocked(&fork_errno);
    if (pid == 0) {
        int pargc;
        char **pargv;
        velo_daemon_program_start(c->run, c->fds, p->leaf, sv[1], g_daemon.self,
                                  &pargc, &pargv);
        exit(g_daemon.child_main(pargc, pargv));
    }
    if (pid < 0) {
        (void)velo_daemon_cage_finish(p->leaf);
        goto fail;
    }
    close(sv[1]);
    memcpy(p->key_argv, c->run + a0, a1 - a0);
    p->key_argv_len = a1 - a0;
    p->key_argc = argc;
    size_t at = a1;
    for (uint32_t i = 0; i < envc; i++) {
        const char *e = (const char *)c->run + at;
        size_t n = strlen(e) + 1;
        at += n;
        if (env_keyed(e)) {
            memcpy(p->key_env + p->key_env_len, e, n);
            p->key_env_len += n;
            p->key_envc++;
        }
    }
    p->cwd_dev = cwd->st_dev;
    p->cwd_ino = cwd->st_ino;
    p->pid = pid;
    p->fd = sv[0];
    p->phase = PROC_BUILDING;
    p->build_deadline = now_ns() + g_daemon.build_ns;
    say("program process %ld started", (long)pid);
    return true;
fail:
    if (sv[0] >= 0) {
        close(sv[0]);
        close(sv[1]);
    }
    free(p->key_argv);
    free(p->key_env);
    memset(p, 0, sizeof *p);
    return false;
}

/* The program process for request @p c: the cached one it matches, else a
 * new one (the least recently used drains when the cache is full). NULL when
 * the request runs uncached. */
static proc_t *
proc_for(conn_t *c)
{
    struct stat cwd;
    if (fstat(c->fds[VELO_DAEMON_FD_CWD], &cwd) != 0) {
        return NULL;
    }
    int cached = 0;
    proc_t *lru = NULL;
    proc_t *free_slot = NULL;
    for (int i = 0; i < DAEMON_PROCS; i++) {
        proc_t *p = &g_daemon.procs[i];
        if (proc_matches(p, c, &cwd)) {
            return p;
        }
        if (p->phase == PROC_BUILDING || p->phase == PROC_READY) {
            cached++;
        }
        if (p->phase == PROC_READY && (lru == NULL || p->used < lru->used)) {
            lru = p;
        }
        if (p->phase == PROC_FREE && free_slot == NULL) {
            free_slot = p;
        }
    }
    if (cached >= DAEMON_CACHE_MAX) {
        if (lru == NULL) {
            return NULL;
        }
        say("program process %ld: least recently used; drained",
            (long)lru->pid);
        proc_drain(lru);
    }
    if (free_slot == NULL || !proc_spawn(free_slot, c, &cwd)) {
        return NULL;
    }
    return free_slot;
}

/* Starts a queued request: through the cache when it may be a plain run,
 * else (or when the cache cannot take it) uncached. */
static void
route(conn_t *c)
{
    if (!c->counted) {
        c->counted = true;
        g_daemon.running++;
    }
    proc_t *p = !c->retried && cache_candidate(c) ? proc_for(c) : NULL;
    if (p == NULL) {
        start_child(c);
        return;
    }
    c->phase = CONN_PROGRAM;
    c->proc = proc_index(p);
    c->sent = false;
    c->seq = ++g_daemon.tick;
    p->used = g_daemon.tick;
    proc_pump(p);
}

static void
start_queued(void)
{
    /* Requests a program process gave back hold their slot already. */
    for (int i = 0; i < DAEMON_MAX_CONNS && !g_daemon.stopping; i++) {
        conn_t *c = &g_daemon.conns[i];
        if (c->phase == CONN_QUEUED &&
            (c->counted || g_daemon.running < g_daemon.max_running)) {
            route(c);
        }
    }
}

/* One message from program process @p p. */
static void
proc_message(proc_t *p, int type, const unsigned char *body, size_t len)
{
    int idx = proc_index(p);
    conn_t *c = len >= 4 ? conn_by_id(velo_daemon_get_u32(body)) : NULL;
    bool held = c != NULL && c->phase == CONN_PROGRAM && c->proc == idx &&
                c->sent && p->out == (int)(c - g_daemon.conns);
    switch (type) {
    case VELO_DAEMON_PMSG_READY: {
        uint32_t k = len == 4 ? velo_daemon_get_u32(body) : 0;
        if (p->phase != PROC_BUILDING || k < 2 || k > p->key_argc) {
            proc_kill(p, "a malformed READY");
            return;
        }
        p->key_argv_len = strings_end(p->key_argv, 0, k);
        p->key_argc = k;
        p->phase = PROC_READY;
        if (g_daemon.stopping) {
            proc_drain(p);
        }
        break;
    }
    case VELO_DAEMON_PMSG_STARTED: {
        pid_t pid = len == 8 ? (pid_t)velo_daemon_get_u32(body + 4) : 0;
        /* Never a pid whose signal would reach a group or this daemon. */
        if (pid <= 1 || pid == g_daemon.self || pid == p->pid) {
            proc_kill(p, "a malformed STARTED");
            return;
        }
        if (!held) {
            /* Its connection is gone (a stop): so is the run. */
            if (proc_alive(p)) {
                velo_daemon_kill_group(pid, SIGKILL);
            }
        } else {
            conn_started(c, pid);
        }
        p->out = -1;
        p->starts++;
        break;
    }
    case VELO_DAEMON_PMSG_EXIT:
        if (len != 12) {
            proc_kill(p, "a malformed EXIT");
            return;
        }
        if (c != NULL && c->phase == CONN_RUNNING && c->proc == idx) {
            conn_finish(c, velo_daemon_get_i64(body + 4));
        }
        /* Nothing signals that run from here on: its pid may go. */
        if (!p->reaped &&
            !velo_daemon_send(p->fd, VELO_DAEMON_PMSG_REAP, body, 4, NULL, 0)) {
            proc_kill(p, "its socket took no REAP");
            return;
        }
        break;
    case VELO_DAEMON_PMSG_STALE:
    case VELO_DAEMON_PMSG_ERROR:
        if (!held) {
            proc_kill(p, "an answer for no run it holds");
            return;
        }
        p->out = -1;
        if (type == VELO_DAEMON_PMSG_ERROR) {
            char text[260];
            size_t n = len - 4 < sizeof text - 1 ? len - 4 : sizeof text - 1;
            memcpy(text, body + 4, n);
            text[n] = '\0';
            (void)velo_daemon_cage_finish(c->leaf);
            c->leaf[0] = '\0';
            c->sent = false;
            c->proc = -1;
            conn_error(c, text);
        } else {
            say("program process %ld: a file of its program changed; "
                "dropped",
                (long)p->pid);
            (void)velo_daemon_cage_finish(c->leaf);
            c->leaf[0] = '\0';
            c->sent = false;
            c->proc = -1;
            c->phase = CONN_QUEUED;
            /* Stale before its first run: the files change faster than a
             * front end, so this request runs uncached. */
            c->retried = c->retried || p->starts == 0;
            if (g_daemon.stopping) {
                conn_error(c, "the daemon is stopping");
            }
        }
        p->phase = PROC_DRAINING;
        proc_requeue(p, false);
        return;
    default:
        proc_kill(p, "an unknown message");
        return;
    }
    proc_pump(p);
}

static void
proc_close(proc_t *p)
{
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
}

static void
proc_readable(proc_t *p)
{
    for (int round = 0; round < DAEMON_MSGS_PER_ROUND && p->fd >= 0; round++) {
        velo_daemon_read_t r = velo_daemon_inbox_read(p->fd, &p->in);
        if (r == VELO_DAEMON_READ_AGAIN) {
            return;
        }
        if (r != VELO_DAEMON_READ_READY) {
            proc_close(p);
            return;
        }
        if (p->in.nfds != 0 || p->in.overflow) {
            proc_kill(p, "it sent descriptors");
            proc_close(p);
            return;
        }
        int type;
        const unsigned char *body;
        size_t len;
        while (p->fd >= 0 &&
               velo_daemon_inbox_take(&p->in, &type, &body, &len)) {
            proc_message(p, type, body, len);
            velo_daemon_inbox_drop(&p->in);
        }
    }
}

/* Program process @p p has been reaped. Its last answers are read first; a
 * request it held but had not started goes back in the queue, once (a
 * request whose program process died before READY runs uncached), and a run
 * it had started is lost with it. */
static void
proc_dead(proc_t *p)
{
    p->reaped = true;
    if (p->fd >= 0) {
        set_flags(p->fd, true);
        proc_readable(p);
    }
    bool caged = velo_daemon_cage_finish(p->leaf) || p->caged_kill;
    if (caged) {
        say("program process %ld passed its memory cage (%u MiB)", (long)p->pid,
            (unsigned)g_daemon.memory_mb);
    }
    int idx = proc_index(p);
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        conn_t *c = &g_daemon.conns[i];
        if (c->proc != idx) {
            continue;
        }
        if (c->phase == CONN_RUNNING) {
            /* Not signalled: its pid was the dead process's to reap. */
            static const char k_lost[] = "the program process of this run died";
            (void)velo_daemon_cage_finish(c->leaf);
            if (c->fd >= 0) {
                (void)velo_daemon_send(c->fd, VELO_DAEMON_MSG_ERROR, k_lost,
                                       sizeof k_lost - 1, NULL, 0);
            }
            conn_free(c);
        } else if (c->phase == CONN_PROGRAM) {
            c->retried =
                c->retried || p->phase == PROC_BUILDING || caged || c->sent;
        }
    }
    proc_requeue(p, true);
    proc_close(p);
    velo_daemon_inbox_destroy(&p->in);
    free(p->key_argv);
    free(p->key_env);
    memset(p, 0, sizeof *p);
    p->fd = -1;
    p->out = -1;
}

/* A RUN body: argc >= 1 strings, then envc, nothing after. */
static bool
run_body_ok(const unsigned char *body, size_t len)
{
    if (len < VELO_DAEMON_RUN_FIXED) {
        return false;
    }
    uint32_t argc = velo_daemon_get_u32(body);
    uint32_t envc = velo_daemon_get_u32(body + 4);
    if (argc < 1 || argc > DAEMON_MAX_ARGS || envc > DAEMON_MAX_ENV) {
        return false;
    }
    size_t at = VELO_DAEMON_RUN_FIXED;
    for (uint64_t i = 0; i < (uint64_t)argc + envc; i++) {
        const void *nul = memchr(body + at, '\0', len - at);
        if (nul == NULL) {
            return false;
        }
        at = (size_t)((const unsigned char *)nul - body) + 1;
    }
    return at == len;
}

static bool
take_run(conn_t *c, const unsigned char *body, size_t len)
{
    if (c->in.nfds != VELO_DAEMON_RUN_FDS || c->in.overflow) {
        conn_error(c, "a RUN must carry exactly four descriptors");
        return false;
    }
    struct stat st;
    if (fstat(c->in.fds[VELO_DAEMON_FD_CWD], &st) != 0 ||
        !S_ISDIR(st.st_mode)) {
        conn_error(c, "the RUN's cwd is not a directory");
        return false;
    }
    if (!run_body_ok(body, len)) {
        conn_error(c, "a malformed RUN");
        return false;
    }
    /* A soft limit the daemon may not set (unlimited included) is refused
     * rather than run under a limit the client does not have. The child
     * lowers every other one to the client's (child_rlimits). */
    for (size_t i = 0; i < VELO_DAEMON_RLIMITS; i++) {
        struct rlimit mine;
        uint64_t soft = velo_daemon_get_u64(body + 12 + i * 16);
        if (getrlimit(velo_daemon_rlimits[i], &mine) == 0 &&
            mine.rlim_max != RLIM_INFINITY && soft > (uint64_t)mine.rlim_max) {
            conn_error(c, "a resource limit of the client's is above the "
                          "daemon's hard limit; start the daemon with the "
                          "same limits");
            return false;
        }
        /* glibc sizes a thread's default stack from RLIMIT_STACK once, at
         * process start, and the main thread's room is fixed then too: a
         * child cannot take the client's, so a different one is refused. */
        if (velo_daemon_rlimits[i] == RLIMIT_STACK &&
            getrlimit(RLIMIT_STACK, &mine) == 0 &&
            soft != (uint64_t)mine.rlim_cur) {
            conn_error(c, "the client's stack limit differs from the "
                          "daemon's; start the daemon with the same "
                          "'ulimit -s'");
            return false;
        }
    }
    c->run = malloc(len);
    if (c->run == NULL) {
        conn_error(c, "out of memory");
        return false;
    }
    memcpy(c->run, body, len);
    c->run_len = len;
    for (int i = 0; i < VELO_DAEMON_RUN_FDS; i++) {
        c->fds[i] = c->in.fds[i];
    }
    c->in.nfds = 0;
    c->phase = CONN_QUEUED;
    c->request_deadline = 0;
    return true;
}

static bool
forwarded(int sig)
{
    return sig == SIGINT || sig == SIGTERM || sig == SIGHUP || sig == SIGQUIT;
}

/* One whole message on @p c; false when it ended the connection. */
static bool
conn_message(conn_t *c, int type, const unsigned char *body, size_t len)
{
    if (c->phase != CONN_RUN && (c->in.nfds != 0 || c->in.overflow)) {
        for (int i = 0; i < c->in.nfds; i++) {
            close(c->in.fds[i]);
        }
        c->in.nfds = 0;
        conn_error(c, "descriptors arrived outside a RUN");
        return false;
    }
    switch (c->phase) {
    case CONN_HELLO: {
        if (type != VELO_DAEMON_MSG_HELLO || len < VELO_DAEMON_HELLO_HEAD) {
            conn_error(c, "expected HELLO");
            return false;
        }
        const char *mine = velo_daemon_identity();
        size_t mlen = strlen(mine);
        unsigned char reply[VELO_DAEMON_HELLO_HEAD + 160];
        velo_daemon_put_u32(reply, VELO_DAEMON_PROTOCOL);
        /* The client learns whether its run will be caged before it sends
         * one: a ladder that relies on the cage can refuse an uncaged daemon
         * (--attach-caged). */
        velo_daemon_put_u32(
            reply + 4, velo_daemon_cage_on() ? VELO_DAEMON_HELLO_CAGED : 0u);
        velo_daemon_put_u32(reply + 8, g_daemon.memory_mb);
        /* the NUL is not sent */
        memcpy(reply + VELO_DAEMON_HELLO_HEAD, mine, mlen + 1);
        bool same = velo_daemon_get_u32(body) == VELO_DAEMON_PROTOCOL &&
                    len - VELO_DAEMON_HELLO_HEAD == mlen &&
                    memcmp(body + VELO_DAEMON_HELLO_HEAD, mine, mlen) == 0;
        /* The client compares and says what differs. */
        if (!velo_daemon_send(c->fd, VELO_DAEMON_MSG_HELLO, reply,
                              VELO_DAEMON_HELLO_HEAD + mlen, NULL, 0) ||
            !same) {
            conn_free(c);
            return false;
        }
        c->phase = CONN_RUN;
        return true;
    }
    case CONN_RUN:
        if (type != VELO_DAEMON_MSG_RUN) {
            conn_error(c, "expected RUN");
            return false;
        }
        return take_run(c, body, len);
    case CONN_QUEUED:
    case CONN_PROGRAM:
    case CONN_RUNNING: {
        if (type != VELO_DAEMON_MSG_SIGNAL || len != 4) {
            return true; /* nothing else is the client's to send now */
        }
        int sig = (int)velo_daemon_get_u32(body);
        if (!forwarded(sig)) {
            return true;
        }
        if (c->phase == CONN_RUNNING) {
            run_signal(c, sig);
            return true;
        }
        if (c->phase == CONN_PROGRAM && c->sent) {
            /* Its program process may be starting it: delivered once it
             * has. */
            c->pending_sig = sig;
            return true;
        }
        /* Stopped before it started: it dies of the signal, unrun. */
        unsigned char st[VELO_DAEMON_EXIT_BODY];
        velo_daemon_put_i64(st, -(int64_t)sig);
        velo_daemon_put_u32(st + 8, 0u);
        velo_daemon_put_u32(st + 12, g_daemon.memory_mb);
        (void)velo_daemon_send(c->fd, VELO_DAEMON_MSG_EXIT, st, sizeof st, NULL,
                               0);
        conn_free(c);
        return false;
    }
    case CONN_FREE:
    default:
        return false;
    }
}

static void
conn_readable(conn_t *c)
{
    /* A bounded share of one poll round: a client streaming messages waits
     * for the next round rather than starving the others. */
    for (int round = 0; round < DAEMON_MSGS_PER_ROUND; round++) {
        velo_daemon_read_t r = velo_daemon_inbox_read(c->fd, &c->in);
        if (r == VELO_DAEMON_READ_AGAIN) {
            return;
        }
        if (r != VELO_DAEMON_READ_READY) {
            client_gone(c);
            return;
        }
        int type;
        const unsigned char *body;
        size_t len;
        while (velo_daemon_inbox_take(&c->in, &type, &body, &len)) {
            if (!conn_message(c, type, body, len)) {
                return;
            }
            velo_daemon_inbox_drop(&c->in);
        }
    }
}

static void
accept_all(void)
{
    for (;;) {
#if defined(__linux__)
        int fd = accept4(g_daemon.listen_fd, NULL, NULL,
                         SOCK_CLOEXEC | SOCK_NONBLOCK);
#else
        int fd = accept(g_daemon.listen_fd, NULL, NULL);
#endif
        if (fd < 0) {
            return;
        }
        set_flags(fd, true);
        uid_t uid = (uid_t)-1;
        if (!velo_daemon_peer_uid(fd, &uid) || uid != geteuid()) {
            say("refused a connection from uid %ld", (long)uid);
            close(fd);
            continue;
        }
        conn_t *slot = NULL;
        for (int i = 0; i < DAEMON_MAX_CONNS && slot == NULL; i++) {
            if (g_daemon.conns[i].phase == CONN_FREE) {
                slot = &g_daemon.conns[i];
            }
        }
        if (slot == NULL) {
            close(fd);
            continue;
        }
        slot->phase = CONN_HELLO;
        slot->fd = fd;
        slot->id = (uint32_t)(slot - g_daemon.conns) +
                   DAEMON_MAX_CONNS * (++g_daemon.gen % 0xffffffu);
        slot->request_deadline =
            now_ns() + (int64_t)DAEMON_REQUEST_MS * 1000000;
    }
}

static int
procs_live(void)
{
    int n = 0;
    for (int i = 0; i < DAEMON_PROCS; i++) {
        n += g_daemon.procs[i].phase != PROC_FREE;
    }
    return n;
}

static bool
procs_building(void)
{
    for (int i = 0; i < DAEMON_PROCS; i++) {
        if (g_daemon.procs[i].phase == PROC_BUILDING) {
            return true;
        }
    }
    return false;
}

static void
reap(void)
{
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        bool found = false;
        for (int i = 0; i < DAEMON_MAX_CONNS && !found; i++) {
            conn_t *c = &g_daemon.conns[i];
            if (c->phase == CONN_RUNNING && c->proc < 0 && c->pid == pid) {
                found = true;
                conn_finish(c, WIFEXITED(status) ? WEXITSTATUS(status)
                               : WIFSIGNALED(status)
                                   ? -(int64_t)WTERMSIG(status)
                                   : 1);
            }
        }
        for (int i = 0; i < DAEMON_PROCS && !found; i++) {
            proc_t *p = &g_daemon.procs[i];
            if (p->phase != PROC_FREE && p->pid == pid) {
                found = true;
                proc_dead(p);
            }
        }
    }
}

/* Removes the socket file only while it is still the one this daemon bound. */
static void
unlink_socket(void)
{
    struct stat st;
    if (g_daemon.sock_path[0] != '\0' && lstat(g_daemon.sock_path, &st) == 0 &&
        S_ISSOCK(st.st_mode) && st.st_dev == g_daemon.sock_dev &&
        st.st_ino == g_daemon.sock_ino) {
        (void)unlink(g_daemon.sock_path);
    }
    g_daemon.sock_path[0] = '\0';
}

static void
begin_stop(void)
{
    if (g_daemon.stopping) {
        return;
    }
    g_daemon.stopping = true;
    close(g_daemon.listen_fd);
    g_daemon.listen_fd = -1;
    unlink_socket();
    int64_t at = now_ns() + (int64_t)DAEMON_GRACE_MS * 1000000;
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        conn_t *c = &g_daemon.conns[i];
        if (c->phase == CONN_RUNNING) {
            run_signal(c, SIGTERM);
            c->kill_at = at;
        } else if (c->phase != CONN_FREE) {
            /* A RUN a program process holds is stopped once it starts. */
            conn_error(c, "the daemon is stopping");
        }
    }
    /* A program process exits after its last run; one still building has
     * none. */
    for (int i = 0; i < DAEMON_PROCS; i++) {
        proc_t *p = &g_daemon.procs[i];
        if (p->phase == PROC_READY) {
            proc_drain(p);
        } else if (p->phase == PROC_BUILDING) {
            proc_kill(p, "the daemon is stopping");
        }
    }
}

static void
check_deadlines(int64_t now)
{
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        conn_t *c = &g_daemon.conns[i];
        if ((c->phase == CONN_HELLO || c->phase == CONN_RUN) &&
            now >= c->request_deadline) {
            conn_error(c, "no request within the deadline");
        } else if (c->phase == CONN_RUNNING && c->kill_at != 0 &&
                   now >= c->kill_at) {
            run_signal(c, SIGKILL);
            c->kill_at = 0;
        }
    }
    /* A front end that never ends (a module that is a FIFO, say) loses its
     * program process; its requests run uncached, as they would directly. */
    for (int i = 0; i < DAEMON_PROCS; i++) {
        proc_t *p = &g_daemon.procs[i];
        if (p->phase == PROC_BUILDING && p->pid > 0 &&
            now >= p->build_deadline) {
            for (int j = 0; j < DAEMON_MAX_CONNS; j++) {
                if (g_daemon.conns[j].proc == i) {
                    g_daemon.conns[j].retried = true;
                }
            }
            proc_kill(p, "its front end passed --serve-front-end-deadline-ms");
        }
    }
}

/* macOS's cage: a run whose group and descendants passed the limit is killed
 * (velo_daemon_cage_over kills them; kill_group is a belt for a member that
 * joined the group after the count). */
static void
watch_footprints(void)
{
    if (!g_daemon.watch_footprint) {
        return;
    }
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        conn_t *c = &g_daemon.conns[i];
        if (c->phase == CONN_RUNNING && !c->caged_kill && run_pid_held(c) &&
            velo_daemon_cage_over(c->pid)) {
            velo_daemon_kill_group(c->pid, SIGKILL);
            c->caged_kill = true;
        }
    }
    /* A program process alone, while its front end runs: once ready it only
     * forks, and its runs lead groups of their own, counted above. */
    for (int i = 0; i < DAEMON_PROCS; i++) {
        proc_t *p = &g_daemon.procs[i];
        if (p->phase == PROC_BUILDING && p->pid > 0 && !p->caged_kill &&
            velo_daemon_cage_process_over(p->pid)) {
            p->caged_kill = true;
        }
    }
}

static int
poll_timeout_ms(int64_t now)
{
    int64_t next = INT64_MAX;
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        const conn_t *c = &g_daemon.conns[i];
        if ((c->phase == CONN_HELLO || c->phase == CONN_RUN) &&
            c->request_deadline < next) {
            next = c->request_deadline;
        }
        if (c->phase == CONN_RUNNING && c->kill_at != 0 && c->kill_at < next) {
            next = c->kill_at;
        }
    }
    for (int i = 0; i < DAEMON_PROCS; i++) {
        const proc_t *p = &g_daemon.procs[i];
        if (p->phase == PROC_BUILDING && p->pid > 0 &&
            p->build_deadline < next) {
            next = p->build_deadline;
        }
    }
    /* macOS's cage samples each run's footprint; a leaf still busy is
     * retried. */
    int64_t tick = 0;
    if ((g_daemon.running > 0 || procs_building()) &&
        g_daemon.watch_footprint) {
        tick = DAEMON_FOOTPRINT_MS;
    } else if (velo_daemon_cage_pending()) {
        tick = DAEMON_LEAF_RETRY_MS;
    }
    if (tick != 0 && now + tick * 1000000 < next) {
        next = now + tick * 1000000;
    }
    if (next == INT64_MAX) {
        return -1;
    }
    int64_t ms = (next - now) / 1000000 + 1;
    return ms < 0 ? 0 : ms > 60000 ? 60000 : (int)ms;
}

/* Takes the lock that makes this the one daemon of the directory. */
static bool
take_lock(const char *dir)
{
    char path[VELO_DAEMON_PATH_MAX];
    char err[VELO_DAEMON_PATH_MAX + 128];
    if (!velo_daemon_path(dir, "daemon.lock", path, sizeof path, err,
                          sizeof err)) {
        say("%s", err);
        return false;
    }
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    struct stat st;
    /* One link only: a hard link planted to another file of the user's would
     * have that file truncated below. */
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != geteuid() || st.st_nlink != 1) {
        say("%s: not a lock file of this user's", path);
        if (fd >= 0) {
            close(fd);
        }
        return false;
    }
    struct flock fl;
    memset(&fl, 0, sizeof fl);
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &fl) != 0) {
        char pid[32] = "";
        ssize_t n = pread(fd, pid, sizeof pid - 1, 0);
        pid[n > 0 ? n : 0] = '\0';
        pid[strcspn(pid, "\n")] = '\0';
        say("another daemon serves %s (pid %s)", dir,
            pid[0] != '\0' ? pid : "unknown");
        close(fd);
        return false;
    }
    char line[32];
    int n = snprintf(line, sizeof line, "%ld\n", (long)getpid());
    if (ftruncate(fd, 0) != 0 || pwrite(fd, line, (size_t)n, 0) != n) {
        say("%s: cannot record the pid", path);
    }
    g_daemon.lock_fd = fd;
    return true;
}

/* Removes the daemon.sock.<pid> sockets a daemon killed between its bind and
 * its rename left behind. Under the lock no live daemon owns one. */
static void
sweep_temp_sockets(const char *dir)
{
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char path[VELO_DAEMON_PATH_MAX];
        struct stat st;
        if (strncmp(e->d_name, "daemon.sock.", 12) == 0 &&
            snprintf(path, sizeof path, "%s/%s", dir, e->d_name) <
                (int)sizeof path &&
            lstat(path, &st) == 0 && S_ISSOCK(st.st_mode)) {
            (void)unlink(path);
        }
    }
    closedir(d);
}

static bool
bind_socket(const char *dir)
{
    char err[VELO_DAEMON_PATH_MAX + 128];
    if (!velo_daemon_path(dir, "daemon.sock", g_daemon.sock_path,
                          sizeof g_daemon.sock_path, err, sizeof err)) {
        say("%s", err);
        g_daemon.sock_path[0] = '\0';
        return false;
    }
    struct stat st;
    if (lstat(g_daemon.sock_path, &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            say("%s: not a socket; not removed", g_daemon.sock_path);
            g_daemon.sock_path[0] = '\0';
            return false;
        }
        /* Stale: the lock says no daemon holds it. */
        (void)unlink(g_daemon.sock_path);
    }
    /* Bound and listening under a name of its own first, then renamed into
     * place: a client never finds the path before connect can succeed. */
    char tmp[VELO_DAEMON_PATH_MAX];
    char tmp_name[32];
    snprintf(tmp_name, sizeof tmp_name, "daemon.sock.%ld", (long)getpid());
    if (!velo_daemon_path(dir, tmp_name, tmp, sizeof tmp, err, sizeof err)) {
        say("%s", err);
        g_daemon.sock_path[0] = '\0';
        return false;
    }
    sweep_temp_sockets(dir);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        say("socket: %s", strerror(errno));
        g_daemon.sock_path[0] = '\0';
        return false;
    }
    set_flags(fd, true);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, tmp, strlen(tmp) + 1);
    mode_t old = umask(077);
    int rc = bind(fd, (struct sockaddr *)&addr, sizeof addr);
    umask(old);
    if (rc != 0 || chmod(tmp, 0600) != 0 || listen(fd, 64) != 0 ||
        rename(tmp, g_daemon.sock_path) != 0 ||
        lstat(g_daemon.sock_path, &st) != 0) {
        say("%s: %s", g_daemon.sock_path, strerror(errno));
        (void)unlink(tmp);
        close(fd);
        g_daemon.sock_path[0] = '\0';
        return false;
    }
    g_daemon.sock_dev = st.st_dev;
    g_daemon.sock_ino = st.st_ino;
    g_daemon.listen_fd = fd;
    return true;
}

static bool
install_signals(void)
{
    if (pipe(g_daemon.sig_pipe) != 0) {
        return false;
    }
    set_flags(g_daemon.sig_pipe[0], true);
    set_flags(g_daemon.sig_pipe[1], true);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    static const int k_sigs[] = {SIGCHLD, SIGTERM, SIGINT, SIGHUP};
    for (size_t i = 0; i < sizeof k_sigs / sizeof k_sigs[0]; i++) {
        if (sigaction(k_sigs[i], &sa, NULL) != 0) {
            return false;
        }
    }
    (void)signal(SIGPIPE, SIG_IGN);
    (void)signal(SIGQUIT, SIG_IGN);
    return true;
}

static bool
daemon_start(void)
{
    char dir[VELO_DAEMON_PATH_MAX];
    char err[VELO_DAEMON_PATH_MAX + 128];
    /* A threaded daemon could serve no request (start_child refuses to
     * fork): OPENBLAS_NUM_THREADS above 1 in its environment does that. */
    int threads = velo_daemon_thread_count();
    if (threads != 1) {
        say("%d threads at start; the daemon must be single-threaded "
            "(OPENBLAS_NUM_THREADS?)",
            threads);
        return false;
    }
    /* The binary as it was at start, before anything can replace it. A
     * daemon that cannot tell its build from another of the same version
     * would serve that build's clients: it does not start. */
    if (!velo_daemon_identity_exact()) {
        say("cannot read its own executable's file (%s); refusing to serve "
            "without an exact build identity",
            velo_daemon_identity());
        return false;
    }
    if (!velo_daemon_dir(true, dir, sizeof dir, err, sizeof err)) {
        say("%s", err);
        return false;
    }
    if (!take_lock(dir)) {
        return false;
    }
    if (!install_signals() || !bind_socket(dir)) {
        return false;
    }
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    g_daemon.max_running = cores < 1                  ? 1
                           : cores > DAEMON_MAX_CONNS ? DAEMON_MAX_CONNS
                                                      : (int)cores;
    char why[VELO_DAEMON_PATH_MAX + 128];
    if (velo_daemon_cage_init(g_daemon.memory_mb, why, sizeof why)) {
#if defined(__APPLE__)
        g_daemon.watch_footprint = true;
#endif
        velo_text_printf(stderr,
                         "velo --serve: serving %s (pid %ld); each request "
                         "runs in a memory cage of %u MiB\n",
                         g_daemon.sock_path, (long)getpid(),
                         (unsigned)g_daemon.memory_mb);
    } else {
        velo_text_printf(stderr,
                         "velo --serve: serving %s (pid %ld); REQUESTS RUN "
                         "UNCAGED: %s\n",
                         g_daemon.sock_path, (long)getpid(), why);
    }
    return true;
}

int
velo_apps_daemon_serve(velo_daemon_main_fn child_main, uint32_t memory_mb,
                       uint32_t front_end_deadline_ms)
{
    memset(&g_daemon, 0, sizeof g_daemon);
    g_daemon.memory_mb = memory_mb;
    g_daemon.build_ns = (int64_t)front_end_deadline_ms * 1000000;
    g_daemon.child_main = child_main;
    g_daemon.listen_fd = -1;
    g_daemon.lock_fd = -1;
    g_daemon.sig_pipe[0] = g_daemon.sig_pipe[1] = -1;
    g_daemon.self = getpid();
    for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
        conn_reset(&g_daemon.conns[i]);
    }
    for (int i = 0; i < DAEMON_PROCS; i++) {
        g_daemon.procs[i].fd = -1;
        g_daemon.procs[i].out = -1;
    }
    ensure_std_fds();
    if (!daemon_start()) {
        unlink_socket();
        return 1;
    }

    struct pollfd pfd[2 + DAEMON_MAX_CONNS + DAEMON_PROCS];
    conn_t *owner[2 + DAEMON_MAX_CONNS + DAEMON_PROCS];
    proc_t *owner_proc[2 + DAEMON_MAX_CONNS + DAEMON_PROCS];
    for (;;) {
        if (g_daemon.stopping && g_daemon.running == 0 && procs_live() == 0) {
            break;
        }
        int n = 0;
        pfd[n] = (struct pollfd){.fd = g_daemon.sig_pipe[0], .events = POLLIN};
        owner_proc[n] = NULL;
        owner[n++] = NULL;
        if (g_daemon.listen_fd >= 0) {
            pfd[n] =
                (struct pollfd){.fd = g_daemon.listen_fd, .events = POLLIN};
            owner_proc[n] = NULL;
            owner[n++] = NULL;
        }
        for (int i = 0; i < DAEMON_MAX_CONNS; i++) {
            conn_t *c = &g_daemon.conns[i];
            if (c->phase != CONN_FREE && c->fd >= 0) {
                pfd[n] = (struct pollfd){.fd = c->fd, .events = POLLIN};
                owner_proc[n] = NULL;
                owner[n++] = c;
            }
        }
        for (int i = 0; i < DAEMON_PROCS; i++) {
            proc_t *p = &g_daemon.procs[i];
            if (p->phase != PROC_FREE && p->fd >= 0) {
                pfd[n] = (struct pollfd){.fd = p->fd, .events = POLLIN};
                owner_proc[n] = p;
                owner[n++] = NULL;
            }
        }
        int ready = poll(pfd, (nfds_t)n, poll_timeout_ms(now_ns()));
        if (ready < 0 && errno != EINTR) {
            say("poll: %s", strerror(errno));
            begin_stop();
        }
        if (ready > 0 && (pfd[0].revents & POLLIN) != 0) {
            unsigned char sigs[64];
            ssize_t got;
            bool child = false;
            bool stop = false;
            while ((got = read(g_daemon.sig_pipe[0], sigs, sizeof sigs)) > 0) {
                for (ssize_t k = 0; k < got; k++) {
                    child |= sigs[k] == SIGCHLD;
                    stop |= sigs[k] != SIGCHLD;
                }
            }
            if (child) {
                reap();
            }
            if (stop) {
                begin_stop();
            }
        }
        for (int k = 1; ready > 0 && k < n; k++) {
            if (pfd[k].revents == 0) {
                continue;
            }
            if (owner_proc[k] != NULL) {
                if (owner_proc[k]->phase != PROC_FREE &&
                    owner_proc[k]->fd == pfd[k].fd) {
                    proc_readable(owner_proc[k]);
                }
            } else if (owner[k] == NULL) {
                if (pfd[k].fd == g_daemon.listen_fd) {
                    accept_all();
                }
            } else if (owner[k]->phase != CONN_FREE &&
                       owner[k]->fd == pfd[k].fd) {
                conn_readable(owner[k]);
            }
        }
        check_deadlines(now_ns());
        watch_footprints();
        velo_daemon_cage_retry();
        start_queued();
    }
    unlink_socket();
    close(g_daemon.lock_fd);
    velo_text_printf(stderr, "velo --serve: stopped\n");
    return 0;
}

#else /* _WIN32 */

int
velo_apps_daemon_serve(velo_daemon_main_fn child_main, uint32_t memory_mb,
                       uint32_t front_end_deadline_ms)
{
    (void)child_main;
    (void)memory_mb;
    (void)front_end_deadline_ms;
    velo_text_printf(stderr, "velo: --serve is not available on Windows "
                             "(the named pipe is a later phase)\n");
    return 1;
}

#endif /* !_WIN32 */
