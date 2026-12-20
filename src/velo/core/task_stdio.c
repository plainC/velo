/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/task_stdio.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h> /* _O_BINARY */
#include <io.h>

#include "velo/ipc.h"

#include "platform.h" /* <windows.h> */
#define VELO_STDIO_WRITE(fd, p, n)                                             \
    (velo_ipc_fd_is_pipe(fd) ? velo_ipc_pipe_write((fd), (p), (n))             \
                             : (long)_write((fd), (p), (unsigned)(n)))
#define VELO_STDIO_CLOSE(fd) velo_ipc_fd_close(fd)
#else
#include <unistd.h>

#include "velo/ipc.h" /* velo_ipc_set_nonblocking */
#define VELO_STDIO_WRITE(fd, p, n) write((fd), (p), (n))
#define VELO_STDIO_CLOSE(fd) (void)close(fd)
#endif

#include "velo/future.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */
#include "velo/memory_budget.h"
#include "velo/session.h"
#include "velo/utils/log.h"

struct velo_stdio_stream {
    atomic_uint refs;
    int fd;     /* owned, or -1 */
    FILE *file; /* borrowed, or NULL */
    /* A pipe end left blocking for an external child: non-blocking from its
     * first in-process use (velo_stdio_stream_fd_in_process). */
    atomic_bool nonblock_deferred;
};

/* Owned by one task (or one thread's seed), so nothing here but the streams'
 * and the budget's reference counts is shared.
 *
 * THE PER-TASK POINTERS AND THEIR SPAWN RULES. A child's table is a copy of
 * its spawner's (velo_task_stdio_inherit), and each pointer says whether the
 * copy carries it:
 *  - the stream slots: copied (a child writes where its spawner does);
 *  - `budget`, the current Domain memory budget: NEVER copied. A child's
 *    comes from the Domain it is spawned into (nursery_spawn_on), and a sync
 *    callee never hands its own back to the caller (velo_stdio_call_return);
 *  - `session`, the bound session (velo/session.h): copied, as the slots
 *    are, so a child resolves its paths where its spawner does. */
typedef struct velo_task_stdio {
    velo_stdio_stream_t *slot[VELO_STDIO_SLOTS];
    velo_memory_budget_t *budget; /* a reference, or NULL */
    velo_session_t *session;      /* a reference, or NULL: the default */
    /* The bytes this task's chunk events put on `budget` and took back
     * (velo_task_memory_note); signed, since a task can free a chunk it did
     * not charge (a credit by the task that frees a chunk lowers ITS count,
     * whoever charged it: approximate, like the budget). Atomic only so the
     * cross-thread hand-over of a stolen task needs no reasoning; relaxed. */
    _Atomic int64_t charged;
    char *pending; /* a slot write's rest, or NULL */
    size_t pending_len;
    size_t pending_sent;
    int pending_fd; /* what the pending write waits on, or -1 */
    velo_stdio_step_t (*pending_step)(void *); /* a velo_stdio_pend write */
    void *pending_arg;
    velo_future_t *pending_future; /* what it awaits instead, or NULL */
    bool broken; /* velo_stdio_mark_broken, for the next drain */
} stdio_table_t;

static VELO_THREAD_LOCAL velo_task_header_t *tl_velo_task_running_task;
/* Compared, never followed: the entry may be gone by the time it is read. */
static _Atomic(const velo_task_header_t *) g_entry;
static atomic_bool g_entry_broken;
static VELO_THREAD_LOCAL stdio_table_t *tl_velo_stdio_seed;

static stdio_table_t *
stdio_table_new(const stdio_table_t *from)
{
    stdio_table_t *t = calloc(1, sizeof *t);
    if (t == NULL) {
        return NULL;
    }
    t->pending_fd = -1;
    t->session = from != NULL ? velo_session_retain(from->session) : NULL;
    for (int i = 0; from != NULL && i < VELO_STDIO_SLOTS; i++) {
        t->slot[i] = from->slot[i];
        if (t->slot[i] != NULL) {
            atomic_fetch_add_explicit(&t->slot[i]->refs, 1,
                                      memory_order_relaxed);
        }
    }
    return t;
}

