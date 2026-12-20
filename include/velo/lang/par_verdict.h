/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file par_verdict.h
 * @brief Whether a list comprehension may run its elements on several cores:
 *        the eligibility rules of docs/auto-parallel-design.md section 5.1,
 *        and the `--why-parallel` report that prints them.
 *
 * ONE copy of the rules, read on a checked tree. A comprehension is ELIGIBLE
 * when it is a list comprehension with one `for` and no `if`, over a SIZED
 * iterable (a `range`, a List, a rank-1 Array), with a SCALAR element
 * (int, float, bool, char, an enum), whose element touches nothing
 * (velo/lang/touches.h), holds no postfix `!`, and does not itself run
 * inside a parallel body. An Array binding's comprehension (`r: Array[F] =
 * [...]`), which the checker rewrote into a fill loop, is judged by the same
 * rules on that loop. The report names the first rule that fails.
 */
#ifndef VELO_LANG_PAR_VERDICT_H
#define VELO_LANG_PAR_VERDICT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"

/**
 * @brief Print one `--why-parallel` row per list comprehension of module
 *        @p mod_id of the checked @p program, in source order:
 *        `comprehension: <task>@<line>: eligible: ...` or
 *        `... sequential: <rule>`; with @p json, one JSON object per row
 *        (`site`, `line`, `verdict`, `rule`, `calls`).
 * @return the row count, or (size_t)-1 out of memory.
 */
size_t velo_lang_par_trace(const velo_ast_node_t *program, uint16_t mod_id,
                           bool json, FILE *out);

/**
 * @brief One judged comprehension for velo_lang_par_sites: @p site is the
 *        comprehension (an Array binding's: its fill loop or par_fill call,
 *        then @p fill), in a declaration of module @p mod_id.
 */
typedef void (*velo_lang_par_site_fn)(void *ctx, const velo_ast_node_t *site,
                                      uint16_t mod_id, bool fill,
                                      bool eligible);

/**
 * @brief Judge every list comprehension of every module of the checked
 *        @p program by the rules velo_lang_par_trace prints, calling @p fn
 *        once per comprehension (the checker's rewrite reads the verdicts).
 * @return false on OOM or a NULL argument.
 */
bool velo_lang_par_sites(const velo_ast_node_t *program,
                         velo_lang_par_site_fn fn, void *ctx);

/**
 * @brief Turn the parallel comprehension rewrite on (the default) or off for
 *        every later check of this process. A debug session's driver turns
 *        it off, so it shows the program as written: no chunk task frames,
 *        no minted locals in place of a comprehension's variable. The
 *        verdicts still print; none is rewritten.
 */
void velo_lang_par_rewrite_set(bool on);
/** @brief Is the parallel comprehension rewrite on? */
bool velo_lang_par_rewrite_on(void);

#endif /* VELO_LANG_PAR_VERDICT_H */
