/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive.h
 * @brief Checker seam (typecheck_derive*.c): `@derive` synthesis, the
 * parallel-for desugar and refinement constructors.
 *
 * Private to the checker's TUs, like typecheck_internal.h (whose types every
 * declaration here uses); never included from a public header.
 */

#ifndef VELO_LANG_TYPECHECK_DERIVE_H
#define VELO_LANG_TYPECHECK_DERIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h" /* velo_token_kind_t */
#include "velo/lang/typecheck_internal.h"

/* ---- (defined in the typecheck_derive*.c files) ------- */

velo_ast_node_t *derive_named(velo_ast_kind_t kind, const velo_ast_node_t *at,
                              const char *text, uint32_t text_len);
/* Rewrite the one-argument call @p node `f(x)` into the method call
 * `x.<name>()` (the callee identifier is dropped, the argument becomes the
 * receiver) and check it as that. Idempotent across the recording re-check:
 * the node is a method call from then on. */
type_t rewrite_call_as_method(tc_t *tc, velo_ast_node_t *node,
                              const char *name);
/* Rewrite the zero-argument method call @p node `x.tolist()` into the list
 * comprehension `[e for e in x]` over the receiver (rank-1 Array/Tensor:
 * the element rule of a `for` over it) and check it as that. The binder is
 * numbered from the checker's counter, so two rewrites in one task never share
 * one. @p recv_type is the receiver's already-checked type. */
type_t rewrite_call_as_list_comp(tc_t *tc, velo_ast_node_t *node,
                                 type_t recv_type);
/* A binary node `a <op> b` derived from @p at, TAKING OWNERSHIP of both
 * operands (freed on its own OOM; NULL then). */
velo_ast_node_t *derive_binary(const velo_ast_node_t *at, velo_token_kind_t op,
                               velo_ast_node_t *a, velo_ast_node_t *b);

/* The first field of struct @p sdecl a derived `__hash__` cannot fold (a
 * float, list, set, dict, struct... : only int/bool/char/enum/str hash), or
 * NULL when every field hashes. Sets @p out_type to that field's type. For a
 * generic template, @p args are the instantiation's type arguments, which a
 * bare type-parameter field takes (NULL: such a field is not judged). */
const velo_ast_node_t *derive_hash_blocker(tc_t *tc,
                                           const velo_ast_node_t *sdecl,
                                           const type_t *args,
                                           type_t *out_type);

/* A generic struct's instantiation @p clone derives `__hash__` only when its
 * concrete fields all hash: otherwise the derived method is dropped from the
 * clone, so an instantiation nothing hashes (`Box([1, 2])`) still checks, and
 * one that is hashed is refused naming the field (hashable_key_ok). */
void prune_underivable_hash(tc_t *tc, velo_ast_node_t *clone);

type_t rewrite_eq_dispatch(tc_t *tc, velo_ast_node_t *node, bool is_ne,
                           type_t l, type_t r);

/* The reflected dunder a comparison dispatches to (rewrite_reflected_dispatch).
 */
typedef enum {
    VELO_REFLECTED_GT,
    VELO_REFLECTED_GE,
    VELO_REFLECTED_IN,
} velo_reflected_kind_t;

bool rewrite_reflected_dispatch(tc_t *tc, velo_ast_node_t *node,
                                velo_reflected_kind_t kind, type_t l, type_t r,
                                type_t *out);

velo_ast_node_t *derive_method_call(const velo_ast_node_t *at,
                                    velo_ast_node_t *recv, const char *name_lex,
                                    uint32_t name_len, velo_ast_node_t *arg,
                                    bool nullary);

bool splice_invariant_check(tc_t *tc, velo_ast_node_t *block, size_t at,
                            const velo_ast_node_t *sd,
                            const velo_ast_node_t *base);
bool append_invariant_check(tc_t *tc, velo_ast_node_t *block,
                            const velo_ast_node_t *stamp,
                            const velo_ast_node_t *sd,
                            const velo_ast_node_t *base);

