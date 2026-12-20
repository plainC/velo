/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_fold.h
 * @brief The constant integer fold over the AST (velo/lang/ast.h includes it).
 */
#ifndef VELO_LANG_AST_FOLD_H
#define VELO_LANG_AST_FOLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"

/** The outcome of velo_ast_fold_int. */
typedef enum {
    VELO_AST_FOLD_OK,          /**< folded; `*out` holds the value */
    VELO_AST_FOLD_NOT_CONST,   /**< a runtime expression (not an error) */
    VELO_AST_FOLD_DIV_ZERO,    /**< a constant `//` or `%` by zero */
    VELO_AST_FOLD_BAD_LITERAL, /**< an INT literal that does not parse */
    VELO_AST_FOLD_ERROR, /**< the leaf hook recognised a node and failed */
    /** velo_ast_fold_f2i only: a constant float no int64 holds (nan, inf or
     *  out of range) -- the runtime's VELO_LANG_FAULT_FLOAT_TO_INT. */
    VELO_AST_FOLD_FLOAT_RANGE
} velo_ast_fold_t;

/**
 * @brief A caller's own constant leaves for velo_ast_fold_int (the checker's
 *        `@sizeof`). Called on every node BEFORE the structural arms; returns
 *        VELO_AST_FOLD_NOT_CONST for a node it does not own, else OK (value in
 *        @p out) or ERROR (it reported its own diagnostic).
 */
typedef velo_ast_fold_t (*velo_ast_fold_leaf_fn)(void *ctx,
                                                 const velo_ast_node_t *e,
                                                 int64_t *out);

/** Inputs and side outputs of velo_ast_fold_int. */
typedef struct {
    velo_ast_fold_leaf_fn leaf; /**< NULL = INT literals only */
    void *ctx;                  /**< handed to `leaf` */
    /** OUT: the offending node of a DIV_ZERO / BAD_LITERAL. */
    const velo_ast_node_t *bad;
    /** OUT: some `+ - *` or unary `-` in the subtree overflowed int64 (its
     * value wrapped). C rejects that subtree as a constant expression under
     * -Werror=overflow, so codegen prints the folded value instead. A `-`
     * directly on an INT literal is that literal's spelling
     * (`-0x8000000000000000` is INT64_MIN), not a wrap. */
    bool wrapped;
} velo_ast_fold_ctx_t;

/**
 * @brief THE constant integer fold: INT literals
 *        under `+ - * // % & | ^` and unary `-` / `~`, the bool
 *        forms (comparisons, `not`, `and`/`or`, chains, True/False as 0/1) and
 *        `X if C else Y` (short-circuit, a dead arm is never
 *        folded), with the
 * language's WRAPPING int64 semantics -- the int_ops.h
 * helpers, so the folded value is exactly the VM's runtime answer.
 *
 * ONE copy, read by the checker's try_fold_int (refinements,
 * `@compile_assert`, `@sizeof` arithmetic, through the leaf hook), the
 * checker's constant tuple index (const_int_index) and codegen (a wrapping
 * constant subtree, cg_fold_wrapped_int; the tuple position,
 * tuple_const_pos). A caller that admits only a narrower SHAPE checks the
 * shape itself and folds through here. @p fc may be NULL (no hook, no side
 * outputs).
 */
velo_ast_fold_t velo_ast_fold_int(const velo_ast_node_t *e,
                                  velo_ast_fold_ctx_t *fc, int64_t *out);

/**
 * @brief velo_ast_fold_int on every node of a flat chain's spine in one
 *        bottom-up pass (@p spine as velo_ast_spine_collect returns it).
 *
 * A spine node folds only when every node below it does, so the nodes that
 * fold are a run at the bottom: the return is the topmost one's index (@p ns
 * when none folds), @p out its value and @p wrapped whether its fold wrapped
 * (with no hook, as velo_ast_fold_int with a zeroed context answers it).
 */
size_t velo_ast_fold_spine_prefix(const velo_ast_node_t *const *spine,
                                  size_t ns, int64_t *out, bool *wrapped);

/**
 * @brief Is @p e a BOOL-valued form velo_ast_fold_int folds to 0/1:
 *        True/False, a comparison, a chain, `not`, `and`/`or`, `&` `|` `^` over
 * two bool forms? A caller that needs an INT constant (a generic value
 * argument, an extent) refuses such a root; `(1 < 2) + 2` is an int and is not
 * one.
 */
bool velo_ast_is_bool_form(const velo_ast_node_t *e);

/**
 * @brief The constant fold's float->int step: `int(@p arg)` (or
 *        `round(@p arg)` when @p use_round) for a CONSTANT float @p arg -- a
 * FLOAT literal, optionally under unary minus -- through float_ops.h's
 *        velo_lang_f2i / velo_lang_fround, the helpers both runtimes fault
 *        through, so the verdict is the runtime's.
 *
 * OK (value in @p out), FLOAT_RANGE (no int64 holds it), or NOT_CONST (a
 * runtime argument, or a literal that does not parse). It takes the ARGUMENT,
 * not the call: velo_ast_fold_int is syntactic and cannot tell the builtin
 * `round` from a user task of that name, so the checker resolves the call
 * (check_native_call) and folds its argument here.
 */
velo_ast_fold_t velo_ast_fold_f2i(const velo_ast_node_t *arg, bool use_round,
                                  int64_t *out);

#endif /* VELO_LANG_AST_FOLD_H */
