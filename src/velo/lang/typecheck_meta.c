/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_meta.c
 * @brief The `@` meta expressions: reflection values, conditions, @if and @for.
 *
 * check_meta_expr and the reflection forms (@typeof, @typename, @has_field,
 * @has_method, @field_type), the compile-time condition fold, and the
 * @if / @for expansions. meta.c owns the `@` surface; the meaning is here.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"
#include "velo/lang/string.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h"

static bool meta_member_value(tc_t *tc, const velo_ast_node_t *meta,
                              bool method, bool *out);
static type_t meta_field_value(tc_t *tc, const velo_ast_node_t *meta);

/* Bounds a `@typename` expansion's lexeme: a rendered type name (tn's buffer is
 * 96 bytes) plus its two quotes. A deeper type already elides inside tn. */
#define META_TYPENAME_MAX 128

/* A compile-time expression in a VALUE position — the ones that yield one:
 * `@typename(x)` folds to the NAME of x's static type, `@has_field(T, "n")` /
 * `@has_method(T, "n")` to a bool; each REWRITES this node into the literal it
 * evaluates to. The rewrite is the expansion — after it the node is an
 * ordinary VELO_AST_STRING / VELO_AST_BOOL, which is why no backend needs to
 * know the forms exist. (`@typeof` and `@field_type` are types, and say so
 * here.) */
type_t
check_meta_expr(tc_t *tc, const velo_ast_node_t *node)
{
    /* DEC-MACRO-8's fall-through: "a `@` name not in g_attrs resolves to a
     * `@macro` task visible from the current module" — checked FIRST, so a
     * builtin `@` form always wins and a user macro can never shadow one
     * (`@typeof` stays `@typeof` even if some module defines `@macro task
     * typeof(...)`). Only a name g_attrs does not know is even asked about. */
    if (!velo_lang_meta_attr_known(node->text, node->text_len)) {
        const velo_ast_node_t *macro_task =
            find_visible_macro(tc, node->text, node->text_len);
        if (macro_task != NULL) {
            return expand_macro_expr(tc, (velo_ast_node_t *)node, macro_task);
        }
        /* Neither a known attribute nor a macro: fall into the ordinary
         * velo_lang_meta_expr call below, whose "unknown attribute"
         * diagnostic is exactly what a truly-unknown `@name` got before this
         * fall-through existed. */
    }
    velo_lang_meta_expr_t got;
    velo_lang_eval_diag_t d = {0};
    if (!velo_lang_meta_expr(node, &got, &d)) {
        tc_fail(tc, d.error, node, "%s", d.msg);
        return scalar(TY_STRING);
    }
    /* The TYPE-valued forms, rejected HERE — before their arguments are
     * walked. That order is the whole point: `@return_type(P)`'s argument is a
     * TYPE, so walking it as an expression first reports "unbound name 'P'",
     * an error about the argument when the mistake is the position. */
    if (got == VELO_LANG_META_EXPR_TYPEOF ||
        got == VELO_LANG_META_EXPR_FIELD_TYPE ||
        got == VELO_LANG_META_EXPR_RETURN_TYPE) {
        meta_expr_misplaced(tc, node, got, VELO_LANG_META_EXPR_TYPENAME);
        return scalar(TY_STRING);
    }
    /* `@fields(T)` names a struct's fields for an `@for` to unroll — it is not
     * a runtime value, so standing in an expression it says nothing. Same for
     * `@parameter_types(T)`, and it must be rejected HERE for the same reason
     * the type-valued forms above are: its argument is a TYPE, so descending
     * first reported "'@typeof' is a type, not a value" — an error about the
     * argument, blaming the one form in the line that was used correctly. */
    if (got == VELO_LANG_META_EXPR_FIELDS ||
        got == VELO_LANG_META_EXPR_PARAMETER_TYPES) {
        meta_expr_misplaced(tc, node, got, VELO_LANG_META_EXPR_TYPENAME);
        return scalar(TY_ANY);
    }
    if (got == VELO_LANG_META_EXPR_PARAM) {
        meta_expr_misplaced(tc, node, got, VELO_LANG_META_EXPR_TYPENAME);
        return scalar(TY_ANY);
    }
    /* `@field(x, "name")` folds to the member access `x.name` — its own value,
     * and its own type. */
    if (got == VELO_LANG_META_EXPR_FIELD) {
        return meta_field_value(tc, node);
    }
    if (got == VELO_LANG_META_EXPR_SIZEOF) {
        int64_t bytes = 0;
        if (!meta_sizeof_value(tc, node, &bytes)) {
            return scalar(TY_INT);
        }
        /* The provisional inference walk must not REWRITE: the type it sees may
         * still be widening (see check_block). Its answer is an int either way,
         * which is all that pass needs. */
        if (tc->quiet) {
            return scalar(TY_INT);
        }
        char lexeme[32];
        int len = snprintf(lexeme, sizeof(lexeme), "%lld", (long long)bytes);
        const char *owned =
            len <= 0 ? NULL
                     : velo_ast_own_text((velo_ast_node_t *)tc->program, lexeme,
                                         (size_t)len);
        if (owned == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_INT);
        }
        velo_ast_node_t *w = (velo_ast_node_t *)node;
        if (!meta_orphan_args(tc, w)) {
            return scalar(TY_INT);
        }
        w->kind = VELO_AST_INT;
        w->text = owned;
        w->text_len = (uint32_t)len;
        w->flag = false; /* was the META's form bit; an INT literal has none */
        return scalar(TY_INT);
    }
    if (got == VELO_LANG_META_EXPR_IS_FUNCTION ||
        got == VELO_LANG_META_EXPR_HAS_SIGNATURE) {
        /* `@is_function` is TRUE for the opaque `Func` — it IS a function
         * type. `@has_signature` is the one that asks whether the operators
         * reading a signature will answer, which is why it is the guard. */
        bool v = false;
        if (!meta_function_pred(tc, node, got, &v)) {
            return scalar(TY_BOOL);
        }
        if (tc->quiet) {
            return scalar(TY_BOOL);
        }
        velo_ast_node_t *w = (velo_ast_node_t *)node;
        if (!meta_orphan_args(tc, w)) {
            return scalar(TY_BOOL);
        }
        /* A BOOL literal carries its value in `flag` and no lexeme — the same
         * spelling @has_field folds to, twenty lines below. Writing it into
         * `aux` instead compiled fine and folded every answer to FALSE. */
        w->kind = VELO_AST_BOOL;
        w->text = NULL;
        w->text_len = 0;
        w->flag = v;
        return scalar(TY_BOOL);
    }
    if (got == VELO_LANG_META_EXPR_HAS_FIELD ||
        got == VELO_LANG_META_EXPR_HAS_METHOD) {
        bool v = false;
        if (!meta_member_value(tc, node, got == VELO_LANG_META_EXPR_HAS_METHOD,
                               &v)) {
            return scalar(TY_BOOL);
        }
        /* The provisional inference walk must not REWRITE: the type it sees
         * may still be widening (see check_block). Its answer is a bool
         * either way, which is all that pass needs. */
        if (tc->quiet) {
            return scalar(TY_BOOL);
        }
        velo_ast_node_t *w = (velo_ast_node_t *)node;
        if (!meta_orphan_args(tc, w)) {
            return scalar(TY_BOOL);
        }
        w->kind = VELO_AST_BOOL;
        w->text = NULL; /* a BOOL literal carries no lexeme, only its flag */
        w->text_len = 0;
        w->flag = v;
        return scalar(TY_BOOL);
    }
    type_t t = meta_arg_type(tc, node, "typename");
    if (tc->failed) {
        return scalar(TY_STRING);
    }
    /* The provisional inference walk must not REWRITE: the type it sees may
     * still be widening (see check_block). Its answer is a string either way,
     * which is all that pass needs. */
    if (tc->quiet) {
        return scalar(TY_STRING);
    }
    /* The synthesized lexeme includes its quotes, like every STRING node's does
     * (a consumer unescapes it). A type's rendered name is identifiers and
     * brackets, so nothing in it needs escaping. */
    char lexeme[META_TYPENAME_MAX];
    int len = snprintf(lexeme, sizeof(lexeme), "\"%s\"", tn(t));
    if (len < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'@typename' cannot name this type");
        return scalar(TY_STRING);
    }
    const char *owned =
        velo_ast_own_text((velo_ast_node_t *)tc->program, lexeme, (size_t)len);
    if (owned == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_STRING);
    }
    velo_ast_node_t *w = (velo_ast_node_t *)node;
    if (!meta_orphan_args(tc, w)) {
        return scalar(TY_STRING);
    }
    w->kind = VELO_AST_STRING;
    w->text = owned;
    w->text_len = (uint32_t)len;
    w->flag = false; /* not an f-string */
    return scalar(TY_STRING);
}

