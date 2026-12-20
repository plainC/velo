/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon_client.c
 * @brief `velo --attach` (velo/apps/daemon.h, docs/daemon-design.md).
 *
 * Before it sends anything (its environment and its descriptors) the client
 * checks the socket's directory and the uid of the process on the other end:
 * a path another user planted gets nothing.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* O_PATH */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/apps/daemon.h"

#if !defined(_WIN32)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include "velo/apps/daemon_internal.h"

#if !defined(_GNU_SOURCE)
extern char **environ; /* <unistd.h> declares it under _GNU_SOURCE */
#endif

static int g_client_sig_pipe[2] = {-1, -1};

/* The signals an attach forwards to its run, and the caller's own
 * dispositions of them while it does. */
static const int k_client_sigs[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};
static struct sigaction
    g_client_saved[sizeof k_client_sigs / sizeof k_client_sigs[0]];

static int __attribute__((format(printf, 1, 2)))
unreachable(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "velo: --attach: %s\n", line);
    return VELO_DAEMON_EXIT_UNREACHABLE;
}

static void
on_client_signal(int sig)
{
    int saved = errno;
    unsigned char b = (unsigned char)sig;
    ssize_t n = write(g_client_sig_pipe[1], &b, 1);
    (void)n; /* a full pipe already holds the wakeup */
    errno = saved;
}

/* Connects to this user's daemon, checking the directory and the peer. */
static int
client_connect(int *out_fd)
{
    char dir[VELO_DAEMON_PATH_MAX];
    char path[VELO_DAEMON_PATH_MAX];
    char err[VELO_DAEMON_PATH_MAX + 128];
    if (!velo_daemon_dir(false, dir, sizeof dir, err, sizeof err)) {
        return unreachable("no daemon (%s); start one with 'velo --serve'",
                           err);
    }
    if (!velo_daemon_path(dir, "daemon.sock", path, sizeof path, err,
                          sizeof err)) {
        return unreachable("%s", err);
    }
    struct stat st;
    if (lstat(path, &st) != 0) {
        return unreachable("no daemon at %s; start one with 'velo --serve'",
                           path);
    }
    if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid()) {
        return unreachable("%s: not a socket of this user's; refusing", path);
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return unreachable("socket: %s", strerror(errno));
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path, strlen(path) + 1);
    int rc;
    do {
        rc = connect(fd, (struct sockaddr *)&addr, sizeof addr);
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) {
        int e = errno;
        close(fd);
        if (e == ECONNREFUSED || e == ENOENT) {
            return unreachable("no daemon at %s (a stale socket); start one "
                               "with 'velo --serve'",
                               path);
        }
        return unreachable("%s: %s", path, strerror(e));
    }
    uid_t uid = (uid_t)-1;
    if (!velo_daemon_peer_uid(fd, &uid) || uid != geteuid()) {
        close(fd);
        return unreachable("%s: the daemon there runs as uid %ld, not this "
                           "user; refusing",
                           path, (long)uid);
    }
    *out_fd = fd;
    return 0;
}

/* Reads one whole message (blocking); false at EOF or an error. */
static bool
client_read(int fd, velo_daemon_inbox_t *in, int *type,
            const unsigned char **body, size_t *len)
{
    velo_daemon_inbox_drop(in);
    if (velo_daemon_inbox_take(in, type, body, len)) {
        return true;
    }
    if (velo_daemon_inbox_read(fd, in) != VELO_DAEMON_READ_READY) {
        return false;
    }
    return velo_daemon_inbox_take(in, type, body, len);
}

