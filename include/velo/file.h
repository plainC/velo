/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file.h
 * @brief Cooperative file reading: slurp a whole file into one buffer without
 *        blocking the scheduler thread.
 *
 * @ref velo_file_reader_t is a small resumable read-all state machine over the
 * IO-multiplexing layer (io.h): a task opens a file, then drives
 * @ref velo_file_read_step in its @c run_fn, parking via @c VELO_TASK_IO_WAIT
 * whenever a read would block. Regular files never block (a regular-fd
 * @c read() does not return @c EAGAIN), so for them the read completes in one
 * step and never parks; the cooperative shape matters for pipes / sockets and
 * the future streaming @c import. This is the primitive @c import will reuse
 * from inside its own @c run_fn.
 *
 * @ref velo_file_read_all is the batteries-included entry: it runs that
 * coroutine to completion on a private single-core engine and hands the caller
 * the whole file as one heap buffer.
 *
 * Single-buffer (read-all) only for now; chunked/streaming reads come later.
 *
 * @note The primitives exist on BOTH platforms; only the COOPERATIVE half is
 *       POSIX-only. @c VELO_TASK_IO_WAIT is a stub on Windows, so nothing
 *       there parks on a descriptor and the reads block instead. For a
 *       REGULAR file that is invisible (such a read never parks on POSIX
 *       either); for a pipe or console the thread waits — and, because the
 *       step loops to EOF, it waits until the peer CLOSES, not until data
 *       arrives.
 */
#ifndef VELO_FILE_H
#define VELO_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h> /* int64_t (velo_file_info_t::size) */

#include "velo/types.h" /* velo_error_code_t */

/**
 * @struct velo_file_reader_t
 * @brief Read-all state: the open fd plus the growing destination buffer.
 *
 * Embed it in a task struct (or open it standalone). Bind with
 * @ref velo_file_reader_open, drive with @ref velo_file_read_step, release with
 * @ref velo_file_reader_close.
 */
typedef struct velo_file_reader {
    int fd;     /**< Open file descriptor (>= 0), or -1 (blocking fallback). */
    char *buf;  /**< Heap buffer; NUL-terminated at @c len once DONE. Owned. */
    size_t len; /**< Bytes read so far. */
    size_t cap; /**< Allocated bytes (always > len so a NUL fits). */
} velo_file_reader_t;

/** @brief One read step's outcome. */
typedef enum velo_file_step {
    VELO_FILE_DONE, /**< EOF reached; @c buf / @c len hold the whole file. */
    VELO_FILE_WOULDBLOCK, /**< A read would block; park on the fd and retry. */
    VELO_FILE_ERROR       /**< A read error occurred. */
} velo_file_step_t;

/**
 * @struct velo_file_writer_t
 * @brief Write-all state: the open fd plus the pending (staged) byte buffer.
 *
 * The write counterpart of @ref velo_file_reader_t. Stage bytes into @c buf,
 * then drive @ref velo_file_write_step to drain @c buf[sent..len] to the fd,
 * parking (POLLOUT) on @ref VELO_FILE_WOULDBLOCK. @c sent < @c len means a
 * drain is in progress (resume without re-staging).
 */
typedef struct velo_file_writer {
    int fd;      /**< Open file descriptor (>= 0), or -1. */
    char *buf;   /**< Heap buffer of staged bytes. Owned. */
    size_t len;  /**< Bytes staged. */
    size_t sent; /**< Bytes drained to the fd so far (<= len). */
    size_t cap;  /**< Allocated bytes. */
} velo_file_writer_t;

/**
 * @brief Open @p path for reading and size the initial buffer from its length.
 *
 * POSIX: non-blocking + close-on-exec. Windows: the CRT's low-level open in
 * BINARY mode + non-inheritable (there is no non-blocking mode for a CRT
 * descriptor — see @ref velo_file_read_step). Zero-initialises the reader
 * otherwise. Returns @ref VELO_SUCCESS, or an open failure's kind
 * (@ref VELO_ERROR_FILE_NOT_FOUND .. @ref VELO_ERROR_FILE_NO_SPACE, else
 * @ref VELO_ERROR_FILE_OPEN) / @ref VELO_ERROR_OUT_OF_MEMORY /
 * @ref VELO_ERROR_INVALID_ARGUMENT.
 *
 * @note Both platforms treat the file as a BYTE STREAM: no CRLF translation,
 *       so a length always matches the bytes on disk.
 */
velo_error_code_t velo_file_reader_open(velo_file_reader_t *reader,
                                        const char *path);

/**
 * @brief Read as much as is available into the buffer (growing it as needed).
 *
 * Returns @ref VELO_FILE_DONE at EOF (with a NUL written at @c len),
 * @ref VELO_FILE_WOULDBLOCK if a read would block (the caller should
 * @c VELO_TASK_IO_WAIT on @c reader->fd for @c VELO_IO_READ and call again), or
 * @ref VELO_FILE_ERROR. Re-entrant: resumes from @c reader->len each call.
 * A closed / never-opened reader (@c fd < 0) is @ref VELO_FILE_ERROR.
 *
 * @note ON WINDOWS THIS NEVER RETURNS @ref VELO_FILE_WOULDBLOCK — a CRT
 *       descriptor has no non-blocking mode, so the call blocks instead. Code
 *       that retries a WOULDBLOCK may therefore treat its wait as a no-op
 *       there (see @c velo_lang_file_wait_readable), but must not rely on the
 *       wait to make progress. The flip side: on a PIPE or console this
 *       blocks until the peer closes, not until data arrives.
 */
velo_file_step_t velo_file_read_step(velo_file_reader_t *reader);

