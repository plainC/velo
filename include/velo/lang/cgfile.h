/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgfile.h
 * @brief The C backend's fixed file-I/O glue.
 *
 * Thin, program-independent wrappers over the core File API (velo/lang/file.h)
 * that stand in for inline expansion into every file program: stdin()
 * answers the task's one stdin File; lines() drives the blocking read to EOF
 * then splits the buffer into a native List[str] (each line a velo_cgstr
 * aliasing the File buffer, kept alive by the pool until terminate);
 * open()/write()/put open a path (faulting via velo_cgfault on a bad mode /
 * open error) and write bytes; close() releases the handle. Like the rest of
 * the codegen runtime these are `static inline` helpers the generated C
 * `#include`s instead of expanding.
 *
 * Boxing-free: strings/lists cross as velo_cgstr / velo_list_i64 (cgobj.h),
 * never a boxed value. The fault path shares velo_cgfault with the rest of the
 * runtime (cgrt.h), so its exception-frame behaviour matches everywhere.
 */
#ifndef VELO_LANG_CGFILE_H
#define VELO_LANG_CGFILE_H

#include <errno.h>
#include <stdbool.h> /* bool (velo_cg_for_file_done) */
#include <stddef.h>  /* size_t */
#include <stdint.h>
#include <stdlib.h> /* free (print's text copy) */
#include <string.h> /* memcpy (open path copy) */

#include "velo/arena.h"         /* velo_arena_t */
#include "velo/file.h"          /* VELO_FILE_ERROR */
#include "velo/lang/cgobj.h"    /* velo_cgstr + velo_list_i64 + velo_cgalloc */
#include "velo/lang/cgrt.h"     /* velo_cgfault */
#include "velo/lang/faultmsg.h" /* velo_lang_fault_kind_t (velo_cgfault_kind) */
#include "velo/lang/file.h"     /* velo_lang_file + pool + ops */
#include "velo/lang/print_stream.h" /* velo_lang_print_put, _park, _flush */
#include "velo/task_pipeline.h"     /* velo_task_terminate_self */
#include "velo/task_stdio.h"        /* the slots */
#include "velo/types.h"             /* velo_error_code_t */

static inline velo_list_i64 *
velo_cg_lines(velo_arena_t *velo__arena, struct velo_lang_file *velo__f,
              velo_error_code_t *velo__err)
{
    velo_list_i64 *velo__out =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    if (velo__f == NULL)
        return velo__out;
    if (velo_lang_file_drive_blocking(velo__f, 0) == VELO_FILE_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_READ_ERROR);
        return velo__out;
    }
    const char *velo__b = NULL;
    size_t velo__n = 0;
    velo_lang_file_take_rest(velo__f, &velo__b, &velo__n);
    size_t velo__s = 0;
    for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
        if (velo__b[velo__i] == '\n') {
            velo_cglist_i64_append(
                velo__arena, velo__out,
                (int64_t)velo_cgstr_lit(
                    velo__arena, velo__b + velo__s,
                    (int64_t)velo_lang_file_line_len(velo__b + velo__s,
                                                     velo__i - velo__s)));
            velo__s = velo__i + 1;
        }
    }
    if (velo__s < velo__n) {
        velo_cglist_i64_append(
            velo__arena, velo__out,
            (int64_t)velo_cgstr_lit(velo__arena, velo__b + velo__s,
                                    (int64_t)(velo__n - velo__s)));
    }
    return velo__out;
}
/* read(f): the whole remaining file as ONE velo_cgstr (raw bytes, aliasing
 * the File buffer exactly as lines() does — kept alive by the pool until
 * terminate). Mirrors the VM's read(): drive to EOF, take_rest. */
static inline velo_cgstr *
velo_cg_read(velo_arena_t *velo__arena, struct velo_lang_file *velo__f,
             velo_error_code_t *velo__err)
{
    if (velo__f == NULL) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    if (velo_lang_file_drive_blocking(velo__f, 0) == VELO_FILE_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_READ_ERROR);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    const char *velo__b = NULL;
    size_t velo__n = 0;
    velo_lang_file_take_rest(velo__f, &velo__b, &velo__n);
    return velo_cgstr_lit(velo__arena, velo__b, (int64_t)velo__n);
}
/* read(f, n): at most n bytes as a COPY (the read buffer is restarted by the
 * next chunk, so an alias would dangle), "" at EOF. n <= 0 faults like the
 * VM. Drives blocking, as read(f) does. */
