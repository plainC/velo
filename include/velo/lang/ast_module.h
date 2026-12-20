/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_module.h
 * @brief Package module paths on the AST (docs/packages-design.md): the
 * dotted path's head, its written whitespace, an IMPORT's C spelling and the
 * fold that turns `gpu.cuda.launch` into qualifier `gpu.cuda`, member
 * `launch`. Implemented in ast_module.c.
 */

#ifndef VELO_LANG_AST_MODULE_H
#define VELO_LANG_AST_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h" /* velo_ast_node_t */

/**
 * @brief Is the qualifier text @p text / @p len a PACKAGE module path
 *        (`gpu.cuda`), and if so, how long is its head segment (`gpu`)?
 *
 * A source identifier never holds a '.', so a dot in an IDENT's text marks a
 * qualifier the module-path fold (@ref velo_ast_fold_module_paths) produced,
 * or the written path of a dotted struct pattern / type qualifier. Returns
 * the head's length, or 0 for an ordinary one-word name.
 */
uint32_t velo_ast_module_path_head(const char *text, uint32_t len);

/**
 * @brief Is @p ch whitespace a WRITTEN module path may hold around its dots
 *        (`gpu . cuda`, or a line continuation)? The one copy of that rule:
 *        the loader drops these to canonicalize a path and the fold ignores
 *        them when it matches a written type or pattern qualifier.
 */
bool velo_ast_module_path_space(char ch);

/**
 * @brief The C spelling of the module @p imp (an IMPORT) names:
 *        `gpu___P___cuda` for a package path, else its @c text unchanged.
 *        Every C identifier that holds a module reads this; prose and source
 *        (a diagnostic, a doc comment, a re-parsed annotation) read @c text.
 */
void velo_ast_import_c_path(const velo_ast_node_t *imp, const char **text,
                            uint32_t *len);

/**
 * @brief Fold every package module path under @p *root into one qualifier
 *        (docs/packages-design.md section 3).
 *
 * `gpu.cuda.launch` parses as `ATTR(ATTR(IDENT gpu, cuda), launch)`; when
 * `gpu.cuda` is the qualifier of a dotted import in scope, the inner ATTR
 * becomes one IDENT whose text IS that qualifier (the import's canonical
 * string, borrowed), keeping the head's position, so every dotted-base
 * resolver matches it exactly as it matches a one-word module. The longest
 * matching chain wins. A dotted TYPE qualifier (`x: gpu.cuda.Device`) and a
 * dotted struct pattern's module (`case gpu.cuda.P(…)`) are re-pointed at the
 * import's spelling when they name it up to whitespace.
 *
 * @param root  The subtree (a file's PROGRAM, or a re-parsed fragment).
 * @param scope The node whose @c items hold the IMPORT nodes in scope.
 * @param mod   Only imports whose @c mod_id is @p mod count; -1: every one.
 *
 * Callers: the loader (each file, after its imports resolve) and the macro
 * expander's reified trees (both procedural tiers), which build ATTR chains
 * the way the parser does. The json derive graft needs no call: it prints
 * type annotations, whose qualifier already holds the canonical spelling.
 * A no-op when no dotted import is in scope.
 */
void velo_ast_fold_module_paths(velo_ast_node_t **root,
                                const velo_ast_node_t *scope, int mod);

/**
 * @brief Lower each statement `time.sleep(d)` under @p *root into the timer
 *        park (VELO_AST_SLEEP, @c a = d, @c text = the qualifier written).
 *
 * `time` is the standard module (a stdlib name resolves before any other),
 * reached through a dotted `import time [as q]` in @p scope. Only a plain
 * statement-position call with one argument (`d` or `duration=d`) lowers, so
 * the park is the one every backend already lowers, in every block context;
 * a call in expression position, a spawn or a function value runs the
 * module's real `task sleep`, whose body is that same park. The checker
 * refuses a lowered park whose qualifier a local hides.
 *
 * @param root  The subtree (a file's PROGRAM, or a reified fragment).
 * @param scope The node whose @c items hold the IMPORT nodes in scope.
 * @param mod   Only imports whose @c mod_id is @p mod count; -1: every one.
 *
 * Callers: the parser, on every program it parses (so a direct parse, as a
 * unit test or a tool runs one, lowers exactly as a loaded file does: the
 * import need not be resolved), and the macro expander's two reify tiers,
 * right after their module-path fold.
 */
void velo_ast_lower_time_sleep(velo_ast_node_t **root,
                               const velo_ast_node_t *scope, int mod);

/**
 * @brief In the stdlib `time` module itself (its path "<time>"), lower the
 *        statement `sleep(duration)` of its `task sleep` into the timer park,
 *        the park a statement `time.sleep(d)` is lowered to elsewhere.
 *        Nothing else in @p program is touched.
 */
void velo_ast_lower_own_sleep(velo_ast_node_t *program);

/**
 * @brief Is @p name a TEST module's name, `<x>_test` (a module's dotted name,
 * or a file path ending in `_test.velo`; docs/testing-dream.md T2)?
 *
 * No module imports one: only the runner `velo --test` writes does.
 */
bool velo_ast_path_is_test_module(const char *name, size_t len);

/**
 * @brief Is file @p test_path the sibling test module of file @p of_path:
 * `x_test.velo` beside `x.velo`?
 *
 * The one module besides `x` itself that may import, and so see, `x`'s
 * private (`_name`) declarations. False when either is NULL.
 */
bool velo_ast_path_is_test_of(const char *test_path, const char *of_path);

/**
 * @brief May module @p from name module @p of's private declarations?
 *
 * Only in a `velo --test` program (@c test_runner): the runner (module 0)
 * reaches every module's, and `x_test.velo` reaches the `x.velo` beside it.
 * A query load that keeps tests (@c test_siblings) grants the second half
 * only. Never in a build, so no test privilege reaches one. The one copy of the
 * exception for a merged program, read by every privacy site there (the
 * flat-namespace scope, the checker's dotted reads); the loader's import
 * check, which runs before a program exists, applies the same rule to its
 * own load (velo_lang_load_tests, velo_ast_path_is_test_of).
 */
bool velo_ast_private_reaches(const velo_ast_node_t *program, uint16_t of,
                              uint16_t from);

#endif /* VELO_LANG_AST_MODULE_H */
