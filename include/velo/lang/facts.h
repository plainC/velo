/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file facts.h
 * @brief `@facts[...]` contracts: the compiler's facts about a task, checked
 *        (docs/testing-dream.md T16, DEC-TEST-16).
 *
 * Each named fact is read from the pass that decides it, as `velo --facts`
 * reads it: `parks` the cancel plan's park points, `rewinds` the scoped-pool
 * predicate's loop scopes (`--why-not-rewind`), `uses` the capability classes
 * (velo/lang/uses.h), `native` the C backend's gates (`--why-not-native`). A
 * contract that does not hold is a compile ERROR at its attribute. Checked by
 * a C-backend compile (`--emit-c`, `--emit-exe`, `--emit-lib`,
 * `--emit-module`), never by a plain run, so a contract costs a program
 * nothing at run time.
 */
#ifndef VELO_LANG_FACTS_H
#define VELO_LANG_FACTS_H

#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"

/**
 * @brief Check every `@facts[...]` contract on a main-module task or method
 *        of @p program, each failure an error in @p diags.
 *
 * Run it inside the window of a RECORDING check of @p program (its stamps are
 * read). A `native=` contract runs the C backend over the program, its C
 * thrown away; that ends the window, so it runs last. @p source_path names
 * the program for the decline report. In a unit with no `main` the walks see
 * only this module (an importer may hand a task more satisfiers and task
 * values; a task another module calls is no region root there), and
 * `native=` is not checked: a note says each.
 * @return the number of contracts that do not hold, or (size_t)-1 when the
 *         check could not run (out of memory, no temporary file).
 */
size_t velo_lang_facts_check(const velo_ast_node_t *program,
                             const char *source_path,
                             velo_lang_diag_list_t *diags);

/** One broken contract: the task (`Owner.name` or `name`), the fact as
 *  written (`parks=0`), why it does not hold (whole, never truncated) and the
 *  line of its `@facts`. */
typedef void (*velo_lang_facts_fail_fn)(void *ctx, const char *task,
                                        const char *fact, const char *why,
                                        uint32_t line);

/**
 * @brief @ref velo_lang_facts_check with each broken contract handed to
 *        @p on_fail (NULL: an error in @p diags, as there); notes still go
 *        to @p diags (NULL drops them).
 * @return as @ref velo_lang_facts_check.
 */
size_t velo_lang_facts_check_each(const velo_ast_node_t *program,
                                  const char *source_path,
                                  velo_lang_diag_list_t *diags,
                                  velo_lang_facts_fail_fn on_fail, void *ctx);

#endif /* VELO_LANG_FACTS_H */
