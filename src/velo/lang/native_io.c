/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_io.c
 * @brief Native registry: files, sockets, stdin and the line builders.
 *
 * The `open` / `close` / `stdin` rows, the socket rows (listen,
 * send, write, port, shutdown) and the line / split / dict-key builders both
 * backends share.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/ipc.h"           /* velo_ipc_listen/send_frame */
#include "velo/lang/cgstr.h"    /* the string span core both backends call */
#include "velo/lang/dict.h"     /* velo_lang_dict->count (len) */
#include "velo/lang/faultmsg.h" /* every fixed fault wording */
#include "velo/lang/file.h"     /* velo_lang_file (open/close/read) */
#include "velo/lang/list.h"     /* velo_lang_list_len / _get (len, join) */
#include "velo/lang/native.h"   /* velo_lang_offload_ops_t */
#include "velo/lang/native_internal.h"
#include "velo/lang/socket.h" /* velo_lang_socket (listen/send) */
#include "velo/lang/string.h" /* bytes/len (print) + velo_lang_str_cmp (min/max) */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (the arg kinds) */
#include "velo/lang/utf8.h" /* char() validate + str(char) encode */
#include "velo/subprocess.h"

/* open(path[, mode[, perm]]): open a file, minting a File in the run's file
 * pool. The read itself is done by the IO_READ* opcodes (which can park). */
bool
nat_open(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    if (!nat_arg_is(ctx, 0, VELO_LT_STRING)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "open() requires a string path");
        return false;
    }
    if (ctx->files == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "file I/O is unavailable here");
        return false;
    }
    /* Optional mode (velo_lang_file_open_mode_parse) and, from the checker's
     * rewrite of `perm=`, the create permission. */
    velo_lang_open_mode_t mode = VELO_LANG_OPEN_READ;
    if (n >= 2) {
        /* `m` is only a valid string pointer once nat_arg_is confirms a str;
         * the `||` short-circuits so m->len is not read for a non-str arg. */
        struct velo_lang_string *m = a[1].as.str;
        mode = !nat_arg_is(ctx, 1, VELO_LT_STRING)
                   ? VELO_LANG_OPEN_BAD
                   : velo_lang_file_open_mode_parse(velo_lang_str_bytes(m),
                                                    velo_lang_str_len(m));
        if (mode == VELO_LANG_OPEN_BAD) {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            nat_fault_text(ctx, VELO_LANG_FAULT_FILE_OPEN_BAD_MODE);
            return false;
        }
    }
    int64_t perm = VELO_LANG_OPEN_PERM_DEFAULT;
    if (n == 3) {
        perm = nat_arg_is(ctx, 2, VELO_LT_INT) ? a[2].as.i : -1;
        if (perm < 0 || perm > VELO_LANG_OPEN_PERM_MAX) {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            nat_fault_text(ctx, VELO_LANG_FAULT_FILE_OPEN_BAD_PERM);
            return false;
        }
    }
    /* Copy the path to a NUL-terminated buffer (pool strings aren't). */
    struct velo_lang_string *p = a[0].as.str;
    char *path = malloc(velo_lang_str_len(p) + 1);
    if (path == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    memcpy(path, velo_lang_str_bytes(p), velo_lang_str_len(p));
    path[velo_lang_str_len(p)] = '\0';
    struct velo_lang_file *f = velo_lang_file_new(ctx->files);
    velo_error_code_t rc =
        f == NULL ? VELO_ERROR_OUT_OF_MEMORY
                  : velo_lang_file_open_as(f, path, mode, (int)perm);
    if (f == NULL || rc != VELO_SUCCESS) {
        ctx->error = rc;
        /* The open itself failing is the EXPECTED error (File ! IoError);
         * OOM stays a fault. */
        ctx->expected = f != NULL && rc != VELO_ERROR_OUT_OF_MEMORY;
        /* The expected path LOOPS (retry on IoError), so the failed
         * handle must not accumulate in the pool until teardown. */
        velo_lang_file_pool_drop(ctx->files, f);
        if (rc == VELO_ERROR_OUT_OF_MEMORY) {
            nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        } else {
            snprintf(ctx->msg, sizeof(ctx->msg), "cannot open '%s'", path);
        }
        free(path);
        return false;
    }
    free(path);
    *out = velo_lang_file_value(f);
    return true;
}