const char *enum_name_task_lex(tc_t *tc, const velo_ast_node_t *edecl);

void collect_pfor_captures(const tc_t *tc, const velo_ast_node_t *loop,
                           pfor_captures_t *out);
/* The annotation spelling capture type @p ty at @p loop's position (a kind
 * pfor_capture_kind_ok accepts); NULL on OOM. */
velo_ast_node_t *pfor_capture_type_node(const tc_t *tc,
                                        const velo_ast_node_t *loop,
                                        const type_t *ty);

bool parallel_desugarable(tc_t *tc, const velo_ast_node_t *node);
bool pfor_infer_result_type(tc_t *tc, velo_ast_node_t *loop);
void pfor_drop_inferred_result(velo_ast_node_t *loop);
bool pfor_nd_counts(tc_t *tc, const velo_ast_node_t *loop, int64_t *n,
                    int64_t *d0);

bool desugar_parallel_for(tc_t *tc, velo_ast_node_t *block, size_t idx,
                          const pfor_captures_t *caps);

/* Defined in typecheck_derive_acomp.c: a list comprehension that fills an
 * `Array` binding (docs/auto-parallel-design.md section 6). */
typedef enum {
    ACOMP_SPLICED, /**< statements were spliced at the index: check them */
    ACOMP_FAILED,  /**< tc_fail'd */
    ACOMP_KEPT,    /**< nothing changed: check the statement as it is */
} acomp_outcome_t;

/* Rewrite the `parallel for x in xs` at @p block[@p idx], `xs` a List or a
 * rank-1 Array, into the index form the parallel-for desugar lowers (an
 * iterable that is not a local is bound to one first). Before the loop is
 * checked; real pass only. ACOMP_KEPT for any other loop. */
acomp_outcome_t pfor_container_desugar(tc_t *tc, velo_ast_node_t *block,
                                       size_t idx);
/* Mint `<prefix>___I___<seq>`, program-owned and lexer-unforgeable; NULL
 * on OOM. */
const char *acomp_mint(tc_t *tc, const char *prefix, unsigned seq,
                       uint32_t *len);
/* Is @p it a call of the builtin `range` with one to three positional
 * arguments? A local named `range` shadows the builtin. */
bool acomp_is_range(tc_t *tc, const velo_ast_node_t *it);
/* Is statement @p st `[mut ]r: Array[F] = [E for v in it]`? */
bool acomp_let_shape(const velo_ast_node_t *st);
/* Is statement @p st `[mut ]r[: List[T]] = [E for v in it]` or `return
 * [E for v in it]` (one `for`, no `if`)? Then its comprehension. */
velo_ast_node_t *acomp_list_shape(const velo_ast_node_t *st);
/* Rewrite the acomp_let_shape statement at @p block[@p idx] into a pre-sized
 * buffer filled in index order. Real pass only (never under `quiet`). */
acomp_outcome_t desugar_array_comprehension(tc_t *tc, velo_ast_node_t *block,
                                            size_t idx);
/* Rewrite the acomp_list_shape statement at @p block[@p idx], whose seed says
 * eligible, into a pre-sized List of @p elem filled by a par_fill call
 * (DEC-AUTOPAR-16). ACOMP_KEPT when the statement stays as it is. */
acomp_outcome_t desugar_list_comprehension(tc_t *tc, velo_ast_node_t *block,
                                           size_t idx,
                                           velo_lang_type_kind_t elem);
/* Is @p loop the fill loop desugar_array_comprehension made? Then the
 * comprehension's element (the store's value), else NULL. Read after the
 * check, by the parallel verdict (velo/lang/par_verdict.h). */
const velo_ast_node_t *acomp_fill_element(const velo_ast_node_t *loop);

/* Defined in typecheck_derive_par.c: an eligible comprehension filling an
 * Array or a List becomes a call of a synthesized chunk task the runtime fans
 * out (docs/auto-parallel-design.md section 5.2). */
/* Did the settling copy judge the Array binding @p st eligible (every
 * instance of it)? False with no seeds (the copy itself, a re-check). */
