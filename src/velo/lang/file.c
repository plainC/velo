/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file.c
 * @brief domain.velo File value + read cursor over velo_file_reader_t (file.h).
 */

#include "velo/lang/file.h"

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h" /* velo_file_unmap */
#include "velo/future.h"
#include "velo/ipc.h"
#include "velo/lang/cgstr.h" /* velo_cgstr's layout (the open call's path) */
#include "velo/lang/fault_print.h" /* velo_lang_write_error_log */
#include "velo/offload.h"
#include "velo/task_stdio.h" /* velo_task_running_cancelled */

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(_WIN32)
#define VELO_FILE_DUP(fd) velo_ipc_fd_dup(fd)
/* How often a wait looks at a stage's cancel, which no signal brings here. */
#define VELO_LANG_FILE_CANCEL_SLICE_MS 50
#else
#define VELO_FILE_DUP(fd) fcntl((fd), F_DUPFD_CLOEXEC, 0)
#endif

/* Block until @p fd is readable / writable; false if this platform cannot
 * wait at all.
 *
 * The retry behind a VELO_FILE_WOULDBLOCK: these entry points are called from
 * OUTSIDE a task (the pool's flush/close paths), so they cannot park — they
 * block the thread instead. On WINDOWS only a pipe end (a socket) answers
 * WOULDBLOCK, since a CRT descriptor is always blocking. These return false for
 * one rather than silently doing nothing so that IF that invariant is ever
 * broken, every caller bails to an error instead of spinning forever on a wait
 * that cannot make progress — a clean failure beats a hang. Two functions
 * rather than one taking an events mask, because POLLIN/POLLOUT do not exist on
 * Windows and so must not appear at a call site. */
static bool
velo_lang_file_wait_readable(int fd)
{
#if !defined(_WIN32)
    /* A stage's cancel interrupts the wait (velo_thread_interrupt); the
     * caller's read then sees it. */
    (void)velo_ipc_wait_interruptible(fd, false);
    return true;
#else
    /* One slice, and the caller's read asks again, so a stage's cancel
     * (velo_stdio_cancel_bind) is seen: Windows has no signal to end a wait. */
    return velo_ipc_fd_is_pipe(fd) &&
           velo_ipc_poll_in(fd, VELO_LANG_FILE_CANCEL_SLICE_MS) >= 0;
#endif
}

bool
velo_lang_file_wait_writable(int fd)
{
#if !defined(_WIN32)
    (void)velo_ipc_wait_interruptible(fd, true);
    return true;
#else
    /* One slice, and the caller's write asks again: the write is the probe,
     * since WSAPoll can leave a pipe end's room unflagged (seen under wine),
     * and a stage's cancel is looked at between slices. */
    return velo_ipc_fd_is_pipe(fd) &&
           velo_ipc_poll_out(fd, VELO_LANG_FILE_CANCEL_SLICE_MS) >= 0;
#endif
}

/* Close a descriptor this File owns. Both close paths below sit outside any
 * `#if !defined(_WIN32)`: skipping the close on Windows
 * would LEAK one descriptor per opened File. */
static void
velo_lang_file_close_fd(int fd)
{
    if (fd < 0) {
        return;
    }
#if !defined(_WIN32)
    (void)close(fd);
#else
    velo_ipc_fd_close(fd);
#endif
}

/* Slot @p s of @p pool answers no File any more. */
static void
file_slot_clear(velo_lang_file_pool_t *pool, int s)
{
    pool->slot_file[s] = NULL;
    velo_stdio_stream_release(pool->slot_stream[s]);
    pool->slot_stream[s] = NULL;
}

/* @p f leaves @p pool: a slot call stops answering it. */
static void
file_slot_forget(velo_lang_file_pool_t *pool, const struct velo_lang_file *f)
{
    for (int s = 0; s < VELO_STDIO_SLOTS; s++) {
        if (pool->slot_file[s] == f) {
            file_slot_clear(pool, s);
        }
    }
}

/* Set @p f's read buffer aside so it reads into a fresh one; the old one
 * stays until the File is freed (a value may point into it). */
static bool
file_retire_buf(struct velo_lang_file *f)
{
    char **grown = (char **)realloc((void *)f->retired,
                                    (f->nretired + 1) * sizeof *f->retired);
    if (grown == NULL) {
        return false;
    }
    f->retired = grown;
    f->retired[f->nretired++] = f->reader.buf;
    f->reader.buf = NULL;
    f->reader.cap = 0;
    f->rest_out = false;
    return true;
}

/* Empty @p f's read buffer for a read from somewhere else: a buffer a
 * read-to-EOF result may point into is retired, any other is reused. */
static bool
file_drop_buf(struct velo_lang_file *f)
{
    if (f->rest_out && f->reader.len > 0 && !file_retire_buf(f)) {
        return false;
    }
    f->pos = 0;
    f->reader.len = 0;
    return true;
}

/* ---------------------------------------------- offloaded file I/O --- */

static int file_fd_in_process(struct velo_lang_file *f);

/* A File's offloaded read or write (docs/file-api-design.md 7.1). The job
 * owns a duplicate descriptor and its own buffer, so a close or a free of
 * the File while it runs touches nothing it uses. */
typedef struct {
    int fd;
    bool write;
    bool to_end; /* a read: until the end, not one read */
    size_t want; /* a read: bytes per read */
    char *buf;
    size_t len;
    size_t cap;
    bool eof;
    int err;
} file_job_t;

/* Bytes a read-to-the-end job asks for at a time. */
#define FILE_JOB_READ_CHUNK ((size_t)65536)

static void
file_job_free(void *ctx)
{
    file_job_t *j = ctx;
    velo_file_fd_close(j->fd);
    free(j->buf);
    free(j);
}

static void
file_job_body(velo_offload_job_t *job, void *ctx)
{
    file_job_t *j = ctx;
    if (j->write) {
        errno = 0;
        if (velo_file_fd_write_all(j->fd, j->buf, j->len) != 0) {
            j->err = errno != 0 ? errno : EIO;
        }
        return;
    }
    for (;;) {
        if (j->len + j->want + 1 > j->cap) {
            size_t cap = j->cap > 0 ? j->cap * 2 : j->want + 1;
            while (cap < j->len + j->want + 1) {
                cap *= 2;
            }
            char *grown = realloc(j->buf, cap);
            if (grown == NULL) {
                j->err = ENOMEM;
                return;
            }
            j->buf = grown;
            j->cap = cap;
        }
        errno = 0;
        long n = velo_file_fd_read(j->fd, j->buf + j->len, j->want);
        if (n < 0) {
            j->err = errno != 0 ? errno : EIO;
            return;
        }
        if (n == 0) {
            j->eof = true;
            return;
        }
        j->len += (size_t)n;
        if (!j->to_end || velo_offload_abandoned(job)) {
            return;
        }
    }
}

