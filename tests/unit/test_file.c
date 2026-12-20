/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file.c
 * @brief Unit tests for the cooperative file reader (file.h).
 *
 * velo_file_read_all is exercised on regular files (the velo <prog>.velo path);
 * velo_file_read_step's EAGAIN/multi-read/EOF state machine is exercised
 * deterministically over a POSIX pipe (no engine, no timing).
 */

#include <stdint.h> /* INT64_C */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h> /* stat, chmod: the created file's mode */
#if defined(_WIN32)
#include <io.h> /* _chmod */
#else
#include <unistd.h> /* pipe, close */
#endif

#include "velo/core/file_internal.h" /* velo_file_dos_device_name */
#include "velo/file.h"
#include "velo/ipc.h"           /* velo_ipc_pipe: a Windows pipe end */
#include "velo/scheduler.h"     /* velo_scheduler_reset_ids, _self */
#include "velo/task_pipeline.h" /* velo_worker_attach */

#include "test_helpers.h" /* velo_capture_stderr_begin/_end (the S2 pin) */
#include "unity.h"

static const char *TMP = "velo_test_file.tmp";

void
setUp(void)
{
    /* velo_file_read_all spins a scheduler per call; reset the id counter so
     * repeated tests stay at low ids. */
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
    remove(TMP);
    /* backlog #80 slice 80-1: unconditionally return the process-wide
     * --file-root seam to "no root" after EVERY test, so the sandbox tests
     * below cannot leak into an unrelated test regardless of run order. An
     * explicit call (even NULL) always finalises the seam's config-state
     * machine, which is exactly why test_env_var_root_before_any_other_open
     * must run BEFORE this ever fires once — see its own comment.
     * tearDown() runs even when a TEST_ASSERT_* above aborted the rest of
     * the test function (Unity longjmps PAST the test's own cleanup, not
     * past tearDown) — which is exactly why the env unset below lives HERE
     * and not only at the end of
     * test_root_refuses_symlink_escape_forced_fallback: a FAILING assertion
     * there would otherwise leave VELO_FILE_ROOT_FORCE_FALLBACK set for
     * every test after it, turning one real regression into a cascade of
     * unrelated-looking failures (measured while teeth-checking this
     * slice). */
    velo_file_set_root(NULL);
#ifndef _WIN32
    unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK");
#endif
}

static void
write_file(const char *path, const char *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    if (n > 0) {
        TEST_ASSERT_EQUAL_size_t(n, fwrite(data, 1, n, f));
    }
    fclose(f);
}

void
test_read_all_basic(void)
{
    const char *content = "task main():\n    return 42\n";
    write_file(TMP, content, strlen(content));

    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_read_all(TMP, &buf, &len));
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_size_t(strlen(content), len);
    TEST_ASSERT_EQUAL_STRING(content, buf); /* NUL-terminated */
    free(buf);
}

void
test_read_all_empty(void)
{
    write_file(TMP, "", 0);

    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_read_all(TMP, &buf, &len));
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_size_t(0, len);
    TEST_ASSERT_EQUAL_CHAR('\0', buf[0]);
    free(buf);
}

void
test_read_all_larger_than_initial(void)
{
    /* ~10 KB: the read-all buffer is sized from the file length, so this checks
     * a multi-`read()` slurp returns the exact bytes. */
    size_t n = 10000;
    char *data = malloc(n);
    TEST_ASSERT_NOT_NULL(data);
    for (size_t i = 0; i < n; i++) {
        data[i] = (char)('A' + (int)(i % 26));
    }
    write_file(TMP, data, n);

    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_read_all(TMP, &buf, &len));
    TEST_ASSERT_EQUAL_size_t(n, len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(data, buf, n));
    TEST_ASSERT_EQUAL_CHAR('\0', buf[n]);
    free(buf);
    free(data);
}

void
test_read_all_missing(void)
{
    char *buf = (char *)0x1; /* sentinel: must be reset to NULL on error */
    size_t len = 99;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_OPEN,
        velo_file_read_all("definitely_missing_file.xyz", &buf, &len));
    TEST_ASSERT_NULL(buf);
    TEST_ASSERT_EQUAL_size_t(0, len);
}

/* The reader/writer PRIMITIVES over a regular file — the shape both platform
 * arms implement, and (unlike the pipe tests below) one that runs on Windows
 * too. Backlog #54 gave Windows a real implementation of these; before that
 * they returned NOT_IMPLEMENTED there and only velo_file_read_all worked, so
 * nothing exercised _open/_read/_write/_close on the maintainer's MSVC run.
 *
 * A regular file never blocks on either platform, so every step here must
 * reach DONE in one pass — no WOULDBLOCK. The pipe tests below cover the
 * WOULDBLOCK state machine and stay POSIX-only, since a Windows CRT
 * descriptor cannot be non-blocking.
 *
 * Byte-exactness is the point of the BINARY-mode assertion: a "\r\n" in the
 * payload must survive a write/read round-trip as TWO bytes. Windows opens in
 * TEXT mode by default, which would translate it and desynchronise every
 * length — hence _O_BINARY in the implementation. */
