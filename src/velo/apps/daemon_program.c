/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon_program.c
 * @brief A request's child, and the program cache's program process
 *        (docs/daemon-design.md, "The program cache").
 *
 * A program process is forked by the daemon on a cache miss. It runs the
 * ordinary velo main path on the request's argv up to the end of the front
 * end and the compile, then hands the program to the daemon and stays,
 * single-threaded, forking one child per run of that program. Each child
 * takes its request (as a direct child of the daemon would) and continues
 * the main path from the compiled program. Before every run the program
 * process compares each file of the module graph, byte for byte, with what
 * its front end read; any difference refuses the run as stale and the
 * process drains and exits.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/apps/daemon.h"

#if !defined(_WIN32)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/prctl.h>
#include <sys/syscall.h> /* SYS_close_range */
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#include <pthread.h>
#include <sys/event.h>
#endif

#include "velo/apps/daemon_internal.h"

#if !defined(_GNU_SOURCE)
extern char **environ; /* <unistd.h> declares it under _GNU_SOURCE */
#endif

/** The descriptor a program process talks to the daemon on. */
#define PROGRAM_SOCK_FD 3

/** How many signal dispositions a program process keeps for its runs. */
#define PROGRAM_SAVED_SIGS 6

/** Largest module file the program process reads back to compare. */
#define PROGRAM_MAX_FILE ((size_t)64 << 20)

typedef struct {
    pid_t pid;
    uint32_t id;
    bool exited; /* its EXIT is sent; reaped at the daemon's REAP */
} program_run_t;

static struct {
    bool active; /* this process is a program process */
    pid_t daemon;
    int argc; /* the argv the program process was started with */
    char **argv;
    int prog_argc; /* of those, the program's own (after its path) */
    int sig_pipe[2];
    char *replay; /* what the main path wrote to stderr before the run */
    size_t replay_len;
    size_t nfiles;
    const char *const *paths; /* the front end's, as it opened them */
    const char *const *sources;
    const size_t *lens;
    size_t nabsent;
    const char *const *absent_paths; /* probes that found nothing */
    const bool *absent_dirs;
    program_run_t *runs;
    size_t nruns;
    size_t runs_cap;
    bool draining; /* no new run: the process exits after the last one */
    /* The main path's dispositions when it handed the program over (its
     * SIGPIPE is ignored): each run's child takes them back. */
    struct sigaction saved[PROGRAM_SAVED_SIGS];
} g_prog = {.sig_pipe = {-1, -1}};

/* The signals whose dispositions the program process changes for itself. */
static const int k_program_sigs[PROGRAM_SAVED_SIGS] = {
    SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGPIPE};

int
velo_daemon_thread_count(void)
{
#if defined(__linux__)
    FILE *f = fopen("/proc/self/status", "re");
    if (f == NULL) {
        return -1;
    }
    char line[256];
    int n = -1;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, "Threads:", 8) == 0) {
            n = (int)strtol(line + 8, NULL, 10);
            break;
        }
    }
    fclose(f);
    return n;
#elif defined(__APPLE__)
    thread_act_array_t list;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS) {
        return -1;
    }
    for (mach_msg_type_number_t i = 0; i < count; i++) {
        (void)mach_port_deallocate(mach_task_self(), list[i]);
    }
    (void)vm_deallocate(mach_task_self(), (vm_address_t)list,
                        sizeof(*list) * count);
    return (int)count;
#else
    return 1;
#endif
}

void
velo_daemon_kill_group(pid_t pid, int sig)
{
    /* Before the child's setsid() its group is its parent's: signal it
     * alone. */
    if (kill(-pid, sig) != 0 && errno == ESRCH) {
        (void)kill(pid, sig);
    }
}

/* ---- a request's child -------------------------------------------------- */

#if defined(__APPLE__)
/* macOS has no PR_SET_PDEATHSIG: a thread waits for the parent's exit and
 * kills this request's session with it. */
