/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_module_stage.c
 * @brief `velo --emit-module` commands as pipeline stages: each on its thread,
 *        its streams on descriptors, blocked by a full pipe, ended by a reader
 *        that leaves. Its own binary: the broken pipe wants SIGPIPE ignored.
 */

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "velo/apps/module_stage.h"
#include "velo/ipc.h"
#include "velo/module.h"
#include "velo/task_stdio.h"

#include "test_helpers.h"
#include "unity.h"

extern const velo_module_manifest_t velo_module_vrelay;
extern const velo_module_manifest_t velo_module_vyes;
extern const velo_module_manifest_t velo_module_vyesfile;
extern const velo_module_manifest_t velo_module_vpark;

enum { LINE_BYTES = 64, LINES = 40000 };

typedef struct {
    int fd;
    atomic_int written;
} feed_t;

void
setUp(void)
{
    velo_module_reset();
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vrelay));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vyes));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vyesfile));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vpark));
}

void
tearDown(void)
{
    velo_module_reset();
}

static void *
feed_main(void *arg)
{
    feed_t *feed = arg;
    char line[LINE_BYTES];
    memset(line, 'x', sizeof(line));
    line[sizeof(line) - 1] = '\n';
    for (int i = 0; i < LINES; i++) {
        size_t off = 0;
        while (off < sizeof(line)) {
            ssize_t n = write(feed->fd, line + off, sizeof(line) - off);
            TEST_ASSERT_TRUE(n > 0);
            off += (size_t)n;
        }
        atomic_store(&feed->written, i + 1);
    }
    close(feed->fd);
    return NULL;
}

static size_t
read_to_eof(int fd)
{
    char buf[65536];
    size_t total = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        total += (size_t)n;
    }
    TEST_ASSERT_EQUAL_INT64(0, n);
    return total;
}

/* feed -> vrelay -> vrelay -> here, on pipes of @p nonblocking ends. */
static void
run_chain(bool nonblocking)
{
    int a[2];
    int b[2];
    int c[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(a));
    TEST_ASSERT_EQUAL_INT(0, pipe(b));
    TEST_ASSERT_EQUAL_INT(0, pipe(c));
    if (nonblocking) {
        /* What a language task holds: a stage's view must not inherit it. */
        TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(a[0]));
        TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(b[1]));
        TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(b[0]));
        TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_nonblocking(c[1]));
    }
    int first_io[3] = {a[0], b[1], -1};
    int second_io[3] = {b[0], c[1], -1};
    velo_apps_stage_t *first =
        velo_apps_stage_start("vrelay", "main", NULL, first_io, stderr);
    velo_apps_stage_t *second =
        velo_apps_stage_start("vrelay", "main", NULL, second_io, stderr);
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(second);
    close(a[0]);
    close(b[0]);
    close(b[1]);
    close(c[1]);
    feed_t feed = {.fd = a[1]};
    pthread_t feeder;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&feeder, NULL, feed_main, &feed));
    /* Nobody reads the last pipe: everything stops behind it, on three kernel
     * pipes of 64 KiB and the stages' one line each. */
    int seen = -1;
    for (int i = 0; i < 500; i++) {
        int now = atomic_load(&feed.written);
        if (now == seen && now > 0) {
            break;
        }
        seen = now;
        usleep(20000);
    }
    TEST_ASSERT_TRUE(seen > 0);
    TEST_ASSERT_TRUE_MESSAGE(seen < LINES, "the feed never stopped");
    TEST_ASSERT_TRUE(seen * LINE_BYTES < 4 * 64 * 1024);
    TEST_ASSERT_EQUAL_size_t((size_t)LINES * LINE_BYTES, read_to_eof(c[0]));
    close(c[0]);
    TEST_ASSERT_EQUAL_INT(0, pthread_join(feeder, NULL));
    TEST_ASSERT_EQUAL_INT(7, velo_apps_stage_join(first));
    TEST_ASSERT_EQUAL_INT(7, velo_apps_stage_join(second));
}

static void
test_a_chain_holds_backpressure_to_eof(void)
{
    run_chain(false);
}

static void
test_a_stage_blocks_on_a_descriptor_a_task_keeps_nonblocking(void)
{
    run_chain(true);
}

static void
run_reader_leaves(const char *module)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(p));
    int io[3] = {-1, p[1], -1};
    char *text = NULL;
    size_t len = 0;
    FILE *diag = open_memstream(&text, &len);
    TEST_ASSERT_NOT_NULL(diag);
    velo_apps_stage_t *stage =
        velo_apps_stage_start(module, "main", NULL, io, diag);
    TEST_ASSERT_NOT_NULL(stage);
    close(p[1]);
    char line[8];
    TEST_ASSERT_TRUE(read(p[0], line, sizeof(line)) > 0);
    close(p[0]);
    TEST_ASSERT_EQUAL_INT(VELO_EXIT_BROKEN_PIPE, velo_apps_stage_join(stage));
    fclose(diag);
    TEST_ASSERT_EQUAL_size_t(0, len);
    free(text);
}

static void
test_a_reader_leaving_ends_a_printing_stage_quietly(void)
{
    run_reader_leaves("vyes");
}

