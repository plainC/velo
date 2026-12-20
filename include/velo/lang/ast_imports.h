/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_imports.h
 * @brief A program's import scope, indexed: the @c VELO_AST_IMPORT items
 * grouped by (writing module, imported module), so velo_ast_visible_from and
 * velo_ast_reachable_as read the few imports one module wrote of another
 * instead of scanning every item. Implemented in ast_imports.c.
 *
 * An index lives inside one pass (a check, an emit, a compile, the loader's
 * merge checks, the prune): it is installed on the calling thread and
 * destroyed at the pass's end, so nothing is kept on the PROGRAM node and a
 * later pass over a rewritten program builds its own.
 */

#ifndef VELO_LANG_AST_IMPORTS_H
#define VELO_LANG_AST_IMPORTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h" /* velo_ast_node_t */

/** A program's IMPORT items by (mod_id, import_from). */
typedef struct velo_ast_import_index velo_ast_import_index_t;

/**
 * @brief Index @p program's IMPORT items and install the index on the
 * calling thread, unless one for @p program is installed there already.
 *
 * Until velo_ast_import_scope_end, velo_ast_visible_from and
 * velo_ast_reachable_as answer for @p program from the index. The caller
 * promises no IMPORT item is added to or removed from @p program meanwhile;
 * other items may come and go (the checker's clones and minted
 * declarations). The promise holds for every pass: only the loader makes
 * an IMPORT node (the parser's `import`, the module rename, the prelude's
 * derived import), all before merge_program returns; the checker, the mono
 * pass and item macros append declarations only (the `ast` sum has no
 * import), and the prune keeps every import. Scopes nest; end them in
 * reverse order. A Debug build
 * checks every answer of a program of up to 256 items against the scan, and
 * at the scope's end that the index still holds exactly the program's
 * imports.
 *
 * @return The index to end, or NULL (one already installed for @p program,
 *         @p program NULL or out of memory: the asks then scan as before).
 */
velo_ast_import_index_t *
velo_ast_import_scope_begin(const velo_ast_node_t *program);

/** @brief Uninstall @p ix (the last begun) and free it; NULL is a no-op. */
void velo_ast_import_scope_end(velo_ast_import_index_t *ix);

/**
 * @brief The IMPORT items module @p from_mod wrote of module @p import_from,
 * when an index for @p program is installed on the calling thread.
 *
 * @return false when none is installed (the caller scans the items); true
 *         with @p *imps / @p *n set (possibly to none) otherwise.
 */
bool velo_ast_import_scope_pair(const velo_ast_node_t *program,
                                uint16_t from_mod, uint16_t import_from,
                                const velo_ast_node_t *const **imps, size_t *n);

#endif /* VELO_LANG_AST_IMPORTS_H */
