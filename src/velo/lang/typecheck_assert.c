/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_assert.c
 * @brief Checker: the operand values a failed `assert a <op> b` reports.
 *
 * The parser gives such an assert a fault text with one slot per operand
 * holding the operand's source text (velo_ast_assert_slots). Here, where the
 * operand's type is known, a slot is replaced by the value's text: `str(x)`,
 * or `"\"" + x + "\""` for a str, so `"1"` and `1` read apart. Both backends
 * then lower ordinary code.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_assert.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_ASSERT_TEMP */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_stmt_internal.h"

/* How an operand's slot is filled. */
typedef enum {
    SHOW_SOURCE, /* keep its source text: a literal, or nothing renders it */
    SHOW_READ,   /* read it again: a name or a stored field, no effect */
    SHOW_TEMP,   /* hold it in a temporary first, then render that */
} show_kind_t;

/* The plan for one operand: how, and the type it renders at. */
typedef struct {
    show_kind_t how;
    type_t t;
} show_plan_t;

/* The type of @p x, probed under `quiet` (the real check types it later). */
static type_t
probe_type(tc_t *tc, const velo_ast_node_t *x)
{
    bool was_quiet = tc->quiet;
    tc->quiet = true;
    type_t t = check_expr(tc, x);
    tc->quiet = was_quiet;
    return t;
}

/* A local, or a STORED field of one (never a `@property`, which is a call,
 * nor an enum member or a module's name): reading it twice reads the same
 * value, and a None test on it keeps narrowing the code after the assert. */
