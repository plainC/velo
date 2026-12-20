/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file fslang.c
 * @brief The `fs` module's handle rows (see fslang.h).
 */

#include "velo/lang/fslang.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h> /* uint64_t: a temp name's draw */
#include <stdio.h>  /* snprintf, fileno */
#include <stdlib.h>
#include <string.h> /* memcpy, memchr */

#if defined(_WIN32)
#include <windows.h> /* GetWindowsDirectoryW, WideCharToMultiByte */
#else
#include <fcntl.h> /* fcntl: is a descriptor non-blocking */
#endif

#include "velo/csprng.h" /* velo_os_random_u64: a temp name */
#include "velo/file.h"   /* velo_file_fd_seek / _tell / _read_at, _meta */
#include "velo/ipc.h"    /* velo_ipc_poll_in: a FIFO's next bytes */
#include "velo/lang/bytesconv.h" /* read_into's element stores */
#include "velo/lang/cgobj.h"     /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/lang/cgoffload.h" /* velo_lang_offload_head_t */
#include "velo/lang/file.h"      /* struct velo_lang_file */
#include "velo/offload.h"        /* velo_offload_abandoned: a tree's stop */
#include "velo/session.h"        /* velo_session_getenv: the temp dir */
#include "velo/types.h"          /* velo_error_code_t */

/* The descriptor @p f reads or writes through, or -1 for a stream File. */
static int
fslang_fd(const struct velo_lang_file *f)
{
    if (f->stream != NULL) {
        return -1;
    }
    return f->write_mode ? f->writer.fd : f->reader.fd;
}

int64_t
velo_fslang_seek(struct velo_lang_file *f, int64_t pos)
{
    if (f == NULL) {
        return 0; /* the argument faulted: the latch is already set */
    }
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    if (f->append && !f->read_write) {
        return VELO_FSLANG_APPEND; /* "a+" seeks: its offset is the reads' */
    }
    if (pos < 0) {
        return VELO_FSLANG_NEGATIVE;
    }
    int fd = fslang_fd(f);
    velo_error_code_t rc =
        fd < 0 ? VELO_ERROR_FILE_NOT_SEEKABLE : velo_file_fd_seek(fd, pos);
    if (rc != VELO_SUCCESS) {
        return (int64_t)rc;
    }
    if (!f->write_mode && !velo_lang_file_reposition(f, pos)) {
        return VELO_FSLANG_OOM;
    }
    return 0;
}

int64_t
velo_fslang_try_lock(struct velo_lang_file *f, int64_t shared)
{
    if (f == NULL) {
        return 0; /* the argument faulted: the latch is already set */
    }
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    int fd = fslang_fd(f);
    if (fd < 0 || f->pipe || !f->owns_fd || f->stream != NULL) {
        return VELO_ERROR_FILE_OPEN; /* only a File from open() locks */
    }
    signed char want =
        shared != 0 ? VELO_FSLANG_LOCK_SHARED : VELO_FSLANG_LOCK_EXCLUSIVE;
    if (f->lock_held == want) {
        return 0;
    }
    /* A conversion drops the held lock first: LockFileEx does not
     * convert, and a refused BSD flock upgrade keeps the old one. */
    if (f->lock_held != VELO_FSLANG_LOCK_NONE) {
        velo_error_code_t urc = velo_file_fd_unlock(fd);
        if (urc != VELO_SUCCESS) {
            return (int64_t)urc;
        }
        f->lock_held = VELO_FSLANG_LOCK_NONE;
    }
    bool busy = false;
    velo_error_code_t rc = velo_file_fd_try_lock(fd, shared != 0, &busy);
    if (rc != VELO_SUCCESS) {
        return (int64_t)rc;
    }
    if (busy) {
        return VELO_FSLANG_BUSY;
    }
    f->lock_held = want;
    return 0;
}

int64_t
velo_fslang_unlock(struct velo_lang_file *f)
{
    if (f == NULL) {
        return 0;
    }
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    int fd = fslang_fd(f);
    if (fd < 0 || f->pipe || !f->owns_fd || f->stream != NULL) {
        return 0; /* nothing try_lock would have taken */
    }
    velo_error_code_t rc = velo_file_fd_unlock(fd);
    if (rc != VELO_SUCCESS) {
        return (int64_t)rc;
    }
    f->lock_held = VELO_FSLANG_LOCK_NONE;
    return 0;
}

