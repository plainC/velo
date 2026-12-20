/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ipc.c
 * @brief Unit tests for the length-prefixed framing and the socket transport.
 *
 * The pair-based and TCP cases run on BOTH platforms (gitea #129 S1): their
 * fixture is velo_ipc_pair (socketpair on POSIX, the loopback-TCP emulation
 * on Windows) and every byte moves through velo_ipc_* -- never a raw
 * read/write/close, which is undefined on a Windows SOCKET. Only the
 * --file-root AF_UNIX path pins (and the SIGPIPE plumbing) stay POSIX.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h> /* malloc/free (the short-write-loop pin) */
#include <string.h>
#if defined(_WIN32)
#include <winsock2.h> /* WSASetLastError (the accept-failure classes) */
#include <ws2tcpip.h> /* TCP_NODELAY */
#endif

#include "velo/core/ipc_internal.h" /* velo_ipc_format_ip */
#include "velo/core/thread.h" /* the short-write-loop pin's drain thread */
#include "velo/file.h"        /* velo_file_set_root (the --file-root pins) */
#include "velo/ipc.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
    /* Every --file-root pin below reconfigures the process-wide seam
     * unconditionally, so it does not matter what an earlier test left
     * behind — but clearing it here (mirroring test_file.c's identical
     * tearDown) is what keeps every test ABOVE this comment block running
     * against today's true "no root" behaviour, the regression these pins
     * exist alongside. */
    velo_file_set_root(NULL);
}

/* ---- Framing (pure, all platforms) ------------------------------------- */

/* velo_ipc_connect_unix_try as one int: the fd, or its refusal. */
static int
rooted_dial(const char *path)
{
    int fd = -1;
    int rc = velo_ipc_connect_unix_try(path, &fd);
    return rc == 0 ? fd : rc;
}

void
test_ipc_len_roundtrip(void)
{
    uint32_t cases[] = {0,   1,     127,   128,  255,
                        256, 65535, 65536, 8192, 0xDEADBEEF};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
        velo_ipc_encode_len(header, cases[i]);
        TEST_ASSERT_EQUAL_UINT32(cases[i], velo_ipc_decode_len(header));
    }
}

void
test_ipc_len_is_little_endian(void)
{
    uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
    velo_ipc_encode_len(header, 0x01020304u);
    TEST_ASSERT_EQUAL_UINT8(0x04, header[0]);
    TEST_ASSERT_EQUAL_UINT8(0x03, header[1]);
    TEST_ASSERT_EQUAL_UINT8(0x02, header[2]);
    TEST_ASSERT_EQUAL_UINT8(0x01, header[3]);
}

#if !defined(_WIN32)
#include <arpa/inet.h>   /* htonl/htons (the backlog pin) */
#include <errno.h>       /* EINPROGRESS (the backlog pin) */
#include <fcntl.h>       /* O_NONBLOCK (the backlog pin) */
#include <ifaddrs.h>     /* getifaddrs (the host-bound listen pin) */
#include <netinet/in.h>  /* sockaddr_in (the backlog pin) */
#include <netinet/tcp.h> /* TCP_NODELAY (the no-delay pin) */
#include <poll.h>        /* poll (the backlog pin) */
#include <signal.h>      /* SIGPIPE (the closed-peer pin below) */
#include <sys/socket.h>  /* setsockopt SO_SNDBUF (the short-write-loop pin) */
#include <sys/stat.h>    /* mkdir (the --file-root pins below) */
#include <unistd.h>      /* getpid/unlink/symlink (the AF_UNIX pins below) */
#endif

/* ---- Socket fixtures (both platforms) ----------------------------------- */

static void
pair_open(int fds[2])
{
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(fds));
    TEST_ASSERT_TRUE(fds[0] >= 0 && fds[1] >= 0);
}

/* Send exactly `len` raw (unframed) bytes -- the hand-crafted-header shapes
 * below, which must bypass velo_ipc_send_frame's own framing. */
static void
raw_send(int fd, const void *buf, uint32_t len)
{
    uint32_t wrote = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_write(fd, buf, len, &wrote));
    TEST_ASSERT_EQUAL_UINT32(len, wrote);
}

void
test_ipc_send_recv_frame(void)
{
    int fds[2];
    pair_open(fds);

    const char *msg = "ps\n";
    TEST_ASSERT_EQUAL_INT(
        0, velo_ipc_send_frame(fds[0], msg, (uint32_t)strlen(msg)));

    char buf[64];
    uint32_t len = 0;
    TEST_ASSERT_EQUAL_INT(1,
                          velo_ipc_recv_frame(fds[1], buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)strlen(msg), len);
    TEST_ASSERT_EQUAL_MEMORY(msg, buf, len);

    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}

