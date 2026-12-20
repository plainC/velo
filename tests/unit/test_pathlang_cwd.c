/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_pathlang_cwd.c
 * @brief The session cwd (backlog #80 slice 80-4) -- `path.cwd_get`/
 * `cwd_set`/`cwd_display`, the `@native` surface `cd`/`pwd`/a bare `ls` share,
 * at the C layer both backends reach through ONE symbol (pathlang.h/.c).
 * The state is the current session's cwd (velo/session.h), so where `cd`
 * went is read the way every file function reads it: a relative stat of a
 * marker only that directory holds (gitea #2199).
 *
 * A LANGUAGE-LEVEL parity case cannot catch a wrong answer here, the same
 * reason test_pathlang_dir.c gives: the VM's `fn` and the C backend's `cname`
 * both end in this same C, so an absolute assertion at this layer is the only
 * thing that can. This is also the SECURITY-CENTRAL suite for `cd`'s escape
 * prevention -- velo_pathlang_cwd_set_bytes over velo_session_chdir_flags,
 * and this file is its adversarial pin.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/file.h" /* velo_file_set_root -- the --file-root pins below */
#include "velo/lang/cgobj.h"    /* velo_cgstr's concrete layout */
#include "velo/lang/pathlang.h" /* the rows under test */
#include "velo/session.h"       /* the put-back a shell subshell does */

#include "unity.h"

#ifdef _WIN32
#include <direct.h> /* _mkdir, _getcwd, _rmdir */
static int
test_mkdir(const char *path)
{
    return _mkdir(path);
}
static char *
test_getcwd(char *buf, size_t size)
{
    return _getcwd(buf, (int)size);
}
static int
test_rmdir(const char *path)
{
    return _rmdir(path);
}
#else
#include <sys/stat.h> /* mkdir */
#include <unistd.h>   /* getcwd, rmdir -- POSIX-only, guarded above */
static int
test_mkdir(const char *path)
{
    return mkdir(path, 0700);
}
static char *
test_getcwd(char *buf, size_t size)
{
    return getcwd(buf, size);
}
static int
test_rmdir(const char *path)
{
    return rmdir(path);
}
#endif

#define PC_ROOT "velo_test_pathlang_cwd_root"
#define PC_OUTSIDE "velo_test_pathlang_cwd_outside"

/* set()'s C-backend arg shape -- velo_cgstr*, the SAME construction point
 * test_pathlang_dir.c's request() gives dir_request. */
static int64_t
set_cwd(const char *arg)
{
    velo_cgstr s = {arg, (int64_t)strlen(arg)};
    return velo_pathlang_cwd_set((struct velo_cgstr *)&s);
}

static void
assert_cwd_get_is_dot(void)
{
    size_t len = 0;
    const char *bytes = velo_pathlang_cwd_get_bytes(&len);
    TEST_ASSERT_NOT_NULL(bytes);
    TEST_ASSERT_EQUAL_size_t(1, len);
    TEST_ASSERT_EQUAL_MEMORY(".", bytes, 1);

    /* The two-symbol str-return pin: the C backend's cname must agree with
     * the VM's bytes sibling, exactly as test_pathlang_dir.c pins for
     * dir_name and test_lang_debug.c pins for debug.frame_name. */
    velo_arena_t arena;
    velo_arena_init(&arena, 256);
    velo_cgstr *cg = velo_pathlang_cwd_get(&arena);
    TEST_ASSERT_NOT_NULL(cg);
    TEST_ASSERT_EQUAL_size_t(1, (size_t)cg->velo__len);
    TEST_ASSERT_EQUAL_MEMORY(".", cg->velo__bytes, 1);
    velo_arena_fini(&arena);
}

/* The session cwd holds @p marker (a relative name, as any open resolves
 * it) and none of the other markers: the fixture's directories each hold
 * one. "." is the process cwd's, which holds PC_ROOT. */
static void
assert_in(const char *marker)
{
    static const char *const all[] = {PC_ROOT, "root_marker.txt",
                                      "sub_marker.txt"};
    assert_cwd_get_is_dot();
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        velo_file_info_t info;
        bool seen =
            velo_file_stat_rooted(all[i], &info) == VELO_SUCCESS && info.exists;
        TEST_ASSERT_EQUAL_MESSAGE(strcmp(all[i], marker) == 0, seen, all[i]);
    }
}

static void
assert_cwd_display_is(const char *expected)
{
    size_t len = 0;
    const char *bytes = velo_pathlang_cwd_display_bytes(&len);
    TEST_ASSERT_NOT_NULL(bytes);
    TEST_ASSERT_EQUAL_size_t(strlen(expected), len);
    if (len > 0) {
        TEST_ASSERT_EQUAL_MEMORY(expected, bytes, len);
    }

    velo_arena_t arena;
    velo_arena_init(&arena, 256);
    velo_cgstr *cg = velo_pathlang_cwd_display(&arena);
    TEST_ASSERT_NOT_NULL(cg);
    TEST_ASSERT_EQUAL_size_t(strlen(expected), (size_t)cg->velo__len);
    if (cg->velo__len > 0) {
        TEST_ASSERT_EQUAL_MEMORY(expected, cg->velo__bytes,
                                 (size_t)cg->velo__len);
    }
    velo_arena_fini(&arena);
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(fputs(data, f) >= 0);
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

static void
pc_make_fixture(void)
{
    test_mkdir(PC_ROOT);        /* may already exist */
    test_mkdir(PC_ROOT "/sub"); /* may already exist */
    write_file(PC_ROOT "/afile.txt", "x");
    write_file(PC_ROOT "/root_marker.txt", "r");
    write_file(PC_ROOT "/sub/sub_marker.txt", "s");
    test_mkdir(PC_OUTSIDE); /* a REAL directory just outside the root, for
                                the escape-prevention pins below -- may
                                already exist */
}

void
setUp(void)
{
    /* Every test starts from the default cwd, regardless of what an earlier
     * test committed -- the session cwd is a process global with no other
     * reset hook, so a bare "" reset (the same one a bare `cd` sends) is the
     * isolation seam. */
    TEST_ASSERT_EQUAL_INT64(0, velo_pathlang_cwd_set_bytes("", 0));
}

void
tearDown(void)
{
    /* Unconditional, mirroring test_pathlang_dir.c's identical tearDown. */
    velo_file_set_root(NULL);
    velo_pathlang_cwd_set_bytes("", 0);
}

void
test_default_cwd_is_dot(void)
{
    pc_make_fixture();
    assert_in(PC_ROOT);
}

void
test_set_into_existing_subdir_succeeds(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub"));
    assert_in("sub_marker.txt");
}

void
test_bare_reset_returns_to_root(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub"));
    assert_in("sub_marker.txt");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("")); /* a bare `cd` */
    assert_in("root_marker.txt");
}

/* THE HEADLINE PIN: ".." AT THE LOGICAL ROOT STAYS AT THE ROOT, never an
 * error -- DEC-80-6's cd/pwd model gives no meaning to a root's own parent,
 * and the security check (velo_file_stat_rooted) never even runs on a
 * request that never leaves what the cwd already represents. */
void
test_dotdot_at_root_stays_at_root(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(".."));
    assert_in("root_marker.txt");
    /* Any number of leading ".."s clamps the same way. */
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("../../.."));
    assert_in("root_marker.txt");
}

