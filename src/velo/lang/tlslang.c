/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/tlslang.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "velo/ipc.h" /* velo_ipc_poll_in_or_invalid */
#include "velo/lang/socket.h"

/* The bounded copy both begins need: neither backend's `str` is
 * NUL-terminated and OpenSSL's SNI / verification names are C strings.
 *
 * DELIBERATELY WIDER THAN velo/tls.h's OWN 256-byte cap, so the SHIM stays the
 * one place that judges a name's length: a name between 256 and this bound is
 * copied faithfully and refused by `velo_tls_connect_begin` with its own
 * "hostname too long", rather than being refused here with a message about
 * something else. A name longer than this is refused as an unusable one — what
 * is never acceptable is TRUNCATING it, since a truncated name that happens to
 * match a wildcard certificate is a verification bypass. */
#define TLSLANG_HOST_MAX 1024

/* The pool's tls_kept_hook (socket.h), reached through a pointer for the
 * same reason as the Socket's below. */
static void
tlslang_kept_hook(velo_lang_socket_pool_t *pool, velo_lang_socket_pool_t *to,
                  bool release)
{
    if (to != NULL) {
        to->tls_kept_hook = tlslang_kept_hook;
        velo_tls_conn_list_move(&pool->tls_kept, &to->tls_kept);
    } else if (release) {
        velo_tls_conn_list_free(&pool->tls_kept);
    } else {
        velo_tls_conn_list_detach(&pool->tls_kept);
    }
}

/* The Socket's tls_hook (socket.h): reached through a pointer so socket.c
 * links no TLS shim. */
static void
tlslang_socket_hook(struct velo_lang_socket *s, velo_lang_socket_tls_event_t ev,
                    velo_lang_socket_pool_t *keeper)
{
    switch (ev) {
    case VELO_LANG_SOCKET_TLS_RELEASE:
        velo_tls_conn_list_free(&s->tls_sessions);
        break;
    case VELO_LANG_SOCKET_TLS_FD_CLOSING:
        velo_tls_conn_list_forget_fd(s->tls_sessions);
        break;
    case VELO_LANG_SOCKET_TLS_KEEP:
        assert(keeper != NULL && "KEEP names the spawner's pool");
        velo_tls_conn_list_forget_fd(s->tls_sessions);
        keeper->tls_kept_hook = tlslang_kept_hook;
        velo_tls_conn_list_move(&s->tls_sessions, &keeper->tls_kept);
        break;
    }
}

/* a minted session is OWNED by the Socket it rides -- linked on
 * its list, so the Socket's pool frees it at the owning task's teardown
 * (fault, cancel or return) unless `close_conn` freed it first; a spawn that
 * moves the Socket away hands it to the spawner's pool
 * (velo_lang_socket_spawn_move), which frees it at the spawner's teardown
 * instead. The ONE attach point both backends reach (the VM's TLS_STEP
 * opcode and the C backend's emitted begin both call the two begins below).
 */
static velo_tls_conn_t *
tlslang_adopt(struct velo_lang_socket *s, velo_tls_conn_t *c)
{
    if (c != NULL) {
        s->tls_hook = tlslang_socket_hook;
        velo_tls_conn_link(&s->tls_sessions, c);
    }
    return c;
}

velo_tls_conn_t *
velo_tlslang_accept_begin(velo_tls_ctx_t *ctx, struct velo_lang_socket *s)
{
    if (ctx == NULL || s == NULL || s->fd < 0) {
        /* The shim reports its own failures into a thread-local string, and
         * these two velo-side refusals go to the SAME place -- there is one
         * channel a caller reads (`tls.error_string()`), so passing the
         * refusal THROUGH the shim costs nothing and keeps the wording in one
         * file ("accept: no context or no socket"). */
        return velo_tls_accept_begin(NULL, -1);
    }
    return tlslang_adopt(s, velo_tls_accept_begin(ctx, s->fd));
}

velo_tls_conn_t *
velo_tlslang_connect_begin(velo_tls_ctx_t *ctx, struct velo_lang_socket *s,
                           const char *host, size_t hostlen)
{
    char buf[TLSLANG_HOST_MAX];
    if (host == NULL || hostlen >= sizeof buf) {
        /* The empty name is the shim's own refusal ("a hostname to verify is
         * required"), which is the honest reading of both: velo handed no
         * usable name. */
        return velo_tls_connect_begin(ctx, -1, "");
    }
    if (ctx == NULL || s == NULL || s->fd < 0) {
        /* "x" is a placeholder, never a real hostname: it exists only to be
         * NON-EMPTY, so velo_tls_connect_begin's own empty-hostname check
         * does not fire first and mask the ctx/fd refusal below it
         * (tls_conn_new's "no context or no socket") with a misleading
         * "hostname required" instead. It relies on that ordering -- ctx/fd
         * NULL here means tls_conn_new returns NULL before "x" is ever
         * copied or otherwise used. */
        return velo_tls_connect_begin(NULL, -1, "x");
    }
    for (size_t i = 0; i < hostlen; i++) {
        buf[i] = host[i];
    }
    buf[hostlen] = '\0';
    return tlslang_adopt(s, velo_tls_connect_begin(ctx, s->fd, buf));
}

bool
velo_tlslang_select_ready(const velo_tls_conn_t *c, int *park_fd)
{
    if (velo_tls_conn_pending(c)) {
        return true; /* bytes in hand: the fd may never fire for them */
    }
    int fd = velo_tls_conn_fd(c);
    if (fd < 0 || velo_ipc_poll_in_or_invalid(fd, 0) != 0) {
        return true; /* readable, hung up, in error, or no fd at all */
    }
    if (park_fd != NULL) {
        *park_fd = fd;
    }
    return false;
}