void
test_ipc_recv_empty_frame(void)
{
    int fds[2];
    pair_open(fds);

    TEST_ASSERT_EQUAL_INT(0, velo_ipc_send_frame(fds[0], NULL, 0));

    char buf[8];
    uint32_t len = 99;
    TEST_ASSERT_EQUAL_INT(1,
                          velo_ipc_recv_frame(fds[1], buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_UINT32(0, len);

    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}

void
test_ipc_recv_eof(void)
{
    int fds[2];
    pair_open(fds);

    velo_ipc_close(fds[0]); /* peer closes without sending */

    char buf[8];
    uint32_t len = 0;
    TEST_ASSERT_EQUAL_INT(0,
                          velo_ipc_recv_frame(fds[1], buf, sizeof(buf), &len));
    velo_ipc_close(fds[1]);
}

void
test_ipc_recv_rejects_oversized(void)
{
    int fds[2];
    pair_open(fds);

    /* Hand-craft a header claiming a payload larger than the receiver's cap. */
    uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
    velo_ipc_encode_len(header, 100000);
    raw_send(fds[0], header, (uint32_t)sizeof(header));

    char buf[8];
    uint32_t len = 0;
    TEST_ASSERT_EQUAL_INT(-1,
                          velo_ipc_recv_frame(fds[1], buf, sizeof(buf), &len));
    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}

void
test_ipc_recv_truncated_frame(void)
{
    int fds[2];
    pair_open(fds);

    /* Header promises 10 bytes; send only 3, then close mid-frame. recv must
     * report an error, not a short frame. */
    uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
    velo_ipc_encode_len(header, 10);
    raw_send(fds[0], header, (uint32_t)sizeof(header));
    raw_send(fds[0], "abc", 3);
    velo_ipc_close(fds[0]);

    char buf[16];
    uint32_t len = 0;
    TEST_ASSERT_EQUAL_INT(-1,
                          velo_ipc_recv_frame(fds[1], buf, sizeof(buf), &len));
    velo_ipc_close(fds[1]);
}

void
test_ipc_recv_rejects_over_frame_max(void)
{
    int fds[2];
    pair_open(fds);

    /* Length exceeds FRAME_MAX even though the receive buffer is larger, so the
     * rejection must come from the FRAME_MAX cap, not the buffer size. */
    uint8_t header[VELO_IPC_FRAME_HEADER_LEN];
    velo_ipc_encode_len(header, VELO_IPC_FRAME_MAX + 1);
    raw_send(fds[0], header, (uint32_t)sizeof(header));

    char buf[VELO_IPC_FRAME_MAX + 16];
    uint32_t len = 0;
    TEST_ASSERT_EQUAL_INT(-1,
                          velo_ipc_recv_frame(fds[1], buf, sizeof(buf), &len));
    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}

/* ---- Raw unframed I/O (gitea #55 slice S1: velo_ipc_read/velo_ipc_write)
 * ------------------------------------------------------------------------
 * Mirrors the framed pair's own pipe/socket-pair coverage just above:
 * clean data, empty/zero-cap, EOF, an oversized payload's short-write loop,
 * and the error path — the raw counterparts of test_ipc_send_recv_frame /
 * test_ipc_recv_empty_frame / test_ipc_recv_eof / test_ipc_recv_truncated_
 * frame's "the caller must not get more than it asked for" and "a real
 * failure is reported" pins, minus any framing (there is no header to
 * corrupt or truncate here — see G2 in docs/http-server-design.md for why
 * "how much is available" replaces "how much a length prefix promised").
 */

void
test_ipc_read_partial_returns_only_cap(void)
{
    int fds[2];
    pair_open(fds);

    /* 10 bytes pending; ask for only 4 -- a raw read must return EXACTLY
     * what was asked for when more is available, never more, and must
     * never buffer ahead of the caller: the other 6 bytes stay readable
     * on a later call. */
    const char *msg = "0123456789";
    raw_send(fds[0], msg, 10);

    char buf[4] = {0};
    uint32_t len = 99;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[1], buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_UINT32(4, len);
    TEST_ASSERT_EQUAL_MEMORY("0123", buf, 4);

    char rest[8] = {0};
    uint32_t len2 = 99;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[1], rest, sizeof(rest), &len2));
    TEST_ASSERT_EQUAL_UINT32(6, len2);
    TEST_ASSERT_EQUAL_MEMORY("456789", rest, 6);

    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}

void
test_ipc_read_cap_zero_touches_nothing(void)
{
    int fds[2];
    pair_open(fds);
    raw_send(fds[0], "abc", 3);

    /* The documented contract (ipc.h): cap == 0 succeeds with *out_len ==
     * 0 and never touches the fd -- pin BOTH halves, the second by
     * proving the 3 pending bytes are still fully there afterward. */
    char buf[8];
    uint32_t len = 99;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[1], buf, 0, &len));
    TEST_ASSERT_EQUAL_UINT32(0, len);

    char rest[8] = {0};
    uint32_t len2 = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[1], rest, sizeof(rest), &len2));
    TEST_ASSERT_EQUAL_UINT32(3, len2);
    TEST_ASSERT_EQUAL_MEMORY("abc", rest, 3);

    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}

void
test_ipc_read_eof(void)
{
    int fds[2];
    pair_open(fds);
    velo_ipc_close(fds[0]); /* peer closes without sending */

    char buf[8];
    uint32_t len = 99;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[1], buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_UINT32(0, len); /* clean EOF is SUCCESS, not -1 */
    velo_ipc_close(fds[1]);
}

/* gitea #240: listen_tcp(0) is an EPHEMERAL bind and velo_ipc_local_port
 * reads back a real port; a connect to that port succeeds and the accepted
 * peer reports the same local port. */
void
test_ipc_listen_tcp_ephemeral_port_read_back(void)
{
    int lfd = velo_ipc_listen_tcp(0);
    TEST_ASSERT_TRUE(lfd >= 0);
    int port = velo_ipc_local_port(lfd);
    TEST_ASSERT_TRUE(port >= 1 && port <= 65535);
    int cfd = velo_ipc_connect_tcp("127.0.0.1", port);
    TEST_ASSERT_TRUE(cfd >= 0);
    int afd = velo_ipc_accept(lfd);
    TEST_ASSERT_TRUE(afd >= 0);
    TEST_ASSERT_EQUAL_INT(port, velo_ipc_local_port(afd));
    velo_ipc_close(afd);
    velo_ipc_close(cfd);
    velo_ipc_close(lfd);
}

/* gitea #240: a closed / non-socket fd is -1, never a port. */
void
test_ipc_local_port_rejects_bad_fd(void)
{
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_local_port(-1));
    int lfd = velo_ipc_listen_tcp(0);
    TEST_ASSERT_TRUE(lfd >= 0);
    velo_ipc_close(lfd);
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_local_port(lfd));
}

