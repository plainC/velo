/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_tree.c
 * @brief The whole-tree calls of velo/file.h (gitea #1506 T1):
 *        velo_file_walk_rooted and velo_file_remove_tree_at, with no root,
 *        (POSIX) under a --file-root on both of its mechanisms, and against
 *        a link or a junction that must never be followed.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>  /* _rmdir, _fullpath */
#include <windows.h> /* GetFileAttributesA, SetFileAttributesA */
#else
#include <unistd.h> /* symlink, rename */
#endif

#include "velo/file.h"

#include "test_helpers.h"
#include "unity.h"

#define TT_DIR "velo_test_tree.d"
#define TT_OUT "velo_test_tree_out"

void
setUp(void)
{
}

void
tearDown(void)
{
    velo_file_set_root(NULL);
#if !defined(_WIN32)
    unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK");
#endif
    (void)velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL);
    (void)velo_file_remove_tree_at(NULL, TT_OUT, NULL, NULL);
}

static void
tt_dir(const char *path)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, path, true, 0755));
}

static void
tt_file(const char *path, const char *data)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, path, data, strlen(data), 0644, false));
}

static bool
tt_absent(const char *path)
{
    velo_file_meta_t m;
    return velo_file_meta_rooted(path, false, &m) == VELO_ERROR_FILE_NOT_FOUND;
}

static velo_file_type_t
tt_type(const char *path)
{
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(path, false, &m));
    return m.type;
}

/* The walk of @p path as "name:type " records, into @p buf. */
static velo_error_code_t
tt_walk(const char *path, char *buf, size_t cap)
{
    velo_dir_listing_t l;
    velo_error_code_t rc = velo_file_walk_rooted(path, NULL, NULL, &l);
    buf[0] = '\0';
    size_t at = 0;
    for (size_t i = 0; i < l.count; i++) {
        int n = snprintf(buf + at, cap - at, "%s:%d ", l.entries[i].name,
                         (int)l.entries[i].type);
        TEST_ASSERT_TRUE(n > 0 && (size_t)n < cap - at);
        at += (size_t)n;
    }
    velo_file_dir_listing_free(&l);
    return rc;
}

/* A tree of two levels, a read-only file and an empty directory. */
static void
tt_make_tree(void)
{
    tt_dir(TT_DIR "/b/c");
    tt_dir(TT_DIR "/a");
    tt_dir(TT_DIR "/e");
    tt_file(TT_DIR "/b/c/z", "z");
    tt_file(TT_DIR "/b/y", "y");
    tt_file(TT_DIR "/b.txt", "bt");
    tt_file(TT_DIR "/a/x", "x");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, TT_DIR "/b/ro", "r", 1, 0444, false));
}

/* Pre-order, sorted by name bytes within each directory ("b.txt" after
 * "b"'s contents would be wrong: it sorts after "b" as a sibling), every
 * name relative and joined by '/'. */