/* `spawn f() inside d priority <expr>`: the band must be a TaskPriority — the
 * enum the `velo.core` stdlib module declares, not merely something spelled
 * that.
 * A program may legitimately declare its own `TaskPriority`, and its members
 * would carry whatever values it chose; the band reaches
 * velo_task_set_priority unchecked, so the identity of the enum is what makes
 * that safe.
 *
 * An INT is refused too, deliberately: the bands are a named set, and
 * `priority 7` would be a number nobody can read and the scheduler would
 * clamp. */
void
check_spawn_priority(tc_t *tc, const velo_ast_node_t *expr)
{
    type_t t = check_expr(tc, expr);
    if (tc->failed) {
        return;
    }
    const char *mname = NULL;
    uint32_t mlen = 0;
    bool is_task_priority = t.kind == TY_ENUM && t.sdecl != NULL &&
                            t.sdecl->text_len == 12 &&
                            memcmp(t.sdecl->text, "TaskPriority", 12) == 0 &&
                            mod_qualifier(tc, t.sdecl->mod_id, &mname, &mlen) &&
                            mlen == 9 && memcmp(mname, "velo.core", 9) == 0;
    if (!is_task_priority) {
        /* Shade the message for the confusing case: a DIFFERENT enum that
         * happens to be spelled TaskPriority, where "takes a TaskPriority, got
         * TaskPriority" would read as a compiler bug. */
        if (t.kind == TY_ENUM && t.sdecl != NULL && t.sdecl->text_len == 12 &&
            memcmp(t.sdecl->text, "TaskPriority", 12) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, expr,
                    "a spawn's 'priority' takes the 'velo.core' module's "
                    "TaskPriority; this one is declared elsewhere, and its "
                    "members need not be the engine's bands");
            return;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, expr,
                "a spawn's 'priority' takes a TaskPriority, got %s — import it "
                "with 'from velo.core import TaskPriority'",
                tn(t));
    }
}

/* A written type, as the EXPRESSION grammar parsed it: `int` and `Point` come
 * through as an IDENT, `List[int]` as a subscript. Rebuild the subtree as the
 * ANNOTATION it spells, so the ordinary type resolver reads it and there is one
 * definition of what a type name means. NULL if it spells no type at all.
 *
 * A bracket of several arguments (`Dict[str, int]`, `Pair[int, str]`) is
 * rebuilt the same way: the first rides `b`, the rest `items`.
 */
static velo_ast_node_t *
expr_to_annotation(const velo_ast_node_t *e)
{
    if (e == NULL) {
        return NULL;
    }
    const velo_ast_node_t *name = e;
    if (e->kind == VELO_AST_INDEX) {
        name = e->a;
    }
    if (name == NULL || name->kind != VELO_AST_IDENT) {
        return NULL;
    }
    velo_ast_node_t *n = calloc(1, sizeof(*n));
    if (n == NULL) {
        return NULL;
    }
    n->kind = VELO_AST_TYPE;
    n->line = e->line;
    n->col = e->col;
    n->aux = -1;
    n->text = name->text;
    n->text_len = name->text_len;
    if (e->kind == VELO_AST_INDEX) {
        velo_ast_node_t *arg = expr_to_annotation(e->b); /* list[list[int]] */
        if (arg == NULL || !ast_items_append(&n->items, arg)) {
            velo_ast_free(arg);
            velo_ast_free(n);
            return NULL;
        }
        /* `Pair[int, str]`: the arguments after the first ride `items`. */
        for (size_t i = 0; i < e->items.count; i++) {
            velo_ast_node_t *more = expr_to_annotation(e->items.items[i]);
            if (more == NULL || !ast_items_append(&n->items, more)) {
                velo_ast_free(more);
                velo_ast_free(n);
                return NULL;
            }
        }
    }
    return n;
}

/* A TYPE operand of a compile-time expression — one side of a `@typeof(x) ==
 * <type>` comparison, or the introspection expressions' first argument: either
 * a type-valued meta expression (`@typeof`, `@field_type`) or a written type.
 * @p bad is the position's own message for an operand that spells neither. */
bool
fold_type_expr(tc_t *tc, const velo_ast_node_t *e, type_t *out, const char *bad)
{
    if (e == NULL) {
        return false;
    }
    if (e->kind == VELO_AST_META) {
        *out = meta_type_expr(tc, e);
        return !tc->failed;
    }
    /* ALREADY AN ANNOTATION — resolve it as one rather than converting. Two
     * ways to get here: a FUNCTION-TYPE literal `(int) -> int`, which the
     * meta-argument grammar admits (the signature `@has_method` matches), and
     * a VELO_AST_TYPE spliced in by the `@for` unroll, which substitutes each
     * parameter's SPELLED type for the loop variable. Without the second, a
     * `@if t == int` inside `@for t in @parameter_types(T)` reached
     * expr_to_annotation — which converts an EXPRESSION, and an annotation is
     * not one — and reported "can only be compared with a type" about a node
     * that WAS a type. */
    if (e->kind == VELO_AST_FUNC_TYPE || e->kind == VELO_AST_TYPE ||
        e->kind == VELO_AST_OPTIONAL_TYPE) {
        *out = ty_from_annotation_impl(tc, e);
        return !tc->failed;
    }
    velo_ast_node_t *spelled = expr_to_annotation(e);
    if (spelled != NULL) {
        /* The temporary tree is resolved and then orphaned into the
         * PROGRAM's pool rather than freed here: resolving a generic struct
         * records a struct use that points into it, and retarget_struct_uses
         * writes through that use after the check. */
        *out = ty_from_annotation_impl(tc, spelled);
        if (!velo_ast_own((velo_ast_node_t *)tc->program, spelled)) {
            /* the orphan leaks under OOM; the type still stands */
        }
        return !tc->failed;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, e, "%s", bad);
    return false;
}

/* Does @p mdecl's signature — self excluded: the shape a CALL sees — equal
 * the function type @p want_node spells? The signature resolves the way a
 * method call resolves it (annotations against the receiver struct's type
 * params, this instance's arguments substituted, so a Box[int]'s
 * `def get(self) -> T` is `() -> int`), and compares STRUCTURALLY
 * (inst_type_same_refined — the shared type_same compares a TY_FUNC by sig
 * pointer, which two separately-resolved spellings never share; a refinement
 * is part of the declared type). tc->failed
 * distinguishes "no" from "could not say".
 *
 * The comparison reads the DECLARED annotations: a method whose return is
 * left to inference reads as `any` here and matches no written signature —
 * annotate the return to make it matchable. (Resolving the inferred return
 * instead would tie this fold to the fixpoint's progress; declared-only is
 * the stable rule, and it is pinned by a test.) */
