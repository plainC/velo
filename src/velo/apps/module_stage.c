/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/module_stage.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <io.h>
#define STAGE_CLOSE(fd) velo_ipc_fd_close(fd)
#define STAGE_DUP(fd) velo_ipc_fd_dup(fd)
/* Binary: what reaches these says its own line ends (velo/text_out.h). */
#define STAGE_FDOPEN(fd, mode) _fdopen(fd, "wb")
#else
#include <unistd.h>
#define STAGE_CLOSE(fd) (void)close(fd)
#define STAGE_DUP(fd) dup(fd)
#define STAGE_FDOPEN(fd, mode) fdopen(fd, mode)
#endif

#include "velo/apps/module_command.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/ipc.h"
#include "velo/lang/command_ctx.h"
#include "velo/lang/faultmsg.h"
#include "velo/lang/scratch_file.h"
#include "velo/module.h"
#include "velo/session.h"
#include "velo/task_stdio.h"
#include "velo/text_out.h"

struct velo_apps_stage {
    velo_thread_t thread;
    char *module;
    char *task;
    char *args; /* NULL when the caller passed none. */
    FILE *diag;
    velo_stdio_stream_t *slots[VELO_STDIO_SLOTS]; /* NULL: the process's. */
    int status;
    char *text;      /* NULL for a module's task. */
    int text_status; /* The status of a text stage that wrote it whole. */
    int (*body)(FILE *out, uint32_t num_schedulers, const char *args);
    uint32_t num_schedulers;
    int reply;     /* -1: joined; otherwise this stage frees itself. */
    FILE *own_err; /* diag, when it is ours to close. */
    atomic_bool cancel;
    int64_t job;                 /* The shell job it belongs to, 0 for none. */
    velo_session_t *session;     /* Its module's task runs under it; owned. */
    velo_thread_t running;       /* Its own thread, once running_set. */
    bool running_set;            /* Under g_stages_lock. */
    velo_apps_stage_t *next_run; /* g_stages. */
};

/* The stages from their start to the end of their thread: under
 * g_stages_lock, so a cancel finds one whose thread has yet to run (its flag is
 * read at the thread's first read or write) and never signals a thread that has
 * gone. */
static velo_apps_stage_t *g_stages;
/* Stages started and not yet left, listed or not: a thread that has not reached
 * stage_list is one a cancel has yet to find. */
static atomic_int g_stages_live;
static velo_mutex_t *_Atomic g_stages_lock;

/* Made once, never freed: a stage outlives any teardown that could say when. */
static velo_mutex_t *
stages_lock(void)
{
    velo_mutex_t *lock = atomic_load(&g_stages_lock);
    if (lock != NULL) {
        return lock;
    }
    velo_mutex_t *made = velo_mutex_create();
    if (made == NULL) {
        return NULL;
    }
    if (!atomic_compare_exchange_strong(&g_stages_lock, &lock, made)) {
        velo_mutex_destroy(made);
        return lock;
    }
    return made;
}

static void
stage_release_slots(velo_apps_stage_t *stage)
{
    for (int i = 0; i < VELO_STDIO_SLOTS; i++) {
        velo_stdio_stream_release(stage->slots[i]);
        stage->slots[i] = NULL;
    }
}

static void
stage_free(velo_apps_stage_t *stage)
{
    stage_release_slots(stage);
    velo_session_release(stage->session);
    free(stage->module);
    free(stage->task);
    free(stage->args);
    free(stage->text);
    free(stage);
}

/* True for a slot no `FILE *` can sit on. Text goes to it directly, and what
 * must be a `FILE *` waits in a temporary one (stage_diag_file). */
static bool
stage_slot_is_pipe(const velo_apps_stage_t *stage, velo_stdio_slot_t slot)
{
#if defined(_WIN32)
    return stage->slots[slot] != NULL &&
           velo_ipc_fd_is_pipe(velo_stdio_stream_fd(stage->slots[slot]));
#else
    (void)stage;
    (void)slot;
    return false;
#endif
}

/* A `FILE *` over a slot's descriptor, which keeps its own copy; @p fallback
 * for the process's stream. NULL when the copy could not be made, or a CRT
 * stream cannot hold it: a Windows pipe end, see stage_slot_is_pipe. */
static FILE *
stage_slot_file(const velo_apps_stage_t *stage, velo_stdio_slot_t slot,
                FILE *fallback)
{
    if (stage->slots[slot] == NULL) {
        return fallback;
    }
    if (stage_slot_is_pipe(stage, slot)) {
        return NULL;
    }
    int fd = STAGE_DUP(velo_stdio_stream_fd(stage->slots[slot]));
    FILE *file = fd >= 0 ? STAGE_FDOPEN(fd, "w") : NULL;
    if (file == NULL && fd >= 0) {
        STAGE_CLOSE(fd);
    }
    return file;
}

