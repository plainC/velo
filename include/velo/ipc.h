/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ipc.h
 * @brief Minimal length-prefixed framing + AF_UNIX / TCP socket transport.
 *
 * A length-prefixed byte frame in each direction over a local stream
 * socket. The framing helpers are pure and
 * host-independent (always compiled); the socket helpers have a POSIX arm
 * (AF_UNIX for a filesystem path, AF_INET/TCP for a host:port — accept/poll/
 * framing/close are transport-agnostic) and a Winsock arm (TCP
 * only: the AF_UNIX entries stay a -1 refusal there, DEC-129-5).
 *
 * THE fd SURFACE IS `int` ON BOTH PLATFORMS (DEC-129-1). On Windows an "fd"
 * here is a Winsock SOCKET stored truncated to int (OpenSSL's own
 * SSL_set_fd(int) convention); a handle that would not fit is refused (-1),
 * never silently truncated. It is NEVER a CRT descriptor: `_read`/`_close`
 * on it is wrong, and a CRT fd (a file, a pipe, stdin) is not a socket here.
 * Winsock is started lazily, once per process, by the socket-creating entries
 * (internal to ipc.c; the scheduler's IO wakeup reaches it through
 * @ref velo_ipc_pair); it is never cleaned up (DEC-129-2).
 *
 * Phase-1 transport assumes a single trusted local peer that writes each frame
 * in one @ref velo_ipc_send_frame call, so @ref velo_ipc_recv_frame may be
 * driven from a poll()-gated cooperative task without a partial-frame state
 * machine: the caller polls for readability, then reads one whole frame.
 */
#ifndef VELO_IPC_H
#define VELO_IPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/types.h" /* velo_error_code_t */

/** @brief Bytes in a frame's length prefix (little-endian uint32). */
#define VELO_IPC_FRAME_HEADER_LEN 4

/** @brief Maximum payload carried in a single frame; bounds recv buffers. */
#define VELO_IPC_FRAME_MAX 8192

/** @brief Buffer size that holds any @ref velo_ipc_peer_addr text and its
 *  NUL (the longest is a full IPv6 address, 39 characters). */
#define VELO_IPC_ADDR_TEXT_MAX 46

/* Returned by velo_ipc_listen_rooted/_connect_unix_try (only) when the
 * --file-root sandbox REFUSED the path -- distinct from the plain -1 an
 * ordinary bind()/connect() OS failure yields, so the language surface can
 * report VELO_ERROR_FILE_DENIED for a policy denial and the socket code
 * for a real failure, mirroring the file arm's rc passthrough. Any fd is
 * >= 0, plain failure is -1, so -2 collides with neither. */
#define VELO_IPC_DENIED (-2)
/** Returned by velo_ipc_listen_rooted and the TCP listens in a World
 *  (velo/world.h): refused and journaled, nothing bound. */
#define VELO_IPC_SIMULATED (-3)
/** A @ref velo_ipc_connect_unix_try result only, never an fd sentinel: an
 *  AF_UNIX connect refused where a full listen queue refuses too (macOS), so a
 *  busy listener and one that is gone look the same. */
#define VELO_IPC_REFUSED (2)

/**
 * @brief The IoError code for a failed listen's @p fd: VELO_ERROR_FILE_DENIED
 *        for VELO_IPC_DENIED, VELO_ERROR_FILE_SIMULATED for
 *        VELO_IPC_SIMULATED, else @p failure. Both backends ask it.
 */
velo_error_code_t velo_ipc_listen_error(int fd, velo_error_code_t failure);

/* ---- Framing (pure, always available) ---------------------------------- */

/**
 * @brief Encodes @p len into a 4-byte little-endian header.
 * @param header Output buffer of @ref VELO_IPC_FRAME_HEADER_LEN bytes.
 * @param len    Payload length to encode.
 */
void velo_ipc_encode_len(uint8_t header[VELO_IPC_FRAME_HEADER_LEN],
                         uint32_t len);

/**
 * @brief Decodes a 4-byte little-endian header into a length.
 * @param header Input buffer of @ref VELO_IPC_FRAME_HEADER_LEN bytes.
 * @return The decoded payload length.
 */
