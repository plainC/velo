/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_session.c
 * @brief Sessions (velo/session.h): a chdir moves only its session's relative
 *        paths, through every `velo_file_*` path entry; a spawned child
 *        inherits the binding and a Domain's nursery puts it back; an offload
 * job runs on its submitter's cwd; the process cwd never moves; under a root
 *        the view is clamped and an escape is refused; and four threads on
 *        two sessions (with a third chdir-ing) each land in their own
 *        directory while two more read the moving one (the TSan pin).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/stat.h> /* chmod */
#include <unistd.h>   /* geteuid */
#endif

#include "velo/core/thread.h"
#include "velo/file.h"
#include "velo/future.h"
#include "velo/mailbox.h"
#include "velo/nursery.h"
#include "velo/offload.h"
#include "velo/session.h"
#include "velo/task.h"
#include "velo/task_stdio.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

/* What a session's text joins with: Windows takes the full path's. */
#if defined(_WIN32)
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_base[VELO_FILE_PATH_MAX]; /* absolute; made per test */
static char g_proc_cwd[VELO_FILE_PATH_MAX / 2];

static void
abs_path(char *out, size_t cap, const char *rel)
{
    snprintf(out, cap, "%s" SEP "%s", g_base, rel);
}

static void
make_dir_abs(const char *rel)
{
    char p[VELO_FILE_PATH_MAX];
    abs_path(p, sizeof p, rel);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, p, true, 0755));
}

static bool
exists_abs(const char *rel)
{
    char p[VELO_FILE_PATH_MAX];
    abs_path(p, sizeof p, rel);
    velo_file_info_t info;
    (void)velo_file_stat(p, &info);
    return info.exists;
}

/* Runs as @p hdr: its table's session is what a path resolves against. */
typedef struct {
    velo_task_header_t hdr;
    velo_task_header_t *prev;
} as_task_t;

static velo_task_status_t
noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

/* The main thread's running task before a test made one: a failed assert
 * leaves its stack header installed, and tearDown puts this back. */
static velo_task_header_t *g_main_running;
static bool g_main_swapped;

static void
as_task_begin(as_task_t *t, velo_session_t *session)
{
    memset(t, 0, sizeof *t);
    velo_task_header_init(&t->hdr, 's', noop_run);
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

static void
write_rel(const char *rel, const char *text)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, rel, text, strlen(text), 0644, true));
}

static void
read_rel(const char *rel, const char *want)
{
    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, rel));
    velo_file_step_t step;
    do {
        step = velo_file_read_step(&r);
    } while (step == VELO_FILE_WOULDBLOCK);
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, step);
    TEST_ASSERT_EQUAL_size_t(strlen(want), r.len);
    TEST_ASSERT_EQUAL_MEMORY(want, r.buf, r.len);
    velo_file_reader_close(&r);
}

static void
remove_tree_abs(const char *rel)
{
    char p[VELO_FILE_PATH_MAX];
    abs_path(p, sizeof p, rel);
    velo_dir_listing_t list;
    if (velo_file_readdir_rooted(p, &list) == VELO_SUCCESS) {
        for (size_t i = 0; i < list.count; i++) {
            char child[VELO_FILE_PATH_MAX];
            snprintf(child, sizeof child, "%s/%s", rel, list.entries[i].name);
            remove_tree_abs(child);
        }
        velo_file_dir_listing_free(&list);
        (void)velo_file_remove_dir_at(NULL, p);
    } else {
        (void)velo_file_remove_file_at(NULL, p);
    }
}

void
setUp(void)
{
    char *cwd = velo_session_getcwd(velo_session_default());
    TEST_ASSERT_NOT_NULL(cwd);
    snprintf(g_proc_cwd, sizeof g_proc_cwd, "%s", cwd);
    free(cwd);
    snprintf(g_base, sizeof g_base, "%s" SEP "velo_session_test_%llu",
             g_proc_cwd, (unsigned long long)velo_clock_now_ns());
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, g_base, true, 0755));
}

void
tearDown(void)
{
    if (g_main_swapped) {
        (void)velo_task_running_swap(g_main_running);
        g_main_swapped = false;
    }
    (void)velo_file_set_root(NULL);
    velo_dir_listing_t list;
    if (velo_file_readdir_rooted(g_base, &list) == VELO_SUCCESS) {
        for (size_t i = 0; i < list.count; i++) {
            remove_tree_abs(list.entries[i].name);
        }
        velo_file_dir_listing_free(&list);
    }
    (void)velo_file_remove_dir_at(NULL, g_base);
}

