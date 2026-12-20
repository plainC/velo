/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_mutate.c
 * @brief The path mutations of velo/file.h (`fs.make_dir`, `remove_dir`,
 *        `remove_file`, `rename`, `copy_file`, `write_file`,
 *        `append_file`, `remove_tree`) and `fs.walk`: each resolves against
 *        a velo_file_base_t through the --file-root seam of file.c. The
 *        attribute calls (`chmod`, `readlink`, `disk_free`, `resolve`) are
 *        file_query.c's.
 *
 * POSIX opens the PARENT of the path (beneath the root when one is active,
 * through velo_file_root_open) and acts on the leaf with the `*at` family,
 * which never follows a leaf link. Windows has no `*at` family: the path is
 * joined and its parent checked (velo_file_win_target), then the Win32 call
 * acts on the leaf, which it does not follow either.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h> /* uint64_t, uintptr_t: a temporary's name */
#include <stdio.h>  /* snprintf; renameat */
#include <stdlib.h>
#include <string.h>

#include "velo/file.h"

#if defined(_WIN32)
#include <fcntl.h>    /* _O_RDONLY, _O_BINARY, ... */
#include <io.h>       /* _get_osfhandle */
#include <sys/stat.h> /* _S_IREAD, _S_IWRITE */
#else
#include <fcntl.h>    /* openat, AT_FDCWD, AT_REMOVEDIR */
#include <sys/file.h> /* flock */
#include <sys/stat.h> /* mkdirat, fstatat, fchmod */
#include <unistd.h>   /* unlinkat, ftruncate */
#endif

#include "velo/core/file_internal.h"
#include "velo/core/world_internal.h" /* a World's overlay */
#include "velo/session.h"             /* a NULL base: the session's cwd */
#include "velo/timer.h" /* velo_clock_host_ns: a temporary's name */

#if defined(_WIN32)
#include "platform.h" /* <windows.h>: CreateDirectoryA, MoveFileExA, ... */
#endif

#if defined(__linux__) && !defined(O_PATH) && defined(__O_PATH)
#define O_PATH __O_PATH /* glibc spells it only under _GNU_SOURCE */
#endif

/* A copy's buffer: one allocation per call, on the heap (a helper's stack is
 * the scheduler's default). */
#define MUT_COPY_CHUNK ((size_t)64 * 1024)

