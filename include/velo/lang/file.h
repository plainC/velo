/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file.h
 * @brief domain.velo file value: cooperative read/write over a file or stdin.
 *
 * A `File` (VELO_LANG_FILE) wraps the cooperative @ref velo_file_reader_t /
 * @ref velo_file_writer_t primitives (velo/file.h) plus a read cursor.
 * `open(path)` binds a reader over a non-blocking fd; `read`/`readline`/`lines`
 * drive it. `open(path, "w"/"a")` binds a writer over a non-blocking fd;
 * `write`/`print(…, file=f)` stage bytes and drain them. Because the fd is
 * non-blocking, a read/write of a regular file completes in one step (never
 * parks), while a stdin/pipe/socket read or a full-pipe write returns
 * @ref VELO_FILE_WOULDBLOCK so the bytecode VM parks the task on the fd
 * (`VELO_TASK_IO_WAIT`, on read or write readiness) and resumes; the
 * blocking helpers below drain the fd synchronously where no park is possible.
 *
 * OWNERSHIP DIFFERS BY BACKEND, exactly as velo/lang/socket.h's File/Socket
 * census describes for Socket -- read that doc for the full
 * argument, restated briefly here: the VM keeps ONE pool for the whole run
 * (`velo_lang_vm_t.file_pool`), so a File stays open until the VM itself
 * tears down; the C backend gives every task its OWN embedded pool, closed
 * at THAT task's terminate. A File that crosses a spawn boundary as an
 * argument is therefore MOVED (the checker's rule, `typecheck_expr.c`'s
 * `mark_moved_spawn_args`) -- a rebinding revives the name, but only at
 * the SAME block-nesting level as the move (see socket.h's doc for the
 * path-sensitivity argument in full; `sym_merge` enforces it identically
 * for both types) -- and `velo_lang_file_pool_move` (below) is the
 * native-side mechanics: it relocates the handle's own pool-array slot from
 * the parent's embedded pool to the child's, so exactly one pool ever
 * closes it.
 */
#ifndef VELO_LANG_FILE_H
#define VELO_LANG_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h> /* int64_t */
#include <stdio.h>  /* FILE */

#include "velo/file.h" /* velo_file_reader_t, velo_file_writer_t, _step_t */
#include "velo/lang/cgoffload.h" /* velo_lang_offload_head_t */
#include "velo/lang/faultmsg.h"  /* velo_lang_fault_kind_t */
#include "velo/task_stdio.h"     /* velo_stdio_slot_t, _stream_t, _SLOTS */
#include "velo/types.h"          /* velo_error_code_t */

struct velo_cgstr;
struct velo_future;
struct velo_offload_job;

