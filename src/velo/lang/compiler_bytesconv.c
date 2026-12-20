/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_bytesconv.c
 * @brief The VM compiler's arm for the bytes <-> Array conversions: each is
 *        ONE `VELO_OP_CALL_NATIVE` of its registry row (native_bytesconv.c),
 *        whatever the Array's length, so the VM pays one dispatch per call.
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h> /* strlen */

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/compiler_internal.h"
#include "velo/lang/native.h"
#include "velo/lang/type.h"

/* Bake @p argc argument kinds and emit the CALL_NATIVE of row @p module.
 * @p name; false (with co failed) when the row is missing. */
static bool
emit_conv_native(compiler_t *co, const velo_ast_node_t *node,
                 const char *module, const char *name,
                 const velo_lang_type_kind_t *kinds, size_t argc)
{
    int nat = velo_lang_native_find_in_module(module, name, strlen(name));
    if (nat < 0) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: no native row %s.%s", module, name);
        return false;
    }
    int koff = store_native_arg_kinds(co, NULL, kinds, argc);
    if (co->failed) {
        return false;
    }
    emit_rk(co, VELO_OP_CALL_NATIVE, VELO_NATIVE_ARG(koff, nat, (int)argc),
            node_slot_kind(node));
    return true;
}

bool
compile_bytesconv_call(compiler_t *co, const velo_ast_node_t *node)
{
    if (velo_ast_call_is_to_le_bytes(node)) {
        const velo_ast_node_t *recv = velo_ast_view_recv(node);
        compile_expr(co, recv);
        velo_lang_type_kind_t k[1] = {pushed_value_kind(recv)};
        if (!co->failed) {
            (void)emit_conv_native(co, node, VELO_NATIVE_ARRAY_MODULE,
                                   "to_le_bytes", k, 1);
        }
        return true;
    }
    if (velo_ast_call_is_from_le_bytes(node)) {
        /* The format rides as a constant: the call's recorded type holds
         * it, and the row mints the Array. */
        const velo_ast_node_t *b = node->items.items[0];
        emit(co, VELO_OP_CONST, add_const_int(co, (int64_t)node->rtype->dtype));
        compile_expr(co, b);
        velo_lang_type_kind_t k[2] = {VELO_LT_INT, pushed_value_kind(b)};
        if (!co->failed) {
            (void)emit_conv_native(co, node, VELO_NATIVE_ARRAY_MODULE,
                                   "from_le_bytes", k, 2);
        }
        return true;
    }
    if (velo_ast_call_is_fs_read_into(node)) {
        velo_lang_type_kind_t k[3];
        for (size_t i = 0; i < 3; i++) {
            compile_expr(co, node->items.items[i]);
            k[i] = pushed_value_kind(node->items.items[i]);
        }
        /* The IoError the expected half mints, from the call's own recorded
         * union (the checker resolved the ambient decl). */
        const struct velo_lang_type *rt = node->rtype;
        if (!co->failed && rt != NULL && rt->kind == VELO_LT_ERRUNION &&
            rt->sdecl != NULL) {
            int di = add_sdecl(co, rt->sdecl);
            if (co->failed) {
                return true;
            }
            co->chunk->eu_ioerror = di;
        }
        if (!co->failed) {
            (void)emit_conv_native(co, node, "fs", "read_into", k, 3);
        }
        return true;
    }
    return false;
}
