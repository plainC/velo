/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_mutate.c
 * @brief The path mutations of velo/file.h (gitea #1506 F4c, F5a): make
 *        and remove a directory, remove, rename, copy and write a file,
 *        against the process default and an explicit base, and (POSIX)
 *        under a --file-root on both of its mechanisms.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>  /* _rmdir */
#include <io.h>      /* _chmod */
#include <windows.h> /* GetFileAttributesA */
#else
#include <fcntl.h>        /* open, O_DIRECTORY */
#include <signal.h>       /* SIGXFSZ: a write past RLIMIT_FSIZE */
#include <sys/resource.h> /* setrlimit, RLIMIT_FSIZE */
#include <sys/wait.h>     /* waitpid: the FIFO's reader */
#include <unistd.h>       /* symlink, fork, close */
#endif

#include "velo/file.h"

#include "test_helpers.h"
#include "unity.h"

#define MT_DIR "velo_test_mut.d"

void
setUp(void)
{
}

#if defined(_WIN32)
static void mt_junction_cleanup(void);
/* Set while the parent-junction test's tree exists, so a failed assertion
 * still removes the junction before the next test runs. */
static bool g_mt_junction_made;
#endif

void
tearDown(void)
{
    velo_file_set_root(NULL);
#ifndef _WIN32
    unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK");
#else
    if (g_mt_junction_made) {
        mt_junction_cleanup();
    }
#endif
}

static void
mt_write(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(data), fwrite(data, 1, strlen(data), f));
    fclose(f);
}

/* The whole content of @p path, or "" when it cannot be read. */
static const char *
mt_read(const char *path)
{
    static char buf[256];
    buf[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (f != NULL) {
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        buf[n] = '\0';
        fclose(f);
    }
    return buf;
}

static velo_file_type_t
mt_type(const char *path)
{
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(path, false, &m));
    return m.type;
}

static bool
mt_absent(const char *path)
{
    velo_file_meta_t m;
    return velo_file_meta_rooted(path, false, &m) == VELO_ERROR_FILE_NOT_FOUND;
}

/* Entries of @p dir whose name starts with ".": an atomic write's
 * temporary left behind. */
static size_t
mt_dot_entries(const char *dir)
{
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(dir, &l));
    size_t n = 0;
    for (size_t i = 0; i < l.count; i++) {
        n += l.entries[i].name[0] == '.' ? 1u : 0u;
    }
    velo_file_dir_listing_free(&l);
    return n;
}

static int
mt_perm(const char *path)
{
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(path, true, &m));
    return m.perm;
}

/* write_file and append_file with no root: atomic and in place, the
 * permission a replace keeps and a create takes, every failure kind, and
 * no temporary left, on both platforms. */
