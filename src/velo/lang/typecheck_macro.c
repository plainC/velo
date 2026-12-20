/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_macro.c
 * @brief The `@macro` system's template tier and the macro entry points.
 *
 * Macro S2 (the template/quotation tier -- hygienic rename + hole-fill, no
 * evaluator) and the expand_macro_expr / try_expand_macro_stmt entry points
 * that dispatch to it or to the procedural tier. The rest of the `@` layer:
 * typecheck_meta.c (the `@` expressions, @if, @for), typecheck_meta_fold.c
 * (type spelling, @sizeof, the generic value fold),
 * typecheck_macro_procedural.c (S3, a macro body run on a private sub-VM) and
 * typecheck_macro_item.c (S4, item/declaration macros, the `@derive`
 * generalization). See docs/macros-design.md for the design (DEC-MACRO-*) and
 * typecheck.c's own top-of-file doc for the two-pass checker these files are
 * satellites of.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/lang/ast.h"
#include "velo/lang/faultmsg.h" /* velo_lang_size_text */
#include "velo/lang/mangle.h"   /* the joint a mono clone's name is built on */
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/meta.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h"
#include "velo/lang/vm.h" /* velo_lang_macro_memory_limit */

/* ==========================================================================
 * MACRO SYSTEM S2 — the template/quotation tier (docs/macros-design.md,
 * DEC-MACRO-2/3/5/6/8/9).
 *
 * A `@macro` task's body must be exactly `return @quote: <block>` (a
 * STATEMENT template) or `return @quote(<expr>)` (an EXPRESSION template) —
 * S3's procedural tier (any other body) is not implemented here. Expanding
 * one is pure tree surgery, no evaluator involved (DEC-MACRO-3): clone the
 * quotation, rename every binder it introduces to the unforgeable
 * `___X___<n>` joint (DEC-MACRO-5, BEFORE hole-fill), replace every HOLE — a
 * bare reference to one of the macro's own parameters, or an explicit
 * `@splice(param)` — with a fresh clone of the matching invocation argument,
 * stamp the invocation's position onto every template-authored node (the
 * argument clones keep their own real positions, DEC-6a), and splice the
 * result at the call site. `@capture(name)` marks an identifier USE-SITE: it
 * is neither renamed nor hole-filled.
 *
 * A `@macro` task itself is never given an ordinary signature or body check
 * (its "parameters" are the hole roster, not runtime types this checker
 * would resolve) — Pass 1 / Pass 2's per-task loops skip a `has_macro_attr`
 * declaration, and `drop_macro_decls` removes it from `items` once expansion
 * is done, the same `@derive`/`drop_generics` shape (DEC-MACRO-8). ==========
 */

bool
macro_name_set_contains(const macro_name_set_t *s, const char *text,
                        uint32_t len)
{
    for (size_t i = 0; i < s->count; i++) {
        if (s->names[i].len == len &&
            memcmp(s->names[i].text, text, len) == 0) {
            return true;
        }
    }
    return false;
}

/* Returns false only when the set is already full (a template with more than
 * VELO_LANG_MACRO_MAX_BINDERS distinct captured names — the one case worth
 * refusing loudly, since silently forgetting a capture would un-rename
 * nothing and read as an ordinary miss rather than a cap). */
bool
macro_name_set_add(macro_name_set_t *s, const char *text, uint32_t len)
{
    if (text == NULL || len == 0 || macro_name_set_contains(s, text, len)) {
        return true;
    }
    if (s->count >= VELO_LANG_MACRO_MAX_BINDERS) {
        return false;
    }
    s->names[s->count].text = text;
    s->names[s->count].len = len;
    s->count++;
    return true;
}

/* Does @p decl (a TASK_DECL) carry a `@macro` decorator? Mirrors
 * has_extern_attr's shape exactly — one more "which decorator" scan over
 * `metas`. */
bool
has_macro_attr(const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 5 && strncmp(m->text, "macro", 5) == 0) {
            return true;
        }
    }
    return false;
}

/* A visible `@macro` task named (name,len), or NULL — NOT an error by
 * itself: the caller falls back to the ordinary "unknown attribute"
 * diagnostic (velo_lang_meta_expr) when this returns NULL, exactly as
 * DEC-MACRO-8 requires ("a `@` name not in g_attrs resolves to a `@macro`
 * task visible from the current module" — so a name that is NEITHER still
 * reports the g_attrs message, unchanged). */
const velo_ast_node_t *
find_visible_macro(const tc_t *tc, const char *name, uint32_t len)
{
    for (size_t i = 0; i < tc->program->items.count; i++) {
        const velo_ast_node_t *d = tc->program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == len &&
            d->text != NULL && memcmp(d->text, name, len) == 0 &&
            has_macro_attr(d) &&
            velo_ast_visible_from(tc->program, tc->cur_mod, d)) {
            return d;
        }
    }
    return NULL;
}

/* A top-level declaration named (name,len) — any kind a bare reference could
 * resolve to — or NULL. Used by the free-reference hygiene checks below
 * (macro_check_free_refs/_reified/_decl) and by
 * macro_item_binder_is_outer_name's own outer-name test; "no such
 * declaration" is not this function's business to report (an ordinary
 * re-check of the spliced code reports an unbound name once this expander
 * is done). */
const velo_ast_node_t *
find_top_decl(const tc_t *tc, const char *name, uint32_t len)
{
    for (size_t i = 0; i < tc->program->items.count; i++) {
        const velo_ast_node_t *d = tc->program->items.items[i];
        if (d->text_len == len && d->text != NULL &&
            memcmp(d->text, name, len) == 0 &&
            (d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL || d->kind == VELO_AST_SUM_DECL ||
             d->kind == VELO_AST_REFINE_DECL ||
             d->kind == VELO_AST_CONST_DECL ||
             d->kind == VELO_AST_PROTOCOL_DECL)) {
            return d;
        }
    }
    return NULL;
}

/* The contract is typecheck_macro_internal.h's. */
bool
macro_ref_is_foreign_module_name(const tc_t *tc,
                                 const velo_ast_node_t *macro_task,
                                 const velo_ast_node_t *ref)
{
    return macro_task->mod_id != tc->cur_mod && name_eq(ref, "__name__") &&
           find_top_decl(tc, ref->text, ref->text_len) == NULL;
}

/* The index of macro_task's parameter named (name,len), or -1. A macro's
 * parameters ARE its hole roster: a bare reference to one inside its
 * quotation is an implicit hole (DEC-MACRO-2), matched by NAME the same way
 * every other binder/reference pair in this front end is (§1.4). */
static int
macro_param_index(const velo_ast_node_t *macro_task, const char *name,
                  uint32_t len)
{
    for (size_t i = 0; i < macro_task->items.count; i++) {
        const velo_ast_node_t *p = macro_task->items.items[i];
        if (p->text_len == len && p->text != NULL &&
            memcmp(p->text, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* True iff @p ann is a bare, non-generic type name (name,len) resolving (via
 * @p tc's own program — find_top_decl, the same lookup the free-reference
 * hygiene check uses) to a top-level VELO_AST_SUM_DECL — the shape
 * `type Expr = …`/`type Stmt = …` takes in ast.velo, ruling out a struct or
 * an unrelated declaration that happens to share the bare spelling "Expr"/
 * "Stmt" in some OTHER module. Checked STRUCTURALLY, never by a resolved
 * `type_t`: a `@macro` task's signature is never given one (Pass 1 skips it,
 * has_macro_attr in the OUTER program; see macro_ensure_subprogram for why
 * the SUB-program's own pass is where this task really gets typed). Does
 * not (cannot, cheaply) confirm the resolved sum is ast.velo's OWN Expr/Stmt
 * as opposed to a different, unrelated two-name-colliding sum in some other
 * imported module — a residual, documented gap narrower than the bare
 * string match this replaces. */
static bool
macro_ast_sum_name_ok(tc_t *tc, const velo_ast_node_t *ann, const char *name,
                      uint32_t len)
{
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->items.count != 0 ||
        ann->text == NULL || ann->text_len != len ||
        memcmp(ann->text, name, len) != 0) {
        return false;
    }
    const velo_ast_node_t *d = find_top_decl(tc, ann->text, ann->text_len);
    return d != NULL && d->kind == VELO_AST_SUM_DECL;
}

/* @p ann names the curated `ast.Expr` sum, exactly — the only shape S3
 * accepts for a procedural macro's PARAMETER (an invocation argument is
 * always a syntactic EXPRESSION at the call site, so a `Stmt`-typed
 * parameter can never be reached by any real argument — accepting it would
 * silently mis-bind whatever `velo_astvalue_reflect_expr` produces onto a
 * declared `Stmt` slot the checker then trusts, never refuse it). */
static bool
macro_ast_expr_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    return macro_ast_sum_name_ok(tc, ann, "Expr", 4);
}

/* True iff PARAM @p p declares a MACRO-SYNTAX DEFAULT (docs/macros-design.md
 * DEC-MACRO-11): an ordinary parameter typed with the curated `ast.Expr` sum
 * that carries a default expression. Such a default is SURFACE SYNTAX, not a
 * value — when a macro invocation omits the argument the checker reflects the
 * default's own tree through the SAME velo_astvalue_reflect_expr every supplied
 * argument goes through, so
 * `@grad` is `@grad[const=[]]` by construction rather than by two code
 * paths that could disagree. Read at exactly three sites, which is why it
 * is named rather than re-derived: check_task (the default is therefore NOT
 * type-checked against `Expr`, exactly as a bracket argument is never
 * resolved), check_task_sig_call (an ORDINARY call that would fall back to
 * one is refused by name — the value it would bind is not the value a macro
 * invocation binds), and macro_reflect_bound_args (the reflection itself).
 * Keyed on the PARAMETER TYPE and not on the task's `@macro` decorator on
 * purpose: macro_strip_macro_meta removes that decorator from the
 * sub-program clone, which is the ONE program where a macro task's own
 * signature is ever type-checked. */
bool
macro_syntax_default_param(tc_t *tc, const velo_ast_node_t *p)
{
    return p != NULL && p->b != NULL && p->aux != VELO_AST_PARAM_VARARG &&
           p->aux != VELO_AST_PARAM_KWARGS && macro_ast_expr_type_ok(tc, p->a);
}

/* The "ok" half of a procedural macro's return annotation @p ann: @p ann
 * itself for an ordinary (non-fallible) return, or its VELO_AST_ERRUNION_
 * TYPE ok side (`->a`) for a fallible `! MacroError` one (macro hardening
 * MHF-S1, docs/macro-hardening-design.md DEC-MHF-5). NAMED, and read at
 * EVERY site that classifies a procedural macro's return by NAME, so a raw
 * `ann->a` inline can never again drift from the others the way it did
 * (review-caught) when the fallible arm was first added: macro_ast_
 * result_type_ok/macro_ast_decllist_type_ok (is it Expr/Stmt/List[TaskDecl]?),
 * macro_task_shape (is it Expr, for is_expr?), and the two "right ok-type,
 * wrong error-type" diagnostic branches (macro_procedural_shape_ok and its
 * item-macro twin in typecheck_macro_item.c) that classify a REJECTED return to
 * pick the accurate message. Skipping this for `macro_task_shape` specifically
 * is exactly how its own is_expr regressed to false for every fallible macro
 * during this slice's own throwaway build (CLAUDE.md's "lift the fence
 * first" step: `-> Expr ! MacroError` read as Stmt-shaped, because the raw
 * ERRUNION_TYPE node's own text/text_len are unset). */
const velo_ast_node_t *
macro_ast_result_ok_type(const velo_ast_node_t *ann)
{
    return ann != NULL && ann->kind == VELO_AST_ERRUNION_TYPE ? ann->a : ann;
}

/* @p ann names the curated `ast.MacroError` error STRUCT, exactly — the
 * only error type a `@macro` task's fallible return (`-> Expr ! MacroError`,
 * etc.; macro hardening MHF-S1, docs/macro-hardening-design.md DEC-MHF-5)
 * may declare. Mirrors macro_ast_structdecl_type_ok's structural lookup
 * exactly, against the different fixed name and VELO_AST_STRUCT_DECL kind
 * (MacroError is an ordinary `error struct`, not a sum — parser.c's
 * `op = VELO_TOK_KW_ERROR` marker changes no AST kind). */
static bool
macro_ast_macroerror_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->items.count != 0 ||
        ann->text == NULL || ann->text_len != 10 ||
        memcmp(ann->text, "MacroError", 10) != 0) {
        return false;
    }
    const velo_ast_node_t *d = find_top_decl(tc, ann->text, ann->text_len);
    return d != NULL && d->kind == VELO_AST_STRUCT_DECL;
}

