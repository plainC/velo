/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_macro_internal.h
 * @brief Checker seam: the `@` meta expansion and the `@macro` system.
 *
 * The macro name set and shape types shared by the macro tiers, and the
 * functions they and the meta forms call across files: typecheck_meta_fold.c
 * (type spelling, @sizeof, the generic value fold), typecheck_meta.c (the
 * `@` expressions, @if, @for), typecheck_macro.c (the template tier and the
 * expression/statement entry points), typecheck_macro_procedural.c (the
 * procedural tier) and typecheck_macro_item.c (item macros). Map of the
 * checker seam: typecheck_internal.h.
 */

#ifndef VELO_LANG_TYPECHECK_MACRO_INTERNAL_H
#define VELO_LANG_TYPECHECK_MACRO_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/astvalue.h"
#include "velo/lang/list.h"
#include "velo/lang/meta.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/value.h"

/** Generous, not exact: a template's own local-variable count (also shared
 *  by the `@capture`d-name set — see macro_capture_unwrap). Exceeding it is
 *  a loud compile error (macro_collect_binders / macro_capture_unwrap both
 *  refuse rather than silently skip a name past the cap): an unrenamed
 *  binder is exactly the silent capture DEC-MACRO-5 exists to prevent, so
 *  the cap must fail closed, not open. A limit this small template tier is
 *  not expected to reach. */
#define VELO_LANG_MACRO_MAX_BINDERS 64

/** Hard ceiling on the number of macro expansions ONE type check performs
 *  (DEC-MACRO-7's expansion-COUNT bound, adopted early: S2 has no fuel
 *  counter of its own, but a TEMPLATE macro that expands into an invocation
 *  of itself can loop just as an evaluator could, and nothing else bounds
 *  it). Reaching it is a compile error, not a hang. NOT a depth bound — see
 *  VELO_LANG_MACRO_MAX_DEPTH, which a self-recursive EXPRESSION macro hits
 *  first (C stack frames, not program-wide expansions, are the scarce
 *  resource there). */
#define VELO_LANG_MACRO_MAX_EXPANSIONS 10000

/** A small, borrowed-slice name set — the binders one macro expansion
 *  collects (to rename) or captures (to exempt from renaming). Borrowed: every
 *  entry points into the clone it was read from, which outlives the set. */
typedef struct {
    struct {
        const char *text;
        uint32_t len;
    } names[VELO_LANG_MACRO_MAX_BINDERS];
    size_t count;
} macro_name_set_t;

/* Which shape of macro `macro_task`'s body holds. */
typedef struct {
    bool is_expr; /* true: produces an Expr; false: a Stmt. */
    /* true: S3's PROCEDURAL tier — `quote` is meaningless; the body is
     * ordinary compile-time velo, run on the sub-VM (macro_expand_procedural).
     * false: S2's TEMPLATE tier — `quote` is the body's `@quote…` node,
     * expanded by pure tree surgery (macro_expand). */
    bool is_procedural;
    /* true: an ITEM macro's template (macro system S4, docs/macros-design.md
     * DEC-MACRO-6) — `quote->a` holds a whole synthesized VELO_AST_TASK_DECL
     * (a method), not a statement/expression; `is_expr`/`is_procedural` are
     * meaningless here. Detected so the EXPRESSION/STATEMENT entry points
     * (expand_macro_expr / try_expand_macro_stmt) can refuse it BY NAME,
     * with a message that actually names the misuse, instead of letting
     * either fall through toward macro_expand's ordinary splice path, which
     * assumes `quote->b` (a decl-shaped quote leaves it NULL) is always
     * populated — review-planted (neutering this flag): the EXPRESSION
     * entry point happens to be caught first by its OWN pre-existing
     * `!shape.is_expr` check (a decl-shaped quote's `flag` is `true`, same
     * as the ordinary statement shape), so it still errors cleanly either
     * way; the STATEMENT entry point is NOT so lucky and reports a
     * misleading "out of memory" instead of crashing. Neither path was
     * observed to crash outright, but both are wrong or confusing without
     * this flag — a decl-shaped quote is never a value this checker should
     * try to interpret as an expression or a bare statement's splice
     * target. Item macros are expanded by their OWN band
     * (synthesize_item_macros), never through these two entry points. */
    bool is_item;
    const velo_ast_node_t *quote; /* the VELO_AST_META_QUOTE node, or NULL. */
} macro_shape_t;

/* Defined in typecheck_meta_fold.c. */
bool fail_if_generic(tc_t *tc, const velo_ast_node_t *at, const char *attr);
type_t meta_arg_type(tc_t *tc, const velo_ast_node_t *meta, const char *attr);
void meta_expr_misplaced(tc_t *tc, const velo_ast_node_t *meta,
                         velo_lang_meta_expr_t got, velo_lang_meta_expr_t want);
void ast_list_free(velo_ast_list_t *list);
bool meta_orphan_args(tc_t *tc, velo_ast_node_t *node);
bool meta_function_pred(tc_t *tc, const velo_ast_node_t *meta,
                        velo_lang_meta_expr_t got, bool *out);
bool meta_sizeof_value(tc_t *tc, const velo_ast_node_t *meta, int64_t *out);
bool meta_is_sizeof(const velo_ast_node_t *e);
bool report_fold_fault(tc_t *tc, const_fold_t cf, const velo_ast_node_t *bad);
bool fail_meta_size_cmp(tc_t *tc, const velo_ast_node_t *e);

/* Defined in typecheck_macro.c. */
bool macro_name_set_contains(const macro_name_set_t *s, const char *text,
                             uint32_t len);
