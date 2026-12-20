/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_velo_case.c
 * @brief Pins tests/test_velo_case.h's group lookup: a group may be one
 * `<group>.velo` file or a `<group>/` directory of them, and a case name must
 * be unique across the WHOLE group.
 *
 * The duplicate refusal is the reason velo_case exists in the shape it has
 * (see velo__case_scan): a second case of an existing name silently loaded
 * the first one and asserted nothing about the program its author wrote.
 * Splitting `codegen` into a directory (2026-10-13) moved that risk across
 * files, so these rows PLANT a duplicate in a second file and require the
 * lookup to refuse it — and to find the case again once the plant is gone.
 * The fixtures are written to a scratch directory under the cwd; the real
 * corpus is only read (one row proves the split `codegen` group resolves).
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <sys/stat.h> /* mkdir */
#include <unistd.h>   /* getpid, rmdir, unlink */
#endif

#include "test_velo_case.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

#if !defined(_WIN32)

#define PIN_PATH_MAX 512

/* The per-process fixture root (`velo_case_pin_<pid>`): ctest -j runs test
 * binaries side by side in one cwd, so the name must not collide. */
static char g_root[PIN_PATH_MAX];

static void
pin_write(const char *rel, const char *text)
{
    char path[PIN_PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/%s", g_root, rel);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof path);
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, path);
    TEST_ASSERT_EQUAL_INT(1, fputs(text, fp) >= 0);
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));
}

static void
pin_remove(const char *rel)
{
    char path[PIN_PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/%s", g_root, rel);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof path);
    (void)unlink(path);
}

/* A fresh fixture: `<root>/grp/` holding two member files and a non-.velo
 * file that must be ignored. */
static void
pin_setup_dir_group(void)
{
    int n =
        snprintf(g_root, sizeof g_root, "velo_case_pin_%ld", (long)getpid());
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof g_root);
    (void)mkdir(g_root, 0700);
    char dir[PIN_PATH_MAX];
    n = snprintf(dir, sizeof dir, "%s/grp", g_root);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof dir);
    (void)mkdir(dir, 0700);
    pin_write("grp/a.velo", "# header of a\n\n# @case alpha\nA1\nA2\n"
                            "# @case beta\nB1\n");
    pin_write("grp/b.velo", "# header of b\n\n# @case gamma\nG1\n");
    pin_write("grp/notes.txt", "# @case alpha\nnot a member\n");
}

static void
pin_teardown(void)
{
    pin_remove("grp/a.velo");
    pin_remove("grp/b.velo");
    pin_remove("grp/c.velo");
    pin_remove("grp/notes.txt");
    pin_remove("grp.velo");
    char dir[PIN_PATH_MAX];
    int n = snprintf(dir, sizeof dir, "%s/grp", g_root);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof dir);
    (void)rmdir(dir);
    (void)rmdir(g_root);
}

/* Every member file is searched; a case ends at the next marker OR at the end
 * of its OWN file (never running on into the next member's header). */
static void
test_velo_case_dir_group_resolves_every_member(void)
{
    pin_setup_dir_group();
    char *a = velo__case_in(g_root, "grp", "alpha");
    char *b = velo__case_in(g_root, "grp", "beta");
    char *g = velo__case_in(g_root, "grp", "gamma");
    char *none = velo__case_in(g_root, "grp", "delta");
    pin_teardown();
    TEST_ASSERT_EQUAL_STRING("A1\nA2\n", a);
    TEST_ASSERT_EQUAL_STRING("B1\n", b);
    TEST_ASSERT_EQUAL_STRING("G1\n", g);
    TEST_ASSERT_NULL(none);
    free(a);
    free(b);
    free(g);
}

/* THE PLANTED DUPLICATE: the same name in a second file of the directory is
 * refused (NULL), exactly like a duplicate inside one file — and removing
 * the plant makes the original load again, so the NULL is the duplicate's
 * doing and not a broken fixture. */
static void
test_velo_case_dir_duplicate_across_files_is_refused(void)
{
    pin_setup_dir_group();
    char *before = velo__case_in(g_root, "grp", "gamma");
    pin_write("grp/c.velo", "# @case gamma\nPLANTED\n");
    char *dup = velo__case_in(g_root, "grp", "gamma");
    char *other = velo__case_in(g_root, "grp", "alpha");
    pin_remove("grp/c.velo");
    char *after = velo__case_in(g_root, "grp", "gamma");
    pin_teardown();
    TEST_ASSERT_EQUAL_STRING("G1\n", before);
    TEST_ASSERT_NULL_MESSAGE(dup, "a name in two member files must be "
                                  "refused, not resolved to either copy");
    TEST_ASSERT_EQUAL_STRING("A1\nA2\n", other);
    TEST_ASSERT_EQUAL_STRING("G1\n", after);
    free(before);
    free(other);
    free(after);
}

/* A duplicate inside ONE member file is still refused (the original belt). */
static void
test_velo_case_dir_duplicate_within_a_file_is_refused(void)
{
    pin_setup_dir_group();
    pin_write("grp/b.velo", "# @case gamma\nG1\n# @case gamma\nG2\n");
    char *dup = velo__case_in(g_root, "grp", "gamma");
    pin_teardown();
    TEST_ASSERT_NULL(dup);
}

/* The file form and the directory form of one group are ONE group: a name in
 * both `grp.velo` and `grp/` is a duplicate too, so a stale file left beside
 * the directory cannot shadow it silently. The file form alone still works. */
static void
test_velo_case_file_and_dir_form_one_group(void)
{
    pin_setup_dir_group();
    pin_write("grp.velo", "# @case solo\nS1\n");
    char *solo = velo__case_in(g_root, "grp", "solo");
    pin_write("grp.velo", "# @case alpha\nSHADOW\n");
    char *dup = velo__case_in(g_root, "grp", "alpha");
    pin_teardown();
    TEST_ASSERT_EQUAL_STRING("S1\n", solo);
    TEST_ASSERT_NULL(dup);
    free(solo);
}

/* The real corpus: the split `codegen` group resolves through velo_case (the
 * entry every lang test calls), first case of its first file included. */
static void
test_velo_case_real_codegen_group(void)
{
    char *src = velo_case("codegen", "arithmetic");
    TEST_ASSERT_NOT_NULL(src);
    TEST_ASSERT_NOT_NULL(strstr(src, "task main() -> int:"));
    free(src);
    TEST_ASSERT_NULL(velo_case("codegen", "no_such_case_anywhere"));
}

#else

static void
test_velo_case_posix_only(void)
{
    TEST_IGNORE_MESSAGE("the fixture rows write a scratch directory with "
                        "POSIX mkdir/rmdir; wine exercises the directory "
                        "form through the lang suites instead");
}

#endif /* !_WIN32 */

int
main(void)
{
    UNITY_BEGIN();
#if !defined(_WIN32)
    RUN_TEST(test_velo_case_dir_group_resolves_every_member);
    RUN_TEST(test_velo_case_dir_duplicate_across_files_is_refused);
    RUN_TEST(test_velo_case_dir_duplicate_within_a_file_is_refused);
    RUN_TEST(test_velo_case_file_and_dir_form_one_group);
    RUN_TEST(test_velo_case_real_codegen_group);
#else
    RUN_TEST(test_velo_case_posix_only);
#endif
    return UNITY_END();
}
