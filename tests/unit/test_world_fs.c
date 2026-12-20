/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_world_fs.c
 * @brief A World's copy-on-write file overlay (velo/core/world_internal.h):
 *        the first write copies a file up and the lower one never changes;
 *        reads, stat and listings see the overlay; removes are whiteouts;
 *        exclusive and read-write opens keep their rules; the upper
 *        directory goes with a discard and with the World's last reference;
 *        an offload job reads its submitter's overlay; and four threads
 *        writing their own files into one World while a fifth lists them
 *        stay consistent (the TSan pin). Every check is made against the
 *        REAL directory too.
 */

#include <limits.h> /* PATH_MAX */
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h> /* symlink */
#endif

#include "velo/core/thread.h"
#include "velo/file.h"
#include "velo/offload.h"
#include "velo/session.h"
#include "velo/task.h"
#include "velo/task_stdio.h"
#include "velo/timer.h"
#include "velo/types.h"
#include "velo/world.h"

#include "unity.h"

static char g_base[VELO_FILE_PATH_MAX];

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* Runs as a task bound to @p session. */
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

/* @p rel under the test's base directory, absolute. */
static void
at(char *out, size_t cap, const char *rel)
{
    snprintf(out, cap, "%s/%s", g_base, rel);
}

static void
put(const char *rel, const char *text)
{
    char p[VELO_FILE_PATH_MAX];
    at(p, sizeof p, rel);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, p, text, strlen(text), 0644, false));
}

/* The content of @p path (relative to the session or absolute), or NULL
 * when it cannot be read; malloc'd. */
static char *
slurp(const char *path)
{
    velo_file_reader_t r;
    if (velo_file_reader_open(&r, path) != VELO_SUCCESS) {
        return NULL;
    }
    velo_file_step_t step;
    do {
        step = velo_file_read_step(&r);
    } while (step == VELO_FILE_WOULDBLOCK);
    char *out = NULL;
    if (step == VELO_FILE_DONE) {
        out = malloc(r.len + 1);
        if (out != NULL) {
            memcpy(out, r.buf, r.len);
            out[r.len] = '\0';
        }
    }
    velo_file_reader_close(&r);
    return out;
}

static void
expect_text(const char *path, const char *want)
{
    char *got = slurp(path);
    if (want == NULL) {
        TEST_ASSERT_NULL(got);
        return;
    }
    TEST_ASSERT_NOT_NULL(got);
    TEST_ASSERT_EQUAL_STRING(want, got);
    free(got);
}

static bool
exists(const char *path)
{
    velo_file_info_t info;
    (void)velo_file_stat_rooted(path, &info);
    return info.exists;
}

static void
tree_remove(const char *path)
{
    velo_dir_listing_t list;
    if (velo_file_readdir_rooted(path, &list) == VELO_SUCCESS) {
        for (size_t i = 0; i < list.count; i++) {
            char child[VELO_FILE_PATH_MAX];
            snprintf(child, sizeof child, "%s/%s", path, list.entries[i].name);
            tree_remove(child);
        }
        velo_file_dir_listing_free(&list);
        (void)velo_file_remove_dir_at(NULL, path);
    } else {
        (void)velo_file_remove_file_at(NULL, path);
    }
}

/* A World session rooted at the test's base directory. */
static velo_session_t *
world_session(velo_world_t *w)
{
    velo_session_t *at_base = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(at_base);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(at_base, g_base));
    velo_session_t *s = velo_session_create_world(at_base, w);
    velo_session_release(at_base);
    TEST_ASSERT_NOT_NULL(s);
    return s;
}

void
setUp(void)
{
    char *cwd = velo_session_getcwd(velo_session_default());
    TEST_ASSERT_NOT_NULL(cwd);
    snprintf(g_base, sizeof g_base, "%s/velo_world_fs_test_%llu", cwd,
             (unsigned long long)velo_clock_now_ns());
    free(cwd);
    for (char *c = g_base; *c != '\0'; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, g_base, true, 0755));
    /* Upper directories land in the test's own temporary directory. */
    char tmp[VELO_FILE_PATH_MAX];
    at(tmp, sizeof tmp, "tmp");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, tmp, true, 0755));
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, _putenv_s("TMP", tmp));
#else
    TEST_ASSERT_EQUAL_INT(0, setenv("TMPDIR", tmp, 1));