/* A write that found the reader gone is the status a module's reports. */
static int
stage_write_text(velo_apps_stage_t *stage)
{
#if defined(_WIN32)
    if (stage_slot_is_pipe(stage, VELO_STDIO_OUT)) {
        int fd = velo_stdio_stream_fd(stage->slots[VELO_STDIO_OUT]);
        if (velo_ipc_pipe_write_all(fd, stage->text, strlen(stage->text)) ==
            0) {
            return 0;
        }
        return errno == EPIPE ? VELO_EXIT_BROKEN_PIPE : 1;
    }
#endif
    FILE *out = stage_slot_file(stage, VELO_STDIO_OUT, stdout);
    if (out == NULL) {
        return VELO_APPS_STAGE_REFUSED;
    }
    velo_stdio_write_begin();
    /* Already text: a row wrote it through velo/text_out.h. */
    (void)fputs(stage->text, out); /* text-eol: data */
    int err = errno;
    bool failed = fflush(out) != 0;
    err = err != 0 ? err : errno;
    failed = failed || ferror(out) != 0;
    bool broke = failed && velo_stdio_write_broke(err);
    if (stage->slots[VELO_STDIO_OUT] != NULL) {
        (void)fclose(out);
    }
    if (!failed) {
        return 0;
    }
    return broke ? VELO_EXIT_BROKEN_PIPE : 1;
}

/* A C body's run, its output streamed: a write that found the reader gone
 * is the status a module's reports. */
static int
stage_run_body(velo_apps_stage_t *stage)
{
    const char *args = stage->args != NULL ? stage->args : "";
#if defined(_WIN32)
    if (stage_slot_is_pipe(stage, VELO_STDIO_OUT)) {
        /* A pipe end takes no FILE *: the text goes whole at the end. */
        FILE *mem = velo_apps_stage_tmpfile();
        if (mem == NULL) {
            return VELO_APPS_STAGE_REFUSED;
        }
        int status = stage->body(mem, stage->num_schedulers, args);
        int fd = velo_stdio_stream_fd(stage->slots[VELO_STDIO_OUT]);
        char buf[4096];
        size_t n = 0;
        int wrote = 0;
        int err = 0;
        rewind(mem);
        while (wrote == 0 && (n = fread(buf, 1, sizeof(buf), mem)) > 0) {
            wrote = velo_ipc_pipe_write_all(fd, buf, n);
            err = errno;
        }
        (void)fclose(mem);
        if (wrote == 0) {
            return status;
        }
        return err == EPIPE ? VELO_EXIT_BROKEN_PIPE : 1;
    }
#endif
    FILE *out = stage_slot_file(stage, VELO_STDIO_OUT, stdout);
    if (out == NULL) {
        return VELO_APPS_STAGE_REFUSED;
    }
    int status = stage->body(out, stage->num_schedulers, args);
    velo_stdio_write_begin();
    bool failed = fflush(out) != 0;
    bool broke = failed && velo_stdio_write_broke(errno);
    failed = failed || ferror(out) != 0;
    if (stage->slots[VELO_STDIO_OUT] != NULL) {
        (void)fclose(out);
    }
    /* The body judges its own writes: a gone reader is its status already. */
    if (!failed || status == VELO_EXIT_BROKEN_PIPE) {
        return status;
    }
    return broke ? VELO_EXIT_BROKEN_PIPE : 1;
}

/* The diagnostics of a stage whose stderr is a pipe end, from their file.
 * Before the slots go: a reader's EOF is that release. */
static void
stage_flush_diag(velo_apps_stage_t *stage)
{
#if defined(_WIN32)
    if (stage->own_err == NULL || !stage_slot_is_pipe(stage, VELO_STDIO_ERR)) {
        return;
    }
    int fd = velo_stdio_stream_fd(stage->slots[VELO_STDIO_ERR]);
    char buf[4096];
    size_t n = 0;
    rewind(stage->own_err);
    while ((n = fread(buf, 1, sizeof(buf), stage->own_err)) > 0 &&
           velo_ipc_pipe_write_all(fd, buf, n) == 0) {
    }
#else
    (void)stage;
#endif
}

/* The one way a stage's status leaves: the join reads the field, and a reply
 * stage also says it as a launcher does. */
static void
stage_finish(velo_apps_stage_t *stage)
{
    int reply = stage->reply;
    if (reply < 0) {
        return;
    }
    /* Before the reply: the waiter may end the process. */
    if (stage->own_err != NULL) {
        (void)fclose(stage->own_err);
    }
    char line[32];
    int n = snprintf(line, sizeof(line), "%d\n", stage->status);
    uint32_t written = 0;
    (void)velo_ipc_write(reply, line, (uint32_t)n, &written);
    velo_ipc_close(reply);
    stage_free(stage);
}