static void
test_a_reader_leaving_ends_a_writing_stage_quietly(void)
{
    run_reader_leaves("vyesfile");
}

static void
test_a_task_that_suspends_is_refused_by_name(void)
{
    int io[3] = {-1, -1, -1};
    char *text = NULL;
    size_t len = 0;
    FILE *diag = open_memstream(&text, &len);
    TEST_ASSERT_NOT_NULL(diag);
    velo_apps_stage_t *stage =
        velo_apps_stage_start("vpark", "main", NULL, io, diag);
    TEST_ASSERT_NOT_NULL(stage);
    TEST_ASSERT_EQUAL_INT(VELO_APPS_STAGE_REFUSED, velo_apps_stage_join(stage));
    fclose(diag);
    TEST_ASSERT_NOT_NULL(strstr(text, "declares that it suspends"));
    free(text);
}

static void
test_a_missing_module_is_refused(void)
{
    int io[3] = {-1, -1, -1};
    char *text = NULL;
    size_t len = 0;
    FILE *diag = open_memstream(&text, &len);
    TEST_ASSERT_NOT_NULL(diag);
    velo_apps_stage_t *stage =
        velo_apps_stage_start("velo_no_such", "main", NULL, io, diag);
    TEST_ASSERT_NOT_NULL(stage);
    TEST_ASSERT_EQUAL_INT(VELO_APPS_STAGE_REFUSED, velo_apps_stage_join(stage));
    fclose(diag);
    TEST_ASSERT_NOT_NULL(strstr(text, "module not loaded"));
    free(text);
}

/* A reply stage's status line, as a decimal; -1 when none came. */
static int
reply_status(int fd, int wait_ms)
{
    char line[32];
    if (velo_ipc_poll_in(fd, wait_ms) != 1) {
        return -1;
    }
    uint32_t n = 0;
    if (velo_ipc_read(fd, line, sizeof(line) - 1, &n) != 0 || n == 0) {
        return -1;
    }
    line[n] = '\0';
    return atoi(line);
}

static void
start_relay(int job, int in_read, int reply_write)
{
    velo_apps_stage_spec_t spec = {
        .module = "vrelay",
        .task = "main",
        .text = NULL,
        .args = NULL,
        .stdio = {in_read, -1, -1},
        .num_schedulers = 1,
        .job = job,
    };
    TEST_ASSERT_TRUE(velo_apps_stage_start_reply(&spec, reply_write));
}

/* A job's stages end by its cancel and the others do not; a cancel that comes
 * before the stage's thread has run still ends it. */
void
test_cancelling_a_job_ends_its_stages_only(void)
{
    int in5[2], in6[2], in7[2], rep5[2], rep6[2], rep7[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(in5));
    TEST_ASSERT_EQUAL_INT(0, pipe(in6));
    TEST_ASSERT_EQUAL_INT(0, pipe(in7));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(rep5));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(rep6));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(rep7));
    start_relay(5, in5[0], rep5[1]);
    start_relay(6, in6[0], rep6[1]);
    close(in5[0]);
    close(in6[0]);
    for (int n = 0; n < 2000 && velo_apps_stage_cancel_job(5); n++) {
        usleep(5000);
    }
    TEST_ASSERT_EQUAL_INT(VELO_APPS_STAGE_CANCELLED,
                          reply_status(rep5[0], 10000));
    TEST_ASSERT_EQUAL_INT_MESSAGE(-1, reply_status(rep6[0], 300),
                                  "job 6's stage went with job 5's");
    TEST_ASSERT_FALSE(velo_apps_stage_cancel_job(5));
    for (int n = 0; n < 2000 && velo_apps_stage_cancel_job(6); n++) {
        usleep(5000);
    }
    TEST_ASSERT_EQUAL_INT(VELO_APPS_STAGE_CANCELLED,
                          reply_status(rep6[0], 10000));

    start_relay(7, in7[0], rep7[1]);
    close(in7[0]);
    for (int n = 0; n < 2000 && velo_apps_stage_cancel_job(7); n++) {
        usleep(5000);
    }
    TEST_ASSERT_EQUAL_INT(VELO_APPS_STAGE_CANCELLED,
                          reply_status(rep7[0], 10000));
    int fds[] = {in5[1], in6[1], in7[1]};
    for (int i = 0; i < 3; i++) {
        close(fds[i]);
    }
    velo_ipc_close(rep5[0]);
    velo_ipc_close(rep6[0]);
    velo_ipc_close(rep7[0]);
}

int
main(void)
{
    signal(SIGPIPE, SIG_IGN);
    UNITY_BEGIN();
    RUN_TEST(test_a_chain_holds_backpressure_to_eof);
    RUN_TEST(test_a_stage_blocks_on_a_descriptor_a_task_keeps_nonblocking);
    RUN_TEST(test_a_reader_leaving_ends_a_printing_stage_quietly);
    RUN_TEST(test_a_reader_leaving_ends_a_writing_stage_quietly);
    RUN_TEST(test_a_task_that_suspends_is_refused_by_name);
    RUN_TEST(test_a_missing_module_is_refused);
    RUN_TEST(test_cancelling_a_job_ends_its_stages_only);
    return UNITY_END();
}