/**
 * @brief Read at most @p max bytes (one read call) appended at @c len.
 *
 * The bounded twin of @ref velo_file_read_step: it never loops, so the buffer
 * grows by one chunk at most. Sets @p *got to the bytes appended. DONE with
 * @p *got == 0 is EOF; WOULDBLOCK means park on @c reader->fd and call again
 * (never on Windows, where a read blocks); ERROR covers a closed reader and
 * @p max == 0.
 */
velo_file_step_t velo_file_read_some(velo_file_reader_t *reader, size_t max,
                                     size_t *got);

/**
 * @brief Close the fd and free the buffer. NULL-safe; safe after the buffer was
 *        handed off (set @c reader->buf = NULL to keep it).
 */
void velo_file_reader_close(velo_file_reader_t *reader);

/**
 * @brief Open @p path for writing (truncate, or @p append) on a non-blocking
 * fd.
 *
 * POSIX: O_WRONLY|O_CREAT|(O_TRUNC or O_APPEND)|O_NONBLOCK|O_CLOEXEC.
 * Windows: the CRT equivalents in BINARY mode + non-inheritable. Zeroes the
 * writer otherwise. Returns @ref VELO_SUCCESS or an open failure's kind, as
 * @ref velo_file_reader_open.
 */
velo_error_code_t velo_file_writer_open(velo_file_writer_t *writer,
                                        const char *path, bool append);

/** How @ref velo_file_writer_open_mode treats the file at the path. */
typedef enum velo_file_write_mode {
    VELO_FILE_WRITE_TRUNCATE, /**< create, or truncate an existing file */
    VELO_FILE_WRITE_APPEND,   /**< create, or append to an existing file */
    VELO_FILE_WRITE_EXCLUSIVE /**< create; an existing path fails the open */
} velo_file_write_mode_t;

/**
 * @brief @ref velo_file_writer_open with the create mode and permission
 * spelled out.
 *
 * @p perm is consulted only when the open creates the file; bits above 0777
 * are dropped (no setuid, setgid or sticky bit). POSIX passes it to
 * open(2), so the umask narrows it. Windows honours only the owner-write
 * bit (0200): without it the file is created read-only. EXCLUSIVE never
 * follows a symlink at the leaf (O_EXCL), and refuses a device path, which
 * always exists (@ref VELO_ERROR_FILE_EXISTS, as for any existing path).
 * Returns @ref VELO_SUCCESS, an open failure's kind as
 * @ref velo_file_reader_open, or @ref VELO_ERROR_FILE_DENIED.
 */
velo_error_code_t velo_file_writer_open_mode(velo_file_writer_t *writer,
                                             const char *path,
                                             velo_file_write_mode_t mode,
                                             int perm);

/**
 * @brief Drain the staged bytes (@c buf[sent..len]) to the fd.
 *
 * Returns @ref VELO_FILE_DONE when all staged bytes are written,
 * @ref VELO_FILE_WOULDBLOCK if the write would block (the caller should
 * @c VELO_TASK_IO_WAIT on @c writer->fd for @c VELO_IO_WRITE and call again),
 * or
 * @ref VELO_FILE_ERROR. Re-entrant: resumes from @c writer->sent each call. A
 * regular file never blocks, so it reaches DONE in one pass. A closed writer
 * (@c fd < 0) with bytes still pending is @ref VELO_FILE_ERROR.
 *
 * @note As with @ref velo_file_read_step, ON WINDOWS this never returns
 *       @ref VELO_FILE_WOULDBLOCK.
 */
velo_file_step_t velo_file_write_step(velo_file_writer_t *writer);

/** @brief Close the fd and free the buffer. NULL-safe. */
void velo_file_writer_close(velo_file_writer_t *writer);

/**
 * @brief Open @p path for reading AND writing through one descriptor into
 *        @p *out_fd (POSIX O_RDWR, non-blocking + close-on-exec; Windows
 *        _O_RDWR, binary, non-inheritable), through the --file-root seam.
 *
 * With @p create false the file must exist and keeps its bytes ("r+"), and
 * @p mode is not read. With @p create true @p mode is as for
 * @ref velo_file_writer_open_mode ("w+" TRUNCATE, "x+" EXCLUSIVE, "a+"
 * APPEND: every write lands at the end), and so is @p perm. The offset
 * starts at 0 in every mode, "a+" included. Returns @ref VELO_SUCCESS or an
 * open failure's kind as @ref velo_file_reader_open.
 */
velo_error_code_t velo_file_open_read_write(const char *path, bool create,
                                            velo_file_write_mode_t mode,
                                            int perm, int *out_fd);

/** @brief Up to @p n bytes at @p pos of @p fd into @p buf, leaving the
 *  offset where it was (`pread`; Windows saves and restores the offset).
 *  The count, 0 at or past the end, or -1 with errno set. */
long velo_file_fd_read_at(int fd, int64_t pos, void *buf, size_t n);

/** @brief All @p n bytes of @p buf at @p pos of @p fd, leaving the offset
 *  where it was (`pwrite` in a loop; Windows saves and restores the offset).
 *  0, or -1 with errno set. */
int velo_file_fd_write_at(int fd, int64_t pos, const void *buf, size_t n);

/**
 * @brief Move @p fd's offset to @p pos bytes from the start (`lseek`,
 *        `_lseeki64` on Windows); past the end is allowed.
 * @return VELO_SUCCESS; VELO_ERROR_FILE_NOT_SEEKABLE when the descriptor has
 *         no position (a pipe, a socket, a terminal); VELO_ERROR_FILE_OPEN for
 *         any other refusal (a position the file system cannot hold).
 */
velo_error_code_t velo_file_fd_seek(int fd, int64_t pos);

/** @brief @p fd's offset, or -1 when the descriptor has no position. */
int64_t velo_file_fd_tell(int fd);

/** @brief Does @p fd name a regular file (`fstat`'s `S_ISREG`)? */
bool velo_file_fd_is_regular(int fd);

