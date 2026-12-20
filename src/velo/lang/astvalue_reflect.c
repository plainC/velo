/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file astvalue_reflect.c
 * @brief The `ast` bridge, reflect half: velo_ast_node_t -> `ast` values.
 *
 * Expr / Stmt / Type / Pattern / List reflection into the curated `ast`
 * stdlib module's structs, and the public velo_astvalue_reflect_* entry points.
 * Field-index coupling with ast.velo is stated once, in astvalue.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/astvalue.h"
#include "velo/lang/astvalue_internal.h"
#include "velo/lang/list.h"
#include "velo/lang/slot.h" /* velo_lang_cell_of / _slot_is_cell (the sum cell) */
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* the field kinds (velo_lang_type_kind_t) */

/* ---------------------------------------------------------------------- *
 * REFLECT: velo_ast_node_t -> Expr / Stmt / List[Expr] / List[Stmt] / Type.
 * ---------------------------------------------------------------------- */

/* The member struct an `Expr` / `Stmt` node reflects to (reflect_expr /
 * reflect_stmt widen it into the sum's cell). */
static bool reflect_expr_member(velo_astvalue_ctx_t *ctx,
                                const velo_astvalue_decls_t *decls,
                                struct velo_lang_struct_pool *spool,
                                struct velo_lang_list_pool *lpool,
                                struct velo_lang_string_pool *strpool,
                                const velo_ast_node_t *node,
                                struct velo_lang_struct **out);

static bool reflect_stmt_member(velo_astvalue_ctx_t *ctx,
                                const velo_astvalue_decls_t *decls,
                                struct velo_lang_struct_pool *spool,
                                struct velo_lang_list_pool *lpool,
                                struct velo_lang_string_pool *strpool,
                                const velo_ast_node_t *node,
                                struct velo_lang_struct **out);

/* An `Expr` value: the member struct as the sum's cell. */
static bool
reflect_expr(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
             struct velo_lang_struct_pool *spool,
             struct velo_lang_list_pool *lpool,
             struct velo_lang_string_pool *strpool, const velo_ast_node_t *node,
             velo_lang_cell_t *out)
{
    struct velo_lang_struct *m;
    if (!reflect_expr_member(ctx, decls, spool, lpool, strpool, node, &m)) {
        return false;
    }
    *out = astval_sum_of(m);
    return true;
}

/* A `Stmt` value: the member struct as the sum's cell. */
static bool
reflect_stmt(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
             struct velo_lang_struct_pool *spool,
             struct velo_lang_list_pool *lpool,
             struct velo_lang_string_pool *strpool, const velo_ast_node_t *node,
             velo_lang_cell_t *out)
{
    struct velo_lang_struct *m;
    if (!reflect_stmt_member(ctx, decls, spool, lpool, strpool, node, &m)) {
        return false;
    }
    *out = astval_sum_of(m);
    return true;
}

static bool reflect_type(velo_astvalue_ctx_t *ctx,
                         const velo_astvalue_decls_t *decls,
                         struct velo_lang_struct_pool *spool,
                         struct velo_lang_list_pool *lpool,
                         struct velo_lang_string_pool *strpool,
                         const velo_ast_node_t *node,
                         struct velo_lang_struct **out);

static bool
reflect_opaque(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
               struct velo_lang_struct_pool *spool,
               struct velo_lang_list_pool *lpool,
               struct velo_lang_string_pool *strpool,
               const velo_ast_node_t *node, struct velo_lang_struct **out)
{
    int64_t handle = astval_opaque_register(ctx, node);
    if (handle < 0) {
        return false;
    }
    if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                    VELO_ASTVAL_OPAQUE, 1, out)) {
        return false;
    }
    astval_fset_int(*out, 0, handle);
    return true;
}

/* Builds a `List[Expr]` value from `items` (a `velo_ast_list_t` of
 * expression-position nodes), reflecting each element in order -- the same
 * shape reflect_type uses for `Type.args: List[Type]`. */
static bool
reflect_expr_list_from(velo_astvalue_ctx_t *ctx,
                       const velo_astvalue_decls_t *decls,
                       struct velo_lang_struct_pool *spool,
                       struct velo_lang_list_pool *lpool,
                       struct velo_lang_string_pool *strpool,
                       const velo_ast_list_t *items,
                       struct velo_lang_list **out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, items->count, ASTVAL_LIST_OF_SUM);
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < items->count; i++) {
        velo_lang_cell_t elem;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, items->items[i],
                          &elem)) {
            return false;
        }
        velo_lang_list_set_cell(list, i, elem);
    }
    *out = list;
    return true;
}

/* Reflects only the POSITIONAL (non-KWARG) elements of `items` as a
 * `List[Expr]` -- `Call`/`Meta`'s own `args`, whose
 * KEYWORD elements are threaded OUT into a separate `List[KwArg]` by
 * reflect_kwarg_list_from, below, instead of declining the whole node to
 * Opaque the way an earlier cut of this file did. */
static bool
reflect_expr_list_positional(velo_astvalue_ctx_t *ctx,
                             const velo_astvalue_decls_t *decls,
                             struct velo_lang_struct_pool *spool,
                             struct velo_lang_list_pool *lpool,
                             struct velo_lang_string_pool *strpool,
                             const velo_ast_list_t *items,
                             struct velo_lang_list **out)
{
    size_t n = 0;
    for (size_t i = 0; i < items->count; i++) {
        if (items->items[i] == NULL ||
            items->items[i]->kind != VELO_AST_KWARG) {
            n++;
        }
    }
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, n, ASTVAL_LIST_OF_SUM);
    if (list == NULL) {
        return false;
    }
    size_t w = 0;
    for (size_t i = 0; i < items->count; i++) {
        const velo_ast_node_t *it = items->items[i];
        if (it != NULL && it->kind == VELO_AST_KWARG) {
            continue;
        }
        velo_lang_cell_t elem;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, it, &elem)) {
            return false;
        }
        velo_lang_list_set_cell(list, w, elem);
        w++;
    }
    *out = list;
    return true;
}

/* The twin of reflect_expr_list_positional, above: reflects only the
 * KEYWORD (VELO_AST_KWARG) elements of `items` as a `List[KwArg]`
 * (text=name, a=value, per ast.h's own VELO_AST_KWARG doc). */
static bool
reflect_kwarg_list_from(velo_astvalue_ctx_t *ctx,
                        const velo_astvalue_decls_t *decls,
                        struct velo_lang_struct_pool *spool,
                        struct velo_lang_list_pool *lpool,
                        struct velo_lang_string_pool *strpool,
                        const velo_ast_list_t *items,
                        struct velo_lang_list **out)
{
    size_t n = 0;
    for (size_t i = 0; i < items->count; i++) {
        if (items->items[i] != NULL &&
            items->items[i]->kind == VELO_AST_KWARG) {
            n++;
        }
    }
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, n, ASTVAL_LIST_OF_STRUCT);
    if (list == NULL) {
        return false;
    }
    size_t w = 0;
    for (size_t i = 0; i < items->count; i++) {
        const velo_ast_node_t *it = items->items[i];
        if (it == NULL || it->kind != VELO_AST_KWARG) {
            continue;
        }
        struct velo_lang_string *name_val;
        if (!astval_mk_str_value(strpool, it->text, it->text_len, &name_val)) {
            return false;
        }
        velo_lang_cell_t value_val;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, it->a,
                          &value_val)) {
            return false;
        }
        struct velo_lang_struct *elem;
        if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_KWARG, 2,
                                    &elem)) {
            return false;
        }
        astval_fset_str(elem, 0, name_val);
        astval_fset_sum(elem, 1, value_val);
        velo_lang_list_set(list, w, velo_lang_struct_value(elem));
        w++;
    }
    *out = list;
    return true;
}

