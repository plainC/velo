/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon_wire.c
 * @brief The daemon's paths, checks, identity and framing (daemon_internal.h).
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* struct ucred, SO_PEERCRED */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/apps/daemon_internal.h"

#if !defined(_WIN32)

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h> /* _NSGetExecutablePath */
#endif

#include "velo/version.h"

#if defined(__APPLE__)
#define DAEMON_MTIME_NS(st) ((long)(st).st_mtimespec.tv_nsec)
#else
#define DAEMON_MTIME_NS(st) ((long)(st).st_mtim.tv_nsec)
#endif

/* The bytes before a body: its length and its type. */
#define DAEMON_HEADER 5u

void
velo_daemon_put_u32(unsigned char *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (unsigned char)(v >> (8 * i));
    }
}

uint32_t
velo_daemon_get_u32(const unsigned char *p)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        v |= (uint32_t)p[i] << (8 * i);
    }
    return v;
}

void
velo_daemon_put_u64(unsigned char *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (unsigned char)(v >> (8 * i));
    }
}

uint64_t
velo_daemon_get_u64(const unsigned char *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= (uint64_t)p[i] << (8 * i);
    }
    return v;
}

void
velo_daemon_put_i64(unsigned char *p, int64_t v)
{
    velo_daemon_put_u64(p, (uint64_t)v);
}

int64_t
velo_daemon_get_i64(const unsigned char *p)
{
    return (int64_t)velo_daemon_get_u64(p);
}

const int velo_daemon_rlimits[VELO_DAEMON_RLIMITS] = {
    RLIMIT_AS,  RLIMIT_DATA,  RLIMIT_STACK, RLIMIT_NOFILE,
    RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_CORE};

/* The ownership check velo_daemon_dir documents. */
static bool
dir_check(const char *dir, char *err, size_t errcap)
{
    struct stat st;
    if (lstat(dir, &st) != 0) {
        snprintf(err, errcap, "%s: %s", dir, strerror(errno));
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        snprintf(err, errcap, "%s: not a directory (a symlink is refused)",
                 dir);
        return false;
    }
    if (st.st_uid != geteuid()) {
        snprintf(err, errcap, "%s: owned by uid %ld, not this user (%ld)", dir,
                 (long)st.st_uid, (long)geteuid());
        return false;
    }
    if ((st.st_mode & 077) != 0) {
        snprintf(err, errcap,
                 "%s: mode %03o lets others in; it must be 0700, and is "
                 "never repaired here",
                 dir, (unsigned)(st.st_mode & 0777));
        return false;
    }
    return true;
}

/* An absolute directory from the environment, without trailing slashes, or
 * false when the variable is unset, empty or relative. */
static bool
env_base(const char *name, char *out, size_t cap)
{
    const char *v = getenv(name);
    if (v == NULL || v[0] != '/') {
        return false;
    }
    size_t n = strlen(v);
    while (n > 1 && v[n - 1] == '/') {
        n--;
    }
    if (n + 1 > cap) {
        return false;
    }
    memcpy(out, v, n);
    out[n] = '\0';
    return true;
}

bool
velo_daemon_dir(bool create, char *out, size_t cap, char *err, size_t errcap)
{
    char base[VELO_DAEMON_PATH_MAX];
    int n;
    if (env_base("XDG_RUNTIME_DIR", base, sizeof base)) {
        n = snprintf(out, cap, "%s/velo", base);
    } else {
        if (!env_base("TMPDIR", base, sizeof base)) {
            strcpy(base, "/tmp");
        }
        n = snprintf(out, cap, "%s/velo-%ld",
                     strcmp(base, "/") == 0 ? "" : base, (long)geteuid());
    }
    if (n < 0 || (size_t)n >= cap) {
        snprintf(err, errcap, "the daemon directory's path is too long");
        return false;
    }
    if (create && mkdir(out, 0700) != 0 && errno != EEXIST) {
        snprintf(err, errcap, "%s: %s", out, strerror(errno));
        return false;
    }
    return dir_check(out, err, errcap);
}

