/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file connect.c
 * @brief The parkable connect: its state machine and the helper pool that
 *        runs what cannot be done without blocking (connect.h).
 *
 * A job is shared by the connect that queued it and the helper that runs it,
 * and every field of it past the immutable request is guarded by
 * g_helpers.lock. Whichever side finishes second frees it: the helper when the
 * job is `abandoned`, the connect when it is `done`.
 */

#include "velo/connect.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* snprintf: a refused connect's address */
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/io.h"    /* VELO_IO_READ, VELO_IO_WRITE */
#include "velo/ipc.h"   /* the address list, the fd helpers, velo_ipc_pair */
#include "velo/timer.h" /* velo_clock_host_ns */
#include "velo/world.h" /* a connect is refused in a World */

/* Lookups that may block at once. Past it a lookup queues, bounded by its
 * caller's deadline. */
#define VELO_CONNECT_HELPERS 8

/* Lookups that may wait for a helper. Past it a connect fails at once: each
 * queued job holds a wake pair (two descriptors) and stalled lookups must
 * not grow the queue without end (docs/dos-census.md row S7). */
#define VELO_CONNECT_QUEUE_MAX 256

/* How often a connect re-dials an AF_UNIX listener whose queue is full;
 * nothing signals room in that queue. The retry is the caller's own timed
 * park (velo_connect_tick_ms), so it holds no helper. */
#define VELO_CONNECT_UNIX_RETRY_MS 5u

/* How often a lookup waiting on a helper nobody could start steps again, so
 * the start is retried (helpers_grow). */
#define VELO_CONNECT_START_RETRY_MS 50u

/* How long a refusal that may be a full queue (VELO_IPC_REFUSED) is re-dialed
 * before it counts as refused; the caller's own deadline may end it first. */
#define VELO_CONNECT_UNIX_REFUSED_NS 2000000000u

#if defined(_WIN32)
/* How often a handshake is re-asked; connect.h's WINDOWS note. */
#define VELO_CONNECT_HANDSHAKE_TICK_MS 250u
#else
#define VELO_CONNECT_HANDSHAKE_TICK_MS 0u
#endif

typedef struct connect_job {
    struct connect_job *next; /* the queue */
    char *addr;               /* immutable: the host */
    int port;                 /* immutable */
    int wake_fd;              /* the helper's end; used under the lock */
    bool running;             /* a helper has it, so it is off the queue */
    bool abandoned;
    bool done;
    int rc;                  /* the helper's answer */
    velo_ipc_addrs_t *addrs; /* the lookup's result */
} connect_job_t;

/* A queued job has no helper and the last start failed: lookups tick until
 * helpers_grow meets the need. Written under the lock, read without it. */
static _Atomic bool g_helpers_unmet;

static struct {
    _Atomic(velo_mutex_t *) lock;
    velo_cond_t *cond; /* guarded by lock, as is everything below */
    connect_job_t *head;
    connect_job_t *tail;
    int queued;
    int workers;
    int idle;
    int starting;   /* spawned, not yet at its first look at the queue */
    int spawn_fail; /* TEST SEAM: the next this-many starts fail */
    velo_connect_resolve_fn resolver;
} g_helpers;

typedef enum {
    CONNECT_LOOKUP,     /* a helper has the job */
    CONNECT_TRYING,     /* an address is handshaking on fd */
    CONNECT_UNIX_FULL,  /* an AF_UNIX queue was full: re-dial `path` */
    CONNECT_CONNECTED,  /* fd is ready to take */
    CONNECT_DENIED,     /* a file-root refusal */
    CONNECT_SIMULATED,  /* refused by the caller's World: nothing dialed */
    CONNECT_BUSY,       /* the lookup queue was full: nothing dialed */
    CONNECT_UNREACHABLE /* every way in failed */
} connect_state_t;

struct velo_connect {
    connect_state_t state;
    connect_job_t *job;
    int wake_fd; /* our end of the helper's wake pair, or -1; in
                    CONNECT_UNIX_FULL the read end of a pair nothing writes */
    int idle_fd; /* CONNECT_UNIX_FULL: the other end, held open so wake_fd
                    never reads as closed; else -1 */
    char *path;  /* CONNECT_UNIX_FULL: the listener's path (a copy) */
    uint64_t refused_until; /* CONNECT_UNIX_FULL after VELO_IPC_REFUSED:
                               when re-dialing stops; else 0 */
    velo_ipc_addrs_t *addrs;
    int fd;
};

