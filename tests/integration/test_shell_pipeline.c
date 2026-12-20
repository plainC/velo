/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_pipeline.c
 * @brief Lines of the velo shell, several at once in one process.
 *
 * What `--shell-cmd` cannot show: two jobs share a process and every thread in
 * it, and their redirects must not meet. Each job writes its own marker to its
 * own files, through a module stage, a C command and a program. A TSan row runs
 * it (tools/tsan_cores.sh). And that a REPL's end, however it comes, is its
 * session's.
 */

#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "velo/apps/builtins.h"
#include "velo/apps/shell_host.h"
#include "velo/config.h"
#include "velo/engine.h"
#include "velo/launcher.h"
#include "velo/scheduler.h"
#include "velo/subprocess.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"
#include "velo/velo.h"

#include "unity.h"

#define JOBS 4
#define ROUNDS 4

static char g_dir[] = "/tmp/velo_shell_pipeXXXXXX";

void
setUp(void)
{
    velo_init();
}

void
tearDown(void)
{
    velo_apps_shutdown();
}

/* Runs @p lines at once on one engine, until the last ends: they interleave at
 * every park, and their stages run beside them on threads of their own. */
static void
run_lines(const char *const *lines, int count)
{
    velo_task_header_t *tasks[JOBS];
    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);
    for (int i = 0; i < count; i++) {
        tasks[i] = velo_apps_shell_exec_create(lines[i], 1);
        TEST_ASSERT_NOT_NULL(tasks[i]);
        velo_scheduler_queue_task(scheduler, tasks[i]);
    }
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    velo_engine_run(engine);
    for (int i = 0; i < count; i++) {
        velo_task_destroy(tasks[i]);
    }
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
}

static void
assert_file(const char *name, int job, const char *want)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/%s%d", g_dir, name, job);
    FILE *f = fopen(path, "r");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
    char got[256];
    size_t n = fread(got, 1, sizeof(got) - 1, f);
    got[n] = '\0';
    fclose(f);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want, got, path);
}

void
test_concurrent_jobs_keep_their_redirects(void)
{
    char text[JOBS][512];
    const char *lines[JOBS];
    for (int round = 0; round < ROUNDS; round++) {
        for (int i = 0; i < JOBS; i++) {
            snprintf(text[i], sizeof(text[i]),
                     "sh -c 'echo out%d; echo err%d 1>&2' 2> %s/err%d "
                     "| tr a-z A-Z | cat > %s/out%d",
                     i, i, g_dir, i, g_dir, i);
            lines[i] = text[i];
        }
        run_lines(lines, JOBS);
        for (int i = 0; i < JOBS; i++) {
            char want[32];
            snprintf(want, sizeof(want), "OUT%d\n", i);
            assert_file("out", i, want);
            snprintf(want, sizeof(want), "err%d\n", i);
            assert_file("err", i, want);
        }
    }
}

void
test_each_kind_of_stage_beside_the_others(void)
{
    char text[3][256];
    snprintf(text[0], sizeof(text[0]), "help | head -n 1 > %s/out0 2> %s/err0",
             g_dir, g_dir);
    snprintf(text[1], sizeof(text[1]), "echo module | cat > %s/out1 2> %s/err1",
             g_dir, g_dir);
    snprintf(text[2], sizeof(text[2]), "yes | head -n 1 > %s/out2 2> %s/err2",
             g_dir, g_dir);
    const char *lines[3] = {text[0], text[1], text[2]};
    run_lines(lines, 3);
    assert_file("out", 0, "Commands:\n");
    assert_file("out", 1, "module\n");
    assert_file("out", 2, "y\n");
}

/* A thread standing for a scheduler running a stage, its output discarded. */
typedef struct {
    const char *name;
    const char *args;
    atomic_bool *stop;
    atomic_int busy;
} row_caller_t;

static void *
row_caller_main(void *arg)
{
    row_caller_t *caller = arg;
    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);
    int null_fd = open("/dev/null", O_WRONLY);
    velo_stdio_stream_t *null_out = velo_stdio_stream_of_fd(null_fd);
    (void)velo_stdio_set(VELO_STDIO_OUT, null_out);
    while (!atomic_load(caller->stop)) {
        int64_t id = velo_apps_shell_stage_start(caller->name, caller->args, 0);
        if (id == VELO_APPS_SHELL_STAGE_BUSY) {
            atomic_fetch_add(&caller->busy, 1);
        } else if (id >= 0) {
            velo_subprocess_free(id);
        }
    }
    (void)velo_stdio_set(VELO_STDIO_OUT, NULL);
    velo_stdio_stream_release(null_out);
    velo_worker_unbind();
    velo_scheduler_destroy(scheduler);
    return NULL;
}

/* Two rows at once is the one thing a line's rows must not do, and tasks on an
 * engine rarely show it, so two threads ask head on. */
