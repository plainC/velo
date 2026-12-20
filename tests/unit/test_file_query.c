/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_query.c
 * @brief `velo_file_chmod_at`, `velo_file_readlink_at`,
 *        `velo_file_disk_free_at` and `velo_file_resolve_at` (gitea #1506
 *        F6b): against the process cwd and an explicit base, and under a
 *        --file-root, where nothing they change, read or tell lies outside
 *        the root (POSIX: both mechanisms; Windows: a junction out).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>  /* _rmdir, _fullpath */
#include <windows.h> /* GetFileAttributesA */
#else
#include <fcntl.h>  /* open, O_DIRECTORY */
#include <unistd.h> /* symlink, close, getcwd */
#endif

#include "velo/file.h"

#include "test_helpers.h"
#include "unity.h"

#define QT_ROOT "velo_test_query_root"
#define QT_OUT "velo_test_query_out"

void
setUp(void)
{
}

void
tearDown(void)
{
    velo_file_root_set_resolve_races(0);
    velo_file_set_root(NULL);
#if !defined(_WIN32)
    unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK");
#else
    /* A failed refusal test may have made the cwd read-only. */
    (void)velo_file_chmod_at(NULL, ".", 0777);
#endif
}

static void
qt_write(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(data), fwrite(data, 1, strlen(data), f));
    fclose(f);
}

static int
qt_perm(const char *path)
{
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(path, true, &m));
    return m.perm;
}

static void
qt_remove_fixture(void)
{
    static const char *const files[] = {
        QT_ROOT "/f",    QT_ROOT "/lin",   QT_ROOT "/lout", QT_ROOT "/ldout",
        QT_ROOT "/labs", QT_ROOT "/ldang", QT_ROOT "/lsub", QT_OUT "/secret"};
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        (void)velo_file_remove_file_at(NULL, files[i]);
    }
    (void)velo_file_remove_dir_at(NULL, QT_ROOT "/sub");
    (void)velo_file_remove_dir_at(NULL, QT_ROOT);
    (void)velo_file_remove_dir_at(NULL, QT_OUT "/d");
    (void)velo_file_remove_dir_at(NULL, QT_OUT);
}

/* With no root each call reads or changes what the path names, against the
 * process cwd; a link is followed by chmod, disk_free and resolve and read
 * by readlink; a missing path answers NOT_FOUND. */
void
test_queries_without_a_root(void)
{
    qt_remove_fixture();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, QT_ROOT "/sub", true, 0755));
    qt_write(QT_ROOT "/f", "f");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_chmod_at(NULL, QT_ROOT "/f", 0444));
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0444, qt_perm(QT_ROOT "/f"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_chmod_at(NULL, QT_ROOT "/f", 0600));
    TEST_ASSERT_EQUAL_INT(0666, qt_perm(QT_ROOT "/f"));
#else
    TEST_ASSERT_EQUAL_INT(0444, qt_perm(QT_ROOT "/f"));
    TEST_ASSERT_EQUAL_INT(0, symlink("f", QT_ROOT "/lin"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_chmod_at(NULL, QT_ROOT "/lin", 0640));
    TEST_ASSERT_EQUAL_INT(0640, qt_perm(QT_ROOT "/f"));
#endif
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_chmod_at(NULL, QT_ROOT "/none", 0644));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_chmod_at(NULL, QT_ROOT "/f/", 0644));

    char text[VELO_FILE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_readlink_at(NULL, QT_ROOT "/f", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("", text);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_readlink_at(NULL, QT_ROOT "/none", text, sizeof text));
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_readlink_at(NULL, QT_ROOT "/lin", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("f", text);
    char tiny[1];
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_readlink_at(NULL, QT_ROOT "/lin", tiny, sizeof tiny));
#endif

    int64_t bytes = -1;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_disk_free_at(NULL, QT_ROOT, &bytes));
    TEST_ASSERT_TRUE(bytes > 0);
    bytes = -1;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_disk_free_at(NULL, QT_ROOT "/f", &bytes));
    TEST_ASSERT_TRUE(bytes > 0);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_disk_free_at(NULL, QT_ROOT "/none", &bytes));

    char a[VELO_FILE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_resolve_at(NULL, QT_ROOT "/sub/../f", text, sizeof text));
