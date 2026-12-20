/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file fslang.h
 * @brief The `fs` stdlib module's handle rows at velo's boundary types.
 *
 * One C core both backends call: the VM's registry rows (native_fs.c) and the
 * emitted C. A row answers a scalar; an answer below 0 is a programmer error
 * the velo wrapper in stdlib/fs.velo turns into a fault (it spells the same
 * numbers), and an answer of 1400 or more is an IoError code. A NULL File
 * (an argument that faulted in emitted C) answers 0.
 */
#ifndef VELO_LANG_FSLANG_H
#define VELO_LANG_FSLANG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: read_at's result string */
#include "velo/types.h" /* velo_error_code_t */

struct velo_cgstr;
struct velo_lang_file;
struct velo_offload_job;
struct velo_tensor_ref;

/** The File is closed. */
#define VELO_FSLANG_CLOSED (-1)
/** An "a" File: every write lands at the end, so a seek there is a bug. */
#define VELO_FSLANG_APPEND (-2)
/** A position below 0. */
#define VELO_FSLANG_NEGATIVE (-3)
/** Out of memory. */
#define VELO_FSLANG_OOM (-4)
/** read_at on a File not open for reading. */
#define VELO_FSLANG_NOT_READABLE (-5)
/** write_at on a File not open for writing. */
#define VELO_FSLANG_NOT_WRITABLE (-6)
/** read_at of a count below 1. */
#define VELO_FSLANG_BAD_COUNT (-7)
/** write_at on an "a" or "a+" File, whose writes land at the end. */
#define VELO_FSLANG_APPEND_AT (-8)

/** @brief `fs._seek`: move @p f to @p pos bytes from the start; a read File
 *  drops what it buffered and reads again past an end of input. 0, an
 *  IoError code, or one of the negative answers above. */
int64_t velo_fslang_seek(struct velo_lang_file *f, int64_t pos);

/** @brief `fs._tell`: the offset of @p f's next read or write (the
 *  descriptor's less what @p f buffered unread), or where the descriptor has
 *  no offset the bytes @p f has read or written; @ref VELO_FSLANG_CLOSED. */
int64_t velo_fslang_tell(struct velo_lang_file *f);

/** @brief The bytes of `fs._read_at`: up to @p n (at most
 *  VELO_LANG_FILE_CHUNK_MAX) from @p pos into a heap buffer @p *out the
 *  caller frees (NULL when none), leaving @p f's offset and read buffer as
 *  they were. Records its answer (0, an IoError code or a negative one
 *  above) in @p f for @ref velo_fslang_at_status, and returns it. */
int64_t velo_fslang_read_at_bytes(struct velo_lang_file *f, int64_t pos,
                                  int64_t n, char **out, size_t *len);

/** @brief `fs._read_at` for the emitted C: @ref velo_fslang_read_at_bytes
 *  minted in @p velo__arena ("" on any failure). */
struct velo_cgstr *velo_fslang_read_at(velo_arena_t *velo__arena,
                                       struct velo_lang_file *f, int64_t pos,
                                       int64_t n);

/** @brief `fs._at_status`: the answer of @p f's last `_read_at`. */
int64_t velo_fslang_at_status(struct velo_lang_file *f);

/** @brief The bytes of `fs._write_at`: all @p len bytes at @p pos, leaving
 *  @p f's offset where it was; a read-ahead is dropped first. 0, an IoError
 *  code, or a negative answer above. */
int64_t velo_fslang_write_at_bytes(struct velo_lang_file *f, int64_t pos,
                                   const char *bytes, size_t len);

/** @brief `fs._write_at` for the emitted C. */
int64_t velo_fslang_write_at(struct velo_lang_file *f, int64_t pos,
                             struct velo_cgstr *data);

