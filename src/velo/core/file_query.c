/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_query.c
 * @brief The path calls of velo/file.h that act on or read an entry's
 *        attributes without changing its contents: `chmod`, `readlink`,
 *        `disk_free` and `resolve`. Each resolves against a
 *        velo_file_base_t through the --file-root seam of file.c, with
 *        file_mutate.c's helpers (file_internal.h).
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/file.h"

#if !defined(_WIN32)
#include <fcntl.h>       /* O_PATH, AT_FDCWD */
#include <sys/stat.h>    /* chmod, fchmodat */
#include <sys/statvfs.h> /* fstatvfs: disk_free */
#include <unistd.h>      /* close, readlinkat */
#endif

#include "velo/core/file_internal.h"
#include "velo/core/world_internal.h" /* a World's overlay */
#include "velo/session.h"             /* a NULL base: the session's cwd */

#if defined(_WIN32)
// clang-format off
/* winioctl.h needs windows.h FIRST (it is not self-contained under
 * WIN32_LEAN_AND_MEAN), and sorting would put it above. */
#include "platform.h" /* <windows.h>: GetFileAttributesA, CreateFileA, ... */
#include <winioctl.h> /* FSCTL_GET_REPARSE_POINT: readlink */
// clang-format on
#endif

#if defined(__linux__)
#include <sys/syscall.h> /* SYS_fchmodat2: chmod on a descriptor */
#endif

#if defined(__linux__) && !defined(O_PATH) && defined(__O_PATH)
#define O_PATH __O_PATH /* glibc spells it only under _GNU_SOURCE */
#endif

#if defined(_WIN32)

static velo_error_code_t
mut_chmod(const velo_file_base_t *base, const char *path, int perm)
{
    char target[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_win_in_root(base, path, false);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    rc = velo_file_mut_win_path(base, path, target, sizeof target);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    DWORD attrs = GetFileAttributesA(target);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return velo_file_mut_win_failed(target);
    }
    DWORD want = (perm & 0200) != 0 ? attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY
                                    : attrs | FILE_ATTRIBUTE_READONLY;
    if (want == attrs) {
        return VELO_SUCCESS;
    }
    /* Only these may be set; the rest (DIRECTORY, REPARSE_POINT, ...) are
     * the file's own. */
    want &= FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN |
            FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_ATTRIBUTE_OFFLINE |
            FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM |
            FILE_ATTRIBUTE_TEMPORARY;
    if (want == 0) {
        want = FILE_ATTRIBUTE_NORMAL;
    }
    return SetFileAttributesA(target, want) ? VELO_SUCCESS
                                            : velo_file_mut_win_failed(target);
}

#ifndef MAXIMUM_REPARSE_DATA_BUFFER_SIZE
#define MAXIMUM_REPARSE_DATA_BUFFER_SIZE (16 * 1024)
#endif

/* The head of a symbolic link's reparse data (ntifs.h's
 * REPARSE_DATA_BUFFER, its SymbolicLinkReparseBuffer arm, which the
 * user-mode headers lack); the names follow it, offsets in bytes. */
typedef struct {
    DWORD tag;
    WORD data_len;
    WORD reserved;
    WORD sub_off;
    WORD sub_len;
    WORD print_off;
    WORD print_len;
    ULONG flags;
} mut_win_symlink_head_t;

/* The link text of the reparse data @p buf (@p got bytes) into @p out:
 * a symbolic link's print name (its substitute name when it has none) as
 * UTF-8; anything else is VELO_ERROR_FILE_OPEN. */
static velo_error_code_t
mut_win_link_text(const unsigned char *buf, DWORD got, char *out, size_t cap)
{
    mut_win_symlink_head_t h;
    if (got < sizeof h) {
        return VELO_ERROR_FILE_OPEN;
    }
    memcpy(&h, buf, sizeof h);
    if (h.tag != IO_REPARSE_TAG_SYMLINK) {
        return VELO_ERROR_FILE_OPEN; /* a junction, or another tag */
    }
    size_t off = h.print_len > 0 ? h.print_off : h.sub_off;
    size_t len = h.print_len > 0 ? h.print_len : h.sub_len;
    if (sizeof h + off + len > got || len % sizeof(WCHAR) != 0 || cap < 2) {
        return VELO_ERROR_FILE_OPEN;
    }
    int wn = (int)(len / sizeof(WCHAR));
    int n = 0;
    if (wn > 0) {
        n = WideCharToMultiByte(
            CP_UTF8, 0, (const WCHAR *)(const void *)(buf + sizeof h + off), wn,
            out, (int)cap - 1, NULL, NULL);
        if (n <= 0) {
            return VELO_ERROR_FILE_OPEN; /* it does not fit */
        }
    }
    out[n] = '\0';
    return VELO_SUCCESS;
}

