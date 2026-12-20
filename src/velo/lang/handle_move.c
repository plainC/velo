/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/handle_move.h"

#include <stdbool.h>
#include <stdlib.h>

struct velo_lang_handle_holder {
    velo_lang_socket_pool_t sockets;
    velo_lang_file_pool_t files;
    bool failed; /* a move found no room: the handle stayed in its pool */
};

static void
handle_holder_destroy(void *storage)
{
    velo_lang_handle_holder_t *h = storage;
    velo_lang_socket_pool_free(&h->sockets);
    velo_lang_file_pool_free(&h->files);
    free(h);
}

velo_lang_handle_holder_t *
velo_lang_handle_holder_create(void)
{
    return calloc(1, sizeof(velo_lang_handle_holder_t));
}

void
velo_lang_handle_hold_socket(velo_lang_handle_holder_t *h,
                             velo_lang_socket_pool_t *from,
                             struct velo_lang_socket *s)
{
    if (h == NULL || s == NULL || from == NULL || s->owner != from) {
        return;
    }
    if (!velo_lang_socket_pool_move(from, &h->sockets, s)) {
        h->failed = true;
    }
}

void
velo_lang_handle_hold_file(velo_lang_handle_holder_t *h,
                           velo_lang_file_pool_t *from,
                           struct velo_lang_file *f)
{
    if (h == NULL || f == NULL || from == NULL || f->owner != from) {
        return;
    }
    if (!velo_lang_file_pool_move(from, &h->files, f)) {
        h->failed = true;
    }
}

void
velo_lang_handle_sessions_return(velo_future_t *future)
{
    future->sessions_return = true;
}

/* Every Socket with a session is moved by the end; the swap-remove in the pool
 * move only touches slots this walk has passed. */
void
velo_lang_handle_hold_sessions(velo_lang_handle_holder_t *h,
                               velo_future_t *future,
                               velo_lang_socket_pool_t *from)
{
    if (h == NULL || from == NULL || !future->sessions_return) {
        return;
    }
    for (size_t i = from->count; i-- > 0;) {
        struct velo_lang_socket *s = from->items[i];
        if (s->tls_sessions != NULL &&
            !velo_lang_socket_pool_move(from, &h->sockets, s)) {
            h->failed = true;
        }
    }
    velo_lang_socket_pool_move_kept(from, &h->sockets);
}

static bool
pool_has_sessions(const velo_lang_socket_pool_t *pool)
{
    if (pool == NULL) {
        return false;
    }
    if (pool->tls_kept != NULL) {
        return true;
    }
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i]->tls_sessions != NULL) {
            return true;
        }
    }
    return false;
}

void
velo_lang_handle_keep_sessions(velo_future_t *future,
                               velo_lang_socket_pool_t *from)
{
    if (!future->sessions_return || !pool_has_sessions(from)) {
        return;
    }
    velo_lang_handle_holder_t *h = velo_lang_handle_holder_create();
    velo_lang_handle_hold_sessions(h, future, from);
    if (h != NULL && !h->failed &&
        velo_promise_own_storage(future, h, handle_holder_destroy)) {
        return;
    }
    if (h != NULL) {
        handle_holder_destroy(h);
    }
    velo_promise_fail(future, VELO_ERROR_OUT_OF_MEMORY);
}

void
velo_lang_handle_holder_fulfill(velo_future_t *future, const void *value,
                                size_t size, velo_region_t *region,
                                velo_lang_handle_holder_t *h)
{
    if (h != NULL && !h->failed &&
        velo_promise_fulfill_region_owned(future, value, size, region, h,
                                          handle_holder_destroy)) {
        return;
    }
    velo_region_destroy(region);
    if (h != NULL) {
        handle_holder_destroy(h);
    }
    velo_promise_fail(future, VELO_ERROR_OUT_OF_MEMORY);
}

void
velo_lang_handle_holder_adopt(velo_future_t *future,
                              velo_lang_socket_pool_t *sockets,
                              velo_lang_file_pool_t *files, const void *value,
                              size_t size)
{
    if (!velo_future_owned_storage_is(future, handle_holder_destroy)) {
        return;
    }
    velo_lang_handle_holder_t *h = velo_future_owned_storage(future);
    while (h->sockets.count > 0) {
        struct velo_lang_socket *s = h->sockets.items[h->sockets.count - 1];
        if (sockets == NULL ||
            !velo_lang_socket_pool_move(&h->sockets, sockets, s)) {
            h->sockets.count--;
            s->owner = sockets;
        }
    }
    while (h->files.count > 0) {
        struct velo_lang_file *f = h->files.items[h->files.count - 1];
        if (files == NULL || !velo_lang_file_pool_move(&h->files, files, f)) {
            h->files.count--;
            f->owner = files;
        }
    }
    velo_lang_socket_pool_move_kept(&h->sockets, sockets);
    velo_future_adopt_owned(future, value, size);
}

void
velo_lang_handle_holder_take(velo_future_t *future,
                             velo_lang_socket_pool_t *sockets,
                             velo_lang_file_pool_t *files)
{
    velo_lang_handle_holder_adopt(future, sockets, files, NULL, 0);
}
