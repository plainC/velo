/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file connect.h
 * @brief A socket connect a task can park on: a non-blocking state machine.
 *
 * The caller begins a connect, then steps it. @ref VELO_CONNECT_WAIT names the
 * fd and direction to park on (@ref velo_connect_wait_fd, @ref
 * velo_connect_wait_events); the caller steps again on every wake and applies
 * its own deadline. No call here blocks.
 *
 * NAME RESOLUTION runs on a small pool of detached helper threads, because
 * getaddrinfo is the only resolver that honours the system's whole lookup
 * configuration on every platform (nsswitch, hosts, mDNS, the Windows name
 * providers), and it has no non-blocking form. A numeric address takes no
 * detour: it resolves on the calling thread without touching the resolver. A
 * helper finishing wakes the task through a socket pair, so the park is the
 * ordinary fd park and a cancelled one needs nothing new from the scheduler.
 *
 * LIFETIME. @ref velo_connect_destroy abandons a connect in any state and
 * never waits for a helper: a helper still inside getaddrinfo frees the job
 * and its result when it returns. The helpers are detached, so a hung resolver
 * holds up neither a task nor process exit. The pool is bounded, so a resolver
 * that hangs for everyone delays later lookups, which their deadlines bound.
 * An AF_UNIX dial to a full queue holds NO helper: nothing signals room in
 * that queue, so the connect parks on an idle pair bounded by @ref
 * velo_connect_tick_ms and re-dials on every step; a listener that never
 * drains therefore cannot starve name lookups. macOS refuses a full queue
 * instead (ECONNREFUSED), so there a refused dial is re-dialed the same way
 * for up to 2 s before it counts as refused: a listener that is gone (a
 * stale socket file) is refused only after that window, or the caller's own
 * deadline if it is shorter.
 *
 * WINDOWS. A parked task waits on WSAPoll like every other socket park, the
 * Windows seam being readiness and not completion, so ConnectEx would need a
 * second wait mechanism for this one op. WSAPoll before Windows 10 2004 does
 * not report a failed connect, so there a handshake is parked in ticks
 * (@ref velo_connect_tick_ms) and each step asks select(), whose except set
 * does.
 */
#ifndef VELO_CONNECT_H
#define VELO_CONNECT_H

#include <stdbool.h>
#include <stdint.h>

/** A connect in progress, owned by whoever began it. */
typedef struct velo_connect velo_connect_t;

/** What one @ref velo_connect_step found. */
typedef enum velo_connect_step {
    VELO_CONNECT_WAIT,      /**< Park, then step again. */
    VELO_CONNECT_DONE,      /**< Connected: @ref velo_connect_take_fd. */
    VELO_CONNECT_FAILED,    /**< Refused, unreachable, or the name did not
                                 resolve. */
    VELO_CONNECT_DENIED,    /**< An AF_UNIX path the file root refuses. */
    VELO_CONNECT_SIMULATED, /**< Refused by the World the caller is in
                                 (velo/world.h); nothing was dialed. */
    VELO_CONNECT_BUSY       /**< The name lookup was not queued: the helper
                                 pool's queue is full. Local overload, not
                                 the peer's answer: back off and retry. */
} velo_connect_step_t;

/**
 * @brief Begins a TCP connect to @p host : @p port.
 * @param host Hostname or numeric IP; copied.
 * @param port TCP port (1..65535).
 * @return The connect, or NULL on OOM. A failure to reach the peer comes from
 * the first @ref velo_connect_step.
 */
velo_connect_t *velo_connect_create_tcp(const char *host, int port);

/**
 * @brief Begins an AF_UNIX connect to @p path, honouring the file root.
 * @param path The listener's path; copied.
 * @return The connect, or NULL on OOM.
 */
velo_connect_t *velo_connect_create_unix(const char *path);

/** @brief Advances @p c as far as it can without blocking. */
velo_connect_step_t velo_connect_step(velo_connect_t *c);

/** @brief The fd to park on after @ref VELO_CONNECT_WAIT. */
int velo_connect_wait_fd(const velo_connect_t *c);

/**
 * @brief The longest @p c may stay parked before it must be stepped again, in
 * ms; 0 for no limit. A caller's own deadline may be sooner.
 */
uint32_t velo_connect_tick_ms(const velo_connect_t *c);

/** @brief The VELO_IO_* direction to park on after @ref VELO_CONNECT_WAIT. */
int velo_connect_wait_events(const velo_connect_t *c);

/**
 * @brief Takes the connected fd after @ref VELO_CONNECT_DONE; once.
 * @return A BLOCKING socket fd the caller now owns.
 */
int velo_connect_take_fd(velo_connect_t *c);

/**
 * @brief Abandons or finishes @p c: closes what it still holds and returns
 * at once whatever a helper is doing. NULL-safe.
 */
void velo_connect_destroy(velo_connect_t *c);

/** The blocking lookup a helper runs: @ref velo_ipc_addrs_resolve's shape. */
struct velo_ipc_addrs;
typedef int (*velo_connect_resolve_fn)(const char *host, int port,
                                       bool numeric_only,
                                       struct velo_ipc_addrs **out);

/**
 * @brief TEST SEAM: replaces the lookup helpers run (numeric_only is false),
 * so a test can hang one. NULL restores the system resolver.
 */
void velo_connect_set_resolver(velo_connect_resolve_fn fn);

/**
 * @brief TEST SEAM: makes the next @p count attempts to start a helper thread
 * fail, as a thread or memory limit does.
 */
void velo_connect_set_helper_start_failures(int count);

/**
 * @brief TEST SEAM: true when no lookup is queued and every helper started is
 * waiting for work, so none is still inside a resolver the test replaced.
 */
bool velo_connect_helpers_idle(void);

#endif /* VELO_CONNECT_H */