bool
velo_daemon_path(const char *dir, const char *name, char *out, size_t cap,
                 char *err, size_t errcap)
{
    struct sockaddr_un addr;
    int n = snprintf(out, cap, "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= cap || (size_t)n >= sizeof addr.sun_path) {
        snprintf(err, errcap,
                 "%s/%s: %d bytes, over a socket path's %zu; set "
                 "XDG_RUNTIME_DIR or TMPDIR to a shorter directory",
                 dir, name, n, sizeof addr.sun_path - 1);
        return false;
    }
    return true;
}

static char g_identity[160];
static bool g_identity_exact;

static void
identity_from(const struct stat *st)
{
    g_identity_exact = st != NULL;
    if (st != NULL) {
        snprintf(g_identity, sizeof g_identity,
                 "velo %s %llx:%llx:%lld:%lld.%09ld", VELO_VERSION,
                 (unsigned long long)st->st_dev, (unsigned long long)st->st_ino,
                 (long long)st->st_size, (long long)st->st_mtime,
                 DAEMON_MTIME_NS(*st));
    } else {
        snprintf(g_identity, sizeof g_identity, "velo %s", VELO_VERSION);
    }
}

const char *
velo_daemon_identity(void)
{
    if (g_identity[0] != '\0') {
        return g_identity;
    }
    struct stat st;
    bool have = false;
#if defined(__linux__)
    have = stat("/proc/self/exe", &st) == 0;
#elif defined(__APPLE__)
    char exe[1024];
    uint32_t size = sizeof exe;
    have = _NSGetExecutablePath(exe, &size) == 0 && stat(exe, &st) == 0;
#endif
    identity_from(have ? &st : NULL);
    return g_identity;
}

bool
velo_daemon_exe_path(char *out, size_t cap)
{
    char *real = NULL;
#if defined(__linux__)
    real = realpath("/proc/self/exe", NULL);
#elif defined(__APPLE__)
    char exe[1024];
    uint32_t size = sizeof exe;
    if (_NSGetExecutablePath(exe, &size) == 0) {
        real = realpath(exe, NULL);
    }
#endif
    if (real == NULL) {
        return false;
    }
    size_t n = strlen(real);
    bool fits = n < cap;
    if (fits) {
        memcpy(out, real, n + 1);
    }
    free(real);
    return fits;
}

bool
velo_daemon_identity_exact(void)
{
    (void)velo_daemon_identity();
    return g_identity_exact;
}

bool
velo_daemon_identity_of(const char *exe)
{
    struct stat st;
    if (stat(exe, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    identity_from(&st);
    return true;
}

bool
velo_daemon_peer_uid(int fd, uid_t *out)
{
#if defined(__linux__)
    struct ucred cred;
    socklen_t len = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 ||
        len != sizeof cred) {
        return false;
    }
    *out = cred.uid;
    return true;
#else
    gid_t gid;
    return getpeereid(fd, out, &gid) == 0;
#endif
}

bool
velo_daemon_send(int fd, int type, const void *body, size_t len, const int *fds,
                 int nfds)
{
    if (len > VELO_DAEMON_MAX_BODY || nfds < 0 || nfds > VELO_DAEMON_RUN_FDS) {
        return false;
    }
    unsigned char head[DAEMON_HEADER];
    velo_daemon_put_u32(head, (uint32_t)len);
    head[4] = (unsigned char)type;

    /* The header goes alone, with the descriptors on its first byte. */
    struct iovec iov = {.iov_base = head, .iov_len = sizeof head};
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    union {
        char buf[CMSG_SPACE(sizeof(int) * VELO_DAEMON_RUN_FDS)];
        struct cmsghdr align;
    } ctl;
    if (nfds > 0) {
        memset(&ctl, 0, sizeof ctl);
        msg.msg_control = ctl.buf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfds);
        struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfds);
        memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)nfds);
    }
    ssize_t sent;
    do {
        sent = sendmsg(fd, &msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    if (sent <= 0) {
        return false;
    }
    /* A stream socket may take fewer: the rest goes without descriptors. */
    size_t done = (size_t)sent;
    while (done < sizeof head) {
        ssize_t w = send(fd, head + done, sizeof head - done, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            return false;
        }
        done += (size_t)w;
    }
    const unsigned char *p = body;
    done = 0;
    while (done < len) {
        ssize_t w = send(fd, p + done, len - done, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            return false;
        }
        done += (size_t)w;
    }
    return true;
}

void
velo_daemon_inbox_init(velo_daemon_inbox_t *in)
{
    memset(in, 0, sizeof *in);
}

void
velo_daemon_inbox_destroy(velo_daemon_inbox_t *in)
{
    if (in == NULL) {
        return;
    }
    free(in->buf);
    for (int i = 0; i < in->nfds; i++) {
        if (in->fds[i] >= 0) {
            close(in->fds[i]);
        }
    }
    memset(in, 0, sizeof *in);
}

/* The length of the whole front message, or 0 while its header is short. */
static size_t
front_size(const velo_daemon_inbox_t *in)
{
    if (in->len < DAEMON_HEADER) {
        return 0;
    }
    return DAEMON_HEADER + velo_daemon_get_u32(in->buf);
}

/* Keeps the descriptors of one control message: as many as fit, the rest
 * closed and marked. */
static void
keep_fds(velo_daemon_inbox_t *in, struct msghdr *msg)
{
    const int cap = (int)(sizeof in->fds / sizeof in->fds[0]);
    for (struct cmsghdr *c = CMSG_FIRSTHDR(msg); c != NULL;
         c = CMSG_NXTHDR(msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
            c->cmsg_len < CMSG_LEN(0)) {
            continue;
        }
        size_t n = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < n; i++) {
            int fd;
            memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof fd);
            (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
            if (in->nfds < cap) {
                in->fds[in->nfds++] = fd;
            } else {
                close(fd);
                in->overflow = true;
            }
        }
    }
}

