/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgsock.h
 * @brief The C backend's fixed socket-runtime glue.
 *
 * Thin, program-independent wrappers over the IPC transport (velo/ipc.h) that
 * that stand in for inline expansion into every sockets program. Each latches
 * a runtime error into *velo__err on failure and mints pool-owned Sockets;
 * accept / recv assume the fd is already readable (the emitted state machine
 * polled + parked first). Mirrors the VM's socket ops (vm.c VELO_OP_SOCK_*).
 *
 * Like the rest of the codegen runtime these are `static inline` helpers the
 * generated C `#include`s instead of expanding; the compiler still inlines
 * them. Boxing-free: strings cross as velo_cgstr (cgobj.h), never a boxed
 * value.
 */
#ifndef VELO_LANG_CGSOCK_H
#define VELO_LANG_CGSOCK_H

#include <stdbool.h>
#include <stddef.h> /* size_t */
#include <stdint.h>
#include <string.h> /* strlen, memcpy */

#include "velo/arena.h"      /* velo_arena_t */
#include "velo/connect.h"    /* velo_connect_step_t */
#include "velo/ipc.h"        /* velo_ipc_* + VELO_IPC_FRAME_MAX */
#include "velo/lang/cgobj.h" /* velo_cgstr + velo_cgstr_wrap + velo_cgalloc */
#include "velo/lang/cgrt.h"  /* velo_cgfault_kind, velo_cgmsgf */
#include "velo/lang/faultmsg.h" /* velo_lang_fault_kind_t (velo_cgfault_kind) */
#include "velo/lang/io_timeout.h" /* a socket call's timeout= meaning */
#include "velo/lang/socket.h"     /* velo_lang_socket + pool */
#include "velo/subprocess.h"
#include "velo/timer.h" /* velo_clock_now_ns (a connect's deadline) */
#include "velo/types.h" /* velo_error_code_t */

/* Copy a velo_cgstr into a NUL-terminated buffer for the C socket API. */
static inline bool
velo_cg_sock_cstr(velo_cgstr *velo__s, char *velo__buf, size_t velo__cap)
{
    if (velo__s == NULL || velo__s->velo__len < 0 ||
        (size_t)velo__s->velo__len >= velo__cap) {
        return false;
    }
    if (velo__s->velo__len > 0) {
        memcpy(velo__buf, velo__s->velo__bytes, (size_t)velo__s->velo__len);
    }
    velo__buf[velo__s->velo__len] = '\0';
    return true;
}
/* Latch @p velo__fmt (a one-`%.*s` faultmsg.h row naming the builtin
 * @p velo__who) on the generic runtime-fault code, first-wins, the message
 * only beside the code it describes (velo_cgfault_kind's rule) -- the VM's
 * own wording for the same fault. A macro so the row stays a
 * string literal -Wformat checks. */
#define VELO_CGSOCK_FAULT_NAMED(velo__err, velo__fmt, velo__who)               \
    do {                                                                       \
        if (*(velo__err) == VELO_SUCCESS) {                                    \
            *(velo__err) = VELO_ERROR_LANG_RUNTIME;                            \
            velo_cgmsgf(velo__fmt, (int)strlen(velo__who), (velo__who));       \
        }                                                                      \
    } while (0)

static inline struct velo_lang_socket *
velo_cg_sock_mint(velo_lang_socket_pool_t *velo__pool, int velo__fd,
                  bool velo__listener, velo_error_code_t *velo__err)
{
    if (velo__fd < 0) {
        /* Only accept reaches here with a bad fd (listen/connect report
         * their own failure as an IoError VALUE before minting). */
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SOCK_ACCEPT_FAILED);
        return NULL;
    }
    struct velo_lang_socket *velo__s =
        velo_lang_socket_new(velo__pool, velo__fd, velo__listener);
    if (velo__s == NULL) {
        velo_ipc_close(velo__fd);
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_OUT_OF_MEMORY,
                                     VELO_LANG_FAULT_OOM);
    }
    return velo__s;
}
/* The fallible-socket shims (`Socket ! IoError`, the open template):
 * the ipc call's OWN failure is the EXPECTED error, reported through
 * @p velo__orc for the per-program velo_cglisten_*_eu wrapper
 * to wrap as an IoError VALUE; an oversized path (the cstr copy) and pool
 * exhaustion (the mint's OOM) are programmer/resource faults and still
 * latch velo__err. */
