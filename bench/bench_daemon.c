/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_daemon.c
 * @brief bench_lang_eval's daemon section (docs/bench-method.md, "Daemon
 *        mode"): what one run costs through `velo --serve`
 *        (docs/daemon-design.md) beside the process a direct run starts.
 *
 * The harness starts a daemon of the velo binary it was built with, under a
 * throwaway runtime directory, and times whole requests, end to end, per
 * program: the direct `velo prog.velo` process; the `velo --attach` client
 * process; the `veloattach` process (the small client beside velo); and the
 * client half in this process (as a small client would
 * send it) with the program cache warm and with the request uncached (an
 * option the daemon does not cache, `--log-level`, sends it the uncached
 * way). Each sample is one request; a few are discarded first.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "bench_daemon.h"

#include <stdio.h>

#if !defined(_WIN32)

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/prctl.h>
#endif

#include "velo/apps/daemon.h"

#include "bench_batch.h" /* bench_summarise, bench_clock_ns */

/** Requests discarded before the samples. */
#define DAEMON_BENCH_WARMUP 3
/** Samples per figure (one in quick mode). */
#define DAEMON_BENCH_SAMPLES 20

/* A trivial program, and one whose front end imports several stdlib
 * modules: where the cache matters. */
static const char *const k_progs[2][2] = {
    {"trivial", "\"\"\"d\"\"\"\n\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
                "    return 0\n"},
    {"stdlib imports",
     "\"\"\"d\"\"\"\nimport html\nimport json\n"
     "from http import Request, Response, response_error, response_json\n"
     "from argparse import parser, flag, parse, Spec, ArgError\n"
     "from websocket import WsError\nfrom base64 import b64decode\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"},
};

static struct {
    char dir[512];
    char rt[600];
    char progs[2][600];
    char attach_bin[1024]; /* veloattach beside velo; "" when absent */
    char **env;            /* environ plus XDG_RUNTIME_DIR */
    pid_t daemon;
} g_db;

static bool
write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        return false;
    }
    bool ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}

/* Spawns @p argv (stdout and stderr on /dev/null, or stderr on @p err_path)
 * under @p envp; its pid, or -1. */
static pid_t
spawn(char *const *argv, char *const *envp, const char *err_path)
{
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2,
                                     err_path != NULL ? err_path : "/dev/null",
                                     O_WRONLY | O_CREAT | O_TRUNC, 0600);
    pid_t pid = 0;
    int rc = posix_spawn(&pid, argv[0], &fa, NULL, argv, envp);
    posix_spawn_file_actions_destroy(&fa);
    return rc == 0 ? pid : -1;
}

/* Starts the daemon: as spawn() does, but on Linux it dies with this
 * harness, which may itself die (a SIGKILL, or a run's fatal signal the
 * client half re-raises) before it stops the daemon. */
static pid_t
spawn_daemon(char *const *argv, char *const *envp, const char *err_path)
{
#if defined(__linux__)
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid != 0) {
        return pid;
    }
    int in = open("/dev/null", O_RDONLY);
    int out = open("/dev/null", O_WRONLY);
    int err = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent ||
        in < 0 || out < 0 || err < 0 || dup2(in, 0) != 0 || dup2(out, 1) != 1 ||
        dup2(err, 2) != 2) {
        _exit(127);
    }
    execve(argv[0], argv, envp);
    _exit(127);
#else
    return spawn(argv, envp, err_path);
#endif
}

/* Runs @p argv to its end; its exit status, -1 when it did not exit. */
static int
spawn_wait(char *const *argv)
{
    pid_t pid = spawn(argv, g_db.env, NULL);
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status);
}

/* One request through the client half in this process, its stdout (the
 * run's) on /dev/null; the run's status. */
static int
attach_here(char **argv, int argc)
{
    (void)fflush(stdout);
    int saved = dup(1);
    int nul = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (saved < 0 || nul < 0 || dup2(nul, 1) != 1) {
        if (saved >= 0) {
            close(saved);
        }
        if (nul >= 0) {
            close(nul);
        }
        return -1;
    }
    close(nul);
    int rc = velo_apps_daemon_attach(argc, argv, false);
    (void)dup2(saved, 1);
    close(saved);
    return rc;
}