void
velo_stdio_table_free(stdio_table_t *t)
{
    if (t == NULL) {
        return;
    }
    for (int i = 0; i < VELO_STDIO_SLOTS; i++) {
        velo_stdio_stream_release(t->slot[i]);
    }
    velo_memory_budget_release(t->budget);
    velo_session_release(t->session);
    free(t->pending);
    free(t);
}

static stdio_table_t *stdio_current_made(void);

/* Holds nothing a default table lacks: the task can go back to none. */
static bool
stdio_table_idle(const stdio_table_t *t)
{
    return t->slot[0] == NULL && t->slot[1] == NULL && t->slot[2] == NULL &&
           t->pending_fd < 0 && t->budget == NULL && t->session == NULL &&
           !t->broken;
}

static stdio_table_t *
stdio_current(void)
{
    velo_task_header_t *task = tl_velo_task_running_task;
    return task != NULL ? task->stdio : tl_velo_stdio_seed;
}

velo_stdio_stream_t *
velo_stdio_stream_of_fd(int fd)
{
    velo_stdio_stream_t *s = malloc(sizeof *s);
    if (s != NULL) {
        atomic_init(&s->refs, 1);
        s->fd = fd;
        s->file = NULL;
        atomic_init(&s->nonblock_deferred, false);
    }
    return s;
}

velo_stdio_stream_t *
velo_stdio_stream_of_pipe_end(int fd)
{
    velo_stdio_stream_t *s = velo_stdio_stream_of_fd(fd);
    if (s != NULL) {
        atomic_store(&s->nonblock_deferred, true);
    }
    return s;
}

velo_stdio_stream_t *
velo_stdio_stream_of_file(FILE *file)
{
    velo_stdio_stream_t *s = malloc(sizeof *s);
    if (s != NULL) {
        atomic_init(&s->refs, 1);
        s->fd = -1;
        s->file = file;
        atomic_init(&s->nonblock_deferred, false);
    }
    return s;
}

velo_stdio_stream_t *
velo_stdio_stream_retain(velo_stdio_stream_t *stream)
{
    if (stream != NULL) {
        atomic_fetch_add_explicit(&stream->refs, 1, memory_order_relaxed);
    }
    return stream;
}

void
velo_stdio_stream_release(velo_stdio_stream_t *stream)
{
    if (stream == NULL || atomic_fetch_sub_explicit(
                              &stream->refs, 1, memory_order_acq_rel) != 1) {
        return;
    }
    if (stream->fd >= 0) {
        VELO_STDIO_CLOSE(stream->fd);
    }
    free(stream);
}

int
velo_stdio_stream_fd(const velo_stdio_stream_t *stream)
{
    return stream->fd;
}

int
velo_stdio_stream_fd_in_process(velo_stdio_stream_t *stream)
{
#if !defined(_WIN32)
    /* Cleared only once the flag is set, so a second scheduler never writes
     * the end while it still blocks; setting it twice is harmless. */
    if (atomic_load(&stream->nonblock_deferred)) {
        (void)velo_ipc_set_nonblocking(stream->fd);
        atomic_store(&stream->nonblock_deferred, false);
    }
#endif
    return stream->fd;
}

FILE *
velo_stdio_stream_file(const velo_stdio_stream_t *stream)
{
    return stream->file;
}

velo_stdio_stream_t *
velo_stdio_get(velo_stdio_slot_t slot)
{
    stdio_table_t *t = stdio_current();
    return t != NULL ? t->slot[slot] : NULL;
}

