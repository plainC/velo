/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_tls_shim.c
 * @brief The TLS shim's step vocabulary and one real handshake (gitea #126).
 *
 * TWO THINGS ARE PINNED HERE THAT NO velo-LEVEL CASE CAN REACH.
 *
 * 1. **The step codes.** `tls.Step`'s members are velo integers mirroring
 *    velo/tls.h's `velo_tls_step_t`, the way `sqlite3.velo`'s result codes
 *    mirror sqlite3.h's macros — a C enumerator has no symbol for `@extern` to
 *    bind, so the two numbers are kept by hand and would drift silently. The
 *    `_Static_assert`s below make a drift a BUILD failure (test_sqlite3_codes.c
 *    is the precedent); the velo half is quoted beside each so the pin is
 *    readable without opening tls.velo.
 *
 * 2. **THE WANT_* DIRECTION, which is the shim's one genuinely subtle rule.**
 *    A TLS read can need to WRITE and a write can need to READ, and a caller
 *    that waits on the direction the CALL is named for instead of the direction
 *    the RETURN VALUE names deadlocks against a peer doing the same. The velo
 *    round trip (examples/tls_echo.velo) cannot see this: on one engine it
 *    answers both WANT_* the same way — by yielding — so swapping them there
 *    changes nothing. This test waits on exactly the direction each return
 *    value names, with `poll()`, so a swapped mapping makes the handshake stop
 *    making progress and the case fail on its own step budget rather than
 *    hanging. That is what makes it the teeth-check vehicle for the mapping.
 *
 * A `velo_ipc_pair` stands in for a connected TCP pair: the shim takes an fd
 * and never asks where it came from, which is the whole point of its
 * interface. On POSIX that pair is a `socketpair`; on Windows (gitea #129 S3)
 * it is a REAL loopback TCP pair, which is also what makes the peer-close case
 * below reach Winsock's reset codes there.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
// clang-format off
/* wincrypt.h needs windows.h (via winsock2.h) first. */
#include <winsock2.h> /* setsockopt, recv, SO_RCVTIMEO, WSAGetLastError */
#include <wincrypt.h> /* cert store calls */
// clang-format on
#else
#include <fcntl.h>
#include <signal.h> /* SIGPIPE (the departed-peer write case) */
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include <openssl/ssl.h> /* a raw peer: the renegotiation pin */

#include "velo/ipc.h"
#include "velo/lang/cgtls.h"   /* velo_cg_tls_wait: the C backend's park */
#include "velo/lang/tlslang.h" /* velo_tlslang_step_events: the direction rule */
#include "velo/tls.h"

#include "unity.h"

/* The velo side (src/velo/lang/stdlib/tls.velo):
 *     enum Step:
 *         DONE = 0
 *         WANT_READ = 1
 *         WANT_WRITE = 2
 *         ERROR = 3
 * Compile-time, so this costs the suite nothing and cannot be skipped. */
_Static_assert(VELO_TLS_DONE == 0, "tls.Step.DONE must stay 0");
_Static_assert(VELO_TLS_WANT_READ == 1, "tls.Step.WANT_READ must stay 1");
_Static_assert(VELO_TLS_WANT_WRITE == 2, "tls.Step.WANT_WRITE must stay 2");
_Static_assert(VELO_TLS_ERROR == 3, "tls.Step.ERROR must stay 3");

#define TLS_CERT "tests/fixtures/tls/localhost.cert.pem"
#define TLS_KEY "tests/fixtures/tls/localhost.key.pem"

/* The fixture paths are relative to the REPO ROOT, and ctest's working
 * directory is not it. VELO_TLS_FIXTURE_DIR is injected by CMake
 * (tests/unit/CMakeLists.txt) so the pin needs no assumption about cwd —
 * the same reason the lang-case harnesses take their corpus path from a
 * compile definition. */
#if defined(VELO_TLS_FIXTURE_DIR)
#define CERT_PATH VELO_TLS_FIXTURE_DIR "/localhost.cert.pem"
#define KEY_PATH VELO_TLS_FIXTURE_DIR "/localhost.key.pem"
#else
#define CERT_PATH TLS_CERT
#define KEY_PATH TLS_KEY
#endif

/* A file that exists and holds no key: the "certificate does not match its
 * key" misconfiguration, on each platform's spelling of the empty device. */
#if defined(_WIN32)
#define EMPTY_KEY_PATH "NUL"
#else
#define EMPTY_KEY_PATH "/dev/null"
#endif

/* Closes one end of a velo_ipc_pair, answering 0 on success the way close(2)
 * does -- the round trip asserts it, since a close that SUCCEEDS after
 * conn_free is what proves the shim kept its hands off the descriptor. */
static int
pair_close(int fd)
{
#if defined(_WIN32)
    return closesocket((SOCKET)(uintptr_t)(unsigned)fd) == 0 ? 0 : -1;
#else
    return close(fd);
#endif
}

/* Shrinks a socket buffer (SO_SNDBUF / SO_RCVBUF). Best-effort: a platform
 * that rounds it up just needs more iterations of the loops that rely on it. */
static void
shrink_buffer(int fd, int which)
{
    int bufsize = 4096;
#if defined(_WIN32)
    (void)setsockopt((SOCKET)(uintptr_t)(unsigned)fd, SOL_SOCKET, which,
                     (const char *)&bufsize, (int)sizeof bufsize);
#else
    (void)setsockopt(fd, SOL_SOCKET, which, &bufsize, sizeof bufsize);
#endif
}

/* How many bytes a FILL loop may push into a socket nobody reads before it
 * gives up on seeing the buffer full.
 *
 * shrink_buffer is only a request. Linux and wine honour it and back up within
 * a few hundred KB, but REAL Windows loopback absorbs far more: the old bound
 * (256 writes of 8 KB = 2 MB) failed both fill tests on the maintainer's MSVC
 * run while the non-blocking probe right before them passed -- the mode was
 * right, the instrument was too small (gitea #129). 64 MB is still a bound,
 * and every write in a fill loop is non-blocking, so the loop terminates
 * either way; a failure reports how many bytes went in, so the next Windows
 * run says how big the buffer really is. */
#define FILL_BUDGET_BYTES (64ull * 1024ull * 1024ull)

/* Whether @p fd is in NON-BLOCKING mode: 1 yes, 0 no, -1 unreadable.
 *
 * POSIX reads the flag word. WINDOWS CANNOT (there is no FIONBIO getter --
 * the very reason the shim's Windows arm keeps a blocking SHADOW, DEC-129-8),
 * so it PROBES: a 1-byte MSG_PEEK on an IDLE socket under a short receive
 * timeout fails at once with WSAEWOULDBLOCK when non-blocking, and only after
 * the timeout (WSAETIMEDOUT) when blocking. Two rules follow, both honoured by
 * every caller below: probe only a socket with NOTHING queued to read (a
 * pending byte answers the peek in either mode), and make a "blocking" probe
 * the socket's LAST use -- real Windows documents a socket whose blocking
 * receive timed out as indeterminate. */
static int
fd_nonblocking(int fd)
{
#if defined(_WIN32)
    SOCKET s = (SOCKET)(uintptr_t)(unsigned)fd;
    DWORD ms = 200;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms,
                   (int)sizeof ms) != 0) {
        return -1;
    }
    char b;
    if (recv(s, &b, 1, MSG_PEEK) != SOCKET_ERROR) {
        return -1; /* something was queued: the probe proves nothing */
    }
    int e = WSAGetLastError();
    if (e == WSAEWOULDBLOCK) {
        return 1;
    }
    return e == WSAETIMEDOUT ? 0 : -1;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return (flags & O_NONBLOCK) != 0 ? 1 : 0;