void
test_reader_writer_regular_file(void)
{
    const char *content = "alpha\r\nbeta\n\xc3\xa4 end"; /* CRLF + UTF-8 */
    const size_t n = strlen(content);

    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_writer_open(&w, TMP, /*append=*/false));
    TEST_ASSERT_TRUE(w.fd >= 0);
    w.buf = malloc(n);
    TEST_ASSERT_NOT_NULL(w.buf);
    memcpy(w.buf, content, n);
    w.cap = n;
    w.len = n;
    w.sent = 0;
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_write_step(&w));
    TEST_ASSERT_EQUAL_size_t(n, w.sent); /* every staged byte drained */
    velo_file_writer_close(&w);
    TEST_ASSERT_EQUAL_INT(-1, w.fd); /* close is idempotent-safe */
    velo_file_writer_close(&w);

    /* THE _O_BINARY TEETH, and they must be taken ON DISK. A round-trip
     * assertion alone proves nothing: text-mode write ("\n" -> "\r\n") composed
     * with text-mode read ("\r\n" -> "\n") is the IDENTITY, so the memcmp below
     * would pass just as happily with both arms in TEXT mode — the very bug
     * this case exists to catch. The only observable is the file's real size:
     * 18 bytes here, 20 if the writer translated. Read it through a
     * deliberately independent path ("rb" stdio, not the code under test). */
    FILE *raw = fopen(TMP, "rb");
    TEST_ASSERT_NOT_NULL(raw);
    TEST_ASSERT_EQUAL_INT(0, fseek(raw, 0, SEEK_END));
    long on_disk = ftell(raw);
    fclose(raw);
    TEST_ASSERT_EQUAL_INT64_MESSAGE((long)n, on_disk,
                                    "the writer translated CRLF (not binary)");

    /* And pin the READER independently of our own writer, over bytes stdio
     * put down in binary mode — otherwise a matched pair of translating
     * arms still reads as correct. */
    write_file(TMP, content, n);

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, TMP));
    TEST_ASSERT_TRUE(r.fd >= 0);
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_size_t(n, r.len); /* byte-exact: no CRLF translation */
    TEST_ASSERT_EQUAL_MEMORY(content, r.buf, n);
    TEST_ASSERT_EQUAL_CHAR('\0', r.buf[r.len]); /* NUL-terminated at len */
    velo_file_reader_close(&r);
    TEST_ASSERT_EQUAL_INT(-1, r.fd);
    TEST_ASSERT_NULL(r.buf);

    /* APPEND mode extends rather than truncating. */
    const char *more = "+tail";
    velo_file_writer_t a;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_writer_open(&a, TMP, /*append=*/true));
    a.buf = malloc(strlen(more));
    TEST_ASSERT_NOT_NULL(a.buf);
    memcpy(a.buf, more, strlen(more));
    a.cap = strlen(more);
    a.len = strlen(more);
    a.sent = 0;
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_write_step(&a));
    velo_file_writer_close(&a);

    velo_file_reader_t r2;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r2, TMP));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r2));
    TEST_ASSERT_EQUAL_size_t(n + strlen(more), r2.len);
    TEST_ASSERT_EQUAL_MEMORY(more, r2.buf + n, strlen(more));
    velo_file_reader_close(&r2);
}

/* A missing path is VELO_ERROR_FILE_NOT_FOUND on both platforms — NOT the
 * VELO_ERROR_NOT_IMPLEMENTED Windows used to answer for every path alike
 * (that mismatch was issue #16's `code == 1400` failure). */
void
test_reader_open_missing(void)
{
    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_reader_open(&r, "no_such_dir_velo/x.txt"));
    TEST_ASSERT_EQUAL_INT(-1, r.fd);
    velo_file_reader_close(&r); /* NULL-safe on an unopened reader */
}

/* Stepping a CLOSED descriptor is a clean ERROR, not a crash. POSIX gets that
 * from EBADF; the UCRT would instead run the invalid-parameter handler and
 * TERMINATE the process, so the Windows arm needs an explicit fd < 0 guard.
 * Reachable from the language as `close(f)` then `read(f)` / `write(f, …)`. */
void
test_step_after_close_is_error(void)
{
    const char *content = "xy";
    write_file(TMP, content, strlen(content));

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, TMP));
    velo_file_reader_close(&r);
    TEST_ASSERT_EQUAL_INT(-1, r.fd);
    TEST_ASSERT_EQUAL_INT(VELO_FILE_ERROR, velo_file_read_step(&r));
    /* The refusal must come BEFORE the grow: the old POSIX arm re-allocated
     * a 64 B buffer into the closed reader and only then got EBADF — a leak
     * only the ASan tier could see (which SKIPS without build-asan). This
     * NULL assertion pins the guard in the PLAIN ladder too (measured
     * failing against the unguarded arm). */
    TEST_ASSERT_NULL_MESSAGE(r.buf, "a refused step must not allocate");

    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_writer_open(&w, TMP, /*append=*/false));
    w.buf = malloc(2);
    TEST_ASSERT_NOT_NULL(w.buf);
    memcpy(w.buf, "ab", 2);
    w.cap = 2;
    w.len = 2;
    w.sent = 0;
    velo_file_writer_close(&w); /* frees buf, clears fd */
    TEST_ASSERT_EQUAL_INT(-1, w.fd);
    w.len = 2; /* re-stage the pending count without a buffer or an fd */
    w.sent = 0;
    TEST_ASSERT_EQUAL_INT(VELO_FILE_ERROR, velo_file_write_step(&w));
}

/* EXCLUSIVE creates a new file with the asked-for permission and refuses one
 * that exists (and a device, which always does). POSIX reads the mode bits
 * back; Windows honours only the owner-write bit, so 0400 is a read-only
 * file a truncating open is refused. The mode is read through stat, not the
 * code under test. */
void
test_writer_open_mode_exclusive_and_perm(void)
{
    remove(TMP);
    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_file_writer_open_mode(&w, TMP, VELO_FILE_WRITE_EXCLUSIVE, 0400));
    TEST_ASSERT_TRUE(w.fd >= 0);
    velo_file_writer_close(&w);

    velo_file_writer_t again;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_EXISTS,
                          velo_file_writer_open_mode(
                              &again, TMP, VELO_FILE_WRITE_EXCLUSIVE, 0600));
    TEST_ASSERT_EQUAL_INT(-1, again.fd);
    velo_file_writer_t dev;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_EXISTS,
                          velo_file_writer_open_mode(&dev, "/dev/null",
                                                     VELO_FILE_WRITE_EXCLUSIVE,
                                                     0600));

#if defined(_WIN32)
    velo_file_writer_t trunc;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_PERMISSION,
                          velo_file_writer_open_mode(
                              &trunc, TMP, VELO_FILE_WRITE_TRUNCATE, 0644));
    TEST_ASSERT_EQUAL_INT(0, _chmod(TMP, _S_IREAD | _S_IWRITE));
#else
    struct stat st;
    TEST_ASSERT_EQUAL_INT(0, stat(TMP, &st));
    TEST_ASSERT_EQUAL_UINT(0400u, (unsigned)(st.st_mode & 0777));
    /* the permission is read only at a create: truncating an existing file
     * keeps its mode */
    TEST_ASSERT_EQUAL_INT(0, chmod(TMP, 0644));
    velo_file_writer_t trunc;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_writer_open_mode(
                              &trunc, TMP, VELO_FILE_WRITE_TRUNCATE, 0600));
    velo_file_writer_close(&trunc);
    TEST_ASSERT_EQUAL_INT(0, stat(TMP, &st));
    TEST_ASSERT_EQUAL_UINT(0644u, (unsigned)(st.st_mode & 0777));
