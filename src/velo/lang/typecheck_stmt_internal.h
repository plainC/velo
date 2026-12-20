/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_stmt_internal.h
 * @brief Checker seam: the statement-checking helpers shared by the
 * typecheck_stmt*.c files.
 *
 * What check_stmt and check_block_stmts (typecheck_stmt.c) call across files:
 * assignment targets and the unnamed-container rule (typecheck_stmt_assign.c),
 * refinement patterns, the struct-invariant `self`-use rules and check_pattern
 * (typecheck_stmt_pattern.c), and the loop stack, divergence and the
 * effect-free lint (typecheck_stmt_flow.c).
 */

#ifndef VELO_LANG_TYPECHECK_STMT_INTERNAL_H
#define VELO_LANG_TYPECHECK_STMT_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* One WHILE / FOR for its re-check passes (flow_loop_fixpoint's ctx). */
typedef struct {
    const velo_ast_node_t *node;
    const velo_ast_node_t *body;
    tc_loop_edges_t *edges;
    int pf_boundary;  /* pass 1's parallel boundary */
    type_t elem;      /* FOR: the loop var's type */
    type_t pair_elem; /* FOR over a dict pair: the value target's */
    bool dict_pair;
    /* WHILE: the state right AFTER the condition on the latest pass. The
     * loop only leaves through a false condition, so this (not the state
     * before the condition) is what the zero-trip and the final-trip exit
     * carry: a handle the condition moves stays moved after the loop even
     * when the body revives it. */
    sym_snap_t post_cond;
} tc_loop_repass_t;

/* The most owners a destructuring or chained assignment may store fields
 * of when their struct has an invariant. */
#define TC_UNPACK_INV_MAX 32

/* A destructuring or chained assignment's field stores into structs with an
 * invariant (tc_t.unpack_inv): each owner is re-tested once, after the
 * assignment's last store, so a swap is never tested half-way. */
typedef struct tc_unpack_inv {
    const velo_ast_node_t *blk;  /* the desugar block being walked */
    struct tc_unpack_inv *outer; /* an unrelated enclosing assignment's */
    struct {
        const velo_ast_node_t *sd;    /* whose invariant */
        const velo_ast_node_t *base;  /* the owner written through */
        const velo_ast_node_t *store; /* the first such store */
    } at[TC_UNPACK_INV_MAX];
    size_t n;
} tc_unpack_inv_t;

/* Defined in typecheck_stmt_assign.c. */
bool stmt_is_invariant_check(const velo_ast_node_t *n);
/* Is @p blk a destructuring or chained-store desugar (parser_stmt.c's
 * desugar_unpack / desugar_chain: a BLOCK whose first statement binds the
 * `unpack___I___<n>` temporary)? */
bool block_is_unpack_desugar(const velo_ast_node_t *blk);
/* Entering block @p blk: a destructuring desugar starts collecting into
 * @p own (true: pass it to unpack_inv_leave after the walk), a nested
 * target list's block joins its parent's (*@p outer_blk: the parent block to
 * restore into tc->unpack_inv->blk after the walk), any other block neither. */
bool unpack_inv_enter(tc_t *tc, const velo_ast_node_t *blk,
                      tc_unpack_inv_t *own, const velo_ast_node_t **outer_blk);
/* Record the store @p store into a field of @p base (whose struct @p sd has
 * an invariant) in the assignment being collected. */
void unpack_inv_record(tc_t *tc, const velo_ast_node_t *sd,
                       const velo_ast_node_t *base,
                       const velo_ast_node_t *store);
/* After desugar block @p blk's walk: refuse an owner a later store may
 * re-point, then append one re-test per owner to @p blk. */
void unpack_inv_leave(tc_t *tc, velo_ast_node_t *blk, tc_unpack_inv_t *ui);
void check_assign_target(tc_t *tc, const velo_ast_node_t *stmt);
/* Rewrite the plain store @p stmt whose value and target both may run code
 * (`xs[f()] = g()`) into `{ order___I___N: T = g(); xs[f()] = order___I___N }`
 * in place, so the value runs first on both backends; true when it did. */
