/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file daemon_cage.c
 * @brief The daemon's per-request memory cage (daemon_internal.h).
 *
 * Linux: a cgroup v2 leaf per request under the daemon's own cgroup, with
 * memory.max at the limit and memory.swap.max at 0, the mechanism
 * tools/memcap.sh uses. The daemon may build that only in a cgroup it alone
 * occupies and may write (a `systemd-run --user --scope` of its own): it
 * moves itself into a `daemon` leaf and turns the memory controller on below
 * the scope. Anywhere else nothing is touched and requests run uncaged.
 *
 * macOS: no cgroup. The daemon sums the physical footprint (the number
 * jetsam reads) of each run's process group, which the child leads, and of
 * every descendant of the run, every few milliseconds, and kills them all at
 * the limit.
 */

#include "velo/apps/daemon_internal.h"

#if !defined(_WIN32)

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "velo/text_out.h"

#if defined(__APPLE__)
#include <libproc.h>
#include <sys/resource.h>
#endif

/** The leaves a stop could not remove yet (a straggler still inside). */
#define CAGE_MAX_PENDING 64

static struct {
    bool on;
    uint64_t limit;
    uint64_t seq;
#if defined(__linux__)
    char root[VELO_DAEMON_PATH_MAX]; /* the daemon's own cgroup */
    bool swap_file; /* leaves have memory.swap.max (swap is accounted) */
    char pending[CAGE_MAX_PENDING][VELO_DAEMON_PATH_MAX];
    int npending;
#endif
} g_cage;

#if defined(__linux__)

static bool
write_text(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    size_t n = strlen(text);
    ssize_t w = write(fd, text, n);
    int saved = errno;
    close(fd);
    errno = saved;
    return w == (ssize_t)n;
}

/* The cgroup v2 path of this process, under /sys/fs/cgroup. */
static bool
own_cgroup(char *out, size_t cap)
{
    FILE *f = fopen("/proc/self/cgroup", "re");
    if (f == NULL) {
        return false;
    }
    char line[VELO_DAEMON_PATH_MAX];
    bool found = false;
    while (!found && fgets(line, sizeof line, f) != NULL) {
        char *nl = strchr(line, '\n');
        if (nl == NULL) {
            break; /* cut short: no path at all rather than a wrong one */
        }
        if (strncmp(line, "0::", 3) == 0) {
            *nl = '\0';
            int n = snprintf(out, cap, "/sys/fs/cgroup%s", line + 3);
            found = n > 0 && (size_t)n < cap;
        }
    }
    fclose(f);
    return found;
}

/* Whether this process is the only one in @p dir (cgroup.procs). */
static bool
alone_in(const char *dir)
{
    char path[VELO_DAEMON_PATH_MAX + 16];
    snprintf(path, sizeof path, "%s/cgroup.procs", dir);
    FILE *f = fopen(path, "re");
    if (f == NULL) {
        return false;
    }
    char line[32];
    int count = 0;
    bool only_me = true;
    while (fgets(line, sizeof line, f) != NULL) {
        count++;
        only_me = only_me && strtol(line, NULL, 10) == (long)getpid();
    }
    fclose(f);
    return count == 1 && only_me;
}

/* Whether the box has active swap (/proc/meminfo SwapTotal). */
static bool
swap_active(void)
{
    FILE *f = fopen("/proc/meminfo", "re");
    if (f == NULL) {
        return true; /* unknown: assume the worse */
    }
    char line[128];
    unsigned long long kb = 1;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, "SwapTotal:", 10) == 0) {
            kb = strtoull(line + 10, NULL, 10);
            break;
        }
    }
    fclose(f);
    return kb != 0;
}

/* Undoes cage_init_linux's moves: the cgroup is as the daemon found it. */
static void
cage_rollback(const char *pid, bool memory_on)
{
    char path[VELO_DAEMON_PATH_MAX + 32];
    if (memory_on) {
        snprintf(path, sizeof path, "%s/cgroup.subtree_control", g_cage.root);
        (void)write_text(path, "-memory");
    }
    snprintf(path, sizeof path, "%s/cgroup.procs", g_cage.root);
    (void)write_text(path, pid);
    snprintf(path, sizeof path, "%s/daemon", g_cage.root);
    (void)rmdir(path);
}