velo_daemon_read_t
velo_daemon_inbox_read(int fd, velo_daemon_inbox_t *in)
{
    for (;;) {
        size_t want = front_size(in);
        if (want != 0 && want - DAEMON_HEADER > VELO_DAEMON_MAX_BODY) {
            return VELO_DAEMON_READ_ERROR;
        }
        if (want != 0 && in->len >= want) {
            return VELO_DAEMON_READ_READY;
        }
        /* Up to the header, then up to the body's end: never past the front
         * message, so the descriptors of the next one stay in the socket. */
        size_t need = want == 0 ? DAEMON_HEADER - in->len : want - in->len;
        if (in->len + need > in->cap) {
            size_t cap = in->cap == 0 ? 256 : in->cap;
            while (cap < in->len + need) {
                cap *= 2;
            }
            unsigned char *grown = realloc(in->buf, cap);
            if (grown == NULL) {
                return VELO_DAEMON_READ_ERROR;
            }
            in->buf = grown;
            in->cap = cap;
        }
        struct iovec iov = {.iov_base = in->buf + in->len, .iov_len = need};
        union {
            char buf[CMSG_SPACE(sizeof(int) * (VELO_DAEMON_RUN_FDS + 4))];
            struct cmsghdr align;
        } ctl;
        struct msghdr msg;
        memset(&msg, 0, sizeof msg);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = ctl.buf;
        msg.msg_controllen = sizeof ctl.buf;
#if defined(MSG_CMSG_CLOEXEC)
        ssize_t got = recvmsg(fd, &msg, MSG_CMSG_CLOEXEC);
#else
        ssize_t got = recvmsg(fd, &msg, 0);
#endif
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno == EAGAIN || errno == EWOULDBLOCK
                       ? VELO_DAEMON_READ_AGAIN
                       : VELO_DAEMON_READ_ERROR;
        }
        keep_fds(in, &msg);
        if ((msg.msg_flags & MSG_CTRUNC) != 0) {
            in->overflow = true;
        }
        if (got == 0) {
            return VELO_DAEMON_READ_EOF;
        }
        in->len += (size_t)got;
    }
}

bool
velo_daemon_inbox_take(const velo_daemon_inbox_t *in, int *type,
                       const unsigned char **body, size_t *len)
{
    size_t want = front_size(in);
    if (want == 0 || in->len < want) {
        return false;
    }
    *type = in->buf[4];
    *body = in->buf + DAEMON_HEADER;
    *len = want - DAEMON_HEADER;
    return true;
}

void
velo_daemon_inbox_drop(velo_daemon_inbox_t *in)
{
    size_t want = front_size(in);
    if (want == 0 || in->len < want) {
        return;
    }
    memmove(in->buf, in->buf + want, in->len - want);
    in->len -= want;
}

#endif /* !_WIN32 */