void
test_dotdot_from_subdir_returns_to_root(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub"));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(".."));
    assert_in("root_marker.txt");
}

void
test_multi_segment_join_with_embedded_dotdot(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub/../sub"));
    assert_in("sub_marker.txt");
}

/* THE ESCAPE-PREVENTION PIN: a REAL directory sits one level above the root
 * (PC_OUTSIDE), and `cd ../<that name>` cannot reach it -- the clamp already
 * absorbed the ".." at the root, so the request becomes an ordinary
 * root-relative name that does not exist under the root, and
 * velo_file_stat_rooted answers exactly as it would for any other absent
 * name (indistinguishable from "not there", by construction -- this IS the
 * security property, not a missing diagnostic). */
void
test_escape_attempt_reads_as_missing(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(-2, set_cwd("../" PC_OUTSIDE));
    assert_in("root_marker.txt"); /* refused: cwd UNCHANGED */
}

void
test_missing_target_is_minus_two(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(-2, set_cwd("no_such_subdir_here"));
    assert_in("root_marker.txt");
}

void
test_file_target_is_minus_three(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(-3, set_cwd("afile.txt"));
    assert_in("root_marker.txt");
}

void
test_absolute_refused_when_rooted(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(-1, set_cwd("/etc"));
    assert_in("root_marker.txt");
    /* An absolute path that would (if rebased) land INSIDE the root is
     * refused just the same -- DEC-80-4(b)'s "no rebasing, ever", extended
     * to `cd` exactly as 80-1..80-3 extended it to open()/dir_request(). */
    TEST_ASSERT_EQUAL_INT64(-1, set_cwd("/" PC_ROOT "/sub"));
    assert_in("root_marker.txt");
}

