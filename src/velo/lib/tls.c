/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tls.c
 * @brief The OpenSSL arm of velo/tls.h.
 *
 * ONE backend, behind a header that names none: a Windows SChannel or an
 * mbedTLS arm would be a SECOND file compiled instead of this one, not an
 * `#ifdef` inside it. The not-supported stub at the bottom is what a build
 * with no TLS library compiles.
 *
 * OpenSSL ON WINDOWS IS THIS SAME FILE: the MinGW
 * cross build and MSVC/vcpkg compile this arm too. Its platform seams are
 * exactly two, each a local `#if defined(_WIN32)` beside its POSIX twin:
 * the socket MODE (tls_set_nonblocking/tls_restore_mode -- Windows cannot
 * read a socket's mode back, DEC-129-8) and the SYSTEM ERROR a peer close
 * arrives as (tls_errno_is_peer_close/tls_clear_sys_error -- Winsock reports
 * through WSAGetLastError, never errno). The descriptor itself needs no seam:
 * the runtime's `int` fd on Windows IS a SOCKET truncated by velo/core/ipc.c's
 * fit-guarded helper, which is OpenSSL's own `SSL_set_fd(SSL *, int)`
 * convention there.
 *
 * The whole file is a translation of one vocabulary into another:
 * OpenSSL's `SSL_get_error` codes into velo/tls.h's @ref velo_tls_step_t. The
 * translation is the load-bearing part -- see the WANT_* cross-direction note
 * in the header -- and it lives here, once, rather than at each of the five
 * call sites that would otherwise each get it slightly wrong.
 */
#include "velo/tls.h"

#include <stdbool.h>
/* <stddef.h> for NULL, UNCONDITIONALLY and above the arm split: BOTH arms use
 * it, and the not-supported one uses nothing else that would drag it in.
 * Review Blocker, and it was invisible from here: MinGW's <stdint.h> defines
 * NULL transitively while glibc's does not, so the stub arm compiled on the
 * Windows cross build and failed on a Linux box configured without OpenSSL —
 * the one configuration this file exists to keep working. */
#include <stddef.h>
#include <stdint.h>

#if defined(VELO_LIB_HAVE_TLS) && VELO_LIB_HAVE_TLS

/* The OpenSSL API this file is written against: 3.0. OpenSSL 4 deprecates
 * SSL_set1_host and X509_STORE_get0_objects, which 3.x still needs;
 * deprecations after 3.0 are deliberately not reported. */
#if !defined(OPENSSL_API_COMPAT)
#define OPENSSL_API_COMPAT 30000
#endif

#include <errno.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#include "velo/macros.h"

/* AFTER OpenSSL's headers on purpose: <winsock2.h> pulls <windows.h> and with
 * it <wincrypt.h>, whose X509_NAME/X509_EXTENSIONS macros OpenSSL's own
 * headers #undef when they come first. */
#if defined(_WIN32)
// clang-format off
/* wincrypt.h needs windows.h (via winsock2.h) FIRST; MSVC's
 * SDK header is not self-contained, and sorting would put it above. */
#include <winsock2.h> /* WSAGetLastError/WSASetLastError, WSAE* codes */
#include <wincrypt.h> /* CertOpenSystemStoreA ...: the system-roots loader */
// clang-format on

#include "velo/ipc.h" /* velo_ipc_set_[non]blocking: the FIONBIO seam */
#else
#include <fcntl.h>
#endif

/* The last failure on this thread, for velo_tls_error_string(). Thread-local
 * rather than per-connection because the failure a misconfigured server hits
 * first -- velo_tls_server_ctx_new() returning NULL on a certificate that does
 * not match its key -- has no connection to hang off yet. */
static VELO_THREAD_LOCAL char tl_tls_error[256];

/* Whether the failure tl_tls_error describes was the PEER going away --
 * velo_tls_last_error_is_peer_close()'s whole state. It lives BESIDE the
 * message and is written by the same two helpers that write it (tls_fail
 * clears it, tls_classify's two peer arms set it), because the one way this
 * bit can lie is by outliving the failure it belongs to: a stale `true` would
 * make the NEXT, unrelated error read back as a peer close, which is precisely
 * the misreading the predicate exists to prevent. */
static VELO_THREAD_LOCAL bool tl_tls_peer_close;

/* Whether a TIMED `read_tls`/`write_tls`'s deadline expired on this thread's
 * last step -- velo_tls_last_error_is_timeout()'s whole
 * state, the timeout twin of tl_tls_peer_close just above. UNLIKE that one,
 * nothing in THIS file ever sets it: a deadline passing is not a thing
 * OpenSSL or the shim can observe (no step call even happens once a caller
 * decides not to retry), so it is the BACKEND (vm.c's VELO_OP_TLS_STEP, or
 * codegen_async_net.c's emitted park) that calls velo_tls_mark_timeout() --
 * after its own step call, when IT decides the wait would exceed the
 * deadline. It is still cleared HERE, at the top of every read/write/
 * handshake step (the same "reset before touching the wire" place
 * conn->last_n uses), so a stale `true` from an earlier timeout can never
 * bleed into a later, unrelated step's own outcome -- the identical
 * "the one way this bit can lie is by outliving the failure it belongs to"
 * reasoning tl_tls_peer_close's own comment gives. */
static VELO_THREAD_LOCAL bool tl_tls_timeout;

/* What a session's free reads and drops at most (tls_discard_received). */
#define TLS_DISCARD_MAX 65536

struct velo_tls_ctx {
    SSL_CTX *ssl_ctx;
};

struct velo_tls_conn {
    SSL *ssl;
    int fd;
    /* The fd's ORIGINAL descriptor flags, saved at *_begin and put back at
     * velo_tls_conn_free; -1 when they could not be read. On Windows a
     * socket's mode cannot be READ, so this is a SHADOW (DEC-129-8): always 0
     * = "was blocking", by the invariant velo/ipc.h states for every socket
     * in this codebase, and the restore sets blocking. THE FD STAYS THE
     * CALLER'S, SO ITS MODE MUST TOO -- review Should-fix, and it was a real
     * defect rather than hygiene: the Socket's pool owns this descriptor and
     * every `sock_*` builtin does one blocking read/write with NO EAGAIN
     * handling, so an O_NONBLOCK left behind turns the next `sock_write` that
     * fills the send buffer into a spurious `IoError` (measured: errno 11
     * after two writes) on a Socket the program never asked to be
     * non-blocking. */
    int saved_flags;
    /* Plaintext bytes moved by the last read/write step -- see
     * velo_tls_bytes_transferred, and velo_tls_read_step's comment for why the
     * count lives on the session instead of in an out-parameter. Reset by
     * every step BEFORE it touches the wire, so a WANT_* or an ERROR can never
     * read back an earlier call's count. */
    int64_t last_n;
    /* SNI / verification name, owned here so nothing in the header has to hand
     * OpenSSL a `const char *` through its non-const `void *` ctrl macros. */
    char hostname[256];
    /* The OWNER LIST this session is linked on (velo_tls_conn_link), or NULL.
     * The velo Socket whose fd the session rides holds the head,
     * so the Socket's pool -- which a faulting task's teardown frees -- frees
     * the session with it. velo_tls_conn_free unlinks first, so an explicit
     * `close_conn` and the pool can never both free one session. */
    velo_tls_conn_t **link_head;
    velo_tls_conn_t *link_prev;
    velo_tls_conn_t *link_next;
};

/*
 * Whether an errno is the peer going away.
 *
 * ECONNRESET and EPIPE are that just as much as a missing close_notify is:
 * which of the three arrives is a matter of WHO noticed first (the kernel, or
 * OpenSSL reading a truncated record), not of what happened. No caller of
 * velo_tls_last_error_is_peer_close() can act on the difference, and treating a
 * reset as "some other TLS failure" is what would make http's 400 depend on the
 * way a client hung up.
 */
static bool
tls_errno_is_peer_close(int e)
{
#if defined(_WIN32)
    /* THE WINSOCK TWIN. Winsock never sets errno; a socket
     * failure surfaces as WSAGetLastError(), and OpenSSL on Windows pushes
     * THAT code onto the queue as its ERR_LIB_SYS reason -- so a reset reads
     * back as 10054, not ECONNRESET (MinGW's 108). ABORTED is the local
     * stack giving up on a dead peer and SHUTDOWN a send after the peer's
     * half-close: the same "the other end went away" EPIPE means on POSIX.
     * The CRT spellings stay accepted: they are what an errno-based report
     * would carry. */
    if (e == WSAECONNRESET || e == WSAECONNABORTED || e == WSAESHUTDOWN) {
        return true;
    }
#endif
    return e == ECONNRESET || e == EPIPE;
}

/*
 * Clears the platform's "last system error" before an OpenSSL call, so the
 * empty-queue fallback in tls_capture_error can only ever read THIS call's.
 * POSIX: errno. Windows: errno AND the Winsock error -- the two are separate
 * slots there, and a stale WSAECONNRESET from an earlier, unrelated socket
 * call is exactly the kind of leftover that would make the peer-close bit
 * lie.
 */
static void
tls_clear_sys_error(void)
{
    errno = 0;
#if defined(_WIN32)
    WSASetLastError(0);
#endif
}

/*
 * Whether an error-queue entry is one of those errnos.
 *
 * MEASURED, not assumed: OpenSSL 3 does NOT report a failing syscall as
 * SSL_ERROR_SYSCALL + errno the way 1.1 did -- it pushes the errno onto the
 * error queue with the SYSTEM flag set and answers SSL_ERROR_SSL, so a peer
 * that hangs up mid-request arrives here as `error:80000020:system
 * library::Broken pipe` through the generic arm. Reading errno instead of the
 * queue entry (the first version of this) left the bit false for exactly that
 * case, which is the one http's 400 exists for.
 *
 * ERR_GET_LIB ALONE IS THE WHOLE TEST. On 3.x it already folds the SYSTEM flag
 * into ERR_LIB_SYS, and 1.1 -- which has no such flag -- does not define
 * ERR_SYSTEM_ERROR at all, so an extra `#ifdef ERR_SYSTEM_ERROR` guard beside
 * this (there was one) is dead on every OpenSSL that compiles this file.
 */
static bool
tls_code_is_peer_close(unsigned long code)
{
#ifdef SSL_R_UNEXPECTED_EOF_WHILE_READING
    /* OpenSSL 3's spelling of "the peer closed the TCP connection with no
     * close_notify": a read that meets end-of-file at a record boundary is
     * SSL_ERROR_SSL + SSL_R_UNEXPECTED_EOF_WHILE_READING (it is NOT
     * SSL_ERROR_SYSCALL with rc == 0 any more, the 1.1 shape tls_classify
     * handles). MEASURED on 3.5.5 against a loopback TCP peer that wrote a
     * whole reply and dropped the connection: `error:0A000126:SSL
     * routines::unexpected eof while reading`, peer-close bit false -- so
     * the documented "a TCP close with none at all" was only ever true of
     * the socketpair case the unit test uses. `httpclient` keys the
     * until-close body's end on this bit. */
    if (ERR_GET_LIB(code) == ERR_LIB_SSL &&
        ERR_GET_REASON(code) == SSL_R_UNEXPECTED_EOF_WHILE_READING) {
        return true;
    }
#endif
    return ERR_GET_LIB(code) == ERR_LIB_SYS &&
           tls_errno_is_peer_close(ERR_GET_REASON(code));
}

/*
 * Drains OpenSSL's error queue into the thread-local slot.
 *
 * The queue must be emptied whether or not anybody reads the message: a stale
 * entry left behind is what makes the NEXT call's SSL_ERROR_SYSCALL
 * indistinguishable from a real protocol error, and that misreading is how a
 * clean peer disconnect gets reported as a handshake failure.
 *
 * @p what names the operation; the deepest OpenSSL reason is appended when
 * there is one, so the message stays useful with an empty queue (a plain
 * syscall failure) as well as a full one.
 */
static void
tls_capture_error(const char *what)
{
    unsigned long code = 0;
    unsigned long last = 0;
    while ((code = ERR_get_error()) != 0) {
        last = code;
    }
    if (last != 0) {
        char detail[160];
        ERR_error_string_n(last, detail, sizeof detail);
        snprintf(tl_tls_error, sizeof tl_tls_error, "%s: %s", what, detail);
        tl_tls_peer_close = tls_code_is_peer_close(last);
#if defined(_WIN32)
    } else if (WSAGetLastError() >= WSABASEERR) {
        /* Winsock's slot, the errno branch's twin (see tls_clear_sys_error),
         * and checked FIRST: a socket failure lands only here, so a stray
         * errno some CRT call inside OpenSSL left behind must not shadow a
         * WSAECONNRESET. WSAGetLastError() IS GetLastError(), hence the
         * WSABASEERR floor: a leftover non-Winsock Win32 code is not a socket
         * error and falls through. strerror() knows nothing of WSAE* codes,
         * so the number is the message. */
        int wsa = WSAGetLastError();
        snprintf(tl_tls_error, sizeof tl_tls_error, "%s: winsock error %d",
                 what, wsa);
        tl_tls_peer_close = tls_errno_is_peer_close(wsa);
#endif
    } else if (errno != 0) {
        snprintf(tl_tls_error, sizeof tl_tls_error, "%s: %s", what,
                 strerror(errno));
        tl_tls_peer_close = tls_errno_is_peer_close(errno);
    } else {
        snprintf(tl_tls_error, sizeof tl_tls_error, "%s", what);
        tl_tls_peer_close = false;
    }
}

/*
 * Reports a failure this file diagnoses ITSELF -- a NULL session, a missing
 * buffer, an unreadable certificate -- rather than one OpenSSL reported.
 *
 * It exists so that the MESSAGE AND THE PEER-CLOSE BIT ARE WRITTEN TOGETHER AT
 * EVERY SITE. Spelling the snprintf by hand at a dozen places and the flag at
 * none of them is how the flag would come to outlive its failure; there is no
 * such thing here as writing one without the other.
 *
 * @p what names the operation and @p why the reason, joined with ": " -- the
 * same shape tls_capture_error produces, so a caller reading
 * velo_tls_error_string() cannot tell which of the two wrote it.
 */
static void
tls_fail(const char *what, const char *why)
{
    snprintf(tl_tls_error, sizeof tl_tls_error, "%s: %s", what, why);
    tl_tls_peer_close = false;
}

/*
 * OpenSSL's SSL_get_error vocabulary -> velo/tls.h's.
 *
 * THE ONE COPY, and the reason it is one: the mapping's only subtle rule is
 * that WANT_READ/WANT_WRITE describe the DIRECTION THE RECORD LAYER needs, not
 * the direction of the call the caller made, so a read may want writability.
 * Five call sites each reimplementing it is five chances to substitute the
 * call's own direction, which deadlocks against a peer waiting on the other
 * one. `rc` is the failing call's return value, used only to tell OpenSSL's
 * two flavours of SSL_ERROR_SYSCALL apart.
 */
static velo_tls_step_t
tls_classify(SSL *ssl, int rc, const char *what)
{
    int err = SSL_get_error(ssl, rc);
    switch (err) {
    case SSL_ERROR_WANT_READ:
        return VELO_TLS_WANT_READ;
    case SSL_ERROR_WANT_WRITE:
        return VELO_TLS_WANT_WRITE;
    case SSL_ERROR_ZERO_RETURN:
        /* The peer sent close_notify: end of stream, not a failure. Only
         * velo_tls_read_step treats this as DONE-with-zero; anything else
         * reaching it really is a dead session. */
        snprintf(tl_tls_error, sizeof tl_tls_error,
                 "%s: peer closed the TLS session", what);
        tl_tls_peer_close = true;
        return VELO_TLS_ERROR;
    case SSL_ERROR_SYSCALL:
        if (rc == 0) {
            /* A TCP close with NO close_notify. Reported rather than folded
             * into the clean-shutdown case on purpose: it is exactly what a
             * truncation attack looks like, and a caller that cannot tell the
             * two apart cannot defend against one. */
            snprintf(tl_tls_error, sizeof tl_tls_error,
                     "%s: peer closed the connection without close_notify",
                     what);
            tl_tls_peer_close = true;
            return VELO_TLS_ERROR;
        }
        /* A reset or a broken pipe is recognised inside tls_capture_error,
         * from the queue entry or from errno -- one copy of that rule, since
         * OpenSSL 3 routes it through the generic arm below rather than
         * through this one. */
        tls_capture_error(what);
        return VELO_TLS_ERROR;
    default:
        tls_capture_error(what);
        return VELO_TLS_ERROR;
    }
}

/* Puts @p fd in non-blocking mode so no step below can ever stall the
 * scheduler thread it runs on, and hands back the flags it had so
 * velo_tls_conn_free can put them back. Failure is reported through the
 * caller's own NULL return -- a session on a blocking fd would violate the
 * header's central promise, so it is refused rather than allowed to "work" by
 * blocking.
 *
 * WINDOWS (DEC-129-8): there is no F_GETFL -- Winsock can SET a socket's mode
 * (FIONBIO) but never read it back -- so the saved word is a SHADOW: 0, "it
 * was blocking", which velo/ipc.h's invariant makes true of every socket a
 * session can begin on (every socket is blocking by default; the one
 * deliberate exception, the timed `sock_write`, restores blocking
 * before it returns and so never overlaps a *_begin). velo/ipc.h's setters
 * ARE the ioctlsocket(FIONBIO) call, over the same fit-guarded SOCKET<->int
 * mapping every other socket call uses. */
static bool
tls_set_nonblocking(int fd, int *out_saved)
{
#if defined(_WIN32)
    *out_saved = 0;
    return velo_ipc_set_nonblocking(fd) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    *out_saved = flags;
    if (flags < 0) {
        return false;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

/* Puts @p fd back the way tls_set_nonblocking found it (@p saved is what that
 * call handed back). Best-effort and silent: this runs on teardown and
 * failure paths, where there is nobody to report to and nothing useful to do
 * about a failure -- and a descriptor whose flags cannot be set is already
 * being closed. Only ever RESTORES what was read; it never invents a mode
 * (on Windows it restores the blocking shadow, DEC-129-8). */
static void
tls_restore_mode(int fd, int saved)
{
    if (fd < 0 || saved < 0) {
        return;
    }
#if defined(_WIN32)
    (void)velo_ipc_set_blocking(fd);
#else
    (void)fcntl(fd, F_SETFL, saved);
#endif
}

/* tls_restore_mode for a session: the fd and the saved word it carries. */
static void
tls_restore_flags(const velo_tls_conn_t *conn)
{
    tls_restore_mode(conn->fd, conn->saved_flags);
}

bool
velo_tls_available(void)
{
    return true;
}

/* Both modes make velo_tls_write_step's PARTIAL-DONE contract real (gitea
 * #172). Without ENABLE_PARTIAL_WRITE, SSL_write_ex reports success only
 * once the WHOLE buffer is out, so a caller could never see a short count and
 * its remainder loop was untestable; with it, each call returns after at most
 * one TLS record (16 KiB), so a caller MUST loop on the remainder and the
 * task may yield between chunks. ACCEPT_MOVING_WRITE_BUFFER is defensive: a
 * caller that retries a timed-out write with a different buffer address is
 * not rejected as a bad write retry. */
static void
tls_set_write_modes(SSL_CTX *ssl_ctx)
{
    (void)SSL_CTX_set_mode(ssl_ctx, SSL_MODE_ENABLE_PARTIAL_WRITE |
                                        SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
}

/* Neither side renegotiates (docs/dos-census.md row T2, DEC-DOS-9 (a)): a
 * client's request costs the server a full handshake each, and a server's
 * HelloRequest mid-stream would otherwise be followed by the client. The
 * policy is velo's own, not the OpenSSL build's default. */
static void
tls_refuse_renegotiation(SSL_CTX *ssl_ctx)
{
    (void)SSL_CTX_set_options(ssl_ctx, SSL_OP_NO_RENEGOTIATION);
}

velo_tls_ctx_t *
velo_tls_server_ctx_new(const char *cert_pem_path, const char *key_pem_path)
{
    if (cert_pem_path == NULL || key_pem_path == NULL) {
        tls_fail("server context", "a certificate and a key path are required");
        return NULL;
    }
    velo_tls_ctx_t *ctx = calloc(1, sizeof *ctx);
    if (ctx == NULL) {
        tls_fail("server context", "out of memory");
        return NULL;
    }
    ctx->ssl_ctx = SSL_CTX_new(TLS_server_method());
    if (ctx->ssl_ctx == NULL) {
        tls_capture_error("server context");
        free(ctx);
        return NULL;
    }
    tls_set_write_modes(ctx->ssl_ctx);
    tls_refuse_renegotiation(ctx->ssl_ctx);
    /* TLS 1.2 floor: everything below it is broken in public, and a shim whose
     * whole reason to exist is that a velo program should not have to know
     * OpenSSL should not leave that choice to a program that cannot express
     * it. */
    if (SSL_CTX_set_min_proto_version(ctx->ssl_ctx, TLS1_2_VERSION) != 1 ||
        SSL_CTX_use_certificate_chain_file(ctx->ssl_ctx, cert_pem_path) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx->ssl_ctx, key_pem_path,
                                    SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(ctx->ssl_ctx) != 1) {
        tls_capture_error("server context");
        SSL_CTX_free(ctx->ssl_ctx);
        free(ctx);
        return NULL;
    }
    return ctx;
}

/* A client context with the verify policy set and NO trust anchors yet: the
 * half the file-backed and the system-store constructors share. */
static velo_tls_ctx_t *
tls_client_ctx_bare(void)
{
    velo_tls_ctx_t *ctx = calloc(1, sizeof *ctx);
    if (ctx == NULL) {
        tls_fail("client context", "out of memory");
        return NULL;
    }
    ctx->ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (ctx->ssl_ctx == NULL) {
        tls_capture_error("client context");
        free(ctx);
        return NULL;
    }
    tls_set_write_modes(ctx->ssl_ctx);
    tls_refuse_renegotiation(ctx->ssl_ctx);
    if (SSL_CTX_set_min_proto_version(ctx->ssl_ctx, TLS1_2_VERSION) != 1) {
        tls_capture_error("client context");
        SSL_CTX_free(ctx->ssl_ctx);
        free(ctx);
        return NULL;
    }
    SSL_CTX_set_verify(ctx->ssl_ctx, SSL_VERIFY_PEER, NULL);
    return ctx;
}

/* Build a client context over the PEM trust file @p ca_pem_path (no cache). */
static velo_tls_ctx_t *
tls_client_ctx_build(const char *ca_pem_path)
{
    velo_tls_ctx_t *ctx = tls_client_ctx_bare();
    if (ctx == NULL) {
        return NULL;
    }
    if (SSL_CTX_load_verify_locations(ctx->ssl_ctx, ca_pem_path, NULL) != 1) {
        tls_capture_error("client context");
        SSL_CTX_free(ctx->ssl_ctx);
        free(ctx);
        return NULL;
    }
    return ctx;
}

/*
 * THE SHARED CLIENT-CONTEXT CACHE (gitea #516).
 *
 * Loading a trust file (~2.5 ms for a distribution bundle) or the Windows ROOT
 * store (~100 ms) is far longer than a scheduler slice, and a client that
 * builds a fresh context per request repeats it every time. A built client
 * context is immutable, and an SSL_CTX is reference-counted and safe to share
 * across threads for minting sessions, so the process keeps ONE per trust
 * source and hands each caller a new wrapper over a new reference. Freeing a
 * wrapper drops only its own reference.
 *
 * Lock-free by construction: a node is immutable once published, nodes are
 * only ever pushed (never removed or freed), so a reader needs nothing but an
 * acquire load of the head. Two threads that miss together both build, both
 * publish, and later lookups find whichever is first; the loser's context is
 * simply a second entry. The table is bounded (TLS_CACHE_MAX): past it a
 * build is uncached, never refused.
 *
 * A trust FILE is keyed by its path AND (device, inode, mtime, ctime, size),
 * and cached only once it is SETTLED -- its mtime and ctime at least
 * TLS_CACHE_SETTLE_SECS in the past. A file written within that window may
 * still be rewritten inside one clock tick with the same size and the same
 * second, which the signature could not tell apart, so a fresh file is
 * rebuilt every time. A file rewritten after it was cached carries a later
 * mtime or ctime (the settle margin guarantees it is a different second) and
 * misses, including an in-place rewrite that restores the old mtime. On
 * Windows ctime is the creation time, so there only the mtime and size tell
 * a rewrite apart. The Windows ROOT store is keyed by name and read once per
 * process (roots added later are not seen; a refresh needs a store-change
 * notification, which this cache does not hold).
 */
#define TLS_CACHE_MAX 16
#define TLS_CACHE_SETTLE_SECS 2

typedef struct tls_cache_node {
    struct tls_cache_node *next;
    SSL_CTX *ssl_ctx; /* holds one reference for the life of the process */
    int64_t mtime;
    int64_t ctime;
    int64_t size;
    uint64_t ino;
    uint64_t dev;
    char key[]; /* the trust file path, or "store:<name>" */
} tls_cache_node_t;

static _Atomic(tls_cache_node_t *) g_tls_cache_head;
static atomic_int g_tls_cache_count;

/* The identity of a trust file (zeros for a store). */
typedef struct {
    int64_t mtime;
    int64_t ctime;
    int64_t size;
    uint64_t ino;
    uint64_t dev;
} tls_cache_sig_t;

/* A new wrapper over a new reference on @p ssl_ctx, or NULL (nothing taken). */
static velo_tls_ctx_t *
tls_ctx_wrap_shared(SSL_CTX *ssl_ctx)
{
    velo_tls_ctx_t *ctx = calloc(1, sizeof *ctx);
    if (ctx == NULL) {
        return NULL;
    }
    if (SSL_CTX_up_ref(ssl_ctx) != 1) {
        free(ctx);
        return NULL;
    }
    ctx->ssl_ctx = ssl_ctx;
    return ctx;
}

static velo_tls_ctx_t *
tls_cache_find(const char *key, const tls_cache_sig_t *sig)
{
    for (tls_cache_node_t *n =
             atomic_load_explicit(&g_tls_cache_head, memory_order_acquire);
         n != NULL; n = n->next) {
        if (n->mtime == sig->mtime && n->ctime == sig->ctime &&
            n->size == sig->size && n->ino == sig->ino && n->dev == sig->dev &&
            strcmp(n->key, key) == 0) {
            return tls_ctx_wrap_shared(n->ssl_ctx);
        }
    }
    return NULL;
}

/* Publish @p ctx's configuration under (@p key, @p sig); best effort. */
static void
tls_cache_put(const char *key, const tls_cache_sig_t *sig,
              const velo_tls_ctx_t *ctx)
{
    if (atomic_load_explicit(&g_tls_cache_count, memory_order_relaxed) >=
        TLS_CACHE_MAX) {
        return;
    }
    size_t klen = strlen(key);
    tls_cache_node_t *n = malloc(sizeof *n + klen + 1);
    if (n == NULL) {
        return;
    }
    if (SSL_CTX_up_ref(ctx->ssl_ctx) != 1) {
        free(n);
        return;
    }
    n->ssl_ctx = ctx->ssl_ctx;
    n->mtime = sig->mtime;
    n->ctime = sig->ctime;
    n->size = sig->size;
    n->ino = sig->ino;
    n->dev = sig->dev;
    memcpy(n->key, key, klen + 1);
    n->next = atomic_load_explicit(&g_tls_cache_head, memory_order_relaxed);
    while (!atomic_compare_exchange_weak_explicit(&g_tls_cache_head, &n->next,
                                                  n, memory_order_release,
                                                  memory_order_relaxed)) {
    }
    (void)atomic_fetch_add_explicit(&g_tls_cache_count, 1,
                                    memory_order_relaxed);
}

/* The signature of the trust file @p path; false when it cannot be statted or
 * is not yet settled (see the cache's doc). */
static bool
tls_cache_file_sig(const char *path, tls_cache_sig_t *sig)
{
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(path, &st) != 0) {
        return false;
    }
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
#endif
    int64_t now = (int64_t)time(NULL);
    if (now - (int64_t)st.st_mtime < TLS_CACHE_SETTLE_SECS ||
        now - (int64_t)st.st_ctime < TLS_CACHE_SETTLE_SECS) {
        return false;
    }
    sig->mtime = (int64_t)st.st_mtime;
    sig->ctime = (int64_t)st.st_ctime;
    sig->size = (int64_t)st.st_size;
    sig->ino = (uint64_t)st.st_ino;
    sig->dev = (uint64_t)st.st_dev;
    return true;
}

velo_tls_ctx_t *
velo_tls_client_ctx_new(const char *ca_pem_path)
{
    if (ca_pem_path == NULL) {
        tls_fail("client context", "a trust file is required");
        return NULL;
    }
    tls_cache_sig_t sig;
    bool cacheable = tls_cache_file_sig(ca_pem_path, &sig);
    if (cacheable) {
        velo_tls_ctx_t *hit = tls_cache_find(ca_pem_path, &sig);
        if (hit != NULL) {
            return hit;
        }
    }
    velo_tls_ctx_t *ctx = tls_client_ctx_build(ca_pem_path);
    if (ctx != NULL && cacheable) {
        tls_cache_put(ca_pem_path, &sig, ctx);
    }
    return ctx;
}

#if defined(_WIN32)
/* Copy every certificate of the Windows system store `name` into `store`;
 * returns how many were added (0 for an unopenable or empty store). A cert
 * OpenSSL cannot parse, or already holds, is skipped -- the store routinely
 * carries a few of both and one bad entry must not void the rest. */
static int64_t
tls_add_windows_store(X509_STORE *store, const char *name)
{
    HCERTSTORE hs = CertOpenSystemStoreA(0, name);
    if (hs == NULL) {
        return 0;
    }
    int64_t added = 0;
    PCCERT_CONTEXT cc = NULL;
    while ((cc = CertEnumCertificatesInStore(hs, cc)) != NULL) {
        const unsigned char *der = cc->pbCertEncoded;
        X509 *x = d2i_X509(NULL, &der, (long)cc->cbCertEncoded);
        if (x == NULL) {
            ERR_clear_error();
            continue;
        }
        if (X509_STORE_add_cert(store, x) == 1) {
            added++;
        } else {
            ERR_clear_error(); /* an add error: skip this one */
        }
        X509_free(x);
    }
    CertCloseStore(hs, 0);
    return added;
}
#endif

velo_tls_ctx_t *
velo_tls_client_ctx_system_store_new(const char *store_name)
{
#if defined(_WIN32)
    if (store_name == NULL) {
        tls_fail("client context", "a system store name is required");
        return NULL;
    }
    velo_tls_ctx_t *ctx = tls_client_ctx_bare();
    if (ctx == NULL) {
        return NULL;
    }
    if (tls_add_windows_store(SSL_CTX_get_cert_store(ctx->ssl_ctx),
                              store_name) < 1) {
        tls_fail("client context",
                 "the Windows certificate store is empty or unreadable");
        SSL_CTX_free(ctx->ssl_ctx);
        free(ctx);
        return NULL;
    }
    return ctx;
#else
    (void)store_name;
    tls_fail("client context",
             "this platform has no system certificate store API");
    return NULL;
#endif
}

velo_tls_ctx_t *
velo_tls_client_ctx_system_new(void)
{
    static const tls_cache_sig_t no_sig = {0, 0, 0, 0, 0};
    velo_tls_ctx_t *hit = tls_cache_find("store:ROOT", &no_sig);
    if (hit != NULL) {
        return hit;
    }
    velo_tls_ctx_t *ctx = velo_tls_client_ctx_system_store_new("ROOT");
    if (ctx != NULL) {
        tls_cache_put("store:ROOT", &no_sig, ctx);
    }
    return ctx;
}

bool
velo_tls_ctx_shares_trust(const velo_tls_ctx_t *a, const velo_tls_ctx_t *b)
{
    return a != NULL && b != NULL && a->ssl_ctx == b->ssl_ctx;
}

int64_t
velo_tls_ctx_trust_count(const velo_tls_ctx_t *ctx)
{
    if (ctx == NULL) {
        return 0;
    }
    STACK_OF(X509_OBJECT) *objs =
        X509_STORE_get0_objects(SSL_CTX_get_cert_store(ctx->ssl_ctx));
    int64_t n = 0;
    for (int i = 0; i < sk_X509_OBJECT_num(objs); i++) {
        if (X509_OBJECT_get_type(sk_X509_OBJECT_value(objs, i)) ==
            X509_LU_X509) {
            n++;
        }
    }
    return n;
}

void
velo_tls_ctx_free(velo_tls_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    SSL_CTX_free(ctx->ssl_ctx);
    free(ctx);
}

/* The half velo_tls_accept_begin and velo_tls_connect_begin share: one
 * session on one non-blocking fd, with NOTHING of the role decided here. Kept
 * separate from the role setup because the two entry points differ only in
 * three OpenSSL calls, and a single entry point with a bool would put the
 * client's test-only status inside the server's path. */
static velo_tls_conn_t *
tls_conn_new(velo_tls_ctx_t *ctx, int fd, const char *what)
{
    if (ctx == NULL || ctx->ssl_ctx == NULL || fd < 0) {
        tls_fail(what, "no context or no socket");
        return NULL;
    }
    int saved = -1;
    if (!tls_set_nonblocking(fd, &saved)) {
        tls_capture_error(what);
        return NULL;
    }
    velo_tls_conn_t *conn = calloc(1, sizeof *conn);
    if (conn == NULL) {
        /* Put the mode back on the way out: the caller gets no handle, so
         * nothing else will ever restore it. */
        tls_restore_mode(fd, saved);
        tls_fail(what, "out of memory");
        return NULL;
    }
    conn->fd = fd;
    conn->saved_flags = saved;
    conn->ssl = SSL_new(ctx->ssl_ctx);
    if (conn->ssl == NULL || SSL_set_fd(conn->ssl, fd) != 1) {
        tls_capture_error(what);
        tls_restore_flags(conn);
        SSL_free(conn->ssl);
        free(conn);
        return NULL;
    }
    return conn;
}

velo_tls_conn_t *
velo_tls_accept_begin(velo_tls_ctx_t *ctx, int fd)
{
    velo_tls_conn_t *conn = tls_conn_new(ctx, fd, "accept");
    if (conn == NULL) {
        return NULL;
    }
    SSL_set_accept_state(conn->ssl);
    return conn;
}

velo_tls_conn_t *
velo_tls_connect_begin(velo_tls_ctx_t *ctx, int fd, const char *hostname)
{
    if (hostname == NULL || hostname[0] == '\0') {
        tls_fail("connect", "a hostname to verify is required");
        return NULL;
    }
    velo_tls_conn_t *conn = tls_conn_new(ctx, fd, "connect");
    if (conn == NULL) {
        return NULL;
    }
    /* Copied into the connection so the ctrl macro below gets a mutable
     * buffer that outlives this call, rather than the caller's const string. */
    size_t n = strlen(hostname);
    if (n >= sizeof conn->hostname) {
        tls_fail("connect", "hostname too long");
        tls_restore_flags(conn); /* the fd's mode is borrowed, on EVERY exit */
        SSL_free(conn->ssl);
        free(conn);
        return NULL;
    }
    memcpy(conn->hostname, hostname, n + 1);
    /* SNI and the certificate NAME check are two different things and both are
     * needed: SNI tells the server which certificate to send, SSL_set1_host
     * makes the handshake FAIL when the one it sent was issued for someone
     * else. Verifying a chain without checking the name is the classic
     * half-verification. */
    if (SSL_set_tlsext_host_name(conn->ssl, conn->hostname) != 1 ||
        SSL_set1_host(conn->ssl, conn->hostname) != 1) {
        tls_capture_error("connect");
        tls_restore_flags(conn);
        SSL_free(conn->ssl);
        free(conn);
        return NULL;
    }
    SSL_set_connect_state(conn->ssl);
    return conn;
}

velo_tls_step_t
velo_tls_handshake_step(velo_tls_conn_t *conn)
{
    tl_tls_timeout = false;
    if (conn == NULL || conn->ssl == NULL) {
        tls_fail("handshake", "no session");
        return VELO_TLS_ERROR;
    }
    if (SSL_is_init_finished(conn->ssl)) {
        return VELO_TLS_DONE; /* idempotent after DONE, per the header */
    }
    ERR_clear_error();
    tls_clear_sys_error();
    int rc = SSL_do_handshake(conn->ssl);
    if (rc == 1) {
        return VELO_TLS_DONE;
    }
    return tls_classify(conn->ssl, rc, "handshake");
}

velo_tls_step_t
velo_tls_read_step(velo_tls_conn_t *conn, uint8_t *buf, int64_t cap)
{
    tl_tls_timeout = false;
    if (conn == NULL || conn->ssl == NULL) {
        tls_fail("read", "no session");
        return VELO_TLS_ERROR;
    }
    /* Reset FIRST and on every path: the header promises a caller can read the
     * count after any return, and a WANT_* that left a previous call's count
     * standing is a silently duplicated chunk of plaintext. */
    conn->last_n = 0;
    if (cap <= 0) {
        return VELO_TLS_DONE;
    }
    if (buf == NULL) {
        tls_fail("read", "no buffer");
        return VELO_TLS_ERROR;
    }
    ERR_clear_error();
    tls_clear_sys_error();
    size_t got = 0;
    int rc = SSL_read_ex(conn->ssl, buf, (size_t)cap, &got);
    if (rc == 1) {
        conn->last_n = (int64_t)got;
        return VELO_TLS_DONE;
    }
    if (SSL_get_error(conn->ssl, rc) == SSL_ERROR_ZERO_RETURN) {
        return VELO_TLS_DONE; /* clean close_notify: end of stream, count 0 */
    }
    return tls_classify(conn->ssl, rc, "read");
}

velo_tls_step_t
velo_tls_write_step(velo_tls_conn_t *conn, const uint8_t *buf, int64_t n)
{
    tl_tls_timeout = false;
    if (conn == NULL || conn->ssl == NULL) {
        tls_fail("write", "no session");
        return VELO_TLS_ERROR;
    }
    conn->last_n = 0;
    if (n <= 0) {
        return VELO_TLS_DONE;
    }
    if (buf == NULL) {
        tls_fail("write", "no buffer");
        return VELO_TLS_ERROR;
    }
    ERR_clear_error();
    tls_clear_sys_error();
    size_t put = 0;
    int rc = SSL_write_ex(conn->ssl, buf, (size_t)n, &put);
    if (rc == 1) {
        conn->last_n = (int64_t)put;
        return VELO_TLS_DONE;
    }
    return tls_classify(conn->ssl, rc, "write");
}

int64_t
velo_tls_bytes_transferred(const velo_tls_conn_t *conn)
{
    return conn != NULL ? conn->last_n : 0;
}

int
velo_tls_conn_fd(const velo_tls_conn_t *conn)
{
    return conn != NULL ? conn->fd : -1;
}

bool
velo_tls_conn_pending(const velo_tls_conn_t *conn)
{
    if (conn == NULL || conn->ssl == NULL) {
        return false;
    }
    return SSL_pending(conn->ssl) > 0 || SSL_has_pending(conn->ssl) == 1;
}

velo_tls_step_t
velo_tls_shutdown(velo_tls_conn_t *conn)
{
    if (conn == NULL || conn->ssl == NULL) {
        tls_fail("shutdown", "no session");
        return VELO_TLS_ERROR;
    }
    ERR_clear_error();
    tls_clear_sys_error();
    int rc = SSL_shutdown(conn->ssl);
    if (rc >= 0) {
        /* 1 = both close_notifies exchanged, 0 = ours is out and the peer's is
         * not in yet. The header promises only that OURS is sent, so both are
         * DONE -- waiting for the peer's is what turns a close into a hang. */
        return VELO_TLS_DONE;
    }
    return tls_classify(conn->ssl, rc, "shutdown");
}

/* Take @p conn off its owner list (velo_tls_conn_link), if it is on one. */
static void
tls_conn_unlink(velo_tls_conn_t *conn)
{
    if (conn->link_head == NULL) {
        return;
    }
    if (conn->link_prev != NULL) {
        conn->link_prev->link_next = conn->link_next;
    } else {
        *conn->link_head = conn->link_next;
    }
    if (conn->link_next != NULL) {
        conn->link_next->link_prev = conn->link_prev;
    }
    conn->link_head = NULL;
    conn->link_prev = NULL;
    conn->link_next = NULL;
}

void
velo_tls_conn_link(velo_tls_conn_t **head, velo_tls_conn_t *conn)
{
    if (head == NULL || conn == NULL) {
        return;
    }
    tls_conn_unlink(conn);
    conn->link_head = head;
    conn->link_prev = NULL;
    conn->link_next = *head;
    if (*head != NULL) {
        (*head)->link_prev = conn;
    }
    *head = conn;
}

void
velo_tls_conn_list_forget_fd(velo_tls_conn_t *head)
{
    for (velo_tls_conn_t *c = head; c != NULL; c = c->link_next) {
        /* -1 is tls_restore_mode's "nothing to restore": the fd is being
         * closed, and its NUMBER may be reused by an unrelated descriptor
         * before this session is freed. */
        c->saved_flags = -1;
    }
}

void
velo_tls_conn_list_detach(velo_tls_conn_t **head)
{
    if (head == NULL) {
        return;
    }
    velo_tls_conn_t *c = *head;
    *head = NULL;
    while (c != NULL) {
        velo_tls_conn_t *next = c->link_next;
        c->link_head = NULL;
        c->link_prev = NULL;
        c->link_next = NULL;
        c = next;
    }
}

void
velo_tls_conn_list_move(velo_tls_conn_t **from, velo_tls_conn_t **to)
{
    if (from == NULL || to == NULL) {
        return;
    }
    while (*from != NULL) {
        velo_tls_conn_link(to, *from); /* unlinks it from `from` first */
    }
}

void
velo_tls_conn_list_free(velo_tls_conn_t **head)
{
    if (head == NULL) {
        return;
    }
    /* Detach the whole list first, then free each session: every one is
     * already off the list, so velo_tls_conn_free's unlink is a no-op and
     * the walk never reads a node after freeing it. */
    velo_tls_conn_t *c = *head;
    *head = NULL;
    while (c != NULL) {
        velo_tls_conn_t *next = c->link_next;
        c->link_head = NULL;
        c->link_prev = NULL;
        c->link_next = NULL;
        velo_tls_conn_free(c);
        c = next;
    }
}

/* Reads and drops what has already arrived from the peer, so that the owner's
 * close of the fd is a FIN: a close over unread bytes is a reset, and a
 * Windows peer that receives one discards what it had not yet read (a client
 * that never read the server's session tickets loses its last write). Bytes
 * still in flight are not waited for. Only
 * an established session whose fd is still the owner's (saved_flags >= 0) and
 * at most TLS_DISCARD_MAX bytes; the fd is made non-blocking first, so this
 * ends at the first WANT_*, and the free's restore puts its mode back. */
static void
tls_discard_received(velo_tls_conn_t *conn)
{
    int ignored = 0;
    if (conn->ssl == NULL || conn->saved_flags < 0 ||
        SSL_is_init_finished(conn->ssl) != 1 ||
        !tls_set_nonblocking(conn->fd, &ignored)) {
        return;
    }
    unsigned char buf[4096];
    size_t total = 0;
    size_t got = 0;
    while (total < TLS_DISCARD_MAX &&
           SSL_read_ex(conn->ssl, buf, sizeof buf, &got) == 1) {
        total += got;
    }
    ERR_clear_error();
    tls_clear_sys_error();
}

void
velo_tls_conn_free(velo_tls_conn_t *conn)
{
    if (conn == NULL) {
        return;
    }
    tls_conn_unlink(conn);
    tls_discard_received(conn);
    /* SSL_free, never close(conn->fd): the fd belongs to the velo Socket whose
     * pool minted it (include/velo/lang/socket.h) and that pool closes it --
     * and for the same reason its MODE goes back too, since *_begin made it
     * non-blocking for this session's benefit and not the owner's. */
    tls_restore_flags(conn);
    SSL_free(conn->ssl);
    free(conn);
}

const char *
velo_tls_error_string(void)
{
    return tl_tls_error;
}

bool
velo_tls_last_error_is_peer_close(void)
{
    return tl_tls_peer_close;
}

void
velo_tls_mark_timeout(void)
{
    tl_tls_timeout = true;
}

bool
velo_tls_last_error_is_timeout(void)
{
    return tl_tls_timeout;
}

#else /* no TLS backend: the not-supported arm (velo/core/ipc.c's shape). */

bool
velo_tls_available(void)
{
    return false;
}

velo_tls_ctx_t *
velo_tls_server_ctx_new(const char *cert_pem_path, const char *key_pem_path)
{
    (void)cert_pem_path;
    (void)key_pem_path;
    return NULL;
}

velo_tls_ctx_t *
velo_tls_client_ctx_new(const char *ca_pem_path)
{
    (void)ca_pem_path;
    return NULL;
}

velo_tls_ctx_t *
velo_tls_client_ctx_system_store_new(const char *store_name)
{
    (void)store_name;
    return NULL;
}

velo_tls_ctx_t *
velo_tls_client_ctx_system_new(void)
{
    return NULL;
}

bool
velo_tls_ctx_shares_trust(const velo_tls_ctx_t *a, const velo_tls_ctx_t *b)
{
    (void)a;
    (void)b;
    return false;
}

int64_t
velo_tls_ctx_trust_count(const velo_tls_ctx_t *ctx)
{
    (void)ctx;
    return 0;
}

void
velo_tls_ctx_free(velo_tls_ctx_t *ctx)
{
    (void)ctx;
}

velo_tls_conn_t *
velo_tls_accept_begin(velo_tls_ctx_t *ctx, int fd)
{
    (void)ctx;
    (void)fd;
    return NULL;
}

velo_tls_conn_t *
velo_tls_connect_begin(velo_tls_ctx_t *ctx, int fd, const char *hostname)
{
    (void)ctx;
    (void)fd;
    (void)hostname;
    return NULL;
}

velo_tls_step_t
velo_tls_handshake_step(velo_tls_conn_t *conn)
{
    (void)conn;
    return VELO_TLS_ERROR;
}

velo_tls_step_t
velo_tls_read_step(velo_tls_conn_t *conn, uint8_t *buf, int64_t cap)
{
    (void)conn;
    (void)buf;
    (void)cap;
    return VELO_TLS_ERROR;
}

velo_tls_step_t
velo_tls_write_step(velo_tls_conn_t *conn, const uint8_t *buf, int64_t n)
{
    (void)conn;
    (void)buf;
    (void)n;
    return VELO_TLS_ERROR;
}

int64_t
velo_tls_bytes_transferred(const velo_tls_conn_t *conn)
{
    (void)conn;
    return 0;
}

int
velo_tls_conn_fd(const velo_tls_conn_t *conn)
{
    (void)conn;
    return -1;
}

bool
velo_tls_conn_pending(const velo_tls_conn_t *conn)
{
    (void)conn;
    return false;
}

velo_tls_step_t
velo_tls_shutdown(velo_tls_conn_t *conn)
{
    (void)conn;
    return VELO_TLS_ERROR;
}

void
velo_tls_conn_free(velo_tls_conn_t *conn)
{
    (void)conn;
}

void
velo_tls_conn_link(velo_tls_conn_t **head, velo_tls_conn_t *conn)
{
    (void)head;
    (void)conn;
}

void
velo_tls_conn_list_forget_fd(velo_tls_conn_t *head)
{
    (void)head;
}

void
velo_tls_conn_list_detach(velo_tls_conn_t **head)
{
    if (head != NULL) {
        *head = NULL;
    }
}

void
velo_tls_conn_list_move(velo_tls_conn_t **from, velo_tls_conn_t **to)
{
    (void)to;
    if (from != NULL) {
        *from = NULL; /* no backend mints a session, so none is ever linked */
    }
}

void
velo_tls_conn_list_free(velo_tls_conn_t **head)
{
    if (head != NULL) {
        *head = NULL; /* no backend mints a session, so none is ever linked */
    }
}

const char *
velo_tls_error_string(void)
{
    return "velo was built without a TLS backend";
}

bool
velo_tls_last_error_is_peer_close(void)
{
    /* No backend, no peer: every failure here is this build's own, and
     * answering true would send http's 400 "the client hung up" arm to a
     * caller whose real problem is that there is no TLS at all. */
    return false;
}

void
velo_tls_mark_timeout(void)
{
    /* Never called in practice: every step on this arm answers ERROR
     * immediately (velo_tlslang_step_events sees no WANT_* to park on), so
     * neither backend's timeout-check branch is ever reached -- kept for
     * the same reason the arm above exists at all: the symbol must link
     * regardless of which arm was compiled. */
}

bool
velo_tls_last_error_is_timeout(void)
{
    return false;
}

#endif /* VELO_LIB_HAVE_TLS */
