/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file uses.h
 * @brief The `uses` fact: which capability classes a task can reach
 *        (docs/testing-dream.md 5.4, T17).
 *
 * Every way out of the language is an `@native` row, a compiler builtin or an
 * `@extern` declaration, and each carries a class (velo/lang/native.h's
 * VELO_NAT_USES_*; an `@extern` is `extern`). The fact is the union of the
 * classes of every one of them the reach walk (velo/lang/reach.h) finds from
 * the task, plus the statements that read the clock: `sleep`, a `timeout`
 * arm, a `Domain` deadline and a builtin's `timeout=`. Static: it says what
 * the task CAN reach, not what one run did. A handle operation is narrowed
 * by the handle's type (a File is `fs`, a Socket `net`, the streams' Files
 * too); a builtin method on any other value reaches nothing. `print` and
 * `input` count as nothing: a task's stdio is its caller's.
 */
#ifndef VELO_LANG_USES_H
#define VELO_LANG_USES_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/lang/reach.h"

/** One task's `uses` fact. */
typedef struct velo_lang_uses {
    /** The classes reached: VELO_NAT_USES_* bits, never NONE. */
    unsigned classes;
    /** A callee the walk could not follow: the fact is then a lower bound,
     *  and says so. */
    bool incomplete;
    /** The first such call, when the walk had one (NULL for a dunder). */
    const velo_ast_node_t *unknown;
} velo_lang_uses_t;

/**
 * @brief The `uses` fact of @p decl, a task or method of the checked
 *        program @p r walks. Out of memory inside the walk comes back as
 *        @c incomplete.
 * @return false only for a NULL @p r or @p decl.
 */
bool velo_lang_uses_of(velo_lang_reach_t *r, const velo_ast_node_t *decl,
                       velo_lang_uses_t *out);

/** @brief The name of the one class bit @p bit (`fs`, `net`, ...), or NULL
 *  for anything else. */
const char *velo_lang_uses_class_name(unsigned bit);

/** @brief The class bit named @p name (@p len bytes), or 0. */
unsigned velo_lang_uses_class_of(const char *name, size_t len);

/** @brief Write @p classes into @p buf (@p cap bytes, NUL-terminated) as
 *  `fs, net`, in bit order, or `none`. */
void velo_lang_uses_names(unsigned classes, char *buf, size_t cap);

#endif /* VELO_LANG_USES_H */
