/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck.h
 * @brief domain.velo static type checker (a shared front-end pass).
 *
 * A single pass over a parsed @c VELO_AST_PROGRAM that validates the type
 * annotations the parser records but neither backend enforced: typed `let`,
 * task parameter/return types, operator operands, conditions, and call
 * arguments. It runs before the bytecode VM (@ref velo_lang_run_vm) and the C
 * backend, so a type error is reported identically by both and they stay in
 * lockstep.
 *
 * NOT a pure analysis: on success the check REWRITES @p program —
 * monomorphization clones each generic task (and each generic struct that
 * defines methods) per concrete instantiation, retargets every use at its
 * clone, and DROPS the generic originals, so the tree a backend receives
 * holds only concrete declarations. The rewrite happens once: the PROGRAM
 * node's `flag` records it, and a later check of the same tree (the driver
 * checks, then the backend checks again) skips it.
 *
 * Types are `int`, `float`, `bool`, `None`, the container kinds (`List[T]`,
 * `Dict[K, V]`, `Set[T]`, `Tuple[T1, ..., Tn]` (a fixed-arity product — one
 * type per position) — a bare, element-untyped `list`/`dict`/
 * `set`/`tuple` is a type error so every backend stays static), and `future`
 * (from `spawn`). The rules are deliberately small: exact match, with `int`
 * assignable to `float` (numeric widening); `bool`/`None` are distinct; an
 * unannotated `let x = e` / bare `x = e` infers `x` from `e`; an unannotated
 * parameter/return type is treated as "any" (unchecked). See
 * docs/lang/README.md.
 */
#ifndef VELO_LANG_TYPECHECK_H
#define VELO_LANG_TYPECHECK_H

#include <stdbool.h> /* bool (velo_lang_dtype_from_name) */

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"  /* velo_lang_diag_list_t */
#include "velo/lang/dtype.h" /* velo_dtype_t (the dtype table's checker half) */
#include "velo/lang/type.h"  /* velo_lang_type_kind_t (ditto) */
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */
#include "velo/types.h"      /* velo_error_code_t */

/**
 * @brief Type-check @p program (a @c VELO_AST_PROGRAM).
 *
 * Runs the same rules as @ref velo_lang_typecheck_types: it records the
 * resolved types too, then clears every @c rtype stamp and frees them.
 *
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE (a type conflict) /
 *         @ref VELO_ERROR_LANG_NAME (an unbound name or unknown task) with
 *         detail in @p diag when non-NULL.
 */
velo_error_code_t velo_lang_typecheck(const velo_ast_node_t *program,
                                      velo_lang_eval_diag_t *diag);

/**
 * @brief An owned arena of resolved types recorded by
 *        @ref velo_lang_typecheck_types, referenced by @c velo_ast_node::rtype.
 *        Free with @ref velo_lang_typeinfo_free after the code-gen pass; the
 *        @c rtype pointers dangle afterward.
 */
typedef struct velo_lang_typeinfo velo_lang_typeinfo_t;

/**
 * @brief How many table rows the checker's struct / task name index has
 *        examined, process-wide. A test hook: the scaling pin
 *        compares it across program sizes, since a lookup that scanned the
 *        declarations would examine every row.
 */
size_t velo_lang_typecheck_nameidx_rows_examined(void);

/**
 * @brief How many expressions the checker has checked, process-wide (every
 *        entry into an expression check, a re-check included). A test hook:
 *        the nesting-depth pin compares it across depths, since an argument
 *        checked twice per nesting level doubles it per level.
 */
size_t velo_lang_typecheck_expr_checks(void);

/**
 * @brief Like @ref velo_lang_typecheck, but also records each expression node's
 *        resolved static type onto @c velo_ast_node::rtype (for the C code
 *        generator). On @ref VELO_SUCCESS, @p *out_types owns the type arena;
 *        otherwise it is set to NULL. @p out_types may be NULL (then this is
 *        exactly @ref velo_lang_typecheck; the check records all the same,
 *        then clears every stamp and frees the arena).
 */
velo_error_code_t velo_lang_typecheck_types(const velo_ast_node_t *program,
                                            velo_lang_eval_diag_t *diag,
                                            velo_lang_typeinfo_t **out_types);

