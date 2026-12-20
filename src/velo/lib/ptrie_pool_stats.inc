/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_pool_stats.inc: the pool's peak-RSS accounting (a study build only,
 * -DVELO_PTRIE_POOL_STATS; included once by ptrie_pool.c). It counts the
 * bytes the pool hands out (requested and class-rounded), the class bytes
 * it holds from malloc (handed out + cached), its magazines, the blocks too
 * big for a class, and the node bytes ptrie.c reports in QSBR limbo. Every
 * 1024 allocations (16 while under 4096) it reads the resident set and, on a
 * new high, records a snapshot with mallinfo2(). At exit, when
 * VELO_PTRIE_POOL_STATS names a file, it appends the peak and the exit
 * snapshots and VmHWM there. glibc only (mallinfo2, malloc's chunk rounding).
 */
#ifndef VELO_PTRIE_POOL_C_FRAGMENT
#error "include ptrie_pool_stats.inc only from ptrie_pool.c"
#endif
#ifndef VELO_PTRIE_POOL_STATS
#error "ptrie_pool_stats.inc is part of a VELO_PTRIE_POOL_STATS build only"
#endif
#if !defined(__GLIBC__)
#error "the pool accounting build needs glibc (mallinfo2)"
#endif

#include <fcntl.h>
#include <malloc.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "velo/decimal.h"

typedef struct {
    long rss_kb;
    size_t out_req, out_cls, held_cls, held_chunk, big_req, big_chunk;
    size_t mags, limbo;
    size_t m_arena, m_uord, m_ford, m_hblkhd, m_keep;
} pt_pool_snap_t;

static _Atomic size_t g_st_out_req, g_st_out_cls, g_st_held_cls,
    g_st_held_chunk, g_st_big_req, g_st_big_chunk, g_st_events;
static _Atomic ptrdiff_t g_st_mags, g_st_limbo;
static atomic_flag g_st_lock = ATOMIC_FLAG_INIT;
static atomic_bool g_st_started;
static pt_pool_snap_t g_st_peak;
static long g_st_base_rss;

static size_t
pt_pool_depot_bytes(void)
{
    static _Atomic size_t cached = SIZE_MAX;
    size_t v = atomic_load_explicit(&cached, memory_order_relaxed);
    if (v == SIZE_MAX) {
        const char *e = getenv("VELO_PTRIE_POOL_DEPOT_KB");
        uint32_t kb = 0;
        v = e != NULL && velo_parse_decimal(e, &kb) ? (size_t)kb * 1024
                                                    : PT_POOL_DEPOT_CAP;
        atomic_store_explicit(&cached, v, memory_order_relaxed);
    }
    return v;
}

/* Rounds per magazine of class @p cls: VELO_PTRIE_POOL_MAG_BYTES / class
 * bytes, clamped to [2, PT_POOL_MAG]; unset = PT_POOL_MAG. */
static unsigned
pt_pool_mag_cap_of(unsigned cls)
{
    static _Atomic size_t bytes = SIZE_MAX;
    size_t b = atomic_load_explicit(&bytes, memory_order_relaxed);
    if (b == SIZE_MAX) {
        const char *e = getenv("VELO_PTRIE_POOL_MAG_BYTES");
        uint32_t mb = 0;
        b = e != NULL && velo_parse_decimal(e, &mb) ? (size_t)mb : 0;
        atomic_store_explicit(&bytes, b, memory_order_relaxed);
    }
    if (b == 0 || cls == 0) {
        return PT_POOL_MAG;
    }
    size_t r = b / pt_pool_class_bytes(cls);
    return r < 2 ? 2u : r > PT_POOL_MAG ? PT_POOL_MAG : (unsigned)r;
}
#define PT_POOL_MAG_CAP(cls) pt_pool_mag_cap_of(cls)

/* glibc's chunk for a malloc of @p req bytes (x86_64: 8-byte header,
 * 16-byte alignment, 32-byte minimum; mmap past the threshold). */
static size_t
pt_st_chunk(size_t req)
{
    if (req >= 128 * 1024) {
        return (req + 16 + 4095) & ~(size_t)4095;
    }
    size_t c = (req + 8 + 15) & ~(size_t)15;
    return c < 32 ? 32 : c;
}

static long
pt_st_rss_kb(void)
{
    char buf[128];
    int fd = open("/proc/self/statm", O_RDONLY);
    if (fd < 0) {
        return 0;
    }
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) {
        return 0;
    }
    buf[n] = '\0';
    long size = 0;
    long res = 0;
    if (sscanf(buf, "%ld %ld", &size, &res) != 2) {
        return 0;
    }
    return res * (sysconf(_SC_PAGESIZE) / 1024);
}