uint32_t velo_ipc_decode_len(const uint8_t header[VELO_IPC_FRAME_HEADER_LEN]);

/* ---- Socket transport (POSIX; Winsock TCP on Windows) ------------------ */

/**
 * @brief Creates a listening AF_UNIX stream socket bound to @p path.
 *
 * Unlinks any stale socket at @p path first, binds, and listens. The caller
 * owns the path and should unlink it on teardown.
 *
 * @param path Filesystem path for the socket. Must fit a sockaddr_un.
 * @return Listening fd, or -1 on error (Windows: always -1 — AF_UNIX is a
 *         refusal there, DEC-129-5).
 */
int velo_ipc_listen(const char *path);

/**
 * @brief Connects to an AF_UNIX stream socket at @p path.
 * @param path Filesystem path the server bound with @ref velo_ipc_listen.
 * @return Connected fd, or -1 on error (e.g. server not yet listening).
 */
int velo_ipc_connect(const char *path);

/**
 * @brief Like @ref velo_ipc_listen, but honours the --file-root sandbox
 * (backlog #80 slice 80-2): the domain.velo LANGUAGE surface's `listen(path)`
 * builtin (both backends — the VM's native and the C generator's
 * `velo_cg_listen_unix` call this instead of @ref velo_ipc_listen directly,
 * exactly as @ref velo_file_reader_open sits in front of a raw file open).
 * @ref velo_ipc_listen itself stays UNCHECKED and is still used unrestricted
 * by velo's OWN io, matching DEC-80-1(a)'s "the language surface only" scope.
 *
 * With no root active, behaves exactly like @ref velo_ipc_listen. With a
 * root active: an absolute @p path is refused; a relative one is resolved
 * against the root with the same symlink policy @ref velo_file_root_open
 * uses for a create (`for_create=true` — an existing symlink at the bind
 * target is denied, never followed; see `docs/file-root.md`'s 80-2 note on
 * why AF_UNIX has no kernel-enforced beneath-root primitive the way an
 * actual file open does). A denial reports as an ordinary bind failure
 * (-1) — the same fd-negative-one channel any other listen() failure uses,
 * which the language surface already turns into `Socket ! IoError`.
 *
 * @param path Filesystem path for the socket, root-relative when a root is
 *             active.
 * @return Listening fd; -1 on a real error; VELO_IPC_DENIED on a root
 *         refusal (Windows: always -1).
 */
int velo_ipc_listen_rooted(const char *path);

/**
 * @brief Creates a listening TCP stream socket bound to @p port on all
 * interfaces (SO_REUSEADDR set on POSIX; SO_EXCLUSIVEADDRUSE on Windows,
 * where SO_REUSEADDR would let a second bind hijack a live port — DEC-129-4).
 *
 * Prefers a dual-stack IPv6 socket (IPV6_V6ONLY off) that accepts both IPv6 and
 * IPv4-mapped clients; falls back to an IPv4-only socket where IPv6 is
 * unavailable.
 *
 * @param port TCP port (1..65535), or 0 for an EPHEMERAL port chosen by the
 *             OS — read it back with @ref velo_ipc_local_port.
 * @return Listening fd, or -1 on error. The accepted
 * peers, framing, poll, and close use the same fd helpers as AF_UNIX.
 */
int velo_ipc_listen_tcp(int port);

/**
 * @brief Like @ref velo_ipc_listen_tcp, bound to @p host's address only.
 *
 * @p host is a NUMERIC IPv4/IPv6 address such as "127.0.0.1" or "::1"; a
 * name is refused without a lookup, which would block the calling thread.
 * NULL or "" binds every interface, exactly as @ref velo_ipc_listen_tcp; an
 * IPv6 address is IPv6-only, except "::", which accepts IPv4-mapped peers too.
 *
 * @param host The local address to bind, or NULL / "" for all.
 * @param port TCP port (1..65535), or 0 for an ephemeral one.
 * @return Listening fd, or -1 on error (including a name, or an address
 *         that is not this machine's).
 */
int velo_ipc_listen_tcp_host(const char *host, int port);

