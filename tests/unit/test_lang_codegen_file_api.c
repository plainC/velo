/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_file_api.c
 * @brief The file API (docs/file-api-design.md) on both backends, slice by
 *        slice (tests/lang_cases/codegen/109_file_api.velo); F1 (gitea
 *        #1358): `open(p, "x")` and `perm=`; F2 (gitea #1356): `fs.seek`,
 *        `fs.tell` and a regular file's end of input that is not sticky;
 *        F3: an IoError code per failure kind and `fs.error_kind`; RW: the
 *        read-write modes, `fs.read_at` and `fs.write_at`; F4a: `fs.stat`
 *        and `fs.stat_file`; F4b: `fs.list_dir`; F4c: `fs.make_dir`,
 *        `remove_dir`, `remove_file`, `rename` and `copy_file`; F5b: the
 *        latched write error, `fs.sync` and `fs.close_checked`; T1:
 *        `fs.walk`, `fs.glob` and `fs.remove_tree`; F6b: `fs.chmod`,
 *        `fs.readlink`, `fs.disk_free` and `fs.resolve`.
 *
 * Every case's stdout is an ABSOLUTE expectation, so a shared misreading of
 * the mode or the permission by both backends still fails. The cases read a
 * file's mode with `ls` and clean up with `rm`, so they are POSIX-only.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h> /* symlink, unlink */
#endif

#include "velo/lang/cgstr.h"  /* velo_cgstr */
#include "velo/lang/fslang.h" /* velo_fslang_write_file */
#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if !defined(_WIN32)

/* "x" creates with the asked-for permission and refuses an existing path. */
void
test_file_api_open_x(void)
{
    assert_codegen_out("open_x_creates_with_perm",
                       "exists file_api_x.tmp\nsecret\n-rw-------\n");
}

/* perm= is read only when the open creates the file (`ls` sorts: the
 * append file first). */
void
test_file_api_perm_only_at_create(void)
{
    assert_codegen_out("open_perm_only_at_create",
                       "new\n-rw-r-----\n-rw-r--r--\n");
}

/* A computed mode and perm, in a helper, a method and a spawned task. */
void
test_file_api_computed_and_contexts(void)
{
    assert_codegen_out("open_x_computed_mode_and_perm",
                       "True\nFalse\n3\nTrue\n-rw-------\n-rw-------\n"
                       "-rw-------\n");
}

/* A computed bad perm or mode faults; neither is an IoError. */
void
test_file_api_faults(void)
{
    assert_fault_position_msg("open_computed_perm_out_of_range_faults",
                              "match open(\"file_api_bad.tmp\", \"w\", "
                              "perm=bits):",
                              "open() perm must be within 0o0..0o777");
    assert_fault_position_msg("open_computed_bad_mode_faults",
                              "match open(\"file_api_bad.tmp\", m):",
                              "open() mode must be \"r\", \"w\", \"a\", "
                              "\"x\", \"r+\", \"w+\", \"a+\" or \"x+\"");
}

/* seek and tell on a write and a read File, and every kind of read after. */
void
test_file_api_seek_tell(void)
{
    assert_codegen_out("fs_seek_tell", "19\n11\n0\nhello WORLD 12\nhello 5\n"
                                       "14 19\nsecond\n100 True\n");
}

/* What is appended after "" is read by each of the four readers. */
void
test_file_api_eof_not_sticky(void)
{
    assert_codegen_out("fs_eof_not_sticky",
                       "one True\ntwo\n34 5 True\n5 True\nseven\neight\n");
}

/* A method, a loop, a match arm, a with block, a defer, a spawned task. */
void
test_file_api_seek_contexts(void)
{
    assert_codegen_out("fs_seek_contexts",
                       "fdb\nb 2\ny 9\nxyz\n\ndefer 7\n7\n");
}

/* A pipe has no position: an IoError, and tell counts bytes. */
void
test_file_api_seek_pipe(void)
{
    assert_codegen_out("fs_seek_pipe_not_seekable",
                       "ab cd 6 6\nef gh 10\nio 1410\n");
}

/* A whole-file read result is not overwritten by a later read. */
void
test_file_api_read_result_survives(void)
{
    assert_codegen_out("fs_read_result_survives_reread",
                       "first fi rstSECOND\nfirst rstSECOND True 3\n");
}

/* A File argument that faults stops a row call on both backends. */
void
test_file_api_row_faulting_file_arg(void)
{
    assert_fault_position_msg("fs_row_faulting_file_arg", "fault(\"no file\")",
                              "no file");
}

/* Each way an open fails has its code and kind, across a spawn too. */
void
test_file_api_error_kinds(void)
{
    assert_codegen_out("fs_error_kinds_open",
                       "1403 ErrorKind.NOT_FOUND\n1403 ErrorKind.NOT_FOUND\n"
                       "1405 ErrorKind.EXISTS\n1406 ErrorKind.NOT_DIR\n"
                       "1407 ErrorKind.IS_DIR\n1407 ErrorKind.IS_DIR\n"
                       "1404 ErrorKind.PERMISSION\n");
    assert_codegen_out("fs_error_kind_codes",
                       "1400 ErrorKind.OTHER 9\n1401 ErrorKind.OTHER 9\n"
                       "1402 ErrorKind.SANDBOX 8\n1403 ErrorKind.NOT_FOUND 0\n"
                       "1404 ErrorKind.PERMISSION 1\n1405 ErrorKind.EXISTS 2\n"
                       "1406 ErrorKind.NOT_DIR 3\n1407 ErrorKind.IS_DIR 4\n"
                       "1408 ErrorKind.NOT_EMPTY 5\n1409 ErrorKind.NO_SPACE 6\n"
                       "1410 ErrorKind.NOT_SEEKABLE 7\n1411 ErrorKind.OTHER 9\n"
                       "1412 ErrorKind.SIMULATED 10\n"
                       "1413 ErrorKind.TOO_LARGE 11\n"
                       "1500 ErrorKind.OTHER 9\n");
}

/* The four read-write modes, and read-ahead given back before a write. */
void
test_file_api_rw_modes(void)
{
    assert_codegen_out("fs_rw_modes",
                       "234 01234XY789 10\none three 14\none 18 True\new\n"
                       "exists 1405\nmissing 1403\n-rw-------\n");
}

/* Positional I/O beside the stream reads, in several contexts. */
void
test_file_api_read_write_at(void)
{
    assert_codegen_out("fs_read_write_at",
                       "one TWO 8\nTWO True 8\nthree\n0 One|TWO|three\n"
                       "pipe 1410\n");
}

/* A read-write File as stdout; stdout() has no position. */
void
test_file_api_rw_as_stdout(void)
{
    assert_codegen_out("fs_rw_as_stdout", "captured stdout 1410\n");
}

/* fs.stat of each kind of name (F4a), every field an absolute answer. */
void
test_file_api_stat(void)
{
    assert_codegen_out("fs_stat_kinds",
                       "fs_stat.tmp FileType.FILE 5 1700000000000000000 640\n"
                       "fs_stat.tmp FileType.FILE 5 1700000000000000000 640\n"
                       "fs_stat.d FileType.DIR\n"
                       "fs_stat.ln FileType.FILE 5 1700000000000000000 640\n"
                       "fs_stat.ln FileType.SYMLINK\n"
                       "fs_stat.none io 1403 ErrorKind.NOT_FOUND\n"
                       "fs_stat.tmp/x io 1406 ErrorKind.NOT_DIR\n"
                       "1700000000 True\n");
}

/* fs.stat_file sees the bytes written through the File, in a helper and a
 * method too, and a pipe end is OTHER. */
void
test_file_api_stat_file(void)
{
    assert_codegen_out("fs_stat_file_kinds",
                       "3\nFileType.FILE 7\n7\nFileType.OTHER\n");
}

/* fs.list_dir (F4b): sorted by name bytes, each entry's own kind, no cap,
 * an IoError for a missing directory and for a file, and an empty one. */
void
test_file_api_list_dir(void)
{
    assert_codegen_out("fs_list_dir_kinds",
                       "A \xc3\xa9.txt FileType.FILE\n"
                       "Z.txt FileType.FILE\n"
                       "b.txt FileType.FILE\n"
                       "link FileType.SYMLINK\n"
                       "sub FileType.DIR\n"
                       "\xc3\xa9.txt FileType.FILE\n"
                       "300 n000 n299 FileType.FILE\n"
                       "fs_ld.none io 1403 ErrorKind.NOT_FOUND\n"
                       "fs_ld.d/b.txt io 1406 ErrorKind.NOT_DIR\n"
                       "empty 0\n");
}

/* The mutations (F4c): each one's effect and every failure kind, the
 * IoError naming the path that failed. */
void
test_file_api_mutations(void)
{
    assert_codegen_out("fs_mutations",
                       "fs_mut.d 1405 ErrorKind.EXISTS\n"
                       "fs_mut.d/a/b 1403 ErrorKind.NOT_FOUND\n"
                       "deep FileType.DIR\n"
                       "copy 5 0o600\n"
                       "renamed hello\n"
                       "gone fs_mut.d/g 1403\n"
                       "fs_mut.d/h 1400 ErrorKind.OTHER\n"
                       "fs_mut.d/a 1407 ErrorKind.IS_DIR\n"
                       "fs_mut.d/no/x 1403 ErrorKind.NOT_FOUND\n"
                       "fs_mut.d/no/x 1403 ErrorKind.NOT_FOUND\n"
                       "fs_mut.d/none 1403 ErrorKind.NOT_FOUND\n"
                       "fs_mut.d/a 1408 ErrorKind.NOT_EMPTY\n"
                       "fs_mut.d/h 1406 ErrorKind.NOT_DIR\n"
                       "fs_mut.d/a 1407 ErrorKind.IS_DIR\n"
                       "fs_mut.d/h 1403 ErrorKind.NOT_FOUND\n"
                       "all gone 1403\n");
}

/* The whole-tree calls (T1): walk's order and kinds, a link listed and never
 * entered; glob's syntax (sets with `]` first, an unclosed `[`, a range and
 * a trailing `-`), hidden names, `**`, a trailing `/`, a literal and no
 * match; remove_tree's refusals and a link's target kept. */
void
test_file_api_tree_calls(void)
{
    assert_codegen_out(
        "fs_tree_calls",
        ".git FileType.DIR\n"
        ".git/HEAD FileType.FILE\n"
        "README FileType.FILE\n"
        "src FileType.DIR\n"
        "src/.hidden.c FileType.FILE\n"
        "src/a.c FileType.FILE\n"
        "src/b.h FileType.FILE\n"
        "src/lang FileType.DIR\n"
        "src/lang/deep FileType.DIR\n"
        "src/lang/deep/x1.c FileType.FILE\n"
        "src/lang/parser.c FileType.FILE\n"
        "src/out FileType.SYMLINK\n"
        "[\"fs_tr.d/src/a.c\", \"fs_tr.d/src/lang/deep/x1.c\", "
        "\"fs_tr.d/src/lang/parser.c\"]\n"
        "[\"fs_tr.d/src/a.c\", \"fs_tr.d/src/b.h\"]\n"
        "[\"fs_tr.d/src/lang/deep/x1.c\"]\n"
        "[\"fs_tr.d/README\", \"fs_tr.d/src\"]\n"
        "[\"fs_tr.d/.git\"]\n"
        "[\"fs_tr.d/src\"]\n"
        "[\"fs_tr.d/src/a.c\", \"fs_tr.d/src/lang/deep/x1.c\"]\n"
        "[\"fs_tr.d/README\"] [] []\n"
        "[\"fs_tr.d/src/../README\"] [\"fs_tr.d/src/lang/parser.c\"] "
        "[\"fs_tr.d/src/a.c\", \"fs_tr.d/src/b.h\", \"fs_tr.d/src/lang\", "
        "\"fs_tr.d/src/lang/deep\", \"fs_tr.d/src/lang/deep/x1.c\", "
        "\"fs_tr.d/src/lang/parser.c\", \"fs_tr.d/src/out\"] [\"/\"]\n"
        "[\"fs_tr.sets/a]b\"] [\"fs_tr.sets/a[b\"] [] "
        "[\"fs_tr.sets/a[b\", \"fs_tr.sets/a]b\", \"fs_tr.sets/c-\"] "
        "[\"fs_tr.sets/b-\", \"fs_tr.sets/c-\"]\n"
        "walk fs_tr.none 1403\n"
        "walk fs_tr.d/README 1406\n"
        "remove_tree fs_tr.d/README 1406 ErrorKind.NOT_DIR\n"
        "remove_tree fs_tr.d/src/out 1406\n"
        "remove_tree fs_tr.none 1403\n"
        "[] keep\n");
}

/* path.fullmatch (DEC-FILE-50 (b)): glob's matcher, every syntax form, a
 * hidden name, `**` and the whole name, on both backends. */
void
test_file_api_fullmatch(void)
{
    assert_codegen_out("path_fullmatch", "True False False True False\n"
                                         "True False True True True\n"
                                         "False True True True\n"
                                         "True True False False False "
                                         "False\n"
                                         "True True\n");
}

/* The mapping (M1): reads inside, straddling and past it answer as
 * unmapped ones; a writable mapping's write is seen by another File; a
 * file truncated under it answers 1400 where the lost part is touched (the
 * SIGBUS guard), on both backends. */
void
test_file_api_map(void)
{
    assert_codegen_out("fs_map_files", "234 89 \n"
                                       "ab23\n"
                                       "ab23XY6789\n"
                                       "67QRST\n"
                                       "RST\n"
                                       "0\n"
                                       "stdin 1400\n");
    assert_codegen_out("fs_map_truncated", "short\n"
                                           "read 1400 ErrorKind.OTHER\n"
                                           "write 1400\n"
                                           "0\n");
}

/* The locks (L1): per open File, shared and exclusive, a busy conversion
 * dropping the old lock, close dropping it, a waiter parked until another
 * task's holder releases; stdout() and stdin() answer 1400. */
void
test_file_api_locks(void)
{
    assert_codegen_out("fs_lock_files", "True False\n"
                                        "True\n"
                                        "True True\n"
                                        "False\n"
                                        "True\n"
                                        "True\n"
                                        "True\n"
                                        "False\n"
                                        "holder releases\n"
                                        "main took it\n"
                                        "stdout 1400\n"
                                        "stdin 1400\n"
                                        "holder 1\n");
}

/* The whole-file calls (F5a): their bytes, the permission a replace keeps
 * and a create takes, and every failure kind, the IoError naming the path;
 * no temporary is left behind. */
void
test_file_api_whole_file(void)
{
    assert_codegen_out("fs_whole_file",
                       "8 True two\n"
                       "14 made\n"
                       "big 200000 True\n"
                       "kept 0o600 yy\n"
                       "in place 0o600 s\n"
                       "empty 0\n"
                       "fs_wf.d/none 1403 ErrorKind.NOT_FOUND\n"
                       "fs_wf.d 1407 ErrorKind.IS_DIR\n"
                       "fs_wf.d 1407 ErrorKind.IS_DIR\n"
                       "fs_wf.d 1407 ErrorKind.IS_DIR\n"
                       "fs_wf.d 1407 ErrorKind.IS_DIR\n"
                       "fs_wf.d/no/x 1403 ErrorKind.NOT_FOUND\n"
                       "fs_wf.d/a/x 1406 ErrorKind.NOT_DIR\n"
                       "fs_wf.d/a/ 1406 ErrorKind.NOT_DIR\n"
                       "left a\n"
                       "left big\n"
                       "left e\n"
                       "left new\n"
                       "left p\n"
                       "left q\n");
}

/* A fault in fs.velo names its line there, with the message. */
static void
assert_fs_fault(const char *name, const char *needle, const char *out_before,
                const char *msg)
{
    const char *src = velo_lang_stdlib_source("fs", 2);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<fs>", needle, out_before, true, msg);
}

/* docs/dos-census.md row F1 (gitea #1976): read_file's max_bytes cap, past
 * it IoError 1413 (TOO_LARGE); a negative cap faults. */
void
test_file_api_read_file_max_bytes(void)
{
    assert_codegen_out("fs_read_file_max_bytes", "11111\n");
#if !defined(_WIN32) /* mkfifo */
    assert_codegen_out("fs_read_file_max_bytes_fifo", "1413\n");
#endif
    assert_fs_fault("fs_read_file_max_bytes_negative_faults",
                    "fault(\"fs.read_file(): max_bytes", "",
                    "fs.read_file(): max_bytes must be >= 0");
}

/* A negative position, an "a" File and a closed File are programmer errors. */
void
test_file_api_seek_faults(void)
{
    assert_fs_fault("fs_seek_negative_faults",
                    "fault(f\"fs.{call}(): the position", "",
                    "fs.seek(): the position must not be negative");
    assert_fs_fault("fs_seek_append_faults",
                    "fault(f\"fs.{call}(): an \\\"a\\\" File", "before\n",
                    "fs.seek(): an \"a\" File always writes at its end");
    assert_fs_fault("fs_tell_closed_faults",
                    "fault(f\"fs.{call}(): the File is c", "",
                    "fs.tell(): the File is closed");
    assert_fs_fault("fs_read_at_count_faults",
                    "fault(f\"fs.{call}(): the count", "",
                    "fs.read_at(): the count must be positive");
    assert_fs_fault("fs_read_at_write_only_faults",
                    "fault(f\"fs.{call}(): the File is not open for r", "",
                    "fs.read_at(): the File is not open for reading");
    assert_fs_fault("fs_write_at_read_only_faults",
                    "fault(f\"fs.{call}(): the File is not open for w", "",
                    "fs.write_at(): the File is not open for writing");
    assert_fs_fault("fs_stat_file_closed_faults",
                    "fault(f\"fs.{call}(): the File is c", "",
                    "fs.stat_file(): the File is closed");
    assert_fs_fault("fs_make_dir_perm_faults", "fault(\"fs.make_dir(): perm",
                    "", "fs.make_dir(): perm must be within 0o0..0o777");
    assert_fs_fault("fs_write_file_perm_faults",
                    "fault(\"fs.write_file(): perm", "",
                    "fs.write_file(): perm must be within 0o0..0o777");
    assert_fs_fault("fs_map_closed_faults",
                    "fault(f\"fs.{call}(): the File is c", "",
                    "fs.map_file(): the File is closed");
    assert_fs_fault("fs_lock_closed_faults",
                    "fault(f\"fs.{call}(): the File is c", "",
                    "fs.try_lock(): the File is closed");
    assert_fs_fault("fs_write_at_append_faults",
                    "fault(f\"fs.{call}(): an \\\"a\\\" or", "",
                    "fs.write_at(): an \"a\" or \"a+\" File writes only at "
                    "its end");
}

#endif /* !_WIN32 */

#if defined(__linux__)
/* F5b: /dev/full takes the open and fails every write (Linux only). */
#define FS_LATCH_LOG                                                           \
    "velo: warning: write error: a failed write to a File was never "          \
    "reported (fs.sync, fs.close_checked)"

/* A failed write latches: fs.sync and fs.close_checked answer it once each
 * time it is set, and a clean File answers nothing and keeps its bytes. */
void
test_file_api_latch_sync_close_checked(void)
{
    assert_codegen_out("fs_latch_sync_close_checked",
                       "5\n"
                       "sync 1409 ErrorKind.NO_SPACE\n"
                       "sync again ok\n"
                       "close_checked 1409\n"
                       "twice ok\n"
                       "clean sync ok\n"
                       "clean close ok\n"
                       "fine\n");
    assert_fs_fault("fs_latch_sync_closed_faults",
                    "fault(f\"fs.{call}(): the File is c", "",
                    "fs.sync(): the File is closed");
}

/* An unanswered latch faults "write error" at the close that meets it:
 * `close`, a `with` exit (named at its resource), in a method, in a Domain
 * body, and for a print(file=) latch. */
void
test_file_api_latch_close_faults(void)
{
    assert_fault_position_msg_after("fs_latch_close_faults", "close(f)",
                                    "went on\n", "write error");
    assert_fault_position_msg_after("fs_latch_print_file_faults", "close(f)",
                                    "went on\n", "write error");
    assert_fault_position_msg_after("fs_latch_with_exit_faults", "g as h",
                                    "body done\n", "write error");
    assert_fault_position_msg_after("fs_latch_method_with_exit_faults",
                                    "g as h", "0\n0\n", "write error");
    assert_fault_position_msg("fs_latch_domain_close_faults", "close(g)",
                              "write error");
}

/* Where no fault may be raised the latch is LOGGED, once, on both backends:
 * an earlier fault unwinding (DEC-FILE-47), a cancel (DEC-FILE-49), a File
 * its pool releases unclosed. */
void
test_file_api_latch_logged(void)
{
    assert_fault_position_msg("fs_latch_body_fault_wins", "print(xs[i])",
                              "index out of range");
    assert_codegen_stderr_needle_count("fs_latch_body_fault_wins", FS_LATCH_LOG,
                                       1);
    assert_codegen_out("fs_latch_cancel_logs", "end\n");
    assert_codegen_stderr_needle_count("fs_latch_cancel_logs", FS_LATCH_LOG, 1);
    assert_codegen_out("fs_latch_cancel_parked_logs", "end\n");
    assert_codegen_stderr_needle_count("fs_latch_cancel_parked_logs",
                                       FS_LATCH_LOG, 1);
    assert_codegen_out("fs_latch_released_unclosed_logs", "end\n");
    assert_codegen_stderr_needle_count("fs_latch_released_unclosed_logs",
                                       FS_LATCH_LOG, 1);
}
#endif /* __linux__ */

#if !defined(_WIN32)
/* The temp calls (F6a): temp_dir from the session's environment, a fresh
 * directory (0o700) and empty file (0o600) under it, NOT_FOUND for a temp
 * dir that is not there; home and absolute from the session. */
void
test_file_api_temp(void)
{
    assert_codegen_out("fs_temp_calls", "fs_tmp.d\n"
                                        "True 17 job-\n"
                                        "fs_tmp.d fs_tmp.d\n"
                                        "FileType.DIR FileType.FILE 0\n"
                                        "0o700 0o600\n"
                                        "3\n"
                                        "made\n"
                                        "fs_tmp.none 1403\n");
    assert_codegen_out("path_home_absolute", "True\n"
                                             "True\n"
                                             "True True\n"
                                             "True\n"
                                             "y\n"
                                             "True True\n");
    assert_fs_fault("fs_temp_prefix_faults",
                    "fault(f\"fs.{call}(): the prefix must not hold a s", "",
                    "fs.make_temp_dir(): the prefix must not hold a "
                    "separator");
    assert_fs_fault("fs_temp_prefix_nul_faults",
                    "fault(f\"fs.{call}(): the prefix must not hold a N", "",
                    "fs.make_temp_file(): the prefix must not hold a NUL");
}

/* F6b: chmod, readlink, disk_free and resolve against the cwd; a link
 * followed by chmod and resolve, read and never followed by readlink. */
void
test_file_api_path_queries(void)
{
    assert_codegen_out("fs_path_queries",
                       "0o600 0o700\n"
                       "0o640 FileType.SYMLINK\n"
                       "0o750 1403 1406\n"
                       "f sub ../nowhere\n"
                       "fs_pq.d/f 1400 fs_pq.d/none 1403 fs_pq.d/ld/ 1400\n"
                       "True True\n"
                       "disk_free fs_pq.d/none 1403\n"
                       "./fs_pq.d/f ./fs_pq.d/f ./fs_pq.d/sub ./fs_pq.d\n"
                       "fs_pq.d/none 1403 fs_pq.d/dang 1403\n"
                       "True True\n");
    assert_fs_fault("fs_chmod_perm_faults",
                    "fault(\"fs.chmod(): perm must be within 0o0..0o7777\")",
                    "", "fs.chmod(): perm must be within 0o0..0o7777");
}

/* make_temp_file's create never replaces an existing file, nor creates
 * the target of a dangling link at the name: both answer EXISTS. */
void
test_file_api_temp_create_is_exclusive(void)
{
    const char *name = "fs_tmp_excl.txt";
    FILE *f = fopen(name, "wb");
    TEST_ASSERT_NOT_NULL(f);
    fputs("keep", f);
    fclose(f);
    velo_cgstr path = {name, (int64_t)strlen(name)};
    velo_cgstr empty = {"", 0};
    TEST_ASSERT_EQUAL_INT64(
        1405, velo_fslang_write_file(&path, &empty, 0600,
                                     VELO_FSLANG_WRITE_EXCLUSIVE));
    char got[8] = {0};
    f = fopen(name, "rb");
    TEST_ASSERT_NOT_NULL(f);
    size_t n = fread(got, 1, sizeof got - 1, f);
    fclose(f);
    (void)remove(name);
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_STRING("keep", got);
#if !defined(_WIN32)
    const char *link = "fs_tmp_excl.lnk";
    const char *target = "fs_tmp_excl.target";
    (void)unlink(link);
    (void)unlink(target);
    TEST_ASSERT_EQUAL_INT(0, symlink(target, link));
    velo_cgstr lpath = {link, (int64_t)strlen(link)};
    TEST_ASSERT_EQUAL_INT64(
        1405, velo_fslang_write_file(&lpath, &empty, 0600,
                                     VELO_FSLANG_WRITE_EXCLUSIVE));
    struct stat st;
    bool made = stat(target, &st) == 0;
    (void)unlink(link);
    (void)unlink(target);
    TEST_ASSERT_FALSE(made);
#endif
}
#endif /* !_WIN32 */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
#if !defined(_WIN32)
    /* The cases pin `ls` modes of 0o644 and 0o640: fix the umask they run
     * under (the programs inherit it). */
    (void)umask(022);
#endif
    UNITY_BEGIN();
#if !defined(_WIN32)
    RUN_TEST(test_file_api_open_x);
    RUN_TEST(test_file_api_perm_only_at_create);
    RUN_TEST(test_file_api_computed_and_contexts);
    RUN_TEST(test_file_api_faults);
    RUN_TEST(test_file_api_seek_tell);
    RUN_TEST(test_file_api_eof_not_sticky);
    RUN_TEST(test_file_api_seek_contexts);
    RUN_TEST(test_file_api_seek_pipe);
    RUN_TEST(test_file_api_read_file_max_bytes);
    RUN_TEST(test_file_api_seek_faults);
    RUN_TEST(test_file_api_read_result_survives);
    RUN_TEST(test_file_api_row_faulting_file_arg);
    RUN_TEST(test_file_api_error_kinds);
    RUN_TEST(test_file_api_rw_modes);
    RUN_TEST(test_file_api_read_write_at);
    RUN_TEST(test_file_api_rw_as_stdout);
    RUN_TEST(test_file_api_stat);
    RUN_TEST(test_file_api_stat_file);
    RUN_TEST(test_file_api_list_dir);
    RUN_TEST(test_file_api_mutations);
    RUN_TEST(test_file_api_whole_file);
    RUN_TEST(test_file_api_tree_calls);
    RUN_TEST(test_file_api_fullmatch);
    RUN_TEST(test_file_api_locks);
    RUN_TEST(test_file_api_map);
    RUN_TEST(test_file_api_temp);
    RUN_TEST(test_file_api_temp_create_is_exclusive);
    RUN_TEST(test_file_api_path_queries);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
#if defined(__linux__)
    RUN_TEST(test_file_api_latch_sync_close_checked);
    RUN_TEST(test_file_api_latch_close_faults);
    RUN_TEST(test_file_api_latch_logged);
#endif
    return UNITY_END();
}