#if defined(_WIN32)
    TEST_ASSERT_NOT_NULL(_fullpath(a, QT_ROOT "\\f", sizeof a));
    TEST_ASSERT_EQUAL_INT(0, _stricmp(a, text));
#else
    TEST_ASSERT_NOT_NULL(realpath(QT_ROOT "/f", a));
    TEST_ASSERT_EQUAL_STRING(a, text);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_resolve_at(NULL, QT_ROOT "/lin", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING(a, text);
#endif
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_resolve_at(NULL, QT_ROOT "/none", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("", text);
    (void)velo_file_chmod_at(NULL, QT_ROOT "/f", 0644);
    qt_remove_fixture();
}

#if !defined(_WIN32)

/* An explicit base: a relative path resolves against its descriptor (and,
 * for resolve, its text), an absolute one ignores it. */
void
test_queries_against_a_base(void)
{
    qt_remove_fixture();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, QT_ROOT "/sub", true, 0755));
    qt_write(QT_ROOT "/f", "f");
    TEST_ASSERT_EQUAL_INT(0, symlink("f", QT_ROOT "/lin"));
    char dir[VELO_FILE_PATH_MAX];
    TEST_ASSERT_NOT_NULL(realpath(QT_ROOT, dir));
    int fd = open(QT_ROOT, O_RDONLY | O_DIRECTORY);
    TEST_ASSERT_TRUE(fd >= 0);
    velo_file_base_t base = {fd, dir};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_chmod_at(&base, "f", 0600));
    TEST_ASSERT_EQUAL_INT(0600, qt_perm(QT_ROOT "/f"));
    char text[VELO_FILE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_readlink_at(&base, "lin", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("f", text);
    int64_t bytes = -1;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_disk_free_at(&base, "sub", &bytes));
    TEST_ASSERT_TRUE(bytes > 0);
    char want[VELO_FILE_PATH_MAX + 8];
    (void)snprintf(want, sizeof want, "%s/f", dir);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_resolve_at(&base, "sub/../lin", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING(want, text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_resolve_at(&base, dir, text, sizeof text));
    TEST_ASSERT_EQUAL_STRING(dir, text);
    (void)close(fd);
    qt_remove_fixture();
}

/* Under a root: a path leading out of it, by `..`, an absolute name or a
 * link (relative, absolute or dangling), is refused by every call that
 * would act on or tell about its target; readlink reads a link's own text,
 * which lies inside. resolve answers the root's view. */
static void
qt_assert_rooted(void)
{
    char text[VELO_FILE_PATH_MAX];
    int64_t bytes = 0;
    static const char *const out[] = {"lout",     "ldout",   "labs",
                                      "ldang",    "..",      "../" QT_OUT,
                                      "/" QT_OUT, "ldout/d", "lsub/../.."};
    for (size_t i = 0; i < sizeof out / sizeof *out; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_FILE_DENIED,
                                      velo_file_chmod_at(NULL, out[i], 0600),
                                      out[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_FILE_DENIED,
            velo_file_resolve_at(NULL, out[i], text, sizeof text), out[i]);
        TEST_ASSERT_EQUAL_STRING("", text);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_FILE_DENIED,
            velo_file_disk_free_at(NULL, out[i], &bytes), out[i]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_readlink_at(NULL, "../" QT_OUT "/x", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_readlink_at(NULL, "ldout/x", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_readlink_at(NULL, "lout", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("../" QT_OUT "/secret", text);

    /* Inside: missing is NOT_FOUND, a link within is followed. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_resolve_at(NULL, "none", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_resolve_at(NULL, ".", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("/", text);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_resolve_at(NULL, "sub/../lin", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("/f", text);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_resolve_at(NULL, "lsub", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("/sub", text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_chmod_at(NULL, "lin", 0600));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_chmod_at(NULL, "f", 0644));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_disk_free_at(NULL, "lin", &bytes));
    TEST_ASSERT_TRUE(bytes > 0);
    velo_file_base_t base = {-1, NULL};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_file_chmod_at(&base, "f", 0644));
}

void
test_queries_rooted_both_mechanisms(void)
{
    qt_remove_fixture();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, QT_ROOT "/sub", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, QT_OUT "/d", true, 0755));
    qt_write(QT_ROOT "/f", "f");
    qt_write(QT_OUT "/secret", "secret");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_chmod_at(NULL, QT_OUT "/secret", 0644));
    char out_abs[VELO_FILE_PATH_MAX];
    TEST_ASSERT_NOT_NULL(realpath(QT_OUT "/secret", out_abs));
    TEST_ASSERT_EQUAL_INT(0, symlink("f", QT_ROOT "/lin"));
    TEST_ASSERT_EQUAL_INT(0, symlink("sub", QT_ROOT "/lsub"));
    TEST_ASSERT_EQUAL_INT(0, symlink("../" QT_OUT "/secret", QT_ROOT "/lout"));
    TEST_ASSERT_EQUAL_INT(0, symlink("../" QT_OUT, QT_ROOT "/ldout"));
    TEST_ASSERT_EQUAL_INT(0, symlink(out_abs, QT_ROOT "/labs"));
    TEST_ASSERT_EQUAL_INT(0, symlink("../" QT_OUT "/gone", QT_ROOT "/ldang"));

    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(QT_ROOT));
#ifdef __linux__
    TEST_ASSERT_TRUE(velo_file_root_is_kernel_enforced());
#endif
    qt_assert_rooted();
#ifdef __linux__
    /* A rename or mount racing a `..` makes openat2 answer EAGAIN: the walk
     * is retried, so the answer is the root's, never an open failure. */
    char text[VELO_FILE_PATH_MAX];
    velo_file_root_set_resolve_races(3);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_chmod_at(NULL, "lsub/../..", 0600));
    velo_file_root_set_resolve_races(3);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_resolve_at(NULL, "lsub/../..", text, sizeof text));
    velo_file_root_set_resolve_races(3);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_chmod_at(NULL, "f", 0644));
    velo_file_meta_t m;
    velo_file_root_set_resolve_races(3);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_meta_rooted("lsub/../..", true, &m));
    velo_file_root_set_resolve_races(3);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted("lin", true, &m));
    /* A race that never ends is an open failure, never a pass. */
    velo_file_root_set_resolve_races(100000);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_chmod_at(NULL, "f", 0644));
    velo_file_root_set_resolve_races(0);
