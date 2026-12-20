/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file socket.h
 * @brief domain.velo socket value: cooperative AF_UNIX stream sockets.
 *
 * A `Socket` (VELO_LANG_SOCKET) wraps an AF_UNIX/TCP stream fd over the
 * runtime's IPC transport (velo/ipc.h): `connect(path/host, ...)` /
 * `listen(path/port)` mint one, `accept` yields a connected peer,
 * `sock_send`/`sock_recv` exchange length-prefixed message frames and
 * `sock_read`/`sock_write` exchange raw unframed bytes (velo/lang/cgsock.h's
 * doc comment). The blocking operations (`connect`, `accept`, `sock_recv`,
 * `sock_read`) park the task on the fd (`VELO_TASK_IO_WAIT`) -- a VM opcode on
 * the bytecode backend, an emitted poll-then-park state machine on the C
 * backend (`cgsock.h`) -- so a server and its clients run cooperatively on
 * one engine. Both live backends lower sockets.
 *
 * OWNERSHIP IS PER TASK ON BOTH BACKENDS. (Each spawned
 * VM child has its own `socket_pool` too, vm_ops_async.inc's spawn arm.) The
 * C backend gives EVERY task -- the entry task and each spawned child alike
 * -- its OWN embedded pool, closed and freed at THAT task's own terminate.
 * The rest of this paragraph is why the move exists. A
 * Socket that never crosses a task boundary sees no difference. One that DOES
 * cross as a spawn ARGUMENT is where the models would diverge if handled
 * naively: the VM's single pool already shares it safely (idempotent
 * close, one owner), while two PER-TASK pools each holding the same raw
 * pointer would double-free at their two different teardowns. The
 * checker's move rule (typecheck_expr.c's `mark_moved_spawn_args`) is what
 * keeps this from being observable either way: a Socket/File spawn
 * argument transfers ownership to the child (the parent's binding is dead
 * after the spawn statement). A REBINDING revives the name, but only at
 * the SAME block-nesting level as the move (sym_merge's moved-OR keeps a
 * name moved past an `if`/`match`/loop unless EVERY mutually-exclusive
 * path rebound it) -- a rebind reachable on only one of two paths must not
 * silently un-move the name for code after the branch closes.
 * `velo_lang_socket_pool_move` (below) is the mechanical half of the move
 * itself on the native side, moving the handle's own pool-array slot from
 * parent to child so exactly one embedded pool ever closes it. See
 * docs/lang/README.md's "moving a handle into a
 * spawned task" for the language-level rule this backs.
 */
#ifndef VELO_LANG_SOCKET_H
#define VELO_LANG_SOCKET_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/connect.h" /* velo_connect_step_t */
#include "velo/types.h"   /* velo_error_code_t */

struct velo_tls_conn;
struct velo_lang_socket;
struct velo_lang_socket_pool;

/** What velo_lang_socket asks of its TLS sessions through `tls_hook`. */
typedef enum velo_lang_socket_tls_event {
    /** Pool teardown: free every session still linked. */
    VELO_LANG_SOCKET_TLS_RELEASE,
    /** An explicit close: the fd number is about to be reusable, so a later
     *  free must not restore descriptor flags on it. Nothing is freed. */
    VELO_LANG_SOCKET_TLS_FD_CLOSING,
    /** A spawn moved the Socket to another task: hand every session to the
     *  KEEPER pool (the spawner's, which outlives the child) -- the spawner
     *  may still name one, so the child's teardown must not free it under
     *  the spawner, and the keeper's teardown frees whatever nobody closed.
     *  The fd is the child's from here on (FD_CLOSING's posture: the free
     *  restores no descriptor flags on a number the child may have closed
     *  and the system reused), so a kept session's close leaves the
     *  descriptor NON-BLOCKING. */
    VELO_LANG_SOCKET_TLS_KEEP
} velo_lang_socket_tls_event_t;