/* The buf_size a caller should hand velo_astvalue_macro_error_msg so that
 * function's OWN visible ("...") truncation still fits inside tc_fail's
 * plain, SILENT truncation at VELO_LANG_EVAL_ERROR_MAX (160) once @p
 * prefix_len more bytes (the literal "macro '<name>': " / "item macro
 * '<name>': " text around the copied message, computed by each caller from
 * its own format string plus the macro's name length) are added ahead of
 * it (review-caught: VELO_ASTVALUE_MACRO_ERROR_MSG_MAX (128) alone left the
 * "..." itself getting silently cut off by tc_fail's own vsnprintf for any
 * macro name longer than ~22 characters). Floored at 5 (velo_astvalue_
 * macro_error_msg's own minimum — see astvalue.h) and never grown past
 * VELO_ASTVALUE_MACRO_ERROR_MSG_MAX (a short name needs no more than that
 * was already sized for). An extremely long @p prefix_len (a macro name
 * near namebuf's 255-byte cap) still floors at 5 rather than underflowing;
 * the total message then unavoidably re-truncates on the name itself, which
 * this function cannot fix from here. */
size_t
macro_error_msg_budget(size_t prefix_len)
{
    size_t avail = prefix_len + 1 < VELO_LANG_EVAL_ERROR_MAX
                       ? VELO_LANG_EVAL_ERROR_MAX - 1 - prefix_len
                       : 0;
    if (avail < 5) {
        avail = 5;
    }
    return avail < VELO_ASTVALUE_MACRO_ERROR_MSG_MAX
               ? avail
               : VELO_ASTVALUE_MACRO_ERROR_MSG_MAX;
}

/* @p ann names the curated `ast.Expr` or `ast.Stmt` sum, exactly, OR one of
 * those made fallible with `! MacroError` (macro hardening MHF-S1,
 * DEC-MHF-5) — the shapes S3 accepts for a procedural macro's RETURN type
 * (an invocation position is either expression or statement, matching
 * macro_shape_t's `is_expr`; the `!` half, when present, may name ONLY
 * `MacroError` — any other error type is refused by name in macro_
 * procedural_shape_ok's own diagnostic, not silently accepted here). A
 * narrower curated member (`Ident`, `Call`, …) is refused by name rather
 * than mis-bound, an explicit, documented v1 narrowing (see the S3 commit
 * message), not a silent gap. */
static bool
macro_ast_result_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    const velo_ast_node_t *ok = macro_ast_result_ok_type(ann);
    if (!macro_ast_sum_name_ok(tc, ok, "Expr", 4) &&
        !macro_ast_sum_name_ok(tc, ok, "Stmt", 4)) {
        return false;
    }
    if (ann == NULL || ann->kind != VELO_AST_ERRUNION_TYPE) {
        return true; /* non-fallible: ok IS ann, already validated above */
    }
    return ann->items.count == 1 &&
           macro_ast_macroerror_type_ok(tc, ann->items.items[0]);
}

/* @p ann names the curated `ast.StructDecl` STRUCT, exactly — the only shape
 * an ITEM macro's (macro system S4, docs/macros-design.md DEC-MACRO-6) sole
 * parameter may take. Mirrors macro_ast_sum_name_ok's structural lookup
 * exactly, but against VELO_AST_STRUCT_DECL rather than VELO_AST_SUM_DECL:
 * `StructDecl` is a plain struct in ast.velo, not a sum (unlike `Expr`/
 * `Stmt`). */
bool
macro_ast_structdecl_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->items.count != 0 ||
        ann->text == NULL || ann->text_len != 10 ||
        memcmp(ann->text, "StructDecl", 10) != 0) {
        return false;
    }
    const velo_ast_node_t *d = find_top_decl(tc, ann->text, ann->text_len);
    return d != NULL && d->kind == VELO_AST_STRUCT_DECL;
}

/* @p ann names the curated `ast.TaskDecl` STRUCT, exactly — mirrors
 * macro_ast_structdecl_type_ok's structural lookup against the different
 * fixed name; used only as `List[TaskDecl]`'s element-type check below, an
 * item macro never declares a bare `TaskDecl` parameter or return type. */
static bool
macro_ast_taskdecl_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->items.count != 0 ||
        ann->text == NULL || ann->text_len != 8 ||
        memcmp(ann->text, "TaskDecl", 8) != 0) {
        return false;
    }
    const velo_ast_node_t *d = find_top_decl(tc, ann->text, ann->text_len);
    return d != NULL && d->kind == VELO_AST_STRUCT_DECL;
}

/* True iff @p ok (already unwrapped past any fallible `!` — see
 * macro_ast_result_ok_type) is exactly `List[ast.TaskDecl]` — the ONE
 * non-fallible shape an item macro's PROCEDURAL return type may take (an item
 * macro returns a plain `List[TaskDecl]`, so this checks a generic LIST
 * annotation the same way `List[T]`'s own element-type parsing does
 * (ty_from_annotation), not a sum name). Split out of
 * macro_ast_decllist_type_ok so the "right ok-type, wrong error-type"
 * diagnostic branch below can reuse the SAME structural test without
 * re-deriving it against the fallible wrapper. */
bool
macro_ast_decllist_ok_type(tc_t *tc, const velo_ast_node_t *ok)
{
    return ok != NULL && ok->kind == VELO_AST_TYPE && ok->items.count == 1 &&
           ok->text != NULL && ok->text_len == 4 &&
           memcmp(ok->text, "List", 4) == 0 &&
           macro_ast_taskdecl_type_ok(tc, ok->items.items[0]);
}

/* @p ann names `List[ast.TaskDecl]`, exactly, OR that made fallible with
 * `! MacroError` (macro hardening MHF-S1, DEC-MHF-5) — the return types an
 * ITEM macro's PROCEDURAL body may declare (macro system S4). Mirrors
 * macro_ast_result_type_ok's fallible arm exactly, against the different
 * ok-type check. */
bool
macro_ast_decllist_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    const velo_ast_node_t *ok = macro_ast_result_ok_type(ann);
    if (!macro_ast_decllist_ok_type(tc, ok)) {
        return false;
    }
    if (ann == NULL || ann->kind != VELO_AST_ERRUNION_TYPE) {
        return true; /* non-fallible: ok IS ann, already validated above */
    }
    return ann->items.count == 1 &&
           macro_ast_macroerror_type_ok(tc, ann->items.items[0]);
}

/* Validate an ITEM macro's signature: its FIRST parameter must be typed
 * `ast.StructDecl` (macro_ast_structdecl_type_ok) when it decorates a
 * struct, or, docs/tensor-macro-design.md DEC-TM-7 —
 * `ast.TaskDecl` (macro_ast_taskdecl_type_ok) when it decorates a task,
 * per @p decorated_kind (VELO_AST_STRUCT_DECL or VELO_AST_TASK_DECL, the
 * DECORATED declaration's own kind, decided by the caller — this function
 * never inspects the decorated declaration itself); EVERY FURTHER
 * parameter must be typed `ast.Expr` (macro_ast_expr_type_ok) regardless,
 * bound from a bracket argument at the invocation (`@name[a, b] struct S`,
 * macro hardening MHF-S4, docs/macro-hardening-design.md DEC-MHF-4).
 * Checked regardless of tier, since both the template and procedural shapes
 * below share this one parameter contract — a template's own quote never
 * reads past parameter 0 (macro_item_expand_template's doc explains why),
 * but its SIGNATURE is validated identically; whether a bracket argument is
 * actually ADMITTED at the call site is a separate, tier-dependent question
 * decided by synthesize_item_macros_one_struct/_one_task, not here. The
 * FIRST parameter may not carry a DEFAULT: it is bound from
 * the decorated declaration at every invocation, so the default is
 * permanently dead — and it is well-typed, so nothing else would catch it.
 * @p at is
 * the invocation site (the decorator), not the macro's own declaration,
 * matching every other macro_ast_*_ok caller's diagnostic-siting
 * convention. */
bool
macro_item_param_ok(tc_t *tc, const velo_ast_node_t *at,
                    const velo_ast_node_t *macro_task,
                    velo_ast_kind_t decorated_kind)
{
    bool is_task = decorated_kind == VELO_AST_TASK_DECL;
    bool first_ok =
        macro_task->items.count >= 1 &&
        (is_task
             ? macro_ast_taskdecl_type_ok(tc, macro_task->items.items[0]->a)
             : macro_ast_structdecl_type_ok(tc, macro_task->items.items[0]->a));
    if (!first_ok) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "item macro '%.*s' must take '%s' from the 'ast' module as "
                "its first parameter (%s)",
                (int)macro_task->text_len, macro_task->text,
                is_task ? "TaskDecl" : "StructDecl",
                is_task ? "docs/tensor-macro-design.md DEC-TM-7"
                        : "docs/macros-design.md DEC-MACRO-6");
        return false;
    }
    if (macro_task->items.items[0]->b != NULL) {
        /* A DEAD DEFAULT (review-caught). Slot 0 is bound from
         * the DECORATED DECLARATION at every invocation — never from a
         * bracket argument, so nothing can ever omit it and the default can
         * never be reached. It type-checks (a `StructDecl("Bogus", [])` is a
         * well-formed `StructDecl` VALUE, and the macro-syntax-default rule
         * does not apply here — that keys on `ast.Expr`), so without this it
         * is silently accepted code that means nothing. Refused by name
         * rather than left as a shape a reader has to reason about. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "item macro '%.*s': its first parameter '%.*s' is bound from "
                "the decorated declaration at every invocation, so a default "
                "for it can never be used — remove it "
                "(docs/macros-design.md DEC-MACRO-11)",
                (int)macro_task->text_len, macro_task->text,
                (int)macro_task->items.items[0]->text_len,
                macro_task->items.items[0]->text);
        return false;
    }
    for (size_t i = 1; i < macro_task->items.count; i++) {
        if (!macro_ast_expr_type_ok(tc, macro_task->items.items[i]->a)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "item macro '%.*s': parameter %zu must be typed 'Expr' "
                    "from the 'ast' module (macro hardening MHF-S4, "
                    "docs/macro-hardening-design.md DEC-MHF-4)",
                    (int)macro_task->text_len, macro_task->text, i + 1);
            return false;
        }
    }
    return true;
}

/* True iff `@macro` task @p d is the TEMPLATE tier (its body is exactly
 * `return @quote…`) — the ONE test macro_task_shape, macro_build_
 * subprogram, and macro_collect_reachable_tasks must all agree on (a
 * template task holds no real code, so it is never cloned into the
 * sub-program and never a reachability seed). Named per CLAUDE.md's
 * "a condition read at two or more sites becomes a named predicate" rule —
 * re-deriving this inline in two places is exactly the
 * shape a drift between them would hide. */
bool
macro_task_is_template(const velo_ast_node_t *d)
{
    const velo_ast_node_t *ret =
        d->b != NULL && d->b->items.count == 1 ? d->b->items.items[0] : NULL;
    return ret != NULL && ret->kind == VELO_AST_RETURN && ret->a != NULL &&
           ret->a->kind == VELO_AST_META_QUOTE;
}

/* The quote node a TEMPLATE `@macro` task's body returns (macro_task_is_
 * template already true of @p d), or NULL if @p d is not template-shaped at
 * all (a procedural body). */
const velo_ast_node_t *
macro_task_quote(const velo_ast_node_t *d)
{
    return macro_task_is_template(d) ? d->b->items.items[0]->a : NULL;
}

/* True iff @p quote is an ITEM macro's decl-shaped quote (macro system S4,
 * docs/macros-design.md DEC-MACRO-6): `@quote: def name(...): ...`, holding
 * a whole TASK_DECL in `quote->a` — told apart from the ordinary
 * statement-list shape (which holds its block in `quote->b`, leaving `a`
 * NULL) structurally, no new node field (parse_meta_quote_block's own doc
 * explains why). Named per the SAME CLAUDE.md rule macro_task_is_template
 * cites — re-deriving this inline in BOTH macro_task_shape and
 * synthesize_item_macros is exactly the shape a drift between them
 * would hide (review-caught). */
bool
macro_quote_is_decl(const velo_ast_node_t *quote)
{
    return quote != NULL && quote->a != NULL &&
           quote->a->kind == VELO_AST_TASK_DECL;
}

/* @p ann is a shape a PROCEDURAL macro's PARAMETER may take (macro hardening
 * MHF-S2, docs/macro-hardening-design.md DEC-MHF-1): `ast.Expr` (S3's
 * original surface — macro_ast_expr_type_ok) or `ast.StructDecl`
 * (macro_ast_structdecl_type_ok, S4's item-macro shape, reused unchanged).
 * `ast.Stmt` is still never a parameter shape (macro_ast_expr_type_ok's own
 * doc explains why an argument can never bind one). Used only by the GATE
 * (macro_procedural_shape_ok) below, which needs "is this an admitted
 * shape at all" — the OR of the two. macro_expand_procedural's reflect-loop
 * dispatch (DEC-MHF-2) needs the finer question "is this specifically
 * StructDecl" and so calls macro_ast_structdecl_type_ok directly: THAT is
 * the predicate actually read at both sites, and it is what must classify
 * a parameter identically at the gate and at the reflector, or the gate
 * could accept a shape the reflector does not know how to marshal. */
static bool
macro_ast_procedural_param_type_ok(tc_t *tc, const velo_ast_node_t *ann)
{
    return macro_ast_expr_type_ok(tc, ann) ||
           macro_ast_structdecl_type_ok(tc, ann);
}

/* Validate a PROCEDURAL macro's signature (S3): the return type must be
 * exactly `ast.Expr` or `ast.Stmt`, optionally fallible with `! MacroError`
 * (macro hardening MHF-S1, DEC-MHF-5); every parameter must be exactly
 * `ast.Expr` or `ast.StructDecl` (never `Stmt` — see macro_ast_expr_type_ok's
 * doc; the `StructDecl` admission is macro hardening MHF-S2, DEC-MHF-1). @p at
 * is the invocation, not the declaration (macro_task_shape's doc explains
 * why). */
static bool
macro_procedural_shape_ok(tc_t *tc, const velo_ast_node_t *at,
                          const velo_ast_node_t *macro_task)
{
    if (!macro_ast_result_type_ok(tc, macro_task->a)) {
        const velo_ast_node_t *ann = macro_task->a;
        const velo_ast_node_t *ok = macro_ast_result_ok_type(ann);
        if (ann != NULL && ann->kind == VELO_AST_ERRUNION_TYPE &&
            (macro_ast_sum_name_ok(tc, ok, "Expr", 4) ||
             macro_ast_sum_name_ok(tc, ok, "Stmt", 4))) {
            /* Right ok-type, wrong (or missing/duplicate) error type: name
             * the real mistake rather than the generic shape mismatch
             * below (DEC-MHF-5: "a macro may fail only with 'MacroError'",
             * refused BY NAME rather than silently accepted). */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "macro '%.*s': a macro may fail only with 'MacroError' "
                    "from the 'ast' module (docs/macro-hardening-design.md "
                    "DEC-MHF-5)",
                    (int)macro_task->text_len, macro_task->text);
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "macro '%.*s': a procedural macro's return type must be "
                "exactly 'Expr' or 'Stmt' (optionally fallible with "
                "'! MacroError') from the 'ast' module (macro system S3)",
                (int)macro_task->text_len, macro_task->text);
        return false;
    }
    for (size_t i = 0; i < macro_task->items.count; i++) {
        const velo_ast_node_t *p = macro_task->items.items[i];
        if (!macro_ast_procedural_param_type_ok(tc, p->a)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "macro '%.*s': parameter '%.*s' must be exactly 'Expr' "
                    "or 'StructDecl' from the 'ast' module (macro system S3; "
                    "macro hardening MHF-S2; an invocation argument is "
                    "always an expression, so 'Stmt' and a narrower curated "
                    "type are not supported as a parameter)",
                    (int)macro_task->text_len, macro_task->text,
                    (int)p->text_len, p->text);
            return false;
        }
    }
    return true;
}