/* First use wins; a loser's lock is simply not installed. The lock is never
 * destroyed: a detached helper may hold it at process exit. */
static velo_mutex_t *
helpers_lock(void)
{
    velo_mutex_t *lock =
        atomic_load_explicit(&g_helpers.lock, memory_order_acquire);
    if (lock != NULL) {
        return lock;
    }
    velo_mutex_t *mine = velo_mutex_create();
    if (mine == NULL) {
        return NULL;
    }
    if (atomic_compare_exchange_strong_explicit(&g_helpers.lock, &lock, mine,
                                                memory_order_acq_rel,
                                                memory_order_acquire)) {
        return mine;
    }
    velo_mutex_destroy(mine);
    return lock;
}

/* Frees a job both sides have let go of; the lock is not needed. */
static void
job_free(connect_job_t *job)
{
    velo_ipc_addrs_destroy(job->addrs);
    free(job->addr);
    free(job);
}

static int
job_resolve(connect_job_t *job, velo_mutex_t *lock)
{
    velo_mutex_lock(lock);
    velo_connect_resolve_fn fn = g_helpers.resolver;
    velo_mutex_unlock(lock);
    if (fn == NULL) {
        fn = velo_ipc_addrs_resolve;
    }
    return fn(job->addr, job->port, false, &job->addrs);
}

static void *
helper_main(void *arg)
{
    velo_thread_set_name("velo-connect");
    velo_mutex_t *lock = arg;
    velo_mutex_lock(lock);
    g_helpers.starting--;
    for (;;) {
        while (g_helpers.head == NULL) {
            g_helpers.idle++;
            velo_cond_wait(g_helpers.cond, lock);
            g_helpers.idle--;
        }
        connect_job_t *job = g_helpers.head;
        g_helpers.head = job->next;
        if (g_helpers.head == NULL) {
            g_helpers.tail = NULL;
        }
        g_helpers.queued--;
        job->running = true;
        velo_mutex_unlock(lock);
        int rc = job_resolve(job, lock);
        velo_mutex_lock(lock);
        if (job->abandoned) {
            velo_mutex_unlock(lock);
            job_free(job);
            velo_mutex_lock(lock);
            continue;
        }
        job->rc = rc;
        job->done = true;
        /* Under the lock: the connect closes this fd only after setting
         * `abandoned` under it. The pair's buffer is empty, so this cannot
         * block; a failure leaves the task to its deadline. */
        uint32_t sent = 0;
        (void)velo_ipc_write_once(job->wake_fd, "", 1, &sent);
    }
}

/* Starts helpers for the queued jobs no idle or starting helper covers, up to
 * VELO_CONNECT_HELPERS. An idle helper already signalled still counts as idle,
 * and two jobs must not wait on one of them, which may be about to hang in the
 * first. A start that fails sets g_helpers_unmet, which makes the waiting
 * lookups tick (velo_connect_tick_ms) and call this again. Lock held. */
static void
helpers_grow(void)
{
    bool unmet = false;
    while (g_helpers.queued > g_helpers.idle + g_helpers.starting &&
           g_helpers.workers < VELO_CONNECT_HELPERS) {
        velo_thread_t thread;
        if (g_helpers.spawn_fail > 0) {
            g_helpers.spawn_fail--;
            unmet = true;
            break;
        }
        if (velo_thread_spawn(&thread, helper_main, helpers_lock()) != 0) {
            unmet = true;
            break;
        }
        (void)velo_thread_detach(&thread);
        g_helpers.workers++;
        g_helpers.starting++;
    }
    atomic_store_explicit(&g_helpers_unmet, unmet, memory_order_relaxed);
}

/* Hands @p job to the pool, starting a helper if none can take it. False when
 * no helper can ever run it. Called with the lock held, and only below
 * VELO_CONNECT_QUEUE_MAX queued jobs. */
