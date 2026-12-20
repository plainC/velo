/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_file_park.c
 * @brief Parking file I/O on both backends (docs/file-api-design.md 7.1,
 *        P1; tests/lang_cases/codegen/110_file_park.velo): under the file
 *        latch a File operation at a FILE PARK SITE parks, every other one
 *        runs in place, and a program with no latch is today's code and
 *        starts no helper thread.
 *
 * Every case's stdout is an ABSOLUTE expectation. The cases clean up with
 * remove(), and run wherever the harness runs the generated C (POSIX, and
 * MSVC: VELO_CG_RUNS). On Windows a positional read_at / write_at runs in
 * place by design (fslang_at_job_fd), so a write_at is not parked and a task
 * cancelled around one is not cancelled by it: its own expectation below.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/lang/loader.h" /* velo_lang_loaded_t */
#include "velo/offload.h"

#if !defined(_WIN32)
#include <signal.h>       /* SIGXFSZ */
#include <sys/resource.h> /* setrlimit, RLIMIT_FSIZE */
#include <sys/wait.h>     /* waitpid */
#include <unistd.h>       /* fork, _exit */
#endif

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Set or clear an environment variable for the generated programs the
 * harness spawns. */
static void
park_setenv(const char *name, const char *value)
{
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, _putenv_s(name, value));
#else
    TEST_ASSERT_EQUAL_INT(0, setenv(name, value, 1));
#endif
}

static void
park_unsetenv(const char *name)
{
#if defined(_WIN32)
    (void)_putenv_s(name, "");
#else
    (void)unsetenv(name);
#endif
}

/* How often @p needle occurs in case @p name's generated C. */
static int
case_count(const char *name, const char *needle)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    int n = count_occurrences(text, needle);
    free(text);
    return n;
}

/* How often @p needle occurs in the generated C of case @p name, which
 * imports a module (the loader merges it first). */
static int
loaded_case_count(const char *name, const char *needle)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    size_t cap = (size_t)4 << 20;
    char *text = malloc(cap);
    TEST_ASSERT_NOT_NULL(text);
    emit_c_text(loaded.merged, text, cap);
    velo_lang_loaded_free(&loaded);
    int n = count_occurrences(text, needle);
    free(text);
    return n;
}

/* How many offload slots case @p name's generated C begins for its ROW
 * calls: every begin but the `open()` sites' (velo_cg_open_prepare). */
static int
row_begin_count(const char *name)
{
    return loaded_case_count(name, "velo_lang_offload_begin(") -
           loaded_case_count(name, "velo_cg_open_prepare(");
}

/* FIRST in this binary: no latch, so the VM ran every File operation in
 * place and no helper thread exists; natively nothing fills or awaits. */
void
test_file_park_unlatched_is_todays_code(void)
{
    assert_codegen_out("file_park_unlatched", "one two\n");
    (void)remove("file_park_c.tmp");
    TEST_ASSERT_EQUAL_UINT32(0, velo_offload_helpers_started());
    TEST_ASSERT_EQUAL_INT(0,
                          case_count("file_park_unlatched", "velo_cg_fill("));
    TEST_ASSERT_EQUAL_INT(
        0, case_count("file_park_unlatched", "VELO_CG_IO_AWAIT"));
}

/* SECOND in this binary: `print(..., file=f)` at a site stages its line and
 * parks on the drain (the VM's first helper is its job); a print with
 * `flush=` and one in a `defer` run in place. */
void
test_file_park_print(void)
{
    assert_codegen_out("file_park_print", "53 line 49 a-b! flushed deferred\n");
    (void)remove("file_park_j.tmp");
    TEST_ASSERT_TRUE(velo_offload_helpers_started() >= 1);
    /* The loop's print and the sep=/end= one drain; the helper stages
     * their lines, and writes the others in place. */
    TEST_ASSERT_EQUAL_INT(2, case_count("file_park_print", "velo_cg_drain("));
    TEST_ASSERT_EQUAL_INT(1,
                          case_count("file_park_print", "velo_cg_put_park("));
    TEST_ASSERT_EQUAL_INT(2, case_count("file_park_print", "velo__pf, true, "));
}

/* Sites in a `with <file>` body and in `match` arms: the write, the print,
 * the readline, the `for`, the append and the lines. */