/**
 * @brief Like @ref velo_ipc_listen_tcp, as one member of a SO_REUSEPORT group:
 * the kernel spreads new connections over every member bound to @p port, so
 * each can have its own accept loop.
 *
 * A second bind of a live port JOINS it instead of failing, so the caller
 * checks the port is free first. Linux only.
 *
 * @param port TCP port, or 0 for an ephemeral one (the first member).
 * @return Listening fd, or -1 on error and always on a platform without
 *         load-balancing SO_REUSEPORT.
 */
int velo_ipc_listen_tcp_shared(int port);

/**
 * @brief @ref velo_ipc_listen_tcp_shared bound to @p host's address only
 * (NULL or "" = every interface), a numeric address as for
 * @ref velo_ipc_listen_tcp_host.
 * @return Listening fd, or -1 on error.
 */
int velo_ipc_listen_tcp_shared_host(const char *host, int port);

/**
 * @brief The local TCP port a bound or connected socket fd is using
 * (getsockname), the way to learn which port an ephemeral
 * @ref velo_ipc_listen_tcp bound.
 * @param fd A socket fd from @ref velo_ipc_listen_tcp / @ref
 *           velo_ipc_connect_tcp / @ref velo_ipc_accept.
 * @return The port (1..65535); 0 for a socket with no TCP port (an AF_UNIX
 * fd); -1 on error (a closed or non-socket fd). ONE copy,
 * shared by the VM's `sock_port` native and the C backend's cgsock.h shim.
 */
int velo_ipc_local_port(int fd);

/**
 * @brief The numeric IP address of a connected socket's peer (getpeername),
 * as text: "203.0.113.7" or "2001:db8::1" in the RFC 5952 form, no port. An
 * IPv4-mapped IPv6 peer (::ffff:a.b.c.d) is written as IPv4, so a dual-stack
 * listener reports an IPv4 client the way an IPv4 one does. The text is
 * formatted here, not by the platform's inet_ntop, so every OS writes it the
 * same way.
 * @param fd  A socket fd from @ref velo_ipc_accept / @ref velo_ipc_connect_tcp.
 * @param buf Receives the NUL-terminated text; "" when the answer is 0.
 * @param cap Size of @p buf; @ref VELO_IPC_ADDR_TEXT_MAX always suffices.
 * @return The text's length; 0 for a socket with no IP peer (an AF_UNIX
 * socket, a listener, a peer already reset away); -1 on error (a
 * closed or non-socket fd, or @p cap too small). ONE copy, shared by the VM's
 * `sock_peer` native and the C backend's cgsock.h shim.
 */
int velo_ipc_peer_addr(int fd, char *buf, size_t cap);

/** A resolved TCP address list and how far through it a connect has got. */
typedef struct velo_ipc_addrs velo_ipc_addrs_t;

/**
 * @brief Resolves @p host : @p port for a TCP connect (IPv4 and IPv6).
 * @param host Hostname or numeric IP.
 * @param port TCP port (1..65535).
 * @param numeric_only Take a numeric address only: never touches the
 *        resolver, so it cannot block.
 * @param out Receives the list on success; free it with
 *        @ref velo_ipc_addrs_destroy.
 * @return 0 on success; 1 when @p numeric_only and @p host is a name; -1 on
 * failure. BLOCKS in the system resolver unless @p numeric_only.
 */
int velo_ipc_addrs_resolve(const char *host, int port, bool numeric_only,
                           velo_ipc_addrs_t **out);

/** @brief Frees a list from @ref velo_ipc_addrs_resolve. NULL-safe. */
void velo_ipc_addrs_destroy(velo_ipc_addrs_t *addrs);

/**
 * @brief Starts a NON-BLOCKING connect to the next untried address.
 * @param addrs The list; each call consumes the entries it tried.
 * @param out_fd Receives the non-blocking socket on 0 and 1.
 * @return 0 connected; 1 in progress (wait for writability, then ask
 * @ref velo_ipc_connect_error); -1 no address left.
 */
int velo_ipc_addrs_connect_next(velo_ipc_addrs_t *addrs, int *out_fd);

/**
 * @brief Has the non-blocking connect on @p fd finished, either way? Never
 * blocks. Not velo_ipc_poll_out: WSAPoll before Windows 10 2004 does not flag
 * a failed connect, so the Windows arm asks select()'s except set.
 * @return 1 finished; 0 still going; -1 on error.
 */