/* ------------- open at a FILE PARK SITE (docs/file-api-design.md 7.1) --- */

/* The VM's prepare: the one the C backend calls, over views of the values.
 * NULL faults as out of memory: the site rule (file_park_plan.c) admits only
 * a mode and a perm the checker read as literals, so the call refuses
 * neither here. */
static void *
nat_open_prepare(const velo_lang_value_t *a, size_t n)
{
    velo_cgstr path = {velo_lang_str_bytes(a[0].as.str),
                       (int64_t)velo_lang_str_len(a[0].as.str)};
    velo_cgstr mode = {"r", 1};
    if (n >= 2) {
        mode.velo__bytes = velo_lang_str_bytes(a[1].as.str);
        mode.velo__len = (int64_t)velo_lang_str_len(a[1].as.str);
    }
    int64_t perm = n == 3 ? a[2].as.i : VELO_LANG_OPEN_PERM_DEFAULT;
    velo_lang_fault_kind_t fault;
    return velo_lang_file_open_call_create(&path, &mode, perm, &fault);
}

/* The VM's finish: nat_open's answer from the job's call. */
static bool
nat_open_finish(velo_lang_native_ctx_t *ctx, void *octx, velo_lang_value_t *out)
{
    velo_lang_open_call_t *c = octx;
    if (ctx->files == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "file I/O is unavailable here");
        return false;
    }
    struct velo_lang_file *f = NULL;
    velo_error_code_t rc = velo_lang_file_open_take(c, ctx->files, &f);
    if (rc != VELO_SUCCESS) {
        ctx->error = rc;
        ctx->expected = rc != VELO_ERROR_OUT_OF_MEMORY;
        if (rc == VELO_ERROR_OUT_OF_MEMORY) {
            nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        } else {
            snprintf(ctx->msg, sizeof(ctx->msg), "cannot open '%s'", c->path);
        }
        return false;
    }
    *out = velo_lang_file_value(f);
    return true;
}

const velo_lang_offload_ops_t g_nat_open_offload = {
    .prepare = nat_open_prepare,
    .finish = nat_open_finish,
    .body = velo_lang_file_open_body,
    .free = velo_lang_file_open_free,
    .hold = NULL,
    .cprepare = "velo_cg_open_prepare",
    .cfinish = "velo_cgopen_finish_eu",
    .cbody = "velo_lang_file_open_body",
    .cfree = "velo_lang_file_open_free",
    .chold = NULL};

/* close(f): release the file's fd (idempotent); an unconsumed latched write
 * error faults, as velo_cg_close_file does natively. */
