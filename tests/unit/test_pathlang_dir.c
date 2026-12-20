/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_pathlang_dir.c
 * @brief `path.dir_request`/`dir_name`/`dir_is_dir`/`dir_truncated` (backlog
 * #80 slice 80-3) — the `@native` cursor over `velo_file_readdir_rooted`,
 * at the C layer both backends reach through ONE symbol (pathlang.h/.c).
 *
 * A LANGUAGE-LEVEL parity case cannot catch a wrong answer here: the VM's
 * `fn` and the C backend's `cname` both end in this same C (the
 * `debug.frame_name`/`tasks_*` precedent's own blindness — see
 * docs/lang/naming.md and CLAUDE.md's backend-divergence note), so an
 * absolute assertion at this layer is the only thing that can.
 *
 * `dir_name`'s two symbols — `velo_pathlang_dir_name` (mints a `velo_cgstr`
 * in the caller's arena, what the C backend calls) and
 * `velo_pathlang_dir_name_bytes` (the VM's borrowed bytes+len arm) — are
 * pinned to answer IDENTICALLY, the same check `test_lang_debug.c` makes for
 * `frame_name`'s pair.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/file.h" /* velo_file_set_root — the --file-root pins below */
#include "velo/lang/cgobj.h"    /* velo_cgstr's concrete layout */
#include "velo/lang/pathlang.h" /* the rows under test */
#include "velo/types.h"         /* VELO_ERROR_FILE_* */

#include "unity.h"

#ifdef _WIN32
#include <direct.h> /* _mkdir */
static int
test_mkdir(const char *path)
{
    return _mkdir(path);
}
#else
#include <sys/stat.h> /* mkdir */
#include <unistd.h>   /* symlink, unlink */
static int
test_mkdir(const char *path)
{
    return mkdir(path, 0700);
}
#endif

#define PD_DIR "velo_test_pathlang_dir"
#define PD_ROOT "velo_test_pathlang_dir_root"

void
setUp(void)
{
}

void
tearDown(void)
{
    /* Unconditional, mirroring test_file.c/test_file_readdir.c's identical
     * tearDown — an explicit call (even NULL) always finalises the seam's
     * config-state machine, so the rooted pins below cannot leak into a
     * later test regardless of run order. */
    velo_file_set_root(NULL);
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(fputs(data, f) >= 0);
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

/* velo_pathlang_dir_request takes a `velo_cgstr *` (the C backend's own
 * argument shape); this is the ONE construction point every case below
 * shares. */
static int64_t
request(const char *path)
{
    velo_cgstr s = {path, (int64_t)strlen(path)};
    return velo_pathlang_dir_request((struct velo_cgstr *)&s);
}

/* The two-symbol str-return pin: the C backend's cname and the VM's bytes
 * sibling must hand back the SAME bytes for row `i`, exactly as
 * test_lang_debug.c pins for debug.frame_name. */
static void
assert_name_matches(int64_t i, const char *expected)
{
    size_t blen = 0;
    const char *bytes = velo_pathlang_dir_name_bytes(i, &blen);
    if (expected == NULL) {
        TEST_ASSERT_NULL(bytes);
        TEST_ASSERT_EQUAL_size_t(0, blen);
    } else {
        TEST_ASSERT_NOT_NULL(bytes);
        TEST_ASSERT_EQUAL_size_t(strlen(expected), blen);
        if (blen > 0) { /* Unity refuses a zero-length memory compare */
            TEST_ASSERT_EQUAL_MEMORY(expected, bytes, blen);
        }
    }

    velo_arena_t arena;
    velo_arena_init(&arena, 256);
    velo_cgstr *cg = velo_pathlang_dir_name(&arena, i);
    TEST_ASSERT_NOT_NULL(cg); /* velo_cgstr_dup never returns NULL for a
                                 non-NULL source (only latches OOM) */
    const char *want = expected != NULL ? expected : "";
    size_t wlen = strlen(want);
    TEST_ASSERT_EQUAL_size_t(wlen, (size_t)cg->velo__len);
    if (wlen > 0) { /* Unity refuses a zero-length memory compare */
        TEST_ASSERT_EQUAL_MEMORY(want, cg->velo__bytes, wlen);
    }
    velo_arena_fini(&arena);
}

/* PD_DIR: one file, one subdirectory — enough to exercise both dir_is_dir
 * answers without symlinks (those are covered at the core layer,
 * tests/unit/test_file_readdir.c; this file is about the CURSOR built on
 * top, and runs on every platform, Windows included). */
static void
pd_make_fixture(void)
{
    test_mkdir(PD_DIR);
    write_file(PD_DIR "/a.txt", "a");
    test_mkdir(PD_DIR "/sub");
}

void
test_request_latches_names_and_types(void)
{
    pd_make_fixture();
    int64_t n = request(PD_DIR);
    TEST_ASSERT_EQUAL_INT64(2, n);
    TEST_ASSERT_EQUAL_INT64(0, velo_pathlang_dir_truncated());

    bool saw_file = false;
    bool saw_dir = false;
    for (int64_t i = 0; i < n; i++) {
        size_t len = 0;
        const char *name = velo_pathlang_dir_name_bytes(i, &len);
        TEST_ASSERT_NOT_NULL(name);
        if (len == 5 && memcmp(name, "a.txt", 5) == 0) {
            TEST_ASSERT_FALSE(velo_pathlang_dir_is_dir(i));
            saw_file = true;
        } else if (len == 3 && memcmp(name, "sub", 3) == 0) {
            TEST_ASSERT_TRUE(velo_pathlang_dir_is_dir(i));
            saw_dir = true;
        } else {
            TEST_FAIL_MESSAGE("unexpected entry name");
        }
    }
    TEST_ASSERT_TRUE(saw_file);
    TEST_ASSERT_TRUE(saw_dir);
}

void
test_dir_name_two_symbols_agree(void)
{
    pd_make_fixture();
    int64_t n = request(PD_DIR);
    for (int64_t i = 0; i < n; i++) {
        size_t len = 0;
        const char *bytes = velo_pathlang_dir_name_bytes(i, &len);
        char copy[64];
        TEST_ASSERT_TRUE(len < sizeof copy);
        memcpy(copy, bytes, len);
        copy[len] = '\0';
        assert_name_matches(i, copy);
    }
}

/* The security-central latch invariant, pinned directly rather than left to
 * incidental test ordering (the review's Should-fix): a DENIED request must
 * clear a prior SUCCESSFUL listing, so a sandboxed program cannot read back
 * a legitimate directory's names after a refused escape. The other denial
 * tests only ever reach a denial after an earlier failure already emptied
 * the latch; this one transitions straight FROM a real success. */
void
test_denial_clears_a_prior_successful_listing(void)
{
    pd_make_fixture();
    /* A real, non-empty listing populates the latch. */
    int64_t n = request(PD_DIR);
    TEST_ASSERT_TRUE(n > 0);
    size_t first_len = 0;
    const char *first = velo_pathlang_dir_name_bytes(0, &first_len);
    TEST_ASSERT_NOT_NULL(first); /* a real name is latched */

    /* An immediately-following DENIED escape (rooted absolute) must wipe it. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PD_DIR));
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_DENIED, request("/etc"));
    velo_file_set_root(NULL);
    /* The prior listing's names are gone -- no stale read after denial. */
    assert_name_matches(0, NULL);
    TEST_ASSERT_FALSE(velo_pathlang_dir_is_dir(0));
}

void
test_missing_path_is_not_found(void)
{
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_NOT_FOUND,
                            request("velo_test_pathlang_dir_no_such_thing"));
    /* A negative return EMPTIES THE LATCH — a stale successful listing must
     * never be read as the current one. */
    assert_name_matches(0, NULL);
    TEST_ASSERT_FALSE(velo_pathlang_dir_is_dir(0));
}

/* A regular file is not a directory: NOT_DIR, not NOT_FOUND, so a caller
 * can say which. */
void
test_file_is_not_dir(void)
{
    pd_make_fixture();
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_NOT_DIR,
                            request(PD_DIR "/a.txt"));
    assert_name_matches(0, NULL);
}

void
test_rooted_absolute_is_denied(void)
{
    pd_make_fixture();
    test_mkdir(PD_ROOT); /* may already exist from an earlier test */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PD_ROOT));
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_DENIED, request("/etc"));
    assert_name_matches(0, NULL);
}