static bool
daemon_up(const char *velo)
{
    size_t n = 0;
    while (environ[n] != NULL) {
        n++;
    }
    g_db.env = (char **)calloc(n + 2, sizeof *g_db.env);
    if (g_db.env == NULL) {
        return false;
    }
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (strncmp(environ[i], "XDG_RUNTIME_DIR=", 16) != 0 &&
            strncmp(environ[i], "VELO_ATTACH=", 12) != 0) {
            g_db.env[k++] = environ[i];
        }
    }
    static char xdg[620];
    snprintf(xdg, sizeof xdg, "XDG_RUNTIME_DIR=%s", g_db.rt);
    g_db.env[k] = xdg;
    char log[600];
    snprintf(log, sizeof log, "%s/serve.log", g_db.dir);
    char *argv[] = {(char *)velo, (char *)"--serve", NULL};
    g_db.daemon = spawn_daemon(argv, g_db.env, log);
    if (g_db.daemon < 0) {
        return false;
    }
    char sock[640];
    snprintf(sock, sizeof sock, "%s/velo/daemon.sock", g_db.rt);
    for (int i = 0; i < 1000; i++) {
        struct stat st;
        if (lstat(sock, &st) == 0 && S_ISSOCK(st.st_mode)) {
            return true;
        }
        if (waitpid(g_db.daemon, NULL, WNOHANG) == g_db.daemon) {
            g_db.daemon = -1;
            return false;
        }
        struct timespec ts = {0, 10000000};
        (void)nanosleep(&ts, NULL);
    }
    return false;
}

static void
daemon_down(void)
{
    if (g_db.daemon > 0) {
        /* A wedged daemon gets 5 s, then SIGKILL. */
        (void)kill(g_db.daemon, SIGTERM);
        int i = 0;
        while (waitpid(g_db.daemon, NULL, WNOHANG) == 0) {
            if (++i == 500) {
                (void)kill(g_db.daemon, SIGKILL);
                (void)waitpid(g_db.daemon, NULL, 0);
                break;
            }
            struct timespec ts = {0, 10000000};
            (void)nanosleep(&ts, NULL);
        }
        g_db.daemon = -1;
    }
    free((void *)g_db.env);
    g_db.env = NULL;
    char path[640];
    for (int i = 0; i < 2; i++) {
        (void)unlink(g_db.progs[i]);
    }
    snprintf(path, sizeof path, "%s/serve.log", g_db.dir);
    (void)unlink(path);
    snprintf(path, sizeof path, "%s/velo/daemon.lock", g_db.rt);
    (void)unlink(path);
    snprintf(path, sizeof path, "%s/velo", g_db.rt);
    (void)rmdir(path);
    (void)rmdir(g_db.rt);
    (void)rmdir(g_db.dir);
}

typedef enum {
    WAY_DIRECT,       /* velo prog.velo */
    WAY_ATTACH_CLI,   /* velo --attach prog.velo */
    WAY_ATTACH_SMALL, /* veloattach prog.velo */
    WAY_HERE_WARM,    /* the client half, cache warm */
    WAY_HERE_UNCACHED /* the client half, uncached */
} way_t;

static const char *const k_way_labels[] = {
    "velo prog.velo (a process)", "velo --attach (a client process)",
    "veloattach (the small client)", "client half, cache warm",
    "client half, uncached"};

/* One request of @p prog the @p way; its status. */
static int
request(const char *velo, const char *prog, way_t way)
{
    char *direct[] = {(char *)velo, (char *)"--quiet", (char *)prog, NULL};
    char *cli[] = {(char *)velo, (char *)"--attach", (char *)"--quiet",
                   (char *)prog, NULL};
    char *tiny[] = {g_db.attach_bin, (char *)"--quiet", (char *)prog, NULL};
    char *warm[] = {(char *)velo, (char *)"--quiet", (char *)prog, NULL};
    char *uncached[] = {(char *)velo, (char *)"--log-level=warning",
                        (char *)prog, NULL};
    switch (way) {
    case WAY_DIRECT:
        return spawn_wait(direct);
    case WAY_ATTACH_CLI:
        return spawn_wait(cli);
    case WAY_ATTACH_SMALL:
        return spawn_wait(tiny);
    case WAY_HERE_WARM:
        return attach_here(warm, 3);
    case WAY_HERE_UNCACHED:
    default:
        return attach_here(uncached, 3);
    }
}