/**
 * @brief The full front-end entry: @ref velo_lang_typecheck_types, plus every
 *        diagnostic it raised, collected into @p diags. Also runs the meta
 *        layer (velo/lang/meta.h) — the `@` attributes — as its last pass.
 *
 * The severity split is the point: an **error** stops the check, while
 * **warnings** and **notes** never do and simply accumulate — so one run
 * reports all of them. @p diags collects **all three**: the error (if any) is
 * appended to it as well, so a caller that wants to report diagnostics has a
 * single channel to report from, in one pass, each entry with its file
 * position. @p diag remains the error channel for a caller that passes no list.
 *
 * @p policy (optional) decides whether the program is *rejected* for a warning
 * or a note: with `warnings_as_errors` / `notes_as_errors` set, a check that
 * raised a matching diagnostic fails with that diagnostic's code, exactly as if
 * it had been an error. Nothing is copied into @p diag for it — the diagnostic
 * is already in @p diags and is reported from there (at its promoted severity),
 * so it is never printed twice.
 *
 * @p diags and @p policy may both be NULL (the shape @ref
 * velo_lang_typecheck_types uses): the same check runs, the non-fatal
 * diagnostics are just dropped and nothing is promoted.
 */
velo_error_code_t velo_lang_typecheck_diags(
    const velo_ast_node_t *program, velo_lang_eval_diag_t *diag,
    velo_lang_diag_list_t *diags, const velo_lang_diag_policy_t *policy,
    velo_lang_typeinfo_t **out_types);

/** @brief Free a type arena from @ref velo_lang_typecheck_types (NULL-safe). */
void velo_lang_typeinfo_free(velo_lang_typeinfo_t *types);

/* THE CHECKER-SIDE HALF OF THE DTYPE TABLE.
 *
 * `velo/lang/dtype.h` is a LEAF the emitted C includes verbatim: it owns the
 * enum, the per-dtype row (name, width, class) and the conversions, and it
 * knows nothing about velo types. These two are the operations that need the
 * checker — one returns a `velo_lang_type_kind_t`, and the other is a string
 * lookup no generated program ever performs — so they live on this side of
 * the seam instead, and every emitted translation unit is spared both.
 *
 * WIRED BY T3: `array_from_bracket` in typecheck_annot.c is the ONE
 * caller of the name lookup — which is what makes the format spellings
 * CONTEXTUAL rather than reserved — and `array_elem_type` the one caller of
 * the compute-kind mapping, from which the emitter and the VM both derive
 * their accessor family. */

/**
 * @brief Look a dtype up by its surface spelling ("F32", "BF16", …).
 *
 * NOTHING IS RESERVED IN USER SCOPE by this table. The spellings are
 * recognised only inside an `Array[...]` / `Tensor[...]` bracket, the way
 * `where` is contextual (the refinement-type precedent), so a user struct
 * named `F32` keeps compiling — `tests/lang_cases/typecheck.velo`'s
 * `dtype_names_free` pins that, and codegen.velo's
 * `array_dtype_names_contextual` pins the LIVE form (a struct named `F32`
 * beside a real `Array[F32]` in one program). Nothing enforces the rule
 * beyond there being exactly one caller.
 *
 * @return true and writes @p out on a match; false leaves @p out untouched.
 */
bool velo_lang_dtype_from_name(const char *name, velo_dtype_t *out);

/**
 * @brief velo_lang_dtype_from_name over a length-counted slice.
 *
 * The form the CHECKER actually needs: an AST node's `text`/`text_len` is a
 * borrowed span of the source buffer and is NOT NUL-terminated, so the
 * pointer-only spelling above could only be called after a copy. Both read
 * dtype.h's one table; the NUL-terminated one delegates here.
 */
bool velo_lang_dtype_from_name_n(const char *name, uint32_t len,
                                 velo_dtype_t *out);

/**
 * @brief The velo COMPUTE type a storage dtype widens to: `VELO_LT_FLOAT` for
 *        every float format, `VELO_LT_INT` for every integer one, and
 *        `VELO_LT_ANY` for an invalid or reserved id.
 */
velo_lang_type_kind_t velo_lang_dtype_compute_kind(velo_dtype_t d);

#endif /* VELO_LANG_TYPECHECK_H */