#endif
}

/* How many upper directories are in the test's temporary directory. */
static size_t
uppers(void)
{
    char tmp[VELO_FILE_PATH_MAX];
    at(tmp, sizeof tmp, "tmp");
    velo_dir_listing_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(tmp, &list));
    size_t n = list.count;
    velo_file_dir_listing_free(&list);
    return n;
}

void
tearDown(void)
{
    main_running_restore();
    tree_remove(g_base);
}

/* A write copies up: the World reads its copy, the lower file is as it was;
 * a new file and a whiteout are the World's alone. */
static void
test_copy_up_and_whiteout(void)
{
    put("a.txt", "lower-a");
    put("b.txt", "lower-b");
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_append_file_at(NULL, "a.txt", "+w", 2));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "n.txt", "new", 3, 0644, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "b.txt"));
    expect_text("a.txt", "lower-a+w");
    expect_text("n.txt", "new");
    expect_text("b.txt", NULL);
    TEST_ASSERT_FALSE(exists("b.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_remove_file_at(NULL, "b.txt"));
    velo_dir_listing_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(".", &list));
    TEST_ASSERT_EQUAL_size_t(3, list.count); /* a.txt n.txt tmp */
    velo_file_dir_listing_free(&list);
    as_task_end(&t);

    char p[VELO_FILE_PATH_MAX];
    at(p, sizeof p, "a.txt");
    expect_text(p, "lower-a");
    at(p, sizeof p, "b.txt");
    expect_text(p, "lower-b");
    at(p, sizeof p, "n.txt");
    TEST_ASSERT_FALSE(exists(p));

    TEST_ASSERT_EQUAL_size_t(3, velo_world_effect_count(w));
    velo_world_effect_t e;
    TEST_ASSERT_TRUE(velo_world_effect_at(w, 0, &e));
    TEST_ASSERT_EQUAL_INT(VELO_WORLD_FILE_WRITE, e.kind);
    TEST_ASSERT_EQUAL_STRING("a.txt", e.path);
    TEST_ASSERT_EQUAL_INT64(9, e.size);
    velo_world_effect_fini(&e);
    TEST_ASSERT_TRUE(velo_world_effect_at(w, 2, &e));
    TEST_ASSERT_EQUAL_INT(VELO_WORLD_FILE_REMOVE, e.kind);
    velo_world_effect_fini(&e);
    velo_session_release(s);
    velo_world_release(w);
}

/* Exclusive create sees the World's view; a read-write open of a lower file
 * copies its bytes up first; an absolute path is overlaid as well. */
static void
test_open_modes_and_absolute(void)
{
    put("x.txt", "0123456789");
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    velo_file_writer_t wr;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_EXISTS,
                          velo_file_writer_open_mode(
                              &wr, "x.txt", VELO_FILE_WRITE_EXCLUSIVE, 0644));
    int fd = -1;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_open_read_write(
                          "x.txt", false, VELO_FILE_WRITE_TRUNCATE, 0644, &fd));
    TEST_ASSERT_EQUAL_INT(0, velo_file_fd_write_at(fd, 2, "AB", 2));
    velo_file_fd_close(fd);
    expect_text("x.txt", "01AB456789");
    char p[VELO_FILE_PATH_MAX];
    at(p, sizeof p, "abs.txt");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_write_file_at(NULL, p, "abs", 3, 0644, false));
    expect_text("abs.txt", "abs");
    as_task_end(&t);
    TEST_ASSERT_FALSE(exists(p));
    at(p, sizeof p, "x.txt");
    expect_text(p, "0123456789");
    velo_session_release(s);
    velo_world_release(w);
}

/* The upper directory: made on the first write beneath the temporary
 * directory, gone after a discard (whose later writes are refused), and
 * gone with the last reference of a World never discarded. */