void
test_absolute_accepted_when_unrooted(void)
{
    pc_make_fixture();
    char cwd[4096];
    TEST_ASSERT_NOT_NULL(test_getcwd(cwd, sizeof cwd));
    char abs_root[8192];
    snprintf(abs_root, sizeof abs_root, "%s/%s", cwd, PC_ROOT);

    /* No root active: a genuinely ABSOLUTE argument is an ordinary OS path,
     * exactly as a real shell's `cd`, never rebased against anything. */
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(abs_root));
    assert_in("root_marker.txt");
}

/* THE REVIEW BLOCKER'S FIRST PIN: an absolute cwd followed by a RELATIVE
 * `cd` must stay absolute. cwd_join_clamped used to drop the leading '/'
 * marker (it read as an ordinary empty path component and was silently
 * discarded), so the composed result was a bare relative string -- which
 * could then "successfully" `cd` into an unrelated directory that happened
 * to exist under the real process cwd, with pwd reporting the wrong place
 * and no error anywhere. Unrooted only: rooted refuses an absolute `cd`
 * argument outright, so the session cwd is never absolute while a root is
 * active, and this corruption could never reach the sandboxed case. */
void
test_absolute_base_then_relative_cd_stays_absolute(void)
{
    pc_make_fixture();
    char cwd[4096];
    TEST_ASSERT_NOT_NULL(test_getcwd(cwd, sizeof cwd));
    char abs_root[8192];
    snprintf(abs_root, sizeof abs_root, "%s/%s", cwd, PC_ROOT);
    char abs_sub[8200];
    snprintf(abs_sub, sizeof abs_sub, "%s/sub", abs_root);

    TEST_ASSERT_EQUAL_INT64(0, set_cwd(abs_root)); /* an absolute `cd` */
    assert_in("root_marker.txt");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub")); /* then a RELATIVE one */
    assert_in("sub_marker.txt"); /* under abs_root, not the process cwd */
}

/* THE REVIEW BLOCKER'S SECOND PIN: an absolute cwd followed by `cd ..` must
 * report the absolute PARENT, not a relative string -- the exact "cd .."
 * shape the report's own repro named. */
void
test_absolute_base_then_dotdot_stays_absolute(void)
{
    pc_make_fixture();
    char cwd[4096];
    TEST_ASSERT_NOT_NULL(test_getcwd(cwd, sizeof cwd));
    char abs_root[8192];
    snprintf(abs_root, sizeof abs_root, "%s/%s", cwd, PC_ROOT);
    char abs_sub[8200];
    snprintf(abs_sub, sizeof abs_sub, "%s/sub", abs_root);

    TEST_ASSERT_EQUAL_INT64(0, set_cwd(abs_sub)); /* an absolute `cd`,
                                                       straight into a
                                                       subdirectory */
    assert_in("sub_marker.txt");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("..")); /* the corrupting case */
    assert_in("root_marker.txt");              /* the absolute PARENT */
}

/* pwd's PRESENTATION, chroot-style: "/" for the root, "/sub" for a
 * subdirectory -- never the real OS path, which a sandboxed session should
 * not need to know. */
void
test_display_is_chroot_style_when_rooted(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    assert_cwd_display_is("/");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub"));
    assert_cwd_display_is("/sub");
}

/* pwd's PRESENTATION when unrooted: the REAL OS absolute path -- DEC-80-6's
 * "no cwd notion, so the honest answer is the process's own" rule, applied
 * to display. Compared against the test binary's own getcwd() rather than a
 * literal string, since the fixture directory's absolute location depends on
 * where the suite runs. */
void
test_display_is_real_absolute_path_when_unrooted(void)
{
    char cwd[4096];
    TEST_ASSERT_NOT_NULL(test_getcwd(cwd, sizeof cwd));
    assert_cwd_display_is(cwd);
}

/* The `str`-arg native's NULL-cgstr defensive arm (never reachable from real
 * velo code -- a `str` argument is never a null pointer -- but every other
 * str-arg native in this file treats it as a hard "cannot resolve", and this
 * one should not silently behave like an empty-string reset instead). */
void
test_null_cgstr_does_not_reset(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(PC_ROOT));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("sub"));
    TEST_ASSERT_EQUAL_INT64(-2, velo_pathlang_cwd_set(NULL));
    assert_in("sub_marker.txt"); /* unchanged */
}