bool
nat_close(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    /* File vs Socket is the arg's STATIC type (de-box D): dispatch on the baked
     * arg kind, not the runtime tag. The checker admits only a File or a Socket
     * (and rejects an any-typed arg), so the baked kind is always one of them.
     */
    velo_lang_type_kind_t k0 = velo_lang_native_arg_kind(ctx, 0);
    if (k0 == VELO_LT_FILE) {
        if (velo_lang_file_close_faults(a[0].as.file)) {
            ctx->error = VELO_ERROR_FILE_WRITE;
            nat_fault_text(ctx, VELO_LANG_FAULT_FILE_WRITE_ERROR);
            return false;
        }
    } else if (k0 == VELO_LT_SOCKET) {
        velo_lang_socket_close(a[0].as.sock);
    } else {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "close() requires a File or Socket");
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* Duplicate a pool string into a NUL-terminated C string (pool strings aren't).
 * NULL on OOM (ctx error set). */
static char *
nat_dup_cstr(velo_lang_native_ctx_t *ctx, const struct velo_lang_string *s)
{
    char *p = malloc(velo_lang_str_len(s) + 1);
    if (p == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return NULL;
    }
    memcpy(p, velo_lang_str_bytes(s), velo_lang_str_len(s));
    p[velo_lang_str_len(s)] = '\0';
    return p;
}

/* Wrap an already-opened socket @p fd in a Socket value (@p fd < 0 is a
 * failure of @p what, reported as @p failcode — the EXPECTED half of
 * `Socket ! IoError`: an absent/refusing peer or an unusable bind address
 * is a condition of the outside world). Closes the fd on OOM (a fault). */
static bool
nat_mint_socket(velo_lang_native_ctx_t *ctx, int fd, bool listener,
                const char *what, velo_error_code_t failcode,
                velo_lang_value_t *out)
{
    if (fd < 0) {
        /* A --file-root policy refusal arrives as the distinct
         * VELO_IPC_DENIED sentinel; report it as FILE_DENIED with a clear
         * message so a program can tell "your sandbox forbids this path"
         * apart from an ordinary bind()/connect() OS failure (the file arm
         * threads the same distinction). */
        if (fd == VELO_IPC_DENIED) {
            ctx->error = VELO_ERROR_FILE_DENIED;
            ctx->expected = true;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "%s: path refused by --file-root", what);
            return false;
        }
        ctx->error = velo_ipc_listen_error(fd, failcode);
        ctx->expected = true;
        snprintf(ctx->msg, sizeof(ctx->msg), "%s failed", what);
        return false;
    }
    struct velo_lang_socket *s =
        velo_lang_socket_new(ctx->sockets, fd, listener);
    if (s == NULL) {
        velo_ipc_close(fd);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    *out = velo_lang_socket_value(s);
    return true;
}

/* listen(host, port) / listen_shared(host, port) (@p shared): bound to
 * @p a[0]'s address only, "" = every interface. Faults in the port-then-host
 * order the native shims use. */
static bool
nat_listen_host(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                bool shared, velo_lang_value_t *out)
{
    const char *what = shared ? "listen_shared" : "listen";
    if (a[1].as.i < 0 || a[1].as.i > 65535) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_PORT_RANGE_LISTEN);
        return false;
    }
    if (velo_lang_str_len(a[0].as.str) >= 256) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 VELO_LANG_FAULT_SOCK_HOST_TOO_LONG_FMT, (int)strlen(what),
                 what);
        return false;
    }
    char *host = nat_dup_cstr(ctx, a[0].as.str);
    if (host == NULL) {
        return false;
    }
    int fd = shared ? velo_ipc_listen_tcp_shared_host(host, (int)a[1].as.i)
                    : velo_ipc_listen_tcp_host(host, (int)a[1].as.i);
    free(host);
    return nat_mint_socket(ctx, fd, true, what, VELO_ERROR_SOCKET_LISTEN, out);
}

/* listen(path) [AF_UNIX] / listen(port) / listen(host, port) [TCP]. */
bool
nat_listen(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    if (ctx->sockets == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sockets are unavailable here");
        return false;
    }
    if (n == 2) {
        return nat_listen_host(ctx, a, false, out);
    }
    int fd;
    /* TCP-port (int) vs AF_UNIX-path (str) is the arg's STATIC type (de-box D):
     * dispatch on the baked arg kind, not the runtime tag. The checker admits
     * only int or str (and rejects an any-typed arg), so the baked kind is
     * always one of them. */
    velo_lang_type_kind_t k0 = velo_lang_native_arg_kind(ctx, 0);
    if (k0 == VELO_LT_INT) { /* TCP: port */
        /* 0 = an EPHEMERAL port the OS picks (read it back with
         * sock_port). connect() keeps 1..65535: there is nothing to
         * connect TO at port 0. */
        if (a[0].as.i < 0 || a[0].as.i > 65535) {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            nat_fault_text(ctx, VELO_LANG_FAULT_PORT_RANGE_LISTEN);
            return false;
        }
        fd = velo_ipc_listen_tcp((int)a[0].as.i);
    } else if (k0 == VELO_LT_STRING) { /* AF_UNIX: path */
        if (velo_lang_str_len(a[0].as.str) >= 256) {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     VELO_LANG_FAULT_SOCK_PATH_TOO_LONG_FMT, 6, "listen");
            return false;
        }
        char *path = nat_dup_cstr(ctx, a[0].as.str);
        if (path == NULL) {
            return false;
        }
        /* _rooted: honours --file-root. The TCP
         * form above is network, not filesystem, and stays unrestricted. */
        fd = velo_ipc_listen_rooted(path);
        free(path);
    } else {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "listen() requires a path (str) or a port (int)");
        return false;
    }
    return nat_mint_socket(ctx, fd, true, "listen", VELO_ERROR_SOCKET_LISTEN,
                           out);
}

