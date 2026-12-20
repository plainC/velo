/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/schedstats.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/text_out.h"
#include "velo/timer.h"

atomic_bool velo_schedstats_on_ = false;

/* One scheduler's histograms. Written only by the scheduler's own thread;
 * read mid-run by velo_schedstats_dump (see SINGLE WRITER below). */
typedef struct {
    _Atomic uint64_t slice[VELO_SCHEDSTATS_BUCKETS];
    _Atomic uint64_t wait[VELO_SCHEDSTATS_BUCKETS];
    _Atomic uint64_t slice_max_ns;
    _Atomic uint64_t wait_max_ns;
    _Atomic uint64_t overruns;
} schedstats_t;

/* SINGLE WRITER, MANY READERS. The owning scheduler thread is the only writer
 * of its counters; the shell's `stats` command reads them mid-run
 * (velo_schedstats_dump). Relaxed atomics make that read race-free; the
 * load+store pair (not a fetch_add) is deliberate -- one writer, so no lost
 * update, and it compiles to the plain add the hot path had. */
static inline void
bump(_Atomic uint64_t *c)
{
    atomic_store_explicit(c, atomic_load_explicit(c, memory_order_relaxed) + 1,
                          memory_order_relaxed);
}

static inline void
raise_max(_Atomic uint64_t *m, uint64_t v)
{
    if (v > atomic_load_explicit(m, memory_order_relaxed)) {
        atomic_store_explicit(m, v, memory_order_relaxed);
    }
}

static _Atomic(schedstats_t *) g_stats[VELO_CONFIG_MAX_SCHEDULERS];

/* Enqueue timestamps by task registry index; 0 means "no stamp". Atomic
 * (relaxed): a slot is touched by the enqueuing thread and by whichever
 * scheduler dispatches the task, and an index can be recycled. Index 0 is the
 * "unregistered" slot shared by many tasks, so it is never stamped. */
static _Atomic uint64_t *g_enqueue_ns;

static unsigned
log2_bucket(uint64_t v)
{
    unsigned b = 0;
    while (v > 1) {
        v >>= 1;
        b++;
    }
    return b;
}

void
velo_schedstats_note_enqueue(uint64_t task_index)
{
    if (task_index != 0 && task_index < VELO_CONFIG_MAX_TASKS) {
        atomic_store_explicit(&g_enqueue_ns[task_index], velo_clock_host_ns(),
                              memory_order_relaxed);
    }
}

uint64_t
velo_schedstats_take_enqueue(uint64_t task_index)
{
    if (task_index == 0 || task_index >= VELO_CONFIG_MAX_TASKS) {
        return 0;
    }
    return atomic_exchange_explicit(&g_enqueue_ns[task_index], 0,
                                    memory_order_relaxed);
}

void
velo_schedstats_note_slice(uint32_t sched_id, uint64_t enqueue_ns,
                           uint64_t slice_start_ns, uint64_t slice_ns,
                           bool over_budget)
{
    if (sched_id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return;
    }
    schedstats_t *st =
        atomic_load_explicit(&g_stats[sched_id], memory_order_acquire);
    if (st == NULL) {
        st = calloc(1, sizeof *st);
        if (st == NULL) {
            return;
        }
        atomic_store_explicit(&g_stats[sched_id], st, memory_order_release);
    }
    bump(&st->slice[log2_bucket(slice_ns)]);
    raise_max(&st->slice_max_ns, slice_ns);
    if (over_budget) {
        bump(&st->overruns);
    }
    if (enqueue_ns != 0) {
        uint64_t wait =
            slice_start_ns > enqueue_ns ? slice_start_ns - enqueue_ns : 0;
        bump(&st->wait[log2_bucket(wait)]);
        raise_max(&st->wait_max_ns, wait);
    }
}

/* "VELO_SCHEDSTATS sched=<id> kind=<slice|wait> n=<count> max_ns=<ns>
 *  overruns=<n> b<k>=<count> ..." with only the non-empty buckets. One line per
 * scheduler and kind; tools/latency_report.sh is the only parser. */
static void
print_kind(FILE *out, unsigned id, const char *kind, const _Atomic uint64_t *h,
           uint64_t max_ns, uint64_t overruns)
{
    uint64_t snap[VELO_SCHEDSTATS_BUCKETS];
    uint64_t n = 0;
    for (unsigned b = 0; b < VELO_SCHEDSTATS_BUCKETS; b++) {
        snap[b] = atomic_load_explicit(&h[b], memory_order_relaxed);
        n += snap[b];
    }
    if (n == 0) {
        return;
    }
    velo_text_printf(out,
                     "VELO_SCHEDSTATS sched=%u kind=%s n=%llu max_ns=%llu "
                     "overruns=%llu",
                     id, kind, (unsigned long long)n,
                     (unsigned long long)max_ns, (unsigned long long)overruns);
    for (unsigned b = 0; b < VELO_SCHEDSTATS_BUCKETS; b++) {
        if (snap[b] != 0) {
            velo_text_printf(out, " b%u=%llu", b, (unsigned long long)snap[b]);
        }
    }
    velo_text_putc('\n', out);
}

bool
velo_schedstats_dump(FILE *out)
{
    if (!velo_schedstats_enabled()) {
        return false;
    }
    for (unsigned id = 0; id < VELO_CONFIG_MAX_SCHEDULERS; id++) {
        const schedstats_t *st =
            atomic_load_explicit(&g_stats[id], memory_order_acquire);
        if (st == NULL) {
            continue;
        }
        print_kind(
            out, id, "slice", st->slice,
            atomic_load_explicit(&st->slice_max_ns, memory_order_relaxed),
            atomic_load_explicit(&st->overruns, memory_order_relaxed));
        print_kind(out, id, "wait", st->wait,
                   atomic_load_explicit(&st->wait_max_ns, memory_order_relaxed),
                   0);
    }
    return true;
}

static void
report_at_exit(void)
{
    (void)velo_schedstats_dump(stderr);
    fflush(stderr);
}

void
velo_schedstats_init(void)
{
    const char *v = getenv("VELO_SCHEDSTATS");
    if (v == NULL || v[0] == '\0' || strcmp(v, "0") == 0 ||
        velo_schedstats_enabled()) {
        return;
    }
    g_enqueue_ns = calloc(VELO_CONFIG_MAX_TASKS, sizeof *g_enqueue_ns);
    if (g_enqueue_ns == NULL) {
        return;
    }
    atomic_store_explicit(&velo_schedstats_on_, true, memory_order_relaxed);
    (void)atexit(report_at_exit);
}
