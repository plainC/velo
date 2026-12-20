/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_lisp_load.c
 * @brief Heavy-load system benchmark: thousands of Lisp eval jobs across a
 * multicore engine, exercising work-stealing.
 *
 * Each job is an independent @ref velo_lisp_job_t evaluating the same tail-
 * recursive program against its own session (the session heap is not
 * concurrency-safe, so jobs cannot share one). All jobs are queued onto a
 * single scheduler; the other cores start empty and must steal to make
 * progress, so a successful run with every core reporting cycles *is* the
 * work-stealing proof.
 *
 * A tail loop is used deliberately: it keeps each job's per-eval heap growth
 * modest (the collector only runs at the job's completion, not mid-eval), and
 * its result — the sum 1..K = K*(K+1)/2 — is trivial to verify.
 *
 * This binary is run two ways:
 *   - as a fast ctest smoke (`bench_lisp_load_smoke`, small fixed arguments) so
 *     the harness stays correct in CI without slowing the suite down;
 *   - manually for real load measurement:
 *         ./bench_lisp_load [jobs] [cores] [iters]
 *     e.g. `./bench_lisp_load 10000 8 1000`. It prints a one-line benchmark
 *     record (jobs, cores, iters, elapsed, throughput) to compare across runs.
 *
 * Exit status is 0 only if every job produced the expected result and more than
 * one core did work (stealing actually happened).
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "velo/config.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/formats/lisp_session.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */

#include "test_helpers.h"

/* Default workload, overridable by argv. Chosen so the default run finishes in
 * well under a second and stays comfortably inside a few hundred MB. */
#define DEFAULT_JOBS 1000
#define DEFAULT_CORES 4
#define DEFAULT_ITERS 1000

/* Per-core state: its scheduler, engine, and the OS thread that drives it. */
typedef struct {
    velo_scheduler_t *sched;
    velo_engine_t *engine;
    velo_thread_t thread;
} core_t;

/* Per-job state: an independent session and the eval job that borrows it. */
typedef struct {
    velo_lisp_session_t *session;
    velo_task_header_t *job;
} unit_t;

/* OS-thread entrypoint: drive one engine until it is asked to shut down. */
static void *
core_thread_entry(void *arg)
{
    core_t *core = (core_t *)arg;
    velo_engine_run(core->engine);
    return NULL;
}

/* The benchmark program: sum 1..K with a tail-recursive accumulator. The result
 * is the last form's value, K*(K+1)/2. */
static void
build_program(char *buf, size_t cap, uint32_t iters)
{
    snprintf(buf, cap,
             "(define s (lambda (n acc)"
             "  (if (< n 1) acc (s (- n 1) (+ acc n)))))"
             "(s %u 0)",
             iters);
}

int
main(int argc, char **argv)
{
    uint32_t jobs =
        (argc > 1) ? (uint32_t)strtoul(argv[1], NULL, 10) : DEFAULT_JOBS;
    uint32_t cores =
        (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 10) : DEFAULT_CORES;
    uint32_t iters =
        (argc > 3) ? (uint32_t)strtoul(argv[3], NULL, 10) : DEFAULT_ITERS;

    if (jobs == 0) {
        jobs = 1;
    }
    if (cores == 0) {
        cores = 1;
    }
    if (cores > VELO_CONFIG_MAX_SCHEDULERS) {
        cores = VELO_CONFIG_MAX_SCHEDULERS;
    }

    /* Expected result of each job: the closed form of the tail sum. */
    char expected[32];
    snprintf(expected, sizeof(expected), "%" PRIu64,
             (uint64_t)iters * (iters + 1) / 2);

    /* Reduction ceiling per job: generous headroom over the ~12 reductions an
     * iteration costs, so a well-formed program never trips the runaway guard.
     */
    uint32_t max_steps = (uint32_t)(20ULL * iters + 1000000ULL);

    char program[256];
    build_program(program, sizeof(program), iters);

    core_t *cs = calloc(cores, sizeof(*cs));
    unit_t *us = calloc(jobs, sizeof(*us));
    if (cs == NULL || us == NULL) {
        fprintf(stderr, "bench: out of memory (%u cores, %u jobs)\n", cores,
                jobs);
        exit(2);
    }

    /* 1. Build the multicore topology: one scheduler + engine per core, sharing
     * a single sync mutex/cond so empty cores can sleep and be woken. */
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    for (uint32_t i = 0; i < cores; i++) {
        cs[i].sched = velo_scheduler_create();
        velo_scheduler_set_sync(cs[i].sched, mutex, cond);
        velo_scheduler_set_quantum(cs[i].sched, 4);
        velo_worker_attach(cs[i].sched);
    }
    /* This thread registers every core and runs none of them; each runner binds
     * itself in velo_engine_run. Leaving it bound to the last one would have it
     * claiming a scheduler another thread is really running (main.c does the
     * same). */
    velo_worker_unbind();
    for (uint32_t i = 0; i < cores; i++) {
        cs[i].engine = velo_engine_create(cs[i].sched, cores, i);
    }

    /* 2. Create all sessions + jobs and queue every job onto core 0. The other
     * cores must steal to do any work. */
    for (uint32_t i = 0; i < jobs; i++) {
        us[i].session = velo_lisp_session_create();
        us[i].job = velo_lisp_job_create(us[i].session, program, max_steps);
        if (us[i].session == NULL || us[i].job == NULL) {
            fprintf(stderr, "bench: out of memory creating job %u\n", i);
            exit(2); /* terminating; the OS reclaims everything allocated */
        }
        velo_scheduler_queue_task(cs[0].sched, us[i].job);
    }

    /* 3. Launch the cores and time until every job has completed. */
    double start = velo_get_monotonic_time();

    for (uint32_t i = 0; i < cores; i++) {
        velo_thread_spawn(&cs[i].thread, core_thread_entry, &cs[i]);
    }

    uint32_t done = 0;
    while (done < jobs) {
        done = 0;
        for (uint32_t i = 0; i < jobs; i++) {
            if (velo_lisp_job_poll_result(us[i].job) != NULL) {
                done++;
            }
        }
        if (done < jobs) {
            velo_thread_sleep_ns(1000000ULL);
        }
    }

    double end = velo_get_monotonic_time();

    /* 4. Drain the engines and join. */
    for (uint32_t i = 0; i < cores; i++) {
        velo_engine_request_shutdown(cs[i].engine);
    }
    for (uint32_t i = 0; i < cores; i++) {
        velo_thread_join(&cs[i].thread);
    }

    /* 5. Verify every job produced the expected sum. */
    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < jobs; i++) {
        const char *result = velo_lisp_job_result(us[i].job);
        if (result == NULL || strcmp(result, expected) != 0) {
            if (mismatches < 5) {
                fprintf(stderr, "bench: job %u = \"%s\", expected \"%s\"\n", i,
                        result != NULL ? result : "(null)", expected);
            }
            mismatches++;
        }
    }

    /* 6. Confirm work-stealing: count cores that actually ran the master loop.
     * Core 0 was flooded; any *other* core with cycles stole work. */
    uint32_t busy_cores = 0;
    for (uint32_t i = 0; i < cores; i++) {
        if (cs[i].engine->telemetry_cycles > 0) {
            busy_cores++;
        }
    }

    double elapsed = end - start;

    /* 7. One-line benchmark record for cross-run comparison. */
    printf("BENCH lisp_load jobs=%u cores=%u iters=%u busy_cores=%u "
           "elapsed_s=%.4f throughput_jobs_s=%.0f\n",
           jobs, cores, iters, busy_cores, elapsed,
           elapsed > 0.0 ? jobs / elapsed : 0.0);

    /* 8. Teardown: the owner (us) destroys each completed job and its session.
     */
    for (uint32_t i = 0; i < jobs; i++) {
        velo_task_destroy(us[i].job);
        velo_lisp_session_destroy(us[i].session);
    }
    for (uint32_t i = 0; i < cores; i++) {
        velo_engine_destroy(cs[i].engine);
        velo_scheduler_destroy(cs[i].sched);
    }
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    free(cs);
    free(us);

    /* The benchmark fails if any result was wrong, or if no core other than the
     * flooded one ever ran (work-stealing did not engage) on a multicore run.
     */
    if (mismatches > 0) {
        fprintf(stderr, "bench: FAILED — %u/%u jobs produced a wrong result\n",
                mismatches, jobs);
        return 1;
    }
    /* busy_cores always counts core 0 (it was flooded), so requiring >= 2 here
     * is exactly "at least one other core stole work". */
    if (cores > 1 && busy_cores < 2) {
        fprintf(stderr,
                "bench: FAILED — only %u core(s) did work; expected stealing "
                "across multiple cores\n",
                busy_cores);
        return 1;
    }
    return 0;
}