static inline struct velo_lang_socket *
velo_cg_listen_unix(velo_lang_socket_pool_t *velo__pool, velo_cgstr *velo__path,
                    velo_error_code_t *velo__err, velo_error_code_t *velo__orc)
{
    char velo__buf[256];
    if (!velo_cg_sock_cstr(velo__path, velo__buf, sizeof velo__buf)) {
        VELO_CGSOCK_FAULT_NAMED(
            velo__err, VELO_LANG_FAULT_SOCK_PATH_TOO_LONG_FMT, "listen");
        return NULL;
    }
    /* _rooted: honours --file-root; the TCP arm
     * below is network, not filesystem, and stays unrestricted. */
    int velo__fd = velo_ipc_listen_rooted(velo__buf);
    if (velo__fd < 0) {
        *velo__orc = velo_ipc_listen_error(velo__fd, VELO_ERROR_SOCKET_LISTEN);
        return NULL;
    }
    return velo_cg_sock_mint(velo__pool, velo__fd, true, velo__err);
}
static inline struct velo_lang_socket *
velo_cg_listen_tcp(velo_lang_socket_pool_t *velo__pool, int64_t velo__port,
                   velo_error_code_t *velo__err, velo_error_code_t *velo__orc)
{
    /* An out-of-range port is a programmer error — a FAULT, matching the
     * VM's 0..65535 validation: 0 is an EPHEMERAL bind the OS picks
     * (velo_cg_sock_port reads it back), admitted by BOTH backends
     * together so neither silently diverges from the other's fault. */
    if (velo__port < 0 || velo__port > 65535) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PORT_RANGE_LISTEN);
        return NULL;
    }
    int velo__fd = velo_ipc_listen_tcp((int)velo__port);
    if (velo__fd < 0) {
        *velo__orc = velo_ipc_listen_error(velo__fd, VELO_ERROR_SOCKET_LISTEN);
        return NULL;
    }
    return velo_cg_sock_mint(velo__pool, velo__fd, true, velo__err);
}
/* listen(host, port) / listen_shared(host, port) (@p velo__shared): bound
 * to @p velo__host's address only, "" = every interface. Faults in the VM's
 * order: the port, then the host's length. */
static inline struct velo_lang_socket *
velo_cg_listen_host(velo_lang_socket_pool_t *velo__pool, velo_cgstr *velo__host,
                    int64_t velo__port, bool velo__shared,
                    velo_error_code_t *velo__err, velo_error_code_t *velo__orc)
{
    if (velo__port < 0 || velo__port > 65535) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PORT_RANGE_LISTEN);
        return NULL;
    }
    char velo__buf[256];
    if (!velo_cg_sock_cstr(velo__host, velo__buf, sizeof velo__buf)) {
        VELO_CGSOCK_FAULT_NAMED(velo__err,
                                VELO_LANG_FAULT_SOCK_HOST_TOO_LONG_FMT,
                                velo__shared ? "listen_shared" : "listen");
        return NULL;
    }
    int velo__fd =
        velo__shared
            ? velo_ipc_listen_tcp_shared_host(velo__buf, (int)velo__port)
            : velo_ipc_listen_tcp_host(velo__buf, (int)velo__port);
    if (velo__fd < 0) {
        *velo__orc = velo_ipc_listen_error(velo__fd, VELO_ERROR_SOCKET_LISTEN);
        return NULL;
    }
    return velo_cg_sock_mint(velo__pool, velo__fd, true, velo__err);
}
/* A started child's descriptor as a Socket; subprocess_socket(). */
static inline struct velo_lang_socket *
velo_cg_subprocess_socket(velo_lang_socket_pool_t *velo__pool, int64_t velo__id,
                          int64_t velo__slot, velo_error_code_t *velo__err,
                          velo_error_code_t *velo__orc)
{
    int velo__fd = velo_subprocess_take(velo__id, velo__slot);
    if (velo__fd < 0) {
        *velo__orc = VELO_ERROR_SOCKET_CONNECT;
        return NULL;
    }
    return velo_cg_sock_mint(velo__pool, velo__fd, false, velo__err);
}
static inline struct velo_lang_socket *
velo_cg_listen_shared(velo_lang_socket_pool_t *velo__pool, int64_t velo__port,
                      velo_error_code_t *velo__err,
                      velo_error_code_t *velo__orc)
{
    if (velo__port < 0 || velo__port > 65535) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PORT_RANGE_LISTEN);
        return NULL;
    }
    int velo__fd = velo_ipc_listen_tcp_shared((int)velo__port);
    if (velo__fd < 0) {
        *velo__orc = velo_ipc_listen_error(velo__fd, VELO_ERROR_SOCKET_LISTEN);
        return NULL;
    }
    return velo_cg_sock_mint(velo__pool, velo__fd, true, velo__err);
}
/* Begin `connect(path)` / `connect(host, port)` (@p velo__tcp false for the
 * AF_UNIX form, whose @p velo__port is unused) as a pending Socket the emitted
 * park steps. Faults like the VM's SOCK_CONNECT, in its order: the port, then
 * the address, then the timeout (@p velo__timeout ms, read only when not
 * @p velo__none: a `timeout=None` or no keyword); a real failure comes from
 * the step as an IoError value. NULL with the latch set on a fault. */
