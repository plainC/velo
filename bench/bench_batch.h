/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_batch.h
 * @brief Bench method 2 (docs/bench-method.md): calibrated, warmed,
 *        time-based batches and their statistics, plus the process-start
 *        probe.
 *
 * Header-only on purpose: it is compiled into TWO programs, the
 * bench_lang_eval harness (the VM column) and every native driver the harness
 * generates (bench_lang_eval.c's CBENCH_DRIVER, built with `-I bench/`), so
 * both columns calibrate, warm up and summarise by the one rule.
 */
#ifndef VELO_BENCH_BATCH_H
#define VELO_BENCH_BATCH_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/** The most measured batches a run may ask for. */
#define BENCH_MAX_BATCHES 64
/** The largest K: a body the C compiler folded away runs in well under a
 *  nanosecond, so its calibration would otherwise never reach a batch. */
#define BENCH_MAX_K 10000000L
/** Warm-up batches at the final K stop here even when they never settle. */
#define BENCH_MAX_WARM_BATCHES 20

typedef struct bench_cfg {
    double batch_ns; /**< target length of one batch */
    double warm_ns;  /**< least warm-up time */
    int batches;     /**< measured batches */
    long fixed_k;    /**< > 0: no calibration, no warm-up, this K */
} bench_cfg_t;

/** One batch of @p k units; returns its wall time in ns (< 0 = failed). */
typedef double (*bench_batch_fn)(void *ctx, long k);

/* Scale @p k toward a batch of @p target ns from one of @p took ns:
 * 1.25x the linear estimate, at least 2x and at most 100x. */
static inline long
bench_next_k(long k, double took, double target)
{
    double f = took > 0.0 ? 1.25 * target / took : 100.0;
    if (f < 2.0) {
        f = 2.0;
    }
    if (f > 100.0) {
        f = 100.0;
    }
    double next = (double)k * f;
    return next > (double)BENCH_MAX_K ? BENCH_MAX_K : (long)next;
}

/**
 * Calibrate K, warm up, then measure @p cfg->batches batches at that K
 * (docs/bench-method.md, "Calibration and warm-up"). Writes the per-unit time
 * of each measured batch to @p per_unit_ns and K to @p out_k. Returns the
 * number of samples, or -1 when a batch failed.
 */
static inline int
bench_measure(const bench_cfg_t *cfg, bench_batch_fn fn, void *ctx, long *out_k,
              double *per_unit_ns)
{
    int batches = cfg->batches;
    if (batches < 1) {
        batches = 1;
    }
    if (batches > BENCH_MAX_BATCHES) {
        batches = BENCH_MAX_BATCHES;
    }
    long k = cfg->fixed_k > 0 ? cfg->fixed_k : 1;
    if (cfg->fixed_k <= 0) {
        double warm = 0.0;
        for (;;) {
            double t = fn(ctx, k);
            if (t < 0.0) {
                return -1;
            }
            warm += t;
            if (t >= cfg->batch_ns || k >= BENCH_MAX_K) {
                break;
            }
            k = bench_next_k(k, t, cfg->batch_ns);
        }
        double prev = -1.0;
        for (int w = 0; w < BENCH_MAX_WARM_BATCHES; w++) {
            double t = fn(ctx, k);
            if (t < 0.0) {
                return -1;
            }
            warm += t;
            double unit = t / (double)k;
            bool settled = prev > 0.0 && fabs(unit - prev) <=
                                             0.05 * (prev < unit ? prev : unit);
            if (warm >= cfg->warm_ns && settled) {
                break;
            }
            prev = unit;
        }
    }
    for (int b = 0; b < batches; b++) {
        double t = fn(ctx, k);
        if (t < 0.0) {
            return -1;
        }
        per_unit_ns[b] = t / (double)k;
    }
    *out_k = k;
    return batches;
}

static inline int
bench_cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

typedef struct bench_stats {
    double median;
    double min;
    double cv_pct; /**< sample stddev / mean, percent; 0 for one sample */
} bench_stats_t;

static inline bench_stats_t
bench_summarise(const double *samples, int n)
{
    bench_stats_t s = {0.0, 0.0, 0.0};
    if (n > BENCH_MAX_BATCHES) {
        n = BENCH_MAX_BATCHES;
    }
    if (n < 1) {
        return s;
    }
    double sorted[BENCH_MAX_BATCHES];
    memcpy(sorted, samples, (size_t)n * sizeof sorted[0]);
    qsort(sorted, (size_t)n, sizeof sorted[0], bench_cmp_double);
    s.min = sorted[0];
    s.median =
        n % 2 ? sorted[n / 2] : (sorted[n / 2 - 1] + sorted[n / 2]) / 2.0;
    if (n > 1) {
        double mean = 0.0;
        for (int i = 0; i < n; i++) {
            mean += sorted[i];
        }
        mean /= n;
        double var = 0.0;
        for (int i = 0; i < n; i++) {
            var += (sorted[i] - mean) * (sorted[i] - mean);
        }
        var /= n - 1;
        s.cv_pct = mean > 0.0 ? 100.0 * sqrt(var) / mean : 0.0;
    }
    return s;
}

#if !defined(_WIN32)
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if !defined(_GNU_SOURCE)
extern char **environ; /* <unistd.h> declares it under _GNU_SOURCE */
#endif

/** The argv[1] that makes a program answer the start probe and exit. */
#define BENCH_START_PROBE_ARG "--bench-start-probe"

/* One clock for every process (CLOCK_MONOTONIC; CLOCK_UPTIME_RAW on macOS,
 * whose CLOCK_MONOTONIC ticks in whole microseconds), so a parent's stamp and
 * its child's compare directly. velo_clock_now_ns reads the same clocks. */
static inline int64_t
bench_clock_ns(void)
{
#if defined(__APPLE__)
    return (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

/** Call FIRST in main: answers the probe (prints main's entry stamp). */
static inline void
bench_start_probe_answer(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], BENCH_START_PROBE_ARG) == 0) {
        int64_t t = bench_clock_ns();
        printf("%lld\n", (long long)t);
        exit(0);
    }
}