bool tc_par_seed_eligible(const tc_t *tc, const velo_ast_node_t *st);
/* Did it judge the List comprehension @p comp eligible, every instance with
 * one element kind, int, float or bool (into @p elem)? */
bool tc_par_seed_list(const tc_t *tc, const velo_ast_node_t *comp,
                      velo_lang_type_kind_t *elem);
/* Does some binding or return of @p program have a shape the rewrite takes? */
bool tc_par_candidates(const velo_ast_node_t *program);
/* Carry the verdicts of the checked copy @p program into @p seeds; false
 * on OOM. */
bool tc_par_seeds_collect(tc_par_seeds_t *seeds,
                          const velo_ast_node_t *program);
void tc_par_seeds_destroy(tc_par_seeds_t *seeds);
/* Check every chunk task the declaration pass did not reach (one a generic
 * clone's comprehension made); true when it checked one. */
bool tc_par_check_pending(tc_t *tc);
/* Are the values the element of @p comp (at statement @p st) reads of the
 * enclosing scope ones a helper thread can share (int, float, bool, a rank-1
 * Array, a List of int, float or bool)? */
bool par_captures_shared(tc_t *tc, const velo_ast_node_t *st,
                         const velo_ast_node_t *comp);
/* Can a helper thread share a value of type @p ty (int, float, bool, a
 * rank-1 Array, a List of int, float or bool)? */
bool par_type_shared(const type_t *ty);
/* Does the element of @p comp hold a comprehension of its own? */
bool par_elem_has_comprehension(const velo_ast_node_t *comp);
/* Does the element of @p comp call something not named like a builtin (a
 * task, a method or a module member; a task that takes a builtin's name does
 * not count)? A List comprehension is rewritten only then: a body of builtins
 * and operators alone never pays for the fan-out, and the throwaway check that
 * judges the sites is skipped. Read off the source, so the candidate scan and
 * the real check agree. */
bool par_elem_calls_task(const velo_ast_node_t *comp);
/* What a par_fill call fills and iterates. */
typedef struct {
    const char *buf; /* the pre-sized result */
    uint32_t buf_len;
    const velo_ast_node_t *out_type; /* its annotation (cloned) */
    const char *cnt;                 /* the element count */
    uint32_t cnt_len;
    const char *start; /* a range's minted start (NULL: 0) */
    uint32_t start_len;
    const char *step; /* a range's minted step (NULL: 1) */
    uint32_t step_len;
    const char *src; /* a List or Array iterable, else NULL (a range) */
    uint32_t src_len;
    type_t src_ty;
} par_fill_t;
/* Build `chunk(<buf>, 0, <cnt>, <start>, <step> | <src>, <captures>)` with
 * its synthesized chunk task for the comprehension @p comp of statement
 * @p st, consuming @p comp's element. NULL with nothing consumed when a
 * capture is not shared (par_captures_shared); NULL with tc_fail'd on OOM. */
velo_ast_node_t *par_fill_call(tc_t *tc, const velo_ast_node_t *st,
                               velo_ast_node_t *comp, const par_fill_t *f,
                               unsigned seq);

void expand_invariant_structs(tc_t *tc);

bool check_invariant_conversion(tc_t *tc, const velo_ast_node_t *node,
                                const velo_ast_node_t *sdecl, size_t nf,
                                size_t nreq, type_t *out);

type_t check_invariant_ctor_call(tc_t *tc, const velo_ast_node_t *node,
                                 const velo_ast_node_t *sdecl, type_t raw);

void mint_ctor_pass(tc_t *tc);

/* input(): the helper task's lexeme, and the pre-Pass-1 mint
 * (typecheck_input.c). */
const char *input_helper_lex(tc_t *tc);
bool input_helper_minted(tc_t *tc);
void mint_input_walk(tc_t *tc, const velo_ast_node_t *decl);

void synthesize_derived_methods(tc_t *tc);

#endif /* VELO_LANG_TYPECHECK_DERIVE_H */