void
test_file_park_with_match(void)
{
    assert_codegen_out("file_park_with_match", "line 0 20\n22 appended\n");
    (void)remove("file_park_l.tmp");
    TEST_ASSERT_EQUAL_INT(
        6, case_count("file_park_with_match", "velo_cg_fill(") +
               case_count("file_park_with_match", "velo_cg_drain("));
}

/* The other bare-block desugars hold sites too: the loop `else` around a
 * File `for` and the unpacking of `lines` fill, and the `fs.read_at` in a
 * `with` body begins an offload slot. */
void
test_file_park_block_desugars(void)
{
    assert_codegen_out("file_park_block_desugars", "104 ab cd cd 1\n");
    (void)remove("file_park_n.tmp");
    TEST_ASSERT_EQUAL_INT(
        2, loaded_case_count("file_park_block_desugars", "velo_cg_fill("));
    TEST_ASSERT_EQUAL_INT(1, row_begin_count("file_park_block_desugars"));
}

/* Reads inside expressions are sites, each bound to a temp natively. */
void
test_file_park_nested(void)
{
    assert_codegen_out("file_park_nested", "line 0 1\n"
                                           "elif read\n"
                                           "10 6\n"
                                           "match ok 60\n"
                                           "True\n"
                                           "first 7\n");
    (void)remove("file_park_p.tmp");
    /* print, if, elif, while, for, match and the return: one read each in
     * the nested read shape; the two reads of `n` and the `and` stay in
     * place. */
    TEST_ASSERT_EQUAL_INT(7, case_count("file_park_nested", "velo_cg_fill("));
}

/* Reads outside the nested read shape run in place and the program still
 * lowers natively; only the last print's read, in the shape, fills. */
void
test_file_park_nested_in_place(void)
{
    assert_codegen_out("file_park_nested_in_place", "2 b\n"
                                                    "c|d\n"
                                                    "[1, 2] e\n"
                                                    "False True f\n");
    (void)remove("file_park_r.tmp");
    TEST_ASSERT_EQUAL_INT(
        1, case_count("file_park_nested_in_place", "velo_cg_fill("));
}

/* A read beside a parking call stays in place after the hoist moves the
 * call: the re-check adds no site, and the program lowers. Only
 * the last print's read, alone in its expression, fills. */
void
test_file_park_nested_beside_park(void)
{
    assert_codegen_out("file_park_nested_beside_park", "2 cd\n"
                                                       "three 5 2\n"
                                                       "gh\n");
    (void)remove("file_park_s.tmp");
    TEST_ASSERT_EQUAL_INT(
        1, case_count("file_park_nested_beside_park", "velo_cg_fill("));
}

/* Each site shape parks and the shapes that are no site run in place; the
 * write in the loop is a job, so the VM started a helper. */
void
test_file_park_sites(void)
{
    assert_codegen_out("file_park_sites", "line 0 line  1678 1\n"
                                          "200 line 199\n"
                                          "1490\n"
                                          "line 0\n"
                                          "in place\n");
    (void)remove("file_park_a.tmp");
    TEST_ASSERT_TRUE(velo_offload_helpers_started() >= 1);
    /* readline, read(f, 5), read, lines, the `for`, and the reads in the
     * `print` and the `if`: seven fills; the write's drain. */
    TEST_ASSERT_EQUAL_INT(7, case_count("file_park_sites", "velo_cg_fill("));
    TEST_ASSERT_EQUAL_INT(1, case_count("file_park_sites", "velo_cg_drain("));
}

/* With the cached-read fast path off every read at a site is a job: the
 * read-job path, on both backends, gives the same answers, an offload
 * row's included. */
void
test_file_park_sites_all_jobs(void)
{
    uint32_t before = velo_offload_helpers_started();
    park_setenv("VELO_FILE_NOWAIT", "0");
    assert_codegen_out("file_park_sites", "line 0 line  1678 1\n"
                                          "200 line 199\n"
                                          "1490\n"
                                          "line 0\n"
                                          "in place\n");
    assert_codegen_out("file_park_offload", "0123XYZ7 1\n"
                                            "past end: 0\n"
                                            "abcdef\n");
    park_unsetenv("VELO_FILE_NOWAIT");
    (void)remove("file_park_a.tmp");
    (void)remove("file_park_f.tmp");
    TEST_ASSERT_TRUE(velo_offload_helpers_started() >= before);
}