bool tc_order_value_first(tc_t *tc, velo_ast_node_t *stmt);
/* Defined in typecheck_assert.c. Give the fault text of `assert a <op> b`
 * (velo_ast_assert_slots) each operand's value where it can be rendered: a
 * name or field is read again, a computed operand is first held in a typed
 * temporary (the statement becomes `{ assert___I___N: T = a; if ... }` in
 * place), and a literal or a value with no `str()` keeps its source text.
 * Not under `quiet`; a re-check of the rewritten tree leaves it. */
void tc_assert_render(tc_t *tc, velo_ast_node_t *stmt);
void check_spawn_handle_read(tc_t *tc, const velo_ast_node_t *stmt);
void check_del(tc_t *tc, const velo_ast_node_t *stmt);

/* Defined in typecheck_stmt_pattern.c. */
bool pattern_has_refine(const velo_ast_node_t *pat);
/* The struct decl a variant pattern @p pat (`case Bad as b:`, still
 * unrewritten) names, or NULL when @p pat is no such pattern (a refinement
 * type, or any other pattern). A name that does not resolve fails @p tc with
 * the annotation's own diagnostic, as check_pattern would. */
const velo_ast_node_t *tc_variant_as_decl(tc_t *tc, const velo_ast_node_t *pat);
void unrefine_arm_bindings(tc_t *tc, const velo_ast_node_t *pat,
                           int entry_count);
bool match_arm_dead_in_clone(const tc_t *tc, type_t subject,
                             const velo_ast_node_t *arm);
/* Remove from @p arm's or-pattern every struct alternative its generic
 * clone's @p subject can never match (struct_pat_dead_in_clone), orphaned to
 * the program like fold_dead_match_arms' arms, so the native gate sees only
 * the alternatives this instantiation can match. An arm whose every
 * alternative is dead is match_arm_dead_in_clone's and never reaches here. */
void fold_dead_or_alts(tc_t *tc, type_t subject, velo_ast_node_t *arm);
void fold_dead_match_arms(tc_t *tc, velo_ast_node_t *match, const bool *dead,
                          size_t n_dead);
bool splice_refine_guard(tc_t *tc, velo_ast_node_t *pat, velo_ast_node_t *arm);
void check_pattern(tc_t *tc, type_t subject, const velo_ast_node_t *pat);
/* A match over a `T | None` subject (docs/optional-design.md DEC-OPT-9).
 * tc_optional_arm_unwraps: is arm pattern @p pat tested against the payload
 * of a present subject (velo_ast_pattern_unwraps)? Every pattern but
 * `case None:`, `_` and a plain capture taken before the subject is proved
 * present; @p proved: an earlier arm took the absent subject
 * (tc_match_arm_takes_none: an unguarded `case None:`).
 * check_optional_arm_pattern checks @p pat against @p subject or its payload
 * by that rule and stamps it. */
bool tc_optional_arm_unwraps(const velo_ast_node_t *pat, bool proved);
bool tc_match_arm_takes_none(const velo_ast_node_t *arm);
/* Refuse an arm of MATCH @p match over @p subj that matches everything
 * ahead of an arm it hides: an unguarded `_`, bare capture or irrefutable
 * tuple pattern before a later arm (over a fallible subject @p err_arm marks
 * the arms naming an error variant, which an ok-half arm does not hide; NULL
 * otherwise), and a bare capture, at the top or in a tuple pattern, named
 * like a type or a member of its enum subject. @p or_pass judges only the
 * or-patterns with an irrefutable tuple alternative, and is asked after the
 * arms are checked, so an alternative's own error comes first; the first
 * pass skips them. True when it failed. */
bool tc_refuse_early_irrefutable_arm(tc_t *tc, const velo_ast_node_t *match,
                                     type_t subj, const bool *err_arm,
                                     bool or_pass);
/* A value sub-pattern over an optional (typecheck_stmt_pattern.c
 * "OPTIONAL VALUE PATTERNS"). tc_opt_value_capture: when the arm allows it
 * (tc->opt_guard_ok), rewrite @p pat, a literal or an or-pattern of literals
 * over @p subject, into a minted capture plus a guard queued on
 * tc->opt_guard; true when it took the pattern. tc_opt_or_none_rewrite: the
 * same for an arm `case None | <literal>...:` over a `T | None` subject
 * (@p proved: an earlier arm took None, so the None alternative goes). */