static inline velo_cgstr *
velo_cg_read_n(velo_arena_t *velo__arena, struct velo_lang_file *velo__f,
               int64_t velo__n, velo_error_code_t *velo__err)
{
    if (velo__f == NULL) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    if (velo__n <= 0) {
        *velo__err = VELO_ERROR_LANG_RUNTIME;
        velo_cgmsg(VELO_LANG_FAULT_READ_MAX_TEXT);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    if (velo_lang_file_drive_chunk_blocking(velo__f, (size_t)velo__n) ==
        VELO_FILE_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_READ_ERROR);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    const char *velo__b = NULL;
    size_t velo__len = 0;
    velo_lang_file_take_chunk(velo__f, (size_t)velo__n, &velo__b, &velo__len);
    velo_cgstr velo__alias = {velo__b, (int64_t)velo__len};
    return velo_cgstr_dup(velo__arena, &velo__alias);
}
/* readline(f): the next line as a velo_cgstr (terminating newline KEPT: "\n"
 * for a blank line, "" only at EOF), driving only until one line is buffered
 * (need_line — so an interactive stream is not slurped to EOF). Mirrors the
 * VM's readline: drive, take_line_nl.
 *
 * The returned string is a COPY (velo_cgstr_dup), not an alias
 * (velo_cgstr_lit) of the File's read buffer — velo_lang_file_read_step
 * grows that buffer with realloc as more bytes arrive, which for a
 * REGULAR file never happens after the first fill (the whole file is
 * buffered in one step) but for stdin/a pipe can happen on every
 * subsequent pull. An aliasing line would then dangle the moment the next
 * pull reallocs, a heap-use-after-free ITER-FILE review found reachable
 * through `for line in stdin()` (and, pre-existing, an equivalent manual
 * `readline()` loop) — the VM never has this hazard, since
 * velo_lang_string_new already copies. velo__arena is the task's own
 * per-run arena, so the copy's lifetime is exactly the borrowing rule
 * every other by-value native string already follows. */
static inline velo_cgstr *
velo_cg_readline(velo_arena_t *velo__arena, struct velo_lang_file *velo__f,
                 velo_error_code_t *velo__err)
{
    if (velo__f == NULL) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    if (velo_lang_file_drive_blocking(velo__f, 1) == VELO_FILE_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_READ_ERROR);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    const char *velo__b = NULL;
    size_t velo__n = 0;
    velo_lang_file_take_line_nl(velo__f, &velo__b, &velo__n);
    velo_cgstr velo__alias = {velo__b, (int64_t)velo__n};
    return velo_cgstr_dup(velo__arena, &velo__alias);
}
/* The line `for line in f` yields: velo_cg_readline's line WITHOUT its
 * terminating newline (the VM's FOR_ITER arm reads the same take_line). The
 * loop's own velo_cg_for_file_done has already driven the read. */
static inline velo_cgstr *
velo_cg_for_file_line(velo_arena_t *velo__arena, struct velo_lang_file *velo__f)
{
    if (velo__f == NULL) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    const char *velo__b = NULL;
    size_t velo__n = 0;
    velo_lang_file_take_line(velo__f, &velo__b, &velo__n);
    velo_cgstr velo__alias = {velo__b, (int64_t)velo__n};
    return velo_cgstr_dup(velo__arena, &velo__alias);
}
/* `for line in f` (ITER-FILE): the loop's own
 * termination test, called from the `for` header BEFORE velo_cg_for_file_line
 * takes the line. A read ERROR faults exactly like a direct readline() call
 * (matching the VM's FOR_ITER FILE arm); a NULL file (a faulting argument
 * expression, mirroring velo_cg_readline's own NULL guard) ends the loop with
 * no fault of its own — the fault already latched upstream. Otherwise this is
 * velo_lang_file_line_exhausted's TRUE-EOF test, not `line == ""`: a blank
 * line mid-file must not be read as the end (see that function's doc). */
static inline bool
velo_cg_for_file_done(struct velo_lang_file *velo__f,
                      velo_error_code_t *velo__err)
{
    if (velo__f == NULL) {
        return true;
    }
    if (velo_lang_file_drive_blocking(velo__f, 1) == VELO_FILE_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_READ_ERROR);
        return true;
    }
    return velo_lang_file_line_exhausted(velo__f);
}
/* The fallible open's core shim (`File ! IoError`, docs/lang/error-model.md
 * builtin arc): the open's OWN failure is the EXPECTED error, reported
 * through @p velo__orc for the per-program velo_cgopen_eu wrapper to wrap
 * as an IoError VALUE; a bad mode string, a bad @p velo__perm or pool
 * exhaustion is a programmer error / resource fault and still latches
 * velo__err. */