static void
test_upper_goes_with_discard_and_release(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "d/e", true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "d/e/f.txt", "f", 1, 0644, false));
    TEST_ASSERT_EQUAL_size_t(1, uppers());
    velo_world_discard(w);
    TEST_ASSERT_EQUAL_size_t(0, uppers());
    TEST_ASSERT_FALSE(exists("d"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_SIMULATED,
        velo_file_write_file_at(NULL, "g.txt", "g", 1, 0644, false));
    as_task_end(&t);
    velo_session_release(s);
    velo_world_release(w);

    size_t before = velo_world_live();
    velo_world_t *w2 = velo_world_create();
    velo_session_t *s2 = world_session(w2);
    as_task_begin(&t, s2);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "k.txt", "k", 1, 0644, false));
    as_task_end(&t);
    TEST_ASSERT_EQUAL_size_t(1, uppers());
    velo_session_release(s2);
    velo_world_release(w2);
    TEST_ASSERT_EQUAL_size_t(before, velo_world_live());
    TEST_ASSERT_EQUAL_size_t(0, uppers());
    char p[VELO_FILE_PATH_MAX];
    at(p, sizeof p, "k.txt");
    TEST_ASSERT_FALSE(exists(p));
}

typedef struct {
    char *text;
} read_ctx_t;

static void
read_body(velo_offload_job_t *job, void *ctx)
{
    (void)job;
    ((read_ctx_t *)ctx)->text = slurp("o.txt");
}

/* An offload helper reads through its submitter's overlay. */
static void
test_offload_reads_the_overlay(void)
{
    put("o.txt", "lower");
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "o.txt", "upper", 5, 0644, false));
    read_ctx_t ctx = {0};
    velo_offload_job_t *job = velo_offload_submit(read_body, &ctx, NULL);
    TEST_ASSERT_NOT_NULL(job);
    velo_offload_wait(job);
    velo_offload_release(job);
    as_task_end(&t);
    TEST_ASSERT_EQUAL_STRING("upper", ctx.text);
    free(ctx.text);
    velo_session_release(s);
    velo_world_release(w);
}

typedef struct {
    velo_session_t *session;
    int index;
    atomic_bool *stop;
    atomic_int *bad;
} stress_arg_t;

static void *
writer_main(void *p)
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
    for (int round = 0; round < 50; round++) {
        char name[64];
        char text[64];
        snprintf(name, sizeof name, "t%d_%d.txt", a->index, round % 5);
        snprintf(text, sizeof text, "%d:%d", a->index, round);
        if (velo_file_write_file_at(NULL, name, text, strlen(text), 0644,
                                    false) != VELO_SUCCESS) {
            atomic_fetch_add(a->bad, 1);
            continue;
        }
        char *got = slurp(name);
        if (got == NULL || strcmp(got, text) != 0) {
            atomic_fetch_add(a->bad, 1);
        }
        free(got);
    }
    (void)velo_task_running_swap(t.prev);
    velo_task_stdio_release(&t.hdr);
    return NULL;
}

static void *
lister_main(void *p)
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
    while (!atomic_load(a->stop)) {
        velo_dir_listing_t list;
        if (velo_file_readdir_rooted(".", &list) != VELO_SUCCESS ||
            list.count > 21) {
            atomic_fetch_add(a->bad, 1);
        }
        velo_file_dir_listing_free(&list);
    }
    (void)velo_task_running_swap(t.prev);
    velo_task_stdio_release(&t.hdr);
    return NULL;
}

/* Four writers on their own names and a lister share one World. */
static void
test_threads_write_one_world(void)
{
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    atomic_bool stop;
    atomic_int bad;
    atomic_init(&stop, false);
    atomic_init(&bad, 0);
    stress_arg_t args[5];
    velo_thread_t th[5];
    for (int i = 0; i < 5; i++) {
        args[i] = (stress_arg_t){s, i, &stop, &bad};
    }
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&th[4], lister_main, &args[4]));
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&th[i], writer_main, &args[i]));
    }
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    atomic_store(&stop, true);
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[4]));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&bad));
    TEST_ASSERT_EQUAL_size_t(20, velo_world_effect_count(w));
    velo_dir_listing_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_readdir_rooted(g_base, &list));
    TEST_ASSERT_EQUAL_size_t(1, list.count); /* tmp alone */
    velo_file_dir_listing_free(&list);
    velo_session_release(s);
    velo_world_release(w);
}

/* A call made twice, in a World and then on the real files, must answer
 * alike. */
typedef velo_error_code_t (*probe_fn)(void);

