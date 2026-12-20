/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_session.c
 * @brief The public `velo_file_*` path entry points: each readies its path
 *        against the running task's session (velo/session.h) once, then
 *        calls its `_in` twin in file.c (velo/core/file_internal.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/core/file_internal.h"
#include "velo/core/world_internal.h" /* a World's overlay */
#include "velo/file.h"
#include "velo/session.h"
#include "velo/world.h"

velo_error_code_t
velo_file_world_write(const char *verb, const char *path)
{
    velo_world_t *w = velo_world_current();
    if (w == NULL) {
        return VELO_SUCCESS;
    }
    return velo_world_refuse(w, VELO_WORLD_CAP_FS, verb, path);
}

velo_error_code_t
velo_file_reader_open(velo_file_reader_t *reader, const char *path)
{
    if (reader == NULL || path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_reader_open(w, NULL, reader, path);
    }
    velo_session_path_t sp;
    velo_error_code_t rc = velo_session_path_begin(&sp, NULL, path, 0);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_reader_open_in(reader, sp.dirfd, sp.path);
    } else {
        memset(reader, 0, sizeof *reader);
        reader->fd = -1;
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_writer_open_mode(velo_file_writer_t *writer, const char *path,
                           velo_file_write_mode_t mode, int perm)
{
    if (writer == NULL || path == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_writer_open(w, NULL, writer, path, mode, perm);
    }
    velo_session_path_t sp;
    velo_error_code_t rc = velo_file_world_write("write", path);
    if (rc == VELO_SUCCESS) {
        rc = velo_session_path_begin(&sp, NULL, path, 0);
    } else {
        memset(&sp, 0, sizeof sp);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_file_writer_open_mode_in(writer, sp.dirfd, sp.path, mode,
                                           perm);
    } else {
        memset(writer, 0, sizeof *writer);
        writer->fd = -1;
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_open_read_write(const char *path, bool create,
                          velo_file_write_mode_t mode, int perm, int *out_fd)
{
    if (path == NULL || out_fd == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_fd = -1;
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_open_read_write(w, NULL, path, create, mode, perm,
                                             out_fd);
    }
    velo_session_path_t sp;
    velo_error_code_t rc = velo_file_world_write("write", path);
    if (rc == VELO_SUCCESS) {
        rc = velo_session_path_begin(&sp, NULL, path, 0);
    } else {
        memset(&sp, 0, sizeof sp);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_file_open_read_write_in(sp.dirfd, sp.path, create, mode, perm,
                                          out_fd);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_stat_rooted(const char *path, velo_file_info_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof *out);
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_stat(w, NULL, path, out);
    }
    velo_session_path_t sp;
    velo_error_code_t rc = velo_session_path_begin(&sp, NULL, path, 0);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_stat_rooted_in(sp.dirfd, sp.path, out);
    } else {
        rc = VELO_SUCCESS; /* the family's answer: cannot ask, so absent */
    }
    velo_session_path_end(&sp);
    return rc;
}

bool
velo_file_is_symlink_rooted(const char *path)
{
    if (path == NULL) {
        return false;
    }
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_is_symlink(w, NULL, path);
    }
    velo_session_path_t sp;
    bool link = velo_session_path_begin(&sp, NULL, path, 0) == VELO_SUCCESS &&
                velo_file_is_symlink_rooted_in(sp.dirfd, sp.path);
    velo_session_path_end(&sp);
    return link;
}

velo_error_code_t
velo_file_meta_rooted(const char *path, bool follow, velo_file_meta_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_meta(w, NULL, path, follow, out);
    }
    velo_session_path_t sp;
    velo_error_code_t rc = velo_session_path_begin(&sp, NULL, path, 0);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_meta_rooted_in(sp.dirfd, sp.path, follow, out);
    } else {
        memset(out, 0, sizeof *out);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_root_resolve_path(const char *path, bool for_create, char *out,
                            size_t out_cap)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_session_path_t sp;
    velo_error_code_t rc =
        velo_session_path_begin(&sp, NULL, path, VELO_SESSION_PATH_TEXT);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_root_resolve_path_in(sp.path, for_create, out, out_cap);
    }
    velo_session_path_end(&sp);
    return rc;
}

velo_error_code_t
velo_file_readdir_rooted(const char *path, velo_dir_listing_t *out)
{
    if (path == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->entries = NULL;
    out->count = 0;
    velo_world_t *w = velo_world_overlay();
    if (w != NULL) {
        return velo_world_fs_readdir(w, NULL, path, out);
    }
    velo_session_path_t sp;
    velo_error_code_t rc = velo_session_path_begin(&sp, NULL, path, 0);
    if (rc == VELO_SUCCESS) {
        rc = velo_file_readdir_rooted_in(sp.dirfd, sp.path, out);
    }
    velo_session_path_end(&sp);
    return rc;
}
