/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file stop_signal.c
 * @brief The stop signals' handler and watcher (see velo/stop_signal.h).
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* pipe2 */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/stop_signal.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#endif

#include "velo/chan.h"
#include "velo/config.h"
#include "velo/core/launcher_hook.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/exit_restore.h"
#include "velo/launcher.h"
#include "velo/timer.h"

/* How long a hard exit waits for stdout: a thread stuck writing holds its
 * lock, and the exit must not wait on what it is ending. */
#define STOP_SIGNAL_FLUSH_WAIT_MS 200u

/* The watcher's wait: a signal number, or one of these. */
#define STOP_SIGNAL_POST_QUIT 0
/* Not a signal: the watcher re-reads its deadline (an exit() armed it). */
#define STOP_SIGNAL_POST_REARM 20
#define STOP_SIGNAL_WAIT_TIMEOUT (-1)

/* Nonzero from the first stop on: the status the process ends with. The
 * handler reads it, so it is what makes a signal a second one. */
static atomic_int g_status;
static atomic_bool g_installed;
/* exit(code): 0 free, 1 claimed by the first caller, 2 code published. */
static atomic_int g_exit_state;
static atomic_int g_exit_code;
static atomic_bool g_exit_set_budget;
static _Atomic(velo_stop_signal_taker_fn) g_taker;
static _Atomic(void *) g_taker_ctx;

/* Guards the engine request against the teardown. */
static velo_mutex_t *g_engine_lock;
static bool g_engines_gone;
static int g_clusters; /* Under g_engine_lock: those watching and not gone. */
static velo_thread_t g_watcher;
static atomic_bool g_watching;
/* When the process goes, once a stop runs; 0 before. Only ever raised. */
static _Atomic uint64_t g_exit_at_ms;
/* What uninstall must take back; the watcher's until it is joined. */
static bool g_stop_requested;
static bool g_set_budget;

/* THE LISTENERS: which channel takes which signal, one entry per pair. A
 * spinlock and not g_engine_lock, which exists only while installed: a
 * channel's free withdraws it at any time. The watcher sends under it, so a
 * free never races a send. */
typedef struct stop_signal_listener {
    struct velo_chan *chan;
    int signo;
} stop_signal_listener_t;

static atomic_flag g_listen_lock = ATOMIC_FLAG_INIT;
static stop_signal_listener_t *g_listeners;
static size_t g_nlisteners;
static size_t g_listeners_cap;
static atomic_size_t g_listener_count; /* g_nlisteners, read off the lock */

/* What the listeners did with a signal. */
#define STOP_SIGNAL_NOT_HEARD 0 /* none listens: the taker, then a stop */
#define STOP_SIGNAL_HEARD 1     /* sent to at least one */
#define STOP_SIGNAL_UNHEARD 2   /* each still holds the last one */

#if defined(_WIN32)

/* Set bits are posted codes. The handler thread cannot block on a pipe write
 * it has no need of: a word and an event hold all there is to say. */
static atomic_uint g_posted;
static HANDLE g_wake_event;

static void
stop_signal_post(int code)
{
    atomic_fetch_or(&g_posted, 1u << code);
    SetEvent(g_wake_event);
}

static int
stop_signal_wait(uint64_t timeout_ms)
{
    for (;;) {
        unsigned posted = atomic_load(&g_posted);
        if (posted != 0) {
            /* From the top: the quit, code 0, must not pass a signal. */
            int code = 31;
            while ((posted & (1u << code)) == 0) {
                code--;
            }
            atomic_fetch_and(&g_posted, ~(1u << code));
            return code;
        }
        DWORD wait =
            timeout_ms == UINT64_MAX
                ? INFINITE
                : (timeout_ms > 0x7fffffffu ? 0x7fffffffu : (DWORD)timeout_ms);
        if (WaitForSingleObject(g_wake_event, wait) != WAIT_OBJECT_0) {
            return STOP_SIGNAL_WAIT_TIMEOUT;
        }
    }
}

static bool
stop_signal_wake_open(void)
{
    atomic_store(&g_posted, 0);
    g_wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    return g_wake_event != NULL;
}

static void
stop_signal_wake_close(void)
{
    CloseHandle(g_wake_event);
    g_wake_event = NULL;
}

static void
stop_signal_exit_now(int status)
{
    velo_exit_restore_run();
    TerminateProcess(GetCurrentProcess(), (UINT)status);
}