static inline struct velo_lang_socket *
velo_cg_connect_begin(velo_lang_socket_pool_t *velo__pool,
                      velo_cgstr *velo__addr, bool velo__tcp,
                      int64_t velo__port, int64_t velo__timeout,
                      bool velo__none, velo_error_code_t *velo__err)
{
    if (velo__tcp && (velo__port < 1 || velo__port > 65535)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PORT_RANGE_CONNECT);
        return NULL;
    }
    char velo__buf[256];
    if (!velo_cg_sock_cstr(velo__addr, velo__buf, sizeof velo__buf)) {
        if (velo__tcp) {
            velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SOCK_HOST_TOO_LONG);
        } else {
            VELO_CGSOCK_FAULT_NAMED(
                velo__err, VELO_LANG_FAULT_SOCK_PATH_TOO_LONG_FMT, "connect");
        }
        return NULL;
    }
    if (!velo__none && !velo_lang_timeout_ok(velo__timeout)) {
        VELO_CGSOCK_FAULT_NAMED(velo__err, VELO_LANG_FAULT_IO_TIMEOUT_FMT,
                                "connect");
        return NULL;
    }
    struct velo_lang_socket *velo__s = velo_lang_socket_connect_begin(
        velo__pool, velo__buf, velo__tcp ? (int)velo__port : 0);
    if (velo__s == NULL) {
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_OUT_OF_MEMORY,
                                     VELO_LANG_FAULT_OOM);
    }
    return velo__s;
}

/* The absolute deadline of a `timeout=` of @p velo__timeout ms (0 polls); 0,
 * no deadline, for None (@p velo__none). */
static inline uint64_t
velo_cg_connect_deadline(int64_t velo__timeout, bool velo__none)
{
    return velo__none ? 0
                      : velo_lang_timeout_deadline_ns(false, velo__timeout,
                                                      velo_clock_now_ns());
}

/* One step of a pending connect, against @p velo__deadline. Ok-or-error code
 * through @p velo__code, valid unless the answer is VELO_CONNECT_WAIT. */
static inline velo_connect_step_t
velo_cg_connect_step(struct velo_lang_socket *velo__s, uint64_t velo__deadline,
                     velo_error_code_t *velo__code)
{
    velo_connect_step_t velo__st = velo_lang_socket_connect_step(velo__s);
    *velo__code = velo_lang_socket_connect_error(velo__st);
    if (velo__st == VELO_CONNECT_WAIT && velo__deadline != 0 &&
        velo_clock_now_ns() >= velo__deadline) {
        *velo__code = VELO_ERROR_SOCKET_CONNECT_TIMEOUT;
        return VELO_CONNECT_FAILED;
    }
    return velo__st;
}