int velo_ipc_connect_finished(int fd);

/**
 * @brief The outcome of a non-blocking connect once it has finished.
 * @return 0 connected; nonzero failed (the platform's error, or -1 when the
 * socket could not be asked).
 */
int velo_ipc_connect_error(int fd);

/**
 * @brief One NON-BLOCKING AF_UNIX connect attempt, honouring the file root
 * like @ref velo_ipc_listen_rooted does for a listener.
 * @param path Filesystem path of the listener.
 * @param out_fd Receives the connected, BLOCKING fd on 0.
 * @return 0 connected; 1 the listener's queue is full, try again;
 * VELO_IPC_REFUSED refused where a full queue refuses too (macOS), so it may
 * be full or gone; -1 on a real error; VELO_IPC_DENIED on a root refusal.
 */
int velo_ipc_connect_unix_try(const char *path, int *out_fd);

/**
 * @brief Connects a TCP stream socket to @p host : @p port.
 * @param host Hostname or numeric IP — IPv4 or IPv6 (resolved via getaddrinfo,
 *             AF_UNSPEC; each resolved address is tried until one connects).
 * @param port TCP port (1..65535).
 * @return Connected fd, or -1 on error.
 */
int velo_ipc_connect_tcp(const char *host, int port);

/**
 * @brief Accepts one pending connection on a listening fd.
 * @param listen_fd Fd returned by @ref velo_ipc_listen.
 * @return Connection fd, or -1 on error.
 */
int velo_ipc_accept(int listen_fd);

/** @ref velo_ipc_accept_failure: the process or the system is out of
 *  descriptors or buffers; the peer stays queued. */
#define VELO_IPC_ACCEPT_EXHAUSTED (1)
/** @ref velo_ipc_accept_failure: the pending peer went away (it aborted, or
 *  the network failed it) before it was taken; wait for the next one. */
#define VELO_IPC_ACCEPT_PEER_GONE (2)

/**
 * @brief Classifies the accept that just failed on this thread.
 *
 * Reads the thread's error state, so call it right after
 * @ref velo_ipc_accept returned -1.
 *
 * @return VELO_IPC_ACCEPT_EXHAUSTED, VELO_IPC_ACCEPT_PEER_GONE, or 0 for any
 *         other failure (a descriptor that is not a listening socket: a
 *         caller's bug).
 */
int velo_ipc_accept_failure(void);

/**
 * @brief Polls a socket fd for readability with a millisecond timeout.
 *
 * Lets a cooperative task wait for a connection or frame without blocking its
 * scheduler: poll briefly, then yield. Reports ready on POLLIN as well as a
 * peer hangup/error so the caller's recv observes the close. A pipe, a FIFO
 * or a terminal works too: macOS waits for those in select(), since its poll()
 * misses a FIFO's EOF and refuses a terminal (a descriptor at or past
 * FD_SETSIZE stays with poll()).
 *
 * @param fd         Descriptor to poll.
 * @param timeout_ms Milliseconds to wait; negative waits without bound.
 * @return 1 if readable (data or peer close), 0 on timeout, -1 on error.
 */
int velo_ipc_poll_in(int fd, int timeout_ms);

/**
 * @brief @ref velo_ipc_poll_in that ALSO reports an INVALID descriptor
 *        (POLLNVAL) as ready.
 *
 * For a readiness test whose caller then PARKS on @p fd when the answer is
 * "not ready" (a `select` readable arm): the cooperative IO
 * registry wakes a waiter on POLLNVAL, so a test that called the same fd
 * "not ready" would re-park it for ever at full CPU. Answering "ready"
 * instead hands the dead handle to the read that follows, which reports
 * it. velo_ipc_poll_in keeps its own contract for its existing callers.
 *
 * @return 1 if readable, hung up, in error or invalid; 0 on timeout; -1 if
 *         the poll itself failed.
 */
int velo_ipc_poll_in_or_invalid(int fd, int timeout_ms);