static void *
watch_parent(void *arg)
{
    int kq = (int)(intptr_t)arg;
    struct kevent ev;
    while (kevent(kq, NULL, 0, &ev, 1, NULL) < 0 && errno == EINTR) {
    }
    (void)kill(0, SIGKILL);
    return NULL;
}
#endif

/* Dies with @p parent, on any platform that can say so. */
static void
child_follow_parent(pid_t parent)
{
#if defined(__linux__)
    (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != parent) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
#elif defined(__APPLE__)
    int kq = kqueue();
    struct kevent ev;
    EV_SET(&ev, parent, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, NULL);
    if (kq < 0 || kevent(kq, &ev, 1, NULL, 0, NULL) != 0 ||
        getppid() != parent) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
    (void)fcntl(kq, F_SETFD, FD_CLOEXEC);
    pthread_attr_t attr;
    pthread_t t;
    if (pthread_attr_init(&attr) != 0 ||
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) != 0 ||
        pthread_create(&t, &attr, watch_parent, (void *)(intptr_t)kq) != 0) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
    (void)pthread_attr_destroy(&attr);
#else
    (void)parent;
#endif
}

static void
child_fail(int err_fd, const char *what)
{
    char line[256];
    int n = snprintf(line, sizeof line, "velo: --attach: %s: %s\n", what,
                     strerror(errno));
    if (n > 0) {
        ssize_t w =
            write(err_fd, line,
                  (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
        (void)w; /* the child exits next: nothing to do on a short write */
    }
    _exit(VELO_DAEMON_EXIT_UNREACHABLE);
}

/* Splits @p n NUL-terminated strings from @p p into a NULL-ended array. */
static char **
child_strings(char *p, uint32_t n, char **end)
{
    char **v = (char **)calloc((size_t)n + 1, sizeof *v);
    if (v == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < n; i++) {
        v[i] = p;
        p += strlen(p) + 1;
    }
    *end = p;
    return v;
}

/* Closes every descriptor from @p from up: a fork without exec keeps them
 * all, the daemon's own and whatever its starter left open, close-on-exec or
 * not. */
static void
child_close_from(int from)
{
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, (unsigned)from, ~0u, 0u) == 0) {
        return;
    }
#endif
    long max = sysconf(_SC_OPEN_MAX);
    if (max < 0 || max > 65536) {
        max = 65536;
    }
    for (int fd = from; fd < (int)max; fd++) {
        (void)close(fd);
    }
}

/* Applies the client's resource limits (the RUN's rlimit table). The daemon
 * checked that no soft limit is above its hard one; a hard limit may only
 * come down. */
static void
child_rlimits(const unsigned char *table)
{
    for (size_t i = 0; i < VELO_DAEMON_RLIMITS; i++) {
        struct rlimit mine;
        if (getrlimit(velo_daemon_rlimits[i], &mine) != 0) {
            continue;
        }
        struct rlimit want;
        want.rlim_cur = (rlim_t)velo_daemon_get_u64(table + i * 16);
        want.rlim_max = (rlim_t)velo_daemon_get_u64(table + i * 16 + 8);
        if (want.rlim_max > mine.rlim_max) {
            want.rlim_max = mine.rlim_max;
        }
        if (want.rlim_cur > want.rlim_max) {
            want.rlim_cur = want.rlim_max;
        }
        if (setrlimit(velo_daemon_rlimits[i], &want) != 0) {
            child_fail(2, "setrlimit");
        }
    }
}

/* Dispositions to their defaults, then the mask the fork ran under comes
 * off: a signal sent before now is delivered by its default. */
static void
child_signals(void)
{
    static const int k_reset[] = {SIGCHLD, SIGTERM, SIGINT,
                                  SIGHUP,  SIGQUIT, SIGPIPE};
    for (size_t i = 0; i < sizeof k_reset / sizeof k_reset[0]; i++) {
        (void)signal(k_reset[i], SIG_DFL);
    }
    sigset_t none;
    sigemptyset(&none);
    (void)sigprocmask(SIG_SETMASK, &none, NULL);
}

