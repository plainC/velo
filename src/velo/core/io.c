/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file io.c
 * @brief Cooperative IO multiplexing: park tasks on fd readiness and wake them
 *        from the engine's poll loop.
 *
 * See io.h for the model: @ref velo__io_wait registers a waiter on the
 * scheduler running the task and the engine drives @ref velo_scheduler_io_poll
 * whenever a scheduler would idle.
 *
 * TWO HALVES. The REGISTRY — reserve/register, the waits,
 * cancel, has_io, the wake-and-compact loop, init/fini's release walk — is
 * ONE platform-neutral copy, so the cancel set (velo_scheduler_io_cancel) and
 * the teardown finalizer (velo_scheduler_io_fini) CLAUDE.md requires to stay
 * wired together exist once. Below it, ONE backend block with a POSIX arm
 * (poll(2) + a self-pipe) and a Windows arm (WSAPoll + a velo_ipc_pair
 * loopback pair) behind five statics: io_backend_fd_ok (registration
 * validation), io_backend_poll, io_backend_wakeup_create /
 * io_backend_wakeup_close, io_backend_wakeup_write (drain lives inside
 * io_backend_poll). The registry never sees a pollfd: velo_io_waiter_t stores
 * raw fd/events for exactly this reason. The wakeup COALESCING (a signal
 * writes no byte while one is pending) is platform-neutral too: the flag is
 * set in velo_scheduler_io_wakeup_signal and re-armed by io_wakeup_drained,
 * which each backend's drain calls.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* pipe2 */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/io.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/config.h"
#include "velo/nursery.h" /* uses: velo_nursery_teardown_scopes */
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/utils/log.h"

/* ==========================================================================
 * Backend (one arm per platform). Five statics, nothing else crosses:
 *   io_backend_fd_ok          - may this fd be registered at all?
 *   io_backend_poll           - poll the registry (+ wakeup end), mark hits,
 *                               drain the wakeup end if it fired
 *   io_backend_wakeup_create  - build sched->wakeup_pipe (or leave it -1)
 *   io_backend_wakeup_close   - close it
 *   io_backend_wakeup_write   - write one byte to the wakeup end (any thread);
 *                               false when none went in and none is pending
 * ========================================================================== */

/* Re-arm the wakeup coalescing (velo_scheduler_io_wakeup_signal) after a
 * backend drained the wakeup end. Only after the drain: a signal in between
 * found the flag set and wrote nothing, but published its work first. The
 * fence orders the re-arm before the caller's reads of that work (an acquire
 * or plain load may otherwise pass the store on arm64); the signaller's
 * seq_cst exchange is the other half, relied on as a full barrier for the
 * work it published before (it is one on x86, ARMv8, POWER and MSVC's
 * interlocked exchange; C11 alone guarantees it only for seq_cst stores). A
 * backend that drains and skips this leaves the flag set for good: every later
 * signal writes nothing and a blocking poll sleeps through it. */
static void
io_wakeup_drained(velo_scheduler_t *scheduler)
{
    atomic_store_explicit(&scheduler->wakeup_pending, 0, memory_order_seq_cst);
    atomic_thread_fence(memory_order_seq_cst);
}

#ifndef _WIN32

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

#include "velo/core/thread.h" /* velo_thread_sleep_ns */

/* POSIX poll(2) takes any descriptor (a socket, a pipe, a FIFO, a tty), and a
 * bad one comes back POLLNVAL in its own slot, so nothing is refused here. */
static bool
io_backend_fd_ok(int fd)
{
    (void)fd;
    return true;
}

#if defined(__APPLE__)
#include <sys/select.h>
#include <sys/stat.h>

/* A REGISTRY-ONLY bit in velo_io_waiter_t.events (as IO_WAITER_OR_RECEIVE,
 * below): a READ waiter on a FIFO or terminal, decided once at registration. */
#define IO_WAITER_FIFO_READ 0x200
_Static_assert((IO_WAITER_FIFO_READ & (VELO_IO_READ | VELO_IO_WRITE)) == 0,
               "the FIFO mark must not collide with a VELO_IO_* bit");

/* Returned by io_backend_select when the poll path must answer instead. */
#define IO_BACKEND_NO_SELECT (-2)

/* macOS reports a FIFO whose last writer has closed, with nothing buffered,
 * neither through poll(2) nor through kqueue: a task parked for READ on it
 * would sleep forever. select(2) makes the descriptor readable there (and the
 * read answers 0). So a set that holds a FIFO (or terminal) READ waiter is
 * waited on through select(2).
 * Returns >= 0 / -1 as io_backend_poll, or IO_BACKEND_NO_SELECT when the set
 * holds no FIFO waiter, a descriptor select cannot hold, or a bad one (the
 * poll path then flags that slot alone). */