bool
velo_stdio_set(velo_stdio_slot_t slot, velo_stdio_stream_t *stream)
{
    if (stream == NULL && stdio_current() == NULL) {
        return true;
    }
    stdio_table_t *t = stdio_current_made();
    if (t == NULL) {
        return false;
    }
    if (stream != NULL) {
        atomic_fetch_add_explicit(&stream->refs, 1, memory_order_relaxed);
    }
    velo_stdio_stream_release(t->slot[slot]);
    t->slot[slot] = stream;
    /* All back to the defaults: back to no table, and its zero cost. */
    if (stdio_table_idle(t)) {
        velo_task_header_t *task = tl_velo_task_running_task;
        if (task != NULL) {
            task->stdio = NULL;
        } else {
            tl_velo_stdio_seed = NULL;
        }
        velo_stdio_table_free(t);
    }
    return true;
}

/* Set once, by the entry point of a process velo owns. */
static atomic_bool g_text_crlf;

void
velo_stdio_binary_streams(void)
{
#if defined(_WIN32)
    (void)fflush(stdout);
    (void)fflush(stderr);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
    atomic_store(&g_text_crlf, true);
#endif
}

bool
velo_stdio_text_crlf(void)
{
    return atomic_load(&g_text_crlf);
}

const char *
velo_stdio_text_eol(void)
{
    return velo_stdio_text_crlf() ? "\r\n" : "\n";
}

void
velo_stdio_write_begin(void)
{
    errno = 0;
#if defined(_WIN32)
    SetLastError(ERROR_SUCCESS);
#endif
}

bool
velo_stdio_write_broke(int err)
{
#if defined(_WIN32)
    DWORD last = GetLastError();
    if (last == ERROR_NO_DATA || last == ERROR_BROKEN_PIPE) {
        return true;
    }
#endif
    return err == EPIPE;
}

static VELO_THREAD_LOCAL const atomic_bool *tl_velo_stdio_cancel;

void
velo_stdio_cancel_bind(const atomic_bool *flag)
{
    tl_velo_stdio_cancel = flag;
}

bool
velo_stdio_cancelled(void)
{
    return tl_velo_stdio_cancel != NULL && atomic_load(tl_velo_stdio_cancel);
}

static velo_stdio_step_t
stdio_write_some(int fd, const char *bytes, size_t len, size_t *wrote)
{
    *wrote = 0;
    while (*wrote < len) {
        if (velo_stdio_cancelled()) {
            return VELO_STDIO_BROKEN;
        }
        velo_stdio_write_begin();
        long n = (long)VELO_STDIO_WRITE(fd, bytes + *wrote, len - *wrote);
        if (n >= 0) {
            *wrote += (size_t)n;
            continue;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return VELO_STDIO_WOULDBLOCK;
        }
        return velo_stdio_write_broke(errno) ? VELO_STDIO_BROKEN
                                             : VELO_STDIO_ERROR;
    }
    return VELO_STDIO_DONE;
}

/* The running task's table, made if it has none. */
static stdio_table_t *
stdio_current_made(void)
{
    stdio_table_t *t = stdio_current();
    if (t == NULL) {
        t = stdio_table_new(NULL);
        if (t != NULL) {
            velo_task_header_t *task = tl_velo_task_running_task;
            if (task != NULL) {
                task->stdio = t;
            } else {
                tl_velo_stdio_seed = t;
            }
        }
    }
    return t;
}

