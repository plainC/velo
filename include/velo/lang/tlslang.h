/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tlslang.h
 * @brief The `tls` stdlib module's PARKING natives at velo's own boundary
 *        types.
 *
 * `velo/tls.h` is the shim, written for C: an `int` fd in, a resumable
 * @ref velo_tls_step_t out. This header is the half that knows about velo —
 * a `velo_lang_socket` rather than a descriptor, an event mask rather than a
 * WANT_* — and it exists because of the RULING C16 was built to: **the
 * Socket's fd stays hidden.** C15 shipped a velo-level `sock_fd(s)` accessor
 * and it is retired here; the descriptor is read INSIDE these functions, handed
 * to the shim or to `velo_io_wait`, and never named in velo.
 *
 * THE SAME `bits`/`path`/`velo` ARRANGEMENT, and for the same reason: both
 * backends must run the SAME C or they drift. The VM reaches the operations
 * through @c VELO_OP_TLS_STEP, the C backend through an emitted park state
 * machine (`emit_async_tls_park`, codegen_async_net.c); the two share every
 * decision that has an answer — which way to wait, how a Socket becomes a
 * session — by calling the functions below. What they cannot share is the
 * BUFFER a read fills (the VM mallocs, the emitted C takes an arena block) and
 * the error VALUE they build (a pooled `velo_lang_struct` against a
 * `velo_cgproto`), so those stay one per backend and are pinned against each
 * other by the codegen-parity cases.
 *
 * **A `str` NEEDS NO SECOND SPELLING HERE**, unlike `pathlang.h`'s arguments.
 * That header has to declare a `velo_cgstr *` form because its rows are
 * ORDINARY natives whose call the C backend emits directly, so the argument
 * arrives in whatever representation the backend holds. These rows are
 * bespoke-emitted on both backends, so each emitter spells the bytes itself
 * (`velo__h->velo__bytes`, or the VM's `s->bytes`) and one `const char *` +
 * length serves both.
 */
#ifndef VELO_LANG_TLSLANG_H
#define VELO_LANG_TLSLANG_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/io.h"  /* VELO_IO_READ / VELO_IO_WRITE: the direction masks */
#include "velo/tls.h" /* velo_tls_ctx_t / velo_tls_conn_t / velo_tls_step_t */

struct velo_lang_socket;

/**
 * @brief The event mask a WANT_* step says to wait for — **the one copy of the
 *        direction rule**.
 * @param step A @ref velo_tls_step_t as an int (the value both backends hold).
 * @return @ref VELO_IO_READ for @ref VELO_TLS_WANT_READ, @ref VELO_IO_WRITE
 *         for @ref VELO_TLS_WANT_WRITE, and 0 for DONE / ERROR — a step that
 *         does not want to wait at all, so a caller that parks on 0 has
 *         misread its own step and would park forever.
 *
 * THREE READERS, AND THE RULE IS ONLY TESTABLE AT ONE OF THEM: the VM's
 * `VELO_OP_TLS_STEP` (vm.c), the C backend's emitted park
 * (codegen_async_net.c's
 * @c emit_async_tls_park), and `tests/unit/test_tls_shim.c`'s forced-WANT_WRITE
 * case. A TLS *read* can answer WANT_WRITE and a TLS *write* can answer
 * WANT_READ — the record layer may have to send or receive a renegotiation
 * mid-operation — so a caller that maps "a read wants input" onto "wait for
 * readability" unconditionally DEADLOCKS against a peer that is itself waiting
 * to read. velo/tls.h's file comment carries the full argument; what matters
 * here is that neither backend gets to hold its own opinion about it, and that
 * a small handshake over a loopback pair never produces a WANT_WRITE at all,
 * so the velo-level round trips CANNOT pin this (measured in C15: the
 * cross-direction plant was green through every one of them).
 */
static inline int
velo_tlslang_step_events(int step)
{
    /* Compared as ints, not as velo_tls_step_t: the caller holds the step as
     * the int both backends carry it in (the VM's opcode operand, the emitted
     * `velo__tstep`), and a cast here would be the redundant one. */
    if (step == VELO_TLS_WANT_READ) {
        return VELO_IO_READ;
    }
    if (step == VELO_TLS_WANT_WRITE) {
        return VELO_IO_WRITE;
    }
    return 0;
}

/**
 * @brief The operation a `TlsError`'s `msg` field names — **one spelling for
 *        both backends**.
 * @param park A @ref velo_nat_park_t TLS kind, as an int (native.h is not
 *             included here: this header is reached from the generated C, which
 *             has no business with the registry's own types, and the caller
 *             always holds the kind as a compile-time constant).
 * @return A short, stable operation name; `"tls"` for a kind that is not one
 *         (unreachable from either emitter).
 *
 * A `TlsError` is `{msg, detail}`, and `detail` already comes from one place
 * (@ref velo_tls_error_string). `msg` is the half each backend would otherwise
 * write out itself, and a difference of one word between them is a
 * codegen-parity failure on a program that only failed a handshake — the
 * cheapest possible divergence to ship and among the more annoying to read.
 * The VM reads this directly; the C backend reaches it through
 * `velo_cg_tls_op` (velo/lang/cgtls.h), which wraps the same bytes in an arena
 * `velo_cgstr`.
 */
static inline const char *
velo_tlslang_op_name(int park)
{
    /* The order and the values are velo_nat_park_t's; spelled as ints so this
     * header stays reachable from the generated C, which includes it but not
     * native.h. A row's kind is a compile-time constant at both emitters, so a
     * mismatch would be a build-time problem, not a run-time one -- and
     * native.h's enum carries a comment pointing here. */
    switch (park) {
    case 1:
        return "accept";
    case 2:
        return "connect";
    case 3:
        return "handshake";
    case 4:
        return "read";
    case 5:
        return "write";
    default:
        return "tls";
    }
}

/**
 * @brief The fixed `detail` text a TIMED `read_tls`/`write_tls`'s expiry
 *        TlsError carries -- ONE spelling for both
 *        backends, the timeout twin of @ref velo_tlslang_op_name.
 * @return A short, stable string naming the timeout -- never
 *         `velo_tls_error_string()`, which would read whatever the backend's
 *         last GENUINE failure left there (stale, or empty): nothing fails
 *         inside OpenSSL when a deadline merely passes, so there is no real
 *         failure message to report.
 */
static inline const char *
velo_tlslang_timeout_detail(void)
{
    return "operation timed out";
}

/**
 * @brief Begin a SERVER-side session over an accepted velo `Socket`.
 * @param ctx A server context (`tls.server_context`), or NULL.
 * @param s   The accepted Socket, or NULL. Its fd is read HERE and stays the
 *            Socket's — the session borrows it, and `tls.close_conn` gives its
 *            descriptor mode back. The session is linked onto @p s
 *            (`tls_sessions`): the Socket OWNS it, so the
 *            Socket's pool frees it at the owning task's teardown -- a fault
 *            included -- unless `tls.close_conn` freed it first.
 * @return The session, whose handshake has NOT run yet, or NULL on failure
 *         (@ref velo_tls_error_string says why, including for the two velo-side
 *         refusals: a NULL context and a closed or NULL Socket).
 *
 * A CLOSED Socket is a NULL here, not a fault, and that is a deliberate
 * departure from `sock_fd`'s retired posture. `sock_fd` handed a NUMBER to
 * velo, so answering `-1` would have let an unchecked caller pass a stale
 * descriptor to a C shim — worth a fault. Nothing escapes here: the failure is
 * reported through the SAME channel a bad certificate is, so the caller's one
 * `TlsError` arm covers both and there is no second failure mode to remember.
 */
velo_tls_conn_t *velo_tlslang_accept_begin(velo_tls_ctx_t *ctx,
                                           struct velo_lang_socket *s);

/**
 * @brief Begin a CLIENT-side session over a connected velo `Socket`.
 * @param ctx     A client context (`tls.client_context`), or NULL.
 * @param s       The connected Socket, or NULL.
 * @param host    The name the peer certificate must carry (also sent as SNI);
 *                NOT NUL-terminated — neither backend's `str` is.
 * @param hostlen @p host's length in bytes.
 * @return The session, or NULL (see @ref velo_tlslang_accept_begin).
 *
 * TEST-ONLY in v1, for the reason @ref velo_tls_client_ctx_new gives: it exists
 * so a codegen-parity case can shake hands with the server on BOTH backends
 * with no network and no `openssl s_client` subprocess.
 */
velo_tls_conn_t *velo_tlslang_connect_begin(velo_tls_ctx_t *ctx,
                                            struct velo_lang_socket *s,
                                            const char *host, size_t hostlen);

/**
 * @brief THE readiness decision of a `select` readable arm over a `TlsConn`
 * — the TLS twin of @ref velo_lang_socket_select_ready,
 *        and like it the ONE copy both backends call.
 * @param c       The session, or NULL.
 * @param park_fd Receives the descriptor to park on when the answer is false.
 * @return True when the arm fires NOW: plaintext (or an undecrypted record) is
 *         already buffered in the session (@ref velo_tls_conn_pending — the
 *         case an fd test alone gets WRONG, since the socket has nothing more
 *         to say), the fd is readable / hung up / in error, or the session has
 *         no fd. False when nothing is ready yet.
 *
 * "Readable" is a readiness HINT, as for a Socket: a TLS record can arrive in
 * pieces, so the arm body's `read_tls` may still park briefly for the rest of
 * a record — it never spins and never loses bytes.
 */
bool velo_tlslang_select_ready(const velo_tls_conn_t *c, int *park_fd);

#endif /* VELO_LANG_TLSLANG_H */