/**
 * @brief `fs.read_into(f, pos, a)`: the bytes of @p f from @p pos stored
 *        straight into @p t's elements, little-endian (velo/lang/bytesconv.h),
 *        leaving @p f's offset and read buffer as they were.
 *
 * Reads whole elements only: where the file ends inside the range, the
 * elements it reaches are stored and the rest keep their values. A strided
 * view is filled through its strides. @p *nread is the bytes stored (0 at or
 * past the end of the file); 0, an IoError code, or a negative answer above,
 * which @ref velo_fslang_refusal_text words. After an IoError the elements
 * the read reached hold what it stored of them, whole or not. A NULL File (an
 * argument that faulted in emitted C) answers 0, storing nothing.
 */
int64_t velo_fslang_read_into(struct velo_lang_file *f, int64_t pos,
                              const struct velo_tensor_ref *t, int64_t *nread);

/** `fs._try_lock`: another holder has a conflicting lock (below every
 *  IoError code). */
#define VELO_FSLANG_BUSY 1

/** The lock a File holds (`lock_held`, velo/lang/file.h). */
#define VELO_FSLANG_LOCK_NONE 0
#define VELO_FSLANG_LOCK_SHARED 1
#define VELO_FSLANG_LOCK_EXCLUSIVE 2

/** @brief `fs._try_lock(f, shared)`: take @p f's advisory whole-file lock
 *  without waiting (velo_file_fd_try_lock), shared when @p shared is
 *  nonzero; one already held converts by dropping it first, so a busy
 *  conversion leaves none held. 0 taken, @ref VELO_FSLANG_BUSY, an IoError
 *  code (a File not from open(), such as stdin() or a pipe() end:
 *  VELO_ERROR_FILE_OPEN), or @ref VELO_FSLANG_CLOSED. Never parks: fs.lock
 *  waits between tries on a timer. */
int64_t velo_fslang_try_lock(struct velo_lang_file *f, int64_t shared);

/** @brief `fs._unlock(f)`: drop @p f's lock, asking the system even when
 *  none is recorded; none held answers 0. 0, an
 *  IoError code or @ref VELO_FSLANG_CLOSED. */
int64_t velo_fslang_unlock(struct velo_lang_file *f);

/** @brief `fs._map_file(f, writable)`: map @p f's whole file
 *  (velo_file_map), writable when @p writable is nonzero, dropping a
 *  mapping it holds first; `read_at`/`write_at` wholly inside it then copy
 *  through it on the task's thread. An empty file maps nothing. 0, an
 *  IoError code (a File not from open(): VELO_ERROR_FILE_OPEN) or
 *  @ref VELO_FSLANG_CLOSED. Never parks. */
int64_t velo_fslang_map_file(struct velo_lang_file *f, int64_t writable);

/** @brief `fs._unmap(f)`: drop @p f's mapping; none answers 0. 0, an
 *  IoError code or @ref VELO_FSLANG_CLOSED. */
int64_t velo_fslang_unmap(struct velo_lang_file *f);

/** @brief The words a negative answer above means (`the File is closed`),
 *  as stdlib/fs.velo's `_fault_on` spells them; "" for any other answer. */
const char *velo_fslang_refusal_text(int64_t rc);

/* At a FILE PARK SITE `_read_at` and `_write_at` are offload rows
 * (velo_lang_offload_ops_t, velo/lang/cgoffload.h): the prepare checks the
 * call as the in-place row does and copies it, with a duplicate descriptor,
 * into a context the body runs on a helper; the finish answers as the
 * in-place row would. Windows runs the body in place (no positional call
 * leaves the shared offset alone there). */

/** @brief Prepare `fs._read_at(f, pos, n)`; NULL (with @p *velo__err set)
 *  only out of memory. */
void *velo_fslang_read_at_prepare(struct velo_lang_file *f, int64_t pos,
                                  int64_t n, velo_error_code_t *velo__err);

/** @brief Prepare `fs._write_at(f, pos, data)`, its bytes copied; NULL
 *  (with @p *velo__err set) only out of memory. */
void *velo_fslang_write_at_prepare(struct velo_lang_file *f, int64_t pos,
                                   struct velo_cgstr *data,
                                   velo_error_code_t *velo__err);