/* A chdir'd session's relative paths land in its directory through every
 * entry point; the default session and the process cwd do not move. */
static void
test_chdir_moves_every_entry_point(void)
{
    make_dir_abs("d1");
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    char d1[VELO_FILE_PATH_MAX];
    abs_path(d1, sizeof d1, "d1");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, d1));
    char *text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_STRING(d1, text);
    free(text);

    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_PTR(s, velo_session_current());
    write_rel("a.txt", "alpha");
    read_rel("a.txt", "alpha");
    TEST_ASSERT_TRUE(exists_abs("d1/a.txt"));
    TEST_ASSERT_FALSE(exists_abs("a.txt"));

    velo_file_info_t info;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat_rooted("a.txt", &info));
    TEST_ASSERT_TRUE(info.is_file);
    velo_file_meta_t meta;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("a.txt", true, &meta));
    TEST_ASSERT_EQUAL_INT64(5, meta.size);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "sub", false, 0755));
    TEST_ASSERT_TRUE(exists_abs("d1/sub"));
    bool at_dst = true;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_copy_file_at(NULL, "a.txt", "sub/b.txt", &at_dst));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_rename_at(NULL, "sub/b.txt", "sub/c.txt", &at_dst));
    TEST_ASSERT_TRUE(exists_abs("d1/sub/c.txt"));
    velo_dir_listing_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted("sub", &list));
    TEST_ASSERT_EQUAL_size_t(1, list.count);
    TEST_ASSERT_EQUAL_STRING("c.txt", list.entries[0].name);
    velo_file_dir_listing_free(&list);
    int fd = -1;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_open_read_write("sub/c.txt", false,
                                                    VELO_FILE_WRITE_TRUNCATE,
                                                    0644, &fd));
    velo_file_fd_close(fd);
    char resolved[VELO_FILE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_root_resolve_path("sub", false, resolved, sizeof resolved));
    char want[VELO_FILE_PATH_MAX];
    abs_path(want, sizeof want, "d1" SEP "sub");
    TEST_ASSERT_EQUAL_STRING(want, resolved);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "sub/c.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, "sub"));

    /* A relative chdir, then the errors. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "e", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(NULL, "e"));
    write_rel("in_e.txt", "e");
    TEST_ASSERT_TRUE(exists_abs("d1/e/in_e.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(NULL, ".."));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_session_chdir(NULL, "missing"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_session_chdir(NULL, "a.txt"));
    text = velo_session_getcwd(NULL);
    TEST_ASSERT_EQUAL_STRING(d1, text);
    free(text);
    as_task_end(&t);

    /* Outside the binding: the default session, the process cwd. */
    TEST_ASSERT_EQUAL_PTR(velo_session_default(), velo_session_current());
    text = velo_session_getcwd(NULL);
    TEST_ASSERT_EQUAL_STRING(g_proc_cwd, text);
    free(text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat_rooted("a.txt", &info));
    TEST_ASSERT_FALSE(info.exists);
    velo_session_release(s);
}

#if !defined(_WIN32)
/* gitea #2203: a short relative chdir from a cwd near the path limit is
 * judged by where it goes, not by the length of its spelling: `../../..`
 * from a cwd whose text plus the name would pass the limit still moves. */