void
test_a_running_row_turns_the_next_away(void)
{
    atomic_bool stop = false;
    row_caller_t slow = {"eval",
                         "(define loop (lambda (n) (if (< n 1) 0 (loop (- n "
                         "1))))) (loop 20000)",
                         &stop, 0};
    row_caller_t quick = {"proc", "99999", &stop, 0};
    pthread_t threads[2];
    TEST_ASSERT_EQUAL_INT(
        0, pthread_create(&threads[0], NULL, row_caller_main, &slow));
    TEST_ASSERT_EQUAL_INT(
        0, pthread_create(&threads[1], NULL, row_caller_main, &quick));
    for (int i = 0; i < 2000 && atomic_load(&quick.busy) == 0; i++) {
        struct timespec nap = {0, 5000000};
        (void)nanosleep(&nap, NULL);
    }
    atomic_store(&stop, true);
    TEST_ASSERT_EQUAL_INT(0, pthread_join(threads[0], NULL));
    TEST_ASSERT_EQUAL_INT(0, pthread_join(threads[1], NULL));
    TEST_ASSERT_GREATER_THAN_INT(0, atomic_load(&quick.busy));
}

/* Runs the REPL on @p input as its stdin to its end, which the run returning
 * proves: a session that stayed up would keep this engine up, and the suite's
 * timeout would say so. */
static void
run_repl(const char *input)
{
    int in_pipe[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(in_pipe));
    TEST_ASSERT_EQUAL_INT((ssize_t)strlen(input),
                          write(in_pipe[1], input, strlen(input)));
    TEST_ASSERT_EQUAL_INT(0, close(in_pipe[1]));
    int saved_in = dup(STDIN_FILENO);
    TEST_ASSERT_TRUE(saved_in >= 0);
    TEST_ASSERT_TRUE(dup2(in_pipe[0], STDIN_FILENO) >= 0);
    TEST_ASSERT_EQUAL_INT(0, close(in_pipe[0]));
    clearerr(stdin);
    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);
    velo_task_header_t *task = velo_apps_shell_repl_create(1);
    TEST_ASSERT_NOT_NULL(task);
    velo_scheduler_queue_task(scheduler, task);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    velo_engine_run(engine);
    velo_task_destroy(task);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_engine_clear_global_shutdown();
    TEST_ASSERT_TRUE(dup2(saved_in, STDIN_FILENO) >= 0);
    TEST_ASSERT_EQUAL_INT(0, close(saved_in));
}

void
test_repl_ends_its_session_at_eof(void)
{
    char line[256];
    snprintf(line, sizeof(line), "echo a | cat > %s/repl\n", g_dir);
    run_repl(line);
    char path[128];
    snprintf(path, sizeof(path), "%s/repl", g_dir);
    FILE *f = fopen(path, "r");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, "the line before the EOF did not run");
    char got[16] = {0};
    TEST_ASSERT_NOT_NULL(fgets(got, sizeof(got), f));
    fclose(f);
    (void)remove(path);
    TEST_ASSERT_EQUAL_STRING("a\n", got);
}

/* A write to a gone reader ends the writer as a cancellation does, and the
 * REPL's end is still the session's. */
void
test_repl_ends_its_session_when_cancelled(void)
{
    int ends[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(ends));
    TEST_ASSERT_EQUAL_INT(0, close(ends[0]));
    velo_stdio_stream_t *gone = velo_stdio_stream_of_fd(ends[1]);
    TEST_ASSERT_NOT_NULL(gone);
    TEST_ASSERT_TRUE(velo_stdio_set(VELO_STDIO_OUT, gone));
    run_repl("echo a | cat\n");
    TEST_ASSERT_TRUE(velo_stdio_set(VELO_STDIO_OUT, NULL));
    velo_stdio_stream_release(gone);
}

int
main(void)
{
    TEST_ASSERT_NOT_NULL(mkdtemp(g_dir));
    velo_launcher_request();
    TEST_ASSERT_TRUE(velo_launcher_boot());
    UNITY_BEGIN();
    RUN_TEST(test_concurrent_jobs_keep_their_redirects);
    RUN_TEST(test_each_kind_of_stage_beside_the_others);
    RUN_TEST(test_a_running_row_turns_the_next_away);
    RUN_TEST(test_repl_ends_its_session_at_eof);
    RUN_TEST(test_repl_ends_its_session_when_cancelled);
    int rc = UNITY_END();
    for (int i = 0; i < JOBS; i++) {
        char path[128];
        snprintf(path, sizeof(path), "%s/out%d", g_dir, i);
        (void)remove(path);
        snprintf(path, sizeof(path), "%s/err%d", g_dir, i);
        (void)remove(path);
    }
    (void)rmdir(g_dir);
    return rc;
}