velo_stdio_step_t
velo_stdio_write(velo_stdio_stream_t *stream, const char *bytes, size_t len)
{
    stdio_table_t *cur = stdio_current();
    if (cur != NULL && cur->pending_step != NULL) {
        /* A new statement's write: what a cancelled park's File write left
         * recorded is not this task's to drain any more. */
        cur->pending_step = NULL;
        cur->pending_arg = NULL;
        cur->pending_future = NULL;
        cur->pending_fd = -1;
    }
    size_t wrote;
    int fd = velo_stdio_stream_fd_in_process(stream);
    velo_stdio_step_t step = stdio_write_some(fd, bytes, len, &wrote);
    if (step != VELO_STDIO_WOULDBLOCK) {
        return step;
    }
    stdio_table_t *t = stdio_current_made();
    size_t rest = len - wrote;
    char *copy = t != NULL ? malloc(rest) : NULL;
    if (copy == NULL) {
        return VELO_STDIO_ERROR;
    }
    memcpy(copy, bytes + wrote, rest);
    free(t->pending);
    t->pending = copy;
    t->pending_len = rest;
    t->pending_sent = 0;
    t->pending_fd = fd;
    return VELO_STDIO_WOULDBLOCK;
}

bool
velo_stdio_pend(int fd, velo_stdio_step_t (*step)(void *), void *arg)
{
    stdio_table_t *t = stdio_current_made();
    if (t == NULL) {
        return false;
    }
    t->pending_fd = fd;
    t->pending_step = step;
    t->pending_arg = arg;
    t->pending_future = NULL;
    return true;
}

void
velo_stdio_mark_broken(void)
{
    stdio_table_t *t = stdio_current_made();
    if (t != NULL) {
        t->broken = true;
    }
}

int
velo_stdio_pending_fd(void)
{
    stdio_table_t *t = stdio_current();
    return t != NULL ? t->pending_fd : -1;
}

void
velo_stdio_pending_clear(void)
{
    stdio_table_t *t = stdio_current();
    if (t != NULL) {
        free(t->pending);
        t->pending = NULL;
        t->pending_step = NULL;
        t->pending_fd = -1;
        t->pending_future = NULL;
    }
}

void
velo_stdio_pend_future(velo_future_t *future)
{
    stdio_table_t *t = stdio_current();
    if (t != NULL && t->pending_fd >= 0) {
        t->pending_future = future;
    }
}

velo_future_t *
velo_stdio_pending_future(void)
{
    stdio_table_t *t = stdio_current();
    return t != NULL ? t->pending_future : NULL;
}

velo_stdio_step_t
velo_stdio_drain(void)
{
    stdio_table_t *t = stdio_current();
    if (t != NULL && t->broken) {
        t->broken = false;
        return VELO_STDIO_BROKEN;
    }
    if (t == NULL || t->pending_fd < 0) {
        return VELO_STDIO_DONE;
    }
    velo_stdio_step_t step;
    if (t->pending_step != NULL) {
        step = t->pending_step(t->pending_arg);
    } else {
        size_t wrote;
        step = stdio_write_some(t->pending_fd, t->pending + t->pending_sent,
                                t->pending_len - t->pending_sent, &wrote);
        t->pending_sent += wrote;
    }
    if (step != VELO_STDIO_WOULDBLOCK) {
        velo_stdio_pending_clear();
    }
    return step;
}

void
velo_stdio_watch_entry(const velo_task_header_t *entry)
{
    atomic_store(&g_entry, entry);
    atomic_store(&g_entry_broken, false);
}

void
velo_stdio_note_broken(const velo_task_header_t *task)
{
    if (task != NULL && task == atomic_load(&g_entry)) {
        atomic_store(&g_entry_broken, true);
    }
}

bool
velo_stdio_entry_broken(void)
{
    return atomic_load(&g_entry_broken);
}

velo_task_header_t *
velo_task_running_swap(velo_task_header_t *task)
{
    velo_task_header_t *prev = tl_velo_task_running_task;
    tl_velo_task_running_task = task;
    return prev;
}

bool
velo_task_running_cancelled(void)
{
    const velo_task_header_t *task = tl_velo_task_running_task;
    return task != NULL && (task->sched_state == VELO_TASK_STATUS_TERMINATING ||
                            task->unwinding);
}