void
test_walk_is_pre_order_and_sorted(void)
{
    tt_make_tree();
    char buf[1024];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(TT_DIR, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("a:1 a/x:0 b:1 b/c:1 b/c/z:0 b/ro:0 b/y:0 "
                             "b.txt:0 e:1 ",
                             buf);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(TT_DIR "/b/", buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("c:1 c/z:0 ro:0 y:0 ", buf);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(TT_DIR "/e", buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("", buf);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          tt_walk(TT_DIR "/none", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          tt_walk(TT_DIR "/b.txt", buf, sizeof buf));
}

/* remove_tree takes everything, a read-only file included (Windows clears
 * the attribute); a file is NOT_DIR, a missing path NOT_FOUND, and `.`,
 * `..` and a file system's root are refused before anything is touched. */
void
test_remove_tree_removes_everything_beneath(void)
{
    tt_make_tree();
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_remove_tree_at(NULL, TT_DIR "/b.txt", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_remove_tree_at(NULL, TT_DIR "/none", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_remove_tree_at(NULL, TT_DIR "/b/..", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_tree_at(NULL, ".", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_tree_at(NULL, "/", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_tree_at(NULL, "//", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, tt_type(TT_DIR "/b"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_remove_tree_at(NULL, TT_DIR "/b/", NULL, NULL));
    TEST_ASSERT_TRUE(tt_absent(TT_DIR "/b"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, tt_type(TT_DIR "/b.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL));
    TEST_ASSERT_TRUE(tt_absent(TT_DIR));
}

static int g_tt_stops;

static bool
tt_stop_now(void *arg)
{
    (void)arg;
    g_tt_stops++;
    return true;
}

/* A stopped call answers at once and removes nothing more. */
void
test_a_stopped_tree_call_stops(void)
{
    tt_make_tree();
    g_tt_stops = 0;
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, velo_file_remove_tree_at(
                                            NULL, TT_DIR, tt_stop_now, NULL));
    TEST_ASSERT_EQUAL_INT(1, g_tt_stops);
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, tt_type(TT_DIR "/a/x"));
    velo_dir_listing_t l;
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS,
                          velo_file_walk_rooted(TT_DIR, tt_stop_now, NULL, &l));
    TEST_ASSERT_EQUAL_size_t(0, l.count);
}

/* How deep the large tree goes: Windows' ANSI calls stop at MAX_PATH (260)
 * until the wide-path slice (docs/file-api-design.md F7). */
#if defined(_WIN32)
#define TT_DEPTH 40
#else
#define TT_DEPTH 150
#endif

/* Removes TT_DIR/b at the first step, after the top was listed. */
static bool
tt_vanish_b(void *arg)
{
    bool *done = arg;
    if (!*done) {
        *done = true;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_tree_at(
                                                NULL, TT_DIR "/b", NULL, NULL));
    }
    return false;
}

/* A directory that vanishes after its parent was listed: a removal goes on
 * (it is gone, which is what was asked), a walk fails (no silent hole). */
void
test_a_vanished_directory(void)
{
    tt_make_tree();
    bool done = false;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_tree_at(
                                            NULL, TT_DIR, tt_vanish_b, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_TRUE(tt_absent(TT_DIR));
    tt_make_tree();
    done = false;
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_walk_rooted(TT_DIR, tt_vanish_b, &done, &l));
    TEST_ASSERT_EQUAL_size_t(0, l.count);
}

/* A wide and deep tree: every entry listed once, all of it removed. */
void
test_a_large_tree(void)
{
    char path[2048];
    tt_dir(TT_DIR);
    for (int d = 0; d < 20; d++) {
        (void)snprintf(path, sizeof path, TT_DIR "/d%02d", d);
        tt_dir(path);
        for (int f = 0; f < 100; f++) {
            (void)snprintf(path, sizeof path, TT_DIR "/d%02d/f%03d", d, f);
            tt_file(path, "x");
        }
    }
    size_t at = (size_t)snprintf(path, sizeof path, TT_DIR "/deep");
    for (int i = 0; i < TT_DEPTH; i++) {
        tt_dir(path);
        at += (size_t)snprintf(path + at, sizeof path - at, "/n");
    }
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_walk_rooted(TT_DIR, NULL, NULL, &l));
    TEST_ASSERT_EQUAL_size_t(20 + 2000 + TT_DEPTH, l.count);
    TEST_ASSERT_EQUAL_STRING("d00", l.entries[0].name);
    TEST_ASSERT_EQUAL_STRING("d19/f099", l.entries[2019].name);
    TEST_ASSERT_EQUAL_STRING("deep", l.entries[2020].name);
    velo_file_dir_listing_free(&l);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL));
    TEST_ASSERT_TRUE(tt_absent(TT_DIR));
}

#if !defined(_WIN32)

/* A tree holding links out of it: to a directory and to a file. */
static void
tt_make_linked(const char *top)
{
    char p[512];
    tt_dir(TT_OUT "/odir");
    tt_file(TT_OUT "/odir/keep", "keep");
    tt_file(TT_OUT "/ofile", "secret");
    (void)snprintf(p, sizeof p, "%s/sub/deeper", top);
    tt_dir(p);
    (void)snprintf(p, sizeof p, "%s/sub/f", top);
    tt_file(p, "f");
    (void)snprintf(p, sizeof p, "%s/sub/ldir", top);
    TEST_ASSERT_EQUAL_INT(0, symlink("../../" TT_OUT "/odir", p));
    (void)snprintf(p, sizeof p, "%s/sub/deeper/lfile", top);
    TEST_ASSERT_EQUAL_INT(0, symlink("../../../" TT_OUT "/ofile", p));
    (void)snprintf(p, sizeof p, "%s/ltop", top);
    TEST_ASSERT_EQUAL_INT(0, symlink("../" TT_OUT "/odir", p));
}

static void
tt_assert_outside_intact(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, tt_type(TT_OUT "/odir/keep"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, tt_type(TT_OUT "/ofile"));
}

/* A link inside the tree is listed and removed as itself, its target
 * never entered; a link at the top is NOT_DIR. */
void
test_links_are_never_followed(void)
{
    tt_make_linked(TT_DIR);
    char buf[1024];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(TT_DIR, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("ltop:2 sub:1 sub/deeper:1 sub/deeper/lfile:2 "
                             "sub/f:0 sub/ldir:2 ",
                             buf);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_remove_tree_at(NULL, TT_DIR "/ltop", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL));
    TEST_ASSERT_TRUE(tt_absent(TT_DIR));
    tt_assert_outside_intact();
}

/* Swaps the directory TT_DIR/sub for a link out of the tree at the first
 * step, after the top was listed and before `sub` is entered: the walk
 * that follows names must not go through it. */
static bool
tt_swap_sub(void *arg)
{
    bool *done = arg;
    if (!*done) {
        *done = true;
        TEST_ASSERT_EQUAL_INT(0, rename(TT_DIR "/sub", TT_DIR "/moved"));
        TEST_ASSERT_EQUAL_INT(0, symlink("../" TT_OUT "/odir", TT_DIR "/sub"));
    }
    return false;
}

/* The CVE-2022-21658 class: a directory swapped for a link mid-walk is
 * removed as the link, never entered, so nothing outside is touched. The
 * moved directory was never listed, so the top is left NOT_EMPTY. */
void
test_a_directory_swapped_for_a_link_is_not_followed(void)
{
    tt_make_linked(TT_DIR);
    bool done = false;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_EMPTY,
        velo_file_remove_tree_at(NULL, TT_DIR, tt_swap_sub, &done));
    TEST_ASSERT_TRUE(done);
    tt_assert_outside_intact();
    TEST_ASSERT_TRUE(tt_absent(TT_DIR "/sub"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, tt_type(TT_DIR "/moved/f"));
    (void)velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL);
    tt_make_linked(TT_DIR);
    done = false;
    velo_dir_listing_t l;
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_file_walk_rooted(TT_DIR, tt_swap_sub, &done, &l));
    TEST_ASSERT_EQUAL_size_t(0, l.count);
    tt_assert_outside_intact();
}

/* Under a root: a path out of it, by `..`, an absolute path or a leaf link,
 * is refused; inside it a link leading out is listed and removed as itself.
 */
static void
tt_assert_rooted(void)
{
    char buf[1024];
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          tt_walk("..", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          tt_walk("/tmp", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          tt_walk("ltop", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(".", buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("ltop:2 sub:1 sub/deeper:1 sub/deeper/lfile:2 "
                             "sub/f:0 sub/ldir:2 ",
                             buf);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_remove_tree_at(NULL, "../" TT_OUT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_remove_tree_at(NULL, "ltop/x", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_tree_at(NULL, "ltop", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_tree_at(NULL, "sub", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(".", buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("ltop:2 ", buf);
}

void
test_tree_calls_rooted_both_mechanisms(void)
{
    tt_make_linked(TT_DIR);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(TT_DIR));
#ifdef __linux__
    TEST_ASSERT_TRUE(velo_file_root_is_kernel_enforced());
#endif
    tt_assert_rooted();
    velo_file_set_root(NULL);
    tt_assert_outside_intact();
    (void)velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL);
    tt_make_linked(TT_DIR);
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(TT_DIR));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    tt_assert_rooted();
    velo_file_set_root(NULL);
    tt_assert_outside_intact();
}

#else /* _WIN32 */

/* A junction inside the tree, leading out of it, is listed as a link and
 * removed as the reparse point it is, never entered; at the top it is
 * NOT_DIR. A junction needs no privilege; skipped where none is made. */
void
test_a_junction_is_never_entered(void)
{
    tt_dir(TT_DIR "/sub");
    tt_dir(TT_OUT "/odir");
    tt_file(TT_OUT "/odir/keep", "keep");
    char out_abs[_MAX_PATH];
    TEST_ASSERT_NOT_NULL(_fullpath(out_abs, TT_OUT "\\odir", sizeof out_abs));
    char cmd[_MAX_PATH + 64];
    (void)snprintf(cmd, sizeof cmd,
                   "mklink /J " TT_DIR "\\sub\\jn \"%s\" >nul 2>&1", out_abs);
    (void)system(cmd);
    (void)snprintf(cmd, sizeof cmd,
                   "mklink /J " TT_DIR "\\jtop \"%s\" >nul 2>&1", out_abs);
    (void)system(cmd);
    DWORD attrs = GetFileAttributesA(TT_DIR "\\sub\\jn");
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        TEST_IGNORE_MESSAGE("no junction could be made here");
    }
    char buf[1024];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tt_walk(TT_DIR, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("jtop:2 sub:1 sub/jn:2 ", buf);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_remove_tree_at(NULL, TT_DIR "/jtop", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(TT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          tt_walk("jtop", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_tree_at(NULL, "sub", NULL, NULL));
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_tree_at(NULL, TT_DIR, NULL, NULL));
    TEST_ASSERT_TRUE(tt_absent(TT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, tt_type(TT_OUT "/odir/keep"));
}

#endif /* _WIN32 */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_walk_is_pre_order_and_sorted);
    RUN_TEST(test_remove_tree_removes_everything_beneath);
    RUN_TEST(test_a_stopped_tree_call_stops);
    RUN_TEST(test_a_vanished_directory);
    RUN_TEST(test_a_large_tree);
#if defined(_WIN32)
    RUN_TEST(test_a_junction_is_never_entered);
#else
    RUN_TEST(test_links_are_never_followed);
    RUN_TEST(test_a_directory_swapped_for_a_link_is_not_followed);
    RUN_TEST(test_tree_calls_rooted_both_mechanisms);
#endif
    return UNITY_END();
}