static bool
helpers_submit(connect_job_t *job)
{
    if (g_helpers.cond == NULL) {
        g_helpers.cond = velo_cond_create();
        if (g_helpers.cond == NULL) {
            return false;
        }
    }
    job->next = NULL;
    if (g_helpers.tail != NULL) {
        g_helpers.tail->next = job;
    } else {
        g_helpers.head = job;
    }
    g_helpers.tail = job;
    g_helpers.queued++;
    helpers_grow();
    if (g_helpers.workers == 0) {
        /* No helper exists to take it: it is the only queued job. */
        g_helpers.head = NULL;
        g_helpers.tail = NULL;
        g_helpers.queued--;
        return false;
    }
    velo_cond_signal(g_helpers.cond);
    return true;
}

/* Closes one end of a lookup's wake pair or of the idle pair. They carry no
 * data, so on Windows, where a pair is loopback TCP, the close is abortive:
 * a graceful one would leave a TIME_WAIT port behind for every connect. */
static void
connect_close_signal(int fd)
{
#if defined(_WIN32)
    if (fd >= 0) {
        velo_ipc_close_abortive(fd);
    }
#else
    velo_ipc_close(fd);
#endif
}

/* Queues @p addr with a helper. With the queue full @p c is left BUSY, on any
 * other failure UNREACHABLE. */
static void
connect_start_job(velo_connect_t *c, const char *addr, int port)
{
    c->state = CONNECT_UNREACHABLE;
    velo_mutex_t *lock = helpers_lock();
    if (lock == NULL) {
        return;
    }
    /* A cheap first look: a retry storm against a full queue then makes no
     * wake pair; the check under the lock below is the one that counts. */
    velo_mutex_lock(lock);
    bool busy = g_helpers.queued >= VELO_CONNECT_QUEUE_MAX;
    velo_mutex_unlock(lock);
    if (busy) {
        c->state = CONNECT_BUSY;
        return;
    }
    connect_job_t *job = calloc(1, sizeof(*job));
    char *copy = job != NULL ? malloc(strlen(addr) + 1) : NULL;
    int pair[2];
    if (copy == NULL || velo_ipc_pair(pair) != 0) {
        free(copy);
        free(job);
        return;
    }
    memcpy(copy, addr, strlen(addr) + 1);
    job->addr = copy;
    job->port = port;
    job->wake_fd = pair[1];
    velo_mutex_lock(lock);
    bool full = g_helpers.queued >= VELO_CONNECT_QUEUE_MAX;
    bool queued = !full && helpers_submit(job);
    velo_mutex_unlock(lock);
    if (full) {
        c->state = CONNECT_BUSY;
    }
    if (!queued) {
        connect_close_signal(pair[0]);
        connect_close_signal(pair[1]);
        job_free(job);
        return;
    }
    c->job = job;
    c->wake_fd = pair[0];
    c->state = CONNECT_LOOKUP;
}

static velo_connect_t *
connect_new(void)
{
    velo_connect_t *c = calloc(1, sizeof(*c));
    if (c != NULL) {
        c->fd = -1;
        c->wake_fd = -1;
        c->idle_fd = -1;
    }
    return c;
}

/* True when the caller is in a World: @p c is CONNECT_SIMULATED, and the
 * connect to @p addr is journaled as refused (velo/world.h). */
static bool
connect_refused(velo_connect_t *c, const char *addr)
{
    velo_world_t *world = velo_world_current();
    if (world == NULL) {
        return false;
    }
    (void)velo_world_refuse(world, VELO_WORLD_CAP_NET, "connect", addr);
    c->state = CONNECT_SIMULATED;
    return true;
}

/* Starts the next untried address; CONNECT_UNREACHABLE when none is left. */
static void
connect_try_next(velo_connect_t *c)
{
    switch (velo_ipc_addrs_connect_next(c->addrs, &c->fd)) {
    case 0:
        c->state = CONNECT_CONNECTED;
        break;
    case 1:
        c->state = CONNECT_TRYING;
        break;
    default:
        c->fd = -1;
        c->state = CONNECT_UNREACHABLE;
        break;
    }
}

velo_connect_t *
velo_connect_create_tcp(const char *host, int port)
{
    velo_connect_t *c = connect_new();
    if (c == NULL) {
        return NULL;
    }
    char addr[300];
    snprintf(addr, sizeof addr, "%s:%d", host, port);
    if (connect_refused(c, addr)) {
        return c;
    }
    switch (
        velo_ipc_addrs_resolve(host, port, /*numeric_only=*/true, &c->addrs)) {
    case 0:
        connect_try_next(c);
        break;
    case 1:
        connect_start_job(c, host, port);
        break;
    default:
        c->state = CONNECT_UNREACHABLE;
        break;
    }
    return c;
}

