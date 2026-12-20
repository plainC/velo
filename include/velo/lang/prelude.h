/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prelude.h
 * @brief The prelude's private helpers a checker dispatch calls: the names
 * the loader makes reachable from every module and the spelling the checker
 * calls them by.
 *
 * A helper is a private task `_<name>` in src/velo/lang/stdlib/prelude.velo
 * (`_list_cmp`). The loader's implicit prelude import aliases each one as
 * VELO_PRELUDE_HELPER(<name>) (`prelude___I___list_cmp`), a spelling holding
 * the reserved run, so only the compiler can write a call to it and no user
 * name can shadow it. The checker rewrites an operator or a builtin call
 * (`zip`, `any`/`all`, `min`/`max` over a list, `d.items()`) into a call of
 * that spelling (the parser writes `_flatten`'s, for a multi-`for`
 * comprehension); the checker, prune and both backends then resolve the call
 * through the alias like any `from X import y as z`.
 */
#ifndef VELO_LANG_PRELUDE_H
#define VELO_LANG_PRELUDE_H

#include <stdbool.h>

#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */

struct velo_ast_node;

/** The prelude's module name. */
#define VELO_PRELUDE_MODULE "prelude"

/** The prelude's synthetic module path, as the loader records it in the
 * merged program's @c mod_paths (and a fault or diagnostic would print it). */
#define VELO_PRELUDE_PATH "<" VELO_PRELUDE_MODULE ">"

/** The spelling a checker rewrite, or the parser's desugar, calls helper
 * `_<name>` by (a string literal; @p name a bare token). */
#define VELO_PRELUDE_HELPER(name)                                              \
    VELO_PRELUDE_MODULE VELO_MANGLE_JOINT_INTERNAL #name

/** The prelude's error struct a child's fault reads as: `await h !
 * TaskFault` names it, and the checker refuses the view when a module's own
 * declaration shadows the prelude's. */
#define VELO_PRELUDE_TASK_FAULT "TaskFault"

/** Every dispatch helper, one X(<name>, <triggers>) row per private task
 * `_<name>` of the prelude. The loader aliases each row; a row the prelude
 * does not declare fails the load. <triggers> is what in a module's source
 * can make the checker or the parser call the helper, as space-separated
 * spellings: a name (`zip`, `__eq__`), a keyword (`del`; `in` is the
 * operator, never a `for`'s), a comparison (`<`), `[:]=` for an assignment
 * to a slice, or `for+for` for a comprehension with a second `for`. The
 * loader reads a helper only when a module (or a prelude body it reads)
 * spells one of them (prelude_select.h), so a rewrite that a new spelling
 * can reach adds that spelling here. */
#define VELO_PRELUDE_HELPERS(X)                                                \
    X(list_cmp, "< <= > >=")                                                   \
    X(zip2, "zip")                                                             \
    X(zip3, "zip")                                                             \
    X(min_max, "min max")                                                      \
    X(min_max_key, "min max")                                                  \
    X(min_max_or, "min max")                                                   \
    X(min_max_key_or, "min max")                                               \
    X(any, "any")                                                              \
    X(all, "all")                                                              \
    X(dict_items, "items")                                                     \
    X(flatten, "for+for")                                                      \
    X(partition, "partition")                                                  \
    X(rpartition, "rpartition")                                                \
    X(starts_any, "startswith")                                                \
    X(ends_any, "endswith")                                                    \
    X(set_slice, "[:]=")                                                       \
    X(del_slice, "del")                                                        \
    X(del_index, "del")                                                        \
    X(sort_key, "sort")                                                        \
    X(sort_lt, "sort")                                                         \
    X(sorted, "sorted")                                                        \
    X(sorted_lt, "sorted")                                                     \
    X(sorted_key, "sorted")                                                    \
    X(divmod, "divmod")                                                        \
    X(in_opt, "in")                                                            \
    X(in_eq, "in")                                                             \
    X(eq_dispatch, "__eq__")                                                   \
    X(gt_dispatch, "__lt__ __gt__")                                            \
    X(ge_dispatch, "__le__ __ge__")                                            \
    X(contains_dispatch, "__contains__")

/**
 * @brief Is @p node a multi-`for` comprehension's join: the one-argument call
 * of `_flatten` the parser wraps around the nested comprehensions (its
 * spelling, or its monomorphized clone's)?
 *
 * The one shape every pass reads: the checker types the argument from the
 * slot, the VM runs the call, and the C backend builds the nested loops
 * straight into the destination (cg_comp_of). Defined in ast.c.
 */
bool velo_prelude_call_is_flatten(const struct velo_ast_node *node);

/**
 * @brief Does the callee @p callee name the prelude's helper `_<name>`, by
 * the alias a checker rewrite calls it through or as one of its
 * monomorphized clones? Neither spelling is one a user can write.
 * Defined in ast.c.
 */
bool velo_prelude_callee_is(const struct velo_ast_node *callee,
                            const char *name);

/**
 * @brief Is declaration @p decl the prelude's: declared in the module the
 * merged @p program records at @ref VELO_PRELUDE_PATH? A program the loader
 * never merged (no module paths) answers false. Defined in ast.c.
 */
bool velo_prelude_declares(const struct velo_ast_node *program,
                           const struct velo_ast_node *decl);

#endif /* VELO_LANG_PRELUDE_H */