void
test_write_file_without_a_root(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/a", "one", 3, 0644, true));
    TEST_ASSERT_EQUAL_STRING("one", mt_read(MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/a", "two!", 4, 0644, true));
    TEST_ASSERT_EQUAL_STRING("two!", mt_read(MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/a", "3", 1, 0644, false));
    TEST_ASSERT_EQUAL_STRING("3", mt_read(MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_append_file_at(NULL, MT_DIR "/a", "45", 2));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_append_file_at(NULL, MT_DIR "/b", "new", 3));
    TEST_ASSERT_EQUAL_STRING("345", mt_read(MT_DIR "/a"));
    TEST_ASSERT_EQUAL_STRING("new", mt_read(MT_DIR "/b"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/e", NULL, 0, 0644, true));
    TEST_ASSERT_EQUAL_STRING("", mt_read(MT_DIR "/e"));
    /* A create takes perm; a replace keeps the file's own. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/r", "r", 1, 0400, true));
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0444, mt_perm(MT_DIR "/r"));
    /* Windows cannot replace a read-only file. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_PERMISSION,
        velo_file_write_file_at(NULL, MT_DIR "/r", "s", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(0, _chmod(MT_DIR "/r", _S_IREAD | _S_IWRITE));
#else
    TEST_ASSERT_EQUAL_INT(0400, mt_perm(MT_DIR "/r"));
    TEST_ASSERT_EQUAL_INT(0, chmod(MT_DIR "/a", 0604));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/a", "kept", 4, 0644, true));
    TEST_ASSERT_EQUAL_INT(0604, mt_perm(MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/r", "s", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(0400, mt_perm(MT_DIR "/r"));
#endif
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_IS_DIR,
        velo_file_write_file_at(NULL, MT_DIR, "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_IS_DIR,
        velo_file_write_file_at(NULL, MT_DIR, "x", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_IS_DIR,
                          velo_file_append_file_at(NULL, MT_DIR, "x", 1));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_IS_DIR,
        velo_file_write_file_at(NULL, MT_DIR "/.", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_write_file_at(NULL, MT_DIR "/no/x", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_write_file_at(NULL, MT_DIR "/b/x", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_write_file_at(NULL, MT_DIR "/b/", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_write_file_at(NULL, "", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_INVALID_ARGUMENT,
        velo_file_write_file_at(NULL, MT_DIR "/a", NULL, 1, 0644, true));
    TEST_ASSERT_EQUAL_size_t(0, mt_dot_entries(MT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/b"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/e"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/r"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
}

/* Each mutation's answers with no root: what it does and each failure
 * kind, on both platforms. */
void
test_mutations_without_a_root(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_EXISTS,
                          velo_file_make_dir_at(NULL, MT_DIR, false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_make_dir_at(NULL, MT_DIR "/a/b", false, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_make_dir_at(NULL, MT_DIR "/a//b/c/", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, mt_type(MT_DIR "/a/b/c"));
    mt_write(MT_DIR "/f", "hello");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_EXISTS,
                          velo_file_make_dir_at(NULL, MT_DIR "/f", true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_make_dir_at(NULL, MT_DIR "/f/x", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_make_dir_at(NULL, "", true, 0755));
    /* A file where a directory should be: NOT_DIR on both platforms. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_make_dir_at(NULL, MT_DIR "/f/x", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_file_at(NULL, MT_DIR "/f/x"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_dir_at(NULL, MT_DIR "/f/x"));

    /* A trailing separator says "a directory": never a file removed. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_file_at(NULL, MT_DIR "/f/"));
    TEST_ASSERT_EQUAL_STRING("hello", mt_read(MT_DIR "/f"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_DIR,
        velo_file_rename_at(NULL, MT_DIR "/f/", MT_DIR "/f2", NULL));
    /* A ".." walked over while its parent is missing makes that parent
     * (POSIX). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_make_dir_at(NULL, MT_DIR "/pa/../px", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, mt_type(MT_DIR "/px"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(NULL, MT_DIR "/px"));
#if defined(_WIN32)
    /* Windows resolves ".." by the name alone: no "pa" is needed or made. */
    TEST_ASSERT_TRUE(mt_absent(MT_DIR "/pa"));
#else
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(NULL, MT_DIR "/pa"));
#endif

    bool at_dst = true;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_copy_file_at(NULL, MT_DIR "/f", MT_DIR "/g", &at_dst));
    TEST_ASSERT_FALSE(at_dst);
    TEST_ASSERT_EQUAL_STRING("hello", mt_read(MT_DIR "/g"));
    mt_write(MT_DIR "/h", "a longer old content");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_copy_file_at(NULL, MT_DIR "/f", MT_DIR "/h", &at_dst));
    TEST_ASSERT_EQUAL_STRING("hello", mt_read(MT_DIR "/h"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_copy_file_at(NULL, MT_DIR "/g", MT_DIR "/g", &at_dst));
    TEST_ASSERT_TRUE(at_dst);
    TEST_ASSERT_EQUAL_STRING("hello", mt_read(MT_DIR "/g"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_IS_DIR,
        velo_file_copy_file_at(NULL, MT_DIR "/a", MT_DIR "/x", &at_dst));
    TEST_ASSERT_FALSE(at_dst);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_copy_file_at(NULL, MT_DIR "/f", MT_DIR "/no/x", &at_dst));
    TEST_ASSERT_TRUE(at_dst);

    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_rename_at(NULL, MT_DIR "/g", MT_DIR "/h", &at_dst));
    TEST_ASSERT_TRUE(mt_absent(MT_DIR "/g"));
    TEST_ASSERT_EQUAL_STRING("hello", mt_read(MT_DIR "/h"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_rename_at(NULL, MT_DIR "/h", MT_DIR "/no/x", &at_dst));
    TEST_ASSERT_TRUE(at_dst);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_rename_at(NULL, MT_DIR "/no", MT_DIR "/x", &at_dst));
    TEST_ASSERT_FALSE(at_dst);

    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_EMPTY,
                          velo_file_remove_dir_at(NULL, MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_dir_at(NULL, MT_DIR "/h"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_IS_DIR,
                          velo_file_remove_file_at(NULL, MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_dir_at(NULL, MT_DIR "/a/.."));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/h"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_remove_file_at(NULL, MT_DIR "/h"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(NULL, MT_DIR "/a/b/c"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(NULL, MT_DIR "/a/b/"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(NULL, MT_DIR "/a"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/f"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
    TEST_ASSERT_TRUE(mt_absent(MT_DIR));
}

/* copy_file gives the copy its source's permission (Windows: the read-only
 * attribute), whatever the destination had. */
void
test_copy_file_takes_the_source_perm(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    mt_write(MT_DIR "/ro", "r");
    mt_write(MT_DIR "/rw", "w");
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, _chmod(MT_DIR "/ro", _S_IREAD));
#else
    TEST_ASSERT_EQUAL_INT(0, chmod(MT_DIR "/ro", 0440));
    TEST_ASSERT_EQUAL_INT(0, chmod(MT_DIR "/rw", 0604));
#endif
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_copy_file_at(NULL, MT_DIR "/ro", MT_DIR "/c1", NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_copy_file_at(NULL, MT_DIR "/rw", MT_DIR "/c2", NULL));
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted(MT_DIR "/c1", true, &m));
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0444, m.perm);
#else
    TEST_ASSERT_EQUAL_INT(0440, m.perm);
#endif
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted(MT_DIR "/c2", true, &m));
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0666, m.perm);
    TEST_ASSERT_EQUAL_INT(0, _chmod(MT_DIR "/c1", _S_IREAD | _S_IWRITE));
    TEST_ASSERT_EQUAL_INT(0, _chmod(MT_DIR "/ro", _S_IREAD | _S_IWRITE));
#else
    TEST_ASSERT_EQUAL_INT(0604, m.perm);
#endif
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/c1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/c2"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/ro"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/rw"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
}

/* An explicit base (a session's cwd, docs/os-api-design.md 7.1): a relative
 * path lands beneath it, not in the process cwd; an absolute one ignores
 * it. */
void
test_mutations_against_a_base(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    velo_file_base_t base;
#if defined(_WIN32)
    char *abs = _fullpath(NULL, MT_DIR, 0);
    TEST_ASSERT_NOT_NULL(abs);
    base.dirfd = -1;
    base.dir = abs;
#else
    char *abs = NULL;
    base.dirfd = open(MT_DIR, O_RDONLY | O_DIRECTORY);
    TEST_ASSERT_TRUE(base.dirfd >= 0);
    base.dir = NULL;
#endif
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(&base, "in/deep", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, mt_type(MT_DIR "/in/deep"));
    TEST_ASSERT_TRUE(mt_absent("in"));
    mt_write(MT_DIR "/in/f", "x");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_copy_file_at(&base, "in/f", "in/g", NULL));
    TEST_ASSERT_EQUAL_STRING("x", mt_read(MT_DIR "/in/g"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_rename_at(&base, "in/g", "in/h", NULL));
    TEST_ASSERT_EQUAL_STRING("x", mt_read(MT_DIR "/in/h"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(&base, "in/h"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(&base, "in/f"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(&base, "in/deep"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(&base, "in"));
#if defined(_WIN32)
    free(abs);
#else
    VELO_TEST_CLOSE(base.dirfd);
    (void)abs;
#endif
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
}

#if defined(_WIN32)

/* Windows drops a name's trailing dots and spaces, so "..." is its parent:
 * under a root, removing it must not remove the root. */
void
test_dot_names_never_alias_the_parent(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_dir_at(NULL, "..."));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_dir_at(NULL, ". ."));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "sub", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_rename_at(NULL, "sub\\...", "moved", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, "sub"));
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, mt_type(MT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
}

/* The leftovers of the leaf-link test below, removed whatever it reached. */
static void
mt_link_cleanup(void)
{
    (void)_unlink(MT_DIR "\\lnk");
    (void)remove(MT_DIR "_out\\secret");
    (void)velo_file_remove_dir_at(NULL, MT_DIR "_out");
    (void)velo_file_remove_dir_at(NULL, MT_DIR);
}

/* A file symbolic link as the SOURCE's last component, leading out of the
 * root: the open follows it, so the opened handle's final path is what is
 * checked (gitea #1551). Needs the symlink privilege (and a real Windows:
 * wine's mklink creates nothing); skipped without a link. */
void
test_a_leaf_link_out_of_the_root_is_refused(void)
{
    mt_link_cleanup();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, MT_DIR "_out", true, 0755));
    mt_write(MT_DIR "_out\\secret", "outside");
    (void)system("mklink " MT_DIR "\\lnk ..\\" MT_DIR "_out\\secret >nul 2>&1");
    DWORD attrs = GetFileAttributesA(MT_DIR "\\lnk");
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        mt_link_cleanup();
        TEST_IGNORE_MESSAGE("no symbolic link could be made here");
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_copy_file_at(NULL, "lnk", "copy", NULL));
    velo_file_set_root(NULL);
    TEST_ASSERT_TRUE(mt_absent(MT_DIR "/copy"));
    mt_link_cleanup();
}

/* The leftovers of the parent-junction test below. */
static void
mt_junction_cleanup(void)
{
    g_mt_junction_made = false;
    (void)_rmdir(MT_DIR "\\jn"); /* the junction itself, not its target */
    (void)_rmdir(MT_DIR "\\dj"); /* a dangling one */
    (void)remove(MT_DIR "\\in");
    static const char *const out[] = {"secret", "new", "new2", "rw", "rwx",
                                      "wf",     "wfa", "af",   "r",  "copy"};
    for (size_t i = 0; i < sizeof out / sizeof *out; i++) {
        char p[256];
        (void)snprintf(p, sizeof p, MT_DIR "_out\\%s", out[i]);
        (void)remove(p);
    }
    (void)_rmdir(MT_DIR "_out\\d");
    (void)velo_file_remove_dir_at(NULL, MT_DIR "_out");
    (void)velo_file_remove_dir_at(NULL, MT_DIR);
}

/* A junction in the PARENT of a write's target, leading out of the root: the
 * open follows it, so a create or truncate there must be refused before the
 * open acts, not after (gitea #1581). Every write path: a writer, a
 * read-write create, write_file (atomic or not), copy_file's destination and
 * make_dir. A junction needs no privilege; skipped where none is made. */
void
test_a_parent_junction_out_of_the_root_is_refused_before_any_write(void)
{
    mt_junction_cleanup();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, MT_DIR "_out", true, 0755));
    g_mt_junction_made = true;
    mt_write(MT_DIR "_out\\secret", "outside");
    mt_write(MT_DIR "\\in", "a longer inside text");
    char out_abs[_MAX_PATH];
    TEST_ASSERT_NOT_NULL(_fullpath(out_abs, MT_DIR "_out", sizeof out_abs));
    char cmd[_MAX_PATH + 64];
    (void)snprintf(cmd, sizeof cmd, "mklink /J " MT_DIR "\\jn \"%s\" >nul 2>&1",
                   out_abs);
    (void)system(cmd);
    (void)snprintf(cmd, sizeof cmd,
                   "mklink /J " MT_DIR "\\dj \"%s_gone\" >nul 2>&1", out_abs);
    (void)system(cmd);
    DWORD attrs = GetFileAttributesA(MT_DIR "\\jn");
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        mt_junction_cleanup();
        TEST_IGNORE_MESSAGE("no junction could be made here");
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_DIR));

    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open_mode(&w, "jn\\secret",
                                                     VELO_FILE_WRITE_TRUNCATE,
                                                     0644));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open_mode(
                              &w, "jn\\new", VELO_FILE_WRITE_EXCLUSIVE, 0644));
    int fd = -1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_open_read_write("jn\\secret", true,
                                                    VELO_FILE_WRITE_TRUNCATE,
                                                    0644, &fd));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_open_read_write("jn\\rw", true,
                                                    VELO_FILE_WRITE_APPEND,
                                                    0644, &fd));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_open_read_write("jn\\rwx", true,
                                                    VELO_FILE_WRITE_EXCLUSIVE,
                                                    0644, &fd));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "jn\\secret", "x", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "jn\\wf", "x", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "jn\\wfa", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_copy_file_at(NULL, "in", "jn\\copy", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_make_dir_at(NULL, "jn\\d", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open_mode(
                              &w, "jn\\new2", VELO_FILE_WRITE_APPEND, 0644));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_append_file_at(NULL, "jn\\af", "x", 1));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_rename_at(NULL, "in", "jn\\r", NULL));
    /* A refusal never tells what lies outside: a parent missing past a
     * junction out, or behind a dangling one, is DENIED, not NOT_FOUND;
     * one missing inside the root is NOT_FOUND. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open_mode(
                              &w, "jn\\no\\x", VELO_FILE_WRITE_TRUNCATE, 0644));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "jn\\no\\x", "x", 1, 0644, true));
    if ((GetFileAttributesA(MT_DIR "\\dj") & FILE_ATTRIBUTE_REPARSE_POINT) !=
        0) {
        TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                              velo_file_writer_open_mode(
                                  &w, "dj\\x", VELO_FILE_WRITE_TRUNCATE, 0644));
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_FILE_DENIED,
            velo_file_make_dir_at(NULL, "dj\\d", false, 0755));
    }
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_writer_open_mode(
                              &w, "no\\x", VELO_FILE_WRITE_TRUNCATE, 0644));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_write_file_at(NULL, "no\\x", "x", 1, 0644, true));

    /* A truncate inside the root still truncates, after its check. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_writer_open_mode(&w, "in", VELO_FILE_WRITE_TRUNCATE, 0644));
    velo_file_writer_close(&w);
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_STRING("", mt_read(MT_DIR "\\in"));
    TEST_ASSERT_EQUAL_STRING("outside", mt_read(MT_DIR "_out\\secret"));
    static const char *const made[] = {MT_DIR "_out\\new", MT_DIR "_out\\rw",
                                       MT_DIR "_out\\rwx", MT_DIR "_out\\wf",
                                       MT_DIR "_out\\wfa", MT_DIR "_out\\copy",
                                       MT_DIR "_out\\d",   MT_DIR "_out\\new2",
                                       MT_DIR "_out\\af",  MT_DIR "_out\\r"};
    for (size_t i = 0; i < sizeof made / sizeof *made; i++) {
        TEST_ASSERT_TRUE_MESSAGE(mt_absent(made[i]), made[i]);
    }
    TEST_ASSERT_EQUAL_size_t(0, mt_dot_entries(MT_DIR "_out"));
    mt_junction_cleanup();
}

/* A read through a junction out of the root answers DENIED whether or not
 * the file out there exists or is a directory: the answer
 * never tells what lies outside (gitea #1587). */