int64_t
velo_fslang_map_file(struct velo_lang_file *f, int64_t writable)
{
    if (f == NULL) {
        return 0; /* the argument faulted: the latch is already set */
    }
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    int fd = fslang_fd(f);
    if (fd < 0 || f->pipe || !f->owns_fd || f->stream != NULL) {
        return VELO_ERROR_FILE_OPEN; /* only a File from open() maps */
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    int64_t rc = velo_fslang_unmap(f);
    if (rc != 0) {
        return rc;
    }
    void *base = NULL;
    size_t len = 0;
    velo_error_code_t mrc = velo_file_map(fd, writable != 0, &base, &len);
    if (mrc != VELO_SUCCESS) {
        return (int64_t)mrc;
    }
    f->map_base = base;
    f->map_len = len;
    f->map_writable = base != NULL && writable != 0;
    return 0;
}

int64_t
velo_fslang_unmap(struct velo_lang_file *f)
{
    if (f == NULL) {
        return 0;
    }
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    return (int64_t)velo_lang_file_unmap(f);
}

int64_t
velo_fslang_tell(struct velo_lang_file *f)
{
    if (f == NULL) {
        return 0; /* the argument faulted: the latch is already set */
    }
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    int fd = fslang_fd(f);
    int64_t off = fd >= 0 ? velo_file_fd_tell(fd) : -1;
    if (f->write_mode) {
        return off >= 0 ? off : f->written;
    }
    int64_t unread = (int64_t)(f->reader.len - f->pos);
    return off >= 0 ? off - unread : f->base + (int64_t)f->pos;
}

/* The IoError code a failed positional call answers for @p err. */
static int64_t
fslang_io_error(int err, velo_error_code_t other)
{
    if (err == ESPIPE) {
        return VELO_ERROR_FILE_NOT_SEEKABLE;
    }
#ifdef EDQUOT
    if (err == EDQUOT) {
        return VELO_ERROR_FILE_NO_SPACE;
    }
#endif
    return err == ENOSPC ? VELO_ERROR_FILE_NO_SPACE : (int64_t)other;
}

/* The checks read_at makes before any I/O: 0 or a negative answer. */
static int64_t
fslang_read_at_check(struct velo_lang_file *f, int64_t pos, int64_t n)
{
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    if (!velo_lang_file_readable(f)) {
        return VELO_FSLANG_NOT_READABLE;
    }
    if (pos < 0) {
        return VELO_FSLANG_NEGATIVE;
    }
    return n <= 0 ? VELO_FSLANG_BAD_COUNT : 0;
}

/* The checks read_at makes, a stream's refusal included: 0 or the answer. */
static int64_t
fslang_read_at_refusal(struct velo_lang_file *f, int64_t pos, int64_t n)
{
    int64_t rc = fslang_read_at_check(f, pos, n);
    return rc == 0 && f->stream != NULL ? VELO_ERROR_FILE_NOT_SEEKABLE : rc;
}

/* The bytes one read_at asks for. */
static size_t
fslang_read_at_want(int64_t n)
{
    return (uint64_t)n < VELO_LANG_FILE_CHUNK_MAX ? (size_t)n
                                                  : VELO_LANG_FILE_CHUNK_MAX;
}

/* Reads @p fd from @p pos into @p buf until @p want bytes or the end,
 * @p *got already there: 0 or the answer. */
static int64_t
fslang_pread_into(int fd, int64_t pos, char *buf, size_t want, size_t *got)
{
    while (*got < want) {
        long r = velo_file_fd_read_at(fd, pos + (int64_t)*got, buf + *got,
                                      want - *got);
        if (r < 0) {
            return fslang_io_error(errno, VELO_ERROR_FILE_OPEN);
        }
        if (r == 0) {
            break; /* the end of the file */
        }
        *got += (size_t)r;
    }
    return 0;
}

/* A read of @p want bytes at @p pos wholly inside @p f's mapping: copied
 * into @p buf, true with 0 or the answer in @p *rc; false when the range
 * is not all mapped (the descriptor path reads it). */
/* True when [@p pos, @p pos + @p n) lies wholly inside @p f's mapping. */
static bool
fslang_map_covers(const struct velo_lang_file *f, int64_t pos, size_t n)
{
    return f->map_base != NULL && (uint64_t)pos <= (uint64_t)f->map_len &&
           n <= f->map_len - (size_t)pos;
}

static bool
fslang_map_read(const struct velo_lang_file *f, int64_t pos, char *buf,
                size_t want, int64_t *rc)
{
    if (!fslang_map_covers(f, pos, want)) {
        return false;
    }
    *rc = (int64_t)velo_file_map_copy(buf, (const char *)f->map_base + pos,
                                      want, f->map_base, f->map_len);
    return true;
}

/* Up to @p want bytes from @p pos of @p fd into a new buffer: 0 (with
 * @p *out the caller's) or the answer. */
static int64_t
fslang_pread(int fd, int64_t pos, size_t want, char **out, size_t *len)
{
    *out = NULL;
    *len = 0;
    char *buf = malloc(want);
    if (buf == NULL) {
        return VELO_FSLANG_OOM;
    }
    size_t got = 0;
    int64_t rc = fslang_pread_into(fd, pos, buf, want, &got);
    if (rc != 0) {
        free(buf);
        return rc;
    }
    *out = buf;
    *len = got;
    return 0;
}

int64_t
velo_fslang_read_at_bytes(struct velo_lang_file *f, int64_t pos, int64_t n,
                          char **out, size_t *len)
{
    *out = NULL;
    *len = 0;
    int64_t rc = fslang_read_at_refusal(f, pos, n);
    size_t want = fslang_read_at_want(n);
    char *buf =
        rc == 0 && fslang_map_covers(f, pos, want) ? malloc(want) : NULL;
    if (buf != NULL && fslang_map_read(f, pos, buf, want, &rc)) {
        if (rc == 0) {
            *out = buf;
            *len = want;
        } else {
            free(buf);
        }
    } else if (rc == 0) {
        free(buf);
        rc = fslang_pread(f->reader.fd, pos, want, out, len);
    }
    f->at_status = rc;
    return rc;
}

struct velo_cgstr *
velo_fslang_read_at(velo_arena_t *velo__arena, struct velo_lang_file *f,
                    int64_t pos, int64_t n)
{
    velo_cgstr none = {"", 0};
    if (f == NULL) {
        return velo_cgstr_dup(velo__arena, &none);
    }
    char *bytes = NULL;
    size_t len = 0;
    (void)velo_fslang_read_at_bytes(f, pos, n, &bytes, &len);
    velo_cgstr got = {bytes != NULL ? bytes : "", (int64_t)len};
    struct velo_cgstr *s = velo_cgstr_dup(velo__arena, &got);
    free(bytes);
    return s;
}

int64_t
velo_fslang_read_into(struct velo_lang_file *f, int64_t pos,
                      const struct velo_tensor_ref *t, int64_t *nread)
{
    *nread = 0;
    if (f == NULL) {
        return 0;
    }
    int64_t rc = fslang_read_at_refusal(f, pos, 1);
    size_t esz = velo_dtype_size(t->dtype);
    size_t want = velo_bytesconv_size(t);
    if (rc != 0 || esz == 0 || want == 0 || t->data == NULL) {
        return rc;
    }
    /* Whole elements only: a regular file's size bounds the read, so the
     * element its end would cut is never written. */
    velo_file_meta_t m;
    if (velo_file_fd_meta(f->reader.fd, &m) == VELO_SUCCESS &&
        m.type == VELO_FILE_TYPE_FILE) {
        uint64_t avail = m.size > pos ? (uint64_t)(m.size - pos) : 0;
        if (avail < want) {
            want = (size_t)(avail - avail % esz);
        }
    }
    if (want == 0) {
        return 0;
    }
    bool swap = velo_bytesconv_swap_needed();
    size_t got = 0;
    if (velo_tensor_ref_contiguous(t)) {
        unsigned char *dst = t->data + (size_t)t->off * esz;
        rc = fslang_pread_into(f->reader.fd, pos, (char *)dst, want, &got);
        got -= got % esz;
        if (swap) {
            velo_bytesconv_swap(dst, got / esz, esz);
        }
    } else {
        unsigned char *buf = malloc(want);
        if (buf == NULL) {
            return VELO_FSLANG_OOM;
        }
        rc = fslang_pread_into(f->reader.fd, pos, (char *)buf, want, &got);
        got -= got % esz;
        (void)velo_bytesconv_decode_n(t, buf, (int64_t)(got / esz), swap);
        free(buf);
    }
    *nread = (int64_t)got;
    return rc;
}

const char *
velo_fslang_refusal_text(int64_t rc)
{
    switch (rc) {
    case VELO_FSLANG_CLOSED:
        return "the File is closed";
    case VELO_FSLANG_APPEND:
        return "an \"a\" File always writes at its end";
    case VELO_FSLANG_NEGATIVE:
        return "the position must not be negative";
    case VELO_FSLANG_OOM:
        return "out of memory";
    case VELO_FSLANG_NOT_READABLE:
        return "the File is not open for reading";
    case VELO_FSLANG_NOT_WRITABLE:
        return "the File is not open for writing";
    case VELO_FSLANG_BAD_COUNT:
        return "the count must be positive";
    case VELO_FSLANG_APPEND_AT:
        return "an \"a\" or \"a+\" File writes only at its end";
    default:
        return "";
    }
}

int64_t
velo_fslang_at_status(struct velo_lang_file *f)
{
    return f != NULL ? f->at_status : 0;
}

/* The checks write_at makes before any I/O, the read-ahead given back:
 * 0 or the answer. */
static int64_t
fslang_write_at_refusal(struct velo_lang_file *f, int64_t pos)
{
    if (f->closed) {
        return VELO_FSLANG_CLOSED;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    if (!velo_lang_file_writable(f)) {
        return VELO_FSLANG_NOT_WRITABLE;
    }
    if (f->append) {
        return VELO_FSLANG_APPEND_AT;
    }
    if (pos < 0) {
        return VELO_FSLANG_NEGATIVE;
    }
    if (f->stream != NULL) {
        return VELO_ERROR_FILE_NOT_SEEKABLE; /* stdout()/stderr() */
    }
    if (f->read_write && !velo_lang_file_drop_read_ahead(f)) {
        return VELO_FSLANG_OOM;
    }
    return 0;
}

/* All @p len bytes at @p pos of @p fd: 0 or the answer. */
static int64_t
fslang_pwrite(int fd, int64_t pos, const char *bytes, size_t len)
{
    if (len > 0 && velo_file_fd_write_at(fd, pos, bytes, len) != 0) {
        return fslang_io_error(errno, VELO_ERROR_FILE_OPEN);
    }
    return 0;
}

/* A write of @p len bytes at @p pos wholly inside @p f's writable
 * mapping: stored, true with 0 or the answer in @p *rc; false otherwise
 * (the descriptor path writes it). */
static bool
fslang_map_write(struct velo_lang_file *f, int64_t pos, const char *bytes,
                 size_t len, int64_t *rc)
{
    if (!f->map_writable || len == 0 || !fslang_map_covers(f, pos, len)) {
        return false;
    }
    *rc = (int64_t)velo_file_map_copy((char *)f->map_base + pos, bytes, len,
                                      f->map_base, f->map_len);
    return true;
}

int64_t
velo_fslang_write_at_bytes(struct velo_lang_file *f, int64_t pos,
                           const char *bytes, size_t len)
{
    int64_t rc = fslang_write_at_refusal(f, pos);
    if (rc != 0 || fslang_map_write(f, pos, bytes, len, &rc)) {
        return rc;
    }
    return fslang_pwrite(f->writer.fd, pos, bytes, len);
}

int64_t
velo_fslang_write_at(struct velo_lang_file *f, int64_t pos,
                     struct velo_cgstr *data)
{
    if (f == NULL) {
        return 0; /* the argument faulted: the latch is already set */
    }
    const char *bytes =
        data != NULL && data->velo__bytes != NULL ? data->velo__bytes : "";
    size_t len = data != NULL ? (size_t)data->velo__len : 0;
    return velo_fslang_write_at_bytes(f, pos, bytes, len);
}

/* ------------------------------------------- at a park site: offloaded --- */

/* One read_at or write_at at a park site: the job's copy of the call. */
typedef struct {
    velo_lang_offload_head_t head;
    struct velo_lang_file *f; /* the task's thread only: never the body's */
    bool write;
    bool all;     /* read_all: to the end, `want` the buffer's size */
    bool parks;   /* read_all of head.wait_fd on the task's thread */
    size_t limit; /* read_all_max: past this many bytes TOO_LARGE; 0 none */
    int fd;       /* a duplicate the context owns, or -1 */
    int64_t pos;
    size_t want; /* a read: bytes asked for */
    char *buf;   /* a read's bytes, or a write's copy */
    size_t len;
    int64_t rc;
} fslang_at_job_t;

VELO_LANG_OFFLOAD_CTX_CHECK(fslang_at_job_t);

static fslang_at_job_t *
fslang_at_job_new(struct velo_lang_file *f, bool write, int64_t pos,
                  velo_error_code_t *velo__err)
{
    fslang_at_job_t *j = calloc(1, sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    j->f = f;
    j->write = write;
    j->fd = -1;
    j->pos = pos;
    j->head.done = f == NULL; /* the argument faulted: the latch is set */
    return j;
}

static int64_t fslang_read_rest(fslang_at_job_t *j);

void
velo_fslang_at_body(struct velo_offload_job *job, void *ctx)
{
    (void)job;
    fslang_at_job_t *j = ctx;
    if (j->parks) {
        j->fd = j->head.wait_fd;
        j->rc = fslang_read_rest(j);
        j->fd = -1; /* the File's own */
    } else if (j->all) {
        j->rc = fslang_read_rest(j);
    } else if (j->write) {
        j->rc = fslang_pwrite(j->fd, j->pos, j->buf, j->len);
    } else {
        j->rc = fslang_pread_into(j->fd, j->pos, j->buf, j->want, &j->len);
    }
}

void
velo_fslang_at_free(void *ctx)
{
    fslang_at_job_t *j = ctx;
    if (j->fd >= 0) {
        velo_file_fd_close(j->fd);
    }
    free(j->buf);
    free(j);
}

void
velo_fslang_at_hold(void *ctx, struct velo_offload_job *job)
{
    fslang_at_job_t *j = ctx;
    j->f->at_job = job;
}

/* Give the job a duplicate of @p fd; where none can be made the call runs
 * here, on @p fd itself. */
static void
fslang_at_job_fd(fslang_at_job_t *j, int fd)
{
#if defined(_WIN32)
    /* A CRT positional call moves the offset the duplicate shares for a
     * moment (velo_file_fd_read_at), which a job abandoned by a cancel
     * could do under the task's next call: here it runs in place. */
    j->fd = -1;
#else
    j->fd = velo_file_fd_dup(fd);
#endif
    if (j->fd < 0) {
        j->fd = fd;
        velo_fslang_at_body(NULL, j);
        j->fd = -1;
        j->head.done = true;
    }
}

void *
velo_fslang_read_at_prepare(struct velo_lang_file *f, int64_t pos, int64_t n,
                            velo_error_code_t *velo__err)
{
    fslang_at_job_t *j = fslang_at_job_new(f, false, pos, velo__err);
    if (j == NULL || j->head.done) {
        return j;
    }
    j->rc = fslang_read_at_refusal(f, pos, n);
    if (j->rc != 0) {
        j->head.done = true;
        return j;
    }
    j->want = fslang_read_at_want(n);
    j->buf = malloc(j->want);
    if (j->buf == NULL) {
        j->rc = VELO_FSLANG_OOM;
        j->head.done = true;
        return j;
    }
    if (fslang_map_read(f, pos, j->buf, j->want, &j->rc)) {
        j->len = j->rc == 0 ? j->want : 0;
        j->head.done = true; /* a mapped read never parks (7.6) */
        return j;
    }
    /* What the page cache holds is read here (DEC-FILE-30); the rest, if
     * any, by the job. */
    for (;;) {
        long r =
            velo_file_fd_read_at_nowait(f->reader.fd, pos + (int64_t)j->len,
                                        j->buf + j->len, j->want - j->len);
        if (r == -2) {
            break;
        }
        if (r < 0) {
            j->rc = fslang_io_error(errno, VELO_ERROR_FILE_OPEN);
        } else {
            j->len += (size_t)r;
        }
        if (r <= 0 || j->len == j->want) {
            j->head.done = true;
            return j;
        }
    }
    fslang_at_job_fd(j, f->reader.fd);
    return j;
}

int64_t
velo_fslang_read_at_take(void *ctx, const char **bytes, size_t *len)
{
    fslang_at_job_t *j = ctx;
    *bytes = "";
    *len = 0;
    if (j == NULL || j->f == NULL) {
        return 0; /* out of memory, or the argument faulted: latched */
    }
    j->f->at_status = j->rc;
    if (j->rc == 0 && j->buf != NULL) {
        *bytes = j->buf;
        *len = j->len;
    }
    return j->rc;
}

struct velo_cgstr *
velo_fslang_read_at_finish(velo_arena_t *velo__arena, void *ctx)
{
    const char *bytes = NULL;
    size_t len = 0;
    (void)velo_fslang_read_at_take(ctx, &bytes, &len);
    velo_cgstr got = {bytes, (int64_t)len};
    return velo_cgstr_dup(velo__arena, &got);
}

void *
velo_fslang_write_at_prepare(struct velo_lang_file *f, int64_t pos,
                             struct velo_cgstr *data,
                             velo_error_code_t *velo__err)
{
    fslang_at_job_t *j = fslang_at_job_new(f, true, pos, velo__err);
    if (j == NULL || j->head.done) {
        return j;
    }
    j->rc = fslang_write_at_refusal(f, pos);
    size_t len = data != NULL ? (size_t)data->velo__len : 0;
    if (j->rc != 0 || len == 0 ||
        fslang_map_write(f, pos, data->velo__bytes, len, &j->rc)) {
        j->head.done = true; /* a mapped write never parks (7.6) */
        return j;
    }
    j->buf = malloc(len);
    if (j->buf == NULL) {
        j->rc = VELO_FSLANG_OOM;
        j->head.done = true;
        return j;
    }
    memcpy(j->buf, data->velo__bytes, len);
    j->len = len;
    fslang_at_job_fd(j, f->writer.fd);
    return j;
}

int64_t
velo_fslang_write_at_finish(velo_arena_t *velo__arena, void *ctx)
{
    (void)velo__arena;
    const fslang_at_job_t *j = ctx;
    return j != NULL ? j->rc : 0;
}

/* ------------------------------------------------------------ read_all --- */

/* A read_all buffer's first size when the file's own is unknown. */
#define FSLANG_ALL_FIRST ((size_t)64 * 1024)

/* Room for at least one more byte in the read_all buffer: false out of
 * memory. */
static bool
fslang_all_room(fslang_at_job_t *j)
{
    if (j->len < j->want) {
        return true;
    }
    size_t cap = j->want < FSLANG_ALL_FIRST ? FSLANG_ALL_FIRST : j->want * 2;
    if (j->limit != 0 && cap > j->limit + 1) {
        cap = j->limit + 1; /* one byte past the limit is enough to tell */
    }
    char *grown = cap > j->want ? realloc(j->buf, cap) : NULL;
    if (grown == NULL) {
        return false;
    }
    j->buf = grown;
    j->want = cap;
    return true;
}

/* A FIFO's descriptor is non-blocking: wait for its next bytes. */
static bool
fslang_wait_readable(int fd)
{
#if defined(_WIN32)
    (void)fd;
    return false; /* a CRT descriptor never answers EAGAIN */
#else
    return velo_ipc_poll_in(fd, -1) >= 0;
#endif
}

/* The IoError code a failed read answers for @p err. */
static int64_t
fslang_read_error(int err)
{
    return err == EISDIR ? VELO_ERROR_FILE_IS_DIR
                         : fslang_io_error(err, VELO_ERROR_FILE_OPEN);
}

/* Reads the job's descriptor to its end into its growing buffer: 0 or the
 * answer. A job that parks stops at the descriptor's first EAGAIN instead,
 * set to wait for it to turn readable. */
static int64_t
fslang_read_rest(fslang_at_job_t *j)
{
    for (;;) {
        /* The limit first: a buffer filled to limit + 1 has no room left. */
        if (j->limit != 0 && j->len > j->limit) {
            return VELO_ERROR_FILE_TOO_LARGE;
        }
        if (!fslang_all_room(j)) {
            return VELO_FSLANG_OOM;
        }
        long r = velo_file_fd_read(j->fd, j->buf + j->len, j->want - j->len);
        if (r == 0) {
            return 0;
        }
        if (r < 0) {
            int err = errno;
            if ((err == EAGAIN || err == EWOULDBLOCK) && j->parks) {
                j->head.wait_readable = true;
                return 0;
            }
            if ((err == EAGAIN || err == EWOULDBLOCK) &&
                fslang_wait_readable(j->fd)) {
                continue;
            }
            return fslang_read_error(err);
        }
        j->len += (size_t)r;
    }
}

/* What the page cache holds of the rest of @p fd, read here (DEC-FILE-30):
 * true when that was all of it, or the read failed (the answer in the job).
 */
static bool
fslang_read_rest_nowait(fslang_at_job_t *j, int fd)
{
    for (;;) {
        if (j->limit != 0 && j->len > j->limit) {
            j->rc = VELO_ERROR_FILE_TOO_LARGE;
            return true;
        }
        if (!fslang_all_room(j)) {
            j->rc = VELO_FSLANG_OOM;
            return true;
        }
        long r =
            velo_file_fd_read_nowait(fd, j->buf + j->len, j->want - j->len);
        if (r == -2) {
            return false;
        }
        if (r < 0) {
            j->rc = fslang_read_error(errno);
        } else {
            j->len += (size_t)r;
        }
        if (r <= 0) {
            return true;
        }
    }
}

/* Can a read of @p fd (not a regular file) wait for it to turn readable on
 * the task's thread? Only a non-blocking one ever answers EAGAIN. */
static bool
fslang_fd_parks(int fd)
{
#if defined(_WIN32)
    (void)fd;
    return false; /* a CRT descriptor never answers EAGAIN */
#else
    int fl = fcntl(fd, F_GETFL);
    return fl >= 0 && (fl & O_NONBLOCK) != 0;
#endif
}

/* read_all's prepare with @p limit (0: none). */
static void *
fslang_read_all_prepare_limited(struct velo_lang_file *f, size_t limit,
                                velo_error_code_t *velo__err)
{
    fslang_at_job_t *j = fslang_at_job_new(f, false, 0, velo__err);
    if (j == NULL || j->head.done) {
        return j;
    }
    j->all = true;
    j->limit = limit;
    j->head.done = true; /* unless a body is left to run below */
    if (f->closed) {
        j->rc = VELO_FSLANG_CLOSED;
        return j;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    if (!velo_lang_file_readable(f)) {
        j->rc = VELO_FSLANG_NOT_READABLE;
        return j;
    }
    int fd = velo_lang_file_fd_in_process(f);
    velo_file_meta_t meta;
    bool regular = velo_file_fd_meta(fd, &meta) == VELO_SUCCESS &&
                   meta.type == VELO_FILE_TYPE_FILE;
    size_t have = f->reader.buf != NULL ? f->reader.len - f->pos : 0;
    size_t hint =
        regular && meta.size >= 0 && (uint64_t)meta.size < SIZE_MAX - have - 1
            ? (size_t)meta.size + 1
            : FSLANG_ALL_FIRST;
    j->want = have + hint;
    if (limit != 0 && j->want > limit + 1) {
        j->want = limit + 1 > have ? limit + 1 : have;
    }
    j->buf = malloc(j->want);
    if (j->buf == NULL) {
        j->rc = VELO_FSLANG_OOM;
        return j;
    }
    /* What the File holds unread comes first; it is the call's now, so a
     * cancelled read drops it (read_file, the one caller, closes the File). */
    if (have > 0) {
        memcpy(j->buf, f->reader.buf + f->pos, have);
        j->len = have;
        f->pos = f->reader.len;
    }
    if (fslang_read_rest_nowait(j, fd)) {
        return j;
    }
    if (!regular && fslang_fd_parks(fd)) {
        /* A FIFO or a pipe end with nothing yet: the task waits for it to
         * turn readable and reads it itself, holding no thread meanwhile. */
        j->parks = true;
        j->head.wait_fd = fd;
        j->head.wait_readable = true;
        j->head.done = false;
        return j;
    }
    /* A sequential read shares the offset with no other call of the File, so
     * Windows hops too; a pipe end, which has no duplicate, reads here. */
    j->fd = f->pipe ? -1 : velo_file_fd_dup(fd);
    if (j->fd < 0) {
        j->fd = fd;
        j->rc = fslang_read_rest(j);
        j->fd = -1;
        return j;
    }
    j->head.done = false;
    return j;
}

void *
velo_fslang_read_all_prepare(struct velo_lang_file *f,
                             velo_error_code_t *velo__err)
{
    return fslang_read_all_prepare_limited(f, 0, velo__err);
}

_Static_assert(SIZE_MAX >= INT64_MAX, "a read_all_max limit is a size_t");

void *
velo_fslang_read_all_max_prepare(struct velo_lang_file *f, int64_t max,
                                 velo_error_code_t *velo__err)
{
    return fslang_read_all_prepare_limited(f, max > 0 ? (size_t)max : 0,
                                           velo__err);
}

void
velo_fslang_read_all_run(void *ctx)
{
    velo_lang_offload_head_t *h = ctx;
    if (!h->done && !h->wait_readable) {
        velo_fslang_at_body(NULL, ctx);
    }
    while (h->wait_readable) { /* no park here: the wait is in place */
        h->wait_readable = false;
        if (!fslang_wait_readable(h->wait_fd)) {
            ((fslang_at_job_t *)ctx)->rc = fslang_read_error(errno);
            break;
        }
        velo_fslang_at_body(NULL, ctx);
    }
}

/* read_all or read_all_max (@p max > 0) run in place. */
static struct velo_cgstr *
fslang_read_all_now(velo_arena_t *velo__arena, struct velo_lang_file *f,
                    int64_t max)
{
    velo_error_code_t err = VELO_SUCCESS;
    void *ctx = velo_fslang_read_all_max_prepare(f, max, &err);
    if (ctx == NULL) {
        if (f != NULL) {
            f->at_status = VELO_FSLANG_OOM;
        }
        velo_cgstr none = {"", 0};
        return velo_cgstr_dup(velo__arena, &none);
    }
    velo_fslang_read_all_run(ctx);
    struct velo_cgstr *s = velo_fslang_read_at_finish(velo__arena, ctx);
    velo_fslang_at_free(ctx);
    return s;
}

struct velo_cgstr *
velo_fslang_read_all(velo_arena_t *velo__arena, struct velo_lang_file *f)
{
    return fslang_read_all_now(velo__arena, f, 0);
}

struct velo_cgstr *
velo_fslang_read_all_max(velo_arena_t *velo__arena, struct velo_lang_file *f,
                         int64_t max)
{
    return fslang_read_all_now(velo__arena, f, max);
}

/* ---------------------------------------------------- stat, stat_file --- */

/* One stat or stat_file: the job's copy of the call and its answer. */
typedef struct {
    velo_lang_offload_head_t head;
    char *path; /* stat: a NUL-terminated copy; NULL for stat_file */
    bool follow;
    int fd; /* stat_file: a duplicate the context owns, or -1 */
    int64_t rc;
    velo_file_meta_t meta;
} fslang_stat_job_t;

VELO_LANG_OFFLOAD_CTX_CHECK(fslang_stat_job_t);

void *
velo_fslang_stat_prepare(struct velo_cgstr *path, int64_t follow,
                         velo_error_code_t *velo__err)
{
    fslang_stat_job_t *j = calloc(1, sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    j->fd = -1;
    j->follow = follow != 0;
    if (path == NULL) {
        j->head.done = true; /* the argument faulted: the latch is set */
        return j;
    }
    size_t len = (size_t)path->velo__len;
    if (len > 0 && memchr(path->velo__bytes, '\0', len) != NULL) {
        j->rc = VELO_ERROR_FILE_NOT_FOUND; /* no name holds a NUL */
        j->head.done = true;
        return j;
    }
    j->path = malloc(len + 1);
    if (j->path == NULL) {
        free(j);
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    if (len > 0) {
        memcpy(j->path, path->velo__bytes, len);
    }
    j->path[len] = '\0';
    return j;
}

void *
velo_fslang_stat_file_prepare(struct velo_lang_file *f,
                              velo_error_code_t *velo__err)
{
    fslang_stat_job_t *j = calloc(1, sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    j->fd = -1;
    j->head.done = true; /* unless a body is left to run below */
    if (f == NULL) {
        return j; /* the argument faulted: the latch is set */
    }
    if (f->closed) {
        j->rc = VELO_FSLANG_CLOSED;
        return j;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
#if defined(_WIN32)
    int fd = f->stream != NULL ? _fileno(f->stream) : fslang_fd(f);
#else
    int fd = f->stream != NULL ? fileno(f->stream) : fslang_fd(f);
#endif
    /* A pipe end (a socket on Windows) never waits on a disk. */
    j->fd = fd >= 0 && !f->pipe ? velo_file_fd_dup(fd) : -1;
    if (j->fd < 0) {
        /* No descriptor of its own for a helper: stat this one here. */
        j->rc = fd >= 0 ? (int64_t)velo_file_fd_meta(fd, &j->meta)
                        : VELO_ERROR_FILE_OPEN;
        return j;
    }
    j->head.done = false;
    return j;
}

void
velo_fslang_stat_body(struct velo_offload_job *job, void *ctx)
{
    (void)job;
    fslang_stat_job_t *j = ctx;
    j->rc = j->path != NULL
                ? (int64_t)velo_file_meta_rooted(j->path, j->follow, &j->meta)
                : (int64_t)velo_file_fd_meta(j->fd, &j->meta);
}

void
velo_fslang_stat_free(void *ctx)
{
    fslang_stat_job_t *j = ctx;
    if (j->fd >= 0) {
        velo_file_fd_close(j->fd);
    }
    free(j->path);
    free(j);
}

size_t
velo_fslang_stat_text(const void *ctx, char *buf, size_t cap)
{
    const fslang_stat_job_t *j = ctx;
    int n;
    if (j == NULL) {
        n = snprintf(buf, cap, "%d", VELO_FSLANG_OOM);
    } else if (j->rc != 0) {
        n = snprintf(buf, cap, "%lld", (long long)j->rc);
    } else {
        n = snprintf(buf, cap, "0 %d %lld %lld %d", (int)j->meta.type,
                     (long long)j->meta.size, (long long)j->meta.modified_ns,
                     j->meta.perm);
    }
    return n < 0 ? 0 : (size_t)n < cap ? (size_t)n : cap - 1;
}

struct velo_cgstr *
velo_fslang_stat_finish(velo_arena_t *velo__arena, void *ctx)
{
    char text[VELO_FSLANG_STAT_TEXT_MAX];
    size_t n = velo_fslang_stat_text(ctx, text, sizeof text);
    velo_cgstr got = {text, (int64_t)n};
    return velo_cgstr_dup(velo__arena, &got);
}

/* A call with no park: prepared, run here, answered, freed. */
static struct velo_cgstr *
fslang_stat_in_place(velo_arena_t *velo__arena, void *ctx)
{
    fslang_stat_job_t *j = ctx;
    if (j != NULL && !j->head.done) {
        velo_fslang_stat_body(NULL, j);
    }
    struct velo_cgstr *s = velo_fslang_stat_finish(velo__arena, j);
    if (j != NULL) {
        velo_fslang_stat_free(j);
    }
    return s;
}

struct velo_cgstr *
velo_fslang_stat(velo_arena_t *velo__arena, struct velo_cgstr *path,
                 int64_t follow)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_stat_in_place(velo__arena,
                                velo_fslang_stat_prepare(path, follow, &err));
}

struct velo_cgstr *
velo_fslang_stat_file(velo_arena_t *velo__arena, struct velo_lang_file *f)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_stat_in_place(velo__arena,
                                velo_fslang_stat_file_prepare(f, &err));
}

/* -------------------------------------------------------------- list_dir ---
 */

/* A whole-tree call's stop test: its job was abandoned (in place, never).
 */
static bool
fslang_tree_stop(void *job)
{
    return job != NULL && velo_offload_abandoned(job);
}

/* One list_dir or walk: the job's copy of the call and its answer. */
typedef struct {
    velo_lang_offload_head_t head;
    char *path; /* a NUL-terminated copy */
    bool walk;
    int64_t rc;
    char *text; /* rc 0: the whole answer, "0" then "\0<type><name>" each */
    size_t len;
} fslang_list_job_t;

VELO_LANG_OFFLOAD_CTX_CHECK(fslang_list_job_t);

void *
velo_fslang_list_dir_prepare(struct velo_cgstr *path,
                             velo_error_code_t *velo__err)
{
    fslang_list_job_t *j = calloc(1, sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    if (path == NULL) {
        j->head.done = true; /* the argument faulted: the latch is set */
        return j;
    }
    size_t len = (size_t)path->velo__len;
    if (len > 0 && memchr(path->velo__bytes, '\0', len) != NULL) {
        j->rc = VELO_ERROR_FILE_NOT_FOUND; /* no name holds a NUL */
        j->head.done = true;
        return j;
    }
    j->path = malloc(len + 1);
    if (j->path == NULL) {
        free(j);
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    if (len > 0) {
        memcpy(j->path, path->velo__bytes, len);
    }
    j->path[len] = '\0';
    return j;
}

/* Name order by bytes, so every filesystem and platform lists alike. */
static int
fslang_entry_cmp(const void *a, const void *b)
{
    const velo_dir_entry_t *x = a;
    const velo_dir_entry_t *y = b;
    return strcmp(x->name, y->name);
}

void *
velo_fslang_walk_prepare(struct velo_cgstr *path, velo_error_code_t *velo__err)
{
    fslang_list_job_t *j = velo_fslang_list_dir_prepare(path, velo__err);
    if (j != NULL) {
        j->walk = true;
    }
    return j;
}

void
velo_fslang_list_dir_body(struct velo_offload_job *job, void *ctx)
{
    fslang_list_job_t *j = ctx;
    velo_dir_listing_t listing;
    velo_error_code_t rc =
        j->walk
            ? velo_file_walk_rooted(j->path, fslang_tree_stop, job, &listing)
            : velo_file_readdir_rooted(j->path, &listing);
    if (rc != VELO_SUCCESS) {
        j->rc = rc == VELO_ERROR_OUT_OF_MEMORY ? VELO_FSLANG_OOM : (int64_t)rc;
        return;
    }
    if (!j->walk && listing.count > 1) {
        qsort(listing.entries, listing.count, sizeof *listing.entries,
              fslang_entry_cmp);
    }
    size_t len = 1;
    for (size_t i = 0; i < listing.count; i++) {
        len += 2 + strlen(listing.entries[i].name);
    }
    j->text = malloc(len);
    if (j->text == NULL) {
        j->rc = VELO_FSLANG_OOM;
        velo_file_dir_listing_free(&listing);
        return;
    }
    char *at = j->text;
    *at++ = '0';
    for (size_t i = 0; i < listing.count; i++) {
        size_t n = strlen(listing.entries[i].name);
        *at++ = '\0';
        *at++ = (char)('0' + (int)listing.entries[i].type);
        memcpy(at, listing.entries[i].name, n);
        at += n;
    }
    j->len = len;
    velo_file_dir_listing_free(&listing);
}

void
velo_fslang_list_dir_free(void *ctx)
{
    fslang_list_job_t *j = ctx;
    free(j->path);
    free(j->text);
    free(j);
}

size_t
velo_fslang_list_dir_text(const void *ctx, char *head, size_t cap,
                          const char **text)
{
    const fslang_list_job_t *j = ctx;
    if (j != NULL && j->rc == 0 && j->text != NULL) {
        *text = j->text;
        return j->len;
    }
    int64_t rc = j == NULL ? VELO_FSLANG_OOM : j->rc;
    int n = snprintf(head, cap, "%lld", (long long)rc);
    *text = head;
    return n < 0 ? 0 : (size_t)n < cap ? (size_t)n : cap - 1;
}

struct velo_cgstr *
velo_fslang_list_dir_finish(velo_arena_t *velo__arena, void *ctx)
{
    char head[24];
    const char *text = head;
    size_t n = velo_fslang_list_dir_text(ctx, head, sizeof head, &text);
    velo_cgstr got = {text, (int64_t)n};
    return velo_cgstr_dup(velo__arena, &got);
}

/* A list_dir or walk with no park: prepared, run here, answered, freed. */
static struct velo_cgstr *
fslang_list_in_place(velo_arena_t *velo__arena, fslang_list_job_t *j)
{
    if (j != NULL && !j->head.done) {
        velo_fslang_list_dir_body(NULL, j);
    }
    struct velo_cgstr *s = velo_fslang_list_dir_finish(velo__arena, j);
    if (j != NULL) {
        velo_fslang_list_dir_free(j);
    }
    return s;
}

struct velo_cgstr *
velo_fslang_list_dir(velo_arena_t *velo__arena, struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_list_in_place(velo__arena,
                                velo_fslang_list_dir_prepare(path, &err));
}

struct velo_cgstr *
velo_fslang_walk(velo_arena_t *velo__arena, struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_list_in_place(velo__arena,
                                velo_fslang_walk_prepare(path, &err));
}

/* ------------------------------------------- make_dir, remove_*, rename ---
 * ------------------------------------------------------------ copy_file ---
 */

_Static_assert(VELO_ERROR_FILE_NOT_SEEKABLE < VELO_FSLANG_DST_SIDE &&
                   VELO_ERROR_FILE_OPEN < VELO_FSLANG_DST_SIDE,
               "every IoError code lies below the destination's offset");

typedef enum {
    FSLANG_MAKE_DIR,
    FSLANG_REMOVE_DIR,
    FSLANG_REMOVE_FILE,
    FSLANG_RENAME,
    FSLANG_COPY_FILE,
    FSLANG_WRITE_FILE,
    FSLANG_REMOVE_TREE,
    FSLANG_CHMOD
} fslang_mutate_op_t;

/* One mutation: the job's copies of its paths and its answer. */
typedef struct {
    velo_lang_offload_head_t head;
    fslang_mutate_op_t op;
    char *a; /* the path, or the source */
    char *b; /* rename and copy_file: the destination; write_file: the bytes */
    size_t blen; /* write_file: the bytes' length */
    bool parents;
    int perm;
    int64_t how; /* write_file: a VELO_FSLANG_WRITE_* */
    int64_t rc;
} fslang_mutate_job_t;

VELO_LANG_OFFLOAD_CTX_CHECK(fslang_mutate_job_t);

/* A NUL-terminated copy of @p s into @p *out: 0, or the answer when the
 * argument faulted (NULL) or holds a NUL; -1 out of memory. */
static int64_t
fslang_path_copy(const struct velo_cgstr *s, char **out)
{
    *out = NULL;
    if (s == NULL) {
        return 0; /* the argument faulted: the latch is set */
    }
    size_t len = (size_t)s->velo__len;
    if (len > 0 && memchr(s->velo__bytes, '\0', len) != NULL) {
        return VELO_ERROR_FILE_NOT_FOUND; /* no name holds a NUL */
    }
    *out = malloc(len + 1);
    if (*out == NULL) {
        return -1;
    }
    if (len > 0) {
        memcpy(*out, s->velo__bytes, len);
    }
    (*out)[len] = '\0';
    return 0;
}

static void *
fslang_mutate_prepare(fslang_mutate_op_t op, const struct velo_cgstr *a,
                      const struct velo_cgstr *b, velo_error_code_t *velo__err)
{
    fslang_mutate_job_t *j = calloc(1, sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    j->op = op;
    bool two = op == FSLANG_RENAME || op == FSLANG_COPY_FILE;
    int64_t rc = fslang_path_copy(a, &j->a);
    if (rc == 0 && two && j->a != NULL) {
        rc = fslang_path_copy(b, &j->b);
        if (rc > 0) {
            rc += VELO_FSLANG_DST_SIDE;
        }
    }
    if (rc < 0) {
        velo_fslang_mutate_free(j);
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    j->rc = rc;
    /* Nothing to run: a faulted argument, or a name holding a NUL. */
    j->head.done = j->a == NULL || (two && j->b == NULL);
    return j;
}

void *
velo_fslang_make_dir_prepare(struct velo_cgstr *path, int64_t parents,
                             int64_t perm, velo_error_code_t *velo__err)
{
    fslang_mutate_job_t *j =
        fslang_mutate_prepare(FSLANG_MAKE_DIR, path, NULL, velo__err);
    if (j != NULL) {
        j->parents = parents != 0;
        j->perm = (int)(perm & 0777); /* the wrapper faulted on the rest */
    }
    return j;
}

void *
velo_fslang_remove_dir_prepare(struct velo_cgstr *path,
                               velo_error_code_t *velo__err)
{
    return fslang_mutate_prepare(FSLANG_REMOVE_DIR, path, NULL, velo__err);
}

void *
velo_fslang_remove_file_prepare(struct velo_cgstr *path,
                                velo_error_code_t *velo__err)
{
    return fslang_mutate_prepare(FSLANG_REMOVE_FILE, path, NULL, velo__err);
}

void *
velo_fslang_remove_tree_prepare(struct velo_cgstr *path,
                                velo_error_code_t *velo__err)
{
    return fslang_mutate_prepare(FSLANG_REMOVE_TREE, path, NULL, velo__err);
}

void *
velo_fslang_rename_prepare(struct velo_cgstr *src, struct velo_cgstr *dst,
                           velo_error_code_t *velo__err)
{
    return fslang_mutate_prepare(FSLANG_RENAME, src, dst, velo__err);
}

void *
velo_fslang_copy_file_prepare(struct velo_cgstr *src, struct velo_cgstr *dst,
                              velo_error_code_t *velo__err)
{
    return fslang_mutate_prepare(FSLANG_COPY_FILE, src, dst, velo__err);
}

void *
velo_fslang_write_file_prepare(struct velo_cgstr *path, struct velo_cgstr *data,
                               int64_t perm, int64_t how,
                               velo_error_code_t *velo__err)
{
    fslang_mutate_job_t *j =
        fslang_mutate_prepare(FSLANG_WRITE_FILE, path, NULL, velo__err);
    if (j == NULL || j->head.done) {
        return j;
    }
    if (data == NULL) {
        j->head.done = true; /* the argument faulted: the latch is set */
        return j;
    }
    /* The bytes are the job's own: a cancel abandons it, and the task's
     * arena goes with the task. */
    size_t len = (size_t)data->velo__len;
    j->b = malloc(len > 0 ? len : 1);
    if (j->b == NULL) {
        velo_fslang_mutate_free(j);
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    if (len > 0) {
        memcpy(j->b, data->velo__bytes, len);
    }
    j->blen = len;
    j->perm = (int)(perm & 0777); /* the wrapper faulted on the rest */
    j->how = how;
    return j;
}

void *
velo_fslang_chmod_prepare(struct velo_cgstr *path, int64_t perm,
                          velo_error_code_t *velo__err)
{
    fslang_mutate_job_t *j =
        fslang_mutate_prepare(FSLANG_CHMOD, path, NULL, velo__err);
    if (j != NULL) {
        j->perm = (int)(perm & 07777); /* the wrapper faulted on the rest */
    }
    return j;
}

/* make_temp_file's create: @p path made empty with @p perm, never one that
 * exists (a link included), through the session, the root and a World. */
static velo_error_code_t
fslang_create_empty(const char *path, int perm)
{
    velo_file_writer_t w;
    velo_error_code_t rc =
        velo_file_writer_open_mode(&w, path, VELO_FILE_WRITE_EXCLUSIVE, perm);
    if (rc == VELO_SUCCESS) {
        velo_file_writer_close(&w);
    }
    return rc;
}

void
velo_fslang_mutate_body(struct velo_offload_job *job, void *ctx)
{
    fslang_mutate_job_t *j = ctx;
    bool at_dst = false;
    velo_error_code_t rc = VELO_SUCCESS;
    switch (j->op) {
    case FSLANG_MAKE_DIR:
        rc = velo_file_make_dir_at(NULL, j->a, j->parents, j->perm);
        break;
    case FSLANG_REMOVE_DIR:
        rc = velo_file_remove_dir_at(NULL, j->a);
        break;
    case FSLANG_REMOVE_FILE:
        rc = velo_file_remove_file_at(NULL, j->a);
        break;
    case FSLANG_REMOVE_TREE:
        rc = velo_file_remove_tree_at(NULL, j->a, fslang_tree_stop, job);
        break;
    case FSLANG_RENAME:
        rc = velo_file_rename_at(NULL, j->a, j->b, &at_dst);
        break;
    case FSLANG_COPY_FILE:
        rc = velo_file_copy_file_at(NULL, j->a, j->b, &at_dst);
        break;
    case FSLANG_CHMOD:
        rc = velo_file_chmod_at(NULL, j->a, j->perm);
        break;
    case FSLANG_WRITE_FILE:
        if (j->how == VELO_FSLANG_WRITE_EXCLUSIVE) {
            rc = fslang_create_empty(j->a, j->perm);
        } else if (j->how == VELO_FSLANG_WRITE_APPEND) {
            rc = velo_file_append_file_at(NULL, j->a, j->b, j->blen);
        } else {
            rc = velo_file_write_file_at(NULL, j->a, j->b, j->blen, j->perm,
                                         j->how == VELO_FSLANG_WRITE_ATOMIC);
        }
        break;
    }
    if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        j->rc = VELO_FSLANG_OOM;
    } else if (rc != VELO_SUCCESS) {
        j->rc = (int64_t)rc + (at_dst ? VELO_FSLANG_DST_SIDE : 0);
    }
}

void
velo_fslang_mutate_free(void *ctx)
{
    fslang_mutate_job_t *j = ctx;
    free(j->a);
    free(j->b);
    free(j);
}

int64_t
velo_fslang_mutate_finish(velo_arena_t *velo__arena, void *ctx)
{
    (void)velo__arena;
    const fslang_mutate_job_t *j = ctx;
    return j != NULL ? j->rc : VELO_FSLANG_OOM;
}

/* A call with no park: prepared, run here, answered, freed. */
static int64_t
fslang_mutate_in_place(void *ctx)
{
    fslang_mutate_job_t *j = ctx;
    if (j != NULL && !j->head.done) {
        velo_fslang_mutate_body(NULL, j);
    }
    int64_t rc = velo_fslang_mutate_finish(NULL, j);
    if (j != NULL) {
        velo_fslang_mutate_free(j);
    }
    return rc;
}

int64_t
velo_fslang_make_dir(struct velo_cgstr *path, int64_t parents, int64_t perm)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(
        velo_fslang_make_dir_prepare(path, parents, perm, &err));
}

int64_t
velo_fslang_remove_dir(struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(velo_fslang_remove_dir_prepare(path, &err));
}

int64_t
velo_fslang_remove_file(struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(velo_fslang_remove_file_prepare(path, &err));
}

int64_t
velo_fslang_remove_tree(struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(velo_fslang_remove_tree_prepare(path, &err));
}

int64_t
velo_fslang_rename(struct velo_cgstr *src, struct velo_cgstr *dst)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(velo_fslang_rename_prepare(src, dst, &err));
}

int64_t
velo_fslang_copy_file(struct velo_cgstr *src, struct velo_cgstr *dst)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(
        velo_fslang_copy_file_prepare(src, dst, &err));
}

int64_t
velo_fslang_write_file(struct velo_cgstr *path, struct velo_cgstr *data,
                       int64_t perm, int64_t how)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(
        velo_fslang_write_file_prepare(path, data, perm, how, &err));
}

int64_t
velo_fslang_chmod(struct velo_cgstr *path, int64_t perm)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_mutate_in_place(velo_fslang_chmod_prepare(path, perm, &err));
}

/* ---------------------------------------- disk_free, readlink, resolve --- */

typedef enum {
    FSLANG_DISK_FREE,
    FSLANG_READLINK,
    FSLANG_RESOLVE
} fslang_query_op_t;

/* One path query: the job's copy of its path and its whole answer. */
typedef struct {
    velo_lang_offload_head_t head;
    fslang_query_op_t op;
    char *path;
    int64_t rc;
    size_t len;                           /* `answer`'s, once it succeeded */
    char answer[VELO_FILE_PATH_MAX + 32]; /* "0 <text>" */
} fslang_query_job_t;

VELO_LANG_OFFLOAD_CTX_CHECK(fslang_query_job_t);

static void *
fslang_query_prepare(fslang_query_op_t op, const struct velo_cgstr *path,
                     velo_error_code_t *velo__err)
{
    fslang_query_job_t *j = malloc(sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    memset(&j->head, 0, sizeof j->head);
    j->op = op;
    j->len = 0;
    j->answer[0] = '\0';
    j->rc = fslang_path_copy(path, &j->path);
    if (j->rc < 0) {
        free(j);
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    /* Nothing to run: a faulted argument, or a name holding a NUL. */
    j->head.done = j->path == NULL;
    return j;
}

void *
velo_fslang_disk_free_prepare(struct velo_cgstr *path,
                              velo_error_code_t *velo__err)
{
    return fslang_query_prepare(FSLANG_DISK_FREE, path, velo__err);
}

void *
velo_fslang_readlink_prepare(struct velo_cgstr *path,
                             velo_error_code_t *velo__err)
{
    return fslang_query_prepare(FSLANG_READLINK, path, velo__err);
}

void *
velo_fslang_resolve_prepare(struct velo_cgstr *path,
                            velo_error_code_t *velo__err)
{
    return fslang_query_prepare(FSLANG_RESOLVE, path, velo__err);
}

void
velo_fslang_query_body(struct velo_offload_job *job, void *ctx)
{
    (void)job;
    fslang_query_job_t *j = ctx;
    velo_error_code_t rc = VELO_SUCCESS;
    char *text = j->answer + 2;
    size_t cap = sizeof j->answer - 2;
    switch (j->op) {
    case FSLANG_DISK_FREE: {
        int64_t bytes = 0;
        rc = velo_file_disk_free_at(NULL, j->path, &bytes);
        if (rc == VELO_SUCCESS) {
            snprintf(text, cap, "%lld", (long long)bytes);
        }
        break;
    }
    case FSLANG_READLINK:
        rc = velo_file_readlink_at(NULL, j->path, text, cap);
        break;
    case FSLANG_RESOLVE:
        rc = velo_file_resolve_at(NULL, j->path, text, cap);
        break;
    }
    if (rc != VELO_SUCCESS) {
        j->rc = rc == VELO_ERROR_OUT_OF_MEMORY ? VELO_FSLANG_OOM : (int64_t)rc;
        return;
    }
    j->answer[0] = '0';
    j->answer[1] = ' ';
    j->len = 2 + strlen(text);
}

void
velo_fslang_query_free(void *ctx)
{
    fslang_query_job_t *j = ctx;
    free(j->path);
    free(j);
}

size_t
velo_fslang_query_text(const void *ctx, char *head, size_t cap,
                       const char **text)
{
    const fslang_query_job_t *j = ctx;
    if (j != NULL && j->rc == 0 && j->len > 0) {
        *text = j->answer;
        return j->len;
    }
    /* A failure, or a faulted argument (its latch set; "0 " is never
     * read). */
    int64_t rc = j == NULL ? VELO_FSLANG_OOM : j->rc;
    int n = rc != 0 ? snprintf(head, cap, "%lld", (long long)rc)
                    : snprintf(head, cap, "0 ");
    *text = head;
    return n < 0 ? 0 : (size_t)n < cap ? (size_t)n : cap - 1;
}

struct velo_cgstr *
velo_fslang_query_finish(velo_arena_t *velo__arena, void *ctx)
{
    char head[24];
    const char *text = head;
    size_t n = velo_fslang_query_text(ctx, head, sizeof head, &text);
    velo_cgstr got = {text, (int64_t)n};
    return velo_cgstr_dup(velo__arena, &got);
}

/* A call with no park: prepared, run here, answered, freed. */
static struct velo_cgstr *
fslang_query_in_place(velo_arena_t *velo__arena, void *ctx)
{
    fslang_query_job_t *j = ctx;
    if (j != NULL && !j->head.done) {
        velo_fslang_query_body(NULL, j);
    }
    struct velo_cgstr *s = velo_fslang_query_finish(velo__arena, j);
    if (j != NULL) {
        velo_fslang_query_free(j);
    }
    return s;
}

struct velo_cgstr *
velo_fslang_disk_free(velo_arena_t *velo__arena, struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_query_in_place(velo__arena,
                                 velo_fslang_disk_free_prepare(path, &err));
}

struct velo_cgstr *
velo_fslang_readlink(velo_arena_t *velo__arena, struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_query_in_place(velo__arena,
                                 velo_fslang_readlink_prepare(path, &err));
}

struct velo_cgstr *
velo_fslang_resolve(velo_arena_t *velo__arena, struct velo_cgstr *path)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_query_in_place(velo__arena,
                                 velo_fslang_resolve_prepare(path, &err));
}

/* ------------------------------------------- sync and close_checked --- */

/* One `fs._sync` or `fs._close_checked`: the descriptor the body syncs (a
 * duplicate) or closes (the File's own, handed over), and the answer. */
typedef struct {
    velo_lang_offload_head_t head;
    bool close;
    int fd;
    int64_t rc;
} fslang_sync_job_t;

VELO_LANG_OFFLOAD_CTX_CHECK(fslang_sync_job_t);

static void *
fslang_sync_prepare(struct velo_lang_file *f, bool close,
                    velo_error_code_t *velo__err)
{
    fslang_sync_job_t *j = calloc(1, sizeof *j);
    if (j == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    j->close = close;
    j->fd = -1;
    j->head.done = true;
    if (f == NULL) {
        return j; /* the argument faulted: the latch is set */
    }
    if (f->closed) {
        j->rc = close ? 0 : VELO_FSLANG_CLOSED; /* close stays idempotent */
        return j;
    }
    if (close) {
        velo_error_code_t latch = VELO_SUCCESS;
        j->fd = velo_lang_file_close_detach(f, &latch);
        j->rc = (int64_t)latch;
        j->head.done = j->fd < 0;
        return j;
    }
    (void)velo_lang_file_settle(f); /* a cancelled park's job first */
    j->rc = (int64_t)velo_lang_file_take_write_error(f);
    if (j->rc != 0) {
        return j;
    }
    if (f->stream != NULL) {
        if (fflush(f->stream) != 0) {
            j->rc = (int64_t)velo_file_errno_code(errno);
        }
        return j;
    }
    if (f->map_writable) {
        j->rc = (int64_t)velo_file_map_flush(f->map_base, f->map_len);
        if (j->rc != 0) {
            return j;
        }
    }
    int fd = fslang_fd(f);
    if (!velo_lang_file_writable(f) || fd < 0 || !velo_file_fd_is_regular(fd)) {
        return j; /* read-only, a pipe, a terminal: nothing to make durable */
    }
    j->fd = velo_file_fd_dup(fd);
    if (j->fd < 0) {
        j->rc = (int64_t)velo_file_fd_sync(fd); /* no duplicate: in place */
        return j;
    }
    j->head.done = false;
    return j;
}

void *
velo_fslang_sync_prepare(struct velo_lang_file *f, velo_error_code_t *velo__err)
{
    return fslang_sync_prepare(f, false, velo__err);
}

void *
velo_fslang_close_checked_prepare(struct velo_lang_file *f,
                                  velo_error_code_t *velo__err)
{
    return fslang_sync_prepare(f, true, velo__err);
}

void
velo_fslang_sync_body(struct velo_offload_job *job, void *ctx)
{
    (void)job;
    fslang_sync_job_t *j = ctx;
    velo_error_code_t rc =
        j->close ? velo_file_fd_close_checked(j->fd) : velo_file_fd_sync(j->fd);
    if (!j->close) {
        velo_file_fd_close(j->fd);
    }
    j->fd = -1;
    if (j->rc == 0) {
        j->rc = (int64_t)rc; /* a latched error is reported first */
    }
}

void
velo_fslang_sync_free(void *ctx)
{
    fslang_sync_job_t *j = ctx;
    velo_file_fd_close(j->fd); /* an abandoned call's descriptor */
    free(j);
}

int64_t
velo_fslang_sync_finish(velo_arena_t *velo__arena, void *ctx)
{
    (void)velo__arena;
    const fslang_sync_job_t *j = ctx;
    return j != NULL ? j->rc : VELO_FSLANG_OOM;
}

/* A call with no park: prepared, run here, answered, freed. */
static int64_t
fslang_sync_in_place(void *ctx)
{
    fslang_sync_job_t *j = ctx;
    if (j != NULL && !j->head.done) {
        velo_fslang_sync_body(NULL, j);
    }
    int64_t rc = velo_fslang_sync_finish(NULL, j);
    if (j != NULL) {
        velo_fslang_sync_free(j);
    }
    return rc;
}

int64_t
velo_fslang_sync(struct velo_lang_file *f)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_sync_in_place(velo_fslang_sync_prepare(f, &err));
}

int64_t
velo_fslang_close_checked(struct velo_lang_file *f)
{
    velo_error_code_t err = VELO_SUCCESS;
    return fslang_sync_in_place(velo_fslang_close_checked_prepare(f, &err));
}

/* ----------------------------------------------------------------- temp --- */

/* @p name's value in the current session's environment into @p buf (@p cap
 * bytes): true when it is set, not empty and fits. */
static bool
fslang_env(const char *name, char *buf, size_t cap)
{
    char *value = NULL;
    if (velo_session_getenv(NULL, name, &value) != VELO_SUCCESS ||
        value == NULL) {
        return false;
    }
    size_t len = strlen(value);
    bool ok = len > 0 && len < cap;
    if (ok) {
        memcpy(buf, value, len + 1);
    }
    free(value);
    return ok;
}

static bool
fslang_is_sep(char c)
{
#if defined(_WIN32)
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

size_t
velo_fslang_temp_dir_text(char *buf, size_t cap)
{
    bool found = false;
#if defined(_WIN32)
    /* GetTempPathW's own order, read from the session's environment, then
     * its last answer: the Windows directory. */
    found = fslang_env("TMP", buf, cap) || fslang_env("TEMP", buf, cap) ||
            fslang_env("USERPROFILE", buf, cap);
    if (!found) {
        wchar_t wide[MAX_PATH + 1];
        UINT n = GetWindowsDirectoryW(wide, MAX_PATH + 1);
        found = n > 0 && n <= MAX_PATH &&
                WideCharToMultiByte(CP_UTF8, 0, wide, -1, buf, (int)cap, NULL,
                                    NULL) > 0;
    }
#else
    found = fslang_env("TMPDIR", buf, cap);
#endif
    if (!found) {
#if defined(_WIN32)
        (void)snprintf(buf, cap, "C:\\Windows");
#else
        (void)snprintf(buf, cap, "/tmp");
#endif
    }
    /* A trailing separator goes, unless it is the root's own. */
    size_t len = strlen(buf);
    size_t keep = velo_path_root_prefix_len(buf);
    while (len > keep && len > 1 && fslang_is_sep(buf[len - 1])) {
        buf[--len] = '\0';
    }
    return len;
}

struct velo_cgstr *
velo_fslang_temp_dir(velo_arena_t *velo__arena)
{
    char text[VELO_FILE_PATH_MAX];
    velo_cgstr got = {text,
                      (int64_t)velo_fslang_temp_dir_text(text, sizeof text)};
    return velo_cgstr_dup(velo__arena, &got);
}

size_t
velo_fslang_temp_name_text(const char *prefix, size_t prefix_len, char *buf,
                           size_t cap)
{
    char dir[VELO_FILE_PATH_MAX];
    size_t n = velo_fslang_temp_dir_text(dir, sizeof dir);
    bool sep = n > 0 && !fslang_is_sep(dir[n - 1]);
#if defined(_WIN32)
    const char *sep_text = sep ? "\\" : "";
#else
    const char *sep_text = sep ? "/" : "";
#endif
    uint64_t r = (uint64_t)velo_os_random_u64();
    int w =
        snprintf(buf, cap, "%s%s%.*s-%012llx", dir, sep_text, (int)prefix_len,
                 prefix, (unsigned long long)(r & UINT64_C(0xffffffffffff)));
    return w < 0 ? 0 : (size_t)w < cap ? (size_t)w : 0;
}

struct velo_cgstr *
velo_fslang_temp_name(velo_arena_t *velo__arena, struct velo_cgstr *prefix)
{
    char text[VELO_FILE_PATH_MAX];
    size_t n = 0;
    if (prefix != NULL) {
        n = velo_fslang_temp_name_text(
            prefix->velo__bytes, (size_t)prefix->velo__len, text, sizeof text);
    }
    velo_cgstr got = {text, (int64_t)n};
    return velo_cgstr_dup(velo__arena, &got);
}