#endif
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(QT_ROOT));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    qt_assert_rooted();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_INT(0644, qt_perm(QT_OUT "/secret"));
    TEST_ASSERT_EQUAL_INT(0755, qt_perm(QT_OUT "/d"));
    qt_remove_fixture();
}

#else /* _WIN32 */

/* A `..` leaf names the root's parent: every call refuses it, though its
 * own parent (the root) lies inside. */
void
test_queries_refuse_the_roots_parent(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, QT_ROOT, true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(QT_ROOT));
    char text[VELO_FILE_PATH_MAX];
    int64_t bytes = 0;
    static const char *const out[] = {"..", "..\\", ".\\.."};
    for (size_t i = 0; i < sizeof out / sizeof *out; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_FILE_DENIED,
                                      velo_file_chmod_at(NULL, out[i], 0444),
                                      out[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_FILE_DENIED,
            velo_file_disk_free_at(NULL, out[i], &bytes), out[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_FILE_DENIED,
            velo_file_resolve_at(NULL, out[i], text, sizeof text), out[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_FILE_DENIED,
            velo_file_readlink_at(NULL, out[i], text, sizeof text), out[i]);
    }
    /* A name beneath a file is NOT_DIR, as POSIX answers. */
    qt_write(QT_ROOT "\\f", "f");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_chmod_at(NULL, "f\\x", 0444));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_readlink_at(NULL, "f\\x", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_disk_free_at(NULL, "f\\x", &bytes));
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_INT(0777, qt_perm(".") & 0777);
    (void)remove(QT_ROOT "\\f");
    (void)velo_file_remove_dir_at(NULL, QT_ROOT);
}