/**
 * @brief Polls a socket fd for writability with a millisecond timeout.
 *
 * The write twin of @ref velo_ipc_poll_in: lets a cooperative
 * task wait for kernel send-buffer room -- a peer that stops reading fills
 * it, and a plain blocking `write(2)` would then block the calling OS
 * thread, not just the task -- without blocking its scheduler: poll
 * briefly, then yield. Reports ready on POLLOUT as well as a peer hangup/
 * error so the caller's write observes the failure instead of waiting out
 * the full timeout for it.
 *
 * @param fd         Descriptor to poll.
 * @param timeout_ms Milliseconds to wait.
 * @return 1 if writable (room, or a peer close/error to surface), 0 on
 *         timeout, -1 on error.
 */
int velo_ipc_poll_out(int fd, int timeout_ms);

#if !defined(_WIN32)
/**
 * @brief Waits without bound for @p fd to be readable (writable with @p out),
 *        and returns early when a signal interrupts the wait.
 *
 * For a thread that velo_thread_interrupt may stop: unlike
 * @ref velo_ipc_poll_in it never retries EINTR, so the caller looks at its
 * cancel and asks again. A FIFO, a pipe or a terminal waits as
 * @ref velo_ipc_poll_in does (select() on macOS).
 *
 * @return 1 ready (or hung up, or in error), 0 interrupted, -1 failed.
 */
int velo_ipc_wait_interruptible(int fd, bool out);
#endif

/**
 * @brief Sends one length-prefixed frame, looping over partial writes.
 * @param fd      Connected socket fd.
 * @param payload Bytes to send (may be NULL iff @p len is 0).
 * @param len     Payload length; must be <= @ref VELO_IPC_FRAME_MAX.
 * @return 0 on success, -1 on error.
 */
int velo_ipc_send_frame(int fd, const void *payload, uint32_t len);

/**
 * @brief Receives one length-prefixed frame into @p buf.
 * @param fd      Connected socket fd.
 * @param buf     Destination buffer.
 * @param cap     Capacity of @p buf in bytes.
 * @param out_len Set to the received payload length on success.
 * @return 1 on a frame received, 0 on clean peer close (EOF), -1 on error
 *         (including a framed length exceeding @p cap).
 */
int velo_ipc_recv_frame(int fd, void *buf, uint32_t cap, uint32_t *out_len);

/**
 * @brief Reads whatever is currently available on @p fd, unframed.
 *
 * A single system read: returns as soon as any bytes arrive, even if fewer
 * than @p cap -- a partial return is NORMAL, not an error (the caller loops
 * if it needs more). Unlike @ref velo_ipc_recv_frame, @p cap is the
 * caller's own bound and is NOT clamped to @ref VELO_IPC_FRAME_MAX -- there
 * is no length-prefix framing here to bound it for you.
 *
 * @param fd      Connected socket fd, already polled readable by the caller
 *                (this call does not itself wait/park).
 * @param buf     Destination buffer of at least @p cap bytes.
 * @param cap     Maximum bytes to read.
 * @param out_len Set to the number of bytes actually read on success; 0
 *                means a clean peer close (EOF).
 * @return 0 on success (check @p out_len for EOF), -1 on error.
 */
int velo_ipc_read(int fd, void *buf, uint32_t cap, uint32_t *out_len);

/**
 * @brief Writes @p len bytes to @p fd, unframed -- no length prefix.
 *
 * Loops over short writes and EINTR until the whole buffer is sent (the
 * same write loop @ref velo_ipc_send_frame uses, minus the length header),
 * so a successful return always means all @p len bytes went out.
 *
 * @param fd      Connected socket fd.
 * @param payload Bytes to send (may be NULL iff @p len is 0).
 * @param len     Payload length; no @ref VELO_IPC_FRAME_MAX ceiling.
 * @param out_len Set to the number of bytes written: @p len on success, 0
 *                on error. A mid-write failure's PARTIAL progress (bytes
 *                already accepted by an earlier short write(2) before the
 *                one that failed) is not reported here — @ref
 *                velo_ipc_send_frame's all-or-fault contract, matched on
 *                purpose: a caller sees success-with-full-count or
 *                failure-with-zero, never a partial count to reconcile.
 * @return 0 on success, -1 on error.
 */
int velo_ipc_write(int fd, const void *payload, uint32_t len,
                   uint32_t *out_len);