static int
io_backend_select(velo_scheduler_t *scheduler, int n, int timeout_ms,
                  unsigned char *hit)
{
    bool fifo = false;
    for (int i = 0; i < n; i++) {
        if (scheduler->io_waiters[i].events & IO_WAITER_FIFO_READ) {
            fifo = true;
            break;
        }
    }
    if (!fifo) {
        return IO_BACKEND_NO_SELECT;
    }
    int maxfd = -1;
    for (int i = 0; i < n; i++) {
        int fd = scheduler->io_waiters[i].fd;
        if (fd < 0 || fd >= FD_SETSIZE) {
            return IO_BACKEND_NO_SELECT;
        }
        if (fd > maxfd) {
            maxfd = fd;
        }
    }
    int wake = scheduler->wakeup_pipe[0];
    if (wake >= FD_SETSIZE) {
        return IO_BACKEND_NO_SELECT;
    }
    if (wake > maxfd) {
        maxfd = wake;
    }
    fd_set rs;
    fd_set ws;
    FD_ZERO(&rs);
    FD_ZERO(&ws);
    for (int i = 0; i < n; i++) {
        if (scheduler->io_waiters[i].events & VELO_IO_READ) {
            FD_SET(scheduler->io_waiters[i].fd, &rs);
        }
        if (scheduler->io_waiters[i].events & VELO_IO_WRITE) {
            FD_SET(scheduler->io_waiters[i].fd, &ws);
        }
    }
    if (wake >= 0) {
        FD_SET(wake, &rs);
    }
    struct timeval tv;
    struct timeval *tvp = NULL;
    if (timeout_ms >= 0) {
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        tvp = &tv;
    }
    int ready;
    do {
        ready = select(maxfd + 1, &rs, &ws, NULL, tvp);
    } while (ready < 0 && errno == EINTR);
    if (ready < 0 && errno == EBADF) {
        return IO_BACKEND_NO_SELECT;
    }
    if (ready <= 0) {
        return ready;
    }
    if (wake >= 0 && FD_ISSET(wake, &rs)) {
        char drain[64];
        while (read(wake, drain, sizeof(drain)) > 0) {
            /* keep draining until EAGAIN */
        }
        io_wakeup_drained(scheduler);
    }
    for (int i = 0; i < n; i++) {
        int fd = scheduler->io_waiters[i].fd;
        hit[i] = ((scheduler->io_waiters[i].events & VELO_IO_READ) &&
                  FD_ISSET(fd, &rs)) ||
                 ((scheduler->io_waiters[i].events & VELO_IO_WRITE) &&
                  FD_ISSET(fd, &ws));
    }
    return ready;
}
#endif

/* Poll the n registry slots plus (when present) the wakeup pipe's read end.
 * hit[i] is set for each ready waiter slot. Returns poll(2)'s count (>0), 0
 * on timeout or OOM-building the set ("process nothing this tick", as before
 * the split), -1 on error. */
static int
io_backend_poll(velo_scheduler_t *scheduler, int n, int timeout_ms,
                unsigned char *hit)
{
    /* A count, so never negative — which is what makes the `fds[n]` write
     * below (into the `+ 1` slot this allocates) an in-bounds one. */
    assert(n >= 0);
#if defined(__APPLE__)
    int sel = io_backend_select(scheduler, n, timeout_ms, hit);
    if (sel != IO_BACKEND_NO_SELECT) {
        return sel;
    }
#endif
    struct pollfd *fds = malloc((size_t)(n + 1) * sizeof(*fds));
    if (fds == NULL) {
        return -1; /* OOM building the poll set: a failed poll to the engine */
    }
    for (int i = 0; i < n; i++) {
        short ev = 0;
        if (scheduler->io_waiters[i].events & VELO_IO_READ) {
            ev |= POLLIN;
        }
        if (scheduler->io_waiters[i].events & VELO_IO_WRITE) {
            ev |= POLLOUT;
        }
        fds[i].fd = scheduler->io_waiters[i].fd;
        fds[i].events = ev;
        fds[i].revents = 0;
    }

    int has_wakeup = scheduler->wakeup_pipe[0] >= 0;
    int nfds = n;
    if (has_wakeup) {
        fds[n].fd = scheduler->wakeup_pipe[0];
        fds[n].events = POLLIN;
        fds[n].revents = 0;
        nfds = n + 1;
    }

    int ready;
    do {
        ready = poll(fds, (nfds_t)nfds, timeout_ms);
    } while (ready < 0 && errno == EINTR);

    if (ready <= 0) {
        free(fds);
        return ready; /* 0 = timeout, -1 = error */
    }

    /* Drain the wakeup pipe if it fired — it only exists to break the poll;
     * the waiter slots (0..n-1) are reported below, the wakeup slot is not. */
    if (has_wakeup && (fds[n].revents & POLLIN)) {
        char drain[64]; /* size arbitrary: the bytes are signals, discarded */
        while (read(scheduler->wakeup_pipe[0], drain, sizeof(drain)) > 0) {
            /* keep draining until EAGAIN */
        }
        io_wakeup_drained(scheduler);
    }

    for (int i = 0; i < n; i++) {
        short mask = (short)(fds[i].events | POLLHUP | POLLERR | POLLNVAL);
        hit[i] = (fds[i].revents & mask) != 0;
    }
    free(fds);
    return ready;
}