/* The request's argv and environment (less VELO_ATTACH: a run's own velo
 * children go direct, since through the daemon they would queue behind the
 * run that waits for them), the umask and, with @p limits, its rlimits. */
static void
child_request(const unsigned char *run, bool limits, int *argc, char ***argv)
{
    uint32_t n_args = velo_daemon_get_u32(run);
    uint32_t n_env = velo_daemon_get_u32(run + 4);
    (void)umask((mode_t)(velo_daemon_get_u32(run + 8) & 0777));
    if (limits) {
        child_rlimits(run + 12);
    }
    char *p = (char *)run + VELO_DAEMON_RUN_FIXED;
    char **args = child_strings(p, n_args, &p);
    char **env = child_strings(p, n_env, &p);
    if (args == NULL || env == NULL) {
        errno = ENOMEM;
        child_fail(2, "the request");
    }
    size_t kept = 0;
    for (size_t i = 0; env[i] != NULL; i++) {
        if (strncmp(env[i], "VELO_ATTACH=", 12) != 0) {
            env[kept++] = env[i];
        }
    }
    env[kept] = NULL;
    environ = env;
    *argc = (int)n_args;
    *argv = args;
}

void
velo_daemon_child_setup(const unsigned char *run, const int *fds,
                        const char *leaf, pid_t parent, int *argc, char ***argv)
{
    child_signals();
    if (!velo_daemon_cage_enter(leaf)) {
        child_fail(fds[VELO_DAEMON_FD_STDERR], "cannot enter the memory cage");
    }
    if (setsid() < 0) {
        child_fail(fds[VELO_DAEMON_FD_STDERR], "setsid");
    }
    if (fchdir(fds[VELO_DAEMON_FD_CWD]) != 0) {
        child_fail(fds[VELO_DAEMON_FD_STDERR],
                   "cannot enter the client's directory");
    }
    /* The received descriptors are all above 2. */
    for (int i = 0; i < 3; i++) {
        if (dup2(fds[i], i) < 0) {
            child_fail(fds[VELO_DAEMON_FD_STDERR], "dup2");
        }
    }
    child_close_from(3);
    /* After the sweep: on macOS this opens the descriptor its watcher reads. */
    child_follow_parent(parent);
    child_request(run, true, argc, argv);
}

/* ---- the program process ------------------------------------------------ */

bool
velo_apps_daemon_program_active(void)
{
    return g_prog.active;
}

void
velo_apps_daemon_program_decline(void)
{
    /* No READY was sent: the daemon runs the request the uncached way. */
    _exit(0);
}

static void
program_on_signal(int sig)
{
    int saved = errno;
    unsigned char b = (unsigned char)sig;
    ssize_t n = write(g_prog.sig_pipe[1], &b, 1);
    (void)n; /* a full pipe already holds the wakeup */
    errno = saved;
}

/* Whether this process is single-threaded, waiting a little for one that is
 * leaving: the front end's thread is joined, but a joined thread is still
 * counted for a moment after its join returns. */
static bool
single_threaded(void)
{
    for (int i = 0; i < 200; i++) {
        int n = velo_daemon_thread_count();
        if (n == 1) {
            return true;
        }
        if (n < 1) {
            return false;
        }
        struct timespec ts = {0, 50000};
        (void)nanosleep(&ts, NULL);
    }
    return false;
}

/* Points @p fd at an unlinked temporary file; false when none can be made. */
static bool
capture_into(int fd)
{
    FILE *f = tmpfile();
    if (f == NULL) {
        return false;
    }
    bool ok = dup2(fileno(f), fd) == fd;
    fclose(f);
    return ok;
}