/**
 * @brief Writes whatever @p fd currently accepts of @p payload, unframed.
 *
 * A single system write: returns as soon as any bytes are accepted, even if
 * fewer than @p len -- a partial return is NORMAL, not an error (the caller
 * loops if it needs to send more), the write mirror of @ref velo_ipc_read.
 * Unlike @ref velo_ipc_write, this does NOT loop until the whole buffer is
 * sent -- the parked `sock_write` (through @ref velo_ipc_write_nowait)
 * needs to re-check writability (and
 * its own deadline) BETWEEN chunks rather than block inside one write(2)
 * call for however long the kernel send buffer takes to drain.
 *
 * REQUIRES @p fd to be in NON-BLOCKING mode (@ref velo_ipc_set_nonblocking):
 * on a BLOCKING socket, POSIX `write(2)` for a length that exceeds current
 * buffer room does not return early with a partial count the way `read(2)`
 * does -- it BLOCKS the calling OS thread until enough room frees up (or
 * forever, against a peer that never drains it), which is exactly the
 * problem a timed `sock_write` exists to avoid. Measured directly: an 8 MiB
 * payload against a non-reading peer hung this call indefinitely on a
 * BLOCKING fd even though the caller had already polled writable -- polling
 * only promises SOME room, never enough for the whole request. On a
 * genuine `EAGAIN`/`EWOULDBLOCK` (a narrow poll-then-write race: writable
 * when polled, full again by the time this runs) this reports zero bytes
 * and success, not an error, so the caller's own poll-then-write loop just
 * tries again.
 *
 * @param fd      Connected socket fd, already polled writable AND already
 *                set non-blocking by the caller (this call does not itself
 *                wait/park, and does not change the fd's blocking mode).
 * @param payload Bytes to send (may be NULL iff @p len is 0).
 * @param len     Bytes to attempt; no @ref VELO_IPC_FRAME_MAX ceiling.
 * @param out_len Set to the number of bytes actually accepted on success;
 *                may be 0 < @p out_len < @p len (a genuine partial write),
 *                0 when @p len is 0, or 0 on the EAGAIN race above.
 * @return 0 on success (check @p out_len for how much went out), -1 on a
 *         genuine error. (Windows: the race is `WSAEWOULDBLOCK`, same rule.)
 */
int velo_ipc_write_once(int fd, const void *payload, uint32_t len,
                        uint32_t *out_len);

/**
 * @brief @ref velo_ipc_write_once on a descriptor in ANY mode, which it
 *        leaves as it found it: what fits now goes out, the thread never
 *        blocks.
 *
 * The parked `sock_write` / `sock_send` call this for each chunk, so the
 * descriptor never stays non-blocking across a park and a task cancelled
 * mid-write leaves nothing to restore (docs/dos-census.md row S5). On Linux
 * a socket gets `send(MSG_DONTWAIT)`, whose mode never changes (a process
 * sharing the descriptor never sees the flag); a pipe, every Windows socket
 * and every socket off Linux (macOS blocks in send(2) on a full buffer
 * whatever MSG_DONTWAIT says) are switched non-blocking for this one call
 * only and switched back before it returns, so a process sharing such a
 * descriptor can see the flag for the length of that one write (Windows,
 * which cannot read the mode, leaves it blocking: every socket here is). The
 * error
 * @ref velo_ipc_write_failure reads survives the switch back.
 *
 * @param fd      Socket or pipe fd, polled writable by the caller.
 * @param payload Bytes to send (may be NULL iff @p len is 0).
 * @param len     Bytes to attempt.
 * @param out_len Set to the bytes accepted, as @ref velo_ipc_write_once.
 * @return 0 on success, -1 on a genuine error, as @ref velo_ipc_write_once.
 */
int velo_ipc_write_nowait(int fd, const void *payload, uint32_t len,
                          uint32_t *out_len);

/**
 * @brief Classifies the write that just failed on this thread.
 *
 * Reads the thread's error state, so call it before anything else that may
 * set it, right after @ref velo_ipc_write or @ref velo_ipc_write_once
 * returned -1.
 *
 * @return VELO_ERROR_SOCKET_WRITE when the peer closed or reset the stream,
 *         otherwise VELO_ERROR_SOCKET_WRITE_FD.
 */