/* A task cancelled while its job is still out (each job held 1 s, the
 * deadline 100 ms): a write in its defer lands after the job's bytes, and a
 * read there sees what follows them, on both backends; an offload row's job
 * abandoned so is held by its File and lands before the defer's own call,
 * and an fs.read_at there waits for a write's job too; an abandoned
 * fs.copy_file still copies, and an abandoned open still creates. */
void
test_file_park_cancelled_park(void)
{
    park_setenv("VELO_OFFLOAD_TEST_DELAY_MS", "1000");
    assert_codegen_out("file_park_cancel_write", "body|trailer\n");
    (void)remove("file_park_d.tmp");
    assert_codegen_out("file_park_cancel_rw", "defer read: bbbb\nXXXX|bbbb\n");
    (void)remove("file_park_e.tmp");
    assert_codegen_out("file_park_print_cancel", "body|trailer\n");
    (void)remove("file_park_k.tmp");
    park_setenv("VELO_FILE_NOWAIT", "0");
    assert_codegen_out("file_park_nested_cancel", "defer\ndone\n");
    assert_codegen_out("file_park_hoisted_read_in_place",
                       "callee\ndefer\ndone\n");
    park_unsetenv("VELO_FILE_NOWAIT");
    (void)remove("file_park_q.tmp");
    (void)remove("file_park_u.tmp");
    assert_codegen_out("file_park_with_cancel",
                       "True inner-defer|outer-defer\n");
    (void)remove("file_park_m.tmp");
    (void)remove("file_park_o.tmp");
    /* A row two task calls below the worker parks (the wrapper fixpoint),
     * so the deadline meets its job out; fs.list_dir's row parks on Windows
     * too (only fs.write_at runs in place there, below). */
    assert_codegen_out("file_park_helper_chain", "defer\ndone\n");
#if defined(_WIN32)
    /* The write_at ran in place, so the worker was not cancelled by it: it
     * reaches its print, then its defer. */
    assert_codegen_out("file_park_offload_cancel",
                       "not reached\ndefer\nYYYY\n");
#else
    assert_codegen_out("file_park_offload_cancel", "defer\nYYYY\n");
#endif
    (void)remove("file_park_h.tmp");
    assert_codegen_out("file_park_offload_settle_read",
                       "defer read: ZZZZ\ndone\n");
    (void)remove("file_park_i.tmp");
    assert_codegen_out("file_park_stat_cancel", "defer\ndone\n");
    assert_codegen_out("file_park_mutation_cancel", "defer\ncopied xyz\n");
    /* The abandoned remove_tree's job stops at its first step. */
    assert_codegen_out("file_park_tree_cancel", "defer\nkept 3\n");
    assert_codegen_out("file_park_open_cancel", "defer\ncreated True\n");
    assert_codegen_out("file_park_write_file_cancel",
                       "defer\nreplaced True 0\n");
    /* The open's job ends at 1 s, the read's at 2 s: the 1.5 s deadline
     * abandons the read's, which the cached-read path would not leave. */
    park_setenv("VELO_FILE_NOWAIT", "0");
    assert_codegen_out("file_park_read_file_cancel", "defer\ndone\n");
    park_unsetenv("VELO_FILE_NOWAIT");
    park_unsetenv("VELO_OFFLOAD_TEST_DELAY_MS");
}

/* fs.read_at and fs.write_at park on their offload rows: each wrapper's
 * row call is a site, so the C begins two offload slots. */
void
test_file_park_offload(void)
{
    assert_codegen_out("file_park_offload", "0123XYZ7 1\n"
                                            "past end: 0\n"
                                            "abcdef\n");
    (void)remove("file_park_f.tmp");
    TEST_ASSERT_EQUAL_INT(2, row_begin_count("file_park_offload"));
}

/* fs.stat and fs.stat_file park on their offload rows, whose context holds
 * a copy of the path or a duplicate descriptor: two slots begun. */