static void
same_answer(const char *what, probe_fn fn)
{
    /* The World first: it leaves the real tree as it was for the real run. */
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    velo_error_code_t in_world = fn();
    as_task_end(&t);
    velo_session_release(s);
    velo_world_release(w);
    velo_session_t *plain = velo_session_create(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(plain, g_base));
    as_task_begin(&t, plain);
    velo_error_code_t real = fn();
    as_task_end(&t);
    velo_session_release(plain);
    TEST_ASSERT_EQUAL_INT_MESSAGE(real, in_world, what);
}

static velo_error_code_t
probe_read_empty(void)
{
    velo_file_reader_t r;
    velo_error_code_t rc = velo_file_reader_open(&r, "");
    if (rc == VELO_SUCCESS) {
        velo_file_reader_close(&r);
    }
    return rc;
}

static velo_error_code_t
probe_rmdir_empty(void)
{
    return velo_file_remove_dir_at(NULL, "");
}

static velo_error_code_t
probe_rmdir_dot(void)
{
    return velo_file_remove_dir_at(NULL, "pd/e/.");
}

static velo_error_code_t
probe_rm_file_slash(void)
{
    return velo_file_remove_file_at(NULL, "pd/f/");
}

static velo_error_code_t
probe_read_beneath_file(void)
{
    velo_file_reader_t r;
    velo_error_code_t rc = velo_file_reader_open(&r, "pd/f/x");
    if (rc == VELO_SUCCESS) {
        velo_file_reader_close(&r);
    }
    return rc;
}

static velo_error_code_t
probe_mkdir_dot(void)
{
    return velo_file_make_dir_at(NULL, "pd/e/..", false, 0755);
}

static velo_error_code_t
probe_long_name(void)
{
    char p[VELO_FILE_PATH_MAX + 8];
    memset(p, 'a', sizeof p - 1);
    p[sizeof p - 1] = '\0';
    return velo_file_write_file_at(NULL, p, "x", 1, 0644, false);
}

#if !defined(_WIN32)
static velo_error_code_t
probe_rm_dangling(void)
{
    return velo_file_remove_file_at(NULL, "pd/dangling");
}

static velo_error_code_t
probe_rm_dir_link(void)
{
    return velo_file_remove_dir_at(NULL, "pd/dirlink");
}

static velo_error_code_t
probe_rm_dir_link_slash(void)
{
    return velo_file_remove_file_at(NULL, "pd/dirlink/");
}

static velo_error_code_t
probe_excl_dangling(void)
{
    velo_file_writer_t wr;
    velo_error_code_t rc = velo_file_writer_open_mode(
        &wr, "pd/dangling", VELO_FILE_WRITE_EXCLUSIVE, 0644);
    if (rc == VELO_SUCCESS) {
        velo_file_writer_close(&wr);
    }
    return rc;
}
#endif

/* The real entries' answers for odd texts, links and lower failures; the
 * World refuses a write to a device. */
static void
test_answers_match_the_real_calls(void)
{
    char p[VELO_FILE_PATH_MAX];
    at(p, sizeof p, "pd/e");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, p, true, 0755));
    put("pd/f", "f");
    same_answer("read \"\"", probe_read_empty);
    same_answer("remove_dir \"\"", probe_rmdir_empty);
    same_answer("remove_dir pd/e/.", probe_rmdir_dot);
    same_answer("remove_file pd/f/", probe_rm_file_slash);
    same_answer("read pd/f/x", probe_read_beneath_file);
    same_answer("make_dir pd/e/..", probe_mkdir_dot);
    same_answer("write a long name", probe_long_name);
#if !defined(_WIN32)
    char link[VELO_FILE_PATH_MAX];
    at(link, sizeof link, "pd/dangling");
    TEST_ASSERT_EQUAL_INT(0, symlink("nowhere", link));
    at(link, sizeof link, "pd/dirlink");
    TEST_ASSERT_EQUAL_INT(0, symlink(p, link));
    same_answer("exclusive create on a dangling link", probe_excl_dangling);
    same_answer("remove_dir of a link to a directory", probe_rm_dir_link);
    same_answer("remove_file of a link to a directory, a trailing slash",
                probe_rm_dir_link_slash);
    same_answer("remove_file of a dangling link", probe_rm_dangling);

    /* A device cannot be copied up: the World refuses the write. */
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_SIMULATED,
        velo_file_write_file_at(NULL, "/dev/null", "x", 1, 0644, false));
    as_task_end(&t);
    velo_world_effect_t e;
    TEST_ASSERT_TRUE(velo_world_effect_at(w, 0, &e));
    TEST_ASSERT_EQUAL_INT(VELO_WORLD_REFUSED, e.kind);
    TEST_ASSERT_EQUAL_STRING("write /dev/null", e.path);
    velo_world_effect_fini(&e);
    velo_session_release(s);
    velo_world_release(w);