/** @brief A second descriptor for @p fd's open file, sharing its offset
 *  (`dup`; close-on-exec on POSIX): what an offloaded job reads or writes
 *  through, so a close of @p fd meanwhile cannot pull it from under the job.
 *  -1 with errno set. On Windows a pipe end (velo_ipc_fd_is_pipe) has no CRT
 *  descriptor: -1 (EBADF), and the caller works on @p fd itself. */
int velo_file_fd_dup(int fd);

/** @brief Close a descriptor from @ref velo_file_fd_dup. -1 is ignored. */
void velo_file_fd_close(int fd);

/** @brief Close @p fd, answering what `close` reports: VELO_SUCCESS (-1
 *  included) or an IoError code (@ref velo_file_errno_code). The
 *  descriptor is gone either way. */
velo_error_code_t velo_file_fd_close_checked(int fd);

/** @brief Flush @p fd's written bytes to the disk (`fsync`; Windows
 *  `_commit`): VELO_SUCCESS or an IoError code. A file system that cannot
 *  sync (`EINVAL`) answers VELO_SUCCESS: it has nothing more to give. */
velo_error_code_t velo_file_fd_sync(int fd);

/** @brief Try to take an ADVISORY lock on the whole file open at @p fd,
 *  shared or exclusive, without waiting: VELO_SUCCESS with @p *busy set when
 *  another holder has a conflicting one, else VELO_SUCCESS (taken) or an
 *  IoError code. The lock belongs to the open file description (POSIX
 *  `flock`): a duplicate shares it, another open of the path does not, and
 *  the last close drops it. What a conversion of a lock already held
 *  leaves after a busy answer is platform-defined (Linux drops the old
 *  lock, the BSDs keep it, Windows does not convert at all): unlock first.
 *  Windows takes `LockFileEx` on the one byte at 2^63-1, which no read or
 *  write touches, so the lock stays advisory there too. */
velo_error_code_t velo_file_fd_try_lock(int fd, bool shared, bool *busy);

/** @brief Drop @p fd's lock from velo_file_fd_try_lock; none held is
 *  VELO_SUCCESS. */
velo_error_code_t velo_file_fd_unlock(int fd);

/** @brief Map the whole regular file open at @p fd, shared, readable and
 *  with @p writable writable too, at its size now: @p *base and @p *len,
 *  or NULL and 0 for an empty file (no error). VELO_SUCCESS or an IoError
 *  code; the descriptor's own access decides what can map. The first call
 *  installs a process-wide SIGBUS handler (POSIX) that chains every fault
 *  outside velo_file_map_copy to the action it replaced; an embedder that
 *  installs its own SIGBUS handler afterwards must chain to that one. */
velo_error_code_t velo_file_map(int fd, bool writable, void **base,
                                size_t *len);

/** @brief Drop a mapping from velo_file_map; a NULL @p base is
 *  VELO_SUCCESS. */
velo_error_code_t velo_file_unmap(void *base, size_t len);

/** @brief Ask the system to write a writable mapping's changed pages back,
 *  without waiting (`msync(MS_ASYNC)`, `FlushViewOfFile`); a following
 *  velo_file_fd_sync makes them durable. */
velo_error_code_t velo_file_map_flush(void *base, size_t len);

/** @brief Copy @p n bytes from @p src to @p dst, one of which lies in the
 *  mapping [@p map_base, @p map_base + @p map_len): VELO_SUCCESS, or
 *  VELO_ERROR_FILE_OPEN when the file shrank under the mapping (a SIGBUS
 *  in the range, caught on POSIX; Windows forbids the truncation). */
velo_error_code_t velo_file_map_copy(void *dst, const void *src, size_t n,
                                     const void *map_base, size_t map_len);

/** @brief The IoError code of docs/file-api-design.md 4.5 for the errno
 *  @p err (@ref VELO_ERROR_FILE_NO_SPACE for `ENOSPC`, ...), else
 *  @ref VELO_ERROR_FILE_OPEN. */
velo_error_code_t velo_file_errno_code(int err);

/** @brief One blocking read of up to @p n bytes at @p fd's offset: the count,
 *  0 at the end, or -1 with errno set. */
long velo_file_fd_read(int fd, void *buf, size_t n);

/** @brief Like @ref velo_file_fd_read, but never waits for the disk: -2 when
 *  the bytes are not already in memory, or when the platform cannot tell
 *  (Linux `preadv2` with `RWF_NOWAIT`; every other platform answers -2, as
 *  every platform does under `VELO_FILE_NOWAIT=0`). */
long velo_file_fd_read_nowait(int fd, void *buf, size_t n);

/** @brief @ref velo_file_fd_read_nowait at @p pos, leaving the offset alone
 *  (@ref velo_file_fd_read_at's twin). */
long velo_file_fd_read_at_nowait(int fd, int64_t pos, void *buf, size_t n);

/** @brief All @p n bytes of @p buf at @p fd's offset, blocking: 0, or -1 with
 *  errno set. */
int velo_file_fd_write_all(int fd, const void *buf, size_t n);

/** @brief For a regular file @p fd, make the next read ask the file again
 *  after it answered its end, so bytes appended since are read: true. False
 *  for any other descriptor, whose end of input stays. (The Windows CRT
 *  remembers an end of input until a seek; POSIX remembers none.) */
bool velo_file_fd_reread(int fd);