static bool
cage_init_linux(char *why, size_t whycap)
{
    char path[VELO_DAEMON_PATH_MAX + 32];
    if (!own_cgroup(g_cage.root, sizeof g_cage.root)) {
        snprintf(why, whycap, "no cgroup v2 hierarchy");
        return false;
    }
    if (!alone_in(g_cage.root)) {
        snprintf(why, whycap,
                 "the daemon shares its cgroup; start it in a scope of its "
                 "own (systemd-run --user --scope -p Delegate=yes velo "
                 "--serve)");
        return false;
    }
    snprintf(path, sizeof path, "%s/daemon", g_cage.root);
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        snprintf(why, whycap, "%s: %s", path, strerror(errno));
        return false;
    }
    char pid[32];
    snprintf(pid, sizeof pid, "%ld", (long)getpid());
    snprintf(path, sizeof path, "%s/daemon/cgroup.procs", g_cage.root);
    if (!write_text(path, pid)) {
        snprintf(why, whycap, "cannot enter %s/daemon: %s", g_cage.root,
                 strerror(errno));
        snprintf(path, sizeof path, "%s/daemon", g_cage.root);
        (void)rmdir(path);
        return false;
    }
    snprintf(path, sizeof path, "%s/cgroup.subtree_control", g_cage.root);
    if (!write_text(path, "+memory")) {
        snprintf(why, whycap, "the memory controller is not delegated: %s",
                 strerror(errno));
        cage_rollback(pid, false);
        return false;
    }
    /* memory.swap.max exists only with swap accounting. Without it a run
     * could pass memory.max into unaccounted swap, which is no cage, unless
     * the box has no swap at all. */
    struct stat st;
    snprintf(path, sizeof path, "%s/daemon/memory.swap.max", g_cage.root);
    g_cage.swap_file = stat(path, &st) == 0;
    if (!g_cage.swap_file && swap_active()) {
        snprintf(why, whycap,
                 "swap is not accounted (no memory.swap.max) and swap is on");
        cage_rollback(pid, true);
        return false;
    }
    return true;
}

/* rmdir a leaf; one still busy has its processes killed and is kept for a
 * later try. */
static void
leaf_remove(const char *leaf)
{
    if (rmdir(leaf) == 0 || errno == ENOENT) {
        return;
    }
    if (errno != EBUSY) {
        velo_text_printf(stderr, "velo --serve: %s: %s; left behind\n", leaf,
                         strerror(errno));
        return;
    }
    char kill_path[VELO_DAEMON_PATH_MAX + 16];
    snprintf(kill_path, sizeof kill_path, "%s/cgroup.kill", leaf);
    (void)write_text(kill_path, "1");
    if (g_cage.npending < CAGE_MAX_PENDING) {
        snprintf(g_cage.pending[g_cage.npending++], VELO_DAEMON_PATH_MAX, "%s",
                 leaf);
    } else {
        velo_text_printf(stderr, "velo --serve: %s: still busy; left behind\n",
                         leaf);
    }
}

#endif /* __linux__ */

bool
velo_daemon_cage_init(uint32_t limit_mb, char *why, size_t whycap)
{
    memset(&g_cage, 0, sizeof g_cage);
    g_cage.limit = (uint64_t)limit_mb << 20;
#if defined(__linux__)
    g_cage.on = cage_init_linux(why, whycap);
#elif defined(__APPLE__)
    g_cage.on = true;
    if (whycap > 0) {
        why[0] = '\0'; /* the footprint watch is always there */
    }
#else
    snprintf(why, whycap, "no cage on this platform");
    g_cage.on = false;
#endif
    return g_cage.on;
}

bool
velo_daemon_cage_on(void)
{
    return g_cage.on;
}

bool
velo_daemon_cage_prepare(char *leaf, size_t cap)
{
    leaf[0] = '\0';
#if defined(__linux__)
    if (!g_cage.on) {
        return true;
    }
    int n = snprintf(leaf, cap, "%s/run-%llu", g_cage.root,
                     (unsigned long long)++g_cage.seq);
    if (n < 0 || (size_t)n >= cap || mkdir(leaf, 0755) != 0) {
        leaf[0] = '\0';
        return false;
    }
    /* Swap judged absent at start may have come on since (a swapon on a box
     * without swap accounting): no swap limit then, so no cage. */
    if (!g_cage.swap_file && swap_active()) {
        errno = ENOTSUP;
        return false;
    }
    char path[VELO_DAEMON_PATH_MAX + 32];
    char limit[32];
    snprintf(limit, sizeof limit, "%llu", (unsigned long long)g_cage.limit);
    snprintf(path, sizeof path, "%s/memory.max", leaf);
    bool ok = write_text(path, limit);
    if (g_cage.swap_file) {
        snprintf(path, sizeof path, "%s/memory.swap.max", leaf);
        ok = ok && write_text(path, "0");
    }
    /* A cage kill takes the whole run, not only its largest process. */
    snprintf(path, sizeof path, "%s/memory.oom.group", leaf);
    ok = ok && write_text(path, "1");
    if (!ok) {
        (void)rmdir(leaf);
        leaf[0] = '\0';
    }
    return ok;
#else
    (void)cap;
    return true;
#endif
}