static inline struct velo_lang_file *
velo_cg_open(velo_lang_file_pool_t *velo__files, velo_arena_t *velo__arena,
             velo_cgstr *velo__path, velo_cgstr *velo__mode, int64_t velo__perm,
             velo_error_code_t *velo__err, velo_error_code_t *velo__orc)
{
    /* The call site inlines `velo__path` straight into this call (the same
     * shape as velo_cg_write/velo_cg_close_file below), so a faulting path
     * argument (`open(paths[i], "w")` with `i` out of range) hands us a
     * NULL default with the latch already set — check it before the very
     * first thing this shim does is dereference that pointer. */
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    char *velo__p =
        velo_cgalloc(velo__arena, (size_t)velo__path->velo__len + 1);
    if (velo__p == NULL) {
        /* velo_cgalloc has already latched the OOM; NULL is this shim's own
         * spelling for "no file", which every caller already handles. */
        return NULL;
    }
    memcpy(velo__p, velo__path->velo__bytes, (size_t)velo__path->velo__len);
    velo__p[velo__path->velo__len] = '\0';
    velo_lang_open_mode_t velo__m = VELO_LANG_OPEN_READ;
    if (velo__mode != NULL) {
        velo__m = velo_lang_file_open_mode_parse(velo__mode->velo__bytes,
                                                 (size_t)velo__mode->velo__len);
        if (velo__m == VELO_LANG_OPEN_BAD) {
            velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_OPEN_BAD_MODE);
            return NULL;
        }
    }
    if (velo__perm < 0 || velo__perm > VELO_LANG_OPEN_PERM_MAX) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_OPEN_BAD_PERM);
        return NULL;
    }
    struct velo_lang_file *velo__f = velo_lang_file_new(velo__files);
    if (velo__f == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
        return NULL;
    }
    velo_error_code_t velo__rc =
        velo_lang_file_open_as(velo__f, velo__p, velo__m, (int)velo__perm);
    if (velo__rc != VELO_SUCCESS) {
        *velo__orc = velo__rc; /* expected: the caller wraps an IoError */
        /* The expected path loops (retry on IoError): give the failed
         * handle back rather than accumulate it until teardown. */
        velo_lang_file_pool_drop(velo__files, velo__f);
        return NULL;
    }
    return velo__f;
}
/* An open at a FILE PARK SITE: the `open` row's prepare
 * (velo_lang_file_open_call_create), its refusal latched. NULL once
 * velo__err is latched, here or by an argument. */
static inline void *
velo_cg_open_prepare(velo_cgstr *velo__path, velo_cgstr *velo__mode,
                     int64_t velo__perm, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    velo_lang_fault_kind_t velo__k;
    velo_lang_open_call_t *velo__c = velo_lang_file_open_call_create(
        velo__path, velo__mode, velo__perm, &velo__k);
    if (velo__c == NULL) {
        velo_cgfault_kind(velo__err, velo__k);
    }
    return velo__c;
}
/* The parked open's answer (velo_lang_file_open_take), velo_cg_open's
 * contract: the File, or NULL with the open's own failure in @p velo__orc
 * (the expected error) or the latch set. */