/* Does @p f's I/O on a regular file, the one kind a park must offload? */
static bool
file_is_regular(struct velo_lang_file *f, int fd)
{
    if (f->kind == 0) {
        f->kind = (signed char)(fd >= 0 && f->stream == NULL && !f->pipe &&
                                        velo_file_fd_is_regular(fd)
                                    ? 1
                                    : -1);
    }
    return f->kind > 0;
}

/* Takes @p f's job back, after waiting in place for one still running: its
 * answer (buffer included, the caller frees it) lands in @p out. The job
 * keeps its descriptor, which it closes itself. */
static void
file_job_take(struct velo_lang_file *f, file_job_t *out)
{
    velo_offload_wait(f->job);
    file_job_t *j = f->job_ctx;
    *out = *j;
    out->fd = -1;
    j->buf = NULL;
    velo_offload_release(f->job);
    f->job = NULL;
    f->job_ctx = NULL;
}

/* Is the job out on @p f a write (else a read)? False with none. */
static bool
file_job_is_write(const struct velo_lang_file *f)
{
    return f->job != NULL && ((const file_job_t *)f->job_ctx)->write;
}

static bool
file_job_start(struct velo_lang_file *f, file_job_t *j, int fd)
{
    j->fd = velo_file_fd_dup(fd);
    if (j->fd < 0) {
        return false;
    }
    velo_offload_job_t *job =
        velo_offload_submit(file_job_body, j, file_job_free);
    if (job == NULL) {
        velo_file_fd_close(j->fd);
        j->fd = -1;
        return false;
    }
    f->job = job;
    f->job_ctx = j;
    return true;
}

/* Grow the reader so @p more bytes and a NUL fit past its end. */
static bool
file_reader_room(struct velo_lang_file *f, size_t more)
{
    velo_file_reader_t *r = &f->reader;
    if (more > SIZE_MAX - r->len - 1) {
        return false;
    }
    size_t need = r->len + more + 1;
    if (need <= r->cap) {
        return true;
    }
    size_t cap = r->cap > 0 ? r->cap : 64;
    while (cap < need) {
        cap *= 2;
    }
    char *grown = realloc(r->buf, cap);
    if (grown == NULL) {
        return false;
    }
    r->buf = grown;
    r->cap = cap;
    return true;
}

/* Appends what a finished read job read; DONE (with @p got 0 at the end) or
 * ERROR, as velo_file_read_some answers. */
static velo_file_step_t
file_job_collect(struct velo_lang_file *f, size_t *got)
{
    assert(!file_job_is_write(f));
    file_job_t j;
    file_job_take(f, &j);
    velo_file_step_t step = VELO_FILE_DONE;
    if (j.err != 0) {
        errno = j.err;
        step = VELO_FILE_ERROR;
    } else if (!file_reader_room(f, j.len)) {
        step = VELO_FILE_ERROR;
    } else {
        if (j.len > 0) {
            memcpy(f->reader.buf + f->reader.len, j.buf, j.len);
            f->reader.len += j.len;
        }
        f->reader.buf[f->reader.len] = '\0';
        *got = j.len;
    }
    free(j.buf);
    return step;
}

/* Records the write error @p err on the latching @p f (the first one stays)
 * and drops its pending bytes. */
static void
file_latch_set(struct velo_lang_file *f, int err)
{
    if (f->write_error == VELO_SUCCESS) {
        f->write_error = velo_file_errno_code(err != 0 ? err : EIO);
    }
    f->writer.sent = f->writer.len;
}

/* A failed write of an open() File LATCHES (docs/file-api-design.md 4.3):
 * true, and the write is over. False for any other File, a closed one, or a
 * stage's cancel: the write fails (errno kept). */
static bool
file_latch(struct velo_lang_file *f, int err)
{
    if (!f->latches || f->closed || velo_stdio_cancelled()) {
        return false;
    }
    file_latch_set(f, err);
    return true;
}

/* Lands a finished write job: false when it failed (errno set), unless its
 * failure latched. */
static bool
file_job_finish_write(struct velo_lang_file *f)
{
    file_job_t j;
    file_job_take(f, &j);
    free(j.buf);
    if (j.err != 0) {
        errno = j.err;
        return file_latch(f, j.err);
    }
    return true;
}

/* One read of at most @p want bytes (with @p to_end, everything up to the
 * end; with @p exact, all @p want short of the end) under a park:
 * velo_file_read_some's twin. A read the page cache answers runs in place;
 * any other hops to the pool, and WOULDBLOCK with f->job set says to park on
 * its future. DONE's @p got is 0 at the end. */
static velo_file_step_t
file_read_parked(struct velo_lang_file *f, size_t want, bool to_end, bool exact,
                 size_t *got)
{
    *got = 0;
    if (f->job != NULL) {
        if (!velo_future_is_ready(velo_offload_future(f->job))) {
            return VELO_FILE_WOULDBLOCK;
        }
        if (!file_job_is_write(f)) {
            const file_job_t *j = f->job_ctx;
            bool met_end = j->to_end;
            velo_file_step_t step = file_job_collect(f, got);
            /* A to-the-end read is DONE only at the end: a one-read job a
             * cancelled park left out is not that. */
            if (step != VELO_FILE_DONE || !to_end || met_end) {
                return step;
            }
        } else if (!file_job_finish_write(f)) {
            /* A write a cancelled park left out lands before this read. */
            return VELO_FILE_ERROR;
        }
    }
    for (;;) {
        if (!file_reader_room(f, want)) {
            return VELO_FILE_ERROR;
        }
        long n = velo_file_fd_read_nowait(f->reader.fd,
                                          f->reader.buf + f->reader.len, want);
        if (n == -1) {
            return VELO_FILE_ERROR;
        }
        if (n == -2) {
            break;
        }
        f->reader.len += (size_t)n;
        f->reader.buf[f->reader.len] = '\0';
        *got += (size_t)n;
        if (n == 0 || (!to_end && (!exact || (size_t)n == want))) {
            return VELO_FILE_DONE;
        }
        if (!to_end) {
            /* A cached prefix: the rest of an exact read hops. No test pins
             * this arm (none controls the page cache). */
            want -= (size_t)n;
            break;
        }
    }
    file_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        return VELO_FILE_ERROR;
    }
    j->to_end = to_end;
    j->want = want;
    if (!file_job_start(f, j, f->reader.fd)) {
        free(j);
        /* No pool: the read waits in place. */
        size_t more = 0;
        velo_file_step_t step =
            to_end ? velo_file_read_step(&f->reader)
                   : velo_file_read_some(&f->reader, want, &more);
        *got += more;
        return step;
    }
    return VELO_FILE_WOULDBLOCK;
}

/* The one read the need_* functions issue: under @p park through the pool
 * for a regular file, otherwise in place, a job still out first collected so
 * the descriptor's offset and the buffer agree. @p want 0 reads to the end
 * (velo_file_read_step's answer); otherwise one read (velo_file_read_some's,
 * @p got 0 at the end). */