#endif
}

/* One read-write descriptor, and positional I/O that leaves its offset. */
void
test_fd_read_write_at(void)
{
    remove(TMP);
    int fd = -1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_open_read_write(
                              TMP, false, VELO_FILE_WRITE_TRUNCATE, 0644, &fd));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_open_read_write(
                              TMP, true, VELO_FILE_WRITE_TRUNCATE, 0644, &fd));
    TEST_ASSERT_EQUAL_INT(0, velo_file_fd_write_at(fd, 2, "hello", 5));
    TEST_ASSERT_EQUAL_INT64(0, velo_file_fd_tell(fd));
    char buf[8] = {0};
    TEST_ASSERT_EQUAL_INT(3, (int)velo_file_fd_read_at(fd, 3, buf, 3));
    TEST_ASSERT_EQUAL_MEMORY("ell", buf, 3);
    TEST_ASSERT_EQUAL_INT(0, (int)velo_file_fd_read_at(fd, 50, buf, 3));
    TEST_ASSERT_EQUAL_INT64(0, velo_file_fd_tell(fd));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_seek(fd, 2));
    TEST_ASSERT_EQUAL_INT(0, velo_file_fd_write_at(fd, 0, "AB", 2));
    TEST_ASSERT_EQUAL_INT64(2, velo_file_fd_tell(fd));
    TEST_ASSERT_EQUAL_INT(7, (int)velo_file_fd_read_at(fd, 0, buf, 8));
    TEST_ASSERT_EQUAL_MEMORY("ABhello", buf, 7);
    VELO_TEST_CLOSE(fd);
}

/* fs.stat's core with no root, on both platforms: a file, a directory, a
 * missing path, the open descriptor of the file and a pipe end (a socket
 * on Windows). */
void
test_meta_without_a_root(void)
{
    write_file(TMP, "hello", 5);
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(TMP, true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, m.type);
    TEST_ASSERT_EQUAL_INT64(5, m.size);
    TEST_ASSERT_TRUE(m.modified_ns > INT64_C(1500000000) * 1000000000);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(".", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, m.type);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_NOT_FOUND,
        velo_file_meta_rooted("velo_test_no_such.tmp", false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, m.type); /* zeroed */
    TEST_ASSERT_EQUAL_INT64(0, m.size);
    int fd = -1;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_open_read_write(
                              TMP, false, VELO_FILE_WRITE_TRUNCATE, 0644, &fd));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_meta(fd, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, m.type);
    TEST_ASSERT_EQUAL_INT64(5, m.size);
    VELO_TEST_CLOSE(fd);
    remove(TMP);
    int fds[2];
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(fds));
#else
    TEST_ASSERT_EQUAL_INT(0, pipe(fds));
#endif
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_meta(fds[0], &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_OTHER, m.type);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_meta_rooted("", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("/dev/null", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_OTHER, m.type);
    /* A device read end (a pipe fed by a thread on Windows). */
    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_reader_open(&r, "/dev/urandom"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_meta(r.fd, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_OTHER, m.type);
    int dup_fd = velo_file_fd_dup(r.fd);
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(-1, dup_fd);
#else
    TEST_ASSERT_TRUE(dup_fd >= 0);
    velo_file_fd_close(dup_fd);
#endif
    velo_file_reader_close(&r);
#if defined(_WIN32)
    velo_ipc_fd_close(fds[0]);
    velo_ipc_fd_close(fds[1]);
#else
    VELO_TEST_CLOSE(fds[0]);
    VELO_TEST_CLOSE(fds[1]);
#endif
}

/* A directory opened for reading is IS_DIR on both platforms (POSIX would
 * open it, Windows answers EACCES). */
void
test_reader_open_directory_is_dir(void)
{
    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_IS_DIR,
                          velo_file_reader_open(&r, "."));
    TEST_ASSERT_EQUAL_INT(-1, r.fd);
}

/* A regular file has a position on both platforms and reads again past its
 * end; a pipe end has neither (on Windows a socket, whose _lseeki64 would
 * answer anything). */
void
test_fd_seek_tell_regular_and_pipe(void)
{
    write_file(TMP, "0123456789", 10);
    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, TMP));
    TEST_ASSERT_TRUE(velo_file_fd_is_regular(r.fd));
    TEST_ASSERT_EQUAL_INT64(0, velo_file_fd_tell(r.fd));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_seek(r.fd, 4));
    size_t got = 0;
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_some(&r, 3, &got));
    TEST_ASSERT_EQUAL_size_t(3, got);
    TEST_ASSERT_EQUAL_INT(0, memcmp(r.buf, "456", 3));
    TEST_ASSERT_EQUAL_INT64(7, velo_file_fd_tell(r.fd));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_seek(r.fd, 100));
    TEST_ASSERT_EQUAL_INT64(100, velo_file_fd_tell(r.fd));
    velo_file_reader_close(&r);

    /* Past its end twice, then appended to: a reread sees the new bytes (the
     * Windows CRT would answer 0 again without one). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, TMP));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_size_t(10, r.len);
    FILE *more = fopen(TMP, "ab");
    TEST_ASSERT_NOT_NULL(more);
    TEST_ASSERT_EQUAL_size_t(2, fwrite("ab", 1, 2, more));
    fclose(more);
    TEST_ASSERT_TRUE(velo_file_fd_reread(r.fd));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_size_t(12, r.len);
    velo_file_reader_close(&r);

    int fds[2];
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(fds));
#else
    TEST_ASSERT_EQUAL_INT(0, pipe(fds));
#endif
    TEST_ASSERT_FALSE(velo_file_fd_is_regular(fds[0]));
    TEST_ASSERT_FALSE(velo_file_fd_reread(fds[0]));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_SEEKABLE,
                          velo_file_fd_seek(fds[0], 0));
    TEST_ASSERT_EQUAL_INT64(-1, velo_file_fd_tell(fds[1]));
#if defined(_WIN32)
    velo_ipc_fd_close(fds[0]);
    velo_ipc_fd_close(fds[1]);
#else
    close(fds[0]);
    close(fds[1]);
#endif
}

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h> /* mkdir (the file-root fixture directory below) */
#include <unistd.h>

