/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_served_dict.c
 * @brief A `served Dict` (gitea #1189, DEC-1189-1..5) on the REAL runtime:
 *        client TASKS that park on a future per op, against `shared Dict`'s
 *        ptrie read and written by client tasks on the same engines.
 *
 * Usage: bench_served_dict ARM P S MIX uniform|hot [SECS [ROUNDS]]
 *        bench_served_dict   (no arguments: the report sweep, below)
 *   ARM   shared: S client tasks, each on its own scheduler, read the ptrie
 *                 lock-free and write it by root CAS (combining on).
 *         served: S client tasks send every op (read or write) to one owner
 *                 task on scheduler S and PARK on a future until it answers
 *                 (request/reply, every op atomic: DEC-1189-3 (a)). Requests
 *                 ride one single-producer ring per scheduler (or, with
 *                 SERVED_INBOX=stack, one lock-free MPSC stack); the owner
 *                 drains them, applies each op to a plain open-addressing
 *                 map in arrival order and fulfils each future (a remote
 *                 wake).
 *   P     keys prefilled; uniform picks over all P, hot over the first 64.
 *   S     client tasks (one scheduler each); served runs one more, the
 *         owner's (it spins with YIELD while idle: a dedicated core).
 *   MIX   the read percentage.
 *   SECS  measured seconds per round (default 2) after a 0.5 s warm-up;
 *         ROUNDS rounds (default 7). Each round prints its row; the summary
 *         prints the median, min and max of ops/s and the median p99.9.
 *
 * SERVED_TPS=<n> (default 1) runs n client tasks per client scheduler, so a
 * scheduler has other work while one of its tasks waits.
 *
 * Per round it prints the per-scheduler ops/s spread (min/max): a client
 * scheduler far below the others probably ran on an efficiency core (macOS
 * cannot pin a thread; every thread asks QOS_CLASS_USER_INTERACTIVE there).
 * Every round checks every prefilled key still holds a value some client or
 * the prefill wrote; a wrong value exits 1.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <pthread/qos.h>
#endif
#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "velo/bitops.h" /* velo_bit_clz64 */
#include "velo/collections/ptrie.h"
#include "velo/core/sync.h"   /* velo_mutex_create / velo_cond_create */
#include "velo/core/thread.h" /* velo_thread_spawn / _join */
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/timer.h"         /* velo_clock_now_ns */
#include "velo/types.h"

#define HOT_N 64u
#define LAT_BUCKETS 256u
#define MAX_ROUNDS 64u
#define MAX_S 64u
#define BATCH 256u

typedef enum { ARM_SHARED, ARM_SERVED } arm_t;

/* One request: lives in its client task while the op is in flight. */
typedef struct req {
    struct req *next;
    uint64_t key;
    uint64_t value; /* a write's value; 0: a read */
    velo_future_t *reply;
} req_t;

typedef struct {
    velo_task_header_t header;
    unsigned w;
    uint64_t rng;
    uint64_t wseq;
    uint64_t t0;
    bool measuring;
    _Atomic uint64_t ops; /* the main thread reads it mid-round */
    uint64_t lat[LAT_BUCKETS];
    req_t req;
} client_t;

typedef struct {
    velo_task_header_t header;
} owner_t;

typedef struct {
    velo_engine_t *engine;
    velo_scheduler_t *sched;
} core_t;

static arm_t g_arm;
static size_t g_p;
static unsigned g_s;
static unsigned g_tps = 1; /* client tasks per client scheduler */
static unsigned g_read_pct;
static bool g_hot;
static velo_ptrie_t *g_trie;
static uint64_t *g_table; /* the owner's map: key, value pairs */
static size_t g_mask;
static _Atomic(req_t *) g_inbox; /* the owner's MPSC stack */

/* SERVED_INBOX=lanes (the default): one single-producer ring per scheduler
 * instead of the stack. Every task a scheduler runs runs on its one thread,
 * so the ring of the CURRENT scheduler has one producer even after a steal;
 * no line is written by two client cores. */
#define LANE_CAP 1024u
typedef struct {
    _Alignas(64) _Atomic uint64_t tail; /* the producer's */
    _Alignas(64) _Atomic uint64_t head; /* the owner's */
    req_t *items[LANE_CAP];
} lane_t;
static lane_t g_lanes[MAX_S + 1];
static unsigned g_nlanes;
static bool g_use_lanes = true;
static _Atomic int g_state; /* 0 warm-up, 1 measuring, 2 stop */
static _Atomic unsigned g_clients_live;
static atomic_int g_error;

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint64_t
xorshift(uint64_t *s)
{
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

static uint64_t
key_of(size_t i)
{
    return splitmix64(i + 1) | 1u;
}

static unsigned
lat_bucket(uint64_t ns)
{
    if (ns < 8) {
        return (unsigned)ns;
    }
    unsigned lg = 63u - velo_bit_clz64(ns);
    unsigned sub = (unsigned)((ns >> (lg - 3)) & 7u);
    unsigned b = (lg - 2) * 8u + sub;
    return b < LAT_BUCKETS ? b : LAT_BUCKETS - 1;
}

static double
lat_floor(unsigned b)
{
    if (b < 8) {
        return b;
    }
    unsigned lg = b / 8u + 2u;
    unsigned sub = b % 8u;
    return (double)((1ull << lg) + ((uint64_t)sub << (lg - 3)));
}

static double
lat_quantile(const uint64_t *lat, double q)
{
    uint64_t total = 0;
    for (unsigned b = 0; b < LAT_BUCKETS; b++) {
        total += lat[b];
    }
    if (total == 0) {
        return 0;
    }
    uint64_t want = (uint64_t)(q * (double)total);
    uint64_t seen = 0;
    for (unsigned b = 0; b < LAT_BUCKETS; b++) {
        seen += lat[b];
        if (seen > want) {
            return lat_floor(b);
        }
    }
    return lat_floor(LAT_BUCKETS - 1);
}

/* ---- the owner's map ---------------------------------------------------- */

static uint64_t *
table_at(uint64_t key)
{
    size_t i = (size_t)splitmix64(key) & g_mask;
    for (;;) {
        uint64_t *e = &g_table[2 * i];
        if (e[0] == key || e[0] == 0) {
            return e;
        }
        i = (i + 1) & g_mask;
    }
}

/* ---- the owner task ----------------------------------------------------- */

static velo_task_status_t
owner_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    for (unsigned spin = 0; g_use_lanes && spin < 64; spin++) {
        for (unsigned l = 0; l < g_nlanes; l++) {
            lane_t *ln = &g_lanes[l];
            uint64_t h = atomic_load_explicit(&ln->head, memory_order_relaxed);
            uint64_t t = atomic_load_explicit(&ln->tail, memory_order_acquire);
            if (h == t) {
                continue;
            }
            for (; h != t; h++) {
                req_t *rq = ln->items[h & (LANE_CAP - 1)];
                velo_future_t *f = rq->reply;
                uint64_t *e = table_at(rq->key);
                uint64_t answer = 0;
                if (rq->value != 0) {
                    e[0] = rq->key;
                    e[1] = rq->value;
                } else if (e[0] == rq->key) {
                    answer = e[1];
                }
                velo_promise_fulfill(f, &answer, sizeof answer);
                velo_future_release(f);
            }
            atomic_store_explicit(&ln->head, h, memory_order_release);
            spin = 0;
        }
    }
    for (unsigned spin = 0; !g_use_lanes && spin < 64; spin++) {
        req_t *head =
            atomic_exchange_explicit(&g_inbox, NULL, memory_order_acquire);
        if (head == NULL) {
            continue;
        }
        req_t *fifo = NULL; /* the stack is LIFO: arrival order back */
        while (head != NULL) {
            req_t *next = head->next;
            head->next = fifo;
            fifo = head;
            head = next;
        }
        while (fifo != NULL) {
            req_t *r = fifo;
            fifo = r->next;
            velo_future_t *f = r->reply; /* r is the client's once fulfilled */
            uint64_t *e = table_at(r->key);
            uint64_t answer = 0;
            if (r->value != 0) {
                e[0] = r->key;
                e[1] = r->value;
            } else if (e[0] == r->key) {
                answer = e[1];
            }
            velo_promise_fulfill(f, &answer, sizeof answer);
            velo_future_release(f); /* the owner's reference */
        }
        spin = 0;
    }
    if (atomic_load_explicit(&g_clients_live, memory_order_acquire) == 0) {
        VELO_TASK_SUCCEED(self);
    }
    VELO_TASK_YIELD(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ---- the client tasks --------------------------------------------------- */

VELO_TASK_STATES_2(OP_START, OP_DONE);

/* The next op of @p c: its key, and its value (0: a read). */
static void
next_op(client_t *c, uint64_t *key, uint64_t *value)
{
    uint64_t r = xorshift(&c->rng);
    size_t slot = (size_t)((r >> 8) % (g_hot ? HOT_N : g_p));
    *key = key_of(slot);
    bool read = (unsigned)(r % 100) < g_read_pct;
    *value = read ? 0 : (((uint64_t)c->w << 40 | ++c->wseq) << 1 | 1u);
}

/* Starts measuring at state 1; true at state 2 (stop). */
static bool
client_phase(client_t *c)
{
    int state = atomic_load_explicit(&g_state, memory_order_relaxed);
    if (state == 1 && !c->measuring) {
        c->measuring = true;
        memset(c->lat, 0, sizeof c->lat);
        atomic_store_explicit(&c->ops, 0, memory_order_relaxed);
    }
    return state == 2;
}

static velo_task_status_t
served_client_run(velo_task_header_t *self)
{
    client_t *c = VELO_CONTAINER_OF(self, client_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, OP_START, OP_DONE);

OP_START_label:
    if ((atomic_load_explicit(&c->ops, memory_order_relaxed) & (BATCH - 1)) ==
            0 &&
        client_phase(c)) {
        atomic_fetch_sub_explicit(&g_clients_live, 1, memory_order_release);
        VELO_TASK_SUCCEED(self);
    }
    {
        req_t *r = &c->req;
        next_op(c, &r->key, &r->value);
        r->reply = velo_future_create();
        if (r->reply == NULL) {
            atomic_store(&g_error, 1);
            atomic_fetch_sub(&g_clients_live, 1);
            VELO_TASK_SUCCEED(self);
        }
        velo_future_acquire(r->reply); /* the owner's reference */
        c->t0 = velo_clock_now_ns();
        if (g_use_lanes) {
            lane_t *ln = &g_lanes[tl_velo_this_thread_scheduler_id];
            uint64_t t = atomic_load_explicit(&ln->tail, memory_order_relaxed);
            while (t - atomic_load_explicit(&ln->head, memory_order_acquire) >=
                   LANE_CAP) {
                /* full: cannot be with at most 64 tasks per scheduler */
            }
            ln->items[t & (LANE_CAP - 1)] = r;
            atomic_store_explicit(&ln->tail, t + 1, memory_order_release);
        } else {
            req_t *head = atomic_load_explicit(&g_inbox, memory_order_relaxed);
            do {
                r->next = head;
            } while (!atomic_compare_exchange_weak_explicit(
                &g_inbox, &head, r, memory_order_release,
                memory_order_relaxed));
        }
        self->user_state = OP_DONE;
        return velo_future_await(self, r->reply);
    }

OP_DONE_label: {
    uint64_t answer = 0;
    (void)velo_future_get(c->req.reply, &answer, sizeof answer);
    velo_future_release(c->req.reply);
    c->req.reply = NULL;
    c->lat[lat_bucket(velo_clock_now_ns() - c->t0)]++;
    atomic_fetch_add_explicit(&c->ops, 1, memory_order_relaxed);
}
    goto OP_START_label;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
shared_client_run(velo_task_header_t *self)
{
    client_t *c = VELO_CONTAINER_OF(self, client_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (client_phase(c)) {
        atomic_fetch_sub_explicit(&g_clients_live, 1, memory_order_release);
        VELO_TASK_SUCCEED(self);
    }
    for (unsigned i = 0; i < BATCH; i++) {
        uint64_t key;
        uint64_t value;
        next_op(c, &key, &value);
        uint64_t t0 = velo_clock_now_ns();
        if (value == 0) {
            (void)velo_ptrie_find(g_trie, key, 0);
        } else if (velo_ptrie_insert(g_trie, key, value) != 0) {
            atomic_store(&g_error, 1);
        }
        c->lat[lat_bucket(velo_clock_now_ns() - t0)]++;
    }
    atomic_fetch_add_explicit(&c->ops, BATCH, memory_order_relaxed);
    VELO_TASK_YIELD(self); /* a slice boundary: the scheduler's quiescence */

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ---- a round ------------------------------------------------------------ */

static void *
core_main(void *arg)
{
    core_t *k = arg;
#if defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    velo_worker_attach(k->sched);
    velo_engine_run(k->engine);
    return NULL;
}

static bool
check(void)
{
    for (size_t i = 0; i < g_p; i++) {
        uint64_t k = key_of(i);
        uint64_t v = 0;
        if (g_arm == ARM_SHARED) {
            v = (uint64_t)velo_ptrie_find(g_trie, k, 0);
        } else {
            uint64_t *e = table_at(k);
            v = e[0] == k ? e[1] : 0;
        }
        if (v == 0 || (v & 1u) == 0) {
            fprintf(stderr, "bench_served_dict: key %zu holds %llu\n", i,
                    (unsigned long long)v);
            return false;
        }
    }
    return true;
}

static bool
prefill(void)
{
    if (g_arm == ARM_SHARED) {
        g_trie = velo_ptrie_create();
        uint64_t *keys = malloc(g_p * sizeof *keys);
        uintptr_t *vals = malloc(g_p * sizeof *vals);
        if (g_trie == NULL || keys == NULL || vals == NULL) {
            free(keys);
            free(vals);
            return false;
        }
        for (size_t i = 0; i < g_p; i++) {
            keys[i] = key_of(i);
            vals[i] = (uintptr_t)(i << 1 | 1u);
        }
        int rc = velo_ptrie_insert_many(g_trie, keys, vals, g_p);
        free(keys);
        free(vals);
        return rc == 0;
    }
    size_t cap = 1;
    while (cap < 2 * g_p) {
        cap <<= 1;
    }
    g_mask = cap - 1;
    g_table = calloc(2 * cap, sizeof *g_table);
    if (g_table == NULL) {
        return false;
    }
    for (size_t i = 0; i < g_p; i++) {
        uint64_t *e = table_at(key_of(i));
        e[0] = key_of(i);
        e[1] = (uint64_t)(i << 1 | 1u);
    }
    return true;
}

/* A round that cannot set up ends the study: nothing it made is released. */
static _Noreturn void
setup_failed(const char *what)
{
    fprintf(stderr, "bench_served_dict: out of memory for %s\n", what);
    exit(1);
}

/* out: ops/s, p50, p99, p99.9 (ns), the slowest and fastest client's ops/s. */
static bool
run_round(double secs, unsigned round, double *out)
{
    unsigned n = g_s + (g_arm == ARM_SERVED ? 1u : 0u);
    velo_scheduler_t *topo[MAX_S + 1] = {0};
    core_t cores[MAX_S + 1];
    velo_thread_t threads[MAX_S + 1];
    unsigned nc = g_s * g_tps;
    client_t *clients = calloc(nc, sizeof *clients);
    owner_t owner;
    velo_mutex_t *mtx = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    if (clients == NULL || mtx == NULL || cond == NULL) {
        setup_failed("round state");
    }
    atomic_store(&g_state, 0);
    atomic_store(&g_clients_live, nc);
    atomic_store(&g_inbox, NULL);
    g_nlanes = n;
    for (unsigned l = 0; l < n; l++) {
        atomic_store(&g_lanes[l].head, 0);
        atomic_store(&g_lanes[l].tail, 0);
    }
    velo_scheduler_reset_ids();
    for (unsigned i = 0; i < n; i++) {
        topo[i] = velo_scheduler_create();
        if (topo[i] == NULL) {
            setup_failed("a scheduler");
        }
        velo_scheduler_set_sync(topo[i], mtx, cond);
        velo_worker_attach(topo[i]);
    }
    for (unsigned i = 0; i < n; i++) {
        cores[i].engine = velo_engine_create(topo[i], n, i);
        cores[i].sched = topo[i];
        if (cores[i].engine == NULL) {
            setup_failed("an engine");
        }
    }
    for (unsigned c = 0; c < nc; c++) {
        client_t *cl = &clients[c];
        cl->w = c;
        cl->rng = splitmix64(0x243f6a8885a308d3ull + c + 1000ull * round) | 1u;
        velo_task_header_init(&cl->header, 30,
                              g_arm == ARM_SERVED ? served_client_run
                                                  : shared_client_run);
        cl->header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(topo[c % g_s], &cl->header);
    }
    if (g_arm == ARM_SERVED) {
        velo_task_header_init(&owner.header, 30, owner_run);
        owner.header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(topo[g_s], &owner.header);
    }
    for (unsigned i = 0; i < n; i++) {
        velo_thread_spawn(&threads[i], core_main, &cores[i]);
    }
    velo_thread_sleep_ns(500000000ull);
    atomic_store(&g_state, 1);
    uint64_t t0 = velo_clock_now_ns();
    velo_thread_sleep_ns((uint64_t)(secs * 1e9));
    uint64_t per[MAX_S] = {0}; /* per client SCHEDULER */
    for (unsigned c = 0; c < nc; c++) {
        per[c % g_s] +=
            atomic_load_explicit(&clients[c].ops, memory_order_relaxed);
    }
    double el = (double)(velo_clock_now_ns() - t0) / 1e9;
    atomic_store(&g_state, 2);
    while (atomic_load(&g_clients_live) > 0) {
        velo_thread_sleep_ns(1000000ull);
    }
    velo_thread_sleep_ns(20000000ull); /* the owner sees no client left */
    for (unsigned i = 0; i < n; i++) {
        velo_engine_request_shutdown(cores[i].engine);
    }
    for (unsigned i = 0; i < n; i++) {
        velo_thread_join(&threads[i]);
    }
    for (unsigned i = 0; i < n; i++) {
        velo_engine_destroy(cores[i].engine);
        velo_scheduler_destroy(topo[i]);
    }
    velo_mutex_destroy(mtx);
    velo_cond_destroy(cond);
    uint64_t lat[LAT_BUCKETS] = {0};
    uint64_t ops = 0;
    double lo = 0;
    double hi = 0;
    for (unsigned c = 0; c < g_s; c++) {
        ops += per[c];
        double rate = (double)per[c] / el;
        lo = c == 0 || rate < lo ? rate : lo;
        hi = c == 0 || rate > hi ? rate : hi;
    }
    for (unsigned c = 0; c < nc; c++) {
        for (unsigned b = 0; b < LAT_BUCKETS; b++) {
            lat[b] += clients[c].lat[b];
        }
    }
    free(clients);
    out[0] = (double)ops / el;
    out[1] = lat_quantile(lat, 0.50);
    out[2] = lat_quantile(lat, 0.99);
    out[3] = lat_quantile(lat, 0.999);
    out[4] = lo;
    out[5] = hi;
    return atomic_load(&g_error) == 0 && check();
}

static int
cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

static const char *const ARM_NAME[] = {"shared", "served"};

/* One configuration: prefill, `rounds` measured rounds, the summary row. */
static int
run_config(arm_t arm, size_t p, unsigned s, unsigned read_pct, bool hot,
           double secs, unsigned rounds)
{
    g_arm = arm;
    g_p = p;
    g_s = s;
    g_read_pct = read_pct;
    g_hot = hot;
    if (!prefill()) {
        fprintf(stderr, "bench_served_dict: prefill failed\n");
        return 1;
    }
    double runs[MAX_ROUNDS][6];
    for (unsigned r = 0; r < rounds; r++) {
        if (!run_round(secs, r, runs[r])) {
            fprintf(stderr, "bench_served_dict: round %u failed\n", r + 1);
            return 1;
        }
        printf("served_dict round%u %s S=%u read=%u%% %s ops/s %.0f p50 %.0f "
               "p99 %.0f p99.9 %.0f ns scheduler ops/s min %.0f max %.0f\n",
               r + 1, ARM_NAME[g_arm], g_s, g_read_pct,
               g_hot ? "hot" : "uniform", runs[r][0], runs[r][1], runs[r][2],
               runs[r][3], runs[r][4], runs[r][5]);
        fflush(stdout);
    }
    double v[MAX_ROUNDS];
    double q[MAX_ROUNDS];
    for (unsigned r = 0; r < rounds; r++) {
        v[r] = runs[r][0];
        q[r] = runs[r][3];
    }
    qsort(v, rounds, sizeof v[0], cmp_double);
    qsort(q, rounds, sizeof q[0], cmp_double);
    printf("served_dict summary %s S=%u read=%u%% %s ops/s median %.0f min "
           "%.0f max %.0f p99.9 median %.0f ns rounds %u\n",
           ARM_NAME[g_arm], g_s, g_read_pct, g_hot ? "hot" : "uniform",
           v[rounds / 2], v[0], v[rounds - 1], q[rounds / 2], rounds);
    velo_ptrie_destroy(g_trie);
    free(g_table);
    g_trie = NULL;
    g_table = NULL;
    return 0;
}

static long
cpu_count(void)
{
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (long)si.dwNumberOfProcessors;
#else
    return sysconf(_SC_NPROCESSORS_ONLN);
#endif
}

/* REPORT mode (no arguments, tools/bench_report.sh): shared against served at
 * 1, 2 and 4 clients (served runs one more scheduler for the owner, so the
 * sweep stops where clients + 1 exceeds the CPUs), read-heavy and
 * write-heavy, uniform keys; 3 rounds of 1 s each, about 45 s in all. */
static int
report_sweep(void)
{
    static const unsigned clients[] = {1, 2, 4};
    static const unsigned reads[] = {95, 5};
    long cpus = cpu_count();
    for (unsigned c = 0; c < sizeof clients / sizeof clients[0]; c++) {
        if (clients[c] > 1 && (long)clients[c] + 1 > cpus) {
            break;
        }
        for (unsigned m = 0; m < sizeof reads / sizeof reads[0]; m++) {
            for (int arm = ARM_SHARED; arm <= ARM_SERVED; arm++) {
                if (run_config((arm_t)arm, 65536, clients[c], reads[m], false,
                               1.0, 3) != 0) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

int
main(int argc, char **argv)
{
    bool report = argc == 1;
    if (argc < 6 && !report) {
        fprintf(stderr, "usage: bench_served_dict [shared|served P S READ%% "
                        "uniform|hot [SECS [ROUNDS]]]\n"
                        "       (no arguments: the report sweep)\n");
        return 2;
    }
    int arm = report                           ? ARM_SHARED
              : strcmp(argv[1], "shared") == 0 ? ARM_SHARED
              : strcmp(argv[1], "served") == 0 ? ARM_SERVED
                                               : -1;
    size_t p = report ? 0 : strtoull(argv[2], NULL, 10);
    unsigned s = report ? 1 : (unsigned)strtoul(argv[3], NULL, 10);
    unsigned read_pct = report ? 0 : (unsigned)strtoul(argv[4], NULL, 10);
    bool hot = !report && strcmp(argv[5], "hot") == 0;
    double secs = argc > 6 ? strtod(argv[6], NULL) : 2.0;
    unsigned rounds = argc > 7 ? (unsigned)strtoul(argv[7], NULL, 10) : 7u;
    if (!report &&
        (arm < 0 || p < HOT_N || s == 0 || s > MAX_S || read_pct > 100 ||
         rounds == 0 || rounds > MAX_ROUNDS || secs <= 0)) {
        fprintf(stderr, "bench_served_dict: bad arguments\n");
        return 2;
    }
    const char *tps = getenv("SERVED_TPS");
    if (tps != NULL) {
        g_tps = (unsigned)strtoul(tps, NULL, 10);
        if (g_tps == 0 || g_tps > 64) {
            fprintf(stderr, "bench_served_dict: SERVED_TPS 1-64\n");
            return 2;
        }
    }
    printf("tasks per client scheduler: %u\n", g_tps);
    const char *inbox = getenv("SERVED_INBOX");
    g_use_lanes = inbox == NULL || strcmp(inbox, "stack") != 0;
    printf("inbox: %s\n", g_use_lanes ? "lanes" : "stack");
#if defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    printf("qos: USER_INTERACTIVE on every engine thread (no pinning)\n");
#endif
    if (report) {
        return report_sweep();
    }
    return run_config((arm_t)arm, p, s, read_pct, hot, secs, rounds);
}