void
test_a_read_through_a_junction_out_of_the_root_never_tells_what_is_there(void)
{
    mt_junction_cleanup();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, MT_DIR "_out", true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_make_dir_at(NULL, MT_DIR "_out\\d", true, 0755));
    g_mt_junction_made = true;
    mt_write(MT_DIR "_out\\secret", "outside");
    mt_write(MT_DIR "\\in", "inside");
    char out_abs[_MAX_PATH];
    TEST_ASSERT_NOT_NULL(_fullpath(out_abs, MT_DIR "_out", sizeof out_abs));
    char cmd[_MAX_PATH + 64];
    (void)snprintf(cmd, sizeof cmd, "mklink /J " MT_DIR "\\jn \"%s\" >nul 2>&1",
                   out_abs);
    (void)system(cmd);
    DWORD attrs = GetFileAttributesA(MT_DIR "\\jn");
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        mt_junction_cleanup();
        TEST_IGNORE_MESSAGE("no junction could be made here");
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_DIR));

    velo_file_reader_t r;
    static const char *const outward[] = {"jn\\secret", "jn\\missing", "jn\\d",
                                          "jn", "jn\\no\\x"};
    for (size_t i = 0; i < sizeof outward / sizeof *outward; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_FILE_DENIED,
                                      velo_file_reader_open(&r, outward[i]),
                                      outward[i]);
    }
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_reader_open(&r, "missing"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_reader_open(&r, "no\\x"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, "in"));
    velo_file_reader_close(&r);
    velo_file_set_root(NULL);
    mt_junction_cleanup();
}