/* Windows runs this on a new thread per event. Returning from the close event
 * ends the process, so that one stays until the stop has ended it. */
static BOOL WINAPI
stop_signal_on_ctrl(DWORD event)
{
    switch (event) {
    case CTRL_C_EVENT:
        velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
        return TRUE;
    case CTRL_BREAK_EVENT:
        velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
        return TRUE;
    case CTRL_CLOSE_EVENT:
        velo_stop_signal_deliver(VELO_STOP_SIGNAL_HUP);
        Sleep(INFINITE);
        return TRUE;
    default:
        return FALSE;
    }
}

static void
stop_signal_handlers_set(void)
{
    SetConsoleCtrlHandler(stop_signal_on_ctrl, TRUE);
}

static void
stop_signal_handlers_restore(void)
{
    SetConsoleCtrlHandler(stop_signal_on_ctrl, FALSE);
}

/* No SIGUSR1 on Windows: nothing takes it. */
static void
stop_signal_usr1_sync_locked(void)
{
}

#else /* POSIX */

/* The self-pipe, one byte per code. */
static int g_wake[2] = {-1, -1};

static const int g_signals[] = {SIGINT, SIGTERM, SIGHUP};
#define STOP_SIGNAL_COUNT (sizeof(g_signals) / sizeof(g_signals[0]))
/* What each was, and whether this file replaced it. */
static struct sigaction g_was[STOP_SIGNAL_COUNT];
static bool g_replaced[STOP_SIGNAL_COUNT];
/* SIGUSR1's, under the listeners' lock: replaced only while a channel takes
 * it. */
static struct sigaction g_usr1_was;
static bool g_usr1_replaced;

static void
stop_signal_post(int code)
{
    unsigned char byte = (unsigned char)code;
    ssize_t n;
    do {
        n = write(g_wake[1], &byte, 1);
    } while (n < 0 && errno == EINTR);
}

static int
stop_signal_wait(uint64_t timeout_ms)
{
    int wait = timeout_ms == UINT64_MAX
                   ? -1
                   : (timeout_ms > 0x7fffffffu ? 0x7fffffff : (int)timeout_ms);
    struct pollfd pfd = {g_wake[0], POLLIN, 0};
    int ready = poll(&pfd, 1, wait);
    if (ready <= 0) {
        return STOP_SIGNAL_WAIT_TIMEOUT;
    }
    unsigned char byte = 0;
    return read(g_wake[0], &byte, 1) == 1 ? (int)byte
                                          : STOP_SIGNAL_WAIT_TIMEOUT;
}

static bool
stop_signal_wake_open(void)
{
#if defined(__linux__)
    if (pipe2(g_wake, O_CLOEXEC | O_NONBLOCK) != 0) {
        return false;
    }
#else
    if (pipe(g_wake) != 0) {
        return false;
    }
    for (int i = 0; i < 2; i++) {
        fcntl(g_wake[i], F_SETFD, FD_CLOEXEC);
        fcntl(g_wake[i], F_SETFL, O_NONBLOCK);
    }
#endif
    return true;
}

static void
stop_signal_wake_close(void)
{
    close(g_wake[0]);
    close(g_wake[1]);
    g_wake[0] = -1;
    g_wake[1] = -1;
}

static void
stop_signal_exit_now(int status)
{
    velo_exit_restore_run();
    _exit(status);
}

static void
stop_signal_on_signal(int signo)
{
    int saved = errno;
    velo_stop_signal_deliver(signo);
    errno = saved;
}

/* SIGUSR1's number is the platform's (30 on macOS); the code is Linux's. */
static void
stop_signal_on_usr1(int signo)
{
    (void)signo;
    int saved = errno;
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_USR1);
    errno = saved;
}

/* Replaces @p signo's action with @p handler if it is the default, saving it
 * in @p was. */
static bool
stop_signal_replace_default(int signo, void (*handler)(int),
                            struct sigaction *was)
{
    struct sigaction sa = {0};
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    /* A taken signal must not fail a blocking call the program is in. */
    sa.sa_flags = SA_RESTART;
    return sigaction(signo, NULL, was) == 0 && was->sa_handler == SIG_DFL &&
           sigaction(signo, &sa, NULL) == 0;
}