struct velo_lang_file {
    const void *owner; /**< Minting pool (lifetime domain). MUST be first: the
                          shared velo_lang_obj_header prefix (object.h). */
    velo_file_reader_t reader; /**< fd + growing read buffer (velo/file.h). */
    size_t pos;                /**< Read cursor into reader.buf. */
    velo_file_writer_t writer; /**< fd + pending-write buffer (write mode). */
    bool write_mode; /**< open(p,"w"/"a"): writes use @c writer, not @c reader.
                      */
    bool read_write; /**< open(p,"r+"/"w+"/"x+"/"a+"): @c reader and @c writer
                        share one fd; @c write_mode stays false. */
    bool done;       /**< The reader reached EOF. */
    bool closed;     /**< close() was called (fd/stream released). */
    bool owns_fd; /**< We opened the fd (so we close it); false for a borrowed
                     fd like stdin(). */
    bool pipe;    /**< An end of pipe() or a descriptor slot: EPIPE ends the
                     writer. */
    FILE *stream; /**< A stdout()/stderr() over a `FILE *` slot: a write goes
                     here, in order with `print`, and @c writer stays unused. */
    bool stream_broken; /**< The last write to @c stream met EPIPE. */
    int peer_fd; /**< The writing end pipe_writer() has yet to take, or -1. */
    bool nonblock_deferred; /**< A pipe end still blocking: it turns
                               non-blocking at its first read or write here,
                               so an external child handed it never shares a
                               non-blocking description. */
    /** Read buffers set aside to read again past an end of input or after a
     *  seek: a native read() result may still point into one. Freed with
     *  the File. */
    char **retired;
    size_t nretired;
    bool append;       /**< open(p, "a"/"a+"): every write lands at the end. */
    bool rest_out;     /**< A read-to-EOF result may point into reader.buf: it
                          is retired, never reused, before the next read. */
    int64_t base;      /**< Bytes before reader.buf[0] that this File read: the
                          offset fs.tell answers where the fd has none. */
    int64_t written;   /**< Bytes this File staged for writing: fs.tell's
                          answer for a write end with no offset. */
    int64_t at_status; /**< The last fs._read_at's answer (fslang.h). */
    /** An offloaded read or write of this File's regular file, running or
     *  finished and not yet collected, or NULL (velo/offload.h). It works on
     *  a duplicate descriptor and a buffer of its own, never on the File. */
    struct velo_offload_job *job;
    void *job_ctx; /**< The job's context, read once it has finished. */
    /** A positional `fs` call's job (`read_at`, `write_at`;
     *  velo_lang_offload_hold_fn), held from its submit until its task reads
     *  it, or NULL. One its task abandoned is settled by the next operation:
     *  its write lands first, its read is dropped. */
    struct velo_offload_job *at_job;
    /** `fs.map_file`'s mapping of this File's whole file, or NULL; dropped
     *  by `fs.unmap`, close and the File's free (velo_lang_file_unmap).
     *  Only the task's own thread reads it: no offload job does. */
    void *map_base;
    size_t map_len;   /**< The mapped length: the size at the map. */
    signed char kind; /**< 1 a regular file, -1 not, 0 not yet asked. */
    /** A File from open(): a failed write LATCHES instead of failing
     *  (docs/file-api-design.md 4.3). Never a pipe() end, a stdio slot or a
     *  bound descriptor. */
    bool latches;
    bool map_writable; /**< Mapped writable: `fs.write_at` stores here. */
    /** The latched write error, an IoError code, or VELO_SUCCESS: while it
     *  is set later writes are dropped. close(), a `with` exit, fs.sync and
     *  fs.close_checked consume it. */
    velo_error_code_t write_error;
    /** The `fs` lock this File holds: a VELO_FSLANG_LOCK_* value
     *  (fslang.h). */
    signed char lock_held;
};

typedef struct velo_lang_file_pool {
    struct velo_lang_file **items;
    size_t count;
    size_t cap;
    /** The File @ref velo_lang_file_slot answers for each stdio slot, NULL
     *  until the first call; one of @c items, cleared when it leaves them. */
    struct velo_lang_file *slot_file[VELO_STDIO_SLOTS];
    /** The slot's stream when @c slot_file was bound (NULL: the default),
     *  one reference held while @c slot_file is set, so the address cannot
     *  name a later stream. */
    velo_stdio_stream_t *slot_stream[VELO_STDIO_SLOTS];
} velo_lang_file_pool_t;

/** Drop @p f's mapping (`fs.unmap`); none is VELO_SUCCESS. */
velo_error_code_t velo_lang_file_unmap(struct velo_lang_file *f);

/** Allocate an unopened File (fd = -1), owned by @p pool. NULL on OOM. */
struct velo_lang_file *velo_lang_file_new(velo_lang_file_pool_t *pool);

/** Release a just-minted File whose open FAILED — a failed open() is the
 *  loopable expected-error path (`File ! IoError`), so the handle must not
 *  accumulate in @p pool until task teardown. Pops @p f if it is the
 *  pool's last slot (it always is from the open paths) and frees it.
 *  NULL-safe. */
void velo_lang_file_pool_drop(velo_lang_file_pool_t *pool,
                              struct velo_lang_file *f);