/* The `Stmt` twin of reflect_expr_list_from -- builds a `List[Stmt]`. */
static bool
reflect_stmt_list_from(velo_astvalue_ctx_t *ctx,
                       const velo_astvalue_decls_t *decls,
                       struct velo_lang_struct_pool *spool,
                       struct velo_lang_list_pool *lpool,
                       struct velo_lang_string_pool *strpool,
                       const velo_ast_list_t *items,
                       struct velo_lang_list **out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, items->count, ASTVAL_LIST_OF_SUM);
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < items->count; i++) {
        velo_lang_cell_t elem;
        if (!reflect_stmt(ctx, decls, spool, lpool, strpool, items->items[i],
                          &elem)) {
            return false;
        }
        velo_lang_list_set_cell(list, i, elem);
    }
    *out = list;
    return true;
}

/* A one-element `List[Stmt]`: used for the `elif` -> one-element else_body
 * case (see If's reflect arm, and the doc comment on `ast.velo`'s `If`). */
static bool
reflect_stmt_singleton(velo_astvalue_ctx_t *ctx,
                       const velo_astvalue_decls_t *decls,
                       struct velo_lang_struct_pool *spool,
                       struct velo_lang_list_pool *lpool,
                       struct velo_lang_string_pool *strpool,
                       const velo_ast_node_t *node, struct velo_lang_list **out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, 1, ASTVAL_LIST_OF_SUM);
    if (list == NULL) {
        return false;
    }
    velo_lang_cell_t elem;
    if (!reflect_stmt(ctx, decls, spool, lpool, strpool, node, &elem)) {
        return false;
    }
    velo_lang_list_set_cell(list, 0, elem);
    *out = list;
    return true;
}

/* Type fields, index order: 0 name (str), 1 args (List[Type]), 2 extents
 * (List[Expr], docs/tensor-macro-design.md DEC-TM-6). Type
 * is an ORDINARY recursive struct (not a sum member), so `List[Type]` is
 * the natural, natively-lowering shape here (see ast.velo's Type doc).
 *
 * A bracket argument is classified by its OWN node kind, never by the
 * enclosing type's name (the parser admits a value bracket argument on ANY
 * type name -- see parse_type's own comment -- so it is the CHECKER, not
 * the parser, that gives `Tensor`/`Array` their distinct meanings):
 *   - VELO_AST_TYPE -- a nested type, appended to `args` exactly as before
 *     `extents` existed.
 *   - VELO_AST_LIST -- a bracketed SHAPE list (`Tensor[F32, [2, 3]]`'s own
 *     `[2, 3]`): its elements are extent EXPRESSIONS, each reflected via
 *     reflect_expr (an Int, a T4b dimension-variable Ident, a folded
 *     Binary, ...) and appended to `extents` -- never wrapped in a nested
 *     `Type`, which is what made an extent unreadable before this field
 *     existed. `extents`'s own non-emptiness is the signal reify_type
 *     reads to re-wrap them in a fresh VELO_AST_LIST -- see its comment.
 *   - anything else (a bare, unbracketed extent like `Array[F32, 8]`'s
 *     `8`, or an uncurated bracket kwarg like `device=host`) -- UNCHANGED:
 *     still walked via reflect_type into `args`, the same lossy-but-present
 *     reading this function has always given it. `Array` and `Tensor` are
 *     semantically DIFFERENT surfaces (the checker refuses a bracketed
 *     shape list on `Array`: "an Array takes a LENGTH, not a shape list"),
 *     so a bare extent must never be folded into `extents` -- neither
 *     spelling reifies back to a real annotation TODAY (`Array[F32, 8]`
 *     still reifies to a bogus `Type("8", [])`, unfixed by this slice: a
 *     separate, pre-existing gap), but folding them together would
 *     additionally erase the one distinction a future fix would need. */
static bool
reflect_type(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
             struct velo_lang_struct_pool *spool,
             struct velo_lang_list_pool *lpool,
             struct velo_lang_string_pool *strpool, const velo_ast_node_t *node,
             struct velo_lang_struct **out)
{
    /* `T | None` reflects as the held type with `nullable` (field 8) set. */
    if (node != NULL && node->kind == VELO_AST_OPTIONAL_TYPE) {
        if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a, out)) {
            return false;
        }
        astval_fset_bool(*out, 8, true);
        return true;
    }
    /* `T ! E1 | E2` (a RETURN annotation) is a VELO_AST_ERRUNION_TYPE, not a
     * plain VELO_AST_TYPE -- `a` is the ok type, `items` the declared error
     * type names (ast.h's own doc). Reflect the ok type `node->a` as the
     * Type value proper, then splice the error names into its `errors`
     * field before returning -- never fall through to the
     * generic path below, which would read THIS node's own (empty)
     * `text`/`items` instead and silently misreflect the whole annotation
     * (see ast.velo's `Type.errors` doc for what that looked like). */
    if (node != NULL && node->kind == VELO_AST_ERRUNION_TYPE) {
        if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a, out)) {
            return false;
        }
        struct velo_lang_list *errors =
            velo_lang_list_new(lpool, node->items.count, ASTVAL_LIST_OF_STRUCT);
        if (errors == NULL) {
            return false;
        }
        for (size_t i = 0; i < node->items.count; i++) {
            struct velo_lang_struct *ev;
            if (!reflect_type(ctx, decls, spool, lpool, strpool,
                              node->items.items[i], &ev)) {
                return false;
            }
            velo_lang_list_set(errors, i, velo_lang_struct_value(ev));
        }
        astval_fset_list(*out, 3, errors);
        return true;
    }
    /* `(T0, T1) -> R` (a function-typed value, e.g. a protocol method's
     * parameter `h: (Request) -> Response`) is a VELO_AST_FUNC_TYPE, not a
     * plain VELO_AST_TYPE -- `items` are the parameter types, `a` the return
     * type (ast.h's own doc). Reflect the parameter types into `args`
     * (reusing the field -- a function type has no other use for generic
     * arguments) and the return type into `func_ret`'s single element;
     * never fall through to the generic path below, which
     * would misread `items` as generic ARGS of a nameless type and drop the
     * return type entirely -- the exact same misreading `errors` fixes for
     * ERRUNION_TYPE, see ast.velo's `Type.is_func`/`func_ret` doc. */
    if (node != NULL && node->kind == VELO_AST_FUNC_TYPE) {
        struct velo_lang_list *params =
            velo_lang_list_new(lpool, node->items.count, ASTVAL_LIST_OF_STRUCT);
        if (params == NULL) {
            return false;
        }
        for (size_t i = 0; i < node->items.count; i++) {
            struct velo_lang_struct *pv;
            if (!reflect_type(ctx, decls, spool, lpool, strpool,
                              node->items.items[i], &pv)) {
                return false;
            }
            velo_lang_list_set(params, i, velo_lang_struct_value(pv));
        }
        struct velo_lang_struct *ret_val;
        if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a,
                          &ret_val)) {
            return false;
        }
        struct velo_lang_list *func_ret =
            velo_lang_list_new(lpool, 1, ASTVAL_LIST_OF_STRUCT);
        if (func_ret == NULL) {
            return false;
        }
        velo_lang_list_set(func_ret, 0, velo_lang_struct_value(ret_val));
        struct velo_lang_string *empty_name;
        if (!astval_mk_str_value(strpool, "", 0, &empty_name)) {
            return false;
        }
        /* Three empty lists, not one shared: `extents` is a List[Expr]
         * (a SUM stamp), `errors`/`qualifier` List[Type]s, and a list is
         * mutable -- one value shared by three fields would alias them. */
        struct velo_lang_list *empty_extents;
        struct velo_lang_list *empty_errors;
        struct velo_lang_list *empty_qualifier;
        if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                        &empty_extents) ||
            !astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_STRUCT,
                                        &empty_errors) ||
            !astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_STRUCT,
                                        &empty_qualifier)) {
            return false;
        }
        if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_TYPE, 9, out)) {
            return false;
        }
        astval_fset_str(*out, 0, empty_name);
        astval_fset_list(*out, 1, params);
        astval_fset_list(*out, 2, empty_extents);
        astval_fset_list(*out, 3, empty_errors);
        astval_fset_list(*out, 4, empty_qualifier);
        astval_fset_bool(*out, 5, true); /* is_func */
        astval_fset_list(*out, 6, func_ret);
        astval_fset_bool(*out, 7, false); /* is_shared */
        astval_fset_bool(*out, 8, false); /* nullable */
        return true;
    }
    const char *name = node != NULL ? node->text : NULL;
    size_t name_len = node != NULL ? node->text_len : 0;
    size_t nitems = node != NULL ? node->items.count : 0;

    size_t nargs = 0;
    size_t nextents = 0;
    for (size_t i = 0; i < nitems; i++) {
        const velo_ast_node_t *item = node->items.items[i];
        if (item != NULL && item->kind == VELO_AST_LIST) {
            nextents += item->items.count;
        } else {
            nargs++;
        }
    }

    struct velo_lang_list *args =
        velo_lang_list_new(lpool, nargs, ASTVAL_LIST_OF_STRUCT);
    struct velo_lang_list *extents =
        velo_lang_list_new(lpool, nextents, ASTVAL_LIST_OF_SUM);
    if (args == NULL || extents == NULL) {
        return false;
    }
    size_t argi = 0;
    size_t exti = 0;
    for (size_t i = 0; i < nitems; i++) {
        const velo_ast_node_t *item = node->items.items[i];
        if (item != NULL && item->kind == VELO_AST_LIST) {
            for (size_t j = 0; j < item->items.count; j++) {
                velo_lang_cell_t ev;
                if (!reflect_expr(ctx, decls, spool, lpool, strpool,
                                  item->items.items[j], &ev)) {
                    return false;
                }
                velo_lang_list_set_cell(extents, exti++, ev);
            }
        } else {
            struct velo_lang_struct *arg;
            if (!reflect_type(ctx, decls, spool, lpool, strpool, item, &arg)) {
                return false;
            }
            velo_lang_list_set(args, argi++, velo_lang_struct_value(arg));
        }
    }
    struct velo_lang_string *name_val;
    if (!astval_mk_str_value(strpool, name, name_len, &name_val)) {
        return false;
    }
    struct velo_lang_list *errors_val;
    if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_STRUCT,
                                    &errors_val)) {
        return false;
    }
    /* `qualifier`, field 4: a dotted type `module.Name`
     * stores the module name as a child TYPE in `node->a` (parser.c's own
     * comment); reflect it into a one-element list, mirroring `errors`'s
     * 0-or-1 idiom, rather than falling silently to "no qualifier" the way
     * every reflect_type call before this field existed did. */
    struct velo_lang_list *qualifier_val;
    if (node != NULL && node->a != NULL) {
        struct velo_lang_struct *qv;
        if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a, &qv)) {
            return false;
        }
        struct velo_lang_list *qlist =
            velo_lang_list_new(lpool, 1, ASTVAL_LIST_OF_STRUCT);
        if (qlist == NULL) {
            return false;
        }
        velo_lang_list_set(qlist, 0, velo_lang_struct_value(qv));
        qualifier_val = qlist;
    } else if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_STRUCT,
                                           &qualifier_val)) {
        return false;
    }
    if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_TYPE, 9, out)) {
        return false;
    }
    astval_fset_str(*out, 0, name_val);
    astval_fset_list(*out, 1, args);
    astval_fset_list(*out, 2, extents);
    astval_fset_list(*out, 3,
                     errors_val); /* overwritten by the ERRUNION_TYPE arm
                                   * above when this type IS fallible */
    astval_fset_list(*out, 4, qualifier_val);
    astval_fset_bool(*out, 5, false); /* is_func */
    struct velo_lang_list *func_ret;
    if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_STRUCT, &func_ret)) {
        return false;
    }
    astval_fset_list(*out, 6, func_ret);                   /* func_ret */
    astval_fset_bool(*out, 7, node != NULL && node->flag); /* is_shared */
    astval_fset_bool(*out, 8, false);                      /* nullable */
    return true;
}