/**
 * @brief Read the whole file at @p path into one heap buffer, cooperatively.
 *
 * Runs the @ref velo_file_reader_t coroutine to completion on a private
 * single-core engine (so a slow/pipe source parks rather than blocking the
 * caller's thread), then transfers buffer ownership to @p *out_buf
 * (NUL-terminated, length in @p *out_len; the caller @c free()s it). On any
 * error @p *out_buf is NULL and the error code is returned.
 *
 * @note Must be called from a thread NOT already attached to a scheduler (it
 *       does its own @c velo_worker_attach + @c velo_engine_run), e.g. from
 *       @c main — not from inside a running task. A task that needs to load a
 *       file from within its own @c run_fn uses @ref velo_file_reader_t
 *       directly.
 * @note THE RULE ABOVE STANDS, but breaking it does not CORRUPT the caller:
 *       the calling thread's scheduler binding is saved around the private
 *       boot and put back. What that does
 *       NOT make safe is the nested engine itself, which is still re-entrant
 *       into the scheduler machinery; see the implementation's own comment.
 */
velo_error_code_t velo_file_read_all(const char *path, char **out_buf,
                                     size_t *out_len);

/** The longest path @ref velo_file_stat will consider. Windows' own limit for
 *  a non-`\\?\` path is 260; this is generous of that and bounded so the
 *  Windows arm can normalize a trailing separator in a stack buffer. */
#define VELO_FILE_PATH_MAX 4096

/**
 * @brief What a path names, filled by @ref velo_file_stat.
 *
 * A single struct rather than four predicates, so a C caller asking "does it
 * exist and how big is it" pays for one `stat` and cannot see two answers from
 * a file that changed in between. NOTE the velo-level API above this does NOT
 * inherit that: `velo_nat_ret_t` has no struct return, so `path.exists` and
 * friends are four separate bindings and each makes its own call. The property
 * is real here and stops at the language boundary.
 */
typedef struct velo_file_info {
    bool exists;  /**< The path resolves to something. */
    bool is_dir;  /**< …and that something is a directory. */
    bool is_file; /**< …and that something is a regular file. */
    int64_t size; /**< Bytes, for a regular file; 0 otherwise. */
} velo_file_info_t;

/**
 * @brief Fill @p out with what @p path names. Returns VELO_SUCCESS whether or
 *        not the path exists — a MISSING path is an answer, not an error, so
 *        `exists == false` is the normal negative result and a non-SUCCESS
 *        return means the query itself could not be made.
 *
 * Implemented on POSIX with `stat` and on Windows with `_stat64`, which is why
 * this lives beside the file layer's other two-armed primitives rather than in
 * the language: the arms are the same shape as @ref velo_file_reader_open's.
 */
velo_error_code_t velo_file_stat(const char *path, velo_file_info_t *out);

/**
 * @brief Like @ref velo_file_stat, but honours the --file-root sandbox
 * (backlog #80 slice 80-1's S1 follow-up): the `path` module's
 * exists/is_file/is_dir/size family (both backends, via
 * `velo_pathlang_stat`) calls this instead of @ref velo_file_stat directly
 * — the direct call was a THIRD, unguarded filesystem entry point a
 * sandboxed program could use to probe the existence/type/size of ANY host
 * path, missed by the original design census.
 *
 * With no root active this is exactly @ref velo_file_stat. With a root
 * active, an absolute path or a relative one that resolves OUTSIDE the root
 * answers exactly as an absent path would (@p out zeroed, still
 * @ref VELO_SUCCESS) — matching the `path.*` family's own existing
 * contract (its callers already discard @ref velo_file_stat's return code
 * today, so a stat failure was already invisible to the language) rather
 * than inventing a new fallible surface for four plain bool/int natives.
 * A path that cannot be readied against the session (too long, or out of
 * memory) answers the same way.
 *
 * Always uses the portable resolve-then-prefix-check, even where the OPEN
 * seam is kernel-enforced: this is a metadata query, never a content
 * read/write, so the TOCTOU window an actual open() must close does not
 * apply the same way — the worst a race can leak is one already-transient
 * fact, not file content.
 */
velo_error_code_t velo_file_stat_rooted(const char *path,
                                        velo_file_info_t *out);

/**
 * @brief Is @p path ITSELF a symbolic link (on Windows, any reparse point)?
 * Never follows the link, unlike @ref velo_file_stat. A missing path, NULL,
 * and (under the --file-root sandbox) any path @ref velo_file_stat_rooted
 * answers as absent all answer false, so a sandboxed caller learns nothing
 * it could not learn from the stat family.
 */
bool velo_file_is_symlink_rooted(const char *path);

/** What a path or descriptor names, in @ref velo_file_meta_t. The numbers
 *  are `fs.FileType`'s (stdlib/fs.velo). */
typedef enum velo_file_type {
    VELO_FILE_TYPE_FILE = 0,    /**< A regular file. */
    VELO_FILE_TYPE_DIR = 1,     /**< A directory. */
    VELO_FILE_TYPE_SYMLINK = 2, /**< A symbolic link (Windows: any reparse
                                     point), asked about without following. */
    VELO_FILE_TYPE_OTHER = 3    /**< A device, a FIFO, a socket, a pipe. */
} velo_file_type_t;

/** @brief One stat of a path or descriptor: `fs.Stat`'s fields. */
typedef struct velo_file_meta {
    velo_file_type_t type;
    int64_t size;        /**< Bytes (Windows: 0 for a directory). */
    int64_t modified_ns; /**< Last modification, ns since the Unix epoch. */
    int perm;            /**< The mode's permission bits (`07777`); Windows
                              reports 0444 or 0666, plus 0111 for a
                              directory. */
} velo_file_meta_t;

/**
 * @brief Stat @p path through the --file-root sandbox, following a final
 * symbolic link when @p follow, else reporting the link itself (`lstat`).
 *
 * Unlike @ref velo_file_stat_rooted, a failure is an answer: an IoError code
 * of docs/file-api-design.md 4.5 (@ref VELO_ERROR_FILE_NOT_FOUND,
 * @ref VELO_ERROR_FILE_PERMISSION, ...), and a path the sandbox refuses
 * (absolute, or resolving outside the root) is @ref VELO_ERROR_FILE_DENIED.
 * Linux's kernel arm resolves beneath the root's descriptor (`openat2`,
 * `O_PATH`, `RESOLVE_BENEATH`); the other arms resolve, then check
 * (docs/file-root.md's 80-2 note), and Windows refuses to follow a reparse
 * point under a root. @p out is zeroed on a failure. Safe on any thread.
 */