/** Open @p path for reading into @p f (non-blocking). Maps to a velo error. */
velo_error_code_t velo_lang_file_open(struct velo_lang_file *f,
                                      const char *path);

/** What an `open()` mode string asks for: the one reading both backends and
 *  the checker's literal-mode diagnostic share. */
typedef enum velo_lang_open_mode {
    VELO_LANG_OPEN_BAD = 0,     /**< not a mode: a fault, or a compile error */
    VELO_LANG_OPEN_READ,        /**< "r" */
    VELO_LANG_OPEN_WRITE,       /**< "w": create or truncate */
    VELO_LANG_OPEN_APPEND,      /**< "a": create or append */
    VELO_LANG_OPEN_EXCLUSIVE,   /**< "x": create; an existing path is an IoError
                                 */
    VELO_LANG_OPEN_READ_PLUS,   /**< "r+": read-write, must exist */
    VELO_LANG_OPEN_WRITE_PLUS,  /**< "w+": read-write, create or truncate */
    VELO_LANG_OPEN_APPEND_PLUS, /**< "a+": read anywhere, writes append */
    VELO_LANG_OPEN_EXCLUSIVE_PLUS /**< "x+": read-write, create exclusively */
} velo_lang_open_mode_t;

/** Does @p mode create a file (so `perm=` means something)? */
bool velo_lang_open_mode_creates(velo_lang_open_mode_t mode);

/** The permission `open()` creates a file with when no `perm=` is given. */
#define VELO_LANG_OPEN_PERM_DEFAULT 0644
/** The largest `perm=`: the nine permission bits, nothing above them. */
#define VELO_LANG_OPEN_PERM_MAX 0777

/** Read the @p len bytes at @p bytes as an `open()` mode. */
velo_lang_open_mode_t velo_lang_file_open_mode_parse(const char *bytes,
                                                     size_t len);

/** `open(path, mode, perm=)` on both backends: @p mode is never
 *  VELO_LANG_OPEN_BAD and @p perm is within 0..VELO_LANG_OPEN_PERM_MAX
 *  (the callers fault on either first). @p perm matters only at a create. */
velo_error_code_t velo_lang_file_open_as(struct velo_lang_file *f,
                                         const char *path,
                                         velo_lang_open_mode_t mode, int perm);

/**
 * @brief An `open()` at a FILE PARK SITE, run as an offload job
 *        (velo/lang/cgoffload.h, docs/file-api-design.md 7.1): the context
 *        of the `open` row's velo_lang_offload_ops_t on both backends.
 *
 * The job opens into @c file, a File of its own in no pool, and the task's
 * thread then moves what it opened into a File of the task's pool
 * (@ref velo_lang_file_open_take). A cancelled task abandons the job: the
 * open runs to its end, so a file it creates may exist (DEC-FILE-31), and
 * the job's free closes what it opened.
 */
typedef struct velo_lang_open_call {
    velo_lang_offload_head_t head; /**< MUST be first (cgoffload.h). */
    char *path;                    /**< NUL-terminated copy of the path. */
    size_t len;                    /**< The path's length in bytes. */
    velo_lang_open_mode_t mode;    /**< Never VELO_LANG_OPEN_BAD. */
    int perm;                      /**< 0..VELO_LANG_OPEN_PERM_MAX */
    velo_error_code_t rc;          /**< The open's answer, once it ran. */
    struct velo_lang_file file;    /**< What the job opened. */
} velo_lang_open_call_t;

VELO_LANG_OFFLOAD_CTX_CHECK(velo_lang_open_call_t);

/** The `open` row's prepare on both backends: reads @p mode (NULL: "r")
 *  and @p perm as velo_cg_open does and copies @p path into a new call.
 *  NULL with @p *fault set (VELO_LANG_FAULT_FILE_OPEN_BAD_MODE, _BAD_PERM
 *  or _OOM) when it refuses, which is all @p *fault means. The caller
 *  owns the call: velo_lang_file_open_free releases it (a job's free, once
 *  queued). */