/* listen_shared(port) / listen_shared(host, port): one member of a
 * SO_REUSEPORT group. */
bool
nat_listen_shared(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    if (ctx->sockets == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sockets are unavailable here");
        return false;
    }
    if (n == 2) {
        return nat_listen_host(ctx, a, true, out);
    }
    if (a[0].as.i < 0 || a[0].as.i > 65535) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_PORT_RANGE_LISTEN);
        return false;
    }
    return nat_mint_socket(ctx, velo_ipc_listen_tcp_shared((int)a[0].as.i),
                           true, "listen_shared", VELO_ERROR_SOCKET_LISTEN,
                           out);
}

/* subprocess_socket(id, slot): a started child's descriptor as a Socket. */
bool
nat_subprocess_socket(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    if (ctx->sockets == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sockets are unavailable here");
        return false;
    }
    return nat_mint_socket(ctx, velo_subprocess_take(a[0].as.i, a[1].as.i),
                           false, "subprocess_socket",
                           VELO_ERROR_SOCKET_CONNECT, out);
}

/* sock_send(s, msg): send one length-prefixed message frame. The registry
 * body only: every program call is the framed VELO_OP_SOCK_WRITE, which
 * parks. */
bool
nat_sock_send(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SOCKET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sock_send() requires a Socket");
        return false;
    }
    if (!nat_arg_is(ctx, 1, VELO_LT_STRING)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "sock_send() requires a string message");
        return false;
    }
    struct velo_lang_socket *s = a[0].as.sock;
    struct velo_lang_string *m = a[1].as.str;
    if (velo_lang_str_len(m) > VELO_IPC_FRAME_MAX) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 VELO_LANG_FAULT_SOCK_SEND_TOO_LONG_FMT, VELO_IPC_FRAME_MAX);
        return false;
    }
    if (s->fd < 0 || velo_ipc_send_frame(s->fd, velo_lang_str_bytes(m),
                                         (uint32_t)velo_lang_str_len(m)) != 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_SOCK_SEND_FAILED);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* sock_write(s, data): write raw unframed bytes -- no length prefix, no
 * VELO_IPC_FRAME_MAX ceiling (contrast sock_send above, which frames and
 * caps). The registry body only: every program call parks through
 * VELO_OP_SOCK_WRITE. Unlike
 * sock_send/sock_recv/accept (whose failures always fault,
 * docs/lang/error-model.md), a genuine send failure here is the EXPECTED
 * half of `int ! IoError` -- ctx->expected marks it so the VM/native
 * caller builds the error VALUE instead of faulting the task. A closed
 * Socket (fd < 0) still faults, matching sock_send's own argument-validity
 * precedent -- it is a programmer bug (using an already-closed socket), not
 * a peer condition. */