#endif
}

#if !defined(_WIN32)
/* The status flags an fcntl(F_SETFL) can set: macOS also reports bits the
 * kernel keeps for itself (one appears after the first write);
 * -1 when unreadable. */
static int
fd_status_flags(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    return flags < 0 ? -1 : flags & (O_ACCMODE | O_NONBLOCK | O_APPEND);
}
#endif

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Waits for the direction @p want NAMES — never the direction the call that
 * produced it was named for. THE POINT OF THE WHOLE FILE; see the header
 * comment. Returns false on a timeout, which is how a swapped mapping shows
 * up here (no progress in either direction) rather than as a hang. */
static bool
wait_for(int fd, velo_tls_step_t want)
{
    return (want == VELO_TLS_WANT_WRITE ? velo_ipc_poll_out(fd, 2000)
                                        : velo_ipc_poll_in(fd, 2000)) > 0;
}

/* Drives both ends of a handshake to completion, honouring each WANT_*.
 * Bounded so a broken mapping fails the case instead of wedging the suite. */
static bool
handshake_both(velo_tls_conn_t *a, int afd, velo_tls_conn_t *b, int bfd)
{
    velo_tls_step_t ra = VELO_TLS_WANT_READ;
    velo_tls_step_t rb = VELO_TLS_WANT_READ;
    for (int i = 0; i < 64; i++) {
        if (ra != VELO_TLS_DONE) {
            ra = velo_tls_handshake_step(a);
            if (ra == VELO_TLS_ERROR) {
                return false;
            }
        }
        if (rb != VELO_TLS_DONE) {
            rb = velo_tls_handshake_step(b);
            if (rb == VELO_TLS_ERROR) {
                return false;
            }
        }
        if (ra == VELO_TLS_DONE && rb == VELO_TLS_DONE) {
            return true;
        }
        /* Wait on whichever side still wants something, in the direction it
         * asked for. A mapping that answers WANT_READ where the record layer
         * needs to WRITE parks this on POLLIN against a peer that is itself
         * waiting to read, and nothing arrives. */
        if (ra != VELO_TLS_DONE && !wait_for(afd, ra) && rb != VELO_TLS_DONE &&
            !wait_for(bfd, rb)) {
            return false;
        }
    }
    return false;
}

/* One transfer, honouring WANT_* on whichever direction the step names. */
static bool
step_until_done(velo_tls_conn_t *c, int fd, bool writing, uint8_t *buf,
                int64_t n)
{
    for (int i = 0; i < 64; i++) {
        velo_tls_step_t st = writing ? velo_tls_write_step(c, buf, n)
                                     : velo_tls_read_step(c, buf, n);
        if (st == VELO_TLS_DONE) {
            return true;
        }
        if (st == VELO_TLS_ERROR) {
            return false;
        }
        if (!wait_for(fd, st)) {
            return false;
        }
    }
    return false;
}

void
test_tls_available(void)
{
    /* This binary is only built when CMake found a TLS backend, so the shim
     * must say so — a false here would mean the stub arm was compiled into a
     * build configured with OpenSSL. */
    TEST_ASSERT_TRUE(velo_tls_available());
}

void
test_tls_bad_key_is_an_error_not_a_crash(void)
{
    /* A certificate that does not match its key is the misconfiguration a
     * server operator hits first. It must be a reported NULL, never a crash
     * and never a context that fails later at handshake time. */
    velo_tls_ctx_t *ctx = velo_tls_server_ctx_new(CERT_PATH, EMPTY_KEY_PATH);
    TEST_ASSERT_NULL(ctx);
    TEST_ASSERT_NOT_NULL(velo_tls_error_string());
    TEST_ASSERT_TRUE(strlen(velo_tls_error_string()) > 0);

    /* A missing file, likewise. */
    ctx = velo_tls_server_ctx_new("no/such/cert.pem", "no/such/key.pem");
    TEST_ASSERT_NULL(ctx);

    /* And a NULL path, which must be refused before it reaches OpenSSL. */
    ctx = velo_tls_server_ctx_new(NULL, NULL);
    TEST_ASSERT_NULL(ctx);
}

void
test_tls_client_context_demands_a_trust_file(void)
{
    /* There is no "verify nothing" argument, by design: the client pair is
     * test-only, and test-only must not mean lax. */
    TEST_ASSERT_NULL(velo_tls_client_ctx_new(NULL));
}