struct velo_lang_socket {
    const void *owner; /**< Minting pool (lifetime domain). MUST be first: the
                          shared velo_lang_obj_header prefix (object.h). */
    int fd;            /**< Open socket fd (>= 0), or -1. */
    bool is_listener;  /**< A listen() socket (accept target) vs a stream. */
    bool closed;       /**< close() was called. */
    /** The TLS sessions riding this fd: the owner list
     *  `velo_tls_conn_link` threads, NULL when none. A session minted over
     *  this Socket is OWNED BY IT while the Socket stays in the pool it was
     *  minted under: a task that FAULTS -- no `defer` runs, so its
     *  `close_conn` never does -- still has the session freed when its pool
     *  frees the Socket, and a Socket RESULT carries its sessions to the
     *  awaiter's pool, as a call's result that can hold a TlsConn does
     *  (velo/lang/handle_move.h). A SPAWN that moves the Socket hands them to
     * the spawner's pool instead (velo_lang_socket_spawn_move), freed at the
     *  SPAWNER's teardown. `tls.close_conn` unlinks the session first, so it
     *  is freed exactly once. The checker keeps a TlsConn from
     *  leaving the task that owns it any other way (a spawned task's result,
     *  a channel element: typecheck_annot_reach.c's tc_type_reaches_tls_conn).
     */
    struct velo_tls_conn *tls_sessions;
    /** How this file reaches the list WITHOUT linking the TLS shim (a
     *  plaintext program must link no OpenSSL): set by
     *  velo/lang/tlslang.c when it links the first session, NULL until then.
     */
    void (*tls_hook)(struct velo_lang_socket *s,
                     velo_lang_socket_tls_event_t ev,
                     struct velo_lang_socket_pool *keeper);
    /** The connect this Socket is still waiting on, NULL once it has an fd:
     *  a `connect` parks holding a pool-owned Socket with fd -1, so a task
     *  cancelled or faulted mid-park abandons the connect (a helper's result
     *  included) with the rest of its pool. */
    velo_connect_t *connecting;
    /** The address a pending connect dials, for its IoError; NULL once
     *  connected. Owned. */
    char *connect_addr;
};

typedef struct velo_lang_socket_pool {
    struct velo_lang_socket **items;
    size_t count;
    size_t cap;
    /** The TLS sessions this pool's task KEEPS for a Socket it moved into a
     *  spawn (VELO_LANG_SOCKET_TLS_KEEP): an owner list like a Socket's
     *  `tls_sessions`, freed at velo_lang_socket_pool_free (or left behind by
     *  velo_lang_socket_pool_abandon_kept) through `tls_kept_hook`, set by
     *  velo/lang/tlslang.c with the first one so a plaintext program links no
     *  TLS shim. NULL when none. */
    struct velo_tls_conn *tls_kept;
    /** With @p to, hand every kept session to @p to's list; else @p release
     *  frees them, or they are unlinked unfreed. */
    void (*tls_kept_hook)(struct velo_lang_socket_pool *pool,
                          struct velo_lang_socket_pool *to, bool release);
} velo_lang_socket_pool_t;

/** Allocate a Socket wrapping @p fd (@p is_listener marks a listen socket),
 *  owned by @p pool. NULL on OOM (the caller should close @p fd). */
struct velo_lang_socket *velo_lang_socket_new(velo_lang_socket_pool_t *pool,
                                              int fd, bool is_listener);

/** Begin a connect to @p addr : @p port (TCP), or to the AF_UNIX path @p addr
 *  when @p port is 0, as a pending Socket in @p pool. Never blocks; the ONE
 *  copy of the park both backends drive with velo_lang_socket_connect_step.
 *  NULL on OOM. */
struct velo_lang_socket *
velo_lang_socket_connect_begin(velo_lang_socket_pool_t *pool, const char *addr,
                               int port);

/** Advance a pending Socket. On VELO_CONNECT_DONE @p s holds its fd (pending
 *  no more); on VELO_CONNECT_WAIT park on velo_connect_wait_fd(s->connecting)
 *  and step again; otherwise the connect failed: report
 *  velo_lang_socket_connect_error and velo_lang_socket_pool_drop @p s. */
velo_connect_step_t velo_lang_socket_connect_step(struct velo_lang_socket *s);

/** The IoError code of a finished step, VELO_SUCCESS for VELO_CONNECT_DONE. */
velo_error_code_t velo_lang_socket_connect_error(velo_connect_step_t step);

/** Close @p s, take it out of @p pool and free it: a connect that failed or
 *  timed out, which a retry loop must not leave piling up until teardown. */
void velo_lang_socket_pool_drop(velo_lang_socket_pool_t *pool,
                                struct velo_lang_socket *s);

/** Close @p s's fd (idempotent). A TLS session still riding it is NOT freed
 *  (the program may still `close_conn` it); it is told the fd is gone, and
 *  freed with the Socket at pool teardown if nobody closes it first. */
void velo_lang_socket_close(struct velo_lang_socket *s);

/** THE readiness decision of a `select` readable arm over a Socket,
 *  the ONE copy both backends call (the VM's SELECT_READABLE opcode
 *  and the C backend's emitted select poll). True = the arm fires NOW: the
 *  fd is readable, OR it is hung up / in error / invalid, OR the Socket is
 *  closed or NULL — every "a read would not block" state, since the read the
 *  arm body makes is what reports EOF or the error (a select parked on a dead
 *  handle would wait for ever). False = not yet: @p park_fd receives the fd
 *  to park on. Never blocks (a zero-timeout poll). */
bool velo_lang_socket_select_ready(const struct velo_lang_socket *s,
                                   int *park_fd);