static void
qt_junction_cleanup(void)
{
    (void)_rmdir(QT_ROOT "\\jn"); /* the junction itself, not its target */
    (void)remove(QT_ROOT "\\in");
    (void)remove(QT_OUT "\\secret");
    (void)velo_file_remove_dir_at(NULL, QT_OUT);
    (void)velo_file_remove_dir_at(NULL, QT_ROOT);
}

/* A junction leading out of the root: nothing is changed or told through
 * it, and readlink answers it is no symbolic link. Inside, resolve answers
 * the root's view. A junction needs no privilege; skipped where none is
 * made. */
void
test_queries_through_a_junction_out_of_the_root(void)
{
    qt_junction_cleanup();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, QT_ROOT, true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, QT_OUT, true, 0755));
    qt_write(QT_OUT "\\secret", "outside");
    qt_write(QT_ROOT "\\in", "inside");
    char out_abs[_MAX_PATH];
    TEST_ASSERT_NOT_NULL(_fullpath(out_abs, QT_OUT, sizeof out_abs));
    char cmd[_MAX_PATH + 64];
    (void)snprintf(cmd, sizeof cmd,
                   "mklink /J " QT_ROOT "\\jn \"%s\" >nul 2>&1", out_abs);
    (void)system(cmd);
    DWORD attrs = GetFileAttributesA(QT_ROOT "\\jn");
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        qt_junction_cleanup();
        TEST_IGNORE_MESSAGE("no junction could be made here");
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(QT_ROOT));
    char text[VELO_FILE_PATH_MAX];
    int64_t bytes = 0;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_chmod_at(NULL, "jn\\secret", 0444));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_resolve_at(NULL, "jn", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_resolve_at(NULL, "jn\\secret", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_resolve_at(NULL, "jn\\gone", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_disk_free_at(NULL, "jn", &bytes));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_readlink_at(NULL, "jn\\secret", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_readlink_at(NULL, "jn", text, sizeof text));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_resolve_at(NULL, "in", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("/in", text);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_resolve_at(NULL, ".", text, sizeof text));
    TEST_ASSERT_EQUAL_STRING("/", text);
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_INT(0666, qt_perm(QT_OUT "\\secret"));
    qt_junction_cleanup();
}

/* A drive root keeps its separator when it is opened: "C:" alone is the
 * drive's CURRENT directory, so a root of "C:\\" must still let a top-level
 * directory of the drive resolve. The root is the current drive's, named by
 * the first component of the current directory. */
void
test_queries_under_a_drive_root(void)
{
    char cwd[VELO_FILE_PATH_MAX];
    TEST_ASSERT_TRUE(_getcwd(cwd, (int)sizeof cwd) != NULL);
    if (cwd[1] != ':' || cwd[2] != '\\' || cwd[3] == '\0') {
        TEST_IGNORE_MESSAGE("the working directory is not under a drive root");
    }
    char top[VELO_FILE_PATH_MAX];
    size_t n = 0;
    while (cwd[3 + n] != '\0' && cwd[3 + n] != '\\') {
        top[n] = cwd[3 + n];
        n++;
    }
    top[n] = '\0';
    char root[4] = {cwd[0], ':', '\\', '\0'};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(root));
    char text[VELO_FILE_PATH_MAX];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_resolve_at(NULL, top, text, sizeof text));
    /* A top-level name that is not there: its parent is the root itself. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_resolve_at(NULL, "velo_no_such_top_name", text, sizeof text));
}

#endif /* _WIN32 */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_queries_without_a_root);
#if !defined(_WIN32)
    RUN_TEST(test_queries_against_a_base);
    RUN_TEST(test_queries_rooted_both_mechanisms);
#else
    RUN_TEST(test_queries_refuse_the_roots_parent);
    RUN_TEST(test_queries_through_a_junction_out_of_the_root);
    RUN_TEST(test_queries_under_a_drive_root);
#endif
    return UNITY_END();
}