#endif
}

/* A directory the World made renames onto an empty one and refuses a file
 * or a full one, as rename(2) does; make_dir(parents=True) journals each
 * directory by the name the program gave. */
static void
test_dir_rename_and_parents(void)
{
    put("plain.txt", "p");
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "m/n", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "empty", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "full/x", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_rename_at(NULL, "m", "plain.txt", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_EMPTY,
                          velo_file_rename_at(NULL, "m", "full", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_rename_at(NULL, "m", "m/n/in", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_rename_at(NULL, "m", "empty", NULL));
    TEST_ASSERT_TRUE(exists("empty/n"));
    TEST_ASSERT_FALSE(exists("m"));
    as_task_end(&t);
    velo_world_effect_t e;
    TEST_ASSERT_TRUE(velo_world_effect_at(w, 0, &e));
    TEST_ASSERT_EQUAL_INT(VELO_WORLD_DIR_MAKE, e.kind);
    TEST_ASSERT_EQUAL_STRING("m", e.path);
    velo_world_effect_fini(&e);
    TEST_ASSERT_TRUE(velo_world_effect_at(w, 1, &e));
    TEST_ASSERT_EQUAL_STRING("m/n", e.path);
    velo_world_effect_fini(&e);
    velo_session_release(s);
    velo_world_release(w);
}

#if !defined(_WIN32)
/* The overlay's key bound (world_fs.c KEY_MAX): half the host's path limit,
 * which is 1024 on macOS. */
#if defined(PATH_MAX) && PATH_MAX < VELO_FILE_PATH_MAX
#define WORLD_KEY_MAX (PATH_MAX / 2 - 64)
#else
#define WORLD_KEY_MAX (VELO_FILE_PATH_MAX / 2 - 64)
#endif

/* A directory rename whose moved keys would pass the overlay's key bound is
 * 1400 and moves nothing, so every upper path stays whole and removable.
 * The chain's own key fits the bound; moved beneath a pad as long, it does
 * not. POSIX only: its paths run far past Windows' MAX_PATH. */
static void
test_deep_rename_is_bounded(void)
{
    size_t base = strlen(g_base);
    TEST_ASSERT_TRUE_MESSAGE(base + 128 < WORLD_KEY_MAX,
                             "cwd too deep for the overlay key bound");
    size_t len = WORLD_KEY_MAX - base - 16;
    char chain[VELO_FILE_PATH_MAX / 2];
    size_t n = 0;
    chain[n++] = 'a';
    while (n + 51 < len) {
        chain[n++] = '/';
        memset(chain + n, 'd', 50);
        n += 50;
    }
    chain[n] = '\0';
    char file[sizeof chain + 8];
    snprintf(file, sizeof file, "%s/f.txt", chain);
    char pad[sizeof chain];
    memcpy(pad, chain, n + 1);
    pad[0] = 'p';
    velo_world_t *w = velo_world_create();
    velo_session_t *s = world_session(w);
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, chain, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_write_file_at(NULL, file, "f", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, pad, true, 0755));
    char dst[sizeof chain + 8];
    snprintf(dst, sizeof dst, "%s/a2", pad);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_rename_at(NULL, "a", dst, NULL));
    TEST_ASSERT_TRUE(exists(file));
    as_task_end(&t);
    velo_session_release(s);
    velo_world_release(w);
    TEST_ASSERT_EQUAL_size_t(0, uppers());
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_copy_up_and_whiteout);
    RUN_TEST(test_open_modes_and_absolute);
    RUN_TEST(test_upper_goes_with_discard_and_release);
    RUN_TEST(test_offload_reads_the_overlay);
    RUN_TEST(test_threads_write_one_world);
    RUN_TEST(test_answers_match_the_real_calls);
    RUN_TEST(test_dir_rename_and_parents);
#if !defined(_WIN32)
    RUN_TEST(test_deep_rename_is_bounded);
#endif
    return UNITY_END();
}
