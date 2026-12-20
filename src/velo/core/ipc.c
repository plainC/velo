/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ipc.c
 * @brief Length-prefixed framing and AF_UNIX / TCP socket transport.
 */

#include "velo/ipc.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf: a refused listen's address, a port string */
#include <stdlib.h> /* getenv, malloc */
#include <string.h> /* memcpy (peer address text) */

#include "velo/core/ipc_internal.h"
#include "velo/decimal.h"
#include "velo/world.h" /* a listen is refused in a World */

/* True when the running task is in a World: the listen on @p path, or on
 * @p host's @p port, is refused and journaled (velo/world.h). */
static bool
ipc_listen_refused(const char *path, const char *host, int port)
{
    velo_world_t *world = velo_world_current();
    if (world == NULL) {
        return false;
    }
    char addr[300];
    if (path != NULL) {
        snprintf(addr, sizeof addr, "%s", path);
    } else {
        snprintf(addr, sizeof addr, "%s:%d", host != NULL ? host : "", port);
    }
    (void)velo_world_refuse(world, VELO_WORLD_CAP_NET, "listen", addr);
    return true;
}

velo_error_code_t
velo_ipc_listen_error(int fd, velo_error_code_t failure)
{
    switch (fd) {
    case VELO_IPC_DENIED:
        return VELO_ERROR_FILE_DENIED;
    case VELO_IPC_SIMULATED:
        return VELO_ERROR_FILE_SIMULATED;
    default:
        return failure;
    }
}

/* The TCP accept queue depth: @p os_ceiling (SOMAXCONN, which the OS clamps to
 * net.core.somaxconn on Linux), unless VELO_TCP_BACKLOG asks for less, which is
 * how a test gets a queue it can overflow without dialling thousands of
 * clients. */
static int
ipc_tcp_backlog(int os_ceiling)
{
    const char *want = getenv("VELO_TCP_BACKLOG");
    uint32_t n = 0;
    if (want == NULL || !velo_parse_decimal(want, &n)) {
        return os_ceiling;
    }
    return n > 0 && n < (uint32_t)os_ceiling ? (int)n : os_ceiling;
}

void
velo_ipc_encode_len(uint8_t header[VELO_IPC_FRAME_HEADER_LEN], uint32_t len)
{
    header[0] = (uint8_t)(len & 0xFFu);
    header[1] = (uint8_t)((len >> 8) & 0xFFu);
    header[2] = (uint8_t)((len >> 16) & 0xFFu);
    header[3] = (uint8_t)((len >> 24) & 0xFFu);
}

uint32_t
velo_ipc_decode_len(const uint8_t header[VELO_IPC_FRAME_HEADER_LEN])
{
    return (uint32_t)header[0] | ((uint32_t)header[1] << 8) |
           ((uint32_t)header[2] << 16) | ((uint32_t)header[3] << 24);
}

/* The dotted-quad text of the IPv4 address @p a (4 bytes, network order)
 * into @p buf; its length, or -1 when @p cap is too small. */
static int
ipc_format_ip4(const uint8_t *a, char *buf, size_t cap)
{
    int n = snprintf(buf, cap, "%u.%u.%u.%u", (unsigned)a[0], (unsigned)a[1],
                     (unsigned)a[2], (unsigned)a[3]);
    return n < 0 || (size_t)n >= cap ? -1 : n;
}

/* The RFC 5952 text of the IPv6 address @p a (16 bytes, network order) into
 * @p buf: lower-case hex without leading zeros, the longest run of two or
 * more zero groups (the first on a tie) written "::". An IPv4-mapped address
 * is written as IPv4. Its length, or -1 when @p cap is too small. The http
 * stdlib's _ip6_text (_httpaddr.velo) writes the same form: keep them alike. */
static int
ipc_format_ip6(const uint8_t *a, char *buf, size_t cap)
{
    bool mapped = a[10] == 0xFFu && a[11] == 0xFFu;
    for (int i = 0; i < 10 && mapped; i++) {
        mapped = a[i] == 0;
    }
    if (mapped) {
        return ipc_format_ip4(a + 12, buf, cap);
    }
    unsigned group[8];
    for (size_t i = 0; i < 8; i++) {
        group[i] = ((unsigned)a[2 * i] << 8) | (unsigned)a[(2 * i) + 1];
    }
    int best = -1;
    int best_len = 0;
    for (int i = 0; i < 8;) {
        int j = i;
        while (j < 8 && group[j] == 0) {
            j++;
        }
        if (j - i > best_len) {
            best = i;
            best_len = j - i;
        }
        i = j > i ? j : i + 1;
    }
    if (best_len < 2) {
        best = -1;
    }
    char text[VELO_IPC_ADDR_TEXT_MAX];
    size_t n = 0;
    for (int i = 0; i < 8; i++) {
        if (best >= 0 && i >= best && i < best + best_len) {
            if (i == best) {
                text[n++] = ':';
                text[n++] = ':';
            }
            continue;
        }
        if (i > 0 && i != best + best_len) {
            text[n++] = ':';
        }
        int w = snprintf(text + n, sizeof text - n, "%x", group[i]);
        n += (size_t)w; /* 1-4 hex digits; 8 groups fit with room to spare */
    }
    if (n >= cap) {
        return -1;
    }
    memcpy(buf, text, n);
    buf[n] = '\0';
    return (int)n;
}

int
velo_ipc_format_ip(const uint8_t *addr, size_t len, char *buf, size_t cap)
{
    if (addr == NULL || buf == NULL || cap == 0) {
        return -1;
    }
    if (len == 4) {
        return ipc_format_ip4(addr, buf, cap);
    }
    return len == 16 ? ipc_format_ip6(addr, buf, cap) : -1;
}

#if !defined(_WIN32)

#include <arpa/inet.h> /* htonl/htons/ntohs (TCP listen, local port) */
#include <errno.h>
#include <fcntl.h>       /* fcntl/F_GETFL/F_SETFL/O_NONBLOCK (write-once) */
#include <netdb.h>       /* getaddrinfo (TCP connect, host-bound listen) */
#include <netinet/in.h>  /* sockaddr_in/in6 (TCP listen, local port) */
#include <netinet/tcp.h> /* TCP_NODELAY */
#include <poll.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/select.h>
#endif

#include "velo/file.h" /* velo_file_root_resolve_path (the two _rooted arms) */

/* Fill a sockaddr_un for `path`, returning the address length or -1 if the path
 * does not fit the fixed sun_path buffer. */
static int
ipc_fill_addr(struct sockaddr_un *addr, const char *path)
{
    if (path == NULL) {
        return -1;
    }
    size_t path_len = strlen(path);
    if (path_len >= sizeof(addr->sun_path)) {
        return -1;
    }
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    /* path_len < sizeof(sun_path) (checked); memset left the trailing NUL. */
    memcpy(addr->sun_path, path, path_len);
    return (int)(offsetof(struct sockaddr_un, sun_path) + path_len + 1);
}

/* A small write must not wait for the ack of the one before it (Nagle against
 * the peer's delayed ack costs ~40 ms on a keep-alive answer sent in pieces).
 * Best effort: a socket that takes no TCP option (AF_UNIX) is left alone. */
