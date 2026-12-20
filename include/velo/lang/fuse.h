/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file fuse.h
 * @brief The VM's elementwise-fusion "recipe" — a shared leaf between
 *        bytecode.h (which owns the chunk's recipe pool) and array.h (which
 *        owns the run-time evaluator), kept out of both so neither has to pull
 *        in the other.
 *
 * THE BUG THIS CLOSES: the C backend's automatic elementwise fusion
 * (codegen_stmt_fuse.c)
 * turns a chain like `d = a * b + c` into ONE loop that
 * computes each element in a single double/int64 accumulator and narrows to
 * the storage format ONCE. The VM's ordinary compile of the same chain
 * materialises `a * b` as its own array first — narrowing it to the storage
 * format — then widens it back to compute `+ c` and narrows AGAIN. Two
 * roundings instead of one is a different answer for exactly the same
 * program: a silent VM/native divergence (docs/tensor-design.md; TM-S1
 * surfaced it). The fix teaches the VM's compiler the SAME fusion shape
 * (`velo_ast_fuse_node_ok` / `velo_ast_fuse_collect_leaves`, ast.h — the ONE
 * detection both backends call, so a chain either backend fuses and the other
 * does not can never happen) and gives it a way to EXECUTE the fused formula
 * at run time: this recipe.
 *
 * A recipe is a POSTFIX (RPN) program over per-element scalar values, built
 * once at compile time by walking the chain's AST in the exact order
 * codegen_stmt_fuse.c's own `fuse_scalar_expr` does (so the two backends
 * compute the identical formula in the identical order), and walked once per
 * element at run time by @ref velo_lang_array_fused_eval (array.c) — entirely
 * in `double` (or wrapping `int64_t`) intermediates, narrowed to the storage
 * format exactly once, at the final store. That is the whole fix: one
 * rounding, matching native's fused loop bit for bit.
 *
 * A BROADCAST SCALAR rides the same rule and it is the reason the
 * rule has to be stated rather than assumed: `t * 0.1` on an `F16` tensor
 * multiplies by the full binary64 `0.1`, NOT by `0.1` pre-narrowed to `F16`,
 * because pre-narrowing would be a second rounding point and the unfused
 * kernel (@ref velo_tensor_binop_sf) does not have one either.
 */
#ifndef VELO_LANG_FUSE_H
#define VELO_LANG_FUSE_H

#include <stdint.h>

/** Upper bound on a fused elementwise-chain statement's distinct tensor
 * leaves. Both backends' fusion detection caps at
 * this; a chain with more leaves simply does not fuse, which is always a
 * legal answer. Lives HERE (not ast.h, which defines the ALIAS
 * `VELO_AST_FUSE_MAX_LEAVES` for its own callers) because array.c and vm.c —
 * the run-time evaluator and its one caller — need this bound and nothing
 * else ast.h carries; pulling in that ~1000-line front-end header for one
 * constant is exactly the header-weight mistake this project's IWYU policy
 * exists to catch. */
#define VELO_FUSE_MAX_LEAVES 8

/** What one RPN step does. `LEAF` and `BINOP` mirror `velo_tensor_scalar_f`/
 * `_i`'s own vocabulary (tensorkern.h) — no arithmetic rule is named twice. */
typedef enum velo_fuse_step_kind {
    VELO_FUSE_STEP_LEAF = 0, /**< push leaves[a]'s k-th element, widened. */
    VELO_FUSE_STEP_BINOP,    /**< pop y, pop x, push scalar(op=a, x, y). */
    VELO_FUSE_STEP_RELU,     /**< pop x, push relu(x). */
    VELO_FUSE_STEP_SCALAR,   /**< push scalars[a] — the BROADCAST operand, the
                                    SAME value for every element, so it is held in
                                a   register rather than loaded. The value is
                                    supplied at RUN time (a scalar leaf is a name
                                as   often as a literal), which is why this is an
                                    index into a caller-supplied vector and not a
                                    constant baked into the recipe. */
    VELO_FUSE_STEP_UNARYFN,  /**< pop x, push velo_tensor_unary_f(op=a, x) —
                                  the FOUR transcendental kernels (classifier C4:
                                `exp`/`log`/`sigmoid`/`tanh`), ONE step kind for
                                all four rather than RELU's own per-op step,
                                because — unlike RELU, which predates this and
                                keeps its own step for that reason — these four
                                are float-only and share nothing an int arm
                                would need to keep apart. `a` selects the
                                  @c velo_tensor_unary_op_t. */
    VELO_FUSE_STEP_ABS       /**< pop x, push abs(x): RELU's twin, with its own
                                  float and integer arms (`a` unused). */
} velo_fuse_step_kind_t;

/** One step. @c a is a leaf index (0-based, into the recipe's own leaf list)
 * for LEAF, a @ref velo_tensor_op_t for BINOP, a @c velo_tensor_unary_op_t for
 * UNARYFN, and unused (0) for RELU. */
typedef struct velo_fuse_step {
    uint8_t kind; /**< a @ref velo_fuse_step_kind_t. */
    int32_t a;
} velo_fuse_step_t;

/** One compiled fused-chain statement (`compiler.c`'s `compile_fused_bind`):
 * the postfix program plus the two facts the evaluator needs and the AST no
 * longer carries once compiled — how many leaves it reads and what format
 * they (and the result) share. Owned by the chunk that compiled it
 * (`velo_chunk_t::fuse_recipes`, bytecode.h), freed with it. */
typedef struct velo_fuse_recipe {
    velo_fuse_step_t *steps;
    uint32_t nsteps;
    uint32_t nleaves;
    /** How many SCALAR broadcast operands the chain reads, 0 for
     * a pure-tensor chain. The evaluator is handed exactly this many values;
     * the compiler pushes exactly this many BELOW the tensor leaves, so
     * `VELO_OP_TENSOR_FUSE_TEST`'s peek at the top `nleaves` slots still sees
     * only tensors. */
    uint32_t nscalars;
    /** The widest `steps`'s evaluator stack ever gets under FIXED
     * left-then-right operand order (compiler.c's `fuse_max_depth` computes
     * it, walking the SAME tree `build_fuse_steps` does — NOT the textbook
     * Sethi-Ullman optimal-order count, which under-allocates here; see
     * `fuse_max_depth`'s own doc for why and for a worked example), rather
     * than bounded by `nsteps` (a leaf reused many times, `a + a + a + ...`,
     * has a large `nsteps` but a `max_depth` of 2). Lets the evaluator use a
     * small on-stack buffer for
     * every realistic chain instead of one malloc/free per execution. */
    uint32_t max_depth;
    int32_t dtype;    /**< a velo_dtype_t; every leaf and the result share it
                            (the checker proves it) — a plain int for the same
                            header-weight reason type.h's own dtype field is
                            one (dtype.h stays out of this leaf). Read by the
                            evaluator for every load and the one store, so a
                            leaf's own (agreeing, checker-proven) dtype is
                            never separately consulted — matching native's
                            own ONE-compile-time-constant spelling
                            (cgarray.h's `velo_cgarray_ref` doc). */
    uint8_t is_float; /**< the dtype's class, cached at compile time so the
                            evaluator need not decode `dtype` per element. */
} velo_fuse_recipe_t;

#endif /* VELO_LANG_FUSE_H */