void
test_rooted_dotdot_is_denied(void)
{
    pd_make_fixture();
    test_mkdir(PD_ROOT); /* may already exist from an earlier test */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PD_ROOT));
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_DENIED,
                            request("../" PD_DIR));
}

void
test_rooted_inside_still_lists(void)
{
    pd_make_fixture();
    test_mkdir(PD_ROOT); /* may already exist from an earlier test */
    write_file(PD_ROOT "/inside.txt", "x");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PD_ROOT));
    TEST_ASSERT_EQUAL_INT64(1, request("."));
    assert_name_matches(0, "inside.txt");
}

void
test_out_of_range_reads_empty_and_false(void)
{
    pd_make_fixture();
    int64_t n = request(PD_DIR);
    TEST_ASSERT_TRUE(n >= 0);
    assert_name_matches(n, NULL);  /* just past the end */
    assert_name_matches(-1, NULL); /* negative */
    TEST_ASSERT_FALSE(velo_pathlang_dir_is_dir(n));
    TEST_ASSERT_FALSE(velo_pathlang_dir_is_dir(-1));
}

void
test_null_cgstr_is_refused_and_clears(void)
{
    TEST_ASSERT_EQUAL_INT64(-(int64_t)VELO_ERROR_FILE_NOT_FOUND,
                            velo_pathlang_dir_request(NULL));
    assert_name_matches(0, NULL);
}

/* Well past the cursor's internal row cap (kept private to pathlang.c —
 * this proves the OBSERVABLE truncation contract without hardcoding that
 * cap's value): every entry is counted exactly once, in `dir_request`'s
 * return plus `dir_truncated()`, and neither the returned rows nor the
 * truncation count silently drop anything. */