void
velo_task_stdio_inherit(velo_task_header_t *hdr)
{
    stdio_table_t *from = stdio_current();
    /* A table holding only a budget gives a child nothing to copy. */
    if (from == NULL || (from->slot[0] == NULL && from->slot[1] == NULL &&
                         from->slot[2] == NULL && from->session == NULL)) {
        return;
    }
    stdio_table_t *t = stdio_table_new(from);
    if (t == NULL) {
        VELO_WARNING("task stdio: out of memory, a child gets the process "
                     "default streams");
        return;
    }
    hdr->stdio = t;
}

void
velo_task_stdio_release(velo_task_header_t *hdr)
{
    struct velo_task_stdio *t = hdr->stdio;
    if (t != NULL) {
        hdr->stdio = NULL;
        velo_stdio_table_free(t);
    }
}

void
velo_stdio_call_begin(velo_future_t *future)
{
    future->stdio_returns = true;
}

void
velo_stdio_call_end(velo_future_t *future)
{
    velo_task_header_t *task = tl_velo_task_running_task;
    if (task == NULL || !future->stdio_returns) {
        return;
    }
    future->result_stdio = task->stdio;
    future->stdio_sent = true;
    task->stdio = NULL;
}

void
velo_stdio_call_return(velo_future_t *future)
{
    velo_task_header_t *task = tl_velo_task_running_task;
    if (task == NULL || !future->stdio_sent) {
        return;
    }
    stdio_table_t *t = future->result_stdio;
    future->result_stdio = NULL;
    future->stdio_sent = false;
    /* What a callee left pending ended with it. */
    if (t != NULL) {
        free(t->pending);
        t->pending = NULL;
        t->pending_step = NULL;
        t->pending_fd = -1;
        t->broken = false;
    }
    /* The caller keeps its own budget: the callee's was given to it. */
    velo_memory_budget_t *keep = NULL;
    int64_t kept = 0;
    if (task->stdio != NULL) {
        keep = task->stdio->budget;
        task->stdio->budget = NULL;
        kept =
            atomic_load_explicit(&task->stdio->charged, memory_order_relaxed);
    }
    /* A callee that came back with no table ran on the default streams; it
     * cannot have unbound the caller's session (a binding is restored before
     * its scope closes), so a table of the caller's own carries it on. */
    if (t == NULL && task->stdio != NULL && task->stdio->session != NULL) {
        t = stdio_table_new(NULL);
        if (t == NULL) {
            VELO_WARNING("task stdio: out of memory, a caller loses its "
                         "session");
        } else {
            t->session = velo_session_retain(task->stdio->session);
        }
    }
    if (t == NULL && keep != NULL) {
        t = stdio_table_new(NULL);
        if (t == NULL) {
            /* Out of memory: the caller runs on unbudgeted from here. */
            VELO_WARNING("task stdio: out of memory, a caller loses its "
                         "Domain memory budget");
            velo_memory_budget_release(keep);
            keep = NULL;
        }
    }
    if (t != NULL) {
        velo_memory_budget_release(t->budget);
        t->budget = keep;
        /* The callee ran on the caller's budget: its count carries on. */
        atomic_store_explicit(&t->charged, keep != NULL ? kept : 0,
                              memory_order_relaxed);
    }
    velo_stdio_table_free(task->stdio);
    task->stdio = t;
}

velo_memory_budget_t *
velo_task_memory_budget_running(void)
{
    /* A thread budget is installed only for a synchronous run and chains to
     * the task's own (velo/memory_budget.h). */
    velo_memory_budget_t *thread = velo_memory_budget_thread();
    if (thread != NULL) {
        return thread;
    }
    velo_task_header_t *task = tl_velo_task_running_task;
    return task != NULL && task->stdio != NULL ? task->stdio->budget : NULL;
}

velo_memory_budget_t *
velo_task_memory_budget(const velo_task_header_t *hdr)
{
    return hdr->stdio != NULL ? hdr->stdio->budget : NULL;
}

