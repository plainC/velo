/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file offload.c
 * @brief The helper pool behind a parking blocking call (offload.h).
 *
 * Every job the pool has taken and not finished sits on the LIVE list, so a
 * detaching scheduler can find the jobs homed on it. The fulfil and its
 * remote wake run entirely under the pool lock, so taking the lock is a
 * barrier: a teardown that first unpublishes what the wake reads (the
 * scheduler's registry slot, its termination member) and then takes the lock
 * knows no helper still holds the old pointer. Abandoning the jobs at detach
 * only stops a wake of a reused id. That ordering is pinned by reasoning, not
 * by a test.
 */

#include "velo/offload.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/extern_pool.h" /* the in-flight job count the engine reads */
#include "velo/future.h"
#include "velo/ref.h"
#include "velo/session.h"
#include "velo/world.h"

/* The ruled bound (DEC-FILE-32) and the override's accepted range. */
#define OFFLOAD_HELPERS_MIN 2u
#define OFFLOAD_HELPERS_MAX 8u
#define OFFLOAD_HELPERS_ENV_MAX 64u

struct velo_offload_job {
    velo_ref_t rc; /* two at submit: the submitter's and the helper's */
    velo_offload_body_fn body;
    void *ctx;
    velo_offload_free_fn ctx_free;
    velo_future_t *future; /* the job's own reference */
    /* The submitter's cwd record, a reference: the body's relative paths
     * resolve against it on the helper (velo/session.h). */
    velo_session_cwd_t *cwd;
    velo_world_t *world; /* the submitter's World, a reference; NULL: none */
    /* Written under the pool lock; read bare by a polling body. */
    _Atomic bool abandoned;
    bool done; /* guarded by the pool lock */
    velo_offload_job_t *qnext;
    velo_offload_job_t *live_prev;
    velo_offload_job_t *live_next;
};

static struct {
    _Atomic(velo_mutex_t *) lock;
    velo_cond_t *cond;      /* guarded by lock, as is everything below */
    velo_cond_t *done_cond; /* broadcast as each job finishes */
    velo_offload_job_t *head;
    velo_offload_job_t *tail;
    velo_offload_job_t *live;
    uint32_t queued;
    uint32_t idle;
    uint32_t limit; /* 0 until the first submit */
    _Atomic uint32_t helpers;
} g_pool;

/* First use wins; the lock is never destroyed, since a detached helper may
 * hold it at process exit. */
static velo_mutex_t *
pool_lock(void)
{
    velo_mutex_t *lock =
        atomic_load_explicit(&g_pool.lock, memory_order_acquire);
    if (lock != NULL) {
        return lock;
    }
    velo_mutex_t *mine = velo_mutex_create();
    if (mine == NULL) {
        return NULL;
    }
    if (atomic_compare_exchange_strong_explicit(&g_pool.lock, &lock, mine,
                                                memory_order_acq_rel,
                                                memory_order_acquire)) {
        return mine;
    }
    velo_mutex_destroy(mine);
    return lock;
}

uint32_t
velo_offload_helper_limit(void)
{
    const char *env = getenv("VELO_FILE_HELPERS");
    if (env != NULL && *env != '\0') {
        char *end = NULL;
        unsigned long n = strtoul(env, &end, 10);
        if (*end == '\0' && n >= 1 && n <= OFFLOAD_HELPERS_ENV_MAX &&
            env[0] >= '0' && env[0] <= '9') {
            return (uint32_t)n;
        }
    }
    uint32_t cpus[256];
    uint32_t n = velo_thread_usable_cpus(cpus, 256);
    if (n < OFFLOAD_HELPERS_MIN) {
        n = OFFLOAD_HELPERS_MIN;
    }
    return n > OFFLOAD_HELPERS_MAX ? OFFLOAD_HELPERS_MAX : n;
}

uint32_t
velo_offload_helpers_started(void)
{
    return atomic_load_explicit(&g_pool.helpers, memory_order_acquire);
}

/* TEST SEAM, never a tuning knob: `VELO_OFFLOAD_TEST_DELAY_MS` (a whole
 * number up to 10000) holds every job that long before its body runs, so a
 * test can cancel a task while its job is still out. An app that sets it
 * slows every offloaded call by that much. */
static void
offload_test_delay(void)
{
    const char *env = getenv("VELO_OFFLOAD_TEST_DELAY_MS");
    if (env == NULL || *env < '0' || *env > '9') {
        return;
    }
    unsigned long ms = strtoul(env, NULL, 10);
    if (ms > 0 && ms <= 10000) {
        velo_thread_sleep_ns((uint64_t)ms * 1000000u);
    }
}

static void
job_free(velo_offload_job_t *job)
{
    if (job->ctx_free != NULL) {
        job->ctx_free(job->ctx);
    }
    velo_future_release(job->future);
    velo_session_cwd_release(job->cwd);
    velo_world_release(job->world);
    free(job);
}

static void
job_drop(velo_offload_job_t *job)
{
    if (velo_ref_dec(&job->rc)) {
        job_free(job);
    }
}

/* Called with the lock held. */
static void
live_unlink(velo_offload_job_t *job)
{
    if (job->live_prev != NULL) {
        job->live_prev->live_next = job->live_next;
    } else {
        g_pool.live = job->live_next;
    }
    if (job->live_next != NULL) {
        job->live_next->live_prev = job->live_prev;
    }
    job->live_prev = NULL;
    job->live_next = NULL;
}

static void *
helper_main(void *arg)
{
    velo_thread_set_name("velo-offload");
    velo_mutex_t *lock = arg;
    velo_mutex_lock(lock);
    for (;;) {
        while (g_pool.head == NULL) {
            g_pool.idle++;
            velo_cond_wait(g_pool.cond, lock);
            g_pool.idle--;
        }
        velo_offload_job_t *job = g_pool.head;
        g_pool.head = job->qnext;
        if (g_pool.head == NULL) {
            g_pool.tail = NULL;
        }
        g_pool.queued--;
        velo_mutex_unlock(lock);
        offload_test_delay();
        velo_session_cwd_t *prev = velo_session_cwd_install(job->cwd);
        velo_world_slot_t prev_world = velo_world_install(job->world);
        job->body(job, job->ctx);
        velo_world_uninstall(prev_world);
        (void)velo_session_cwd_install(prev);
        velo_mutex_lock(lock);
        job->done = true;
        live_unlink(job);
        velo_cond_broadcast(g_pool.done_cond);
        if (!atomic_load_explicit(&job->abandoned, memory_order_relaxed)) {
            /* Under the lock: an abandon (a release, a detach) waits for the
             * remote wake to finish touching the awaiter's scheduler. */
            (void)velo_promise_fulfill(job->future, NULL, 0);
        }
        velo_mutex_unlock(lock);
        /* After the fulfil: an idle engine polls until then. */
        velo_extern_job_end();
        job_drop(job);
        velo_mutex_lock(lock);
    }
}

/* Called with the lock held: false when no helper can ever run the job. */
static bool
pool_take(velo_offload_job_t *job, velo_mutex_t *lock)
{
    if (g_pool.cond == NULL) {
        g_pool.cond = velo_cond_create();
        if (g_pool.cond == NULL) {
            return false;
        }
    }
    if (g_pool.done_cond == NULL) {
        g_pool.done_cond = velo_cond_create();
        if (g_pool.done_cond == NULL) {
            return false;
        }
    }
    if (g_pool.limit == 0) {
        g_pool.limit = velo_offload_helper_limit();
    }
    /* Against what is queued, not just zero: an idle helper already signalled
     * still counts as idle, and two jobs must not wait on one that may be
     * about to hang in the first. */
    uint32_t helpers =
        atomic_load_explicit(&g_pool.helpers, memory_order_relaxed);
    if (g_pool.queued >= g_pool.idle && helpers < g_pool.limit) {
        velo_thread_t thread;
        if (velo_thread_spawn(&thread, helper_main, lock) == 0) {
            (void)velo_thread_detach(&thread);
            atomic_store_explicit(&g_pool.helpers, helpers + 1,
                                  memory_order_release);
        } else if (helpers == 0) {
            return false;
        }
    }
    job->qnext = NULL;
    if (g_pool.tail != NULL) {
        g_pool.tail->qnext = job;
    } else {
        g_pool.head = job;
    }
    g_pool.tail = job;
    g_pool.queued++;
    job->live_next = g_pool.live;
    if (g_pool.live != NULL) {
        g_pool.live->live_prev = job;
    }
    g_pool.live = job;
    velo_cond_signal(g_pool.cond);
    return true;
}

velo_offload_job_t *
velo_offload_submit(velo_offload_body_fn body, void *ctx,
                    velo_offload_free_fn ctx_free)
{
    velo_mutex_t *lock = pool_lock();
    if (body == NULL || lock == NULL) {
        return NULL;
    }
    velo_offload_job_t *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        return NULL;
    }
    job->future = velo_future_create();
    if (job->future == NULL) {
        free(job);
        return NULL;
    }
    job->body = body;
    job->ctx = ctx;
    job->ctx_free = ctx_free;
    job->cwd = velo_session_cwd_acquire();
    job->world = velo_world_retain(velo_world_current());
    atomic_init(&job->rc.refcount, 2);
    atomic_init(&job->abandoned, false);
    /* Counted before it can finish: an engine whose only work is the
     * awaiter's future then polls rather than exiting idle. */
    velo_extern_job_begin();
    velo_mutex_lock(lock);
    bool taken = pool_take(job, lock);
    velo_mutex_unlock(lock);
    if (!taken) {
        velo_extern_job_end();
        /* The context stays the caller's. */
        velo_future_release(job->future);
        velo_session_cwd_release(job->cwd);
        velo_world_release(job->world);
        free(job);
        return NULL;
    }
    return job;
}