/* Validate macro_task's body/signature and classify its tier (DEC-MACRO-3):
 * exactly `return @quote…` is S2's TEMPLATE tier; anything else is S3's
 * PROCEDURAL tier, accepted only when every parameter and the return type
 * are `ast.Expr`/`ast.Stmt` (macro_procedural_shape_ok). @p at is where a
 * diagnostic about the shape should point (the invocation, not the macro's
 * own declaration — a user calling a malformed macro should not have to go
 * read its source to learn that). */
static bool
macro_task_shape(tc_t *tc, const velo_ast_node_t *at,
                 const velo_ast_node_t *macro_task, macro_shape_t *out)
{
    if (macro_task->b != NULL && macro_task->b->items.count == 1 &&
        macro_task->b->items.items[0]->kind == VELO_AST_RETURN &&
        macro_task->b->items.items[0]->a != NULL &&
        macro_task->b->items.items[0]->a->kind == VELO_AST_META_QUOTE) {
        const velo_ast_node_t *quote = macro_task->b->items.items[0]->a;
        /* An ITEM macro's decl-shaped quote (parse_meta_quote_block, S4):
         * `quote->a` holds the quoted TASK_DECL, `quote->b` is NULL — the
         * opposite of the ordinary statement-quote shape below. Told apart
         * structurally via macro_quote_is_decl (no new node field — see the
         * parser's own doc), the ONE test this and synthesize_item_macros
         * must agree on. */
        out->is_item = macro_quote_is_decl(quote);
        out->is_expr = !quote->flag;
        out->is_procedural = false;
        out->quote = quote;
        return true;
    }
    if (!macro_procedural_shape_ok(tc, at, macro_task)) {
        return false;
    }
    out->is_procedural = true;
    out->is_item = false;
    out->quote = NULL;
    /* Read through macro_ast_result_ok_type: for a fallible `-> Expr !
     * MacroError` return, macro_task->a is the VELO_AST_ERRUNION_TYPE node
     * itself, whose own text/text_len are unset — comparing THAT against
     * "Expr" always fails, silently misclassifying every fallible Expr
     * macro as Stmt-shaped (MHF-S1 fixed this; see the helper's doc). */
    const velo_ast_node_t *ok = macro_ast_result_ok_type(macro_task->a);
    out->is_expr =
        ok != NULL && ok->text_len == 4 && memcmp(ok->text, "Expr", 4) == 0;
    return true;
}

/* THE ONE BINDING RULE FOR EVERY MACRO INVOCATION (docs/macros-design.md
 * DEC-MACRO-11): bind @p argv's arguments — an expression/statement macro's own
 * CALL arguments (@p first_param 0), or an item macro's `[...]` BRACKET
 * arguments past the decorated-declaration slot
 * (@p first_param 1) — against @p macro_task's parameters with
 * velo_ast_bind_call, the SAME function check_task_sig_call (and the VM
 * compiler, and the codegen gate) use for an ordinary call. A macro's
 * parameter list IS an ordinary task parameter list, so positional binding,
 * keyword binding, defaults, keyword-only parameters and a trailing `*rest`
 * variadic all come from that one rule rather than a second opinion here,
 * and every arity/keyword diagnostic is the one an ordinary call gives,
 * prefixed with @p what and the macro's own name.
 *
 * Two things are this function's own, because velo_ast_bind_call cannot know
 * them: a `**kwargs` parameter is refused BY NAME (a macro argument is a
 * piece of SYNTAX, and there is no curated `Dict[str, Expr]` reflection —
 * DEC-MACRO-11 rejects it explicitly rather than leaving it to bind and then
 * reflect as nothing), and the VELO_AST_BIND_MAX ceiling is passed as
 * @c max_args so the bound result always fits the fixed-size `args[]` array
 * both expanders build (VELO_LANG_MACRO_MAX_BINDERS, larger, still bounds
 * the decorated-declaration slot on top of it).
 *
 * Returns false with tc_fail already called; on success @p res holds each
 * ordinary parameter's bound argument node (a supplied one, or the
 * parameter's own default — see macro_syntax_default_param) and every
 * surplus positional in `extra_pos` for a `*rest` parameter. */
bool
macro_bind_args(tc_t *tc, const velo_ast_node_t *argv,
                const velo_ast_node_t *macro_task, size_t first_param,
                const char *what, velo_bind_result_t *res)
{
    for (size_t k = first_param; k < macro_task->items.count; k++) {
        if (macro_task->items.items[k]->aux == VELO_AST_PARAM_KWARGS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, argv,
                    "%s '%.*s': a '**kwargs' parameter takes no macro "
                    "argument form — a macro argument is a piece of syntax, "
                    "and there is no keyword-dictionary reflection "
                    "(docs/macros-design.md DEC-MACRO-11)",
                    what, (int)macro_task->text_len, macro_task->text);
            return false;
        }
    }
    char errbuf[128];
    const velo_ast_node_t *site = argv;
    if (velo_ast_bind_call(argv, macro_task, first_param, VELO_AST_BIND_MAX,
                           res, errbuf, sizeof errbuf, &site) < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, site, "%s '%.*s': %s", what,
                (int)macro_task->text_len, macro_task->text, errbuf);
        return false;
    }
    return true;
}

typedef struct {
    size_t bytes;
    size_t cap; /* stop counting past this (0: no cap) */
} clone_size_t;

static velo_ast_visit_t
clone_size_visit(const velo_ast_node_t *node, void *ctx)
{
    clone_size_t *c = (clone_size_t *)ctx;
    c->bytes += sizeof(velo_ast_node_t);
    return c->cap != 0 && c->bytes > c->cap ? VELO_AST_VISIT_STOP
                                            : VELO_AST_VISIT_DESCEND;
}

/* Holds a clone of @p src to the macro memory budget (tc->macro_output_bytes,
 * the figure a procedural macro's reified output is held to) BEFORE it is
 * made. False when the clone would pass what is left of it; @p limit_out is
 * then the figure. No limit (trusted) never refuses. */
static bool
charge_clone(tc_t *tc, const velo_ast_node_t *src, int64_t *limit_out)
{
    int64_t limit = velo_lang_macro_memory_limit();
    clone_size_t c = {0, 0};
    *limit_out = limit;
    if (limit <= 0) {
        return true;
    }
    c.cap = tc->macro_output_bytes < (size_t)limit
                ? (size_t)limit - tc->macro_output_bytes
                : 1;
    (void)velo_ast_visit_ex(src,
                            VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS,
                            clone_size_visit, &c);
    if (c.bytes > c.cap) {
        return false;
    }
    tc->macro_output_bytes += c.bytes;
    return true;
}

/* A template expansion clones its quotation once per invocation and each
 * argument once per use, so its output is not bounded by the source's size:
 * each clone is charged. A refusal is a compile error naming the budget. */
bool
macro_charge_clone(tc_t *tc, const velo_ast_node_t *at,
                   const velo_ast_node_t *src)
{
    int64_t limit;
    if (charge_clone(tc, src, &limit)) {
        return true;
    }
    char size[32];
    velo_lang_size_text(limit, size, sizeof size);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "template macro expansion exceeded its %s memory budget: "
            "the clones of its quotation and of each argument use pass "
            "what is left of the macro output budget, which is per "
            "compile and counts every macro's output "
            "(--macro-memory-mb or --profile=default raises it)",
            size);
    return false;
}

/* A reference to a const is replaced by a clone of its value, so a const
 * whose value is a large expression costs that much per reference: each
 * clone is charged to the same per-compile budget. */
bool
macro_charge_const_clone(tc_t *tc, const velo_ast_node_t *at,
                         const velo_ast_node_t *value)
{
    int64_t limit;
    if (charge_clone(tc, value, &limit)) {
        return true;
    }
    char size[32];
    velo_lang_size_text(limit, size, sizeof size);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "constant references exceeded the %s memory budget: each "
            "reference clones the constant's value, and those clones pass "
            "what is left of the per-compile budget, which counts every "
            "macro's output too (--macro-memory-mb or --profile=default "
            "raises it)",
            size);
    return false;
}

/* An omitted argument re-checks the callee's default expression at every
 * call site (a task's, a method's), and an omitted trailing struct field is
 * compiled from its default at every construction; each costs the default's
 * size again. Each use is charged to the same per-compile budget, before it
 * runs. */
bool
macro_charge_default_check(tc_t *tc, const velo_ast_node_t *at,
                           const velo_ast_node_t *value)
{
    int64_t limit;
    if (charge_clone(tc, value, &limit)) {
        return true;
    }
    char size[32];
    velo_lang_size_text(limit, size, sizeof size);
    tc_fail(
        tc, VELO_ERROR_LANG_TYPE, at,
        "default arguments exceeded the %s memory budget: each call or "
        "construction that omits an argument or field pays for the default "
        "again, and those costs pass what is left of the per-compile "
        "budget, which counts every macro's output too (--macro-memory-mb or "
        "--profile=default raises it)",
        size);
    return false;
}

/* A copy of @p src made once per use site (a refinement predicate spliced
 * into each `case` arm that names its type, a parameter default copied into
 * each self tail call) costs its size every time: each is charged to the
 * same per-compile budget, before it is made. @p what names the copy in the
 * diagnostic. */
bool
macro_charge_copy(tc_t *tc, const velo_ast_node_t *at,
                  const velo_ast_node_t *src, const char *what)
{
    int64_t limit;
    if (charge_clone(tc, src, &limit)) {
        return true;
    }
    char size[32];
    velo_lang_size_text(limit, size, sizeof size);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "%s exceeded the %s memory budget: each use makes a copy, and "
            "the copies pass what is left of the per-compile budget, which "
            "counts every macro's output too (--macro-memory-mb or "
            "--profile=default raises it)",
            what, size);
    return false;
}