static bool
meta_method_matches(tc_t *tc, type_t recv, const velo_ast_node_t *mdecl,
                    const velo_ast_node_t *want_node)
{
    type_t want;
    if (!fold_type_expr(tc, want_node, &want,
                        "'@has_method' matches a signature — a function type "
                        "like '(int) -> int', or a '@typeof(task)'")) {
        return false;
    }
    if (want.kind != TY_FUNC) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, want_node,
                "'@has_method' matches a signature: the third argument must "
                "be a function type, got %s",
                tn(want));
        return false;
    }
    /* m->items = [self, p1, …]. A method wider than a tc_sig_t can hold cannot
     * be spelled as a function type either — no match. */
    if (mdecl->items.count < 1 ||
        mdecl->items.count - 1 > (size_t)TC_MAX_PARAMS) {
        return false;
    }
    /* ms/b come from tc's scratch pools: tc_sig_t alone is over
     * 2.5 KiB (params[TC_MAX_PARAMS] of type_t, plus ret/extern_c_ret), and
     * b is the same over-2-KiB tvar_binding_t table every generic-binding
     * site needs pooled. Popped before every return below. */
    tc_sig_t *ms = tc_sig_push(tc);
    tvar_binding_t *b = tc_bindings_push(tc);
    if (ms == NULL || b == NULL) {
        if (b != NULL) {
            tc_bindings_pop(tc);
        }
        if (ms != NULL) {
            tc_sig_pop(tc);
        }
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, want_node, "out of memory");
        return false;
    }
    *ms = (tc_sig_t){0};
    ms->nparams = (int)(mdecl->items.count - 1);
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = recv.sdecl->c;
    /* The METHOD's annotations, so they resolve in the module that declared it
     * — `@has_method(Holder, "scale", …)` asks about someone else's
     * declaration, and must not require the asker to import the types that
     * declaration names in order to be told "no". */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = mdecl->mod_id;
    int nb = struct_instance_bindings(&recv, b);
    for (int i = 0; i < ms->nparams; i++) {
        ms->params[i] = subst(
            tc, ty_from_annotation(tc, mdecl->items.items[i + 1]->a), b, nb);
    }
    /* Through the ONE spelling (review finding): an INFERRED method return
     * must give `@has_method` the same answer the call site gets — the raw
     * annotation read said `() -> int` did not match an unannotated method
     * the checker had already typed as int. */
    ms->ret = subst(tc, method_ret_type(tc, mdecl), b, nb);
    tc->cur_mod = saved_mod;
    tc->tparam_scope = saved;
    if (tc->failed) {
        tc_bindings_pop(tc);
        tc_sig_pop(tc);
        return false;
    }
    type_t have = {.kind = TY_FUNC, .sig = ms};
    bool r = inst_type_same_refined(&have, &want);
    tc_bindings_pop(tc);
    tc_sig_pop(tc);
    return r;
}

/* Does the FIELD @p field_node (of struct instance @p recv) declare the type
 * @p want_node spells? The field resolves the way a member access resolves it
 * (the `@field_type` recipe: the struct's type params in scope, this
 * instance's arguments substituted), and compares STRUCTURALLY
 * (inst_type_same_refined), so a Box[int]'s `value: T` matches int
 * — and never float. tc->failed distinguishes "no" from "could not say". */
static bool
meta_field_matches(tc_t *tc, type_t recv, const velo_ast_node_t *field_node,
                   const velo_ast_node_t *want_node)
{
    type_t want;
    if (!fold_type_expr(tc, want_node, &want,
                        "'@has_field' matches a field type — a name like "
                        "'int' or 'Point', a 'List[int]', or a '@typeof(x)'")) {
        return false;
    }
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = recv.sdecl->c;
    type_t have = tc_field_type(tc, field_node);
    tc->tparam_scope = saved;
    /* b comes from tc's binding-scratch pool. */
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, want_node, "out of memory");
        return false;
    }
    int nb = struct_instance_bindings(&recv, b);
    have = subst(tc, have, b, nb);
    tc_bindings_pop(tc);
    if (tc->failed) {
        return false;
    }
    return inst_type_same_refined(&have, &want);
}

/* `@has_field(<type>, "name" [, <type>])` / `@has_method(<type>, "name"
 * [, <sig>])`: fold to whether the type declares that MEMBER. True only for a
 * struct that declares it; every other kind simply has no members (false, not
 * an error) — which is what lets a generic body ask the question of every T
 * without special-casing the non-struct instantiations. The two do not
 * overlap: a field is not a method and a method is not a field. The optional
 * THIRD argument is the TYPE the member must also match — a field's declared
 * type, a method's signature — because a name alone is not "the right
 * member". Declared but different is false, the same as absent; and like a
 * dead `@if` arm, the third argument is folded only when the member exists,
 * so it may itself introspect the very T being asked about.
 *
 * Returns false without an answer when one cannot be given here — a failed
 * operand, or the abstract walk of a generic body (the clone folds it
 * concretely; under `quiet` an unresolved operand marks itself undecidable
 * through meta_arg_type, so check_block declines to guess an `@if` arm). */
static bool
meta_member_value(tc_t *tc, const velo_ast_node_t *meta, bool method, bool *out)
{
    const char *attr = method ? "has_method" : "has_field";
    const char *member = method ? "method" : "field";
    if (fail_if_generic(tc, meta, attr)) {
        return false;
    }
    if (meta->items.count < 2 || meta->items.count > 3) {
        /* Unreachable: the attribute's row bounds the arguments and
         * velo_lang_meta_expr has run — guarded so a table/code drift is a
         * clean error rather than an out-of-bounds read. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@%s' takes a type and a %s "
                "name",
                attr, member);
        return false;
    }
    const velo_ast_node_t *name = meta->items.items[1];
    if (name->kind != VELO_AST_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, name,
                "'@%s' takes the %s name as a string literal", attr, member);
        return false;
    }
    type_t t;
    if (!fold_type_expr(tc, meta->items.items[0], &t,
                        method
                            ? "'@has_method' takes a type first — a name like "
                              "'Point', a 'List[int]', or a '@typeof(x)'"
                            : "'@has_field' takes a type first — a name like "
                              "'Point', a 'List[int]', or a '@typeof(x)'")) {
        return false;
    }
    /* The name is unescaped the way every string literal is, so the lexeme
     * `"x"` and the declared member `x` compare equal. */
    char *sought = NULL;
    size_t len = 0;
    if (!velo_lang_string_unescape(name->text, name->text_len, &sought, &len)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, name, "out of memory");
        return false;
    }
    if (t.kind != TY_STRUCT || t.sdecl == NULL) {
        *out = false;
    } else if (method) {
        const velo_ast_node_t *mdecl =
            method_lookup(t.sdecl, sought, (uint32_t)len);
        *out = mdecl != NULL;
        if (mdecl != NULL && meta->items.count == 3) {
            *out = meta_method_matches(tc, t, mdecl, meta->items.items[2]);
        }
    } else {
        int idx = field_index(t.sdecl, sought, (uint32_t)len);
        *out = idx >= 0;
        if (idx >= 0 && meta->items.count == 3) {
            *out = meta_field_matches(tc, t, t.sdecl->items.items[idx],
                                      meta->items.items[2]);
        }
    }
    free(sought);
    return !tc->failed;
}

/* `@field_type(<type>, "name")`: the declared type of that FIELD, resolved
 * with the struct's type parameters in scope and this instance's arguments
 * substituted (a `Box[int]`'s `value: T` field reads as int) — the same
 * resolution a member access performs. Unlike `@has_field`, asking for the
 * type of a field the struct does not declare is an ERROR: no type could
 * stand in this node's place. Guard with `@if @has_field(...)` where the
 * field is conditional. */