static void
stop_signal_handlers_set(void)
{
    for (size_t i = 0; i < STOP_SIGNAL_COUNT; i++) {
        g_replaced[i] = stop_signal_replace_default(
            g_signals[i], stop_signal_on_signal, &g_was[i]);
    }
}

static void
stop_signal_handlers_restore(void)
{
    for (size_t i = 0; i < STOP_SIGNAL_COUNT; i++) {
        if (g_replaced[i]) {
            sigaction(g_signals[i], &g_was[i], NULL);
            g_replaced[i] = false;
        }
    }
}

/* Under the listeners' lock: does a channel take SIGUSR1? */
static bool
stop_signal_usr1_taken_locked(void)
{
    for (size_t i = 0; i < g_nlisteners; i++) {
        if (g_listeners[i].signo == VELO_STOP_SIGNAL_USR1) {
            return true;
        }
    }
    return false;
}

/* Under the listeners' lock: SIGUSR1's handler is in while a watcher runs and
 * a channel takes it, so an untaken one keeps its previous action. Once a stop
 * began it stays until the run ends: a channel freed by the drain must not
 * hand a late SIGUSR1 the default action, which would cut the drain short. */
static void
stop_signal_usr1_sync_locked(void)
{
    bool want = atomic_load(&g_installed) && atomic_load(&g_watching) &&
                (stop_signal_usr1_taken_locked() ||
                 (g_usr1_replaced && atomic_load(&g_status) != 0));
    if (want && !g_usr1_replaced) {
        g_usr1_replaced = stop_signal_replace_default(
            SIGUSR1, stop_signal_on_usr1, &g_usr1_was);
    } else if (!want && g_usr1_replaced) {
        sigaction(SIGUSR1, &g_usr1_was, NULL);
        g_usr1_replaced = false;
    }
}

#endif

static uint64_t
stop_signal_now_ms(void)
{
    return velo_clock_host_ns() / 1000000u;
}

static void *
stop_signal_flush_main(void *arg)
{
    atomic_bool *done = arg;
    (void)fflush(stdout);
    atomic_store(done, true);
    return NULL;
}

/* The deadline's exit. What the program printed is the one thing worth a wait,
 * on a thread of its own: the lock may be held by the writer that is stuck. */
static void
stop_signal_hard_exit(int status)
{
    static atomic_bool flushed;
    velo_thread_t flusher;
    if (velo_thread_spawn(&flusher, stop_signal_flush_main, &flushed) == 0) {
        (void)velo_thread_detach(&flusher);
        uint64_t give_up = stop_signal_now_ms() + STOP_SIGNAL_FLUSH_WAIT_MS;
        while (!atomic_load(&flushed) && stop_signal_now_ms() < give_up) {
            velo_thread_sleep_ns(1000000u);
        }
    }
    stop_signal_exit_now(status);
}

static void
stop_signal_raise_exit_at(uint64_t at_ms)
{
    uint64_t was = atomic_load(&g_exit_at_ms);
    while (was < at_ms &&
           !atomic_compare_exchange_weak(&g_exit_at_ms, &was, at_ms)) {
    }
}

static void
stop_signal_begin(int signo)
{
    atomic_store(&g_status, 128 + signo);
    uint32_t budget_ms = velo_engine_shutdown_deadline_ms();
    if (budget_ms == 0) {
        budget_ms =
            VELO_CONFIG_STOP_SIGNAL_DRAIN_MS - VELO_CONFIG_STOP_DRAIN_GRACE_MS;
        velo_engine_set_shutdown_deadline_ms(budget_ms);
        g_set_budget = true;
    }
    velo_mutex_lock(g_engine_lock);
    if (!g_engines_gone) {
        velo_engine_request_global_shutdown();
        g_stop_requested = true;
    }
    velo_mutex_unlock(g_engine_lock);
    stop_signal_raise_exit_at(stop_signal_now_ms() + (uint64_t)budget_ms +
                              VELO_CONFIG_STOP_DRAIN_GRACE_MS +
                              VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS);
}

static void
stop_signal_listen_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_listen_lock,
                                             memory_order_acquire)) {
        /* The holder may be sending, which wakes another thread. */
        velo_thread_yield();
    }
}

static void
stop_signal_listen_unlock(void)
{
    atomic_flag_clear_explicit(&g_listen_lock, memory_order_release);
}