/* ---------------------------------------------------------------------- *
 * Item-macro (macro system S4, docs/macros-design.md DEC-MACRO-6) REFLECT:
 * velo_ast_node_t (a VELO_AST_STRUCT_DECL and its VELO_AST_FIELD children) ->
 * StructDecl / List[Field]. Structural only -- a field's `type_ann` reflects
 * its SYNTACTIC annotation (reflect_type, above), never a resolved type: an
 * item macro runs in the pre-Pass-1 synthesis band, before any type is
 * resolved, so there is no resolved type here to reflect even if this
 * wanted one. INPUT-only direction (see astvalue.h): there is no
 * reify_structdecl / reify_field, ever -- StructDecl.name/reflect_field_list
 * are never fed back through this marshaller.
 * ---------------------------------------------------------------------- */

/* Field fields, index order: 0 name, 1 type_ann. Builds a `List[Field]` from
 * `sd`'s own `items` (VELO_AST_FIELD nodes), mirroring reflect_expr_list_
 * from's shape exactly -- Field is an ordinary (non-sum) struct, so this
 * needs no sum-tagged element check the way a List[Expr]/List[Stmt] would if
 * it ever needed one. */
static bool
reflect_field_list_from(velo_astvalue_ctx_t *ctx,
                        const velo_astvalue_decls_t *decls,
                        struct velo_lang_struct_pool *spool,
                        struct velo_lang_list_pool *lpool,
                        struct velo_lang_string_pool *strpool,
                        const velo_ast_list_t *fields,
                        struct velo_lang_list **out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, fields->count, ASTVAL_LIST_OF_STRUCT);
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < fields->count; i++) {
        const velo_ast_node_t *f = fields->items[i];
        struct velo_lang_string *name_val;
        if (!astval_mk_str_value(strpool, f->text, f->text_len, &name_val)) {
            return false;
        }
        struct velo_lang_struct *type_val;
        if (!reflect_type(ctx, decls, spool, lpool, strpool, f->a, &type_val)) {
            return false;
        }
        struct velo_lang_struct *elem;
        if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_FIELD, 2,
                                    &elem)) {
            return false;
        }
        astval_fset_str(elem, 0, name_val);
        astval_fset_struct(elem, 1, type_val);
        velo_lang_list_set(list, i, velo_lang_struct_value(elem));
    }
    *out = list;
    return true;
}

bool
velo_astvalue_reflect_structdecl(velo_astvalue_ctx_t *ctx,
                                 const velo_astvalue_decls_t *decls,
                                 struct velo_lang_struct_pool *spool,
                                 struct velo_lang_list_pool *lpool,
                                 struct velo_lang_string_pool *strpool,
                                 const velo_ast_node_t *node,
                                 velo_lang_cell_t *out)
{
    if (node == NULL || node->kind != VELO_AST_STRUCT_DECL) {
        return false;
    }
    struct velo_lang_string *name_val;
    if (!astval_mk_str_value(strpool, node->text, node->text_len, &name_val)) {
        return false;
    }
    struct velo_lang_list *fields_val;
    if (!reflect_field_list_from(ctx, decls, spool, lpool, strpool,
                                 &node->items, &fields_val)) {
        return false;
    }
    struct velo_lang_struct *sd;
    if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_STRUCTDECL, 2, &sd)) {
        return false;
    }
    astval_fset_str(sd, 0, name_val);
    astval_fset_list(sd, 1, fields_val);
    /* the macro-run ABI's view (vm.h): the struct by its kind */
    *out = velo_lang_cell_of(VELO_LT_STRUCT, velo_lang_struct_value(sd));
    return true;
}

/* ---------------------------------------------------------------------- *
 * Task item-macro (docs/tensor-macro-design.md DEC-TM-7)
 * REFLECT: velo_ast_node_t (a VELO_AST_TASK_DECL and its VELO_AST_PARAM
 * children) -> TaskDecl / List[Param]. Structural only, same posture as
 * reflect_field_list_from/velo_astvalue_reflect_structdecl above -- a
 * param's `type_ann` and a task's `ret_type` reflect their SYNTACTIC
 * annotation, never a resolved type (this band runs before Pass 1).
 * ---------------------------------------------------------------------- */