void
test_tls_round_trip_over_a_socketpair(void)
{
    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL_MESSAGE(srv, velo_tls_error_string());
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL_MESSAGE(cli, velo_tls_error_string());

    TEST_ASSERT_TRUE_MESSAGE(handshake_both(srv, sv[0], cli, sv[1]),
                             velo_tls_error_string());

    /* Client -> server. */
    /* Spelled byte-by-byte rather than memcpy'd from a literal: this is a
     * BYTE buffer, not a C string, and the two differ precisely in whether a
     * terminator belongs in it. (clang-tidy's bugprone-not-null-terminated-
     * result says the same thing about the memcpy form, and it is right to.) */
    uint8_t out[] = {'h', 'e', 'l', 'l', 'o', ' ', 't', 'l', 's'};
    TEST_ASSERT_TRUE(
        step_until_done(cli, sv[1], true, out, (int64_t)sizeof out));
    TEST_ASSERT_EQUAL_INT64(9, velo_tls_bytes_transferred(cli));

    uint8_t in[64];
    memset(in, 0, sizeof in);
    TEST_ASSERT_TRUE(
        step_until_done(srv, sv[0], false, in, (int64_t)sizeof in));
    TEST_ASSERT_EQUAL_INT64(9, velo_tls_bytes_transferred(srv));
    TEST_ASSERT_EQUAL_INT(0, memcmp(in, "hello tls", 9));

    /* A clean close_notify is DONE-with-zero, which is end of stream — not
     * "try again" (that is WANT_READ) and not an error. */
    TEST_ASSERT_EQUAL_INT(VELO_TLS_DONE, velo_tls_shutdown(cli));
    velo_tls_step_t eof = VELO_TLS_WANT_READ;
    for (int i = 0; i < 64 && eof != VELO_TLS_DONE; i++) {
        eof = velo_tls_read_step(srv, in, (int64_t)sizeof in);
        if (eof == VELO_TLS_ERROR || !wait_for(sv[0], eof)) {
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(VELO_TLS_DONE, eof);
    TEST_ASSERT_EQUAL_INT64(0, velo_tls_bytes_transferred(srv));

    /* conn_free releases the SESSION and not the fd: the close below must
     * still succeed, which is what proves the shim kept its hands off it. */
    velo_tls_conn_free(srv);
    velo_tls_conn_free(cli);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[0]));
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[1]));
    velo_tls_ctx_free(sc);
    velo_tls_ctx_free(cc);
    velo_tls_ctx_free(NULL); /* NULL-safe, like every destroy here */
    velo_tls_conn_free(NULL);
}

void
test_tls_want_write_is_reported_as_want_write(void)
{
    /* WITHOUT THIS CASE THE CROSS-DIRECTION RULE IS UNPINNED, and that is
     * measured rather than assumed: planting the swap (WANT_WRITE answered as
     * WANT_READ) into src/velo/lib/tls.c left the round trip above and the
     * whole velo-level round trip GREEN, because a small handshake over a
     * loopback pair never fills a send buffer and so never produces a
     * WANT_WRITE at all. A rule no fixture reaches is documentation.
     *
     * So this one reaches it on purpose: shrink the socket's send buffer,
     * stop reading on the peer, and push far more plaintext than can fit.
     * The record layer then has bytes it cannot hand to the kernel and must
     * say WANT_WRITE -- the one situation where answering WANT_READ parks a
     * writer on readability while the peer waits for it to write, which is
     * the deadlock the vocabulary exists to prevent.
     */
    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    /* Small enough that a few writes fill it; the kernel may round this up,
     * which is why the loop below is generous rather than exact. */
    shrink_buffer(sv[1], SO_SNDBUF);
    shrink_buffer(sv[0], SO_RCVBUF);

    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL(srv);
    TEST_ASSERT_NOT_NULL(cli);
    TEST_ASSERT_TRUE_MESSAGE(handshake_both(srv, sv[0], cli, sv[1]),
                             velo_tls_error_string());

    /* The server never reads from here on, so the pipe backs up. */
    static uint8_t big[8192];
    memset(big, 'x', sizeof big);
    bool saw_want_write = false;
    velo_tls_step_t last = VELO_TLS_DONE;
    unsigned long long written = 0;
    unsigned long long offered = 0; /* bounds the loop even with no progress */
    while (offered < FILL_BUDGET_BYTES && !saw_want_write) {
        last = velo_tls_write_step(cli, big, (int64_t)sizeof big);
        offered += sizeof big;
        if (last == VELO_TLS_WANT_WRITE) {
            saw_want_write = true;
        } else if (last == VELO_TLS_ERROR) {
            break;
        } else if (last == VELO_TLS_DONE) {
            written += (unsigned long long)velo_tls_bytes_transferred(cli);
        }
    }
    char why[256];
    (void)snprintf(why, sizeof why,
                   "a write into a full socket must answer WANT_WRITE, not "
                   "WANT_READ (the cross-direction rule in velo/tls.h); wrote "
                   "%llu bytes of a %llu-byte budget, last step %d",
                   written, FILL_BUDGET_BYTES, (int)last);
    TEST_ASSERT_TRUE_MESSAGE(saw_want_write, why);

    velo_tls_conn_free(srv);
    velo_tls_conn_free(cli);
    (void)pair_close(sv[0]);
    (void)pair_close(sv[1]);
    velo_tls_ctx_free(sc);
    velo_tls_ctx_free(cc);
}

/* THE DIRECTION RULE ITSELF (gitea #127 / C16), as an absolute pin.
 *
 * `velo_tlslang_step_events` is the ONE place a WANT_* becomes a `velo_io_wait`
 * event mask, read by the VM's VELO_OP_TLS_STEP and by the C backend's emitted
 * park -- so neither backend can hold an opinion of its own about it, and a
 * SWAPPED mask is invisible to every velo-level round trip (the case above
 * explains why: a loopback handshake never produces a WANT_WRITE). A parity
 * case cannot catch it either, for the reason bits.velo records: the two
 * backends share this C, so they would be wrong together.
 *
 * Hence an ABSOLUTE assertion on each of the four answers, including the two
 * that must be ZERO: a DONE or an ERROR asks for no wait at all, and a caller
 * that parked on those would park for ever. */
void
test_tls_step_events_names_the_direction(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_IO_READ,
                          velo_tlslang_step_events((int)VELO_TLS_WANT_READ));
    TEST_ASSERT_EQUAL_INT(VELO_IO_WRITE,
                          velo_tlslang_step_events((int)VELO_TLS_WANT_WRITE));
    TEST_ASSERT_EQUAL_INT(0, velo_tlslang_step_events((int)VELO_TLS_DONE));
    TEST_ASSERT_EQUAL_INT(0, velo_tlslang_step_events((int)VELO_TLS_ERROR));
    /* The two masks are DISTINCT bits, which is the property the rule rests on:
     * if they ever collapsed, honouring the direction would mean nothing. */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_IO_READ, VELO_IO_WRITE);
}

/* The C backend's whole park DECISION over a real session -- the mask AND the
 * descriptor, which is the other half `velo_io_wait` needs. `velo_cg_tls_wait`
 * is what the emitted state machine calls, so this is the native mirror of the
 * VM's own park; both read the direction from the function pinned just above,
 * and both must refuse to park a session that has no descriptor (a wait on -1
 * could only last for ever). */