static inline struct velo_lang_file *
velo_cg_open_finish(velo_lang_file_pool_t *velo__files, void *velo__ctx,
                    velo_error_code_t *velo__err, velo_error_code_t *velo__orc)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    struct velo_lang_file *velo__f = NULL;
    velo_error_code_t velo__rc = velo_lang_file_open_take(
        (velo_lang_open_call_t *)velo__ctx, velo__files, &velo__f);
    if (velo__rc == VELO_ERROR_OUT_OF_MEMORY) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    } else if (velo__rc != VELO_SUCCESS) {
        *velo__orc = velo__rc; /* expected: the caller wraps an IoError */
    }
    return velo__f;
}
/* The path of the parked open @p velo__ctx, for its IoError. */
static inline velo_cgstr *
velo_cg_open_path(velo_arena_t *velo__arena, const void *velo__ctx)
{
    const velo_lang_open_call_t *velo__c =
        (const velo_lang_open_call_t *)velo__ctx;
    velo_cgstr velo__s = {velo__c->path, (int64_t)velo__c->len};
    return velo_cgstr_dup(velo__arena, &velo__s);
}
/* The fault of a sync write that failed. Its reader having gone has a kind of
 * its own, the one the drivers end the run quietly on. errno is the write's. */
static inline velo_lang_fault_kind_t
velo_cg_write_fault(const struct velo_lang_file *velo__f,
                    velo_lang_fault_kind_t velo__other)
{
    return velo__f->pipe && errno == EPIPE ? VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK
                                           : velo__other;
}
/* write(f, s): drain the bytes to the fd; a write FAILURE (a closed pipe, a
 * write to a closed File) latches velo__err as a runtime fault, matching the
 * VM's VELO_OP_IO_WRITE "write error" fault. A File from open() latches a
 * failed write on itself instead (velo/lang/file.h), and its close faults.
 * The int return is the requested length exactly as before, harmless once
 * the latch is set: the statement guard skips the rest of the body and the
 * task dies with the fault.
 */
static inline int64_t
velo_cg_write(struct velo_lang_file *velo__f, velo_cgstr *velo__s,
              velo_error_code_t *velo__err)
{
    /* The call site inlines both arguments straight into this call (no
     * temp-and-check step the way print's render is guarded), so a faulting
     * argument (e.g. `write(f, xs[i])` with `i` out of range) is evaluated to
     * a NULL/zero default and handed to us with the latch already set —
     * `velo__s` (and `velo__f` — `write(boxes[i].f, ...)` reaches the same
     * NULL through a struct field) is not a value this program ever meant
     * to write. Check the latch FIRST and no-op rather than dereference it:
     * the VM never calls the underlying write when the argument faults, and
     * this file's own open() checks the same latch before touching its own
     * pointer argument. */
    if (*velo__err != VELO_SUCCESS) {
        return 0;
    }
    /* A File not open for writing faults before any write, as the VM does.
     * A write FAILURE latches velo__err as a runtime fault, matching the VM's
     * VELO_OP_IO_WRITE "write error". */
    if (!velo_lang_file_writable(velo__f)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_WRITE_NOT_WRITABLE);
        return 0;
    }
    if (velo_lang_file_write_blocking(velo__f, velo__s->velo__bytes,
                                      (size_t)velo__s->velo__len) !=
        VELO_SUCCESS) {
        velo_cgfault_kind(
            velo__err,
            velo_cg_write_fault(velo__f, VELO_LANG_FAULT_FILE_WRITE_ERROR));
    }
    return velo__s->velo__len;
}
/* The print(…, file=f) byte sink: same fault contract as velo_cg_write, so a
 * failed sink write latches (matching the VM's "print(file=) write error").
 * A File not opened for writing (stdin(), an "r" open) is the VM's own
 * earlier check and wording, never a write error. */
