/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_internal.h
 * @brief The seam between file.c and file_win_root.c, which own the
 *        --file-root state (POSIX and Windows), and file_mutate.c and
 *        file_query.c, whose path calls resolve through it. Private to
 *        src/velo/core/.
 */
#ifndef VELO_CORE_FILE_INTERNAL_H
#define VELO_CORE_FILE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/file.h"    /* velo_file_base_t */
#include "velo/session.h" /* velo_session_path_t, velo_session_cwd_t */
#include "velo/types.h"   /* velo_error_code_t */

#if !defined(_WIN32)
#include <fcntl.h>     /* AT_FDCWD */
#include <sys/types.h> /* mode_t */
#endif

/** The IoError code (docs/file-api-design.md 4.5) for the errno @p err. */
velo_error_code_t velo_file_open_error(int err);

/** True for a device the runtime owns on every platform (/dev/null, /dev/zero,
 *  /dev/urandom, /dev/random, spelled exactly): a file root does not fence
 *  it. */
bool velo_file_is_device(const char *path);

/** True when a segment of @p path (split on '/' and '\\') is a Windows DOS
 *  device name: CON, PRN, AUX, NUL, COM1-9, LPT1-9 (also with a superscript
 *  digit), CONIN$ or CONOUT$, in any case, with or without an extension, a
 *  stream suffix or trailing spaces. The segment's device is copied to
 *  @p out (upper case; @p cap must be at least 8). Pure text: every platform
 *  can test it; only the Windows rooted arm acts on it. */
bool velo_file_dos_device_name(const char *path, char *out, size_t cap);

/** Reads VELO_FILE_ROOT once, unless velo_file_set_root ran first. Every
 *  entry point calls it before it asks velo_file_root_active. */
void velo_file_root_ensure_configured(void);

/** The policy chokepoint every checked open passes: under an active root a
 *  relative @p path opens beneath it (kernel arm) or resolves, then checks
 *  (fallback and Windows arms); an absolute one is refused. @p for_create
 *  checks an absent leaf's parent instead. */
#if defined(_WIN32)
velo_error_code_t velo_file_root_open(const char *path, int flags, int mode,
                                      bool for_create, int *out_fd);
#else
velo_error_code_t velo_file_root_open(const char *path, int flags, mode_t mode,
                                      bool for_create, int *out_fd);
#endif

/** The descriptor a `_in` entry point below resolves a relative path
 *  against for the process cwd (unused on Windows). */
#if defined(_WIN32)
#define VELO_FILE_CWD_FD (-1)
#else
#define VELO_FILE_CWD_FD AT_FDCWD
#endif

#if !defined(_WIN32)
/** Lists the open directory @p fd (closed here, whatever the answer) as
 *  velo_file_readdir_rooted does, into @p out. */
velo_error_code_t velo_file_readdir_fd(int fd, velo_dir_listing_t *out);

/** velo_file_root_open, with no root resolving a relative @p path against
 *  @p dirfd. */
velo_error_code_t velo_file_root_open_at(int dirfd, const char *path, int flags,
                                         mode_t mode, bool for_create,
                                         int *out_fd);
#endif

#if defined(_WIN32)
/** Stats @p path itself, no sandbox (file_win_meta.c): a reparse point is
 *  followed, or without @p follow reported as itself. */
velo_error_code_t velo_file_win_meta_path(const char *path, bool follow,
                                          velo_file_meta_t *out);
#endif

/* THE PATH ENTRY POINTS, beneath the session (velo/session.h). Each public
 * `velo_file_*` entry that takes a path readies it in file_session.c and
 * calls its `_in` twin here, which resolves a relative path against @p dirfd
 * when no root is active (POSIX; Windows has joined it into the path) and
 * never asks the session again: a path is readied exactly once. */
velo_error_code_t velo_file_reader_open_in(velo_file_reader_t *reader,
                                           int dirfd, const char *path);
velo_error_code_t velo_file_writer_open_mode_in(velo_file_writer_t *writer,
                                                int dirfd, const char *path,
                                                velo_file_write_mode_t mode,
                                                int perm);
velo_error_code_t velo_file_open_read_write_in(int dirfd, const char *path,
                                               bool create,
                                               velo_file_write_mode_t mode,
                                               int perm, int *out_fd);
velo_error_code_t velo_file_stat_rooted_in(int dirfd, const char *path,
                                           velo_file_info_t *out);
bool velo_file_is_symlink_rooted_in(int dirfd, const char *path);
velo_error_code_t velo_file_meta_rooted_in(int dirfd, const char *path,
                                           bool follow, velo_file_meta_t *out);
velo_error_code_t velo_file_root_resolve_path_in(const char *path,
                                                 bool for_create, char *out,
                                                 size_t out_cap);
velo_error_code_t velo_file_readdir_rooted_in(int dirfd, const char *path,
                                              velo_dir_listing_t *out);

#if !defined(_WIN32)
/** Under an active root, the canonical name of the existing @p path (root-
 *  relative), every link and `..` resolved beneath the root, as the root's
 *  view: "/" for the root itself, "/a/b" beneath it (velo_file_resolve_at).
 *  Leaving the root is VELO_ERROR_FILE_DENIED whether or not the target
 *  exists; VELO_ERROR_INVALID_ARGUMENT with no root active. */