void
test_tls_cg_wait_reports_the_mask_and_the_fd(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    velo_tls_conn_t *s = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL_MESSAGE(s, velo_tls_error_string());
    /* The accessor the park reads, and the ONE thing velo ever learns about a
     * descriptor -- inside C, never as a value (C15's `sock_fd` is retired). */
    TEST_ASSERT_EQUAL_INT(sv[0], velo_tls_conn_fd(s));
    int fd = -1;
    TEST_ASSERT_EQUAL_INT(VELO_IO_READ,
                          velo_cg_tls_wait(s, (int)VELO_TLS_WANT_READ, &fd));
    TEST_ASSERT_EQUAL_INT(sv[0], fd);
    TEST_ASSERT_EQUAL_INT(VELO_IO_WRITE,
                          velo_cg_tls_wait(s, (int)VELO_TLS_WANT_WRITE, &fd));
    TEST_ASSERT_EQUAL_INT(sv[0], fd);
    TEST_ASSERT_EQUAL_INT(0, velo_cg_tls_wait(s, (int)VELO_TLS_DONE, &fd));
    /* No session at all: no descriptor and no park, whichever way the step
     * pointed. */
    fd = 0;
    TEST_ASSERT_EQUAL_INT(0,
                          velo_cg_tls_wait(NULL, (int)VELO_TLS_WANT_READ, &fd));
    TEST_ASSERT_EQUAL_INT(-1, fd);
    TEST_ASSERT_EQUAL_INT(-1, velo_tls_conn_fd(NULL));
    velo_tls_conn_free(s);
    velo_tls_ctx_free(sc);
    (void)pair_close(sv[0]);
    (void)pair_close(sv[1]);
}

void
test_tls_conn_free_restores_the_fd_mode(void)
{
    /* THE FD IS BORROWED AND SO ARE ITS FLAGS. `*_begin` sets `O_NONBLOCK`
     * for the session's own benefit; `conn_free` must put the original mode
     * back, because the descriptor belongs to the velo `Socket` whose pool
     * minted it and every `sock_*` builtin does ONE blocking read/write with
     * no EAGAIN handling.
     *
     * Reproduced rather than asserted on the flag word alone: a small send
     * buffer and a peer that never reads means the second `velo_ipc_write`
     * below WOULD fail with EAGAIN if the mode leaked — which is exactly the
     * spurious `IoError` a program would see on a Socket it never asked to be
     * non-blocking. `velo_ipc_write` is the same call `sock_write` makes.
     */
    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    shrink_buffer(sv[0], SO_SNDBUF);
    shrink_buffer(sv[1], SO_RCVBUF);
    /* sv[1] is the TEST's own end and is never handed to the shim; making it
     * non-blocking is what lets the drain loop below stop rather than park on
     * an empty socket. sv[0] -- the borrowed one, whose mode is the subject
     * here -- is left exactly as velo_ipc_pair made it (blocking, by that
     * call's contract). */
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(sv[1]));

#if !defined(_WIN32)
    /* POSIX can read the whole flag WORD, so it pins the exact restore; the
     * Windows probe below can only tell the two modes apart (and must not
     * probe "blocking" here: that answer has to be a socket's last use). */
    int before = fd_status_flags(sv[0]);
    TEST_ASSERT_TRUE(before >= 0);
    TEST_ASSERT_EQUAL_INT(0, fd_nonblocking(sv[0])); /* a fresh pair blocks */
#endif

    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL_MESSAGE(srv, velo_tls_error_string());
    TEST_ASSERT_EQUAL_INT(1, fd_nonblocking(sv[0]));

    /* What that mode MEANS, demonstrated while the session still holds it:
     * with nobody reading and a small send buffer, a single write eventually
     * makes NO progress (EAGAIN / WSAEWOULDBLOCK, which velo_ipc_write_once
     * reports as 0 bytes) instead of blocking. That is the spurious `IoError`
     * a program would get from `sock_write` on a Socket it never asked to be
     * non-blocking — so the restore below is fixing a real consequence, not
     * tidying a flag. One write per call, not velo_ipc_write: the latter
     * loops over partial writes, which is the wrong instrument for "did this
     * block?". Bounded, and non-blocking by construction, so it always
     * terminates. */
    static uint8_t fill[8192];
    memset(fill, 'z', sizeof fill);
    bool saw_eagain = false;
    bool write_failed = false;
    unsigned long long written = 0;
    unsigned long long offered = 0; /* bounds the loop even with no progress */
    while (offered < FILL_BUDGET_BYTES && !saw_eagain) {
        uint32_t put = 0;
        offered += sizeof fill;
        if (velo_ipc_write_once(sv[0], fill, sizeof fill, &put) != 0) {
            write_failed = true;
            break;
        }
        written += put;
        saw_eagain = put == 0;
    }
    char why[256];
    (void)snprintf(why, sizeof why,
                   "*_begin must really put the fd in non-blocking mode (the "
                   "mode the restore below undoes); wrote %llu bytes of a "
                   "%llu-byte budget%s",
                   written, FILL_BUDGET_BYTES,
                   write_failed ? ", then the write FAILED" : "");
    TEST_ASSERT_TRUE_MESSAGE(saw_eagain, why);

    velo_tls_conn_free(srv);

    /* Drain what the fill loop above put in, then one ordinary blocking write
     * that fits: the owner's Socket is usable again, which is the whole point
     * of restoring the mode. (It cannot be shown by filling the buffer here —
     * once the mode IS restored, a write into a full buffer blocks forever,
     * which is correct behaviour and an unbounded test. The fill loop above is
     * where the consequence is demonstrated, and the mode assertions below
     * are the deterministic pin: dropping tls_restore_flags fails them.) */
    uint8_t sink[8192];
    uint32_t got = 0;
    while (velo_ipc_read(sv[1], sink, sizeof sink, &got) == 0 && got > 0) {
        /* drain */
    }
    uint32_t wrote = 0;
    static const uint8_t small_msg[] = {'o', 'k'};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, velo_ipc_write(sv[0], small_msg, sizeof small_msg, &wrote),
        "a blocking write on the owner's Socket must succeed after a TLS "
        "session on the same fd was released");
    TEST_ASSERT_EQUAL_UINT32(2, wrote);

#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        before, fd_status_flags(sv[0]),
        "velo_tls_conn_free must put the descriptor flags back");
#endif
    /* Last use of sv[0] (the Windows probe's rule): nothing is queued on it
     * to read, since sv[1] never writes. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, fd_nonblocking(sv[0]),
                                  "velo_tls_conn_free must put the socket "
                                  "back in blocking mode");

    (void)pair_close(sv[0]);
    (void)pair_close(sv[1]);
    velo_tls_ctx_free(sc);
}

/* EVERY early-failure path of `*_begin` restores the fd's mode too — the
 * re-review of C15 found the "hostname too long" arm of connect_begin freeing
 * the session WITHOUT tls_restore_flags while its SNI-failure neighbour did it
 * right: a copy-paste gap in the very hardening the header promises. Pinned on
 * the flag word (POSIX) and the mode probe (both): an over-length hostname (>=
 * sizeof conn->hostname, 256) must leave the borrowed descriptor exactly as it
 * was. */