static velo_file_step_t
file_read(struct velo_lang_file *f, size_t want, bool park, bool exact,
          size_t *got)
{
    *got = 0;
    bool to_end = want == 0;
    if (park && file_is_regular(f, f->reader.fd)) {
        /* To the end, DONE means the end was met. */
        return file_read_parked(f, to_end ? FILE_JOB_READ_CHUNK : want, to_end,
                                exact, got);
    }
    if (file_job_is_write(f) && !file_job_finish_write(f)) {
        return VELO_FILE_ERROR;
    }
    if (f->job != NULL) {
        velo_file_step_t step = file_job_collect(f, got);
        if (step != VELO_FILE_DONE || (!to_end && *got > 0)) {
            return step;
        }
        if (!to_end) {
            return VELO_FILE_DONE; /* the job met the end */
        }
    }
    (void)file_fd_in_process(f);
    if (to_end) {
        return velo_file_read_step(&f->reader);
    }
    return velo_file_read_some(&f->reader, want, got);
}

bool
velo_lang_file_settle(struct velo_lang_file *f)
{
    if (f->at_job != NULL) {
        /* An abandoned positional call: its write lands, its read is
         * dropped. */
        velo_offload_wait(f->at_job);
        velo_offload_release(f->at_job);
        f->at_job = NULL;
    }
    if (f->job == NULL) {
        return true;
    }
    if (!file_job_is_write(f)) {
        size_t got = 0;
        return file_job_collect(f, &got) == VELO_FILE_DONE;
    }
    return file_job_finish_write(f);
}

struct velo_future *
velo_lang_file_job_future(const struct velo_lang_file *f)
{
    return f != NULL && f->job != NULL ? velo_offload_future(f->job) : NULL;
}

velo_error_code_t
velo_lang_file_unmap(struct velo_lang_file *f)
{
    velo_error_code_t rc = velo_file_unmap(f->map_base, f->map_len);
    f->map_base = NULL;
    f->map_len = 0;
    f->map_writable = false;
    return rc;
}

/* Free @p f and every buffer it holds; its descriptor is already closed. */
static void
file_free(struct velo_lang_file *f)
{
    (void)velo_lang_file_unmap(f);
    velo_offload_release(f->job);
    velo_offload_release(f->at_job);
    for (size_t i = 0; i < f->nretired; i++) {
        free(f->retired[i]);
    }
    free((void *)f->retired);
    free(f->reader.buf);
    free(f->writer.buf);
    free(f);
}