bool tc_opt_value_capture(tc_t *tc, type_t subject, velo_ast_node_t *pat);
void tc_opt_or_none_rewrite(tc_t *tc, type_t subject, velo_ast_node_t *arm,
                            bool proved);
/* `<first> and <then>`, taking both (NULL after failing). */
velo_ast_node_t *tc_join_guard(tc_t *tc, velo_ast_node_t *first,
                               velo_ast_node_t *then);
void check_optional_arm_pattern(tc_t *tc, type_t subject,
                                const velo_ast_node_t *pat, bool proved);

/* Defined in typecheck_stmt_loop.c: check_stmt's VELO_AST_FOR arm. */
void check_for_stmt(tc_t *tc, const velo_ast_node_t *node);
/* Rewrite the checked FOR at @p block's @p idx, over a `__next__` struct
 * (tc->next_for), into section 4.4's `while True:` of
 * docs/periodic-tasks-design.md; @p ends: `__next__` ends on None. False
 * after failing (an `else` on a never-ending iterator, OOM). */
bool desugar_next_for(tc_t *tc, velo_ast_node_t *block, size_t idx, bool ends);

/* Defined in typecheck_stmt_flow.c. */
bool is_assign_target(const velo_ast_node_t *node);
bool expr_is_effect_free(const velo_ast_node_t *node);
bool tc_loop_push(tc_t *tc, const velo_ast_node_t *node,
                  tc_loop_edges_t *edges);
void tc_loop_pop(tc_t *tc);
void while_check_head(tc_t *tc, tc_loop_repass_t *rp);
void while_recheck(tc_t *tc, void *ctx);
tc_frozen_t for_var_frozen(tc_t *tc, const velo_ast_node_t *loop, type_t elem);
tc_frozen_t for_pair_value_frozen(tc_t *tc, const velo_ast_node_t *loop,
                                  type_t vt);
void for_var_set_frozen(tc_t *tc, tc_frozen_t f, const char *name, uint32_t len,
                        type_t ty);
void for_recheck(tc_t *tc, void *ctx);
bool loop_unpack_is_struct(type_t pre);
type_t loop_unpack_pos_type(tc_t *tc, const velo_ast_node_t *node, type_t pre,
                            size_t i);
bool stmt_diverts(const tc_t *tc, const velo_ast_node_t *n);
bool block_diverts(const tc_t *tc, const velo_ast_node_t *blk);
bool match_has_irrefutable_tuple_arm(type_t subj, const velo_ast_node_t *m);
/* Do the unguarded arms of match @p m together take every value of TUPLE
 * @p subj (each position a sum, struct, enum or bool, None included where
 * the slot takes it)? The MATCH `flag` reads it beside the irrefutable arm. */
bool tc_tuple_match_is_total(tc_t *tc, type_t subj, const velo_ast_node_t *m);
/* Does @p pat match every value of type @p t (a capture, `_`, or a tuple
 * pattern of exact arity whose every position does)? */
bool pattern_irrefutable_for(type_t t, const velo_ast_node_t *pat);
bool subtree_names_ident(const velo_ast_node_t *n, const char *name,
                         uint32_t len);
bool select_operand_is_name(const velo_ast_node_t *operand);
/* Are @p l and @p r the SAME `@flags` enum? Defined in typecheck_expr_ops.c,
 * read by the `@flags` augmented-assignment sugar. */
bool both_flags_enums(type_t l, type_t r);
/* Defined in typecheck_stmt.c. Does pattern @p alt take every value of
 * struct @p vdecl (a struct pattern with only `_` and capture fields, or
 * `case V as v:`)? NULL @p vdecl: false. */
bool tc_pattern_takes_variant(tc_t *tc, const velo_ast_node_t *alt,
                              const velo_ast_node_t *vdecl);

#endif /* VELO_LANG_TYPECHECK_STMT_INTERNAL_H */
