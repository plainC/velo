/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tls.h
 * @brief TLS over an already-connected socket fd: the shim the `tls` stdlib
 *        module binds.
 *
 * A velo-side C shim, NOT a direct OpenSSL binding, and the difference is the
 * whole design (DEC-CLS-4(c), docs/classifier-app-design.md). `sqlite3`/`pq`
 * bind their library's own symbols because every argument they pass is already
 * a velo boundary type. OpenSSL is not like that: `SSL_set_fd` wants the fd
 * behind a velo `Socket` and `SSL_read` wants a WRITABLE buffer, and neither
 * could cross the `@extern` boundary when the classifier round probed it
 * (`p28`/`p41`/`p40`). So the shim owns the fd, the buffer and the handle
 * triple, and `tls.velo` binds THESE symbols as HOST symbols with no `lib=` --
 * the way any host-symbol `@extern` does. `velo --link-libs` still prints
 * `-lssl -lcrypto` for a program that binds anything here
 * (src/velo/main_emit.c's runtime-row table), because the emitted C links
 * `libvelo_lib`, which is where the OpenSSL calls live -- and for no other
 * program. Reachability pruning hands that flag only the declarations a program
 * reaches (the loader merges a whole module's declarations, so an unreached one
 * would otherwise attribute its link line). See src/velo/lang/stdlib/tls.velo's
 * own note and docs/loader-pruning-design.md.
 *
 * **LIBRARY-NEUTRAL ON PURPOSE.** Nothing below names OpenSSL, and the two
 * handle types are incomplete. The OpenSSL arm is `src/velo/lib/tls.c`, on
 * POSIX and Windows alike; a Windows SChannel or an mbedTLS arm
 * would be a SECOND `.c` behind this same header, not a second header. A build
 * with no TLS library compiles the not-supported arm of the same file -- so a
 * caller never needs `#if`, it needs @ref velo_tls_available.
 *
 * **EVERY STEP FUNCTION IS RESUMABLE, AND THAT IS THE POINT.** A TLS handshake,
 * read or write over a non-blocking fd can stop half-way and ask to be resumed
 * when the fd is readable or writable; @ref velo_tls_step_t is that answer.
 * gitea #127 (C16) turns @ref VELO_TLS_WANT_READ / @ref VELO_TLS_WANT_WRITE
 * into a cooperative park on `velo_io_wait` -- an exact mirror of `sock_read`'s
 * (#55 S1). Until then a caller polls: step, yield, step again. **The shim
 * itself NEVER blocks and never parks**; it sets the fd non-blocking at
 * @ref velo_tls_accept_begin / @ref velo_tls_connect_begin and returns a WANT_*
 * instead of waiting. That is what keeps a whole scheduler thread from stalling
 * on a peer that is slow or hostile.
 *
 * **THE WANT_* CROSS-DIRECTION WRINKLE IS REAL, NOT PEDANTRY.** A TLS *read*
 * can return @ref VELO_TLS_WANT_WRITE and a TLS *write* can return
 * @ref VELO_TLS_WANT_READ: the record layer may have to send or receive a
 * renegotiation or a `close_notify` in the middle of the data the caller asked
 * for. A caller that maps "read wants more input" onto "wait for readability"
 * unconditionally deadlocks against a peer that is itself waiting to read --
 * both sides blocked on the direction the other is not driving. So the caller
 * must wait for the direction the RETURN VALUE names, never the direction the
 * call's name suggests. `tests/lang_cases/tls.velo`'s round trip is the pin
 * (neutering the mapping is teeth-check 1 of #126).
 *
 * **THE FD STAYS THE CALLER'S, AND SO DOES ITS MODE.** @ref velo_tls_conn_free
 * closes the TLS session and frees the handle; it does NOT close the fd, which
 * belongs to the velo `Socket` whose pool minted it
 * (include/velo/lang/socket.h). Freeing the session first and closing the
 * Socket after is the only correct order.
 *
 * The descriptor FLAGS are borrowed the same way: @ref velo_tls_accept_begin /
 * @ref velo_tls_connect_begin set `O_NONBLOCK` for this session's benefit, and
 * @ref velo_tls_conn_free puts the original flags back (on Windows, where a
 * socket's mode cannot be read back, it puts back BLOCKING -- the mode every
 * socket here has by default, velo/ipc.h). That is not hygiene —
 * every velo `sock_*` builtin does one blocking read/write with NO EAGAIN
 * handling, so an `O_NONBLOCK` left behind turns the next `sock_write` that
 * fills the send buffer into a spurious `IoError` on a Socket the program
 * never asked to be non-blocking (measured: `errno 11` after two writes).
 * Pinned by `tests/unit/test_tls_shim.c`'s restore case.
 */
#ifndef VELO_TLS_H
#define VELO_TLS_H

#include <stdbool.h>
#include <stdint.h>

/** @brief An opaque server- or client-side TLS configuration (certificate
 *         chain, private key, trust store). Shared by every connection it
 *         mints; mint one before the accept loop, free it after. */
typedef struct velo_tls_ctx velo_tls_ctx_t;

/** @brief An opaque TLS session riding one already-connected socket fd. */
typedef struct velo_tls_conn velo_tls_conn_t;

/**
 * @brief What a resumable TLS step wants next.
 *
 * Mirrored as the `tls.Step` enum in src/velo/lang/stdlib/tls.velo and pinned
 * value-for-value by a `_Static_assert` in tests/unit/test_tls_shim.c -- the
 * same posture `sqlite3.velo`'s result codes take, for the same reason: an
 * enum member is a velo value, a C enumerator has no symbol for `@extern` to
 * bind, and two hand-kept copies of a number drift silently.
 */
typedef enum {
    /** The step completed. For a read/write, `*out_n` carries the byte count
     *  (which may legitimately be 0 on a clean peer shutdown -- see
     *  @ref velo_tls_read_step). */
    VELO_TLS_DONE = 0,
    /** Nothing more can happen until the fd is READABLE. Wait, then call the
     *  SAME function again with the SAME arguments. */
    VELO_TLS_WANT_READ = 1,
    /** Nothing more can happen until the fd is WRITABLE. Wait, then call the
     *  SAME function again with the SAME arguments. */
    VELO_TLS_WANT_WRITE = 2,
    /** The session is dead: a failed handshake, a rejected certificate, a peer
     *  that broke the connection, a protocol violation. Terminal -- the only
     *  legal follow-up is @ref velo_tls_conn_free. @ref velo_tls_error_string
     *  describes it. */
    VELO_TLS_ERROR = 3
} velo_tls_step_t;

/**
 * @brief Whether this build has a TLS backend at all.
 * @return true when velo was configured with one (`VELO_HAVE_TLS`), false on a
 *         build where every entry point below is the not-supported stub.
 *
 * A caller tests THIS rather than `#if`-ing, so the `tls` stdlib module is
 * importable and its diagnostics readable on a box with no TLS library; the
 * ctest rows that need a real handshake skip (77) on the same bit.
 */
bool velo_tls_available(void);

/**
 * @brief A SERVER context holding a certificate chain and its private key.
 * @param cert_pem_path PEM certificate (chain) path. Not NULL.
 * @param key_pem_path  PEM private key path. Not NULL.
 * @return A new context, or NULL on failure (@ref velo_tls_error_string says
 *         why: a missing file, an unreadable key, a key that does not match
 *         the certificate). Free with @ref velo_tls_ctx_free.
 *
 * Server side only in v1 (DEC-CLS-4(a)); the paths come from the program's own
 * `--cert`/`--key` arguments (DEC-CLS-4(b)), never compiled in.
 */
velo_tls_ctx_t *velo_tls_server_ctx_new(const char *cert_pem_path,
                                        const char *key_pem_path);

/**
 * @brief A CLIENT context that verifies the peer against one PEM trust file.
 * @param ca_pem_path PEM certificate(s) to trust. Not NULL.
 * @return A new context, or NULL (@ref velo_tls_error_string says why).
 *
 * **TEST-ONLY IN v1, and deliberately not lax.** The ruling (DEC-CLS-4(a))
 * puts the client side -- a real trust policy, a system CA store, revocation --
 * outside this epic, so the only reason this pair exists is to give
 * `tests/lang_cases/tls.velo` a peer to shake hands with WITHOUT a network or
 * an external `openssl s_client` subprocess, so the parity case is
 * self-contained and BOTH backends run it. What it is not is a hole: it
 * demands a trust file (there is no "verify nothing" argument), sets
 * `SSL_VERIFY_PEER`, and @ref velo_tls_connect_begin requires the hostname it
 * must match. A real client story replaces this, it does not extend it.
 */
velo_tls_ctx_t *velo_tls_client_ctx_new(const char *ca_pem_path);

/**
 * @brief A CLIENT context that verifies against the OPERATING SYSTEM's root
 *        store: on Windows every certificate of the
 *        `ROOT` system store (crypt32).
 * @return A new context, or NULL (@ref velo_tls_error_string says why): on a
 *         platform with no such store API (POSIX -- there the trust policy is
 *         a PEM bundle, which `httpclient.velo` probes and passes to
 *         @ref velo_tls_client_ctx_new), or when the store is empty or
 *         unreadable. NEVER a context that trusts nothing or everything.
 *
 * Same verify posture as @ref velo_tls_client_ctx_new (peer verified, TLS 1.2
 * minimum, hostname required at connect). The precedence between this, an
 * explicit `ca` and `$SSL_CERT_FILE` is policy and lives in ONE place,
 * `httpclient.velo`'s `_tls_ctx`.
 */
velo_tls_ctx_t *velo_tls_client_ctx_system_new(void);

/**
 * @brief @ref velo_tls_client_ctx_system_new over a NAMED Windows system store
 *        (`"ROOT"` is the real one); NULL with an error on POSIX. Public so
 *        `test_tls_shim` can plant a certificate in a private store and prove
 *        a chain anchored there verifies -- a public ROOT store cannot be
 *        written without privileges (and wine's is not a fixture).
 */
velo_tls_ctx_t *velo_tls_client_ctx_system_store_new(const char *store_name);

/**
 * @brief Whether @p a and @p b share ONE trust configuration (gitea #516):
 *        client contexts built from the same trust source -- a settled PEM
 *        file, or the Windows ROOT store -- come from a process-wide cache
 *        instead of being loaded again, each caller owning its own wrapper
 *        (freeing one never affects another). A trust file written within
 *        the last two seconds, or any other source, is built fresh. False for
 *        NULL.
 */
bool velo_tls_ctx_shares_trust(const velo_tls_ctx_t *a,
                               const velo_tls_ctx_t *b);

/**
 * @brief How many trust anchors (certificates) @p ctx holds; 0 for NULL.
 */
int64_t velo_tls_ctx_trust_count(const velo_tls_ctx_t *ctx);

/**
 * @brief Releases a context. NULL-safe.
 *
 * Outstanding connections minted from it stay valid (the backend refcounts the
 * configuration), but freeing the context last is the clearer order.
 */
void velo_tls_ctx_free(velo_tls_ctx_t *ctx);

/**
 * @brief Begins a SERVER-side TLS session over an accepted connection.
 * @param ctx A server context from @ref velo_tls_server_ctx_new. Not NULL.
 * @param fd  An already-accepted, connected socket fd. Stays the CALLER's.
 * @return A session whose handshake has not run yet, or NULL on failure.
 *
 * Sets @p fd non-blocking, remembering the flags it had so
 * @ref velo_tls_conn_free can put them back. The handshake itself is
 * @ref velo_tls_handshake_step, called until it stops answering WANT_*.
 */
velo_tls_conn_t *velo_tls_accept_begin(velo_tls_ctx_t *ctx, int fd);

/**
 * @brief Begins a CLIENT-side TLS session over a connected socket fd.
 * @param ctx      A client context from @ref velo_tls_client_ctx_new.
 * @param fd       An already-connected socket fd. Stays the CALLER's.
 * @param hostname The name the peer certificate must carry; also sent as SNI.
 *                 Not NULL -- verifying a chain without checking the name it
 *                 was issued for is the classic half-verification.
 * @return A session whose handshake has not run yet, or NULL on failure.
 *
 * Test-only in v1, for the reason spelled out at
 * @ref velo_tls_client_ctx_new.
 */
velo_tls_conn_t *velo_tls_connect_begin(velo_tls_ctx_t *ctx, int fd,
                                        const char *hostname);

/**
 * @brief Drives the handshake one step.
 * @param conn The session. Not NULL.
 * @return @ref VELO_TLS_DONE once the session is established (from then on it
 *         carries application data), a WANT_* to be resumed on that direction's
 *         readiness, or @ref VELO_TLS_ERROR.
 *
 * Idempotent after DONE: calling it again on an established session answers
 * DONE without touching the wire.
 */
velo_tls_step_t velo_tls_handshake_step(velo_tls_conn_t *conn);

/**
 * @brief Reads up to @p cap plaintext bytes.
 * @param conn An ESTABLISHED session (handshake DONE). Not NULL.
 * @param buf  Destination, at least @p cap bytes. Not NULL when @p cap > 0.
 * @param cap  Capacity in bytes; <= 0 reads nothing and answers DONE with a
 *             transferred count of 0.
 * @return DONE with @ref velo_tls_bytes_transferred > 0 for data; DONE with 0
 *         ONLY for a clean peer `close_notify` (end of stream, not an error,
 *         and not "try again" -- WANT_READ is how "try again" is spelled); a
 *         WANT_*; or ERROR.
 *
 * THE COUNT IS AN ACCESSOR, NOT AN OUT-PARAMETER. The natural C shape is
 * `(…, int64_t *out_n)`, but velo binds this symbol directly, so an
 * out-parameter would make the step code and the count one result list for a
 * velo caller and two spellings of one operation (one for C, one for velo)
 * free to drift. There is ONE spelling, and the state it costs is a single
 * field the session already had room for.
 *
 * @ref VELO_TLS_WANT_WRITE from a READ is normal and must be honoured as
 * written -- see the file comment.
 */
velo_tls_step_t velo_tls_read_step(velo_tls_conn_t *conn, uint8_t *buf,
                                   int64_t cap);

/**
 * @brief Writes up to @p n plaintext bytes.
 * @param conn An ESTABLISHED session. Not NULL.
 * @param buf  Source, at least @p n bytes. Not NULL when @p n > 0.
 * @param n    Bytes to write; <= 0 writes nothing and answers DONE.
 * @return DONE (a PARTIAL write is a DONE with @ref velo_tls_bytes_transferred
 *         < @p n, so a caller loops on the remainder), a WANT_*, or ERROR.
 *
 * The count is an accessor for the reason @ref velo_tls_read_step gives.
 *
 * @ref VELO_TLS_WANT_READ from a WRITE is normal -- see the file comment.
 */
velo_tls_step_t velo_tls_write_step(velo_tls_conn_t *conn, const uint8_t *buf,
                                    int64_t n);

/**
 * @brief Plaintext bytes moved by the LAST @ref velo_tls_read_step or
 *        @ref velo_tls_write_step on @p conn.
 * @param conn The session, or NULL (answers 0).
 * @return The count, which every step resets before doing any work -- so a
 *         WANT_* or an ERROR reads back 0 rather than a stale count from an
 *         earlier call. 0 for a session that has transferred nothing yet.
 *
 * Read it after a DONE. See @ref velo_tls_read_step for why the count lives
 * here rather than in an out-parameter.
 */
int64_t velo_tls_bytes_transferred(const velo_tls_conn_t *conn);

/**
 * @brief Sends `close_notify`, one step.
 * @param conn The session. Not NULL.
 * @return DONE once the notify is out, a WANT_* to be resumed, or ERROR.
 *
 * Best-effort by nature: a caller that has given up may go straight to
 * @ref velo_tls_conn_free, which is what the not-shut-down path does anyway.
 * This does NOT wait for the peer's own `close_notify`.
 */
velo_tls_step_t velo_tls_shutdown(velo_tls_conn_t *conn);

/**
 * @brief The socket descriptor this session rides, or -1 for NULL.
 * @param conn The session, or NULL.
 *
 * FOR A COOPERATIVE PARK, AND FOR NOTHING ELSE. A WANT_*
 * step says WHICH WAY to wait; `velo_io_wait` needs to know WHAT to wait on,
 * and the fd is here because @ref velo_tls_accept_begin borrowed it. Both
 * backends read it at exactly that point — the VM's `VELO_OP_TLS_STEP` and the
 * C backend's emitted park state machine — and nothing else in velo does.
 *
 * IT IS NOT A CAPABILITY. The descriptor never reaches velo: the `tls`
 * module's parking operations are `@native` builtins, so this number is read
 * inside C, handed to `velo_io_wait`, and discarded. That is the ruling C16
 * was built to (`sock_fd`, C15's velo-level accessor, is retired), and it is
 * why the ONLY correct reading of a -1 here is "a session with no fd", never
 * "the fd to close": the fd stays the velo `Socket`'s, as
 * @ref velo_tls_conn_free says.
 */
int velo_tls_conn_fd(const velo_tls_conn_t *conn);

/**
 * @brief Whether the session holds received bytes a read can return WITHOUT
 *        touching the socket.
 * @param conn The session, or NULL (false).
 *
 * A record is decrypted whole, so a read that asked for less than the record
 * carried leaves the rest buffered inside the TLS library while the socket
 * itself has nothing more to say — an fd-readiness test alone would then
 * report "not readable" with data in hand, and a `select` readable arm
 * parked on the fd would wait for bytes it already has. True
 * when processed plaintext is pending (`SSL_pending`) or unprocessed record
 * bytes sit in the library's read buffer (`SSL_has_pending`). Always false
 * without a TLS backend.
 */
bool velo_tls_conn_pending(const velo_tls_conn_t *conn);

/**
 * @brief Releases a session. NULL-safe. Does NOT close the fd, and RESTORES
 *        the descriptor flags @ref velo_tls_accept_begin /
 *        @ref velo_tls_connect_begin changed (see the file comment: a leaked
 *        `O_NONBLOCK` breaks the owner's next framed `sock_send` /
 * `sock_recv`).
 *
 * An established session whose fd is still the owner's first reads and drops
 * what has already arrived from the peer (TLS 1.3 session tickets nobody read,
 * say), without waiting for more: the owner's close over unread bytes would be
 * a reset, which on Windows discards what the peer had received but not yet
 * read.
 */
void velo_tls_conn_free(velo_tls_conn_t *conn);

/**
 * @brief Links @p conn onto the owner list @p head, unlinking it
 *        from any list it was on. No-op when either is NULL.
 *
 * THE OWNER FREES WHAT ITS LIST STILL HOLDS. The velo `Socket` a session rides
 * holds the head (include/velo/lang/socket.h), so a task that FAULTS -- which
 * runs no `defer`, so never reaches its `close_conn` -- still has the session
 * freed when its pool frees the Socket (@ref velo_tls_conn_list_free). An
 * explicit @ref velo_tls_conn_free unlinks first, so a session is freed
 * exactly once whichever runs. Owner-thread only, like the session itself.
 */
void velo_tls_conn_link(velo_tls_conn_t **head, velo_tls_conn_t *conn);

/**
 * @brief Frees every session still linked on @p head (each one exactly as
 *        @ref velo_tls_conn_free would) and leaves `*head` NULL. NULL-safe.
 */
void velo_tls_conn_list_free(velo_tls_conn_t **head);

/**
 * @brief Unlinks every session from @p head WITHOUT freeing any, leaving
 *        `*head` NULL: an owner that gives up waiting leaks them
 *        deliberately, and a later @ref velo_tls_conn_free by whoever still
 *        names one touches no list. NULL-safe.
 */
void velo_tls_conn_list_detach(velo_tls_conn_t **head);

/**
 * @brief Moves every session linked on @p from onto the owner list @p to,
 *        leaving `*from` NULL: @p to's owner now frees what nobody closes
 *        (velo_lang_socket_spawn_move hands a moved Socket's sessions to the
 *        spawner's pool). NULL-safe.
 */
void velo_tls_conn_list_move(velo_tls_conn_t **from, velo_tls_conn_t **to);

/**
 * @brief Tells every session on the list starting at @p head that its fd is
 *        being CLOSED, so a later free does not restore descriptor flags on a
 *        number the OS may already have handed to an unrelated descriptor.
 *        NULL-safe.
 */
void velo_tls_conn_list_forget_fd(velo_tls_conn_t *head);

/**
 * @brief The last TLS failure on THIS thread, as a human-readable string.
 * @return Never NULL; `""` when nothing has failed on this thread yet. The
 *         storage is thread-local and is overwritten by the next failure, so
 *         copy it if it must outlive the next call.
 *
 * Thread-local rather than per-connection because the failures that matter
 * most have no connection to hang off: @ref velo_tls_server_ctx_new returning
 * NULL on a bad certificate is the one a misconfigured server hits first.
 */
const char *velo_tls_error_string(void);

/**
 * @brief Whether the failure @ref velo_tls_error_string describes was the PEER
 *        going away, rather than anything else.
 * @return true for a peer that closed or reset the connection -- a
 *         `close_notify` arriving mid-operation, a TCP close with no
 *         `close_notify` at all, or an `ECONNRESET`/`EPIPE` from the socket
 *         underneath; false for every other failure, and for a thread on which
 *         nothing has failed yet.
 *
 * ONE STRUCTURED BIT, SO NO CALLER HAS TO MATCH THE MESSAGE TEXT. Every
 * peer-close shape reaches a caller as a plain @ref VELO_TLS_ERROR, which is
 * right for a shim whose session is terminal on any error -- but it leaves a
 * caller that must answer a peer-close DIFFERENTLY with nothing to key on but
 * @ref velo_tls_error_string's prose. `http.read_request_tls` is
 * that caller: a peer that disappears mid-request is HTTP's 400 ("connection
 * closed before a complete request"), every other TLS failure its 500. Before
 * this predicate that 400 arm was documented but UNREACHABLE on the TLS path
 * (C17 review Should-fix 3), and the alternative was string-matching the detail
 * text from velo -- a message is not an interface.
 *
 * Thread-local, and written by the SAME step that writes the message, so read
 * it exactly where @ref velo_tls_error_string is read: immediately after the
 * @ref VELO_TLS_ERROR it explains, and -- for a velo caller -- BEFORE THIS TASK
 * PARKS AGAIN. "Before anything else on this thread" is the wrong invariant to
 * hand a task: a park can resume the task on a DIFFERENT scheduler thread
 * (a parked task is re-queued on its home scheduler and may be stolen by
 * another core before it runs), where this is a different variable belonging to
 * a different connection's failure. A step that SUCCEEDS does not clear it --
 * the pairing is with the last failure, as the name says.
 */
bool velo_tls_last_error_is_peer_close(void);

/**
 * @brief Mark the CURRENT thread's last TLS step as a TIMED-OUT one (gitea
 *        #253/#330) -- the timeout twin of @ref velo_tls_last_error_is_peer_
 *        close, read the same structured way.
 *
 * UNLIKE every other state this file tracks, nothing HERE ever calls this: a
 * deadline passing is not a thing OpenSSL or the shim can observe (the step
 * that would have run is never even attempted once a caller gives up on it),
 * so it is the LANGUAGE BACKEND that calls this -- the VM's `VELO_OP_TLS_STEP`
 * or the C backend's emitted `read_tls`/`write_tls` park -- right after its
 * own `velo_tls_read_step`/`_write_step` call answers a WANT_* it has decided
 * not to wait out. Call it, build the `TlsError` (whose `detail` is the FIXED
 * text `velo_tlslang_timeout_detail()`, never @ref velo_tls_error_string --
 * nothing failed inside OpenSSL this step, so that thread-local would read a
 * stale or empty message), and never retry the step: `velo_tls_last_error_is_
 * timeout()` is what lets `http.read_request_tls`/`write_response_tls` answer
 * a slow/stalled peer a `408` the same structured way `last_error_is_peer_
 * close()` lets them answer a `400`.
 *
 * Cleared automatically at the top of EVERY `read`/`write`/`handshake` step
 * (the same "reset before touching the wire" place `conn->last_n` uses), so a
 * caller never has to clear it itself and a stale `true` can never outlive the
 * step it describes.
 */
void velo_tls_mark_timeout(void);

/**
 * @brief Was the CURRENT thread's last TLS step a deadline expiring, rather
 *        than a genuine failure?
 * @return true only between a @ref velo_tls_mark_timeout() call and the next
 *         `read`/`write`/`handshake` step on this thread; false otherwise,
 *         including on a thread where nothing has timed out yet and on a
 *         build with no TLS backend at all.
 *
 * Read it exactly where @ref velo_tls_last_error_is_peer_close is read:
 * immediately after the `TlsError` it explains, and BEFORE THIS TASK PARKS
 * AGAIN -- see that predicate's own doc comment for why ("a different
 * variable belonging to a different connection's failure" applies here
 * identically).
 */
bool velo_tls_last_error_is_timeout(void);

#endif /* VELO_TLS_H */