velo_error_code_t velo_ipc_write_failure(void);

/**
 * @brief Puts @p fd in non-blocking mode (sets `O_NONBLOCK`), idempotently.
 *
 * Every socket in this codebase is BLOCKING by default (`sock_read`/
 * `sock_write`'s own doc comments, `velo/tls.h`'s identical note for why TLS
 * sessions save/restore the flag around themselves) -- the timed
 * `sock_write` is the one caller that needs a socket briefly NON-blocking
 * (see @ref velo_ipc_write_once), for the DURATION of one timed call, then
 * @ref velo_ipc_set_blocking puts it back before returning to a caller that
 * will `sock_write`/`sock_read` the same fd again assuming it is still
 * blocking. A no-op (success) if the fd is already non-blocking.
 *
 * @param fd Socket fd.
 * @return 0 on success, -1 on error (a closed/non-socket fd). Windows
 *         cannot read a socket's mode, so there the call sets FIONBIO
 *         unconditionally — idempotent, the same observable contract.
 */
int velo_ipc_set_nonblocking(int fd);

/**
 * @brief A new descriptor for @p fd's stream that a blocking thread or a child
 *        process can use while @p fd stays as it is.
 *
 * `O_NONBLOCK` belongs to the open file, which a dup shares, so clearing it
 * would turn the other holder's parking writes into blocking ones. A pipe, a
 * FIFO or a character device (a terminal) therefore gets a second open of the
 * same object (Linux, through /proc, never making it a controlling terminal);
 * a terminal opens by its name where there is no /proc. A character device
 * with no second open (a terminal another user owns), and off Linux a pipe or
 * a FIFO, is a dup, still non-blocking: its reader waits out EAGAIN, as on
 * Windows. On Linux a FIFO gets the second open even while it blocks: a pipe
 * end turns non-blocking at its first use in this process, which a dup would
 * share; off Linux the dup does share it.
 * Anything else, a regular file above all, is a dup: its offset must stay
 * shared. Close it with `close`. On Windows it is @ref velo_ipc_fd_dup, closed
 * with @ref velo_ipc_fd_close, and the view of a pipe end is still
 * non-blocking.
 *
 * @param fd The descriptor; not consumed.
 * @return The new descriptor, close-on-exec, or -1 with errno set.
 */
int velo_ipc_blocking_view(int fd);

/**
 * @brief Puts @p fd back in blocking mode (clears `O_NONBLOCK`), the
 * restoring twin of @ref velo_ipc_set_nonblocking. A no-op (success) if the
 * fd is already blocking.
 *
 * @param fd Socket fd.
 * @return 0 on success, -1 on error (a closed/non-socket fd). Windows
 *         cannot read a socket's mode, so there the call sets FIONBIO
 *         unconditionally — idempotent, the same observable contract.
 */
int velo_ipc_set_blocking(int fd);

/**
 * @brief Half-closes the WRITE side of a connected TCP socket (shuts down
 * further sends, sends a FIN), leaving the read side open.
 *
 * The error-then-close half: a plain @ref velo_ipc_close with
 * unread peer bytes still in the receive buffer makes Linux send a TCP RST
 * instead of a clean FIN, and the client's `ConnectionResetError` can beat
 * it to reading the response @p fd just carried — a 413/400 the caller
 * carefully wrote, lost. The fix is to shut down the write side (this
 * call), DRAIN the peer's remaining bytes (an ordinary @ref velo_ipc_read
 * loop, bounded by the caller's own byte cap and read timeout — no new
 * primitive needed for that half), and only then @ref velo_ipc_close.
 *
 * @param fd Connected socket fd.
 * @return 0 on success, -1 on error (a closed/non-socket fd, or a socket
 *         with no peer to shut down).
 */
int velo_ipc_shutdown_write(int fd);