/* Formats @p len address bytes and checks the text. */
static void
assert_ip_text(const uint8_t *addr, size_t len, const char *want)
{
    char buf[VELO_IPC_ADDR_TEXT_MAX];
    int n = velo_ipc_format_ip(addr, len, buf, sizeof buf);
    TEST_ASSERT_EQUAL_INT((int)strlen(want), n);
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* gitea #2215: the RFC 5952 shapes the peer-address text takes. */
void
test_ipc_format_ip_shapes(void)
{
    const uint8_t v4[4] = {203, 0, 113, 7};
    assert_ip_text(v4, 4, "203.0.113.7");
    const uint8_t loop[16] = {[15] = 1};
    assert_ip_text(loop, 16, "::1");
    const uint8_t zero[16] = {0};
    assert_ip_text(zero, 16, "::");
    const uint8_t doc[16] = {0x20, 0x01, 0x0d, 0xb8, [15] = 1};
    assert_ip_text(doc, 16, "2001:db8::1");
    const uint8_t head[16] = {0, 1};
    assert_ip_text(head, 16, "1::");
    /* a tie: the FIRST run of two zero groups is the one compressed */
    const uint8_t tie[16] = {0x20, 0x01, 0x0d, 0xb8, [9] = 1, [15] = 1};
    assert_ip_text(tie, 16, "2001:db8::1:0:0:1");
    /* the LONGER run wins over an earlier shorter one */
    const uint8_t longer[16] = {0x20, 0x01, [7] = 1, [15] = 1};
    assert_ip_text(longer, 16, "2001:0:0:1::1");
    /* a single zero group is never compressed; leading zeros are dropped */
    const uint8_t one[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 1,
                             0,    1,    0,    0xa0, 0, 1, 0, 1};
    assert_ip_text(one, 16, "2001:db8:0:1:1:a0:1:1");
    /* IPv4-mapped reads as IPv4; IPv4-compatible (no ffff) does not */
    const uint8_t mapped[16] = {[10] = 0xff, [11] = 0xff, 192, 0, 2, 1};
    assert_ip_text(mapped, 16, "192.0.2.1");
    const uint8_t compat[16] = {[12] = 192, 0, 2, 1};
    assert_ip_text(compat, 16, "::c000:201");
}

/* The longest text fits VELO_IPC_ADDR_TEXT_MAX; a short buffer or another
 * byte count is -1, never a truncated address. */
void
test_ipc_format_ip_bounds(void)
{
    uint8_t full[16];
    memset(full, 0xff, sizeof full);
    assert_ip_text(full, 16, "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff");
    char buf[VELO_IPC_ADDR_TEXT_MAX];
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_format_ip(full, 16, buf, 39));
    TEST_ASSERT_EQUAL_INT(39, velo_ipc_format_ip(full, 16, buf, 40));
    const uint8_t v4[4] = {255, 255, 255, 255};
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_format_ip(v4, 4, buf, 15));
    TEST_ASSERT_EQUAL_INT(15, velo_ipc_format_ip(v4, 4, buf, 16));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_format_ip(v4, 5, buf, sizeof buf));
}

/* Dials @p dial on @p lfd's port; checks both ends see the other as
 * @p want. */