static void
io_backend_wakeup_create(velo_scheduler_t *scheduler)
{
    int p[2];
#if defined(__linux__)
    /* Both ends non-blocking and close-on-exec in the one syscall: a signal
     * must never block the writer, the drain reads until EAGAIN, and the
     * launcher forks. */
    int made = pipe2(p, O_NONBLOCK | O_CLOEXEC);
#else
    int made = pipe(p);
#endif
    if (made != 0) {
        VELO_WARNING(
            "velo_scheduler_io_init: wakeup pipe failed (%s); IO poll will "
            "use a bounded timeout instead of blocking",
            strerror(errno));
        return;
    }

#if !defined(__linux__)
    for (int i = 0; i < 2; i++) {
        int fl = fcntl(p[i], F_GETFL, 0);
        if (fl >= 0) {
            (void)fcntl(p[i], F_SETFL, fl | O_NONBLOCK);
        }
        int fd_flags = fcntl(p[i], F_GETFD, 0);
        if (fd_flags >= 0) {
            (void)fcntl(p[i], F_SETFD, fd_flags | FD_CLOEXEC);
        }
    }
#endif

    scheduler->wakeup_pipe[0] = p[0];
    scheduler->wakeup_pipe[1] = p[1];
}

static void
io_backend_wakeup_close(velo_scheduler_t *scheduler)
{
    if (scheduler->wakeup_pipe[0] >= 0) {
        (void)close(scheduler->wakeup_pipe[0]);
    }
    if (scheduler->wakeup_pipe[1] >= 0) {
        (void)close(scheduler->wakeup_pipe[1]);
    }
}

/* One byte makes the read end readable; a full pipe (EAGAIN) already holds
 * one. Single-byte writes are atomic, so this is safe from any thread. */
static bool
io_backend_wakeup_write(velo_scheduler_t *scheduler)
{
    char b = 0;
    ssize_t rc = write(scheduler->wakeup_pipe[1], &b, 1);
    return rc == 1 || errno == EAGAIN;
}

#else /* _WIN32: WSAPoll (DEC-129-3) */

/* winsock2.h BEFORE anything that could pull windows.h (the legacy winsock.h
 * collision). */
#include <winsock2.h>

#include "velo/core/thread.h" /* velo_thread_sleep_ns, _yield */
#include "velo/ipc.h" /* velo_ipc_pair, _set_nonblocking, VELO_IPC_PIPE_MARK */

/* The int fd is a truncated SOCKET (DEC-129-1, ipc.c's helper pair; this is
 * the read-back direction only). */
static SOCKET
io_sock(int fd)
{
    return (SOCKET)(uintptr_t)(unsigned)(fd & ~VELO_IPC_PIPE_MARK);
}

/* Windows parks SOCKETs only (DEC-129-6). WSAPoll FAILS THE WHOLE CALL
 * (WSAENOTSOCK) on a non-socket entry where poll(2) would flag one slot, and
 * a CRT fd (a file, a pipe, stdin) is not pollable by it at all — so a
 * non-socket is refused at registration, the same INVALID_ARGUMENT path a
 * negative fd takes. getsockopt(SO_TYPE) is the probe (measured: -1 +
 * WSAENOTSOCK on a non-socket). */
static bool
io_backend_fd_ok(int fd)
{
    int type = 0;
    int len = (int)sizeof(type);
    return getsockopt(io_sock(fd), SOL_SOCKET, SO_TYPE, (char *)&type, &len) ==
           0;
}