/* Replace @p node's WHOLE content with a fresh clone of @p src — the
 * fold_const_ref pattern (this file): @p node's own address is what the
 * parent points at, so mutating `*node` in place (rather than repointing a
 * parent field, which no generic walker here can name) is what lets the
 * clone take its place with no pointer anywhere to update. @p node must have
 * no `a`/`b`/`c` children (true of IDENT and of a META wrapping only
 * `items` — the two kinds this is ever called on); its own `items` (if any)
 * are freed first. */
static bool
macro_splice_replace(tc_t *tc, velo_ast_node_t *node,
                     const velo_ast_node_t *src)
{
    if (!macro_charge_clone(tc, node, src)) {
        return false;
    }
    velo_ast_node_t *repl = velo_ast_clone(src);
    if (repl == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    for (size_t i = 0; i < node->items.count; i++) {
        velo_ast_free(node->items.items[i]);
    }
    free((void *)node->items.items);
    node->items = (velo_ast_list_t){0};
    *node = *repl;
    free(repl); /* the shell only — its content is now node's */
    return true;
}

/* Unwrap every `@capture(name)` in @p node's subtree (a fresh, not-yet-linked
 * clone — see macro_expand) into a plain IDENT `name`, recording each name
 * into @p captured so the rename pass below leaves it alone. DEC-MACRO-5's
 * escape hatch: "neither renamed nor hole-filled … resolves where it is
 * spliced" — which ordinary scope resolution already does once this is a
 * bare IDENT sitting in the spliced code. */
typedef struct {
    tc_t *tc;
    macro_name_set_t *captured;
    bool ok;
} capture_unwrap_t;

static velo_ast_visit_t
macro_capture_unwrap_visit(velo_ast_node_t **slot, void *ctx)
{
    capture_unwrap_t *w = ctx;
    velo_ast_node_t *node = *slot;
    if (node->kind != VELO_AST_META || node->text_len != 7 ||
        memcmp(node->text, "capture", 7) != 0) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (node->items.count != 1 ||
        node->items.items[0]->kind != VELO_AST_IDENT) {
        tc_fail(w->tc, VELO_ERROR_LANG_TYPE, node,
                "'@capture' takes exactly one bare identifier naming the "
                "binding to leave unrenamed");
        w->ok = false;
        return VELO_AST_VISIT_STOP;
    }
    velo_ast_node_t *arg = node->items.items[0];
    free((void *)node->items.items);
    node->items = (velo_ast_list_t){0};
    if (!macro_name_set_add(w->captured, arg->text, arg->text_len)) {
        velo_ast_free(arg);
        tc_fail(w->tc, VELO_ERROR_LANG_TYPE, node,
                "too many distinct '@capture'd names in one macro "
                "expansion (max %d)",
                VELO_LANG_MACRO_MAX_BINDERS);
        w->ok = false;
        return VELO_AST_VISIT_STOP;
    }
    *node = *arg;
    free(arg); /* node IS now the plain IDENT; no children to walk */
    return VELO_AST_VISIT_SKIP;
}

static bool
macro_capture_unwrap(tc_t *tc, velo_ast_node_t *node,
                     macro_name_set_t *captured)
{
    capture_unwrap_t w = {tc, captured, true};
    if (velo_ast_visit_slots(&node, macro_capture_unwrap_visit, &w)) {
        w.ok = false;
    }
    return w.ok;
}

/* True when @p node binds (@p name, @p len) as one of its OWN parameters: a
 * VELO_AST_PARAM child in `items`. Only two kinds carry PARAM children -- a
 * TASK_DECL (a task, a struct method) and a LAMBDA -- and each scopes its
 * parameters over its whole subtree as far as a macro walk is concerned: a
 * lambda has no default values, and a declaration's defaults are evaluated
 * at module scope, where no template local is ever visible.
 *
 * THE one parameter-binding predicate every scope-aware macro walk reads:
 * macro_param_scope_binds (the chain below, read by
 * macro_check_free_refs_in, macro_check_free_refs_decl_in,
 * macro_hole_fill_in and macro_splice_captured_ident),
 * macro_rename_occurrences (which stops at such a node) and
 * macro_item_binder_is_outer_name (the clone's own parameters). */
bool
macro_node_binds_param(const velo_ast_node_t *node, const char *name,
                       uint32_t len)
{
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *p = node->items.items[i];
        if (p->kind == VELO_AST_PARAM && p->text_len == len &&
            p->text != NULL && memcmp(p->text, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* One link of the parameter scope chain a scope-aware macro walk carries:
 * one enclosing declaration or lambda that has PARAM
 * children. */
typedef struct macro_param_scope {
    const velo_ast_node_t *owner;
    const struct macro_param_scope *outer;
} macro_param_scope_t;

/* The scope in effect INSIDE @p node: @p here (filled in as a new link onto
 * @p outer) when @p node has PARAM children, else @p outer unchanged. */
static const macro_param_scope_t *
macro_param_scope_enter(const velo_ast_node_t *node,
                        const macro_param_scope_t *outer,
                        macro_param_scope_t *here)
{
    for (size_t i = 0; i < node->items.count; i++) {
        if (node->items.items[i]->kind == VELO_AST_PARAM) {
            *here = (macro_param_scope_t){node, outer};
            return here;
        }
    }
    return outer;
}

/* The scope links an iterative scope-aware walk allocates (each walked node
 * carries its scope as the velo_ast_walk tag, so a link must outlive the
 * callback that made it); freed together when the walk ends. */
typedef struct {
    macro_param_scope_t **links;
    size_t n;
    size_t cap;
    bool oom;
} macro_scope_pool_t;

/* macro_param_scope_enter for an iterative walk: the new link, if @p node
 * opens one, lives in @p pool. */
static const macro_param_scope_t *
macro_scope_pool_enter(macro_scope_pool_t *pool, const velo_ast_node_t *node,
                       const macro_param_scope_t *outer)
{
    macro_param_scope_t here;
    if (macro_param_scope_enter(node, outer, &here) == outer) {
        return outer;
    }
    if (pool->n == pool->cap) {
        size_t ncap = pool->cap == 0 ? 8 : pool->cap * 2;
        macro_param_scope_t **grown = (macro_param_scope_t **)realloc(
            (void *)pool->links, ncap * sizeof *grown);
        if (grown == NULL) {
            pool->oom = true;
            return outer;
        }
        pool->links = grown;
        pool->cap = ncap;
    }
    macro_param_scope_t *link = malloc(sizeof *link);
    if (link == NULL) {
        pool->oom = true;
        return outer;
    }
    *link = here;
    pool->links[pool->n++] = link;
    return link;
}

static void
macro_scope_pool_fini(macro_scope_pool_t *pool)
{
    for (size_t i = 0; i < pool->n; i++) {
        free(pool->links[i]);
    }
    free((void *)pool->links);
}

/* True when @p name is bound as a PARAMETER by @p scope or any enclosing link:
 * a parameter is a genuine local binding that shadows every
 * top-level name, visible or not -- and every macro parameter (a hole) and
 * every call-site local too. */
static bool
macro_param_scope_binds(const macro_param_scope_t *scope, const char *name,
                        uint32_t len)
{
    for (; scope != NULL; scope = scope->outer) {
        if (macro_node_binds_param(scope->owner, name, len)) {
            return true;
        }
    }
    return false;
}

/* Collect every name @p node's subtree BINDS — the shapes
 * velo_ast_subtree_writes_name (ast.c) tests one at a time, gathered here
 * instead — into @p out. The macro expander renames whichever of these are
 * neither a hole (a macro parameter) nor `@capture`d; see macro_expand.
 *
 * Returns false only when @p out is already full
 * (VELO_LANG_MACRO_MAX_BINDERS distinct names) — refused LOUDLY by the
 * caller, the same posture macro_capture_unwrap already takes on its own
 * overflow, and for the identical reason: a name past the cap silently
 * skipping its rename is not a degraded answer, it is the exact silent
 * hygiene hole (a template binder colliding with a call-site local of the
 * same name) DEC-MACRO-5 exists to prevent. */
static velo_ast_visit_t
macro_collect_binders_visit(const velo_ast_node_t *node, void *ctx)
{
    macro_name_set_t *out = ctx;
    bool ok = true;
    switch (node->kind) {
    case VELO_AST_FOR:
        for (size_t i = 0; ok && i < node->items.count; i++) {
            const velo_ast_node_t *ex = node->items.items[i];
            if (ex->kind == VELO_AST_IDENT) {
                ok = macro_name_set_add(out, ex->text, ex->text_len);
            }
        }
        if (ok) {
            ok = macro_name_set_add(out, node->text, node->text_len);
        }
        if (ok && node->is_parallel && node->result_name != NULL) {
            ok = macro_name_set_add(out, node->result_name,
                                    node->result_name_len);
        }
        break;
    case VELO_AST_LET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_META_FOR: /* `@for f in @fields(T)`: substitutes by the
                             * IDENT spelling of `f`, so it must be renamed
                             * with its body's reads */
        ok = macro_name_set_add(out, node->text, node->text_len);
        break;
    case VELO_AST_ASSIGN:
        if (node->a != NULL && node->a->kind == VELO_AST_IDENT) {
            ok = macro_name_set_add(out, node->a->text, node->a->text_len);
        }
        break;
    case VELO_AST_PATTERN:
        if (node->aux == VELO_AST_PAT_CAPTURE ||
            node->aux == VELO_AST_PAT_REFINE) {
            ok = macro_name_set_add(out, node->text, node->text_len);
        }
        break;
    default:
        break;
    }
    return ok ? VELO_AST_VISIT_DESCEND : VELO_AST_VISIT_STOP;
}

bool
macro_collect_binders(const velo_ast_node_t *node, macro_name_set_t *out)
{
    return !velo_ast_visit(node, macro_collect_binders_visit, out);
}

/* Rename every occurrence of (old_name,old_len) that sits in a BINDER slot —
 * an IDENT reference, or one of the declaration-site `text` fields
 * macro_collect_binders reads — to (new_name,new_len). Purely textual, like
 * `@for`'s subst_loop_var (typecheck.c) — safe here because the binder set
 * comes from THIS template alone (macro_collect_binders), never from a
 * caller's code, which is only spliced in afterward (hole-fill runs after
 * every rename — DEC-MACRO-5's ordering rule).
 *
 * SCOPE-AWARE at the one binder it does not rename: a PARAMETER.
 * Every other binder site of the name (LET, ASSIGN target, FOR var and its
 * extra targets, COMPREHENSION var, select CASE, match CAPTURE/REFINE, the
 * `@for` META_FOR variable) is
 * renamed together with every use, so a binder of the name that shadows
 * another one (a `for x` over an outer `x`, a comprehension var whose
 * ITERABLE reads the outer `x`) still resolves exactly as before -- uniform
 * renaming preserves scoping. A PARAMETER is never renamed (a lambda's or a
 * method's own; see macro_collect_binders), so a node whose own parameter
 * rebinds the name (macro_node_binds_param: a LAMBDA, a TASK_DECL) ends the
 * walk: inside it, the name means that parameter, not the renamed local.
 * Renaming the lambda body's reads anyway made `lambda x: x * 2` read the
 * OUTER renamed `x` -- a silent wrong answer on both backends. The
 * remaining name-bearing `text` slots are not value binders at all: a
 * `with Domain() as d` name (and a `spawn … inside d` use) is a separate
 * namespace an IDENT never reads, a loop label is read only by
 * `break`/`continue`, and a KWARG/ATTR/FIELD name is a member name. A
 * Domain's name is the exception that needs the rename too: the receiver of a
 * `d.cancel()` statement is an IDENT and is renamed with a template local
 * named `d`, so the Domain's `as` name and the `spawn ... inside d` uses are
 * renamed with it (uniform renaming keeps the checker's own reading of
 * `d.cancel()`: the Domain, a local bound in its block, or an ambiguity it
 * refuses). */
typedef struct {
    const char *old_name;
    uint32_t old_len;
    const char *new_name;
    uint32_t new_len;
} macro_rename_t;

static velo_ast_visit_t
macro_rename_visit(velo_ast_node_t **slot, void *ctx)
{
    const macro_rename_t *r = ctx;
    velo_ast_node_t *node = *slot;
    const char *old_name = r->old_name;
    uint32_t old_len = r->old_len;
    const char *new_name = r->new_name;
    uint32_t new_len = r->new_len;
    if (macro_node_binds_param(node, old_name, old_len)) {
        return VELO_AST_VISIT_SKIP;
    }
    switch (node->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_LET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_META_FOR: /* see macro_collect_binders */
    case VELO_AST_FOR:      /* the loop variable lives in `text` too (review-
                             * caught: missing here, macro_collect_binders'
                             * OWN switch already reads it — a template `for`
                             * loop's binder got renamed at every USE, never at
                             * its BINDING site, an "unbound name" on the
                             * renamed one. A multi-target `for a, b in …`'s
                             * extra names are plain IDENTs in `items`, already
                             * covered by the walk). */
        if (node->text_len == old_len && node->text != NULL &&
            !velo_ast_callee_is_pinned_builtin(node) &&
            memcmp(node->text, old_name, old_len) == 0) {
            node->text = new_name;
            node->text_len = new_len;
        }
        /* a `parallel for` binds its result name as well */
        if (node->kind == VELO_AST_FOR && node->is_parallel &&
            node->result_name != NULL && node->result_name_len == old_len &&
            memcmp(node->result_name, old_name, old_len) == 0) {
            node->result_name = new_name;
            node->result_name_len = new_len;
        }
        break;
    case VELO_AST_WITH:  /* `with Domain() as d`: the Domain's name */
    case VELO_AST_SPAWN: /* `spawn ... inside d` */
        if (node->text_len == old_len && node->text != NULL &&
            memcmp(node->text, old_name, old_len) == 0) {
            node->text = new_name;
            node->text_len = new_len;
        }
        break;
    case VELO_AST_PATTERN:
        if ((node->aux == VELO_AST_PAT_CAPTURE ||
             node->aux == VELO_AST_PAT_REFINE) &&
            node->text_len == old_len && node->text != NULL &&
            memcmp(node->text, old_name, old_len) == 0) {
            node->text = new_name;
            node->text_len = new_len;
        }
        break;
    default:
        break;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
macro_rename_occurrences(velo_ast_node_t *node, const char *old_name,
                         uint32_t old_len, const char *new_name,
                         uint32_t new_len)
{
    macro_rename_t r = {old_name, old_len, new_name, new_len};
    (void)velo_ast_visit_slots(&node, macro_rename_visit, &r);
}

/* DEC-MACRO-5's free-reference hygiene, by DETECTION: a bare IDENT in the
 * (already renamed, not yet hole-filled) template that is neither a hole nor
 * one of this expansion's freshly renamed locals (its text would carry the
 * `___X___` joint by now — unforgeable, so a plain textual check suffices) is
 * a FREE reference, checked two ways —
 *
 *   (1) would-be CAPTURE: a local of the same name is already in scope at the
 *       invocation site (sym_find), so an ordinary splice would silently
 *       rebind the macro's intended reference to the caller's local instead.
 *   (2) not visible at DEFINITION: the name resolves to a top-level
 *       declaration that is not visible from the macro's OWN module — the
 *       "an import is missing there" case.
 *
 * Either is a named, actionable compile error — never a silent mis-
 * resolution. A name resolving to NO top-level declaration at all is left
 * alone: that is an ordinary typo, reported as "unbound name" once the
 * expansion is spliced and re-checked the normal way.
 *
 * A template LAMBDA's own parameter is never renamed (macro_collect_binders
 * does not collect parameters), so the walk carries the parameter scope
 * chain (the template-tier twin): an IDENT such a
 * parameter binds is a local, not a free reference. */
typedef struct {
    tc_t *tc;
    const velo_ast_node_t *macro_task;
    const velo_ast_node_t *call;
    const macro_name_set_t *captured; /* `@capture`d: the caller's names */
    macro_scope_pool_t pool;
    bool ok;
} free_refs_walk_t;

static void
macro_check_free_refs_node(velo_ast_walk_t *walk, const velo_ast_node_t *node,
                           uintptr_t tag, void *ctx)
{
    free_refs_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *macro_task = w->macro_task;
    const velo_ast_node_t *call = w->call;
    const macro_param_scope_t *scope = macro_scope_pool_enter(
        &w->pool, node, (const macro_param_scope_t *)tag);
    if (node->kind == VELO_AST_IDENT && node->text != NULL &&
        !velo_ast_callee_is_pinned_builtin(node) &&
        macro_param_index(macro_task, node->text, node->text_len) < 0 &&
        !velo_mangle_contains_sep(node->text, node->text_len) &&
        !macro_param_scope_binds(scope, node->text, node->text_len)) {
        if (sym_find(tc, node->text, node->text_len) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' references '%.*s', which is shadowed by a "
                    "local of the same name where it is called — use "
                    "'@capture(%.*s)' in the macro's template if it means to "
                    "reach that binding",
                    (int)macro_task->text_len, macro_task->text,
                    (int)node->text_len, node->text, (int)node->text_len,
                    node->text);
            w->ok = false;
            velo_ast_walk_stop(walk);
            return;
        }
        const velo_ast_node_t *d =
            find_top_decl(tc, node->text, node->text_len);
        if (d != NULL &&
            !velo_ast_visible_from(tc->program, macro_task->mod_id, d)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' references '%.*s', which is not visible "
                    "from the macro's own module — an import may be missing "
                    "there",
                    (int)macro_task->text_len, macro_task->text,
                    (int)node->text_len, node->text);
            w->ok = false;
            velo_ast_walk_stop(walk);
            return;
        }
        if (macro_ref_is_foreign_module_name(tc, macro_task, node) &&
            !macro_name_set_contains(w->captured, node->text, node->text_len)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    MACRO_MODULE_NAME_MSG ": write '@capture(__name__)' in "
                                          "the template to mean the caller's",
                    (int)macro_task->text_len, macro_task->text);
            w->ok = false;
            velo_ast_walk_stop(walk);
            return;
        }
    }
    velo_ast_walk_push_children(walk, node, (uintptr_t)scope);
}

static bool
macro_check_free_refs_in(tc_t *tc, const velo_ast_node_t *node,
                         const velo_ast_node_t *macro_task,
                         const velo_ast_node_t *call,
                         const macro_name_set_t *captured,
                         const macro_param_scope_t *outer)
{
    free_refs_walk_t w = {.tc = tc,
                          .macro_task = macro_task,
                          .call = call,
                          .captured = captured,
                          .ok = true};
    if (velo_ast_walk(node, (uintptr_t)outer, macro_check_free_refs_node, &w) ||
        w.pool.oom) {
        w.ok = false;
    }
    macro_scope_pool_fini(&w.pool);
    return w.ok;
}

/* Entry point of macro_check_free_refs_in: an empty parameter scope. */
static bool
macro_check_free_refs(tc_t *tc, const velo_ast_node_t *node,
                      const velo_ast_node_t *macro_task,
                      const velo_ast_node_t *call,
                      const macro_name_set_t *captured)
{
    return macro_check_free_refs_in(tc, node, macro_task, call, captured, NULL);
}

/* Set @p node's (and its whole subtree's) `mod_id` to @p mod_id — an ITEM
 * macro's synthesized method (macro system S4, docs/macros-design.md
 * DEC-MACRO-6) belongs to the STRUCT'S module (the same "synthesized code
 * belongs to the module it is synthesized INTO" rule derive_node follows,
 * this file's earlier synthesis-primitives comment), not the macro's own
 * defining module — self/field/type resolution and the mangler's per-module
 * naming must see it as an ordinary member of the struct's module. The
 * REIFIED/CLONED result here is spliced straight into the real program. */
static velo_ast_visit_t
set_mod_id_visit(velo_ast_node_t **slot, void *ctx)
{
    (*slot)->mod_id = *(const uint16_t *)ctx;
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
literal_bytes_visit(const velo_ast_node_t *node, void *ctx)
{
    if ((node->kind == VELO_AST_STRING || node->kind == VELO_AST_BYTES) &&
        node->text != NULL) {
        *(uint64_t *)ctx += node->text_len;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The step budget of one macro run over its input, @p input plus @p more
 * (NULL-able): the invocation, or the declaration an item macro decorates
 * and its bracket arguments. VELO_CONFIG_MACRO_FUEL plus
 * VELO_CONFIG_MACRO_FUEL_PER_BYTE per byte of their string and bytes
 * literals, saturating at INT64_MAX. */
int64_t
macro_fuel_for(const velo_ast_node_t *input, const velo_ast_node_t *more)
{
    uint64_t bytes = 0;
    (void)velo_ast_visit(input, literal_bytes_visit, &bytes);
    if (more != NULL) {
        (void)velo_ast_visit(more, literal_bytes_visit, &bytes);
    }
    const uint64_t base = (uint64_t)VELO_CONFIG_MACRO_FUEL;
    const uint64_t per = (uint64_t)VELO_CONFIG_MACRO_FUEL_PER_BYTE;
    if (per != 0 && bytes > ((uint64_t)INT64_MAX - base) / per) {
        return INT64_MAX;
    }
    return (int64_t)(base + bytes * per);
}

void
macro_reify_limit(tc_t *tc, velo_astvalue_ctx_t *actx)
{
    int64_t limit = velo_lang_macro_memory_limit();
    if (limit <= 0) {
        actx->reify_limit = 0;
        return;
    }
    size_t used = tc->macro_output_bytes;
    actx->reify_limit = used < (size_t)limit ? (size_t)limit - used : 1;
}

void
item_macro_set_mod_ids(velo_ast_node_t *node, uint16_t mod_id)
{
    (void)velo_ast_visit_slots_ex(
        &node, VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS,
        set_mod_id_visit, &mod_id);
}

/* DEC-MACRO-5's free-reference hygiene for an ITEM macro's OUTPUT (macro
 * system S4) — narrowed to fit how S4's injected code actually resolves,
 * which is NOT how S2/S3's splices do:
 *
 * - There is no "would-be CAPTURE" half here (contrast macro_check_free_
 *   refs/_reified): an item macro expands in the pre-Pass-1 synthesis band,
 *   before ANY task body is being checked, so there is no enclosing lexical
 *   scope (no `sym_find` result could ever mean anything) for a splice to
 *   capture — a synthesized method gets its OWN fresh scope wherever it
 *   lands, unlike a spliced statement/expression sharing an existing
 *   block's scope.
 * - The visibility half checks against @p mod_id — the DECORATED STRUCT's
 *   module (its final, post-injection home), NOT the macro's own defining
 *   module, unlike macro_check_free_refs/_reified. This is deliberate, and
 *   the opposite of those two: an item macro's output is re-homed onto the
 *   struct's module (item_macro_set_mod_ids, "synthesized code belongs to
 *   the module it is synthesized INTO" — derive_node's own rule), because
 *   the common case needs it (a synthesized method's `self` parameter names
 *   the DECORATED struct's own type, which is defined in the STRUCT's
 *   module, not necessarily imported by the macro's own file). Checking
 *   against the macro's module here (as S2/S3 do) would pass a reference
 *   the REAL Pass-2 check then rejects once re-homed — review-caught: the
 *   check said "visible" while the compile that followed said "not
 *   imported," for the exact same name. Checking against the struct's
 *   module instead gives the SAME verdict the later real check would reach,
 *   just earlier and tagged with the macro's own name.
 * - Nor is there a hole/argument-echo exemption (contrast macro_check_free_
 *   refs_reified's `arg_idents`): S4's invocation surface takes no
 *   arguments, so every free IDENT here is either a builtin,
 *   `self`/a parameter of the synthesized method or of a lambda in it (gitea
 *   a parameter CAN share its spelling with a top-level declaration
 *   invisible from the struct's module, so the walk carries a parameter
 *   scope chain and skips a name a parameter binds), or a genuine reference the
 * struct's own module must be able to see. */
typedef struct {
    tc_t *tc;
    const velo_ast_node_t *macro_task;
    uint16_t mod_id;
    macro_scope_pool_t pool;
    bool ok;
} free_refs_decl_walk_t;

static void
macro_check_free_refs_decl_node(velo_ast_walk_t *walk,
                                const velo_ast_node_t *node, uintptr_t tag,
                                void *ctx)
{
    free_refs_decl_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *macro_task = w->macro_task;
    /* a node with PARAM children (the decl itself, a lambda)
     * scopes those names over its whole subtree. Locals (let/for/match/
     * comprehension binders) need no entry: the hygiene renamer already
     * renamed every invisible one to an unforgeable joint spelling. */
    const macro_param_scope_t *scope = macro_scope_pool_enter(
        &w->pool, node, (const macro_param_scope_t *)tag);
    if (node->kind == VELO_AST_IDENT && node->text != NULL &&
        !velo_ast_callee_is_pinned_builtin(node) &&
        !velo_mangle_contains_sep(node->text, node->text_len) &&
        !macro_param_scope_binds(scope, node->text, node->text_len)) {
        const velo_ast_node_t *d =
            find_top_decl(tc, node->text, node->text_len);
        if (d != NULL && !velo_ast_visible_from(tc->program, w->mod_id, d)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, macro_task,
                    "item macro '%.*s' produced a reference to '%.*s', "
                    "which is not visible from the decorated declaration's "
                    "module — an import may be missing there",
                    (int)macro_task->text_len, macro_task->text,
                    (int)node->text_len, node->text);
            w->ok = false;
            velo_ast_walk_stop(walk);
            return;
        }
    }
    velo_ast_walk_push_children(walk, node, (uintptr_t)scope);
}

static bool
macro_check_free_refs_decl_in(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *macro_task,
                              uint16_t mod_id, const macro_param_scope_t *outer)
{
    free_refs_decl_walk_t w = {
        .tc = tc, .macro_task = macro_task, .mod_id = mod_id, .ok = true};
    if (velo_ast_walk(node, (uintptr_t)outer, macro_check_free_refs_decl_node,
                      &w) ||
        w.pool.oom) {
        w.ok = false;
    }
    macro_scope_pool_fini(&w.pool);
    return w.ok;
}

bool
macro_check_free_refs_decl(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *macro_task, uint16_t mod_id)
{
    return macro_check_free_refs_decl_in(tc, node, macro_task, mod_id, NULL);
}

/* The first IDENT in invocation argument @p arg that reads a name FREE in
 * @p arg (not bound by a lambda inside @p arg itself — @p inner, the chain
 * of those, starts NULL) but bound by the template's own parameter chain
 * @p tmpl, or NULL. Such a read, spliced under that template lambda, would
 * resolve to the lambda's parameter instead of the caller's binding. A
 * comprehension var inside @p arg is deliberately not tracked: it is
 * FUNCTION-scoped, so once spliced under the lambda it really does rebind
 * the lambda's parameter -- refusing that read is right, not an
 * over-approximation. */
typedef struct {
    const macro_param_scope_t *tmpl;
    const velo_ast_node_t *hit;
    macro_scope_pool_t pool;
} splice_captured_walk_t;

static void
macro_splice_captured_node(velo_ast_walk_t *walk, const velo_ast_node_t *arg,
                           uintptr_t tag, void *ctx)
{
    splice_captured_walk_t *w = ctx;
    const macro_param_scope_t *scope =
        macro_scope_pool_enter(&w->pool, arg, (const macro_param_scope_t *)tag);
    if (arg->kind == VELO_AST_IDENT && arg->text != NULL &&
        !macro_param_scope_binds(scope, arg->text, arg->text_len) &&
        macro_param_scope_binds(w->tmpl, arg->text, arg->text_len)) {
        w->hit = arg;
        velo_ast_walk_stop(walk);
        return;
    }
    velo_ast_walk_push_children(walk, arg, (uintptr_t)scope);
}

static const velo_ast_node_t *
macro_splice_captured_ident(const velo_ast_node_t *arg,
                            const macro_param_scope_t *inner,
                            const macro_param_scope_t *tmpl)
{
    splice_captured_walk_t w = {.tmpl = tmpl};
    (void)velo_ast_walk(arg, (uintptr_t)inner, macro_splice_captured_node, &w);
    macro_scope_pool_fini(&w.pool);
    return w.hit;
}

/* Fill the hole @p node with a clone of @p arg (for an argument
 * macro_bind_repeated_args bound, an IDENT reading its local) — unless @p scope
 * (the template parameters enclosing the hole) binds a name @p arg reads, which
 * would silently CAPTURE the caller's reference: refused
 * loudly instead, the DEC-MACRO-5 posture for an unrenameable collision. */
static bool
macro_hole_fill_one(tc_t *tc, velo_ast_node_t *node,
                    const velo_ast_node_t *macro_task,
                    const velo_ast_node_t *arg,
                    const macro_param_scope_t *scope)
{
    const velo_ast_node_t *hit = macro_splice_captured_ident(arg, NULL, scope);
    if (hit != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "macro '%.*s' splices an argument that references '%.*s' "
                "inside a lambda whose own parameter '%.*s' would capture it "
                "— rename that parameter in the macro's template",
                (int)macro_task->text_len, macro_task->text, (int)hit->text_len,
                hit->text, (int)hit->text_len, hit->text);
        return false;
    }
    return macro_splice_replace(tc, node, arg);
}

/* Fill every HOLE in @p node's subtree: a bare reference to one of
 * macro_task's parameters, or an explicit `@splice(param)` wrapping one — the
 * only shape `@splice` may take in the template tier, since S2 has no
 * evaluator to compute anything else (S3's procedural tier is what
 * `@splice`-of-a-computed-expression needs). Runs AFTER renaming,
 * so a name that survives to here and matches a parameter is
 * a hole, never a template-local that happens to collide — UNLESS a
 * template LAMBDA's own parameter binds it there (the walk
 * carries the parameter scope chain, @p outer, and such a bare IDENT is the
 * lambda's parameter; an explicit `@splice(param)` still names the macro's
 * parameter). Every filled hole goes through macro_hole_fill_one. */
typedef struct {
    tc_t *tc;
    const velo_ast_node_t *macro_task;
    const velo_bind_result_t *bound;
    macro_scope_pool_t pool;
    bool ok;
} hole_fill_walk_t;

static void
macro_hole_fill_node(velo_ast_walk_t *walk, const velo_ast_node_t *cnode,
                     uintptr_t tag, void *ctx)
{
    hole_fill_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *macro_task = w->macro_task;
    /* The template is this walk's to rewrite: a hole is filled in place. */
    velo_ast_node_t *node = (velo_ast_node_t *)cnode;
    const macro_param_scope_t *scope = macro_scope_pool_enter(
        &w->pool, node, (const macro_param_scope_t *)tag);
    bool ok = true;
    if (node->kind == VELO_AST_IDENT) {
        int idx = macro_param_index(macro_task, node->text, node->text_len);
        if (idx >= 0 &&
            !macro_param_scope_binds(scope, node->text, node->text_len)) {
            ok = macro_hole_fill_one(tc, node, macro_task,
                                     w->bound->fixed[(size_t)idx], scope);
        }
    } else if (node->kind == VELO_AST_META && node->text_len == 6 &&
               memcmp(node->text, "splice", 6) == 0) {
        if (node->items.count != 1 ||
            node->items.items[0]->kind != VELO_AST_IDENT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'@splice' of a computed expression needs the procedural "
                    "macro tier (macro system S3, not implemented yet); "
                    "inside a template ('@quote') it may only wrap one of "
                    "the macro's own parameters by name");
            ok = false;
        } else {
            const velo_ast_node_t *pident = node->items.items[0];
            int idx =
                macro_param_index(macro_task, pident->text, pident->text_len);
            if (idx < 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'@splice(%.*s)': '%.*s' is not a parameter of macro "
                        "'%.*s'",
                        (int)pident->text_len, pident->text,
                        (int)pident->text_len, pident->text,
                        (int)macro_task->text_len, macro_task->text);
                ok = false;
            } else {
                ok = macro_hole_fill_one(tc, node, macro_task,
                                         w->bound->fixed[(size_t)idx], scope);
            }
        }
    } else {
        velo_ast_walk_push_children(walk, node, (uintptr_t)scope);
    }
    if (!ok) {
        w->ok = false;
        velo_ast_walk_stop(walk);
    }
}

static bool
macro_hole_fill_in(tc_t *tc, velo_ast_node_t *node,
                   const velo_ast_node_t *macro_task,
                   const velo_bind_result_t *bound,
                   const macro_param_scope_t *outer)
{
    hole_fill_walk_t w = {
        .tc = tc, .macro_task = macro_task, .bound = bound, .ok = true};
    if (velo_ast_walk(node, (uintptr_t)outer, macro_hole_fill_node, &w) ||
        w.pool.oom) {
        w.ok = false;
    }
    macro_scope_pool_fini(&w.pool);
    return w.ok;
}

/* Entry point of macro_hole_fill_in: an empty parameter scope. */
static bool
macro_hole_fill(tc_t *tc, velo_ast_node_t *node,
                const velo_ast_node_t *macro_task,
                const velo_bind_result_t *bound)
{
    return macro_hole_fill_in(tc, node, macro_task, bound, NULL);
}

/* Does any struct or enum the program holds declare method @p dunder? */
static bool
macro_program_declares_dunder(const tc_t *tc, const char *dunder)
{
    size_t len = strlen(dunder);
    const velo_ast_node_t *prog = tc->program;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d == NULL ||
            (d->kind != VELO_AST_STRUCT_DECL &&
             d->kind != VELO_AST_ENUM_DECL) ||
            d->b == NULL) {
            continue;
        }
        for (size_t j = 0; j < d->b->items.count; j++) {
            const velo_ast_node_t *m = d->b->items.items[j];
            if (m != NULL && m->kind == VELO_AST_TASK_DECL &&
                m->text_len == len && memcmp(m->text, dunder, len) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* @p n calls a builtin the native table rules pure. Arguments are unchecked
 * here, so a row that dispatches to a dunder counts only where no declaration
 * could be that user code; a name the user bound (tc_name_user_bound)
 * shadows it. */
static bool
macro_call_is_pure(tc_t *tc, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    const char *dunder = NULL;
    if (callee == NULL || callee->kind != VELO_AST_IDENT ||
        !velo_lang_native_is_pure(callee->text, callee->text_len, &dunder) ||
        tc_name_user_bound(tc, callee->text, callee->text_len)) {
        return false;
    }
    return dunder == NULL || !macro_program_declares_dunder(tc, dunder);
}

typedef struct {
    tc_t *tc;
    bool hit;
} arg_effect_walk_t;

/* An argument whose evaluation has an effect: one a template may not repeat.
 * The body of a lambda does not run where it is written, and a built-in `@`
 * form reads its argument's type, not its value. */
static void
macro_arg_effect_node(velo_ast_walk_t *walk, const velo_ast_node_t *n,
                      uintptr_t tag, void *ctx)
{
    (void)tag;
    arg_effect_walk_t *w = ctx;
    bool known_meta = n->kind == VELO_AST_META &&
                      velo_lang_meta_attr_known(n->text, n->text_len);
    if ((n->kind == VELO_AST_CALL && !macro_call_is_pure(w->tc, n)) ||
        n->kind == VELO_AST_AWAIT || n->kind == VELO_AST_SPAWN ||
        (n->kind == VELO_AST_META && !known_meta)) {
        w->hit = true; /* a macro invocation may expand to anything */
        velo_ast_walk_stop(walk);
        return;
    }
    if (n->kind == VELO_AST_LAMBDA || known_meta) {
        return;
    }
    velo_ast_walk_push_children(walk, n, 0);
}

static bool
macro_arg_has_effect(tc_t *tc, const velo_ast_node_t *arg)
{
    arg_effect_walk_t w = {.tc = tc};
    (void)velo_ast_walk(arg, 0, macro_arg_effect_node, &w);
    return w.hit;
}

/* How a template reads one parameter's hole. */
typedef struct {
    const char *name;
    uint32_t len;
    bool scan_only; /* count this subtree; no loop or target analysis */
    size_t uses;
    bool repeats;  /* a read sits where it can run more than once */
    bool assigned; /* the hole is an assignment's whole target */
    macro_scope_pool_t pool;
} hole_uses_walk_t;

typedef struct {
    const macro_name_set_t *captured;
    bool hit;
} captured_read_walk_t;

static size_t macro_hole_count(const velo_ast_node_t *node,
                               const macro_param_scope_t *scope,
                               const char *name, uint32_t len);

static bool
macro_hole_in_repeated_part(const velo_ast_node_t *n,
                            const macro_param_scope_t *scope, const char *name,
                            uint32_t len)
{
    switch (n->kind) {
    case VELO_AST_WHILE:
        return macro_hole_count(n->a, scope, name, len) +
                   macro_hole_count(n->b, scope, name, len) >
               0;
    case VELO_AST_FOR:
    case VELO_AST_META_FOR:
        return macro_hole_count(n->c, scope, name, len) > 0;
    case VELO_AST_LAMBDA:
    case VELO_AST_COMPREHENSION:
        return macro_hole_count(n, scope, name, len) > 0;
    default:
        return false;
    }
}

static bool
macro_ident_is(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text_len == len &&
           memcmp(n->text, name, len) == 0;
}

static void
macro_hole_uses_node(velo_ast_walk_t *walk, const velo_ast_node_t *n,
                     uintptr_t tag, void *ctx)
{
    hole_uses_walk_t *w = ctx;
    const macro_param_scope_t *scope =
        macro_scope_pool_enter(&w->pool, n, (const macro_param_scope_t *)tag);
    if (macro_ident_is(n, w->name, w->len) &&
        !macro_param_scope_binds(scope, n->text, n->text_len)) {
        w->uses++;
    }
    if (!w->scan_only) {
        w->repeats = w->repeats ||
                     macro_hole_in_repeated_part(n, scope, w->name, w->len);
        if (n->kind == VELO_AST_ASSIGN &&
            macro_ident_is(n->a, w->name, w->len)) {
            w->assigned = true;
        }
    }
    if (n->kind == VELO_AST_META &&
        velo_lang_meta_attr_known(n->text, n->text_len)) {
        /* `@splice(p)` names the hole whatever a lambda binds; every other
         * built-in form reads a type, not the argument's value. */
        if (n->text_len == 6 && memcmp(n->text, "splice", 6) == 0 &&
            n->items.count == 1 &&
            macro_ident_is(n->items.items[0], w->name, w->len)) {
            w->uses++;
        }
        return;
    }
    velo_ast_walk_push_children(walk, n, (uintptr_t)scope);
}

/* The reads of hole @p name in @p node's subtree. An OOM counts as one read:
 * binding a hole nothing repeats is the safe side. */
static size_t
macro_hole_count(const velo_ast_node_t *node, const macro_param_scope_t *scope,
                 const char *name, uint32_t len)
{
    hole_uses_walk_t w = {.name = name, .len = len, .scan_only = true};
    bool failed =
        velo_ast_walk(node, (uintptr_t)scope, macro_hole_uses_node, &w);
    failed = failed || w.pool.oom;
    macro_scope_pool_fini(&w.pool);
    return failed ? 1 : w.uses;
}

static void
macro_arg_captured_node(velo_ast_walk_t *walk, const velo_ast_node_t *n,
                        uintptr_t tag, void *ctx)
{
    (void)tag;
    captured_read_walk_t *w = ctx;
    if (n->kind == VELO_AST_IDENT &&
        macro_name_set_contains(w->captured, n->text, n->text_len)) {
        w->hit = true;
        velo_ast_walk_stop(walk);
        return;
    }
    velo_ast_walk_push_children(walk, n, 0);
}

/* @p arg reads a name the template binds through `@capture`, so a local
 * ahead of the template's statements could not evaluate it. */
static bool
macro_arg_reads_captured(const velo_ast_node_t *arg,
                         const macro_name_set_t *captured)
{
    captured_read_walk_t w = {.captured = captured};
    (void)velo_ast_walk(arg, 0, macro_arg_captured_node, &w);
    return w.hit;
}

/* Prepend `<param>___X___<id> = <arg>` to @p root; @p ident_out is an IDENT
 * reading the new local. The argument's nodes keep the call site's own
 * positions. */
static bool
macro_bind_arg_once(tc_t *tc, const velo_ast_node_t *call,
                    const velo_ast_node_t *param, const velo_ast_node_t *arg,
                    unsigned id, velo_ast_node_t *root,
                    velo_ast_node_t **ident_out)
{
    char mangled[128];
    int n = snprintf(mangled, sizeof(mangled),
                     "%.*s" VELO_MANGLE_JOINT_EXPANSION "%u",
                     (int)param->text_len, param->text, id);
    if (n < 0 || (size_t)n >= sizeof(mangled)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro parameter '%.*s' is too long to hygienically rename",
                (int)param->text_len, param->text);
        return false;
    }
    const char *owned =
        velo_ast_own_text((velo_ast_node_t *)tc->program, mangled, (size_t)n);
    velo_ast_node_t *let = NULL;
    velo_ast_node_t *ident = NULL;
    if (owned != NULL) {
        let = derive_named(VELO_AST_LET, call, owned, (uint32_t)n);
        ident = derive_named(VELO_AST_IDENT, call, owned, (uint32_t)n);
    }
    velo_ast_node_t *value =
        macro_charge_clone(tc, call, arg) ? velo_ast_clone(arg) : NULL;
    velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
        (void *)root->items.items,
        (root->items.count + 1) * sizeof(velo_ast_node_t *));
    if (grown != NULL) {
        root->items.items = grown;
        root->items.cap = root->items.count + 1;
    }
    if (let == NULL || ident == NULL || value == NULL || grown == NULL) {
        velo_ast_free(let);
        velo_ast_free(ident);
        velo_ast_free(value);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
        return false;
    }
    let->b = value;
    let->flag = true; /* a template may write through the hole */
    memmove((void *)&root->items.items[1], (const void *)&root->items.items[0],
            root->items.count * sizeof(velo_ast_node_t *));
    root->items.items[0] = let;
    root->items.count++;
    *ident_out = ident;
    return true;
}

/* A MACRO ARGUMENT WITH AN EFFECT RUNS AT MOST ONCE. A hole read once, outside
 * a loop, keeps its substitution (and so its position and laziness). Read
 * more often than that, the argument is bound to a hygienic local ahead of a
 * statement template. An expression template has no statement to bind in, and
 * an assigned hole no value to bind, so those two are refused, as is an
 * argument reading a template's `@capture`d name. A plain name or an
 * effect-free expression is substituted: it is how `swap` assigns its
 * arguments. The new locals' idents land in @p bound, and in
 * @p idents for macro_expand to free. */
static bool
macro_bind_repeated_args(tc_t *tc, const velo_ast_node_t *call,
                         const velo_ast_node_t *macro_task, bool is_expr,
                         const macro_name_set_t *captured, unsigned id,
                         velo_ast_node_t *root, velo_bind_result_t *bound,
                         velo_ast_node_t **idents)
{
    /* Last parameter first, so the locals read in parameter order. */
    size_t nparams = macro_task->items.count;
    for (size_t i = nparams < VELO_AST_BIND_MAX ? nparams : VELO_AST_BIND_MAX;
         i-- > 0;) {
        const velo_ast_node_t *param = macro_task->items.items[i];
        const velo_ast_node_t *arg = bound->fixed[i];
        if (arg == NULL || !macro_arg_has_effect(tc, arg)) {
            continue;
        }
        hole_uses_walk_t w = {.name = param->text, .len = param->text_len};
        bool failed = velo_ast_walk(root, 0, macro_hole_uses_node, &w);
        failed = failed || w.pool.oom;
        macro_scope_pool_fini(&w.pool);
        if (failed) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            return false;
        }
        if (w.uses < 2 && !w.repeats) {
            continue;
        }
        if (macro_arg_reads_captured(arg, captured)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' uses parameter '%.*s' more than once, and "
                    "that argument has an effect but reads a name the "
                    "template binds, so it cannot be bound once",
                    (int)macro_task->text_len, macro_task->text,
                    (int)param->text_len, param->text);
            return false;
        }
        if (is_expr || w.assigned) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' uses parameter '%.*s' more than once, and "
                    "that argument has an effect that must run only once "
                    "— bind the argument to a local first",
                    (int)macro_task->text_len, macro_task->text,
                    (int)param->text_len, param->text);
            return false;
        }
        if (!macro_bind_arg_once(tc, call, param, arg, id, root, &idents[i])) {
            return false;
        }
        bound->fixed[i] = idents[i];
    }
    return true;
}