static bool
nat_sock_write_as(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  velo_lang_value_t *out, const char *who)
{
    if (!nat_arg_is(ctx, 0, VELO_LT_SOCKET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "%s() requires a Socket", who);
        return false;
    }
    /* A `bytes` is the same runtime object: this
     * one body is BOTH the `sock_write` and the `sock_write_bytes` registry
     * row, and the (bytes, len) write below never looks at a NUL. The
     * checker keeps a str out of the bytes row and vice versa; this kind
     * test is a backstop only. */
    if (!nat_arg_is(ctx, 1, VELO_LT_STRING) &&
        !nat_arg_is(ctx, 1, VELO_LT_BYTES)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "%s() requires a str or bytes message", who);
        return false;
    }
    struct velo_lang_socket *s = a[0].as.sock;
    struct velo_lang_string *m = a[1].as.str;
    if (s->fd < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), VELO_LANG_FAULT_SOCK_CLOSED_FMT,
                 (int)strlen(who), who);
        return false;
    }
    uint32_t wlen = 0;
    if (velo_ipc_write(s->fd, velo_lang_str_bytes(m),
                       (uint32_t)velo_lang_str_len(m), &wlen) < 0) {
        ctx->error = velo_ipc_write_failure();
        ctx->expected = true;
        snprintf(ctx->msg, sizeof(ctx->msg), "%s() failed", who);
        return false;
    }
    *out = velo_lang_int((int64_t)wlen);
    return true;
}

bool
nat_sock_write(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_sock_write_as(ctx, a, out, "sock_write");
}

/* The `sock_write_bytes` row: the same body, so every fault
 * names the function the program actually called (review nit). */
bool
nat_sock_write_bytes(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_sock_write_as(ctx, a, out, "sock_write_bytes");
}

/* sock_port(s) -> int: the local TCP port `s` is bound to or
 * connected from -- the way a program learns which port `listen(0)` (an
 * ephemeral bind) actually got, to hand it to a peer. 0 for an AF_UNIX
 * socket. A closed Socket or a getsockname failure is a programmer error --
 * a FAULT, the same posture sock_write takes for a closed Socket -- never an
 * IoError: an open socket always has a local address. */
bool
nat_sock_port(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SOCKET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sock_port() requires a Socket");
        return false;
    }
    struct velo_lang_socket *s = a[0].as.sock;
    if (s->fd < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), VELO_LANG_FAULT_SOCK_CLOSED_FMT, 9,
                 "sock_port");
        return false;
    }
    int port = velo_ipc_local_port(s->fd);
    if (port < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_SOCK_PORT_FAILED);
        return false;
    }
    *out = velo_lang_int((int64_t)port);
    return true;
}

/* sock_peer(s) -> str: the connected peer's numeric IP address text through
 * the ONE shared velo_ipc_peer_addr ("" for no IP peer); a closed Socket
 * faults, as in sock_port. */
bool
nat_sock_peer(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SOCKET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "sock_peer() requires a Socket");
        return false;
    }
    struct velo_lang_socket *s = a[0].as.sock;
    if (s->fd < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), VELO_LANG_FAULT_SOCK_CLOSED_FMT, 9,
                 "sock_peer");
        return false;
    }
    char text[VELO_IPC_ADDR_TEXT_MAX];
    int len = velo_ipc_peer_addr(s->fd, text, sizeof text);
    if (len < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_SOCK_PEER_FAILED);
        return false;
    }
    struct velo_lang_string *str = nat_str_dup(ctx, text, (size_t)len);
    if (str == NULL) {
        return false;
    }
    *out = velo_lang_string_value(str);
    return true;
}

/* sock_shutdown_write(s) -> int: shuts down the WRITE side of a
 * connected TCP socket (sends a FIN, leaves reads open) -- the first half of
 * the error-then-close fix (drain the peer's remaining bytes with ordinary
 * sock_read, then close), so a subsequent close() does not hand Linux
 * unread data to answer with an RST instead of a clean FIN. A closed
 * Socket is a programmer error and FAULTS, matching sock_port's own
 * closed-Socket posture; the underlying shutdown() syscall itself FAILING
 * is deliberately NOT a fault (see cgsock.h's velo_cg_sock_shutdown_write,
 * the C backend's identical posture) -- this call's one caller reaches it
 * exactly when the peer may already have misbehaved, so the ordinary
 * ENOTCONN shape that takes is not a bug. */