static void
ipc_set_nodelay(int fd)
{
    int on = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

/* An AF_UNIX listener queues two connects: Linux holds backlog + 1 and
 * macOS exactly the backlog, refusing the next connect outright. */
#if defined(__APPLE__)
#define IPC_UNIX_BACKLOG 2
#else
#define IPC_UNIX_BACKLOG 1
#endif

int
velo_ipc_listen(const char *path)
{
    struct sockaddr_un addr;
    int addr_len = ipc_fill_addr(&addr, path);
    if (addr_len < 0) {
        return -1;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }

    /* A leftover socket file from a crashed run would make bind() fail with
     * EADDRINUSE; the caller owns the path, so clearing it here is safe. */
    unlink(path);

    if (bind(fd, (struct sockaddr *)&addr, (socklen_t)addr_len) < 0 ||
        listen(fd, IPC_UNIX_BACKLOG) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int
velo_ipc_connect(const char *path)
{
    struct sockaddr_un addr;
    int addr_len = ipc_fill_addr(&addr, path);
    if (addr_len < 0) {
        return -1;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }

    if (connect(fd, (struct sockaddr *)&addr, (socklen_t)addr_len) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int
velo_ipc_listen_rooted(const char *path)
{
    if (path == NULL) {
        return -1;
    }
    if (ipc_listen_refused(path, NULL, 0)) {
        return VELO_IPC_SIMULATED;
    }
    char resolved[VELO_FILE_PATH_MAX];
    if (velo_file_root_resolve_path(path, true, resolved, sizeof resolved) !=
        VELO_SUCCESS) {
        return VELO_IPC_DENIED; /* policy refusal, distinct from -1 */
    }
    return velo_ipc_listen(resolved);
}

/* Listen backlog of a shared listener; the kernel clamps it to
 * net.core.somaxconn. */
#define IPC_SHARED_BACKLOG 4096

static bool
ipc_set_reuse_port(int fd)
{
#if defined(__linux__) && defined(SO_REUSEPORT)
    int on = 1;
    return setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == 0;
#else
    (void)fd;
    return false;
#endif
}

/* Whether @p sa is the IPv6 wildcard "::", the one address a host-bound
 * listener keeps dual-stack (as the "" path does); a specific IPv6 address
 * stays IPv6-only. */
static bool
ipc_addr_is_any6(const struct sockaddr *sa)
{
    return sa->sa_family == AF_INET6 &&
           IN6_IS_ADDR_UNSPECIFIED(
               &((const struct sockaddr_in6 *)sa)->sin6_addr);
}

/* Binds and listens on @p host, a numeric IPv4/IPv6 address (never a name:
 * a lookup would block the scheduler thread), with SO_REUSEPORT when
 * @p reuse_port. */
static int
ipc_listen_tcp_resolved(const char *host, int port, bool reuse_port,
                        int backlog)
{
    char portstr[6];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST | AI_NUMERICSERV;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) {
        return -1;
    }
    int on = 1;
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        if (ipc_addr_is_any6(ai->ai_addr)) {
            int off = 0;
            (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
        }
        if ((!reuse_port || ipc_set_reuse_port(fd)) &&
            bind(fd, ai->ai_addr, ai->ai_addrlen) == 0 &&
            listen(fd, backlog) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

/* Binds and listens on @p port of @p host (NULL or "" = every interface),
 * with SO_REUSEPORT when @p reuse_port. */
static int
ipc_listen_tcp_bound(const char *host, int port, bool reuse_port, int backlog)
{
    /* 0 is an EPHEMERAL bind (the OS picks; velo_ipc_local_port reads it
     * back); anything else outside 1..65535 is an error. */
    if (port < 0 || port > 65535) {
        return -1;
    }
    if (host != NULL && host[0] != '\0') {
        return ipc_listen_tcp_resolved(host, port, reuse_port, backlog);
    }
    /* SO_REUSEADDR so a restart can re-bind the port immediately (TIME_WAIT).
     */
    int on = 1;
    /* Prefer a dual-stack IPv6 listener: one socket accepts both IPv6 and
     * IPv4-mapped clients. IPV6_V6ONLY is set to 0 EXPLICITLY because the
     * default varies (0 on Linux but overridable via the bindv6only sysctl; 1
     * on *BSD). Fall back to an IPv4-only listener if IPv6 is unavailable (a
     * host with IPv6 disabled), so TCP listen keeps working everywhere. */
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (fd >= 0) {
        (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        if (reuse_port && !ipc_set_reuse_port(fd)) {
            close(fd);
            return -1;
        }
        int off = 0;
        (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
        struct sockaddr_in6 addr6;
        memset(&addr6, 0, sizeof(addr6));
        addr6.sin6_family = AF_INET6;
        addr6.sin6_addr = in6addr_any;
        addr6.sin6_port = htons((uint16_t)port);
        if (bind(fd, (struct sockaddr *)&addr6, sizeof(addr6)) == 0 &&
            listen(fd, backlog) == 0) {
            return fd;
        }
        close(fd);
    }
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (reuse_port && !ipc_set_reuse_port(fd)) {
        close(fd);
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(fd, backlog) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int
velo_ipc_listen_tcp(int port)
{
    return velo_ipc_listen_tcp_host(NULL, port);
}

int
velo_ipc_listen_tcp_host(const char *host, int port)
{
    if (ipc_listen_refused(NULL, host, port)) {
        return VELO_IPC_SIMULATED;
    }
    return ipc_listen_tcp_bound(host, port, false, ipc_tcp_backlog(SOMAXCONN));
}

int
velo_ipc_listen_tcp_shared(int port)
{
    return velo_ipc_listen_tcp_shared_host(NULL, port);
}

int
velo_ipc_listen_tcp_shared_host(const char *host, int port)
{
    if (ipc_listen_refused(NULL, host, port)) {
        return VELO_IPC_SIMULATED;
    }
    return ipc_listen_tcp_bound(host, port, true, IPC_SHARED_BACKLOG);
}

int
velo_ipc_local_port(int fd)
{
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    memset(&ss, 0, sizeof(ss));
    if (getsockname(fd, (struct sockaddr *)&ss, &len) < 0) {
        return -1;
    }
    if (ss.ss_family == AF_INET6) {
        return (int)ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
    }
    if (ss.ss_family == AF_INET) {
        return (int)ntohs(((struct sockaddr_in *)&ss)->sin_port);
    }
    return 0; /* AF_UNIX: no TCP port */
}

int
velo_ipc_peer_addr(int fd, char *buf, size_t cap)
{
    if (fd < 0 || buf == NULL || cap == 0) {
        return -1;
    }
    buf[0] = '\0';
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    memset(&ss, 0, sizeof(ss));
    if (getpeername(fd, (struct sockaddr *)&ss, &len) < 0) {
        /* A peer reset away: ENOTCONN (Linux), EINVAL (macOS), ECONNRESET
         * (FreeBSD). */
        return errno == ENOTCONN || errno == EINVAL || errno == ECONNRESET ? 0
                                                                           : -1;
    }
    if (ss.ss_family == AF_INET6) {
        return ipc_format_ip6(((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr,
                              buf, cap);
    }
    if (ss.ss_family == AF_INET) {
        const struct in_addr *v4 = &((struct sockaddr_in *)&ss)->sin_addr;
        return ipc_format_ip4((const uint8_t *)&v4->s_addr, buf, cap);
    }
    return 0; /* AF_UNIX: no IP peer */
}

int
velo_ipc_connect_tcp(const char *host, int port)
{
    if (host == NULL || port <= 0 || port > 65535) {
        return -1;
    }
    char portstr[6];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; /* resolve IPv4 (A) + IPv6 (AAAA); try each */
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) {
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            ipc_set_nodelay(fd);
            break; /* connected */
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

struct velo_ipc_addrs {
    struct addrinfo *head;
    struct addrinfo *next;
};

int
velo_ipc_addrs_resolve(const char *host, int port, bool numeric_only,
                       velo_ipc_addrs_t **out)
{
    if (host == NULL || out == NULL || port <= 0 || port > 65535) {
        return -1;
    }
    velo_ipc_addrs_t *a = malloc(sizeof(*a));
    if (a == NULL) {
        return -1;
    }
    char portstr[6];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = numeric_only ? AI_NUMERICHOST | AI_NUMERICSERV : 0;
    if (getaddrinfo(host, portstr, &hints, &a->head) != 0) {
        free(a);
        return numeric_only ? 1 : -1;
    }
    a->next = a->head;
    *out = a;
    return 0;
}

void
velo_ipc_addrs_destroy(velo_ipc_addrs_t *addrs)
{
    if (addrs != NULL) {
        freeaddrinfo(addrs->head);
        free(addrs);
    }
}

int
velo_ipc_addrs_connect_next(velo_ipc_addrs_t *addrs, int *out_fd)
{
    while (addrs->next != NULL) {
        struct addrinfo *ai = addrs->next;
        addrs->next = ai->ai_next;
        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (velo_ipc_set_nonblocking(fd) != 0) {
            close(fd);
            continue;
        }
        ipc_set_nodelay(fd);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            *out_fd = fd;
            return 0;
        }
        /* EINTR: the handshake carries on, as after EINPROGRESS. */
        if (errno == EINPROGRESS || errno == EINTR) {
            *out_fd = fd;
            return 1;
        }
        close(fd);
    }
    return -1;
}

int
velo_ipc_connect_finished(int fd)
{
    int ready = velo_ipc_poll_out(fd, 0);
    return ready > 0 ? 1 : ready;
}

int
velo_ipc_connect_error(int fd)
{
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0) {
        return -1;
    }
    return err;
}

int
velo_ipc_connect_unix_try(const char *path, int *out_fd)
{
    if (path == NULL) {
        return -1;
    }
    char resolved[VELO_FILE_PATH_MAX];
    if (velo_file_root_resolve_path(path, false, resolved, sizeof resolved) !=
        VELO_SUCCESS) {
        return VELO_IPC_DENIED;
    }
    struct sockaddr_un addr;
    int addr_len = ipc_fill_addr(&addr, resolved);
    if (addr_len < 0) {
        return -1;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (velo_ipc_set_nonblocking(fd) != 0) {
        close(fd);
        return -1;
    }
    /* AF_UNIX connects at once or not at all: a full listen queue is EAGAIN,
     * and nothing makes the socket pollable for room in that queue. */
    if (connect(fd, (struct sockaddr *)&addr, (socklen_t)addr_len) != 0) {
        int rc = errno == EAGAIN || errno == EINTR ? 1 : -1;
#if defined(__APPLE__)
        /* macOS refuses a connect to a full queue rather than EAGAIN. */
        if (errno == ECONNREFUSED) {
            rc = VELO_IPC_REFUSED;
        }
#endif
        close(fd);
        return rc;
    }
    if (velo_ipc_set_blocking(fd) != 0) {
        close(fd);
        return -1;
    }
    *out_fd = fd;
    return 0;
}

int
velo_ipc_accept(int listen_fd)
{
    int fd;
    do {
        fd = accept(listen_fd, NULL, NULL);
    } while (fd < 0 && errno == EINTR);
    if (fd >= 0) {
        ipc_set_nodelay(fd);
    }
    return fd;
}

#if defined(__APPLE__)
/* macOS's poll() never reports a FIFO's last writer leaving (no POLLHUP, no
 * POLLIN at EOF) and answers POLLNVAL for a terminal; select() reports both.
 * So there a FIFO, a pipe or a character device waits in select(). */
static bool
ipc_waits_in_select(int fd)
{
    struct stat st;
    return fd >= 0 && fd < FD_SETSIZE && fstat(fd, &st) == 0 &&
           (S_ISFIFO(st.st_mode) || S_ISCHR(st.st_mode));
}

/* select() on one descriptor, once: 1 ready, 0 timed out, -1 failed (errno
 * EINTR for a signal). */
static int
ipc_select_once(int fd, bool out, int timeout_ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int n = select(fd + 1, out ? NULL : &set, out ? &set : NULL, NULL,
                   timeout_ms < 0 ? NULL : &tv);
    return n < 0 ? -1 : (n > 0 ? 1 : 0);
}

/* select() on one descriptor: 1 ready, 0 timed out, -1 failed. */
static int
ipc_select_one(int fd, bool out, int timeout_ms)
{
    int n;
    do {
        n = ipc_select_once(fd, out, timeout_ms);
    } while (n < 0 && errno == EINTR);
    return n;
}
#endif

int
velo_ipc_poll_in(int fd, int timeout_ms)
{
#if defined(__APPLE__)
    if (ipc_waits_in_select(fd)) {
        return ipc_select_one(fd, false, timeout_ms);
    }
#endif
    struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
    int ready;
    do {
        ready = poll(&pfd, 1, timeout_ms);
    } while (ready < 0 && errno == EINTR);
    if (ready < 0) {
        return -1;
    }
    if (ready == 0) {
        return 0;
    }
    return (pfd.revents & (POLLIN | POLLHUP | POLLERR)) ? 1 : 0;
}

int
velo_ipc_poll_in_or_invalid(int fd, int timeout_ms)
{
#if defined(__APPLE__)
    if (ipc_waits_in_select(fd)) {
        return ipc_select_one(fd, false, timeout_ms);
    }
#endif
    struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
    int ready;
    do {
        ready = poll(&pfd, 1, timeout_ms);
    } while (ready < 0 && errno == EINTR);
    if (ready < 0) {
        return -1;
    }
    if (ready == 0) {
        return 0;
    }
    /* POLLNVAL too: the io registry's own wake mask (io.c) counts it. */
    return (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) ? 1 : 0;
}

int
velo_ipc_poll_out(int fd, int timeout_ms)
{
#if defined(__APPLE__)
    if (ipc_waits_in_select(fd)) {
        return ipc_select_one(fd, true, timeout_ms);
    }
#endif
    struct pollfd pfd = {.fd = fd, .events = POLLOUT, .revents = 0};
    int ready;
    do {
        ready = poll(&pfd, 1, timeout_ms);
    } while (ready < 0 && errno == EINTR);
    if (ready < 0) {
        return -1;
    }
    if (ready == 0) {
        return 0;
    }
    return (pfd.revents & (POLLOUT | POLLHUP | POLLERR)) ? 1 : 0;
}

int
velo_ipc_wait_interruptible(int fd, bool out)
{
    int ready;
#if defined(__APPLE__)
    if (ipc_waits_in_select(fd)) {
        ready = ipc_select_once(fd, out, -1);
        return ready < 0 && errno == EINTR ? 0 : ready;
    }
#endif
    struct pollfd pfd = {
        .fd = fd, .events = out ? POLLOUT : POLLIN, .revents = 0};
    ready = poll(&pfd, 1, -1);
    if (ready < 0) {
        return errno == EINTR ? 0 : -1;
    }
    return ready > 0 ? 1 : 0;
}

/* Write exactly `len` bytes, retrying short writes and EINTR. Returns 0 on
 * success, -1 on error or peer close. */
static int
ipc_write_all(int fd, const uint8_t *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

/* Read exactly `len` bytes. Returns 1 on success, 0 on clean EOF before any
 * byte of this chunk, -1 on error or a partial-then-closed read. */
static int
ipc_read_all(int fd, uint8_t *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            /* Clean EOF only if it lands on a frame boundary. */
            return off == 0 ? 0 : -1;
        }
        off += (size_t)n;
    }
    return 1;
}

int
velo_ipc_read(int fd, void *buf, uint32_t cap, uint32_t *out_len)
{
    if (cap == 0) {
        *out_len = 0;
        return 0;
    }
    ssize_t n;
    do {
        n = read(fd, buf, cap);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        return -1;
    }
    *out_len = (uint32_t)n; /* n == 0 is a clean EOF, not an error */
    return 0;
}

int
velo_ipc_write_once(int fd, const void *payload, uint32_t len,
                    uint32_t *out_len)
{
    if (len == 0) {
        *out_len = 0;
        return 0;
    }
    ssize_t n;
    do {
        n = write(fd, payload, len);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            /* The caller just polled writable (the parked sock_write,
             * through velo_ipc_write_nowait): a genuine
             * EAGAIN here is a narrow race, not a peer/fd failure -- the
             * send buffer had SOME room when polled but filled again
             * before this call ran. Report zero progress, not an error,
             * so the caller's poll-then-write loop simply tries again
             * rather than surfacing a spurious IoError. */
            *out_len = 0;
            return 0;
        }
        return -1;
    }
    *out_len = (uint32_t)n;
    return 0;
}

int
velo_ipc_write_nowait(int fd, const void *payload, uint32_t len,
                      uint32_t *out_len)
{
    if (len == 0) {
        *out_len = 0;
        return 0;
    }
#if defined(__linux__)
    /* MSG_DONTWAIT is honoured on a blocking socket only here: macOS blocks
     * in send(2) once the buffer is full (a stream socket of either family),
     * whatever the flag says. */
    ssize_t n;
    do {
        n = send(fd, payload, len, MSG_DONTWAIT | MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n >= 0) {
        *out_len = (uint32_t)n;
        return 0;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
        *out_len = 0;
        return 0;
    }
    if (errno != ENOTSOCK) {
        return -1;
    }
#endif
    /* A pipe, or a socket off Linux: non-blocking for this one write only. */
    int mode = fcntl(fd, F_GETFL, 0);
    if (mode < 0) {
        return -1;
    }
    bool flip = (mode & O_NONBLOCK) == 0;
    if (flip && fcntl(fd, F_SETFL, mode | O_NONBLOCK) != 0) {
        return -1;
    }
    int rc;
#if defined(MSG_NOSIGNAL)
    /* A socket still sends without SIGPIPE; a pipe falls to write(2). */
    ssize_t sn;
    do {
        sn = send(fd, payload, len, MSG_NOSIGNAL);
    } while (sn < 0 && errno == EINTR);
    if (sn >= 0) {
        *out_len = (uint32_t)sn;
        rc = 0;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
        *out_len = 0;
        rc = 0;
    } else if (errno == ENOTSOCK) {
        rc = velo_ipc_write_once(fd, payload, len, out_len);
    } else {
        rc = -1;
    }
#else
    rc = velo_ipc_write_once(fd, payload, len, out_len);
#endif
    int saved = errno;
    if (flip) {
        (void)fcntl(fd, F_SETFL, mode);
    }
    errno = saved;
    return rc;
}

int
velo_ipc_accept_failure(void)
{
    switch (errno) {
    case EMFILE:
    case ENFILE:
    case ENOBUFS:
    case ENOMEM:
        return VELO_IPC_ACCEPT_EXHAUSTED;
    /* accept(2) passes a pending connection's network error on; the peer is
     * gone, the listener is fine. */
    case ECONNABORTED:
    case EPROTO:
    case EPERM:
    case EAGAIN:
#if EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
    case ENETDOWN:
    case ENOPROTOOPT:
    case EHOSTUNREACH:
    case EOPNOTSUPP:
    case ENETUNREACH:
#if defined(ENONET)
    case ENONET:
#endif
#if defined(EHOSTDOWN)
    case EHOSTDOWN:
#endif
        return VELO_IPC_ACCEPT_PEER_GONE;
    default:
        return 0;
    }
}

velo_error_code_t
velo_ipc_write_failure(void)
{
    return errno == EPIPE || errno == ECONNRESET || errno == ECONNABORTED
               ? VELO_ERROR_SOCKET_WRITE
               : VELO_ERROR_SOCKET_WRITE_FD;
}

int
velo_ipc_set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    if ((flags & O_NONBLOCK) != 0) {
        return 0; /* already non-blocking -- nothing to do */
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 ? 0 : -1;
}

int
velo_ipc_blocking_view(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    struct stat st;
    if (flags < 0 || fstat(fd, &st) != 0) {
        return -1;
    }
    bool blocking = (flags & O_NONBLOCK) == 0;
    /* A FIFO still blocking here may turn non-blocking at its first use in
     * this process: where a second open exists, the view never shares it. */
    bool reopen_fifo = false;
#if defined(__linux__)
    reopen_fifo = S_ISFIFO(st.st_mode);
#endif
    if ((blocking && !reopen_fifo) ||
        !(S_ISFIFO(st.st_mode) || S_ISCHR(st.st_mode))) {
        return fcntl(fd, F_DUPFD_CLOEXEC, 3);
    }
    int view = -1;
#if defined(__linux__)
    char path[32];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    /* O_NONBLOCK spares the open of a FIFO with no peer; a fresh description
     * then clears it for good. */
    view = open(path, (flags & O_ACCMODE) | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (view >= 0 && fcntl(view, F_SETFL, 0) != 0) {
        close(view);
        return -1;
    }
    if (view < 0 && blocking) {
        return fcntl(fd, F_DUPFD_CLOEXEC, 3); /* blocking already */
    }
#endif
    if (view < 0 && S_ISCHR(st.st_mode)) {
        /* No /proc: a terminal opens by its name too. One another user owns
         * opens neither way, and is the shared file, as it is. */
        char name[256];
        view = ttyname_r(fd, name, sizeof(name)) == 0
                   ? open(name, (flags & O_ACCMODE) | O_NOCTTY | O_CLOEXEC)
                   : -1;
        return view >= 0 ? view : fcntl(fd, F_DUPFD_CLOEXEC, 3);
    }
#if !defined(__linux__)
    /* No second open of a pipe without /proc: a dup, still non-blocking, the
     * Windows posture. Its reader waits out EAGAIN (velo_ipc_poll_in). */
    view = fcntl(fd, F_DUPFD_CLOEXEC, 3);
#endif
    return view;
}

int
velo_ipc_set_blocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    if ((flags & O_NONBLOCK) == 0) {
        return 0; /* already blocking */
    }
    return fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) == 0 ? 0 : -1;
}

int
velo_ipc_shutdown_write(int fd)
{
    if (fd < 0) {
        return -1;
    }
    return shutdown(fd, SHUT_WR);
}

void
velo_ipc_close(int fd)
{
    if (fd >= 0) {
        close(fd);
    }
}

int
velo_ipc_pair(int out[2])
{
    if (out == NULL) {
        return -1;
    }
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        return -1;
    }
    out[0] = sv[0];
    out[1] = sv[1];
    return 0;
}

#else /* _WIN32: the Winsock arm */

/* NO explicit <windows.h>: winsock2.h includes it itself (InitOnceExecuteOnce
 * and SetHandleInformation come from there), and a separate include would be
 * sorted AHEAD of winsock2.h by clang-format's include regrouping — windows.h
 * first drags in the legacy winsock.h, whose declarations collide. */
#include <errno.h>
#include <io.h>     /* _dup, _close */
#include <limits.h> /* INT_MAX (ipc_io_len) */
#include <stddef.h>
#include <winsock2.h> /* sockets, WSAPoll, ioctlsocket; pulls windows.h */
#include <ws2tcpip.h> /* getaddrinfo, IPV6_V6ONLY, in6addr_any */

/* ---- Once-per-process Winsock start-up (DEC-129-2) ---------------------
 *
 * Lazy, from every socket-CREATING entry (listen_tcp, connect_tcp, pair) and
 * from velo_scheduler_io_init (which builds the wakeup pair through
 * velo_ipc_pair). NEVER WSACleanup: it resets every socket still open
 * underneath its owner, and no driver can prove it runs after every
 * pool-freeing path; process exit reclaims (libuv and Go do exactly this).
 * src/velo/core/sync.h has no once primitive and this is the only
 * Windows-only lazy init, so it uses the OS's own (design doc 6: lift it into
 * sync.h if a second one appears). */
static INIT_ONCE ipc_wsa_once = INIT_ONCE_STATIC_INIT;
static int ipc_wsa_rc = -1; /* written once, inside the once callback */

static BOOL CALLBACK
ipc_wsa_startup_once(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    WSADATA wsa;
    ipc_wsa_rc = WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
    return TRUE; /* run once even on failure: a retry would fail the same way */
}

static int
ipc_platform_init(void)
{
    if (!InitOnceExecuteOnce(&ipc_wsa_once, ipc_wsa_startup_once, NULL, NULL)) {
        return -1;
    }
    return ipc_wsa_rc;
}

/* As the POSIX arm's ipc_set_nodelay: best effort, a small write must not
 * wait for the ack of the one before it. */
static void
ipc_set_nodelay(SOCKET s)
{
    int on = 1;
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&on,
                     sizeof(on));
}

/* ---- The int fd surface over a SOCKET (DEC-129-1) ----------------------
 *
 * The whole runtime (velo_io_waiter_t, the language Socket, the TLS shim, the
 * VM's io_fd, every emitted fd) speaks `int`. A SOCKET is a UINT_PTR handle;
 * in practice a small multiple of 4 (measured 56/64), so it is stored
 * TRUNCATED to int -- OpenSSL's own SSL_set_fd(int) convention -- through
 * this ONE pair of helpers. A handle that does not fit is refused LOUDLY
 * (closed, -1) instead of being silently truncated into someone else's
 * handle. */
static int
ipc_sock_to_fd(SOCKET s)
{
    if (s == INVALID_SOCKET) {
        return -1;
    }
    if (s >= (SOCKET)VELO_IPC_PIPE_MARK) {
        (void)closesocket(s);
        return -1;
    }
    return (int)s;
}

static SOCKET
ipc_fd_to_sock(int fd)
{
    return fd < 0 ? INVALID_SOCKET
                  : (SOCKET)(uintptr_t)(unsigned)(fd & ~VELO_IPC_PIPE_MARK);
}

/* A pipe end's int, or -1 with @p s closed. */
static int
ipc_sock_to_pipe_fd(SOCKET s)
{
    int fd = ipc_sock_to_fd(s);
    return fd < 0 ? -1 : fd | VELO_IPC_PIPE_MARK;
}

/* The largest single send/recv length: Winsock takes an int. */
static int
ipc_io_len(size_t len)
{
    return len > (size_t)INT_MAX ? INT_MAX : (int)len;
}

/* AF_UNIX stays a refusal on Windows (DEC-129-5): the only in-tree AF_UNIX
 * user is the fork-based --shell, POSIX anyway. -1 is the ordinary bind/
 * connect failure the language surface already turns into an IoError. */
int
velo_ipc_listen(const char *path)
{
    (void)path;
    return -1;
}

int
velo_ipc_connect(const char *path)
{
    (void)path;
    return -1;
}

int
velo_ipc_listen_rooted(const char *path)
{
    if (path != NULL && ipc_listen_refused(path, NULL, 0)) {
        return VELO_IPC_SIMULATED;
    }
    return -1;
}

/* Whether @p sa is the IPv6 wildcard "::", the one address a host-bound
 * listener keeps dual-stack (as the "" path does); a specific IPv6 address
 * stays IPv6-only. */
static bool
ipc_addr_is_any6(const struct sockaddr *sa)
{
    return sa->sa_family == AF_INET6 &&
           IN6_IS_ADDR_UNSPECIFIED(
               &((const struct sockaddr_in6 *)sa)->sin6_addr);
}

/* Binds and listens on @p host, a numeric IPv4/IPv6 address, as the POSIX
 * twin does; SO_EXCLUSIVEADDRUSE as below. */
static int
ipc_listen_tcp_resolved(const char *host, int port)
{
    char portstr[6];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST | AI_NUMERICSERV;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) {
        return -1;
    }
    int on = 1;
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) {
            continue;
        }
        (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on,
                         (int)sizeof(on));
        if (ipc_addr_is_any6(ai->ai_addr)) {
            int off = 0;
            (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off,
                             (int)sizeof(off));
        }
        if (bind(s, ai->ai_addr, (int)ai->ai_addrlen) == 0 &&
            listen(s, ipc_tcp_backlog(SOMAXCONN)) == 0) {
            fd = ipc_sock_to_fd(s);
            break;
        }
        (void)closesocket(s);
    }
    freeaddrinfo(res);
    return fd;
}

int
velo_ipc_listen_tcp(int port)
{
    return velo_ipc_listen_tcp_host(NULL, port);
}

int
velo_ipc_listen_tcp_host(const char *host, int port)
{
    if (ipc_listen_refused(NULL, host, port)) {
        return VELO_IPC_SIMULATED;
    }
    /* 0 is an EPHEMERAL bind, exactly as on POSIX. */
    if (port < 0 || port > 65535) {
        return -1;
    }
    if (ipc_platform_init() != 0) {
        return -1;
    }
    if (host != NULL && host[0] != '\0') {
        return ipc_listen_tcp_resolved(host, port);
    }
    /* SO_EXCLUSIVEADDRUSE, NOT SO_REUSEADDR (DEC-129-4): on Windows the
     * latter lets a second bind HIJACK a live port (and there is no
     * TIME_WAIT re-bind problem for it to solve). setsockopt takes a
     * `const char *` here. */
    int on = 1;
    SOCKET s = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
        (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on,
                         (int)sizeof(on));
        int off = 0;
        (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off,
                         (int)sizeof(off));
        struct sockaddr_in6 addr6;
        memset(&addr6, 0, sizeof(addr6));
        addr6.sin6_family = AF_INET6;
        addr6.sin6_addr = in6addr_any;
        addr6.sin6_port = htons((u_short)port);
        if (bind(s, (struct sockaddr *)&addr6, (int)sizeof(addr6)) == 0 &&
            listen(s, ipc_tcp_backlog(SOMAXCONN)) == 0) {
            return ipc_sock_to_fd(s);
        }
        (void)closesocket(s);
    }
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return -1;
    }
    (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on,
                     (int)sizeof(on));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((u_short)port);
    if (bind(s, (struct sockaddr *)&addr, (int)sizeof(addr)) != 0 ||
        listen(s, ipc_tcp_backlog(SOMAXCONN)) != 0) {
        (void)closesocket(s);
        return -1;
    }
    return ipc_sock_to_fd(s);
}

int
velo_ipc_listen_tcp_shared(int port)
{
    return velo_ipc_listen_tcp_shared_host(NULL, port);
}

int
velo_ipc_listen_tcp_shared_host(const char *host, int port)
{
    if (ipc_listen_refused(NULL, host, port)) {
        return VELO_IPC_SIMULATED;
    }
    return -1; /* no load-balancing SO_REUSEPORT on Windows */
}

int
velo_ipc_local_port(int fd)
{
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_storage ss;
    int len = (int)sizeof(ss);
    memset(&ss, 0, sizeof(ss));
    if (getsockname(ipc_fd_to_sock(fd), (struct sockaddr *)&ss, &len) != 0) {
        return -1; /* a closed or non-socket handle: WSAENOTSOCK */
    }
    if (ss.ss_family == AF_INET6) {
        return (int)ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
    }
    if (ss.ss_family == AF_INET) {
        return (int)ntohs(((struct sockaddr_in *)&ss)->sin_port);
    }
    return 0; /* no TCP port */
}

int
velo_ipc_peer_addr(int fd, char *buf, size_t cap)
{
    if (fd < 0 || buf == NULL || cap == 0) {
        return -1;
    }
    buf[0] = '\0';
    struct sockaddr_storage ss;
    int len = (int)sizeof(ss);
    memset(&ss, 0, sizeof(ss));
    if (getpeername(ipc_fd_to_sock(fd), (struct sockaddr *)&ss, &len) != 0) {
        return WSAGetLastError() == WSAENOTCONN ? 0 : -1;
    }
    if (ss.ss_family == AF_INET6) {
        return ipc_format_ip6(((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr,
                              buf, cap);
    }
    if (ss.ss_family == AF_INET) {
        const struct in_addr *v4 = &((struct sockaddr_in *)&ss)->sin_addr;
        return ipc_format_ip4((const uint8_t *)&v4->s_addr, buf, cap);
    }
    return 0; /* AF_UNIX: no IP peer */
}

int
velo_ipc_connect_tcp(const char *host, int port)
{
    if (host == NULL || port <= 0 || port > 65535) {
        return -1;
    }
    if (ipc_platform_init() != 0) {
        return -1;
    }
    char portstr[6];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; /* resolve IPv4 (A) + IPv6 (AAAA); try each */
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) {
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) {
            continue;
        }
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0) {
            ipc_set_nodelay(s);
            fd = ipc_sock_to_fd(s); /* connected (or refused: does not fit) */
            break;
        }
        (void)closesocket(s);
    }
    freeaddrinfo(res);
    return fd;
}

struct velo_ipc_addrs {
    struct addrinfo *head;
    struct addrinfo *next;
};

int
velo_ipc_addrs_resolve(const char *host, int port, bool numeric_only,
                       velo_ipc_addrs_t **out)
{
    if (host == NULL || out == NULL || port <= 0 || port > 65535 ||
        ipc_platform_init() != 0) {
        return -1;
    }
    velo_ipc_addrs_t *a = malloc(sizeof(*a));
    if (a == NULL) {
        return -1;
    }
    char portstr[6];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = numeric_only ? AI_NUMERICHOST | AI_NUMERICSERV : 0;
    if (getaddrinfo(host, portstr, &hints, &a->head) != 0) {
        free(a);
        return numeric_only ? 1 : -1;
    }
    a->next = a->head;
    *out = a;
    return 0;
}

void
velo_ipc_addrs_destroy(velo_ipc_addrs_t *addrs)
{
    if (addrs != NULL) {
        freeaddrinfo(addrs->head);
        free(addrs);
    }
}

int
velo_ipc_addrs_connect_next(velo_ipc_addrs_t *addrs, int *out_fd)
{
    while (addrs->next != NULL) {
        struct addrinfo *ai = addrs->next;
        addrs->next = ai->ai_next;
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) {
            continue;
        }
        int fd = ipc_sock_to_fd(s); /* closes a handle that does not fit */
        if (fd < 0) {
            continue;
        }
        if (velo_ipc_set_nonblocking(fd) != 0) {
            (void)closesocket(s);
            continue;
        }
        ipc_set_nodelay(s);
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0) {
            *out_fd = fd;
            return 0;
        }
        if (WSAGetLastError() == WSAEWOULDBLOCK) {
            *out_fd = fd;
            return 1;
        }
        (void)closesocket(s);
    }
    return -1;
}

int
velo_ipc_connect_finished(int fd)
{
    SOCKET s = ipc_fd_to_sock(fd);
    fd_set wr;
    fd_set ex;
    FD_ZERO(&wr);
    FD_ZERO(&ex);
    FD_SET(s, &wr);
    FD_SET(s, &ex);
    struct timeval now = {0, 0};
    int ready = select(0, NULL, &wr, &ex, &now); /* nfds: ignored by Winsock */
    if (ready == SOCKET_ERROR) {
        return -1;
    }
    return ready > 0 ? 1 : 0;
}

int
velo_ipc_connect_error(int fd)
{
    int err = 0;
    int len = (int)sizeof(err);
    if (getsockopt(ipc_fd_to_sock(fd), SOL_SOCKET, SO_ERROR, (char *)&err,
                   &len) != 0) {
        return -1;
    }
    return err;
}

/* AF_UNIX stays a refusal here, as in velo_ipc_connect. */
int
velo_ipc_connect_unix_try(const char *path, int *out_fd)
{
    (void)path;
    (void)out_fd;
    return -1;
}

int
velo_ipc_accept(int listen_fd)
{
    if (listen_fd < 0) {
        return -1;
    }
    /* No EINTR loop: Winsock calls are not interrupted by signals. */
    SOCKET c = accept(ipc_fd_to_sock(listen_fd), NULL, NULL);
    if (c != INVALID_SOCKET) {
        ipc_set_nodelay(c);
    }
    return ipc_sock_to_fd(c);
}

/* WSAPoll one socket for `events` (POLLRDNORM / POLLWRNORM -- the spellings
 * MS documents; POLLPRI is WSAEINVAL there). The ready mask adds POLLHUP and
 * POLLERR exactly as the POSIX arm does, so a peer close/error is "ready" and
 * the caller's read/write observes it. */
static int
ipc_poll_one(int fd, short events, int timeout_ms)
{
    if (fd < 0) {
        return -1;
    }
    WSAPOLLFD pfd;
    pfd.fd = ipc_fd_to_sock(fd);
    pfd.events = events;
    pfd.revents = 0;
    int ready = WSAPoll(&pfd, 1, timeout_ms);
    if (ready == SOCKET_ERROR) {
        return -1;
    }
    if (ready == 0) {
        return 0;
    }
    return (pfd.revents & (events | POLLHUP | POLLERR)) ? 1 : 0;
}

int
velo_ipc_poll_in(int fd, int timeout_ms)
{
    return ipc_poll_one(fd, POLLRDNORM, timeout_ms);
}

int
velo_ipc_poll_in_or_invalid(int fd, int timeout_ms)
{
    if (fd < 0) {
        return -1;
    }
    WSAPOLLFD pfd;
    pfd.fd = ipc_fd_to_sock(fd);
    pfd.events = POLLRDNORM;
    pfd.revents = 0;
    int ready = WSAPoll(&pfd, 1, timeout_ms);
    if (ready == SOCKET_ERROR) {
        return -1; /* real Windows fails the call on a closed socket */
    }
    if (ready == 0) {
        return 0;
    }
    /* POLLNVAL too: wine flags a closed socket that way (io.c's comment). */
    return (pfd.revents & (POLLRDNORM | POLLHUP | POLLERR | POLLNVAL)) ? 1 : 0;
}

int
velo_ipc_poll_out(int fd, int timeout_ms)
{
    return ipc_poll_one(fd, POLLWRNORM, timeout_ms);
}

/* Each side's buffer of a pipe: together a Linux pipe's 64 KiB. */
#define IPC_PIPE_BUFFER (32 * 1024)

/* The most one send to @p fd may offer. Windows can take a non-blocking stream
 * send whole past SO_SNDBUF, so a pipe's bound would grow with the largest
 * write. Under wine a send of 64 KiB or more to a pipe end, with a process
 * started meanwhile, lost the close's FIN (cause not seen; 48 KiB and below
 * never did), and a child's stdin pump waited for an EOF that never came. One
 * buffer per send stays below that and bounds the overshoot to one buffer. */
static int
ipc_send_len(int fd, size_t len)
{
    if (velo_ipc_fd_is_pipe(fd) && len > IPC_PIPE_BUFFER) {
        len = IPC_PIPE_BUFFER;
    }
    return ipc_io_len(len);
}

/* What a pipe's write end can hear from its reader. */
typedef enum {
    IPC_PIPE_OPEN,
    IPC_PIPE_GONE,  /* Closed. TCP would take one more write without a word. */
    IPC_PIPE_FAILED /* velo_ipc_pipe_fail, or a socket error of another kind. */
} ipc_pipe_reader_t;

/* Polled first, so it cannot wait: a captured stdin is a language Socket, and a
 * Socket's timed write leaves it blocking. */
static ipc_pipe_reader_t
ipc_pipe_reader(SOCKET s)
{
    WSAPOLLFD pfd;
    pfd.fd = s;
    pfd.events = POLLRDNORM;
    pfd.revents = 0;
    if (WSAPoll(&pfd, 1, 0) <= 0) {
        return IPC_PIPE_OPEN;
    }
    char mark;
    int n = recv(s, &mark, 1, MSG_PEEK);
    if (n > 0) {
        return IPC_PIPE_FAILED;
    }
    if (n == 0) {
        return IPC_PIPE_GONE;
    }
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) {
        return IPC_PIPE_OPEN;
    }
    return err == WSAECONNRESET || err == WSAECONNABORTED || err == WSAESHUTDOWN
               ? IPC_PIPE_GONE
               : IPC_PIPE_FAILED;
}