/* Mints and pools ONE struct velo_macro_expansion frame for the
 * invocation @p call of @p macro_task, chained onto @p call's OWN
 * @c expanded_from as `parent` — the frame this call itself sits inside, or
 * NULL when @p call is ordinary source (see the struct's own doc for why
 * that is exactly "innermost first" for a nested macro invoking another).
 *
 * @c call_line/@c call_col/@c call_mod go through node_fail_line/
 * node_fail_col/node_fail_mod rather than @p call's own @c line/@c col/(mod
 * lookup) directly: for an OUTER invocation @p call is ordinary source, so
 * those are the same thing either way — but for a NESTED one (a macro's
 * template invoking another `@macro`), @p call is itself a node the OUTER
 * expansion already tagged, and by the time this runs its @c line/@c col
 * have already been overwritten to the outer call's site (the template
 * tier's velo_ast_stamp_position, right after this mints the outer frame).
 * The note this frame's own @c call_line/@c call_col back should name is
 * where the INNER `@name(...)` is written — the outer template's own
 * position — which is exactly what node_fail_line/node_fail_col read back
 * (@c tmpl_line/@c tmpl_col) once @c expanded_from is set.
 *
 * Individually malloc'd and pushed onto @p tc's PROGRAM node
 * (velo_ast_pool_macro_frame), which owns it from here on — not on this
 * translation unit's tc_t, whose own lifetime ends with this ONE typecheck
 * call (a node's @c expanded_from must stay valid
 * across a LATER, separate check of the same tree). Every node this
 * expansion tags (velo_ast_stamp_expansion) only ever BORROWS the pointer
 * this returns. NULL on OOM, with tc->failed already set.
 *
 * @p positions_at_call: every node the expansion holds carries a position in
 * the CALL's file (a procedural macro's tree: a minted node anchors on the
 * call, an argument it carried keeps its own), so a diagnostic on one names
 * that file; false for a template, whose nodes keep the macro's lines. */