/* The budget of a connect's next park in ms, 0 for none: what is left to
 * @p velo__deadline (0 = no deadline), at least 1, or the connect's own tick
 * when that is sooner. */
static inline uint32_t
velo_cg_connect_park_ms(const struct velo_lang_socket *velo__s,
                        uint64_t velo__deadline)
{
    uint32_t velo__tick = velo_connect_tick_ms(velo__s->connecting);
    if (velo__deadline == 0) {
        return velo__tick;
    }
    uint64_t velo__now = velo_clock_now_ns();
    uint64_t velo__rem =
        velo__deadline > velo__now ? velo__deadline - velo__now : 0;
    uint64_t velo__ms = (velo__rem + 999999ULL) / 1000000ULL;
    if (velo__ms == 0) {
        velo__ms = 1;
    }
    if (velo__tick != 0 && velo__tick < velo__ms) {
        return velo__tick;
    }
    return velo__ms > UINT32_MAX ? UINT32_MAX : (uint32_t)velo__ms;
}

/* The address a failed pending Socket dialled, as an arena str that outlives
 * the Socket. */
static inline velo_cgstr *
velo_cg_connect_path(velo_arena_t *velo__arena,
                     const struct velo_lang_socket *velo__s)
{
    size_t velo__n = strlen(velo__s->connect_addr);
    char *velo__b = velo_cgalloc(velo__arena, velo__n + 1);
    if (velo__b == NULL) {
        return NULL;
    }
    memcpy(velo__b, velo__s->connect_addr, velo__n + 1);
    return velo_cgstr_wrap(velo__arena, velo__b, (int64_t)velo__n);
}

/* @p velo__msg as ONE length-prefixed frame (the VELO_IPC_FRAME_HEADER_LEN
 * header, then its bytes), an arena str the framed write park (`sock_send`)
 * sends; the VM's framed SOCK_WRITE builds the same bytes. */
static inline velo_cgstr *
velo_cg_sock_frame(velo_arena_t *velo__arena, const velo_cgstr *velo__msg)
{
    int64_t velo__n = velo__msg != NULL ? velo__msg->velo__len : 0;
    char *velo__b = velo_cgalloc(
        velo__arena, (size_t)velo__n + VELO_IPC_FRAME_HEADER_LEN + 1);
    if (velo__b == NULL) {
        return NULL;
    }
    velo_ipc_encode_len((uint8_t *)velo__b, (uint32_t)velo__n);
    if (velo__n > 0) {
        memcpy(velo__b + VELO_IPC_FRAME_HEADER_LEN, velo__msg->velo__bytes,
               (size_t)velo__n);
    }
    velo__b[velo__n + VELO_IPC_FRAME_HEADER_LEN] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__b,
                           velo__n + VELO_IPC_FRAME_HEADER_LEN);
}

/* An accept's take, once the listener polled readable: a peer; or NULL
 * with *@p velo__code set to VELO_ERROR_SOCKET_ACCEPT when the process or the
 * system is out of descriptors or buffers (the `IoError` value), or to -1 when
 * the pending peer went away first (wait again). Any other failure faults
 * through
 * @p velo__err. The VM's SOCK_ACCEPT arm classifies the same way
 * (velo_ipc_accept_failure). */