type_t
meta_field_type_value(tc_t *tc, const velo_ast_node_t *meta)
{
    if (fail_if_generic(tc, meta, "field_type")) {
        return scalar(TY_ANY);
    }
    if (meta->items.count != 2) {
        /* Unreachable — the same table-drift guard meta_member_value keeps. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@field_type' takes a type and a field name");
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *name = meta->items.items[1];
    if (name->kind != VELO_AST_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, name,
                "'@field_type' takes the field name as a string literal");
        return scalar(TY_ANY);
    }
    type_t base;
    if (!fold_type_expr(tc, meta->items.items[0], &base,
                        "'@field_type' takes a type first — a name like "
                        "'Point', or a '@typeof(x)'")) {
        return scalar(TY_ANY);
    }
    /* The provisional pass can hold an unresolved (TY_ANY) operand — not a
     * struct, but not an error either; the ANY result keeps the fixpoint
     * moving and the real pass decides. tc_fail is a no-op under quiet, so
     * the one path serves both. */
    if (base.kind != TY_STRUCT || base.sdecl == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@field_type' requires a struct, got %s", tn(base));
        return scalar(TY_ANY);
    }
    char *field = NULL;
    size_t len = 0;
    if (!velo_lang_string_unescape(name->text, name->text_len, &field, &len)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, name, "out of memory");
        return scalar(TY_ANY);
    }
    int idx = field_index(base.sdecl, field, (uint32_t)len);
    if (idx < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, name, "%s has no field '%s'",
                tn(base), field);
        free(field);
        return scalar(TY_ANY);
    }
    free(field);
    /* The member-access recipe (see check_expr's ATTR arm): the field's
     * annotation resolves with the struct's type params in scope, then its
     * type variables take this instance's arguments. */
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = base.sdecl->c;
    type_t ft = tc_field_type(tc, base.sdecl->items.items[idx]);
    tc->tparam_scope = saved;
    /* b comes from tc's binding-scratch pool. */
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
        return scalar(TY_ANY);
    }
    int nb = struct_instance_bindings(&base, b);
    type_t rt = subst(tc, ft, b, nb);
    tc_bindings_pop(tc);
    return rt;
}

/* `@field(<expr>, "name")`: the VALUE of that field of the expression. It folds
 * to the member access `<expr>.name` — the same ATTR node, and the same backend
 * lowering, an ordinary `x.name` produces — so no backend ever sees a meta
 * node. It is how an `@for f in @fields(T):` body reaches a field whose name
 * was not known when the code was written: the loop substitutes each field's
 * name for `f`, so `@field(x, f)` reads as `@field(x, "name")` per iteration.
 *
 * Like `@field_type` (and unlike `@has_field`), naming a field the struct does
 * not declare is an ERROR — no value could stand in this node's place, exactly
 * as for a written `x.z`. */
static type_t
meta_field_value(tc_t *tc, const velo_ast_node_t *meta)
{
    if (fail_if_generic(tc, meta, "field")) {
        return scalar(TY_ANY);
    }
    if (meta->items.count != 2) {
        /* Unreachable — the same table-drift guard meta_member_value keeps. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@field' takes an expression and a field name");
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *name = meta->items.items[1];
    if (name->kind != VELO_AST_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, name,
                "'@field' takes the field name as a string literal");
        return scalar(TY_ANY);
    }
    /* The receiver is TYPED, and it survives the rewrite as the ATTR's base: it
     * is the one argument that is not orphaned. */
    type_t base = check_expr(tc, meta->items.items[0]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    /* A residual TY_ANY is undecidable-for-now under the provisional pass (a
     * forward reference not yet inferred): the flag lets check_block decline to
     * guess, and tc_fail is a no-op there. In the real pass it is an error —
     * no field access can stand on a value of unknown type. */
    if (base.kind == TY_ANY) {
        tc->meta_undecidable = true;
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@field' cannot resolve the type of this expression — "
                "annotate it (or the task it comes from)");
        return scalar(TY_ANY);
    }
    if (base.kind != TY_STRUCT || base.sdecl == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@field' requires a struct, got %s", tn(base));
        return scalar(TY_ANY);
    }
    char *field = NULL;
    size_t len = 0;
    if (!velo_lang_string_unescape(name->text, name->text_len, &field, &len)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, name, "out of memory");
        return scalar(TY_ANY);
    }
    int idx = field_index(base.sdecl, field, (uint32_t)len);
    if (idx < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, name, "%s has no field '%s'",
                tn(base), field);
        free(field);
        return scalar(TY_ANY);
    }
    if (!tc_field_reachable(tc, name, base.sdecl, field, (uint32_t)len)) {
        free(field);
        return scalar(TY_ANY);
    }
    /* The field type resolves the way a member access resolves it — the
     * struct's type params in scope, this instance's arguments substituted. */
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = base.sdecl->c;
    type_t ft = tc_field_type(tc, base.sdecl->items.items[idx]);
    tc->tparam_scope = saved;
    /* b comes from tc's binding-scratch pool. */
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        free(field);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
        return scalar(TY_ANY);
    }
    int nb = struct_instance_bindings(&base, b);
    ft = subst(tc, ft, b, nb);
    tc_bindings_pop(tc);
    if (tc->failed) {
        free(field);
        return scalar(TY_ANY);
    }
    /* The provisional inference walk must not REWRITE: the type it sees may
     * still be widening (see check_block). Its answer is the field type either
     * way. */
    if (tc->quiet) {
        free(field);
        return ft;
    }
    /* Own the field-name lexeme (unquoted, as an ATTR's is) on the program — it
     * exists in no source file, and field_index / the backends read it. */
    const char *owned =
        velo_ast_own_text((velo_ast_node_t *)tc->program, field, len);
    free(field);
    if (owned == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
        return scalar(TY_ANY);
    }
    /* Rewrite the meta node into the ATTR the access spells: the receiver
     * becomes `a` (kept, not orphaned), the string-name argument is orphaned,
     * and the resolved index is recorded the way a member access records it. */
    velo_ast_node_t *recv = meta->items.items[0];
    velo_ast_node_t *w = (velo_ast_node_t *)meta;
    if (!velo_ast_own((velo_ast_node_t *)tc->program,
                      (velo_ast_node_t *)name)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
        return scalar(TY_ANY);
    }
    free((void *)w->items.items);
    w->items = (velo_ast_list_t){0};
    w->kind = VELO_AST_ATTR;
    w->a = recv;
    w->text = owned;
    w->text_len = (uint32_t)len;
    w->flag = false;
    annotate(w, idx); /* the backends read the field by this index */
    return ft;
}

/* Evaluate a compile-time condition — an `@if`'s, or a `@compile_assert`'s
 * (@p what names which, for the error). Foldable: a `@typeof` comparison, a
 * `@has_field` / `@has_method`, a bool literal, and `and` / `or` / `not` of
 * those. NOTHING else — a condition that is merely a runtime expression is an
 * ERROR, not a silent demotion to a runtime `if`, because the whole contract
 * of a compile-time condition is that the untaken side does not exist. */