static inline void
velo_cg_put(struct velo_lang_file *velo__f, const char *velo__b, size_t velo__n,
            velo_error_code_t *velo__err)
{
    if (!velo_lang_file_writable(velo__f)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE);
        return;
    }
    char velo__scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
    char *velo__owned;
    size_t velo__tn;
    const char *velo__t =
        velo_lang_print_text(velo__b, velo__n, velo__scratch,
                             sizeof(velo__scratch), &velo__owned, &velo__tn);
    if (velo__t == NULL || velo_lang_file_write_blocking(
                               velo__f, velo__t, velo__tn) != VELO_SUCCESS) {
        velo_cgfault_kind(velo__err,
                          velo_cg_write_fault(
                              velo__f, VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR));
    }
    free(velo__owned);
}
/* print to the stdout slot in a program with no pipe. Nothing parks here: a
 * descriptor that will not take the line is waited for in place, on both
 * backends. A write failure is the VM's fault. */
static inline void
velo_cg_print_put(const char *velo__b, size_t velo__n,
                  velo_error_code_t *velo__err)
{
    velo_stdio_step_t velo__step = velo_lang_print_put(velo__b, velo__n);
    if (velo__step == VELO_STDIO_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);
    } else if (velo__step == VELO_STDIO_BROKEN) {
        /* No park to end at: the fault edge is this task's way out. */
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK);
    }
}
/* The parking twins, emitted under the pipe latch: a statement stages through
 * these and the drain behind it (emit_async_io_park) settles the rest. */
#define VELO_CG_IO_ENDED (-2) /* the reader has gone: this task is ending */
/* Park on the offloaded job's future (velo_cg_io_future), not on a fd. */
#define VELO_CG_IO_AWAIT (-3)
static inline void
velo_cg_io_settle(velo_stdio_step_t velo__step, int velo__fault,
                  velo_error_code_t *velo__err)
{
    if (velo__step == VELO_STDIO_BROKEN) {
        velo_stdio_mark_broken();
    } else if (velo__step == VELO_STDIO_ERROR) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__fault);
    }
}
static inline void
velo_cg_put_park(struct velo_lang_file *velo__f, const char *velo__b,
                 size_t velo__n, velo_error_code_t *velo__err)
{
    if (!velo_lang_file_writable(velo__f)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE);
        return;
    }
    char velo__scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
    char *velo__owned;
    size_t velo__tn;
    const char *velo__t =
        velo_lang_print_text(velo__b, velo__n, velo__scratch,
                             sizeof(velo__scratch), &velo__owned, &velo__tn);
    velo_cg_io_settle(
        velo__t != NULL ? velo_lang_file_write_park(velo__f, velo__t, velo__tn)
                        : VELO_STDIO_ERROR,
        VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR, velo__err);
    free(velo__owned);
}
static inline void
velo_cg_print_park(const char *velo__b, size_t velo__n,
                   velo_error_code_t *velo__err)
{
    velo_cg_io_settle(velo_lang_print_put_park(velo__b, velo__n),
                      VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR, velo__err);
}
/* The no-park twins, for the contexts the VM runs with no_park set under the
 * pipe latch (a generator body, a `__str__`, a cancel-time cleanup): the write
 * is tried in place and settled at once. A full pipe or a gone reader is a
 * fault, the VM's. */
static inline void
velo_cg_nopark_settle(velo_stdio_step_t velo__step, int velo__fault,
                      velo_error_code_t *velo__err)
{
    if (velo__step == VELO_STDIO_WOULDBLOCK) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PIPE_FULL_NO_PARK);
    } else if (velo__step == VELO_STDIO_BROKEN) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK);
    } else if (velo__step == VELO_STDIO_ERROR) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__fault);
    }
}
static inline void
velo_cg_print_nopark(const char *velo__b, size_t velo__n,
                     velo_error_code_t *velo__err)
{
    velo_cg_nopark_settle(velo_lang_print_put_nopark(velo__b, velo__n),
                          VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR, velo__err);
}
static inline void
velo_cg_put_nopark(struct velo_lang_file *velo__f, const char *velo__b,
                   size_t velo__n, velo_error_code_t *velo__err)
{
    if (!velo_lang_file_writable(velo__f)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE);
        return;
    }
    char velo__scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
    char *velo__owned;
    size_t velo__tn;
    const char *velo__t =
        velo_lang_print_text(velo__b, velo__n, velo__scratch,
                             sizeof(velo__scratch), &velo__owned, &velo__tn);
    velo_cg_nopark_settle(velo__t != NULL ? velo_lang_file_write_nopark(
                                                velo__f, velo__t, velo__tn)
                                          : VELO_STDIO_ERROR,
                          VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR, velo__err);
    free(velo__owned);
}
/* print(…, flush=True) once its line is out, @p velo__f NULL for the stdout
 * slot: the line's stream's buffer goes to the OS (velo_lang_print_flush). A
 * line that faulted flushes nothing. The first is a program's with no pipe,
 * the second the parking twin. */