static void
test_tls_connect_begin_failure_restores_the_fd_mode(void)
{
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
#if !defined(_WIN32)
    int before = fd_status_flags(sv[0]);
    TEST_ASSERT_TRUE(before >= 0);
    TEST_ASSERT_EQUAL_INT(0, before & O_NONBLOCK);
#endif

    char too_long[300];
    memset(too_long, 'a', sizeof too_long - 1);
    too_long[sizeof too_long - 1] = '\0';
    velo_tls_conn_t *c = velo_tls_connect_begin(cc, sv[0], too_long);
    TEST_ASSERT_NULL_MESSAGE(c, "an over-length hostname must be refused");
    TEST_ASSERT_NOT_NULL(strstr(velo_tls_error_string(), "hostname too long"));
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        before, fd_status_flags(sv[0]),
        "a failed connect_begin must leave the borrowed fd's flags unchanged");
#endif
    /* Both platforms, and on Windows the whole pin (the probe's last-use
     * rule: sv[0] is closed next). */
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, fd_nonblocking(sv[0]),
                                  "a failed connect_begin must leave the "
                                  "borrowed socket blocking");

    (void)pair_close(sv[0]);
    (void)pair_close(sv[1]);
    velo_tls_ctx_free(cc);
}

/* THE PEER-CLOSE BIT, IN BOTH DIRECTIONS (gitea #128 / C17 review Should-fix
 * 3). `http.read_request_tls` answers 400 "connection closed before a complete
 * request" for a client that hangs up mid-request and 500 for every other TLS
 * failure, and the ONLY thing it can key that on is
 * velo_tls_last_error_is_peer_close() -- every peer-close shape arrives as a
 * plain VELO_TLS_ERROR, and matching the message text from velo is not an
 * interface. So this pins the predicate where the http case cannot see it: an
 * abrupt hang-up reads back TRUE, and an ordinary failure on either side of it
 * reads back FALSE, which is what keeps the bit from outliving its failure. */
void
test_tls_peer_close_is_told_apart_from_other_failures(void)
{
    /* Before: an ordinary misconfiguration is NOT a peer close. */
    TEST_ASSERT_NULL(velo_tls_server_ctx_new(CERT_PATH, EMPTY_KEY_PATH));
    TEST_ASSERT_FALSE_MESSAGE(velo_tls_last_error_is_peer_close(),
                              "a bad key is the operator's failure, not the "
                              "peer's");

    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL_MESSAGE(srv, velo_tls_error_string());
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL_MESSAGE(cli, velo_tls_error_string());
    TEST_ASSERT_TRUE_MESSAGE(handshake_both(srv, sv[0], cli, sv[1]),
                             velo_tls_error_string());

    /* Half a request, then the peer disappears WITHOUT a close_notify -- the
     * exact shape of a client that dies (or is killed) mid-request, and the
     * one the velo-level `tls_http_peer_close_is_400` case drives from the
     * other end. */
    uint8_t half[] = {'G', 'E', 'T', ' ', '/', 'x', ' ', 'H', 'T', 'T'};
    TEST_ASSERT_TRUE(
        step_until_done(cli, sv[1], true, half, (int64_t)sizeof half));
    velo_tls_conn_free(cli);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[1]));

    uint8_t in[64];
    velo_tls_step_t st = VELO_TLS_WANT_READ;
    bool saw_error = false;
    for (int i = 0; i < 64 && !saw_error; i++) {
        st = velo_tls_read_step(srv, in, (int64_t)sizeof in);
        if (st == VELO_TLS_ERROR) {
            saw_error = true;
            break;
        }
        if (st == VELO_TLS_DONE && velo_tls_bytes_transferred(srv) == 0) {
            break; /* a CLEAN end of stream -- not what this peer did */
        }
        if ((st == VELO_TLS_WANT_READ || st == VELO_TLS_WANT_WRITE) &&
            !wait_for(sv[0], st)) {
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw_error,
                             "a TCP close with no close_notify must reach the "
                             "caller as an ERROR, not as a clean end of "
                             "stream");
    TEST_ASSERT_TRUE_MESSAGE(velo_tls_last_error_is_peer_close(),
                             velo_tls_error_string());

    /* After: the very next unrelated failure clears it again. A bit that
     * stuck here would send http's 400 arm every subsequent 500. */
    TEST_ASSERT_EQUAL_INT(VELO_TLS_ERROR, velo_tls_read_step(srv, NULL, 16));
    TEST_ASSERT_FALSE_MESSAGE(velo_tls_last_error_is_peer_close(),
                              "a missing buffer is this process's own bug, "
                              "not a peer close");

    velo_tls_conn_free(srv);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[0]));
    velo_tls_ctx_free(sc);
    velo_tls_ctx_free(cc);
}

/* A PEER THAT RESETS MID-HANDSHAKE IS A PEER CLOSE TOO, and on Windows it
 * arrives in Winsock's vocabulary (gitea #129 S3).
 *
 * The case above cannot see the Winsock twin: OpenSSL 3 reports a peer's
 * departure on SSL_read_ex/SSL_write_ex as SSL_ERROR_SYSCALL with the call's
 * return of 0, tls_classify's "no close_notify" arm, which reads no system
 * error code at all -- measured on both platforms, so it stays green with the
 * twin deleted. SSL_do_handshake instead returns -1, and a reset there goes
 * through tls_capture_error, whose empty-queue fallback reads the platform's
 * own error slot: errno == ECONNRESET on POSIX ("handshake: Connection reset
 * by peer"), and on Windows WSAGetLastError() == WSAECONNRESET ("handshake:
 * winsock error 10054", measured under wine) -- errno stays 0 there. Deleting
 * either half of the twin (the WSAGetLastError fallback, or the WSAE* codes
 * in tls_errno_is_peer_close) turns this case red on Windows.
 *
 * The reset is made, not hoped for: the server's first flight is left UNREAD
 * on the client end before it closes, and a socket closed with unread bytes
 * queued is reset rather than closed (TCP sends an RST -- Windows' pair is
 * loopback TCP; a Linux AF_UNIX pair reports ECONNRESET to the peer). */