static void
test_chdir_up_from_a_long_cwd(void)
{
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, g_base));
    as_task_t t;
    as_task_begin(&t, s);
    char seg[128];
    size_t takes[64];
    size_t depth = 0;
    for (;; depth++) {
        char *cwd = velo_session_getcwd(s);
        size_t len = strlen(cwd);
        free(cwd);
        size_t room = VELO_FILE_PATH_MAX - len - 2;
        if (room < 8) {
            break;
        }
        size_t take = room > 100 ? 100 : room;
        if (depth >= 3 && room <= 100) {
            take = room;
        }
        memset(seg, 'x', take);
        seg[take] = '\0';
        takes[depth] = take;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_file_make_dir_at(NULL, seg, false, 0755));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, seg));
        if (take == room) {
            depth++;
            break;
        }
    }
    TEST_ASSERT_TRUE(depth >= 3);
    char *deep = velo_session_getcwd(s);
    size_t deep_len = strlen(deep);
    free(deep);
    TEST_ASSERT_TRUE(deep_len + strlen("../../..") + 2 > VELO_FILE_PATH_MAX);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, "../../.."));
    char *up = velo_session_getcwd(s);
    TEST_ASSERT_TRUE(strlen(up) < deep_len);
    free(up);
    /* Take the chain down again, deepest first, by short relative names. */
    size_t level = depth - 3;
    for (size_t i = depth; i-- > 0;) {
        if (i < level) {
            TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, ".."));
            level--;
        }
        char rel[VELO_FILE_PATH_MAX];
        size_t n = 0;
        for (size_t k = level; k <= i; k++) {
            memset(rel + n, 'x', takes[k]);
            n += takes[k];
            rel[n++] = k < i ? '/' : '\0';
        }
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, rel));
    }
    as_task_end(&t);
    velo_session_release(s);
}
#endif

/* A child made while its spawner runs copies the binding; one made outside
 * does not; a Domain's binding is put back when it closes. */
static void
test_inherit_and_domain_restore(void)
{
    make_dir_abs("p");
    make_dir_abs("q");
    char p[VELO_FILE_PATH_MAX];
    char q[VELO_FILE_PATH_MAX];
    abs_path(p, sizeof p, "p");
    abs_path(q, sizeof q, "q");
    velo_session_t *sp = velo_session_create(NULL);
    velo_session_t *sq = velo_session_create(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(sp, p));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(sq, q));

    velo_task_header_t sibling;
    velo_task_header_init(&sibling, 's', noop_run);
    TEST_ASSERT_NULL(velo_task_session(&sibling));

    as_task_t owner;
    as_task_begin(&owner, sp);
    velo_task_header_t child;
    velo_task_header_init(&child, 's', noop_run);
    TEST_ASSERT_EQUAL_PTR(sp, velo_task_session(&child));

    /* What a Domain's open and close do to its owner (velo_nursery_set_
     * session and velo_nursery_fini; the Domain pins are the lang cases). */
    velo_session_t *saved = velo_session_retain(velo_task_session(&owner.hdr));
    TEST_ASSERT_TRUE(velo_task_session_set(&owner.hdr, sq));
    TEST_ASSERT_EQUAL_PTR(sq, velo_task_session(&owner.hdr));
    velo_task_header_t inner;
    velo_task_header_init(&inner, 's', noop_run);
    TEST_ASSERT_EQUAL_PTR(sq, velo_task_session(&inner));
    write_rel("x.txt", "q");
    TEST_ASSERT_TRUE(exists_abs("q/x.txt"));
    velo_task_session_restore(&owner.hdr, saved);
    velo_session_release(saved);
    TEST_ASSERT_EQUAL_PTR(sp, velo_task_session(&owner.hdr));
    write_rel("x.txt", "p");
    TEST_ASSERT_TRUE(exists_abs("p/x.txt"));

    /* The children keep their own references past the scope. */
    velo_session_release(sq);
    read_rel("x.txt", "p");
    as_task_end(&owner);
    TEST_ASSERT_EQUAL_PTR(sq, velo_task_session(&inner));
    velo_task_stdio_release(&inner);
    velo_task_stdio_release(&child);
    velo_task_stdio_release(&sibling);
    velo_session_release(sp);
}

/* A messaging-tier owner, as a Domain's is: velo_nursery_init needs its
 * mailbox and registers it. */
typedef struct {
    velo_messaging_task_header_t hdr;
    velo_task_header_t *prev;
} owner_task_t;

static void
owner_begin(owner_task_t *o, velo_session_t *session)
{
    memset(o, 0, sizeof *o);
    velo_messaging_task_header_init(&o->hdr, 'o', noop_run);
    TEST_ASSERT_TRUE(velo_task_session_set(&o->hdr.base, session));
    o->prev = velo_task_running_swap(&o->hdr.base);
    if (!g_main_swapped) {
        g_main_running = o->prev;
        g_main_swapped = true;
    }
}