void
velo_daemon_program_start(const unsigned char *run, const int *fds,
                          const char *leaf, int sock, pid_t daemon, int *argc,
                          char ***argv)
{
    child_signals();
    if (!velo_daemon_cage_enter(leaf) || setsid() < 0 ||
        fchdir(fds[VELO_DAEMON_FD_CWD]) != 0) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
    /* Nothing of the client's: a program process outlives the request that
     * made it, and a client's pipe it held would never see EOF. What the main
     * path writes before the run is captured and replayed to each run. */
    int nul = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (nul < 0 || dup2(nul, 0) != 0 || dup2(sock, PROGRAM_SOCK_FD) < 0) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
    child_close_from(PROGRAM_SOCK_FD + 1);
    if (!capture_into(1) || !capture_into(2)) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
#if defined(__linux__)
    (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != daemon) {
        _exit(VELO_DAEMON_EXIT_UNREACHABLE);
    }
#endif
    g_prog.active = true;
    g_prog.daemon = daemon;
    /* The front end runs under the daemon's limits and the cage: a client's
     * limits apply to its run alone. */
    child_request(run, false, argc, argv);
    g_prog.argc = *argc;
    g_prog.argv = *argv;
}

/* Reads all of what @p fd captured into a heap buffer. */
static bool
read_capture(int fd, char **out, size_t *len)
{
    *out = NULL;
    *len = 0;
    struct stat st;
    if (fstat(fd, &st) != 0 || lseek(fd, 0, SEEK_SET) != 0) {
        return false;
    }
    char *buf = malloc((size_t)st.st_size + 1);
    if (buf == NULL) {
        return false;
    }
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            free(buf);
            return false;
        }
        got += (size_t)n;
    }
    *out = buf;
    *len = got;
    return true;
}

/* Whether the file at @p path (opened from the current directory) holds
 * exactly @p want. A FIFO, a directory or a device is not a module file. */
static bool
file_same(const char *path, const char *want, size_t len)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    struct stat st;
    bool same = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                (uint64_t)st.st_size == (uint64_t)len;
    char buf[65536];
    size_t at = 0;
    while (same) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            same = false;
            break;
        }
        if (n == 0) {
            break;
        }
        same = at + (size_t)n <= len && memcmp(buf, want + at, (size_t)n) == 0;
        at += (size_t)n;
    }
    close(fd);
    return same && at == len;
}

/* Every file of the module graph, read through the path the front end used
 * from the run's directory, still holds the bytes the front end read, and no
 * path the front end looked for and did not find exists now. */