void
test_file_park_stat(void)
{
    assert_codegen_out("file_park_stat", "FileType.FILE 10 1\n"
                                         "FileType.FILE 10\n"
                                         "io file_park_t.none 1403\n");
    (void)remove("file_park_t.tmp");
    TEST_ASSERT_EQUAL_INT(2, row_begin_count("file_park_stat"));
}

/* fs.list_dir parks on its offload row: one slot begun. */
void
test_file_park_list_dir(void)
{
#if defined(_WIN32)
    TEST_IGNORE_MESSAGE("file_park_list_dir builds its directory with the "
                        "POSIX rm and mkdir programs");
#endif
    assert_codegen_out("file_park_list_dir",
                       "m FileType.FILE 1\nz FileType.DIR 1\n");
    TEST_ASSERT_EQUAL_INT(1, row_begin_count("file_park_list_dir"));
}

/* The five mutations park on their offload rows: five slots begun. */
void
test_file_park_mutations(void)
{
    assert_codegen_out("file_park_mutations",
                       "abc 1\nio file_park_m.d/sub 1408\ngone\n");
    TEST_ASSERT_EQUAL_INT(5, row_begin_count("file_park_mutations"));
}

/* The whole-tree calls park on their offload rows: make_dir, write_file,
 * walk's, glob's five (it calls the rows, so walk, list_dir and stat keep
 * parking in a program that globs) and remove_tree's. */
void
test_file_park_tree(void)
{
    assert_codegen_out("file_park_tree",
                       "a FileType.DIR\n"
                       "a/b FileType.DIR\n"
                       "a/b/x.c FileType.FILE\n"
                       "y.c FileType.FILE\n"
                       "[\"file_park_t.d/a/b/x.c\", \"file_park_t.d/y.c\"] "
                       "[\"file_park_t.d/y.c\"] [\"file_park_t.d/y.c\"] 1\n"
                       "gone file_park_t.d 1403\n");
    TEST_ASSERT_EQUAL_INT(9, row_begin_count("file_park_tree"));
}

/* make_temp_dir's and make_temp_file's creates are offload sites. */
void
test_file_park_temp(void)
{
    assert_codegen_out("file_park_temp", "FileType.DIR FileType.FILE 2 3\n");
    TEST_ASSERT_EQUAL_INT(4, row_begin_count("file_park_temp"));
}

/* fs.lock waits by sleeping between tries, never on a helper: a waiter
 * cancelled by its deadline ends at the sleep, its defer runs, and the lock
 * it never took stays free. */
void
test_file_park_lock_cancel(void)
{
    assert_codegen_out("file_park_lock_cancel", "defer\nfree True\n");
}

/* At offload sites a call inside the mapping is a copy, one straddling or
 * past it takes the descriptor path, and unmap restores it, on both
 * backends. */
void
test_file_park_mapped(void)
{
    assert_codegen_out("file_park_mapped", "0123XYZ7 1\n"
                                           "cdef\n"
                                           "0123XYZ789abcdef+\n");
    (void)remove("file_park_m.tmp");
}

/* The whole-file calls park on their offload rows: write_file, append_file,
 * read_file's read (two rows, the capped and the uncapped; its open is a site
 * of its own) and the remove_file. */
void
test_file_park_whole_file(void)
{
    assert_codegen_out("file_park_whole_file",
                       "abcdef 1\nio file_park_wf.none 1403\n");
    TEST_ASSERT_EQUAL_INT(5, row_begin_count("file_park_whole_file"));
}

/* `open` parks at its sites: both writes' opens, the `with`, the "r+", the
 * failing "x" and the spawned task's; the one with a computed mode runs in
 * place. */
void
test_file_park_open(void)
{
    assert_codegen_out("file_park_open", "ab|cd| 1\n"
                                         "io file_park_w.tmp 1405\n"
                                         "AB\n"
                                         "io file_park_none.d/z 1403\n");
    (void)remove("file_park_w.tmp");
    TEST_ASSERT_EQUAL_INT(
        6, case_count("file_park_open", "velo_cg_open_prepare("));
    TEST_ASSERT_EQUAL_INT(
        1, case_count("file_park_open", "velo_cgopen_eu(velo__files"));
}

/* A wrapper whose caller cannot take its park runs in place. */
void
test_file_park_offload_in_place(void)
{
    assert_codegen_out("file_park_offload_in_place", "abcd 1\n");
    (void)remove("file_park_g.tmp");
    TEST_ASSERT_EQUAL_INT(0, row_begin_count("file_park_offload_in_place"));
}

