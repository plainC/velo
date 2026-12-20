/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/* src/velo/thread.c */
#if defined(__linux__) && !defined(_GNU_SOURCE)
/* sched_getaffinity, sched_getcpu, the CPU_* macros */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/core/thread.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(VELO_PLATFORM_WINDOWS)
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

static void velo_thread_win32_sleep_fini(void);

/* Win32 thread entry points return DWORD and use the WINAPI calling convention,
 * so the POSIX-style void*(*)(void*) start routine is run through a trampoline.
 */
typedef struct {
    void *(*start)(void *);
    void *arg;
} velo_thread_trampoline_t;

static DWORD WINAPI
velo_thread_win32_entry(LPVOID param)
{
    velo_thread_trampoline_t *tramp = (velo_thread_trampoline_t *)param;
    void *(*start)(void *) = tramp->start;
    void *arg = tramp->arg;
    free(tramp);
    start(arg);
    velo_thread_win32_sleep_fini();
    return 0;
}
#else
#include <sched.h>
#include <signal.h>
#include <time.h>
#if defined(__linux__)
#include <fcntl.h>
#include <pthread.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>
#endif
#endif

static _Atomic uint64_t g_velo_thread_bind_calls;

int
velo_thread_spawn(velo_thread_t *thread, void *(*start)(void *), void *arg)
{
    return velo_thread_spawn_sized(thread, start, arg, 0);
}