/* True when a write to @p fd must fail for what its reader said, with the error
 * velo_ipc_write_failure reads. False for a socket that is no pipe end. */
static bool
ipc_pipe_write_refused(int fd)
{
    if (!velo_ipc_fd_is_pipe(fd)) {
        return false;
    }
    ipc_pipe_reader_t reader = ipc_pipe_reader(ipc_fd_to_sock(fd));
    if (reader == IPC_PIPE_OPEN) {
        return false;
    }
    WSASetLastError(reader == IPC_PIPE_GONE ? WSAECONNRESET : WSAEFAULT);
    return true;
}

/* Write exactly `len` bytes, retrying short sends. Returns 0 on success, -1
 * on error or peer close (WSAECONNRESET / WSAECONNABORTED / WSAESHUTDOWN are
 * plain -1, as EPIPE/ECONNRESET are on POSIX). */
static int
ipc_write_all(int fd, const uint8_t *buf, size_t len)
{
    SOCKET s = ipc_fd_to_sock(fd);
    size_t off = 0;
    if (ipc_pipe_write_refused(fd)) {
        return -1;
    }
    while (off < len) {
        int n =
            send(s, (const char *)(buf + off), ipc_send_len(fd, len - off), 0);
        if (n == SOCKET_ERROR || n == 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

/* Read exactly `len` bytes. Returns 1 on success, 0 on clean EOF before any
 * byte of this chunk, -1 on error or a partial-then-closed read. */
static int
ipc_read_all(int fd, uint8_t *buf, size_t len)
{
    SOCKET s = ipc_fd_to_sock(fd);
    size_t off = 0;
    while (off < len) {
        int n = recv(s, (char *)(buf + off), ipc_io_len(len - off), 0);
        if (n == SOCKET_ERROR) {
            return -1;
        }
        if (n == 0) {
            /* Clean EOF only if it lands on a frame boundary. */
            return off == 0 ? 0 : -1;
        }
        off += (size_t)n;
    }
    return 1;
}

int
velo_ipc_read(int fd, void *buf, uint32_t cap, uint32_t *out_len)
{
    if (cap == 0) {
        *out_len = 0;
        return 0;
    }
    int n = recv(ipc_fd_to_sock(fd), (char *)buf, ipc_io_len(cap), 0);
    if (n == SOCKET_ERROR) {
        return -1;
    }
    *out_len = (uint32_t)n; /* n == 0 is a clean EOF, not an error */
    return 0;
}

int
velo_ipc_write_once(int fd, const void *payload, uint32_t len,
                    uint32_t *out_len)
{
    if (len == 0) {
        *out_len = 0;
        return 0;
    }
    if (ipc_pipe_write_refused(fd)) {
        return -1;
    }
    int n = send(ipc_fd_to_sock(fd), (const char *)payload,
                 ipc_send_len(fd, len), 0);
    if (n == SOCKET_ERROR) {
        if (WSAGetLastError() == WSAEWOULDBLOCK) {
            /* The POSIX arm's EAGAIN race, verbatim: polled
             * writable, full again by the time this ran -- zero progress, not
             * an error, so the caller's poll-then-write loop tries again. */
            *out_len = 0;
            return 0;
        }
        return -1;
    }
    *out_len = (uint32_t)n;
    return 0;
}

int
velo_ipc_write_nowait(int fd, const void *payload, uint32_t len,
                      uint32_t *out_len)
{
    if (len == 0) {
        *out_len = 0;
        return 0;
    }
    /* Winsock has no per-call flag: non-blocking for this one send only. */
    (void)velo_ipc_set_nonblocking(fd);
    int rc = velo_ipc_write_once(fd, payload, len, out_len);
    int saved = WSAGetLastError();
    (void)velo_ipc_set_blocking(fd);
    WSASetLastError(saved);
    return rc;
}

int
velo_ipc_accept_failure(void)
{
    int err = WSAGetLastError();
    if (err == WSAEMFILE || err == WSAENOBUFS) {
        return VELO_IPC_ACCEPT_EXHAUSTED;
    }
    if (err == WSAECONNRESET || err == WSAEWOULDBLOCK || err == WSAENETDOWN) {
        return VELO_IPC_ACCEPT_PEER_GONE;
    }
    return 0;
}

velo_error_code_t
velo_ipc_write_failure(void)
{
    int err = WSAGetLastError();
    return err == WSAECONNRESET || err == WSAECONNABORTED || err == WSAESHUTDOWN
               ? VELO_ERROR_SOCKET_WRITE
               : VELO_ERROR_SOCKET_WRITE_FD;
}

/* Windows cannot READ a socket's blocking mode, so both setters set
 * unconditionally; FIONBIO is idempotent, which keeps the POSIX "no-op if
 * already in that mode" contract by construction. */
static int
ipc_set_fionbio(int fd, u_long nonblocking)
{
    if (fd < 0) {
        return -1;
    }
    return ioctlsocket(ipc_fd_to_sock(fd), FIONBIO, &nonblocking) == 0 ? 0 : -1;
}

int
velo_ipc_set_nonblocking(int fd)
{
    return ipc_set_fionbio(fd, 1);
}

int
velo_ipc_set_blocking(int fd)
{
    return ipc_set_fionbio(fd, 0);
}

int
velo_ipc_blocking_view(int fd)
{
    return velo_ipc_fd_dup(fd);
}

int
velo_ipc_fd_dup(int fd)
{
    if (!velo_ipc_fd_is_pipe(fd)) {
        return _dup(fd);
    }
    WSAPROTOCOL_INFOW info;
    if (WSADuplicateSocketW(ipc_fd_to_sock(fd), GetCurrentProcessId(), &info) !=
        0) {
        return -1;
    }
    SOCKET s =
        WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
                   &info, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    int view = ipc_sock_to_pipe_fd(s);
    if (view >= 0 && ipc_set_fionbio(view, 1) != 0) {
        velo_ipc_close(view);
        return -1;
    }
    return view;
}

void
velo_ipc_fd_close(int fd)
{
    if (velo_ipc_fd_is_pipe(fd)) {
        velo_ipc_close(fd);
    } else if (fd >= 0) {
        (void)_close(fd);
    }
}

void
velo_ipc_close_abortive(int fd)
{
    struct linger now = {1, 0};
    (void)setsockopt(ipc_fd_to_sock(fd), SOL_SOCKET, SO_LINGER,
                     (const char *)&now, sizeof(now));
    velo_ipc_close(fd);
}

int
velo_ipc_shutdown_write(int fd)
{
    if (fd < 0) {
        return -1;
    }
    return shutdown(ipc_fd_to_sock(fd), SD_SEND) == 0 ? 0 : -1;
}

void
velo_ipc_close(int fd)
{
    if (fd >= 0) {
        (void)closesocket(ipc_fd_to_sock(fd));
    }
}

/* Whether two socket addresses name the same IPv4 endpoint (the pair's
 * hijack check below; the pair only ever binds 127.0.0.1). */
static bool
ipc_same_v4(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_family == AF_INET && b->sin_family == AF_INET &&
           a->sin_port == b->sin_port &&
           a->sin_addr.s_addr == b->sin_addr.s_addr;
}

/* The loopback-TCP socketpair emulation (CPython's socket.socketpair() recipe
 * for Windows): listen on 127.0.0.1:0, connect, accept, close the listener.
 * The accepted peer is checked to BE our client (a foreign local process
 * could otherwise race a connect onto the ephemeral listener), and neither
 * end is inheritable (the POSIX wakeup pipe's FD_CLOEXEC twin).
 *
 * @p buffer, when not 0, is the size of out[0]'s receive and out[1]'s send
 * buffer, set before the connect, so the window the handshake advertises is
 * already the small one (an accepted socket takes its size from the listener),
 * and an explicit send size turns off Windows' dynamic send buffering. */
static int
ipc_pair_sized(int out[2], int buffer)
{
    if (out == NULL || ipc_platform_init() != 0) {
        return -1;
    }
    SOCKET lst = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (lst == INVALID_SOCKET) {
        return -1;
    }
    SOCKET cli = INVALID_SOCKET;
    SOCKET srv = INVALID_SOCKET;
    struct sockaddr_in cli_name;
    struct sockaddr_in srv_peer;
    int cli_len = (int)sizeof(cli_name);
    int peer_len = (int)sizeof(srv_peer);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    int addr_len = (int)sizeof(addr);
    if (buffer != 0) {
        (void)setsockopt(lst, SOL_SOCKET, SO_RCVBUF, (const char *)&buffer,
                         sizeof(buffer));
    }
    if (bind(lst, (struct sockaddr *)&addr, addr_len) != 0 ||
        listen(lst, 1) != 0 ||
        getsockname(lst, (struct sockaddr *)&addr, &addr_len) != 0) {
        goto fail;
    }
    cli = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (cli != INVALID_SOCKET && buffer != 0) {
        (void)setsockopt(cli, SOL_SOCKET, SO_SNDBUF, (const char *)&buffer,
                         sizeof(buffer));
    }
    if (cli == INVALID_SOCKET ||
        connect(cli, (struct sockaddr *)&addr, (int)sizeof(addr)) != 0) {
        goto fail;
    }
    srv = accept(lst, NULL, NULL);
    if (srv == INVALID_SOCKET) {
        goto fail;
    }
    if (getsockname(cli, (struct sockaddr *)&cli_name, &cli_len) != 0 ||
        getpeername(srv, (struct sockaddr *)&srv_peer, &peer_len) != 0 ||
        !ipc_same_v4(&cli_name, &srv_peer)) {
        goto fail;
    }
    (void)closesocket(lst);
    (void)SetHandleInformation((HANDLE)(uintptr_t)cli, HANDLE_FLAG_INHERIT, 0);
    (void)SetHandleInformation((HANDLE)(uintptr_t)srv, HANDLE_FLAG_INHERIT, 0);
    int a = ipc_sock_to_fd(srv);
    if (a < 0) {
        (void)closesocket(cli);
        return -1;
    }
    int b = ipc_sock_to_fd(cli);
    if (b < 0) {
        (void)closesocket(srv);
        return -1;
    }
    out[0] = a;
    out[1] = b;
    return 0;

fail:;
    /* Keep the failing call's error for the caller's report (the wakeup pair's
     * warning prints it); a successful closesocket need
     * not preserve it. */
    int saved_err = WSAGetLastError();
    if (srv != INVALID_SOCKET) {
        (void)closesocket(srv);
    }
    if (cli != INVALID_SOCKET) {
        (void)closesocket(cli);
    }
    (void)closesocket(lst);
    WSASetLastError(saved_err);
    return -1;
}

int
velo_ipc_pair(int out[2])
{
    return ipc_pair_sized(out, 0);
}

int
velo_ipc_pipe(int out[2])
{
    int ends[2];
    if (ipc_pair_sized(ends, IPC_PIPE_BUFFER) != 0) {
        return -1;
    }
    int rd = ipc_sock_to_pipe_fd(ipc_fd_to_sock(ends[0]));
    if (rd < 0) {
        velo_ipc_close(ends[1]);
        return -1;
    }
    int wr = ipc_sock_to_pipe_fd(ipc_fd_to_sock(ends[1]));
    if (wr < 0) {
        velo_ipc_close(rd);
        return -1;
    }
    int on = 1;
    SOCKET w = ipc_fd_to_sock(wr);
    /* A small print must not wait for an ack of the one before it. */
    (void)setsockopt(w, IPPROTO_TCP, TCP_NODELAY, (const char *)&on,
                     sizeof(on));
    if (ipc_set_fionbio(rd, 1) != 0 || ipc_set_fionbio(wr, 1) != 0) {
        velo_ipc_close(rd);
        velo_ipc_close(wr);
        return -1;
    }
    out[0] = rd;
    out[1] = wr;
    return 0;
}

long
velo_ipc_pipe_read(int fd, void *buf, size_t len)
{
    int n = recv(ipc_fd_to_sock(fd), (char *)buf, ipc_io_len(len), 0);
    if (n != SOCKET_ERROR) {
        return n;
    }
    errno = WSAGetLastError() == WSAEWOULDBLOCK ? EAGAIN : EIO;
    return -1;
}

long
velo_ipc_pipe_write(int fd, const void *buf, size_t len)
{
    SOCKET s = ipc_fd_to_sock(fd);
    ipc_pipe_reader_t reader = ipc_pipe_reader(s);
    if (reader != IPC_PIPE_OPEN) {
        errno = reader == IPC_PIPE_GONE ? EPIPE : EIO;
        return -1;
    }
    int n = send(s, (const char *)buf, ipc_send_len(fd, len), 0);
    if (n != SOCKET_ERROR) {
        return n;
    }
    int err = WSAGetLastError();
    errno =
        err == WSAEWOULDBLOCK ? EAGAIN
        : err == WSAECONNRESET || err == WSAECONNABORTED || err == WSAESHUTDOWN
            ? EPIPE
            : EIO;
    return -1;
}

int
velo_ipc_pipe_write_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        long n = velo_ipc_pipe_write(fd, p, len);
        if (n >= 0) {
            p += n;
            len -= (size_t)n;
        } else if (errno != EAGAIN) {
            return -1;
        } else if (velo_ipc_poll_out(fd, -1) < 0) {
            errno = EIO;
            return -1;
        }
    }
    return 0;
}

void
velo_ipc_pipe_fail(int fd)
{
    (void)send(ipc_fd_to_sock(fd), "!", 1, 0);
}

#endif /* _WIN32 */

/* ---- Framed and unframed whole-buffer I/O (both platforms) -------------
 *
 * Platform-neutral: each arm above supplies ipc_write_all / ipc_read_all
 * over its own system calls; these sit on top of them unchanged. */

int
velo_ipc_send_frame(int fd, const void *payload, uint32_t len)
{
    if (len > VELO_IPC_FRAME_MAX) {
        return -1;
    }
    uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
    velo_ipc_encode_len(header, len);
    if (ipc_write_all(fd, header, sizeof(header)) < 0) {
        return -1;
    }
    if (len > 0 && ipc_write_all(fd, (const uint8_t *)payload, len) < 0) {
        return -1;
    }
    return 0;
}

int
velo_ipc_recv_frame(int fd, void *buf, uint32_t cap, uint32_t *out_len)
{
    uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
    int hr = ipc_read_all(fd, header, sizeof(header));
    if (hr <= 0) {
        return hr; /* 0 = clean EOF, -1 = error */
    }

    uint32_t len = velo_ipc_decode_len(header);
    if (len > cap || len > VELO_IPC_FRAME_MAX) {
        return -1;
    }
    if (len > 0 && ipc_read_all(fd, (uint8_t *)buf, len) != 1) {
        return -1;
    }
    *out_len = len;
    return 1;
}

int
velo_ipc_write(int fd, const void *payload, uint32_t len, uint32_t *out_len)
{
    if (len > 0 && ipc_write_all(fd, (const uint8_t *)payload, len) < 0) {
        *out_len = 0;
        return -1;
    }
    *out_len = len;
    return 0;
}