bool
velo_daemon_cage_enter(const char *leaf)
{
#if defined(__linux__)
    if (leaf[0] == '\0') {
        return true;
    }
    char path[VELO_DAEMON_PATH_MAX + 16];
    snprintf(path, sizeof path, "%s/cgroup.procs", leaf);
    return write_text(path, "0");
#else
    (void)leaf;
    return true;
#endif
}

bool
velo_daemon_cage_finish(const char *leaf)
{
#if defined(__linux__)
    if (leaf[0] == '\0') {
        return false;
    }
    char path[VELO_DAEMON_PATH_MAX + 16];
    snprintf(path, sizeof path, "%s/memory.events", leaf);
    bool hit = false;
    FILE *f = fopen(path, "re");
    if (f != NULL) {
        char line[128];
        while (fgets(line, sizeof line, f) != NULL) {
            if (strncmp(line, "oom_kill ", 9) == 0 &&
                strtoull(line + 9, NULL, 10) > 0) {
                hit = true;
            }
        }
        fclose(f);
    }
    leaf_remove(leaf);
    return hit;
#else
    (void)leaf;
    return false;
#endif
}

void
velo_daemon_cage_retry(void)
{
#if defined(__linux__)
    int kept = 0;
    for (int i = 0; i < g_cage.npending; i++) {
        if (rmdir(g_cage.pending[i]) != 0 && errno == EBUSY) {
            memmove(g_cage.pending[kept++], g_cage.pending[i],
                    VELO_DAEMON_PATH_MAX);
        }
    }
    g_cage.npending = kept;
#endif
}

bool
velo_daemon_cage_pending(void)
{
#if defined(__linux__)
    return g_cage.npending > 0;
#else
    return false;
#endif
}

#if defined(__APPLE__)
/* Adds @p pid to @p set unless it is there; false when the set is full. */
static bool
tree_add(pid_t *set, int *n, int cap, pid_t pid)
{
    for (int i = 0; i < *n; i++) {
        if (set[i] == pid) {
            return true;
        }
    }
    if (*n == cap) {
        return false;
    }
    set[(*n)++] = pid;
    return true;
}
#endif

bool
velo_daemon_cage_over(pid_t run)
{
#if defined(__APPLE__)
    if (!g_cage.on) {
        return false;
    }
    /* The run's process group and every descendant of the run: a child that
     * left the group (setsid, its own group) is still the run's. */
    enum { TREE_CAP = 1024 };
    pid_t tree[TREE_CAP];
    int n = 0;
    pid_t buf[TREE_CAP];
    int bytes =
        proc_listpids(PROC_PGRP_ONLY, (uint32_t)run, buf, (int)sizeof buf);
    for (int i = 0; bytes > 0 && i < bytes / (int)sizeof(pid_t); i++) {
        if (buf[i] > 0) {
            (void)tree_add(tree, &n, TREE_CAP, buf[i]);
        }
    }
    (void)tree_add(tree, &n, TREE_CAP, run);
    for (int at = 0; at < n; at++) {
        int got = proc_listchildpids(tree[at], buf, (int)sizeof buf);
        for (int i = 0; got > 0 && i < got; i++) {
            if (buf[i] > 0) {
                (void)tree_add(tree, &n, TREE_CAP, buf[i]);
            }
        }
    }
    static bool told;
    if (n == TREE_CAP && !told) {
        told = true;
        velo_text_printf(stderr,
                         "velo --serve: run %ld has over %d "
                         "processes; the cage counts the first %d\n",
                         (long)run, TREE_CAP, TREE_CAP);
    }
    uint64_t total = 0;
    for (int i = 0; i < n; i++) {
        struct rusage_info_v0 ri;
        if (proc_pid_rusage(tree[i], RUSAGE_INFO_V0, (rusage_info_t *)&ri) ==
            0) {
            total += ri.ri_phys_footprint;
        }
    }
    if (total <= g_cage.limit) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        (void)kill(tree[i], SIGKILL);
    }
    return true;
#else
    (void)run;
    return false;
#endif
}

bool
velo_daemon_cage_process_over(pid_t pid)
{
#if defined(__APPLE__)
    if (!g_cage.on) {
        return false;
    }
    struct rusage_info_v0 ri;
    if (proc_pid_rusage(pid, RUSAGE_INFO_V0, (rusage_info_t *)&ri) != 0 ||
        ri.ri_phys_footprint <= g_cage.limit) {
        return false;
    }
    (void)kill(pid, SIGKILL);
    return true;
#else
    (void)pid;
    return false;
#endif
}

#endif /* !_WIN32 */