/* Param fields, index order: 0 name, 1 type_ann, 2 mutable, 3 keyword_only,
 * 4 has_default, 5 is_vararg, 6 has_type, 7 positional_only. Builds a
 * `List[Param]` from a task's own `items` (VELO_AST_PARAM nodes), mirroring
 * reflect_field_list_from's shape exactly except for the four extra fields
 * DEC-TM-7/DEC-TM-9 put on the curated `Param` (ast.velo's own doc explains why
 * each defaults to False rather than breaking every existing two-argument
 * `Param(name, type_ann)` construction): `mutable` (`node->flag` --
 * parse_param's own doc: "a `mut` param (flag = mutable)"); `keyword_only`
 * (`node->op == VELO_TOK_STAR` -- parse_fn_tail's own "mark keyword-only" after
 * a bare `*,` separator); `has_default` (`node->b != NULL` -- parse_param's "an
 * optional param's default value", the EXPRESSION itself not carried, only its
 * presence); `is_vararg` (`node->aux != VELO_AST_PARAM_NORMAL` --
 * `*args`/`**kwargs` folded into one bool, mirroring the single combined check
 * for "not an ordinary positional parameter", a check `stdlib/autograd.velo`'s
 * `@grad` macro performs itself using this field). `positional_only` (field 7):
 * the parser marks the LAST parameter before a bare `/` with `op ==
 * VELO_TOK_SLASH`; that one and every parameter before it reflect True. */
static bool
reflect_param_list_from(velo_astvalue_ctx_t *ctx,
                        const velo_astvalue_decls_t *decls,
                        struct velo_lang_struct_pool *spool,
                        struct velo_lang_list_pool *lpool,
                        struct velo_lang_string_pool *strpool,
                        const velo_ast_list_t *params,
                        struct velo_lang_list **out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, params->count, ASTVAL_LIST_OF_STRUCT);
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < params->count; i++) {
        const velo_ast_node_t *p = params->items[i];
        struct velo_lang_string *name_val;
        if (!astval_mk_str_value(strpool, p->text, p->text_len, &name_val)) {
            return false;
        }
        struct velo_lang_struct *type_val;
        if (!reflect_type(ctx, decls, spool, lpool, strpool, p->a, &type_val)) {
            return false;
        }
        struct velo_lang_struct *elem;
        if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_PARAM, 8,
                                    &elem)) {
            return false;
        }
        astval_fset_str(elem, 0, name_val);
        astval_fset_struct(elem, 1, type_val);
        astval_fset_bool(elem, 2, p->flag);
        astval_fset_bool(elem, 3, p->op == VELO_TOK_STAR);
        astval_fset_bool(elem, 4, p->b != NULL);
        astval_fset_bool(elem, 5, p->aux != VELO_AST_PARAM_NORMAL);
        /* `has_type`, field 6: p->a != NULL -- see ast.velo's
         * own doc on why `type_ann` alone cannot tell "no annotation" (a
         * `self` parameter, legal and common) apart from a real one. */
        astval_fset_bool(elem, 6, p->a != NULL);
        astval_fset_bool(elem, 7, p->op == VELO_TOK_SLASH);
        velo_lang_list_set(list, i, velo_lang_struct_value(elem));
    }
    *out = list;
    return true;
}

/* Builds a `List[Meta]` from a task's own `metas` (VELO_AST_META nodes,
 * each a DECORATOR -- see ast.velo's own Meta doc on why its task-level
 * `metas` list never holds the invocation form): field 0 name
 * (`text`/`text_len`), field 1 args (the positional elements of `items`),
 * field 2 kwargs (the VELO_AST_KWARG elements of `items`) -- the same
 * positional/keyword split reflect_expr's own CALL case uses, reused here
 * via reflect_expr_list_positional/reflect_kwarg_list_from since a
 * decorator's bracket arguments are the identical shape. */
static bool
reflect_meta_list_from(velo_astvalue_ctx_t *ctx,
                       const velo_astvalue_decls_t *decls,
                       struct velo_lang_struct_pool *spool,
                       struct velo_lang_list_pool *lpool,
                       struct velo_lang_string_pool *strpool,
                       const velo_ast_list_t *metas,
                       struct velo_lang_list **out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, metas->count, ASTVAL_LIST_OF_STRUCT);
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < metas->count; i++) {
        const velo_ast_node_t *m = metas->items[i];
        struct velo_lang_string *name_val;
        if (!astval_mk_str_value(strpool, m->text, m->text_len, &name_val)) {
            return false;
        }
        struct velo_lang_list *args_val;
        if (!reflect_expr_list_positional(ctx, decls, spool, lpool, strpool,
                                          &m->items, &args_val)) {
            return false;
        }
        struct velo_lang_list *kwargs_val;
        if (!reflect_kwarg_list_from(ctx, decls, spool, lpool, strpool,
                                     &m->items, &kwargs_val)) {
            return false;
        }
        struct velo_lang_struct *elem;
        if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_META, 3, &elem)) {
            return false;
        }
        astval_fset_str(elem, 0, name_val);
        astval_fset_list(elem, 1, args_val);
        astval_fset_list(elem, 2, kwargs_val);
        velo_lang_list_set(list, i, velo_lang_struct_value(elem));
    }
    *out = list;
    return true;
}

bool
velo_astvalue_reflect_taskdecl(velo_astvalue_ctx_t *ctx,
                               const velo_astvalue_decls_t *decls,
                               struct velo_lang_struct_pool *spool,
                               struct velo_lang_list_pool *lpool,
                               struct velo_lang_string_pool *strpool,
                               const velo_ast_node_t *node,
                               velo_lang_cell_t *out)
{
    if (node == NULL || node->kind != VELO_AST_TASK_DECL) {
        return false;
    }
    struct velo_lang_string *name_val;
    if (!astval_mk_str_value(strpool, node->text, node->text_len, &name_val)) {
        return false;
    }
    struct velo_lang_list *params_val;
    if (!reflect_param_list_from(ctx, decls, spool, lpool, strpool,
                                 &node->items, &params_val)) {
        return false;
    }
    struct velo_lang_struct *ret_type_val;
    /* NULL when the task declares no return annotation (reflect_type's own
     * NULL arm produces an empty-name Type -- the same sentinel a field/param
     * with no annotation would reflect to elsewhere in this file). */
    if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a,
                      &ret_type_val)) {
        return false;
    }
    struct velo_lang_list *body_val;
    const velo_ast_list_t *body_items =
        node->b != NULL ? &node->b->items : NULL;
    if (body_items != NULL) {
        if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                    body_items, &body_val)) {
            return false;
        }
    } else if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                           &body_val)) {
        return false;
    }
    /* `doc`, field 5: node->doc verbatim,
     * QUOTES INCLUDED (ast.h's own "borrowed lexeme slice... quotes
     * included"), or an empty string when the task has none -- the same
     * "raw source text" convention ast.velo's `Str.text` doc already
     * documents, so this needs no escape/unescape pass either. */
    struct velo_lang_string *doc_val;
    if (!astval_mk_str_value(strpool, node->doc != NULL ? node->doc : "",
                             node->doc != NULL ? node->doc_len : 0, &doc_val)) {
        return false;
    }
    struct velo_lang_list *metas_val;
    if (!reflect_meta_list_from(ctx, decls, spool, lpool, strpool, &node->metas,
                                &metas_val)) {
        return false;
    }
    /* `type_params`, field 10: the names of a generic task's `[T, U]`, in
     * order. A bound or a value parameter's annotation (`[T: P]`,
     * `[N: int]`) has no place in a name list and is not carried (the AST
     * round trip declines such a task). */
    size_t ntp = node->c != NULL ? node->c->items.count : 0;
    struct velo_lang_list *tparams_val =
        velo_lang_list_new(lpool, ntp, VELO_LT_STRING);
    if (tparams_val == NULL) {
        return false;
    }
    for (size_t i = 0; i < ntp; i++) {
        const velo_ast_node_t *tp = node->c->items.items[i];
        struct velo_lang_string *tp_val;
        if (!astval_mk_str_value(strpool, tp->text, tp->text_len, &tp_val)) {
            return false;
        }
        velo_lang_list_set(tparams_val, i, velo_lang_string_value(tp_val));
    }
    struct velo_lang_struct *td;
    if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_TASKDECL, 11, &td)) {
        return false;
    }
    astval_fset_str(td, 0, name_val);
    astval_fset_list(td, 1, params_val);
    astval_fset_bool(td, 2, node->a != NULL);
    astval_fset_struct(td, 3, ret_type_val);
    astval_fset_list(td, 4, body_val);
    astval_fset_str(td, 5, doc_val);
    /* `is_async`, field 6 (DEC-TM-9 review follow-up):
     * node->flag verbatim -- the async marker on a VELO_AST_TASK_DECL
     * (parse_fn_tail's own async flag). Closes the one shape @grad's own
     * refusal fence could not tell apart from a synchronous
     * task: an async task whose body happens to contain no parking
     * construct would otherwise be silently admitted. */
    astval_fset_bool(td, 6, node->flag);
    /* `has_body`, field 7: node->b != NULL -- see ast.velo's
     * own doc on why `body` alone cannot tell a body-less @extern/@native
     * task apart from an ordinary one with a genuinely empty body. */
    astval_fset_bool(td, 7, node->b != NULL);
    /* `is_generator`, field 8 (review follow-up):
     * node->is_generator verbatim -- its own dedicated marker, separate
     * from `flag`'s `is_async` (ast.h's own doc). */
    astval_fset_bool(td, 8, node->is_generator);
    /* `metas`, field 9: the decorated task's own `@`
     * attributes, reflected structurally, in source order -- see
     * ast.velo's own TaskDecl.metas doc for why a decorated task is no
     * longer a documented reflect/reify decline. */
    astval_fset_list(td, 9, metas_val);
    astval_fset_list(td, 10, tparams_val);
    /* the macro-run ABI's view (vm.h): the struct by its kind */
    *out = velo_lang_cell_of(VELO_LT_STRUCT, velo_lang_struct_value(td));
    return true;
}