/* Puts a stage where a cancel finds it, before its thread exists. With no lock
 * it stays unlisted, a stage no cancel reaches. */
static void
stage_register(velo_apps_stage_t *stage)
{
    velo_mutex_t *lock = stages_lock();
    if (lock == NULL) {
        return;
    }
    velo_mutex_lock(lock);
    stage->next_run = g_stages;
    g_stages = stage;
    velo_mutex_unlock(lock);
}

/* The stage's thread, now running: a cancel may signal it. */
static void
stage_list(velo_apps_stage_t *stage)
{
    velo_mutex_t *lock = stages_lock();
    if (lock != NULL) {
        velo_mutex_lock(lock);
        stage->running = velo_thread_current();
        stage->running_set = true;
        velo_mutex_unlock(lock);
    }
    velo_stdio_cancel_bind(&stage->cancel);
}

static void
stage_delist(velo_apps_stage_t *stage)
{
    velo_mutex_t *lock = atomic_load(&g_stages_lock);
    if (lock == NULL) {
        return;
    }
    velo_mutex_lock(lock);
    for (velo_apps_stage_t **at = &g_stages; *at != NULL;
         at = &(*at)->next_run) {
        if (*at == stage) {
            *at = stage->next_run;
            break;
        }
    }
    velo_mutex_unlock(lock);
}

static void
stage_unlist(velo_apps_stage_t *stage)
{
    velo_stdio_cancel_bind(NULL);
    stage_delist(stage);
}

int
velo_apps_stage_live(void)
{
    return atomic_load(&g_stages_live);
}

/* Asks each listed stage of @p job (a foreground line's for 0) to end; true
 * when one was listed. */
static bool
stage_cancel_matching(int64_t job)
{
    velo_mutex_t *lock = atomic_load(&g_stages_lock);
    if (lock == NULL) {
        return false;
    }
    bool any = false;
    velo_mutex_lock(lock);
    for (velo_apps_stage_t *s = g_stages; s != NULL; s = s->next_run) {
        if (s->job != job) {
            continue;
        }
        any = true;
        atomic_store(&s->cancel, true);
        if (s->running_set) {
            velo_thread_interrupt(&s->running);
        }
    }
    velo_mutex_unlock(lock);
    return any;
}

bool
velo_apps_stage_cancel_foreground(void)
{
    return stage_cancel_matching(0);
}

bool
velo_apps_stage_cancel_job(int64_t job)
{
    return job > 0 && stage_cancel_matching(job);
}

/* The thread's last act on a stage, which a reply stage does not outlive. */
static void
stage_leave(velo_apps_stage_t *stage)
{
    stage_unlist(stage);
    if (atomic_load(&stage->cancel)) {
        stage->status = VELO_APPS_STAGE_CANCELLED;
    }
    stage_flush_diag(stage);
    stage_release_slots(stage);
    (void)atomic_fetch_sub(&g_stages_live, 1);
    stage_finish(stage);
}

static void *
stage_main(void *arg)
{
    /* tests/system/systest/shell.py's STAGE_THREAD counts a line's stages by
     * this name. */
    velo_thread_set_name("velo-stage");
    velo_apps_stage_t *stage = arg;
    stage_list(stage);
    if (stage->body != NULL) {
        stage->status = stage_run_body(stage);
        stage_leave(stage);
        return NULL;
    }
    if (stage->text != NULL) {
        stage->status = stage_write_text(stage);
        if (stage->status == 0) {
            stage->status = stage->text_status;
        }
        stage_leave(stage);
        return NULL;
    }
    uint32_t prev_schedulers =
        velo_lang_set_command_num_schedulers(stage->num_schedulers);
    /* This thread has no task, so these land in the seed the task inherits. */
    bool seeded = velo_stdio_session_set(stage->session);
    for (int i = 0; i < VELO_STDIO_SLOTS; i++) {
        seeded =
            seeded && velo_stdio_set((velo_stdio_slot_t)i, stage->slots[i]);
    }
    velo_module_result_t result;
    memset(&result, 0, sizeof(result));
    int have = -1;
    if (seeded) {
        have = velo_apps_module_command_run_streams(
            stage->module, stage->task, stage->diag, stage->args, &result);
    }
    for (int i = 0; i < VELO_STDIO_SLOTS; i++) {
        (void)velo_stdio_set((velo_stdio_slot_t)i, NULL);
    }
    (void)velo_stdio_session_set(NULL);
    if (have < 0) {
        stage->status = VELO_APPS_STAGE_REFUSED;
    } else if (have == 1 && result.fault != 0 &&
               velo_lang_fault_is_broken_pipe(result.text)) {
        stage->status = VELO_EXIT_BROKEN_PIPE;
    } else if (have == 1) {
        stage->status = result.status;
        if (result.status != 0 && result.text[0] != '\0' &&
            !atomic_load(&stage->cancel)) {
            velo_text_printf(stage->diag, "%s\n", result.text);
        }
    }
    (void)velo_lang_set_command_num_schedulers(prev_schedulers);
    /* Now, not at the join: the next stage's EOF is this close. */
    stage_leave(stage);
    return NULL;
}