static void
pt_st_fill(pt_pool_snap_t *s, long rss_kb)
{
    s->rss_kb = rss_kb;
    s->out_req = atomic_load(&g_st_out_req);
    s->out_cls = atomic_load(&g_st_out_cls);
    s->held_cls = atomic_load(&g_st_held_cls);
    s->held_chunk = atomic_load(&g_st_held_chunk);
    s->big_req = atomic_load(&g_st_big_req);
    s->big_chunk = atomic_load(&g_st_big_chunk);
    ptrdiff_t mags = atomic_load(&g_st_mags);
    ptrdiff_t limbo = atomic_load(&g_st_limbo);
    s->mags = mags > 0 ? (size_t)mags : 0;
    s->limbo = limbo > 0 ? (size_t)limbo : 0;
    struct mallinfo2 mi = mallinfo2();
    s->m_arena = mi.arena;
    s->m_uord = mi.uordblks;
    s->m_ford = mi.fordblks;
    s->m_hblkhd = mi.hblkhd;
    s->m_keep = mi.keepcost;
}

static void
pt_st_print(FILE *f, const char *label, const pt_pool_snap_t *s)
{
    fprintf(f,
            "%s rss_kb=%ld base_rss_kb=%ld out_req=%zu out_cls=%zu "
            "held_cls=%zu held_chunk=%zu big_req=%zu big_chunk=%zu "
            "mags=%zu mag_chunk=%zu limbo=%zu m_arena=%zu m_uord=%zu "
            "m_ford=%zu m_hblkhd=%zu m_keep=%zu\n",
            label, s->rss_kb, g_st_base_rss, s->out_req, s->out_cls,
            s->held_cls, s->held_chunk, s->big_req, s->big_chunk, s->mags,
            s->mags * pt_st_chunk(sizeof(pt_pool_mag_t)), s->limbo, s->m_arena,
            s->m_uord, s->m_ford, s->m_hblkhd, s->m_keep);
}

/* Cached class bytes per class (depots, the shared set and every scheduler's
 * set), the classes over 64 KiB listed, the rest summed. A scheduler's set is
 * read unlocked: call it at exit or at a quiescent point only. */
static void
pt_st_print_classes(FILE *f)
{
    size_t rest_bytes = 0;
    fprintf(f, "cache_by_class");
    for (unsigned cls = 1; cls < PT_POOL_CLASSES; cls++) {
        size_t blocks = 0;
        pt_pool_depot_t *depot = &g_depot[cls];
        pt_pool_spin_lock(&depot->lock);
        blocks += depot->nfull * PT_POOL_MAG_CAP(cls);
        pt_pool_spin_unlock(&depot->lock);
        for (unsigned id = 0; id <= VELO_CONFIG_MAX_SCHEDULERS; id++) {
            const pt_pool_set_t *set =
                id < VELO_CONFIG_MAX_SCHEDULERS
                    ? atomic_load_explicit(&g_sets[id], memory_order_acquire)
                    : &g_shared;
            if (set == NULL) {
                continue;
            }
            bool shared = (set == &g_shared);
            if (shared) {
                pt_pool_spin_lock(&g_shared_lock);
            }
            blocks += set->loaded[cls] ? set->loaded[cls]->count : 0;
            blocks += set->prev[cls] ? set->prev[cls]->count : 0;
            if (shared) {
                pt_pool_spin_unlock(&g_shared_lock);
            }
        }
        size_t bytes = blocks * pt_pool_class_bytes(cls);
        if (bytes > 65536) {
            fprintf(f, " %zu:%zu", pt_pool_class_bytes(cls), bytes);
        } else {
            rest_bytes += bytes;
        }
    }
    fprintf(f, " rest:%zu\n", rest_bytes);
}

static long
pt_st_hwm_kb(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    if (f == NULL) {
        return 0;
    }
    char line[256];
    long kb = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, "VmHWM:", 6) == 0) {
            kb = strtol(line + 6, NULL, 10);
        }
    }
    fclose(f);
    return kb;
}

