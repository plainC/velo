/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file par_fill.c
 * @brief velo_par_fill: the non-parking fork-join of a parallel
 *        comprehension (velo/lang/par_fill.h).
 *
 * THE CLAIM PROTOCOL. A participant (a helper, or the caller) counts itself
 * IN (`inflight`) before it looks at the job's progress, then claims chunk
 * indices from `next`. The caller returns only after it exhausted `next` (or
 * saw `stop`) and then read `inflight == 0`. All five operations are seq_cst,
 * so a helper whose count-in falls after the caller's last read also reads
 * `next` past the end (or `stop`) and leaves without touching the caller's
 * frame; one whose count-in falls before it is waited for. A participant
 * never stays counted in across a yield, so the caller waits only for chunks
 * running on another thread right now.
 *
 * THE JOB'S LIFETIME. The job's first member is a task header that is never
 * queued: its reference count is the job's. The caller holds the creation
 * reference and every helper a keepalive on it, which the helper's last
 * release drops even when a teardown frees the helper before it ran (a
 * stopped engine's ready-band drain), so a stranded helper leaks nothing.
 *
 * Helpers are queued READY on the chosen core under that core's queue lock
 * (never through a bus), hold no registry slot (nothing addresses them) and
 * always SUCCEED: a fault goes into the job's record.
 */

#include "velo/lang/par_fill.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* VELO_CONFIG_PAR_THRESHOLD_NS, COOP_BUDGET_NS */
#include "velo/core/lang_cluster.h"
#include "velo/core/thread.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL, VELO_CONTAINER_OF */
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/timer.h" /* velo_clock_host_ns */
#include "velo/types.h"

#define PAR_JOB_TASK_TYPE 0x4B    /* 'K': the job's anchor, never queued */
#define PAR_HELPER_TASK_TYPE 0x4D /* 'M' */

/* How many chunks per core a job is cut into, so a slow core does not hold
 * the tail. */
#define PAR_CHUNKS_PER_CORE 4
/* The longest a chunk should take, so the caller's wait (at most one chunk)
 * and a helper's slice stay short. */
#define PAR_CHUNK_NS 1000000ull

typedef struct par_job {
    velo_task_header_t anchor; /* FIRST: the job's reference count */
    const velo_par_ops_t *ops;
    void *env;
    int64_t base;      /* the first element the chunks cover */
    int64_t count;     /* one past the last element */
    int64_t chunk_len; /* elements per chunk */
    int64_t nchunks;
    _Atomic int64_t next;     /* the next chunk index to claim */
    _Atomic int32_t inflight; /* participants counted in */
    _Atomic int32_t stop;     /* a chunk faulted: claim no more */
    atomic_flag rec_lock;     /* guards rec_index and rec */
    int64_t rec_index;        /* the lowest faulting chunk, INT64_MAX none */
    velo_par_fault_t rec;
} par_job_t;

typedef struct par_helper {
    velo_task_header_t header;
    velo_task_keepalive_t ka;
    par_job_t *job;
} par_helper_t;

/* Inside a chunk on this thread: a nested job runs inline. One copy in the
 * library, so every translation unit agrees. */
static VELO_THREAD_LOCAL unsigned tl_par_depth;

bool
velo_par_may_fan_out(void)
{
    if (tl_par_depth != 0) {
        return false;
    }
    uint32_t cores = velo_lang_cluster_booted_cores();
    if (cores <= 1) {
        return false;
    }
    velo_scheduler_t *self = velo_scheduler_self();
    return self != NULL && (uint32_t)self->header.task_id < cores;
}

static bool
par_run(const velo_par_ops_t *ops, void *worker, int64_t lo, int64_t hi,
        velo_par_fault_t *fault)
{
    tl_par_depth++;
    bool ok = ops->run(worker, lo, hi, fault);
    tl_par_depth--;
    return ok;
}

/* Keep @p f when chunk @p c is the lowest to fault so far, then stop the
 * claiming. */
static void
par_record_fault(par_job_t *job, int64_t c, const velo_par_fault_t *f)
{
    velo_spin_lock_wait(&job->rec_lock);
    if (c < job->rec_index) {
        job->rec_index = c;
        job->rec = *f;
    }
    atomic_flag_clear_explicit(&job->rec_lock, memory_order_release);
    atomic_store_explicit(&job->stop, 1, memory_order_seq_cst);
}

/* Claim the next chunk: its index, or -1 when there is none (exhausted or
 * stopped). The claimer is counted in. */
static int64_t
par_claim(par_job_t *job)
{
    if (atomic_load_explicit(&job->stop, memory_order_seq_cst) != 0 ||
        atomic_load_explicit(&job->next, memory_order_seq_cst) >=
            job->nchunks) {
        return -1;
    }
    int64_t c = atomic_fetch_add_explicit(&job->next, 1, memory_order_seq_cst);
    return c < job->nchunks ? c : -1;
}

/* Run chunk @p c on @p worker; a fault is recorded. */
static void
par_chunk(par_job_t *job, void *worker, int64_t c)
{
    int64_t lo = job->base + c * job->chunk_len;
    int64_t hi =
        job->count - lo < job->chunk_len ? job->count : lo + job->chunk_len;
    velo_par_fault_t f;
    if (!par_run(job->ops, worker, lo, hi, &f)) {
        par_record_fault(job, c, &f);
    }
}

static velo_task_status_t
par_job_anchor_run(velo_task_header_t *self)
{
    /* Never queued: the header only counts the job's references. */
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
par_helper_run(velo_task_header_t *self)
{
    par_helper_t *h = VELO_CONTAINER_OF(self, par_helper_t, header);
    par_job_t *job = h->job;
    void *worker = NULL;

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    atomic_fetch_add_explicit(&job->inflight, 1, memory_order_seq_cst);
    for (;;) {
        /* Open only after a look at the progress, under the count-in: the
         * caller's frame is live while we are counted. */
        if (worker == NULL) {
            if (atomic_load_explicit(&job->stop, memory_order_seq_cst) != 0 ||
                atomic_load_explicit(&job->next, memory_order_seq_cst) >=
                    job->nchunks) {
                break;
            }
            worker = job->ops->open(job->env);
            if (worker == NULL) {
                break;
            }
        }
        int64_t c = par_claim(job);
        if (c < 0) {
            break;
        }
        par_chunk(job, worker, c);
        if (velo_clock_host_ns() - velo_scheduler_slice_start_ns() >=
            VELO_CONFIG_COOP_BUDGET_NS) {
            /* Never counted in across a yield: the caller must not wait
             * for a task that is only queued. */
            job->ops->close(worker);
            atomic_fetch_sub_explicit(&job->inflight, 1, memory_order_seq_cst);
            VELO_TASK_YIELD(self);
        }
    }
    if (worker != NULL) {
        job->ops->close(worker); /* before the count-out: it may read env */
    }
    atomic_fetch_sub_explicit(&job->inflight, 1, memory_order_seq_cst);
    velo_task_keepalive_drop(self);
    VELO_TASK_SUCCEED(self);

terminate:
    /* Never signalled (no registry slot); the keepalive is dropped by the
     * last release on every path. */
    return VELO_TASK_STATUS_SUCCESS;
}

/* Queue one helper on @p target; false when it cannot be made (the caller
 * then covers its chunks). */
static bool
par_spawn_helper(par_job_t *job, velo_scheduler_t *target)
{
    par_helper_t *h = calloc(1, sizeof *h);
    if (h == NULL) {
        return false;
    }
    velo_task_header_init(&h->header, PAR_HELPER_TASK_TYPE, par_helper_run);
    h->job = job;
    velo_task_keepalive(&h->ka, &h->header, &job->anchor);
    h->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(target, &h->header);
    velo_task_release(&h->header); /* the queue holds its own */
    return true;
}

/* Wait, on this thread, until no participant is counted in. */
static void
par_wait_quiet(par_job_t *job)
{
    unsigned tries = 0;
    while (atomic_load_explicit(&job->inflight, memory_order_seq_cst) != 0) {
        velo_thread_backoff(tries);
        if (tries < UINT_MAX) {
            tries++;
        }
    }
}

/* Fan [base, count) out over @p cores: @p per_elem_ns is the stride's
 * measured cost. */
static bool
par_fan_out(uint32_t cores, int64_t base, int64_t count, uint64_t per_elem_ns,
            const velo_par_ops_t *ops, void *env, void *caller_worker,
            velo_par_fault_t *fault)
{
    int64_t rest = count - base;
    int64_t chunk_len = rest / ((int64_t)cores * PAR_CHUNKS_PER_CORE);
    int64_t per_chunk_max =
        (int64_t)(PAR_CHUNK_NS / (per_elem_ns > 0 ? per_elem_ns : 1));
    if (chunk_len > per_chunk_max) {
        chunk_len = per_chunk_max;
    }
    if (chunk_len < 1) {
        chunk_len = 1;
    }
    par_job_t *job = calloc(1, sizeof *job);
    if (job == NULL) {
        return par_run(ops, caller_worker, base, count, fault);
    }
    velo_task_header_init(&job->anchor, PAR_JOB_TASK_TYPE, par_job_anchor_run);
    job->ops = ops;
    job->env = env;
    job->base = base;
    job->count = count;
    job->chunk_len = chunk_len;
    job->nchunks = (rest + chunk_len - 1) / chunk_len;
    job->rec_index = INT64_MAX;
    atomic_flag_clear_explicit(&job->rec_lock, memory_order_relaxed);
    atomic_init(&job->next, 0);
    atomic_init(&job->inflight, 0);
    atomic_init(&job->stop, 0);

    /* Every field is written: the target's queue lock publishes them. */
    uint32_t home = (uint32_t)velo_scheduler_self()->header.task_id;
    int64_t want = job->nchunks - 1;
    for (uint32_t j = 1; j < cores && want > 0; j++) {
        velo_scheduler_t *t = velo_lang_cluster_sched_at((home + j) % cores);
        if (t != NULL && par_spawn_helper(job, t)) {
            want--;
        }
    }

    atomic_fetch_add_explicit(&job->inflight, 1, memory_order_seq_cst);
    int64_t c;
    while ((c = par_claim(job)) >= 0) {
        par_chunk(job, caller_worker, c);
    }
    atomic_fetch_sub_explicit(&job->inflight, 1, memory_order_seq_cst);
    par_wait_quiet(job);

    bool ok = job->rec_index == INT64_MAX;
    if (!ok) {
        *fault = job->rec;
    }
    velo_task_release(&job->anchor);
    return ok;
}

bool
velo_par_fill(int64_t count, const velo_par_ops_t *ops, void *env,
              void *caller_worker, velo_par_fault_t *fault)
{
    if (count <= 0) {
        return true;
    }
    if (!velo_par_may_fan_out()) {
        return par_run(ops, caller_worker, 0, count, fault);
    }
    uint32_t cores = velo_lang_cluster_booted_cores();
    int64_t stride = count / ((int64_t)cores * 64);
    if (stride < 1) {
        stride = 1;
    }
    uint64_t t0 = velo_clock_host_ns();
    if (!par_run(ops, caller_worker, 0, stride, fault)) {
        return false;
    }
    uint64_t took = velo_clock_host_ns() - t0;
    if (stride == count) {
        return true;
    }
    uint64_t per_elem = took / (uint64_t)stride;
    double rest_ns = (double)took / (double)stride * (double)(count - stride);
    if (rest_ns < (double)VELO_CONFIG_PAR_THRESHOLD_NS) {
        return par_run(ops, caller_worker, stride, count, fault);
    }
    return par_fan_out(cores, stride, count, per_elem, ops, env, caller_worker,
                       fault);
}