void
test_tls_handshake_reset_is_a_peer_close(void)
{
    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL_MESSAGE(srv, velo_tls_error_string());
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL_MESSAGE(cli, velo_tls_error_string());

    TEST_ASSERT_EQUAL_INT(VELO_TLS_WANT_READ, velo_tls_handshake_step(cli));
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(sv[0], 2000));
    TEST_ASSERT_EQUAL_INT(VELO_TLS_WANT_READ, velo_tls_handshake_step(srv));
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(sv[1], 2000)); /* unread */
    velo_tls_conn_free(cli);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[1]));

#if !defined(_WIN32)
    /* Belt: should a step WRITE to the departed peer (an alert), POSIX raises
     * SIGPIPE, whose default kills the process; the velo binary ignores it
     * in main.c, this test binary has no such set-up. Windows has none. */
    void (*prev)(int) = signal(SIGPIPE, SIG_IGN);
#endif
    velo_tls_step_t st = VELO_TLS_WANT_READ;
    for (int i = 0; i < 64; i++) {
        st = velo_tls_handshake_step(srv);
        if (st == VELO_TLS_ERROR || st == VELO_TLS_DONE ||
            !wait_for(sv[0], st)) {
            break;
        }
    }
#if !defined(_WIN32)
    (void)signal(SIGPIPE, prev);
#endif
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TLS_ERROR, st,
                                  "a handshake whose peer reset must fail");
    /* Reached the SYSTEM-ERROR path, not tls_classify's EOF arm -- else this
     * case would pin nothing the one above does not. */
    TEST_ASSERT_NULL_MESSAGE(strstr(velo_tls_error_string(), "close_notify"),
                             velo_tls_error_string());
    TEST_ASSERT_TRUE_MESSAGE(velo_tls_last_error_is_peer_close(),
                             velo_tls_error_string());

    velo_tls_conn_free(srv);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[0]));
    velo_tls_ctx_free(sc);
    velo_tls_ctx_free(cc);
}

/* THE TIMEOUT BIT (gitea #253/#330). Nothing in THIS file's shim ever marks
 * it -- a deadline passing is a BACKEND decision (the VM's VELO_OP_TLS_STEP,
 * or codegen_async_net.c's emitted park), never something velo_tls_read_step/
 * _write_step itself can observe -- so this pins the two halves the backends
 * rely on directly: velo_tls_mark_timeout() is visible immediately through
 * velo_tls_last_error_is_timeout(), and the VERY NEXT step on the session --
 * genuine or not -- clears it automatically, the same "reset before touching
 * the wire" place conn->last_n uses. A bit that stuck here would read a
 * LATER, unrelated failure as a timeout too. */
void
test_tls_mark_timeout_is_told_apart_and_resets(void)
{
    TEST_ASSERT_FALSE_MESSAGE(velo_tls_last_error_is_timeout(),
                              "nothing has timed out yet");

    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL_MESSAGE(srv, velo_tls_error_string());
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL_MESSAGE(cli, velo_tls_error_string());
    TEST_ASSERT_TRUE_MESSAGE(handshake_both(srv, sv[0], cli, sv[1]),
                             velo_tls_error_string());

    /* The client has written nothing: a read on the server's side WANTs
     * rather than fails -- exactly the step a backend's own timeout-decision
     * code runs before deciding not to wait it out any longer. */
    uint8_t in[16];
    velo_tls_step_t st = velo_tls_read_step(srv, in, (int64_t)sizeof in);
    TEST_ASSERT_TRUE_MESSAGE(
        st == VELO_TLS_WANT_READ || st == VELO_TLS_WANT_WRITE,
        "an idle peer with nothing written must WANT, not fail or finish");
    velo_tls_mark_timeout();
    TEST_ASSERT_TRUE_MESSAGE(velo_tls_last_error_is_timeout(),
                             "mark_timeout must be visible immediately");

    (void)velo_tls_read_step(srv, in, (int64_t)sizeof in);
    TEST_ASSERT_FALSE_MESSAGE(
        velo_tls_last_error_is_timeout(),
        "a later step on the same session must clear the earlier mark");

    velo_tls_conn_free(srv);
    velo_tls_conn_free(cli);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[0]));
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[1]));
    velo_tls_ctx_free(sc);
    velo_tls_ctx_free(cc);
}

/* docs/dos-census.md row T2, DEC-DOS-9 (a): a velo client refuses a server's
 * renegotiation. A raw OpenSSL server held to TLS 1.2 (1.3 has none) sends a
 * HelloRequest after the handshake; the client answers it with the
 * no_renegotiation alert, so the server's renegotiation FAILS instead of
 * completing. OpenSSL's own client default would follow it. */
void
test_tls_client_refuses_renegotiation(void)
{
    SSL_CTX *raw = SSL_CTX_new(TLS_server_method());
    TEST_ASSERT_NOT_NULL(raw);
    TEST_ASSERT_EQUAL_INT(1,
                          SSL_CTX_set_max_proto_version(raw, TLS1_2_VERSION));
    TEST_ASSERT_EQUAL_INT(1,
                          SSL_CTX_use_certificate_chain_file(raw, CERT_PATH));
    TEST_ASSERT_EQUAL_INT(
        1, SSL_CTX_use_PrivateKey_file(raw, KEY_PATH, SSL_FILETYPE_PEM));
    velo_tls_ctx_t *cc = velo_tls_client_ctx_new(CERT_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());

    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(sv[0]));
    SSL *srv = SSL_new(raw);
    TEST_ASSERT_NOT_NULL(srv);
    TEST_ASSERT_EQUAL_INT(1, SSL_set_fd(srv, sv[0]));
    SSL_set_accept_state(srv);
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL_MESSAGE(cli, velo_tls_error_string());

    bool srv_done = false;
    bool cli_done = false;
    for (int i = 0; i < 200 && !(srv_done && cli_done); i++) {
        if (!srv_done) {
            int r = SSL_do_handshake(srv);
            int e = r == 1 ? SSL_ERROR_NONE : SSL_get_error(srv, r);
            TEST_ASSERT_TRUE(e == SSL_ERROR_NONE || e == SSL_ERROR_WANT_READ ||
                             e == SSL_ERROR_WANT_WRITE);
            srv_done = r == 1;
        }
        if (!cli_done) {
            velo_tls_step_t st = velo_tls_handshake_step(cli);
            TEST_ASSERT_NOT_EQUAL_INT(VELO_TLS_ERROR, st);
            cli_done = st == VELO_TLS_DONE;
        }
        (void)velo_ipc_poll_in(sv[0], 5);
    }
    TEST_ASSERT_TRUE(srv_done && cli_done);

    /* The HelloRequest goes out here; the rest of a renegotiation runs
     * inside the server's SSL_read. */
    TEST_ASSERT_EQUAL_INT(1, SSL_renegotiate(srv));
    TEST_ASSERT_EQUAL_INT(1, SSL_do_handshake(srv));
    bool failed = false;
    uint8_t in[16];
    for (int i = 0; i < 200 && !failed && SSL_renegotiate_pending(srv); i++) {
        (void)velo_tls_read_step(cli, in, (int64_t)sizeof in);
        int r = SSL_read(srv, in, (int)sizeof in);
        if (r <= 0) {
            int e = SSL_get_error(srv, r);
            failed = e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE;
        }
        (void)velo_ipc_poll_in(sv[0], 5);
    }
    TEST_ASSERT_TRUE_MESSAGE(SSL_renegotiate_pending(srv) != 0,
                             "the client followed the server's renegotiation");
    TEST_ASSERT_TRUE_MESSAGE(failed, "the server never saw the refusal");

    velo_tls_conn_free(cli);
    SSL_free(srv);
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[0]));
    TEST_ASSERT_EQUAL_INT(0, pair_close(sv[1]));
    velo_tls_ctx_free(cc);
    SSL_CTX_free(raw);
}