static inline struct velo_lang_socket *
velo_cg_sock_accept_try(velo_lang_socket_pool_t *velo__pool,
                        struct velo_lang_socket *velo__s, int64_t *velo__code,
                        velo_error_code_t *velo__err)
{
    *velo__code = 0;
    int velo__conn = (velo__s != NULL && velo__s->fd >= 0)
                         ? velo_ipc_accept(velo__s->fd)
                         : -1;
    if (velo__conn < 0 && velo__s != NULL && velo__s->fd >= 0) {
        int velo__why = velo_ipc_accept_failure();
        if (velo__why == VELO_IPC_ACCEPT_EXHAUSTED) {
            *velo__code = (int64_t)VELO_ERROR_SOCKET_ACCEPT;
            return NULL;
        }
        if (velo__why == VELO_IPC_ACCEPT_PEER_GONE) {
            *velo__code = -1;
            return NULL;
        }
    }
    return velo_cg_sock_mint(velo__pool, velo__conn, false, velo__err);
}
static inline velo_cgstr *
velo_cg_sock_recv(velo_arena_t *velo__arena, struct velo_lang_socket *velo__s,
                  velo_error_code_t *velo__err)
{
    char velo__rbuf[VELO_IPC_FRAME_MAX];
    uint32_t velo__rlen = 0;
    int velo__frc = (velo__s != NULL && velo__s->fd >= 0)
                        ? velo_ipc_recv_frame(velo__s->fd, velo__rbuf,
                                              sizeof velo__rbuf, &velo__rlen)
                        : -1;
    if (velo__frc < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SOCK_RECV_FAILED);
        return NULL;
    }
    int64_t velo__n = velo__frc == 1 ? (int64_t)velo__rlen : 0;
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        /* Latched by velo_cgalloc; NULL is this helper's own failure spelling
         * (the recv error above returns it too), so no caller is surprised. */
        return NULL;
    }
    if (velo__n > 0) {
        memcpy(velo__buf, velo__rbuf, (size_t)velo__n);
    }
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}

/* Raw unframed read: the caller has already confirmed
 * the fd is readable (the emitted state machine polled + parked first,
 * exactly the contract velo_cg_sock_recv above documents) -- this helper
 * itself never waits. Fills up to @p velo__max bytes with whatever is
 * currently available (a partial read is NORMAL, not an error); an empty
 * result on a clean peer close (EOF) is SUCCESS. @p velo__err is the FAULT
 * channel (a non-positive @p velo__max is a programmer error, the same
 * posture sock_send's oversized-message check uses); @p velo__orc is the
 * EXPECTED channel (a real fd/peer failure) -- split exactly like
 * velo_cg_connect_tcp/velo_cg_listen_tcp above, so the per-program EU
 * wrapper (velo_cgsock_read_eu, codegen.c) can tell a fault from a checked
 * `IoError` value. The `velo__s == NULL || fd < 0` check is defensive: the
 * emitted state machine's own poll-and-park preamble already faults on
 * exactly that condition before this is ever called. */
static inline velo_cgstr *
velo_cg_sock_read_raw(velo_arena_t *velo__arena,
                      struct velo_lang_socket *velo__s, int64_t velo__max,
                      velo_error_code_t *velo__err,
                      velo_error_code_t *velo__orc)
{
    if (velo__max <= 0) {
        /* DEFENSIVE ONLY: the emitted park (codegen_async_net.c,
         * emit_async_socket_read_park_into) validates `max` at the call site
         * BEFORE it ever reaches velo_cgsock_read_eu, and faults there with
         * the VM's wording naming the builtin the program CALLED
         * (`sock_read` or `sock_read_bytes`). This ONE wrapper serves both
         * spellings, so it has no truthful name to put in a message and
         * deliberately says none (hard-coding "sock_read" would mis-name
         * the bytes spelling). */
        if (*velo__err == VELO_SUCCESS) {
            *velo__err = VELO_ERROR_LANG_RUNTIME;
        }
        return NULL;
    }
    if (velo__s == NULL || velo__s->fd < 0) {
        *velo__err = VELO_ERROR_LANG_RUNTIME;
        return NULL;
    }
    char *velo__rbuf = velo_cgalloc(velo__arena, (size_t)velo__max + 1);
    if (velo__rbuf == NULL) {
        /* Latched by velo_cgalloc; NULL is this helper's own failure
         * spelling, so no caller is surprised (mirrors velo_cg_sock_recv's
         * identical comment above). */
        return NULL;
    }
    uint32_t velo__rlen = 0;
    if (velo_ipc_read(velo__s->fd, velo__rbuf, (uint32_t)velo__max,
                      &velo__rlen) < 0) {
        *velo__orc = VELO_ERROR_SOCKET_READ;
        return NULL;
    }
    velo__rbuf[velo__rlen] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__rbuf, (int64_t)velo__rlen);
}