/* Offers @p signo to the channels that take it. The engine lock keeps the wake
 * a send issues off a torn-down scheduler. */
static int
stop_signal_offer_listeners(int signo)
{
    if (atomic_load(&g_listener_count) == 0) {
        return STOP_SIGNAL_NOT_HEARD;
    }
    int verdict = STOP_SIGNAL_NOT_HEARD;
    velo_mutex_lock(g_engine_lock);
    if (!g_engines_gone) {
        stop_signal_listen_lock();
        for (size_t i = 0; i < g_nlisteners; i++) {
            if (g_listeners[i].signo != signo) {
                continue;
            }
            struct velo_chan *chan = g_listeners[i].chan;
            if (velo_chan_is_closed(chan)) {
                continue; /* closed: listens no more */
            }
            if (velo_chan_len(chan) == 0 && velo_chan_send_raw(chan, signo)) {
                verdict = STOP_SIGNAL_HEARD;
            } else if (verdict == STOP_SIGNAL_NOT_HEARD) {
                verdict = STOP_SIGNAL_UNHEARD;
            }
        }
        stop_signal_listen_unlock();
    }
    velo_mutex_unlock(g_engine_lock);
    return verdict;
}

/* What the process ends with when the deadline cuts it short: exit()'s code,
 * else the signal's 128 + signo. */
static int
stop_signal_final_status(void)
{
    if (atomic_load(&g_exit_state) == 2) {
        return atomic_load(&g_exit_code);
    }
    return atomic_load(&g_status);
}

static void *
stop_signal_watcher_main(void *arg)
{
    (void)arg;
    for (;;) {
        uint64_t now = stop_signal_now_ms();
        uint64_t exit_at = atomic_load(&g_exit_at_ms);
        if (exit_at != 0 && now >= exit_at) {
            stop_signal_hard_exit(stop_signal_final_status());
        }
        int code = stop_signal_wait(exit_at != 0 ? exit_at - now : UINT64_MAX);
        if (code == STOP_SIGNAL_POST_QUIT) {
            return NULL;
        }
        if (code == STOP_SIGNAL_WAIT_TIMEOUT ||
            code == STOP_SIGNAL_POST_REARM) {
            continue;
        }
        int status = atomic_load(&g_status);
        if (status != 0) {
            if (code == VELO_STOP_SIGNAL_USR1) {
                continue; /* never a stop, nor a second signal */
            }
            /* Two signals in the pipe before the handler could tell. */
            stop_signal_exit_now(status);
        }
        int heard = stop_signal_offer_listeners(code);
        if (heard == STOP_SIGNAL_HEARD || code == VELO_STOP_SIGNAL_USR1) {
            continue; /* an unheard SIGUSR1 is dropped */
        }
        if (heard == STOP_SIGNAL_UNHEARD && code == VELO_STOP_SIGNAL_INT) {
            /* The program asked for Ctrl-C and has not read the last one. */
            atomic_store(&g_status, 128 + code);
            stop_signal_hard_exit(128 + code);
        }
        /* An unread TERM is the default stop: TERM asks for grace, so even
         * a program that does not answer gets its defers. */
        velo_stop_signal_taker_fn taker = atomic_load(&g_taker);
        if (taker != NULL && taker(code, atomic_load(&g_taker_ctx))) {
            continue;
        }
        stop_signal_begin(code);
    }
}

bool
velo_stop_signal_install(void)
{
    if (atomic_load(&g_installed)) {
        return true;
    }
    atomic_store(&g_status, 0);
    atomic_store(&g_exit_at_ms, 0);
    g_engines_gone = false;
    g_clusters = 0;
    if (!stop_signal_wake_open()) {
        return false;
    }
    g_engine_lock = velo_mutex_create();
    if (g_engine_lock == NULL) {
        stop_signal_wake_close();
        return false;
    }
    atomic_store(&g_watching, false);
    atomic_store(&g_installed, true);
    return true;
}

void
velo_stop_signal_watch(void)
{
    if (!atomic_load(&g_installed)) {
        return;
    }
    velo_mutex_lock(g_engine_lock);
    g_clusters++;
    velo_mutex_unlock(g_engine_lock);
    if (atomic_load(&g_watching)) {
        return;
    }
    /* No watcher, no handlers: a signal nothing reads would be lost. */
    if (velo_thread_spawn(&g_watcher, stop_signal_watcher_main, NULL) == 0) {
        atomic_store(&g_watching, true);
        stop_signal_handlers_set();
        stop_signal_listen_lock();
        stop_signal_usr1_sync_locked();
        stop_signal_listen_unlock();
    }
}