const struct velo_macro_expansion *
macro_push_expansion_frame(tc_t *tc, const velo_ast_node_t *call,
                           const velo_ast_node_t *macro_task,
                           bool positions_at_call)
{
    struct velo_macro_expansion *frame = malloc(sizeof(*frame));
    if (frame == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
        return NULL;
    }
    frame->call_line = node_fail_line(call);
    frame->call_col = node_fail_col(call);
    frame->call_mod = node_fail_mod(tc, call);
    frame->macro_name = macro_task->text;
    frame->macro_name_len = macro_task->text_len;
    frame->macro_mod = positions_at_call ? frame->call_mod : macro_task->mod_id;
    frame->parent = call->expanded_from;
    if (!velo_ast_pool_macro_frame((velo_ast_node_t *)tc->program, frame)) {
        free(frame);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
        return NULL;
    }
    return frame;
}

/* THE EXPANDER (DEC-MACRO-3/5/8): clone the invoked macro's quotation,
 * unwrap `@capture`, tag every node with the invocation's EXPANSION FRAME and
 * save its own template line/col (velo_ast_stamp_expansion sets
 * @c expanded_from and captures @c tmpl_line/@c tmpl_col before this stamps
 * @c line/@c col to the call site below, exactly the ordinary behaviour every
 * OTHER consumer of a node's position needs), hygienically rename every
 * non-hole non-captured binder, check free references, and fill every hole
 * with a fresh clone of its matching argument. Returns the finished,
 * ready-to-splice tree (an Expr node for an expression template, the
 * quotation's own BLOCK node — its `items` ready to move — for a statement
 * template), or NULL with tc->failed set. Never mutates @p call itself; the
 * caller (expand_macro_expr / try_expand_macro_stmt) does that once this
 * returns, exactly where the position in the tree differs between the
 * two. */