velo_lang_open_call_t *
velo_lang_file_open_call_create(const struct velo_cgstr *path,
                                const struct velo_cgstr *mode, int64_t perm,
                                velo_lang_fault_kind_t *fault);

/** The open itself, on a helper (velo_offload_body_fn): touches only the
 *  call @p ctx. */
void velo_lang_file_open_body(struct velo_offload_job *job, void *ctx);

/** Frees the call @p ctx and closes whatever it opened that no File took
 *  (velo_offload_free_fn). NULL-safe. */
void velo_lang_file_open_free(void *ctx);

/** The `open` row's finish on both backends, on the task's thread: the
 *  open's answer, and on success a File minted in @p pool that takes what
 *  @p call opened, into @p *out. A failed open mints nothing.
 *  VELO_ERROR_OUT_OF_MEMORY when @p call is NULL (its prepare ran out of
 *  memory) or no File could be minted. */
velo_error_code_t velo_lang_file_open_take(velo_lang_open_call_t *call,
                                           velo_lang_file_pool_t *pool,
                                           struct velo_lang_file **out);

/** Can @p f be read: an "r" File, stdin(), a pipe's reading end, or a
 *  read-write one. */
static inline bool
velo_lang_file_readable(const struct velo_lang_file *f)
{
    return !f->write_mode || f->read_write;
}

/** Can @p f be written: a "w"/"a"/"x" File, stdout()/stderr(), a pipe's
 *  writing end, or a read-write one. */
static inline bool
velo_lang_file_writable(const struct velo_lang_file *f)
{
    return f->write_mode || f->read_write;
}

/** Stage @p len bytes into @p f's pending write buffer (growing it). Only valid
 *  when not mid-drain (writer.sent >= writer.len). Returns a velo error on OOM
 *  or if @p f is not open for writing. */
velo_error_code_t velo_lang_file_write(struct velo_lang_file *f,
                                       const char *bytes, size_t len);

/** Drain @p f's pending write buffer to the fd. DONE when fully written,
 *  WOULDBLOCK to park on @c writer.fd for VELO_IO_WRITE and retry, ERROR
 *  otherwise (including a non-write-mode File). */
velo_file_step_t velo_lang_file_write_step(struct velo_lang_file *f);

/** Blocks until @p fd takes a write. False where no wait exists (Windows). */
bool velo_lang_file_wait_writable(int fd);

/** Stage @p len bytes and write what the fd takes, the rest pending on the
 *  running task (@ref velo_stdio_pend): the caller parks or faults as a
 *  @ref velo_stdio_step_t says. */
velo_stdio_step_t velo_lang_file_write_park(struct velo_lang_file *f,
                                            const char *bytes, size_t len);

/** @ref velo_lang_file_write_park for a context that cannot park, as the VM
 *  runs it with `no_park` set: nothing pends. A pipe that takes no more
 *  answers WOULDBLOCK (full) and one whose reader is gone BROKEN, for the
 *  caller to fault on; a task being cancelled drops the write (DONE). Any
 *  other File waits in place. */
velo_stdio_step_t velo_lang_file_write_nopark(struct velo_lang_file *f,
                                              const char *bytes, size_t len);

/** Stage @p len bytes then drain them BLOCKING (the synchronous fallback, which
 *  cannot park): loops the write step, blocking on the fd when it would block.
 *  Returns a velo error on failure. */
velo_error_code_t velo_lang_file_write_blocking(struct velo_lang_file *f,
                                                const char *bytes, size_t len);

/** Bind @p f to an already-open fd (e.g. 0 for stdin), set non-blocking. The fd
 *  is BORROWED (never closed by us). Note: this sets O_NONBLOCK on a shared fd
 *  process-globally (not restored), and two `stdin()` handles read the same fd
 *  through independent cursors — fine for a one-shot program, a hazard for a
 *  long-lived embedding. */
velo_error_code_t velo_lang_file_bind_fd(struct velo_lang_file *f, int fd);