bool
velo_file_mut_is_sep(char c)
{
#if defined(_WIN32)
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

/* @p path into @p buf without its trailing separators (one is kept for a
 * path that is nothing else): VELO_SUCCESS, or the answer for an empty, too
 * long or NULL path. */
velo_error_code_t
velo_file_mut_copy_path(const char *path, char *buf, size_t cap)
{
    if (path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    size_t n = strlen(path);
    if (n == 0) {
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    if (n >= cap) {
        return VELO_ERROR_FILE_OPEN;
    }
    memcpy(buf, path, n + 1);
    while (n > 1 && velo_file_mut_is_sep(buf[n - 1])) {
        buf[--n] = '\0';
    }
    return VELO_SUCCESS;
}

/* The last component of @p path (no trailing separator). */
static const char *
mut_leaf(const char *path)
{
    const char *leaf = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (velo_file_mut_is_sep(*p) && p[1] != '\0') {
            leaf = p + 1;
        }
    }
    return leaf;
}

/* A leaf that names no entry of its parent to act on. Windows drops a
 * name's trailing dots and spaces, so there "..." or ". ." is its parent. */
static bool
mut_dot_leaf(const char *path)
{
    const char *leaf = mut_leaf(path);
#if defined(_WIN32)
    size_t n = strlen(leaf);
    while (n > 0 && (leaf[n - 1] == '.' || leaf[n - 1] == ' ')) {
        n--;
    }
    return n == 0;
#else
    return strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0;
#endif
}

/* @p path ends in a separator, so it must name a directory. */
bool
velo_file_mut_trailing_sep(const char *path)
{
    size_t n = path != NULL ? strlen(path) : 0;
    return n > 1 && velo_file_mut_is_sep(path[n - 1]);
}

/* Names an atomic write tries for its temporary before it gives up. */
#define MUT_TEMP_TRIES 16u

/* The temporary an atomic write of @p path makes beside it, try @p attempt,
 * into @p out: "<dir>/.<name>.<8 hex digits>.tmp", the name cut to 200
 * bytes so a long leaf still fits a file system's name limit. The digits
 * need not be unpredictable: the create is exclusive, and a taken name
 * tries again. */
static velo_error_code_t
mut_temp_name(const char *path, unsigned attempt, char *out, size_t cap)
{
    const char *name = mut_leaf(path);
    uint64_t r = velo_clock_host_ns() ^ ((uint64_t)(uintptr_t)out << 13) ^
                 ((uint64_t)attempt * UINT64_C(0x9E3779B97F4A7C15));
    int n = snprintf(out, cap, "%.*s.%.200s.%08x.tmp", (int)(name - path), path,
                     name, (unsigned)((r ^ (r >> 32)) & 0xffffffffu));
    return n > 0 && (size_t)n < cap ? VELO_SUCCESS : VELO_ERROR_FILE_OPEN;
}

#if !defined(_WIN32)

#if defined(O_PATH)
#define MUT_DIR_FLAGS (O_PATH | O_DIRECTORY | O_CLOEXEC)
#elif defined(O_SEARCH)
#define MUT_DIR_FLAGS (O_SEARCH | O_DIRECTORY | O_CLOEXEC)
#else
#define MUT_DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_CLOEXEC)
#endif

/* Resolve @p path to the directory a mutation acts in. With no root the
 * base's descriptor and the whole path; under a root the parent opened
 * beneath it and the leaf. */
velo_error_code_t
velo_file_mut_at_open(const velo_file_base_t *base, const char *path,
                      velo_file_mut_at_t *at)
{
    at->fd = -1;
    at->owned = false;
    velo_error_code_t rc =
        velo_file_mut_copy_path(path, at->buf, sizeof at->buf);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    velo_file_root_ensure_configured();
    if (!velo_file_root_active()) {
        at->fd = base != NULL && at->buf[0] != '/' ? base->dirfd : AT_FDCWD;
        at->leaf = at->buf;
        return VELO_SUCCESS;
    }
    if (base != NULL) {
        return VELO_ERROR_INVALID_ARGUMENT; /* sessions define it (file.h) */
    }
    if (at->buf[0] == '/') {
        return VELO_ERROR_FILE_DENIED;
    }
    char *sep = strrchr(at->buf, '/');
    const char *parent = ".";
    if (sep != NULL) {
        *sep = '\0';
        parent = at->buf;
        at->leaf = sep + 1;
    } else {
        at->leaf = at->buf;
    }
    int fd = -1;
    rc = velo_file_root_open(parent, MUT_DIR_FLAGS, 0, false, &fd);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    at->fd = fd;
    at->owned = true;
    return VELO_SUCCESS;
}

void
velo_file_mut_at_close(velo_file_mut_at_t *at)
{
    if (at->owned && at->fd >= 0) {
        (void)close(at->fd);
    }
    at->fd = -1;
    at->owned = false;
}

/* What @p path names into @p kind (VELO_FILE_MUT_DIR or VELO_FILE_MUT_OTHER),
 * following a final link when @p follow: beneath the root through
 * velo_file_meta_rooted, else against the base. VELO_SUCCESS, or the
 * lookup's answer (a refusal is VELO_ERROR_FILE_DENIED). */
velo_error_code_t
velo_file_mut_kind(const velo_file_base_t *base, const char *path, bool follow,
                   int *kind)
{
    if (velo_file_root_active()) {
        if (base != NULL) {
            return VELO_ERROR_INVALID_ARGUMENT;
        }
        velo_file_meta_t meta;
        velo_error_code_t rc =
            velo_file_meta_rooted_in(VELO_FILE_CWD_FD, path, follow, &meta);
        *kind = meta.type == VELO_FILE_TYPE_DIR ? VELO_FILE_MUT_DIR
                                                : VELO_FILE_MUT_OTHER;
        return rc;
    }
    struct stat st;
    int dirfd = base != NULL && path[0] != '/' ? base->dirfd : AT_FDCWD;
    if (fstatat(dirfd, path, &st, follow ? 0 : AT_SYMLINK_NOFOLLOW) != 0) {
        return velo_file_open_error(errno);
    }
    *kind = S_ISDIR(st.st_mode) ? VELO_FILE_MUT_DIR : VELO_FILE_MUT_OTHER;
    return VELO_SUCCESS;
}

static velo_error_code_t
mut_make_one(const velo_file_base_t *base, const char *path, int perm)
{
    if (mut_dot_leaf(path)) {
        return VELO_ERROR_FILE_EXISTS; /* its parent, or the parent's */
    }
    velo_file_mut_at_t at;
    velo_error_code_t rc = velo_file_mut_at_open(base, path, &at);
    if (rc == VELO_SUCCESS && mkdirat(at.fd, at.leaf, (mode_t)perm) != 0) {
        rc = velo_file_open_error(errno);
    }
    velo_file_mut_at_close(&at);
    return rc;
}

static velo_error_code_t
mut_remove_dir_at(const velo_file_base_t *base, const char *path)
{
    velo_file_mut_at_t at;
    velo_error_code_t rc = velo_file_mut_at_open(base, path, &at);
    if (rc == VELO_SUCCESS) {
        if (mut_dot_leaf(at.leaf)) {
            rc = VELO_ERROR_FILE_OPEN;
        } else if (unlinkat(at.fd, at.leaf, AT_REMOVEDIR) != 0) {
            /* POSIX lets rmdir answer EEXIST for a directory with entries. */
            rc = errno == EEXIST ? VELO_ERROR_FILE_NOT_EMPTY
                                 : velo_file_open_error(errno);
        }
    }
    velo_file_mut_at_close(&at);
    return rc;
}

static velo_error_code_t
mut_remove_file(const velo_file_base_t *base, const char *path)
{
    velo_file_mut_at_t at;
    velo_error_code_t rc = velo_file_mut_at_open(base, path, &at);
    if (rc == VELO_SUCCESS) {
        if (mut_dot_leaf(at.leaf)) {
            rc = VELO_ERROR_FILE_OPEN;
        } else if (unlinkat(at.fd, at.leaf, 0) != 0) {
            int err = errno;
            struct stat st;
            /* macOS answers EPERM for a directory, Linux EISDIR. */
            rc = err == EPERM &&
                         fstatat(at.fd, at.leaf, &st, AT_SYMLINK_NOFOLLOW) ==
                             0 &&
                         S_ISDIR(st.st_mode)
                     ? VELO_ERROR_FILE_IS_DIR
                     : velo_file_open_error(err);
        }
    }
    velo_file_mut_at_close(&at);
    return rc;
}

static velo_error_code_t
mut_rename(const velo_file_base_t *base, const char *src, const char *dst,
           bool *at_dst)
{
    bool dst_side = false;
    velo_file_mut_at_t *s = malloc(sizeof *s);
    velo_file_mut_at_t *d = malloc(sizeof *d);
    velo_error_code_t rc = VELO_ERROR_OUT_OF_MEMORY;
    if (s != NULL && d != NULL) {
        s->owned = d->owned = false;
        rc = velo_file_mut_at_open(base, src, s);
        if (rc == VELO_SUCCESS) {
            rc = velo_file_mut_at_open(base, dst, d);
            dst_side = rc != VELO_SUCCESS;
        }
        if (rc == VELO_SUCCESS) {
            if (mut_dot_leaf(s->leaf) || mut_dot_leaf(d->leaf)) {
                rc = VELO_ERROR_FILE_OPEN;
            } else if (renameat(s->fd, s->leaf, d->fd, d->leaf) != 0) {
                int err = errno;
                rc = velo_file_open_error(err); /* EXDEV: OTHER */
                struct stat st;
                /* A missing name with src present is dst's directory. */
                dst_side =
                    (err == ENOENT || err == ENOTDIR) &&
                    fstatat(s->fd, s->leaf, &st, AT_SYMLINK_NOFOLLOW) == 0;
            }
        }
        velo_file_mut_at_close(s);
        velo_file_mut_at_close(d);
    }
    free(s);
    free(d);
    if (at_dst != NULL) {
        *at_dst = dst_side;
    }
    return rc;
}

/* Open @p path for a copy: through the root's chokepoint, or against the
 * base when no root is active. */
static velo_error_code_t
mut_open(const velo_file_base_t *base, const char *path, int flags, int mode,
         bool for_create, int *fd)
{
    velo_file_root_ensure_configured();
    velo_error_code_t rc;
    if (base != NULL && !velo_file_root_active() && path[0] != '/') {
        *fd = openat(base->dirfd, path, flags, (mode_t)mode);
        rc = *fd >= 0 ? VELO_SUCCESS : velo_file_open_error(errno);
    } else if (base != NULL && velo_file_root_active()) {
        return VELO_ERROR_INVALID_ARGUMENT;
    } else {
        rc = velo_file_root_open(path, flags, (mode_t)mode, for_create, fd);
    }
    /* The open never waited (O_NONBLOCK); the copy's reads and writes do. */
    int fl = rc == VELO_SUCCESS ? fcntl(*fd, F_GETFL) : -1;
    if (fl >= 0) {
        (void)fcntl(*fd, F_SETFL, fl & ~O_NONBLOCK);
    }
    return rc;
}

/* O_NONBLOCK: a FIFO never holds the open (a source one is then refused
 * by its type, a destination one with no reader fails); a regular file
 * ignores it. */
#define MUT_COPY_SRC_FLAGS (O_RDONLY | O_NONBLOCK | O_CLOEXEC)
#define MUT_COPY_DST_FLAGS (O_WRONLY | O_CREAT | O_NONBLOCK | O_CLOEXEC)
#define MUT_COPY_DST_MODE 0600

/* @p a and @p b are the same file. */
static bool
mut_same_file(int a, int b)
{
    struct stat sa;
    struct stat sb;
    if (a < 0 || b < 0) {
        return true; /* cannot tell: refuse rather than truncate */
    }
    return fstat(a, &sa) == 0 && fstat(b, &sb) == 0 && sa.st_dev == sb.st_dev &&
           sa.st_ino == sb.st_ino;
}

static velo_error_code_t
mut_truncate(int fd)
{
    return ftruncate(fd, 0) == 0 ? VELO_SUCCESS : velo_file_open_error(errno);
}

static velo_error_code_t
mut_set_perm(int fd, int perm)
{
    if (fd < 0) {
        return VELO_ERROR_FILE_OPEN;
    }
    return fchmod(fd, (mode_t)perm) == 0 ? VELO_SUCCESS
                                         : velo_file_open_error(errno);
}

/* A whole-file write opens as a copy's destination does, O_NONBLOCK
 * included (a FIFO with no reader fails rather than holding the helper). */
#define MUT_WRITE_FLAGS (O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK | O_CLOEXEC)
#define MUT_APPEND_FLAGS                                                       \
    (O_WRONLY | O_CREAT | O_APPEND | O_NONBLOCK | O_CLOEXEC)

/* The mode a whole-file write creates with. */
static int
mut_create_mode(int perm)
{
    return perm & 0777;
}

velo_error_code_t
velo_file_fd_sync(int fd)
{
    return fsync(fd) == 0 || errno == EINVAL ? VELO_SUCCESS
                                             : velo_file_open_error(errno);
}

velo_error_code_t
velo_file_fd_try_lock(int fd, bool shared, bool *busy)
{
    *busy = false;
    int op = (shared ? LOCK_SH : LOCK_EX) | LOCK_NB;
    while (flock(fd, op) != 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            *busy = true;
            return VELO_SUCCESS;
        }
        if (errno != EINTR) {
            return velo_file_open_error(errno);
        }
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_file_fd_unlock(int fd)
{
    while (flock(fd, LOCK_UN) != 0) {
        if (errno != EINTR) {
            return velo_file_open_error(errno);
        }
    }
    return VELO_SUCCESS;
}

/* The atomic write in the directory @p dirfd: what @p leaf names is checked,
 * a temporary made beside it, written, synced and renamed over it. @p tmp
 * holds VELO_FILE_PATH_MAX bytes. */
static velo_error_code_t
mut_write_beside(int dirfd, const char *leaf, char *tmp, const char *bytes,
                 size_t len, int perm)
{
    if (mut_dot_leaf(leaf)) {
        return VELO_ERROR_FILE_IS_DIR;
    }
    struct stat st;
    bool keep = false;
    if (fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (S_ISDIR(st.st_mode)) {
            return VELO_ERROR_FILE_IS_DIR;
        }
        if (S_ISREG(st.st_mode)) {
            perm = (int)(st.st_mode & 0777);
            keep = true;
        } else if (!S_ISLNK(st.st_mode)) {
            return VELO_ERROR_FILE_OPEN; /* a rename would replace a device */
        }
    } else if (errno != ENOENT) {
        return velo_file_open_error(errno);
    }
    int fd = -1;
    for (unsigned i = 0; fd < 0 && i < MUT_TEMP_TRIES; i++) {
        velo_error_code_t nrc = mut_temp_name(leaf, i, tmp, VELO_FILE_PATH_MAX);
        if (nrc != VELO_SUCCESS) {
            return nrc;
        }
        fd = openat(dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                    (mode_t)mut_create_mode(perm));
        if (fd < 0 && errno != EEXIST) {
            return velo_file_open_error(errno);
        }
    }
    if (fd < 0) {
        return VELO_ERROR_FILE_OPEN;
    }
    /* A kept permission is the old file's exactly, past the umask. */
    velo_error_code_t rc = keep ? mut_set_perm(fd, perm) : VELO_SUCCESS;
    if (rc == VELO_SUCCESS && len > 0 &&
        velo_file_fd_write_all(fd, bytes, len) != 0) {
        rc = velo_file_open_error(errno);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_file_fd_sync(fd);
    }
    velo_error_code_t crc = velo_file_fd_close_checked(fd);
    rc = rc != VELO_SUCCESS ? rc : crc;
    if (rc == VELO_SUCCESS && renameat(dirfd, tmp, dirfd, leaf) != 0) {
        rc = velo_file_open_error(errno);
    }
    if (rc != VELO_SUCCESS) {
        (void)unlinkat(dirfd, tmp, 0);
    }
    return rc;
}

static velo_error_code_t
mut_write_atomic(const velo_file_base_t *base, const char *path,
                 const char *bytes, size_t len, int perm)
{
    velo_file_mut_at_t *at = malloc(sizeof *at);
    char *tmp = malloc(VELO_FILE_PATH_MAX);
    velo_error_code_t rc = VELO_ERROR_OUT_OF_MEMORY;
    if (at != NULL && tmp != NULL) {
        rc = velo_file_mut_at_open(base, path, at);
        if (rc == VELO_SUCCESS) {
            rc = mut_write_beside(at->fd, at->leaf, tmp, bytes, len, perm);
        }
        velo_file_mut_at_close(at);
    }
    free(at);
    free(tmp);
    return rc;
}

/* The name a by-name call (chmod, statvfs, realpath) acts on for @p path,
 * into @p out: with no root the path, a relative one joined to the base's
 * text; under a root the path joined to the root's and checked to resolve
 * beneath it (velo_file_root_resolve_path_in: resolve, then use). */
velo_error_code_t
velo_file_mut_path_name(const velo_file_base_t *base, const char *path,
                        char *out, size_t cap)
{
    if (velo_file_root_active()) {
        if (base != NULL) {
            return VELO_ERROR_INVALID_ARGUMENT;
        }
        if (path[0] == '/') {
            return VELO_ERROR_FILE_DENIED;
        }
        return velo_file_root_resolve_path_in(path, false, out, cap);
    }
    if (base != NULL && base->dir == NULL && path[0] != '/') {
        return VELO_ERROR_INVALID_ARGUMENT; /* no text to join to */
    }
    int n = base != NULL && path[0] != '/'
                ? snprintf(out, cap, "%s/%s", base->dir, path)
                : snprintf(out, cap, "%s", path);
    return n > 0 && (size_t)n < cap ? VELO_SUCCESS : VELO_ERROR_FILE_OPEN;
}

#if defined(O_PATH)
/* @p path opened `O_PATH` (no permission on it needed, a final link
 * followed) into @p fd: against the base, or beneath an active root
 * through its chokepoint, so a link leading out is refused. */
velo_error_code_t
velo_file_mut_path_fd(const velo_file_base_t *base, const char *path, int *fd)
{
    *fd = -1;
    if (velo_file_root_active()) {
        if (base != NULL) {
            return VELO_ERROR_INVALID_ARGUMENT;
        }
        if (path[0] == '/') {
            return VELO_ERROR_FILE_DENIED; /* the devices too */
        }
        return velo_file_root_open(path, O_PATH | O_CLOEXEC, 0, false, fd);
    }
    int dirfd = base != NULL && path[0] != '/' ? base->dirfd : AT_FDCWD;
    *fd = openat(dirfd, path, O_PATH | O_CLOEXEC);
    return *fd >= 0 ? VELO_SUCCESS : velo_file_open_error(errno);
}
#endif

#else /* _WIN32 */

/* The IoError code for a Win32 call's failure @p err. */
velo_error_code_t
velo_file_mut_win_error(DWORD err)
{
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
        return VELO_ERROR_FILE_NOT_FOUND;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:
        return VELO_ERROR_FILE_PERMISSION;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
        return VELO_ERROR_FILE_EXISTS;
    case ERROR_DIRECTORY:
        return VELO_ERROR_FILE_NOT_DIR;
    case ERROR_DIR_NOT_EMPTY:
        return VELO_ERROR_FILE_NOT_EMPTY;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return VELO_ERROR_FILE_NO_SPACE;
    default:
        return VELO_ERROR_FILE_OPEN; /* ERROR_NOT_SAME_DEVICE among them */
    }
}

/* A Win32 call's NOT_FOUND made POSIX's answer: NOT_DIR when the nearest
 * ancestor of @p target that exists is not a directory. */
static velo_error_code_t
mut_win_missing(const char *target)
{
    char up[VELO_FILE_PATH_MAX];
    size_t n = strlen(target);
    if (n >= sizeof up) {
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    memcpy(up, target, n + 1);
    while (n > 0) {
        while (n > 0 && !velo_file_mut_is_sep(up[n - 1])) {
            n--;
        }
        while (n > 0 && velo_file_mut_is_sep(up[n - 1])) {
            n--;
        }
        if (n == 0) {
            break;
        }
        up[n] = '\0';
        DWORD attrs = GetFileAttributesA(up);
        if (attrs != INVALID_FILE_ATTRIBUTES) {
            return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0
                       ? VELO_ERROR_FILE_NOT_FOUND
                       : VELO_ERROR_FILE_NOT_DIR;
        }
    }
    return VELO_ERROR_FILE_NOT_FOUND;
}

/* The IoError code for the last Win32 call's failure on @p target. */
velo_error_code_t
velo_file_mut_win_failed(const char *target)
{
    velo_error_code_t rc = velo_file_mut_win_error(GetLastError());
    return rc == VELO_ERROR_FILE_NOT_FOUND ? mut_win_missing(target) : rc;
}

/* @p path's target (velo_file_win_target) into @p out, its separators
 * trimmed first. */
velo_error_code_t
velo_file_mut_win_path(const velo_file_base_t *base, const char *path,
                       char *out, size_t cap)
{
    char buf[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_copy_path(path, buf, sizeof buf);
    return rc != VELO_SUCCESS ? rc : velo_file_win_target(base, buf, out, cap);
}

velo_error_code_t
velo_file_mut_kind(const velo_file_base_t *base, const char *path, bool follow,
                   int *kind)
{
    char target[VELO_FILE_PATH_MAX];
    if (velo_file_root_active()) {
        if (base != NULL) {
            return VELO_ERROR_INVALID_ARGUMENT;
        }
        velo_file_meta_t meta;
        velo_error_code_t rc =
            velo_file_meta_rooted_in(VELO_FILE_CWD_FD, path, follow, &meta);
        *kind = meta.type == VELO_FILE_TYPE_DIR ? VELO_FILE_MUT_DIR
                                                : VELO_FILE_MUT_OTHER;
        return rc;
    }
    velo_error_code_t rc =
        velo_file_mut_win_path(base, path, target, sizeof target);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    DWORD attrs = GetFileAttributesA(target);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return velo_file_mut_win_failed(target);
    }
    bool link = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    *kind = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 && (follow || !link)
                ? VELO_FILE_MUT_DIR
                : VELO_FILE_MUT_OTHER;
    return VELO_SUCCESS;
}

static velo_error_code_t
mut_make_one(const velo_file_base_t *base, const char *path, int perm)
{
    (void)perm; /* a Windows directory has no permission bits */
    if (mut_dot_leaf(path)) {
        return VELO_ERROR_FILE_EXISTS;
    }
    char target[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_mut_win_path(base, path, target, sizeof target);
    if (rc == VELO_SUCCESS && !CreateDirectoryA(target, NULL)) {
        rc = velo_file_mut_win_failed(target);
    }
    return rc;
}

static velo_error_code_t
mut_remove_dir_at(const velo_file_base_t *base, const char *path)
{
    char target[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_mut_win_path(base, path, target, sizeof target);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (mut_dot_leaf(target)) {
        return VELO_ERROR_FILE_OPEN;
    }
    DWORD attrs = GetFileAttributesA(target);
    if (attrs != INVALID_FILE_ATTRIBUTES &&
        ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
         (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)) {
        return VELO_ERROR_FILE_NOT_DIR; /* a file, or a link (POSIX's too) */
    }
    return RemoveDirectoryA(target) ? VELO_SUCCESS
                                    : velo_file_mut_win_failed(target);
}

static velo_error_code_t
mut_remove_file(const velo_file_base_t *base, const char *path)
{
    char target[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_mut_win_path(base, path, target, sizeof target);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (mut_dot_leaf(target)) {
        return VELO_ERROR_FILE_OPEN;
    }
    DWORD attrs = GetFileAttributesA(target);
    if (attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        return VELO_ERROR_FILE_IS_DIR;
    }
    /* A directory link is removed as the directory entry it is. */
    BOOL ok = attrs != INVALID_FILE_ATTRIBUTES &&
                      (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0
                  ? RemoveDirectoryA(target)
                  : DeleteFileA(target);
    return ok ? VELO_SUCCESS : velo_file_mut_win_failed(target);
}

static velo_error_code_t
mut_rename(const velo_file_base_t *base, const char *src, const char *dst,
           bool *at_dst)
{
    bool dst_side = false;
    char *s = malloc(VELO_FILE_PATH_MAX);
    char *d = malloc(VELO_FILE_PATH_MAX);
    velo_error_code_t rc = VELO_ERROR_OUT_OF_MEMORY;
    if (s != NULL && d != NULL) {
        rc = velo_file_mut_win_path(base, src, s, VELO_FILE_PATH_MAX);
        if (rc == VELO_SUCCESS) {
            rc = velo_file_mut_win_path(base, dst, d, VELO_FILE_PATH_MAX);
            dst_side = rc != VELO_SUCCESS;
        }
        if (rc == VELO_SUCCESS) {
            if (mut_dot_leaf(s) || mut_dot_leaf(d)) {
                rc = VELO_ERROR_FILE_OPEN;
            } else if (!MoveFileExA(s, d, MOVEFILE_REPLACE_EXISTING)) {
                rc = velo_file_mut_win_error(GetLastError());
                dst_side = rc == VELO_ERROR_FILE_NOT_FOUND &&
                           GetFileAttributesA(s) != INVALID_FILE_ATTRIBUTES;
                if (rc == VELO_ERROR_FILE_NOT_FOUND) {
                    rc = mut_win_missing(dst_side ? d : s);
                }
            }
        }
    }
    free(s);
    free(d);
    if (at_dst != NULL) {
        *at_dst = dst_side;
    }
    return rc;
}

static velo_error_code_t
mut_open(const velo_file_base_t *base, const char *path, int flags, int mode,
         bool for_create, int *fd)
{
    velo_file_root_ensure_configured();
    if (base != NULL && velo_file_root_active()) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (base == NULL) {
        if (velo_file_root_active()) {
            /* The parent's reparse points resolved and checked, as for every
             * mutation; the open then makes its own check. */
            char target[VELO_FILE_PATH_MAX];
            velo_error_code_t rc =
                velo_file_win_target(NULL, path, target, sizeof target);
            if (rc != VELO_SUCCESS) {
                return rc;
            }
        }
        return velo_file_root_open(path, flags, mode, for_create, fd);
    }
    char target[VELO_FILE_PATH_MAX];
    velo_error_code_t rc =
        velo_file_win_target(base, path, target, sizeof target);
    return rc != VELO_SUCCESS
               ? rc
               : velo_file_root_open(target, flags, mode, for_create, fd);
}

#define MUT_COPY_SRC_FLAGS (_O_RDONLY | _O_BINARY | _O_NOINHERIT)
#define MUT_COPY_DST_FLAGS (_O_WRONLY | _O_CREAT | _O_BINARY | _O_NOINHERIT)
#define MUT_COPY_DST_MODE (_S_IREAD | _S_IWRITE)

static bool
mut_same_file(int a, int b)
{
    BY_HANDLE_FILE_INFORMATION ia;
    BY_HANDLE_FILE_INFORMATION ib;
    HANDLE ha = (HANDLE)_get_osfhandle(a);
    HANDLE hb = (HANDLE)_get_osfhandle(b);
    if (!GetFileInformationByHandle(ha, &ia) ||
        !GetFileInformationByHandle(hb, &ib)) {
        return true; /* cannot tell: refuse rather than truncate */
    }
    return ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
           ia.nFileIndexHigh == ib.nFileIndexHigh &&
           ia.nFileIndexLow == ib.nFileIndexLow;
}

static velo_error_code_t
mut_truncate(int fd)
{
    return _chsize_s(fd, 0) == 0 ? VELO_SUCCESS : velo_file_open_error(errno);
}

/* Windows keeps only the read-only attribute of a permission. */
static velo_error_code_t
mut_set_perm(int fd, int perm)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    FILE_BASIC_INFO info;
    if (!GetFileInformationByHandleEx(h, FileBasicInfo, &info, sizeof info)) {
        return velo_file_mut_win_error(GetLastError());
    }
    DWORD attrs = info.FileAttributes;
    attrs = (perm & 0200) != 0 ? attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY
                               : attrs | FILE_ATTRIBUTE_READONLY;
    if (attrs == info.FileAttributes) {
        return VELO_SUCCESS;
    }
    info.FileAttributes = attrs != 0 ? attrs : FILE_ATTRIBUTE_NORMAL;
    /* 0 leaves a time as it is; the queried ones would pin it. */
    info.CreationTime.QuadPart = 0;
    info.LastAccessTime.QuadPart = 0;
    info.LastWriteTime.QuadPart = 0;
    info.ChangeTime.QuadPart = 0;
    return SetFileInformationByHandle(h, FileBasicInfo, &info, sizeof info)
               ? VELO_SUCCESS
               : velo_file_mut_win_error(GetLastError());
}

#define MUT_WRITE_FLAGS                                                        \
    (_O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY | _O_NOINHERIT)
#define MUT_APPEND_FLAGS                                                       \
    (_O_WRONLY | _O_CREAT | _O_APPEND | _O_BINARY | _O_NOINHERIT)

/* The CRT mode a whole-file write creates with: only the owner-write bit
 * counts. */
static int
mut_create_mode(int perm)
{
    return (perm & 0200) != 0 ? (_S_IREAD | _S_IWRITE) : _S_IREAD;
}

velo_error_code_t
velo_file_fd_sync(int fd)
{
    return _commit(fd) == 0 ? VELO_SUCCESS : velo_file_open_error(errno);
}

/* The one byte every velo lock covers: 2^63-1, past any data, so the
 * mandatory LockFileEx range blocks no read or write. */
static void
mut_lock_byte(OVERLAPPED *ov)
{
    memset(ov, 0, sizeof *ov);
    ov->Offset = 0xFFFFFFFFu;
    ov->OffsetHigh = 0x7FFFFFFFu;
}

velo_error_code_t
velo_file_fd_try_lock(int fd, bool shared, bool *busy)
{
    *busy = false;
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        return VELO_ERROR_FILE_OPEN;
    }
    OVERLAPPED ov;
    mut_lock_byte(&ov);
    DWORD flags =
        LOCKFILE_FAIL_IMMEDIATELY | (shared ? 0 : LOCKFILE_EXCLUSIVE_LOCK);
    if (LockFileEx(h, flags, 0, 1, 0, &ov)) {
        return VELO_SUCCESS;
    }
    DWORD err = GetLastError();
    if (err == ERROR_LOCK_VIOLATION || err == ERROR_IO_PENDING) {
        *busy = true;
        return VELO_SUCCESS;
    }
    return velo_file_mut_win_error(err);
}

velo_error_code_t
velo_file_fd_unlock(int fd)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        return VELO_ERROR_FILE_OPEN;
    }
    OVERLAPPED ov;
    mut_lock_byte(&ov);
    if (UnlockFileEx(h, 0, 1, 0, &ov)) {
        return VELO_SUCCESS;
    }
    DWORD err = GetLastError();
    /* None held: Windows says NOT_LOCKED, wine LOCK_VIOLATION. */
    return err == ERROR_NOT_LOCKED || err == ERROR_LOCK_VIOLATION
               ? VELO_SUCCESS
               : velo_file_mut_win_error(err);
}

/* The atomic write of the checked path @p target: what it names is
 * checked, a temporary made beside it, written, synced and moved over it.
 * @p tmp holds VELO_FILE_PATH_MAX bytes. The read-only attribute is set
 * after the move: a read-only temporary could not be removed on a failure.
 */
static velo_error_code_t
mut_write_beside(const char *target, char *tmp, const char *bytes, size_t len,
                 int perm)
{
    if (mut_dot_leaf(target)) {
        return VELO_ERROR_FILE_IS_DIR;
    }
    bool read_only = (perm & 0200) == 0;
    DWORD attrs = GetFileAttributesA(target);
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        bool link = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 && !link) {
            return VELO_ERROR_FILE_IS_DIR;
        }
        if (!link) {
            read_only = (attrs & FILE_ATTRIBUTE_READONLY) != 0;
        }
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        return velo_file_mut_win_failed(target);
    }
    int fd = -1;
    for (unsigned i = 0; fd < 0 && i < MUT_TEMP_TRIES; i++) {
        velo_error_code_t nrc =
            mut_temp_name(target, i, tmp, VELO_FILE_PATH_MAX);
        if (nrc != VELO_SUCCESS) {
            return nrc;
        }
        fd = _open(tmp,
                   _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT,
                   _S_IREAD | _S_IWRITE);
        if (fd < 0 && errno != EEXIST) {
            return velo_file_open_error(errno);
        }
    }
    if (fd < 0) {
        return VELO_ERROR_FILE_OPEN;
    }
    velo_error_code_t rc = VELO_SUCCESS;
    if (len > 0 && velo_file_fd_write_all(fd, bytes, len) != 0) {
        rc = velo_file_open_error(errno);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_file_fd_sync(fd);
    }
    velo_error_code_t crc = velo_file_fd_close_checked(fd);
    rc = rc != VELO_SUCCESS ? rc : crc;
    if (rc == VELO_SUCCESS &&
        !MoveFileExA(tmp, target,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        rc = velo_file_mut_win_error(GetLastError());
    }
    if (rc != VELO_SUCCESS) {
        (void)DeleteFileA(tmp);
        return rc;
    }
    DWORD now = read_only ? GetFileAttributesA(target) : 0;
    if (read_only && now != INVALID_FILE_ATTRIBUTES &&
        !SetFileAttributesA(target, now | FILE_ATTRIBUTE_READONLY)) {
        rc = velo_file_mut_win_error(GetLastError());
    }
    return rc;
}

static velo_error_code_t
mut_write_atomic(const velo_file_base_t *base, const char *path,
                 const char *bytes, size_t len, int perm)
{
    char *target = malloc(VELO_FILE_PATH_MAX);
    char *tmp = malloc(VELO_FILE_PATH_MAX);
    velo_error_code_t rc = VELO_ERROR_OUT_OF_MEMORY;
    if (target != NULL && tmp != NULL) {
        rc = velo_file_mut_win_path(base, path, target, VELO_FILE_PATH_MAX);
        if (rc == VELO_SUCCESS) {
            rc = mut_write_beside(target, tmp, bytes, len, perm);
        }
    }
    free(target);
    free(tmp);
    return rc;
}

/* Under a root, what @p path names (a reparse point at the leaf followed
 * only when @p follow, which the root refuses) must lie beneath it, as the
 * root's stat asks: the parent check alone passes a `..` leaf, which names
 * the root's own parent. A missing name is left to the call, which tells
 * NOT_DIR from NOT_FOUND; a base is left to velo_file_win_target. */
velo_error_code_t
velo_file_mut_win_in_root(const velo_file_base_t *base, const char *path,
                          bool follow)
{
    if (base != NULL || !velo_file_root_active()) {
        return VELO_SUCCESS;
    }
    velo_file_meta_t meta;
    velo_error_code_t rc =
        velo_file_meta_rooted_in(VELO_FILE_CWD_FD, path, follow, &meta);
    return rc == VELO_ERROR_FILE_NOT_FOUND ? VELO_SUCCESS : rc;
}

#endif /* _WIN32 */

/* The answer for a file operation on @p path, which ends in a separator and
 * so never names a file: IS_DIR for a directory, NOT_DIR for anything else,
 * or the lookup's own. */
static velo_error_code_t
mut_sep_answer(const velo_file_base_t *base, const char *path)
{
    char buf[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_copy_path(path, buf, sizeof buf);
    int kind = VELO_FILE_MUT_OTHER;
    if (rc == VELO_SUCCESS) {
        rc = velo_file_mut_kind(base, buf, true, &kind);
    }
    return rc != VELO_SUCCESS          ? rc
           : kind == VELO_FILE_MUT_DIR ? VELO_ERROR_FILE_IS_DIR
                                       : VELO_ERROR_FILE_NOT_DIR;
}

static velo_error_code_t
mut_remove_file_at(const velo_file_base_t *base, const char *path)
{
    if (velo_file_mut_trailing_sep(path)) {
        return mut_sep_answer(base, path);
    }
    return mut_remove_file(base, path);
}

static velo_error_code_t
mut_rename_at(const velo_file_base_t *base, const char *src, const char *dst,
              bool *at_dst)
{
    char buf[VELO_FILE_PATH_MAX];
    if (velo_file_mut_trailing_sep(src) &&
        velo_file_mut_copy_path(src, buf, sizeof buf) == VELO_SUCCESS) {
        int kind = VELO_FILE_MUT_OTHER;
        velo_error_code_t rc = velo_file_mut_kind(base, buf, false, &kind);
        if (rc != VELO_SUCCESS || kind != VELO_FILE_MUT_DIR) {
            if (at_dst != NULL) {
                *at_dst = false;
            }
            return rc != VELO_SUCCESS ? rc : VELO_ERROR_FILE_NOT_DIR;
        }
    }
    return mut_rename(base, src, dst, at_dst);
}

static velo_error_code_t
mut_make_dir_at(const velo_file_base_t *base, const char *path, bool parents,
                int perm)
{
    char buf[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_copy_path(path, buf, sizeof buf);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    velo_file_root_ensure_configured();
    if (!parents) {
        return mut_make_one(base, buf, perm);
    }
    /* Walk back from the whole path while an ancestor is missing, cutting
     * at a separator, then forward making each one. `n` is the whole
     * length, `cut` where buf ends now; a cut separator run is NULs. */
    char whole[VELO_FILE_PATH_MAX];
    size_t n = strlen(buf);
    memcpy(whole, buf, n + 1);
    size_t cut = n;
    bool advanced = false; /* a shorter prefix was made or found a directory */
    for (;;) {
        rc = mut_make_one(base, buf, perm);
        int kind = VELO_FILE_MUT_OTHER;
        if (rc == VELO_ERROR_FILE_EXISTS &&
            velo_file_mut_kind(base, buf, true, &kind) == VELO_SUCCESS &&
            kind == VELO_FILE_MUT_DIR) {
            rc = VELO_SUCCESS;
        } else if (rc == VELO_ERROR_FILE_EXISTS && cut < n &&
                   mut_dot_leaf(buf)) {
            rc = VELO_ERROR_FILE_NOT_FOUND; /* "a/.." with a missing: make a */
        }
        if (rc == VELO_SUCCESS) {
            if (cut == n) {
                return VELO_SUCCESS;
            }
            while (cut < n && buf[cut] == '\0') {
                buf[cut] = whole[cut];
                cut++;
            }
            while (cut < n && buf[cut] != '\0') {
                cut++;
            }
            advanced = true;
            continue;
        }
        /* NOT_FOUND right after the parent was made or seen to exist is not
         * a missing ancestor (a name the host cannot make, such as a path
         * past MAX_PATH on Windows): walking back would only make the same
         * parent again and retry this name forever. */
        if (rc != VELO_ERROR_FILE_NOT_FOUND || advanced) {
            return rc;
        }
        size_t sep = cut;
        while (sep > 0 && !velo_file_mut_is_sep(buf[sep - 1])) {
            sep--;
        }
        size_t start = sep;
        while (start > 0 && velo_file_mut_is_sep(buf[start - 1])) {
            start--;
        }
        if (start == 0) {
            return rc; /* no ancestor left to make */
        }
        memset(buf + start, '\0', sep - start);
        cut = start;
    }
}

static velo_error_code_t
mut_copy_file_at(const velo_file_base_t *base, const char *src, const char *dst,
                 bool *at_dst)
{
    bool dst_side = false;
    if (at_dst != NULL) {
        *at_dst = false;
    }
    if (src == NULL || dst == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (src[0] == '\0' || dst[0] == '\0') {
        if (at_dst != NULL) {
            *at_dst = src[0] != '\0';
        }
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    int in = -1;
    int out = -1;
    char *chunk = NULL;
    velo_file_meta_t meta;
    velo_error_code_t rc =
        mut_open(base, src, MUT_COPY_SRC_FLAGS, 0, false, &in);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_fd_meta(in, &meta);
    }
    if (rc == VELO_SUCCESS && meta.type != VELO_FILE_TYPE_FILE) {
        rc = meta.type == VELO_FILE_TYPE_DIR ? VELO_ERROR_FILE_IS_DIR
                                             : VELO_ERROR_FILE_OPEN;
    }
    if (rc == VELO_SUCCESS) {
        dst_side = true;
        rc = mut_open(base, dst, MUT_COPY_DST_FLAGS, MUT_COPY_DST_MODE, true,
                      &out);
    }
    if (rc == VELO_SUCCESS && mut_same_file(in, out)) {
        rc = VELO_ERROR_FILE_OPEN; /* truncating it would lose the bytes */
    }
    if (rc == VELO_SUCCESS && velo_file_fd_is_regular(out)) {
        rc = mut_truncate(out);
    }
    if (rc == VELO_SUCCESS) {
        chunk = malloc(MUT_COPY_CHUNK);
        rc = chunk != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
    }
    while (rc == VELO_SUCCESS) {
        long got = velo_file_fd_read(in, chunk, MUT_COPY_CHUNK);
        if (got == 0) {
            break;
        }
        if (got < 0) {
            dst_side = false;
            rc = velo_file_open_error(errno);
        } else if (velo_file_fd_write_all(out, chunk, (size_t)got) != 0) {
            rc = velo_file_open_error(errno);
        }
    }
    free(chunk);
    if (rc == VELO_SUCCESS && velo_file_fd_is_regular(out)) {
        rc = mut_set_perm(out, meta.perm & 0777);
    }
    if (out >= 0) {
        velo_error_code_t crc = velo_file_fd_close_checked(out);
        rc = rc != VELO_SUCCESS ? rc : crc;
    }
    velo_file_fd_close(in);
    if (at_dst != NULL) {
        *at_dst = rc != VELO_SUCCESS && dst_side;
    }
    return rc;
}

/* A whole-file write in place: opened (created with @p perm) and written.
 * A directory the open refuses as PERMISSION (Windows) is IS_DIR. */
static velo_error_code_t
mut_write_through(const velo_file_base_t *base, const char *path,
                  const char *bytes, size_t len, int perm, bool append)
{
    int fd = -1;
    velo_error_code_t rc =
        mut_open(base, path, append ? MUT_APPEND_FLAGS : MUT_WRITE_FLAGS,
                 mut_create_mode(perm), true, &fd);
    if (rc != VELO_SUCCESS) {
        int kind = VELO_FILE_MUT_OTHER;
        if (rc == VELO_ERROR_FILE_PERMISSION &&
            velo_file_mut_kind(base, path, true, &kind) == VELO_SUCCESS &&
            kind == VELO_FILE_MUT_DIR) {
            rc = VELO_ERROR_FILE_IS_DIR;
        }
        return rc;
    }
    if (len > 0 && velo_file_fd_write_all(fd, bytes, len) != 0) {
        rc = velo_file_open_error(errno);
    }
    velo_error_code_t crc = velo_file_fd_close_checked(fd);
    return rc != VELO_SUCCESS ? rc : crc;
}

/* The checks every whole-file write makes first: VELO_SUCCESS to go on, or
 * the answer. */
static velo_error_code_t
mut_write_check(const velo_file_base_t *base, const char *path,
                const void *bytes, size_t len)
{
    if (path == NULL || (bytes == NULL && len > 0)) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (path[0] == '\0') {
        return VELO_ERROR_FILE_NOT_FOUND;
    }
    velo_file_root_ensure_configured();
    return velo_file_mut_trailing_sep(path) ? mut_sep_answer(base, path)
                                            : VELO_SUCCESS;
}

static velo_error_code_t
mut_write_file_at(const velo_file_base_t *base, const char *path,
                  const void *bytes, size_t len, int perm, bool atomic)
{
    velo_error_code_t rc = mut_write_check(base, path, bytes, len);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    perm &= 0777;
    return atomic ? mut_write_atomic(base, path, bytes, len, perm)
                  : mut_write_through(base, path, bytes, len, perm, false);
}

static velo_error_code_t
mut_append_file_at(const velo_file_base_t *base, const char *path,
                   const void *bytes, size_t len)
{
    velo_error_code_t rc = mut_write_check(base, path, bytes, len);
    return rc != VELO_SUCCESS
               ? rc
               : mut_write_through(base, path, bytes, len, 0644, true);
}

/* ---- the tree walks: fs.walk and fs.remove_tree -------------------------
 *
 * One iterative engine, a stack of directory frames, each holding its
 * listing sorted by name bytes and the next entry to visit, so the order is
 * pre-order and the same on every platform, and a deep tree costs heap, not
 * the helper's stack. Only an entry whose OWN type is a directory is
 * entered: a link is listed or removed as itself, never followed. POSIX
 * enters each directory with `openat(O_NOFOLLOW)` beneath its parent's
 * descriptor (tree_run_fds), so a directory swapped for a link mid-walk is
 * not followed; Windows and a World's overlay walk by path (tree_run_paths),
 * each call checked as every other one is. */

/* One directory of a walk: its listing, the next entry, the path's length
 * at it, and (the descriptor engine) the directory itself. */
typedef struct {
    velo_dir_listing_t list;
    size_t next;
    size_t plen;
    int fd;
} tree_frame_t;

typedef struct {
    tree_frame_t *f;
    size_t n;
    size_t cap;
    char *path; /* the current entry's path, NUL-terminated */
    size_t len;
    size_t pcap;
    size_t rel;              /* where the name relative to the top starts */
    velo_dir_listing_t *out; /* walk: the answer; NULL: a removal */
    size_t out_cap;
    velo_file_stop_fn stop;
    void *stop_arg;
} tree_t;

static int
tree_entry_cmp(const void *a, const void *b)
{
    const velo_dir_entry_t *x = a;
    const velo_dir_entry_t *y = b;
    return strcmp(x->name, y->name);
}

/* The path cut to @p at bytes, then "/" (unless at the top of a by-name
 * walk, or after a root's own separator) and @p name appended. */
static velo_error_code_t
tree_path_set(tree_t *t, size_t at, const char *name)
{
    size_t n = strlen(name);
    size_t sep = at > 0 && !velo_file_mut_is_sep(t->path[at - 1]) ? 1 : 0;
    size_t need = at + sep + n + 1;
    if (need > t->pcap) {
        size_t cap = t->pcap > 0 ? t->pcap : 256;
        while (cap < need) {
            cap *= 2;
        }
        char *grown = realloc(t->path, cap);
        if (grown == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        t->path = grown;
        t->pcap = cap;
    }
    if (sep > 0) {
        t->path[at] = '/';
    }
    memcpy(t->path + at + sep, name, n + 1);
    t->len = at + sep + n;
    return VELO_SUCCESS;
}

/* A walk's answer gains the current entry, named relative to the top. */
static velo_error_code_t
tree_emit(tree_t *t, velo_file_type_t type)
{
    velo_dir_listing_t *out = t->out;
    if (out->count == t->out_cap) {
        size_t cap = t->out_cap > 0 ? t->out_cap * 2 : 64;
        velo_dir_entry_t *grown = realloc(out->entries, cap * sizeof *grown);
        if (grown == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        out->entries = grown;
        t->out_cap = cap;
    }
    size_t n = t->len - t->rel;
    char *name = malloc(n + 1);
    if (name == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    memcpy(name, t->path + t->rel, n + 1);
    velo_dir_entry_t *e = &out->entries[out->count++];
    e->name = name;
    e->type = type;
    e->is_dir = type == VELO_FILE_TYPE_DIR;
    return VELO_SUCCESS;
}

/* Pushes the directory @p list (taken) at the current path, entered
 * through @p fd (taken; -1 for none). */
static velo_error_code_t
tree_push(tree_t *t, velo_dir_listing_t *list, int fd)
{
    if (t->n == t->cap) {
        size_t cap = t->cap > 0 ? t->cap * 2 : 16;
        tree_frame_t *grown = realloc(t->f, cap * sizeof *grown);
        if (grown == NULL) {
            velo_file_dir_listing_free(list);
#if !defined(_WIN32)
            if (fd >= 0) {
                (void)close(fd);
            }
#endif
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        t->f = grown;
        t->cap = cap;
    }
    if (list->count > 1) {
        qsort(list->entries, list->count, sizeof *list->entries,
              tree_entry_cmp);
    }
    tree_frame_t *f = &t->f[t->n++];
    f->list = *list;
    f->next = 0;
    f->plen = t->len;
    f->fd = fd;
    list->entries = NULL;
    list->count = 0;
    return VELO_SUCCESS;
}

/* Pops the top frame, the path cut back to its directory. */
static void
tree_pop(tree_t *t)
{
    tree_frame_t *f = &t->f[--t->n];
    velo_file_dir_listing_free(&f->list);
#if !defined(_WIN32)
    if (f->fd >= 0) {
        (void)close(f->fd);
    }
#endif
    t->len = f->plen;
    if (t->path != NULL) {
        t->path[t->len] = '\0';
    }
}

static void
tree_fini(tree_t *t)
{
    while (t->n > 0) {
        tree_pop(t);
    }
    free(t->f);
    free(t->path);
}

/* The walk was abandoned: its answer is read by nobody. */
static bool
tree_stopped(const tree_t *t)
{
    return t->stop != NULL && t->stop(t->stop_arg);
}

/* What a by-path walk calls: list a directory (@p below: one beneath the
 * top, which must not have become a link since its parent was listed:
 * VELO_ERROR_FILE_NOT_DIR then), remove an entry (@p dir: an empty
 * directory, else a file or a link itself). */
typedef struct {
    velo_error_code_t (*list)(void *arg, const char *path, bool below,
                              velo_dir_listing_t *out);
    velo_error_code_t (*remove)(void *arg, const char *path, bool dir);
    void *arg;
} tree_ops_t;

/* Walks, or removes, the directory @p top by path. */
static velo_error_code_t
tree_run_paths(const tree_ops_t *ops, const char *top, tree_t *t)
{
    velo_error_code_t rc = tree_path_set(t, 0, top);
    t->rel = t->len > 0 && velo_file_mut_is_sep(t->path[t->len - 1])
                 ? t->len
                 : t->len + 1;
    velo_dir_listing_t list = {NULL, 0};
    if (rc == VELO_SUCCESS) {
        rc = ops->list(ops->arg, t->path, false, &list);
    }
    if (rc == VELO_SUCCESS) {
        rc = tree_push(t, &list, -1);
    }
    while (rc == VELO_SUCCESS && t->n > 0) {
        tree_frame_t *top_f = &t->f[t->n - 1];
        if (tree_stopped(t)) {
            rc = VELO_ERROR_FILE_OPEN;
            break;
        }
        if (top_f->next == top_f->list.count) {
            tree_pop(t);
            if (t->out == NULL) {
                rc = ops->remove(ops->arg, t->path, true);
            }
            continue;
        }
        const velo_dir_entry_t *e = &top_f->list.entries[top_f->next++];
        rc = tree_path_set(t, top_f->plen, e->name);
        if (rc == VELO_SUCCESS && t->out != NULL) {
            rc = tree_emit(t, e->type);
        }
        if (rc != VELO_SUCCESS) {
            break;
        }
        if (e->type == VELO_FILE_TYPE_DIR) {
            rc = ops->list(ops->arg, t->path, true, &list);
            if (rc == VELO_SUCCESS) {
                rc = tree_push(t, &list, -1);
            } else if (t->out == NULL && rc == VELO_ERROR_FILE_NOT_FOUND) {
                rc = VELO_SUCCESS; /* already gone */
            } else if (t->out == NULL && rc == VELO_ERROR_FILE_NOT_DIR) {
                /* Swapped for a link or a file since the listing: removed
                 * as what it is now, never entered. */
                rc = ops->remove(ops->arg, t->path, false);
            }
        } else if (t->out == NULL) {
            rc = ops->remove(ops->arg, t->path, false);
        }
    }
    return rc;
}

/* A World's overlay: every call through it. */
static velo_error_code_t
tree_world_list(void *arg, const char *path, bool below,
                velo_dir_listing_t *out)
{
    (void)below; /* the overlay's own rows: nothing to swap beneath it */
    return velo_world_fs_readdir(arg, NULL, path, out);
}

static velo_error_code_t
tree_world_remove(void *arg, const char *path, bool dir)
{
    velo_error_code_t rc = dir ? velo_world_fs_remove_dir(arg, NULL, path)
                               : velo_world_fs_remove_file(arg, NULL, path);
    return rc == VELO_ERROR_FILE_NOT_FOUND ? VELO_SUCCESS : rc;
}

/* A file system's root names no tree to remove. */
static bool
tree_is_fs_root(const char *path)
{
    size_t n = strlen(path);
    while (n > 0 && velo_file_mut_is_sep(path[n - 1])) {
        n--;
    }
    size_t root = velo_path_root_prefix_len(path);
    return root > 0 && n <= root;
}

#if !defined(_WIN32)

/* Lists the directory @p fd, which stays open: through a duplicate, which
 * the listing consumes. */
static velo_error_code_t
tree_list_fd(int fd, velo_dir_listing_t *out)
{
    int dup_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (dup_fd < 0) {
        out->entries = NULL;
        out->count = 0;
        return velo_file_open_error(errno);
    }
    return velo_file_readdir_fd(dup_fd, out);
}

/* Enters @p name beneath the directory @p dirfd without following a link:
 * the descriptor into @p *fd, or the open's errno (ELOOP or ENOTDIR for a
 * link or a file swapped in after the listing). */
static int
tree_enter(int dirfd, const char *name, int *fd)
{
    *fd = openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    return *fd >= 0 ? 0 : errno;
}

/* Walks, or removes, the directory open at @p fd (taken), which is @p leaf
 * beneath @p parent_fd (a removal removes it there last). */
static velo_error_code_t
tree_run_fds(int fd, int parent_fd, const char *leaf, tree_t *t)
{
    velo_dir_listing_t list = {NULL, 0};
    t->rel = 0;
    t->len = 0;
    velo_error_code_t rc = tree_list_fd(fd, &list);
    if (rc == VELO_SUCCESS) {
        rc = tree_push(t, &list, fd);
    } else {
        (void)close(fd);
    }
    while (rc == VELO_SUCCESS && t->n > 0) {
        tree_frame_t *top_f = &t->f[t->n - 1];
        if (tree_stopped(t)) {
            rc = VELO_ERROR_FILE_OPEN;
            break;
        }
        if (top_f->next == top_f->list.count) {
            tree_frame_t *up = t->n > 1 ? &t->f[t->n - 2] : NULL;
            int at = up != NULL ? up->fd : parent_fd;
            const char *name =
                up != NULL ? up->list.entries[up->next - 1].name : leaf;
            int done = 0;
            if (t->out == NULL && name != NULL) {
                /* The directory's own descriptor closes first. */
                (void)close(top_f->fd);
                top_f->fd = -1;
                done = unlinkat(at, name, AT_REMOVEDIR) == 0 ? 0 : errno;
            }
            tree_pop(t);
            if (done != 0 && done != ENOENT) {
                rc = done == EEXIST ? VELO_ERROR_FILE_NOT_EMPTY
                                    : velo_file_open_error(done);
            }
            continue;
        }
        const velo_dir_entry_t *e = &top_f->list.entries[top_f->next++];
        rc = tree_path_set(t, top_f->plen, e->name);
        if (rc == VELO_SUCCESS && t->out != NULL) {
            rc = tree_emit(t, e->type);
        }
        if (rc != VELO_SUCCESS) {
            break;
        }
        int err = 0;
        if (e->type == VELO_FILE_TYPE_DIR) {
            int cfd = -1;
            err = tree_enter(top_f->fd, e->name, &cfd);
            if (err == 0) {
                rc = tree_list_fd(cfd, &list);
                if (rc == VELO_SUCCESS) {
                    rc = tree_push(t, &list, cfd);
                } else {
                    (void)close(cfd);
                }
                continue;
            }
            if (t->out == NULL && err == ENOENT) {
                continue; /* already gone */
            }
            if (t->out != NULL || (err != ELOOP && err != ENOTDIR)) {
                rc = velo_file_open_error(err);
                break;
            }
            /* Swapped for a link or a file since the listing: removed as
             * what it is now, never followed. */
            err = 0;
        } else if (t->out != NULL) {
            continue;
        }
        if (unlinkat(top_f->fd, e->name, 0) != 0) {
            err = errno;
        }
        if (err != 0 && err != ENOENT) {
            rc = velo_file_open_error(err);
        }
    }
    return rc;
}

/* velo_file_walk_rooted's arm: the top through the root's chokepoint,
 * following a final link as list_dir does; beneath it, nothing. */
static velo_error_code_t
tree_walk(const velo_session_path_t *sp, tree_t *t)
{
    int fd = -1;
    velo_error_code_t rc = velo_file_root_open_at(
        sp->dirfd, sp->path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, false, &fd);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    return tree_run_fds(fd, -1, NULL, t);
}

/* velo_file_remove_tree_at's arm: the parent as every mutation opens it,
 * then the top itself entered without following. */
static velo_error_code_t
tree_remove(const velo_file_base_t *base, const char *path, tree_t *t)
{
    velo_file_mut_at_t *at = malloc(sizeof *at);
    if (at == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc = velo_file_mut_at_open(base, path, at);
    if (rc == VELO_SUCCESS && mut_dot_leaf(at->leaf)) {
        rc = VELO_ERROR_FILE_OPEN;
    }
    struct stat st;
    if (rc == VELO_SUCCESS &&
        fstatat(at->fd, at->leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        rc = velo_file_open_error(errno);
    } else if (rc == VELO_SUCCESS && !S_ISDIR(st.st_mode)) {
        rc = VELO_ERROR_FILE_NOT_DIR;
    }
    int fd = -1;
    if (rc == VELO_SUCCESS) {
        int err = tree_enter(at->fd, at->leaf, &fd);
        if (err != 0) {
            rc = err == ELOOP || err == ENOTDIR ? VELO_ERROR_FILE_NOT_DIR
                                                : velo_file_open_error(err);
        }
    }
    if (rc == VELO_SUCCESS) {
        rc = tree_run_fds(fd, at->fd, at->leaf, t);
    }
    velo_file_mut_at_close(at);
    free(at);
    return rc;
}

#else /* _WIN32 */

/* Windows walks by path: the base joined, each directory listed through
 * the root's check. A directory beneath the top that is a reparse point
 * now (a junction swapped in after its parent was listed) is not listed;
 * a swap between this check and the listing is not caught (no handle-
 * relative walk yet: docs/file-api-design.md 7.4). */
static velo_error_code_t
tree_win_list(void *arg, const char *path, bool below, velo_dir_listing_t *out)
{
    const velo_file_base_t *base = arg;
    out->entries = NULL;
    out->count = 0;
    char target[VELO_FILE_PATH_MAX];
    const char *at = path;
    if (base != NULL && !velo_file_root_active()) {
        velo_error_code_t rc =
            velo_file_mut_win_path(base, path, target, sizeof target);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
        at = target;
    }
    if (below) {
        char real[VELO_FILE_PATH_MAX];
        velo_error_code_t rc =
            velo_file_root_resolve_path_in(at, false, real, sizeof real);
        DWORD attrs = rc == VELO_SUCCESS ? GetFileAttributesA(real)
                                         : INVALID_FILE_ATTRIBUTES;
        if (rc == VELO_SUCCESS && attrs != INVALID_FILE_ATTRIBUTES &&
            ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
             (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)) {
            return VELO_ERROR_FILE_NOT_DIR;
        }
    }
    return velo_file_readdir_rooted_in(VELO_FILE_CWD_FD, at, out);
}

/* Clears @p path's read-only attribute: true when it had one. */
static bool
tree_win_writable(const velo_file_base_t *base, const char *path)
{
    char target[VELO_FILE_PATH_MAX];
    if (velo_file_mut_win_path(base, path, target, sizeof target) !=
        VELO_SUCCESS) {
        return false;
    }
    DWORD attrs = GetFileAttributesA(target);
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_READONLY) == 0) {
        return false;
    }
    attrs &= ~(DWORD)FILE_ATTRIBUTE_READONLY;
    return SetFileAttributesA(target,
                              attrs != 0 ? attrs : FILE_ATTRIBUTE_NORMAL) != 0;
}

/* A read-only entry (a git checkout's object files) loses the attribute
 * and is removed. */
static velo_error_code_t
tree_win_remove(void *arg, const char *path, bool dir)
{
    const velo_file_base_t *base = arg;
    velo_error_code_t rc =
        dir ? mut_remove_dir_at(base, path) : mut_remove_file(base, path);
    if (rc == VELO_ERROR_FILE_PERMISSION && tree_win_writable(base, path)) {
        rc = dir ? mut_remove_dir_at(base, path) : mut_remove_file(base, path);
    }
    return rc == VELO_ERROR_FILE_NOT_FOUND ? VELO_SUCCESS : rc;
}

static velo_error_code_t
tree_walk(const velo_session_path_t *sp, tree_t *t)
{
    const tree_ops_t ops = {tree_win_list, tree_win_remove, NULL};
    char top[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_copy_path(sp->path, top, sizeof top);
    /* A drive's or a share's root keeps its separator: "C:" alone is the
     * drive's current directory. */
    size_t root = velo_path_root_prefix_len(sp->path);
    if (rc == VELO_SUCCESS && strlen(top) < root && root < sizeof top) {
        memcpy(top, sp->path, root);
        top[root] = '\0';
    }
    return rc != VELO_SUCCESS ? rc : tree_run_paths(&ops, top, t);
}

static velo_error_code_t
tree_remove(const velo_file_base_t *base, const char *path, tree_t *t)
{
    char top[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_copy_path(path, top, sizeof top);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (mut_dot_leaf(top)) {
        return VELO_ERROR_FILE_OPEN;
    }
    int kind = VELO_FILE_MUT_OTHER;
    rc = velo_file_mut_kind(base, top, false, &kind);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (kind != VELO_FILE_MUT_DIR) {
        return VELO_ERROR_FILE_NOT_DIR; /* a file, or a link or a junction */
    }
    const tree_ops_t ops = {tree_win_list, tree_win_remove, (void *)base};
    return tree_run_paths(&ops, top, t);
}

#endif /* _WIN32 */

/* A World's remove_tree: the top asked of the overlay, then removed by
 * path through it. */
static velo_error_code_t
tree_world_remove_top(velo_world_t *w, const char *path, tree_t *t)
{
    char top[VELO_FILE_PATH_MAX];
    velo_error_code_t rc = velo_file_mut_copy_path(path, top, sizeof top);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (mut_dot_leaf(top)) {
        return VELO_ERROR_FILE_OPEN;
    }
    velo_file_meta_t meta;
    rc = velo_world_fs_meta(w, NULL, top, false, &meta);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    if (meta.type != VELO_FILE_TYPE_DIR) {
        return VELO_ERROR_FILE_NOT_DIR;
    }
    const tree_ops_t ops = {tree_world_list, tree_world_remove, w};
    return tree_run_paths(&ops, top, t);
}

/* ---- the public entries: a NULL base is the session's cwd ---------------- */

/* Refuses the effect @p verb (NULL: asked already) in a World, then readies
 * @p *path against @p cwd (NULL: the current record) when @p *base is NULL,
 * pointing *base at the session's cwd and *path at what to act on.
 * @p sp is released with velo_session_path_end whatever this answers. */
velo_error_code_t
velo_file_mut_ready(const char *verb, const velo_file_base_t **base,
                    const char **path, velo_session_path_t *sp,
                    velo_session_cwd_t *cwd)
{
    memset(sp, 0, sizeof *sp);
    if (verb != NULL && *path != NULL) {
        velo_error_code_t wrc = velo_file_world_write(verb, *path);
        if (wrc != VELO_SUCCESS) {
            return wrc;
        }
    }
    if (*base != NULL || *path == NULL) {
        return VELO_SUCCESS;
    }
    velo_error_code_t rc = velo_session_path_begin(sp, cwd, *path, 0);
    if (rc == VELO_SUCCESS) {
        *base = sp->base;
        *path = sp->path;
    }
    return rc;
}

velo_error_code_t
velo_file_make_dir_at(const velo_file_base_t *base, const char *path,
                      bool parents, int perm)
{
    velo_world_t *w =
        base == NULL && path != NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        return velo_world_fs_make_dir(w, NULL, path, parents, perm);
    }
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_file_mut_ready("make_dir", &base, &path, &sp, NULL);
    if (rc == VELO_SUCCESS) {
        rc = mut_make_dir_at(base, path, parents, perm);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_remove_dir_at(const velo_file_base_t *base, const char *path)
{
    velo_world_t *w =
        base == NULL && path != NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        return velo_world_fs_remove_dir(w, NULL, path);
    }
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_file_mut_ready("remove_dir", &base, &path, &sp, NULL);
    if (rc == VELO_SUCCESS) {
        rc = mut_remove_dir_at(base, path);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_remove_file_at(const velo_file_base_t *base, const char *path)
{
    velo_world_t *w =
        base == NULL && path != NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        return velo_world_fs_remove_file(w, NULL, path);
    }
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_file_mut_ready("remove_file", &base, &path, &sp, NULL);
    if (rc == VELO_SUCCESS) {
        rc = mut_remove_file_at(base, path);
    }
    velo_session_path_end(&sp);
    return rc;
}

/* Both ends resolve against the one record the source captured. */
typedef velo_error_code_t (*mut_two_fn)(const velo_file_base_t *, const char *,
                                        const char *, bool *);

static velo_error_code_t
mut_two(mut_two_fn fn, const char *verb, const velo_file_base_t *base,
        const char *src, const char *dst, bool *at_dst)
{
    if (at_dst != NULL) {
        *at_dst = false;
    }
    const velo_file_base_t *dst_base = base;
    velo_session_path_t ssp;
    velo_session_path_t dsp;
    velo_error_code_t rc = velo_file_mut_ready(verb, &base, &src, &ssp, NULL);
    memset(&dsp, 0, sizeof dsp);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_mut_ready(NULL, &dst_base, &dst, &dsp, ssp.cwd);
        if (rc != VELO_SUCCESS && at_dst != NULL) {
            *at_dst = true;
        }
    }
    if (rc == VELO_SUCCESS) {
        /* One record, so one base serves both ends; a joined end has
         * none, and an absolute one ignores it. */
        rc = fn(base != NULL ? base : dst_base, src, dst, at_dst);
    }
    velo_session_path_end(&dsp);
    velo_session_path_end(&ssp);
    return rc;
}

velo_error_code_t
velo_file_rename_at(const velo_file_base_t *base, const char *src,
                    const char *dst, bool *at_dst)
{
    velo_world_t *w = base == NULL && src != NULL && dst != NULL
                          ? velo_world_overlay()
                          : NULL;
    if (w != NULL) {
        return velo_world_fs_rename(w, NULL, src, dst, at_dst);
    }
    return mut_two(mut_rename_at, "rename", base, src, dst, at_dst);
}

velo_error_code_t
velo_file_copy_file_at(const velo_file_base_t *base, const char *src,
                       const char *dst, bool *at_dst)
{
    velo_world_t *w = base == NULL && src != NULL && dst != NULL
                          ? velo_world_overlay()
                          : NULL;
    if (w != NULL) {
        return velo_world_fs_copy_file(w, NULL, src, dst, at_dst);
    }
    return mut_two(mut_copy_file_at, "copy_file", base, src, dst, at_dst);
}

velo_error_code_t
velo_file_write_file_at(const velo_file_base_t *base, const char *path,
                        const void *bytes, size_t len, int perm, bool atomic)
{
    velo_world_t *w =
        base == NULL && path != NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        return velo_world_fs_write_file(w, NULL, path, bytes, len, perm,
                                        atomic);
    }
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_file_mut_ready("write", &base, &path, &sp, NULL);
    if (rc == VELO_SUCCESS) {
        rc = mut_write_file_at(base, path, bytes, len, perm, atomic);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_append_file_at(const velo_file_base_t *base, const char *path,
                         const void *bytes, size_t len)
{
    velo_world_t *w =
        base == NULL && path != NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        return velo_world_fs_append_file(w, NULL, path, bytes, len);
    }
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_file_mut_ready("append", &base, &path, &sp, NULL);
    if (rc == VELO_SUCCESS) {
        rc = mut_append_file_at(base, path, bytes, len);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_walk_rooted(const char *path, velo_file_stop_fn stop, void *stop_arg,
                      velo_dir_listing_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->entries = NULL;
    out->count = 0;
    tree_t t;
    memset(&t, 0, sizeof t);
    t.out = out;
    t.stop = stop;
    t.stop_arg = stop_arg;
    velo_error_code_t rc;
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        char top[VELO_FILE_PATH_MAX];
        rc = velo_file_mut_copy_path(path, top, sizeof top);
        const tree_ops_t ops = {tree_world_list, tree_world_remove, w};
        if (rc == VELO_SUCCESS) {
            rc = tree_run_paths(&ops, top, &t);
        }
    } else {
        velo_session_path_t sp;
        rc = velo_session_path_begin(&sp, NULL, path, 0);
        if (rc == VELO_SUCCESS) {
            rc = tree_walk(&sp, &t);
        }
        velo_session_path_end(&sp);
    }
    tree_fini(&t);
    if (rc != VELO_SUCCESS) {
        velo_file_dir_listing_free(out);
    }
    return rc;
}

velo_error_code_t
velo_file_remove_tree_at(const velo_file_base_t *base, const char *path,
                         velo_file_stop_fn stop, void *stop_arg)
{
    if (path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (tree_is_fs_root(path)) {
        return VELO_ERROR_FILE_OPEN;
    }
    tree_t t;
    memset(&t, 0, sizeof t);
    t.stop = stop;
    t.stop_arg = stop_arg;
    velo_error_code_t rc;
    velo_world_t *w = base == NULL ? velo_world_overlay() : NULL;
    if (w != NULL) {
        rc = tree_world_remove_top(w, path, &t);
    } else {
        velo_session_path_t sp;
        rc = velo_file_mut_ready("remove_tree", &base, &path, &sp, NULL);
        if (rc == VELO_SUCCESS) {
            rc = tree_remove(base, path, &t);
        }
        velo_session_path_end(&sp);
    }
    tree_fini(&t);
    return rc;
}