static velo_ast_node_t *
macro_expand(tc_t *tc, const velo_ast_node_t *call,
             const velo_ast_node_t *macro_task, const macro_shape_t *shape)
{
    if (tc->macro_expand_seq >= VELO_LANG_MACRO_MAX_EXPANSIONS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro expansion limit (%d) exceeded — a template macro may "
                "be expanding into an invocation of itself without "
                "terminating",
                VELO_LANG_MACRO_MAX_EXPANSIONS);
        return NULL;
    }
    velo_bind_result_t bound;
    if (!macro_bind_args(tc, call, macro_task, 0, "macro", &bound)) {
        return NULL;
    }
    if (bound.vararg_param != NULL) {
        /* A TEMPLATE macro substitutes each hole with ONE argument tree
         * (macro_hole_fill); a `*rest` parameter's value is a LIST of them,
         * and a quotation has no splice-a-list form to receive it ). Refused by
         * name here rather than at the signature, because the same signature is
         * legal for the PROCEDURAL tier, where the list is an ordinary
         * `List[Expr]` value. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s' is a template macro and cannot take a "
                "variadic '*%.*s' parameter — a quotation fills each hole "
                "with one expression, and has no form that splices a list "
                "(docs/macros-design.md DEC-MACRO-11)",
                (int)macro_task->text_len, macro_task->text,
                (int)bound.vararg_param->text_len, bound.vararg_param->text);
        return NULL;
    }
    unsigned id = tc->macro_expand_seq++;
    if (!macro_charge_clone(
            tc, call, shape->is_expr ? shape->quote->a : shape->quote->b)) {
        return NULL;
    }
    velo_ast_node_t *root =
        velo_ast_clone(shape->is_expr ? shape->quote->a : shape->quote->b);
    if (root == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
        return NULL;
    }
    macro_name_set_t captured = {0};
    if (!macro_capture_unwrap(tc, root, &captured)) {
        velo_ast_free(root);
        return NULL;
    }
    /* name this expansion on every node it produced — tagging
     * FIRST, while each node's own template line/col are still live, so
     * velo_ast_stamp_expansion can save them into tmpl_line/tmpl_col before
     * the position stamp right after this OVERWRITES line/col to the call
     * site (restoring the ordinary behaviour: every OTHER consumer of a
     * node's position — the codegen fault-site table, the VM's position
     * table, `--why-not-native`, meta.c's deprecation warnings — needs the
     * call site, not a line number from a macro library the caller never
     * opened). A checker diagnostic on one of these nodes reads the saved
     * template position back instead (node_fail_line/node_fail_col). */
    const struct velo_macro_expansion *frame =
        macro_push_expansion_frame(tc, call, macro_task, false);
    if (frame == NULL) {
        velo_ast_free(root);
        return NULL;
    }
    /* `frame` is NOT leaked from here to the end of this function, despite
     * every clang-analyzer false positive below on every path out of it:
     * see macro_expand_procedural's matching suppression
     * (typecheck_macro_procedural.c) for the full argument --
     * macro_push_expansion_frame already handed it to velo_ast_pool_macro_frame
     * (ast.c, a DIFFERENT translation unit the analyzer cannot see into), which
     * owns it from here on. The analyzer's cross-TU escape analysis explores
     * this path further than a single TU would: suppressing only the first
     * flagged statement just moved the (same, still false) report to the next
     * one, so this wraps the whole remaining span instead of chasing it one
     * line at a time. */
    // NOLINTBEGIN(clang-analyzer-unix.Malloc)
    velo_ast_stamp_expansion(root, frame);
    velo_ast_stamp_position(root, call->line, call->col);
    macro_name_set_t binders = {0};
    if (!macro_collect_binders(root, &binders)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s': too many distinct locals in one template "
                "(max %d)",
                (int)macro_task->text_len, macro_task->text,
                VELO_LANG_MACRO_MAX_BINDERS);
        velo_ast_free(root);
        return NULL;
    }
    for (size_t i = 0; i < binders.count; i++) {
        const char *name = binders.names[i].text;
        uint32_t len = binders.names[i].len;
        if (macro_param_index(macro_task, name, len) >= 0 ||
            macro_name_set_contains(&captured, name, len)) {
            continue; /* a hole, or an explicit @capture escape: never renamed
                       */
        }
        char mangled[128];
        int n = snprintf(mangled, sizeof(mangled),
                         "%.*s" VELO_MANGLE_JOINT_EXPANSION "%u", (int)len,
                         name, id);
        if (n < 0 || (size_t)n >= sizeof(mangled)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s': local '%.*s' is too long to hygienically "
                    "rename",
                    (int)macro_task->text_len, macro_task->text, (int)len,
                    name);
            velo_ast_free(root);
            return NULL;
        }
        const char *owned = velo_ast_own_text((velo_ast_node_t *)tc->program,
                                              mangled, (size_t)n);
        if (owned == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            velo_ast_free(root);
            return NULL;
        }
        macro_rename_occurrences(root, name, len, owned, (uint32_t)n);
    }
    if (!macro_check_free_refs(tc, root, macro_task, call, &captured)) {
        velo_ast_free(root);
        return NULL;
    }
    velo_ast_node_t *idents[VELO_AST_BIND_MAX] = {0};
    bool filled =
        macro_bind_repeated_args(tc, call, macro_task, shape->is_expr,
                                 &captured, id, root, &bound, idents) &&
        macro_hole_fill(tc, root, macro_task, &bound);
    for (size_t i = 0; i < VELO_AST_BIND_MAX; i++) {
        velo_ast_free(idents[i]);
    }
    if (!filled) {
        velo_ast_free(root);
        return NULL;
    }
    return root;
    // NOLINTEND(clang-analyzer-unix.Malloc)
}

