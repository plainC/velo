/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Jukka-Pekka Iivonen
 *
 * macos_cage: the memory cage where there is no cgroup (macOS; design in
 * gitea #961). macOS refuses RLIMIT_AS and RLIMIT_DATA (EINVAL), so the cage
 * is a watchdog: the command runs as the leader of its own process group, and
 * every 2 ms the group's physical footprint (proc_pid_rusage
 * ri_phys_footprint, the number jetsam and Activity Monitor use: dirty plus
 * compressed pages, never reserved address space) is summed. At the limit the
 * whole group gets SIGKILL. Measured overshoot at a 17 GB/s allocation rate:
 * under 35 MiB.
 *
 *   macos_cage -m <MiB> -t <seconds> [-e <events-file>] [-s] -- <cmd> [args...]
 *
 * Exit status, memcap.sh's contract: 137 when the cage killed for memory, 124
 * when the clock ran out, else the command's own status (128 + n for a death
 * by signal n). With -s the cage instead dies the way the command did (by
 * signal n; by SIGKILL for a memory kill), so a caller that reads a negative
 * status for a signal, as Python's subprocess does, sees what a cgroup scope
 * shows it. With -e, a memory kill writes `oom_kill 1` there (the key of
 * a cgroup's memory.events, so teeth_run.sh reads both the same way).
 *
 * The cage reaches the command's process group only: a descendant that calls
 * setsid() or setpgid() leaves it. When the command exits, what is left of its
 * group is killed, so nothing outlives the cage. A cage started as a session
 * leader (a harness's start_new_session) keeps the command in its own group,
 * so a SIGKILL a harness sends that group reaches the command too; otherwise
 * the command leads a group of its own. The command runs in a background
 * group on a terminal: one that reads the terminal stops (SIGTTIN) until the
 * clock kills it.
 */

/* Built on Apple only; elsewhere the file is a stub, so a linter reading it
 * without Apple's headers still sees a whole translation unit. */
#if defined(__APPLE__)

#include <errno.h>
#include <libproc.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CAGE_POLL_US 2000u
#define CAGE_MAX_PIDS 4096

static volatile sig_atomic_t g_stop_signal;

static void
on_stop(int sig)
{
    g_stop_signal = sig;
}

static uint64_t
now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

/* The command's group, and whether the cage is in it (it then leads it). */
static pid_t g_pgid;
static bool g_shared_group;

/* The pids of the command's group, the cage left out; the command alone when
 * the group cannot be listed. */
static int
group_pids(pid_t cmd, pid_t *pids)
{
    /* A count of pids (measured), not the byte count proc_listpids gives. */
    int n =
        proc_listpgrppids(g_pgid, pids, (int)(CAGE_MAX_PIDS * sizeof(pid_t)));
    if (n <= 0) {
        pids[0] = cmd;
        return 1;
    }
    if (n > CAGE_MAX_PIDS) {
        n = CAGE_MAX_PIDS;
    }
    int kept = 0;
    for (int i = 0; i < n; i++) {
        if (pids[i] > 0 && pids[i] != getpid()) {
            pids[kept++] = pids[i];
        }
    }
    return kept;
}

/* The group's footprint in bytes, the cage's own left out. */
static uint64_t
group_footprint(pid_t cmd)
{
    static pid_t pids[CAGE_MAX_PIDS];
    int n = group_pids(cmd, pids);
    uint64_t sum = 0;
    for (int i = 0; i < n; i++) {
        struct rusage_info_v6 ri;
        memset(&ri, 0, sizeof(ri));
        if (proc_pid_rusage(pids[i], RUSAGE_INFO_V6, (rusage_info_t *)&ri) ==
            0) {
            sum += ri.ri_phys_footprint;
        }
    }
    return sum;
}

/* SIGKILL to the command's group, the cage spared when it shares it. Never a
 * pgid that names every process (-1, 0) or init's group. */
static void
kill_group(pid_t cmd)
{
    if (g_pgid <= 1) {
        return;
    }
    if (!g_shared_group) {
        (void)killpg(g_pgid, SIGKILL);
        return;
    }
    /* A process may fork while the list is read: list again until it is
     * empty, bounded. */
    static pid_t pids[CAGE_MAX_PIDS];
    for (int round = 0; round < 64; round++) {
        int n = group_pids(cmd, pids);
        int sent = 0;
        for (int i = 0; i < n; i++) {
            /* The command is a zombie until it is reaped, and a kill of a
             * zombie succeeds: it never counts as one still to end. */
            if (kill(pids[i], SIGKILL) == 0 && pids[i] != cmd) {
                sent++;
            }
        }
        if (sent == 0) {
            return;
        }
        usleep(CAGE_POLL_US);
    }
}

/* Ends this process by @p sig, its default action restored, so the parent's
 * wait reports that signal. */
static void
die_by(int sig)
{
    struct sigaction dfl;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigaction(sig, &dfl, NULL);
    sigset_t one;
    sigemptyset(&one);
    sigaddset(&one, sig);
    sigprocmask(SIG_UNBLOCK, &one, NULL);
    (void)raise(sig);
    _exit(128 + sig); /* a signal whose default is to go on */
}

static int
usage(void)
{
    fputs("usage: macos_cage -m <MiB> -t <seconds> [-e <events-file>] [-s] -- "
          "<cmd> [args...]\n",
          stderr);
    return 2;
}

int
main(int argc, char **argv)
{
    uint64_t limit_mib = 0;
    uint64_t clock_s = 0;
    const char *events = NULL;
    bool relay = false;
    int i = 1;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (strcmp(argv[i], "-s") == 0) {
            relay = true;
            continue;
        }
        if (i + 1 >= argc) {
            return usage();
        }
        if (strcmp(argv[i], "-m") == 0) {
            limit_mib = strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "-t") == 0) {
            clock_s = strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "-e") == 0) {
            events = argv[++i];
        } else {
            return usage();
        }
    }
    if (limit_mib == 0 || clock_s == 0 || i >= argc) {
        return usage();
    }
    uint64_t limit = limit_mib << 20;

    /* Held until the handlers are in: a stop that came between the fork and
     * them would end the cage and leave the command running. */
    sigset_t stops;
    sigset_t was;
    sigemptyset(&stops);
    sigaddset(&stops, SIGINT);
    sigaddset(&stops, SIGTERM);
    sigaddset(&stops, SIGHUP);
    sigprocmask(SIG_BLOCK, &stops, &was);
    g_shared_group = getsid(0) == getpid();

    pid_t pid = fork();
    if (pid < 0) {
        perror("macos_cage: fork");
        return 2;
    }
    if (pid == 0) {
        if (!g_shared_group) {
            (void)setpgid(0, 0);
        }
        sigprocmask(SIG_SETMASK, &was, NULL);
        execvp(argv[i], &argv[i]);
        fprintf(stderr, "macos_cage: %s: %s\n", argv[i], strerror(errno));
        _exit(127);
    }
    if (g_shared_group) {
        g_pgid = getpid();
    } else {
        /* Both sides set the group, so neither a poll nor a kill can come
         * before it exists. */
        (void)setpgid(pid, pid);
        g_pgid = pid;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigprocmask(SIG_SETMASK, &was, NULL);

    uint64_t deadline = now_ms() + clock_s * 1000u;
    bool mem_kill = false;
    bool clock_kill = false;
    int status = 0;
    for (;;) {
        pid_t got = waitpid(pid, &status, WNOHANG);
        if (got == pid) {
            break;
        }
        if (got < 0 && errno != EINTR) {
            perror("macos_cage: waitpid");
            kill_group(pid);
            return 2;
        }
        if (g_stop_signal != 0) {
            kill_group(pid);
        } else if (!mem_kill && !clock_kill && group_footprint(pid) >= limit) {
            mem_kill = true;
            kill_group(pid);
        } else if (!mem_kill && !clock_kill && now_ms() >= deadline) {
            clock_kill = true;
            kill_group(pid);
        }
        usleep(CAGE_POLL_US);
    }
    /* What the leader left running in its group goes with it. */
    kill_group(pid);

    if (mem_kill && events != NULL) {
        FILE *f = fopen(events, "w");
        if (f != NULL) {
            fputs("oom_kill 1\n", f);
            fclose(f);
        }
    }
    if (relay && (mem_kill || WIFSIGNALED(status))) {
        die_by(mem_kill ? SIGKILL : WTERMSIG(status));
    }
    if (mem_kill) {
        return 137;
    }
    if (clock_kill) {
        return 124;
    }
    if (g_stop_signal != 0) {
        return 128 + (int)g_stop_signal;
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 2;
}

#else /* !__APPLE__ */

#include <stdio.h>

int
main(void)
{
    fputs("macos_cage: macOS only (use tools/memcap.sh's cgroup cage)\n",
          stderr);
    return 2;
}

#endif /* __APPLE__ */
