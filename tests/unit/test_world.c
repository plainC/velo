/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_world.c
 * @brief Worlds (velo/world.h): a task bound to a World's session has its
 *        writes journaled (the overlay is test_world_fs.c's) and its
 *        sockets refused, one entry per kind and subject, and a chdir noted; an
 * offload job runs in its submitter's World; discard forgets the journal and
 * refuses what follows; the World lives exactly as long as its last session and
 * binding; and four threads refusing into one World while a fifth reads and a
 * sixth discards stay consistent (the TSan pin).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/connect.h"
#include "velo/core/thread.h"
#include "velo/file.h"
#include "velo/ipc.h"
#include "velo/offload.h"
#include "velo/session.h"
#include "velo/task.h"
#include "velo/task_stdio.h"
#include "velo/timer.h"
#include "velo/types.h"
#include "velo/world.h"

#include "unity.h"

static size_t g_live_before;

void
setUp(void)
{
    g_live_before = velo_world_live();
}

static void main_running_restore(void);

void
tearDown(void)
{
    main_running_restore();
}

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* Runs as @p hdr, bound to @p session. */
typedef struct {
    velo_task_header_t hdr;
    velo_task_header_t *prev;
} as_task_t;

/* The main thread's running task before a test made one: a failed assert
 * leaves its stack header installed, and tearDown puts this back. */
static velo_task_header_t *g_main_running;
static bool g_main_swapped;

static void
as_task_begin(as_task_t *t, velo_session_t *session)
{
    memset(t, 0, sizeof *t);
    velo_task_header_init(&t->hdr, 'w', noop_run);
    TEST_ASSERT_TRUE(velo_task_session_set(&t->hdr, session));
    t->prev = velo_task_running_swap(&t->hdr);
    if (!g_main_swapped) {
        g_main_running = t->prev;
        g_main_swapped = true;
    }
}

static void
as_task_end(as_task_t *t)
{
    (void)velo_task_running_swap(t->prev);
    if (t->prev == g_main_running) {
        g_main_swapped = false;
    }
    velo_task_stdio_release(&t->hdr);
}

/* Puts back the main thread's running task after a failed assert. */
static void
main_running_restore(void)
{
    if (g_main_swapped) {
        (void)velo_task_running_swap(g_main_running);
        g_main_swapped = false;
    }
}

/* Entry @p i's kind and texts, which must be @p kind, @p what, @p path. */
static void
expect_entry(velo_world_t *w, size_t i, velo_world_kind_t kind,
             const char *what, const char *path)
{
    velo_world_effect_t e;
    TEST_ASSERT_TRUE(velo_world_effect_at(w, i, &e));
    TEST_ASSERT_EQUAL_INT(kind, e.kind);
    TEST_ASSERT_EQUAL_STRING(what, e.what);
    TEST_ASSERT_EQUAL_STRING(path, e.path);
    velo_world_effect_fini(&e);
}

/* A write lands in the overlay and a listen and a connect are refused, each
 * journaled once however often; a chdir is noted. */
static void
test_refusals_journal_once(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = velo_session_create_world(NULL, w);
    TEST_ASSERT_EQUAL_PTR(w, velo_session_world(s));
    TEST_ASSERT_NULL(velo_world_current());
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_PTR(w, velo_world_current());

    const char *text = "x";
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_file_write_file_at(NULL, "velo_w_a.txt", text, 1, 0644, true));
        TEST_ASSERT_EQUAL_INT(VELO_IPC_SIMULATED, velo_ipc_listen_tcp(0));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_SIMULATED,
        velo_ipc_listen_error(VELO_IPC_SIMULATED, VELO_ERROR_SOCKET_LISTEN));
    velo_connect_t *c = velo_connect_create_tcp("127.0.0.1", 9);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_SIMULATED, velo_connect_step(c));
    velo_connect_destroy(c);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(NULL, "."));

    TEST_ASSERT_EQUAL_size_t(4, velo_world_effect_count(w));
    expect_entry(w, 0, VELO_WORLD_FILE_WRITE, "", "velo_w_a.txt");
    expect_entry(w, 1, VELO_WORLD_REFUSED, "net", "listen :0");
    expect_entry(w, 2, VELO_WORLD_REFUSED, "net", "connect 127.0.0.1:9");
    velo_world_effect_t e;
    TEST_ASSERT_TRUE(velo_world_effect_at(w, 3, &e));
    TEST_ASSERT_EQUAL_INT(VELO_WORLD_CHDIR, e.kind);
    TEST_ASSERT_EQUAL_STRING("", e.what);
    velo_world_effect_fini(&e);
    TEST_ASSERT_FALSE(velo_world_effect_at(w, 4, &e));
    TEST_ASSERT_NULL(e.what);
    as_task_end(&t);

    /* Outside the World the write never happened, and goes through. */
    TEST_ASSERT_NULL(velo_world_current());
    velo_file_info_t info;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat_rooted("velo_w_a.txt", &info));
    TEST_ASSERT_FALSE(info.exists);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "velo_w_a.txt", text, 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "velo_w_a.txt"));
    velo_session_release(s);
    TEST_ASSERT_EQUAL_size_t(g_live_before + 1, velo_world_live());
    velo_world_release(w);
    TEST_ASSERT_EQUAL_size_t(g_live_before, velo_world_live());
}

