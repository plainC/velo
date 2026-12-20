/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call_bytesconv.c
 * @brief The checker's half of the bytes <-> Array conversions:
 *        `a.to_le_bytes()`, `Array[fmt].from_le_bytes(b)` and
 *        `fs.read_into(f, pos, a)`.
 *
 * Each is typed here and recorded as its own call kind; both backends lower
 * the recorded kind onto the one core in velo/lang/bytesconv.h. All three
 * take an Array of ANY storage format, which no velo signature can spell, so
 * none of them is an ordinary call: the two Array ones are methods (named by
 * their receiver, as the tensor kernels are) and `fs.read_into` is a declared
 * `@native` row whose call this file types by the row's identity, the way
 * check_tls_timed_call types a timed TLS call.
 */

#include <stdbool.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/dtype.h"
#include "velo/lang/meta.h"   /* velo_lang_meta_native_index */
#include "velo/lang/native.h" /* velo_lang_native_at */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_errunion.h" /* native_ret_eu */
#include "velo/lang/typecheck_frozen.h"   /* tc_check_mut_arg */
#include "velo/lang/typecheck_internal.h"

/* `a.to_le_bytes()` on an Array/Tensor receiver @p recv: `bytes`, every
 * element in row-major order. Sets @p *handled when @p attr names it. */
type_t
check_array_to_le_bytes(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *attr, type_t recv, bool *handled)
{
    *handled = name_eq(attr, "to_le_bytes");
    if (!*handled) {
        return scalar(TY_ANY);
    }
    (void)recv;
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "to_le_bytes() takes no arguments");
        return scalar(TY_BYTES);
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_ARRAY_TO_LE_BYTES);
    return scalar(TY_BYTES);
}

/* Is @p callee `Array[...].<name>`, the bracket on the reserved type name
 * itself rather than on a value? */
bool
tc_callee_is_array_static(tc_t *tc, const velo_ast_node_t *callee)
{
    const velo_ast_node_t *brk =
        callee != NULL && callee->kind == VELO_AST_ATTR ? callee->a : NULL;
    if (brk == NULL || brk->kind != VELO_AST_INDEX || brk->a == NULL ||
        brk->b == NULL || brk->a->kind != VELO_AST_IDENT) {
        return false;
    }
    const velo_ast_node_t *id = brk->a;
    return id->text_len == 5 && memcmp(id->text, "Array", 5) == 0 &&
           (velo_ast_callee_is_pinned_builtin(id) ||
            sym_find(tc, id->text, id->text_len) == NULL);
}

/* `Array[fmt].from_le_bytes(b)` (@ref tc_callee_is_array_static holds): a
 * new dynamic `Array[fmt]` of `len(b)` over the element size elements. */
type_t
check_array_static_call(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee)
{
    const velo_ast_node_t *brk = callee->a;
    if (!name_eq(callee, "from_le_bytes")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                "Array has no static method '%.*s'; its one is "
                "`Array[F32].from_le_bytes(b)`",
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    if (brk->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, brk,
                "from_le_bytes() makes an Array of run-time length: name only "
                "its storage format (`Array[F32].from_le_bytes(b)`)");
        return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
    }
    bool aok = false;
    type_t at = array_from_bracket(tc, node, brk->b, NULL,
                                   (uint8_t)VELO_LANG_DEVICE_HOST, &aok);
    if (!aok) {
        return at;
    }
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "from_le_bytes() takes one bytes argument");
        return at;
    }
    type_t b = check_expr(tc, node->items.items[0]);
    if (b.kind != TY_ANY && b.kind != TY_BYTES) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "from_le_bytes() takes bytes, got %s%s", tn(b),
                b.kind == TY_STRING ? " (convert with `.encode()`)" : "");
        return at;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_ARRAY_FROM_LE_BYTES);
    return at;
}

/* Is @p sig the `fs` module's `read_into` row, as declared (a body-less
 * `@native` bound to it), rather than a task of that name? */
static bool
sig_is_fs_read_into(const tc_sig_t *sig)
{
    if (sig == NULL || sig->decl == NULL || sig->decl->b != NULL) {
        return false;
    }
    const velo_lang_native_t *row =
        velo_lang_native_at(velo_lang_meta_native_index(sig->decl));
    return row != NULL && row->module != NULL &&
           strcmp(row->module, "fs") == 0 &&
           strcmp(row->name, "read_into") == 0;
}

/* `fs.read_into(f, pos, a)` -> `int ! IoError`, for a call whose resolved
 * callee @p sig is the fs row (any spelling: dotted, imported, aliased).
 * Sets @p *handled; any other callee is left to the ordinary path. */
type_t
check_fs_read_into(tc_t *tc, const velo_ast_node_t *node,
                   const velo_ast_node_t *callee, const tc_sig_t *sig,
                   bool *handled)
{
    *handled = sig_is_fs_read_into(sig);
    if (!*handled) {
        return scalar(TY_ANY);
    }
    uint32_t clen = callee->text_len;
    const char *cname = callee->text;
    if (node->items.count != 3) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() takes a File, a position and an Array", (int)clen,
                cname);
        return scalar(TY_ANY);
    }
    for (size_t i = 0; i < 3; i++) {
        if (node->items.items[i]->kind == VELO_AST_KWARG) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                    "%.*s() takes no keyword arguments", (int)clen, cname);
            return scalar(TY_ANY);
        }
    }
    type_t f = check_expr(tc, node->items.items[0]);
    if (f.kind != TY_ANY && f.kind != TY_FILE) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "%.*s() requires a File, got %s", (int)clen, cname, tn(f));
    }
    type_t pos = check_expr(tc, node->items.items[1]);
    if (pos.kind != TY_ANY && pos.kind != TY_INT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[1],
                "%.*s() requires an int position, got %s", (int)clen, cname,
                tn(pos));
    }
    type_t a = check_expr(tc, node->items.items[2]);
    if (a.kind != TY_ANY && a.kind != TY_ARRAY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[2],
                "%.*s() reads into an Array or a Tensor, got %s", (int)clen,
                cname, tn(a));
    }
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    /* It stores into the Array, so the argument is held to what a `mut`
     * parameter's is. */
    tc_check_mut_arg(tc, node->items.items[2], a, "a", 1, cname, clen, 3);
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_FS_READ_INTO);
    return native_ret_eu(tc, node, TY_INT, "IoError", "path");
}
