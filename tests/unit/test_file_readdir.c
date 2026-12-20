/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_readdir.c
 * @brief `velo_file_readdir_rooted` -- the directory-enumeration surface
 * (backlog #80 slice 80-3), policy-following under --file-root exactly as
 * @ref velo_file_reader_open is (docs/file-root.md): it reuses that same
 * chokepoint (`velo_file_root_open`, POSIX) rather than re-deriving the
 * check, so these pins are also indirect coverage of that reuse.
 *
 * POSIX-only, and EXCLUDED from the Windows build entirely
 * (tests/unit/CMakeLists.txt, the test_log.c precedent) rather than guarded
 * in-file: every escape fixture below plants a real symlink(2), which has no
 * portable equivalent to build here on Windows. The Windows ARM of
 * `velo_file_readdir_rooted` itself (FindFirstFileA/FindNextFileA over
 * `velo_file_root_resolve_path`'s validated path) still COMPILES under
 * `tools/win_build.sh` — that gate is compile-only, matching its
 * `tsan_build` sibling, and it shares the resolver `test_ipc.c`'s own
 * --file-root pins already exercise for a different caller — this file is
 * only the TEST that is POSIX-only, not the code under test.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h> /* mkdir (the fixture directories below) */
#include <unistd.h>   /* symlink, rmdir, unsetenv */

#include "velo/file.h"

#include "unity.h"

#define RD_ROOT "velo_test_readdir_root"
#define RD_OUTSIDE_DIR "velo_test_readdir_outside_dir"

void
setUp(void)
{
}

void
tearDown(void)
{
    /* Mirrors test_file.c's identical tearDown (backlog #80 slice 80-1): an
     * explicit velo_file_set_root call — even NULL — always finalises the
     * seam's config-state machine, and running it after EVERY test keeps the
     * sandbox from leaking into an unrelated one regardless of run order. */
    velo_file_set_root(NULL);
    unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK");
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(fputs(data, f) >= 0);
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

static bool
listing_has(const velo_dir_listing_t *l, const char *name, bool *is_dir_out)
{
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->entries[i].name, name) == 0) {
            if (is_dir_out != NULL) {
                *is_dir_out = l->entries[i].is_dir;
            }
            return true;
        }
    }
    return false;
}

/* mkdir(RD_ROOT), a file and a subdirectory inside it, a sibling OUTSIDE it,
 * and two symlinks planted INSIDE the root: one escaping to the outside
 * sibling (the leaf-escape pin), one pointing at the root's OWN subdirectory
 * (the type-marker pin — is_dir must read false for it regardless). Mirrors
 * test_file.c's fr_make_fixture shape. */
static void
rd_make_fixture(void)
{
    mkdir(RD_ROOT, 0700);
    mkdir(RD_ROOT "/subdir", 0700);
    write_file(RD_ROOT "/a.txt", "a");
    write_file(RD_ROOT "/b.txt", "b");
    mkdir(RD_OUTSIDE_DIR, 0700);
    remove(RD_ROOT "/escape_link");
    TEST_ASSERT_EQUAL_INT(
        0, symlink("../" RD_OUTSIDE_DIR, RD_ROOT "/escape_link"));
    remove(RD_ROOT "/link_to_subdir");
    TEST_ASSERT_EQUAL_INT(0, symlink("subdir", RD_ROOT "/link_to_subdir"));
}

void
test_no_root_lists_cwd(void)
{
    rd_make_fixture();
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(RD_ROOT, &l));
    bool isdir = false;
    TEST_ASSERT_TRUE(listing_has(&l, "subdir", &isdir));
    TEST_ASSERT_TRUE(isdir);
    TEST_ASSERT_TRUE(listing_has(&l, "a.txt", &isdir));
    TEST_ASSERT_FALSE(isdir);
    /* "." and ".." are pseudo-entries, never reported. */
    TEST_ASSERT_FALSE(listing_has(&l, ".", NULL));
    TEST_ASSERT_FALSE(listing_has(&l, "..", NULL));
    velo_file_dir_listing_free(&l);
}

void
test_rooted_lists_inside(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    /* "." under an active root names the root itself (DEC-80-4: a relative
     * path resolves against the root, never the process cwd). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(".", &l));
    bool isdir = false;
    TEST_ASSERT_TRUE(listing_has(&l, "subdir", &isdir));
    TEST_ASSERT_TRUE(isdir);
    TEST_ASSERT_TRUE(listing_has(&l, "a.txt", &isdir));
    TEST_ASSERT_FALSE(isdir);
    TEST_ASSERT_TRUE(listing_has(&l, "b.txt", NULL));
    velo_file_dir_listing_free(&l);
}

void
test_rooted_subdirectory_is_empty(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted("subdir", &l));
    TEST_ASSERT_EQUAL_size_t(0, l.count);
    TEST_ASSERT_NULL(l.entries);
    velo_file_dir_listing_free(&l);
}

void
test_rooted_refuses_absolute(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_readdir_rooted("/etc", &l));
    TEST_ASSERT_EQUAL_size_t(0, l.count);
    TEST_ASSERT_NULL(l.entries);
}

void
test_rooted_refuses_dotdot_escape(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_readdir_rooted("../" RD_OUTSIDE_DIR, &l));
}

/* The default arm: whichever mechanism this box actually runs (kernel
 * openat2/RESOLVE_BENEATH, or the portable fallback if the box downgraded).
 */
void
test_rooted_refuses_symlink_escape(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_readdir_rooted("escape_link", &l));
}