/* Does this operand make `a == b` a COMPILE-TIME TYPE comparison?
 *
 * A `@`-form always does (`@typeof(x) == int`). So does a node that IS a type
 * — a spelled annotation — which is what an `@for t in @parameter_types(T)`
 * body contains after the unroll substitutes each parameter's type for `t`:
 * the condition the author wrote as `@if t == int` becomes a TYPE node
 * compared with `int`.
 *
 * ONLY ONE SIDE has to qualify, and that is why a BARE IDENT must not — even a
 * builtin type name. A bare ident is syntactically indistinguishable from a
 * variable, and nothing forbids a variable called `range`, `File` or `set`
 * (the reservation at the type-declaration site does not extend to bindings).
 * Admitting them made `@if range == File` over two ordinary int variables fold
 * SILENTLY TO FALSE and take the `@else`, where before it was the correct
 * "an '@if' condition must fold at compile time". Trading a diagnostic for a
 * wrong arm is the worst direction available here, and it bought nothing: the
 * substituted `t` is a TYPE node, so `@if t == int` folds through the arm
 * above with the literal `int` never inspected. */
static bool
meta_cmp_operand(const velo_ast_node_t *e)
{
    if (e == NULL) {
        return false;
    }
    return e->kind == VELO_AST_META || e->kind == VELO_AST_FUNC_TYPE ||
           e->kind == VELO_AST_TYPE || e->kind == VELO_AST_OPTIONAL_TYPE;
}

static bool
fold_meta_cond(tc_t *tc, const velo_ast_node_t *e, bool *out, const char *what)
{
    if (e == NULL || tc->failed) {
        return false;
    }
    if (e->kind == VELO_AST_BOOL) {
        *out = e->flag;
        return true;
    }
    /* A compile-time expression standing AS the condition: `@has_field` /
     * `@has_method` are the bool-valued ones and fold in place; a bare
     * `@typeof` / `@field_type` / `@typename` gets told what it is instead
     * (a type / a string — neither a condition). */
    if (e->kind == VELO_AST_META) {
        velo_lang_meta_expr_t got;
        velo_lang_eval_diag_t d = {0};
        if (!velo_lang_meta_expr(e, &got, &d)) {
            tc_fail(tc, d.error, e, "%s", d.msg);
            return false;
        }
        if (got == VELO_LANG_META_EXPR_HAS_FIELD ||
            got == VELO_LANG_META_EXPR_HAS_METHOD) {
            return meta_member_value(
                tc, e, got == VELO_LANG_META_EXPR_HAS_METHOD, out);
        }
        /* An `@if` condition is folded HERE, not through the expression path —
         * so a bool-valued form must be taught both. Missing this left
         * `@if @is_function(T):` silently not taking its arm while the same
         * expression bound to a `bool` was correct, which is the position the
         * operator is actually FOR. */
        if (got == VELO_LANG_META_EXPR_IS_FUNCTION ||
            got == VELO_LANG_META_EXPR_HAS_SIGNATURE) {
            return meta_function_pred(tc, e, got, out);
        }
        meta_expr_misplaced(tc, e, got, VELO_LANG_META_EXPR_HAS_FIELD);
        return false;
    }
    if (e->kind == VELO_AST_UNARY && e->op == VELO_TOK_KW_NOT) {
        bool v = false;
        if (!fold_meta_cond(tc, e->a, &v, what)) {
            return false;
        }
        *out = !v;
        return true;
    }
    if (e->kind == VELO_AST_BINARY &&
        (e->op == VELO_TOK_KW_AND || e->op == VELO_TOK_KW_OR)) {
        /* An `and` / `or` CHAIN is folded in a loop over its left spine, the
         * leftmost operand first: a 99,000-term `@compile_assert`
         * must not recurse once a term. */
        size_t ns = 0;
        for (const velo_ast_node_t *c = e;
             c != NULL && c->kind == VELO_AST_BINARY &&
             (c->op == VELO_TOK_KW_AND || c->op == VELO_TOK_KW_OR);
             c = c->a) {
            ns++;
        }
        const velo_ast_node_t **spine =
            (const velo_ast_node_t **)malloc(ns * sizeof *spine);
        if (spine == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, e, "out of memory");
            return false;
        }
        const velo_ast_node_t *c = e;
        for (size_t k = 0; k < ns; k++) {
            spine[k] = c;
            c = c->a;
        }
        bool l = false;
        bool ok = fold_meta_cond(tc, c, &l, what);
        for (size_t k = ns; ok && k-- > 0;) {
            /* SHORT-CIRCUIT, like the runtime operators: the side a false
             * `and` (or a true `or`) makes irrelevant is never folded --
             * which is what lets `@has_field(T, "x")` GUARD a
             * `@field_type(T, "x")` that would be an error for the very T
             * the guard excludes. The untaken side is not even validated,
             * exactly as a dead `@if` arm is not checked. */
            if (spine[k]->op == VELO_TOK_KW_AND ? !l : l) {
                continue;
            }
            ok = fold_meta_cond(tc, spine[k]->b, &l, what);
        }
        free((void *)spine);
        if (ok) {
            *out = l;
        }
        return ok;
    }
    /* A CONSTANT INT comparison: `@compile_assert(1 + 2 == 3, ...)`, and since
     * try_fold_int folds `@` forms, also every `@sizeof` comparison whose two
     * sides fold -- `@sizeof(H) == 16`, `@sizeof(H) == 4 + 4` and (new)
     * `@sizeof(H) * 2 == 16`. The `@sizeof` arms further down therefore no
     * longer DECIDE anything; they only report the two shapes this arm
     * declines (see fail_meta_size_cmp).
     *
     * NOT_CONST falls through on purpose -- a runtime expression is still the
     * existing "must fold at compile time" error, raised where it always
     * was. */
    if (e->kind == VELO_AST_BINARY && meta_is_cmp_op(e->op)) {
        int64_t l = 0;
        int64_t r = 0;
        /* LEFT FULLY, THEN RIGHT -- the leftmost fault is the reported
         * one, which is what a reader expects and what HEAD did. Folding
         * both first and choosing afterwards does NOT achieve that: since
         * try_fold_int folds `@` forms, the right operand's `@sizeof`
         * reports EAGERLY as it folds, and tc_fail latches the first
         * message, so `1 // 0 == @sizeof(str)` would blame the @sizeof.
         * Measured: it moved the caret from col 17 to col 27 before this
         * ordering was restored.
         *
         * The offending node comes back through lbad/rbad because the
         * fault may be nested: `@sizeof(H) == 1 + <too big>` must point at
         * the literal, not at the `1` this arm holds. */
        const velo_ast_node_t *lbad = e->a;
        const_fold_t lf = try_fold_int(tc, e->a, &l, &lbad);
        if (report_fold_fault(tc, lf, lbad)) {
            return false;
        }
        const velo_ast_node_t *rbad = e->b;
        const_fold_t rf = try_fold_int(tc, e->b, &r, &rbad);
        if (report_fold_fault(tc, rf, rbad)) {
            return false;
        }
        if (lf == CF_OK && rf == CF_OK) {
            switch (e->op) {
            case VELO_TOK_EQ:
                *out = l == r;
                break;
            case VELO_TOK_NE:
                *out = l != r;
                break;
            case VELO_TOK_LT:
                *out = l < r;
                break;
            case VELO_TOK_LE:
                *out = l <= r;
                break;
            case VELO_TOK_GT:
                *out = l > r;
                break;
            case VELO_TOK_GE:
                *out = l >= r;
                break;
            default:
                /* meta_is_cmp_op is the whitelist and this is the decoder;
                 * they were two arms of ONE switch until the whitelist was
                 * named, and a `default:` that quietly meant `>=` is what
                 * that split costs. MEASURED by a reviewer: adding
                 * VELO_TOK_KW_IN to the predicate made `1 in 99` decode as
                 * `1 >= 99` and fire the user's assert with nothing amiss.
                 * `x in xs` really is a BINARY with that op, so it is a
                 * plausible edit, not a contrived one. */
                assert(false &&
                       "meta_is_cmp_op admitted an operator this switch "
                       "does not decode");
                return false;
            }
            return true;
        }
    }
    /* A SIZE comparison — recognised by a `@sizeof` on either side, the same
     * way the type comparison below is recognised by its own form. This is
     * what makes a layout assertion writable:
     *
     *     @compile_assert(@sizeof(Header) == 16, "Header must stay 16 bytes")
     *
     * Both sides fold to a compile-time int, so the other side is a constant
     * int expression or another `@sizeof` — an ordinary runtime expression is
     * an error here, as everywhere in a compile-time condition. */
    if (e->kind == VELO_AST_BINARY && meta_is_sizeof(e->a) && e->b != NULL) {
        return fail_meta_size_cmp(tc, e);
    }
    if (e->kind == VELO_AST_BINARY && meta_is_sizeof(e->b) && e->a != NULL) {
        return fail_meta_size_cmp(tc, e);
    }
    /* A type comparison — recognised by a `@typeof` on either side, so that an
     * ordinary runtime `==` still gets the "not a compile-time condition" error
     * below rather than having its operands read as type names. */
    if (e->kind == VELO_AST_BINARY &&
        (e->op == VELO_TOK_EQ || e->op == VELO_TOK_NE) &&
        (meta_cmp_operand(e->a) || meta_cmp_operand(e->b))) {
        static const char *const bad_cmp =
            "'@typeof' can only be compared with a type — a name like 'int' "
            "or 'Point', a 'List[int]', or another '@typeof'";
        type_t l;
        type_t r;
        if (!fold_type_expr(tc, e->a, &l, bad_cmp) ||
            !fold_type_expr(tc, e->b, &r, bad_cmp)) {
            return false;
        }
        /* Not `assignable`: `int` and `float` are assignment-compatible one
         * way, but they are not the SAME type, and an arm chosen on that basis
         * would be the wrong arm. Identity is type_same AND the
         * instantiation comparator that also sees refinements, the
         * one @has_field / @has_method with a type already use: `@field_type(S,
         * "v") == int` for a `Pos` field is False, as `@has_field(S, "v", int)`
         * is. The shared type_same stays refinement-blind -- it is the
         * inference fixpoint's notion of change and must not be tightened -- so
         * ONLY this site asks the stricter question. */
        bool same = type_same(&l, &r) && inst_type_same_refined(&l, &r);
        *out = e->op == VELO_TOK_EQ ? same : !same;
        return true;
    }
    /* Sized to fit the longer prefix ("a '@compile_assert' condition") inside
     * VELO_LANG_EVAL_ERROR_MAX — a truncated diagnostic is worse than a terse
     * one, and this message HAS been truncated by growing: naming `@sizeof`
     * cost more than the slack, so "decidable at" became "fold at". It reached
     * 156 of 160 with the longest prefix, at which point the enumeration was
     * OUT OF ROOM: `@is_function` could not be added without truncating, and
     * two more foldable names are coming. So it does not enumerate — it
     * names the two CATEGORIES, which is stable as forms are added and leaves
     * the exhaustive list to docs/lang/README.md's table where it can be
     * complete. Adding the constant-int category kept to that rule rather
     * than enumerating the arithmetic: '@typeof comparison' collapsed into
     * "a '@' form", which it always was, paying for the new category without
     * growing. 132 of 160 with the longest prefix. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
            "%s must fold at compile time: a '@' form, a constant int "
            "comparison, a bool literal, or 'and'/'or'/'not'",
            what);
    return false;
}

/* The CHECKED actions — `@compile_assert(cond, "msg")`. The action pass fired
 * the diagnostics where they were read and only VALIDATED these (their
 * condition needs the type environment; see the `checked` column in meta.c's
 * table); they are evaluated here, in source order, once structs and
 * signatures exist. The condition grammar is `@if`'s; a failure reports the
 * author's message VERBATIM, at the assert's line — the same contract
 * `@compile_error` keeps. On a merged program the loader carried every
 * module's checked actions here (the merge drops the fired ones). */