/* gitea #129 S4: the system-roots entry point. On POSIX there is no store API
 * (trust is a PEM bundle `httpclient.velo` probes), so the constructor must
 * REFUSE with a message -- never hand back a context that trusts nothing or
 * everything. On Windows it loads the ROOT store. */
void
test_tls_system_roots_entry_point_per_platform(void)
{
    velo_tls_ctx_t *ctx = velo_tls_client_ctx_system_new();
#if defined(_WIN32)
    TEST_ASSERT_NOT_NULL_MESSAGE(ctx, velo_tls_error_string());
    /* The ROOT store is not empty on any Windows (and wine seeds one). */
    TEST_ASSERT_TRUE_MESSAGE(velo_tls_ctx_trust_count(ctx) >= 1,
                             "the ROOT store loaded no certificate");
    printf("ROOT store: %lld trust anchors\n",
           (long long)velo_tls_ctx_trust_count(ctx));
    /* gitea #516: the store is read ONCE per process; a second context is a
     * new wrapper over the same configuration, and freeing one leaves the
     * other whole. */
    velo_tls_ctx_t *again = velo_tls_client_ctx_system_new();
    TEST_ASSERT_NOT_NULL(again);
    TEST_ASSERT_TRUE(velo_tls_ctx_shares_trust(ctx, again));
    velo_tls_ctx_free(ctx);
    TEST_ASSERT_TRUE(velo_tls_ctx_trust_count(again) >= 1);
    velo_tls_ctx_free(again);
#else
    TEST_ASSERT_NULL(ctx);
    TEST_ASSERT_TRUE(strlen(velo_tls_error_string()) > 0);
#endif
    TEST_ASSERT_EQUAL_INT64(0, velo_tls_ctx_trust_count(NULL));
}

#if !defined(_WIN32)
/* Copy the fixture certificate to @p dst with its mtime set @p age_secs in
 * the past. */
static void
copy_fixture_aged(const char *dst, int age_secs)
{
    FILE *in = fopen(CERT_PATH, "rb");
    TEST_ASSERT_NOT_NULL(in);
    FILE *out = fopen(dst, "wb");
    TEST_ASSERT_NOT_NULL(out);
    char buf[4096]; /* the fixture certificate is well under one block */
    size_t n = fread(buf, 1, sizeof buf, in);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_UINT64(n, fwrite(buf, 1, n, out));
    fclose(in);
    fclose(out);
    struct timeval tv[2];
    gettimeofday(&tv[0], NULL);
    tv[0].tv_sec -= age_secs;
    tv[1] = tv[0];
    TEST_ASSERT_EQUAL_INT(0, utimes(dst, tv));
}

/* The cache settles on ctime too, which a copy just made has set to now. */
static void
settle_ctime(void)
{
    sleep(3);
}

/* gitea #516: a client context over a SETTLED trust file is built once and
 * shared; a file written moments ago is rebuilt every time (it could be
 * rewritten inside one clock tick), and a file changed after it was cached is
 * not served stale. */
void
test_tls_client_context_shares_a_settled_trust_file(void)
{
    const char *path = "velo_tls_cache_pin.pem";
    copy_fixture_aged(path, 3600);
    settle_ctime();
    velo_tls_ctx_t *a = velo_tls_client_ctx_new(path);
    velo_tls_ctx_t *b = velo_tls_client_ctx_new(path);
    TEST_ASSERT_NOT_NULL_MESSAGE(a, velo_tls_error_string());
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_TRUE(velo_tls_ctx_shares_trust(a, b));
    velo_tls_ctx_free(a);
    TEST_ASSERT_TRUE(velo_tls_ctx_trust_count(b) >= 1);
    velo_tls_ctx_free(b);

    /* The same path, replaced by a file with a later mtime: a miss. */
    velo_tls_ctx_t *old = velo_tls_client_ctx_new(path);
    copy_fixture_aged(path, 1800);
    settle_ctime();
    velo_tls_ctx_t *fresh = velo_tls_client_ctx_new(path);
    TEST_ASSERT_NOT_NULL(old);
    TEST_ASSERT_NOT_NULL(fresh);
    TEST_ASSERT_FALSE(velo_tls_ctx_shares_trust(old, fresh));
    velo_tls_ctx_free(old);

    /* A rewrite that restores the old mtime and size still moves ctime: a
     * miss. */
    struct stat before;
    TEST_ASSERT_EQUAL_INT(0, stat(path, &before));
    {
        FILE *rw = fopen(path, "r+b");
        TEST_ASSERT_NOT_NULL(rw);
        int ch = fgetc(rw);
        TEST_ASSERT_TRUE(ch != EOF);
        TEST_ASSERT_EQUAL_INT(0, fseek(rw, 0, SEEK_SET));
        TEST_ASSERT_TRUE(fputc(ch, rw) != EOF);
        fclose(rw);
        struct timeval tv[2];
        tv[0].tv_sec = before.st_atime;
        tv[0].tv_usec = 0;
        tv[1].tv_sec = before.st_mtime;
        tv[1].tv_usec = 0;
        TEST_ASSERT_EQUAL_INT(0, utimes(path, tv));
    }
    settle_ctime();
    velo_tls_ctx_t *rewritten = velo_tls_client_ctx_new(path);
    TEST_ASSERT_NOT_NULL(rewritten);
    TEST_ASSERT_FALSE(velo_tls_ctx_shares_trust(fresh, rewritten));
    velo_tls_ctx_free(rewritten);
    velo_tls_ctx_free(fresh);

    /* A file written just now is never cached. */
    copy_fixture_aged(path, 0);
    velo_tls_ctx_t *c = velo_tls_client_ctx_new(path);
    velo_tls_ctx_t *d = velo_tls_client_ctx_new(path);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_FALSE(velo_tls_ctx_shares_trust(c, d));
    velo_tls_ctx_free(c);
    velo_tls_ctx_free(d);
    (void)remove(path);
}
#endif