/* Restores the handlers and ends the watcher. A signal already in the wake is
 * seen before the quit, so a stop that raced this is in g_status afterwards. A
 * handler in flight on another thread may still post into the closed wake: its
 * signal lands as the run ends, and a stray byte is all it can cost. */
static void
stop_signal_disarm(void)
{
    if (!atomic_load(&g_installed)) {
        return;
    }
    stop_signal_handlers_restore();
    if (atomic_load(&g_watching)) {
        stop_signal_post(STOP_SIGNAL_POST_QUIT);
        (void)velo_thread_join(&g_watcher);
        atomic_store(&g_watching, false);
    }
    atomic_store(&g_installed, false);
    stop_signal_listen_lock();
    stop_signal_usr1_sync_locked();
    stop_signal_listen_unlock();
    velo_mutex_destroy(g_engine_lock);
    stop_signal_wake_close();
}

int
velo_stop_signal_finish(void)
{
    if (!atomic_load(&g_installed)) {
        return 0;
    }
    if (atomic_load(&g_status) == 0) {
        stop_signal_disarm();
    }
    int status = atomic_load(&g_status);
    if (status != 0) {
        /* The children's grace is its own: the drain's clock must not cut it.
         */
        stop_signal_raise_exit_at(stop_signal_now_ms() +
                                  VELO_LAUNCHER_GRACE_MS +
                                  VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS);
        velo_launcher_hook_stop();
    }
    return status;
}

void
velo_stop_signal_request_exit(int code)
{
    int free_state = 0;
    if (!atomic_compare_exchange_strong(&g_exit_state, &free_state, 1)) {
        return; /* the first exit wins */
    }
    atomic_store(&g_exit_code, code & 0xff);
    if (velo_engine_shutdown_deadline_ms() == 0) {
        velo_engine_set_shutdown_deadline_ms(VELO_CONFIG_STOP_SIGNAL_DRAIN_MS -
                                             VELO_CONFIG_STOP_DRAIN_GRACE_MS);
        atomic_store(&g_exit_set_budget, true);
    }
    atomic_store(&g_exit_state, 2);
    velo_engine_request_global_shutdown();
    if (atomic_load(&g_watching)) {
        /* The signal path's backstop: a task that never parks, or a blocking
         * call, cannot hold the exit past the budget. */
        stop_signal_raise_exit_at(stop_signal_now_ms() +
                                  (uint64_t)velo_engine_shutdown_deadline_ms() +
                                  VELO_CONFIG_STOP_DRAIN_GRACE_MS +
                                  VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS);
        stop_signal_post(STOP_SIGNAL_POST_REARM);
    }
}

bool
velo_stop_signal_exit_status(int *code)
{
    if (atomic_load(&g_exit_state) != 2) {
        return false;
    }
    *code = atomic_load(&g_exit_code);
    return true;
}

void
velo_stop_signal_exit_clear(void)
{
    if (atomic_load(&g_exit_state) != 2) {
        return;
    }
    if (atomic_exchange(&g_exit_set_budget, false)) {
        velo_engine_set_shutdown_deadline_ms(0);
    }
    velo_engine_clear_global_shutdown();
    atomic_store(&g_exit_state, 0);
}

void
velo_stop_signal_uninstall(void)
{
    stop_signal_disarm();
    atomic_store(&g_status, 0);
    if (g_stop_requested) {
        velo_engine_clear_global_shutdown();
        g_stop_requested = false;
    }
    if (g_set_budget) {
        velo_engine_set_shutdown_deadline_ms(0);
        g_set_budget = false;
    }
}

void
velo_stop_signal_set_taker(velo_stop_signal_taker_fn taker, void *ctx)
{
    atomic_store(&g_taker_ctx, ctx);
    atomic_store(&g_taker, taker);
}

void
velo_stop_signal_deliver(int signo)
{
    if (!atomic_load(&g_watching)) {
        return;
    }
    int status = atomic_load(&g_status);
    if (status != 0) {
        if (signo == VELO_STOP_SIGNAL_USR1) {
            return;
        }
        stop_signal_exit_now(status);
    }
    stop_signal_post(signo);
}