int
velo_thread_spawn_sized(velo_thread_t *thread, void *(*start)(void *),
                        void *arg, size_t stack_bytes)
{
    if (thread == NULL || start == NULL) {
        return -1;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    velo_thread_trampoline_t *tramp = malloc(sizeof(*tramp));
    if (tramp == NULL) {
        return -1;
    }
    tramp->start = start;
    tramp->arg = arg;

    /* Without the flag dwStackSize is an initial COMMIT, not the reserve. */
    thread->handle =
        CreateThread(NULL, stack_bytes, velo_thread_win32_entry, tramp,
                     STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (thread->handle == NULL) {
        free(tramp);
        return -1;
    }
    return 0;
#else
    if (stack_bytes == 0) {
        return pthread_create(&thread->handle, NULL, start, arg);
    }
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc != 0) {
        return rc;
    }
    rc = pthread_attr_setstacksize(&attr, stack_bytes);
    if (rc == 0) {
        rc = pthread_create(&thread->handle, &attr, start, arg);
    }
    (void)pthread_attr_destroy(&attr);
    return rc;
#endif
}

int
velo_thread_join(velo_thread_t *thread)
{
    if (thread == NULL) {
        return -1;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
    return 0;
#else
    return pthread_join(thread->handle, NULL);
#endif
}

#if !defined(VELO_PLATFORM_WINDOWS)
static void
velo_thread_interrupted(int signo)
{
    (void)signo;
}
#endif

void
velo_thread_interrupt(velo_thread_t *thread)
{
#if defined(VELO_PLATFORM_WINDOWS)
    (void)thread;
#else
    /* SIGURG: ignored by default, so a stray one anywhere costs nothing. No
     * SA_RESTART, which is the whole of what this signal is for. A host's own
     * handler stays, and then this is the host's EINTR to give. */
    static atomic_flag installed = ATOMIC_FLAG_INIT;
    if (!atomic_flag_test_and_set(&installed)) {
        struct sigaction was;
        if (sigaction(SIGURG, NULL, &was) == 0 && was.sa_handler == SIG_DFL) {
            struct sigaction action;
            memset(&action, 0, sizeof(action));
            action.sa_handler = velo_thread_interrupted;
            (void)sigemptyset(&action.sa_mask);
            (void)sigaction(SIGURG, &action, NULL);
        }
    }
    (void)pthread_kill(thread->handle, SIGURG);
#endif
}

velo_thread_t
velo_thread_current(void)
{
    velo_thread_t self;
#if defined(VELO_PLATFORM_WINDOWS)
    self.handle = GetCurrentThread();
#else
    self.handle = pthread_self();
#endif
    return self;
}

void
velo_thread_set_name(const char *name)
{
#if defined(__linux__)
    (void)prctl(PR_SET_NAME, name);
#else
    (void)name;
#endif
}

int
velo_thread_detach(velo_thread_t *thread)
{
    if (thread == NULL) {
        return -1;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    return CloseHandle(thread->handle) ? 0 : -1;
#else
    return pthread_detach(thread->handle);
#endif
}

void
velo_thread_yield(void)
{
#if defined(VELO_PLATFORM_WINDOWS)
    SwitchToThread();
#else
    sched_yield();
#endif
}

void
velo_thread_spin_pause(void)
{
#if defined(VELO_PLATFORM_WINDOWS)
    YieldProcessor();
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

#if defined(VELO_PLATFORM_WINDOWS)
/* Sub-millisecond sleeps on Windows. Sleep() takes whole
 * milliseconds and the default timer tick is ~15.6 ms, so the engine's 10 us
 * work-stealing nap (engine.c, backoff level 2) cost a millisecond or more per
 * cross-core park/wake hop: under wine cores_chan_race took 17.4 s at --cores
 * 4/8 against 0.08/0.23 s on Linux. Two arms, by length:
 *
 * SHORT (<= VELO_THREAD_SPIN_NAP_MAX_NS): no Windows wait primitive honours a
 * 10 us due time (measured under wine: Sleep(1), a waitable timer and a
 * HIGH_RESOLUTION one all have a ~1.06 ms median), so wait out the deadline on
 * the performance counter, giving the core away with SwitchToThread() every
 * pass. Bounded CPU, not zero (with nothing else ready the loop spins on
 * YieldProcessor for the nap): at most four 10 us spins per backoff descent
 * before the engine BLOCKS (cond / poll / timed wait), and a ready thread on
 * this core runs instead of the spin.
 *
 * LONGER: a HIGH-RESOLUTION waitable timer (Windows 10 1803+) takes a
 * 100 ns due time and fires below the 15.6 ms tick (its real resolution is
 * a #129 S5 measurement; under wine it is wineserver's ~1 ms) without raising
 * the system-wide tick (timeBeginPeriod would,
 * for every process, for as long as the engine runs) and still blocks — the
 * engine's 500 us extern-job poll lands here. One timer per thread, created
 * lazily and cached (a kernel object per nap would be a round trip per
 * nap); a thread started by velo_thread_spawn closes it on the way out (the
 * trampoline above), the main thread's lives until the process exits, and a
 * foreign thread that calls in keeps its one handle for its lifetime.
 *
 * FALLBACK: where the flag is unknown (before Windows 10 1803, which refuses it
 * with ERROR_INVALID_PARAMETER) the first refusal is remembered process wide
 * and every later long nap takes the historical Sleep() path, rounded UP so a
 * positive request never collapses to a busy spin: a slower nap, never a
 * spinning idle core. */
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

/* Longest nap waited out on the performance counter rather than a timer. */
#define VELO_THREAD_SPIN_NAP_MAX_NS 100000u

static VELO_THREAD_LOCAL HANDLE tl_velo_sleep_timer;
/* Set once the high-resolution flag has been refused; a benign race (two
 * threads may both try once more) so a plain volatile is enough. */
static volatile LONG g_velo_sleep_timer_unavailable;

static void
velo_thread_win32_spin_nap(uint64_t nanoseconds)
{
    LARGE_INTEGER freq;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    /* nanoseconds <= 1e5 and the counter runs at <= a few GHz: no overflow.
     * Round the tick count up so the nap is at least the request. */
    uint64_t ticks =
        (nanoseconds * (uint64_t)freq.QuadPart + 999999999u) / 1000000000u;
    LONGLONG deadline = now.QuadPart + (LONGLONG)ticks;
    for (;;) {
        QueryPerformanceCounter(&now);
        if (now.QuadPart >= deadline) {
            return;
        }
        if (!SwitchToThread()) {
            YieldProcessor();
        }
    }
}

static HANDLE
velo_thread_win32_sleep_timer(void)
{
    if (tl_velo_sleep_timer != NULL) {
        return tl_velo_sleep_timer;
    }
    if (g_velo_sleep_timer_unavailable) {
        return NULL;
    }
    tl_velo_sleep_timer = CreateWaitableTimerExW(
        NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (tl_velo_sleep_timer == NULL &&
        GetLastError() == ERROR_INVALID_PARAMETER) {
        /* The flag itself was refused; any other failure (a transient one,
         * such as handle exhaustion) falls back for this nap only. */
        g_velo_sleep_timer_unavailable = 1;
    }
    return tl_velo_sleep_timer;
}

static void
velo_thread_win32_sleep_fini(void)
{
    if (tl_velo_sleep_timer != NULL) {
        CloseHandle(tl_velo_sleep_timer);
        tl_velo_sleep_timer = NULL;
    }
}
#endif

/* Tries a spin-lock waiter makes before it yields, and before it naps
 * (twice as many); and the nap. */
#define VELO_SPIN_LOCK_PAUSES 64u
#define VELO_THREAD_WAIT_NAP_NS 20000u

void
velo_thread_wait_nap(void)
{
    velo_thread_sleep_ns(VELO_THREAD_WAIT_NAP_NS);
}

void
velo_thread_backoff(unsigned tries)
{
    if (tries >= 2 * VELO_SPIN_LOCK_PAUSES) {
        velo_thread_wait_nap();
    } else if (tries >= VELO_SPIN_LOCK_PAUSES) {
        velo_thread_yield();
    } else {
        velo_thread_spin_pause();
    }
}

void
velo_spin_lock_wait(atomic_flag *lock)
{
    for (unsigned tries = 0;
         atomic_flag_test_and_set_explicit(lock, memory_order_acquire);
         tries++) {
        velo_thread_backoff(tries);
    }
}

void
velo_thread_sleep_ns(uint64_t nanoseconds)
{
#if defined(VELO_PLATFORM_WINDOWS)
    if (nanoseconds > 0 && nanoseconds <= VELO_THREAD_SPIN_NAP_MAX_NS) {
        velo_thread_win32_spin_nap(nanoseconds);
        return;
    }
    HANDLE timer = nanoseconds > 0 ? velo_thread_win32_sleep_timer() : NULL;
    if (timer != NULL) {
        /* Negative = relative, in 100 ns units; round up so the sleep is at
         * least the request. */
        uint64_t ticks = (nanoseconds + 99u) / 100u;
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)ticks; /* < 2^58: no overflow */
        if (SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    /* Sleep() takes whole milliseconds; round up so a positive request never
     * collapses to a busy spin. */
    DWORD millis = (DWORD)((nanoseconds + 999999u) / 1000000u);
    Sleep(millis);
#else
    struct timespec ts = {.tv_sec = (time_t)(nanoseconds / 1000000000u),
                          .tv_nsec = (long)(nanoseconds % 1000000000u)};
    nanosleep(&ts, NULL);
#endif
}

uint64_t
velo_thread_set_timer_slack(uint64_t nanoseconds)
{
#if defined(__linux__)
    int previous = prctl(PR_GET_TIMERSLACK, 0, 0, 0, 0);
    if (previous <= 0 ||
        prctl(PR_SET_TIMERSLACK, (unsigned long)nanoseconds, 0, 0, 0) != 0) {
        return 0;
    }
    return (uint64_t)previous;
#else
    (void)nanoseconds;
    return 0;
#endif
}

#if defined(__linux__)
/* The last growth, as request << 32 | answer; 0 = none yet. */
static _Atomic uint64_t g_fd_table_grown;
static pthread_once_t g_fd_table_atfork_once = PTHREAD_ONCE_INIT;

static void
fd_table_forget(void)
{
    atomic_store_explicit(&g_fd_table_grown, 0, memory_order_relaxed);
}

/* A forked child's table is sized by its open descriptors, not its parent's
 * table, so it starts small again. */
static void
fd_table_register_atfork(void)
{
    (void)pthread_atfork(NULL, NULL, fd_table_forget);
}
#endif

uint32_t
velo_thread_grow_fd_table(uint32_t slots)
{
#if defined(__linux__)
    uint64_t grown =
        atomic_load_explicit(&g_fd_table_grown, memory_order_relaxed);
    if (slots >= 2 && slots <= (uint32_t)(grown >> 32)) {
        return slots < (uint32_t)grown ? slots : (uint32_t)grown;
    }
    uint32_t requested = slots;
    struct rlimit lim;
    if (slots < 2 || getrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return 0;
    }
    if (lim.rlim_cur != RLIM_INFINITY && lim.rlim_cur < slots) {
        slots = (uint32_t)lim.rlim_cur;
    }
    if (slots < 2) {
        return 0;
    }
    /* Duplicating a descriptor to the last slot makes the kernel size the
     * table to hold it; closing both leaves the table grown. */
    int base = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (base < 0) {
        return 0;
    }
    int top = fcntl(base, F_DUPFD_CLOEXEC, (int)(slots - 1u));
    close(base);
    if (top < 0) {
        return 0;
    }
    close(top);
    (void)pthread_once(&g_fd_table_atfork_once, fd_table_register_atfork);
    atomic_store_explicit(&g_fd_table_grown,
                          ((uint64_t)requested << 32) | slots,
                          memory_order_relaxed);
    return slots;
#else
    (void)slots;
    return 0;
#endif
}

/* Written on Linux and Windows; elsewhere there is no mask to read. */
uint32_t
// NOLINTNEXTLINE(readability-non-const-parameter)
velo_thread_usable_cpus(uint32_t *cpus, uint32_t max)
{
    uint32_t n = 0;
#if defined(VELO_PLATFORM_WINDOWS)
    DWORD_PTR process_mask = 0;
    DWORD_PTR system_mask = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &process_mask,
                                &system_mask)) {
        return 0;
    }
    for (uint32_t cpu = 0; cpu < sizeof(process_mask) * 8u && n < max; cpu++) {
        if ((process_mask >> cpu) & 1u) {
            cpus[n++] = cpu;
        }
    }
#elif defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) != 0) {
        return 0;
    }
    for (uint32_t cpu = 0; cpu < CPU_SETSIZE && n < max; cpu++) {
        if (CPU_ISSET(cpu, &set)) {
            cpus[n++] = cpu;
        }
    }
#else
    (void)cpus;
    (void)max;
#endif
    return n;
}

int
velo_thread_bind_cpu(uint32_t cpu, velo_thread_affinity_t *saved)
{
    atomic_fetch_add_explicit(&g_velo_thread_bind_calls, 1,
                              memory_order_relaxed);
    memset(saved, 0, sizeof(*saved));
#if defined(VELO_PLATFORM_WINDOWS)
    if (cpu >= sizeof(DWORD_PTR) * 8u) {
        return -1;
    }
    DWORD_PTR previous =
        SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu);
    if (previous == 0) {
        return -1;
    }
    saved->bits[0] = (uint64_t)previous;
    return 0;
#elif defined(__linux__)
    _Static_assert(sizeof(cpu_set_t) <= sizeof(saved->bits),
                   "velo_thread_affinity_t must hold a cpu_set_t");
    if (cpu >= CPU_SETSIZE) {
        return -1;
    }
    cpu_set_t previous;
    if (sched_getaffinity(0, sizeof(previous), &previous) != 0) {
        return -1;
    }
    memcpy(saved->bits, &previous, sizeof(previous));
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(cpu, &one);
    return sched_setaffinity(0, sizeof(one), &one);
#else
    (void)cpu;
    return -1;
#endif
}

void
velo_thread_affinity_restore(const velo_thread_affinity_t *saved)
{
#if defined(VELO_PLATFORM_WINDOWS)
    (void)SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)saved->bits[0]);
#elif defined(__linux__)
    cpu_set_t previous;
    memcpy(&previous, saved->bits, sizeof(previous));
    (void)sched_setaffinity(0, sizeof(previous), &previous);
#else
    (void)saved;
#endif
}

int32_t
velo_thread_current_cpu(void)
{
#if defined(VELO_PLATFORM_WINDOWS)
    return (int32_t)GetCurrentProcessorNumber();
#elif defined(__linux__)
    return (int32_t)sched_getcpu();
#else
    return -1;
#endif
}

uint64_t
velo_thread_bind_calls(void)
{
    return atomic_load_explicit(&g_velo_thread_bind_calls,
                                memory_order_relaxed);
}
