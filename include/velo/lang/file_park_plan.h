/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file file_park_plan.h
 * @brief Where a File operation PARKS under the file latch: the FILE PARK
 *        SITES of one checked program (docs/file-api-design.md 7.1,
 *        DEC-FILE-29, DEC-FILE-43).
 *
 * A program latches when it can run another task while one waits: it names
 * `spawn`, `pipe`, a `with Domain()` or a `parallel` loop. Under the latch a
 * File operation at a SITE parks on both backends (a regular file's call
 * hops to the offload pool, velo/offload.h); everywhere else it runs in
 * place, as in an unlatched program. Both backends, the wait walker and the
 * cancel plan read this one stamp, so they agree on every site.
 *
 * An `open()` bound by a `let` or an assignment, with or without a postfix
 * `!`, is a site too: it opens on the offload pool (velo_lang_open_call_t).
 * An offload row's call (`fs._read_at` under `fs.read_at`) is a site in the
 * same positions. The task holding it is then a parking callee, so it is
 * stamped only when every call of that task is spawned or sits where an
 * eligible task can park on it.
 *
 * Under the pipe latch (velo_lang_program_pipe_latched) every File
 * operation is a park already, so no node is stamped (an offload row then
 * runs in place).
 */
#ifndef VELO_LANG_FILE_PARK_PLAN_H
#define VELO_LANG_FILE_PARK_PLAN_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h" /* velo_ast_node_t */
#include "velo/types.h"    /* velo_error_code_t */

/**
 * @brief Stamps the FILE PARK SITES of the checked @p program on its nodes
 *        (velo_ast_node_t::file_park_site), clearing any earlier stamp on a
 * fresh tree.
 *
 * A backend calls it once before it plans the program; the wait walker, the
 * cancel plan and both backends then read the stamp. On a tree the native
 * park hoist rewrote (PROGRAM's ival) it only counts the stamps already
 * there: a node the hoist moved keeps its flag, so the sites stay the ones
 * the VM's unhoisted tree has. An unlatched program,
 * or one under the pipe latch, has no site. A derived annotation, like the
 * checker's recorded types, so it writes through the const tree.
 * @param out_count The number of sites stamped.
 * @return VELO_SUCCESS, or VELO_ERROR_OUT_OF_MEMORY (no node is then a site).
 */
velo_error_code_t
velo_lang_file_park_sites_stamp(const velo_ast_node_t *program,
                                size_t *out_count);

/** Is @p node a site: a File read CALL, a `write` or `print(file=)` CALL, an
 *  offload row's CALL (VELO_NAT_PARK_OFFLOAD), an `open()` CALL, or a `for`
 *  over a File? False for NULL. */
bool velo_lang_file_park_site(const velo_ast_node_t *node);

#endif /* VELO_LANG_FILE_PARK_PLAN_H */
