/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/core/cpu_topology.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/text_out.h"

#include "platform.h"

#define SYSFS_PATH_MAX 256u
/* A cpu list of a 1024-CPU box stays far below this: sysfs caps a list file at
 * one page. */
#define SYSFS_LIST_MAX 4096u
#define SYSFS_CACHE_INDEX_MAX 16u
#define CPU_LIST_NONE UINT32_MAX

static velo_cpu_affinity_t g_cpu_affinity = VELO_CPU_AFFINITY_OFF;
/* The explicit list of @ref VELO_CPU_AFFINITY_LIST, in scheduler order. */
static int32_t g_cpu_list[VELO_CPU_TOPOLOGY_MAX];
static uint32_t g_cpu_list_n;

/* Longest CPU number spelled in a list: VELO_CPU_TOPOLOGY_MAX has 4 digits. */
#define CPU_LIST_DIGITS_MAX 4u

/* One CPU number at *p: digits only. Advances *p past it. */
static bool
list_number(const char **p, uint32_t *value)
{
    uint32_t v = 0;
    uint32_t digits = 0;
    while (**p >= '0' && **p <= '9' && digits <= CPU_LIST_DIGITS_MAX) {
        v = v * 10u + (uint32_t)(**p - '0');
        (*p)++;
        digits++;
    }
    if (digits == 0 || digits > CPU_LIST_DIGITS_MAX ||
        v >= VELO_CPU_TOPOLOGY_MAX) {
        return false;
    }
    *value = v;
    return true;
}

bool
velo_cpu_list_parse(const char *spec, int32_t *out, uint32_t max, uint32_t *n)
{
    bool seen[VELO_CPU_TOPOLOGY_MAX] = {false};
    uint32_t count = 0;
    const char *p = spec;
    for (;;) {
        uint32_t lo;
        uint32_t hi;
        if (!list_number(&p, &lo)) {
            return false;
        }
        hi = lo;
        if (*p == '-') {
            p++;
            if (!list_number(&p, &hi) || hi < lo) {
                return false;
            }
        }
        for (uint32_t cpu = lo; cpu <= hi; cpu++) {
            if (seen[cpu] || (out != NULL && count >= max)) {
                return false;
            }
            seen[cpu] = true;
            if (out != NULL) {
                out[count] = (int32_t)cpu;
            }
            count++;
        }
        if (*p == '\0') {
            break;
        }
        if (*p != ',') {
            return false;
        }
        p++;
    }
    if (n != NULL) {
        *n = count;
    }
    return true;
}

uint32_t
velo_cpu_list_first_unusable(const int32_t *cpus, uint32_t n,
                             const uint32_t *usable, uint32_t n_usable)
{
    for (uint32_t i = 0; i < n; i++) {
        bool found = false;
        for (uint32_t j = 0; j < n_usable && !found; j++) {
            found = usable[j] == (uint32_t)cpus[i];
        }
        if (!found) {
            return i;
        }
    }
    return n;
}

bool
velo_cpu_affinity_parse(const char *name, velo_cpu_affinity_t *out)
{
    velo_cpu_affinity_t policy;
    if (name[0] >= '0' && name[0] <= '9') {
        if (!velo_cpu_list_parse(name, NULL, 0, NULL)) {
            return false;
        }
        policy = VELO_CPU_AFFINITY_LIST;
    } else if (strcmp(name, "off") == 0) {
        policy = VELO_CPU_AFFINITY_OFF;
    } else if (strcmp(name, "compact") == 0) {
        policy = VELO_CPU_AFFINITY_COMPACT;
    } else if (strcmp(name, "spread") == 0) {
        policy = VELO_CPU_AFFINITY_SPREAD;
    } else {
        return false;
    }
    if (out != NULL) {
        *out = policy;
    }
    return true;
}