void
test_many_entries_are_all_accounted_for(void)
{
    test_mkdir("velo_test_pathlang_dir_many");
    char path[64];
    const int total = 300;
    for (int i = 0; i < total; i++) {
        snprintf(path, sizeof path, "velo_test_pathlang_dir_many/f%03d", i);
        write_file(path, "x");
    }
    int64_t n = request("velo_test_pathlang_dir_many");
    TEST_ASSERT_TRUE(n >= 0);
    int64_t truncated = velo_pathlang_dir_truncated();
    TEST_ASSERT_EQUAL_INT64(total, n + truncated);
    TEST_ASSERT_TRUE(truncated > 0); /* proves the cap is actually reachable */
    for (int i = 0; i < total; i++) {
        snprintf(path, sizeof path, "velo_test_pathlang_dir_many/f%03d", i);
        remove(path);
    }
}

static bool
is_symlink(const char *path)
{
    velo_cgstr s = {path, (int64_t)strlen(path)};
    bool cg = velo_pathlang_is_symlink((struct velo_cgstr *)&s);
    /* Both symbols answer alike: the C backend's cname and the VM's core. */
    TEST_ASSERT_EQUAL(cg, velo_pathlang_is_symlink_bytes(path, strlen(path)));
    return cg;
}

/* path.is_symlink on what is not a link: a file, a directory, a missing
 * path, NULL. Needs no symlink privilege, so it runs on Windows too. */
void
test_is_symlink_false_for_non_links(void)
{
    pd_make_fixture();
    TEST_ASSERT_FALSE(is_symlink(PD_DIR "/a.txt"));
    TEST_ASSERT_FALSE(is_symlink(PD_DIR));
    TEST_ASSERT_FALSE(is_symlink(PD_DIR "/missing"));
    TEST_ASSERT_FALSE(velo_pathlang_is_symlink(NULL));
}

#if !defined(_WIN32)
/* A link is a link whatever it points at, and a dangling one still is. */
void
test_is_symlink_never_follows(void)
{
    pd_make_fixture();
    (void)unlink(PD_DIR "/link_file");
    (void)unlink(PD_DIR "/link_dangling");
    TEST_ASSERT_EQUAL_INT(0, symlink("a.txt", PD_DIR "/link_file"));
    TEST_ASSERT_EQUAL_INT(0, symlink("nowhere", PD_DIR "/link_dangling"));
    TEST_ASSERT_TRUE(is_symlink(PD_DIR "/link_file"));
    TEST_ASSERT_TRUE(is_symlink(PD_DIR "/link_dangling"));
    (void)unlink(PD_DIR "/link_file");
    (void)unlink(PD_DIR "/link_dangling");
}

/* Under --file-root a link inside the root that resolves inside it is a
 * link; one escaping to an existing file outside reads as absent (false),
 * and so does an absolute path, which names the same link rootless. */
void
test_is_symlink_rooted(void)
{
    pd_make_fixture();
    test_mkdir(PD_ROOT);
    write_file(PD_ROOT "/inside.txt", "x");
    (void)unlink(PD_ROOT "/in_link");
    (void)unlink(PD_ROOT "/out_link");
    TEST_ASSERT_EQUAL_INT(0, symlink("inside.txt", PD_ROOT "/in_link"));
    TEST_ASSERT_EQUAL_INT(0,
                          symlink("../" PD_DIR "/a.txt", PD_ROOT "/out_link"));
    char cwd[1024];
    TEST_ASSERT_NOT_NULL(getcwd(cwd, sizeof cwd));
    char abs_link[1200];
    snprintf(abs_link, sizeof abs_link, "%s/%s/in_link", cwd, PD_ROOT);
    TEST_ASSERT_TRUE(is_symlink(abs_link));
    TEST_ASSERT_TRUE(is_symlink(PD_ROOT "/out_link"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PD_ROOT));
    TEST_ASSERT_TRUE(is_symlink("in_link"));
    TEST_ASSERT_FALSE(is_symlink("out_link"));
    TEST_ASSERT_FALSE(is_symlink("inside.txt"));
    TEST_ASSERT_FALSE(is_symlink(abs_link));
    velo_file_set_root(NULL);
    (void)unlink(PD_ROOT "/in_link");
    (void)unlink(PD_ROOT "/out_link");
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_request_latches_names_and_types);
    RUN_TEST(test_denial_clears_a_prior_successful_listing);
    RUN_TEST(test_dir_name_two_symbols_agree);
    RUN_TEST(test_missing_path_is_not_found);
    RUN_TEST(test_file_is_not_dir);
    RUN_TEST(test_rooted_absolute_is_denied);
    RUN_TEST(test_rooted_dotdot_is_denied);
    RUN_TEST(test_rooted_inside_still_lists);
    RUN_TEST(test_out_of_range_reads_empty_and_false);
    RUN_TEST(test_null_cgstr_is_refused_and_clears);
    RUN_TEST(test_many_entries_are_all_accounted_for);
    RUN_TEST(test_is_symlink_false_for_non_links);
#if !defined(_WIN32)
    RUN_TEST(test_is_symlink_never_follows);
    RUN_TEST(test_is_symlink_rooted);
#endif
    return UNITY_END();
}