void
velo_stop_signal_engines_gone(void)
{
    if (!atomic_load(&g_installed)) {
        return;
    }
    velo_mutex_lock(g_engine_lock);
    g_engines_gone = --g_clusters <= 0;
    velo_mutex_unlock(g_engine_lock);
}

/* The signals a program may take. */
static bool
stop_signal_is_catchable(int64_t signo)
{
#if !defined(_WIN32)
    if (signo == VELO_STOP_SIGNAL_USR1) {
        return true;
    }
#endif
    return signo == VELO_STOP_SIGNAL_INT || signo == VELO_STOP_SIGNAL_TERM;
}

/* Under the listeners' lock: the index of (@p chan, @p signo), or -1. */
static ptrdiff_t
stop_signal_find_locked(const struct velo_chan *chan, int64_t signo)
{
    for (size_t i = 0; i < g_nlisteners; i++) {
        if (g_listeners[i].chan == chan && g_listeners[i].signo == signo) {
            return (ptrdiff_t)i;
        }
    }
    return -1;
}

/* Under the listeners' lock: drops entry @p i, and the channel's mark once it
 * takes no signal. */
static void
stop_signal_drop_locked(size_t i)
{
    struct velo_chan *chan = g_listeners[i].chan;
    g_listeners[i] = g_listeners[--g_nlisteners];
    bool still = false;
    for (size_t j = 0; j < g_nlisteners && !still; j++) {
        still = g_listeners[j].chan == chan;
    }
    if (!still) {
        atomic_store(&chan->stop_listener, false);
    }
}

/* Under the listeners' lock, after a removal. */
static void
stop_signal_shrink_locked(void)
{
    atomic_store(&g_listener_count, g_nlisteners);
    stop_signal_usr1_sync_locked();
    if (g_nlisteners == 0) {
        free((void *)g_listeners);
        g_listeners = NULL;
        g_listeners_cap = 0;
    }
}

bool
velo_stop_signal_listen(struct velo_chan *chan, int64_t signo)
{
    if (chan == NULL || !stop_signal_is_catchable(signo) ||
        !atomic_load(&g_installed)) {
        return false;
    }
    bool ok = true;
    stop_signal_listen_lock();
    if (stop_signal_find_locked(chan, signo) < 0) {
        if (g_nlisteners == g_listeners_cap) {
            size_t cap = g_listeners_cap == 0 ? 4 : g_listeners_cap * 2;
            stop_signal_listener_t *grown = (stop_signal_listener_t *)realloc(
                (void *)g_listeners, cap * sizeof(*grown));
            if (grown == NULL) {
                ok = false;
            } else {
                g_listeners = grown;
                g_listeners_cap = cap;
            }
        }
        if (ok) {
            g_listeners[g_nlisteners].chan = chan;
            g_listeners[g_nlisteners].signo = (int)signo; /* catchable */
            g_nlisteners++;
            atomic_store(&chan->stop_listener, true);
            atomic_store(&g_listener_count, g_nlisteners);
            stop_signal_usr1_sync_locked();
        }
    }
    stop_signal_listen_unlock();
    return ok;
}

void
velo_stop_signal_unlisten(struct velo_chan *chan, int64_t signo)
{
    if (chan == NULL || !atomic_load(&chan->stop_listener)) {
        return;
    }
    stop_signal_listen_lock();
    ptrdiff_t at = stop_signal_find_locked(chan, signo);
    if (at >= 0) {
        stop_signal_drop_locked((size_t)at);
        stop_signal_shrink_locked();
    }
    stop_signal_listen_unlock();
}

void
velo_stop_signal_unlisten_all(struct velo_chan *chan)
{
    if (chan == NULL || !atomic_load(&chan->stop_listener)) {
        return;
    }
    stop_signal_listen_lock();
    size_t i = 0;
    while (i < g_nlisteners) {
        if (g_listeners[i].chan == chan) {
            stop_signal_drop_locked(i); /* entry i is now another's */
        } else {
            i++;
        }
    }
    atomic_store(&chan->stop_listener, false);
    stop_signal_shrink_locked();
    stop_signal_listen_unlock();
}

bool
velo_stop_signal_listening(void)
{
    return atomic_load(&g_listener_count) > 0 && atomic_load(&g_watching) &&
           !velo_engine_global_shutdown_requested();
}