/** @brief The body of either prepared call (velo_offload_body_fn). */
void velo_fslang_at_body(struct velo_offload_job *job, void *ctx);

/** @brief Frees either prepared call's context (velo_offload_free_fn). */
void velo_fslang_at_free(void *ctx);

/** @brief Lets the call's File hold its job, or let go of it (NULL)
 *  (velo_lang_offload_hold_fn): a job a cancel abandoned is settled by the
 *  File's next operation. */
void velo_fslang_at_hold(void *ctx, struct velo_offload_job *job);

/** @brief A finished read_at: records its answer in the File for
 *  @ref velo_fslang_at_status and returns it, the bytes (owned by @p ctx)
 *  in @p *bytes ("" on a failure). */
int64_t velo_fslang_read_at_take(void *ctx, const char **bytes, size_t *len);

/** @brief The emitted C's finish of `_read_at`: its bytes in @p velo__arena.
 */
struct velo_cgstr *velo_fslang_read_at_finish(velo_arena_t *velo__arena,
                                              void *ctx);

/** @brief The finish of `_write_at` (both backends): its answer. */
int64_t velo_fslang_write_at_finish(velo_arena_t *velo__arena, void *ctx);

/* `fs._read_all(f)`, read_file's row: the rest of @p f to its end, what it
 * buffered unread first, its answer recorded for velo_fslang_at_status as
 * `_read_at`'s is. At a FILE PARK SITE an offload row over the read_at job:
 * a cached file is read in the prepare (DEC-FILE-30), the rest on a helper
 * through a duplicate descriptor; a non-blocking descriptor that is not a
 * regular file instead sets the head's wait_readable / wait_fd, so the task
 * parks on it. Its finish is read_at's. An in-place caller runs a prepared
 * context through velo_fslang_read_all_run, never a bare
 * velo_fslang_at_body. */

/** @brief Run a prepared `_read_all` / `_read_all_max` context to its answer
 *  in place, waiting here for a descriptor it would park on. */
void velo_fslang_read_all_run(void *ctx);

/** @brief `fs._read_all(f)` in place: the bytes in @p velo__arena ("" on a
 *  failure). */
struct velo_cgstr *velo_fslang_read_all(velo_arena_t *velo__arena,
                                        struct velo_lang_file *f);

/** @brief Prepare `fs._read_all(f)`; NULL (with @p *velo__err set) only out
 *  of memory. */
void *velo_fslang_read_all_prepare(struct velo_lang_file *f,
                                   velo_error_code_t *velo__err);

/* `fs._read_all_max(f, max)`, read_file's capped row: `_read_all`, except
 * that past @p max bytes (max > 0) it stops and answers 1413
 * (VELO_ERROR_FILE_TOO_LARGE) having read at most max + 1 of them. */

/** @brief `fs._read_all_max(f, max)` in place. */
struct velo_cgstr *velo_fslang_read_all_max(velo_arena_t *velo__arena,
                                            struct velo_lang_file *f,
                                            int64_t max);

/** @brief Prepare `fs._read_all_max(f, max)`, as
 *  velo_fslang_read_all_prepare. */
void *velo_fslang_read_all_max_prepare(struct velo_lang_file *f, int64_t max,
                                       velo_error_code_t *velo__err);

/* `fs._stat` and `fs._stat_file` answer a whole Stat as ONE str
 * (DEC-FILE-45 (c)), which stdlib/fs.velo parses: "0 <type> <size>
 * <modified_ns> <perm>" in decimal (type as velo_file_type_t), or the
 * failure's answer alone ("1403", "-1"). Nothing of the call outlives it.
 * At a FILE PARK SITE both are offload rows; their body runs
 * velo_file_meta_rooted / velo_file_fd_meta on a helper. */

/** The longest answer `fs._stat` mints, its NUL included. */
#define VELO_FSLANG_STAT_TEXT_MAX 96