static void
assert_peer_pair(int lfd, const char *dial, const char *want)
{
    int cfd = velo_ipc_connect_tcp(dial, velo_ipc_local_port(lfd));
    TEST_ASSERT_TRUE(cfd >= 0);
    int afd = velo_ipc_accept(lfd);
    TEST_ASSERT_TRUE(afd >= 0);
    char buf[VELO_IPC_ADDR_TEXT_MAX];
    TEST_ASSERT_EQUAL_INT((int)strlen(want),
                          velo_ipc_peer_addr(afd, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING(want, buf);
    TEST_ASSERT_EQUAL_INT((int)strlen(want),
                          velo_ipc_peer_addr(cfd, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING(want, buf);
    velo_ipc_close(afd);
    velo_ipc_close(cfd);
}

/* gitea #2215: an IPv4 peer; a dual-stack listener's IPv4 peer arrives
 * IPv4-mapped and reads as IPv4; a listener has no peer (0, ""); a closed
 * fd is -1. */
void
test_ipc_peer_addr_ipv4_and_mapped(void)
{
    int lfd = velo_ipc_listen_tcp_host("127.0.0.1", 0);
    TEST_ASSERT_TRUE(lfd >= 0);
    assert_peer_pair(lfd, "127.0.0.1", "127.0.0.1");
    char buf[VELO_IPC_ADDR_TEXT_MAX] = "x";
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_peer_addr(lfd, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("", buf);
    velo_ipc_close(lfd);
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_peer_addr(lfd, buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_peer_addr(-1, buf, sizeof buf));

    int dual = velo_ipc_listen_tcp_host("::", 0);
    if (dual < 0) {
        TEST_IGNORE_MESSAGE("no IPv6 on this host");
    }
    assert_peer_pair(dual, "127.0.0.1", "127.0.0.1");
    velo_ipc_close(dual);
}

/* gitea #2215: an IPv6 peer. */
void
test_ipc_peer_addr_ipv6(void)
{
    int lfd = velo_ipc_listen_tcp_host("::1", 0);
    if (lfd < 0) {
        TEST_IGNORE_MESSAGE("no IPv6 loopback on this host");
    }
    assert_peer_pair(lfd, "::1", "::1");
    velo_ipc_close(lfd);
}

#if !defined(_WIN32)
/* gitea #2215: an AF_UNIX socket has no IP peer. */
void
test_ipc_peer_addr_unix_is_empty(void)
{
    int fds[2];
    pair_open(fds);
    char buf[VELO_IPC_ADDR_TEXT_MAX] = "x";
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_peer_addr(fds[0], buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("", buf);
    velo_ipc_close(fds[0]);
    velo_ipc_close(fds[1]);
}
#endif

/* The short-write-loop pin's reader: drains and verifies byte-exact on its
 * own thread (Unity's state is the main thread's, so it reports through the
 * struct, never TEST_ASSERT). A thread rather than the fork() this used to
 * be, so the case runs on Windows too. */
typedef struct {
    int fd;
    size_t total;
    size_t got;
    int mismatch;
} drain_ctx_t;

static void *
drain_thread(void *arg)
{
    drain_ctx_t *ctx = (drain_ctx_t *)arg;
    char rbuf[4096];
    while (ctx->got < ctx->total) {
        uint32_t n = 0;
        if (velo_ipc_read(ctx->fd, rbuf, sizeof(rbuf), &n) != 0 || n == 0) {
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (rbuf[i] != (char)((ctx->got + i) & 0xFF)) {
                ctx->mismatch = 1;
            }
        }
        ctx->got += n;
    }
    return NULL;
}

void
test_ipc_write_large_payload_short_write_loop(void)
{
    int fds[2];
    pair_open(fds);

#if !defined(_WIN32)
    /* Shrink both ends' kernel buffers well below the payload so the
     * writer CANNOT hand the whole thing to one write(2) — a default
     * AF_UNIX pair's ~208 KiB buffer could swallow a merely-"large"
     * payload in a single call and never exercise ipc_write_all's retry
     * loop at all. (Windows: a blocking send() sends the whole buffer or
     * fails, so there the case pins the byte-exact round trip, not the
     * retry path.) */
    int small_buf_bytes = 16384;
    TEST_ASSERT_EQUAL_INT(0, setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF,
                                        &small_buf_bytes,
                                        sizeof(small_buf_bytes)));
    TEST_ASSERT_EQUAL_INT(0, setsockopt(fds[1], SOL_SOCKET, SO_RCVBUF,
                                        &small_buf_bytes,
                                        sizeof(small_buf_bytes)));
#endif

    const size_t total = 200000; /* >> the shrunk buffers on both ends */
    char *payload = malloc(total);
    TEST_ASSERT_NOT_NULL(payload);
    for (size_t i = 0; i < total; i++) {
        payload[i] = (char)(i & 0xFF);
    }

    /* A concurrent reader DRAINS while this thread writes, so the writer
     * never deadlocks against its own shrunk send buffer. */
    drain_ctx_t ctx = {.fd = fds[1], .total = total, .got = 0, .mismatch = 0};
    velo_thread_t reader;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&reader, drain_thread, &ctx));

    uint32_t written = 0;
    int rc = velo_ipc_write(fds[0], payload, (uint32_t)total, &written);
    /* Close the write end BEFORE joining: a writer that reported success
     * after a partial write must leave the reader at EOF (a clean FAIL
     * below), never blocked forever waiting for the missing bytes. */
    velo_ipc_close(fds[0]);
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&reader));
    velo_ipc_close(fds[1]);
    free(payload);

    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)total, written);
    TEST_ASSERT_TRUE_MESSAGE(ctx.got == total,
                             "reader did not receive the payload in full");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, ctx.mismatch,
                                  "reader saw a byte out of place");
}

void
test_ipc_write_closed_peer_reports_error(void)
{
    /* Closing one end of the pair makes a write on the other fail. On POSIX
     * (AF_UNIX) the very NEXT write(2) fails (EPIPE) -- deterministic, pinned
     * below as "first attempt". On Windows the pair is loopback TCP: the
     * first send after the peer's close can still be accepted (the RST comes
     * back from that send), so the case retries a bounded number of times
     * and pins only that the failure ARRIVES, as a -1 with the documented
     * "0 on error" count. SIGPIPE must be suppressed for the POSIX span or
     * the default disposition kills the whole test process (Windows has no
     * SIGPIPE). */
    int fds[2];
    pair_open(fds);
    velo_ipc_close(fds[0]); /* no reader */

#if !defined(_WIN32)
    void (*prev)(int) = signal(SIGPIPE, SIG_IGN);
#endif
    int rc = 0;
    int attempts = 0;
    uint32_t written = 99;
    while (rc == 0 && attempts < 400) {
        attempts++;
        written = 99;
        rc = velo_ipc_write(fds[1], "x", 1, &written);
        if (rc == 0) {
            velo_thread_sleep_ns(5LL * 1000 * 1000); /* 5 ms: let the RST in */
        }
    }
#if !defined(_WIN32)
    signal(SIGPIPE, prev);
    TEST_ASSERT_EQUAL_INT(1, attempts); /* AF_UNIX: the very next write */
#endif

    TEST_ASSERT_EQUAL_INT(-1, rc);
    TEST_ASSERT_EQUAL_UINT32(0, written); /* the documented "0 on error" */
    velo_ipc_close(fds[1]);
}

void
test_ipc_poll_in(void)
{
    int fds[2];
    pair_open(fds);

    /* Nothing written: a 0 ms poll times out. */
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_poll_in(fds[1], 0));

    /* Data available: readable. */
    raw_send(fds[0], "x", 1);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(fds[1], 50));

    /* Drain, then close the peer: a hangup still reports readable so the
     * caller's recv observes EOF rather than blocking. */
    char c;
    uint32_t got = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[1], &c, 1, &got));
    TEST_ASSERT_EQUAL_UINT32(1, got);
    velo_ipc_close(fds[0]);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(fds[1], 50));
    velo_ipc_close(fds[1]);
}

/* A live TCP port cannot be bound twice, on either platform. POSIX's
 * SO_REUSEADDR only re-binds through TIME_WAIT, never over a listener;
 * Windows uses SO_EXCLUSIVEADDRUSE (DEC-129-4) because its SO_REUSEADDR
 * WOULD let the second bind hijack the port. Under wine this answers with
 * the host's rule, so it cannot tell the two Windows options apart; it pins
 * the observable contract (real Windows: docs/windows-networking-design.md
 * 3.4). */