velo_future_t *
velo_offload_future(const velo_offload_job_t *job)
{
    return job != NULL ? job->future : NULL;
}

bool
velo_offload_abandoned(const velo_offload_job_t *job)
{
    return job != NULL &&
           atomic_load_explicit(&job->abandoned, memory_order_relaxed);
}

void
velo_offload_release(velo_offload_job_t *job)
{
    if (job == NULL) {
        return;
    }
    /* A job exists only once the lock does. */
    velo_mutex_t *lock =
        atomic_load_explicit(&g_pool.lock, memory_order_acquire);
    if (lock != NULL) {
        velo_mutex_lock(lock);
        if (!job->done) {
            atomic_store_explicit(&job->abandoned, true, memory_order_relaxed);
        }
        velo_mutex_unlock(lock);
    }
    job_drop(job);
}

void
velo_offload_scheduler_gone(uint32_t scheduler_id)
{
    velo_mutex_t *lock =
        atomic_load_explicit(&g_pool.lock, memory_order_acquire);
    if (lock == NULL) {
        return; /* nothing was ever submitted */
    }
    velo_mutex_lock(lock);
    for (velo_offload_job_t *j = g_pool.live; j != NULL; j = j->live_next) {
        if (atomic_load_explicit(&j->future->home_sched,
                                 memory_order_seq_cst) == scheduler_id) {
            atomic_store_explicit(&j->abandoned, true, memory_order_relaxed);
        }
    }
    velo_mutex_unlock(lock);
}

void
velo_offload_barrier(void)
{
    velo_mutex_t *lock =
        atomic_load_explicit(&g_pool.lock, memory_order_acquire);
    if (lock != NULL) {
        velo_mutex_lock(lock);
        velo_mutex_unlock(lock);
    }
}

void
velo_offload_wait(velo_offload_job_t *job)
{
    velo_mutex_t *lock =
        atomic_load_explicit(&g_pool.lock, memory_order_acquire);
    if (job == NULL || lock == NULL) {
        return;
    }
    velo_mutex_lock(lock);
    while (!job->done) {
        velo_cond_wait(g_pool.done_cond, lock);
    }
    velo_mutex_unlock(lock);
}
