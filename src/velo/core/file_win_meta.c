/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_win_meta.c
 * @brief The Windows stat primitives beneath velo_file_meta_rooted_in and
 *        velo_file_fd_meta (velo/file.h): a path or an open handle read into
 *        a velo_file_meta_t. Built on Windows only; the POSIX arm stats through
 *        fstatat in file.c.
 */

#if defined(_WIN32)

#include <io.h> /* _get_osfhandle */
#include <string.h>

#include "velo/core/file_internal.h"
#include "velo/file.h"
#include "velo/ipc.h" /* velo_ipc_fd_is_pipe */

#include "platform.h" /* WIN32_LEAN_AND_MEAN + <windows.h> */

/* A FILETIME (100 ns ticks since 1601) as ns since the Unix epoch. */
static int64_t
velo_file_win_time_ns(FILETIME ft)
{
    int64_t ticks = (int64_t)(((uint64_t)ft.dwHighDateTime << 32) |
                              (uint64_t)ft.dwLowDateTime);
    return (ticks - INT64_C(116444736000000000)) * 100;
}

/* The IoError code for a failed CreateFileA or GetFileInformationByHandle. */
static velo_error_code_t
velo_file_win_meta_error(DWORD why)
{
    switch (why) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
        return VELO_ERROR_FILE_NOT_FOUND;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
        return VELO_ERROR_FILE_PERMISSION;
    case ERROR_DIRECTORY:
        return VELO_ERROR_FILE_NOT_DIR;
    default:
        return VELO_ERROR_FILE_OPEN;
    }
}

/* Stat the open handle @p h: a link when @p link and it is a reparse point. */
static velo_error_code_t
velo_file_win_meta_handle(HANDLE h, bool link, velo_file_meta_t *out)
{
    if (GetFileType(h) != FILE_TYPE_DISK) {
        out->type = VELO_FILE_TYPE_OTHER;
        out->perm = 0666;
        return VELO_SUCCESS;
    }
    BY_HANDLE_FILE_INFORMATION bi;
    if (!GetFileInformationByHandle(h, &bi)) {
        return velo_file_win_meta_error(GetLastError());
    }
    bool dir = (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    out->type = link && (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                    ? VELO_FILE_TYPE_SYMLINK
                : dir ? VELO_FILE_TYPE_DIR
                      : VELO_FILE_TYPE_FILE;
    out->size = dir ? 0
                    : (int64_t)(((uint64_t)bi.nFileSizeHigh << 32) |
                                (uint64_t)bi.nFileSizeLow);
    out->modified_ns = velo_file_win_time_ns(bi.ftLastWriteTime);
    out->perm =
        ((bi.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0444 : 0666) |
        (dir ? 0111 : 0);
    return VELO_SUCCESS;
}

/* Stat @p path itself, no sandbox: through a handle, so a reparse point is
 * followed or (without @p follow) reported as itself. */
velo_error_code_t
velo_file_win_meta_path(const char *path, bool follow, velo_file_meta_t *out)
{
    DWORD flags = FILE_FLAG_BACKUP_SEMANTICS; /* a directory opens too */
    if (!follow) {
        flags |= FILE_FLAG_OPEN_REPARSE_POINT;
    }
    HANDLE h =
        CreateFileA(path, FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, flags, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return velo_file_win_meta_error(GetLastError());
    }
    velo_error_code_t rc = velo_file_win_meta_handle(h, !follow, out);
    CloseHandle(h);
    return rc;
}

velo_error_code_t
velo_file_fd_meta(int fd, velo_file_meta_t *out)
{
    memset(out, 0, sizeof *out);
    if (velo_ipc_fd_is_pipe(fd)) {
        /* A pipe end is a socket here, no CRT descriptor: the CRT's
         * invalid-parameter handler would end the process. */
        out->type = VELO_FILE_TYPE_OTHER;
        out->perm = 0666;
        return VELO_SUCCESS;
    }
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        return VELO_ERROR_FILE_OPEN;
    }
    velo_error_code_t rc = velo_file_win_meta_handle(h, false, out);
    if (rc != VELO_SUCCESS) {
        memset(out, 0, sizeof *out);
    }
    return rc;
}

#else

/* Nothing here on POSIX; keeps the translation unit non-empty. */
typedef int velo_file_win_meta_posix_t;

#endif /* _WIN32 */