/* Two chdirs leave one entry, the latest cwd; discard forgets, and a later
 * effect is refused but journaled nowhere. */
static void
test_chdir_coalesces_and_discard_forgets(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = velo_session_create_world(NULL, w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(NULL, ".."));
    char *first = velo_session_getcwd(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(NULL, "."));
    TEST_ASSERT_EQUAL_size_t(1, velo_world_effect_count(w));
    expect_entry(w, 0, VELO_WORLD_CHDIR, "", first);
    free(first);

    velo_world_discard(w);
    TEST_ASSERT_TRUE(velo_world_discarded(w));
    TEST_ASSERT_EQUAL_size_t(0, velo_world_effect_count(w));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_SIMULATED,
        velo_file_make_dir_at(NULL, "velo_w_after.d", false, 0755));
    TEST_ASSERT_EQUAL_size_t(0, velo_world_effect_count(w));
    velo_world_discard(w);
    as_task_end(&t);
    velo_session_release(s);
    velo_world_release(w);
    TEST_ASSERT_EQUAL_size_t(g_live_before, velo_world_live());
}

typedef struct {
    velo_error_code_t rc;
    bool in_world;
} offload_ctx_t;

static void
offload_body(velo_offload_job_t *job, void *ctx)
{
    (void)job;
    offload_ctx_t *c = ctx;
    c->in_world = velo_world_current() != NULL;
    c->rc = velo_file_write_file_at(NULL, "velo_w_off.txt", "o", 1, 0644, true);
}

/* A helper thread runs a job in its submitter's World, and a job submitted
 * outside one in none. */
static void
test_offload_runs_in_submitters_world(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = velo_session_create_world(NULL, w);
    as_task_t t;
    as_task_begin(&t, s);
    offload_ctx_t ctx = {0};
    velo_offload_job_t *job = velo_offload_submit(offload_body, &ctx, NULL);
    TEST_ASSERT_NOT_NULL(job);
    velo_offload_wait(job);
    velo_offload_release(job);
    as_task_end(&t);
    TEST_ASSERT_TRUE(ctx.in_world);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, ctx.rc);
    expect_entry(w, 0, VELO_WORLD_FILE_WRITE, "", "velo_w_off.txt");

    offload_ctx_t out = {0};
    job = velo_offload_submit(offload_body, &out, NULL);
    TEST_ASSERT_NOT_NULL(job);
    velo_offload_wait(job);
    velo_offload_release(job);
    TEST_ASSERT_FALSE(out.in_world);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, out.rc);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "velo_w_off.txt"));
    velo_session_release(s);
    velo_world_release(w);
}

/* The World outlives its maker while a task's binding (and a child's copy)
 * holds its session, and goes with the last one: a task torn down releases
 * its table, the binding with it. */