/**
 * @brief Creates a connected, bidirectional stream-socket pair.
 *
 * POSIX: `socketpair(AF_UNIX, SOCK_STREAM)`. Windows: the loopback-TCP
 * emulation (listen on 127.0.0.1:0, connect, accept, close the listener; the
 * accepted peer is checked to be our own client) with neither end
 * inheritable. ONE copy of that emulation, for both of its users: the
 * Windows per-scheduler IO wakeup, and every test fixture that needs a
 * pollable pair on both platforms. A pair nobody writes to is "never
 * readable", exactly as an idle pipe is.
 *
 * Both ends are BLOCKING at creation; callers set what they need (@ref
 * velo_ipc_set_nonblocking). Release each end with @ref velo_ipc_close.
 *
 * @param out Receives the two connected ends.
 * @return 0 on success, -1 on error (@p out untouched).
 */
int velo_ipc_pair(int out[2]);

#if defined(_WIN32)

/* A task's pipe on Windows. A CRT descriptor cannot park, so a pipe end is a
 * loopback socket. Its int is the SOCKET with this bit set, a namespace no CRT
 * descriptor reaches, so a slot, a File and a stage's `int stdio[3]` carry
 * either without a second field, and each CRT call site asks which it holds.
 * Every velo_ipc_* entry and the IO backend take a marked fd as they take a
 * plain one; a CRT call on one is an invalid parameter, which UCRT makes fatal.
 * See docs/task-stdio-design.md, *Windows*. */
#define VELO_IPC_PIPE_MARK 0x40000000

/** True for an end of @ref velo_ipc_pipe. */
static inline bool
velo_ipc_fd_is_pipe(int fd)
{
    return fd >= 0 && (fd & VELO_IPC_PIPE_MARK) != 0;
}

/**
 * @brief A one-way byte stream with a pipe's rules, over @ref velo_ipc_pair.
 *
 * Bounded by its socket buffers, 32 KiB a side; EOF when the last holder of
 * the write end closes it; a write after the last holder of the read end closed
 * it fails with EPIPE. Both ends are non-blocking and not inheritable. A task's
 * ends stay that way, so a holder that may block waits with @ref
 * velo_ipc_poll_in or @ref velo_ipc_poll_out. A captured stdin's write end is a
 * language Socket, whose timed write leaves it blocking: a write's check of its
 * reader waits for neither.
 *
 * @param out out[0] the read end, out[1] the write end.
 * @return 0, or -1 (@p out untouched).
 */
int velo_ipc_pipe(int out[2]);

/** @brief `read(2)` on a pipe's read end: bytes, 0 at EOF, or -1 with errno
 *  EAGAIN (nothing yet) or EIO (the writer failed). */
long velo_ipc_pipe_read(int fd, void *buf, size_t len);

/** @brief `write(2)` on a pipe's write end: the bytes taken, or -1 with errno
 *  EAGAIN (full), EPIPE (the reader went) or EIO (@ref velo_ipc_pipe_fail). */
long velo_ipc_pipe_write(int fd, const void *buf, size_t len);

/** @brief All of @p len bytes, waiting in place: 0, or -1 with errno as @ref
 *  velo_ipc_pipe_write. */
int velo_ipc_pipe_write_all(int fd, const void *buf, size_t len);

/**
 * @brief From the read end: tells the writer the stream failed, as distinct
 *        from a reader that closed.
 *
 * The writer's next write answers EIO. The caller keeps reading to EOF before
 * it closes: a close over unread bytes is a reset, which can take this news
 * with it.
 */
void velo_ipc_pipe_fail(int fd);

/** @brief A new descriptor for the same stream: a pipe end's own, or `_dup` of
 *  a CRT descriptor. A pipe's stream ends at the last of its descriptors. */
int velo_ipc_fd_dup(int fd);

/** @brief Closes a pipe end or a CRT descriptor. No-op on a negative fd. */
void velo_ipc_fd_close(int fd);

/** @brief Closes a socket so its reader sees a failure, not an EOF. For this
 *  descriptor's stream alone: a dup of it still open keeps the stream up.
 *  Also the close for a data-less signal pair: it leaves no TIME_WAIT port
 *  behind. */
void velo_ipc_close_abortive(int fd);

#endif /* _WIN32 */

/**
 * @brief Closes a socket fd. No-op on a negative fd.
 * @param fd Socket fd, or -1.
 */
void velo_ipc_close(int fd);

#endif /* VELO_IPC_H */