const char *
velo_cpu_affinity_name(velo_cpu_affinity_t policy)
{
    switch (policy) {
    case VELO_CPU_AFFINITY_COMPACT:
        return "compact";
    case VELO_CPU_AFFINITY_SPREAD:
        return "spread";
    case VELO_CPU_AFFINITY_LIST:
        return "list";
    case VELO_CPU_AFFINITY_OFF:
        break;
    }
    return "off";
}

void
velo_cpu_affinity_set(velo_cpu_affinity_t policy)
{
    g_cpu_affinity = policy;
}

bool
velo_cpu_affinity_set_spec(const char *spec)
{
    velo_cpu_affinity_t policy;
    uint32_t n = 0;
    if (!velo_cpu_affinity_parse(spec, &policy)) {
        return false;
    }
    if (policy == VELO_CPU_AFFINITY_LIST) {
        (void)velo_cpu_list_parse(spec, g_cpu_list, VELO_CPU_TOPOLOGY_MAX, &n);
    }
    g_cpu_list_n = n;
    g_cpu_affinity = policy;
    return true;
}

void
velo_cpu_affinity_format(char *buf, size_t size)
{
    if (g_cpu_affinity != VELO_CPU_AFFINITY_LIST) {
        (void)snprintf(buf, size, "%s", velo_cpu_affinity_name(g_cpu_affinity));
        return;
    }
    size_t used = 0;
    for (uint32_t i = 0; i < g_cpu_list_n && used + 1 < size; i++) {
        int w = snprintf(buf + used, size - used, i == 0 ? "%d" : ",%d",
                         g_cpu_list[i]);
        if (w < 0) {
            break;
        }
        used += (size_t)w;
    }
    if (used == 0 && size > 0) {
        buf[0] = '\0';
    }
}

velo_cpu_affinity_t
velo_cpu_affinity_get(void)
{
    return g_cpu_affinity;
}

velo_cpu_affinity_t
velo_cpu_affinity_from_env(void)
{
    /* NOLINTNEXTLINE(concurrency-mt-unsafe): read once, at boot */
    const char *raw = getenv("VELO_CPU_AFFINITY");
    if (raw == NULL || raw[0] == '\0') {
        return VELO_CPU_AFFINITY_OFF;
    }
    if (!velo_cpu_affinity_set_spec(raw)) {
        velo_text_printf(
            stderr,
            "velo: VELO_CPU_AFFINITY=\"%s\" is not off, compact, spread or "
            "a CPU list like 5,6,7-8; schedulers stay unpinned\n",
            raw);
        return VELO_CPU_AFFINITY_OFF;
    }
    return g_cpu_affinity;
}

/* The first line of a small text file, newline stripped. */
static bool
read_text(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    char *line = fgets(buf, (int)size, f);
    (void)fclose(f);
    if (line == NULL) {
        return false;
    }
    char *newline = strpbrk(buf, "\r\n");
    if (newline != NULL) {
        *newline = '\0';
    }
    return true;
}

/* Walks a kernel cpu list ("0-7,16-23"). Answers its first CPU, or, with
 * `probe` other than CPU_LIST_NONE, `probe` when listed. CPU_LIST_NONE when
 * absent or malformed. */
static uint32_t
cpu_list_scan(const char *list, uint32_t probe)
{
    const char *p = list;
    while (*p != '\0') {
        char *end;
        unsigned long lo = strtoul(p, &end, 10);
        unsigned long hi = lo;
        if (end == p) {
            return CPU_LIST_NONE;
        }
        p = end;
        if (*p == '-') {
            const char *dash = ++p;
            hi = strtoul(dash, &end, 10);
            if (end == dash) {
                return CPU_LIST_NONE;
            }
            p = end;
        }
        if (probe == CPU_LIST_NONE) {
            return (uint32_t)lo;
        }
        if (probe >= lo && probe <= hi) {
            return probe;
        }
        if (*p == ',') {
            p++;
        } else if (*p != '\0') {
            return CPU_LIST_NONE;
        }
    }
    return CPU_LIST_NONE;
}