void
test_ipc_listen_tcp_refuses_live_port(void)
{
    int lfd = velo_ipc_listen_tcp(0);
    TEST_ASSERT_TRUE(lfd >= 0);
    int port = velo_ipc_local_port(lfd);
    TEST_ASSERT_TRUE(port >= 1 && port <= 65535);
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_listen_tcp(port));
    velo_ipc_close(lfd);
}

/* True when the TCP socket @p fd has TCP_NODELAY set. */
static bool
ipc_test_nodelay(int fd)
{
    int on = 0;
#if defined(_WIN32)
    int len = (int)sizeof(on);
    int rc = getsockopt((SOCKET)(intptr_t)fd, IPPROTO_TCP, TCP_NODELAY,
                        (char *)&on, &len);
#else
    socklen_t len = sizeof(on);
    int rc = getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, &len);
#endif
    return rc == 0 && on != 0;
}

/* An accepted socket and a dialled one both send a small write at once
 * instead of waiting for the ack of the one before it. */
void
test_ipc_tcp_sockets_have_nodelay(void)
{
    int lfd = velo_ipc_listen_tcp(0);
    TEST_ASSERT_TRUE(lfd >= 0);
    int cfd = velo_ipc_connect_tcp("127.0.0.1", velo_ipc_local_port(lfd));
    TEST_ASSERT_TRUE(cfd >= 0);
    int sfd = velo_ipc_accept(lfd);
    TEST_ASSERT_TRUE(sfd >= 0);
    TEST_ASSERT_TRUE(ipc_test_nodelay(cfd));
    TEST_ASSERT_TRUE(ipc_test_nodelay(sfd));
    velo_ipc_close(sfd);
    velo_ipc_close(cfd);
    velo_ipc_close(lfd);
}

/* gitea #1354, both platforms: a numeric host binds and takes a dial; a
 * name is refused without a lookup, and so are an address that is not this
 * machine's (192.0.2.1 would bind under ip_nonlocal_bind) and a bad port. */
void
test_ipc_listen_tcp_host_numeric_only(void)
{
    int lfd = velo_ipc_listen_tcp_host("127.0.0.1", 0);
    TEST_ASSERT_TRUE(lfd >= 0);
    int cfd = velo_ipc_connect_tcp("127.0.0.1", velo_ipc_local_port(lfd));
    TEST_ASSERT_TRUE(cfd >= 0);
    velo_ipc_close(cfd);
    velo_ipc_close(lfd);
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_listen_tcp_host("localhost", 0));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_listen_tcp_host("192.0.2.1", 0));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_listen_tcp_host("127.0.0.1", 70000));
}

#if !defined(_WIN32)

/* A non-loopback local IPv4 address of this host, as text, or false when it
 * has none (the host-bound listen pin's control). */
static bool
ipc_test_other_ipv4(char *buf, size_t cap)
{
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0) {
        return false;
    }
    bool found = false;
    for (struct ifaddrs *i = ifs; i != NULL && !found; i = i->ifa_next) {
        if (i->ifa_addr == NULL || i->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        const struct sockaddr_in *a = (const struct sockaddr_in *)i->ifa_addr;
        if ((ntohl(a->sin_addr.s_addr) >> 24) == 127) {
            continue;
        }
        found = inet_ntop(AF_INET, &a->sin_addr, buf, (socklen_t)cap) != NULL;
    }
    freeifaddrs(ifs);
    return found;
}

/* gitea #1354: velo_ipc_listen_tcp_host binds ONE address. A "127.0.0.1"
 * listener's own address is the loopback one, and a dial to another local
 * address of this host is refused where an all-interfaces listener (the
 * control) takes it. */
void
test_ipc_listen_tcp_host_binds_one_address(void)
{
    int lfd = velo_ipc_listen_tcp_host("127.0.0.1", 0);
    TEST_ASSERT_TRUE(lfd >= 0);
    struct sockaddr_in sa;
    socklen_t len = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    TEST_ASSERT_EQUAL_INT(0, getsockname(lfd, (struct sockaddr *)&sa, &len));
    TEST_ASSERT_EQUAL_INT(AF_INET, sa.sin_family);
    TEST_ASSERT_EQUAL_UINT32(htonl(INADDR_LOOPBACK), sa.sin_addr.s_addr);
    int port = velo_ipc_local_port(lfd);
    int cfd = velo_ipc_connect_tcp("127.0.0.1", port);
    TEST_ASSERT_TRUE(cfd >= 0);
    velo_ipc_close(cfd);
    char other[64];
    if (ipc_test_other_ipv4(other, sizeof(other))) {
        TEST_ASSERT_EQUAL_INT(-1, velo_ipc_connect_tcp(other, port));
        int all = velo_ipc_listen_tcp_host("", 0);
        TEST_ASSERT_TRUE(all >= 0);
        int afd = velo_ipc_connect_tcp(other, velo_ipc_local_port(all));
        TEST_ASSERT_TRUE(afd >= 0);
        velo_ipc_close(afd);
        velo_ipc_close(all);
    } else {
        TEST_MESSAGE("no non-loopback IPv4 address: refusal half skipped");
    }
    velo_ipc_close(lfd);
}

/* The accept queue holds well over a handful of dialling clients: 64
 * nonblocking connects to a listener nobody accepts on all complete their
 * handshake inside the deadline. A queue of 16 completes 17 and leaves the
 * rest in SYN retransmit (each a synchronous connect() blocking its
 * scheduler in the language runtime). */