static inline void
velo_cg_print_flush(struct velo_lang_file *velo__f,
                    velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    velo_stdio_step_t velo__step = velo_lang_print_flush(velo__f);
    if (velo__step == VELO_STDIO_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);
    } else if (velo__step == VELO_STDIO_BROKEN) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK);
    }
}
static inline void
velo_cg_print_flush_park(struct velo_lang_file *velo__f,
                         velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    velo_cg_io_settle(velo_lang_print_flush(velo__f),
                      VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR, velo__err);
}
static inline int64_t
velo_cg_write_park(struct velo_lang_file *velo__f, const velo_cgstr *velo__s,
                   velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return 0;
    }
    if (!velo_lang_file_writable(velo__f)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_WRITE_NOT_WRITABLE);
        return 0;
    }
    velo_cg_io_settle(velo_lang_file_write_park(velo__f, velo__s->velo__bytes,
                                                (size_t)velo__s->velo__len),
                      VELO_LANG_FAULT_FILE_WRITE_ERROR, velo__err);
    return velo__s->velo__len;
}
static inline int64_t
velo_cg_write_nopark(struct velo_lang_file *velo__f, const velo_cgstr *velo__s,
                     velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return 0;
    }
    if (!velo_lang_file_writable(velo__f)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_WRITE_NOT_WRITABLE);
        return 0;
    }
    velo_cg_nopark_settle(
        velo_lang_file_write_nopark(velo__f, velo__s->velo__bytes,
                                    (size_t)velo__s->velo__len),
        VELO_LANG_FAULT_FILE_WRITE_ERROR, velo__err);
    return velo__s->velo__len;
}
/* The fd to park on, -1 to go on, VELO_CG_IO_ENDED when the writer ends. */
static inline int
velo_cg_drain(velo_task_header_t *velo__self, velo_error_code_t *velo__err)
{
    velo_stdio_step_t velo__step = velo_stdio_drain();
    if (velo__step == VELO_STDIO_WOULDBLOCK) {
        return velo_stdio_pending_future() != NULL ? VELO_CG_IO_AWAIT
                                                   : velo_stdio_pending_fd();
    }
    if (velo__step == VELO_STDIO_BROKEN) {
        velo_task_terminate_self(velo__self);
        return VELO_CG_IO_ENDED;
    }
    if (velo__step == VELO_STDIO_ERROR) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);
    }
    return -1;
}
/* Before a read: the fd to park on, or -1 when the read will not block. The
 * read that follows reports an error of its own. Mode as IO_READ's: 0 line, 1
 * to EOF, 3 at most @p velo__n bytes. */
static inline int
velo_cg_fill(struct velo_lang_file *velo__f, int velo__mode, int64_t velo__n,
             const velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__f == NULL ||
        (velo__mode == 3 && velo__n <= 0)) {
        return -1;
    }
    velo_file_step_t velo__step =
        velo__mode == 3
            ? velo_lang_file_need_chunk(velo__f, (size_t)velo__n, true)
        : velo__mode == 0 ? velo_lang_file_need_line(velo__f, true)
                          : velo_lang_file_need_all(velo__f, true);
    if (velo__step != VELO_FILE_WOULDBLOCK) {
        return -1;
    }
    return velo__f->job != NULL ? VELO_CG_IO_AWAIT : velo__f->reader.fd;
}
/* The future a VELO_CG_IO_AWAIT parks on: @p velo__f's job after a fill,
 * the pending write's after a drain (@p velo__f NULL). */