/** @brief `fs._stat(path, follow)` in place: @p follow nonzero follows a
 *  final symbolic link. The answer above, in @p velo__arena. */
struct velo_cgstr *velo_fslang_stat(velo_arena_t *velo__arena,
                                    struct velo_cgstr *path, int64_t follow);

/** @brief `fs._stat_file(f)` in place: `fstat` of @p f's descriptor. */
struct velo_cgstr *velo_fslang_stat_file(velo_arena_t *velo__arena,
                                         struct velo_lang_file *f);

/** @brief Prepare `fs._stat(path, follow)`, the path copied; NULL (with
 *  @p *velo__err set) only out of memory. */
void *velo_fslang_stat_prepare(struct velo_cgstr *path, int64_t follow,
                               velo_error_code_t *velo__err);

/** @brief Prepare `fs._stat_file(f)` with a duplicate of @p f's descriptor;
 *  NULL (with @p *velo__err set) only out of memory. */
void *velo_fslang_stat_file_prepare(struct velo_lang_file *f,
                                    velo_error_code_t *velo__err);

/** @brief The body of either prepared stat (velo_offload_body_fn). */
void velo_fslang_stat_body(struct velo_offload_job *job, void *ctx);

/** @brief Frees either prepared stat's context (velo_offload_free_fn). */
void velo_fslang_stat_free(void *ctx);

/** @brief A finished stat's answer into @p buf (@p cap bytes, at least
 *  1), NUL-terminated: its length. A NULL @p ctx (out of memory) answers
 *  @ref VELO_FSLANG_OOM. */
size_t velo_fslang_stat_text(const void *ctx, char *buf, size_t cap);

/** @brief The emitted C's finish of either stat: its answer in
 *  @p velo__arena. */
struct velo_cgstr *velo_fslang_stat_finish(velo_arena_t *velo__arena,
                                           void *ctx);

/* At a FILE PARK SITE `fs._list_dir` is an offload row whose body lists and
 * sorts on a helper (velo_file_readdir_rooted). */

/** @brief `fs._list_dir(path)` in place: the whole listing as ONE str
 *  (DEC-FILE-45 (c)) in @p velo__arena: "0" then, per entry sorted by name
 *  bytes, a NUL, the entry's own type as one digit (velo_file_type_t) and
 *  its name; or the failure's answer alone. */
struct velo_cgstr *velo_fslang_list_dir(velo_arena_t *velo__arena,
                                        struct velo_cgstr *path);

/** @brief Prepare `fs._list_dir(path)`, the path copied; NULL (with
 *  @p *velo__err set) only out of memory. */
void *velo_fslang_list_dir_prepare(struct velo_cgstr *path,
                                   velo_error_code_t *velo__err);

/* `fs._walk(path)` answers as `_list_dir` does, one record per entry beneath
 * @p path in pre-order, each name relative to it and joined by `/`
 * (velo_file_walk_rooted); it shares the list_dir job, so its body, free,
 * text and finish are list_dir's. A cancel abandons it and its body stops
 * at its next step. */

/** @brief `fs._walk(path)` in place: the answer in @p velo__arena. */
struct velo_cgstr *velo_fslang_walk(velo_arena_t *velo__arena,
                                    struct velo_cgstr *path);

/** @brief Prepare `fs._walk(path)`, the path copied; NULL (with
 *  @p *velo__err set) only out of memory. */
void *velo_fslang_walk_prepare(struct velo_cgstr *path,
                               velo_error_code_t *velo__err);

/** @brief The body of a prepared list_dir or walk (velo_offload_body_fn).
 */
void velo_fslang_list_dir_body(struct velo_offload_job *job, void *ctx);

/** @brief Frees a prepared list_dir's or walk's context
 *  (velo_offload_free_fn). */
void velo_fslang_list_dir_free(void *ctx);

/** @brief A finished list_dir's answer: its length, the bytes at
 *  @p *text, which are the context's or written into @p head (@p cap
 *  bytes, at least 1). A NULL @p ctx (out of memory) answers
 *  @ref VELO_FSLANG_OOM. */