static void
owner_end(owner_task_t *o)
{
    (void)velo_task_running_swap(o->prev);
    if (o->prev == g_main_running) {
        g_main_swapped = false;
    }
    velo_task_stdio_release(&o->hdr.base);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&o->hdr.base);
    velo_task_mailbox_drain(mbox);
    velo_task_mailbox_destroy(mbox);
}

/* velo_nursery_set_session binds for the scope; velo_nursery_fini, and the
 * teardown sweep, put back the binding it replaced, nested scopes in order,
 * and an owner that started with no table ends with none. */
static void
test_nursery_binds_and_restores(void)
{
    velo_session_t *s1 = velo_session_create(NULL);
    velo_session_t *s2 = velo_session_create(NULL);
    owner_task_t o;
    owner_begin(&o, NULL);
    TEST_ASSERT_NULL(o.hdr.base.stdio);
    velo_nursery_t n1;
    velo_nursery_t n2;
    velo_nursery_init(&n1, &o.hdr.base);
    TEST_ASSERT_TRUE(velo_nursery_set_session(&n1, s1));
    TEST_ASSERT_EQUAL_PTR(s1, velo_task_session(&o.hdr.base));
    velo_nursery_init(&n2, &o.hdr.base);
    TEST_ASSERT_TRUE(velo_nursery_set_session(&n2, s2));
    TEST_ASSERT_EQUAL_PTR(s2, velo_session_current());
    velo_nursery_fini(&n2);
    TEST_ASSERT_EQUAL_PTR(s1, velo_task_session(&o.hdr.base));
    velo_nursery_fini(&n1);
    TEST_ASSERT_NULL(velo_task_session(&o.hdr.base));
    TEST_ASSERT_NULL(o.hdr.base.stdio);

    /* The teardown sweep closes what is still open, innermost first. */
    TEST_ASSERT_TRUE(velo_task_session_set(&o.hdr.base, s1));
    velo_nursery_init(&n1, &o.hdr.base);
    TEST_ASSERT_TRUE(velo_nursery_set_session(&n1, s2));
    velo_nursery_init(&n2, &o.hdr.base);
    TEST_ASSERT_TRUE(velo_nursery_set_session(&n2, NULL));
    TEST_ASSERT_EQUAL_PTR(velo_session_default(), velo_session_current());
    velo_nursery_teardown_scopes(&o.hdr.base);
    TEST_ASSERT_EQUAL_PTR(s1, velo_task_session(&o.hdr.base));
    owner_end(&o);
    velo_session_release(s1);
    velo_session_release(s2);
}

typedef struct {
    velo_file_info_t info;
} offload_ctx_t;

static void
offload_body(velo_offload_job_t *job, void *ctx)
{
    (void)job;
    offload_ctx_t *c = ctx;
    (void)velo_file_stat_rooted("o.txt", &c->info);
}

/* A helper thread runs a job on the submitter's record, not its own. */
static void
test_offload_runs_on_submitter_cwd(void)
{
    make_dir_abs("o");
    char o[VELO_FILE_PATH_MAX];
    abs_path(o, sizeof o, "o");
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, o));
    as_task_t t;
    as_task_begin(&t, s);
    write_rel("o.txt", "o");
    offload_ctx_t ctx = {0};
    velo_offload_job_t *job = velo_offload_submit(offload_body, &ctx, NULL);
    TEST_ASSERT_NOT_NULL(job);
    /* A chdir after the submit does not redirect the job. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, g_base));
    velo_offload_wait(job);
    velo_offload_release(job);
    TEST_ASSERT_TRUE(ctx.info.is_file);
    as_task_end(&t);
    velo_session_release(s);
}

/* Under a root the view is root-relative, `..` above it and an absolute
 * argument are refused, and getcwd prints the root as `/`. */