void
check_assert_actions(tc_t *tc)
{
    const velo_ast_node_t *program = tc->program;
    uint16_t saved_mod = tc->cur_mod;
    for (size_t i = 0; i < program->actions.count && !tc->failed; i++) {
        const velo_ast_node_t *act = program->actions.items[i];
        if (!velo_lang_meta_action_checked(act)) {
            continue; /* a diagnostic action: fired where it was read */
        }
        /* An action's condition names types from the module that wrote it —
         * the loader carries actions from EVERY module, and an assert about a
         * module's own private struct must not require the importer to import
         * it. Restored on every exit below, of which there are several. */
        tc->cur_mod = act->mod_id;
        /* The table demanded two arguments (velo_lang_meta_actions ran before
         * this pass), but which one must be the STRING is this pass's rule —
         * `string_args` cannot say "the second only". */
        if (act->items.count != 2 ||
            act->items.items[1]->kind != VELO_AST_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, act,
                    "'@compile_assert' takes a condition and its message as "
                    "a string literal");
            goto done;
        }
        bool holds = false;
        if (!fold_meta_cond(tc, act->items.items[0], &holds,
                            "a '@compile_assert' condition")) {
            goto done; /* the fold reported why */
        }
        if (holds) {
            continue;
        }
        const velo_ast_node_t *m = act->items.items[1];
        char *msg = NULL;
        size_t len = 0;
        if (!velo_lang_string_unescape(m->text, m->text_len, &msg, &len)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, act, "out of memory");
            goto done;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, act, "%s", msg);
        free(msg);
        goto done;
    }
done:
    tc->cur_mod = saved_mod;
}

/* Fold a `@if` / `@elif` / `@else` chain and return the arm that survives — the
 * first whose condition holds, the trailing `@else` block, or NULL when no arm
 * is taken at all. Sets tc->failed if a condition would not fold. */
velo_ast_node_t *
live_arm(tc_t *tc, velo_ast_node_t *node)
{
    for (velo_ast_node_t *arm = node; arm != NULL;) {
        if (arm->kind != VELO_AST_META_IF) {
            return arm; /* the trailing `@else` block */
        }
        bool taken = false;
        if (!fold_meta_cond(tc, arm->a, &taken, "an '@if' condition")) {
            return NULL;
        }
        if (taken) {
            return arm->b;
        }
        arm = arm->c;
    }
    return NULL;
}

/* Fold the `@if` chain at @p at and SPLICE the live arm's statements into
 * @p block in its place; the rest — conditions, dead arms — are orphaned.
 *
 * The dead arm is never checked, which is the whole point: each arm may assume
 * the types its own condition establishes. And splicing (rather than keeping
 * the node with a "chosen arm" annotation) is what means no backend, no gate,
 * and no emitter has to learn about `@if` at all.
 *
 * `@if` introduces NO SCOPE: its statements land in the enclosing block, so a
 * binding made inside a live arm is visible after it — it is textual inclusion,
 * decided early, not a nested block.
 *
 * Returns false with tc->failed set if the condition would not fold. */