static int
client_hello(int fd, velo_daemon_inbox_t *in, bool require_cage)
{
    const char *mine = velo_daemon_identity();
    size_t mlen = strlen(mine);
    unsigned char hello[VELO_DAEMON_HELLO_HEAD + 160];
    memset(hello, 0, VELO_DAEMON_HELLO_HEAD);
    velo_daemon_put_u32(hello, VELO_DAEMON_PROTOCOL);
    /* the NUL is not sent */
    memcpy(hello + VELO_DAEMON_HELLO_HEAD, mine, mlen + 1);
    if (!velo_daemon_send(fd, VELO_DAEMON_MSG_HELLO, hello,
                          VELO_DAEMON_HELLO_HEAD + mlen, NULL, 0)) {
        return unreachable("the daemon closed the connection");
    }
    int type;
    const unsigned char *body;
    size_t len;
    if (!client_read(fd, in, &type, &body, &len)) {
        return unreachable("the daemon closed the connection");
    }
    if (type == VELO_DAEMON_MSG_ERROR) {
        return unreachable("%.*s", (int)len, (const char *)body);
    }
    if (type != VELO_DAEMON_MSG_HELLO || len < VELO_DAEMON_HELLO_HEAD) {
        return unreachable("the daemon answered with no HELLO");
    }
    uint32_t proto = velo_daemon_get_u32(body);
    size_t idlen = len - VELO_DAEMON_HELLO_HEAD;
    const char *id = (const char *)body + VELO_DAEMON_HELLO_HEAD;
    if (proto != VELO_DAEMON_PROTOCOL || idlen != mlen ||
        memcmp(id, mine, mlen) != 0) {
        return unreachable("the daemon runs '%.*s' (protocol %u), this is "
                           "'%s' (protocol %u); restart the daemon",
                           (int)idlen, id, (unsigned)proto, mine,
                           VELO_DAEMON_PROTOCOL);
    }
    if (require_cage &&
        (velo_daemon_get_u32(body + 4) & VELO_DAEMON_HELLO_CAGED) == 0) {
        return unreachable("the daemon has no memory cage and --attach-caged "
                           "was given; start it in a scope of its own "
                           "(systemd-run --user --scope -p Delegate=yes velo "
                           "--serve)");
    }
    return 0;
}

