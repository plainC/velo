/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file shared_lower.c
 * @brief The shared-collection lowering both backends read (shared_lower.h).
 */

#include "velo/lang/shared_lower.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* @ref velo_lang_shared_same_path (shared_lower.h). */
bool
velo_lang_shared_same_path(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    if (a == NULL || b == NULL || a->kind != b->kind ||
        a->text_len != b->text_len ||
        (a->text_len > 0 && memcmp(a->text, b->text, a->text_len) != 0)) {
        return false;
    }
    if (a->kind == VELO_AST_IDENT) {
        return true;
    }
    return a->kind == VELO_AST_ATTR && a->aux == b->aux &&
           velo_lang_shared_same_path(a->a, b->a);
}

static const velo_ast_node_t *
copied_of(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL &&
                   n->aux == VELO_AST_CALL_BUILTIN_SHARED_COPY &&
                   n->items.count == 1
               ? n->items.items[0]
               : NULL;
}

/* @ref velo_lang_shared_reads_one_copy (shared_lower.h). */
bool
velo_lang_shared_reads_one_copy(const velo_ast_node_t *call)
{
    return call != NULL && call->kind == VELO_AST_CALL &&
           (call->aux == VELO_AST_CALL_BUILTIN_SET_BULK ||
            call->aux == VELO_AST_CALL_BUILTIN_DICT_BULK) &&
           call->items.count == 2 &&
           velo_lang_shared_same_path(copied_of(call->items.items[0]),
                                      copied_of(call->items.items[1]));
}

/* @ref velo_lang_shared_needle_of (shared_lower.h). */
int
velo_lang_shared_needle_of(velo_lang_type_kind_t elem_kind)
{
    switch (elem_kind) {
    case VELO_LT_FLOAT:
        return VELO_LANG_SHARED_NEEDLE_FLOAT;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return VELO_LANG_SHARED_NEEDLE_STR;
    case VELO_LT_INT:
    case VELO_LT_BOOL:
        return VELO_LANG_SHARED_NEEDLE_WORD;
    default:
        return -1;
    }
}

/* @ref velo_lang_shared_list_in_handle (shared_lower.h). */
const velo_ast_node_t *
velo_lang_shared_list_in_handle(const velo_ast_node_t *in_node)
{
    if (in_node == NULL || in_node->kind != VELO_AST_BINARY ||
        in_node->op != VELO_TOK_KW_IN || in_node->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *copy = in_node->b;
    if (copy == NULL || copy->kind != VELO_AST_CALL || !copy->derived ||
        copy->aux != VELO_AST_CALL_BUILTIN_SHARED_COPY ||
        copy->items.count != 1) {
        return NULL;
    }
    const velo_ast_node_t *handle = copy->items.items[0];
    const velo_lang_type_t *ht = handle->rtype;
    const velo_lang_type_t *key = in_node->a->rtype;
    if (ht == NULL || ht->kind != VELO_LT_SHARED_LIST || ht->elem == NULL ||
        key == NULL) {
        return NULL;
    }
    int want = velo_lang_shared_needle_of(ht->elem->kind);
    return want >= 0 && want == velo_lang_shared_needle_of(key->kind) &&
                   (key->kind == ht->elem->kind ||
                    want != VELO_LANG_SHARED_NEEDLE_WORD)
               ? handle
               : NULL;
}

/* @ref velo_lang_shared_list_slice_handle (shared_lower.h). */
const velo_ast_node_t *
velo_lang_shared_list_slice_handle(const velo_ast_node_t *slice_node)
{
    if (slice_node == NULL || slice_node->kind != VELO_AST_SLICE ||
        slice_node->items.count != 0 || slice_node->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *copy = slice_node->a;
    if (copy->kind != VELO_AST_CALL || !copy->derived ||
        copy->aux != VELO_AST_CALL_BUILTIN_SHARED_COPY ||
        copy->items.count != 1) {
        return NULL;
    }
    const velo_ast_node_t *handle = copy->items.items[0];
    const velo_lang_type_t *ht = handle->rtype;
    return ht != NULL && ht->kind == VELO_LT_SHARED_LIST && ht->elem != NULL
               ? handle
               : NULL;
}

velo_token_kind_t
velo_lang_served_update_token(const velo_ast_node_t *call)
{
    const velo_ast_node_t *t =
        call != NULL && call->items.count == 4 ? call->items.items[3] : NULL;
    if (t == NULL || t->kind != VELO_AST_INT || t->text == NULL ||
        t->text_len == 0 || t->text_len > 9) {
        return VELO_TOK_EOF;
    }
    int v = 0;
    for (uint32_t i = 0; i < t->text_len; i++) {
        if (t->text[i] < '0' || t->text[i] > '9') {
            return VELO_TOK_EOF;
        }
        v = v * 10 + (t->text[i] - '0');
    }
    return (velo_token_kind_t)v;
}

velo_lang_served_op_t
velo_lang_served_op_of(int32_t call_kind)
{
    switch (call_kind) {
    case VELO_AST_CALL_BUILTIN_SERVED_GET_OR:
        return VELO_LANG_SERVED_GET_OR;
    case VELO_AST_CALL_BUILTIN_SERVED_HAS:
        return VELO_LANG_SERVED_HAS;
    case VELO_AST_CALL_BUILTIN_SERVED_LEN:
        return VELO_LANG_SERVED_LEN;
    case VELO_AST_CALL_BUILTIN_SERVED_SET:
        return VELO_LANG_SERVED_SET;
    case VELO_AST_CALL_BUILTIN_SERVED_DEL:
        return VELO_LANG_SERVED_DEL;
    case VELO_AST_CALL_BUILTIN_SERVED_UPDATE:
        return VELO_LANG_SERVED_UPDATE;
    default:
        assert(call_kind == VELO_AST_CALL_BUILTIN_SERVED_GET);
        return VELO_LANG_SERVED_GET;
    }
}

velo_lang_shared_op_t
velo_lang_shared_op_of(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUSEQ:
        return VELO_LANG_SHARED_OP_ADD;
    case VELO_TOK_MINUSEQ:
        return VELO_LANG_SHARED_OP_SUB;
    case VELO_TOK_STAREQ:
        return VELO_LANG_SHARED_OP_MUL;
    case VELO_TOK_SLASHEQ:
        return VELO_LANG_SHARED_OP_DIV;
    case VELO_TOK_SLASHSLASHEQ:
        return VELO_LANG_SHARED_OP_FLOORDIV;
    case VELO_TOK_PERCENTEQ:
        return VELO_LANG_SHARED_OP_MOD;
    case VELO_TOK_STARSTAREQ:
        return VELO_LANG_SHARED_OP_POW;
    case VELO_TOK_PIPEEQ:
        return VELO_LANG_SHARED_OP_BITOR;
    case VELO_TOK_AMPEQ:
        return VELO_LANG_SHARED_OP_BITAND;
    case VELO_TOK_CARETEQ:
        return VELO_LANG_SHARED_OP_BITXOR;
    case VELO_TOK_SHLEQ:
        return VELO_LANG_SHARED_OP_SHL;
    case VELO_TOK_SHREQ:
        return VELO_LANG_SHARED_OP_SHR;
    default:
        assert(false && "internal: not an augmented assignment operator");
        return VELO_LANG_SHARED_OP_ADD;
    }
}