/* The first CPU of the list in `<root>/cpu<cpu>/<rel>`. */
static uint32_t
sysfs_list_first(const char *root, uint32_t cpu, const char *rel)
{
    char path[SYSFS_PATH_MAX];
    char list[SYSFS_LIST_MAX];
    int n = snprintf(path, sizeof path, "%s/cpu%u/%s", root, cpu, rel);
    if (n < 0 || (size_t)n >= sizeof path ||
        !read_text(path, list, sizeof list)) {
        return CPU_LIST_NONE;
    }
    return cpu_list_scan(list, CPU_LIST_NONE);
}

/* The lowest CPU sharing `cpu`'s level-3 cache. By the `level` file, not the
 * index number, which is not stable across kernels. */
static uint32_t
sysfs_l3_first(const char *root, uint32_t cpu)
{
    for (uint32_t i = 0; i < SYSFS_CACHE_INDEX_MAX; i++) {
        char path[SYSFS_PATH_MAX];
        char level[16];
        int n = snprintf(path, sizeof path, "%s/cpu%u/cache/index%u/level",
                         root, cpu, i);
        if (n < 0 || (size_t)n >= sizeof path ||
            !read_text(path, level, sizeof level)) {
            continue;
        }
        if (strcmp(level, "3") == 0) {
            char rel[64];
            (void)snprintf(rel, sizeof rel, "cache/index%u/shared_cpu_list", i);
            return sysfs_list_first(root, cpu, rel);
        }
    }
    return CPU_LIST_NONE;
}

bool
velo_cpu_topology_read_sysfs(const char *root, const uint32_t *usable,
                             uint32_t n_usable, velo_cpu_topology_t *out)
{
    char path[SYSFS_PATH_MAX];
    char online[SYSFS_LIST_MAX];
    out->count = 0;
    int n = snprintf(path, sizeof path, "%s/online", root);
    if (n < 0 || (size_t)n >= sizeof path ||
        !read_text(path, online, sizeof online)) {
        return false;
    }
    for (uint32_t i = 0; i < n_usable && out->count < VELO_CPU_TOPOLOGY_MAX;
         i++) {
        uint32_t cpu = usable[i];
        if (cpu_list_scan(online, cpu) == CPU_LIST_NONE) {
            continue;
        }
        uint32_t core =
            sysfs_list_first(root, cpu, "topology/thread_siblings_list");
        uint32_t l3 = sysfs_l3_first(root, cpu);
        if (core == CPU_LIST_NONE || l3 == CPU_LIST_NONE) {
            out->count = 0;
            return false;
        }
        out->cpus[out->count++] =
            (velo_cpu_node_t){.cpu = cpu, .core = core, .l3 = l3};
    }
    return out->count > 0;
}

#if defined(VELO_PLATFORM_WINDOWS)
static uint32_t
win32_first_bit(KAFFINITY mask)
{
    for (uint32_t bit = 0; bit < sizeof(mask) * 8u; bit++) {
        if ((mask >> bit) & 1u) {
            return bit;
        }
    }
    return CPU_LIST_NONE;
}

/* Every CPU of `mask` shares a core, or an L3, named by the mask's first bit.
 */
static void
win32_stamp(velo_cpu_topology_t *topo, KAFFINITY mask, bool is_core)
{
    uint32_t first = win32_first_bit(mask);
    for (uint32_t i = 0; i < topo->count; i++) {
        if ((mask >> topo->cpus[i].cpu) & 1u) {
            if (is_core) {
                topo->cpus[i].core = first;
            } else {
                topo->cpus[i].l3 = first;
            }
        }
    }
}