#if defined(_WIN32)
/* The fixture certificate as DER, via crypt32's own PEM decoder; returns the
 * length (0 on failure). */
static DWORD
fixture_der(BYTE *out, DWORD cap)
{
    FILE *f = fopen(CERT_PATH, "rb");
    if (f == NULL) {
        return 0;
    }
    char pem[4096];
    size_t n = fread(pem, 1, sizeof pem, f);
    fclose(f);
    DWORD len = cap;
    if (!CryptStringToBinaryA(pem, (DWORD)n, CRYPT_STRING_BASE64HEADER, out,
                              &len, NULL, NULL)) {
        return 0;
    }
    return len;
}

void
test_tls_system_store_anchors_a_chain_and_empty_store_is_refused(void)
{
    /* A PRIVATE system store, so the pin writes nothing a real ROOT store
     * would need privileges for. The fixture's self-signed certificate is the
     * only anchor in it; a client built from the store must verify the
     * fixture server (a chain anchored in the store), and a store holding
     * nothing must be refused, not turned into a trust-nothing context. */
    BYTE der[4096];
    DWORD dlen = fixture_der(der, sizeof der);
    TEST_ASSERT_TRUE_MESSAGE(dlen > 0, "fixture PEM did not decode");

    HCERTSTORE hs = CertOpenSystemStoreA(0, "VELOTESTS4");
    TEST_ASSERT_NOT_NULL(hs);
    PCCERT_CONTEXT added = NULL;
    TEST_ASSERT_TRUE(CertAddEncodedCertificateToStore(
        hs, X509_ASN_ENCODING, der, dlen, CERT_STORE_ADD_REPLACE_EXISTING,
        &added));
    /* Close before the client reads: a system store persists on close (wine)
     * or at once (Windows); either way the reader must see a committed one. */
    CertFreeCertificateContext(added);
    CertCloseStore(hs, 0);

    velo_tls_ctx_t *cc = velo_tls_client_ctx_system_store_new("VELOTESTS4");
    TEST_ASSERT_NOT_NULL_MESSAGE(cc, velo_tls_error_string());
    TEST_ASSERT_EQUAL_INT64(1, velo_tls_ctx_trust_count(cc));

    velo_tls_ctx_t *sc = velo_tls_server_ctx_new(CERT_PATH, KEY_PATH);
    TEST_ASSERT_NOT_NULL_MESSAGE(sc, velo_tls_error_string());
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_tls_conn_t *srv = velo_tls_accept_begin(sc, sv[0]);
    TEST_ASSERT_NOT_NULL(srv);
    velo_tls_conn_t *cli = velo_tls_connect_begin(cc, sv[1], "localhost");
    TEST_ASSERT_NOT_NULL(cli);
    bool ok = handshake_both(srv, sv[0], cli, sv[1]);
    velo_tls_conn_free(srv);
    velo_tls_conn_free(cli);
    (void)pair_close(sv[0]);
    (void)pair_close(sv[1]);
    velo_tls_ctx_free(sc);
    velo_tls_ctx_free(cc);
    TEST_ASSERT_TRUE_MESSAGE(ok, "a chain anchored in the store must verify");

    /* Cleanup (best effort: a leftover cert only re-plants the same one). */
    hs = CertOpenSystemStoreA(0, "VELOTESTS4");
    TEST_ASSERT_NOT_NULL(hs);
    PCCERT_CONTEXT planted = CertEnumCertificatesInStore(hs, NULL);
    TEST_ASSERT_NOT_NULL(planted);
    (void)CertDeleteCertificateFromStore(planted);
    CertCloseStore(hs, 0);
    /* A store with nothing in it is refused with a message. */
    TEST_ASSERT_NULL(velo_tls_client_ctx_system_store_new("VELOEMPTYS4"));
    /* Drop both private stores (CertOpenSystemStore creates a persistent
     * registry key; a disposable wine prefix does not care, a real box does).
     */
    (void)CertUnregisterSystemStore(L"VELOTESTS4",
                                    CERT_SYSTEM_STORE_CURRENT_USER);
    (void)CertUnregisterSystemStore(L"VELOEMPTYS4",
                                    CERT_SYSTEM_STORE_CURRENT_USER);
    TEST_ASSERT_TRUE(strlen(velo_tls_error_string()) > 0);
}
#endif

int
main(void)
{
#if !defined(_WIN32)
    /* As the velo binary does: a write to a peer that hung up is EPIPE, not
     * a death. macOS raises it in the peer-close cases where Linux, on its
     * timing, reports a reset instead. */
    (void)signal(SIGPIPE, SIG_IGN);
#endif
    UNITY_BEGIN();
    RUN_TEST(test_tls_available);
    RUN_TEST(test_tls_bad_key_is_an_error_not_a_crash);
    RUN_TEST(test_tls_client_context_demands_a_trust_file);
    RUN_TEST(test_tls_system_roots_entry_point_per_platform);
#if defined(_WIN32)
    RUN_TEST(test_tls_system_store_anchors_a_chain_and_empty_store_is_refused);
#endif
#if !defined(_WIN32)
    RUN_TEST(test_tls_client_context_shares_a_settled_trust_file);
#endif
    RUN_TEST(test_tls_round_trip_over_a_socketpair);
    RUN_TEST(test_tls_want_write_is_reported_as_want_write);
    RUN_TEST(test_tls_step_events_names_the_direction);
    RUN_TEST(test_tls_cg_wait_reports_the_mask_and_the_fd);
    RUN_TEST(test_tls_conn_free_restores_the_fd_mode);
    RUN_TEST(test_tls_connect_begin_failure_restores_the_fd_mode);
    RUN_TEST(test_tls_peer_close_is_told_apart_from_other_failures);
    RUN_TEST(test_tls_handshake_reset_is_a_peer_close);
    RUN_TEST(test_tls_mark_timeout_is_told_apart_and_resets);
    RUN_TEST(test_tls_client_refuses_renegotiation);
    return UNITY_END();
}