/* stat, meta, a directory listing and a path resolve through a junction out
 * of the root (or a dangling one) never tell what lies outside: absent or
 * DENIED, the same as for a missing name (gitea #1602). */
void
test_stat_meta_and_listing_through_a_junction_out_of_the_root_reveal_nothing(
    void)
{
    mt_junction_cleanup();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, MT_DIR "_out", true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_make_dir_at(NULL, MT_DIR "_out\\d", true, 0755));
    g_mt_junction_made = true;
    mt_write(MT_DIR "_out\\secret", "outside");
    mt_write(MT_DIR "\\in", "inside");
    char out_abs[_MAX_PATH];
    TEST_ASSERT_NOT_NULL(_fullpath(out_abs, MT_DIR "_out", sizeof out_abs));
    char cmd[_MAX_PATH + 64];
    (void)snprintf(cmd, sizeof cmd, "mklink /J " MT_DIR "\\jn \"%s\" >nul 2>&1",
                   out_abs);
    (void)system(cmd);
    (void)snprintf(cmd, sizeof cmd,
                   "mklink /J " MT_DIR "\\dj \"%s_gone\" >nul 2>&1", out_abs);
    (void)system(cmd);
    DWORD attrs = GetFileAttributesA(MT_DIR "\\jn");
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        mt_junction_cleanup();
        TEST_IGNORE_MESSAGE("no junction could be made here");
    }
    bool have_dangling =
        (GetFileAttributesA(MT_DIR "\\dj") & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_DIR));

    static const char *const outward[] = {"jn\\secret", "jn\\d", "jn\\missing",
                                          "dj\\x"};
    for (size_t i = 0; i < sizeof outward / sizeof *outward; i++) {
        const char *p = outward[i];
        if (p[0] == 'd' && !have_dangling) {
            continue;
        }
        velo_file_info_t info;
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                      velo_file_stat_rooted(p, &info), p);
        TEST_ASSERT_FALSE_MESSAGE(info.exists, p);
        velo_file_meta_t meta;
        velo_error_code_t mrc = velo_file_meta_rooted(p, false, &meta);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_FILE_DENIED, mrc, p);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(0, meta.size, p);
    }
    /* The listing and the resolve of the junction itself, and past it. */
    static const char *const dirs[] = {"jn", "jn\\d", "jn\\missing", "dj",
                                       "dj\\x"};
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        if (dirs[i][0] == 'd' && !have_dangling) {
            continue;
        }
        velo_dir_listing_t list;
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_FILE_DENIED,
                                      velo_file_readdir_rooted(dirs[i], &list),
                                      dirs[i]);
        TEST_ASSERT_EQUAL_size_t(0, list.count);
        char resolved[VELO_FILE_PATH_MAX];
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_FILE_DENIED,
            velo_file_root_resolve_path(dirs[i], false, resolved,
                                        sizeof resolved),
            dirs[i]);
    }
    /* What is inside still answers. */
    velo_file_info_t info;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat_rooted("in", &info));
    TEST_ASSERT_TRUE(info.exists);
    velo_file_meta_t meta;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("in", true, &meta));
    velo_dir_listing_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(".", &list));
    velo_file_dir_listing_free(&list);
    velo_file_set_root(NULL);
    mt_junction_cleanup();
}

