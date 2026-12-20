/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file section_gc.h
 * @brief Drop the unreferenced `static` functions of marked spans of emitted C
 *        (the `--emit-lib` / `--emit-module` helper GC, docs/helper-gc.md).
 *
 * The C backend emits a helper (a struct's constructor and copy, a protocol's
 * dispatch thunk, a sum's copy and dups, the keyed and tuple helpers) whether
 * or not the unit calls it. A library unit is compiled by a host that may make
 * -Wunused-function fatal, so the emitter marks the spans that hold such
 * helpers and this pass, run over the finished text, drops each `static`
 * function in a span that nothing kept names.
 *
 * WHY A SCAN OVER THE TEXT IS SAFE: C resolves a call to a function by its
 * identifier, so an identifier token equal to the helper's name is the only
 * way to reach it. The scan never skips a token C could read as an
 * identifier (comments, string and char literals are not code), so a
 * reference is never missed; a name in a comment is never mistaken for one,
 * and an extra hit, or two items sharing a name, only keeps more. Only an
 * item shaped `static ... name(...) {` or `static ... name(...);` is
 * droppable; never dropped: anything outside a span, a non-`static` item (an
 * export), a variable (a top-level `=` before the first `(`), a preprocessor
 * line, and a whole span the splitter cannot read as balanced top-level
 * items.
 */
#ifndef VELO_LANG_SECTION_GC_H
#define VELO_LANG_SECTION_GC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/** A marked span `[start, end)` of the text, in byte offsets. */
typedef struct velo_lang_gc_span {
    size_t start;
    size_t end;
} velo_lang_gc_span_t;

/**
 * @brief Write @p text minus every dead `static` function of @p spans.
 *
 * A span is split into its top-level items (a function definition or
 * prototype, a declaration, a preprocessor line); a `static` function item
 * (`static ... name(...)` followed by `{` or `;`, with no top-level `=`
 * before the `(`) is keyed by its name. The
 * roots are the text outside every span and every item that is not
 * droppable; a key is live when a root or a live item names it, and every
 * item of a live key is kept (a prototype with its definition).
 *
 * @param out    Where the kept text goes.
 * @param text   The emitted unit.
 * @param len    Bytes in @p text.
 * @param spans  Sorted, non-overlapping spans inside @p text (may be NULL
 *               when @p n is 0).
 * @param n      Number of spans.
 * @return false when out of memory (nothing is written then).
 */
bool velo_lang_section_gc(FILE *out, const char *text, size_t len,
                          const velo_lang_gc_span_t *spans, size_t n);

#endif /* VELO_LANG_SECTION_GC_H */