velo_error_code_t velo_file_meta_rooted(const char *path, bool follow,
                                        velo_file_meta_t *out);

/** @brief Stat the open descriptor @p fd (`fstat`); a pipe or a terminal is
 *  @ref VELO_FILE_TYPE_OTHER. VELO_SUCCESS or an IoError code. */
velo_error_code_t velo_file_fd_meta(int fd, velo_file_meta_t *out);

/**
 * @brief What a relative path a mutation names resolves against: a
 * directory held open (POSIX) and its absolute text (docs/file-api-design.md
 * 7.8, the seam a session's cwd fills, docs/os-api-design.md 7.1).
 *
 * A NULL base is the running task's session's cwd (velo/session.h): the
 * process cwd for the default session, or under an active --file-root the
 * root and the session's view, beneath which every path resolves. The base
 * is a cwd only and confines nothing; a session's own root is a separate
 * field (docs/file-api-design.md 7.8). A non-NULL base
 * under an active root is refused (VELO_ERROR_INVALID_ARGUMENT) until
 * sessions define it; a session under a root joins its root-relative cwd
 * into the path and passes NULL. The caller keeps the base alive and its
 * descriptor open for the call. An absolute path never reads the base.
 */
typedef struct velo_file_base {
    int dirfd;       /**< POSIX: an open directory (`O_PATH` on Linux);
                          unused on Windows. */
    const char *dir; /**< Its absolute text: Windows joins a relative path
                          to it; POSIX only for a by-name call (resolve
                          with no root, the arms without `O_PATH`). */
} velo_file_base_t;

/**
 * @brief Make the directory @p path with permission @p perm (less the
 * umask; Windows ignores it). An existing path is VELO_ERROR_FILE_EXISTS,
 * unless @p parents, which also makes each missing ancestor (with @p perm)
 * and succeeds when @p path is already a directory.
 *
 * Every mutation below answers VELO_SUCCESS or an IoError code of
 * docs/file-api-design.md 4.5. Under an active root it opens the PARENT
 * beneath the root (Linux: `openat2` `RESOLVE_BENEATH`; elsewhere resolve,
 * then check) and acts on the leaf with the `*at` call, so a leaf symbolic
 * link is never followed; an absolute path, or one leaving the root, is
 * VELO_ERROR_FILE_DENIED. Windows checks the parent's final path, its
 * reparse points resolved. A path ending in `.` or `..` (on Windows any
 * name of dots and spaces) names no entry to act on: VELO_ERROR_FILE_OPEN
 * (here VELO_ERROR_FILE_EXISTS). Safe on any thread.
 */
velo_error_code_t velo_file_make_dir_at(const velo_file_base_t *base,
                                        const char *path, bool parents,
                                        int perm);

/** @brief Remove the EMPTY directory @p path (`unlinkat` `AT_REMOVEDIR`):
 *  one with entries is VELO_ERROR_FILE_NOT_EMPTY, a link or a file
 *  VELO_ERROR_FILE_NOT_DIR. */
velo_error_code_t velo_file_remove_dir_at(const velo_file_base_t *base,
                                          const char *path);

/** @brief Remove the file, or the symbolic link itself, at @p path: a
 *  directory is VELO_ERROR_FILE_IS_DIR, and a path ending in a separator
 *  never names a file (VELO_ERROR_FILE_NOT_DIR). Windows answers
 *  VELO_ERROR_FILE_PERMISSION for a file another handle holds open or a
 *  read-only one. */
velo_error_code_t velo_file_remove_file_at(const velo_file_base_t *base,
                                           const char *path);

/**
 * @brief Rename @p src to @p dst, replacing an existing @p dst (Windows
 * `MoveFileExA` `MOVEFILE_REPLACE_EXISTING`). Across file systems it is
 * VELO_ERROR_FILE_OPEN and nothing moves: it never copies. Windows cannot
 * replace a directory (VELO_ERROR_FILE_PERMISSION). When @p at_dst
 * is not NULL it is set true when the failure is @p dst's (its directory
 * missing or refused), false otherwise.
 */
velo_error_code_t velo_file_rename_at(const velo_file_base_t *base,
                                      const char *src, const char *dst,
                                      bool *at_dst);

/**
 * @brief Copy the regular file @p src's bytes to @p dst, created or
 * truncated, and give @p dst @p src's permission bits (`0777`; Windows its
 * read-only attribute). A directory @p src is VELO_ERROR_FILE_IS_DIR, any
 * other non-regular one VELO_ERROR_FILE_OPEN, as is a copy of a file onto
 * itself (which leaves it intact). Both ends open as a file open does, a
 * link followed within the root. A copy that fails part way leaves @p dst
 * partly written. @p at_dst as in @ref velo_file_rename_at.
 */
velo_error_code_t velo_file_copy_file_at(const velo_file_base_t *base,
                                         const char *src, const char *dst,
                                         bool *at_dst);

