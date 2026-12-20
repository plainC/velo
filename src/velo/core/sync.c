/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/* src/velo/sync.c */
#include "velo/core/sync.h"

#include <stdlib.h>

#if !defined(VELO_PLATFORM_WINDOWS)
#include <time.h>
#endif

velo_mutex_t *
velo_mutex_create(void)
{
    velo_mutex_t *mutex = malloc(sizeof(velo_mutex_t));
    if (!mutex) {
        return NULL;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    InitializeCriticalSection(&mutex->handle);
#else
    pthread_mutex_init(&mutex->handle, NULL);
#endif
    return mutex;
}

/**
 * @brief Deallocates system synchronization handles and frees the mutex
 * wrapper.
 * @details Releases all underlying kernel or subsystem resources tied to the
 *          native mutex primitives before freeing the container memory.
 * @param mutex Pointer to the active mutex object. Safe to pass NULL.
 */
void
velo_mutex_destroy(velo_mutex_t *mutex)
{
    /* 1. Defensive Guard: Return immediately if passed a NULL handle */
    if (mutex == NULL) {
        return;
    }

    /* 2. Release native underlying OS resources */
#if defined(VELO_PLATFORM_WINDOWS)
    /* Deletes local critical section tracking blocks and hashes */
    DeleteCriticalSection(&mutex->handle);
#else
    /* Releases POSIX system mutices and checks for allocation lifecycles */
    pthread_mutex_destroy(&mutex->handle);
#endif

    /* 3. Free the allocated heap block container memory */
    free(mutex);
}

void
velo_mutex_lock(velo_mutex_t *mutex)
{
    if (mutex == NULL) {
        return;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    EnterCriticalSection(&mutex->handle);
#else
    pthread_mutex_lock(&mutex->handle);
#endif
}

/**
 * @brief Releases ownership of the specified mutex lock.
 * @details Unblocks the next thread waiting to acquire the lock. The calling
 *          thread must be the current owner of the mutex before executing
 *          this call.
 * @param mutex Pointer to the active mutex object. Safe to pass NULL.
 */
void
velo_mutex_unlock(velo_mutex_t *mutex)
{
    /* Defensive Guard: Do nothing if passed a NULL handle */
    if (mutex == NULL) {
        return;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    /* Relinquishes ownership of the Critical Section object */
    LeaveCriticalSection(&mutex->handle);
#else
    /* Releases the POSIX mutex lock */
    pthread_mutex_unlock(&mutex->handle);
#endif
}

/**
 * @brief Allocates and initializes a new cross-platform condition variable.
 * @return Pointer to the allocated velo_cond_t struct, or NULL if allocation
 *         or system initialization fails.
 */
velo_cond_t *
velo_cond_create(void)
{
    /* 1. Allocate wrapper memory on the heap */
    velo_cond_t *cond = malloc(sizeof(velo_cond_t));
    if (cond == NULL) {
        return NULL;
    }

    /* 2. Initialize the native underlying OS synchronization handle */
#if defined(VELO_PLATFORM_WINDOWS)
    /* Windows condition variables do not fail initialization (returns void) */
    InitializeConditionVariable(&cond->handle);
#else
    /* POSIX threads return 0 on success; handle failures defensively */
    if (pthread_cond_init(&cond->handle, NULL) != 0) {
        free(cond);
        return NULL;
    }
#endif

    return cond;
}

/**
 * @brief Deallocates system handles and frees the condition variable wrapper.
 * @param cond Pointer to the active condition variable object. Safe to pass
 * NULL.
 */
void
velo_cond_destroy(velo_cond_t *cond)
{
    if (cond == NULL) {
        return;
    }

#if !defined(VELO_PLATFORM_WINDOWS)
    /* POSIX requires explicit destruction of condition variables to release
     * kernel resources */
    pthread_cond_destroy(&cond->handle);
#endif

    /* Free the heap memory block */
    free(cond);
}

/**
 * @brief Atomically releases the mutex and blocks the calling thread on the
 * condition variable.
 * @details The mutex must be explicitly locked by the calling thread before
 * entering this wait state. When the thread is woken up by a signal or
 * broadcast, the mutex is automatically re-locked.
 * @param cond  Pointer to the active condition variable object.
 * @param mutex Pointer to the associated locked mutex object.
 */
void
velo_cond_wait(velo_cond_t *cond, velo_mutex_t *mutex)
{
    /* Guard against NULL pointer dereferences to prevent runtime crashes */
    if (cond == NULL || mutex == NULL) {
        return;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    /* Windows takes the condition variable, critical section, and a timeout
     * threshold (INFINITE) */
    SleepConditionVariableCS(&cond->handle, &mutex->handle, INFINITE);
#else
    /* POSIX thread blocking wait call */
    pthread_cond_wait(&cond->handle, &mutex->handle);
#endif
}

/**
 * @brief Atomically releases the mutex and blocks until the condition variable
 * is signalled or a relative timeout elapses.
 * @details The deadline is derived from the wall clock (CLOCK_REALTIME) for the
 * POSIX timed wait; this is only a backoff bound, so the caller re-checks the
 * authoritative monotonic deadline after waking. A spurious or early return is
 * harmless. Safe no-op on NULL.
 * @param cond   Pointer to the active condition variable object.
 * @param mutex  Pointer to the associated locked mutex object.
 * @param rel_ns Maximum time to wait, in nanoseconds.
 */
void
velo_cond_timedwait(velo_cond_t *cond, velo_mutex_t *mutex, uint64_t rel_ns)
{
    if (cond == NULL || mutex == NULL) {
        return;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    /* SleepConditionVariableCS takes whole milliseconds; round up so a positive
     * request never collapses to a non-wait. */
    DWORD millis = (DWORD)((rel_ns + 999999u) / 1000000u);
    SleepConditionVariableCS(&cond->handle, &mutex->handle, millis);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t total_ns = (uint64_t)ts.tv_nsec + rel_ns;
    ts.tv_sec += (time_t)(total_ns / 1000000000ull);
    ts.tv_nsec = (long)(total_ns % 1000000000ull);
    pthread_cond_timedwait(&cond->handle, &mutex->handle, &ts);
#endif
}

/**
 * @brief Unblocks at least one thread currently waiting on the specified
 * condition variable.
 * @details If no threads are blocked on the condition variable, this call
 * results in a safe no-op.
 * @param cond Pointer to the active condition variable object.
 */
void
velo_cond_signal(velo_cond_t *cond)
{
    if (cond == NULL) {
        return;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    /* Wake a single thread waiting on this condition variable */
    WakeConditionVariable(&cond->handle);
#else
    /* POSIX wake signal */
    pthread_cond_signal(&cond->handle);
#endif
}

/**
 * @brief Unblocks all threads currently waiting on the specified condition
 * variable.
 * @details Typically utilized during engine shutdown sequences to broadcast an
 * exit event to all worker threads simultaneously.
 * @param cond Pointer to the active condition variable object.
 */
void
velo_cond_broadcast(velo_cond_t *cond)
{
    if (cond == NULL) {
        return;
    }

#if defined(VELO_PLATFORM_WINDOWS)
    /* Wake all threads waiting on this condition variable */
    WakeAllConditionVariable(&cond->handle);
#else
    /* POSIX broad notification signal */
    pthread_cond_broadcast(&cond->handle);
#endif
}
