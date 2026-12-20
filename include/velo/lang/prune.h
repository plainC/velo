/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prune.h
 * @brief Reachability pruning of a merged program.
 *
 * The loader's merge keeps every imported module's DECLARATIONS (loader.c's
 * `merge_program`), and the C backend emits every declaration it is handed —
 * so `from tls import …` inside `http` put the whole TLS binding into the
 * emitted C of a plaintext program, and `--link-libs` answered `-lssl
 * -lcrypto` for it. A module's import list is a SCOPE, not a dependency
 * statement; what a program actually uses is a much smaller set.
 *
 * This is the one place that computes it. @ref velo_lang_prune_apply narrows
 * a merged, ALREADY-CHECKED program's declaration list, in place, to the
 * declarations reachable from the main module — everything else is gone
 * before the C backend or `--link-libs` ever sees it — and
 * @ref velo_lang_prune_restore puts the full list back. See
 * docs/loader-pruning-design.md for the edge list, the measurements and the
 * teeth.
 */
#ifndef VELO_LANG_PRUNE_H
#define VELO_LANG_PRUNE_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/types.h"

/**
 * @brief The declaration list a program had before pruning, so it can be put
 *        back. Opaque to a caller beyond passing it to the pair below.
 */
typedef struct velo_lang_prune {
    velo_ast_list_t saved; /**< the program's own list, parked here. */
    size_t pruned_count; /**< how many entries the pruned list started with. */
    bool applied;        /**< false when nothing was pruned. */
} velo_lang_prune_t;

/**
 * @brief Which of @p program's items are reachable from the main module —
 *        velo_lang_prune_apply's own answer, WITHOUT narrowing anything.
 *
 * Fills @p reached (caller-owned, `program->items.count` entries): true for
 * a reachable declaration and for every non-declaration item (the ones the
 * apply always keeps). The same precondition as the apply: run it on a
 * fully CHECKED tree. Read by the placement walk, which must
 * not mutate the program it is classifying.
 */
velo_error_code_t velo_lang_prune_reachable(const velo_ast_node_t *program,
                                            bool *reached);

/**
 * @brief Which of @p program's items are tasks the checker minted to render
 *        one of its enums? `<Enum>___I___name<mod>` (its text) or
 *        `<Enum>___I___ident<mod>` (its `.name`). No source spells one: the
 *        prune does not root it, and the compiler queries report no site
 *        inside it.
 *
 * Fills @p flags (caller-owned, `program->items.count` entries) in one pass
 * over the items, through a name index.
 * @return VELO_SUCCESS, or VELO_ERROR_OUT_OF_MEMORY (@p flags then
 *         unspecified).
 */
velo_error_code_t
velo_lang_prune_enum_name_tasks(const velo_ast_node_t *program, bool *flags);

/**
 * @brief Narrow @p program's declaration list, IN PLACE, to the declarations
 *        reachable from the main module.
 *
 * **RUN IT AFTER THE TYPE CHECK, NEVER BEFORE.** Reachability is computed over
 * the NAMES the tree actually mentions, and the front end rewrites that tree:
 * `@` meta forms are folded away, macros are expanded, generics are
 * monomorphized into freshly minted clone names, `@derive` injects methods,
 * and `const` references are replaced by their literals. A walk run ahead of
 * all that would miss every name those passes introduce. The CHECKER still
 * sees the whole program — pruning removes dead code from what a BACKEND is
 * handed, and changes no answer.
 *
 * ROOTS are every declaration of module 0 (the main module, or the single
 * file when the loader never ran): the user's own file is emitted whole, as
 * it always was. From each reached declaration the walk collects every
 * NAME-bearing node in its subtree (its `@` decorators included) and marks
 * every top-level declaration that name resolves to — the decision itself is
 * @ref velo_ast_reachable_as, the one copy of the scope rule, so this pass
 * holds no second opinion about what a module can see. IMPORT nodes are
 * always kept: they ARE the scope rule's input, and they emit nothing.
 *
 * **IN PLACE, ON THE PROGRAM NODE ITSELF — not a copy, and that is the whole
 * design.** The obvious shape is a shallow PROGRAM view holding the filtered
 * list; it is wrong, and ASan said so. A caller that emits from the pruned
 * list must RE-CHECK it (every declaration index the checker records is
 * relative to the list it saw — codegen's receiver-struct annotation,
 * `call->aux`, read back by `struct_by_index`, is one), and a re-check can
 * call `velo_ast_own`, which reallocs the PROGRAM's owned-node pool. A view
 * carries a *copy* of that pool's header, so the realloc freed the block the
 * real program still pointed at: heap-use-after-free in
 * `velo_ast_free_expansions`, one segfault and one red ASan tier. Swapping
 * one list on the real node leaves every pool where its owner can see it.
 *
 * Only `items` is touched, and @ref velo_lang_prune_restore puts it back —
 * including anything a re-check APPENDED while it was narrowed. The program
 * must not be pruned by two live callers at once; a NESTED apply is
 * harmless, because the reachable set is closed under reachability and the
 * inner call therefore finds nothing more to drop.
 *
 * @param program the merged, checked PROGRAM node.
 * @param state   receives what @ref velo_lang_prune_restore needs.
 * @return VELO_SUCCESS, VELO_ERROR_INVALID_ARGUMENT, or
 *         VELO_ERROR_OUT_OF_MEMORY (the program is untouched on a failure).
 */
velo_error_code_t velo_lang_prune_apply(const velo_ast_node_t *program,
                                        velo_lang_prune_t *state);

/**
 * @brief Undo @ref velo_lang_prune_apply.
 *
 * Restores the program's own declaration list, carrying over any declaration
 * appended while the list was narrowed (a re-check's monomorphized clone) so
 * nothing the program owns is lost. NULL-safe, and a no-op for a @p state
 * whose apply pruned nothing. Never fails: if the carry-over cannot grow the
 * restored list, the pruned array is kept as the program's list instead —
 * which still holds every declaration, in both cases owned by the same pools.
 */
void velo_lang_prune_restore(const velo_ast_node_t *program,
                             velo_lang_prune_t *state);

#endif /* VELO_LANG_PRUNE_H */