static bool
is_plain_read(tc_t *tc, const velo_ast_node_t *x)
{
    if (x == NULL) {
        return false;
    }
    if (x->kind == VELO_AST_IDENT) {
        return sym_find(tc, x->text, x->text_len) != NULL;
    }
    if (x->kind != VELO_AST_ATTR || !is_plain_read(tc, x->a)) {
        return false;
    }
    type_t rt = probe_type(tc, x->a);
    if (rt.kind != TY_STRUCT || rt.sdecl == NULL) {
        return false;
    }
    for (size_t i = 0; i < rt.sdecl->items.count; i++) {
        const velo_ast_node_t *f = rt.sdecl->items.items[i];
        if (f->kind == VELO_AST_FIELD && f->text_len == x->text_len &&
            memcmp(f->text, x->text, x->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* An operand whose source text is its clearest rendering, and whose type may
 * come from the other operand (`xs == []`, `fs == [1, 2]`), so it is never
 * held in a temporary of its own type. */
static bool
is_literal(const tc_t *tc, const velo_ast_node_t *x)
{
    switch (x->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_LAMBDA:
        return true;
    case VELO_AST_UNARY:
        return x->op == VELO_TOK_MINUS && x->a != NULL &&
               (x->a->kind == VELO_AST_INT || x->a->kind == VELO_AST_FLOAT);
    case VELO_AST_CALL:
        /* a constructor: its type may be the sum the other side holds */
        return x->a != NULL && x->a->kind == VELO_AST_IDENT &&
               struct_lookup(tc, x->a->text, x->a->text_len) != NULL;
    default:
        return false;
    }
}

/* Does @p x read nothing that running another expression could change: only
 * literals, and operators over them? */
static bool
is_constant(const velo_ast_node_t *x)
{
    if (x == NULL) {
        return true;
    }
    switch (x->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
        return true;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_UNARY:
    case VELO_AST_BINARY:
        for (size_t i = 0; i < x->items.count; i++) {
            if (!is_constant(x->items.items[i])) {
                return false;
            }
        }
        return is_constant(x->a) && is_constant(x->b) && is_constant(x->c);
    default:
        return false;
    }
}

/* Does `str()` (an enum through its rewrite) render a value of @p t? */
static bool
renders(type_t t)
{
    return t.kind != TY_ANY && (t.kind == TY_ENUM || type_is_strable(t));
}

/* A shared (ptrie) value: another task may publish a new snapshot between
 * the comparison and a second read, so it is held, never read again. */
static bool
is_shared(type_t t)
{
    return t.kind == TY_SHARED_DICT || t.kind == TY_SHARED_LIST ||
           t.kind == TY_SHARED_SET;
}

/* The plan for operand @p x whose slot is @p slot. */
static show_plan_t
plan_side(tc_t *tc, const velo_ast_node_t *x, const velo_ast_node_t *slot)
{
    show_plan_t p = {SHOW_SOURCE, scalar(TY_ANY)};
    if (x == NULL || slot->kind != VELO_AST_STRING || is_literal(tc, x)) {
        return p; /* filled already, or its source text */
    }
    p.t = probe_type(tc, x);
    if (!renders(p.t)) {
        return p;
    }
    p.how = is_plain_read(tc, x) && !is_shared(p.t) ? SHOW_READ : SHOW_TEMP;
    if (p.how == SHOW_TEMP && p.t.kind == TY_NONE) {
        p.how = SHOW_SOURCE;
    }
    return p;
}

/* The text of @p x, a value of type @p t: `str(x)`, or `"\"" + x + "\""`
 * for a str (not escaped: a quote or a newline inside shows as it is).
 * Takes @p x; NULL on OOM. Built at @p at. */
static velo_ast_node_t *
show_node(tc_t *tc, const velo_ast_node_t *at, velo_ast_node_t *x, type_t t)
{
    if (t.kind != TY_STRING) {
        return derive_builtin_call(at, "str", 3, x);
    }
    velo_ast_node_t *open = derive_string(tc, at, "\\\"", 2);
    velo_ast_node_t *close = derive_string(tc, at, "\\\"", 2);
    if (open == NULL || close == NULL) {
        velo_ast_free(open);
        velo_ast_free(close);
        velo_ast_free(x);
        return NULL;
    }
    velo_ast_node_t *head = derive_binary(at, VELO_TOK_PLUS, open, x);
    if (head == NULL) {
        velo_ast_free(close);
        return NULL;
    }
    return derive_binary(at, VELO_TOK_PLUS, head, close);
}

/* Free the LETs in @p lets and the list itself. */
static void
lets_free(velo_ast_list_t *lets)
{
    for (size_t i = 0; i < lets->count; i++) {
        velo_ast_free(lets->items[i]);
    }
    free((void *)lets->items);
}

/* Fill @p slot for operand *@p opnd by plan @p p. A SHOW_TEMP operand is
 * moved into a new LET appended to @p lets, and *@p opnd becomes a read of
 * it; every new node sits at the assert @p stmt, so a fault in the operand
 * is still reported there. False on OOM (reported). */
static bool
fill_slot(tc_t *tc, const velo_ast_node_t *stmt, velo_ast_node_t **opnd,
          velo_ast_node_t **slot, show_plan_t p, velo_ast_list_t *lets)
{
    velo_ast_node_t *x = *opnd;
    velo_ast_node_t *read = NULL;
    if (p.how == SHOW_SOURCE) {
        return true;
    }
    if (p.how == SHOW_READ) {
        read = velo_ast_clone(x);
    } else {
        velo_ast_node_t *ann =
            type_to_annotation(tc, p.t, stmt->line, stmt->col);
        if (ann == NULL) {
            return true; /* no spelling: keep the source text */
        }
        char nm[48];
        int len = snprintf(nm, sizeof nm, VELO_MANGLE_ASSERT_TEMP "%u",
                           tc->assert_seq++);
        const char *name =
            velo_ast_own_text((velo_ast_node_t *)tc->program, nm, (size_t)len);
        velo_ast_node_t *let =
            name != NULL ? derive_named(VELO_AST_LET, stmt, name, (uint32_t)len)
                         : NULL;
        velo_ast_node_t *use = let != NULL ? derive_named(VELO_AST_IDENT, stmt,
                                                          name, (uint32_t)len)
                                           : NULL;
        read = use != NULL
                   ? derive_named(VELO_AST_IDENT, stmt, name, (uint32_t)len)
                   : NULL;
        if (read == NULL || !ast_items_append(lets, let)) {
            velo_ast_free(read);
            velo_ast_free(use);
            velo_ast_free(let);
            velo_ast_free(ann);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
            return false;
        }
        let->a = ann;
        let->b = x; /* the operand runs once, here */
        *opnd = use;
    }
    velo_ast_node_t *shown =
        read != NULL ? show_node(tc, stmt, read, p.t) : NULL;
    if (shown == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return false;
    }
    velo_ast_free(*slot);
    *slot = shown;
    return true;
}

void
tc_assert_render(tc_t *tc, velo_ast_node_t *stmt)
{
    velo_ast_node_t *cmp = NULL;
    velo_ast_node_t **left = NULL;
    velo_ast_node_t **right = NULL;
    if (tc->quiet || tc->failed ||
        !velo_ast_assert_slots(stmt, &cmp, &left, &right)) {
        return;
    }
    show_plan_t pl = plan_side(tc, cmp->a, *left);
    show_plan_t pr = plan_side(tc, cmp->b, *right);
    /* The left operand runs first. A held right one runs ahead of the
     * comparison, so the left is held too, or must read nothing the right
     * could change; else the right keeps its source text. */
    if (pr.how == SHOW_TEMP) {
        if (pl.how == SHOW_READ) {
            pl.how = SHOW_TEMP;
        } else if (pl.how == SHOW_SOURCE && !is_constant(cmp->a) &&
                   (*left)->kind == VELO_AST_STRING) {
            pr.how = SHOW_SOURCE;
        }
    }
    velo_ast_list_t lets = {0};
    bool ok = fill_slot(tc, stmt, &cmp->a, left, pl, &lets);
    if (ok && pl.how == SHOW_TEMP && lets.count == 0 && pr.how == SHOW_TEMP) {
        pr.how = SHOW_SOURCE; /* the left could not be held */
    }
    if (!ok || !fill_slot(tc, stmt, &cmp->b, right, pr, &lets)) {
        lets_free(&lets); /* the check has failed: nothing reads the tree */
        return;
    }
    if (lets.count == 0) {
        return;
    }
    velo_ast_node_t *iff = derive_node(VELO_AST_IF, stmt);
    if (iff == NULL || !ast_items_append(&lets, iff)) {
        free(iff);
        lets_free(&lets);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    *iff = *stmt; /* the assert, whole */
    velo_ast_node_t blk = {0};
    blk.kind = VELO_AST_BLOCK;
    blk.line = stmt->line;
    blk.col = stmt->col;
    blk.aux = -1;
    blk.mod_id = stmt->mod_id;
    blk.tmpl_line = stmt->tmpl_line;
    blk.tmpl_col = stmt->tmpl_col;
    blk.expanded_from = stmt->expanded_from;
    blk.items = lets;
    *stmt = blk;
}