/* argv[0], recorded by main() — the S2 pin's self-re-exec needs a path back
 * to this same binary (see test_env_var_misconfigured_root_is_loud). */
static const char *g_self_path = NULL;

void
test_read_step_pipe_state_machine(void)
{
    /* Drives velo_file_read_step directly over a nonblocking pipe (no engine):
     * empty -> WOULDBLOCK; after a write -> reads it then WOULDBLOCK again;
     * after the writer closes -> DONE with the accumulated bytes. */
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(p));
    int fl = fcntl(p[0], F_GETFL, 0);
    fcntl(p[0], F_SETFL, fl | O_NONBLOCK);

    velo_file_reader_t r = {.fd = p[0], .buf = malloc(8), .cap = 8, .len = 0};
    TEST_ASSERT_NOT_NULL(r.buf);

    TEST_ASSERT_EQUAL_INT(VELO_FILE_WOULDBLOCK, velo_file_read_step(&r));

    TEST_ASSERT_EQUAL_INT(2, write(p[1], "hi", 2));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_WOULDBLOCK, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_size_t(2, r.len);

    /* Enough bytes to force the buffer to grow past its initial cap of 8. */
    TEST_ASSERT_EQUAL_INT(10, write(p[1], "0123456789", 10));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_WOULDBLOCK, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_size_t(12, r.len);

    close(p[1]); /* EOF */
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_STRING("hi0123456789", r.buf);

    close(p[0]);
    free(r.buf);
}

void
test_write_step_pipe_state_machine(void)
{
    /* Drives velo_file_write_step directly over a nonblocking pipe (no engine):
     * a payload larger than the pipe buffer drains partially then WOULDBLOCKs;
     * draining the read end lets it resume, until every byte is written. */
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(p));
    for (int e = 0; e < 2; e++) {
        int fl = fcntl(p[e], F_GETFL, 0);
        fcntl(p[e], F_SETFL, fl | O_NONBLOCK);
    }

    const size_t n = 1u << 20; /* 1 MiB — far larger than the pipe buffer */
    char *payload = malloc(n);
    TEST_ASSERT_NOT_NULL(payload);
    memset(payload, 'x', n);
    velo_file_writer_t w = {
        .fd = p[1], .buf = payload, .len = n, .sent = 0, .cap = n};

    /* The first drain fills the pipe and parks with bytes still pending. */
    TEST_ASSERT_EQUAL_INT(VELO_FILE_WOULDBLOCK, velo_file_write_step(&w));
    TEST_ASSERT_TRUE(w.sent > 0 && w.sent < w.len);

    size_t total_read = 0;
    char rbuf[65536];
    velo_file_step_t step;
    while ((step = velo_file_write_step(&w)) == VELO_FILE_WOULDBLOCK) {
        for (;;) {
            ssize_t rn = read(p[0], rbuf, sizeof rbuf);
            if (rn <= 0) {
                break; /* EAGAIN: the pipe is drained for now */
            }
            total_read += (size_t)rn;
        }
    }
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, step);
    for (;;) { /* drain whatever the final write left buffered */
        ssize_t rn = read(p[0], rbuf, sizeof rbuf);
        if (rn <= 0) {
            break;
        }
        total_read += (size_t)rn;
    }
    TEST_ASSERT_EQUAL_size_t(n, total_read);

    close(p[0]);
    close(p[1]);
    free(payload);
}

/* ---------------------------------------------------------------------
 * backlog #80 slice 80-1: the --file-root sandbox's escape-test pins.
 *
 * Every test below (except the env-var one) calls velo_file_set_root, which
 * reconfigures the process-wide seam IMMEDIATELY and unconditionally — it
 * does not care what any earlier test did — so these can run in any order.
 * tearDown() (above) clears the root after EVERY test in this file,
 * including the pre-existing ones above this block, so a plain no-root run
 * stays exactly today's behaviour: THAT is the regression pin (CLAUDE.md
 * "never break the no-root path") and it needs no dedicated test of its
 * own — every test above this comment already IS one.
 *
 * The one exception is test_env_var_root_before_any_other_open, which MUST
 * run before any other test in this binary calls velo_file_reader_open or
 * velo_file_writer_open (see its own comment) — hence its position at the
 * very front of main()'s RUN_TEST list, not down here with its siblings.
 */
#define FR_ROOT "velo_test_fileroot_root"
#define FR_OUTSIDE "velo_test_fileroot_outside.txt"
#define FR_ESCAPED "velo_test_fileroot_escaped.txt" /* must NEVER exist */
/* B1 (review): a create-target symlink pair, planted INSIDE the root and
 * pointing OUTSIDE it — a REAL, pre-existing target (content must survive a
 * refused overwrite) and a DANGLING one (target must never be created). */
#define FR_WRITE_TARGET "velo_test_fileroot_write_target.txt"
#define FR_DANGLE_TARGET                                                       \
    "velo_test_fileroot_dangle_target.txt" /* must                             \
                                               NEVER                           \
                                               exist */

static void
fr_make_fixture(void)
{
    mkdir(FR_ROOT, 0700);
    write_file(FR_ROOT "/hello.txt", "inside", 6);
    write_file(FR_OUTSIDE, "outside", 7);
    remove(FR_ROOT "/evil_link.txt");
    TEST_ASSERT_EQUAL_INT(0,
                          symlink("../" FR_OUTSIDE, FR_ROOT "/evil_link.txt"));
    write_file(FR_WRITE_TARGET, "ORIGINAL_UNTOUCHED", 19);
    remove(FR_ROOT "/real_write_link");
    TEST_ASSERT_EQUAL_INT(
        0, symlink("../" FR_WRITE_TARGET, FR_ROOT "/real_write_link"));
    remove(FR_ROOT "/dangling_write_link");
    TEST_ASSERT_EQUAL_INT(
        0, symlink("../" FR_DANGLE_TARGET, FR_ROOT "/dangling_write_link"));
}