/**
 * @brief Make @p len bytes of @p bytes the whole content of the file at
 * @p path.
 *
 * @p atomic writes a new file `.<name>.<random>.tmp` beside @p path
 * (`O_EXCL`), syncs it and renames it over @p path (Windows `MoveFileExA`
 * `REPLACE_EXISTING | WRITE_THROUGH`), so a reader sees the old content or
 * the new, never part; the temporary is removed when a step fails (a
 * process killed mid-write leaves it). The directory is not synced, so
 * after a power loss the rename may not have happened. It
 * replaces what @p path names, a link itself included (never written
 * through); an existing regular file keeps its permission bits, anything
 * else gets @p perm (less the umask). A directory is
 * VELO_ERROR_FILE_IS_DIR, a device, FIFO or socket VELO_ERROR_FILE_OPEN.
 * Without @p atomic the file is opened as a file open does (a link
 * followed within the root), created with @p perm or truncated, and
 * written in place. @p perm is within 0777; Windows keeps only its
 * owner-write bit (without it the file is read-only) and cannot replace a
 * read-only file (VELO_ERROR_FILE_PERMISSION). Confinement as for the
 * mutations above. Safe on any thread.
 */
velo_error_code_t velo_file_write_file_at(const velo_file_base_t *base,
                                          const char *path, const void *bytes,
                                          size_t len, int perm, bool atomic);

/** @brief Append @p len bytes of @p bytes at the end of the file at
 *  @p path, created (0644 less the umask) when absent, opened as
 *  @ref velo_file_write_file_at opens without atomic. */
velo_error_code_t velo_file_append_file_at(const velo_file_base_t *base,
                                           const char *path, const void *bytes,
                                           size_t len);

/**
 * @brief Set the permission bits of what @p path names to @p perm (within
 * `07777`), following a final symbolic link (`chmod`). Windows has only the
 * read-only attribute, set when @p perm lacks the owner-write bit `0200`
 * and cleared when it has it, on the leaf itself (a link is not followed).
 *
 * Under an active root the whole path, a final link included, resolves
 * beneath the root (Linux: `openat2` `O_PATH` `RESOLVE_BENEATH`, then the
 * descriptor itself, through its own name or `fchmodat2`, else
 * VELO_ERROR_FILE_DENIED; without `O_PATH`, the fallback mechanism's resolve,
 * then check), so a link leading out of it is VELO_ERROR_FILE_DENIED and
 * nothing outside changes. In a
 * World it is refused (VELO_ERROR_FILE_SIMULATED). Safe on any thread.
 */
velo_error_code_t velo_file_chmod_at(const velo_file_base_t *base,
                                     const char *path, int perm);

/**
 * @brief The target text of the symbolic link @p path into @p out (@p cap
 * bytes), the link itself read and never followed (`readlinkat` on its
 * parent, opened beneath an active root). Anything but a link, or a
 * target that does not fit, is VELO_ERROR_FILE_OPEN. Windows reads a
 * symbolic link's reparse point (its print name, as UTF-8); a junction or
 * any other reparse tag is VELO_ERROR_FILE_OPEN too. A World's overlay
 * models no link: refused there (VELO_ERROR_FILE_SIMULATED).
 */
velo_error_code_t velo_file_readlink_at(const velo_file_base_t *base,
                                        const char *path, char *out,
                                        size_t cap);

/**
 * @brief The bytes free to the caller on the file system holding @p path
 * into @p out (`statvfs` `f_bavail * f_frsize`; Windows
 * `GetDiskFreeSpaceExA`'s caller figure, for a file its directory's).
 * @p path must exist; a final link is followed beneath an active root as
 * @ref velo_file_chmod_at follows it (Windows under a root refuses a
 * reparse point at the leaf: VELO_ERROR_FILE_DENIED, as
 * @ref velo_file_meta_rooted does). A World's overlay models no disk:
 * refused there.
 */
velo_error_code_t velo_file_disk_free_at(const velo_file_base_t *base,
                                         const char *path, int64_t *out);

/**
 * @brief The canonical absolute path @p path names into @p out (@p cap
 * bytes): every link and `..` resolved, so it must exist (`realpath`;
 * Windows the final path of a handle, without its `\\?\` prefix).
 *
 * Under an active root the answer is the path BENEATH the root, led by `/`
 * (the root itself is "/"), as os.getcwd reads there: nothing of where the
 * root lies is told, and a path whose resolution leaves the root is
 * VELO_ERROR_FILE_DENIED whether or not its target exists (Linux resolves
 * through `openat2` `RESOLVE_BENEATH`; Windows refuses a reparse point at
 * the leaf, as @ref velo_file_meta_rooted does). A World's overlay is
 * refused.
 */
velo_error_code_t velo_file_resolve_at(const velo_file_base_t *base,
                                       const char *path, char *out, size_t cap);

/**
 * @brief Resolve @p path against the --file-root sandbox for a caller that
 * needs the validated PATH STRING itself, not an open fd (backlog #80 slice
 * 80-2: AF_UNIX `bind(2)`/`connect(2)` — @c velo_ipc_listen / @c
 * velo_ipc_connect — have no `*at()`-style beneath-root primitive the way
 * @ref velo_file_root_open's `openat2` arm gives an actual file open). This
 * is why that kernel-enforced mechanism is NOT reused here: this call always
 * runs the portable resolve-then-prefix-check, on EVERY platform, even where
 * the open seam is kernel-enforced — it is resolve-then-use (a TOCTOU-shaped
 * check) by construction, not a degraded fallback. Documented, not silently
 * weaker: see `docs/file-root.md`'s 80-2 note.
 *
 * With no root active, @p out receives @p path unchanged (today's
 * behaviour, byte for byte). With a root active: an absolute @p path is
 * refused (@ref VELO_ERROR_FILE_DENIED, DEC-80-4); a relative one is joined
 * against the root and checked with the same symlink policy
 * @ref velo_file_root_open's own @p for_create selects — @c true is the
 * `bind()`-style case (the leaf may not exist yet; an existing SYMLINK at
 * the leaf is DENIED outright rather than followed, mirroring that
 * function's B1 fix), @c false is the `connect()`-style case (the leaf must
 * already resolve to something under the root, symlink followed). On
 * success @p out receives the JOINED path — unresolved, the same string
 * @ref velo_file_root_open would itself ultimately open — so a fresh
 * `bind()` still creates its node at the intended location rather than
 * wherever a symlink chain resolved to.
 *
 * @return @ref VELO_SUCCESS; @ref VELO_ERROR_FILE_DENIED (absolute, or
 *         resolves outside the root); @ref VELO_ERROR_FILE_OPEN or an open
 *         failure's kind (the join or a resolve step itself failed — an
 *         absurd length, or a missing parent directory:
 *         @ref VELO_ERROR_FILE_NOT_FOUND); or
 *         @ref VELO_ERROR_INVALID_ARGUMENT if @p path or @p out is NULL, or
 *         @p out_cap is too small for the result.
 */