/* The reflect walk's own depth bound, under the reify bound
 * (VELO_ASTVALUE_REIFY_MAX_DEPTH, 200) so a value cut off here still reifies
 * -- which holds for expressions at shallow statement depth (reify_depth also
 * counts statements). */
#define VELO_ASTVALUE_REFLECT_MAX_DEPTH 150

static bool reflect_expr_member_inner(velo_astvalue_ctx_t *ctx,
                                      const velo_astvalue_decls_t *decls,
                                      struct velo_lang_struct_pool *spool,
                                      struct velo_lang_list_pool *lpool,
                                      struct velo_lang_string_pool *strpool,
                                      const velo_ast_node_t *node,
                                      struct velo_lang_struct **out);

static bool
reflect_expr_member(velo_astvalue_ctx_t *ctx,
                    const velo_astvalue_decls_t *decls,
                    struct velo_lang_struct_pool *spool,
                    struct velo_lang_list_pool *lpool,
                    struct velo_lang_string_pool *strpool,
                    const velo_ast_node_t *node, struct velo_lang_struct **out)
{
    /* THE DEPTH GUARD: this marshaller recurses, so a tree
     * nested past VELO_ASTVALUE_REFLECT_MAX_DEPTH levels (a long operator
     * chain, or short ones stacked through unary nodes) is kept as one Opaque.
     */
    if (node != NULL && ctx->reflect_depth >= VELO_ASTVALUE_REFLECT_MAX_DEPTH) {
        return reflect_opaque(ctx, decls, spool, lpool, strpool, node, out);
    }
    ctx->reflect_depth++;
    bool ok =
        reflect_expr_member_inner(ctx, decls, spool, lpool, strpool, node, out);
    ctx->reflect_depth--;
    return ok;
}

