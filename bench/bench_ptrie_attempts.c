/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_attempts.c
 * @brief The numbers the long-body rule waits on (gitea #68,
 *        docs/shared-collections-transactions.md section 4.5): what an
 *        attempt's body length costs the commit gate.
 *
 * A velo program cannot see the commit gate, a re-run or the limbo, so this
 * drives attempts straight through velo/collections/ptrie.h. Each row runs W
 * writer threads (each owns a scheduler, as a writer task's thread does), and
 * every attempt READS `body` keys (1, 64, 10^4) and then increments ONE shared
 * counter key, so a commit that lands between another attempt's begin and its
 * commit makes that one re-run. Per row:
 *
 *  - gate holds     re-runs: every begin after a conflict takes the commit gate
 *                   in ticket order (ptrie.h), so a re-run IS a gate hold;
 *  - hold ns        mean and max of begin-returned to commit-returned on a
 * gated attempt: an UPPER BOUND on how long the gate keeps every other
 * committer out (it includes the retire/reclaim tail after the gate is
 * released);
 *  - re-runs/commit attempts beyond the first, per commit;
 *  - limbo peak     the largest number of displaced nodes any writer's own
 *                   scheduler limbo (velo_qsbr_pending) held after a commit,
 *                   awaiting a grace period. The commit itself reclaims, and
 *                   each writer reports quiescence and reclaims every 32
 *                   commits, as a scheduler's slice boundary does; a grace
 *                   period needs every peer to report, so the peak follows the
 *                   peers' cadence and is sensitive to load;
 *
 * Usage: bench_ptrie_attempts [SCALE_PERCENT [MAX_WRITERS]]   (100, 8)
 *
 * The harness verifies its own answer (the counter equals the commits, every
 * call succeeded) and exits 1 otherwise. ONLY that exit status is gated, by
 * ctest case bench_ptrie_attempts_runs at a scaled-down size; NEVER read a
 * number out of that log. Real numbers: tools/bench_report.sh on an idle box.
 * The header line states the load average the run saw.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/timer.h"         /* velo_clock_now_ns */
#include "velo/types.h"         /* velo_scheduler_t */

enum { KEYSPACE = 4096, COUNTER_KEY = KEYSPACE, MAX_WRITERS_CAP = 16 };

static const unsigned k_bodies[] = {1, 64, 10000};
static const unsigned k_writer_counts[] = {1, 2, 4, 8};

/* Commits per writer at 100 % scale, by body length: each row costs about the
 * same order of reads. */
static unsigned
commits_for(unsigned body, unsigned scale)
{
    unsigned base = body == 1 ? 20000u : body == 64 ? 4000u : 100u;
    unsigned n = (unsigned)((uint64_t)base * scale / 100u);
    return n < 4 ? 4 : n;
}

typedef struct {
    uint64_t holds;   /* gated attempts */
    uint64_t hold_ns; /* summed hold */
    uint64_t hold_max;
    uint64_t attempts;
    uint64_t commits;
    uint64_t limbo_peak;
    bool error;
} stats_t;

static velo_ptrie_t *g_trie;
static unsigned g_body;
static unsigned g_commits;
static unsigned g_writers;
static atomic_int g_ready;
static atomic_int g_done;
static stats_t g_stats[MAX_WRITERS_CAP];

/* Start together, and keep every scheduler alive until all writers are done: a
 * scheduler's teardown frees its limbo at once. */
static void
barrier(atomic_int *count, int n)
{
    atomic_fetch_add(count, 1);
    while (atomic_load(count) < n) {
        velo_thread_yield();
    }
}

/* A slice boundary: hold nothing, report quiescence, reclaim a batch. */
static void
slice_boundary(unsigned qid)
{
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    (void)velo_qsbr_reclaim_quiescent(limbo, qid, VELO_QSBR_RECLAIM_BATCH);
}

static void
writer_work(unsigned writer, unsigned qid)
{
    stats_t *st = &g_stats[writer];
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_trie);
    if (a == NULL) {
        st->error = true;
        return;
    }
    uint64_t cursor = (uint64_t)writer * 977u;
    for (unsigned i = 0; i < g_commits; i++) {
        int rc;
        unsigned run = 0;
        uint64_t gated_at = 0;
        do {
            if (velo_ptrie_attempt_begin(a) != 0) {
                st->error = true;
                velo_ptrie_attempt_destroy(a);
                return;
            }
            /* Every begin after a conflict holds the gate until commit. */
            if (run > 0) {
                gated_at = velo_clock_now_ns();
            }
            for (unsigned r = 0; r < g_body; r++) {
                (void)velo_ptrie_attempt_find(
                    a, (cursor + r) % (uint64_t)KEYSPACE, 0);
            }
            uintptr_t c = velo_ptrie_attempt_find(a, COUNTER_KEY, 0);
            if (velo_ptrie_attempt_insert(a, COUNTER_KEY, c + 1) != 0) {
                st->error = true;
            }
            rc = velo_ptrie_attempt_commit(a);
            st->attempts++;
            if (run > 0) {
                uint64_t held = velo_clock_now_ns() - gated_at;
                st->holds++;
                st->hold_ns += held;
                if (held > st->hold_max) {
                    st->hold_max = held;
                }
            }
            run++;
            /* A gated attempt cannot lose again (ptrie.h). */
            if (run > 2) {
                st->error = true;
            }
        } while (rc == VELO_PTRIE_CONFLICT && run <= 2);
        if (rc < 0) {
            st->error = true;
            break;
        }
        st->commits++;
        cursor += g_body;
        uint64_t pending = velo_qsbr_pending(velo_scheduler_gc_domain());
        if (pending > st->limbo_peak) {
            st->limbo_peak = pending;
        }
        if ((i & 31) == 0) {
            slice_boundary(qid);
        }
    }
    velo_ptrie_attempt_destroy(a);
}