void
test_ipc_listen_tcp_backlog_holds_many_clients(void)
{
    enum { N = 64 };
    int lfd = velo_ipc_listen_tcp(0);
    TEST_ASSERT_TRUE(lfd >= 0);
    int port = velo_ipc_local_port(lfd);
    TEST_ASSERT_TRUE(port >= 1);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    int fds[N];
    for (int i = 0; i < N; i++) {
        fds[i] = socket(AF_INET, SOCK_STREAM, 0);
        TEST_ASSERT_TRUE(fds[i] >= 0);
        int fl = fcntl(fds[i], F_GETFL, 0);
        TEST_ASSERT_TRUE(fcntl(fds[i], F_SETFL, fl | O_NONBLOCK) == 0);
        int rc = connect(fds[i], (struct sockaddr *)&addr, sizeof(addr));
        TEST_ASSERT_TRUE(rc == 0 || errno == EINPROGRESS);
    }
    int connected = 0;
    for (int i = 0; i < N; i++) {
        struct pollfd pfd = {.fd = fds[i], .events = POLLOUT, .revents = 0};
        if (poll(&pfd, 1, 500) == 1) {
            int err = 1;
            socklen_t len = sizeof(err);
            (void)getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &err, &len);
            connected += err == 0;
        }
    }
    for (int i = 0; i < N; i++) {
        close(fds[i]);
    }
    velo_ipc_close(lfd);
    TEST_ASSERT_EQUAL_INT(N, connected);
}

void
test_ipc_listen_connect_accept(void)
{
    char path[64];
    snprintf(path, sizeof(path), "/tmp/velo_ipc_test_%ld.sock", (long)getpid());

    int listen_fd = velo_ipc_listen(path);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, listen_fd);

    /* connect() completes against the listen backlog before accept() runs, so
     * a single thread can drive the whole handshake. */
    int client_fd = velo_ipc_connect(path);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, client_fd);

    int server_fd = velo_ipc_accept(listen_fd);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, server_fd);

    const char *msg = "proc 0";
    TEST_ASSERT_EQUAL_INT(
        0, velo_ipc_send_frame(client_fd, msg, (uint32_t)strlen(msg)));

    char buf[64];
    uint32_t len = 0;
    TEST_ASSERT_EQUAL_INT(
        1, velo_ipc_recv_frame(server_fd, buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_MEMORY(msg, buf, len);

    velo_ipc_close(client_fd);
    velo_ipc_close(server_fd);
    velo_ipc_close(listen_fd);
    unlink(path);
}

#else /* _WIN32 */

/* AF_UNIX stays a refusal on Windows (DEC-129-5): every path entry is the
 * ordinary -1 the language surface turns into an IoError -- never a socket
 * that silently does something else. */
void
test_ipc_listen_connect_accept(void)
{
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_listen("velo_ipc_test.sock"));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_connect("velo_ipc_test.sock"));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_listen_rooted("velo_ipc_test.sock"));
    TEST_ASSERT_EQUAL_INT(-1, rooted_dial("velo_ipc_test.sock"));
}

#endif /* _WIN32 */

#if !defined(_WIN32)

/* ---- --file-root coverage of AF_UNIX socket paths (backlog #80 slice 80-2)
 * ---------------------------------------------------------------------
 *
 * DEC-80-3 ruled AF_UNIX paths COVERED by --file-root: velo_ipc_listen_rooted
 * / velo_ipc_connect_rooted (native.c's connect(path)/listen(path) builtins
 * and cgsock.h's velo_cg_{listen,connect}_unix — both backends share this
 * one C core, so there is nothing to diverge) resolve+prefix-check the path
 * exactly like velo_file_root_open, then hand the validated path to the
 * PLAIN, unrestricted velo_ipc_listen/velo_ipc_connect tested above — those
 * two stay reachable directly (and unrestricted) for velo's OWN io, the
 * --shell rendezvous socket in main.c, matching DEC-80-1(a)'s "the language
 * surface only" scope.
 *
 * AF_UNIX has no bindat()/connectat() the way a file open gets openat2's
 * RESOLVE_BENEATH, so this is resolve-then-use (TOCTOU-shaped) on EVERY
 * platform by construction, never a degraded fallback — see
 * velo_file_root_resolve_path's doc comment (file.h) and docs/file-root.md's
 * 80-2 note.
 *
 * A short root dir name matters here in a way it never does for
 * test_file.c's pins: a socket path is capped by struct sockaddr_un's fixed
 * sun_path buffer (108 bytes on Linux), so the realpath'd root plus a short
 * leaf name must stay well under that even from a deep build directory.
 */
#define FRI_ROOT "ipcroot"
#define FRI_OUTSIDE "ipcoutside.sock" /* real socket file, OUTSIDE the root */

static void
fri_make_fixture(void)
{
    mkdir(FRI_ROOT, 0700);
    unlink(FRI_OUTSIDE);
    unlink(FRI_ROOT "/escape_link.sock");
    /* A real, listening socket OUTSIDE the root, and a symlink INSIDE the
     * root pointing at it — the connect()-side escape: connect() itself
     * follows a symlink at the final component (unlike bind(), see the
     * dangling-symlink case in test_ipc_root_refuses_symlink_escape_bind
     * below), so this is the shape that would leak a peer outside the
     * sandbox if the resolve+prefix check were not run first. */
    int outside_fd = velo_ipc_listen(FRI_OUTSIDE);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, outside_fd);
    velo_ipc_close(outside_fd);
    TEST_ASSERT_EQUAL_INT(
        0, symlink("../" FRI_OUTSIDE, FRI_ROOT "/escape_link.sock"));
}

static void
fri_remove_fixture(void)
{
    unlink(FRI_ROOT "/escape_link.sock");
    unlink(FRI_ROOT "/legit.sock");
    rmdir(FRI_ROOT);
    unlink(FRI_OUTSIDE);
}

