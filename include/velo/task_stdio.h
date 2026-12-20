/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file task_stdio.h
 * @brief The three stream slots a task owns and its children inherit.
 *
 * A descriptor belongs to the process, so a stage of an in-process pipeline
 * cannot dup2. Its standard streams are therefore a property of the TASK. A
 * slot is the process default (NULL), an owned descriptor (a file or a pipe),
 * or a borrowed `FILE *` (what a host captures into).
 *
 * The process default is process 0/1/2, the streams a subprocess started in
 * `inherit` mode gets.
 *
 * OWNERSHIP. A task's table is private to it; a child gets a copy when its
 * header is initialised, so the streams are shared and reference counted but
 * a slot change never reaches a sibling. The task's gut releases the table: a
 * pipe end closes when the last task holding it EXITS, not when the last
 * observer lets go of the task. That is what delivers EOF to a reader and
 * EPIPE to a writer.
 *
 * NO COST FOR THE DEFAULT. A task with no redirect holds NULL and allocates
 * nothing. See docs/task-stdio-design.md.
 */
#ifndef VELO_TASK_STDIO_H
#define VELO_TASK_STDIO_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* FILE */

#include "velo/types.h" /* velo_task_header_t */

/** Puts the process's stdout and stderr in binary mode on Windows, so the CRT
 *  translates nothing, and makes text output (@ref velo_stdio_text_crlf) write
 *  "\r\n" itself, as Python's text mode does; `write` stays bytes. A no-op
 *  elsewhere. For the entry point of a process velo owns, before its first
 *  write: a host that embeds velo keeps its own modes, and gets "\n". */
void velo_stdio_binary_streams(void);

/** True once @ref velo_stdio_binary_streams has run on Windows. */
bool velo_stdio_text_crlf(void);

/** A line's end in text output, `print` and a diagnostic: "\r\n" when @ref
 *  velo_stdio_text_crlf, else "\n". */
const char *velo_stdio_text_eol(void);

/** The three slots, numbered as the process descriptors. */
typedef enum velo_stdio_slot {
    VELO_STDIO_IN = 0,
    VELO_STDIO_OUT = 1,
    VELO_STDIO_ERR = 2,
    VELO_STDIO_SLOTS = 3
} velo_stdio_slot_t;

/** What a write to a slot's descriptor came to. */
typedef enum velo_stdio_step {
    VELO_STDIO_DONE,       /**< Every byte was written. */
    VELO_STDIO_WOULDBLOCK, /**< The rest pends: park on the fd, then drain. */
    VELO_STDIO_BROKEN,     /**< The reader has gone: the writer ends. */
    VELO_STDIO_ERROR       /**< Any other write failure. */
} velo_stdio_step_t;

typedef struct velo_stdio_stream velo_stdio_stream_t;

/** A stream over @p fd, which it OWNS and closes. NULL on OOM (fd left open).
 */
velo_stdio_stream_t *velo_stdio_stream_of_fd(int fd);

/** As @ref velo_stdio_stream_of_fd, for an end of a pipe left blocking so an
 *  external child handed it shares no non-blocking description: the end turns
 *  non-blocking at its first in-process use. */
velo_stdio_stream_t *velo_stdio_stream_of_pipe_end(int fd);

/** A stream over @p file, BORROWED: never flushed or closed here. */
velo_stdio_stream_t *velo_stdio_stream_of_file(FILE *file);

/** Takes one more reference; answers @p stream. NULL-safe. */
velo_stdio_stream_t *velo_stdio_stream_retain(velo_stdio_stream_t *stream);

/** Drops one reference. NULL-safe. */
void velo_stdio_stream_release(velo_stdio_stream_t *stream);

/** The stream's descriptor, -1 for a `FILE *` stream. */
int velo_stdio_stream_fd(const velo_stdio_stream_t *stream);

/** The stream's descriptor for a read or write in this process, which must
 *  not block: a @ref velo_stdio_stream_of_pipe_end end turns non-blocking
 *  here. A launcher handing the descriptor to a child asks
 *  @ref velo_stdio_stream_fd instead. */
int velo_stdio_stream_fd_in_process(velo_stdio_stream_t *stream);

/** The stream's `FILE *`, NULL for a descriptor stream. */
FILE *velo_stdio_stream_file(const velo_stdio_stream_t *stream);

/**
 * @brief The running task's @p slot; outside any task, this thread's seed.
 * @return Borrowed; NULL means the process default.
 */