#else

/* A FIFO never holds copy_file: as the source it is refused by its type,
 * as a destination with no reader the open fails at once. */
void
test_copy_file_never_waits_on_a_fifo(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    TEST_ASSERT_EQUAL_INT(0, mkfifo(MT_DIR "/fifo", 0600));
    mt_write(MT_DIR "/f", "x");
    bool at_dst = true;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_copy_file_at(NULL, MT_DIR "/fifo", MT_DIR "/out", &at_dst));
    TEST_ASSERT_FALSE(at_dst);
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        velo_file_copy_file_at(NULL, MT_DIR "/f", MT_DIR "/fifo", &at_dst));
    TEST_ASSERT_TRUE(at_dst);
    /* With a slow reader the copy blocks per write and completes. */
    char big[256 * 1024];
    memset(big, 'z', sizeof big);
    FILE *bf = fopen(MT_DIR "/big", "wb");
    TEST_ASSERT_NOT_NULL(bf);
    TEST_ASSERT_EQUAL_size_t(sizeof big, fwrite(big, 1, sizeof big, bf));
    fclose(bf);
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        int rfd = open(MT_DIR "/fifo", O_RDONLY);
        long total = 0;
        char buf[4096];
        for (;;) {
            usleep(1000);
            ssize_t got = read(rfd, buf, sizeof buf);
            if (got <= 0) {
                break;
            }
            total += got;
        }
        _exit(total == (long)sizeof big ? 0 : 1);
    }
    /* The reader opens first, so the non-blocking open finds it. */
    int tries = 0;
    velo_error_code_t rc = VELO_ERROR_FILE_OPEN;
    while (tries++ < 500) {
        rc = velo_file_copy_file_at(NULL, MT_DIR "/big", MT_DIR "/fifo", NULL);
        if (rc == VELO_SUCCESS) {
            break;
        }
        usleep(10000);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/big"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/fifo"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/f"));
    TEST_ASSERT_TRUE(mt_absent(MT_DIR "/out"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
}

/* An atomic write replaces a link itself and refuses a device or a FIFO;
 * in place it writes through the link, and a FIFO with no reader fails at
 * once. A write that fails part way leaves the file as it was and no
 * temporary. */
void
test_write_file_links_devices_fifos(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, MT_DIR, true, 0755));
    mt_write(MT_DIR "/target", "target");
    TEST_ASSERT_EQUAL_INT(0, symlink("target", MT_DIR "/link"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/link", "thru", 4, 0644, false));
    TEST_ASSERT_EQUAL_STRING("thru", mt_read(MT_DIR "/target"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/link", "own", 3, 0644, true));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, mt_type(MT_DIR "/link"));
    TEST_ASSERT_EQUAL_STRING("own", mt_read(MT_DIR "/link"));
    TEST_ASSERT_EQUAL_STRING("thru", mt_read(MT_DIR "/target"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_write_file_at(NULL, "/dev/null", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "/dev/null", "x", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(0, mkfifo(MT_DIR "/fifo", 0600));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_write_file_at(NULL, MT_DIR "/fifo", "x", 1, 0644, true));
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, MT_DIR "/fifo", "x", 1, 0644, false));
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_file_append_file_at(NULL, MT_DIR "/fifo", "x", 1));
    /* A write that fails part way (past RLIMIT_FSIZE): the file keeps its
     * old content and the temporary is removed. */
    mt_write(MT_DIR "/old", "old");
    char big[8192];
    memset(big, 'b', sizeof big);
    struct rlimit was;
    TEST_ASSERT_EQUAL_INT(0, getrlimit(RLIMIT_FSIZE, &was));
    struct rlimit capped = was;
    capped.rlim_cur = 4096;
    void (*prev)(int) = signal(SIGXFSZ, SIG_IGN);
    TEST_ASSERT_EQUAL_INT(0, setrlimit(RLIMIT_FSIZE, &capped));
    velo_error_code_t rc = velo_file_write_file_at(NULL, MT_DIR "/old", big,
                                                   sizeof big, 0644, true);
    TEST_ASSERT_EQUAL_INT(0, setrlimit(RLIMIT_FSIZE, &was));
    (void)signal(SIGXFSZ, prev);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN, rc);
    TEST_ASSERT_EQUAL_STRING("old", mt_read(MT_DIR "/old"));
    TEST_ASSERT_EQUAL_size_t(0, mt_dot_entries(MT_DIR));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/old"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/fifo"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/link"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_DIR "/target"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, MT_DIR));
}

#define MT_ROOT "velo_test_mut_root"
#define MT_OUT "velo_test_mut_out"

static void
mt_make_fixture(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, MT_ROOT "/sub", true, 0755));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_make_dir_at(NULL, MT_OUT "/odir", true, 0755));
    mt_write(MT_OUT "/ofile", "secret");
    mt_write(MT_ROOT "/infile", "in");
    TEST_ASSERT_EQUAL_INT(0, symlink("../" MT_OUT "/ofile", MT_ROOT "/lfile"));
    TEST_ASSERT_EQUAL_INT(0, symlink("../" MT_OUT "/odir", MT_ROOT "/ldir"));
}