/**
 * @brief stdin(), stdout(), stderr(): the File over the running task's
 *        @p slot, minted into @p pool at the first call and answered again
 *        while it is open, still in @p pool and the slot still holds the
 *        stream it was bound to; a stdin() File that has handed out
 *        everything up to its end of input reads its descriptor again (into
 *        a fresh buffer once it has handed out bytes).
 * @return NULL with @p *rc set (VELO_ERROR_OUT_OF_MEMORY, or
 *         VELO_ERROR_LANG_RUNTIME when the slot cannot be bound).
 */
struct velo_lang_file *velo_lang_file_slot(velo_lang_file_pool_t *pool,
                                           velo_stdio_slot_t slot,
                                           velo_error_code_t *rc);

/** Point @p slot of the running task at @p f: set_stdin() and friends. The
 *  slot takes a descriptor of its own. VELO_ERROR_LANG_RUNTIME for a File of
 *  the wrong direction or a closed one, VELO_ERROR_FILE_OPEN when no descriptor
 *  could be had. */
velo_error_code_t velo_lang_file_set_slot(struct velo_lang_file *f,
                                          velo_stdio_slot_t slot);

/** Make @p f the reading end of a new non-blocking pipe, its writing end held
 *  for @ref velo_lang_file_pipe_writer. Maps to a velo error. */
velo_error_code_t velo_lang_file_pipe(struct velo_lang_file *f);

/** Bind @p w to the writing end @p r holds, which moves to it. False when @p r
 *  holds none. */
bool velo_lang_file_pipe_writer(struct velo_lang_file *r,
                                struct velo_lang_file *w);

/** Close @p f's fd (idempotent); the buffer stays until the pool frees it.
 *  A write job still out runs on to its end, and a latched write error
 *  stays on the File (the pool's free logs it). */
void velo_lang_file_close(struct velo_lang_file *f);

/** Close @p f (idempotent: -1 once closed) as close() does, after waiting in
 *  place for a write job still out, and take its latched write error into
 *  @p *latch (consumed; VELO_SUCCESS when none). A latching File's own
 *  descriptor is handed to the caller to close (velo_file_fd_close_checked
 *  reports what `close` says); any other File is closed here and answers
 *  -1. */
int velo_lang_file_close_detach(struct velo_lang_file *f,
                                velo_error_code_t *latch);

/** `close(f)` and a `with` exit on both backends: closes @p f
 *  (@ref velo_lang_file_close_detach; what `close` itself reports is
 *  dropped) and answers whether the caller must FAULT for an unconsumed
 *  latched write error (VELO_LANG_FAULT_FILE_WRITE_ERROR, code
 *  VELO_ERROR_FILE_WRITE). In a task being cancelled the latch is logged
 *  instead (DEC-FILE-49): false; there a write job still out is not waited
 *  for, so its failure is dropped unseen. */
bool velo_lang_file_close_faults(struct velo_lang_file *f);

/** Waits in place for a write job still out on @p f and answers its latched
 *  write error, consumed (VELO_SUCCESS when none): fs.sync's first step. */
velo_error_code_t velo_lang_file_take_write_error(struct velo_lang_file *f);

/** Ensure the next line (up to a '\n') or EOF is buffered from the cursor.
 *  DONE: a line boundary is available; WOULDBLOCK: park and retry, on
 *  @ref velo_lang_file_job_future when it is not NULL, else on @c reader.fd;
 *  ERROR: a read failed. With @p park, a regular file's read that would wait
 *  for the disk runs as an offloaded job (velo/offload.h); without it the
 *  read waits in place. */
velo_file_step_t velo_lang_file_need_line(struct velo_lang_file *f, bool park);

/** Drive the reader to EOF (so the whole remaining content is buffered);
 *  @p park and WOULDBLOCK as @ref velo_lang_file_need_line. */
velo_file_step_t velo_lang_file_need_all(struct velo_lang_file *f, bool park);