/* (a) '..' traversal is refused for both listen() and connect(). */
void
test_ipc_root_refuses_dotdot(void)
{
    fri_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FRI_ROOT));

    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED,
                          velo_ipc_listen_rooted("../" FRI_OUTSIDE));
    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED, rooted_dial("../" FRI_OUTSIDE));

    fri_remove_fixture();
}

/* (b) an absolute path is refused for both — DEC-80-4, no root-relative
 * rebasing. */
void
test_ipc_root_refuses_absolute(void)
{
    fri_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FRI_ROOT));

    char abs_outside[VELO_FILE_PATH_MAX];
    TEST_ASSERT_NOT_NULL(realpath(FRI_OUTSIDE, abs_outside));
    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED, velo_ipc_listen_rooted(abs_outside));
    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED, rooted_dial(abs_outside));
    /* Never resolved against the root either (chroot-style rebasing was
     * explicitly refused, DEC-80-4(b)): an absolute path that HAPPENS to
     * collide with a root-relative one must not silently succeed. */
    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED,
                          velo_ipc_listen_rooted("/tmp/velo_s80_2.sock"));

    fri_remove_fixture();
}

/* (c) connect() through a symlink escaping the root is refused — the
 * READ-style policy follows the symlink logically (realpath) to see where it
 * really leads, then denies because that is outside the root, all before any
 * connect(2) syscall runs. */
void
test_ipc_root_refuses_symlink_escape_connect(void)
{
    fri_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FRI_ROOT));

    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED, rooted_dial("escape_link.sock"));

    fri_remove_fixture();
}

/* (d) bind() through a symlink escaping the root is refused too — but for a
 * DIFFERENT reason than (c): probed live (see the slice's census), bind(2)
 * itself never follows a symlink at the final path component (it fails
 * EADDRINUSE on ANY existing leaf, symlink or not, real target or dangling)
 * — so even without this seam a planted symlink could not make listen()
 * create a node outside the root. The seam still refuses it, and EARLIER:
 * velo_file_root_resolve_path's for_create=true policy resolves an existing
 * leaf (symlink or not) and prefix-checks the FULL target before bind() ever
 * runs (mirroring velo_file_root_open's B1 fix), so the rejection here is
 * VELO_ERROR_FILE_DENIED from OUR check — never whatever bind() would have
 * answered on its own. */
void
test_ipc_root_refuses_symlink_escape_bind(void)
{
    fri_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FRI_ROOT));

    TEST_ASSERT_EQUAL_INT(VELO_IPC_DENIED,
                          velo_ipc_listen_rooted("escape_link.sock"));

    fri_remove_fixture();
}

/* (e) a legitimate path INSIDE the root still works end to end: listen,
 * connect, and accept complete exactly as the unrestricted
 * test_ipc_listen_connect_accept above does. */
void
test_ipc_root_allows_legitimate_roundtrip(void)
{
    fri_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FRI_ROOT));

    int listen_fd = velo_ipc_listen_rooted("legit.sock");
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, listen_fd);

    int client_fd = rooted_dial("legit.sock");
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, client_fd);

    int server_fd = velo_ipc_accept(listen_fd);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, server_fd);

    velo_ipc_close(client_fd);
    velo_ipc_close(server_fd);
    velo_ipc_close(listen_fd);

    fri_remove_fixture();
}

/* (f) no root set: the _rooted entry points behave exactly like the plain
 * ones — today's behaviour, byte for byte (an absolute /tmp path, which a
 * root would refuse outright, still works). */
void
test_ipc_no_root_rooted_entry_points_unrestricted(void)
{
    TEST_ASSERT_FALSE(velo_file_root_active());
    char path[64];
    snprintf(path, sizeof(path), "/tmp/velo_ipc_s80_2_%ld.sock",
             (long)getpid());

    int listen_fd = velo_ipc_listen_rooted(path);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, listen_fd);
    int client_fd = rooted_dial(path);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, client_fd);

    velo_ipc_close(client_fd);
    velo_ipc_close(listen_fd);
    unlink(path);
}

#endif /* !_WIN32 */

/* ---- Accept failure classes (gitea #1946; all platforms) ---------------- */

/* The thread's last error, as a failed accept leaves it. */
static void
set_accept_error(int posix_errno, int wsa_error)
{
#if defined(_WIN32)
    (void)posix_errno;
    WSASetLastError(wsa_error);
#else
    (void)wsa_error;
    errno = posix_errno;
#endif
}

/* Out of descriptors: the peer stays queued, so a server backs off. */
void
test_ipc_accept_failure_exhausted(void)
{
#if defined(_WIN32)
    set_accept_error(0, WSAEMFILE);
    TEST_ASSERT_EQUAL_INT(VELO_IPC_ACCEPT_EXHAUSTED, velo_ipc_accept_failure());
    set_accept_error(0, WSAENOBUFS);
    TEST_ASSERT_EQUAL_INT(VELO_IPC_ACCEPT_EXHAUSTED, velo_ipc_accept_failure());
#else
    const int exhausted[] = {EMFILE, ENFILE, ENOBUFS, ENOMEM};
    for (size_t i = 0; i < sizeof exhausted / sizeof exhausted[0]; i++) {
        set_accept_error(exhausted[i], 0);
        TEST_ASSERT_EQUAL_INT(VELO_IPC_ACCEPT_EXHAUSTED,
                              velo_ipc_accept_failure());
    }
#endif
}

/* A pending peer's own failure: skip it, never fault and never back off (a
 * remote client must not be able to slow the server down or end it). */