static bool
program_fresh(int cwd_fd)
{
    if (fchdir(cwd_fd) != 0) {
        return false;
    }
    for (size_t i = 0; i < g_prog.nfiles; i++) {
        if (!file_same(g_prog.paths[i], g_prog.sources[i], g_prog.lens[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < g_prog.nabsent; i++) {
        struct stat st;
        if (stat(g_prog.absent_paths[i], &st) == 0 &&
            (!g_prog.absent_dirs[i] || S_ISDIR(st.st_mode))) {
            return false;
        }
    }
    return true;
}

/* The daemon is gone or broke the framing: its runs go with it. */
static void __attribute__((noreturn))
program_abandon(void)
{
    for (size_t i = 0; i < g_prog.nruns; i++) {
        velo_daemon_kill_group(g_prog.runs[i].pid, SIGKILL);
    }
    _exit(0);
}

static void
program_send(int type, const void *body, size_t len)
{
    if (!velo_daemon_send(PROGRAM_SOCK_FD, type, body, len, NULL, 0)) {
        program_abandon();
    }
}

static void
program_answer(int type, uint32_t id, const char *text)
{
    unsigned char body[4 + 256];
    size_t n = text != NULL ? strlen(text) : 0;
    if (n > 256) {
        n = 256;
    }
    velo_daemon_put_u32(body, id);
    for (size_t i = 0; i < n; i++) {
        body[4 + i] = (unsigned char)text[i];
    }
    program_send(type, body, 4 + n);
}

/* Reports each run that ended, WITHOUT reaping it: the daemon signals a run
 * by its pid (and group), so the zombie keeps that pid from being reused
 * until the daemon has the EXIT and answers REAP (program_reaped). A stop is
 * not an end (macOS's waitid reports one under WEXITED). Only runs are
 * looked at: anything else the front end forked stays a zombie until this
 * process exits. */
static void
program_reap(void)
{
    for (size_t i = 0; i < g_prog.nruns; i++) {
        program_run_t *r = &g_prog.runs[i];
        siginfo_t info;
        memset(&info, 0, sizeof info);
        if (r->exited ||
            waitid(P_PID, (id_t)r->pid, &info, WEXITED | WNOHANG | WNOWAIT) !=
                0 ||
            info.si_pid == 0 ||
            (info.si_code != CLD_EXITED && info.si_code != CLD_KILLED &&
             info.si_code != CLD_DUMPED)) {
            continue;
        }
        int64_t code = info.si_code == CLD_EXITED ? (int64_t)info.si_status
                                                  : -(int64_t)info.si_status;
        unsigned char body[12];
        velo_daemon_put_u32(body, r->id);
        velo_daemon_put_i64(body + 4, code);
        r->exited = true;
        program_send(VELO_DAEMON_PMSG_EXIT, body, sizeof body);
    }
}

/* The daemon's REAP: run @p id's EXIT is in, its pid may go. */
static void
program_reaped(const unsigned char *body, size_t len)
{
    if (len != 4) {
        program_abandon();
    }
    uint32_t id = velo_daemon_get_u32(body);
    for (size_t i = 0; i < g_prog.nruns; i++) {
        if (g_prog.runs[i].id == id && g_prog.runs[i].exited) {
            /* A zombie by now: WNOHANG so that nothing here ever waits
             * on a live run. */
            int status;
            (void)waitpid(g_prog.runs[i].pid, &status, WNOHANG);
            g_prog.runs[i] = g_prog.runs[--g_prog.nruns];
            return;
        }
    }
}

/* One RUN from the daemon: u32 id, the run's cgroup leaf (NUL-ended), then
 * the client's RUN body; four descriptors. true in the run's child. */
static bool
program_run(const unsigned char *body, size_t len, int *fds, int nfds,
            int *prog_argc, char ***prog_argv)
{
    const unsigned char *leaf_end =
        len > 4 ? memchr(body + 4, '\0', len - 4) : NULL;
    if (nfds != VELO_DAEMON_RUN_FDS || leaf_end == NULL ||
        (size_t)(body + len - (leaf_end + 1)) < VELO_DAEMON_RUN_FIXED) {
        program_abandon();
    }
    uint32_t id = velo_daemon_get_u32(body);
    const char *leaf = (const char *)body + 4;
    const unsigned char *run = leaf_end + 1;
    if (g_prog.draining || !program_fresh(fds[VELO_DAEMON_FD_CWD])) {
        g_prog.draining = true;
        program_answer(VELO_DAEMON_PMSG_STALE, id, NULL);
        return false;
    }
    if (!single_threaded()) {
        g_prog.draining = true;
        program_answer(VELO_DAEMON_PMSG_ERROR, id,
                       "the program process is not single-threaded");
        return false;
    }
    if (g_prog.nruns == g_prog.runs_cap) {
        size_t cap = g_prog.runs_cap == 0 ? 16 : g_prog.runs_cap * 2;
        program_run_t *grown = realloc(g_prog.runs, cap * sizeof *grown);
        if (grown == NULL) {
            program_answer(VELO_DAEMON_PMSG_ERROR, id, "out of memory");
            return false;
        }
        g_prog.runs = grown;
        g_prog.runs_cap = cap;
    }
    (void)fflush(NULL);
    /* Read before the fork: a child that asked after this process died
     * would follow its new parent instead. */
    pid_t self = getpid();
    sigset_t all;
    sigset_t old;
    sigfillset(&all);
    (void)sigprocmask(SIG_SETMASK, &all, &old);
    pid_t pid = fork();
    if (pid == 0) {
        int argc;
        char **argv;
        velo_daemon_child_setup(run, fds, leaf, self, &argc, &argv);
        for (size_t i = 0; i < PROGRAM_SAVED_SIGS; i++) {
            (void)sigaction(k_program_sigs[i], &g_prog.saved[i], NULL);
        }
        /* The daemon matched the leading strings to this process's own. */
        int prefix = g_prog.argc - g_prog.prog_argc;
        *prog_argc = argc - prefix;
        *prog_argv = *prog_argc > 0 ? argv + prefix : NULL;
        /* Where the front end's report stood in a direct run. */
        size_t at = 0;
        while (at < g_prog.replay_len) {
            ssize_t w = write(2, g_prog.replay + at, g_prog.replay_len - at);
            if (w < 0 && errno == EINTR) {
                continue;
            }
            if (w <= 0) {
                break;
            }
            at += (size_t)w;
        }
        g_prog.active = false;
        return true;
    }
    int fork_errno = errno;
    (void)sigprocmask(SIG_SETMASK, &old, NULL);
    if (pid < 0) {
        program_answer(VELO_DAEMON_PMSG_ERROR, id, strerror(fork_errno));
        return false;
    }
    g_prog.runs[g_prog.nruns].pid = pid;
    g_prog.runs[g_prog.nruns].id = id;
    g_prog.runs[g_prog.nruns].exited = false;
    g_prog.nruns++;
    unsigned char started[8];
    velo_daemon_put_u32(started, id);
    velo_daemon_put_u32(started + 4, (uint32_t)pid);
    program_send(VELO_DAEMON_PMSG_STARTED, started, sizeof started);
    return false;
}

void
velo_apps_daemon_program_serve(int prog_argc, size_t nfiles,
                               const char *const *paths,
                               const char *const *sources, const size_t *lens,
                               size_t nabsent, const char *const *absent_paths,
                               const bool *absent_dirs, int *run_prog_argc,
                               char ***run_prog_argv)
{
    /* Anything on stdout before the run would be out of order with the
     * run's own output: such a run is not cached. */
    (void)fflush(NULL);
    struct stat st;
    if (fstat(1, &st) != 0 || st.st_size != 0 ||
        !read_capture(2, &g_prog.replay, &g_prog.replay_len) ||
        !single_threaded() || prog_argc < 0 || prog_argc >= g_prog.argc) {
        velo_apps_daemon_program_decline();
    }
    int nul = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (nul < 0 || dup2(nul, 1) != 1 || dup2(nul, 2) != 2) {
        velo_apps_daemon_program_decline();
    }
    close(nul);
    for (size_t i = 0; i < nfiles; i++) {
        if (lens[i] > PROGRAM_MAX_FILE) {
            velo_apps_daemon_program_decline();
        }
    }
    g_prog.prog_argc = prog_argc;
    g_prog.nfiles = nfiles;
    g_prog.paths = paths;
    g_prog.sources = sources;
    g_prog.lens = lens;
    g_prog.nabsent = nabsent;
    g_prog.absent_paths = absent_paths;
    g_prog.absent_dirs = absent_dirs;
    if (pipe(g_prog.sig_pipe) != 0) {
        velo_apps_daemon_program_decline();
    }
    for (int i = 0; i < 2; i++) {
        (void)fcntl(g_prog.sig_pipe[i], F_SETFD, FD_CLOEXEC);
        (void)fcntl(g_prog.sig_pipe[i], F_SETFL,
                    fcntl(g_prog.sig_pipe[i], F_GETFL) | O_NONBLOCK);
    }
    for (size_t i = 0; i < PROGRAM_SAVED_SIGS; i++) {
        if (sigaction(k_program_sigs[i], NULL, &g_prog.saved[i]) != 0) {
            velo_apps_daemon_program_decline();
        }
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = program_on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGCHLD, &sa, NULL) != 0) {
        velo_apps_daemon_program_decline();
    }
    /* The daemon stops its runs itself; it stops this process by closing
     * the socket. */
    (void)signal(SIGTERM, SIG_IGN);
    (void)signal(SIGINT, SIG_IGN);
    (void)signal(SIGHUP, SIG_IGN);
    (void)signal(SIGPIPE, SIG_IGN);

    unsigned char ready[4];
    velo_daemon_put_u32(ready, (uint32_t)(g_prog.argc - prog_argc));
    program_send(VELO_DAEMON_PMSG_READY, ready, sizeof ready);

    velo_daemon_inbox_t in;
    velo_daemon_inbox_init(&in);
    for (;;) {
        if (g_prog.draining && g_prog.nruns == 0) {
            _exit(0);
        }
        struct pollfd pfd[2] = {
            {.fd = g_prog.sig_pipe[0], .events = POLLIN},
            {.fd = PROGRAM_SOCK_FD, .events = POLLIN},
        };
        if (poll(pfd, 2, -1) < 0 && errno != EINTR) {
            _exit(0);
        }
        if ((pfd[0].revents & POLLIN) != 0) {
            unsigned char sigs[64];
            while (read(g_prog.sig_pipe[0], sigs, sizeof sigs) > 0) {
            }
            program_reap();
        }
        if (pfd[1].revents == 0) {
            continue;
        }
        velo_daemon_read_t r = velo_daemon_inbox_read(PROGRAM_SOCK_FD, &in);
        if (r != VELO_DAEMON_READ_READY) {
            program_abandon();
        }
        int type;
        const unsigned char *body;
        size_t len;
        while (velo_daemon_inbox_take(&in, &type, &body, &len)) {
            if (type == VELO_DAEMON_PMSG_DRAIN) {
                g_prog.draining = true;
            } else if (type == VELO_DAEMON_PMSG_REAP) {
                program_reaped(body, len);
            } else if (type == VELO_DAEMON_PMSG_RUN) {
                int fds[VELO_DAEMON_RUN_FDS];
                int nfds = in.nfds < VELO_DAEMON_RUN_FDS ? in.nfds
                                                         : VELO_DAEMON_RUN_FDS;
                memcpy(fds, in.fds, sizeof(int) * (size_t)nfds);
                if (program_run(body, len, fds, in.overflow ? -1 : in.nfds,
                                run_prog_argc, run_prog_argv)) {
                    /* The run's child: its descriptors are 0-2 now. */
                    in.nfds = 0;
                    return;
                }
                for (int i = 0; i < in.nfds; i++) {
                    close(in.fds[i]);
                }
            }
            in.nfds = 0;
            in.overflow = false;
            velo_daemon_inbox_drop(&in);
        }
    }
}

#else /* _WIN32 */

bool
velo_apps_daemon_program_active(void)
{
    return false;
}

void
velo_apps_daemon_program_decline(void)
{
    exit(0); /* unreachable: no process is a program process here */
}

void
velo_apps_daemon_program_serve(int prog_argc, size_t nfiles,
                               const char *const *paths,
                               const char *const *sources, const size_t *lens,
                               size_t nabsent, const char *const *absent_paths,
                               const bool *absent_dirs, int *run_prog_argc,
                               char ***run_prog_argv)
{
    (void)nabsent;
    (void)absent_paths;
    (void)absent_dirs;
    (void)prog_argc;
    (void)nfiles;
    (void)paths;
    (void)sources;
    (void)lens;
    (void)run_prog_argc;
    (void)run_prog_argv;
}

#endif /* !_WIN32 */