static int
io_backend_poll(velo_scheduler_t *scheduler, int n, int timeout_ms,
                unsigned char *hit)
{
    assert(n >= 0);
    WSAPOLLFD *fds = malloc((size_t)(n + 1) * sizeof(*fds));
    if (fds == NULL) {
        return -1; /* OOM building the poll set: a failed poll to the engine */
    }
    for (int i = 0; i < n; i++) {
        short ev = 0;
        /* POLLRDNORM / POLLWRNORM: the spellings MS documents for WSAPoll
         * (POLLPRI is WSAEINVAL there). */
        if (scheduler->io_waiters[i].events & VELO_IO_READ) {
            ev |= POLLRDNORM;
        }
        if (scheduler->io_waiters[i].events & VELO_IO_WRITE) {
            ev |= POLLWRNORM;
        }
        fds[i].fd = io_sock(scheduler->io_waiters[i].fd);
        fds[i].events = ev;
        fds[i].revents = 0;
    }

    int has_wakeup = scheduler->wakeup_pipe[0] >= 0;
    ULONG nfds = (ULONG)n;
    if (has_wakeup) {
        fds[n].fd = io_sock(scheduler->wakeup_pipe[0]);
        fds[n].events = POLLRDNORM;
        fds[n].revents = 0;
        nfds = (ULONG)n + 1;
    }

    int ready = WSAPoll(fds, nfds, timeout_ms);
    if (ready == SOCKET_ERROR) {
        int err = WSAGetLastError();
        ready = -1;
        if (err == WSAENOTSOCK) {
            /* THE WHOLE-CALL FAILURE (DEC-129-6's belt). Registration refuses
             * a non-socket, so this is a socket CLOSED UNDERNEATH a parked
             * task (legal: a program closes a Socket another task waits on;
             * POSIX wakes that waiter with POLLNVAL). Sweep the slots WSAPoll
             * flagged POLLNVAL — and, belt over belt, every slot that no
             * longer names a socket — and report them as hits, so the stale
             * waiter wakes (its read then fails normally) instead of the
             * engine re-polling a dead set forever. The healthy slots were
             * not polled this call; they stay parked and are polled next
             * tick. */
            ready = 0;
            for (int i = 0; i < n; i++) {
                hit[i] = (fds[i].revents & POLLNVAL) != 0 ||
                         !io_backend_fd_ok(scheduler->io_waiters[i].fd);
                ready += hit[i];
            }
            if (ready == 0) {
                ready = -1; /* nothing to blame: a genuine failure */
            }
        }
        free(fds);
        return ready;
    }

    /* Drain the wakeup end until WSAEWOULDBLOCK (it is non-blocking). */
    if (has_wakeup && (fds[n].revents & (POLLRDNORM | POLLHUP | POLLERR))) {
        char drain[64]; /* size arbitrary: the bytes are signals, discarded */
        while (recv(fds[n].fd, drain, (int)sizeof(drain), 0) > 0) {
            /* keep draining until WSAEWOULDBLOCK */
        }
        io_wakeup_drained(scheduler);
    }

    /* Scan revents EVEN WHEN WSAPoll answered 0. Measured under wine 10: a
     * set holding one closed socket AND a live one returns 0 (a "timeout")
     * yet flags the closed slot POLLNVAL — where real Windows fails the whole
     * call (the sweep above). Trusting the 0 would leave that waiter parked
     * on a dead handle forever; both shapes must reach the same wake. */
    int hits = 0;
    for (int i = 0; i < n; i++) {
        short mask = (short)(fds[i].events | POLLHUP | POLLERR | POLLNVAL);
        hit[i] = (fds[i].revents & mask) != 0;
        hits += hit[i];
    }
    free(fds);
    return ready > 0 ? ready : hits;
}

/* Attempts at the loopback pair before degrading. The pair
 * binds and connects on 127.0.0.1, so loopback port pressure (a busy box's
 * ephemeral range full of TIME_WAIT) can refuse it with WSAEADDRINUSE; that
 * pressure is transient, so a few short naps usually outlast it. */
#define IO_WAKEUP_PAIR_ATTEMPTS 4
#define IO_WAKEUP_PAIR_RETRY_NS 5000000ull /* 5 ms */
/* Attempts at one wakeup byte while send() answers WSAENOBUFS. */
#define IO_WAKEUP_WRITE_ATTEMPTS 8

/* The wakeup "pipe" is a velo_ipc_pair loopback pair, both ends non-blocking:
 * [0] sits in the poll set, [1] is what a signal sends one byte to. Creation
 * is retried (above); a final failure degrades exactly as on POSIX (a bounded
 * poll timeout — slower wakes, still correct; VELO_IO_WAKEUP_FORCE_FAIL
 * exercises it). */
static void
io_backend_wakeup_create(velo_scheduler_t *scheduler)
{
    int p[2];
    int rc = velo_ipc_pair(p);
    for (int attempt = 1; rc != 0 && attempt < IO_WAKEUP_PAIR_ATTEMPTS;
         attempt++) {
        velo_thread_sleep_ns(IO_WAKEUP_PAIR_RETRY_NS);
        rc = velo_ipc_pair(p);
    }
    if (rc != 0) {
        VELO_WARNING("velo_scheduler_io_init: wakeup socket pair failed "
                     "(WSA %d, %d attempts); IO poll will use a bounded "
                     "timeout instead of blocking",
                     WSAGetLastError(), IO_WAKEUP_PAIR_ATTEMPTS);
        return;
    }
    if (velo_ipc_set_nonblocking(p[0]) != 0 ||
        velo_ipc_set_nonblocking(p[1]) != 0) {
        VELO_WARNING("velo_scheduler_io_init: wakeup pair FIONBIO failed "
                     "(WSA %d); IO poll will use a bounded timeout instead of "
                     "blocking",
                     WSAGetLastError());
        velo_ipc_close_abortive(p[0]);
        velo_ipc_close_abortive(p[1]);
        return;
    }
    scheduler->wakeup_pipe[0] = p[0];
    scheduler->wakeup_pipe[1] = p[1];
}