static bool
reflect_expr_member_inner(velo_astvalue_ctx_t *ctx,
                          const velo_astvalue_decls_t *decls,
                          struct velo_lang_struct_pool *spool,
                          struct velo_lang_list_pool *lpool,
                          struct velo_lang_string_pool *strpool,
                          const velo_ast_node_t *node,
                          struct velo_lang_struct **out)
{
    if (node == NULL) {
        return reflect_opaque(ctx, decls, spool, lpool, strpool, node, out);
    }
    switch (node->kind) {
    case VELO_AST_IDENT: {
        struct velo_lang_string *name;
        if (!astval_mk_str_value(strpool, node->text, node->text_len, &name)) {
            return false;
        }
        /* `Ident` is the one curated kind whose `pos` is NOT its last field
         * (`builtin` is appended after it), so it is minted by
         * hand: name, pos, builtin. */
        struct velo_lang_list *pos_val;
        if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_IDENT, 3, out) ||
            !astval_reflect_pos(ctx, decls, spool, lpool, strpool, node,
                                &pos_val)) {
            return false;
        }
        astval_fset_str(*out, 0, name);
        astval_fset_list(*out, 1, pos_val);
        astval_fset_bool(*out, 2, velo_ast_callee_is_pinned_builtin(node));
        return true;
    }
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION: {
        /* CHAR/BYTES/DURATION joined into this same "raw
         * text literal" group -- each mirrors Str.text's own "no escape/
         * unescape pass" convention (ast.velo's own Char/Bytes/Duration
         * doc). */
        velo_astvalue_kind_t k = astval_text_literal_astval(node->kind);
        struct velo_lang_string *text;
        if (!astval_mk_str_value(strpool, node->text, node->text_len, &text)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        k, 1, out)) {
            return false;
        }
        astval_fset_str(*out, 0, text);
        return true;
    }
    case VELO_AST_BOOL:
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_BOOL, 1, out)) {
            return false;
        }
        astval_fset_bool(*out, 0, node->flag);
        return true;
    case VELO_AST_NONE:
        return astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool,
                                          node, VELO_ASTVAL_NONELIT, 0, out);
    case VELO_AST_BINARY: {
        int64_t op = astval_binop_from_token(node->op);
        if (op < 0) {
            break; /* an operator this module does not curate -> Opaque */
        }
        velo_lang_cell_t lhs;
        velo_lang_cell_t rhs;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &lhs) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->b, &rhs)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_BINARY, 3, out)) {
            return false;
        }
        astval_fset_int(*out, 0, op);
        astval_fset_sum(*out, 1, lhs);
        astval_fset_sum(*out, 2, rhs);
        return true;
    }
    case VELO_AST_UNARY: {
        int64_t op = astval_unop_from_token(node->op);
        if (op < 0) {
            break;
        }
        velo_lang_cell_t operand;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &operand)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_UNARY, 2, out)) {
            return false;
        }
        astval_fset_int(*out, 0, op);
        astval_fset_sum(*out, 1, operand);
        return true;
    }
    case VELO_AST_CALL: {
        /* a keyword argument among `items` does not
         * decline the whole CALL to Opaque -- `args`/`kwargs` split it
         * the same way Meta's own bracket does (see ast.velo's Call doc).
         * Positional-before-keyword is a checker invariant for EVERY call
         * in the language (ast_bind.c's velo_ast_bind_call), so splitting
         * loses no order information. */
        velo_lang_cell_t callee;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &callee)) {
            return false;
        }
        struct velo_lang_list *args;
        if (!reflect_expr_list_positional(ctx, decls, spool, lpool, strpool,
                                          &node->items, &args)) {
            return false;
        }
        struct velo_lang_list *kwargs;
        if (!reflect_kwarg_list_from(ctx, decls, spool, lpool, strpool,
                                     &node->items, &kwargs)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_CALL, 3, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, callee);
        astval_fset_list(*out, 1, args);
        astval_fset_list(*out, 2, kwargs);
        return true;
    }
    case VELO_AST_ATTR: {
        velo_lang_cell_t base;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &base)) {
            return false;
        }
        struct velo_lang_string *name;
        if (!astval_mk_str_value(strpool, node->text, node->text_len, &name)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_ATTR, 2, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, base);
        astval_fset_str(*out, 1, name);
        return true;
    }
    case VELO_AST_INDEX: {
        if (node->items.count == 0) {
            velo_lang_cell_t base;
            velo_lang_cell_t idx;
            if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                              &base) ||
                !reflect_expr(ctx, decls, spool, lpool, strpool, node->b,
                              &idx)) {
                return false;
            }
            if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool,
                                            node, VELO_ASTVAL_INDEX, 2, out)) {
                return false;
            }
            astval_fset_sum(*out, 0, base);
            astval_fset_sum(*out, 1, idx);
            return true;
        }
        /* A multi-argument bracket `base[b, items...]` -- a rank-N tensor
         * subscript `t[i, j]` or an explicit generic instantiation `f[8,4]`
         * (docs/tensor-macro-design.md DEC-TM-5). A KEYWORD
         * argument among `items` (`Tensor[F32, [2,3], device=host]`) is
         * still not curated -> Opaque, same as before this slice. */
        for (size_t i = 0; i < node->items.count; i++) {
            if (node->items.items[i] != NULL &&
                node->items.items[i]->kind == VELO_AST_KWARG) {
                goto opaque;
            }
        }
        velo_lang_cell_t base;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &base)) {
            return false;
        }
        struct velo_lang_list *indices = velo_lang_list_new(
            lpool, node->items.count + 1, ASTVAL_LIST_OF_SUM);
        if (indices == NULL) {
            return false;
        }
        velo_lang_cell_t ix;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->b, &ix)) {
            return false;
        }
        velo_lang_list_set_cell(indices, 0, ix);
        for (size_t i = 0; i < node->items.count; i++) {
            if (!reflect_expr(ctx, decls, spool, lpool, strpool,
                              node->items.items[i], &ix)) {
                return false;
            }
            velo_lang_list_set_cell(indices, i + 1, ix);
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_MULTIINDEX, 2, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, base);
        astval_fset_list(*out, 1, indices);
        return true;
    }
    case VELO_AST_TRYPROP: {
        velo_lang_cell_t value;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &value)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_PROPAGATE, 1, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, value);
        return true;
    }
    case VELO_AST_LIST:
    case VELO_AST_TUPLE: {
        velo_astvalue_kind_t k = node->kind == VELO_AST_LIST
                                     ? VELO_ASTVAL_LISTLIT
                                     : VELO_ASTVAL_TUPLELIT;
        struct velo_lang_list *elements;
        if (!reflect_expr_list_from(ctx, decls, spool, lpool, strpool,
                                    &node->items, &elements)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        k, 1, out)) {
            return false;
        }
        astval_fset_list(*out, 0, elements);
        return true;
    }
    case VELO_AST_SET: {
        struct velo_lang_list *elements;
        if (!reflect_expr_list_from(ctx, decls, spool, lpool, strpool,
                                    &node->items, &elements)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_SETLIT, 1, out)) {
            return false;
        }
        astval_fset_list(*out, 0, elements);
        return true;
    }
    case VELO_AST_DICT: {
        /* items = alternating key, value (k0,v0,k1,v1,...), per ast.h's
         * own VELO_AST_DICT doc -- an odd count would be a parser bug, not
         * a shape this module should ever see; decline to Opaque rather
         * than read past the array if it ever did. */
        if (node->items.count % 2 != 0) {
            break;
        }
        size_t n = node->items.count / 2;
        struct velo_lang_list *keys =
            velo_lang_list_new(lpool, n, ASTVAL_LIST_OF_SUM);
        struct velo_lang_list *values =
            velo_lang_list_new(lpool, n, ASTVAL_LIST_OF_SUM);
        if (keys == NULL || values == NULL) {
            return false;
        }
        for (size_t i = 0; i < n; i++) {
            velo_lang_cell_t kv;
            velo_lang_cell_t vv;
            if (!reflect_expr(ctx, decls, spool, lpool, strpool,
                              node->items.items[2 * i], &kv) ||
                !reflect_expr(ctx, decls, spool, lpool, strpool,
                              node->items.items[2 * i + 1], &vv)) {
                return false;
            }
            velo_lang_list_set_cell(keys, i, kv);
            velo_lang_list_set_cell(values, i, vv);
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_DICTLIT, 2, out)) {
            return false;
        }
        astval_fset_list(*out, 0, keys);
        astval_fset_list(*out, 1, values);
        return true;
    }
    case VELO_AST_COND: {
        velo_lang_cell_t cond_v;
        velo_lang_cell_t then_v;
        velo_lang_cell_t else_v;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &cond_v) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->b,
                          &then_v) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->c,
                          &else_v)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_COND, 3, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, cond_v);
        astval_fset_sum(*out, 1, then_v);
        astval_fset_sum(*out, 2, else_v);
        return true;
    }
    case VELO_AST_SLICE: {
        velo_lang_cell_t base;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &base)) {
            return false;
        }
        velo_lang_cell_t start_v;
        velo_lang_cell_t stop_v;
        velo_lang_cell_t step_v;
        const velo_ast_node_t *step_node =
            node->items.count > 0 ? node->items.items[0] : NULL;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->b,
                          &start_v) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->c,
                          &stop_v) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, step_node,
                          &step_v)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_SLICE, 7, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, base);
        astval_fset_bool(*out, 1, node->b != NULL);
        astval_fset_sum(*out, 2, start_v);
        astval_fset_bool(*out, 3, node->c != NULL);
        astval_fset_sum(*out, 4, stop_v);
        astval_fset_bool(*out, 5, step_node != NULL);
        astval_fset_sum(*out, 6, step_v);
        return true;
    }
    default:
        break;
    }
opaque:
    return reflect_opaque(ctx, decls, spool, lpool, strpool, node, out);
}

/* A `List[Stmt]` from a block node's items -- an empty list for a NULL
 * block (the same stand-in every body-carrying arm below uses). */
static bool
reflect_body(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
             struct velo_lang_struct_pool *spool,
             struct velo_lang_list_pool *lpool,
             struct velo_lang_string_pool *strpool, const velo_ast_node_t *blk,
             struct velo_lang_list **out)
{
    if (blk == NULL) {
        return astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM, out);
    }
    return reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                  &blk->items, out);
}

/* True when every pattern in @p pat's tree is a kind `ast.PatKind` curates:
 * wildcard, capture, literal, a struct pattern (a module-qualified
 * `mod.Name(...)` one reflects with its module IDENT in `a` joined into
 * `name`), or an or-pattern. A sequence/mapping/refinement pattern (however
 * it is spelled, see the first test below), or a variant `V as v` pattern,
 * is not -- the whole `match` then reflects as Opaque rather than lose that
 * shape. */