/* A full AF_UNIX queue: no helper, so a listener that never drains cannot hold
 * up name lookups. The caller parks on a pair nothing writes, bounded by
 * velo_connect_tick_ms, and each step re-dials. */
static void
connect_unix_full(velo_connect_t *c, const char *path)
{
    int pair[2];
    c->path = malloc(strlen(path) + 1);
    if (c->path == NULL || velo_ipc_pair(pair) != 0) {
        free(c->path);
        c->path = NULL;
        c->state = CONNECT_UNREACHABLE;
        return;
    }
    memcpy(c->path, path, strlen(path) + 1);
    c->wake_fd = pair[0];
    c->idle_fd = pair[1];
    c->state = CONNECT_UNIX_FULL;
}

/* Re-dials a full AF_UNIX queue; true while it is still full. */
static bool
connect_unix_still_full(velo_connect_t *c)
{
    int rc = velo_ipc_connect_unix_try(c->path, &c->fd);
    if (rc == 1) {
        return true;
    }
    if (rc == VELO_IPC_REFUSED) {
        uint64_t now = velo_clock_host_ns();
        if (c->refused_until == 0) {
            c->refused_until = now + VELO_CONNECT_UNIX_REFUSED_NS;
        }
        if (now < c->refused_until) {
            return true;
        }
    }
    connect_close_signal(c->wake_fd);
    connect_close_signal(c->idle_fd);
    c->wake_fd = -1;
    c->idle_fd = -1;
    free(c->path);
    c->path = NULL;
    c->state = rc == 0                 ? CONNECT_CONNECTED
               : rc == VELO_IPC_DENIED ? CONNECT_DENIED
                                       : CONNECT_UNREACHABLE;
    return false;
}

velo_connect_t *
velo_connect_create_unix(const char *path)
{
    velo_connect_t *c = connect_new();
    if (c == NULL) {
        return NULL;
    }
    if (connect_refused(c, path)) {
        return c;
    }
    switch (velo_ipc_connect_unix_try(path, &c->fd)) {
    case 0:
        c->state = CONNECT_CONNECTED;
        break;
    case 1:
        connect_unix_full(c, path);
        break;
    case VELO_IPC_REFUSED:
        connect_unix_full(c, path);
        if (c->state == CONNECT_UNIX_FULL) {
            c->refused_until =
                velo_clock_host_ns() + VELO_CONNECT_UNIX_REFUSED_NS;
        }
        break;
    case VELO_IPC_DENIED:
        c->state = CONNECT_DENIED;
        break;
    default:
        c->state = CONNECT_UNREACHABLE;
        break;
    }
    return c;
}

/* The helper finished (done): take its answer and let the job go. */
static void
connect_finish_lookup(velo_connect_t *c)
{
    connect_job_t *job = c->job;
    int rc = job->rc;
    c->job = NULL;
    c->addrs = job->addrs;
    job->addrs = NULL;
    connect_close_signal(c->wake_fd);
    c->wake_fd = -1;
    connect_close_signal(job->wake_fd);
    job_free(job);
    if (rc == 0) {
        connect_try_next(c);
    } else {
        c->state = CONNECT_UNREACHABLE;
    }
}

/* Is the handshake on c->fd still going? If not, c has either connected or
 * moved on to its next address. */
static bool
connect_handshake_pending(velo_connect_t *c)
{
    int ready = velo_ipc_connect_finished(c->fd);
    if (ready == 0) {
        return true;
    }
    if (ready > 0 && velo_ipc_connect_error(c->fd) == 0) {
        c->state = CONNECT_CONNECTED;
        return false;
    }
    velo_ipc_close(c->fd);
    c->fd = -1;
    connect_try_next(c);
    return false;
}