/**
 * Spawn @p self (this program) @p n times with BENCH_START_PROBE_ARG: per
 * spawn, start = the child's main-entry stamp minus the parent's stamp taken
 * just before posix_spawn, exit = the parent's waitpid return minus that
 * entry stamp. Writes up to @p n samples of each; returns how many
 * succeeded.
 */
static inline int
bench_start_probe(const char *self, int n, double *start_ns, double *exit_ns)
{
    int got = 0;
    for (int i = 0; i < n; i++) {
        int fds[2];
        if (pipe(fds) != 0) {
            break;
        }
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
        posix_spawn_file_actions_addclose(&fa, fds[0]);
        if (fds[1] != 1) {
            posix_spawn_file_actions_addclose(&fa, fds[1]);
        }
        char *argv[] = {(char *)self, (char *)BENCH_START_PROBE_ARG, NULL};
        pid_t pid = 0;
        int64_t t0 = bench_clock_ns();
        int rc = strchr(self, '/') != NULL
                     ? posix_spawn(&pid, self, &fa, NULL, argv, environ)
                     : posix_spawnp(&pid, self, &fa, NULL, argv, environ);
        posix_spawn_file_actions_destroy(&fa);
        close(fds[1]);
        if (rc != 0) {
            close(fds[0]);
            break;
        }
        char line[64] = "";
        ssize_t len = read(fds[0], line, sizeof line - 1);
        close(fds[0]);
        int status = 0;
        (void)waitpid(pid, &status, 0);
        int64_t t2 = bench_clock_ns();
        if (len <= 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            break;
        }
        line[len] = '\0';
        int64_t t1 = strtoll(line, NULL, 10);
        start_ns[got] = (double)(t1 - t0);
        exit_ns[got] = (double)(t2 - t1);
        got++;
    }
    return got;
}
#else /* _WIN32 */
#if !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif
#include <stdio.h>
#include <windows.h>

/** The argv[1] that makes a program answer the start probe and exit. */
#define BENCH_START_PROBE_ARG "--bench-start-probe"

/* QueryPerformanceCounter: one system-wide clock, so a parent's stamp and its
 * child's compare directly, as CLOCK_MONOTONIC's do above. Split into whole
 * seconds and the rest so the product never overflows. */
static inline int64_t
bench_clock_ns(void)
{
    static LARGE_INTEGER f; /* fixed at boot: read once */
    LARGE_INTEGER c;
    if (f.QuadPart == 0) {
        QueryPerformanceFrequency(&f);
    }
    QueryPerformanceCounter(&c);
    return (c.QuadPart / f.QuadPart) * 1000000000LL +
           (c.QuadPart % f.QuadPart) * 1000000000LL / f.QuadPart;
}

/** Call FIRST in main: answers the probe (prints main's entry stamp). */
static inline void
bench_start_probe_answer(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], BENCH_START_PROBE_ARG) == 0) {
        int64_t t = bench_clock_ns();
        printf("%lld\n", (long long)t);
        exit(0);
    }
}

/**
 * The POSIX probe's twin through CreateProcess: start = the child's
 * main-entry stamp minus the parent's stamp taken just before CreateProcess,
 * exit = the parent's wait return minus that entry stamp.
 */
static inline int
bench_start_probe(const char *self, int n, double *start_ns, double *exit_ns)
{
    int got = 0;
    for (int i = 0; i < n; i++) {
        SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
        HANDLE rd = NULL;
        HANDLE wr = NULL;
        if (!CreatePipe(&rd, &wr, &sa, 0)) {
            break;
        }
        (void)SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        char cmdline[1024];
        int cn = snprintf(cmdline, sizeof cmdline, "\"%s\" %s", self,
                          BENCH_START_PROBE_ARG);
        STARTUPINFOA si = {0};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = wr;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION pi = {0};
        int64_t t0 = bench_clock_ns();
        BOOL ok = cn > 0 && (size_t)cn < sizeof cmdline &&
                  CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL,
                                 &si, &pi);
        CloseHandle(wr);
        if (!ok) {
            CloseHandle(rd);
            break;
        }
        char line[64] = "";
        DWORD len = 0;
        BOOL rok = ReadFile(rd, line, sizeof line - 1, &len, NULL);
        CloseHandle(rd);
        (void)WaitForSingleObject(pi.hProcess, INFINITE);
        int64_t t2 = bench_clock_ns();
        DWORD code = 1;
        (void)GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (!rok || len == 0 || code != 0) {
            break;
        }
        line[len] = '\0';
        int64_t t1 = strtoll(line, NULL, 10);
        start_ns[got] = (double)(t1 - t0);
        exit_ns[got] = (double)(t2 - t1);
        got++;
    }
    return got;
}
#endif /* !_WIN32 */

#endif /* VELO_BENCH_BATCH_H */