velo_error_code_t velo_file_root_resolve_path(const char *path, bool for_create,
                                              char *out, size_t out_cap);

/**
 * @brief Configure (or, with @p path @c NULL, clear) the file-root sandbox
 * that @ref velo_file_reader_open and @ref velo_file_writer_open enforce —
 * the two opens the domain.velo LANGUAGE surface reaches (backlog #80 slice
 * 80-1; see @c docs/file-root.md for the full design and DEC-80-* rulings).
 * Velo's own io (the loader reading `.velo` source, `--emit-c` writing
 * output, the log file, plugin `dlopen`s) is exempt by design — the
 * sandbox governs what a velo PROGRAM can reach, not whether velo can
 * compile it.
 *
 * Once a root is set: a RELATIVE path passed to the two opens resolves
 * against the root (never the process's own cwd), and an ABSOLUTE path is
 * refused outright with @ref VELO_ERROR_FILE_DENIED — there is no root-
 * relative rebasing (v1 has no cwd notion; see the design doc's DEC-80-4).
 * `NULL` (no root ever set) is today's behaviour, byte for byte.
 *
 * The call OPENS AND VALIDATES the root immediately (fail fast: a bad
 * `--file-root` argument is reported at startup, not at the first file a
 * program happens to touch), and — on Linux — HOLDS it open as a directory
 * fd for as long as the root stays set. This is the seam's string-driven
 * config style (the @ref velo_log_set_destination precedent): the CLI
 * calls it from `main`, before @c velo_init(), so no task can observe an
 * unconfigured window.
 *
 * A generated NATIVE program (which links this same core file layer but
 * parses no velo CLI) has no call site for this function; instead, the
 * first open either function reaches consults the `VELO_FILE_ROOT`
 * environment variable itself, exactly once, IF this function was never
 * called first — an explicit call (including an explicit @c NULL) always
 * wins over the environment (DEC-80-5).
 *
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_FILE_OPEN if @p path does
 *         not name an openable directory (the root is left cleared, i.e.
 *         unrestricted, on failure — never half-configured).
 */
velo_error_code_t velo_file_set_root(const char *path);

/**
 * @brief True once a file-root sandbox is active (set programmatically, or
 * resolved from `VELO_FILE_ROOT` by a prior open). Does NOT itself trigger
 * the lazy environment check — call after at least one of the two opens (or
 * @ref velo_file_set_root) if that distinction matters to the caller.
 */
bool velo_file_root_active(void);

/**
 * @brief Runs the lazy `VELO_FILE_ROOT` check now.
 *
 * For a path that opens no file and must still honour the sandbox: call it
 * before @ref velo_file_root_active.
 */
void velo_file_root_resolve(void);

/**
 * @brief True when the ACTIVE root (see @ref velo_file_root_active) is
 * enforced by the kernel (Linux `openat2`/`RESOLVE_BENEATH`) rather than the
 * path-checked fallback every other platform (and a pre-5.6-kernel Linux)
 * uses. Meaningless when no root is active. Exposed so a diagnostic (or a
 * test) can say which mechanism actually ran instead of assuming.
 */
bool velo_file_root_is_kernel_enforced(void);

/**
 * @brief TEST SEAM: makes the next @p count kernel-enforced `openat2`
 * attempts beneath the root (a retry is an attempt) answer EAGAIN, as a
 * rename or mount racing a `..` of the walk does; each is retried like a
 * real one. 0 restores the kernel's own answers. Only the Linux kernel arm
 * reads it; elsewhere it does nothing.
 */
void velo_file_root_set_resolve_races(int count);

/**
 * @struct velo_dir_entry_t
 * @brief One directory entry, as @ref velo_file_readdir_rooted reports it.
 */
typedef struct velo_dir_entry {
    char *name;  /**< Heap, owned, NUL-terminated. Never "." or "..". */
    bool is_dir; /**< See @ref velo_file_readdir_rooted's TYPE note. */
    /** The entry's own type, never its target's (the same TYPE note): a
     *  link is @ref VELO_FILE_TYPE_SYMLINK. */
    velo_file_type_t type;
} velo_dir_entry_t;

/**
 * @struct velo_dir_listing_t
 * @brief A directory's listing (backlog #80 slice 80-3): dynamically sized,
 * filled by @ref velo_file_readdir_rooted and released by
 * @ref velo_file_dir_listing_free.
 */
typedef struct velo_dir_listing {
    velo_dir_entry_t
        *entries; /**< Heap array, NULL iff @c count == 0. Owned. */
    size_t count;
} velo_dir_listing_t;