size_t velo_fslang_list_dir_text(const void *ctx, char *head, size_t cap,
                                 const char **text);

/** @brief The emitted C's finish of a list_dir: its answer in
 *  @p velo__arena. */
struct velo_cgstr *velo_fslang_list_dir_finish(velo_arena_t *velo__arena,
                                               void *ctx);

/* The mutations `fs._make_dir`, `_remove_dir`, `_remove_file`,
 * `_remove_tree`, `_rename`, `_copy_file`, `_write_file` and `_chmod`
 * answer 0 or an IoError code (velo_file_make_dir_at and its neighbours,
 * velo/file.h), plus @ref VELO_FSLANG_DST_SIDE when the failure is the
 * destination's. At a FILE
 * PARK SITE each is an offload row whose body runs the whole mutation on a
 * helper; a cancel abandons it, and the mutation may still happen
 * (DEC-FILE-31). */

/** Added to a rename's or copy_file's IoError code when the destination
 *  failed, so the wrapper names that path. */
#define VELO_FSLANG_DST_SIDE 10000

/** @brief `fs._make_dir(path, parents, perm)` in place: @p parents nonzero
 *  makes missing ancestors too; @p perm is within 0777 (the wrapper faults
 *  on the rest). */
int64_t velo_fslang_make_dir(struct velo_cgstr *path, int64_t parents,
                             int64_t perm);

/** @brief `fs._remove_dir(path)` in place: an empty directory. */
int64_t velo_fslang_remove_dir(struct velo_cgstr *path);

/** @brief `fs._remove_file(path)` in place: a file or a link itself. */
int64_t velo_fslang_remove_file(struct velo_cgstr *path);

/** @brief `fs._remove_tree(path)` in place: a directory and everything
 *  beneath it, no link followed (velo_file_remove_tree_at). Parked, a
 *  cancel stops it at its next step. */
int64_t velo_fslang_remove_tree(struct velo_cgstr *path);

/** @brief `fs._rename(src, dst)` in place, replacing @p dst. */
int64_t velo_fslang_rename(struct velo_cgstr *src, struct velo_cgstr *dst);

/** @brief `fs._copy_file(src, dst)` in place: bytes and permission. */
int64_t velo_fslang_copy_file(struct velo_cgstr *src, struct velo_cgstr *dst);

/** `fs._write_file`'s @p how: write_file's atomic replace. */
#define VELO_FSLANG_WRITE_ATOMIC 0
/** write_file with `atomic=False`: truncated and written in place. */
#define VELO_FSLANG_WRITE_TRUNCATE 1
/** append_file: written at the end, created when absent. */
#define VELO_FSLANG_WRITE_APPEND 2
/** make_temp_file: created empty with @p perm, an existing path (a link
 *  included) answering EXISTS. */
#define VELO_FSLANG_WRITE_EXCLUSIVE 3

/** @brief `fs._write_file(path, data, perm, how)` in place
 *  (velo_file_write_file_at, velo_file_append_file_at; for
 *  VELO_FSLANG_WRITE_EXCLUSIVE an empty file created through
 *  velo_file_writer_open_mode, @p data unread): @p perm is within 0777,
 *  @p how a VELO_FSLANG_WRITE_*. */
int64_t velo_fslang_write_file(struct velo_cgstr *path, struct velo_cgstr *data,
                               int64_t perm, int64_t how);

/** @brief Prepare `fs._make_dir`, the path copied; NULL (with
 *  @p *velo__err set) only out of memory, as for every prepare below. */
void *velo_fslang_make_dir_prepare(struct velo_cgstr *path, int64_t parents,
                                   int64_t perm, velo_error_code_t *velo__err);

/** @brief Prepare `fs._remove_dir`. */
void *velo_fslang_remove_dir_prepare(struct velo_cgstr *path,
                                     velo_error_code_t *velo__err);

/** @brief Prepare `fs._remove_file`. */
void *velo_fslang_remove_file_prepare(struct velo_cgstr *path,
                                      velo_error_code_t *velo__err);