velo_stdio_stream_t *velo_stdio_get(velo_stdio_slot_t slot);

/**
 * @brief Points @p slot of the running task (or this thread's seed) at
 *        @p stream, taking a reference. NULL restores the process default.
 * @return false on OOM, the slot unchanged.
 *
 * The seed is what a task born outside any task inherits: how a host hands a
 * root task its streams.
 */
bool velo_stdio_set(velo_stdio_slot_t slot, velo_stdio_stream_t *stream);

/**
 * @brief Writes @p len bytes to @p stream's descriptor without blocking.
 *
 * Bytes the descriptor would not take pend on the running task's table, and
 * VELO_STDIO_WOULDBLOCK says to park on @ref velo_stdio_pending_fd and call
 * @ref velo_stdio_drain. One pending write per task: a task has one statement
 * running.
 */
velo_stdio_step_t velo_stdio_write(velo_stdio_stream_t *stream,
                                   const char *bytes, size_t len);

/**
 * @brief Records a write that @p step continues, on the running task.
 *
 * A File's write pends here, so one drain site serves a slot and a File.
 * @p arg must outlive the wait. False on OOM.
 */
bool velo_stdio_pend(int fd, velo_stdio_step_t (*step)(void *), void *arg);

/** The descriptor the running task's pending write waits on, or -1. */
int velo_stdio_pending_fd(void);

/** The pending write recorded by @ref velo_stdio_pend waits for @p future
 *  (an offloaded job, velo/offload.h) rather than for its descriptor: a
 *  park awaits it, then calls @ref velo_stdio_drain. NULL: the descriptor. */
void velo_stdio_pend_future(velo_future_t *future);

/** What the running task's pending write awaits, or NULL (then park on
 *  @ref velo_stdio_pending_fd). */
velo_future_t *velo_stdio_pending_future(void);

/** Continues the pending write; DONE when nothing pends. */
velo_stdio_step_t velo_stdio_drain(void);

/** Notes that a write found its reader gone; the next drain answers BROKEN.
 *  For a write whose caller only reaches the drain site later. */
void velo_stdio_mark_broken(void);

/** Forgets the pending write of a context that cannot wait for it. */
void velo_stdio_pending_clear(void);

/** Clears what @ref velo_stdio_write_broke reads, before the write it judges.
 */
void velo_stdio_write_begin(void);

/** True when @p err, the errno a failed write of a `FILE *` or a CRT descriptor
 *  left, says the reader went. On Windows the last error says so too, since a
 *  CRT need not map ERROR_NO_DATA to EPIPE. */
bool velo_stdio_write_broke(int err);

/**
 * @brief Names the flag that cancels this thread's blocking I/O; NULL for none.
 *
 * For a thread that runs a task with no scheduler, which no TERMINATE reaches.
 * Once the flag is set a stream write answers VELO_STDIO_BROKEN and a file read
 * or write VELO_FILE_ERROR, so the task ends as at a gone reader.
 * To end a wait already in the kernel, a system call must also be interrupted:
 * see velo_thread_interrupt. The flag must outlive the binding.
 */
void velo_stdio_cancel_bind(const atomic_bool *flag);

/** True when this thread's flag (@ref velo_stdio_cancel_bind) is set. */
bool velo_stdio_cancelled(void);

/** Installs @p task as the running task; returns the one to restore. */
velo_task_header_t *velo_task_running_swap(velo_task_header_t *task);

/** True while the task running on this thread is being cancelled: its
 *  TERMINATE cleanup (the defers a cancel runs) is under way, including after
 *  that cleanup parked (a park overwrites the TERMINATING state; the
 *  unwinding mark stays). False between tasks. */
bool velo_task_running_cancelled(void);

/** The exit status of a run whose entry task ended at a broken pipe: what a
 *  shell reports for SIGPIPE, on both backends. */
#define VELO_EXIT_BROKEN_PIPE 141

/** Names the task whose end at a broken pipe ends the process that way, and
 *  clears the last run's answer. */
void velo_stdio_watch_entry(const velo_task_header_t *entry);

/** Reports that @p task ended at a broken pipe. Any thread. */
void velo_stdio_note_broken(const velo_task_header_t *task);

/** True when the watched task ended at a broken pipe. */
bool velo_stdio_entry_broken(void);

/** Gives @p hdr a copy of the running task's (or the seed's) table. */
void velo_task_stdio_inherit(velo_task_header_t *hdr);