velo_error_code_t velo_file_root_realpath_in(const char *path, char *out,
                                             size_t out_cap);
#else
/** The root's view of @p final_path, a handle's final path as
 *  GetFinalPathNameByHandleA names it (`\\?\` prefix included), into
 *  @p out: "/" for the root, "/a/b" beneath it; VELO_ERROR_FILE_DENIED
 *  outside it. */
velo_error_code_t velo_file_win_root_view(const char *final_path, char *out,
                                          size_t out_cap);
#endif

#if defined(_WIN32)
/** The path a Windows mutation acts on, into @p out (@p cap bytes): @p path
 *  joined to @p base's text when relative, or under an active root to the
 *  root's, its PARENT resolved and checked to lie beneath the root (the
 *  leaf itself is never followed). A refusal is VELO_ERROR_FILE_DENIED. */
velo_error_code_t velo_file_win_target(const velo_file_base_t *base,
                                       const char *path, char *out, size_t cap);
#endif

/* THE HELPERS file_mutate.c SHARES WITH file_query.c: both resolve a path
 * the same way (file_mutate.c defines them). */

/** velo_file_mut_kind's answers. */
#define VELO_FILE_MUT_OTHER 0
#define VELO_FILE_MUT_DIR 1

/** True for a path separator of the platform. */
bool velo_file_mut_is_sep(char c);

/** @p path into @p buf (@p cap bytes) without its trailing separators (one
 *  is kept for a path that is nothing else): VELO_SUCCESS, or the answer
 *  for an empty, too long or NULL path. */
velo_error_code_t velo_file_mut_copy_path(const char *path, char *buf,
                                          size_t cap);

/** @p path ends in a separator, so it must name a directory. */
bool velo_file_mut_trailing_sep(const char *path);

/** What @p path names into @p kind (VELO_FILE_MUT_DIR or
 *  VELO_FILE_MUT_OTHER), following a final link when @p follow: beneath the
 *  root, else against the base. */
velo_error_code_t velo_file_mut_kind(const velo_file_base_t *base,
                                     const char *path, bool follow, int *kind);

/** Refuses the effect @p verb (NULL: asked already) in a World, then readies
 *  @p *path against @p cwd (NULL: the current record) when @p *base is NULL,
 *  pointing *base at the session's cwd and *path at what to act on.
 *  @p sp is released with velo_session_path_end whatever this answers. */
velo_error_code_t velo_file_mut_ready(const char *verb,
                                      const velo_file_base_t **base,
                                      const char **path,
                                      velo_session_path_t *sp,
                                      velo_session_cwd_t *cwd);

#if !defined(_WIN32)
/** Where a mutation acts: `fd` (owned when `owned`) and the `leaf` it names
 *  there, a pointer into `buf`. */
typedef struct {
    int fd;
    bool owned;
    const char *leaf;
    char buf[VELO_FILE_PATH_MAX];
} velo_file_mut_at_t;

/** Resolves @p path to the directory a mutation acts in: with no root the
 *  base's descriptor and the whole path, under a root the parent opened
 *  beneath it and the leaf. Close with velo_file_mut_at_close. */
velo_error_code_t velo_file_mut_at_open(const velo_file_base_t *base,
                                        const char *path,
                                        velo_file_mut_at_t *at);
void velo_file_mut_at_close(velo_file_mut_at_t *at);

/** The name a by-name call (chmod, statvfs, realpath) acts on for @p path,
 *  into @p out: with no root the path, a relative one joined to the base's
 *  text; under a root the path joined to the root's and checked to resolve
 *  beneath it. */
velo_error_code_t velo_file_mut_path_name(const velo_file_base_t *base,
                                          const char *path, char *out,
                                          size_t cap);

/** @p path opened `O_PATH` (a final link followed) into @p fd: against the
 *  base, or beneath an active root through its chokepoint. Only where the
 *  platform has O_PATH. */
velo_error_code_t velo_file_mut_path_fd(const velo_file_base_t *base,
                                        const char *path, int *fd);
#else
/** The IoError code for a Win32 call's failure @p err (a DWORD). */
velo_error_code_t velo_file_mut_win_error(unsigned long err);

/** The IoError code for the last Win32 call's failure on @p target. */
velo_error_code_t velo_file_mut_win_failed(const char *target);

/** @p path's target (velo_file_win_target) into @p out, its separators
 *  trimmed first. */
velo_error_code_t velo_file_mut_win_path(const velo_file_base_t *base,
                                         const char *path, char *out,
                                         size_t cap);

/** Under an active root, @p path (and its final link only when @p follow)
 *  must lie beneath it, as the root's stat asks. */
velo_error_code_t velo_file_mut_win_in_root(const velo_file_base_t *base,
                                            const char *path, bool follow);
#endif

/* A write to @p path (named by @p verb, "write", "remove", ...) the World
 * the running task is in cannot overlay (an explicit base, an active
 * --file-root; velo/world.h): refused, VELO_ERROR_FILE_SIMULATED and a
 * REFUSED entry; VELO_SUCCESS outside a World. file_session.c. */
velo_error_code_t velo_file_world_write(const char *verb, const char *path);

#endif /* VELO_CORE_FILE_INTERNAL_H */
