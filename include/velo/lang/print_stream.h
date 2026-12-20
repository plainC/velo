/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file print_stream.h
 * @brief Where a running velo program's `print` goes (EMB4).
 *
 * A velo program says "output" by calling `print`, and until EMB4 that meant
 * the process stdout on both backends — a `FILE *` nobody could redirect. That
 * is the wrong contract for the surface EMB3 opened: a command handler is
 * handed a `FILE *out` and every C builtin `fprintf`s to it, so a velo command
 * that wrote to stdout would miss the stream its caller reads.
 *
 * So `print` writes to THIS stream instead, and a caller that wants the text
 * installs its own around the call:
 *
 * ```c
 * FILE *prev = velo_lang_set_print_stream(out);
 * ... run the velo task ...
 * (void)velo_lang_set_print_stream(prev);
 * ```
 *
 * @ref velo_apps_module_command_run is the one in-tree caller that does this;
 * a host driving a generated task itself may do the same.
 *
 * THE OWNERSHIP QUESTION IS ANSWERED BY THE STREAM, not by a buffer contract.
 * Text crossing this boundary is COPIED — `fwrite` puts the bytes in the
 * caller's stream — so no pointer into the task's arena or string pool ever
 * escapes, and the arena may be torn down the instant the task terminates. That
 * is the same conclusion the struct-invariant work reached for conversions
 * (copy, never alias) and the one an aliased `str` return would have had to
 * re-litigate; here it falls out of the mechanism rather than being imposed on
 * it.
 *
 * WHAT IT DOES NOT REDIRECT, deliberately:
 *
 * - `print(value, file=f)`. That names an explicit destination the PROGRAM
 *   chose, exactly as `fprintf(fp, …)` does in C, and a shell redirecting a
 *   command's standard output does not redirect the files it opens. The
 *   `file=` bytes go to the File.
 * - anything an `@extern` C function prints. It was never velo's stream.
 * - `velo_cgalloc_die`'s fatal report (cgobj.h), which is a diagnostic on
 *   stderr and stays there.
 *
 * BOTH BACKENDS READ IT. The bytecode VM's print opcode and the C backend's
 * emitted print helper's `fwrite` both resolve their stream here, so the two
 * cannot disagree about where a captured program's output went — this project's
 * costliest defect class, and the reason the VM arm landed in the same commit
 * as the emitter's even though EMB4's own consumer only drives generated C.
 *
 * WHERE THE STREAM LIVES. It is the stdout slot of the running task
 * (velo/task_stdio.h), inherited by every child on every core. Outside a task
 * it is this thread's seed, which a root task inherits. A slot that names a
 * descriptor has no `FILE *`: @ref velo_lang_print_put_park is the one writer
 * that honours every slot, and velo_lang_print_stream answers stdout for such a
 * slot.
 */
#ifndef VELO_LANG_PRINT_STREAM_H
#define VELO_LANG_PRINT_STREAM_H

#include <stddef.h>
#include <stdio.h> /* FILE */

#include "velo/task_stdio.h" /* velo_stdio_step_t */

/**
 * @brief The `FILE *` of the stdout slot. Never NULL.
 *
 * Returns the process `stdout` when nothing has been installed, which is what
 * makes a standalone `velo prog.velo` and a `--emit-c` binary behave exactly as
 * they did before EMB4.
 */
FILE *velo_lang_print_stream(void);

/**
 * @brief Install @p stream in the stdout slot; returns the previous.
 *
 * @param stream The stream to write to, or NULL to go back to `stdout`.
 * @return What was installed before — pass it back to restore, which is the
 *         only correct way to nest. A caller that installs and forgets to
 *         restore leaves the next command on this thread writing into a stream
 *         that may already be closed.
 *
 * The stream is BORROWED for as long as it is installed: this module never
 * closes it and takes no reference, and flushes it only when a program's
 * `print(…, flush=True)` asks (@ref velo_lang_print_flush). The installer owns
 * its lifetime and must restore before closing it.
 */
FILE *velo_lang_set_print_stream(FILE *stream);