static void
test_rooted_view(void)
{
    make_dir_abs("r/s/t");
    char outside[VELO_FILE_PATH_MAX];
    abs_path(outside, sizeof outside, "outside.txt");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_write_file_at(
                                            NULL, outside, "o", 1, 0644, true));
    char r[VELO_FILE_PATH_MAX];
    abs_path(r, sizeof r, "r");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(r));
    velo_session_t *s = velo_session_create(NULL);
    char *text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_STRING("/", text);
    free(text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, "s/t"));
    text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_STRING("/s/t", text);
    free(text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, ".."));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_session_chdir(s, "../.."));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_session_chdir(s, g_base));
    as_task_t t;
    as_task_begin(&t, s);
    write_rel("in_s.txt", "s");
    TEST_ASSERT_TRUE(exists_abs("r/s/in_s.txt"));
    velo_file_info_t info;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat_rooted("../s/in_s.txt", &info));
    TEST_ASSERT_TRUE(info.exists); /* up and back down: inside */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat_rooted("../../outside.txt", &info));
    TEST_ASSERT_FALSE(info.exists); /* above the root: absent, never out */
    as_task_end(&t);
    /* The root cleared: the session's rooted record reads as the process
     * cwd, and a relative chdir moves from there. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(NULL));
    char *gone = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_STRING(g_proc_cwd, gone);
    free(gone);
    char rel[VELO_FILE_PATH_MAX];
    snprintf(rel, sizeof rel, "%s" SEP "r", g_base + strlen(g_proc_cwd) + 1);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, rel));
    text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_STRING(r, text);
    free(text);
    velo_session_release(s);
}

#if !defined(_WIN32)
/* Under a root `chdir` joins lexically, so a chain of more than 128 levels
 * is refused instead of landing in a shorter directory. Not on Windows: the
 * file layer uses no long paths, so a 260-byte tree cannot be made there. */
static void
test_rooted_chdir_through_a_deep_chain(void)
{
    enum { LEVELS = 130 };
    char chain[2 * LEVELS + 1];
    for (size_t i = 0; i < LEVELS; i++) {
        chain[2 * i] = 'd';
        chain[2 * i + 1] = '/';
    }
    chain[2 * LEVELS - 1] = '\0';
    char under[2 * LEVELS + 8];
    snprintf(under, sizeof under, "r/%s", chain);
    make_dir_abs(under);
    char r[VELO_FILE_PATH_MAX];
    abs_path(r, sizeof r, "r");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(r));
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    velo_error_code_t rc = velo_session_chdir(s, chain);
    char *text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(NULL));
    velo_session_release(s);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN, rc);
    TEST_ASSERT_EQUAL_STRING("/", text);
    free(text);
    for (size_t k = LEVELS; k > 0; k--) {
        chain[2 * k - 1] = '\0';
        snprintf(under, sizeof under, "r/%s", chain);
        char p[VELO_FILE_PATH_MAX];
        abs_path(p, sizeof p, under);
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, p));
    }
}

/* A directory nobody may search is refused under a root too, and one that
 * may be searched but not read (mode 0111) is entered, as POSIX cd does. */
static void
test_rooted_chdir_follows_search_permission(void)
{
    if (geteuid() == 0) {
        TEST_IGNORE_MESSAGE("root may search any directory");
    }
    make_dir_abs("r/shut");
    make_dir_abs("r/exec_only");
    char shut[VELO_FILE_PATH_MAX];
    char exec_only[VELO_FILE_PATH_MAX];
    char r[VELO_FILE_PATH_MAX];
    abs_path(shut, sizeof shut, "r/shut");
    abs_path(exec_only, sizeof exec_only, "r/exec_only");
    abs_path(r, sizeof r, "r");
    TEST_ASSERT_EQUAL_INT(0, chmod(shut, 0600));
    TEST_ASSERT_EQUAL_INT(0, chmod(exec_only, 0111));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(r));
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    velo_error_code_t closed = velo_session_chdir(s, "shut");
    velo_error_code_t open_only = velo_session_chdir(s, "exec_only");
    char *text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(NULL));
    velo_session_release(s);
    TEST_ASSERT_EQUAL_INT(0, chmod(shut, 0700));
    TEST_ASSERT_EQUAL_INT(0, chmod(exec_only, 0700));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_PERMISSION, closed);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, open_only);
    TEST_ASSERT_EQUAL_STRING("/exec_only", text);
    free(text);
    /* The unrooted twin: Linux was right already; the execute-only half is
     * the macOS pin for the O_SEARCH open. */
    s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_INT(0, chmod(shut, 0600));
    TEST_ASSERT_EQUAL_INT(0, chmod(exec_only, 0111));
    closed = velo_session_chdir(s, shut);
    open_only = velo_session_chdir(s, exec_only);
    TEST_ASSERT_EQUAL_INT(0, chmod(shut, 0700));
    TEST_ASSERT_EQUAL_INT(0, chmod(exec_only, 0700));
    velo_session_release(s);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_PERMISSION, closed);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, open_only);
}
#endif