static void
test_world_lives_with_its_last_binding(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = velo_session_create_world(NULL, w);
    velo_world_release(w);
    as_task_t t;
    as_task_begin(&t, s);
    velo_session_release(s);
    velo_task_header_t child;
    velo_task_header_init(&child, 'c', noop_run);
    TEST_ASSERT_EQUAL_PTR(w, velo_session_world(velo_task_session(&child)));
    as_task_end(&t);
    TEST_ASSERT_EQUAL_size_t(g_live_before + 1, velo_world_live());
    velo_task_stdio_release(&child);
    TEST_ASSERT_EQUAL_size_t(g_live_before, velo_world_live());
}

typedef struct {
    velo_session_t *session;
    velo_world_t *world;
    int index;
    atomic_bool *stop;
    atomic_int *bad;
} stress_arg_t;

/* Refuses its own four listens, many times over, as a task in the World. */
static void *
refuser_main(void *p)
{
    stress_arg_t *a = p;
    as_task_t t;
    memset(&t, 0, sizeof t);
    velo_task_header_init(&t.hdr, 'w', noop_run);
    if (!velo_task_session_set(&t.hdr, a->session)) {
        atomic_fetch_add(a->bad, 1);
        return NULL;
    }
    t.prev = velo_task_running_swap(&t.hdr);
    for (int round = 0; round < 200; round++) {
        char name[64];
        snprintf(name, sizeof name, "velo_w_t%d_%d", a->index, round % 4);
        int fd = velo_ipc_listen_tcp_host(name, 0);
        if (fd != VELO_IPC_SIMULATED) {
            atomic_fetch_add(a->bad, 1);
            if (fd >= 0) {
                velo_ipc_close(fd);
            }
        }
    }
    (void)velo_task_running_swap(t.prev);
    velo_task_stdio_release(&t.hdr);
    return NULL;
}

/* Reads the journal while it grows: every entry it can see is whole. */
static void *
reader_main(void *p)
{
    stress_arg_t *a = p;
    while (!atomic_load(a->stop)) {
        size_t n = velo_world_effect_count(a->world);
        for (size_t i = 0; i < n; i++) {
            velo_world_effect_t e;
            if (velo_world_effect_at(a->world, i, &e) &&
                (e.kind != VELO_WORLD_REFUSED || strcmp(e.what, "net") != 0 ||
                 strncmp(e.path, "listen velo_w_t", 15) != 0)) {
                atomic_fetch_add(a->bad, 1);
            }
            velo_world_effect_fini(&e);
        }
    }
    return NULL;
}

/* Four refusing threads, a reader; then the journal holds each name once. */
static void
test_threads_refuse_into_one_world(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = velo_session_create_world(NULL, w);
    atomic_bool stop;
    atomic_int bad;
    atomic_init(&stop, false);
    atomic_init(&bad, 0);
    stress_arg_t args[5];
    velo_thread_t th[5];
    for (int i = 0; i < 5; i++) {
        args[i] = (stress_arg_t){s, w, i, &stop, &bad};
    }
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&th[4], reader_main, &args[4]));
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[i], refuser_main, &args[i]));
    }
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    atomic_store(&stop, true);
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[4]));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&bad));
    TEST_ASSERT_EQUAL_size_t(16, velo_world_effect_count(w));

    /* A discard racing refusals leaves a consistent, smaller journal. */
    atomic_store(&stop, false);
    for (int i = 0; i < 4; i++) {
        args[i].index = i + 10;
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[i], refuser_main, &args[i]));
    }
    velo_world_discard(w);
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&bad));
    TEST_ASSERT_EQUAL_size_t(0, velo_world_effect_count(w));
    velo_session_release(s);
    velo_world_release(w);
    TEST_ASSERT_EQUAL_size_t(g_live_before, velo_world_live());
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_refusals_journal_once);
    RUN_TEST(test_chdir_coalesces_and_discard_forgets);
    RUN_TEST(test_offload_runs_in_submitters_world);
    RUN_TEST(test_world_lives_with_its_last_binding);
    RUN_TEST(test_threads_refuse_into_one_world);
    return UNITY_END();
}