static bool
pattern_is_curated(const velo_ast_node_t *pat)
{
    /* A refinement pattern is told by its TYPE child
     * (typecheck_stmt_pattern.c's pattern_is_refine), whatever its `aux`, and
     * the checker marks a spliced one in `flag`: neither is curated. */
    if (pat == NULL || pat->kind != VELO_AST_PATTERN || pat->flag ||
        (pat->a != NULL && pat->a->kind == VELO_AST_TYPE)) {
        return false;
    }
    switch ((velo_ast_pat_kind_t)pat->aux) {
    case VELO_AST_PAT_WILDCARD:
    case VELO_AST_PAT_CAPTURE:
        return pat->a == NULL && pat->items.count == 0;
    case VELO_AST_PAT_LITERAL:
        return pat->a != NULL && pat->items.count == 0;
    case VELO_AST_PAT_STRUCT:
        /* a variant pattern (`V as v`, its binding on `b`); a module
         * qualifier is a lone IDENT on `a` */
        if (pat->b != NULL ||
            (pat->a != NULL &&
             (pat->a->kind != VELO_AST_IDENT || pat->a->text == NULL))) {
            return false;
        }
        /* fall through: the sub-patterns decide */
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            if (!pattern_is_curated(pat->items.items[i])) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* Pattern fields, index order: 0 kind (PatKind ordinal == the node's own
 * `aux`), 1 name (str), 2 literal (List[Expr], 0 or 1 element), 3
 * subpatterns (List[Pattern]), 4 pos. Only called on a tree
 * pattern_is_curated accepted. */
static bool
reflect_pattern(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                struct velo_lang_struct_pool *spool,
                struct velo_lang_list_pool *lpool,
                struct velo_lang_string_pool *strpool,
                const velo_ast_node_t *pat, struct velo_lang_struct **out)
{
    struct velo_lang_string *name;
    const velo_ast_node_t *qual =
        pat->aux == VELO_AST_PAT_STRUCT ? pat->a : NULL;
    if (qual != NULL) {
        /* `mod.Name`: reify splits it at the last dot */
        size_t qlen = qual->text_len;
        size_t nlen = pat->text != NULL ? pat->text_len : 0;
        char *joined = malloc(qlen + 1 + nlen);
        if (joined == NULL) {
            return false;
        }
        memcpy(joined, qual->text, qlen);
        joined[qlen] = '.';
        if (nlen > 0) {
            memcpy(joined + qlen + 1, pat->text, nlen);
        }
        bool ok = astval_mk_str_value(strpool, joined, qlen + 1 + nlen, &name);
        free(joined);
        if (!ok) {
            return false;
        }
    } else if (!astval_mk_str_value(strpool, pat->text != NULL ? pat->text : "",
                                    pat->text != NULL ? pat->text_len : 0,
                                    &name)) {
        return false;
    }
    bool is_literal = pat->aux == VELO_AST_PAT_LITERAL;
    struct velo_lang_list *lit =
        velo_lang_list_new(lpool, is_literal ? 1 : 0, ASTVAL_LIST_OF_SUM);
    if (lit == NULL) {
        return false;
    }
    if (is_literal) {
        velo_lang_cell_t lv;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, pat->a, &lv)) {
            return false;
        }
        velo_lang_list_set_cell(lit, 0, lv);
    }
    bool has_subs =
        pat->aux == VELO_AST_PAT_STRUCT || pat->aux == VELO_AST_PAT_OR;
    size_t nsub = has_subs ? pat->items.count : 0;
    struct velo_lang_list *subs =
        velo_lang_list_new(lpool, nsub, ASTVAL_LIST_OF_STRUCT);
    if (subs == NULL) {
        return false;
    }
    for (size_t i = 0; i < nsub; i++) {
        struct velo_lang_struct *sv;
        if (!reflect_pattern(ctx, decls, spool, lpool, strpool,
                             pat->items.items[i], &sv)) {
            return false;
        }
        velo_lang_list_set(subs, i, velo_lang_struct_value(sv));
    }
    if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, pat,
                                    VELO_ASTVAL_PATTERN, 4, out)) {
        return false;
    }
    astval_fset_int(*out, 0, (int64_t)pat->aux);
    astval_fset_str(*out, 1, name);
    astval_fset_list(*out, 2, lit);
    astval_fset_list(*out, 3, subs);
    return true;
}

