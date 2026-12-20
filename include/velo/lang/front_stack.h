/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file front_stack.h
 * @brief The compiler's own C stack: what lets the nesting budget hold on any
 *        host stack.
 *
 * The front end and the native emitter recurse once per nesting level, and
 * @ref VELO_LANG_MAX_NESTING is one budget for every host. So the compiler
 * does not run on the caller's stack: each public entry point that recurses
 * over a tree (@ref velo_parse, @c velo_lang_load_file_diags, the
 * @c velo_lang_typecheck family, @c velo_lang_compile_program,
 * @c velo_lang_compile_task, the @c velo_lang_codegen family) goes through
 * @ref velo_lang_front_stack_call, which runs it on a short-lived thread with
 * a stack of @ref VELO_LANG_FRONT_STACK_BYTES while the caller waits. A VM run
 * stays on the caller's thread.
 *
 * The caller's thread-locals do not cross, so a front-end path may not read
 * one the caller set; the print stream is the one exception, forwarded here
 * because a procedural macro's `print` reads it.
 */
#ifndef VELO_LANG_FRONT_STACK_H
#define VELO_LANG_FRONT_STACK_H

#include <stddef.h> /* size_t */

/**
 * The compiler's stack, reserved not committed. MEASURED at 250 levels: 2 MB
 * on Debug, 5.5 MB under ASan (about 22 KB a level), so 5.6 MB at the budget.
 * The size also has to hold what an 8 MiB main stack (16 MiB on Windows)
 * holds today, with MSVC /Od's and ASan's larger frames: macro expansion
 * nests past the parser's budget.
 */
#define VELO_LANG_FRONT_STACK_BYTES ((size_t)64 * 1024 * 1024)

/**
 * @brief Run @p fn(@p arg) on the compiler's stack and return when it has.
 *
 * Called on that stack already, it is a plain call, so entry points nest at
 * the cost of one thread-local read. Should the thread not start (address
 * space exhausted, say), @p fn runs on the caller's stack.
 */
void velo_lang_front_stack_call(void (*fn)(void *), void *arg);

#endif /* VELO_LANG_FRONT_STACK_H */
