/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file thread.h
 * @brief Portable OS-thread spawning, yielding, sleeping and CPU binding.
 *
 * Wraps the platform-native threading primitives (POSIX pthreads on
 * Linux/macOS, Win32 threads on Windows) behind a single unified API, mirroring
 * the sync module. Keeping <pthread.h> / <windows.h> behind this boundary lets
 * the engine and entry point stay platform-agnostic.
 *
 * @internal This header is included only by source files. Do not expose it
 * through public headers.
 */
#ifndef VELO_THREAD_H
#define VELO_THREAD_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "platform.h"

/**
 * @struct velo_thread
 * @brief Opaque handle to a running OS thread.
 *
 * On Linux/macOS the body holds a POSIX @c pthread_t; on Windows a Win32
 * thread @c HANDLE.
 */
struct velo_thread {
#if defined(VELO_PLATFORM_WINDOWS)
    HANDLE handle;
#else
    pthread_t handle;
#endif
};

typedef struct velo_thread velo_thread_t;

/**
 * @brief The calling thread's CPU mask as @ref velo_thread_bind_cpu found it.
 *
 * Opaque storage (1024 CPUs, the kernel's default set width), so that this
 * header needs no scheduling header of its own.
 */
typedef struct velo_thread_affinity {
    uint64_t bits[16];
} velo_thread_affinity_t;

/**
 * @brief Starts a new OS thread running @p start with argument @p arg.
 *
 * @param thread Out-param handle, populated on success.
 * @param start  Entry function; its return value is ignored.
 * @param arg    Opaque argument forwarded to @p start.
 * @return 0 on success, non-zero on failure.
 */
int velo_thread_spawn(velo_thread_t *thread, void *(*start)(void *), void *arg);

/**
 * @brief @ref velo_thread_spawn with a stack of @p stack_bytes, whatever the
 *        host's default or `ulimit -s` says.
 *
 * The stack is reserved address space: pages are committed as they are
 * touched, so a large size costs nothing a thread does not use.
 *
 * @param stack_bytes Stack size; 0 takes the platform default.
 * @return 0 on success, non-zero on failure (including a size the platform
 *         refuses).
 */
int velo_thread_spawn_sized(velo_thread_t *thread, void *(*start)(void *),
                            void *arg, size_t stack_bytes);

/**
 * @brief Blocks until @p thread has finished executing.
 *
 * @param thread Handle populated by @ref velo_thread_spawn.
 * @return 0 on success, non-zero on failure.
 */
int velo_thread_join(velo_thread_t *thread);

/**
 * @brief Interrupts what @p thread is blocked in: a system call there fails
 * with EINTR, whatever its restart habit.
 *
 * A signal, so the wake is lost when it lands just before the call: a caller
 * that needs the thread out repeats this until it has left. The thread must be
 * running and must not be joined. No-op on Windows, where nothing calls for it.
 */
void velo_thread_interrupt(velo_thread_t *thread);

/** @brief The calling thread, for @ref velo_thread_interrupt. On Windows a
 *  pseudo-handle, good only on that thread. */
velo_thread_t velo_thread_current(void);

/**
 * @brief Gives up the right to join @p thread: it frees its own resources
 * when it ends, and process exit does not wait for it.
 * @return 0 on success, nonzero on failure.
 */
int velo_thread_detach(velo_thread_t *thread);

/**
 * @brief Yields the remainder of the current time slice to another thread.
 */
void velo_thread_yield(void);

/**
 * @brief Names the calling thread for the OS's tools (Linux: at most 15 bytes,
 *        in /proc/<pid>/task/<tid>/comm); a no-op elsewhere. A thread inherits
 *        its creator's name on Linux, so a long-lived thread that a named one
 *        may spawn names itself.
 */
void velo_thread_set_name(const char *name);

/**
 * @brief One spin-wait hint to the CPU (x86 `pause`, Arm `yield`): a busy
 * wait that calls it between looks leaves its SMT sibling the pipeline and
 * spares the memory bus. Never gives up the core; nothing elsewhere.
 */
void velo_thread_spin_pause(void);

/**
 * @brief Sleeps for at least @p nanoseconds.
 *
 * Resolution is platform-dependent. On Windows a nap of at most 100 us waits
 * out its deadline on the performance counter, yielding the core every pass
 * (no Windows wait honours a 10 us due time), and a longer one
 * blocks on a high-resolution waitable timer, or — before Windows 10 1803 — on
 * Sleep() rounded up to whole milliseconds.
 *
 * @param nanoseconds Minimum time to sleep.
 */
