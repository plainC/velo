<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The limbo probe (gitea #68, design doc §8)

The throwaway probe behind `docs/shared-collections-limbo.md` §8 (the limbo
runaway). Not built by the tree; kept so §8's rows can be re-run.

Build: copy `src/velo/core/qsbr.c` next to it, then `gcc -O2 -std=gnu11
-I include -o probe probe.c -lpthread`. Run each cell in the memory cage
(MemoryMax=8G, MemorySwapMax=0, a clock outside the scope).

```c
/* Throwaway limbo-runaway probe for the #68 design round. Not landed.
 * T threads, each a QSBR participant with its own domain. A shared slot
 * table of N objects models the trie: a commit replaces K random slots
 * (exchange in a fresh object, retire the displaced one), so most frees are
 * of objects another thread allocated, as under root CAS. Each slice runs C
 * commits, reports quiescent, then reclaims (every G slices). */
#define _GNU_SOURCE
#include "qsbr.c" /* unity include: the stock domain, plus the registry statics */
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static int T = 8, K = 40, C = 16, G = 1, MODE = 0; /* MODE 0 stock, 1 amortized */
static long N = 1000000, SPIN_NS = 0, DUR_MS = 5000, OBJ = 128;
static long CAP = 30000000, BATCH = 0; static int ALLOC = 0;
static __thread void *tl_free;
static void *obj_alloc(void) { if (ALLOC && tl_free) { void *p = tl_free; tl_free = *(void **)p; return p; } return malloc((size_t)OBJ); }
static _Atomic(void *) *slots;
static _Atomic int stop;
static _Atomic long commits;
static _Atomic size_t limbo[256];
static _Atomic long reclaim_ns[256];
static _Atomic long freed_n[256];
static _Atomic long calls_n[256];

static long now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000L + t.tv_nsec; }
static void obj_free(void *p) {
    if (SPIN_NS) { long e = now_ns() + SPIN_NS; while (now_ns() < e) {} }
    if (ALLOC) { *(void **)p = tl_free; tl_free = p; return; }
    free(p);
}
/* MODE 1: same records, but the freed prefix is skipped by a head index and
 * compacted only when it is over half the array (amortized O(1) per record). */
typedef struct { velo_qsbr_domain_t d; size_t head; } ring_t;
static size_t ring_reclaim(ring_t *r, unsigned id) {
    velo_qsbr_domain_t *d = &r->d;
    if (d->len == r->head) { d->len = r->head = 0; return 0; }
    atomic_fetch_add_explicit(&g_global_epoch, 1, memory_order_relaxed);
    uint64_t safe = qsbr_safe_epoch();
    size_t i = r->head;
    size_t lim = (BATCH && MODE == 1) ? r->head + (size_t)BATCH : (size_t)-1;
    if (MODE == 2) { /* unbounded, but the reclaimer quiesces every BATCH frees */
        while (i < d->len && d->records[i].epoch < safe) { d->records[i].free_fn(d->records[i].ptr); i++; if ((i - r->head) % (size_t)BATCH == 0) velo_qsbr_quiescent(id); }
    } else
    while (i < d->len && i < lim && d->records[i].epoch < safe) { d->records[i].free_fn(d->records[i].ptr); i++; }
    size_t freed = i - r->head; r->head = i;
    if (r->head == d->len) { d->len = r->head = 0; }
    else if (r->head > d->len / 2) { d->len -= r->head; memmove(d->records, d->records + r->head, d->len * sizeof(*d->records)); r->head = 0; }
    return freed;
}
static uint64_t rng(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
static void *run(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    ring_t r; memset(&r, 0, sizeof r);
    uint64_t s = 0x9e3779b97f4a7c15ull * (id + 1);
    velo_qsbr_online(id);
    long slice = 0, mine = 0;
    while (!atomic_load_explicit(&stop, memory_order_relaxed)) {
        for (int c = 0; c < C; c++) {
            for (int k = 0; k < K; k++) {
                void *n = obj_alloc(); memset(n, 1, 16);
                void *old = atomic_exchange(&slots[rng(&s) % (uint64_t)N], n);
                velo_qsbr_retire(&r.d, old, obj_free);
            }
            mine++;
        }
        velo_qsbr_quiescent(id);
        if (++slice % G == 0) {
            long t0 = now_ns();
            size_t f = MODE ? ring_reclaim(&r, id) : velo_qsbr_reclaim(&r.d);
            atomic_fetch_add(&freed_n[id], (long)f); atomic_fetch_add(&calls_n[id], 1);
            atomic_fetch_add(&reclaim_ns[id], now_ns() - t0);
        }
        atomic_store(&limbo[id], r.d.len - r.head);
        if ((slice & 63) == 0) { atomic_fetch_add(&commits, mine); mine = 0; }
    }
    atomic_fetch_add(&commits, mine);
    velo_qsbr_offline(id);
    /* leak the limbo on purpose: process exit */
    return NULL;
}
int main(int argc, char **argv) {
    for (int i = 1; i + 1 < argc; i += 2) {
        long v = atol(argv[i + 1]);
        if (!strcmp(argv[i], "-t")) T = (int)v; else if (!strcmp(argv[i], "-k")) K = (int)v;
        else if (!strcmp(argv[i], "-c")) C = (int)v; else if (!strcmp(argv[i], "-g")) G = (int)v;
        else if (!strcmp(argv[i], "-m")) MODE = (int)v; else if (!strcmp(argv[i], "-n")) N = v;
        else if (!strcmp(argv[i], "-s")) SPIN_NS = v; else if (!strcmp(argv[i], "-d")) DUR_MS = v;
        else if (!strcmp(argv[i], "-o")) OBJ = v; else if (!strcmp(argv[i], "-cap")) CAP = v; else if (!strcmp(argv[i], "-b")) BATCH = v; else if (!strcmp(argv[i], "-a")) ALLOC = (int)v;
    }
    slots = calloc((size_t)N, sizeof(*slots));
    for (long i = 0; i < N; i++) slots[i] = malloc((size_t)OBJ);
    pthread_t th[256];
    long t0 = now_ns();
    for (int i = 0; i < T; i++) pthread_create(&th[i], NULL, run, (void *)(uintptr_t)i);
    size_t peak = 0; int verdict = 0; long lastc = 0, lastt = t0;
    for (;;) {
        struct timespec ts = {0, 250000000}; nanosleep(&ts, NULL);
        size_t tot = 0; long rns = 0, fr = 0, cl = 0;
        for (int i = 0; i < T; i++) { tot += atomic_load(&limbo[i]); rns += atomic_load(&reclaim_ns[i]); fr += atomic_load(&freed_n[i]); cl += atomic_load(&calls_n[i]); }
        printf("   freed=%ld calls=%ld epoch=%lu locals:", fr, cl, (unsigned long)atomic_load(&g_global_epoch)); for (int i = 0; i < T; i++) printf(" %lu", (unsigned long)atomic_load(&g_participants[i].local_epoch)); printf("\n");
        if (tot > peak) peak = tot;
        long t = now_ns(), c = atomic_load(&commits);
        printf("t=%5.2fs limbo=%9zu commits/s=%9.0f reclaim_share=%.2f\n", (t - t0) / 1e9, tot,
               (c - lastc) / ((t - lastt) / 1e9), rns / ((double)(t - t0) * T));
        fflush(stdout); lastc = c; lastt = t;
        if ((long)tot > CAP) { verdict = 1; break; }
        if (t - t0 > DUR_MS * 1000000L) break;
    }
    atomic_store(&stop, 1);
    for (int i = 0; i < T; i++) pthread_join(th[i], NULL);
    printf("RESULT T=%d K=%d C=%d G=%d mode=%d a=%d b=%ld N=%ld spin=%ld peak=%zu %s\n", T, K, C, G, MODE, ALLOC, BATCH, N, SPIN_NS, peak, verdict ? "RUNAWAY" : "bounded"); fflush(stdout);
    _exit(0);
}
```