void
test_ipc_accept_failure_peer_gone(void)
{
#if defined(_WIN32)
    set_accept_error(0, WSAECONNRESET);
    TEST_ASSERT_EQUAL_INT(VELO_IPC_ACCEPT_PEER_GONE, velo_ipc_accept_failure());
#else
    const int gone[] = {ECONNABORTED, EPROTO,       EPERM,      ENETDOWN,
                        ENOPROTOOPT,  EHOSTUNREACH, EOPNOTSUPP, ENETUNREACH};
    for (size_t i = 0; i < sizeof gone / sizeof gone[0]; i++) {
        set_accept_error(gone[i], 0);
        TEST_ASSERT_EQUAL_INT(VELO_IPC_ACCEPT_PEER_GONE,
                              velo_ipc_accept_failure());
    }
#endif
}

/* Not a listening socket: a caller's bug, which faults. */
void
test_ipc_accept_failure_other(void)
{
#if defined(_WIN32)
    set_accept_error(0, WSAENOTSOCK);
#else
    set_accept_error(EBADF, 0);
#endif
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_accept_failure());
}

#if !defined(_WIN32)
/* Writes through velo_ipc_write_nowait until nothing fits; @p fd must then
 * still be blocking, as it was. */
static void
fill_nowait_keeps_mode(int fd)
{
    static const char chunk[65536];
    uint32_t sent = 1;
    int64_t total = 0;
    for (int i = 0; i < 4096 && sent > 0; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_ipc_write_nowait(fd, chunk, sizeof chunk, &sent));
        total += sent;
    }
    TEST_ASSERT_EQUAL_UINT32(0, sent); /* full: no block, zero progress */
    TEST_ASSERT_GREATER_THAN_INT64(0, total);
    TEST_ASSERT_EQUAL_INT(0, fcntl(fd, F_GETFL, 0) & O_NONBLOCK);
}

/* A write to a socket whose peer is gone is an error, not a SIGPIPE, with the
 * signal at its default (an emitted app does not ignore it). */
static void
test_ipc_write_nowait_closed_peer_is_an_error(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_ipc_close(sv[1]);
    void (*prev)(int) = signal(SIGPIPE, SIG_DFL);
    uint32_t sent = 7;
    int rc = velo_ipc_write_nowait(sv[0], "x", 1, &sent);
    int err = errno;
    signal(SIGPIPE, prev);
    velo_ipc_close(sv[0]);
    TEST_ASSERT_EQUAL_INT(-1, rc);
    TEST_ASSERT_EQUAL_INT(EPIPE, err);
}

/* docs/dos-census.md row S5 residue: the parked write's chunk never blocks
 * and never leaves the descriptor non-blocking, on a socket (MSG_DONTWAIT)
 * and on a pipe (switched for the one call), so a write cancelled while
 * parked leaves nothing to restore. */
static void
test_ipc_write_nowait_keeps_the_mode(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    fill_nowait_keeps_mode(sv[0]);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(p));
    fill_nowait_keeps_mode(p[1]);
    (void)close(p[0]);
    (void)close(p[1]);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ipc_accept_failure_exhausted);
    RUN_TEST(test_ipc_accept_failure_peer_gone);
    RUN_TEST(test_ipc_accept_failure_other);
    RUN_TEST(test_ipc_len_roundtrip);
    RUN_TEST(test_ipc_len_is_little_endian);
    /* The pair/TCP cases run on both platforms (gitea #129 S1). */
    RUN_TEST(test_ipc_send_recv_frame);
    RUN_TEST(test_ipc_recv_empty_frame);
    RUN_TEST(test_ipc_recv_eof);
    RUN_TEST(test_ipc_recv_rejects_oversized);
    RUN_TEST(test_ipc_recv_truncated_frame);
    RUN_TEST(test_ipc_recv_rejects_over_frame_max);
    /* gitea #55 slice S1: velo_ipc_read/velo_ipc_write, the raw-unframed
     * twins of the framed pair pinned just above. */
    RUN_TEST(test_ipc_read_partial_returns_only_cap);
    RUN_TEST(test_ipc_read_cap_zero_touches_nothing);
    RUN_TEST(test_ipc_read_eof);
    RUN_TEST(test_ipc_write_large_payload_short_write_loop);
    RUN_TEST(test_ipc_listen_tcp_ephemeral_port_read_back);
    RUN_TEST(test_ipc_local_port_rejects_bad_fd);
    RUN_TEST(test_ipc_format_ip_shapes);
    RUN_TEST(test_ipc_format_ip_bounds);
    RUN_TEST(test_ipc_peer_addr_ipv4_and_mapped);
    RUN_TEST(test_ipc_peer_addr_ipv6);
    RUN_TEST(test_ipc_write_closed_peer_reports_error);
    RUN_TEST(test_ipc_poll_in);
    RUN_TEST(test_ipc_listen_connect_accept);
    RUN_TEST(test_ipc_listen_tcp_refuses_live_port);
    RUN_TEST(test_ipc_tcp_sockets_have_nodelay);
    RUN_TEST(test_ipc_listen_tcp_host_numeric_only);
#if !defined(_WIN32)
    RUN_TEST(test_ipc_listen_tcp_backlog_holds_many_clients);
    RUN_TEST(test_ipc_listen_tcp_host_binds_one_address);
    RUN_TEST(test_ipc_peer_addr_unix_is_empty);
    RUN_TEST(test_ipc_write_nowait_keeps_the_mode);
    RUN_TEST(test_ipc_write_nowait_closed_peer_is_an_error);
    /* backlog #80 slice 80-2: the --file-root socket-path pins. */
    RUN_TEST(test_ipc_root_refuses_dotdot);
    RUN_TEST(test_ipc_root_refuses_absolute);
    RUN_TEST(test_ipc_root_refuses_symlink_escape_connect);
    RUN_TEST(test_ipc_root_refuses_symlink_escape_bind);
    RUN_TEST(test_ipc_root_allows_legitimate_roundtrip);
    RUN_TEST(test_ipc_no_root_rooted_entry_points_unrestricted);
#endif
    return UNITY_END();
}