static void
pt_st_at_exit(void)
{
    const char *path = getenv("VELO_PTRIE_POOL_STATS");
    if (path == NULL || *path == '\0') {
        return;
    }
    FILE *f = fopen(path, "a");
    if (f == NULL) {
        return;
    }
    pt_pool_snap_t now;
    pt_st_fill(&now, pt_st_rss_kb());
    pt_st_print(f, "peak", &g_st_peak);
    pt_st_print(f, "exit", &now);
    pt_st_print_classes(f);
    fprintf(f, "hwm_kb=%ld\n", pt_st_hwm_kb());
    fclose(f);
}

static void
pt_st_start(void)
{
    bool expected = false;
    if (atomic_compare_exchange_strong(&g_st_started, &expected, true)) {
        g_st_base_rss = pt_st_rss_kb();
        atexit(pt_st_at_exit);
    }
}

/* Every 1024 allocations (16 early on): a snapshot when the resident set has
 * grown by 256 KiB (4 KiB early on) past the recorded peak. */
static void
pt_st_tick(void)
{
    size_t n = atomic_fetch_add_explicit(&g_st_events, 1, memory_order_relaxed);
    if (n == 0) {
        pt_st_start();
    }
    if ((n & (n < 4096 ? 15u : 1023u)) != 0) {
        return;
    }
    long rss = pt_st_rss_kb();
    long step = n < 4096 ? 4 : 256;
    if (rss < g_st_peak.rss_kb + step) {
        return;
    }
    if (atomic_flag_test_and_set(&g_st_lock)) {
        return;
    }
    if (rss >= g_st_peak.rss_kb + step) {
        pt_st_fill(&g_st_peak, rss);
    }
    atomic_flag_clear(&g_st_lock);
}

#define PT_ST_ADD(var, v, sign)                                                \
    ((sign) > 0                                                                \
         ? (void)atomic_fetch_add_explicit(&(var), (v), memory_order_relaxed)  \
         : (void)atomic_fetch_sub_explicit(&(var), (v), memory_order_relaxed))
#define PT_ST_OUT(req, cls, sign)                                              \
    (PT_ST_ADD(g_st_out_req, (req), (sign)),                                   \
     PT_ST_ADD(g_st_out_cls, pt_pool_class_bytes(cls), (sign)))
#define PT_ST_HELD(cls, sign)                                                  \
    (PT_ST_ADD(g_st_held_cls, pt_pool_class_bytes(cls), (sign)),               \
     PT_ST_ADD(g_st_held_chunk, pt_st_chunk(pt_pool_class_bytes(cls)),         \
               (sign)))
#define PT_ST_BIG(req, sign)                                                   \
    (PT_ST_ADD(g_st_big_req, (req), (sign)),                                   \
     PT_ST_ADD(g_st_big_chunk, pt_st_chunk(req), (sign)))
#define PT_ST_MAG(sign) PT_ST_ADD(g_st_mags, 1, (sign))
#define PT_ST_TICK() pt_st_tick()

void
velo_ptrie_pool_stats_limbo(ptrdiff_t bytes)
{
    atomic_fetch_add_explicit(&g_st_limbo, bytes, memory_order_relaxed);
}

void
velo_ptrie_pool_stats_mark(const char *label)
{
    pt_st_start();
    pt_pool_snap_t now;
    long rss = pt_st_rss_kb();
    pt_st_fill(&now, rss);
    pt_pool_spin_lock(&g_st_lock);
    if (rss > g_st_peak.rss_kb) {
        g_st_peak = now;
    }
    pt_pool_spin_unlock(&g_st_lock);
    const char *path = getenv("VELO_PTRIE_POOL_STATS");
    FILE *f = path != NULL && *path != '\0' ? fopen(path, "a") : NULL;
    pt_st_print(f != NULL ? f : stderr, label, &now);
    pt_st_print_classes(f != NULL ? f : stderr);
    if (f != NULL) {
        fclose(f);
    }
}

void
velo_ptrie_pool_stats_reset_peak(void)
{
    pt_st_start();
    pt_pool_spin_lock(&g_st_lock);
    memset(&g_st_peak, 0, sizeof g_st_peak);
    pt_pool_spin_unlock(&g_st_lock);
}