/* Unrooted, `..` is the real parent: the process cwd is no root (#2199). */
void
test_dotdot_unrooted_reaches_the_parent(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(PC_ROOT "/sub"));
    assert_in("sub_marker.txt");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(".."));
    assert_in("root_marker.txt");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(".."));
    assert_in(PC_ROOT);
}

/* A taken record is put back as it was, even once the cwd has moved on. */
void
test_a_taken_cwd_is_put_back(void)
{
    pc_make_fixture();
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(PC_ROOT "/sub"));
    velo_session_cwd_t *held = velo_session_cwd_acquire();
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(".."));
    assert_in("root_marker.txt");
    velo_session_cwd_restore(NULL, held);
    velo_session_cwd_release(held);
    assert_in("sub_marker.txt");
}

/* A cwd whose directory was removed fails a relative name: it never falls
 * back to the process cwd, which holds PC_ROOT (#2199). */
void
test_a_removed_cwd_never_falls_back(void)
{
    pc_make_fixture();
    test_mkdir(PC_ROOT "/gone");
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(PC_ROOT "/gone"));
    TEST_ASSERT_EQUAL_INT(0, test_rmdir(PC_ROOT "/gone"));
    velo_file_info_t info;
    bool seen =
        velo_file_stat_rooted(PC_ROOT, &info) == VELO_SUCCESS && info.exists;
    TEST_ASSERT_FALSE(seen);
    seen = velo_file_stat_rooted("root_marker.txt", &info) == VELO_SUCCESS &&
           info.exists;
    TEST_ASSERT_FALSE(seen);
    /* A move within it keeps its own name: never the kernel's " (deleted)"
     * a descriptor's path reads back with. */
#if defined(__linux__)
    TEST_ASSERT_EQUAL_INT64(0, set_cwd("."));
#endif
    if (set_cwd(".") == 0) {
        size_t len = 0;
        const char *shown = velo_pathlang_cwd_display_bytes(&len);
        TEST_ASSERT_NULL(strstr(shown, "(deleted)"));
    }
}

#if !defined(_WIN32)
/* A directory nobody may search is refused, not entered: no relative name
 * or child could use it. Root searches everything, so it proves nothing. */
void
test_an_unsearchable_directory_is_refused(void)
{
    if (geteuid() == 0) {
        TEST_IGNORE_MESSAGE("root may search any directory");
    }
    pc_make_fixture();
    test_mkdir(PC_ROOT "/shut");
    TEST_ASSERT_EQUAL_INT(0, chmod(PC_ROOT "/shut", 0600));
    TEST_ASSERT_EQUAL_INT64(0, set_cwd(PC_ROOT));
    int64_t rc = set_cwd("shut");
    TEST_ASSERT_EQUAL_INT(0, chmod(PC_ROOT "/shut", 0700));
    TEST_ASSERT_EQUAL_INT64(-4, rc);
    assert_in("root_marker.txt");
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_default_cwd_is_dot);
    RUN_TEST(test_set_into_existing_subdir_succeeds);
    RUN_TEST(test_bare_reset_returns_to_root);
    RUN_TEST(test_dotdot_at_root_stays_at_root);
    RUN_TEST(test_dotdot_from_subdir_returns_to_root);
    RUN_TEST(test_multi_segment_join_with_embedded_dotdot);
    RUN_TEST(test_escape_attempt_reads_as_missing);
    RUN_TEST(test_missing_target_is_minus_two);
    RUN_TEST(test_file_target_is_minus_three);
    RUN_TEST(test_absolute_refused_when_rooted);
    RUN_TEST(test_absolute_accepted_when_unrooted);
    RUN_TEST(test_absolute_base_then_relative_cd_stays_absolute);
    RUN_TEST(test_absolute_base_then_dotdot_stays_absolute);
    RUN_TEST(test_display_is_chroot_style_when_rooted);
    RUN_TEST(test_display_is_real_absolute_path_when_unrooted);
    RUN_TEST(test_null_cgstr_does_not_reset);
    RUN_TEST(test_dotdot_unrooted_reaches_the_parent);
    RUN_TEST(test_a_taken_cwd_is_put_back);
    RUN_TEST(test_a_removed_cwd_never_falls_back);
#if !defined(_WIN32)
    RUN_TEST(test_an_unsearchable_directory_is_refused);
#endif
    return UNITY_END();
}