/* ---- the TSan pin -------------------------------------------------------- */

#define STRESS_ROUNDS 2000

typedef struct {
    velo_session_t *session;
    const char *name; /* also the content each round writes and reads back */
    atomic_int *misplaced;
} stress_arg_t;

static void *
stress_main(void *arg)
{
    stress_arg_t *a = arg;
    as_task_t t;
    memset(&t, 0, sizeof t);
    velo_task_header_init(&t.hdr, 's', noop_run);
    (void)velo_task_session_set(&t.hdr, a->session);
    t.prev = velo_task_running_swap(&t.hdr);
    char file[64];
    snprintf(file, sizeof file, "f_%p.txt", (void *)a);
    for (int i = 0; i < STRESS_ROUNDS; i++) {
        if (velo_file_write_file_at(NULL, file, a->name, strlen(a->name), 0644,
                                    false) != VELO_SUCCESS) {
            atomic_fetch_add(a->misplaced, 1);
            continue;
        }
        velo_file_reader_t r;
        if (velo_file_reader_open(&r, file) != VELO_SUCCESS) {
            atomic_fetch_add(a->misplaced, 1);
            continue;
        }
        velo_file_step_t step;
        do {
            step = velo_file_read_step(&r);
        } while (step == VELO_FILE_WOULDBLOCK);
        if (step != VELO_FILE_DONE || r.len != strlen(a->name) ||
            memcmp(r.buf, a->name, r.len) != 0) {
            atomic_fetch_add(a->misplaced, 1);
        }
        velo_file_reader_close(&r);
    }
    (void)velo_task_running_swap(t.prev);
    velo_task_stdio_release(&t.hdr);
    return NULL;
}

typedef struct {
    velo_session_t *session;
    char dirs[2][VELO_FILE_PATH_MAX];
    atomic_bool stop;
    atomic_int bad; /* a read that named neither directory */
} mover_arg_t;

/* Reads the moving session while it moves: each read takes its record
 * through the lock the chdir swaps under. */
static void *
reader_main(void *arg)
{
    mover_arg_t *m = arg;
    while (!atomic_load(&m->stop)) {
        char *t = velo_session_getcwd(m->session);
        if (t == NULL ||
            (strcmp(t, m->dirs[0]) != 0 && strcmp(t, m->dirs[1]) != 0)) {
            atomic_fetch_add(&m->bad, 1);
        }
        free(t);
        velo_session_release(velo_session_create(m->session));
    }
    return NULL;
}

static void *
mover_main(void *arg)
{
    mover_arg_t *m = arg;
    for (int i = 0; !atomic_load(&m->stop); i++) {
        (void)velo_session_chdir(m->session, m->dirs[i & 1]);
    }
    return NULL;
}

/* Four threads, two each on two sessions in two directories, every open
 * landing in its own; a third session swaps its cwd throughout. */
static void
test_threads_on_two_sessions(void)
{
    make_dir_abs("ta");
    make_dir_abs("tb");
    char ta[VELO_FILE_PATH_MAX];
    char tb[VELO_FILE_PATH_MAX];
    abs_path(ta, sizeof ta, "ta");
    abs_path(tb, sizeof tb, "tb");
    velo_session_t *sa = velo_session_create(NULL);
    velo_session_t *sb = velo_session_create(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(sa, ta));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(sb, tb));

    mover_arg_t m;
    memset(&m, 0, sizeof m);
    m.session = velo_session_create(NULL);
    snprintf(m.dirs[0], sizeof m.dirs[0], "%s", ta);
    snprintf(m.dirs[1], sizeof m.dirs[1], "%s", tb);
    atomic_init(&m.stop, false);
    atomic_init(&m.bad, 0);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(m.session, ta));
    velo_thread_t mover;
    velo_thread_t readers[2];
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&mover, mover_main, &m));
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&readers[i], reader_main, &m));
    }

    atomic_int misplaced;
    atomic_init(&misplaced, 0);
    stress_arg_t args[4] = {
        {sa, "ta", &misplaced},
        {sa, "ta", &misplaced},
        {sb, "tb", &misplaced},
        {sb, "tb", &misplaced},
    };
    velo_thread_t th[4];
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&th[i], stress_main, &args[i]));
    }
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    atomic_store(&m.stop, true);
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&mover));
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&readers[i]));
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&m.bad));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&misplaced));

    /* Each directory holds exactly its own two threads' files. */
    velo_dir_listing_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(ta, &list));
    TEST_ASSERT_EQUAL_size_t(2, list.count);
    velo_file_dir_listing_free(&list);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(tb, &list));
    TEST_ASSERT_EQUAL_size_t(2, list.count);
    velo_file_dir_listing_free(&list);
    velo_session_release(m.session);
    velo_session_release(sa);
    velo_session_release(sb);
}