static bool
reflect_stmt_member(velo_astvalue_ctx_t *ctx,
                    const velo_astvalue_decls_t *decls,
                    struct velo_lang_struct_pool *spool,
                    struct velo_lang_list_pool *lpool,
                    struct velo_lang_string_pool *strpool,
                    const velo_ast_node_t *node, struct velo_lang_struct **out)
{
    if (node == NULL) {
        return reflect_opaque(ctx, decls, spool, lpool, strpool, node, out);
    }
    switch (node->kind) {
    case VELO_AST_LET: {
        struct velo_lang_string *name;
        if (!astval_mk_str_value(strpool, node->text, node->text_len, &name)) {
            return false;
        }
        struct velo_lang_struct *type_ann;
        if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a,
                          &type_ann)) {
            return false;
        }
        velo_lang_cell_t init;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->b, &init)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_LET, 6, out)) {
            return false;
        }
        astval_fset_str(*out, 0, name);
        astval_fset_bool(*out, 1, node->flag);
        astval_fset_bool(*out, 2, node->a != NULL);
        astval_fset_struct(*out, 3, type_ann);
        astval_fset_bool(*out, 4, node->b != NULL);
        astval_fset_sum(*out, 5, init);
        return true;
    }
    case VELO_AST_ASSIGN: {
        velo_lang_cell_t target;
        velo_lang_cell_t value;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &target) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->b, &value)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_ASSIGN, 3, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, target);
        astval_fset_int(*out, 1, astval_assignop_from_token(node->op));
        astval_fset_sum(*out, 2, value);
        return true;
    }
    case VELO_AST_EXPR_STMT: {
        if (node->flag) {
            /* A discard reflects as the `_ = e` it is written as; the
             * reifier mints it back (velo_ast_assign_to_discard). */
            velo_ast_node_t under = {.kind = VELO_AST_IDENT,
                                     .line = node->line,
                                     .col = node->col,
                                     .text = "_",
                                     .text_len = 1};
            velo_ast_node_t as = *node;
            as.kind = VELO_AST_ASSIGN;
            as.op = VELO_TOK_ASSIGN;
            as.flag = false;
            as.a = &under;
            as.b = node->a;
            return reflect_stmt_member(ctx, decls, spool, lpool, strpool, &as,
                                       out);
        }
        velo_lang_cell_t value;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &value)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_EXPRSTMT, 1, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, value);
        return true;
    }
    case VELO_AST_RETURN: {
        velo_lang_cell_t value;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &value)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_RETURN, 2, out)) {
            return false;
        }
        astval_fset_bool(*out, 0, node->a != NULL);
        astval_fset_sum(*out, 1, value);
        return true;
    }
    case VELO_AST_FAIL: {
        velo_lang_cell_t value;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &value)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_FAIL, 1, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, value);
        return true;
    }
    case VELO_AST_IF: {
        velo_lang_cell_t cond;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &cond)) {
            return false;
        }
        struct velo_lang_list *then_body;
        const velo_ast_list_t *then_items =
            node->b != NULL ? &node->b->items : NULL;
        if (then_items != NULL) {
            if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                        then_items, &then_body)) {
                return false;
            }
        } else if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                               &then_body)) {
            return false;
        }
        struct velo_lang_list *else_body;
        if (node->c == NULL) {
            if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                            &else_body)) {
                return false;
            }
        } else if (node->c->kind == VELO_AST_BLOCK) {
            if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                        &node->c->items, &else_body)) {
                return false;
            }
        } else {
            /* `elif` -- the parser puts a bare IF directly in `c`, never
             * wrapped in a BLOCK. Normalize to a one-element else_body
             * (see ast.velo's `If` doc). */
            if (!reflect_stmt_singleton(ctx, decls, spool, lpool, strpool,
                                        node->c, &else_body)) {
                return false;
            }
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_IF, 3, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, cond);
        astval_fset_list(*out, 1, then_body);
        astval_fset_list(*out, 2, else_body);
        return true;
    }
    case VELO_AST_WHILE: {
        if (node->is_parallel) {
            break; /* `parallel`/result binding not curated */
        }
        velo_lang_cell_t cond;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a, &cond)) {
            return false;
        }
        struct velo_lang_list *body;
        const velo_ast_list_t *body_items =
            node->b != NULL ? &node->b->items : NULL;
        if (body_items != NULL) {
            if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                        body_items, &body)) {
                return false;
            }
        } else if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                               &body)) {
            return false;
        }
        struct velo_lang_string *label;
        if (!astval_mk_str_value(strpool, node->label, node->label_len,
                                 &label)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_WHILE, 5, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, cond);
        astval_fset_list(*out, 1, body);
        astval_fset_bool(*out, 2, node->label != NULL);
        astval_fset_str(*out, 3, label);
        /* `is_coop`, field 4: node->flag verbatim -- see
         * ast.velo's own doc on why `flag` must be curated here. */
        astval_fset_bool(*out, 4, node->flag);
        return true;
    }
    case VELO_AST_FOR: {
        if (node->items.count > 0 || node->is_parallel) {
            /* multi-target `for a, b in ...` and a `parallel for` (gitea
             * its result binding `res = parallel for ...` has no
             * curated field) are not curated */
            break;
        }
        struct velo_lang_struct *var_type;
        if (!reflect_type(ctx, decls, spool, lpool, strpool, node->a,
                          &var_type)) {
            return false;
        }
        velo_lang_cell_t iterable;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->b,
                          &iterable)) {
            return false;
        }
        struct velo_lang_list *body;
        const velo_ast_list_t *body_items =
            node->c != NULL ? &node->c->items : NULL;
        if (body_items != NULL) {
            if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                        body_items, &body)) {
                return false;
            }
        } else if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                               &body)) {
            return false;
        }
        struct velo_lang_string *var_name;
        struct velo_lang_string *label;
        if (!astval_mk_str_value(strpool, node->text, node->text_len,
                                 &var_name) ||
            !astval_mk_str_value(strpool, node->label, node->label_len,
                                 &label)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_FOR, 8, out)) {
            return false;
        }
        astval_fset_str(*out, 0, var_name);
        astval_fset_bool(*out, 1, node->a != NULL);
        astval_fset_struct(*out, 2, var_type);
        astval_fset_sum(*out, 3, iterable);
        astval_fset_list(*out, 4, body);
        astval_fset_bool(*out, 5, node->label != NULL);
        astval_fset_str(*out, 6, label);
        /* `is_coop`, field 7: node->flag verbatim -- see
         * ast.velo's own doc (mirrors While.is_coop exactly). */
        astval_fset_bool(*out, 7, node->flag);
        return true;
    }
    case VELO_AST_BLOCK: {
        struct velo_lang_list *body;
        if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                    &node->items, &body)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_BLOCK, 1, out)) {
            return false;
        }
        astval_fset_list(*out, 0, body);
        return true;
    }
    case VELO_AST_PASS:
        return astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool,
                                          node, VELO_ASTVAL_PASS, 0, out);
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE: {
        velo_astvalue_kind_t k = node->kind == VELO_AST_BREAK
                                     ? VELO_ASTVAL_BREAK
                                     : VELO_ASTVAL_CONTINUE;
        struct velo_lang_string *label;
        if (!astval_mk_str_value(strpool, node->text != NULL ? node->text : "",
                                 node->text != NULL ? node->text_len : 0,
                                 &label)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        k, 2, out)) {
            return false;
        }
        astval_fset_bool(*out, 0, node->text != NULL);
        astval_fset_str(*out, 1, label);
        return true;
    }
    case VELO_AST_SLEEP: {
        velo_lang_cell_t duration;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &duration)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_SLEEP, 1, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, duration);
        return true;
    }
    case VELO_AST_DEFER: {
        struct velo_lang_list *body;
        const velo_ast_list_t *body_items =
            node->b != NULL ? &node->b->items : NULL;
        if (body_items != NULL) {
            if (!reflect_stmt_list_from(ctx, decls, spool, lpool, strpool,
                                        body_items, &body)) {
                return false;
            }
        } else if (!astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_SUM,
                                               &body)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_DEFER, 2, out)) {
            return false;
        }
        astval_fset_list(*out, 0, body);
        /* `on_error_only` -- node->flag verbatim (ast.h: `flag = errdefer`,
         * an `errdefer:` body that runs only on an error-propagation
         * exit). */
        astval_fset_bool(*out, 1, node->flag);
        return true;
    }
    case VELO_AST_WITH: {
        /* With fields, index order: 0 name, 1 has_deadline,
         * 2 deadline, 3 has_isolate, 4 isolate, 5 body. An absent deadline
         * or isolate reflects the same NULL-slot placeholder an absent
         * `Return` value does. A `memory=` budget or a `session=` (the
         * items) has no field: that With stays Opaque. */
        if (node->items.count > 0) {
            return reflect_opaque(ctx, decls, spool, lpool, strpool, node, out);
        }
        struct velo_lang_string *name;
        velo_lang_cell_t deadline;
        velo_lang_cell_t isolate;
        struct velo_lang_list *body;
        if (!astval_mk_str_value(strpool, node->text != NULL ? node->text : "",
                                 node->text != NULL ? node->text_len : 0,
                                 &name) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &deadline) ||
            !reflect_expr(ctx, decls, spool, lpool, strpool, node->c,
                          &isolate) ||
            !reflect_body(ctx, decls, spool, lpool, strpool, node->b, &body)) {
            return false;
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_WITH, 6, out)) {
            return false;
        }
        astval_fset_str(*out, 0, name);
        astval_fset_bool(*out, 1, node->a != NULL);
        astval_fset_sum(*out, 2, deadline);
        astval_fset_bool(*out, 3, node->c != NULL);
        astval_fset_sum(*out, 4, isolate);
        astval_fset_list(*out, 5, body);
        return true;
    }
    case VELO_AST_MATCH: {
        /* Match fields: 0 subject, 1 arms (List[MatchArm]);
         * MatchArm: 0 pattern, 1 has_guard, 2 guard, 3 body, 4 pos. Any arm
         * whose pattern tree is not curated sends the WHOLE match to Opaque. */
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arm = node->items.items[i];
            if (arm == NULL || arm->kind != VELO_AST_MATCH_CASE ||
                !pattern_is_curated(arm->a)) {
                return reflect_opaque(ctx, decls, spool, lpool, strpool, node,
                                      out);
            }
        }
        velo_lang_cell_t subject;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, node->a,
                          &subject)) {
            return false;
        }
        struct velo_lang_list *arms =
            velo_lang_list_new(lpool, node->items.count, ASTVAL_LIST_OF_STRUCT);
        if (arms == NULL) {
            return false;
        }
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arm = node->items.items[i];
            struct velo_lang_struct *pat;
            velo_lang_cell_t guard;
            struct velo_lang_list *body;
            struct velo_lang_struct *av;
            if (!reflect_pattern(ctx, decls, spool, lpool, strpool, arm->a,
                                 &pat) ||
                !reflect_expr(ctx, decls, spool, lpool, strpool, arm->b,
                              &guard) ||
                !reflect_body(ctx, decls, spool, lpool, strpool, arm->c,
                              &body) ||
                !astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool,
                                            arm, VELO_ASTVAL_MATCHARM, 4,
                                            &av)) {
                return false;
            }
            astval_fset_struct(av, 0, pat);
            astval_fset_bool(av, 1, arm->b != NULL);
            astval_fset_sum(av, 2, guard);
            astval_fset_list(av, 3, body);
            velo_lang_list_set(arms, i, velo_lang_struct_value(av));
        }
        if (!astval_mk_struct_value_pos(ctx, decls, spool, lpool, strpool, node,
                                        VELO_ASTVAL_MATCH, 2, out)) {
            return false;
        }
        astval_fset_sum(*out, 0, subject);
        astval_fset_list(*out, 1, arms);
        return true;
    }
    default:
        break;
    }
    return reflect_opaque(ctx, decls, spool, lpool, strpool, node, out);
}

bool
velo_astvalue_reflect_expr(velo_astvalue_ctx_t *ctx,
                           const velo_astvalue_decls_t *decls,
                           struct velo_lang_struct_pool *spool,
                           struct velo_lang_list_pool *lpool,
                           struct velo_lang_string_pool *strpool,
                           const velo_ast_node_t *node, velo_lang_cell_t *out)
{
    return reflect_expr(ctx, decls, spool, lpool, strpool, node, out);
}

bool
velo_astvalue_reflect_expr_list(velo_astvalue_ctx_t *ctx,
                                const velo_astvalue_decls_t *decls,
                                struct velo_lang_struct_pool *spool,
                                struct velo_lang_list_pool *lpool,
                                struct velo_lang_string_pool *strpool,
                                const velo_ast_node_t *const *items, size_t n,
                                velo_lang_cell_t *out)
{
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, n, ASTVAL_LIST_OF_SUM);
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        velo_lang_cell_t elem;
        if (!reflect_expr(ctx, decls, spool, lpool, strpool, items[i], &elem)) {
            return false;
        }
        velo_lang_list_set_cell(list, i, elem);
    }
    /* the macro-run ABI's view (vm.h): the list by its kind */
    *out = velo_lang_cell_of(VELO_LT_LIST, velo_lang_list_value(list));
    return true;
}

bool
velo_astvalue_reflect_stmt(velo_astvalue_ctx_t *ctx,
                           const velo_astvalue_decls_t *decls,
                           struct velo_lang_struct_pool *spool,
                           struct velo_lang_list_pool *lpool,
                           struct velo_lang_string_pool *strpool,
                           const velo_ast_node_t *node, velo_lang_cell_t *out)
{
    return reflect_stmt(ctx, decls, spool, lpool, strpool, node, out);
}