bool
nat_sock_shutdown_write(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_SOCKET)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "sock_shutdown_write() requires a Socket");
        return false;
    }
    struct velo_lang_socket *s = a[0].as.sock;
    if (s->fd < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), VELO_LANG_FAULT_SOCK_CLOSED_FMT,
                 19, "sock_shutdown_write");
        return false;
    }
    *out = velo_lang_int(velo_ipc_shutdown_write(s->fd) < 0 ? -1 : 0);
    return true;
}

/* The File over the task's @p slot (velo_lang_file_slot: one per slot). */
static bool
nat_slot_file(velo_lang_native_ctx_t *ctx, velo_stdio_slot_t slot,
              velo_lang_value_t *out)
{
    velo_error_code_t rc = VELO_ERROR_OUT_OF_MEMORY;
    struct velo_lang_file *f =
        ctx->files != NULL ? velo_lang_file_slot(ctx->files, slot, &rc) : NULL;
    if (f == NULL) {
        ctx->error = rc;
        nat_fault_text(ctx, rc == VELO_ERROR_OUT_OF_MEMORY
                                ? VELO_LANG_FAULT_OOM
                                : VELO_LANG_FAULT_STDIO_UNAVAILABLE);
        return false;
    }
    *out = velo_lang_file_value(f);
    return true;
}

/* stdin(): a File over the task's standard input slot; by default fd 0, made
 * non-blocking. */
bool
nat_stdin(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    if (ctx->files == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "file I/O is unavailable here");
        return false;
    }
    return nat_slot_file(ctx, VELO_STDIO_IN, out);
}

bool
nat_stdout(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    return nat_slot_file(ctx, VELO_STDIO_OUT, out);
}

bool
nat_stderr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    return nat_slot_file(ctx, VELO_STDIO_ERR, out);
}

static bool
nat_set_slot(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
             velo_stdio_slot_t slot, velo_lang_value_t *out)
{
    velo_error_code_t err = velo_lang_file_set_slot(a[0].as.file, slot);
    if (err != VELO_SUCCESS) {
        ctx->error =
            err == VELO_ERROR_FILE_OPEN ? VELO_ERROR_LANG_RUNTIME : err;
        nat_fault_text(
            ctx, err == VELO_ERROR_OUT_OF_MEMORY ? VELO_LANG_FAULT_OOM
                 : err == VELO_ERROR_FILE_OPEN
                     ? VELO_LANG_FAULT_STDIO_UNAVAILABLE
                 : slot == VELO_STDIO_IN ? VELO_LANG_FAULT_STDIO_NOT_READABLE
                                         : VELO_LANG_FAULT_STDIO_NOT_WRITABLE);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

bool
nat_set_stdin(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)n;
    return nat_set_slot(ctx, a, VELO_STDIO_IN, out);
}

bool
nat_set_stdout(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_slot(ctx, a, VELO_STDIO_OUT, out);
}

bool
nat_set_stderr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return nat_set_slot(ctx, a, VELO_STDIO_ERR, out);
}

/* pipe(): the reading end; pipe_writer(r) takes the writing end. */
bool
nat_pipe(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    struct velo_lang_file *f =
        ctx->files != NULL ? velo_lang_file_new(ctx->files) : NULL;
    if (f == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    if (velo_lang_file_pipe(f) != VELO_SUCCESS) {
        velo_lang_file_pool_drop(ctx->files, f);
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_PIPE_UNAVAILABLE);
        return false;
    }
    *out = velo_lang_file_value(f);
    return true;
}