/** Releases @p hdr's table. Idempotent. */
void velo_task_stdio_release(velo_task_header_t *hdr);

/** Frees @p table, which no task holds. NULL-safe. */
void velo_stdio_table_free(struct velo_task_stdio *table);

/* A sync call is a frame of its caller, so a slot set in the callee stays set
 * after it returns. Where the callee runs as a task of its own, because it
 * parks, its table comes back through the call's future. */

/** Marks @p future as a sync call's, before the callee can run. */
void velo_stdio_call_begin(velo_future_t *future);

/** The running callee, at its end, hands its table to a marked @p future. */
void velo_stdio_call_end(velo_future_t *future);

/** The running caller takes the table a settled @p future carries, in place
 *  of its own, keeping its own Domain memory budget. A no-op when it carries
 *  none, and on a second read. */
void velo_stdio_call_return(velo_future_t *future);

/* THE CURRENT DOMAIN MEMORY BUDGET (velo/memory_budget.h) is one more pointer
 * in the task's table, under the opposite spawn rule to the streams: a child's
 * copy of the table never carries it (the Domain it is spawned into sets it,
 * velo__nursery_spawn_on), and a sync callee never hands its own back. */

/** The running task's budget, borrowed, or this thread's budget when one is
 *  installed (velo_memory_budget_thread_swap); NULL for neither. */
struct velo_memory_budget *velo_task_memory_budget_running(void);

/** @p hdr's budget, borrowed; NULL for none. */
struct velo_memory_budget *
velo_task_memory_budget(const velo_task_header_t *hdr);

/** Points @p hdr's budget at @p budget (taking a reference; NULL for none),
 *  making its table if it has none. False on OOM, the budget unchanged. */
bool velo_task_memory_budget_set(velo_task_header_t *hdr,
                                 struct velo_memory_budget *budget);

/** As @ref velo_task_memory_budget_set, for a closing Domain putting back
 *  the budget it replaced: a no-op once @p hdr's table is released. */
void velo_task_memory_budget_restore(velo_task_header_t *hdr,
                                     struct velo_memory_budget *budget);

/* THE BOUND SESSION (velo/session.h) is one more pointer in the table, under
 * the streams' spawn rule: a child's copy carries it, and a parking sync
 * callee hands it back with the rest (a binding is restored before its scope
 * closes, so the table that comes back carries the caller's own). */

/** The running task's (or this thread's seed table's) bound session,
 *  borrowed; NULL for none (the default session). */
struct velo_session *velo_task_session_running(void);

/** Binds @p session (taking a reference; NULL for none) to the running
 *  task, or to this thread's seed table between tasks, which the next task
 *  it starts inherits. False on OOM, the binding unchanged. */
bool velo_stdio_session_set(struct velo_session *session);

/** @p hdr's bound session, borrowed; NULL for none. */
struct velo_session *velo_task_session(const velo_task_header_t *hdr);

/** Binds @p session to @p hdr (taking a reference; NULL for none), making
 *  its table if it has none. False on OOM, the binding unchanged. */
bool velo_task_session_set(velo_task_header_t *hdr,
                           struct velo_session *session);

/** As @ref velo_task_session_set, for a closing Domain putting back the
 *  binding it replaced: a no-op once @p hdr's table is released. */
void velo_task_session_restore(velo_task_header_t *hdr,
                               struct velo_session *session);

/** Notes that the RUNNING task's chunk events charged (@p delta > 0) or
 *  credited (< 0) @p budget. Counts only when @p budget is the task's current
 *  budget or chains to it or from it (a nested block moves a task's kept
 *  chunks between the two). The count is the net of the task's own events,
 *  so a task freeing a chunk another task charged under the same budget
 *  lowers its own count. A task under no budget reaches this and is
 *  filtered out. Called by
 * memory_budget.c on a charge or credit with a budget, so a task under none
 * never reaches it. */
void velo_task_memory_note(const struct velo_memory_budget *budget,
                           int64_t delta);

/** The net bytes of @p hdr's own chunk events across the budgets it is nested
 *  in (its current Domain budget and the ones around it): 0 under
 *  no budget, never negative. Approximate per backend, as the budget is
 *  (docs/domain-memory-budget-design.md 4.9). Call from the task's own
 *  scheduler thread. */
int64_t velo_task_memory_bytes(const velo_task_header_t *hdr);

#endif /* VELO_TASK_STDIO_H */
