/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file handle_move.h
 * @brief The Sockets and Files a by-reference result carries across a task
 *        boundary.
 *
 * A native sync-call child has its own pools, so a struct it returns may hold
 * handles that die with it. The struct's bytes cross in a region; each handle
 * the child owns moves into a holder the FUTURE owns, and the reader adopts
 * the holder into its own pools. A result nobody reads closes its handles at
 * the future's last release. A handle the child does not own (a borrowed
 * argument, None) stays where it is and crosses as the pointer.
 *
 * A TlsConn is freed with the Socket it rides, so a result that can carry one
 * takes the child's sessions along: their Sockets, and the sessions the child
 * keeps for a Socket it spawned away. Nothing in the result says which session
 * it holds, so all of them move, which is what the VM does: there a sync call
 * is a frame of its caller and ends no pool. Only a sync call does this: the
 * checker keeps a TlsConn out of a spawned result, and a spawned child's
 * sessions end with it. The caller marks the call's future.
 */
#ifndef VELO_LANG_HANDLE_MOVE_H
#define VELO_LANG_HANDLE_MOVE_H

#include <stddef.h>

#include "velo/future.h" /* velo_future_t */
#include "velo/lang/file.h"
#include "velo/lang/socket.h"
#include "velo/region.h" /* velo_region_t */

typedef struct velo_lang_handle_holder velo_lang_handle_holder_t;

/** An empty holder, or NULL on OOM. @ref velo_lang_handle_holder_fulfill
 *  consumes it, which is why no destroy exists. The hold calls take NULL, so a
 *  failed create surfaces once, there. */
velo_lang_handle_holder_t *velo_lang_handle_holder_create(void);

/** Moves @p s out of @p from into @p h. A no-op for NULL or a Socket @p from
 *  does not own. */
void velo_lang_handle_hold_socket(velo_lang_handle_holder_t *h,
                                  velo_lang_socket_pool_t *from,
                                  struct velo_lang_socket *s);

/** Moves @p f out of @p from into @p h, under the same rule. */
void velo_lang_handle_hold_file(velo_lang_handle_holder_t *h,
                                velo_lang_file_pool_t *from,
                                struct velo_lang_file *f);

/** Marks @p future as a sync call's whose callee's sessions cross, before the
 *  callee can run. */
void velo_lang_handle_sessions_return(velo_future_t *future);

/** Moves every Socket in @p from that a TLS session rides, and every session
 *  @p from keeps, into @p h, when @p future is marked. A no-op on a NULL @p h
 *  or @p from. */
void velo_lang_handle_hold_sessions(velo_lang_handle_holder_t *h,
                                    velo_future_t *future,
                                    velo_lang_socket_pool_t *from);

/** velo_lang_handle_hold_sessions for a result with no holder of its own: the
 *  sessions of @p from go to a holder @p future owns, before its settle, and
 *  @ref velo_lang_handle_holder_take reads them. With none, nothing is
 *  allocated. On OOM the future fails: what the holder took closes with it,
 *  and the rest stays in @p from. */
void velo_lang_handle_keep_sessions(velo_future_t *future,
                                    velo_lang_socket_pool_t *from);

/** Settles @p future with the payload at @p value, whose bytes live in
 *  @p region, handing the cell both @p region and @p h. On a NULL @p h or a
 *  failed move the future fails with OOM and both are destroyed: a moved
 *  handle closes there, one that never moved closes with the child's pool. */
void velo_lang_handle_holder_fulfill(velo_future_t *future, const void *value,
                                     size_t size, velo_region_t *region,
                                     velo_lang_handle_holder_t *h);

/** Moves what the cell's holder owns into @p sockets and @p files, then frees
 *  the holder. @p value is the payload the reader copied out, @p size bytes.
 *  A no-op once taken, or on a failed future. A pool the program does not
 *  have is NULL, and no handle of that kind can be held. Best-effort on OOM:
 *  a handle no pool takes leaks open, since the reader holds it live. */
void velo_lang_handle_holder_adopt(velo_future_t *future,
                                   velo_lang_socket_pool_t *sockets,
                                   velo_lang_file_pool_t *files,
                                   const void *value, size_t size);

/** @ref velo_lang_handle_holder_adopt, leaving the cell's payload as it is. */
void velo_lang_handle_holder_take(velo_future_t *future,
                                  velo_lang_socket_pool_t *sockets,
                                  velo_lang_file_pool_t *files);

#endif /* VELO_LANG_HANDLE_MOVE_H */
