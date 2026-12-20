/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_shared.h
 * @brief The checker's rules for `shared Dict[K, V]` / `shared Set[T]`
 *        (typecheck_shared.c; docs/shared-collections-surface.md §2,
 *        docs/shared-collections-values.md §5).
 *
 * Private to the type checker. Every shared-collection rule lives in
 * typecheck_shared.c; the general walks call in at one point each.
 */
#ifndef VELO_LANG_TYPECHECK_SHARED_H
#define VELO_LANG_TYPECHECK_SHARED_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/capture_plan.h" /* velo_lang_capture_entry_t */
#include "velo/lang/typecheck_internal.h"

/** The `shared Dict[K, V]` / `shared Set[T]` / `shared List[T]` type
 *  values. */
type_t shared_dict_of(const type_t *key, const type_t *val);
type_t shared_set_of(const type_t *elem);
type_t shared_list_of(const type_t *elem);

/** A shared collection handle's kind. */
bool tc_kind_is_shared(ty_kind_t k);

/** A KEYED shared collection's kind: a shared Dict or Set, which the Set
 *  algebra and the bulk ops take (a shared List is neither). */
bool tc_kind_is_shared_keyed(ty_kind_t k);
/* A shared (or served) collection's key / set element @p k (@p what names
 * it in the refusal); false after reporting. */
bool tc_shared_key_ok(tc_t *tc, type_t k, const velo_ast_node_t *at,
                      const char *what);
/* A shared Dict value, shared List element or served Dict value @p v (@p coll,
 * @p noun: "shared Dict", "value"); false after reporting. */
bool tc_shared_value_ok(tc_t *tc, type_t v, const velo_ast_node_t *at,
                        const char *coll, const char *noun);

/** Whether @p t holds a shared collection at any depth (the reach walk's
 *  SHARED leaf; typecheck_annot_reach.c). */
bool tc_type_reaches_shared(tc_t *tc, type_t t);

/** The `shared`-qualified annotation @p type_node (its TYPE `flag` set): the
 *  shared type its row of the qualifier table builds, or a refusal naming
 *  the rows (DEC-68-29). */
type_t tc_shared_annotation(tc_t *tc, const velo_ast_node_t *type_node);

/** A bare annotation name (@p s, @p n) the `shared` qualifier replaced
 *  (`SharedDict`, ...): true after refusing it with the new spelling. */
bool tc_shared_tombstone(tc_t *tc, const velo_ast_node_t *type_node,
                         const char *s, uint32_t n);

/** An empty `{}` in a slot of shared type @p expected (or the pinned call
 *  the recording check rewrites it to): true, with @p expected recorded and
 *  in @p *out. */
bool tc_shared_ctor_expected(tc_t *tc, const velo_ast_node_t *node,
                             type_t expected, type_t *out);

/** A call constructing a shared value (`shared Dict[K, V]()`, `shared
 *  Dict[K, V](d)`), a handle method's rewritten free form, or a renamed
 *  constructor: true, with the type in @p *out. */
bool tc_shared_call(tc_t *tc, const velo_ast_node_t *node, type_t *out);

/** `x[k]` on a shared handle @p base (@p idx: the key's type). */
type_t tc_shared_index(tc_t *tc, const velo_ast_node_t *node, type_t base,
                       type_t idx);

/** `x[k] = v` / `x[k] op= v` on a shared handle @p xs. */
void tc_shared_assign(tc_t *tc, const velo_ast_node_t *stmt, type_t xs);

/** `del x[k]` on a shared handle @p base. */
void tc_shared_del(tc_t *tc, const velo_ast_node_t *stmt, type_t base);

/** A method call on a shared handle @p recv. Always handles it. */
type_t tc_shared_method(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee, type_t recv);

/** `with d.transaction():` (@p node, a TRANSACTION): types the collection
 *  and checks the body with @c tc->txn set. */
void tc_check_transaction(tc_t *tc, const velo_ast_node_t *node);