static void
fr_remove_fixture(void)
{
    remove(FR_ROOT "/hello.txt");
    remove(FR_ROOT "/evil_link.txt");
    remove(FR_ROOT "/newfile.txt");
    remove(FR_ROOT "/real_write_link");
    remove(FR_ROOT "/dangling_write_link");
    remove(FR_ROOT);
    remove(FR_OUTSIDE);
    remove(FR_ESCAPED);
    remove(FR_WRITE_TARGET);
    remove(FR_DANGLE_TARGET); /* must never have been created; harmless if
                                 it wasn't */
}

/* MUST RUN FIRST OF EVERY TEST IN THIS BINARY — see the block comment above
 * and the RUN_TEST ordering at the bottom of this file. VELO_FILE_ROOT is
 * consulted by the seam's lazy env path exactly ONCE per process, on the
 * very FIRST checked open (velo_file_reader_open / velo_file_writer_open);
 * once any earlier test calls either with the env unset, that check
 * latches "no root" for the rest of the binary (DEC-80-5: an explicit
 * velo_file_set_root call — including tearDown's own NULL — always wins
 * over the environment from then on), and this pin could no longer observe
 * the env path at all. */
void
test_env_var_root_before_any_other_open(void)
{
    /* N1 (review): name the REAL cause up front. If a future test insertion
     * violates the "must run first" ordering above, `velo_file_root_active()`
     * is already true here (some earlier test's root leaked in — or, more
     * likely, the CAS already latched "no root" from an earlier check with
     * the env unset) and this fails with the actual constraint instead of
     * an unrelated-looking assertion three lines down. */
    TEST_ASSERT_FALSE_MESSAGE(
        velo_file_root_active(),
        "test_env_var_root_before_any_other_open must run before any other "
        "checked open in this binary — see its own comment");
    fr_make_fixture();
    char abs_root[VELO_FILE_PATH_MAX];
    TEST_ASSERT_NOT_NULL(realpath(FR_ROOT, abs_root));
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT", abs_root, 1));

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, "hello.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_MEMORY("inside", r.buf, 6);
    velo_file_reader_close(&r);
    TEST_ASSERT_TRUE(velo_file_root_active());

    velo_file_reader_t esc;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&esc, "../" FR_OUTSIDE));

    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT"));
    fr_remove_fixture();
    /* tearDown() still runs velo_file_set_root(NULL) next — harmless, and
     * exactly what puts every LATER test back at "no root". */
}

/* (a) '..' traversal is refused. */
void
test_root_refuses_dotdot_read(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "../" FR_OUTSIDE));
    TEST_ASSERT_EQUAL_INT(-1, r.fd);

    fr_remove_fixture();
}

/* (b) a symlink INSIDE the root pointing OUTSIDE it is refused — pinned
 * under BOTH mechanisms this box can run, so the suite exercises whichever
 * one is live AND the one it is not (VELO_FILE_ROOT_FORCE_FALLBACK). Per
 * DEC-80-2 the assertion is IDENTICAL either way for this STATIC layout:
 * the kernel arm catches it via RESOLVE_BENEATH, the fallback via realpath
 * resolving the symlink to its real, outside target before the prefix
 * check. Only a concurrent TOCTOU race is the fallback's documented,
 * weaker case, which a single-threaded test cannot exercise. */
void
test_root_refuses_symlink_escape(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_reader_t r;
    velo_error_code_t rc = velo_file_reader_open(&r, "evil_link.txt");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED, rc);

    fr_remove_fixture();
}

void
test_root_refuses_symlink_escape_forced_fallback(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    TEST_ASSERT_FALSE_MESSAGE(velo_file_root_is_kernel_enforced(),
                              "the force-fallback test hook did not take");

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "evil_link.txt"));

    fr_remove_fixture();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
}

/* Under a root an open failure keeps its kind, with either mechanism: a
 * missing file, a create in a missing directory, a file as a directory. */
static void
fr_assert_open_kinds(void)
{
    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_reader_open(&r, "no_such.txt"));
    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_writer_open_mode(&w, "no_such_dir/new.txt",
                                                     VELO_FILE_WRITE_TRUNCATE,
                                                     0644));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_reader_open(&r, "hello.txt/x"));
}

void
test_root_open_failure_kinds(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    fr_assert_open_kinds();
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    fr_assert_open_kinds();
    fr_remove_fixture();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
}

/* An open of a path OUTSIDE the root answers the sandbox refusal whether the
 * target exists or not, so a program cannot probe the host by comparing
 * "not found" with "denied". Both mechanisms, read and create. */
static void
fr_assert_outside_is_uniform(void)
{
    velo_file_reader_t r;
    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "../" FR_OUTSIDE));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "../no_such_outside.txt"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_reader_open(&r, "../no_such_outside_dir/x/y.txt"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_writer_open_mode(&w, "../no_such_outside_dir/new.txt",
                                   VELO_FILE_WRITE_TRUNCATE, 0644));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open_mode(&w, "../" FR_ESCAPED,
                                                     VELO_FILE_WRITE_TRUNCATE,
                                                     0644));
    TEST_ASSERT_EQUAL_INT(0, access(FR_ESCAPED, F_OK) == 0);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "dangle_rel"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "dangle_abs"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "dangle_dir/x"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open_mode(&w, "dangle_dir/x",
                                                     VELO_FILE_WRITE_TRUNCATE,
                                                     0644));
}

void
test_root_outside_path_never_reveals_existence(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(
        0, symlink("../no_such_outside_target", FR_ROOT "/dangle_rel"));
    TEST_ASSERT_EQUAL_INT(
        0, symlink("/no_such_outside_target_abs", FR_ROOT "/dangle_abs"));
    TEST_ASSERT_EQUAL_INT(
        0, symlink("../no_such_outside_dir", FR_ROOT "/dangle_dir"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    fr_assert_outside_is_uniform();
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    fr_assert_outside_is_uniform();
    remove(FR_ROOT "/dangle_rel");
    remove(FR_ROOT "/dangle_abs");
    remove(FR_ROOT "/dangle_dir");
    fr_remove_fixture();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
}

/* (c) an absolute path is refused, distinctly (VELO_ERROR_FILE_DENIED, never
 * an ordinary VELO_ERROR_FILE_OPEN) whether or not the target exists. */
void
test_root_refuses_absolute_read(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_reader_open(&r, "/etc/hostname"));

    fr_remove_fixture();
}

/* (d) a legitimate file inside the root opens and reads normally — and
 * DEC-80-4's "never the process cwd": a same-named file sitting in the
 * test binary's own cwd must not be the one read. */
void
test_root_allows_legitimate_read_resolves_against_root_not_cwd(void)
{
    fr_make_fixture();
    write_file("hello.txt", "cwd copy: must not be read!!", 29);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_reader_t r;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_reader_open(&r, "hello.txt"));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_file_read_step(&r));
    TEST_ASSERT_EQUAL_size_t(6, r.len);
    TEST_ASSERT_EQUAL_MEMORY("inside", r.buf, 6);
    velo_file_reader_close(&r);

    remove("hello.txt");
    fr_remove_fixture();
}