bool
expand_meta_if(tc_t *tc, velo_ast_node_t *block, size_t at)
{
    velo_ast_node_t *node = block->items.items[at];
    velo_ast_node_t *live = live_arm(tc, node);
    if (tc->failed) {
        return false;
    }

    size_t n = live != NULL ? live->items.count : 0;
    size_t need = block->items.count - 1 + n;
    if (need > block->items.cap) {
        /* A pointer-to-pointer array: cast both directions explicitly
         * (clang-tidy flags a multilevel void*<->T** conversion). */
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)block->items.items, need * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return false;
        }
        block->items.items = grown;
        block->items.cap = need;
    }
    /* Open a hole of `n` where the `@if` stood (n may be 0: no arm was taken
     * and there is no `@else`, so the statement simply vanishes). The void
     * casts are explicit for the same reason the realloc's are. */
    memmove((void *)&block->items.items[at + n],
            (const void *)&block->items.items[at + 1],
            (block->items.count - at - 1) * sizeof(velo_ast_node_t *));
    for (size_t i = 0; i < n; i++) {
        block->items.items[at + i] = live->items.items[i];
    }
    block->items.count = need;

    /* The spliced statements now belong to the enclosing block, so unhook them
     * from the arm before the `@if` — and with it every dead arm — leaves the
     * tree. It is ORPHANED, not freed: recorded rtypes (and any later pass)
     * can hold a node inside a condition, and a subtree that is expanded away
     * is exactly the kind a later pass forgets it still points into. */
    if (live != NULL) {
        free((void *)live->items.items);
        live->items.items = NULL;
        live->items.count = 0;
        live->items.cap = 0;
    }
    if (!velo_ast_own((velo_ast_node_t *)tc->program, node)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    return true;
}

/* The TYPE twin of subst_loop_var: replace each occurrence of the loop
 * variable with a spelled type ANNOTATION rather than a string lexeme.
 *
 * It adopts the annotation WHOLE — kind, text, `a` and items — for the reason
 * meta_spell_type records: the KIND is part of a spelling (a function type is
 * a FUNC_TYPE node, not a named one), so copying only the fields a named type
 * happens to use silently produces a nameless node that re-resolution then
 * rejects as `unknown type ''`. Each site gets its OWN clone, since they
 * become independent nodes in the unrolled body. */
typedef struct {
    tc_t *tc;
    const char *var;
    uint32_t var_len;
    const velo_ast_node_t *spelled;
} loop_type_walk_t;