bool
nat_pipe_writer(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)n;
    struct velo_lang_file *w =
        ctx->files != NULL ? velo_lang_file_new(ctx->files) : NULL;
    if (w == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    if (!velo_lang_file_pipe_writer(a[0].as.file, w)) {
        velo_lang_file_pool_drop(ctx->files, w);
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_NOT_A_PIPE);
        return false;
    }
    *out = velo_lang_file_value(w);
    return true;
}

struct velo_lang_list *
velo_lang_build_lines(velo_lang_list_pool_t *lp, velo_lang_string_pool_t *sp,
                      const char *base, size_t len)
{
    /* Count lines: one per '\n', plus a final line if the tail has no newline
     * (so a file ending in '\n' does NOT yield a trailing empty line). */
    size_t count = 0;
    size_t last = 0;
    for (size_t i = 0; i < len; i++) {
        if (base[i] == '\n') {
            count++;
            last = i + 1;
        }
    }
    if (last < len) {
        count++;
    }
    struct velo_lang_list *list = velo_lang_list_new(lp, count, VELO_LT_STRING);
    if (list == NULL) {
        return NULL;
    }
    size_t idx = 0;
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (base[i] == '\n') {
            struct velo_lang_string *s = velo_lang_string_new(
                sp, base + start,
                velo_lang_file_line_len(base + start, i - start));
            if (s == NULL) {
                return NULL;
            }
            velo_lang_list_set(list, idx++, velo_lang_string_value(s));
            start = i + 1;
        }
    }
    if (start < len) {
        struct velo_lang_string *s =
            velo_lang_string_new(sp, base + start, len - start);
        if (s == NULL) {
            return NULL;
        }
        velo_lang_list_set(list, idx++, velo_lang_string_value(s));
    }
    return list;
}

/* One step of split_n's scan (forward, or right to left for @p rev): the
 * span core's scanners, the ones velo_cg_split_n runs. */
static bool
split_step(const char *base, size_t len, const char *sep, size_t sep_len,
           int64_t limit, bool rev, int64_t *pos, int64_t *used, int64_t *lo,
           int64_t *hi)
{
    return rev ? velo_cgstr_span_rsplit_next(base, sep, (int64_t)sep_len, limit,
                                             pos, used, lo, hi)
               : velo_cgstr_span_split_next_n(base, (int64_t)len, sep,
                                              (int64_t)sep_len, limit, pos,
                                              used, lo, hi);
}

struct velo_lang_list *
velo_lang_build_split_n(velo_lang_list_pool_t *lp, velo_lang_string_pool_t *sp,
                        const char *base, size_t len, const char *sep,
                        size_t sep_len, int64_t limit, bool rev, bool *bad_sep)
{
    *bad_sep = false;
    if (sep_len == 0) {
        *bad_sep = true;
        return NULL;
    }
    /* One pass counts the pieces so the list is sized exactly (mirroring
     * velo_lang_build_lines above), a second mints them (right to left into
     * the list's tail for an rsplit). */
    int64_t pos = rev ? (int64_t)len : 0;
    int64_t used = 0;
    int64_t lo = 0;
    int64_t hi = 0;
    size_t count = 0;
    while (split_step(base, len, sep, sep_len, limit, rev, &pos, &used, &lo,
                      &hi)) {
        count++;
    }
    struct velo_lang_list *list = velo_lang_list_new(lp, count, VELO_LT_STRING);
    if (list == NULL) {
        return NULL;
    }
    size_t idx = rev ? count : 0;
    pos = rev ? (int64_t)len : 0;
    used = 0;
    while (split_step(base, len, sep, sep_len, limit, rev, &pos, &used, &lo,
                      &hi)) {
        struct velo_lang_string *s =
            velo_lang_string_new(sp, base + lo, (size_t)(hi - lo));
        if (s == NULL) {
            return NULL;
        }
        velo_lang_list_set(list, rev ? --idx : idx++,
                           velo_lang_string_value(s));
    }
    return list;
}