/* (e) a write/create inside the root works (and lands INSIDE it, not the
 * cwd); a create at "../x" is refused and never touches the filesystem
 * outside the root. */
void
test_root_allows_create_inside_refuses_dotdot_create(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_writer_t w;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_writer_open(&w, "newfile.txt", false));
    velo_file_writer_close(&w);
    velo_file_info_t inside;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat(FR_ROOT "/newfile.txt", &inside));
    TEST_ASSERT_TRUE_MESSAGE(inside.exists,
                             "the create landed outside the root");

    velo_file_writer_t bad;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_writer_open(&bad, "../" FR_ESCAPED, false));
    TEST_ASSERT_EQUAL_INT(-1, bad.fd);
    velo_file_info_t escaped;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat(FR_ESCAPED, &escaped));
    TEST_ASSERT_FALSE_MESSAGE(escaped.exists,
                              "a refused create must not touch the "
                              "filesystem outside the root");

    fr_remove_fixture();
}

/* B1 (review, formerly a live BLOCKER): the fallback arm's CREATE path used
 * to validate only the target's PARENT and then open() the literal joined
 * path with no symlink guard — a symlink planted INSIDE the root and
 * pointing OUTSIDE it (real-target OR dangling) was silently followed,
 * writing/creating outside the sandbox with no race required. The kernel
 * arm always refused both cases (RESOLVE_BENEATH rejects a symlink whose
 * resolution leaves the dirfd's tree regardless of O_CREAT); only the
 * fallback — the ONLY arm on Windows — was broken. Pinned against BOTH
 * arms, mirroring the read-side symlink pair above, and asserting the
 * outside filesystem is untouched/uncreated either way. */
void
test_root_refuses_symlink_escape_on_create(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_writer_t real_w;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_writer_open(&real_w, "real_write_link", false));
    TEST_ASSERT_EQUAL_INT(-1, real_w.fd);

    velo_file_writer_t dangling_w;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_writer_open(&dangling_w, "dangling_write_link", false));
    TEST_ASSERT_EQUAL_INT(-1, dangling_w.fd);

    /* Neither refusal touched the filesystem outside the root. */
    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_read_all(FR_WRITE_TARGET, &buf, &len));
    TEST_ASSERT_EQUAL_size_t(19, len);
    TEST_ASSERT_EQUAL_MEMORY("ORIGINAL_UNTOUCHED", buf, 19);
    free(buf);
    velo_file_info_t dangle;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat(FR_DANGLE_TARGET, &dangle));
    TEST_ASSERT_FALSE_MESSAGE(dangle.exists,
                              "a refused create must not touch the "
                              "filesystem outside the root");

    fr_remove_fixture();
}

void
test_root_refuses_symlink_escape_on_create_forced_fallback(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    TEST_ASSERT_FALSE_MESSAGE(velo_file_root_is_kernel_enforced(),
                              "the force-fallback test hook did not take");

    velo_file_writer_t real_w;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_writer_open(&real_w, "real_write_link", false));
    TEST_ASSERT_EQUAL_INT(-1, real_w.fd);

    velo_file_writer_t dangling_w;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FILE_DENIED,
        velo_file_writer_open(&dangling_w, "dangling_write_link", false));
    TEST_ASSERT_EQUAL_INT(-1, dangling_w.fd);

    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_read_all(FR_WRITE_TARGET, &buf, &len));
    TEST_ASSERT_EQUAL_size_t(19, len);
    TEST_ASSERT_EQUAL_MEMORY("ORIGINAL_UNTOUCHED", buf, 19);
    free(buf);
    velo_file_info_t dangle;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat(FR_DANGLE_TARGET, &dangle));
    TEST_ASSERT_FALSE_MESSAGE(dangle.exists,
                              "a refused create must not touch the "
                              "filesystem outside the root");

    fr_remove_fixture();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
}

/* S1 (review): path.exists/is_file/is_dir/size (velo_pathlang_stat, both
 * backends) used to call velo_file_stat DIRECTLY — a third, unguarded
 * filesystem entry point that let a sandboxed program probe the
 * existence/type/size of ANY host path. Pinned at the CORE seam
 * (velo_file_stat_rooted) rather than through the language surface: this
 * file has no lang dependency, and the core function is the one both
 * backends now share (pathlang.c's velo_pathlang_stat calls it). */
void
test_stat_rooted_hides_outside_reports_inside(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    velo_file_info_t outside;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat_rooted("/etc/hostname", &outside));
    TEST_ASSERT_FALSE_MESSAGE(outside.exists,
                              "an absolute path must read as absent under "
                              "a root");

    velo_file_info_t dotdot;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat_rooted("../" FR_OUTSIDE, &dotdot));
    TEST_ASSERT_FALSE_MESSAGE(dotdot.exists,
                              "a '..' escape must read as absent under a "
                              "root");

    velo_file_info_t inside;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat_rooted("hello.txt", &inside));
    TEST_ASSERT_TRUE_MESSAGE(inside.exists,
                             "a legitimate path inside the root must still "
                             "answer normally");
    TEST_ASSERT_TRUE(inside.is_file);
    TEST_ASSERT_EQUAL_INT64(6, inside.size);

    fr_remove_fixture();
}

/* fs.stat's core under a root, for whichever mechanism is live: a refused
 * path is VELO_ERROR_FILE_DENIED (never "absent", unlike the path module's
 * stat), a link escaping the root is refused when followed and reported as
 * itself when not, and a failure inside the root keeps its kind. */