/* The SAME escape, forced onto the portable resolve-then-prefix-check arm —
 * the one 80-1's B1 finding shows is not automatically safe the way the
 * kernel arm is, so this is the pin that actually exercises
 * velo_file_root_check_joined's realpath-then-compare path for a directory
 * open rather than trusting the kernel arm's result for both. */
void
test_rooted_refuses_symlink_escape_forced_fallback(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_readdir_rooted("escape_link", &l));
}

/* The type marker never resolves a symlink, even to a real, INSIDE-the-root
 * directory (file.h's doc comment on velo_file_readdir_rooted): without
 * this, a symlink to a directory OUTSIDE the root would let a listing leak
 * "that path exists and is a directory" with no open of its own. */
void
test_type_marker_never_follows_a_symlink(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(".", &l));
    bool isdir = true;
    TEST_ASSERT_TRUE(listing_has(&l, "link_to_subdir", &isdir));
    TEST_ASSERT_FALSE(isdir); /* a symlink, even one to a real directory */
    velo_file_dir_listing_free(&l);
}

/* The type of the entry itself, which fs.list_dir reports: a link to a
 * directory, or one escaping the root, is SYMLINK and never its target. */
static velo_file_type_t
listing_type(const velo_dir_listing_t *l, const char *name)
{
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->entries[i].name, name) == 0) {
            return l->entries[i].type;
        }
    }
    TEST_FAIL_MESSAGE(name);
    return VELO_FILE_TYPE_OTHER;
}

void
test_entry_type_is_the_entry_itself(void)
{
    rd_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(RD_ROOT));
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_readdir_rooted(".", &l));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, listing_type(&l, "a.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, listing_type(&l, "subdir"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_SYMLINK,
                          listing_type(&l, "link_to_subdir"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_SYMLINK,
                          listing_type(&l, "escape_link"));
    velo_file_dir_listing_free(&l);
}

void
test_not_a_directory_is_not_dir_error(void)
{
    rd_make_fixture();
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_readdir_rooted(RD_ROOT "/a.txt", &l));
}

void
test_missing_path_is_not_found_error(void)
{
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_readdir_rooted("velo_test_readdir_no_such_dir", &l));
}

void
test_empty_directory_is_success_with_zero_count(void)
{
    mkdir("velo_test_readdir_empty", 0700);
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_readdir_rooted("velo_test_readdir_empty", &l));
    TEST_ASSERT_EQUAL_size_t(0, l.count);
    TEST_ASSERT_NULL(l.entries);
    velo_file_dir_listing_free(&l);
    rmdir("velo_test_readdir_empty");
}

void
test_null_arguments_are_rejected(void)
{
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_file_readdir_rooted(NULL, &l));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_file_readdir_rooted(".", NULL));
}

void
test_free_is_null_safe_and_idempotent(void)
{
    velo_file_dir_listing_free(NULL); /* must not crash */
    velo_dir_listing_t l = {.entries = NULL, .count = 0};
    velo_file_dir_listing_free(&l); /* freeing an already-empty listing */
    TEST_ASSERT_NULL(l.entries);
    TEST_ASSERT_EQUAL_size_t(0, l.count);
}

/* Forces the internal array to grow past its initial capacity more than
 * once (16 -> 32 -> 64), and that every one of the 50 names round-trips. */
void
test_many_entries_grows_the_array(void)
{
    mkdir("velo_test_readdir_many", 0700);
    char path[64];
    for (int i = 0; i < 50; i++) {
        snprintf(path, sizeof path, "velo_test_readdir_many/f%02d", i);
        write_file(path, "x");
    }
    velo_dir_listing_t l;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_readdir_rooted("velo_test_readdir_many", &l));
    TEST_ASSERT_EQUAL_size_t(50, l.count);
    for (int i = 0; i < 50; i++) {
        snprintf(path, sizeof path, "f%02d", i);
        TEST_ASSERT_TRUE(listing_has(&l, path, NULL));
    }
    velo_file_dir_listing_free(&l);
    for (int i = 0; i < 50; i++) {
        snprintf(path, sizeof path, "velo_test_readdir_many/f%02d", i);
        remove(path);
    }
    rmdir("velo_test_readdir_many");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_root_lists_cwd);
    RUN_TEST(test_rooted_lists_inside);
    RUN_TEST(test_rooted_subdirectory_is_empty);
    RUN_TEST(test_rooted_refuses_absolute);
    RUN_TEST(test_rooted_refuses_dotdot_escape);
    RUN_TEST(test_rooted_refuses_symlink_escape);
    RUN_TEST(test_rooted_refuses_symlink_escape_forced_fallback);
    RUN_TEST(test_type_marker_never_follows_a_symlink);
    RUN_TEST(test_entry_type_is_the_entry_itself);
    RUN_TEST(test_not_a_directory_is_not_dir_error);
    RUN_TEST(test_missing_path_is_not_found_error);
    RUN_TEST(test_empty_directory_is_success_with_zero_count);
    RUN_TEST(test_null_arguments_are_rejected);
    RUN_TEST(test_free_is_null_safe_and_idempotent);
    RUN_TEST(test_many_entries_grows_the_array);
    return UNITY_END();
}