/** Close every socket in the pool and free it, first freeing every TLS
 *  session still riding one and every session the pool keeps (`tls_kept`).
 *  NULL-safe. */
void velo_lang_socket_pool_free(velo_lang_socket_pool_t *pool);

/** The deadline give-up edge of an owner whose children may still run:
 *  unlink every session @p pool keeps WITHOUT freeing it (a child handed
 *  the TlsConn may still use or close it). The owner then skips
 *  velo_lang_socket_pool_free, leaking the pool's Sockets and every session
 *  deliberately; only the kept list is unlinked, because its head lives in
 *  @p pool, which dies with the owner's task. NULL-safe. */
void velo_lang_socket_pool_abandon_kept(velo_lang_socket_pool_t *pool);

/** Transfer ownership of @p s from @p from to @p to (a Socket
 *  crossing a spawn boundary as an argument is MOVED into the child, never
 *  shared -- the checker's move rule guarantees the parent never touches it
 *  again). @p s is removed from @p from's array (so @p from's teardown never
 *  double-closes/double-frees it) and appended to @p to's (so @p to's own
 *  teardown becomes the ONE place that closes and frees it); @p s->owner is
 *  updated to @p to. Returns false, leaving BOTH pools and @p s untouched,
 *  only if growing @p to's array fails (OOM) -- the caller decides what to
 *  do next, same posture as velo_lang_socket_new's own OOM return. Both
 *  pools must be non-NULL. */
bool velo_lang_socket_pool_move(velo_lang_socket_pool_t *from,
                                velo_lang_socket_pool_t *to,
                                struct velo_lang_socket *s);

/** velo_lang_socket_pool_move for a Socket SPAWN ARGUMENT, the
 *  ONE helper both backends' spawn sites call: the move, then every TLS
 *  session riding @p s is handed to @p from (VELO_LANG_SOCKET_TLS_KEEP) --
 *  the spawner may still name one (`spawn worker(s)` with `close_conn(t)`
 *  after the join), so the child's teardown must never free it, and a
 *  spawner that returns, faults or is cancelled without closing it frees it
 *  with its own pool. A child GIVEN the TlsConn too runs on the spawner's
 *  scheduler (placement's extern-handle pin), so its `close_conn` unlinks
 *  from @p from's list on the owning thread. Same return as pool_move. */
bool velo_lang_socket_spawn_move(velo_lang_socket_pool_t *from,
                                 velo_lang_socket_pool_t *to,
                                 struct velo_lang_socket *s);

/** Moves the sessions @p from keeps (`tls_kept`) to @p to's keep list. */
void velo_lang_socket_pool_move_kept(velo_lang_socket_pool_t *from,
                                     velo_lang_socket_pool_t *to);

struct velo_future;

/** Settle @p future with the @p size payload bytes at @p value -- a payload
 *  that carries @p s (a `-> Socket` result, or the ok half of a
 *  `-> Socket ! E` union) -- MOVING @p s out of @p from (the finishing
 *  task's own pool) into a one-socket holder the FUTURE owns
 *  (velo_promise_fulfill_owned), The consumer takes it with
 *  velo_lang_socket_adopt_moved; a result nobody takes (never awaited, a
 *  cancelled or faulted owner) is closed at the future's last release, never
 *  left in a dead task's pool or closed twice. A @p s that @p from does not
 *  own (NULL, or a sync-call child's BORROWED argument) crosses
 *  as the bare pointer, its owner unchanged. On OOM the future FAILS and @p s
 *  stays in @p from. */
void velo_lang_socket_fulfill_moved(struct velo_future *future,
                                    velo_lang_socket_pool_t *from,
                                    struct velo_lang_socket *s,
                                    const void *value, size_t size);

/** Whether @p future's cell owns the one-socket holder
 *  velo_lang_socket_fulfill_moved left (a MOVED Socket result not yet
 *  adopted) -- the consumer's test for which half to call, asked of the
 *  holder rather than the payload's runtime tag. */
bool velo_lang_socket_future_holds_moved(const struct velo_future *future);

/** The consuming half of velo_lang_socket_fulfill_moved: move every socket
 *  the cell's holder still owns into @p to, then make @p value (the payload
 *  the reader just copied out, @p size bytes) the cell's answer and free the
 *  holder (velo_future_adopt_owned). A no-op when the cell owns no holder (a
 *  borrowed/None result, or one an earlier read already took). Best-effort on
 *  OOM, velo_lang_region_track's posture: a socket @p to cannot take is
 *  dropped from the holder unclosed (the reader holds a live pointer to it)
 *  and leaks. */
void velo_lang_socket_adopt_moved(struct velo_future *future,
                                  velo_lang_socket_pool_t *to,
                                  const void *value, size_t size);

#endif /* VELO_LANG_SOCKET_H */