struct velo_lang_list *
velo_lang_build_splitlines(velo_lang_list_pool_t *lp,
                           velo_lang_string_pool_t *sp, const char *base,
                           size_t len)
{
    /* The span core's line scanner (cgstr.h), the one velo_cg_splitlines
     * runs: \n and \r\n each end one line, a lone \r also ends one, a
     * non-empty unterminated tail is a final line (no trailing empty line).
     * One pass counts so the list is sized exactly, a second mints. */
    int64_t pos = 0;
    int64_t lo = 0;
    int64_t hi = 0;
    size_t count = 0;
    while (velo_cgstr_span_line_next(base, (int64_t)len, &pos, &lo, &hi)) {
        count++;
    }
    struct velo_lang_list *list = velo_lang_list_new(lp, count, VELO_LT_STRING);
    if (list == NULL) {
        return NULL;
    }
    size_t idx = 0;
    pos = 0;
    while (velo_cgstr_span_line_next(base, (int64_t)len, &pos, &lo, &hi)) {
        struct velo_lang_string *s =
            velo_lang_string_new(sp, base + lo, (size_t)(hi - lo));
        if (s == NULL) {
            return NULL;
        }
        velo_lang_list_set(list, idx++, velo_lang_string_value(s));
    }
    return list;
}

struct velo_lang_list *
velo_lang_build_chars(velo_lang_list_pool_t *lp, const char *base, size_t len,
                      bool *bad_utf8)
{
    *bad_utf8 = false;
    /* Validate + count first (velo_utf8_count returns -1 on a malformed
     * sequence), so the list is sized exactly and the decode loop below cannot
     * fault. A char is int-represented, so each item is a plain int value; the
     * static type List[char] drives str()/comparison at the element level. */
    int64_t count = velo_utf8_count(base, len);
    if (count < 0) {
        *bad_utf8 = true;
        return NULL;
    }
    struct velo_lang_list *list =
        velo_lang_list_new(lp, (size_t)count, VELO_LT_CHAR);
    if (list == NULL) {
        return NULL;
    }
    size_t pos = 0;
    size_t idx = 0;
    while (pos < len) {
        int64_t cp;
        int adv = velo_utf8_decode(base, len, pos, &cp);
        velo_lang_list_set(list, idx++, velo_lang_int(cp));
        pos += (size_t)adv;
    }
    return list;
}

struct velo_lang_list *
velo_lang_build_dict_keys(velo_lang_list_pool_t *lp,
                          const struct velo_lang_dict *d)
{
    /* d.keys() -> List[K] in insertion order: a shallow copy of each entry's
     * key value (matching the codegen slot copy and the slice element copy). */
    struct velo_lang_list *list =
        velo_lang_list_new(lp, velo_lang_dict_count(d), d->key_kind);
    if (list == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < velo_lang_dict_count(d); i++) {
        if (d->key_kind == VELO_LT_OPTIONAL) {
            /* a `T | None` key's slot is its cell (0 = None): into the
             * list's own cell */
            velo_lang_list_set_cell(
                list, i, velo_lang_cell_load(d->keys.velo__items[i]));
        } else {
            velo_lang_list_set(list, i, velo_lang_dict_key_at(d, i));
        }
    }
    return list;
}

struct velo_lang_list *
velo_lang_build_dict_values(velo_lang_list_pool_t *lp,
                            const struct velo_lang_dict *d)
{
    /* d.values() -> List[V] in insertion order (a shallow value copy). */
    struct velo_lang_list *list =
        velo_lang_list_new(lp, velo_lang_dict_count(d), d->value_kind);
    if (list == NULL) {
        return NULL;
    }
    bool cell = velo_lang_slot_is_cell(d->value_kind);
    for (size_t i = 0; i < velo_lang_dict_count(d); i++) {
        if (cell) {
            velo_lang_list_set_cell(list, i,
                                    velo_lang_dict_value_cell_at(d, i));
        } else {
            velo_lang_list_set(list, i, velo_lang_dict_value_at(d, i));
        }
    }
    return list;
}