/* A spawned child's own sites. */
void
test_file_park_child(void)
{
    assert_codegen_out("file_park_child", "15\n");
}

#if !defined(_WIN32)
/* The capped run below re-executes this binary with this variable set: a
 * fresh process, since a fork() of this one keeps no offload helper (an
 * earlier test started them) and a job queued there would never run. */
#define PARK_FSIZE_CHILD "VELO_TEST_PARK_FSIZE_CHILD"

/* main's argv[0]: velo_test_reexec's fallback. */
static const char *g_argv0 = "test_lang_codegen_file_park";

/* The capped child's whole run: the file size capped at 4 MiB with SIGXFSZ
 * ignored, so the write past it fails with EFBIG (the harness's own C and
 * executable stay under it). */
static int
park_fsize_child(void)
{
    struct rlimit cap = {(rlim_t)4 << 20, (rlim_t)4 << 20};
    (void)signal(SIGXFSZ, SIG_IGN);
    if (setrlimit(RLIMIT_FSIZE, &cap) != 0) {
        return 1;
    }
    UNITY_BEGIN();
    if (TEST_PROTECT()) {
        assert_codegen_out("file_park_write_latch",
                           "wrote 1\nclose_checked 1400\n");
    }
    return Unity.CurrentTestFailed == 0 ? 0 : 1;
}

/* A write that fails on the helper latches (gitea #1506 F5b), on both
 * backends: fs.close_checked answers 1400 (EFBIG). */
void
test_file_park_write_latch(void)
{
    TEST_ASSERT_TRUE(
        loaded_case_count("file_park_write_latch", "velo_cg_write_park(") >= 1);
    fflush(NULL);
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        (void)setenv(PARK_FSIZE_CHILD, "1", 1);
        (void)unsetenv("VELO_CG_SHARD");
        velo_test_reexec(g_argv0);
        _exit(127);
    }
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    (void)remove("file_park_latch.tmp");
    TEST_ASSERT_TRUE_MESSAGE(WIFEXITED(status) && WEXITSTATUS(status) == 0,
                             "the capped run (its own output above)");
}

/* chmod, readlink, disk_free and resolve are offload sites: one row site
 * each, in its wrapper (the stat inside a print is not a site). POSIX: the
 * case plants a link. */
void
test_file_park_path_queries(void)
{
    assert_codegen_out("file_park_path_queries", "f True True 1\n0o600\n");
    TEST_ASSERT_EQUAL_INT(4, row_begin_count("file_park_path_queries"));
}
#endif

#endif /* VELO_CG_RUNS */

int
main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
#if VELO_CG_RUNS && !defined(_WIN32)
    if (argv[0] != NULL) {
        g_argv0 = argv[0];
    }
    if (getenv(PARK_FSIZE_CHILD) != NULL) {
        return park_fsize_child();
    }
#endif
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_file_park_unlatched_is_todays_code);
    RUN_TEST(test_file_park_print);
    RUN_TEST(test_file_park_sites);
    RUN_TEST(test_file_park_child);
    RUN_TEST(test_file_park_with_match);
    RUN_TEST(test_file_park_block_desugars);
    RUN_TEST(test_file_park_nested);
    RUN_TEST(test_file_park_nested_in_place);
    RUN_TEST(test_file_park_nested_beside_park);
    RUN_TEST(test_file_park_sites_all_jobs);
    RUN_TEST(test_file_park_cancelled_park);
    RUN_TEST(test_file_park_offload);
    RUN_TEST(test_file_park_offload_in_place);
    RUN_TEST(test_file_park_stat);
    RUN_TEST(test_file_park_list_dir);
    RUN_TEST(test_file_park_mutations);
    RUN_TEST(test_file_park_open);
    RUN_TEST(test_file_park_whole_file);
    RUN_TEST(test_file_park_tree);
    RUN_TEST(test_file_park_temp);
    RUN_TEST(test_file_park_lock_cancel);
    RUN_TEST(test_file_park_mapped);
#if !defined(_WIN32)
    RUN_TEST(test_file_park_write_latch);
    RUN_TEST(test_file_park_path_queries);
#endif
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