static velo_ast_visit_t
subst_loop_type_visit(velo_ast_node_t **slot, void *ctx)
{
    const loop_type_walk_t *w = ctx;
    tc_t *tc = w->tc;
    velo_ast_node_t *node = *slot;
    const char *var = w->var;
    uint32_t var_len = w->var_len;
    /* BOTH SPELLINGS OF A REFERENCE. In an expression the loop variable parses
     * as an IDENT; in a TYPE POSITION (`v: t = 0`) the parser has already built
     * a VELO_AST_TYPE named `t`, and matching only the first left annotating
     * with `t` failing as `unknown type 't'` while the doc claimed it worked.
     * The extra conditions keep the TYPE arm to a BARE name: a `List[t]` node
     * is itself a TYPE whose text is `list`, and its `t` is an item this walk
     * reaches on its own. */
    if ((node->kind == VELO_AST_IDENT ||
         (node->kind == VELO_AST_TYPE && node->items.count == 0 &&
          node->a == NULL)) &&
        node->text_len == var_len && memcmp(node->text, var, var_len) == 0) {
        velo_ast_node_t *c = velo_ast_clone(w->spelled);
        if (c == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return VELO_AST_VISIT_STOP;
        }
        node->kind = c->kind;
        node->items = c->items;
        node->a = c->a;
        node->text = c->text;
        node->text_len = c->text_len;
        node->flag = false;
        if (c->kind == VELO_AST_FUNC_TYPE) {
            node->aux = c->aux;   /* its `mut` positions */
            node->ival = c->ival; /* its effects */
        }
        c->items = (velo_ast_list_t){0};
        c->a = NULL;
        /* The adoption above takes `items` and `a`; velo_ast_clone deep-copies
         * `b`, `c` and `metas` too, and freeing the shell would DROP them. No
         * spelling type_to_annotation produces uses those slots, so this holds
         * today — assert it rather than rely on it, because a future spelling
         * that did would leak them AND yield a wrong type with no diagnostic.
         */
        assert(c->b == NULL && c->c == NULL && c->metas.count == 0);
        free(c); /* a shell: its children moved onto the rewritten node */
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subst_loop_type(tc_t *tc, velo_ast_node_t *node, const char *var,
                uint32_t var_len, const velo_ast_node_t *spelled)
{
    loop_type_walk_t w = {tc, var, var_len, spelled};
    return !velo_ast_visit_slots(&node, subst_loop_type_visit, &w);
}

/* Rewrite every IDENT reference to the `@for` loop variable @p var in the
 * cloned body @p node into the STRING literal @p quoted (the current field's
 * name, quotes included and owned by the program). Textual, like a macro:
 * `@for` introduces no scope, so a reference anywhere in the body becomes the
 * name — `@field(x, f)` reads as `@field(x, "name")`, `print(f)` as
 * `print("name")`. An IDENT is a leaf, so the in-place kind change orphans no
 * children. */
typedef struct {
    const char *var;
    uint32_t var_len;
    const char *quoted;
    uint32_t quoted_len;
} loop_var_walk_t;

static velo_ast_visit_t
subst_loop_var_visit(velo_ast_node_t **slot, void *ctx)
{
    const loop_var_walk_t *w = ctx;
    velo_ast_node_t *node = *slot;
    if (node->kind == VELO_AST_IDENT && node->text_len == w->var_len &&
        memcmp(node->text, w->var, w->var_len) == 0) {
        node->kind = VELO_AST_STRING;
        node->text = w->quoted;
        node->text_len = w->quoted_len;
        node->flag = false; /* not an f-string */
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
subst_loop_var(velo_ast_node_t *node, const char *var, uint32_t var_len,
               const char *quoted, uint32_t quoted_len)
{
    loop_var_walk_t w = {var, var_len, quoted, quoted_len};
    (void)velo_ast_visit_slots(&node, subst_loop_var_visit, &w);
}

/* Unroll the `@for` at @p at: enumerate the `@fields(T)` struct's fields and
 * SPLICE a clone of the body into @p block per field, `f` substituted by the
 * field's name. Like expand_meta_if, this leaves no meta node for any backend,
 * and orphans the `@for` node (recorded rtypes may point into a subtree that is
 * expanded away). Returns false with tc->failed set if `@fields(T)` will not
 * fold.
 *
 * `@for` introduces NO SCOPE: the field bodies land directly in the enclosing
 * block (textual inclusion, like `@if`), so an accumulator declared before the
 * loop is visible in every iteration, and a binding declared IN the body
 * redeclares across iterations (an ordinary error). */
bool
expand_meta_for(tc_t *tc, velo_ast_node_t *block, size_t at)
{
    velo_ast_node_t *node = block->items.items[at];
    velo_ast_node_t *iter = node->b;

    /* The iterable must be a `@fields(T)` or a `@parameter_types(T)` — the
     * parser admits any `@name(...)` after `in`, so the one message about what
     * `@for` iterates lives here, and it names BOTH forms. A
     * malformed `@fields` (unknown attr, bad arity) surfaces the surface
     * layer's own precise message; a well-formed OTHER meta expression gets the
     * general one. */
    velo_lang_meta_expr_t got;
    velo_lang_eval_diag_t d = {0};
    if (iter == NULL || iter->kind != VELO_AST_META) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, iter != NULL ? iter : node,
                "'@for' iterates a '@fields(T)' or a "
                "'@parameter_types(T)'");
        return false;
    }
    if (!velo_lang_meta_expr(iter, &got, &d)) {
        tc_fail(tc, d.error, iter, "%s", d.msg);
        return false;
    }
    if (got != VELO_LANG_META_EXPR_FIELDS &&
        got != VELO_LANG_META_EXPR_PARAMETER_TYPES) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, iter,
                "'@for' iterates a '@fields(T)' or a "
                "'@parameter_types(T)'");
        return false;
    }
    const bool params = got == VELO_LANG_META_EXPR_PARAMETER_TYPES;
    const char *attr = params ? "parameter_types" : "fields";
    if (fail_if_generic(tc, iter, attr)) {
        return false;
    }
    type_t base;
    if (!fold_type_expr(tc, iter->items.items[0], &base,
                        params ? "'@parameter_types' takes a function type — "
                                 "a '(int) -> int', or a '@typeof(f)'"
                               : "'@fields' takes a type — a name like "
                                 "'Point', or a '@typeof(x)'")) {
        return false;
    }
    /* BOTH FORMS UNROLL A LIST OF NAMES; they differ only in where the names
     * come from — a struct's fields, or a function type's parameters. The
     * declaration holding them is resolved here so the loop below is one
     * copy. */
    const velo_ast_node_t *sdecl = NULL;
    if (params) {
        if (base.kind != TY_FUNC) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, iter,
                    "'@parameter_types' requires a function type, got %s",
                    tn(base));
            return false;
        }
        if (base.sig == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, iter,
                    "'@parameter_types' of the opaque 'Func' is unknown — it "
                    "carries no signature");
            return false;
        }
        /* NO declaration is needed: unlike a parameter NAME, every function
         * type HAS parameter types — `(int) -> int` carries them even though
         * it names nothing. That totality is why this form was built and the
         * name-yielding one was dropped: it works on the annotation-derived
         * types a generic actually sees. */
        sdecl = NULL;
    } else {
        if (base.kind != TY_STRUCT || base.sdecl == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, iter,
                    "'@fields' requires a struct, got %s", tn(base));
            return false;
        }
        sdecl = base.sdecl;
    }
    const velo_ast_node_t *body = node->c;

    /* Build the unrolled statement list: each field's body clone, `f` replaced
     * by the field name, the statements collected in field order. The list is
     * reserved to its EXACT final size up front — every clone has the body's
     * statement count — so the per-field stores below never reallocate and thus
     * never fail partway through a field (which would leave `gen` sharing
     * statement pointers with a clone shell it also has to free). With that, on
     * every error path `gen` SOLELY owns whatever it has collected, and
     * ast_list_free reclaims it cleanly. */
    size_t bodyn = body != NULL ? body->items.count : 0;
    velo_ast_list_t gen = {0};
    size_t nitems = params ? (size_t)base.sig->nparams : sdecl->items.count;
    size_t total = nitems * bodyn;
    if (total > 0) {
        gen.items =
            (velo_ast_node_t **)malloc(total * sizeof(velo_ast_node_t *));
        if (gen.items == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return false;
        }
        gen.cap = total;
    }
    for (size_t fi = 0; fi < nitems; fi++) {
        if (params) {
            /* A TYPE per iteration, spelled as an annotation and adopted whole
             * — so the body may compare it (`@if t == int`) or annotate with
             * it, exactly as a hand-written type would. */
            velo_ast_node_t *spelled = type_to_annotation(
                tc, base.sig->params[fi], iter->line, iter->col);
            if (spelled == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, iter,
                        "'@parameter_types' cannot name parameter %zu's type "
                        "— it has no spelling as an annotation",
                        fi + 1);
                ast_list_free(&gen);
                return false;
            }
            velo_ast_node_t *cb = velo_ast_clone(body);
            if (cb == NULL ||
                !subst_loop_type(tc, cb, node->text, node->text_len, spelled)) {
                if (cb == NULL) {
                    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node,
                            "out of memory");
                }
                velo_ast_free(cb);
                velo_ast_free(spelled);
                ast_list_free(&gen);
                return false;
            }
            velo_ast_free(spelled);
            /* An explicit check, NOT an assert: the reservation guarantees the
             * capacity, but an assert compiles out under NDEBUG and would turn
             * a reservation/clone drift into a Release-mode out-of-bounds
             * write. It also proves to the analyzer that a store is reached
             * only when gen.cap > 0, i.e. gen.items was allocated. Same form
             * as the fields arm below, deliberately. */
            for (size_t bi = 0; bi < cb->items.count; bi++) {
                if (gen.count >= gen.cap) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "internal: '@for' unroll exceeded its reservation");
                    velo_ast_free(cb);
                    ast_list_free(&gen);
                    return false;
                }
                gen.items[gen.count++] = cb->items.items[bi];
            }
            /* The statements now live in `gen`; detach them from the clone
             * shell (shallow) and free the empty BLOCK shell. The array itself
             * is freed HERE — zeroing `items` first would hide it from
             * velo_ast_free, which is a per-iteration leak (MEASURED with
             * LSan: 24 bytes per 3-parameter unroll of a 1-statement body). */
            free((void *)cb->items.items);
            cb->items = (velo_ast_list_t){0};
            velo_ast_free(cb);
            continue;
        }
        const velo_ast_node_t *fld = sdecl->items.items[fi];
        /* The field name as a STRING lexeme — quotes included, as every STRING
         * node's is, owned by the program (it exists in no source file). A
         * field name is an identifier, so nothing in it needs escaping. */
        size_t qn = (size_t)fld->text_len + 2;
        char *q = malloc(qn + 1);
        if (q == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            ast_list_free(&gen);
            return false;
        }
        q[0] = '"';
        memcpy(q + 1, fld->text, fld->text_len);
        q[qn - 1] = '"';
        q[qn] = '\0';
        const char *quoted =
            velo_ast_own_text((velo_ast_node_t *)tc->program, q, qn);
        free(q);
        velo_ast_node_t *cb = quoted != NULL ? velo_ast_clone(body) : NULL;
        if (cb == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            ast_list_free(&gen);
            return false;
        }
        subst_loop_var(cb, node->text, node->text_len, quoted, (uint32_t)qn);
        /* Pure stores: the reservation above guarantees the capacity (each
         * clone has the body's statement count). The bound is asserted so a
         * reservation/clone drift is a clean internal error, not an overflow —
         * and it proves to the analyzer that a store is reached only when
         * gen.cap > 0, i.e. gen.items was allocated. */
        for (size_t j = 0; j < cb->items.count; j++) {
            if (gen.count >= gen.cap) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "internal: '@for' unroll exceeded its reservation");
                velo_ast_free(cb);
                ast_list_free(&gen);
                return false;
            }
            gen.items[gen.count++] = cb->items.items[j];
        }
        /* The statements now live in `gen`; detach them from the clone shell
         * (shallow) and free the empty BLOCK shell. */
        free((void *)cb->items.items);
        cb->items = (velo_ast_list_t){0};
        velo_ast_free(cb);
    }

    /* Splice `gen` into the enclosing block where the `@for` stood — the same
     * grow / memmove / copy as expand_meta_if, with `n = gen.count` (0 for a
     * field-less struct: the statement simply vanishes). */
    size_t n = gen.count;
    size_t need = block->items.count - 1 + n;
    if (need > block->items.cap) {
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)block->items.items, need * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            /* Nothing has moved into the block yet, so `gen` still solely owns
             * every collected statement. */
            ast_list_free(&gen);
            return false;
        }
        block->items.items = grown;
        block->items.cap = need;
    }
    memmove((void *)&block->items.items[at + n],
            (const void *)&block->items.items[at + 1],
            (block->items.count - at - 1) * sizeof(velo_ast_node_t *));
    for (size_t k = 0; k < n; k++) {
        block->items.items[at + k] = gen.items[k];
    }
    block->items.count = need;
    free((void *)gen.items); /* the statements now belong to the block */

    /* Orphan the `@for` node — its `@fields` iterable and its ORIGINAL body go
     * with it (the clones are distinct nodes, now owned by the block) — onto
     * the program: a subtree expanded away is exactly the kind a later pass
     * forgets it still points into. */
    if (!velo_ast_own((velo_ast_node_t *)tc->program, node)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    return true;
}