static void
io_backend_wakeup_close(velo_scheduler_t *scheduler)
{
    /* Abortive: a graceful close leaves the loopback port in TIME_WAIT for
     * minutes, and a process that starts and stops schedulers in a loop
     * fills the box's whole ephemeral range with them. */
    for (int i = 0; i < 2; i++) {
        if (scheduler->wakeup_pipe[i] >= 0) {
            velo_ipc_close_abortive(scheduler->wakeup_pipe[i]);
        }
    }
}

/* The POSIX contract: a 1-byte send on a connected stream socket is atomic
 * and safe from any thread; a full buffer (WSAEWOULDBLOCK) already holds a
 * byte. A loopback send is a kernel round trip of microseconds, which is why
 * the caller coalesces. */
static bool
io_backend_wakeup_write(velo_scheduler_t *scheduler)
{
    char b = 0;
    /* WSAENOBUFS is transient: retry a few times, since a failed write also
     * loses every signal that coalesced into it (velo_scheduler_io_wakeup_
     * signal). */
    for (int attempt = 0; attempt < IO_WAKEUP_WRITE_ATTEMPTS; attempt++) {
        if (send(io_sock(scheduler->wakeup_pipe[1]), &b, 1, 0) == 1) {
            return true;
        }
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) {
            return true;
        }
        if (err != WSAENOBUFS) {
            return false;
        }
        velo_thread_yield();
    }
    return false;
}

#endif /* _WIN32 */

/* ==========================================================================
 * Registry (platform-neutral: ONE copy of the cancel set + finalizer)
 * ========================================================================== */

/* Grow the IO-waiter registry if full (single-owner — only this scheduler's
 * thread touches it, so no lock). First wait allocates
 * VELO_CONFIG_MAX_IO_WAITERS slots and it doubles beyond, so a typical load
 * never reallocs but the count is not a hard ceiling. false on OOM. */
