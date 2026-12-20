/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file shared_lower.h
 * @brief What both backends read to lower a shared-collection operation
 *        (velo/lang/shared_coll.h): one copy, so the VM compiler and the C
 *        generator cannot pick different runtime calls for one statement.
 */
#ifndef VELO_LANG_SHARED_LOWER_H
#define VELO_LANG_SHARED_LOWER_H

#include <stdbool.h>

#include "velo/lang/served.h"      /* velo_lang_served_op_t */
#include "velo/lang/shared_coll.h" /* velo_lang_shared_op_t, _keys_t */
#include "velo/lang/token.h"       /* the augmented-assignment tokens */
#include "velo/lang/type.h"        /* the shared kinds */

struct velo_ast_node;

/** Whether @p t (a node's recorded type) is a shared collection handle. */
static inline bool
velo_lang_type_is_shared(const velo_lang_type_t *t)
{
    return t != NULL &&
           (t->kind == VELO_LT_SHARED_DICT || t->kind == VELO_LT_SHARED_SET ||
            t->kind == VELO_LT_SHARED_LIST);
}

/** How a collection whose key (or set element) has the static kind
 *  @p key_kind holds its keys (velo_lang_shared_new). */
static inline velo_lang_shared_keys_t
velo_lang_shared_keys_of(velo_lang_type_kind_t key_kind)
{
    return key_kind == VELO_LT_STRING || key_kind == VELO_LT_BYTES
               ? VELO_LANG_SHARED_KEYS_STR
               : VELO_LANG_SHARED_KEYS_WORD;
}

/** How a shared Dict whose value has the static kind @p value_kind holds its
 *  values (velo_lang_shared_new). */
static inline velo_lang_shared_values_t
velo_lang_shared_values_of(velo_lang_type_kind_t value_kind)
{
    return value_kind == VELO_LT_STRING || value_kind == VELO_LT_BYTES
               ? VELO_LANG_SHARED_VALUES_STR
               : VELO_LANG_SHARED_VALUES_WORD;
}

/** The served Dict request verb of the call kind @p call_kind, which
 *  velo_ast_call_kind_is_served_op admits (shared_lower.c). */
velo_lang_served_op_t velo_lang_served_op_of(int32_t call_kind);

/** The augmented token of the served Dict update @p call
 *  (VELO_AST_CALL_BUILTIN_SERVED_UPDATE): its last operand, an int literal
 *  of the token the checker's rewrite stored; VELO_TOK_EOF when there is
 *  none. Read by the checker and both backends. */
velo_token_kind_t
velo_lang_served_update_token(const struct velo_ast_node *call);

/** The runtime operator of the augmented assignment @p op (`d[k] op= v`);
 *  the checker admits exactly the language's augmented operators
 *  (shared_lower.c). */
velo_lang_shared_op_t velo_lang_shared_op_of(velo_token_kind_t op);

/** Do @p a and @p b name one shared collection: the same name, or the same
 *  field chain off it? Reading either runs no code. Read by the transaction
 *  rules (typecheck_shared.c) and velo_lang_shared_reads_one_copy. */
bool velo_lang_shared_same_path(const struct velo_ast_node *a,
                                const struct velo_ast_node *b);

/** Does the Set or Dict bulk call @p call read its second operand from its
 *  FIRST operand's snapshot copy? True when both operands are the snapshot
 *  copy (VELO_AST_CALL_BUILTIN_SHARED_COPY, an explicit `.copy()` on both
 *  sides included) of one collection (velo_lang_shared_same_path: `s - s`,
 *  `self.s.issubset(self.s)`): the copy is made once and passed twice, so the
 *  operation sees one state of it. Read by the VM compiler's builtin-call
 *  arm and the C generator's Set and Dict bulk lowering
 *  (lower_call_set_bulk, lower_call_dict_bulk). */
bool velo_lang_shared_reads_one_copy(const struct velo_ast_node *call);

/** How `v in xs` compares a shared List whose elements have the static kind
 *  @p elem_kind (velo_lang_shared_list_has): by float, by string bytes, or by
 *  word. -1 for a kind the fused search does not take. */
int velo_lang_shared_needle_of(velo_lang_type_kind_t elem_kind);

/** If @p in_node is `v in xs` where the checker made `xs`'s one snapshot
 *  copy (VELO_AST_CALL_BUILTIN_SHARED_COPY of a shared List) the container
 *  and `v` compares as the elements do, the shared handle expression `xs`;
 *  else NULL. Both backends then search the held snapshot in place with an
 *  early stop (velo_lang_shared_list_has) instead of copying the whole List
 *  out. Read by the VM compiler's `in` arm and the C generator's
 *  lower_shared_list_has. */
const struct velo_ast_node *
velo_lang_shared_list_in_handle(const struct velo_ast_node *in_node);

/** If @p slice_node is `xs[a:b]` (no step) on a shared List, whose base the
 *  checker made the one snapshot copy, the shared handle expression `xs`;
 *  else NULL. Both backends then read just the window of one held snapshot
 *  (velo_lang_shared_list_range) instead of copying the whole List out. Read
 *  by the VM compiler's SLICE arm and the C generator's
 *  lower_shared_list_slice. */
const struct velo_ast_node *
velo_lang_shared_list_slice_handle(const struct velo_ast_node *slice_node);

#endif /* VELO_LANG_SHARED_LOWER_H */