static void *
writer_main(void *arg)
{
    unsigned writer = (unsigned)(uintptr_t)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        g_stats[writer].error = true;
        barrier(&g_ready, (int)g_writers);
        barrier(&g_done, (int)g_writers);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_ready, (int)g_writers);
    writer_work(writer, qid);
    velo_qsbr_offline(qid);
    barrier(&g_done, (int)g_writers);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* One row; 0, or 1 on a wrong answer. */
static int
run_row(unsigned body, unsigned writers, unsigned scale)
{
    g_body = body;
    g_writers = writers;
    g_commits = commits_for(body, scale);
    atomic_store(&g_ready, 0);
    atomic_store(&g_done, 0);
    for (unsigned w = 0; w < MAX_WRITERS_CAP; w++) {
        g_stats[w] = (stats_t){0};
    }
    velo_scheduler_reset_ids();
    g_trie = velo_ptrie_create();
    if (g_trie == NULL) {
        return 1;
    }
    bool seeded = velo_ptrie_insert(g_trie, COUNTER_KEY, 0) == 0;
    for (uint64_t k = 0; seeded && k < KEYSPACE; k++) {
        seeded = velo_ptrie_insert(g_trie, k, (uintptr_t)(k + 1)) == 0;
    }
    if (!seeded) {
        velo_ptrie_destroy(g_trie);
        g_trie = NULL;
        return 1;
    }

    velo_thread_t threads[MAX_WRITERS_CAP];
    uint64_t t0 = velo_clock_now_ns();
    for (unsigned w = 0; w < writers; w++) {
        if (velo_thread_spawn(&threads[w], writer_main, (void *)(uintptr_t)w) !=
            0) {
            fprintf(stderr, "bench_ptrie_attempts: thread spawn failed\n");
            exit(1);
        }
    }
    for (unsigned w = 0; w < writers; w++) {
        velo_thread_join(&threads[w]);
    }
    double secs = (double)(velo_clock_now_ns() - t0) / 1e9;

    stats_t sum = {0};
    bool error = false;
    for (unsigned w = 0; w < writers; w++) {
        const stats_t *s = &g_stats[w];
        sum.holds += s->holds;
        sum.hold_ns += s->hold_ns;
        sum.attempts += s->attempts;
        sum.commits += s->commits;
        if (s->hold_max > sum.hold_max) {
            sum.hold_max = s->hold_max;
        }
        if (s->limbo_peak > sum.limbo_peak) {
            sum.limbo_peak = s->limbo_peak;
        }
        error = error || s->error;
    }
    uintptr_t counter = velo_ptrie_find(g_trie, COUNTER_KEY, 0);
    velo_ptrie_destroy(g_trie);
    g_trie = NULL;

    uint64_t want = (uint64_t)writers * g_commits;
    int bad = error || sum.commits != want || (uint64_t)counter != want;
    printf("%6u %3u %9llu %8llu %12.0f %12llu %10.3f %10llu %10.0f%s\n", body,
           writers, (unsigned long long)sum.commits,
           (unsigned long long)sum.holds,
           sum.holds != 0 ? (double)sum.hold_ns / (double)sum.holds : 0.0,
           (unsigned long long)sum.hold_max,
           sum.commits != 0
               ? (double)(sum.attempts - sum.commits) / (double)sum.commits
               : 0.0,
           (unsigned long long)sum.limbo_peak,
           secs > 0 ? (double)sum.commits / secs : 0.0,
           bad ? "  WRONG ANSWER" : "");
    return bad;
}

static double
load1(void)
{
    double v = -1.0;
    FILE *f = fopen("/proc/loadavg", "r");
    if (f != NULL) {
        char buf[64];
        if (fgets(buf, sizeof buf, f) != NULL) {
            char *end = NULL;
            double d = strtod(buf, &end);
            if (end != buf) {
                v = d;
            }
        }
        fclose(f);
    }
    return v;
}

static void
print_load(const char *when)
{
    double v = load1();
    if (v < 0) {
        printf("bench_ptrie_attempts: load1 n/a at %s\n", when);
    } else {
        printf("bench_ptrie_attempts: load1 %.2f at %s\n", v, when);
    }
}

int
main(int argc, char **argv)
{
    unsigned scale = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 100;
    unsigned max_writers = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 10) : 8;
    if (scale == 0 || scale > 10000 || max_writers == 0 ||
        max_writers > MAX_WRITERS_CAP) {
        fprintf(stderr, "usage: bench_ptrie_attempts [SCALE_PERCENT "
                        "[MAX_WRITERS<=16]]\n");
        return 2;
    }
    printf("bench_ptrie_attempts: scale %u%%, up to %u writers\n", scale,
           max_writers);
    print_load("start");
    printf("one attempt = `body` reads + one increment of a shared counter; "
           "a re-run takes the commit gate\n");
    printf("%6s %3s %9s %8s %12s %12s %10s %10s %10s\n", "body", "W", "commits",
           "holds", "hold-mean-ns", "hold-max-ns", "reruns/c", "limbo-pk",
           "commits/s");
    int bad = 0;
    for (size_t b = 0; b < sizeof k_bodies / sizeof k_bodies[0]; b++) {
        for (size_t w = 0;
             w < sizeof k_writer_counts / sizeof k_writer_counts[0]; w++) {
            if (k_writer_counts[w] > max_writers) {
                continue;
            }
            bad |= run_row(k_bodies[b], k_writer_counts[w], scale);
        }
    }
    print_load("end");
    return bad ? 1 : 0;
}