FILE *
velo_apps_stage_tmpfile(void)
{
    return velo_lang_scratch_file();
}

/* Where a reply stage's diagnostics go: NULL for the process's stderr. */
static FILE *
stage_diag_file(const velo_apps_stage_t *stage)
{
    if (stage->slots[VELO_STDIO_ERR] == NULL) {
        return NULL;
    }
    if (stage_slot_is_pipe(stage, VELO_STDIO_ERR)) {
        return velo_apps_stage_tmpfile();
    }
    return stage_slot_file(stage, VELO_STDIO_ERR, stderr);
}

static char *
stage_copy(const char *text)
{
    size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    if (copy != NULL) {
        memcpy(copy, text, n);
    }
    return copy;
}

/* Takes the strings and a view of each descriptor; the thread is the caller's
 * to start. */
static velo_apps_stage_t *
stage_prepare(const char *module, const char *task, const char *args,
              const int stdio[3], FILE *diag)
{
    velo_apps_stage_t *stage = calloc(1, sizeof(*stage));
    if (stage == NULL) {
        return NULL;
    }
    stage->diag = diag;
    stage->reply = -1;
    stage->module = module != NULL ? stage_copy(module) : NULL;
    stage->task = task != NULL ? stage_copy(task) : NULL;
    stage->args = args != NULL ? stage_copy(args) : NULL;
    bool ok = (module == NULL || stage->module != NULL) &&
              (task == NULL || stage->task != NULL) &&
              (args == NULL || stage->args != NULL);
    for (int i = 0; ok && i < VELO_STDIO_SLOTS; i++) {
        if (stdio[i] < 0) {
            continue;
        }
        int view = velo_ipc_blocking_view(stdio[i]);
        stage->slots[i] = view >= 0 ? velo_stdio_stream_of_fd(view) : NULL;
        if (stage->slots[i] == NULL) {
            if (view >= 0) {
                STAGE_CLOSE(view);
            }
            ok = false;
        }
    }
    if (!ok) {
        stage_free(stage);
        return NULL;
    }
    return stage;
}

velo_apps_stage_t *
velo_apps_stage_start(const char *module, const char *task, const char *args,
                      const int stdio[3], FILE *diag)
{
    velo_apps_stage_t *stage = stage_prepare(module, task, args, stdio, diag);
    if (stage == NULL) {
        return NULL;
    }
    (void)atomic_fetch_add(&g_stages_live, 1);
    stage_register(stage);
    if (velo_thread_spawn(&stage->thread, stage_main, stage) != 0) {
        stage_delist(stage);
        (void)atomic_fetch_sub(&g_stages_live, 1);
        stage_free(stage);
        return NULL;
    }
    return stage;
}

bool
velo_apps_stage_start_reply(const velo_apps_stage_spec_t *spec, int reply)
{
    velo_apps_stage_t *stage = stage_prepare(spec->module, spec->task,
                                             spec->args, spec->stdio, stderr);
    if (stage == NULL) {
        return false;
    }
    stage->text = spec->text != NULL ? stage_copy(spec->text) : NULL;
    if (spec->text != NULL && stage->text == NULL) {
        stage_free(stage);
        return false;
    }
    stage->text_status = spec->text_status;
    stage->body = spec->body;
    stage->num_schedulers = spec->num_schedulers;
    stage->job = spec->job;
    stage->session = velo_session_retain(spec->session);
    stage->own_err = stage_diag_file(stage);
    if (stage->own_err != NULL) {
        stage->diag = stage->own_err;
    }
    stage->reply = reply;
    velo_thread_t thread;
    (void)atomic_fetch_add(&g_stages_live, 1);
    stage_register(stage);
    if (velo_thread_spawn(&thread, stage_main, stage) != 0) {
        stage_delist(stage);
        (void)atomic_fetch_sub(&g_stages_live, 1);
        stage->reply = -1;
        if (stage->own_err != NULL) {
            (void)fclose(stage->own_err);
        }
        stage_free(stage);
        return false;
    }
    (void)velo_thread_detach(&thread);
    return true;
}

int
velo_apps_stage_join(velo_apps_stage_t *stage)
{
    (void)velo_thread_join(&stage->thread);
    int status = stage->status;
    stage_free(stage);
    return status;
}