/* The samples of one figure, printed; false when a request failed. */
static bool
figure(const char *velo, int which, way_t way, bool quick)
{
    double t[DAEMON_BENCH_SAMPLES];
    int n = quick ? 1 : DAEMON_BENCH_SAMPLES;
    for (int i = quick ? 0 : -DAEMON_BENCH_WARMUP; i < n; i++) {
        int64_t t0 = bench_clock_ns();
        int rc = request(velo, g_db.progs[which], way);
        int64_t t1 = bench_clock_ns();
        if (rc != 0) {
            printf("  %s, %s: the request ended %d\n", k_progs[which][0],
                   k_way_labels[way], rc);
            return false;
        }
        if (i >= 0) {
            t[i] = (double)(t1 - t0);
        }
    }
    bench_stats_t st = bench_summarise(t, n);
    char label[96];
    snprintf(label, sizeof label, "%s: %s", k_progs[which][0],
             k_way_labels[way]);
    printf("  %-48s median %9.1f us  min %9.1f us\n", label, st.median / 1e3,
           st.min / 1e3);
    return true;
}

int
bench_daemon_report(const char *velo, bool quick)
{
    struct stat st;
    if (velo == NULL || stat(velo, &st) != 0 || !S_ISREG(st.st_mode)) {
        printf("---- daemon mode: n/a (no velo binary at %s) ----\n\n",
               velo != NULL ? velo : "(none)");
        return 0;
    }
    const char *tmp = getenv("TMPDIR");
    snprintf(g_db.dir, sizeof g_db.dir, "%s/velo_bench_daemon_XXXXXX",
             tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    if (mkdtemp(g_db.dir) == NULL) {
        printf("---- daemon mode: n/a (no temporary directory: %s) ----\n\n",
               strerror(errno));
        return 1;
    }
    snprintf(g_db.rt, sizeof g_db.rt, "%s/rt", g_db.dir);
    const char *slash = strrchr(velo, '/');
    int dirlen = slash != NULL ? (int)(slash - velo) : 1;
    snprintf(g_db.attach_bin, sizeof g_db.attach_bin, "%.*s/veloattach", dirlen,
             slash != NULL ? velo : ".");
    if (stat(g_db.attach_bin, &st) != 0 || !S_ISREG(st.st_mode)) {
        g_db.attach_bin[0] = '\0';
    }
    bool ok = mkdir(g_db.rt, 0700) == 0;
    for (int i = 0; ok && i < 2; i++) {
        snprintf(g_db.progs[i], sizeof g_db.progs[i], "%s/prog%d.velo",
                 g_db.dir, i);
        ok = write_file(g_db.progs[i], k_progs[i][1]);
    }
    if (!ok) {
        printf("---- daemon mode: n/a (cannot write its programs under %s) "
               "----\n\n",
               g_db.dir);
        daemon_down();
        return 1;
    }
    const char *old_xdg = getenv("XDG_RUNTIME_DIR");
    char *keep_xdg = old_xdg != NULL ? strdup(old_xdg) : NULL;
    ok = daemon_up(velo) && velo_apps_daemon_client_identity(velo) &&
         setenv("XDG_RUNTIME_DIR", g_db.rt, 1) == 0;
    if (!ok) {
        printf("---- daemon mode: n/a (the daemon did not start; see "
               "velo --serve) ----\n\n");
    } else {
        printf("---- daemon mode (velo --serve; whole requests, %d each, "
               "after %d discarded) ----\n",
               quick ? 1 : DAEMON_BENCH_SAMPLES,
               quick ? 0 : DAEMON_BENCH_WARMUP);
        for (int which = 0; ok && which < 2; which++) {
            /* The first request front-ends the program: the cache is warm
             * from here. */
            ok = request(velo, g_db.progs[which], WAY_HERE_WARM) == 0;
            for (int way = WAY_DIRECT; ok && way <= WAY_HERE_UNCACHED; way++) {
                if (way == WAY_ATTACH_SMALL && g_db.attach_bin[0] == '\0') {
                    printf("  %s: %s: n/a (no veloattach beside velo)\n",
                           k_progs[which][0], k_way_labels[way]);
                    continue;
                }
                ok = figure(velo, which, (way_t)way, quick);
            }
        }
        printf("\n");
    }
    if (keep_xdg != NULL) {
        (void)setenv("XDG_RUNTIME_DIR", keep_xdg, 1);
        free(keep_xdg);
    } else {
        (void)unsetenv("XDG_RUNTIME_DIR");
    }
    daemon_down();
    return ok ? 0 : 1;
}

#else /* _WIN32 */

int
bench_daemon_report(const char *velo, bool quick)
{
    (void)velo;
    (void)quick;
    printf("---- daemon mode: n/a (no daemon on Windows) ----\n\n");
    return 0;
}

#endif /* !_WIN32 */
