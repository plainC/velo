/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgtls.h
 * @brief The C backend's fixed TLS-runtime glue.
 *
 * `cgsock.h` for TLS: thin, program-independent wrappers the emitted park state
 * machine (`emit_async_tls_park`, codegen_async_net.c) calls instead of
 * expanding inline. Each is the native-backend MIRROR of a decision
 * `VELO_OP_TLS_STEP` makes in the VM, and the two must agree — which is why the
 * decisions that have one right answer live in `velo/lang/tlslang.h` (the
 * direction mask, the operation's name) and are reached from here rather than
 * re-spelled.
 *
 * WHAT IS *NOT* HERE: the error-union VALUE, because its C type is minted PER
 * PROGRAM (`velo_cgeu_str_TlsError_1` and friends). `cgsock.h`'s twin answer to
 * that is an emitted per-program `velo_cgsock_read_eu` WRAPPER; there is none
 * here, and the difference is that a TLS operation is already lowered by a
 * bespoke state machine, so `emit_async_tls_park` builds the union inline (one
 * helper, `lower_tls_union`, for all ten of its sites). What this header holds
 * is only what is program-INDEPENDENT: the buffer a read fills, the park
 * decision, and the two `velo_cgstr` halves a `TlsError` is built from.
 *
 * Like the rest of the codegen runtime these are `static inline` helpers the
 * generated C `#include`s. Boxing-free: a read's plaintext comes back as a
 * `velo_cgstr` (cgobj.h), never a boxed value.
 */
#ifndef VELO_LANG_CGTLS_H
#define VELO_LANG_CGTLS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h> /* strlen, memcpy: the shim's messages are C strings */

#include "velo/arena.h"      /* velo_arena_t */
#include "velo/lang/cgobj.h" /* velo_cgstr + velo_cgstr_lit/_wrap + cgalloc */
#include "velo/lang/io_timeout.h" /* a TLS call's timeout= meaning */
#include "velo/lang/tlslang.h"    /* velo_tlslang_step_events / _op_name */
#include "velo/tls.h"             /* the shim */

/* The operation name a `TlsError`'s `msg` carries, as an arena `velo_cgstr`.
 * ONE source with the VM (velo_tlslang_op_name): a one-word difference between
 * the backends here is a codegen-parity failure on a program that only failed a
 * handshake. @p velo__park is a velo_nat_park_t value, which the emitter always
 * has as a compile-time constant. */
static inline velo_cgstr *
velo_cg_tls_op(velo_arena_t *velo__arena, int velo__park)
{
    const char *velo__n = velo_tlslang_op_name(velo__park);
    return velo_cgstr_lit(velo__arena, velo__n, (int64_t)strlen(velo__n));
}

/* The `detail` half: the backend's own last message, copied into the arena.
 * `velo_tls_error_string()` is thread-local storage the next failure
 * overwrites, so it is COPIED here rather than pointed at -- a `velo_cgstr`
 * built over it would read a later failure's text. */
static inline velo_cgstr *
velo_cg_tls_detail(velo_arena_t *velo__arena)
{
    const char *velo__d = velo_tls_error_string();
    size_t velo__n = strlen(velo__d);
    char *velo__b = velo_cgalloc(velo__arena, velo__n + 1);
    if (velo__b == NULL) {
        /* Latched by velo_cgalloc; an empty detail keeps the error VALUE
         * well-formed, which is what the caller is about to build. */
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    if (velo__n > 0) {
        memcpy(velo__b, velo__d, velo__n);
    }
    velo__b[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__b, (int64_t)velo__n);
}

/* The `detail` half for a TIMED `read_tls`/`write_tls`'s expiry -- NEVER
 * `velo_cg_tls_detail` above, for the same reason the VM's own timeout arm does
 * not read `velo_tls_error_string()`: nothing failed inside OpenSSL when a
 * deadline merely passes, so that thread-local would read a STALE message (or
 * an empty one) rather than anything about THIS expiry.
 * `velo_tlslang_timeout_detail()` is the ONE fixed string both backends build
 * from, so a program's `TlsError.detail` reads identically on either one. */
static inline velo_cgstr *
velo_cg_tls_timeout_detail(velo_arena_t *velo__arena)
{
    const char *velo__d = velo_tlslang_timeout_detail();
    return velo_cgstr_lit(velo__arena, velo__d, (int64_t)strlen(velo__d));
}

/* THE PARK DECISION, and the native mirror of the VM's own: a WANT_* step says
 * which DIRECTION to wait for (velo_tlslang_step_events -- never the direction
 * the call's name suggests, see velo/tls.h), and a session with no descriptor
 * cannot be waited on at all, so that case falls through to the ordinary
 * not-DONE error rather than parking for ever.
 *
 * @return the event mask to park on, or 0 to carry on; @p velo__out_fd is the
 *         descriptor to park on when it is non-zero. */
static inline int
velo_cg_tls_wait(velo_tls_conn_t *velo__c, int velo__step, int *velo__out_fd)
{
    int velo__ev = velo_tlslang_step_events(velo__step);
    int velo__fd = velo_tls_conn_fd(velo__c);
    *velo__out_fd = velo__fd;
    return velo__fd >= 0 ? velo__ev : 0;
}

/* One `read_tls` attempt: take a buffer, step, and on DONE hand back the
 * plaintext as a `velo_cgstr`. @p velo__max is the caller's own bound and is
 * already known positive (the emitted preamble faults on a non-positive one
 * BEFORE the session is touched -- sock_read's ordering, and its reason: a
 * request that can never succeed must not wait on a peer).
 *
 * A FRESH BUFFER PER ATTEMPT, like velo_cg_sock_read_raw's: a WANT_* transfers
 * nothing, so a partial TLS record costs one more arena block on the next
 * attempt. That is the same posture the raw socket read already has (it
 * allocates per read, from a task-lifetime arena) and it keeps the buffer out
 * of the persisted-local set, which is what makes the resume re-enter with no
 * state of its own.
 *
 * @return the step, as an int; @p velo__out is the plaintext on DONE (`""` for
 *         a clean `close_notify`, the S1 convention) and untouched otherwise.
 */
static inline int
velo_cg_tls_read_attempt(velo_arena_t *velo__arena, velo_tls_conn_t *velo__c,
                         int64_t velo__max, velo_cgstr **velo__out)
{
    char *velo__b = velo_cgalloc(velo__arena, (size_t)velo__max + 1);
    if (velo__b == NULL) {
        /* Latched by velo_cgalloc; report ERROR so the caller builds a
         * well-formed union and the fault latch stops it right after. */
        return VELO_TLS_ERROR;
    }
    velo_tls_step_t velo__st =
        velo_tls_read_step(velo__c, (uint8_t *)velo__b, velo__max);
    if (velo__st == VELO_TLS_DONE) {
        int64_t velo__n = velo_tls_bytes_transferred(velo__c);
        velo__b[velo__n] = '\0';
        *velo__out = velo_cgstr_wrap(velo__arena, velo__b, velo__n);
    }
    return (int)velo__st;
}

/* One `write_tls` attempt. A PARTIAL write is a DONE whose count is less than
 * the data, which the velo-level caller loops on -- the same contract
 * `sock_write` has. @p velo__out_n is the count on DONE. */
static inline int
velo_cg_tls_write_attempt(velo_tls_conn_t *velo__c, velo_cgstr *velo__data,
                          int64_t *velo__out_n)
{
    velo_tls_step_t velo__st = velo_tls_write_step(
        velo__c,
        (const uint8_t *)(velo__data != NULL ? velo__data->velo__bytes : NULL),
        velo__data != NULL ? velo__data->velo__len : 0);
    if (velo__st == VELO_TLS_DONE) {
        *velo__out_n = velo_tls_bytes_transferred(velo__c);
    }
    return (int)velo__st;
}

#endif /* VELO_LANG_CGTLS_H */