bool
velo_task_memory_budget_set(velo_task_header_t *hdr,
                            velo_memory_budget_t *budget)
{
    stdio_table_t *t = hdr->stdio;
    if (t == NULL) {
        if (budget == NULL) {
            return true;
        }
        t = stdio_table_new(NULL);
        if (t == NULL) {
            return false;
        }
        hdr->stdio = t;
    }
    velo_memory_budget_t *old = t->budget;
    t->budget = velo_memory_budget_retain(budget);
    velo_memory_budget_release(old);
    /* Only a task leaving every budget starts over: a nested block's close
     * puts the outer budget back with the count it had run up. */
    if (budget == NULL) {
        atomic_store_explicit(&t->charged, 0, memory_order_relaxed);
    }
    return true;
}

void
velo_task_memory_budget_restore(velo_task_header_t *hdr,
                                velo_memory_budget_t *budget)
{
    /* No table: the task's gut already released it, budget and all. */
    stdio_table_t *t = hdr->stdio;
    if (t == NULL) {
        return;
    }
    (void)velo_task_memory_budget_set(hdr, budget);
    /* All back to the defaults: back to no table, as velo_stdio_set does. */
    if (stdio_table_idle(t)) {
        hdr->stdio = NULL;
        velo_stdio_table_free(t);
    }
}

velo_session_t *
velo_task_session_running(void)
{
    const stdio_table_t *t = stdio_current();
    return t != NULL ? t->session : NULL;
}

velo_session_t *
velo_task_session(const velo_task_header_t *hdr)
{
    return hdr->stdio != NULL ? hdr->stdio->session : NULL;
}

bool
velo_stdio_session_set(velo_session_t *session)
{
    if (session == NULL && stdio_current() == NULL) {
        return true;
    }
    stdio_table_t *t = stdio_current_made();
    if (t == NULL) {
        return false;
    }
    velo_session_t *old = t->session;
    t->session = velo_session_retain(session);
    velo_session_release(old);
    /* All back to the defaults: back to no table, as velo_stdio_set does. */
    if (stdio_table_idle(t)) {
        velo_task_header_t *task = tl_velo_task_running_task;
        if (task != NULL) {
            task->stdio = NULL;
        } else {
            tl_velo_stdio_seed = NULL;
        }
        velo_stdio_table_free(t);
    }
    return true;
}

bool
velo_task_session_set(velo_task_header_t *hdr, velo_session_t *session)
{
    stdio_table_t *t = hdr->stdio;
    if (t == NULL) {
        if (session == NULL) {
            return true;
        }
        t = stdio_table_new(NULL);
        if (t == NULL) {
            return false;
        }
        hdr->stdio = t;
    }
    velo_session_t *old = t->session;
    t->session = velo_session_retain(session);
    velo_session_release(old);
    return true;
}

void
velo_task_session_restore(velo_task_header_t *hdr, velo_session_t *session)
{
    /* No table: the task's gut already released it, session and all. */
    stdio_table_t *t = hdr->stdio;
    if (t == NULL) {
        return;
    }
    (void)velo_task_session_set(hdr, session);
    if (stdio_table_idle(t)) {
        hdr->stdio = NULL;
        velo_stdio_table_free(t);
    }
}

void
velo_task_memory_note(const struct velo_memory_budget *budget, int64_t delta)
{
    velo_task_header_t *task = tl_velo_task_running_task;
    stdio_table_t *t = task != NULL ? task->stdio : NULL;
    if (t != NULL && velo_memory_budget_related(t->budget, budget)) {
        atomic_fetch_add_explicit(&t->charged, delta, memory_order_relaxed);
    }
}

int64_t
velo_task_memory_bytes(const velo_task_header_t *hdr)
{
    const stdio_table_t *t = hdr->stdio;
    if (t == NULL || t->budget == NULL) {
        return 0;
    }
    int64_t n = atomic_load_explicit(&t->charged, memory_order_relaxed);
    return n > 0 ? n : 0;
}