bool macro_name_set_add(macro_name_set_t *s, const char *text, uint32_t len);
const velo_ast_node_t *find_visible_macro(const tc_t *tc, const char *name,
                                          uint32_t len);
const velo_ast_node_t *find_top_decl(const tc_t *tc, const char *name,
                                     uint32_t len);
/* Does free reference @p ref of @p macro_task name a module `__name__`
 * (no top-level declaration claims it) the expansion would fold to the
 * CALLER's module, not the macro's own? Read by the template and the
 * procedural free-reference walks, which refuse it. */
bool macro_ref_is_foreign_module_name(const tc_t *tc,
                                      const velo_ast_node_t *macro_task,
                                      const velo_ast_node_t *ref);
/* The two walks' refusal (the macro's name is the argument); each appends
 * its own remedy. */
#define MACRO_MODULE_NAME_MSG                                                  \
    "macro '%.*s' reads '__name__', which here would be the calling "          \
    "module's name, not the macro's own"
const velo_ast_node_t *macro_ast_result_ok_type(const velo_ast_node_t *ann);
size_t macro_error_msg_budget(size_t prefix_len);
bool macro_ast_structdecl_type_ok(tc_t *tc, const velo_ast_node_t *ann);
bool macro_ast_decllist_ok_type(tc_t *tc, const velo_ast_node_t *ok);
bool macro_ast_decllist_type_ok(tc_t *tc, const velo_ast_node_t *ann);
bool macro_item_param_ok(tc_t *tc, const velo_ast_node_t *at,
                         const velo_ast_node_t *macro_task,
                         velo_ast_kind_t decorated_kind);
bool macro_task_is_template(const velo_ast_node_t *d);
const velo_ast_node_t *macro_task_quote(const velo_ast_node_t *d);
bool macro_quote_is_decl(const velo_ast_node_t *quote);
bool macro_bind_args(tc_t *tc, const velo_ast_node_t *argv,
                     const velo_ast_node_t *macro_task, size_t first_param,
                     const char *what, velo_bind_result_t *res);
bool macro_node_binds_param(const velo_ast_node_t *node, const char *name,
                            uint32_t len);
bool macro_collect_binders(const velo_ast_node_t *node, macro_name_set_t *out);
void macro_rename_occurrences(velo_ast_node_t *node, const char *old_name,
                              uint32_t old_len, const char *new_name,
                              uint32_t new_len);
void item_macro_set_mod_ids(velo_ast_node_t *node, uint16_t mod_id);
/* Sets @p actx's reify limit to what is left of the macro memory budget
 * (velo_lang_macro_memory_limit) after this check's earlier expansions
 * (tc->macro_output_bytes, which the caller adds actx->reify_bytes to once
 * the reify is done): each expansion is bounded, and so is their sum. */
void macro_reify_limit(tc_t *tc, velo_astvalue_ctx_t *actx);

/* Charges the clone a template expansion is about to make of @p src to the
 * macro memory budget (tc->macro_output_bytes); false, with a diagnostic at
 * @p at, once the budget is spent. */
bool macro_charge_clone(tc_t *tc, const velo_ast_node_t *at,
                        const velo_ast_node_t *src);
/* The same charge for the clone a const reference is folded to
 * (fold_const_ref): false, with a diagnostic at @p at, once the budget is
 * spent. */
bool macro_charge_const_clone(tc_t *tc, const velo_ast_node_t *at,
                              const velo_ast_node_t *value);
/* The same charge for one use of an omitted argument's or field's default (a
 * task or method call's re-check, a constructor's fill): false, with a
 * diagnostic at @p at, once the budget is spent. */
bool macro_charge_default_check(tc_t *tc, const velo_ast_node_t *at,
                                const velo_ast_node_t *value);
/* The same charge for a copy made once per use site (a refinement predicate
 * per `case` arm, a default per self tail call): false, with a diagnostic at
 * @p at naming @p what, once the budget is spent. */
bool macro_charge_copy(tc_t *tc, const velo_ast_node_t *at,
                       const velo_ast_node_t *src, const char *what);

int64_t macro_fuel_for(const velo_ast_node_t *input,
                       const velo_ast_node_t *more);
bool macro_check_free_refs_decl(tc_t *tc, const velo_ast_node_t *node,
                                const velo_ast_node_t *macro_task,
                                uint16_t mod_id);
const struct velo_macro_expansion *
macro_push_expansion_frame(tc_t *tc, const velo_ast_node_t *call,
                           const velo_ast_node_t *macro_task,
                           bool positions_at_call);
type_t expand_macro_expr(tc_t *tc, velo_ast_node_t *call,
                         const velo_ast_node_t *macro_task);

/* Defined in typecheck_macro_procedural.c. */
void item_macro_meta_remove(velo_ast_node_t *decl, size_t idx);
bool macro_ensure_subprogram(tc_t *tc, const velo_ast_node_t *at);
bool macro_reflect_bound_args(tc_t *tc, const velo_ast_node_t *macro_task,
                              const velo_bind_result_t *res, size_t first_param,
                              velo_astvalue_ctx_t *actx,
                              velo_lang_struct_pool_t *spool,
                              velo_lang_list_pool_t *lpool,
                              velo_lang_string_pool_t *strpool,
                              velo_lang_cell_t *args, size_t *nargs);
velo_ast_node_t *macro_expand_procedural(tc_t *tc, const velo_ast_node_t *call,
                                         const velo_ast_node_t *macro_task,
                                         const macro_shape_t *shape);

/* Defined in typecheck_meta.c. */
type_t meta_field_type_value(tc_t *tc, const velo_ast_node_t *meta);

#endif /* VELO_LANG_TYPECHECK_MACRO_INTERNAL_H */
