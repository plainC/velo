/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file fault_print.h
 * @brief The one renderer of a `velo: ...` report line, and the runtime's
 *        fault reports built on it.
 *
 * Runtime side of the runtime/tool boundary (docs/dev/architecture-layers.md):
 * emitted programs link this, so it names nothing of the compiler. The
 * compile-time diagnostics in velo/lang/diag.h render through it too.
 */
#ifndef VELO_LANG_FAULT_PRINT_H
#define VELO_LANG_FAULT_PRINT_H

#include <stddef.h> /* uses: size_t (the formatters) */
#include <stdint.h>
#include <stdio.h> /* uses: FILE (the renderer) */

#include "velo/types.h" /* uses: velo_error_code_t */

/**
 * @brief Render one `velo: <path>:<line>:<col>: <label>: <msg>` line.
 *
 * A NULL @p path or a zero @p line drops that part. A NULL @p msg drops the
 * colon half: a native fault no call site classified carries no message.
 */
void velo_lang_report_line(FILE *out, const char *path, const char *label,
                           uint32_t line, uint32_t col, const char *msg);

/**
 * @brief Render a RUNTIME fault to @p out as
 *        `velo: <path>:<line>:<col>: runtime error: <msg>`.
 *
 * A fault is not a diagnostic: it happens after the program was accepted, so it
 * is not raised, cannot be promoted, and never lands in a
 * @ref velo_lang_diag_list_t. `runtime error` is therefore a LABEL, not a
 * severity — it shares the *rendering* with @ref velo_lang_diag_print (a NULL
 * @p path or a zero @p line simply drops that part; one format string serves
 * both) and nothing else.
 *
 * BOTH backends print through it: `src/velo/main_lang.c` for the VM,
 * the host driver appended to the generated C
 * (tests/system/codegen_driver.c) for native, plus the two position-less
 * native reports (`velo_cgalloc_die` in cgobj.h, the deadlock in cg_engine.c,
 * both with a NULL @p path and a zero @p line). One function, so
 * `tools/parity.sh`'s fault-line comparison compares two calls of it and a
 * renderer change cannot make the backends diverge. A NULL @p msg prints no
 * colon half (a native fault no call site classified carries no message).
 */
void velo_lang_fault_print(FILE *out, const char *path, uint32_t line,
                           uint32_t col, const char *msg);

/**
 * @brief End the process for a call refused for depth in a program with no
 *        latch (the recursion guard's fatal form): print the fault line
 *        naming the calling statement @p path:@p line:@p col, run the exit
 *        undo table, `_Exit(1)`.
 *
 * Deliberately NOT declared `_Noreturn` and defined out of line: a compiler
 * that saw it end the process would count the guarded path as no way out of
 * the function and refuse a self-recursive task under
 * `-Werror=infinite-recursion`. The emitted guard (cg_t.native_depth_fatal)
 * therefore reads `velo_stack_floor_reached() ? (<this>, <zero>) : <call>`.
 */
#if defined(__GNUC__)
__attribute__((cold))
#endif
void velo_lang_call_depth_end(const char *path, uint32_t line, uint32_t col);

/**
 * @brief Note a fault DROPPED during fault cleanup: a defer body faulted
 *        while an earlier fault unwinds (docs/defer-on-cancel-design.md
 *        §10). The original fault stays the outcome; this one is only
 *        debug-logged, through this one call on both backends, except that a
 *        dropped @ref VELO_ERROR_FILE_WRITE is logged by
 *        @ref velo_lang_write_error_log. @p msg may be NULL (a native fault
 *        carries none).
 */
void velo_lang_fault_dropped(velo_error_code_t code, const char *msg);

/**
 * @brief Log, on stderr, a File's latched write error that will never fault
 *        (docs/file-api-design.md 4.3): the File was released unclosed, its
 *        `with` exit ran in a cancelled task (DEC-FILE-49), or its close
 *        faulted while an earlier fault unwinds (DEC-FILE-47, through
 *        @ref velo_lang_fault_dropped). One line, the same on both backends.
 */
void velo_lang_write_error_log(void);

/**
 * @brief Render main's ERROR HALF (`-> T ! E`) to @p out as
 *        `velo: error: <msg>`.
 *
 * Position-less and labelled `error`, distinct from a runtime fault's
 * `runtime error`, so the two cannot be misread as each other. Both backends
 * print it through this one call (src/velo/main_lang.c, the native driver).
 */
void velo_lang_main_error_print(FILE *out, const char *msg);

/**
 * @brief @ref velo_lang_fault_print's line into @p buf, without the newline.
 *        Cut to fit @p cap, always terminated when @p cap is non-zero.
 */
void velo_lang_fault_format(char *buf, size_t cap, const char *path,
                            uint32_t line, uint32_t col, const char *msg);

/** @brief @ref velo_lang_main_error_print's line into @p buf, likewise. */
void velo_lang_main_error_format(char *buf, size_t cap, const char *msg);

#endif /* VELO_LANG_FAULT_PRINT_H */