struct velo_lang_file *
velo_lang_file_new(velo_lang_file_pool_t *pool)
{
    struct velo_lang_file *f = calloc(1, sizeof(*f));
    if (f == NULL) {
        return NULL;
    }
    f->reader.fd = -1;
    f->writer.fd = -1;
    f->peer_fd = -1;
    f->owner = pool;
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        struct velo_lang_file **grown = (struct velo_lang_file **)realloc(
            (void *)pool->items, newcap * sizeof(struct velo_lang_file *));
        if (grown == NULL) {
            free(f);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = f;
    return f;
}

void
velo_lang_file_pool_drop(velo_lang_file_pool_t *pool, struct velo_lang_file *f)
{
    if (f == NULL) {
        return;
    }
    if (pool != NULL && pool->count > 0 && pool->items[pool->count - 1] == f) {
        pool->count--; /* the just-minted slot: give it back */
        file_slot_forget(pool, f);
        free(f);
    }
    /* Not the last slot: cannot happen from the open paths (the drop
     * follows the mint with nothing between) — leave the slot to
     * teardown rather than dangle it. */
}

velo_error_code_t
velo_lang_file_open(struct velo_lang_file *f, const char *path)
{
    velo_error_code_t rc = velo_file_reader_open(&f->reader, path);
    if (rc == VELO_SUCCESS) {
        f->owns_fd = true; /* we opened it, so we close it */
    }
    return rc;
}

velo_lang_open_mode_t
velo_lang_file_open_mode_parse(const char *bytes, size_t len)
{
    bool plus = len == 2 && bytes[1] == '+';
    if (len != 1 && !plus) {
        return VELO_LANG_OPEN_BAD;
    }
    switch (bytes[0]) {
    case 'r':
        return plus ? VELO_LANG_OPEN_READ_PLUS : VELO_LANG_OPEN_READ;
    case 'w':
        return plus ? VELO_LANG_OPEN_WRITE_PLUS : VELO_LANG_OPEN_WRITE;
    case 'a':
        return plus ? VELO_LANG_OPEN_APPEND_PLUS : VELO_LANG_OPEN_APPEND;
    case 'x':
        return plus ? VELO_LANG_OPEN_EXCLUSIVE_PLUS : VELO_LANG_OPEN_EXCLUSIVE;
    default:
        return VELO_LANG_OPEN_BAD;
    }
}

bool
velo_lang_open_mode_creates(velo_lang_open_mode_t mode)
{
    return mode != VELO_LANG_OPEN_READ && mode != VELO_LANG_OPEN_READ_PLUS &&
           mode != VELO_LANG_OPEN_BAD;
}

/* Open @p path for writing into @p f as @p mode, creating it with @p perm
 * (velo_file_writer_open_mode), on a non-blocking fd: a write to a slow
 * pipe/socket parks. */
static velo_error_code_t
file_open_write(struct velo_lang_file *f, const char *path,
                velo_file_write_mode_t mode, int perm)
{
    velo_error_code_t rc =
        velo_file_writer_open_mode(&f->writer, path, mode, perm);
    if (rc == VELO_SUCCESS) {
        f->write_mode = true;
        f->owns_fd = true;
        f->append = mode == VELO_FILE_WRITE_APPEND;
    }
    return rc;
}

/* Open @p path for reading and writing into @p f over one descriptor
 * (velo_file_open_read_write): "r+" when @p create is false. */
static velo_error_code_t
file_open_read_write(struct velo_lang_file *f, const char *path, bool create,
                     velo_file_write_mode_t mode, int perm)
{
    int fd = -1;
    velo_error_code_t rc =
        velo_file_open_read_write(path, create, mode, perm, &fd);
    if (rc == VELO_SUCCESS) {
        f->reader.fd = fd;
        f->writer.fd = fd;
        f->read_write = true;
        f->owns_fd = true;
        f->append = create && mode == VELO_FILE_WRITE_APPEND;
    }
    return rc;
}

static velo_error_code_t
file_open_as(struct velo_lang_file *f, const char *path,
             velo_lang_open_mode_t mode, int perm)
{
    switch (mode) {
    case VELO_LANG_OPEN_READ_PLUS:
        return file_open_read_write(f, path, false, VELO_FILE_WRITE_TRUNCATE,
                                    perm);
    case VELO_LANG_OPEN_WRITE_PLUS:
        return file_open_read_write(f, path, true, VELO_FILE_WRITE_TRUNCATE,
                                    perm);
    case VELO_LANG_OPEN_APPEND_PLUS:
        return file_open_read_write(f, path, true, VELO_FILE_WRITE_APPEND,
                                    perm);
    case VELO_LANG_OPEN_EXCLUSIVE_PLUS:
        return file_open_read_write(f, path, true, VELO_FILE_WRITE_EXCLUSIVE,
                                    perm);
    case VELO_LANG_OPEN_WRITE:
        return file_open_write(f, path, VELO_FILE_WRITE_TRUNCATE, perm);
    case VELO_LANG_OPEN_APPEND:
        return file_open_write(f, path, VELO_FILE_WRITE_APPEND, perm);
    case VELO_LANG_OPEN_EXCLUSIVE:
        return file_open_write(f, path, VELO_FILE_WRITE_EXCLUSIVE, perm);
    case VELO_LANG_OPEN_READ:
    case VELO_LANG_OPEN_BAD:
    default:
        return velo_lang_file_open(f, path);
    }
}

/* Every open() File latches a failed write (docs/file-api-design.md 4.3). */
velo_error_code_t
velo_lang_file_open_as(struct velo_lang_file *f, const char *path,
                       velo_lang_open_mode_t mode, int perm)
{
    velo_error_code_t rc = file_open_as(f, path, mode, perm);
    f->latches = rc == VELO_SUCCESS;
    return rc;
}

velo_lang_open_call_t *
velo_lang_file_open_call_create(const struct velo_cgstr *path,
                                const struct velo_cgstr *mode, int64_t perm,
                                velo_lang_fault_kind_t *fault)
{
    velo_lang_open_mode_t m = VELO_LANG_OPEN_READ;
    if (mode != NULL) {
        m = velo_lang_file_open_mode_parse(mode->velo__bytes,
                                           (size_t)mode->velo__len);
        if (m == VELO_LANG_OPEN_BAD) {
            *fault = VELO_LANG_FAULT_FILE_OPEN_BAD_MODE;
            return NULL;
        }
    }
    if (perm < 0 || perm > VELO_LANG_OPEN_PERM_MAX) {
        *fault = VELO_LANG_FAULT_FILE_OPEN_BAD_PERM;
        return NULL;
    }
    size_t len = (size_t)path->velo__len;
    velo_lang_open_call_t *c = calloc(1, sizeof *c);
    char *copy = malloc(len + 1);
    if (c == NULL || copy == NULL) {
        free(c);
        free(copy);
        *fault = VELO_LANG_FAULT_OOM;
        return NULL;
    }
    if (len > 0) {
        memcpy(copy, path->velo__bytes, len);
    }
    copy[len] = '\0';
    c->path = copy;
    c->len = len;
    c->mode = m;
    c->perm = (int)perm;
    c->file.reader.fd = -1;
    c->file.writer.fd = -1;
    c->file.peer_fd = -1;
    return c;
}

void
velo_lang_file_open_body(struct velo_offload_job *job, void *ctx)
{
    (void)job;
    velo_lang_open_call_t *c = ctx;
    c->rc = velo_lang_file_open_as(&c->file, c->path, c->mode, c->perm);
}

void
velo_lang_file_open_free(void *ctx)
{
    velo_lang_open_call_t *c = ctx;
    if (c == NULL) {
        return;
    }
    velo_lang_file_close(&c->file); /* nothing is staged: no write */
    free(c->file.reader.buf);
    free(c->file.writer.buf);
    free(c->path);
    free(c);
}

velo_error_code_t
velo_lang_file_open_take(velo_lang_open_call_t *call,
                         velo_lang_file_pool_t *pool,
                         struct velo_lang_file **out)
{
    *out = NULL;
    if (call == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (call->rc != VELO_SUCCESS) {
        return call->rc;
    }
    struct velo_lang_file *f = velo_lang_file_new(pool);
    if (f == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY; /* the call's free closes it */
    }
    /* Exactly what velo_lang_file_open_as sets; the call keeps nothing. */
    f->reader = call->file.reader;
    f->writer = call->file.writer;
    f->write_mode = call->file.write_mode;
    f->read_write = call->file.read_write;
    f->owns_fd = call->file.owns_fd;
    f->append = call->file.append;
    f->latches = call->file.latches;
    call->file.reader.fd = -1;
    call->file.reader.buf = NULL;
    call->file.writer.fd = -1;
    call->file.writer.buf = NULL;
    call->file.owns_fd = false;
    *out = f;
    return VELO_SUCCESS;
}

/* The descriptor of @p f for a read or write in this process: a pipe end
 * turns non-blocking here, at its first such use, never at pipe(), so an end
 * handed to an external child instead keeps a blocking description. */
static int
file_fd_in_process(struct velo_lang_file *f)
{
    int fd = f->write_mode ? f->writer.fd : f->reader.fd;
#if !defined(_WIN32)
    if (f->nonblock_deferred) {
        f->nonblock_deferred = false;
        (void)velo_ipc_set_nonblocking(fd);
    }
#endif
    return fd;
}

int
velo_lang_file_fd_in_process(struct velo_lang_file *f)
{
    return file_fd_in_process(f);
}

bool
velo_lang_file_drop_read_ahead(struct velo_lang_file *f)
{
    if (!velo_lang_file_settle(f)) {
        return false;
    }
    if (f->reader.len == 0 && !f->done) {
        return true; /* nothing read ahead */
    }
    int64_t off = velo_file_fd_tell(f->reader.fd);
    if (off < 0) {
        return true; /* no position (a FIFO): nothing to move */
    }
    int64_t at = off - (int64_t)(f->reader.len - f->pos);
    if (at != off && velo_file_fd_seek(f->reader.fd, at) != VELO_SUCCESS) {
        return false; /* the write would land after the read-ahead */
    }
    return velo_lang_file_reposition(f, at);
}

velo_error_code_t
velo_lang_file_write(struct velo_lang_file *f, const char *bytes, size_t len)
{
    if (!velo_lang_file_writable(f)) {
        return VELO_ERROR_FILE_OPEN; /* not open for writing */
    }
    if (!velo_lang_file_settle(f)) {
        return VELO_ERROR_FILE_OPEN; /* the write before this one failed */
    }
    if (f->write_error != VELO_SUCCESS && !f->closed) {
        /* A latched File drops what follows. The writer reads as a write of
         * @p len bytes that is over (its count is write()'s answer on the
         * VM); nothing reads its buffer. */
        f->writer.len = len;
        f->writer.sent = len;
        f->written += (int64_t)len;
        return VELO_SUCCESS;
    }
    if (f->read_write && !velo_lang_file_drop_read_ahead(f)) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (f->stream != NULL) {
        f->written += (int64_t)len;
        velo_stdio_write_begin();
        f->stream_broken = fwrite(bytes, 1, len, f->stream) < len &&
                           velo_stdio_write_broke(errno);
        return VELO_SUCCESS;
    }
    if (len > f->writer.cap) {
        char *grown = realloc(f->writer.buf, len);
        if (grown == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        f->writer.buf = grown;
        f->writer.cap = len;
    }
    if (len > 0) {
        memcpy(f->writer.buf, bytes, len);
    }
    f->writer.len = len;
    f->writer.sent = 0;
    f->written += (int64_t)len;
    return VELO_SUCCESS;
}

velo_file_step_t
velo_lang_file_write_step(struct velo_lang_file *f)
{
    if (!velo_lang_file_writable(f)) {
        return VELO_FILE_ERROR;
    }
    if (f->stream != NULL) {
        if (f->stream_broken) {
            errno = EPIPE;
            return VELO_FILE_ERROR;
        }
        return VELO_FILE_DONE; /* fwrite took it */
    }
    (void)file_fd_in_process(f);
    velo_file_step_t step = velo_file_write_step(&f->writer);
    if (step == VELO_FILE_ERROR && file_latch(f, errno)) {
        return VELO_FILE_DONE;
    }
    return step;
}

velo_file_step_t
velo_lang_file_write_step_park(struct velo_lang_file *f)
{
    if (!velo_lang_file_writable(f)) {
        return VELO_FILE_ERROR;
    }
    if (f->job != NULL) {
        if (!velo_future_is_ready(velo_offload_future(f->job))) {
            return VELO_FILE_WOULDBLOCK;
        }
        if (file_job_is_write(f)) {
            return file_job_finish_write(f) ? VELO_FILE_DONE : VELO_FILE_ERROR;
        }
        /* A read a cancelled park left out: its bytes join the buffer. */
        if (!velo_lang_file_settle(f)) {
            return VELO_FILE_ERROR;
        }
    }
    size_t rest = f->writer.len - f->writer.sent;
    if (f->stream == NULL && rest > 0 && file_is_regular(f, f->writer.fd)) {
        file_job_t *j = calloc(1, sizeof(*j));
        char *bytes = j != NULL ? malloc(rest) : NULL;
        if (bytes != NULL) {
            memcpy(bytes, f->writer.buf + f->writer.sent, rest);
            j->write = true;
            j->buf = bytes;
            j->len = rest;
            if (file_job_start(f, j, f->writer.fd)) {
                f->writer.sent = f->writer.len; /* the job's bytes now */
                return VELO_FILE_WOULDBLOCK;
            }
        }
        free(bytes);
        free(j); /* no pool: the write runs in place */
    }
    return velo_lang_file_write_step(f);
}

static velo_stdio_step_t
file_pending_step(void *arg)
{
    struct velo_lang_file *f = arg;
    errno = 0;
    velo_file_step_t step = velo_lang_file_write_step_park(f);
    if (step == VELO_FILE_DONE) {
        return VELO_STDIO_DONE;
    }
    if (step == VELO_FILE_WOULDBLOCK) {
        return VELO_STDIO_WOULDBLOCK;
    }
    return f->pipe && errno == EPIPE ? VELO_STDIO_BROKEN : VELO_STDIO_ERROR;
}

velo_stdio_step_t
velo_lang_file_write_park(struct velo_lang_file *f, const char *bytes,
                          size_t len)
{
    if (velo_lang_file_write(f, bytes, len) != VELO_SUCCESS) {
        return VELO_STDIO_ERROR;
    }
    velo_stdio_step_t step = file_pending_step(f);
    if (step == VELO_STDIO_WOULDBLOCK &&
        !velo_stdio_pend(f->writer.fd, file_pending_step, f)) {
        return VELO_STDIO_ERROR;
    }
    if (step == VELO_STDIO_WOULDBLOCK) {
        velo_stdio_pend_future(velo_lang_file_job_future(f));
    }
    return step;
}

velo_stdio_step_t
velo_lang_file_write_nopark(struct velo_lang_file *f, const char *bytes,
                            size_t len)
{
    if (velo_lang_file_write(f, bytes, len) != VELO_SUCCESS) {
        return VELO_STDIO_ERROR;
    }
    for (;;) {
        errno = 0;
        velo_file_step_t step = velo_lang_file_write_step(f);
        if (step == VELO_FILE_DONE) {
            return VELO_STDIO_DONE;
        }
        if (f->pipe && velo_task_running_cancelled()) {
            f->writer.sent = f->writer.len; /* a cleanup's write is dropped */
            return VELO_STDIO_DONE;
        }
        if (step == VELO_FILE_ERROR) {
            return f->pipe && errno == EPIPE ? VELO_STDIO_BROKEN
                                             : VELO_STDIO_ERROR;
        }
        if (f->pipe) {
            return VELO_STDIO_WOULDBLOCK;
        }
        if (!velo_lang_file_wait_writable(f->writer.fd)) {
            return VELO_STDIO_ERROR;
        }
    }
}

velo_error_code_t
velo_lang_file_write_blocking(struct velo_lang_file *f, const char *bytes,
                              size_t len)
{
    velo_error_code_t rc = velo_lang_file_write(f, bytes, len);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    for (;;) {
        velo_file_step_t step = velo_lang_file_write_step(f);
        if (step == VELO_FILE_DONE) {
            return VELO_SUCCESS;
        }
        if (step == VELO_FILE_ERROR) {
            return VELO_ERROR_FILE_OPEN; /* a write error */
        }
        if (!velo_lang_file_wait_writable(f->writer.fd)) {
            return VELO_ERROR_FILE_OPEN; /* cannot wait: do not spin */
        }
    }
}

/* Adopt an already-open descriptor (stdin). Two Windows caveats, and neither
 * is theoretical for `examples/read_input.velo`:
 *
 * - A BOUND fd keeps whatever mode it already has, so unlike a file this
 *   opened itself, stdin stays in the CRT's default TEXT mode. That is
 *   deliberate rather than an oversight: it is what makes a piped "a\nb\n"
 *   arrive as "a\nb\n" (the writer's "\r\n" is collapsed back), whereas
 *   forcing _O_BINARY would hand the program a trailing "\r" on every line.
 *   The cost is that a bound stdin is NOT the byte stream an opened file is —
 *   a 0x1A byte on it reads as a false EOF.
 * - The read cannot park (no non-blocking CRT descriptor, and the IO layer is
 *   a stub), and velo_file_read_step loops to EOF — so on Windows a console
 *   stdin returns only when the peer CLOSES it (Ctrl-Z), not per line. Fine
 *   under a pipe, which is how the tests drive it. */
velo_error_code_t
velo_lang_file_bind_fd(struct velo_lang_file *f, int fd)
{
#if !defined(_WIN32)
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) {
        (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }
#endif
    f->reader.fd = fd;
    f->owns_fd = false; /* a borrowed fd (e.g. stdin): never our close */
    return VELO_SUCCESS;
}

/* Bind @p f to the running task's @p slot. A default or `FILE *` slot is
 * borrowed; a descriptor slot is dup'ed and owned by @p f, so it closes with
 * the task's pool. Maps to a velo error. */
static velo_error_code_t
file_bind_slot(struct velo_lang_file *f, velo_stdio_slot_t slot)
{
    velo_stdio_stream_t *s = velo_stdio_get(slot);
    int fd = s != NULL ? velo_stdio_stream_fd(s) : -1;
    FILE *file = s != NULL ? velo_stdio_stream_file(s) : NULL;
    if (slot == VELO_STDIO_IN && fd < 0) {
        return velo_lang_file_bind_fd(f, 0);
    }
    if (fd >= 0) {
        int mine = VELO_FILE_DUP(velo_stdio_stream_fd_in_process(s));
        if (mine < 0) {
            return VELO_ERROR_FILE_OPEN;
        }
        fd = mine;
        f->owns_fd = true;
        f->pipe = true;
    }
    if (slot == VELO_STDIO_IN) {
        f->reader.fd = fd;
        return VELO_SUCCESS;
    }
    f->write_mode = true;
    f->writer.fd = fd;
    if (fd < 0) {
        f->stream = file != NULL             ? file
                    : slot == VELO_STDIO_OUT ? stdout
                                             : stderr;
        f->pipe = true; /* Whatever it is, EPIPE has the one meaning. */
    }
    return VELO_SUCCESS;
}

struct velo_lang_file *
velo_lang_file_slot(velo_lang_file_pool_t *pool, velo_stdio_slot_t slot,
                    velo_error_code_t *rc)
{
    struct velo_lang_file *f = pool->slot_file[slot];
    velo_stdio_stream_t *now = velo_stdio_get(slot);
    if (f != NULL && !f->closed && pool->slot_stream[slot] == now) {
        /* A stdin() File past its end of input with nothing left buffered
         * reads its descriptor again: a terminal may have more to give. The
         * bytes it handed out stay where they are (a native read() result
         * points into them); a take of no bytes points into no buffer. */
        if (slot == VELO_STDIO_IN && f->done && f->pos >= f->reader.len) {
            if (f->reader.len > 0 && !file_retire_buf(f)) {
                *rc = VELO_ERROR_OUT_OF_MEMORY;
                return NULL;
            }
            f->base += (int64_t)f->reader.len;
            f->done = false;
            f->pos = 0;
            f->reader.len = 0;
        }
        return f;
    }
    file_slot_clear(pool, slot);
    f = velo_lang_file_new(pool);
    if (f == NULL) {
        *rc = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    if (file_bind_slot(f, slot) != VELO_SUCCESS) {
        velo_lang_file_pool_drop(pool, f);
        *rc = VELO_ERROR_LANG_RUNTIME;
        return NULL;
    }
    pool->slot_file[slot] = f;
    pool->slot_stream[slot] = velo_stdio_stream_retain(now);
    return f;
}

velo_error_code_t
velo_lang_file_set_slot(struct velo_lang_file *f, velo_stdio_slot_t slot)
{
    bool in = slot == VELO_STDIO_IN;
    if ((in ? !velo_lang_file_readable(f) : !velo_lang_file_writable(f)) ||
        f->closed) {
        return VELO_ERROR_LANG_RUNTIME;
    }
    velo_stdio_stream_t *s = NULL;
    if (f->stream != NULL) {
        /* The File of a slot's own default restores that default. */
        FILE *own = slot == VELO_STDIO_OUT ? stdout : stderr;
        if (f->stream != own) {
            s = velo_stdio_stream_of_file(f->stream);
            if (s == NULL) {
                return VELO_ERROR_OUT_OF_MEMORY;
            }
        }
    } else {
        int mine = VELO_FILE_DUP(in ? f->reader.fd : f->writer.fd);
        if (mine < 0) {
            return VELO_ERROR_FILE_OPEN;
        }
        s = f->nonblock_deferred ? velo_stdio_stream_of_pipe_end(mine)
                                 : velo_stdio_stream_of_fd(mine);
        if (s == NULL) {
            velo_lang_file_close_fd(mine);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    bool ok = velo_stdio_set(slot, s);
    velo_stdio_stream_release(s);
    return ok ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
}

velo_error_code_t
velo_lang_file_pipe(struct velo_lang_file *f)
{
    int fds[2];
#if defined(_WIN32)
    /* A CRT descriptor cannot park: velo_lang_file_bind_fd says why. */
    if (velo_ipc_pipe(fds) != 0) {
        return VELO_ERROR_FILE_OPEN;
    }
#else
    if (pipe(fds) != 0) {
        return VELO_ERROR_FILE_OPEN;
    }
    for (int i = 0; i < 2; i++) {
        (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    }
    f->nonblock_deferred = true; /* file_fd_in_process */
    /* EPIPE, not the signal: a stage ends as a task, not as the process. An
     * emitted app has no other reason to ignore it. */
    struct sigaction was;
    if (sigaction(SIGPIPE, NULL, &was) == 0 && was.sa_handler == SIG_DFL) {
        (void)signal(SIGPIPE, SIG_IGN);
    }
#endif
    f->reader.fd = fds[0];
    f->peer_fd = fds[1];
    f->owns_fd = true;
    f->pipe = true;
    return VELO_SUCCESS;
}

bool
velo_lang_file_pipe_writer(struct velo_lang_file *r, struct velo_lang_file *w)
{
    if (r->peer_fd < 0) {
        return false;
    }
    w->writer.fd = r->peer_fd;
#if !defined(_WIN32)
    /* The write end's own first use, whatever the read end has done. */
    w->nonblock_deferred = true;
#endif
    w->write_mode = true;
    w->owns_fd = true;
    w->pipe = true;
    r->peer_fd = -1;
    return true;
}

/* Close @p f. A latching File's own descriptor is handed back instead of
 * closed (-1 for any other File, closed here), and a failed flush of its
 * pending bytes latches. With @p wait a write job still out is waited for
 * first, so its failure latches too; without, it runs on to its end on its
 * own descriptor (its read is dropped, its write lands). */
static int
file_close(struct velo_lang_file *f, bool wait)
{
    if (f->closed) {
        return -1;
    }
    if (wait && f->latches && file_job_is_write(f)) {
        (void)file_job_finish_write(f);
    }
    f->closed = true;
    (void)velo_lang_file_unmap(f);
    velo_offload_release(f->job);
    f->job = NULL;
    f->job_ctx = NULL;
    velo_offload_release(f->at_job);
    f->at_job = NULL;
    if (f->peer_fd >= 0) {
        velo_lang_file_close_fd(f->peer_fd);
        f->peer_fd = -1;
    }
    if (f->stream != NULL) {
        return -1;
    }
    int fd = -1;
    if (velo_lang_file_writable(f)) {
        /* Flush any pending bytes (blocking) so nothing is lost, then close.
         * The buffer is freed by the pool. A read-write File's reader shares
         * the one descriptor. */
        for (;;) {
            velo_file_step_t step = velo_file_write_step(&f->writer);
            if (step == VELO_FILE_ERROR && f->latches) {
                file_latch_set(f, errno);
            }
            if (step != VELO_FILE_WOULDBLOCK) {
                break; /* DONE or ERROR */
            }
            if (f->pipe) {
                break; /* no waiting here: it would stop the scheduler */
            }
            if (!velo_lang_file_wait_writable(f->writer.fd)) {
                break; /* cannot wait: do not spin */
            }
        }
        fd = f->writer.fd;
        f->writer.fd = -1;
        f->reader.fd = -1;
    } else {
        /* Release the fd (only if we own it — never close a borrowed stdin)
         * but keep the buffer: a value may still borrow bytes until the pool
         * frees it (velo_file_reader_close would free the buffer too). */
        if (f->owns_fd) {
            fd = f->reader.fd;
        }
        f->reader.fd = -1;
        f->owns_fd = false;
    }
    if (!f->latches) {
        velo_lang_file_close_fd(fd);
        fd = -1;
    }
    return fd;
}

void
velo_lang_file_close(struct velo_lang_file *f)
{
    velo_lang_file_close_fd(file_close(f, false));
}

/* The latch of @p f, consumed. */
static velo_error_code_t
file_latch_take(struct velo_lang_file *f)
{
    velo_error_code_t rc = f->write_error;
    f->write_error = VELO_SUCCESS;
    return rc;
}

int
velo_lang_file_close_detach(struct velo_lang_file *f, velo_error_code_t *latch)
{
    int fd = file_close(f, true);
    *latch = file_latch_take(f);
    return fd;
}

bool
velo_lang_file_close_faults(struct velo_lang_file *f)
{
    /* A cancel's cleanup never waits for a write still on a helper: its
     * latch could only be logged, and the wait would hold the thread. */
    bool cancelled = velo_task_running_cancelled();
    velo_lang_file_close_fd(file_close(f, !cancelled));
    velo_error_code_t latch = file_latch_take(f);
    if (latch == VELO_SUCCESS) {
        return false;
    }
    if (cancelled) {
        velo_lang_write_error_log(); /* DEC-FILE-49: a cancel is no fault */
        return false;
    }
    return true;
}

velo_error_code_t
velo_lang_file_take_write_error(struct velo_lang_file *f)
{
    if (f->latches && file_job_is_write(f)) {
        (void)file_job_finish_write(f);
    }
    return file_latch_take(f);
}

/* A line reader takes this much at a time. */
#define VELO_LANG_FILE_LINE_CHUNK ((size_t)4096)

/* One bounded read. A greedy one would take a whole file, or a writer's whole
 * output while it kept pace and backpressure with it, into memory: a line
 * reader holds a chunk and the line it is on. Consumed bytes go, as they do for
 * velo_lang_file_need_chunk, so a long stream does not grow the buffer. */
static velo_file_step_t
file_line_read_some(struct velo_lang_file *f, bool park)
{
    if (f->pos > 0 && f->reader.buf != NULL) {
        f->base += (int64_t)f->pos;
        f->reader.len -= f->pos;
        memmove(f->reader.buf, f->reader.buf + f->pos, f->reader.len);
        f->pos = 0;
    }
    /* As much again as the line so far, so a long line costs linear time: the
     * caller scans the buffer from its start after each read. */
    size_t want = f->reader.len > VELO_LANG_FILE_LINE_CHUNK
                      ? f->reader.len
                      : VELO_LANG_FILE_LINE_CHUNK;
    size_t got = 0;
    velo_file_step_t step = file_read(f, want, park, false, &got);
    if (step == VELO_FILE_DONE && got == 0) {
        f->done = true;
    }
    return step;
}

/* The end of input is sticky only where the descriptor is not a regular
 * file (DEC-FILE-8): a regular file with everything handed out reads again,
 * so a file that grew is followed. False when a buffer could not be retired.
 */
static bool
file_eof_rearm(struct velo_lang_file *f)
{
    if (!f->done || f->pos < f->reader.len || f->reader.fd < 0 ||
        !velo_file_fd_reread(f->reader.fd)) {
        return true;
    }
    f->base += (int64_t)f->reader.len;
    if (!file_drop_buf(f)) {
        return false;
    }
    f->done = false;
    return true;
}

velo_file_step_t
velo_lang_file_need_line(struct velo_lang_file *f, bool park)
{
    if (f->write_mode) {
        return VELO_FILE_ERROR; /* the file is open for writing, not reading */
    }
    if (!file_eof_rearm(f)) {
        return VELO_FILE_ERROR;
    }
    for (;;) {
        if (f->reader.buf != NULL && memchr(f->reader.buf + f->pos, '\n',
                                            f->reader.len - f->pos) != NULL) {
            return VELO_FILE_DONE; /* a full line is already buffered */
        }
        if (f->done) {
            return VELO_FILE_DONE; /* EOF: the tail is the final line */
        }
        velo_file_step_t step = file_line_read_some(f, park);
        if (step != VELO_FILE_DONE) {
            return step; /* WOULDBLOCK (park) or ERROR */
        }
    }
}

velo_file_step_t
velo_lang_file_need_all(struct velo_lang_file *f, bool park)
{
    if (f->write_mode) {
        return VELO_FILE_ERROR; /* the file is open for writing, not reading */
    }
    if (!file_eof_rearm(f)) {
        return VELO_FILE_ERROR;
    }
    if (f->done) {
        return VELO_FILE_DONE;
    }
    size_t got = 0;
    velo_file_step_t step = file_read(f, 0, park, false, &got);
    if (step == VELO_FILE_DONE) {
        f->done = true;
    }
    return step; /* DONE, WOULDBLOCK (park), or ERROR */
}

velo_file_step_t
velo_lang_file_drive_blocking(struct velo_lang_file *f, int line)
{
    for (;;) {
        velo_file_step_t step = line ? velo_lang_file_need_line(f, false)
                                     : velo_lang_file_need_all(f, false);
        if (step != VELO_FILE_WOULDBLOCK) {
            return step;
        }
        if (!velo_lang_file_wait_readable(f->reader.fd)) {
            return VELO_FILE_ERROR; /* cannot wait: do not spin */
        }
    }
}

velo_file_step_t
velo_lang_file_need_chunk(struct velo_lang_file *f, size_t n, bool park)
{
    if (f->write_mode) {
        return VELO_FILE_ERROR; /* the file is open for writing, not reading */
    }
    if (!file_eof_rearm(f)) {
        return VELO_FILE_ERROR;
    }
    size_t avail = f->reader.len - f->pos;
    /* A pipe answers with what it has. A regular file owes `n` bytes short of
     * its end, even when a line reader left only part of them buffered. */
    if (f->done || (avail > 0 && (f->pipe || avail >= n))) {
        return VELO_FILE_DONE;
    }
    /* Consumed bytes go, so a stream never holds more than one chunk. No value
     * aliases the buffer here (a read-to-EOF alias exists only after `done`,
     * handled above). */
    if (avail > 0) {
        memmove(f->reader.buf, f->reader.buf + f->pos, avail);
    }
    f->base += (int64_t)f->pos;
    f->pos = 0;
    f->reader.len = avail;
    size_t missing = n - avail;
    size_t want =
        missing < VELO_LANG_FILE_CHUNK_MAX ? missing : VELO_LANG_FILE_CHUNK_MAX;
    size_t got = 0;
    velo_file_step_t step = file_read(f, want, park, true, &got);
    if (step == VELO_FILE_DONE && got == 0) {
        f->done = true;
    }
    return step;
}

velo_file_step_t
velo_lang_file_drive_chunk_blocking(struct velo_lang_file *f, size_t n)
{
    for (;;) {
        velo_file_step_t step = velo_lang_file_need_chunk(f, n, false);
        if (step != VELO_FILE_WOULDBLOCK) {
            return step;
        }
        if (!velo_lang_file_wait_readable(f->reader.fd)) {
            return VELO_FILE_ERROR; /* cannot wait: do not spin */
        }
    }
}

void
velo_lang_file_take_chunk(struct velo_lang_file *f, size_t n, const char **out,
                          size_t *len)
{
    size_t avail = f->reader.len - f->pos;
    *len = n < avail ? n : avail;
    *out = f->reader.buf != NULL && *len > 0 ? f->reader.buf + f->pos : "";
    f->pos += *len;
}

void
velo_lang_file_take_line(struct velo_lang_file *f, const char **out,
                         size_t *len)
{
    const char *base = f->reader.buf;
    size_t avail = f->reader.len - f->pos;
    const char *nl = base != NULL ? memchr(base + f->pos, '\n', avail) : NULL;
    *out = base != NULL && avail > 0 ? base + f->pos : "";
    if (nl != NULL) {
        *len = (size_t)(nl - (base + f->pos));
        f->pos += *len + 1; /* consume the line and its newline */
        *len = velo_lang_file_line_len(*out, *len);
    } else {
        *len = avail; /* EOF with no trailing newline */
        f->pos = f->reader.len;
    }
}

void
velo_lang_file_take_line_nl(struct velo_lang_file *f, const char **out,
                            size_t *len)
{
    char *base = f->reader.buf;
    size_t avail = f->reader.len - f->pos;
    char *nl = base != NULL ? memchr(base + f->pos, '\n', avail) : NULL;
    *out = base != NULL && avail > 0 ? base + f->pos : "";
    if (nl == NULL) {
        *len = avail; /* EOF with no trailing newline */
        f->pos = f->reader.len;
        return;
    }
    *len = (size_t)(nl - (base + f->pos)) + 1;
    f->pos += *len;
#if defined(_WIN32)
    if (*len > 1 && nl[-1] == '\r') {
        nl[-1] = '\n'; /* "\r\n" reads as "\n", as in a text-mode file */
        *len -= 1;
    }
#endif
}

void
velo_lang_file_take_rest(struct velo_lang_file *f, const char **out,
                         size_t *len)
{
    *len = f->reader.len - f->pos;
    *out = f->reader.buf != NULL && *len > 0 ? f->reader.buf + f->pos : "";
    f->pos = f->reader.len;
    f->rest_out = f->rest_out || *len > 0;
}

bool
velo_lang_file_reposition(struct velo_lang_file *f, int64_t pos)
{
    if (!file_drop_buf(f)) {
        return false;
    }
    f->base = pos;
    f->done = false;
    return true;
}

void
velo_lang_file_pool_free(velo_lang_file_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    for (size_t i = 0; i < pool->count; i++) {
        struct velo_lang_file *f = pool->items[i];
        /* No task can fault here: a latched write error nothing consumed is
         * logged, a finished write job's failure collected first. One still
         * running is not waited for. */
        if (f->latches && file_job_is_write(f) &&
            velo_future_is_ready(velo_offload_future(f->job))) {
            (void)file_job_finish_write(f);
        }
        velo_lang_file_close(f);
        if (f->write_error != VELO_SUCCESS) {
            velo_lang_write_error_log();
        }
        file_free(f);
    }
    free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
    for (int s = 0; s < VELO_STDIO_SLOTS; s++) {
        file_slot_clear(pool, s);
    }
}

bool
velo_lang_file_pool_move(velo_lang_file_pool_t *from, velo_lang_file_pool_t *to,
                         struct velo_lang_file *f)
{
    /* Mirrors velo_lang_socket_pool_move exactly (socket.c) -- grow `to`
     * FIRST so a failure leaves both pools untouched. */
    if (to->count == to->cap) {
        size_t newcap = to->cap == 0 ? 8 : to->cap * 2;
        struct velo_lang_file **grown = (struct velo_lang_file **)realloc(
            (void *)to->items, newcap * sizeof(struct velo_lang_file *));
        if (grown == NULL) {
            return false;
        }
        to->items = grown;
        to->cap = newcap;
    }
    size_t i = 0;
    while (i < from->count && from->items[i] != f) {
        i++;
    }
    if (i < from->count) {
        from->items[i] = from->items[--from->count];
    }
    file_slot_forget(from, f);
    to->items[to->count++] = f;
    f->owner = to;
    return true;
}

/* The holder a File RESULT rides in while it crosses a task boundary: a
 * one-file pool the FUTURE owns (velo_lang_socket_fulfill_moved's twin). */
static void
file_holder_free(void *storage)
{
    velo_lang_file_pool_t *h = storage;
    velo_lang_file_pool_free(h);
    free(h);
}

void
velo_lang_file_fulfill_moved(struct velo_future *future,
                             velo_lang_file_pool_t *from,
                             struct velo_lang_file *f, const void *value,
                             size_t size)
{
    if (f == NULL || f->owner != from) {
        velo_promise_fulfill(future, value, size);
        return;
    }
    velo_lang_file_pool_t *h = calloc(1, sizeof(*h));
    if (h == NULL || !velo_lang_file_pool_move(from, h, f)) {
        free(h);
        velo_promise_fail(future, VELO_ERROR_OUT_OF_MEMORY);
        return;
    }
    if (!velo_promise_fulfill_owned(future, value, size, h, file_holder_free)) {
        file_holder_free(h);
    }
}

bool
velo_lang_file_future_holds_moved(const struct velo_future *future)
{
    return velo_future_owned_storage_is(future, file_holder_free);
}

void
velo_lang_file_adopt_moved(struct velo_future *future,
                           velo_lang_file_pool_t *to, const void *value,
                           size_t size)
{
    velo_lang_file_pool_t *h = velo_future_owned_storage(future);
    if (h == NULL || !velo_future_owned_storage_is(future, file_holder_free)) {
        return;
    }
    while (h->count > 0) {
        struct velo_lang_file *f = h->items[h->count - 1];
        if (!velo_lang_file_pool_move(h, to, f)) {
            h->count--;
            f->owner = to;
        }
    }
    velo_future_adopt_owned(future, value, size);
}
