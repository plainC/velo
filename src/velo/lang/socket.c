/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file socket.c
 * @brief domain.velo Socket value over the AF_UNIX IPC transport (socket.h).
 */

#include "velo/lang/socket.h"

#include <stdlib.h>
#include <string.h>

#include "velo/future.h"
#include "velo/ipc.h"   /* velo_ipc_close */
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

struct velo_lang_socket *
velo_lang_socket_new(velo_lang_socket_pool_t *pool, int fd, bool is_listener)
{
    struct velo_lang_socket *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    s->fd = fd;
    s->is_listener = is_listener;
    s->owner = pool;
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        struct velo_lang_socket **grown = (struct velo_lang_socket **)realloc(
            (void *)pool->items, newcap * sizeof(struct velo_lang_socket *));
        if (grown == NULL) {
            free(s);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = s;
    return s;
}

struct velo_lang_socket *
velo_lang_socket_connect_begin(velo_lang_socket_pool_t *pool, const char *addr,
                               int port)
{
    struct velo_lang_socket *s = velo_lang_socket_new(pool, -1, false);
    if (s == NULL) {
        return NULL;
    }
    size_t len = strlen(addr) + 1;
    s->connect_addr = malloc(len);
    if (s->connect_addr != NULL) {
        memcpy(s->connect_addr, addr, len);
        s->connecting = port != 0 ? velo_connect_create_tcp(addr, port)
                                  : velo_connect_create_unix(addr);
    }
    if (s->connecting == NULL) {
        velo_lang_socket_pool_drop(pool, s);
        return NULL;
    }
    return s;
}

velo_connect_step_t
velo_lang_socket_connect_step(struct velo_lang_socket *s)
{
    velo_connect_step_t step = velo_connect_step(s->connecting);
    if (step == VELO_CONNECT_DONE) {
        s->fd = velo_connect_take_fd(s->connecting);
        if (s->fd < 0) {
            return VELO_CONNECT_FAILED;
        }
        velo_connect_destroy(s->connecting);
        s->connecting = NULL;
        free(s->connect_addr);
        s->connect_addr = NULL;
    }
    return step;
}

velo_error_code_t
velo_lang_socket_connect_error(velo_connect_step_t step)
{
    switch (step) {
    case VELO_CONNECT_DONE:
        return VELO_SUCCESS;
    case VELO_CONNECT_DENIED:
        return VELO_ERROR_FILE_DENIED;
    case VELO_CONNECT_SIMULATED:
        return VELO_ERROR_FILE_SIMULATED;
    case VELO_CONNECT_BUSY:
        return VELO_ERROR_SOCKET_RESOLVER_BUSY;
    default:
        return VELO_ERROR_SOCKET_CONNECT;
    }
}

void
velo_lang_socket_pool_drop(velo_lang_socket_pool_t *pool,
                           struct velo_lang_socket *s)
{
    velo_lang_socket_close(s);
    free(s->connect_addr);
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i] == s) {
            pool->items[i] = pool->items[--pool->count];
            break;
        }
    }
    free(s);
}

void
velo_lang_socket_close(struct velo_lang_socket *s)
{
    if (s->closed) {
        return;
    }
    s->closed = true;
    velo_connect_destroy(s->connecting);
    s->connecting = NULL;
    if (s->tls_sessions != NULL && s->tls_hook != NULL) {
        s->tls_hook(s, VELO_LANG_SOCKET_TLS_FD_CLOSING, NULL);
    }
    if (s->fd >= 0) {
        velo_ipc_close(s->fd);
    }
    s->fd = -1;
}

void
velo_lang_socket_pool_free(velo_lang_socket_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    for (size_t i = 0; i < pool->count; i++) {
        struct velo_lang_socket *s = pool->items[i];
        if (s->tls_sessions != NULL && s->tls_hook != NULL) {
            /* a session nobody closed -- a task that faulted
             * past its `defer: close_conn(c)` -- dies with the Socket it
             * rides, BEFORE the fd closes under it. */
            s->tls_hook(s, VELO_LANG_SOCKET_TLS_RELEASE, NULL);
        }
        velo_lang_socket_close(s);
        free(s->connect_addr);
        free(pool->items[i]);
    }
    if (pool->tls_kept != NULL && pool->tls_kept_hook != NULL) {
        pool->tls_kept_hook(pool, NULL, true);
    }
    free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}

void
velo_lang_socket_pool_abandon_kept(velo_lang_socket_pool_t *pool)
{
    if (pool != NULL && pool->tls_kept != NULL && pool->tls_kept_hook != NULL) {
        pool->tls_kept_hook(pool, NULL, false);
    }
}