/** Waits in place for a job still out on @p f (its @c at_job included) and
 *  takes its effect: a read's bytes join the buffer, a write is over. Every
 * operation that moves or reads the descriptor outside a park calls it first.
 * False when that job failed. */
bool velo_lang_file_settle(struct velo_lang_file *f);

/** The descriptor @p f reads or writes in this process: a pipe end turns
 *  non-blocking at this, its first such use. */
int velo_lang_file_fd_in_process(struct velo_lang_file *f);

/** Drain @p f's pending write under a park: a regular file's bytes go to an
 *  offloaded job (WOULDBLOCK with @ref velo_lang_file_job_future set), any
 *  other descriptor as @ref velo_lang_file_write_step. */
velo_file_step_t velo_lang_file_write_step_park(struct velo_lang_file *f);

/** The future of @p f's offloaded job to park on, or NULL when none is in
 *  flight (velo/offload.h). */
struct velo_future *velo_lang_file_job_future(const struct velo_lang_file *f);

/** Like need_line (@p line != 0) / need_all, but BLOCKING: on a would-block it
 *  polls the fd until readable and retries, so it never returns WOULDBLOCK. For
 *  callers that cannot park mid-expression. */
velo_file_step_t velo_lang_file_drive_blocking(struct velo_lang_file *f,
                                               int line);

/** Largest single read(2) a bounded read issues; a larger request is a short
 *  read, which the contract already allows. */
#define VELO_LANG_FILE_CHUNK_MAX ((size_t)1 << 20)

/** Ensure at least one byte, or EOF, is available at the cursor, reading no
 *  more than @p n bytes (and VELO_LANG_FILE_CHUNK_MAX) from the fd. Restarts
 *  the buffer once it is drained, so a stream's footprint is one chunk.
 *  DONE: bytes are buffered or the file is at EOF; WOULDBLOCK: park on
 *  @c reader.fd and retry; ERROR: a read failed or the file is write-mode. */
velo_file_step_t velo_lang_file_need_chunk(struct velo_lang_file *f, size_t n,
                                           bool park);

/** Like need_chunk, but BLOCKING (never returns WOULDBLOCK). */
velo_file_step_t velo_lang_file_drive_chunk_blocking(struct velo_lang_file *f,
                                                     size_t n);

/** Up to @p n bytes at the cursor, advancing past them; @p *len is 0 at EOF.
 *  Call only after @ref velo_lang_file_need_chunk returned DONE. The bytes
 *  alias the read buffer until the next read: copy them out. */
void velo_lang_file_take_chunk(struct velo_lang_file *f, size_t n,
                               const char **out, size_t *len);

/** The length of a line of @p len bytes that a '\n' ended, less the '\r' a CRLF
 *  end puts before it on Windows, as text-mode stdin reads it. Kept, the CR
 *  would leave a text-mode stdout as CR CR LF. A line with no '\n' after it
 *  keeps its CR. The one rule every line reader applies. */
static inline size_t
velo_lang_file_line_len(const char *line, size_t len)
{
#if defined(_WIN32)
    if (len > 0 && line[len - 1] == '\r') {
        return len - 1;
    }
#endif
    (void)line;
    return len;
}

/** The next line at the cursor (excluding the terminating '\n', and on Windows
 *  a '\r' before it: @ref velo_lang_file_line_len); advances the
 *  cursor past it. Call only after @ref velo_lang_file_need_line returned DONE.
 *  At EOF with nothing left, @p *len is 0. */
void velo_lang_file_take_line(struct velo_lang_file *f, const char **out,
                              size_t *len);

/** Like @ref velo_lang_file_take_line, but the line keeps its terminating
 *  '\n' (a Windows "\r\n" reads as "\n", rewritten in the read
 *  buffer): `readline` returns "\n" for a blank
 *  line and "" only at EOF, as Python does. `for line in f` and `lines()`
 *  still use the stripped form. */
void velo_lang_file_take_line_nl(struct velo_lang_file *f, const char **out,
                                 size_t *len);