velo_connect_step_t
velo_connect_step(velo_connect_t *c)
{
    if (c->state == CONNECT_LOOKUP) {
        velo_mutex_t *lock = helpers_lock();
        velo_mutex_lock(lock);
        bool done = c->job->done;
        if (!done) {
            helpers_grow();
        }
        velo_mutex_unlock(lock);
        if (!done) {
            return VELO_CONNECT_WAIT;
        }
        connect_finish_lookup(c);
    }
    if (c->state == CONNECT_UNIX_FULL && connect_unix_still_full(c)) {
        return VELO_CONNECT_WAIT;
    }
    while (c->state == CONNECT_TRYING) {
        if (connect_handshake_pending(c)) {
            return VELO_CONNECT_WAIT;
        }
    }
    switch (c->state) {
    case CONNECT_CONNECTED:
        return VELO_CONNECT_DONE;
    case CONNECT_DENIED:
        return VELO_CONNECT_DENIED;
    case CONNECT_SIMULATED:
        return VELO_CONNECT_SIMULATED;
    case CONNECT_BUSY:
        return VELO_CONNECT_BUSY;
    default:
        return VELO_CONNECT_FAILED;
    }
}

int
velo_connect_wait_fd(const velo_connect_t *c)
{
    bool idle = c->state == CONNECT_LOOKUP || c->state == CONNECT_UNIX_FULL;
    return idle ? c->wake_fd : c->fd;
}

uint32_t
velo_connect_tick_ms(const velo_connect_t *c)
{
    if (c->state == CONNECT_UNIX_FULL) {
        return VELO_CONNECT_UNIX_RETRY_MS;
    }
    if (c->state == CONNECT_LOOKUP &&
        atomic_load_explicit(&g_helpers_unmet, memory_order_relaxed)) {
        return VELO_CONNECT_START_RETRY_MS;
    }
    return c->state == CONNECT_TRYING ? VELO_CONNECT_HANDSHAKE_TICK_MS : 0;
}

int
velo_connect_wait_events(const velo_connect_t *c)
{
    bool idle = c->state == CONNECT_LOOKUP || c->state == CONNECT_UNIX_FULL;
    return idle ? VELO_IO_READ : VELO_IO_WRITE;
}

int
velo_connect_take_fd(velo_connect_t *c)
{
    int fd = c->fd;
    c->fd = -1;
    if (fd >= 0 && velo_ipc_set_blocking(fd) != 0) {
        velo_ipc_close(fd);
        return -1;
    }
    return fd;
}

void
velo_connect_destroy(velo_connect_t *c)
{
    if (c == NULL) {
        return;
    }
    if (c->job != NULL) {
        velo_mutex_t *lock = helpers_lock();
        velo_mutex_lock(lock);
        connect_job_t *job = c->job;
        bool mine = job->done || !job->running;
        if (!job->running) {
            /* Still queued: a retry loop over a hung resolver must not grow
             * the queue with jobs nobody wants. */
            connect_job_t **at = &g_helpers.head;
            connect_job_t *prev = NULL;
            while (*at != job) {
                prev = *at;
                at = &prev->next;
            }
            *at = job->next;
            if (g_helpers.tail == job) {
                g_helpers.tail = prev;
            }
            g_helpers.queued--;
        }
        job->abandoned = true;
        int helper_end = job->wake_fd;
        velo_mutex_unlock(lock);
        /* No helper writes to the pair from here on. */
        connect_close_signal(helper_end);
        if (mine) {
            job_free(job);
        }
    }
    if (c->wake_fd >= 0) {
        connect_close_signal(c->wake_fd);
    }
    if (c->idle_fd >= 0) {
        connect_close_signal(c->idle_fd);
    }
    free(c->path);
    if (c->fd >= 0) {
        velo_ipc_close(c->fd);
    }
    velo_ipc_addrs_destroy(c->addrs);
    free(c);
}

void
velo_connect_set_resolver(velo_connect_resolve_fn fn)
{
    velo_mutex_t *lock = helpers_lock();
    if (lock != NULL) {
        velo_mutex_lock(lock);
        g_helpers.resolver = fn;
        velo_mutex_unlock(lock);
    }
}

void
velo_connect_set_helper_start_failures(int count)
{
    velo_mutex_t *lock = helpers_lock();
    if (lock != NULL) {
        velo_mutex_lock(lock);
        g_helpers.spawn_fail = count;
        velo_mutex_unlock(lock);
    }
}

bool
velo_connect_helpers_idle(void)
{
    velo_mutex_t *lock = helpers_lock();
    if (lock == NULL) {
        return true;
    }
    velo_mutex_lock(lock);
    bool idle = g_helpers.queued == 0 && g_helpers.idle == g_helpers.workers;
    velo_mutex_unlock(lock);
    return idle;
}