bool
velo_cpu_topology_read(velo_cpu_topology_t *out)
{
    /* The mask's bits name CPUs of the process's own group. */
    PROCESSOR_NUMBER here;
    GetCurrentProcessorNumberEx(&here);
    if (here.Group != 0) {
        return false;
    }
    uint32_t usable[64];
    uint32_t n = velo_thread_usable_cpus(usable, 64);
    out->count = n;
    for (uint32_t i = 0; i < n; i++) {
        out->cpus[i] = (velo_cpu_node_t){
            .cpu = usable[i], .core = CPU_LIST_NONE, .l3 = CPU_LIST_NONE};
    }
    DWORD size = 0;
    (void)GetLogicalProcessorInformationEx(RelationAll, NULL, &size);
    if (n == 0 || size == 0) {
        return false;
    }
    char *buf = malloc(size);
    if (buf == NULL) {
        return false;
    }
    if (!GetLogicalProcessorInformationEx(
            RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf,
            &size)) {
        free(buf);
        return false;
    }
    for (DWORD off = 0; off < size;) {
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e =
            (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
        if (e->Relationship == RelationProcessorCore &&
            e->Processor.GroupMask[0].Group == 0) {
            win32_stamp(out, e->Processor.GroupMask[0].Mask, true);
        } else if (e->Relationship == RelationCache && e->Cache.Level == 3 &&
                   e->Cache.GroupMask.Group == 0) {
            win32_stamp(out, e->Cache.GroupMask.Mask, false);
        }
        off += e->Size;
    }
    free(buf);
    for (uint32_t i = 0; i < n; i++) {
        if (out->cpus[i].core == CPU_LIST_NONE ||
            out->cpus[i].l3 == CPU_LIST_NONE) {
            return false;
        }
    }
    return true;
}
#else
bool
velo_cpu_topology_read(velo_cpu_topology_t *out)
{
    uint32_t usable[VELO_CPU_TOPOLOGY_MAX];
    uint32_t n = velo_thread_usable_cpus(usable, VELO_CPU_TOPOLOGY_MAX);
    return n > 0 && velo_cpu_topology_read_sysfs("/sys/devices/system/cpu",
                                                 usable, n, out);
}
#endif

uint32_t
velo_cpu_affinity_order(const velo_cpu_topology_t *topo,
                        velo_cpu_affinity_t policy, uint32_t count,
                        int32_t *out)
{
    uint16_t rank[VELO_CPU_TOPOLOGY_MAX];
    uint32_t domains[VELO_CPU_TOPOLOGY_MAX];
    uint32_t cursor[VELO_CPU_TOPOLOGY_MAX];
    uint32_t n_domains = 0;
    uint32_t max_rank = 0;
    uint32_t emitted = 0;

    if (policy == VELO_CPU_AFFINITY_OFF) {
        return 0;
    }
    for (uint32_t i = 0; i < topo->count; i++) {
        uint32_t r = 0;
        for (uint32_t j = 0; j < i; j++) {
            r += topo->cpus[j].core == topo->cpus[i].core;
        }
        rank[i] = (uint16_t)r;
        max_rank = r > max_rank ? r : max_rank;
        uint32_t d = 0;
        while (d < n_domains && domains[d] != topo->cpus[i].l3) {
            d++;
        }
        if (d == n_domains) {
            domains[n_domains++] = topo->cpus[i].l3;
        }
    }

    if (policy == VELO_CPU_AFFINITY_COMPACT) {
        for (uint32_t d = 0; d < n_domains; d++) {
            for (uint32_t r = 0; r <= max_rank; r++) {
                for (uint32_t i = 0; i < topo->count && emitted < count; i++) {
                    if (topo->cpus[i].l3 == domains[d] && rank[i] == r) {
                        out[emitted++] = (int32_t)topo->cpus[i].cpu;
                    }
                }
            }
        }
        return emitted;
    }

    for (uint32_t r = 0; r <= max_rank; r++) {
        memset(cursor, 0, n_domains * sizeof(cursor[0]));
        bool progressed = true;
        while (progressed && emitted < count) {
            progressed = false;
            for (uint32_t d = 0; d < n_domains && emitted < count; d++) {
                uint32_t i = cursor[d];
                while (i < topo->count &&
                       (topo->cpus[i].l3 != domains[d] || rank[i] != r)) {
                    i++;
                }
                if (i < topo->count) {
                    out[emitted++] = (int32_t)topo->cpus[i].cpu;
                    cursor[d] = i + 1;
                    progressed = true;
                } else {
                    cursor[d] = i;
                }
            }
        }
    }
    return emitted;
}

/* A CPU list the machine cannot honour ends the process: the user named the
 * CPUs, so a silent fallback would measure the wrong thing. */
static void
affinity_fatal(const char *spec, const char *why, int32_t cpu, bool at_boot)
{
    if (cpu >= 0) {
        velo_text_printf(stderr, "velo: --cpu-affinity %s: CPU %d %s\n", spec,
                         cpu, why);
    } else {
        velo_text_printf(stderr, "velo: --cpu-affinity %s: %s\n", spec, why);
    }
    if (at_boot) {
        exit(EXIT_FAILURE);
    }
    /* On a running scheduler thread: no atexit handler may run against its
     * live peers. stderr is unbuffered, so the message is out. */
    _Exit(EXIT_FAILURE);
}

/* The explicit list: scheduler i takes list[i]. */
static int32_t *
assign_list(uint32_t count)
{
    if (g_cpu_list_n == 0) {
        return NULL;
    }
    char spec[SYSFS_LIST_MAX];
    velo_cpu_affinity_format(spec, sizeof spec);
    uint32_t usable[VELO_CPU_TOPOLOGY_MAX];
    uint32_t n_usable = velo_thread_usable_cpus(usable, VELO_CPU_TOPOLOGY_MAX);
    if (n_usable == 0) {
        affinity_fatal(spec, "this platform cannot bind to a named CPU", -1,
                       true);
    }
    uint32_t bad = velo_cpu_list_first_unusable(g_cpu_list, g_cpu_list_n,
                                                usable, n_usable);
    if (bad < g_cpu_list_n) {
        affinity_fatal(spec,
                       "is not usable here (offline, or outside this "
                       "process's CPU mask; an isolcpus CPU needs "
                       "`taskset -c`)",
                       g_cpu_list[bad], true);
    }
    int32_t *cpus = malloc(count * sizeof(*cpus));
    if (cpus == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < count; i++) {
        cpus[i] = i < g_cpu_list_n ? g_cpu_list[i] : VELO_ENGINE_CPU_NONE;
    }
    if (count > g_cpu_list_n) {
        velo_text_printf(stderr,
                         "velo: --cpu-affinity %s: %u schedulers but %u "
                         "listed CPUs; the rest stay unpinned\n",
                         spec, count, g_cpu_list_n);
    } else if (count < g_cpu_list_n) {
        velo_text_printf(stderr,
                         "velo: --cpu-affinity %s: %u schedulers but %u "
                         "listed CPUs; the last %u are unused\n",
                         spec, count, g_cpu_list_n, g_cpu_list_n - count);
    }
    return cpus;
}

int32_t *
velo_cpu_affinity_assign(uint32_t count)
{
    velo_cpu_affinity_t policy = velo_cpu_affinity_get();
    if (policy == VELO_CPU_AFFINITY_OFF) {
        return NULL;
    }
    if (policy == VELO_CPU_AFFINITY_LIST) {
        return assign_list(count);
    }
    const char *name = velo_cpu_affinity_name(policy);
    velo_cpu_topology_t *topo = malloc(sizeof(*topo));
    int32_t *cpus = malloc(count * sizeof(*cpus));
    uint32_t placed = 0;
    if (topo != NULL && cpus != NULL && velo_cpu_topology_read(topo)) {
        placed = velo_cpu_affinity_order(topo, policy, count, cpus);
    }
    free(topo);
    if (placed == 0) {
        free(cpus);
        velo_text_printf(
            stderr,
            "velo: --cpu-affinity %s: no usable CPU topology here; "
            "schedulers stay unpinned\n",
            name);
        return NULL;
    }
    if (placed < count) {
        velo_text_printf(
            stderr,
            "velo: --cpu-affinity %s: %u schedulers but %u usable CPUs; "
            "the rest stay unpinned\n",
            name, count, placed);
    }
    for (uint32_t i = placed; i < count; i++) {
        cpus[i] = VELO_ENGINE_CPU_NONE;
    }
    return cpus;
}

bool
velo_cpu_affinity_bind(int32_t cpu, velo_thread_affinity_t *saved)
{
    if (velo_thread_bind_cpu((uint32_t)cpu, saved) == 0) {
        return true;
    }
    if (g_cpu_affinity == VELO_CPU_AFFINITY_LIST) {
        char spec[SYSFS_LIST_MAX];
        velo_cpu_affinity_format(spec, sizeof spec);
        affinity_fatal(spec, "refused the bind", cpu, false);
    }
    velo_text_printf(
        stderr, "velo: cannot bind a scheduler to CPU %d; it runs unpinned\n",
        cpu);
    return false;
}

uint32_t
velo_cpu_l3_index_map(const velo_cpu_topology_t *topo, uint8_t *out,
                      uint32_t max)
{
    uint32_t firsts[VELO_CPU_TOPOLOGY_MAX];
    uint32_t n = 0;
    for (uint32_t i = 0; i < topo->count; i++) {
        uint32_t d = 0;
        while (d < n && firsts[d] != topo->cpus[i].l3) {
            d++;
        }
        if (d == n) {
            firsts[n++] = topo->cpus[i].l3;
        }
        if (topo->cpus[i].cpu < max) {
            out[topo->cpus[i].cpu] = (uint8_t)(d < UINT8_MAX ? d : UINT8_MAX);
        }
    }
    return n;
}

/* Each CPU's domain index, read once by the first caller: 0 unread, 1 being
 * read (callers meanwhile answer 0), 2 ready. */
static _Atomic int g_l3_state;
static uint8_t g_l3_of[VELO_CPU_TOPOLOGY_MAX];
static uint32_t g_l3_count = 1;

static void
l3_map_read(void)
{
    velo_cpu_topology_t *topo = malloc(sizeof(*topo));
    if (topo == NULL) {
        return;
    }
#if defined(VELO_PLATFORM_WINDOWS)
    bool ok = velo_cpu_topology_read(topo);
#else
    /* Every online CPU, not the caller's mask: a thread elsewhere asks too. */
    uint32_t all[VELO_CPU_TOPOLOGY_MAX];
    for (uint32_t i = 0; i < VELO_CPU_TOPOLOGY_MAX; i++) {
        all[i] = i;
    }
    bool ok = velo_cpu_topology_read_sysfs("/sys/devices/system/cpu", all,
                                           VELO_CPU_TOPOLOGY_MAX, topo);
#endif
    if (ok) {
        g_l3_count =
            velo_cpu_l3_index_map(topo, g_l3_of, VELO_CPU_TOPOLOGY_MAX);
    }
    free(topo);
}

/* True once the map is read; the first caller reads it, a caller racing it
 * meanwhile gets false. */
static bool
l3_map_ready(void)
{
    int state = atomic_load_explicit(&g_l3_state, memory_order_acquire);
    if (state == 2) {
        return true;
    }
    int unread = 0;
    if (state != 0 || !atomic_compare_exchange_strong_explicit(
                          &g_l3_state, &unread, 1, memory_order_acquire,
                          memory_order_relaxed)) {
        return false;
    }
    l3_map_read();
    atomic_store_explicit(&g_l3_state, 2, memory_order_release);
    return true;
}

uint32_t
velo_cpu_l3_count(void)
{
    return l3_map_ready() ? g_l3_count : 1;
}

uint32_t
velo_cpu_l3_current(void)
{
    if (!l3_map_ready()) {
        return 0;
    }
    int32_t cpu = velo_thread_current_cpu();
    return cpu >= 0 && (uint32_t)cpu < VELO_CPU_TOPOLOGY_MAX ? g_l3_of[cpu] : 0;
}