static void
fr_assert_meta(void)
{
    velo_file_meta_t m;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_meta_rooted("/etc/hostname", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_meta_rooted("../" FR_OUTSIDE, true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_meta_rooted("../" FR_OUTSIDE, false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_DENIED,
                          velo_file_meta_rooted("evil_link.txt", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("evil_link.txt", false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_SYMLINK, m.type);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("hello.txt", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, m.type);
    TEST_ASSERT_EQUAL_INT64(6, m.size);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("hello.txt", false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_FILE, m.type);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_meta_rooted(".", false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_DIR, m.type);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_meta_rooted("no_such.txt", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_meta_rooted("no_such.txt", false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_DIR,
                          velo_file_meta_rooted("hello.txt/x", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_meta_rooted("", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_meta_rooted("", false, &m));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_meta_rooted("/dev/null", true, &m));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_TYPE_OTHER, m.type);
}

void
test_meta_rooted_both_mechanisms(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
#ifdef __linux__
    TEST_ASSERT_TRUE(velo_file_root_is_kernel_enforced());
#endif
    fr_assert_meta();
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT_FORCE_FALLBACK", "1", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));
    TEST_ASSERT_FALSE(velo_file_root_is_kernel_enforced());
    fr_assert_meta();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_FILE_ROOT_FORCE_FALLBACK"));
    fr_remove_fixture();
}

/* S2 (review, formerly silent): a MISCONFIGURED VELO_FILE_ROOT (empty,
 * nonexistent, or a file) used to degrade to fully unrestricted with ZERO
 * diagnostic output — exactly the ONE deployment shape DEC-80-5 exists for
 * (a generated native binary, which never configures a log stream, so
 * VELO_WARNING silently discarded the message). This needs a FRESH PROCESS:
 * the lazy env check fires once per process, and every test above this one
 * has already consumed it in THIS one — rather than a whole new CMake
 * target, this binary re-execs itself into a one-shot PROBE MODE (see
 * main(), gated on VELO_TEST_FILE_S2_PROBE) and the parent captures the
 * child's stderr through the velo_capture_stderr_* idiom (test_helpers.h):
 * redirecting fd 2 here is inherited by system()'s child exactly as it
 * would be by any other fork+exec. */
void
test_env_var_misconfigured_root_is_loud(void)
{
    TEST_ASSERT_NOT_NULL_MESSAGE(g_self_path, "main() did not record argv[0]");
    int saved = -1;
    FILE *cap = velo_capture_stderr_begin(&saved);
    TEST_ASSERT_NOT_NULL(cap);

    char cmd[VELO_FILE_PATH_MAX + 96];
    int n = snprintf(cmd, sizeof cmd,
                     "VELO_FILE_ROOT=velo_test_fileroot_does_not_exist "
                     "VELO_TEST_FILE_S2_PROBE=1 %s >/dev/null",
                     g_self_path);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof cmd);
    int rc = system(cmd);
    TEST_ASSERT_EQUAL_INT(0, rc);

    char out[512];
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stderr_end(saved, cap, out, sizeof out));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(out, "VELO_FILE_ROOT"),
        "a misconfigured VELO_FILE_ROOT must report LOUDLY, not silently");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "UNRESTRICTED"),
                                 "the report must say the process is now "
                                 "running unrestricted");
}

/* velo_file_read_all is velo's OWN io (the loader's module-source read, the
 * debug REPL's program load — DEC-80-1) and must stay UNSANDBOXED even
 * while a root is active: otherwise --file-root would make velo unable to
 * read the very program it was asked to run whenever the script path is
 * absolute — exactly the invariant this pin exists to keep intact (a
 * regression here reads as "cannot read module" the instant anyone passes
 * an absolute script path under a root, as this slice's own smoke test
 * found before this fix). */
void
test_read_all_bypasses_the_sandbox(void)
{
    fr_make_fixture();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root(FR_ROOT));

    char abs_outside[VELO_FILE_PATH_MAX];
    TEST_ASSERT_NOT_NULL(realpath(FR_OUTSIDE, abs_outside));
    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_read_all(abs_outside, &buf, &len));
    TEST_ASSERT_EQUAL_size_t(7, len);
    TEST_ASSERT_EQUAL_MEMORY("outside", buf, 7);
    free(buf);

    fr_remove_fixture();
}
#endif /* !_WIN32 */

/*
 * THE CALLER'S SCHEDULER BINDING SURVIVES THE READ, and the bug this pins was
 * measured rather than imagined (D2 slice 6).
 *
 * velo_file_read_all boots a PRIVATE scheduler and engine, and that boot
 * ATTACHES the private scheduler to the calling thread; the matching
 * velo_scheduler_destroy then DETACHES it, which clears the thread's binding
 * outright. On a thread that was already running a scheduler that is a theft,
 * not a restore: the caller returns with velo_scheduler_self() == NULL, and the
 * NEXT thing it does fails somewhere with no connection to the read. The shell
 * debug arm hit exactly that — loading a program from inside a `dbg` command
 * left the shell's core unbound, and its following dispatch raised
 * `velo__io_wait: no running scheduler`.
 *
 * The pin is the whole of the contract: bound before, the SAME scheduler bound
 * after. Deleting the re-attach in velo_file_read_all fails the second
 * assertion; it passes vacuously without the FIRST one, which is why the
 * pre-condition is asserted too.
 */
static void
test_read_all_restores_the_callers_scheduler(void)
{
    write_file(TMP, "restore me", 10);

    velo_scheduler_t *mine = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(mine);
    velo_worker_attach(mine);
    TEST_ASSERT_EQUAL_PTR(mine, velo_scheduler_self());

    char *buf = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_read_all(TMP, &buf, &len));
    TEST_ASSERT_EQUAL_PTR(mine, velo_scheduler_self());
    free(buf);

    velo_scheduler_destroy(mine);
}

/* gitea #1582: the DOS device names a Windows rooted open refuses, tested as
 * text on every platform. */
