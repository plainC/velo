/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_frozen_internal.h
 * @brief Checker seam: the frozen-flow helpers shared by the
 * typecheck_frozen*.c files.
 *
 * What the three files call across: the frozen and interior-frozen facts
 * (typecheck_frozen.c), the binding doors, origin diagnostics and the
 * call-alias and defer checks (typecheck_frozen_door.c), and the borrowing-
 * return summaries and call records (typecheck_frozen_borrow.c). Map of the
 * checker seam: typecheck_internal.h.
 */

#ifndef VELO_LANG_TYPECHECK_FROZEN_INTERNAL_H
#define VELO_LANG_TYPECHECK_FROZEN_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_frozen.h" /* tc_key_kind_t */
#include "velo/lang/typecheck_internal.h"

/* How deep tc_expr_frozen follows a fresh spine's members (a literal of a
 * literal of ...): past it the answer is "not frozen", which only costs a
 * refusal M5's interior fact would have made anyway. */
#define TC_FROZEN_MAX_DEPTH 16

/* share_fn_t: called for every binding @p s whose object at depth @p k
 * below it may also be the object at depth @p d below the value being
 * bound. The borrowing return (DEC-802-4 (b)) is in
 * typecheck_frozen_borrow.c. */
typedef void (*share_fn_t)(tc_t *tc, sym_t *s, int k, int d, void *ctx);

struct tc_callrec;

typedef struct {
    tc_t *tc;
    share_fn_t fn;
    void *ctx;
    /* A key insertion's walk (share_walk_keys): a Dict key or Set element
     * read out on the way is frozen by its type, so it reaches no root. */
    bool keys;
} share_walk_q_t;

/* A share_walk tag: the value depth @p d and the chain depth @p k, both
 * bounded by TC_FROZEN_MAX_DEPTH + 1. */
#define SHARE_TAG(d, k) (((uintptr_t)(d) << 16) | (uintptr_t)(k))
_Static_assert(TC_FROZEN_MAX_DEPTH + 1 <= 0xffff,
               "a share_walk depth must fit SHARE_TAG's 16-bit half");

/* Defined in typecheck_frozen.c. */
bool type_has_mutable_member(tc_t *tc, type_t t);
tc_frozen_t frozen_none(void);
tc_frozen_t frozen_or(tc_frozen_t a, tc_frozen_t b);
tc_frozen_t expr_frozen(tc_t *tc, const velo_ast_node_t *e, int depth);
void share_walk(tc_t *tc, const velo_ast_node_t *e, int d, int k, share_fn_t fn,
                void *ctx);
void share_walk_keys(tc_t *tc, const velo_ast_node_t *e, int k, share_fn_t fn,
                     void *ctx);
void share_root(tc_t *tc, sym_t *s, int k, int d, void *ctx);
void note_shares(tc_t *tc, const velo_ast_node_t *e, int k, tc_frozen_t *f,
                 const velo_ast_node_t *self);
bool name_is_minted(const char *name, uint32_t len);
const velo_ast_node_t *chain_root(const velo_ast_node_t *e);
bool is_minted_mark(const velo_ast_node_t *o);
bool mixed_member(tc_t *tc, const velo_ast_node_t *e, tc_frozen_t r,
                  tc_frozen_t *out);
tc_frozen_t members_answer(tc_t *tc, const velo_ast_node_t *m);
bool nested_member_frozen(tc_t *tc, const velo_ast_node_t *rhs,
                          const velo_ast_node_t *self_origin, tc_frozen_t *out);
tc_frozen_t owned_frozen(tc_t *tc, const velo_ast_node_t *e,
                         const velo_ast_node_t *self_origin);
bool members_fresh(tc_t *tc, const velo_ast_node_t *rhs);
bool interior_typed(tc_t *tc, const velo_ast_node_t *e, type_t ty,
                    const velo_ast_node_t **origin);
void interior_of(tc_t *tc, const velo_ast_node_t *e, type_t ty, tc_frozen_t *f);

/* Defined in typecheck_frozen_door.c. */
bool key_changeable(tc_t *tc, const velo_ast_node_t *e, int k, type_t ty);
bool may_alias(type_t a, type_t b);
bool reaches_func(tc_t *tc, type_t t, int *steps);
bool type_can_hold(tc_t *tc, type_t holder, type_t held);

/* Defined in typecheck_frozen_borrow.c. */
bool borrow_ignored(const tc_t *tc, const sym_t *s);
bool borrow_skipped(const tc_t *tc, const velo_ast_node_t *e);
const struct tc_callrec *rec_find(const tc_t *tc, const velo_ast_node_t *call);
uint32_t slot_bit(int slot);
bool reach_empty(tc_reach_t r);
tc_reach_t reach_of(tc_t *tc, const velo_ast_node_t *e, int d, int k);
bool call_borrows(const tc_t *tc, const velo_ast_node_t *e);
bool share_walk_enter(tc_t *tc);
void share_walk_leave(tc_t *tc, bool counted);
void call_share_walk(velo_ast_walk_t *w, const share_walk_q_t *q,
                     const velo_ast_node_t *e, int d, int k);
tc_frozen_t call_borrow_frozen(tc_t *tc, const velo_ast_node_t *e, int depth);
bool chain_unfreezable(tc_t *tc, const velo_ast_node_t *e);
bool chain_members_inert(tc_t *tc, const velo_ast_node_t *e);
const velo_ast_node_t *fn_source(tc_t *tc, const velo_ast_node_t *e);
/* The depth from which the value of @p e is a key (tc_key_readout), or -1;
 * its kind into @p kind (may be NULL). */
int key_readout_depth(const tc_t *tc, const velo_ast_node_t *e,
                      tc_key_kind_t *kind);

#endif /* VELO_LANG_TYPECHECK_FROZEN_INTERNAL_H */