/**
 * @brief @p bytes as `print` writes them: each '\n' as "\r\n" when @ref
 *        velo_stdio_text_crlf (a Windows process velo owns), wherever the line
 *        goes, a File and a pipe included; otherwise as they are, so a host's
 *        own text-mode stream does the translating. `write` never comes here.
 * @param scratch Room for the result, @p cap bytes, used when it fits.
 * @param owned Receives a malloc'd copy to free when it did not, else NULL.
 * @return The text, @p *out_len bytes; NULL out of memory.
 */
const char *velo_lang_print_text(const char *bytes, size_t len, char *scratch,
                                 size_t cap, char **owned, size_t *out_len);

/** Room a caller of @ref velo_lang_print_text keeps for a short line. */
#define VELO_LANG_PRINT_TEXT_SCRATCH 256

/**
 * @brief Writes one rendered line to the stdout slot.
 *
 * A `FILE *` slot and the default fwrite and answer DONE, the path a program
 * with no redirect always takes. A descriptor slot never blocks: see
 * @ref velo_stdio_write for what WOULDBLOCK and BROKEN ask of the caller. For
 * a program with the pipe latch, where a print is a park.
 */
velo_stdio_step_t velo_lang_print_put_park(const char *bytes, size_t len);

/**
 * @brief @ref velo_lang_print_put_park for a program with no pipe latch, where
 *        a print is no park on either backend.
 *
 * A descriptor that will not take the bytes is waited for in place, so nothing
 * is dropped and the answer is never VELO_STDIO_WOULDBLOCK. See
 * docs/task-stdio-design.md.
 */
velo_stdio_step_t velo_lang_print_put(const char *bytes, size_t len);

/**
 * @brief @ref velo_lang_print_put_park for a context that cannot park (a
 *        generator body, a dunder, a cancel-time cleanup), as the VM runs it
 *        with `no_park` set.
 *
 * Nothing pends on return. A task being cancelled drops what its slot will not
 * take and answers DONE; otherwise WOULDBLOCK means the pipe is full and
 * BROKEN that its reader is gone, and the caller faults with
 * VELO_LANG_FAULT_PIPE_FULL_NO_PARK / VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK.
 */
velo_stdio_step_t velo_lang_print_put_nopark(const char *bytes, size_t len);

struct velo_lang_file;

/**
 * @brief `print(…, flush=True)` after its line: hands what the line's
 *        `FILE *` still buffers to the operating system.
 *
 * @param f The `file=` File, or NULL for the stdout slot. A descriptor (a
 *          descriptor slot, a File over an fd) is written unbuffered, so
 *          only a `FILE *` (the process stdout, a host's installed stream, a
 *          stdout()/stderr() File over one) has anything to flush.
 * @return VELO_STDIO_DONE; VELO_STDIO_BROKEN when the reader has gone (for a
 *         File only when it is a pipe end, as its writes judge it);
 *         VELO_STDIO_ERROR for any other failed flush. Never WOULDBLOCK.
 */
velo_stdio_step_t velo_lang_print_flush(struct velo_lang_file *f);

/**
 * @brief Ends the process as SIGPIPE would: VELO_EXIT_BROKEN_PIPE, no flush.
 *
 * For an emitted program with no fault edge, which is one with nothing to clean
 * up, whose print found its reader gone.
 */
void velo_lang_print_broken_exit(void);

/**
 * @brief Hold THIS thread's print stream's lock across several writes that
 *        must stay one line.
 *
 * Under `VELO_CORES` > 1 a line written as several fwrite/fprintf calls
 * interleaves MID-LINE with another core's (measured: 3200 lines from 64
 * placed children at 4 cores came out torn when native printed a line in
 * pieces). No `print` takes it: every native
 * print line, like every VM one, is rendered whole into a buffer and written
 * with ONE fwrite, which stdio's own per-call lock makes atomic (re-measured
 * at 4 cores: no torn line). The `--trace-gen` writer (gen_trace.c) still
 * brackets its one fwrite with it. The stdio lock is recursive. Nothing
 * between the pair may leave the caller (no fault edge, no user code).
 */
void velo_lang_print_line_lock(void);

/** @brief Release the lock velo_lang_print_line_lock took. */
void velo_lang_print_line_unlock(void);

#endif /* VELO_LANG_PRINT_STREAM_H */