static void
test_join_clamped(void)
{
    char out[VELO_FILE_PATH_MAX];
    TEST_ASSERT_TRUE(
        velo_path_join_clamped("/a/b", "../../../c", out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("/c", out);
    TEST_ASSERT_TRUE(velo_path_join_clamped(".", "x/./y/..", out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("x", out);
    TEST_ASSERT_TRUE(velo_path_join_clamped(".", "..", out, sizeof out));
    TEST_ASSERT_EQUAL_STRING(".", out);
}

/* A join that cannot hold every segment says so instead of naming a
 * different directory: 130 segments overflow the 128-entry stack, and an
 * output buffer too small for the text is the same answer. */
static void
test_join_clamped_reports_a_cut(void)
{
    char deep[600];
    size_t n = 0;
    for (int i = 0; i < 130; i++) {
        deep[n++] = 'd';
        deep[n++] = '/';
    }
    deep[n] = '\0';
    char out[VELO_FILE_PATH_MAX];
    TEST_ASSERT_FALSE(velo_path_join_clamped(".", deep, out, sizeof out));
    TEST_ASSERT_FALSE(velo_path_join_clamped(deep, "x", out, sizeof out));
    char tiny[4];
    TEST_ASSERT_FALSE(velo_path_join_clamped("/abc", "def", tiny, sizeof tiny));
    TEST_ASSERT_TRUE(velo_path_join_clamped("/", "a", tiny, sizeof tiny));
    TEST_ASSERT_EQUAL_STRING("/a", tiny);
}

#if !defined(_WIN32)
/* A cwd more than 128 levels deep is entered in one chdir. Where the text is
 * read back from the descriptor (Linux) that is the directory; where it is
 * joined (the others) the join cannot hold it and the move is refused rather
 * than naming another directory. */
static void
test_chdir_through_a_deep_chain(void)
{
    enum { LEVELS = 130 };
    char chain[2 * LEVELS + 1];
    for (size_t i = 0; i < LEVELS; i++) {
        chain[2 * i] = 'd';
        chain[2 * i + 1] = '/';
    }
    chain[2 * LEVELS - 1] = '\0';
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, g_base));
    as_task_t t;
    as_task_begin(&t, s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, chain, true, 0755));
    velo_error_code_t rc = velo_session_chdir(s, chain);
#if defined(__linux__)
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    char *text = velo_session_getcwd(s);
    TEST_ASSERT_EQUAL_UINT(strlen(g_base) + 1 + (size_t)(2 * LEVELS) - 1,
                           strlen(text));
    free(text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_chdir(s, g_base));
#else
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN, rc);
#endif
    for (size_t k = LEVELS; k > 0; k--) {
        chain[2 * k - 1] = '\0';
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_file_remove_dir_at(NULL, chain));
    }
    as_task_end(&t);
    velo_session_release(s);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_join_clamped);
    RUN_TEST(test_join_clamped_reports_a_cut);
#if !defined(_WIN32)
    RUN_TEST(test_chdir_through_a_deep_chain);
#endif
    RUN_TEST(test_chdir_moves_every_entry_point);
#if !defined(_WIN32)
    RUN_TEST(test_chdir_up_from_a_long_cwd);
#endif
    RUN_TEST(test_inherit_and_domain_restore);
    RUN_TEST(test_nursery_binds_and_restores);
    RUN_TEST(test_offload_runs_on_submitter_cwd);
    RUN_TEST(test_rooted_view);
#if !defined(_WIN32)
    RUN_TEST(test_rooted_chdir_through_a_deep_chain);
    RUN_TEST(test_rooted_chdir_follows_search_permission);
#endif
    RUN_TEST(test_threads_on_two_sessions);
    return UNITY_END();
}