/** True when @p f has no further LINE to yield: `for line in f` (ITER-FILE)
 *  needs this to tell true EOF apart from a legitimate blank final
 *  line, which @ref velo_lang_file_take_line cannot — both produce an empty
 *  string (`readline` keeps its newline, so it can). Call only after @ref
 * velo_lang_file_need_line returned DONE and BEFORE the matching @ref
 * velo_lang_file_take_line: a blank line mid-file
 *  (`"a\n\nb\n"`'s second line) still has bytes ahead of the cursor
 *  (`pos < reader.len`) even though its own content is empty, while true
 *  exhaustion is exactly `pos == reader.len` once the underlying reader has
 *  hit EOF (`done`) — the state a NAIVE `readline() == ""` loop cannot
 *  distinguish from that blank line, silently dropping it one iteration
 *  early. */
static inline bool
velo_lang_file_line_exhausted(const struct velo_lang_file *f)
{
    return f->pos >= f->reader.len && f->done;
}

/** The remaining buffered content from the cursor; advances the cursor to the
 *  end. Call only after @ref velo_lang_file_need_all returned DONE. */
void velo_lang_file_take_rest(struct velo_lang_file *f, const char **out,
                              size_t *len);

/** Before a read-write @p f writes: its descriptor's offset is past what the
 *  read half buffered but did not hand out, so the offset moves back by that
 *  much and the buffer goes. A write then lands where the reads stopped, and
 *  a read after it sees it. False on OOM or when the offset cannot move. */
bool velo_lang_file_drop_read_ahead(struct velo_lang_file *f);

/** The read half of @p f forgets its buffer and its end of input: the
 *  descriptor's offset is now @p pos (the caller moved it). False on OOM. */
bool velo_lang_file_reposition(struct velo_lang_file *f, int64_t pos);

/** Close every file in the pool and free it. NULL-safe. */
void velo_lang_file_pool_free(velo_lang_file_pool_t *pool);

/** Transfer ownership of @p f from @p from to @p to, mirroring
 *  velo_lang_socket_pool_move exactly: removes @p f from @p from's array (so
 *  @p from's teardown never double-closes/double-frees it), appends it to
 *  @p to's, and updates @p f->owner. Returns false, leaving BOTH pools and
 *  @p f untouched, only if growing @p to's array fails (OOM). Both pools
 *  must be non-NULL. */
bool velo_lang_file_pool_move(velo_lang_file_pool_t *from,
                              velo_lang_file_pool_t *to,
                              struct velo_lang_file *f);

struct velo_future;

/** A File RESULT leaving a finishing task, the twin of
 *  velo_lang_socket_fulfill_moved: @p f moves out of @p from into a one-file
 *  holder the FUTURE owns, and @p future is fulfilled with @p value (@p size
 *  bytes). The consumer takes it with velo_lang_file_adopt_moved; a result
 *  nobody takes closes at the future's last release. A @p f that @p from
 *  does not own (NULL, or a borrowed argument) crosses as the bare pointer.
 *  On OOM the future FAILS and @p f stays in @p from. */
void velo_lang_file_fulfill_moved(struct velo_future *future,
                                  velo_lang_file_pool_t *from,
                                  struct velo_lang_file *f, const void *value,
                                  size_t size);

/** Whether @p future's cell owns the holder velo_lang_file_fulfill_moved
 *  left (a moved File result not yet adopted). */
bool velo_lang_file_future_holds_moved(const struct velo_future *future);

/** The consuming half of velo_lang_file_fulfill_moved: move the held file
 *  into @p to and make @p value the cell's answer (velo_future_adopt_owned).
 *  A no-op when the cell owns no holder. Best-effort on OOM, as
 *  velo_lang_socket_adopt_moved. */
void velo_lang_file_adopt_moved(struct velo_future *future,
                                velo_lang_file_pool_t *to, const void *value,
                                size_t size);

#endif /* VELO_LANG_FILE_H */