void velo_thread_sleep_ns(uint64_t nanoseconds);

/**
 * @brief One nap of a busy wait that has paused and yielded long enough
 * (tens of microseconds, thread.c's length; @ref velo_spin_lock_wait's last
 * stage). A wait that only yields starves the thread it waits for when more
 * threads wait than there are cores; the nap gives that thread a core back.
 * A blocking sleep on POSIX; Windows yields a nap this short out on the
 * performance counter (@ref velo_thread_sleep_ns).
 */
void velo_thread_wait_nap(void);

/**
 * @brief Waits for and takes the test-and-set spin lock @p lock, after a
 * caller's first try found it held (VELO_LOCK's slow path).
 *
 * The waiter pauses between tries, then yields its thread, then sleeps
 * briefly between tries (the counts and the nap are thread.c's): when more
 * threads want the lock than there are cores, a holder that lost its core gets
 * one back instead of the waiters burning their slices or yielding to each
 * other. Acquire ordering, as a successful test-and-set.
 */
void velo_spin_lock_wait(atomic_flag *lock);

/**
 * @brief One wait of a polling loop on its @p tries-th failed check (from
 * 0): a pause, then a thread yield, then a brief nap, by the spin lock's
 * own counts (velo_spin_lock_wait waits through it).
 */
void velo_thread_backoff(unsigned tries);

/**
 * @brief Sets how late the kernel may fire the calling thread's timers.
 *
 * Linux's default slack of 50 us turns a 10 us nap into about 60 us. Threads
 * the caller starts afterwards inherit the value. Two system calls on Linux. A
 * no-op elsewhere.
 *
 * @param nanoseconds The new slack, non-zero.
 * @return The previous slack, to hand back when the caller is done; 0 when
 *         unsupported on this platform or refused.
 */
uint64_t velo_thread_set_timer_slack(uint64_t nanoseconds);

/**
 * @brief Grows the process's descriptor table to hold @p slots descriptors.
 *
 * The kernel grows a full table by waiting for an RCU grace period when the
 * process has several threads, stalling every thread that opens a descriptor
 * for milliseconds. Call before the runtime starts its threads. Bounded by the
 * soft RLIMIT_NOFILE; opens no descriptor that stays open. A no-op off Linux.
 *
 * A table never shrinks, so a request no bigger than one already answered makes
 * no system call, and a soft limit raised since then is not looked at. A forked
 * child starts over: its table is small again. A refusal is not remembered.
 *
 * @param slots Descriptor slots wanted.
 * @return The slots the table now holds at least (@p slots, or the soft limit
 *         when lower); 0 when unsupported or refused.
 */
uint32_t velo_thread_grow_fd_table(uint32_t slots);

/**
 * @brief The CPUs the calling thread may run on, ascending.
 *
 * Reads the inherited mask, so `taskset` and a cgroup cpuset narrow it. Call
 * before binding: a bound thread sees only its one CPU. Windows has no read of
 * a thread's mask, so there this is the process mask.
 *
 * @param cpus Out-param, room for @p max entries.
 * @param max  Capacity of @p cpus.
 * @return The number of CPUs written; 0 when unknown or unsupported, or when
 *         the mask is wider than the storage.
 */
uint32_t velo_thread_usable_cpus(uint32_t *cpus, uint32_t max);

/**
 * @brief Binds the CALLING thread to one CPU.
 *
 * A thread the caller then starts inherits the binding on POSIX; on Windows
 * it starts on the process mask.
 *
 * @param cpu   The CPU, as @ref velo_thread_usable_cpus numbers it.
 * @param saved Out-param, the previous mask for
 *              @ref velo_thread_affinity_restore.
 * @return 0 on success, non-zero when refused or unsupported on this platform.
 */
int velo_thread_bind_cpu(uint32_t cpu, velo_thread_affinity_t *saved);

/** @brief Undoes @ref velo_thread_bind_cpu on the calling thread. */
void velo_thread_affinity_restore(const velo_thread_affinity_t *saved);

/** @brief The CPU the calling thread runs on now, or -1 when unknown. */
int32_t velo_thread_current_cpu(void);

/**
 * @brief How many times @ref velo_thread_bind_cpu was called in this process.
 *
 * The one way to prove that an unpinned run made no affinity call.
 */
uint64_t velo_thread_bind_calls(void);

#endif /* VELO_THREAD_H */