/** An operation on the shared collection @p handle (an expression) at
 *  @p at: inside a transaction body it must be the block's own collection
 *  (DEC-68-10). False after a refusal. */
bool tc_shared_txn_op(tc_t *tc, const velo_ast_node_t *handle,
                      const velo_ast_node_t *at);

/** The plain collection type the shared @p t holds (`shared Set[T]` ->
 *  `Set[T]`, `shared Dict[K, V]` -> `Dict[K, V]`); @p t itself if not
 *  shared. */
type_t tc_shared_plain_twin(type_t t);

/** The operand @c node->items.items[i], typed @p t, as a value read whole:
 *  a shared one is wrapped in its snapshot copy (`copy(x)`,
 *  VELO_AST_CALL_BUILTIN_SHARED_COPY) and the plain type returned; any other
 *  @p t as it is. TY_ANY after a refusal (inside a transaction block). */
type_t tc_shared_snapshot(tc_t *tc, velo_ast_node_t *node, size_t i, type_t t,
                          const char *what);

/** tc_shared_snapshot for the operand in @p slot (an iterable, `in`'s
 *  container, a sliced base), refused at @p at. */
type_t tc_shared_snapshot_slot(tc_t *tc, velo_ast_node_t **slot,
                               const velo_ast_node_t *at, type_t t,
                               const char *what);

/** `len(x)` on a shared handle (the call's one argument typed @p a): true
 *  when @p a is one, with the call's kind recorded. */
bool tc_shared_len(tc_t *tc, const velo_ast_node_t *node, type_t a);

/* The transaction body's rules after every body is checked (typecheck_txn.c,
 * docs/shared-collections-transactions.md §4.2): a body may run more than
 * once, so reject one that parks, has a side effect (the TXN-PURE query),
 * assigns or mutates a binding declared before the block, holds a spawn,
 * Domain, defer, yield or nested transaction, or leaves by return / break /
 * continue. */
void tc_check_transactions(tc_t *tc, const velo_ast_node_t *program);
/* The lost-update warning texts, one copy for the store checked on its own
 * statement (typecheck_shared.c, typecheck_served.c) and the one reached
 * through a local (typecheck_rmw.c). */
#define TC_RMW_SHARED_MSG                                                      \
    "two operations on a shared collection; use += or a transaction"
#define TC_RMW_SHARED_LIST_MSG                                                 \
    "two operations on a shared collection; use a transaction"
#define TC_RMW_SERVED_MSG                                                      \
    "two operations on a served collection; a counter is one `d[k] += n`"
/* The lost-update warning across statements (typecheck_rmw.c): a plain store
 * into a shared or served collection whose value reaches a read of the same
 * collection through a local (`v = d[k]` ... `d[k] = v + 1`), outside a
 * transaction. Recording check only. */
void tc_check_rmw_across_statements(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_limits.c): refuse a program over one of the language's fixed
 * limits (velo/lang/lang_limits.h) at the source position: select arms,
 * defers armed at once, a method's parameters, a lambda's captures. Runs on
 * the recording check after every body is checked; a no-op otherwise. */
void tc_check_language_limits(tc_t *tc, const velo_ast_node_t *program);

/** (typecheck_defer.c) The TXN-PURE query of the TRANSACTION @p txn in
 *  @p decl: true, the find reported through @p tc, when its body reaches a
 *  wait or a side effect a re-run would repeat. */
bool tc_txn_body_impure(tc_t *tc, const velo_ast_node_t *program,
                        const velo_ast_node_t *decl,
                        const velo_ast_node_t *txn);

/** (typecheck_dunder.c) Does @p txn's body mutate an object reachable from
 *  one of the @p nroots bindings declared before it (@p roots, matched by
 *  name)? Reported through @p tc. */
bool tc_txn_body_mutates(tc_t *tc, const velo_ast_node_t *program,
                         const velo_ast_node_t *txn,
                         const velo_lang_capture_entry_t *roots,
                         uint32_t nroots);

#endif /* VELO_LANG_TYPECHECK_SHARED_H */