/** @brief Prepare `fs._remove_tree`. */
void *velo_fslang_remove_tree_prepare(struct velo_cgstr *path,
                                      velo_error_code_t *velo__err);

/** @brief Prepare `fs._rename`, both paths copied. */
void *velo_fslang_rename_prepare(struct velo_cgstr *src, struct velo_cgstr *dst,
                                 velo_error_code_t *velo__err);

/** @brief Prepare `fs._copy_file`, both paths copied. */
void *velo_fslang_copy_file_prepare(struct velo_cgstr *src,
                                    struct velo_cgstr *dst,
                                    velo_error_code_t *velo__err);

/** @brief Prepare `fs._write_file`, the path and the bytes copied. */
void *velo_fslang_write_file_prepare(struct velo_cgstr *path,
                                     struct velo_cgstr *data, int64_t perm,
                                     int64_t how, velo_error_code_t *velo__err);

/** @brief `fs._chmod(path, perm)` in place (velo_file_chmod_at): @p perm
 *  is within 07777 (the wrapper faults on the rest). */
int64_t velo_fslang_chmod(struct velo_cgstr *path, int64_t perm);

/** @brief Prepare `fs._chmod`. */
void *velo_fslang_chmod_prepare(struct velo_cgstr *path, int64_t perm,
                                velo_error_code_t *velo__err);

/** @brief The body of any prepared mutation (velo_offload_body_fn). */
void velo_fslang_mutate_body(struct velo_offload_job *job, void *ctx);

/** @brief Frees any prepared mutation's context (velo_offload_free_fn). */
void velo_fslang_mutate_free(void *ctx);

/** @brief The finish of any mutation (both backends): its answer; a NULL
 *  @p ctx (out of memory) answers @ref VELO_FSLANG_OOM. */
int64_t velo_fslang_mutate_finish(velo_arena_t *velo__arena, void *ctx);

/* `fs._sync(f)` and `fs._close_checked(f)` answer 0 or an IoError code:
 * the File's latched write error first (consumed: docs/file-api-design.md
 * 4.3), then what `fsync` (Windows `_commit`) or `close` reports. At a FILE
 * PARK SITE each is an offload row whose body syncs a duplicate descriptor
 * or closes the File's own, which the prepare took from the File (it is
 * closed from then on, even if a cancel abandons the call). */

/** @brief `fs._sync(f)` in place: a regular file's bytes to the disk; a
 *  stream File flushes; a File not open for writing, a pipe or a
 *  terminal has nothing to sync (0).
 *  @ref VELO_FSLANG_CLOSED on a closed File. */
int64_t velo_fslang_sync(struct velo_lang_file *f);

/** @brief `fs._close_checked(f)` in place: close @p f, reporting what close()
 *  drops; a closed File answers 0 (close is idempotent). */
int64_t velo_fslang_close_checked(struct velo_lang_file *f);

/** @brief Prepare `fs._sync(f)`; NULL (with @p *velo__err set) only out of
 *  memory, as for the prepare below. */
void *velo_fslang_sync_prepare(struct velo_lang_file *f,
                               velo_error_code_t *velo__err);

/** @brief Prepare `fs._close_checked(f)`: @p f is closed here. */
void *velo_fslang_close_checked_prepare(struct velo_lang_file *f,
                                        velo_error_code_t *velo__err);

/** @brief The body of either prepared call (velo_offload_body_fn). */
void velo_fslang_sync_body(struct velo_offload_job *job, void *ctx);

/** @brief Frees either prepared call's context (velo_offload_free_fn), its
 *  descriptor closed when the body never ran. */
void velo_fslang_sync_free(void *ctx);

/** @brief The finish of either call (both backends): its answer; a NULL
 *  @p ctx (out of memory) answers @ref VELO_FSLANG_OOM. */
int64_t velo_fslang_sync_finish(velo_arena_t *velo__arena, void *ctx);