static void
test_dos_device_names(void)
{
    static const char *const yes[] = {
        "CON",    "con",         "NUL.txt",       "a/Com1.log", "a\\LPT9",
        "aux.",   "PRN .x",      "x/y/nul",       "CONIN$",     "conout$",
        "com1:s", "COM\xC2\xB2", "LPT\xC2\xB9.x",
    };
    char dev[16];
    for (size_t i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        TEST_ASSERT_TRUE_MESSAGE(
            velo_file_dos_device_name(yes[i], dev, sizeof dev), yes[i]);
    }
    TEST_ASSERT_TRUE(velo_file_dos_device_name("sub/nul.txt", dev, sizeof dev));
    TEST_ASSERT_EQUAL_STRING("NUL", dev);
    static const char *const no[] = {
        "conx.txt", "console", "COM0",   "COM10", "LPT",   "a.con",
        "nu",       "COMM1",   "x/cons", "",      "a/b/c", "com.1",
    };
    for (size_t i = 0; i < sizeof no / sizeof no[0]; i++) {
        TEST_ASSERT_FALSE_MESSAGE(
            velo_file_dos_device_name(no[i], dev, sizeof dev), no[i]);
    }
}

/* gitea #1604: make_dir with parents over a name the host cannot make (a
 * path past MAX_PATH on Windows) answers instead of walking back to the same
 * parent forever. Anywhere the host takes the path it is made, then removed. */
static void
test_make_dir_parents_over_a_long_path_ends(void)
{
    char path[512];
    size_t n = (size_t)snprintf(path, sizeof path, "mkdir_long_%d", 1604);
    for (int seg = 0; seg < 7; seg++) {
        path[n++] = '/';
        memset(path + n, 'd', 50);
        n += 50;
    }
    path[n] = '\0';
    velo_error_code_t rc = velo_file_make_dir_at(NULL, path, true, 0755);
    TEST_ASSERT_TRUE(rc == VELO_SUCCESS || rc == VELO_ERROR_FILE_NOT_FOUND ||
                     rc == VELO_ERROR_FILE_OPEN);
    (void)velo_file_remove_tree_at(NULL, "mkdir_long_1604", NULL, NULL);
}

#if !defined(_WIN32)
/* The same loop on a POSIX host: a base directory that was removed makes
 * every make_dir under it NOT_FOUND although `.` still stats as a directory;
 * make_dir with parents answers it instead of retrying forever. */
static void
test_make_dir_parents_under_a_removed_base_ends(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir("probe_gone_1604", 0700));
    int fd = open("probe_gone_1604", O_RDONLY | O_DIRECTORY);
    TEST_ASSERT_TRUE(fd >= 0);
    TEST_ASSERT_EQUAL_INT(0, rmdir("probe_gone_1604"));
    velo_file_base_t base = {fd, "/nonexistent/probe_gone_1604"};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_FILE_NOT_FOUND,
                          velo_file_make_dir_at(&base, "./a/b", true, 0755));
    (void)close(fd);
}
#endif

int
main(int argc, char *argv[])
{
#ifndef _WIN32
    /* S2's PROBE MODE (review): a one-shot re-exec target, never the Unity
     * suite itself — see test_env_var_misconfigured_root_is_loud's comment.
     * Checked BEFORE UNITY_BEGIN so the probe process never touches Unity
     * at all. */
    if (getenv("VELO_TEST_FILE_S2_PROBE") != NULL) {
        velo_file_reader_t r;
        (void)velo_file_reader_open(&r, "/etc/hostname");
        velo_file_reader_close(&r); /* NULL-safe / no-op on a failed open;
                                        the ASan tier caught this leaking
                                        (the review's own gate) when it was
                                        missing. */
        return 0;
    }
    g_self_path = argc > 0 ? argv[0] : NULL;
#else
    (void)argc;
    (void)argv;
#endif
    UNITY_BEGIN();
#ifndef _WIN32
    /* MUST BE THE VERY FIRST TEST RUN IN THIS BINARY — see its own comment.
     * It observes the --file-root seam's lazy VELO_FILE_ROOT env path, which
     * only exists to see before ANY test below has made a checked open. */
    RUN_TEST(test_env_var_root_before_any_other_open);
#endif
    RUN_TEST(test_dos_device_names);
    RUN_TEST(test_make_dir_parents_over_a_long_path_ends);
#if !defined(_WIN32)
    RUN_TEST(test_make_dir_parents_under_a_removed_base_ends);
#endif
    RUN_TEST(test_read_all_basic);
    RUN_TEST(test_read_all_empty);
    RUN_TEST(test_read_all_larger_than_initial);
    RUN_TEST(test_read_all_missing);
    RUN_TEST(test_read_all_restores_the_callers_scheduler);
    RUN_TEST(test_reader_writer_regular_file);
    RUN_TEST(test_reader_open_missing);
    RUN_TEST(test_step_after_close_is_error);
    RUN_TEST(test_writer_open_mode_exclusive_and_perm);
    RUN_TEST(test_fd_seek_tell_regular_and_pipe);
    RUN_TEST(test_reader_open_directory_is_dir);
    RUN_TEST(test_fd_read_write_at);
    RUN_TEST(test_meta_without_a_root);
#ifndef _WIN32
    RUN_TEST(test_read_step_pipe_state_machine);
    RUN_TEST(test_write_step_pipe_state_machine);
    /* backlog #80 slice 80-1: the --file-root escape-test pins. */
    RUN_TEST(test_root_refuses_dotdot_read);
    RUN_TEST(test_root_refuses_symlink_escape);
    RUN_TEST(test_root_refuses_symlink_escape_forced_fallback);
    RUN_TEST(test_root_refuses_absolute_read);
    RUN_TEST(test_root_open_failure_kinds);
    RUN_TEST(test_root_outside_path_never_reveals_existence);
    RUN_TEST(test_root_allows_legitimate_read_resolves_against_root_not_cwd);
    RUN_TEST(test_root_allows_create_inside_refuses_dotdot_create);
    /* B1/S1/S2 (adversarial review findings, backlog #80 slice 80-1). */
    RUN_TEST(test_root_refuses_symlink_escape_on_create);
    RUN_TEST(test_root_refuses_symlink_escape_on_create_forced_fallback);
    RUN_TEST(test_stat_rooted_hides_outside_reports_inside);
    RUN_TEST(test_meta_rooted_both_mechanisms);
    RUN_TEST(test_env_var_misconfigured_root_is_loud);
    RUN_TEST(test_read_all_bypasses_the_sandbox);
#endif
    return UNITY_END();
}