/* The one call site expand_macro_expr / try_expand_macro_stmt use to run
 * EITHER tier's expander — keeps the two callers from needing their own
 * `shape->is_procedural` branch. */
static velo_ast_node_t *
macro_expand_dispatch(tc_t *tc, const velo_ast_node_t *call,
                      const velo_ast_node_t *macro_task,
                      const macro_shape_t *shape)
{
    return shape->is_procedural
               ? macro_expand_procedural(tc, call, macro_task, shape)
               : macro_expand(tc, call, macro_task, shape);
}

/* The EXPRESSION-position entry point: `@name(args)` where `name` is not a
 * known g_attrs attribute but resolves to a visible `@macro` task
 * (check_meta_expr calls this before falling back to the "unknown attribute"
 * diagnostic). Replaces @p call WHOLESALE with its expansion — the
 * fold_const_ref pattern (this file) — and re-checks the result the ordinary
 * way, exactly as every other `@` expression fold does. */
type_t
expand_macro_expr(tc_t *tc, velo_ast_node_t *call,
                  const velo_ast_node_t *macro_task)
{
    if (tc->quiet) {
        /* THE PROVISIONAL PASS MUST NEITHER MUTATE NOR GUESS — the @if/@for
         * discipline (see check_block): a macro met mid-inference declines to
         * expand and marks the return unresolved, so a later fixpoint round
         * (once forward references are known) does the real expansion. */
        tc->ret_unresolved = true;
        return scalar(TY_ANY);
    }
    macro_shape_t shape;
    if (!macro_task_shape(tc, call, macro_task, &shape)) {
        return scalar(TY_ANY);
    }
    if (shape.is_item) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s' is an ITEM macro ('@quote: def ...') — it "
                "produces a declaration, not a value, and can only be used "
                "to decorate a struct (docs/macros-design.md DEC-MACRO-6)",
                (int)macro_task->text_len, macro_task->text);
        return scalar(TY_ANY);
    }
    if (!shape.is_expr) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s' produces statements ('@quote:'), not an "
                "expression; it can only be used in statement position",
                (int)macro_task->text_len, macro_task->text);
        return scalar(TY_ANY);
    }
    if (tc->macro_expand_depth >= VELO_LANG_MACRO_MAX_DEPTH) {
        /* THE BLOCKER THIS GUARDS: without it, a self-recursive expression
         * macro grows the C stack (below) by one frame per expansion and
         * segfaults long before VELO_LANG_MACRO_MAX_EXPANSIONS is ever
         * reached — measured, before this bound existed. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s' nested too deeply (limit %d) — an expression "
                "macro may be expanding into an invocation of itself without "
                "terminating",
                (int)macro_task->text_len, macro_task->text,
                VELO_LANG_MACRO_MAX_DEPTH);
        return scalar(TY_ANY);
    }
    velo_ast_node_t *expanded =
        macro_expand_dispatch(tc, call, macro_task, &shape);
    if (expanded == NULL) {
        return scalar(TY_ANY);
    }
    velo_ast_node_t *pool = (velo_ast_node_t *)tc->program;
    for (size_t i = 0; i < call->items.count; i++) {
        if (call->items.items[i] == NULL) {
            continue;
        }
        if (!velo_ast_own(pool, call->items.items[i])) {
            /* OOM recording the orphan: leak this one argument subtree
             * rather than stop early and leak the REST too (the previous
             * `break` here did) — an OOM-only leak either way, but this is
             * the smaller one, and it matches drop_generics' "only mark it
             * owned if the pool ACTUALLY took it" posture of continuing
             * past a single failed record. */
            continue;
        }
    }
    free((void *)call->items.items);
    call->items = (velo_ast_list_t){0};
    uint16_t mod = call->mod_id;
    *call = *expanded; /* whole-struct move: expanded's children are call's */
    free(expanded);    /* the shell only — never velo_ast_free */
    call->mod_id = mod;
    tc->macro_expand_depth++;
    type_t result = check_expr(tc, call);
    tc->macro_expand_depth--;
    return result;
}

/* The STATEMENT-position entry point. `block->items.items[at]` must already
 * be known to be an EXPR_STMT wrapping a META node (the caller, check_block,
 * checks that cheaply before calling this). */
macro_stmt_outcome_t
try_expand_macro_stmt(tc_t *tc, velo_ast_node_t *block, size_t at)
{
    velo_ast_node_t *st = block->items.items[at];
    velo_ast_node_t *call = st->a;
    if (velo_lang_meta_attr_known(call->text, call->text_len)) {
        return VELO_MACRO_STMT_NOT_MACRO; /* a known attribute — not ours */
    }
    const velo_ast_node_t *macro_task =
        find_visible_macro(tc, call->text, call->text_len);
    if (macro_task == NULL) {
        return VELO_MACRO_STMT_NOT_MACRO; /* unknown name entirely */
    }
    if (tc->quiet) {
        tc->ret_unresolved = true;
        return VELO_MACRO_STMT_SKIPPED;
    }
    macro_shape_t shape;
    if (!macro_task_shape(tc, call, macro_task, &shape)) {
        return VELO_MACRO_STMT_SKIPPED; /* tc->failed already set */
    }
    if (shape.is_item) {
        /* An ITEM macro's decl-shaped quote leaves quote->b NULL, which
         * macro_expand's ordinary statement-splice path below assumes is
         * always populated — review-planted (neutering this check):
         * without it, the misuse below reports a misleading "out of
         * memory" instead of naming what actually went wrong. Refused by
         * name instead (docs/macros-design.md DEC-MACRO-6): item macros
         * expand only in synthesize_item_macros' own pre-Pass-1 band,
         * never here. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s' is an ITEM macro ('@quote: def ...') — it "
                "produces a declaration, not a statement, and can only be "
                "used to decorate a struct (docs/macros-design.md "
                "DEC-MACRO-6)",
                (int)macro_task->text_len, macro_task->text);
        return VELO_MACRO_STMT_SKIPPED;
    }
    velo_ast_node_t *expanded_root; /* the shell to orphan afterward, or NULL */
    velo_ast_node_t **stmt_items;
    size_t n;
    velo_ast_node_t *wrap = NULL; /* the one-statement wrap/result, if any */
    if (shape.is_expr) {
        velo_ast_node_t *e =
            macro_expand_dispatch(tc, call, macro_task, &shape);
        if (e == NULL) {
            return VELO_MACRO_STMT_SKIPPED;
        }
        /* A hand-built EXPR_STMT (the derive_node shape, minted here rather
         * than via that later-defined helper): an expression macro used as a
         * bare statement runs the expansion for its effect, exactly like an
         * ordinary function call statement. */
        wrap = (velo_ast_node_t *)calloc(1, sizeof(*wrap));
        if (wrap == NULL) {
            velo_ast_free(e);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            return VELO_MACRO_STMT_SKIPPED;
        }
        wrap->kind = VELO_AST_EXPR_STMT;
        wrap->aux = -1;
        wrap->line = call->line;
        wrap->col = call->col;
        wrap->mod_id = call->mod_id;
        wrap->a = e;
        stmt_items = &wrap;
        n = 1;
        expanded_root = NULL; /* `wrap` itself is the one live statement */
    } else if (shape.is_procedural) {
        /* A PROCEDURAL statement macro's `ast.Stmt` result reifies to ONE
         * node (never a BLOCK-with-items-to-move shell — that shape is the
         * TEMPLATE tier's `@quote:`, below). A macro that wants to splice
         * several statements returns `Block(stmts=...)` — S1's curated
         * `Stmt` already has that variant, so it reifies to one nested
         * VELO_AST_BLOCK statement, valid wherever a statement is (both
         * backends already accept a bare nested block), and needs no
         * flattening logic here. */
        velo_ast_node_t *s =
            macro_expand_dispatch(tc, call, macro_task, &shape);
        if (s == NULL) {
            return VELO_MACRO_STMT_SKIPPED;
        }
        wrap = s;
        stmt_items = &wrap;
        n = 1;
        expanded_root = NULL;
    } else {
        velo_ast_node_t *b = macro_expand(tc, call, macro_task, &shape);
        if (b == NULL) {
            return VELO_MACRO_STMT_SKIPPED;
        }
        stmt_items = b->items.items;
        n = b->items.count;
        expanded_root = b; /* a throwaway shell once its items are moved */
    }
    size_t need = block->items.count - 1 + n;
    if (need > block->items.cap) {
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)block->items.items, need * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            velo_ast_free(wrap);
            velo_ast_free(expanded_root);
            return VELO_MACRO_STMT_SKIPPED;
        }
        block->items.items = grown;
        block->items.cap = need;
    }
    memmove((void *)&block->items.items[at + n],
            (const void *)&block->items.items[at + 1],
            (block->items.count - at - 1) * sizeof(velo_ast_node_t *));
    for (size_t i = 0; i < n; i++) {
        block->items.items[at + i] = stmt_items[i];
    }
    block->items.count = need;
    if (expanded_root != NULL) {
        /* Its items now belong to `block` — detach before orphaning the
         * shell, the same expand_meta_if move. */
        free((void *)expanded_root->items.items);
        expanded_root->items = (velo_ast_list_t){0};
        velo_ast_own((velo_ast_node_t *)tc->program, expanded_root);
    }
    velo_ast_own((velo_ast_node_t *)tc->program, st);
    return VELO_MACRO_STMT_SPLICED;
}