/* The path queries `fs._disk_free`, `_readlink` and `_resolve` answer ONE
 * str (DEC-FILE-45 (c)), which stdlib/fs.velo parses: "0 " then the bytes
 * free in decimal, the link's target or the canonical path
 * (velo_file_disk_free_at, velo_file_readlink_at, velo_file_resolve_at);
 * or the failure's answer alone ("1403", "-4"). At a FILE PARK SITE each is
 * an offload row whose body runs the call on a helper. */

/** @brief `fs._disk_free(path)` in place: the answer in @p velo__arena. */
struct velo_cgstr *velo_fslang_disk_free(velo_arena_t *velo__arena,
                                         struct velo_cgstr *path);

/** @brief `fs._readlink(path)` in place: the answer in @p velo__arena. */
struct velo_cgstr *velo_fslang_readlink(velo_arena_t *velo__arena,
                                        struct velo_cgstr *path);

/** @brief `fs._resolve(path)` in place: the answer in @p velo__arena. */
struct velo_cgstr *velo_fslang_resolve(velo_arena_t *velo__arena,
                                       struct velo_cgstr *path);

/** @brief Prepare `fs._disk_free(path)`, the path copied; NULL (with
 *  @p *velo__err set) only out of memory, as for the two below. */
void *velo_fslang_disk_free_prepare(struct velo_cgstr *path,
                                    velo_error_code_t *velo__err);

/** @brief Prepare `fs._readlink(path)`. */
void *velo_fslang_readlink_prepare(struct velo_cgstr *path,
                                   velo_error_code_t *velo__err);

/** @brief Prepare `fs._resolve(path)`. */
void *velo_fslang_resolve_prepare(struct velo_cgstr *path,
                                  velo_error_code_t *velo__err);

/** @brief The body of any prepared query (velo_offload_body_fn). */
void velo_fslang_query_body(struct velo_offload_job *job, void *ctx);

/** @brief Frees any prepared query's context (velo_offload_free_fn). */
void velo_fslang_query_free(void *ctx);

/** @brief A finished query's answer: its length, the bytes at @p *text,
 *  which are the context's or written into @p head (@p cap bytes, at least
 *  1). A NULL @p ctx (out of memory) answers @ref VELO_FSLANG_OOM. */
size_t velo_fslang_query_text(const void *ctx, char *head, size_t cap,
                              const char **text);

/** @brief The emitted C's finish of any query: its answer in
 *  @p velo__arena. */
struct velo_cgstr *velo_fslang_query_finish(velo_arena_t *velo__arena,
                                            void *ctx);

/* `fs._temp_dir` and `fs._temp_name`: text only, nothing touched, so no
 * park. The directory is read from the current session's environment:
 * `TMPDIR`, else `/tmp` (POSIX); `TMP`, `TEMP`, `USERPROFILE`, else the
 * Windows directory, GetTempPathW's order (Windows); a trailing separator
 * dropped. */

/** @brief temp_dir()'s text into @p buf (@p cap bytes, at least
 *  VELO_FILE_PATH_MAX): its length. */
size_t velo_fslang_temp_dir_text(char *buf, size_t cap);

/** @brief `fs._temp_dir()`: velo_fslang_temp_dir_text's answer. */
struct velo_cgstr *velo_fslang_temp_dir(velo_arena_t *velo__arena);

/** @brief A fresh candidate name into @p buf (@p cap bytes):
 *  `<temp dir><sep><prefix>-<12 random hex digits>`, from the OS's
 *  random source. Its length, 0 when it does not fit. */
size_t velo_fslang_temp_name_text(const char *prefix, size_t prefix_len,
                                  char *buf, size_t cap);

/** @brief `fs._temp_name(prefix)`: velo_fslang_temp_name_text's answer, ""
 *  when it does not fit. */
struct velo_cgstr *velo_fslang_temp_name(velo_arena_t *velo__arena,
                                         struct velo_cgstr *prefix);

#endif /* VELO_LANG_FSLANG_H */
