/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_spawn.c
 * @brief The escape predicate's hidden-spawn facts: whether a call is a
 *        hidden spawn natively, and which of its parameters the spawn's
 *        argument copy binds to a value minted in the pass (escape.c's
 *        user_call reads both).
 */

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/lang/crossing.h" /* velo_lang_cross_row_of */
#include "velo/lang/escape.h"
#include "velo/lang/escape_internal.h"
#include "velo/lang/slot.h" /* velo_lang_type_is_extern_handle */
#include "velo/lang/type.h"
#include "velo/lang/waits.h" /* velo_lang_call_hides_spawn */

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

/* velo_lang_call_hides_spawn over the predicate's park census, made at the
 * first ask (unsure answers true). */
bool
escape_call_hides_spawn(ctx_t *c, const velo_ast_node_t *n)
{
    if (c->waits == NULL) {
        c->waits = velo_lang_waits_create(c->prog);
    }
    return velo_lang_call_hides_spawn(c->waits, n);
}

/* Can a copy of a value of @p t hold a value that crosses by pointer (a
 * str, bytes, a tuple, a function value's captures), which the callee may
 * store elsewhere while it points into the copy's region? The test of
 * codegen's arg_region_joins_frame (its type_holds_shared_immutable), over
 * the checked type: a shape it does not open (a sum, a protocol, a type
 * variable, a struct past the depth bound) answers true. */
static bool
t_holds_pointer_shared(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 8) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_TUPLE:
    case VELO_LT_FUNC:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
    case VELO_LT_FUTURE:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        return true;
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_ENUM:
    case VELO_LT_RANGE:
    case VELO_LT_CHAR:
    case VELO_LT_HANDLE:
    case VELO_LT_ARRAY:
    case VELO_LT_CHAN:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        return false;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_OPTIONAL:
        return t_holds_pointer_shared(t->elem, depth + 1);
    case VELO_LT_DICT:
        return t_holds_pointer_shared(t->key, depth + 1) ||
               t_holds_pointer_shared(t->elem, depth + 1);
    case VELO_LT_ERRUNION:
        return true;
    case VELO_LT_STRUCT:
        break;
    }
    const velo_ast_node_t *sd = t->sdecl;
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL) {
        return true;
    }
    if (sd->flag) {
        return false; /* an @extern handle: a bare C pointer, never copied */
    }
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *fd = sd->items.items[i];
        if (fd != NULL && fd->kind == VELO_AST_FIELD &&
            t_holds_pointer_shared(fd->rtype, depth + 1)) {
            return true;
        }
    }
    return false;
}

/* @ref velo_lang_hidden_spawn_binds_fresh (escape.h). The kind filter: a
 * str, a Chan, a shared collection, a Socket / File, a future, a range, an
 * `@extern` handle or a word always crosses by reference or by value; any
 * other kind may be copied natively, whatever the crossing table's semantic
 * cell says (a function value's captures are). A `mut` struct or container
 * crosses by pointer and keeps its class; a `mut` value of any other kind
 * (a function value) is copied like a read-only one. */
bool
velo_lang_hidden_spawn_binds_fresh(const velo_ast_node_t *d, size_t j)
{
    const velo_ast_node_t *p = j < d->items.count ? d->items.items[j] : NULL;
    if (p == NULL || p->kind != VELO_AST_PARAM) {
        return false;
    }
    const velo_lang_type_t *t = p->rtype;
    if (escape_t_word(t) || velo_lang_type_is_extern_handle(t)) {
        return false;
    }
    velo_lang_cross_row_t row = velo_lang_cross_row_of(tkind(t));
    if (p->flag && (row == VELO_LANG_CROSS_ROW_STRUCT ||
                    row == VELO_LANG_CROSS_ROW_CONTAINER)) {
        return false;
    }
    switch (row) {
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
    case VELO_LANG_CROSS_ROW_FUTURE:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
        return false;
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUNC:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return t_holds_pointer_shared(t, 0);
    }
    return true;
}