static velo_error_code_t
mut_readlink(const velo_file_base_t *base, const char *path, char *out,
             size_t cap)
{
    char target[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_win_in_root(base, path, false);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    rc = velo_file_mut_win_path(base, path, target, sizeof target);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    /* The reparse point itself, never what it points at. */
    HANDLE h = CreateFileA(
        target, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return velo_file_mut_win_failed(target);
    }
    unsigned char *buf = malloc(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    if (buf == NULL) {
        CloseHandle(h);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    DWORD got = 0;
    BOOL ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, buf,
                              MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, NULL);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (ok) {
        rc = mut_win_link_text(buf, got, out, cap);
    } else {
        /* Not a reparse point at all: POSIX's EINVAL, OTHER. */
        rc = err == ERROR_NOT_A_REPARSE_POINT ? VELO_ERROR_FILE_OPEN
                                              : velo_file_mut_win_error(err);
    }
    free(buf);
    return rc;
}

/* @p path's target into @p target with its attributes: it must exist, and
 * under a root a reparse point at the leaf is refused, as the root's stat
 * refuses to follow one. */
static velo_error_code_t
mut_win_existing(const velo_file_base_t *base, const char *path, char *target,
                 size_t cap, DWORD *attrs)
{
    velo_error_code_t rc = velo_file_mut_win_in_root(base, path, true);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    rc = velo_file_mut_win_path(base, path, target, cap);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    *attrs = GetFileAttributesA(target);
    if (*attrs == INVALID_FILE_ATTRIBUTES) {
        return velo_file_mut_win_failed(target);
    }
    if (velo_file_root_active() &&
        (*attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return VELO_ERROR_FILE_DENIED;
    }
    return VELO_SUCCESS;
}

static velo_error_code_t
mut_disk_free(const velo_file_base_t *base, const char *path, int64_t *out)
{
    char target[VELO_FILE_PATH_MAX];
    DWORD attrs = 0;
    velo_error_code_t rc =
        mut_win_existing(base, path, target, sizeof target, &attrs);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    size_t n = strlen(target);
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        /* A file's own directory: the call takes only a directory. */
        while (n > 0 && !velo_file_mut_is_sep(target[n - 1])) {
            n--;
        }
        if (n == 0) {
            target[n++] = '.';
        }
        target[n] = '\0';
    }
    if (n > 0 && !velo_file_mut_is_sep(target[n - 1]) &&
        n + 1 < sizeof target) {
        target[n++] = '\\'; /* a UNC share needs it; a drive takes it */
        target[n] = '\0';
    }
    ULARGE_INTEGER avail;
    if (!GetDiskFreeSpaceExA(target, &avail, NULL, NULL)) {
        return velo_file_mut_win_failed(target);
    }
    *out = avail.QuadPart > (ULONGLONG)INT64_MAX ? INT64_MAX
                                                 : (int64_t)avail.QuadPart;
    return VELO_SUCCESS;
}

static velo_error_code_t
mut_resolve(const velo_file_base_t *base, const char *path, char *out,
            size_t cap)
{
    char target[VELO_FILE_PATH_MAX];
    DWORD attrs = 0;
    velo_error_code_t rc =
        mut_win_existing(base, path, target, sizeof target, &attrs);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    HANDLE h =
        CreateFileA(target, FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return velo_file_mut_win_failed(target);
    }
    char final_path[VELO_FILE_PATH_MAX];
    DWORD fn = GetFinalPathNameByHandleA(
        h, final_path, (DWORD)sizeof final_path, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (fn == 0 || fn >= sizeof final_path) {
        return VELO_ERROR_FILE_OPEN;
    }
    if (velo_file_root_active()) {
        return velo_file_win_root_view(final_path, out, cap);
    }
    /* "\\?\C:\x" is "C:\x", "\\?\UNC\host\share" is "\\host\share". */
    const char *p = final_path;
    const char *lead = "";
    if (strncmp(p, "\\\\?\\UNC\\", 8) == 0) {
        p += 8;
        lead = "\\\\";
    } else if (strncmp(p, "\\\\?\\", 4) == 0) {
        p += 4;
    }
    int n = snprintf(out, cap, "%s%s", lead, p);
    return n > 0 && (size_t)n < cap ? VELO_SUCCESS : VELO_ERROR_FILE_OPEN;
}

#else /* _WIN32 */

static velo_error_code_t
mut_chmod(const velo_file_base_t *base, const char *path, int perm)
{
    if (!velo_file_root_active()) {
        int dirfd = base != NULL && path[0] != '/' ? base->dirfd : AT_FDCWD;
        return fchmodat(dirfd, path, (mode_t)perm, 0) == 0
                   ? VELO_SUCCESS
                   : velo_file_open_error(errno);
    }
#if defined(O_PATH)
    /* The descriptor the beneath-the-root open reached is what changes: its
     * own name, or with no /proc fchmodat2 on it. Never the path again: a
     * use after the check could follow a link swapped in out of the root. */
    int fd = -1;
    velo_error_code_t rc = velo_file_mut_path_fd(base, path, &fd);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    char proc[40];
    snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
    int err = chmod(proc, (mode_t)perm) == 0 ? 0 : errno;
#if defined(SYS_fchmodat2) && defined(AT_EMPTY_PATH)
    if (err == ENOENT) {
        err = syscall(SYS_fchmodat2, fd, "", (mode_t)perm, AT_EMPTY_PATH) == 0
                  ? 0
                  : errno;
    }
#endif
    (void)close(fd);
    if (err == ENOENT || err == ENOSYS) {
        return VELO_ERROR_FILE_DENIED; /* no way to act on the descriptor */
    }
    return err == 0 ? VELO_SUCCESS : velo_file_open_error(err);
#else
    /* No O_PATH (macOS): the fallback mechanism's guarantee, resolve then
     * use. */
    char name[VELO_FILE_PATH_MAX];
    velo_error_code_t nrc =
        velo_file_mut_path_name(base, path, name, sizeof name);
    if (nrc == VELO_SUCCESS && chmod(name, (mode_t)perm) != 0) {
        nrc = velo_file_open_error(errno);
    }
    return nrc;
#endif
}

static velo_error_code_t
mut_readlink(const velo_file_base_t *base, const char *path, char *out,
             size_t cap)
{
    velo_file_mut_at_t *at = malloc(sizeof *at);
    if (at == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc = velo_file_mut_at_open(base, path, at);
    if (rc == VELO_SUCCESS) {
        /* Zeroed first and read one short, so the text ends in a NUL. */
        memset(out, 0, cap);
        ssize_t n = readlinkat(at->fd, at->leaf, out, cap - 1);
        if (n < 0) {
            rc = velo_file_open_error(errno); /* not a link: EINVAL, OTHER */
        } else if ((size_t)n >= cap - 1) {
            rc = VELO_ERROR_FILE_OPEN; /* cut short: it may not fit */
        }
    }
    velo_file_mut_at_close(at);
    free(at);
    return rc;
}

static velo_error_code_t
mut_disk_free(const velo_file_base_t *base, const char *path, int64_t *out)
{
    struct statvfs sv;
    int err = 0;
#if defined(O_PATH)
    int fd = -1;
    velo_error_code_t rc = velo_file_mut_path_fd(base, path, &fd);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    err = fstatvfs(fd, &sv) == 0 ? 0 : errno;
    (void)close(fd);
#else
    char name[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_mut_path_name(base, path, name, sizeof name);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    err = statvfs(name, &sv) == 0 ? 0 : errno;
#endif
    if (err != 0) {
        return velo_file_open_error(err);
    }
    uint64_t unit =
        sv.f_frsize != 0 ? (uint64_t)sv.f_frsize : (uint64_t)sv.f_bsize;
    uint64_t avail = (uint64_t)sv.f_bavail;
    *out = unit != 0 && avail > (uint64_t)INT64_MAX / unit
               ? INT64_MAX
               : (int64_t)(avail * unit);
    return VELO_SUCCESS;
}

static velo_error_code_t
mut_resolve(const velo_file_base_t *base, const char *path, char *out,
            size_t cap)
{
    if (velo_file_root_active()) {
        if (base != NULL) {
            return VELO_ERROR_INVALID_ARGUMENT;
        }
        return velo_file_root_realpath_in(path, out, cap);
    }
    char name[VELO_FILE_PATH_MAX];
    char real[VELO_FILE_PATH_MAX]; /* realpath's contract: PATH_MAX bytes */
    velo_error_code_t rc =
        velo_file_mut_path_name(base, path, name, sizeof name);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (realpath(name, real) == NULL) {
        return velo_file_open_error(errno);
    }
    size_t n = strlen(real);
    if (n >= cap) {
        return VELO_ERROR_FILE_OPEN;
    }
    memcpy(out, real, n + 1);
    return VELO_SUCCESS;
}

#endif /* _WIN32 */

/* ------------------------------------------ chmod, readlink, disk_free ---
 * --------------------------------------------------------------- resolve -
 */

/* @p path, readied, into @p buf (VELO_FILE_PATH_MAX bytes) without its
 * trailing separators, which say it names a directory: what it names must
 * then be one (a final link followed). */
static velo_error_code_t
mut_query_path(const velo_file_base_t *base, const char *path, char *buf)
{
    velo_error_code_t rc =
        velo_file_mut_copy_path(path, buf, VELO_FILE_PATH_MAX);
    if (rc != VELO_SUCCESS || !velo_file_mut_trailing_sep(path)) {
        return rc;
    }
    int kind = VELO_FILE_MUT_OTHER;
    rc = velo_file_mut_kind(base, buf, true, &kind);
    return rc != VELO_SUCCESS          ? rc
           : kind != VELO_FILE_MUT_DIR ? VELO_ERROR_FILE_NOT_DIR
                                       : VELO_SUCCESS;
}

/* A read of @p *path named @p verb: refused in a World's overlay, which
 * models none of them, else readied against the session as velo_file_mut_ready
 * readies a mutation, into @p buf. @p sp is released with
 * velo_session_path_end whatever this answers. */
static velo_error_code_t
mut_query_begin(const char *verb, const velo_file_base_t **base,
                const char **path, velo_session_path_t *sp, char *buf)
{
    memset(sp, 0, sizeof *sp);
    if (*path == NULL || buf == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_world_t *w = *base == NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        return velo_world_refuse(w, VELO_WORLD_CAP_FS, verb, *path);
    }
    velo_error_code_t rc = velo_file_mut_ready(NULL, base, path, sp, NULL);
    if (rc == VELO_SUCCESS) {
        rc = mut_query_path(*base, *path, buf);
    }
    return rc;
}

velo_error_code_t
velo_file_chmod_at(const velo_file_base_t *base, const char *path, int perm)
{
    if (path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    char buf[VELO_FILE_PATH_MAX];
    buf[0] = '\0';
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_file_mut_ready("chmod", &base, &path, &sp, NULL);
    if (rc == VELO_SUCCESS) {
        velo_file_root_ensure_configured();
        rc = mut_query_path(base, path, buf);
    }
    if (rc == VELO_SUCCESS) {
        rc = mut_chmod(base, buf, perm & 07777);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_readlink_at(const velo_file_base_t *base, const char *path, char *out,
                      size_t cap)
{
    if (out == NULL || cap == 0) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out[0] = '\0';
    char buf[VELO_FILE_PATH_MAX];
    buf[0] = '\0';
    velo_session_path_t sp;
    velo_file_root_ensure_configured();
    velo_error_code_t rc = mut_query_begin("readlink", &base, &path, &sp, buf);
    if (rc == VELO_SUCCESS) {
        /* "l/" names what the link leads to, never the link (EINVAL). */
        rc = velo_file_mut_trailing_sep(path)
                 ? VELO_ERROR_FILE_OPEN
                 : mut_readlink(base, buf, out, cap);
    }
    velo_session_path_end(&sp);
    if (rc != VELO_SUCCESS) {
        out[0] = '\0';
    }
    return rc;
}

velo_error_code_t
velo_file_disk_free_at(const velo_file_base_t *base, const char *path,
                       int64_t *out)
{
    if (out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out = 0;
    char buf[VELO_FILE_PATH_MAX];
    buf[0] = '\0';
    velo_session_path_t sp;
    velo_file_root_ensure_configured();
    velo_error_code_t rc = mut_query_begin("disk_free", &base, &path, &sp, buf);
    if (rc == VELO_SUCCESS) {
        rc = mut_disk_free(base, buf, out);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_resolve_at(const velo_file_base_t *base, const char *path, char *out,
                     size_t cap)
{
    if (out == NULL || cap == 0) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out[0] = '\0';
    char buf[VELO_FILE_PATH_MAX];
    buf[0] = '\0';
    velo_session_path_t sp;
    velo_file_root_ensure_configured();
    velo_error_code_t rc = mut_query_begin("resolve", &base, &path, &sp, buf);
    if (rc == VELO_SUCCESS) {
        rc = mut_resolve(base, buf, out, cap);
    }
    velo_session_path_end(&sp);
    if (rc != VELO_SUCCESS) {
        out[0] = '\0';
    }
    return rc;
}