static void
mt_remove_fixture(void)
{
    (void)velo_file_remove_file_at(NULL, MT_ROOT "/lfile");
    (void)velo_file_remove_file_at(NULL, MT_ROOT "/ldir");
    (void)velo_file_remove_file_at(NULL, MT_ROOT "/infile");
    (void)velo_file_remove_file_at(NULL, MT_ROOT "/copied");
    (void)velo_file_remove_dir_at(NULL, MT_ROOT "/sub/p/q");
    (void)velo_file_remove_dir_at(NULL, MT_ROOT "/sub/p");
    (void)velo_file_remove_dir_at(NULL, MT_ROOT "/sub");
    (void)velo_file_remove_dir_at(NULL, MT_ROOT);
    (void)velo_file_remove_file_at(NULL, MT_OUT "/ofile");
    (void)velo_file_remove_dir_at(NULL, MT_OUT "/odir");
    (void)velo_file_remove_dir_at(NULL, MT_OUT);
}

/* Under a root: everything that leaves it, by `..`, an absolute path or a
 * link, is refused on either side of a two-path call; inside it each call
 * works; a leaf link is acted on itself. Nothing outside changes. */
static void
mt_assert_rooted(void)
{
    bool at_dst = false;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_make_dir_at(NULL, "../x", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_make_dir_at(NULL, "/x", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_make_dir_at(NULL, "ldir/x", false, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_make_dir_at(NULL, "ldir/x/y", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_make_dir_at(NULL, "sub/p/q", true, 0755));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_copy_file_at(NULL, "lfile", "x", &at_dst));
    TEST_ASSERT_FALSE(at_dst);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_copy_file_at(NULL, "infile", "ldir/planted", &at_dst));
    TEST_ASSERT_TRUE(at_dst);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_copy_file_at(NULL, "infile", "lfile", &at_dst));
    TEST_ASSERT_TRUE(at_dst);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_copy_file_at(NULL, "infile", "copied", NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_rename_at(NULL, "infile", "../moved", &at_dst));
    TEST_ASSERT_TRUE(at_dst);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_rename_at(NULL, "../" MT_OUT "/ofile", "got", &at_dst));
    TEST_ASSERT_FALSE(at_dst);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_remove_file_at(NULL, "ldir/../x"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_remove_file_at(NULL, "../x/"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_rename_at(NULL, "../" MT_OUT "/", "y", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_dir_at(NULL, "ldir"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_OPEN,
                          velo_file_remove_dir_at(NULL, ".."));
    velo_file_base_t base = {-1, NULL};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_file_remove_dir_at(&base, "sub"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_rename_at(NULL, "lfile", "sub/lmoved", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "sub/lmoved"));
    TEST_ASSERT_EQUAL_INT(0, symlink("../" MT_OUT "/ofile", MT_ROOT "/lfile"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_dir_at(NULL, "sub/p/q"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_remove_dir_at(NULL, "sub/p"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "copied"));
    /* The whole-file writes: refused out of the root, a link leading out
     * written through by neither; an atomic one replaces the link. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "../x", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "/x", "x", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "ldir/x", "x", 1, 0644, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_write_file_at(NULL, "lfile", "x", 1, 0644, false));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_append_file_at(NULL, "lfile", "x", 1));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_append_file_at(NULL, "ldir/x", "x", 1));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "sub/w", "in", 2, 0644, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_append_file_at(NULL, "sub/w", "!", 1));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_write_file_at(NULL, "lfile", "own", 3, 0644, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "lfile"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, "sub/w"));
    TEST_ASSERT_EQUAL_INT(0, symlink("../" MT_OUT "/ofile", MT_ROOT "/lfile"));
}

void
test_mutations_rooted_both_mechanisms(void)
{
    mt_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_ROOT));
#ifdef __linux__
    TEST_ASSERT_TRUE(velo_file_root_is_kernel_enforced());
#endif
    mt_assert_rooted();
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(MT_ROOT));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    mt_assert_rooted();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_STRING("secret", mt_read(MT_OUT "/ofile"));
    TEST_ASSERT_TRUE(mt_absent("moved"));
    TEST_ASSERT_TRUE(mt_absent(MT_OUT "/odir/x"));
    TEST_ASSERT_TRUE(mt_absent(MT_OUT "/odir/planted"));
    mt_remove_fixture();
}

/* Removing or renaming a link acts on the link: its target stays. */
void
test_a_leaf_link_is_never_followed(void)
{
    mt_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_remove_dir_at(NULL, MT_ROOT "/ldir"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_ROOT "/ldir"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, mt_type(MT_OUT "/odir"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_remove_file_at(NULL, MT_ROOT "/lfile"));
    TEST_ASSERT_EQUAL_STRING("secret", mt_read(MT_OUT "/ofile"));
    mt_remove_fixture();
}

#endif /* !_WIN32 */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mutations_without_a_root);
    RUN_TEST(test_copy_file_takes_the_source_perm);
    RUN_TEST(test_mutations_against_a_base);
    RUN_TEST(test_write_file_without_a_root);
#if defined(_WIN32)
    RUN_TEST(test_dot_names_never_alias_the_parent);
    RUN_TEST(test_a_leaf_link_out_of_the_root_is_refused);
    RUN_TEST(
        test_a_parent_junction_out_of_the_root_is_refused_before_any_write);
    RUN_TEST(
        test_a_read_through_a_junction_out_of_the_root_never_tells_what_is_there);
    RUN_TEST(
        test_stat_meta_and_listing_through_a_junction_out_of_the_root_reveal_nothing);
#else
    RUN_TEST(test_copy_file_never_waits_on_a_fifo);
    RUN_TEST(test_write_file_links_devices_fifos);
    RUN_TEST(test_mutations_rooted_both_mechanisms);
    RUN_TEST(test_a_leaf_link_is_never_followed);
#endif
    return UNITY_END();
}