static bool
io_waiters_reserve(velo_scheduler_t *sched)
{
    if (sched->io_waiter_count < sched->io_waiter_cap) {
        return true;
    }
    int newcap = sched->io_waiter_cap == 0 ? VELO_CONFIG_MAX_IO_WAITERS
                                           : sched->io_waiter_cap * 2;
    velo_io_waiter_t *grown =
        realloc(sched->io_waiters, (size_t)newcap * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    sched->io_waiters = grown;
    sched->io_waiter_cap = newcap;
    return true;
}

/* A REGISTRY-ONLY bit in velo_io_waiter_t.events marking an fd-OR-message
 * park (velo__io_wait_receive). Never seen by a backend: both
 * io_backend_poll arms translate only VELO_IO_READ / VELO_IO_WRITE into poll
 * flags. It exists so every removal path can keep io_receive_waiters exact. */
#define IO_WAITER_OR_RECEIVE 0x100
_Static_assert((IO_WAITER_OR_RECEIVE & (VELO_IO_READ | VELO_IO_WRITE)) == 0,
               "the receive mark must not collide with a VELO_IO_* bit");

bool
velo_io_waiter_is_receive(const velo_io_waiter_t *waiter)
{
    return waiter != NULL && (waiter->events & IO_WAITER_OR_RECEIVE) != 0;
}

/* Drop slot @p w's share of io_receive_waiters, if it is a receive park. Every
 * removal path (cancel, the poll's wake, fini) calls this exactly once per
 * entry it removes. */
static void
io_waiter_forget(velo_scheduler_t *sched, const velo_io_waiter_t *w)
{
    if (velo_io_waiter_is_receive(w)) {
        assert(sched->io_receive_waiters > 0);
        sched->io_receive_waiters--;
    }
}

/* Register (fd, events, self) in the scheduler's waiter registry, holding one
 * reference while parked. The caller has already validated fd/events and that
 * there is room. velo_scheduler_io_poll drops the reference on wake,
 * velo_scheduler_io_cancel on a rival wake, and velo_scheduler_destroy releases
 * any that remain. */
static void
io_register_waiter(velo_scheduler_t *sched, velo_task_header_t *self, int fd,
                   int events)
{
    velo_ref_inc(&self->refc);
    int slot = sched->io_waiter_count++;
    sched->io_waiters[slot].fd = fd;
    sched->io_waiters[slot].events = events;
#if defined(__APPLE__)
    struct stat st;
    if ((events & VELO_IO_READ) != 0 && fstat(fd, &st) == 0 &&
        (S_ISFIFO(st.st_mode) || S_ISCHR(st.st_mode))) {
        sched->io_waiters[slot].events |= IO_WAITER_FIFO_READ;
    }
#endif
    sched->io_waiters[slot].task = self;
    if ((events & IO_WAITER_OR_RECEIVE) != 0) {
        sched->io_receive_waiters++;
    }
}

velo_task_status_t
velo__io_wait(velo_task_header_t *self, int fd, int events)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    if (fd < 0 || (events & (VELO_IO_READ | VELO_IO_WRITE)) == 0) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait: invalid fd or events");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    /* Always true on POSIX; on Windows a non-socket is refused (DEC-129-6). */
    if (!io_backend_fd_ok(fd)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait: not a socket");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Register on the scheduler whose thread is running this task — the one the
     * engine drives and polls. Using the running scheduler (not the task_id
     * home bits) is robust: a task may call this before its home is assigned,
     * and a running task is always owned by the current thread's scheduler. */
    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    if (!io_waiters_reserve(sched)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_IO_WAITERS_FULL,
                             "velo__io_wait: IO waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    io_register_waiter(sched, self, fd, events);
    self->sched_state = VELO_TASK_STATUS_BLOCKED;
    return VELO_TASK_STATUS_BLOCKED;
}

velo_task_status_t
velo__io_wait_timeout(velo_task_header_t *self, int fd, int events,
                      uint32_t timeout_ms)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    if (fd < 0 || (events & (VELO_IO_READ | VELO_IO_WRITE)) == 0) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait_timeout: invalid fd or events");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    /* Always true on POSIX; on Windows a non-socket is refused (DEC-129-6). */
    if (!io_backend_fd_ok(fd)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait_timeout: not a socket");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait_timeout: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Need room in both registries before committing either, so a partial
     * registration never needs rolling back (grow now, not mid-registration).
     */
    if (!io_waiters_reserve(sched)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_IO_WAITERS_FULL,
                             "velo__io_wait_timeout: IO waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    /* Arm the timer first: it is the one that can still fail (capacity), and it
     * leaves nothing to undo if it does. */
    if (!velo_scheduler_timer_try_arm(sched, self, timeout_ms)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_TIMERS_FULL,
                             "velo__io_wait_timeout: timer heap OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    io_register_waiter(sched, self, fd, events);

    self->sched_state = VELO_TASK_STATUS_BLOCKED;
    return VELO_TASK_STATUS_BLOCKED;
}

velo_task_status_t
velo__io_wait_receive(velo_task_header_t *self, int fd, int events,
                      uint32_t timeout_ms)
{
    if (!self) {
        return VELO_TASK_STATUS_FAILURE;
    }

    if (fd < 0 || (events & (VELO_IO_READ | VELO_IO_WRITE)) == 0) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait_receive: invalid fd or events");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    /* Always true on POSIX; on Windows a non-socket is refused (DEC-129-6). */
    if (!io_backend_fd_ok(fd)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait_receive: not a socket");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    velo_scheduler_t *sched = velo_scheduler_self();
    if (!sched) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "velo__io_wait_receive: no running scheduler");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* Room in the IO registry first, then the timer (the one that can still
     * fail and leaves nothing to undo) — velo__io_wait_timeout's order, so a
     * partial registration never needs rolling back. */
    if (!io_waiters_reserve(sched)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_IO_WAITERS_FULL,
                             "velo__io_wait_receive: IO waiter registry OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }
    if (timeout_ms != 0 &&
        !velo_scheduler_timer_try_arm(sched, self, timeout_ms)) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_TIMERS_FULL,
                             "velo__io_wait_receive: timer heap OOM");
        self->sched_state = VELO_TASK_STATUS_FAILURE;
        return VELO_TASK_STATUS_FAILURE;
    }

    /* A LIGHT task can never be a message target, so there is no receive
     * half to arm: the plain fd (+ timer) wait is the whole park. */
    if (velo_task_mailbox_of(self) == NULL) {
        io_register_waiter(sched, self, fd, events);
        self->sched_state = VELO_TASK_STATUS_BLOCKED;
        return VELO_TASK_STATUS_BLOCKED;
    }

    /* BLOCKED_RECEIVE is what makes velo_task_wake_on_message wake us; the
     * marked registry entry is what makes that wake cancel the fd half (and
     * the fd/timer wakes already cancel each other and leave the
     * BLOCKED_RECEIVE state behind, so a late message is a no-op wake). */
    io_register_waiter(sched, self, fd, events | IO_WAITER_OR_RECEIVE);
    self->sched_state = VELO_TASK_STATUS_BLOCKED_RECEIVE;
    return VELO_TASK_STATUS_BLOCKED_RECEIVE;
}

void
velo_scheduler_io_cancel(velo_scheduler_t *scheduler, velo_task_header_t *task)
{
    if (!scheduler || !task || scheduler->io_waiter_count == 0) {
        return;
    }

    /* A task has at most one fd waiter; find it, compact the array down over
     * the hole, and drop the parked reference. */
    for (int i = 0; i < scheduler->io_waiter_count; i++) {
        if (scheduler->io_waiters[i].task != task) {
            continue;
        }
        io_waiter_forget(scheduler, &scheduler->io_waiters[i]);
        int last = --scheduler->io_waiter_count;
        if (i != last) {
            scheduler->io_waiters[i] = scheduler->io_waiters[last];
        }
        velo_task_release(task);
        return;
    }
}

bool
velo_scheduler_has_io(const velo_scheduler_t *scheduler)
{
    return scheduler != NULL && scheduler->io_waiter_count > 0;
}

int
velo_scheduler_io_poll(velo_scheduler_t *scheduler, int timeout_ms)
{
    if (!scheduler || scheduler->io_waiter_count == 0) {
        return 0;
    }

    /* Only this thread mutates the registry, so the count is stable across
     * the call. The backend snapshots it into its own poll set (+1 slot for
     * the wakeup end, so a cross-core event can break the poll) and marks
     * hit[i] per ready slot. This is the idle/wait path, not the hot
     * dispatch path, so per-poll allocations are fine. */
    int n = scheduler->io_waiter_count;
    unsigned char *hit = calloc((size_t)n, sizeof(*hit));
    if (hit == NULL) {
        return -1; /* OOM building the poll set: a failed poll to the engine */
    }

    /* Without a wakeup end only an fd of the set breaks the poll, so cap any
     * timeout above the fallback, a pending timer's deadline included: the
     * cap is the latency of a cross-core enqueue here. */
    int eff_timeout = timeout_ms;
    if (scheduler->wakeup_pipe[0] < 0 &&
        (timeout_ms < 0 || timeout_ms > VELO_CONFIG_IO_POLL_TIMEOUT_MS)) {
        eff_timeout = VELO_CONFIG_IO_POLL_TIMEOUT_MS;
    }

    int ready = io_backend_poll(scheduler, n, eff_timeout, hit);
    if (ready <= 0) {
        free(hit);
        return ready; /* 0 = timeout, -1 = error */
    }

    /* Stable forward compaction: wake ready waiters, keep the rest by copying
     * them down to a write cursor. hit[] stays index-aligned with the original
     * io_waiters[] because every write lands at w <= i (never a future slot).
     */
    int woken = 0;
    int w = 0;
    for (int i = 0; i < n; i++) {
        if (hit[i]) {
            velo_task_header_t *task = scheduler->io_waiters[i].task;
            io_waiter_forget(scheduler, &scheduler->io_waiters[i]);
            /* The fd won the race: clear any timeout flag and cancel a paired
             * timer so it cannot also wake this now-running task. (An
             * fd-OR-message park's mailbox half needs no cancel: READY below
             * leaves BLOCKED_RECEIVE behind, so a later message is a no-op
             * wake, and the queue unlinks it from the mailbox-parked list.) */
            task->timed_out = 0;
            velo_scheduler_timer_cancel(scheduler, task);
            task->sched_state = VELO_TASK_STATUS_READY;
            velo_scheduler_queue_task(scheduler, task); /* takes its own ref */
            velo_task_release(task); /* drop the parked ref */
            woken++;
        } else {
            if (w != i) {
                scheduler->io_waiters[w] = scheduler->io_waiters[i];
            }
            w++;
        }
    }
    scheduler->io_waiter_count = w;

    free(hit);
    return woken;
}

void
velo_scheduler_io_init(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }

    scheduler->wakeup_pipe[0] = -1;
    scheduler->wakeup_pipe[1] = -1;
    atomic_store_explicit(&scheduler->wakeup_pending, 0, memory_order_relaxed);
    scheduler->io_receive_waiters = 0;
    /* VELO_IO_WAKEUP_FORCE_FAIL (env, a test seam like
     * VELO_FILE_ROOT_FORCE_FALLBACK): skip the pair as if its creation had
     * failed, so the degraded bounded-poll mode — otherwise reached only
     * under loopback port pressure on Windows — is testable on
     * demand. */
    if (getenv("VELO_IO_WAKEUP_FORCE_FAIL") != NULL) {
        VELO_WARNING("velo_scheduler_io_init: wakeup pair creation forced to "
                     "fail (VELO_IO_WAKEUP_FORCE_FAIL); IO poll will use a "
                     "bounded timeout instead of blocking");
        return;
    }
    io_backend_wakeup_create(scheduler);
}

void
velo_scheduler_io_fini(velo_scheduler_t *scheduler)
{
    if (!scheduler) {
        return;
    }

    /* Release the references held for tasks still parked on fd readiness. They
     * are off every ready queue, so this is their only release path at
     * teardown; the scheduler's drain loop would otherwise miss them. */
    for (int i = 0; i < scheduler->io_waiter_count; i++) {
        velo_task_header_t *task = scheduler->io_waiters[i].task;
        /* LEAVE THE REGISTRY BEFORE THE RELEASE, not after (backlog #64).
         * These decs may drop the last reference and FREE the task, and an
         * unregister appended afterwards would read task_id out of freed
         * memory inside its own identity guard. The scheduler's ready-band
         * drain has always done it in this order; the three park finalizers
         * never unregistered at all, so a task parked on an fd at teardown was
         * freed with g_velo_task_registry still naming it. */
        velo_task_unregister_task(task);
        /* Cut the JOIN-PIN cycle before the releases below: a nursery owner
         * parked here (an fd wait inside an open scope) is pinned by its own
         * nursery, and nothing can ever run its `terminate:` to fini it. Safe
         * at this position — the park reference dropped below still holds the
         * memory through the walk. */
        velo_nursery_teardown_scopes(task);
        /* Also release an unwinding reference: velo_task_destroy is never
         * called on a parked task, so this is its only release path. */
        velo_task_release_unwinding(task);
        velo_task_release(task);
    }
    free(scheduler->io_waiters);
    scheduler->io_waiters = NULL;
    scheduler->io_receive_waiters = 0;
    scheduler->io_waiter_count = 0;
    scheduler->io_waiter_cap = 0;

    io_backend_wakeup_close(scheduler);
    scheduler->wakeup_pipe[0] = -1;
    scheduler->wakeup_pipe[1] = -1;
}

int
velo_scheduler_io_wait_wakeup(velo_scheduler_t *scheduler, int timeout_ms)
{
    if (scheduler == NULL) {
        return -1;
    }
    if (scheduler->wakeup_pipe[0] < 0) {
        /* Nothing to poll (WSAPoll refuses an empty set): a bounded nap. */
        int ms = timeout_ms < 0 || timeout_ms > VELO_CONFIG_IO_POLL_TIMEOUT_MS
                     ? VELO_CONFIG_IO_POLL_TIMEOUT_MS
                     : timeout_ms;
        velo_thread_sleep_ns((uint64_t)ms * 1000000ull);
        return 0;
    }
    /* No waiter slots: the backend polls the wakeup end alone and drains it.
     * The hit array is never indexed with n == 0. */
    unsigned char unused = 0;
    return io_backend_poll(scheduler, 0, timeout_ms, &unused);
}

void
velo_scheduler_io_wakeup_signal(velo_scheduler_t *scheduler)
{
    if (!scheduler || scheduler->wakeup_pipe[1] < 0) {
        return;
    }
    /* COALESCED on every platform: while a byte is pending (written, not yet
     * drained) a signal writes none. A remote future resolve and every paired
     * enqueue signal, and an engine that never polls never drains, so after
     * the first byte the rest cost one exchange instead of a syscall. The
     * seq_cst exchange pairs with io_wakeup_drained's re-arm and fence. */
    if (atomic_exchange_explicit(&scheduler->wakeup_pending, 1,
                                 memory_order_seq_cst) != 0) {
        return;
    }
    if (!io_backend_wakeup_write(scheduler)) {
        /* No byte went in: re-arm, or every later signal would be lost. A
         * signal that coalesced while this write failed is lost; a write
         * fails only on a broken or closing pair (the backends retry a
         * transient failure). */
        atomic_store_explicit(&scheduler->wakeup_pending, 0,
                              memory_order_seq_cst);
    }
}

/* ----------------------------------------------------------------------------
 * Manifest-checked entry points (platform-independent: they only enforce the
 * task's declared I/O capabilities, then delegate to the primitives above).
 * ------------------------------------------------------------------------- */

/* Enforce the I/O manifest: a task may only wait for access it declared in its
 * VELO_TASK_INFO. A violation is a programming error (assert in debug); in
 * release we warn and still wait, so behavior is otherwise unchanged. */
static void
io_check_manifest(const velo_task_info_t *info, int events)
{
    bool allowed = velo_task_io_allowed(info, events);
    if (!allowed) {
        VELO_WARNING(
            "VELO_TASK_IO_WAIT: events 0x%x not within the declared I/O "
            "manifest of \"%s\"",
            (unsigned)events,
            (info != NULL && info->name != NULL) ? info->name : "?");
        assert(allowed && "I/O access not declared in VELO_TASK_INFO");
    }
}

velo_task_status_t
velo__io_wait_checked(const velo_task_info_t *info, velo_task_header_t *self,
                      int fd, int events)
{
    io_check_manifest(info, events);
    return velo__io_wait(self, fd, events);
}

velo_task_status_t
velo__io_wait_timeout_checked(const velo_task_info_t *info,
                              velo_task_header_t *self, int fd, int events,
                              uint32_t timeout_ms)
{
    io_check_manifest(info, events);
    return velo__io_wait_timeout(self, fd, events, timeout_ms);
}

velo_task_status_t
velo__io_wait_receive_checked(const velo_task_info_t *info,
                              velo_task_header_t *self, int fd, int events,
                              uint32_t timeout_ms)
{
    io_check_manifest(info, events);
    return velo__io_wait_receive(self, fd, events, timeout_ms);
}