/* Appends @p s and its NUL to the growing body. */
static bool
put_string(unsigned char **buf, size_t *len, size_t *cap, const char *s)
{
    size_t n = strlen(s) + 1;
    if (*len + n > VELO_DAEMON_MAX_BODY) {
        return false;
    }
    if (*len + n > *cap) {
        size_t c = *cap * 2;
        while (c < *len + n) {
            c *= 2;
        }
        unsigned char *grown = realloc(*buf, c);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *cap = c;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    return true;
}

static int
client_send_run(int fd, int argc, char **argv)
{
    size_t cap = 4096;
    size_t len = VELO_DAEMON_RUN_FIXED;
    unsigned char *body = malloc(cap);
    if (body == NULL) {
        return unreachable("out of memory");
    }
    uint32_t envc = 0;
    bool ok = true;
    for (int i = 0; ok && i < argc; i++) {
        ok = put_string(&body, &len, &cap, argv[i]);
    }
    for (char **e = environ; ok && e != NULL && *e != NULL; e++) {
        ok = put_string(&body, &len, &cap, *e);
        envc++;
    }
    if (!ok) {
        free(body);
        return unreachable("the arguments and environment pass %zu bytes",
                           VELO_DAEMON_MAX_BODY);
    }
    mode_t mask = umask(0);
    (void)umask(mask);
    velo_daemon_put_u32(body, (uint32_t)argc);
    velo_daemon_put_u32(body + 4, envc);
    velo_daemon_put_u32(body + 8, (uint32_t)mask);
    /* The run takes this process's resource limits (no more than it has). */
    for (size_t i = 0; i < VELO_DAEMON_RLIMITS; i++) {
        struct rlimit rl;
        if (getrlimit(velo_daemon_rlimits[i], &rl) != 0) {
            rl.rlim_cur = rl.rlim_max = RLIM_INFINITY;
        }
        velo_daemon_put_u64(body + 12 + i * 16, (uint64_t)rl.rlim_cur);
        velo_daemon_put_u64(body + 12 + i * 16 + 8, (uint64_t)rl.rlim_max);
    }

#if defined(O_PATH)
    int cwd = open(".", O_PATH | O_DIRECTORY | O_CLOEXEC);
#else
    int cwd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#endif
    if (cwd < 0) {
        free(body);
        return unreachable("cannot open the working directory: %s",
                           strerror(errno));
    }
    int fds[VELO_DAEMON_RUN_FDS] = {0, 1, 2, cwd};
    int null_fd = -1;
    for (int i = 0; i < 3; i++) {
        if (fcntl(i, F_GETFD) < 0) {
            if (null_fd < 0) {
                null_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
            }
            fds[i] = null_fd;
        }
    }
    bool sent = velo_daemon_send(fd, VELO_DAEMON_MSG_RUN, body, len, fds,
                                 VELO_DAEMON_RUN_FDS);
    free(body);
    close(cwd);
    if (null_fd >= 0) {
        close(null_fd);
    }
    return sent ? 0 : unreachable("the daemon closed the connection");
}

static void
client_install_signals(void)
{
    /* Made once: a process may attach many times (the bench harness). */
    if (g_client_sig_pipe[0] < 0) {
        if (pipe(g_client_sig_pipe) != 0) {
            g_client_sig_pipe[0] = g_client_sig_pipe[1] = -1;
            return;
        }
        for (int i = 0; i < 2; i++) {
            (void)fcntl(g_client_sig_pipe[i], F_SETFD, FD_CLOEXEC);
            int fl = fcntl(g_client_sig_pipe[i], F_GETFL);
            (void)fcntl(g_client_sig_pipe[i], F_SETFL, fl | O_NONBLOCK);
        }
    }
    /* A byte a signal left between two attaches is not this run's. */
    unsigned char stale[16];
    while (read(g_client_sig_pipe[0], stale, sizeof stale) > 0) {
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_client_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (size_t i = 0; i < sizeof k_client_sigs / sizeof k_client_sigs[0];
         i++) {
        (void)sigaction(k_client_sigs[i], &sa, &g_client_saved[i]);
    }
}

/* Gives the caller its own dispositions back. */
static void
client_restore_signals(void)
{
    for (size_t i = 0; i < sizeof k_client_sigs / sizeof k_client_sigs[0];
         i++) {
        (void)sigaction(k_client_sigs[i], &g_client_saved[i], NULL);
    }
}

/* Dies of @p sig as the run did; 128 + sig if this process survives it. */
static int
client_die_of(int sig)
{
    (void)fflush(NULL);
    (void)signal(sig, SIG_DFL);
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, sig);
    (void)sigprocmask(SIG_UNBLOCK, &set, NULL);
    (void)raise(sig);
    return 128 + sig;
}

static int
client_wait(int fd, velo_daemon_inbox_t *in)
{
    for (;;) {
        struct pollfd pfd[2] = {
            {.fd = fd, .events = POLLIN},
            {.fd = g_client_sig_pipe[0], .events = POLLIN},
        };
        int n = poll(pfd, g_client_sig_pipe[0] >= 0 ? 2 : 1, -1);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return unreachable("poll: %s", strerror(errno));
        }
        if (g_client_sig_pipe[0] >= 0 && (pfd[1].revents & POLLIN) != 0) {
            unsigned char sigs[16];
            ssize_t got;
            while ((got = read(g_client_sig_pipe[0], sigs, sizeof sigs)) > 0) {
                for (ssize_t k = 0; k < got; k++) {
                    unsigned char b[4];
                    velo_daemon_put_u32(b, sigs[k]);
                    (void)velo_daemon_send(fd, VELO_DAEMON_MSG_SIGNAL, b,
                                           sizeof b, NULL, 0);
                }
            }
        }
        if (pfd[0].revents == 0) {
            continue;
        }
        int type;
        const unsigned char *body;
        size_t len;
        if (!client_read(fd, in, &type, &body, &len)) {
            return unreachable("lost the daemon before the run ended");
        }
        if (type == VELO_DAEMON_MSG_ERROR) {
            return unreachable("%.*s", (int)len, (const char *)body);
        }
        if (type == VELO_DAEMON_MSG_EXIT && len == VELO_DAEMON_EXIT_BODY) {
            int64_t status = velo_daemon_get_i64(body);
            if ((velo_daemon_get_u32(body + 8) & VELO_DAEMON_EXIT_CAGED) != 0) {
                /* memcap.sh's status for a cage kill. */
                fprintf(stderr,
                        "velo: --attach: the run passed its memory cage (%u "
                        "MiB) and was killed\n",
                        (unsigned)velo_daemon_get_u32(body + 12));
                return 137;
            }
            if (status < 0) {
                return status >= -64
                           ? client_die_of((int)-status)
                           : unreachable("a status of %lld", (long long)status);
            }
            return (int)(status & 0xff);
        }
    }
}

bool
velo_apps_daemon_client_identity(const char *velo_exe)
{
    return velo_daemon_identity_of(velo_exe);
}

int
velo_apps_daemon_attach(int argc, char **argv, bool require_cage)
{
    int fd = -1;
    int rc = client_connect(&fd);
    if (rc != 0) {
        return rc;
    }
    velo_daemon_inbox_t in;
    velo_daemon_inbox_init(&in);
    rc = client_hello(fd, &in, require_cage);
    if (rc == 0) {
        /* Before the RUN: a signal from here on is the run's. */
        client_install_signals();
        rc = client_send_run(fd, argc, argv);
        if (rc == 0) {
            rc = client_wait(fd, &in);
        }
        client_restore_signals();
    }
    velo_daemon_inbox_destroy(&in);
    close(fd);
    return rc;
}

#else /* _WIN32 */

bool
velo_apps_daemon_client_identity(const char *velo_exe)
{
    (void)velo_exe;
    return false;
}

int
velo_apps_daemon_attach(int argc, char **argv, bool require_cage)
{
    (void)argc;
    (void)argv;
    (void)require_cage;
    return VELO_DAEMON_EXIT_UNREACHABLE;
}

#endif /* !_WIN32 */