/**
 * @brief List @p path's entries (every name but "." and ".."), honouring the
 * --file-root sandbox exactly as @ref velo_file_reader_open does (backlog #80
 * slice 80-3) — the language surface's `path.dir_request` (the `ls` shell
 * command's whole implementation) is the one caller.
 *
 * ENFORCEMENT IS THE SAME TIERED MECHANISM A FILE OPEN GETS, reused rather
 * than re-derived: on Linux this opens the directory itself through
 * @ref velo_file_root_open (the same chokepoint @ref velo_file_reader_open
 * calls) with `O_DIRECTORY`, so a kernel-enforced root gets a
 * `openat2`/`RESOLVE_BENEATH` beneath-root open with NO TOCTOU window before
 * `fdopendir` turns the already-safe fd into a stream — unlike backlog #80
 * slice 80-2's AF_UNIX sockets, which have no `*at()`-style primitive at all,
 * a DIRECTORY OPEN does, so this is not the same permanent gap: it inherits
 * whichever arm the active root actually runs, kernel-enforced or the
 * portable resolve-then-prefix-check fallback (same caveat as every other
 * fallback use in this file — see @ref velo_file_set_root's doc comment).
 * `for_create` is `false`: the target must already exist and resolve to
 * something under the root, a SYMLINK AT THE LEAF followed and then
 * prefix-checked — so `ls` of a symlink pointing outside the root is refused
 * exactly like reading through one is (the fallback arm's realpath resolves
 * it before comparing; the kernel arm's `RESOLVE_BENEATH` refuses the
 * resolution itself, `EXDEV`).
 *
 * TYPE IS NEVER RESOLVED THROUGH A SYMLINK, deliberately, and this is
 * NARROWER than the leaf check above: `is_dir` reflects the directory
 * ENTRY's own reported type (POSIX `d_type`; Windows' reparse-point-inclusive
 * `dwFileAttributes`, which describes the reparse point node itself, never
 * its target) and NEVER a `stat()` that would resolve a symlink to somewhere
 * this call has not itself checked. A symlink entry, or one whose type the
 * filesystem does not report (`DT_UNKNOWN`), answers `is_dir = false`; `type`
 * is then asked of the entry itself (`fstatat` beneath the opened directory,
 * `AT_SYMLINK_NOFOLLOW`), which follows nothing either.
 * Without this, a symlink planted INSIDE the root pointing at a directory
 * OUTSIDE it would let a sandboxed program learn "that outside path exists
 * and is a directory" merely by listing the directory containing it, with no
 * open of its own — a narrower, cheaper probe than the leaf-escape case
 * above but the same class of leak.
 *
 * @return @ref VELO_SUCCESS with @p out filled (possibly to 0 entries — an
 *         empty directory is a normal answer, not an error);
 *         an open failure's kind as @ref velo_file_reader_open (missing
 *         path, not a directory, ...); @ref VELO_ERROR_FILE_DENIED (an absolute
 *         path, or one that resolves outside an active root);
 *         @ref VELO_ERROR_OUT_OF_MEMORY; or @ref VELO_ERROR_INVALID_ARGUMENT
 *         if @p path or @p out is NULL. @p out is always zeroed first, so a
 *         failed call never reports its input's stale contents.
 */
velo_error_code_t velo_file_readdir_rooted(const char *path,
                                           velo_dir_listing_t *out);

/** @brief Free every name @p listing owns and zero it. NULL-safe. */
void velo_file_dir_listing_free(velo_dir_listing_t *listing);

/** A whole-tree call's stop test (@ref velo_file_walk_rooted,
 *  @ref velo_file_remove_tree_at), asked before each step: true stops the
 *  call, whose answer is then VELO_ERROR_FILE_OPEN and meaningless (an
 *  abandoned offload job's, which nobody reads). */
typedef bool (*velo_file_stop_fn)(void *arg);

/**
 * @brief Every entry beneath the directory @p path (`fs.walk`), pre-order (a
 * directory before its contents), sorted by name bytes within each
 * directory, into @p out: each name relative to @p path and joined by `/` on
 * every platform, each type the entry's own (a link is
 * @ref VELO_FILE_TYPE_SYMLINK and is never entered).
 *
 * @p path itself opens as @ref velo_file_readdir_rooted opens it (through
 * the --file-root sandbox, a final link followed); beneath it POSIX enters
 * each directory with `openat` `O_NOFOLLOW` under its parent's descriptor,
 * Windows (and a World's overlay) lists each by path through the same
 * checks. A directory that cannot be read fails the whole walk. One
 * descriptor is held per level of depth. @p stop (NULL: never) is asked
 * before each step.
 *
 * @return VELO_SUCCESS with @p out filled (free it with
 *         @ref velo_file_dir_listing_free), or the first failure's IoError
 *         code with @p out empty.
 */
velo_error_code_t velo_file_walk_rooted(const char *path,
                                        velo_file_stop_fn stop, void *stop_arg,
                                        velo_dir_listing_t *out);

/**
 * @brief Remove the directory @p path and everything beneath it
 * (`fs.remove_tree`), never following a symbolic link: a link inside the
 * tree is removed as itself, its target untouched.
 *
 * POSIX opens the PARENT as every mutation does (velo_file_make_dir_at),
 * then enters @p path and each directory beneath it with `openat`
 * `O_DIRECTORY | O_NOFOLLOW` under its parent's descriptor, `unlinkat` on
 * each leaf and `AT_REMOVEDIR` on the way out, so a directory swapped for a
 * link mid-walk is removed as the link. Windows removes by path, each call
 * checked as velo_file_remove_file_at's is: a junction or a symbolic link
 * is removed as a reparse point and never entered, a directory that is one
 * by the time it is listed is removed as one, and a read-only entry loses
 * the attribute first; a junction swapped in between that check and the
 * listing is followed (no handle-relative walk there yet). @p path a file or a
 * link is VELO_ERROR_FILE_NOT_DIR; a file system's root, `.` or `..` is
 * VELO_ERROR_FILE_OPEN. The first failure stops it and answers; what was
 * removed stays removed. An entry already gone is not a failure. @p stop
 * (NULL: never) is asked before each step.
 */
velo_error_code_t velo_file_remove_tree_at(const velo_file_base_t *base,
                                           const char *path,
                                           velo_file_stop_fn stop,
                                           void *stop_arg);

#endif /* VELO_FILE_H */