static inline velo_future_t *
velo_cg_io_future(const struct velo_lang_file *velo__f)
{
    return velo__f != NULL ? velo_lang_file_job_future(velo__f)
                           : velo_stdio_pending_future();
}
/* A slot File: stdin(), stdout(), stderr(); one per slot and task
 * (velo_lang_file_slot). */
static inline struct velo_lang_file *
velo_cg_slot_file(velo_lang_file_pool_t *velo__files, velo_stdio_slot_t velo__s,
                  velo_error_code_t *velo__err)
{
    velo_error_code_t velo__rc = VELO_ERROR_OUT_OF_MEMORY;
    struct velo_lang_file *velo__f =
        velo_lang_file_slot(velo__files, velo__s, &velo__rc);
    if (velo__f == NULL) {
        (void)velo_cgfault_kind_code(velo__err, velo__rc,
                                     velo__rc == VELO_ERROR_OUT_OF_MEMORY
                                         ? VELO_LANG_FAULT_OOM
                                         : VELO_LANG_FAULT_STDIO_UNAVAILABLE);
        return NULL;
    }
    return velo__f;
}
static inline struct velo_lang_file *
velo_cg_stdin(velo_lang_file_pool_t *velo__files, velo_error_code_t *velo__err)
{
    return velo_cg_slot_file(velo__files, VELO_STDIO_IN, velo__err);
}
static inline void
velo_cg_set_slot(struct velo_lang_file *velo__f, velo_stdio_slot_t velo__s,
                 velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__f == NULL) {
        return;
    }
    velo_error_code_t velo__rc = velo_lang_file_set_slot(velo__f, velo__s);
    if (velo__rc != VELO_SUCCESS) {
        (void)velo_cgfault_kind_code(
            velo__err,
            velo__rc == VELO_ERROR_FILE_OPEN ? VELO_ERROR_LANG_RUNTIME
                                             : velo__rc,
            velo__rc == VELO_ERROR_OUT_OF_MEMORY ? VELO_LANG_FAULT_OOM
            : velo__rc == VELO_ERROR_FILE_OPEN
                ? VELO_LANG_FAULT_STDIO_UNAVAILABLE
            : velo__s == VELO_STDIO_IN ? VELO_LANG_FAULT_STDIO_NOT_READABLE
                                       : VELO_LANG_FAULT_STDIO_NOT_WRITABLE);
    }
}
static inline struct velo_lang_file *
velo_cg_pipe(velo_lang_file_pool_t *velo__files, velo_error_code_t *velo__err)
{
    struct velo_lang_file *velo__f = velo_lang_file_new(velo__files);
    if (velo__f == NULL || velo_lang_file_pipe(velo__f) != VELO_SUCCESS) {
        velo_lang_file_pool_drop(velo__files, velo__f);
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_LANG_RUNTIME,
                                     VELO_LANG_FAULT_PIPE_UNAVAILABLE);
        return NULL;
    }
    return velo__f;
}
static inline struct velo_lang_file *
velo_cg_pipe_writer(velo_lang_file_pool_t *velo__files,
                    struct velo_lang_file *velo__r,
                    velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__r == NULL) {
        return NULL;
    }
    struct velo_lang_file *velo__w = velo_lang_file_new(velo__files);
    if (velo__w == NULL || !velo_lang_file_pipe_writer(velo__r, velo__w)) {
        velo_lang_file_pool_drop(velo__files, velo__w);
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_LANG_RUNTIME,
                                     VELO_LANG_FAULT_NOT_A_PIPE);
        return NULL;
    }
    return velo__w;
}
/* `close(File)`, and so a `with` exit: the call site inlines its argument
 * straight into this call (there is no per-argument temp), so
 * `close(files[i])` with `i` out of range hands us a NULL default with the
 * latch already set. Same shape and same fix as velo_cg_write above: check
 * the latch before touching the File. An unconsumed latched write error
 * faults here, as the VM's nat_close does (velo_lang_file_close_faults). */
static inline void
velo_cg_close_file(struct velo_lang_file *velo__f, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    if (velo_lang_file_close_faults(velo__f)) {
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_FILE_WRITE,
                                     VELO_LANG_FAULT_FILE_WRITE_ERROR);
    }
}

#endif /* VELO_LANG_CGFILE_H */