/* `sock_port(Socket) -> int`: the local TCP port of a bound or
 * connected socket, via the ONE shared velo_ipc_local_port -- how a program
 * learns which port `listen(0)` got. Infallible on the velo side: a NULL /
 * closed Socket or a getsockname failure is a programmer error, a FAULT
 * (the VM's nat_sock_port takes the identical posture), never an IoError.
 * Returns 0 for an AF_UNIX socket, like the VM. */
static inline int64_t
velo_cg_sock_port(struct velo_lang_socket *velo__s,
                  velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return 0;
    }
    if (velo__s == NULL || velo__s->fd < 0) {
        VELO_CGSOCK_FAULT_NAMED(velo__err, VELO_LANG_FAULT_SOCK_CLOSED_FMT,
                                "sock_port");
        return 0;
    }
    int velo__port = velo_ipc_local_port(velo__s->fd);
    if (velo__port < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SOCK_PORT_FAILED);
        return 0;
    }
    return (int64_t)velo__port;
}

/* `sock_peer(Socket) -> str`: the connected peer's numeric IP address text
 * through the ONE shared velo_ipc_peer_addr ("" for an AF_UNIX socket, a
 * listener, or a peer already reset away), as an arena str. A NULL / closed
 * Socket faults, as in velo_cg_sock_port. */
static inline velo_cgstr *
velo_cg_sock_peer(velo_arena_t *velo__arena, struct velo_lang_socket *velo__s,
                  velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    if (velo__s == NULL || velo__s->fd < 0) {
        VELO_CGSOCK_FAULT_NAMED(velo__err, VELO_LANG_FAULT_SOCK_CLOSED_FMT,
                                "sock_peer");
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    char velo__text[VELO_IPC_ADDR_TEXT_MAX];
    int velo__n =
        velo_ipc_peer_addr(velo__s->fd, velo__text, sizeof velo__text);
    if (velo__n < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SOCK_PEER_FAILED);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    velo_cgstr velo__alias = {velo__text, (int64_t)velo__n};
    return velo_cgstr_dup(velo__arena, &velo__alias);
}

/* `sock_shutdown_write(Socket) -> int`: shuts down the WRITE
 * side of a connected TCP socket (sends a FIN, leaves reads open) via the
 * ONE shared velo_ipc_shutdown_write -- the first half of the error-then-
 * close fix (drain, then close, are ordinary velo: sock_read + close). A
 * NULL / closed Socket is a programmer error -- a FAULT, matching
 * velo_cg_sock_port's own closed-Socket posture. The underlying shutdown()
 * syscall FAILING on an otherwise-open socket is deliberately NOT a fault,
 * unlike sock_port's getsockname: this call's one caller (the error-then-
 * close path) reaches it precisely when the PEER may already have misbehaved
 * (sent a reset, vanished) -- an ENOTCONN there is the ordinary shape that
 * takes, not a bug, and the caller drains-then-closes regardless of the
 * outcome. Returns 0 on success, -1 on a failed shutdown() (never an
 * IoError -- there is no continuation that would need to branch on it, only
 * observability). */
static inline int64_t
velo_cg_sock_shutdown_write(struct velo_lang_socket *velo__s,
                            velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return 0;
    }
    if (velo__s == NULL || velo__s->fd < 0) {
        VELO_CGSOCK_FAULT_NAMED(velo__err, VELO_LANG_FAULT_SOCK_CLOSED_FMT,
                                "sock_shutdown_write");
        return 0;
    }
    if (velo_ipc_shutdown_write(velo__s->fd) < 0) {
        return -1;
    }
    return 0;
}

/* `close(Socket)`: same shape and same fix as cgfile.h's velo_cg_close_file
 * — the call site inlines its argument, so a faulting selector
 * (`close(socks[i])`, `i` out of range) hands us a NULL default with the
 * latch already set. Check it before the core `velo_lang_socket_close`
 * (shared with the VM's native dispatch) ever dereferences it. Named
 * `velo_cg_sock_close` (noun-then-verb), matching this header's other
 * socket helpers (`velo_cg_sock_recv`/`_accept`/`_mint`/`_cstr`). */
static inline void
velo_cg_sock_close(struct velo_lang_socket *velo__s,
                   const velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    velo_lang_socket_close(velo__s);
}

#endif /* VELO_LANG_CGSOCK_H */