bool
velo_lang_socket_pool_move(velo_lang_socket_pool_t *from,
                           velo_lang_socket_pool_t *to,
                           struct velo_lang_socket *s)
{
    /* Grow `to` FIRST, before touching `from` — a failure here must leave
     * both pools exactly as they were (velo_lang_socket_new's own OOM
     * posture), never a socket that belongs to neither. */
    if (to->count == to->cap) {
        size_t newcap = to->cap == 0 ? 8 : to->cap * 2;
        struct velo_lang_socket **grown = (struct velo_lang_socket **)realloc(
            (void *)to->items, newcap * sizeof(struct velo_lang_socket *));
        if (grown == NULL) {
            return false;
        }
        to->items = grown;
        to->cap = newcap;
    }
    size_t i = 0;
    while (i < from->count && from->items[i] != s) {
        i++;
    }
    if (i < from->count) {
        /* Swap-remove: `from` never holds a stale pointer to a socket that
         * a DIFFERENT pool now owns and will eventually free — that would
         * be a use-after-free at `from`'s own teardown, whichever pool
         * frees first. */
        from->items[i] = from->items[--from->count];
    }
    to->items[to->count++] = s;
    s->owner = to;
    return true;
}

bool
velo_lang_socket_spawn_move(velo_lang_socket_pool_t *from,
                            velo_lang_socket_pool_t *to,
                            struct velo_lang_socket *s)
{
    if (!velo_lang_socket_pool_move(from, to, s)) {
        return false;
    }
    if (s->tls_sessions != NULL && s->tls_hook != NULL) {
        s->tls_hook(s, VELO_LANG_SOCKET_TLS_KEEP, from);
    }
    return true;
}

void
velo_lang_socket_pool_move_kept(velo_lang_socket_pool_t *from,
                                velo_lang_socket_pool_t *to)
{
    if (from != NULL && to != NULL && from->tls_kept != NULL &&
        from->tls_kept_hook != NULL) {
        from->tls_kept_hook(from, to, false);
    }
}

/* the holder a Socket RESULT rides in while it crosses a task
 * boundary — a one-socket pool the FUTURE owns (velo_promise_fulfill_owned),
 * so a result nobody takes (never awaited, a cancelled or faulted owner) is
 * closed at the future's last release rather than leaked or left in the dead
 * child's pool. */
static void
socket_holder_free(void *storage)
{
    velo_lang_socket_pool_t *h = storage;
    velo_lang_socket_pool_free(h);
    free(h);
}

void
velo_lang_socket_fulfill_moved(struct velo_future *future,
                               velo_lang_socket_pool_t *from,
                               struct velo_lang_socket *s, const void *value,
                               size_t size)
{
    if (s == NULL || s->owner != from) {
        /* Not this task's to give: None, or a handle another pool owns (a
         * sync-call child's BORROWED argument — still the
         * caller's). It crosses as the raw pointer, owner unchanged. */
        velo_promise_fulfill(future, value, size);
        return;
    }
    velo_lang_socket_pool_t *h = calloc(1, sizeof(*h));
    if (h == NULL || !velo_lang_socket_pool_move(from, h, s)) {
        /* OOM: the socket stays in `from` (pool_move leaves both untouched)
         * and closes with it; the awaiter sees a failed child. */
        free(h);
        velo_promise_fail(future, VELO_ERROR_OUT_OF_MEMORY);
        return;
    }
    if (!velo_promise_fulfill_owned(future, value, size, h,
                                    socket_holder_free)) {
        /* Refused (an already-settled cell): nobody can read this value, so
         * the socket dies with its holder exactly as it would have with the
         * child's own pool. */
        socket_holder_free(h);
    }
}

bool
velo_lang_socket_future_holds_moved(const struct velo_future *future)
{
    return velo_future_owned_storage_is(future, socket_holder_free);
}

void
velo_lang_socket_adopt_moved(struct velo_future *future,
                             velo_lang_socket_pool_t *to, const void *value,
                             size_t size)
{
    velo_lang_socket_pool_t *h = velo_future_owned_storage(future);
    if (h == NULL ||
        !velo_future_owned_storage_is(future, socket_holder_free)) {
        return; /* borrowed / None / already taken / another holder kind */
    }
    while (h->count > 0) {
        struct velo_lang_socket *s = h->items[h->count - 1];
        if (!velo_lang_socket_pool_move(h, to, s)) {
            /* Best-effort OOM, velo_lang_region_track's posture: the reader
             * holds a live pointer, so the holder must not close it — drop
             * it from the holder and leak it (never closed by a pool). */
            h->count--;
            s->owner = to;
        }
    }
    velo_future_adopt_owned(future, value, size);
}

bool
velo_lang_socket_select_ready(const struct velo_lang_socket *s, int *park_fd)
{
    if (s == NULL || s->closed || s->fd < 0) {
        return true; /* the arm body's read reports the dead handle */
    }
    /* >0 readable (POLLHUP/POLLERR/POLLNVAL included), 0 not yet, <0 a poll
     * failure — which, like a closed handle, fires the arm so the read can
     * say what is wrong rather than parking on it. POLLNVAL must count: the
     * io registry wakes a waiter on it, so a "not ready" here would re-park
     * the task on that fd for ever at full CPU. */
    if (velo_ipc_poll_in_or_invalid(s->fd, 0) != 0) {
        return true;
    }
    if (park_fd != NULL) {
        *park_fd = s->fd;
    }
    return false;
}
