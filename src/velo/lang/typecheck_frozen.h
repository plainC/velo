/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_frozen.h
 * @brief Checker seam (typecheck_frozen.c, typecheck_frozen_door.c,
 * typecheck_frozen_borrow.c, typecheck_frozen_generic.c): the frozen fact,
 * its doors and the borrowing return.
 *
 * Private to the checker's TUs, like typecheck_internal.h (whose types every
 * declaration here uses); never included from a public header.
 */

#ifndef VELO_LANG_TYPECHECK_FROZEN_H
#define VELO_LANG_TYPECHECK_FROZEN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* ---- the `frozen` fact and its doors (typecheck_frozen.c,
 *      docs/mutability-design.md 1.2-1.7) ---------------------------------- */

/* Defined in typecheck_frozen.c, typecheck_frozen_door.c and
 * typecheck_frozen_borrow.c. */

/** Is the frozen origin @p o one the program being checked OWNS (a local,
 *  a destructuring mark, a generator's yield, a parameter WITH a default,
 *  which the callee owns when the argument is omitted), not another
 *  parameter's object or a call's capture? When two origins meet (an OR, a flow
 * join, a second store) an owned one is kept, so D10's yield summary
 * (tc_note_return) sees every owned contributor. */
bool tc_origin_owned(const velo_ast_node_t *o);

/** How firmly @p o is owned: 2 a local or other owner, 1 a PARAMETER with a
 *  default (the callee owns it only when the caller omits the argument), 0
 *  not owned. Where two origins meet the higher rank is kept
 *  (tc_origin_better), so a yield that shares both an owned local and a
 *  defaulted parameter is recorded as the local's (D10, tc_note_return). */
int tc_origin_rank(const velo_ast_node_t *o);

/** Does @p cand outrank the origin @p cur already kept? */
bool tc_origin_better(const velo_ast_node_t *cur, const velo_ast_node_t *cand);

/** Is @p e one link of a place chain down to its root name: a field, an
 *  element, or an Array's row range (a view of the same object,
 *  velo_ast_tensor_slice_is_rows)? Read by chain_root, chain_hops and
 *  check_mutation_root. Keyed on the base's recorded type, so a check that
 *  records no types never sees a row range (it under-refuses). */
bool tc_chain_link(const velo_ast_node_t *e);

/** Does a BINDING of @p t record the frozen fact? Every mutable-typed value,
 *  and a protocol (or a tuple / error union holding one) even when no slot
 *  is `mut self`: a `match` recovers the satisfier, which may be a mutable
 *  struct. D3 and D7 gate on it too (a frozen value must not reach a `mut`
 *  parameter or the caller's object at such a type); only the mutation
 *  itself (D1) is asked at tc_type_mutable. */
bool tc_type_freezable(type_t t);
/** Is @p t a known type that holds no object a mutation or a share can
 *  reach (a scalar, a str, a handle; not a function value, which may capture
 *  one, nor an unknown or generic type)? Read by chain_unfreezable and
 *  tc_bind_param_frozen (such a parameter reaches no slot). */
bool tc_type_inert(type_t t);

/** What a binding of @p rhs (checked, of type @p ty) takes: a `mut` binding
 *  the value's own answer; an immutable one OWNS a fresh value (frozen, its
 *  origin @p self_origin) and keeps a view's answer (owner-rooted). Not
 *  frozen, it may be interior-frozen; and the roots @p rhs reaches are
 *  marked shared (DEC-802-9), as is the answer. */
tc_frozen_t tc_bind_frozen(tc_t *tc, const velo_ast_node_t *rhs, type_t ty,
                           bool mutable_binding,
                           const velo_ast_node_t *self_origin);

/** Set the frozen facts of the binding @p name (after its sym_define); the
 *  interior fact only when its type can hold a mutable member. */
void sym_set_frozen(tc_t *tc, const char *name, uint32_t len, tc_frozen_t f);

/** The facts a rebinding takes from @p f (the `site` rule of
 *  TC_FLOW_FACTS), into @p r before flow_rebind. */
void tc_rebind_frozen(tc_rebind_t *r, tc_frozen_t f);

/** A binding of the value at @p depth below @p e (a `for` / comprehension
 *  variable at depth 1 of its iterable, a match capture at tc_t.match_depth
 *  below its subject): frozen, or interior-frozen (a member is; @p ty the
 *  binding's type), and DEC-802-9's sharing marks on the roots @p e reaches
 *  and on the new binding. Asked BEFORE the binding is defined (it may
 *  shadow the root); set with sym_set_frozen after. */
tc_frozen_t tc_expr_frozen_member(tc_t *tc, const velo_ast_node_t *e, int depth,
                                  type_t ty);

/** Door D6 (docs/mutability-design.md 1.4): a frozen value was stored into
 *  the object of the `mut` binding @p s (or below it): OR the interior fact
 *  into @p s, naming @p origin. Never a rebind. */
void sym_set_interior_frozen(sym_t *s, const velo_ast_node_t *origin);

/** DEC-802-9: a lambda body @p body captures the bindings it names below
 *  the table index @p outer: each one's object is shared with the closure. */
void tc_note_captures(tc_t *tc, const velo_ast_node_t *body, int outer);

/** A parameter @p param of type @p ty was just defined: an immutable one is
 *  frozen (its own origin), a `mut` one (or `mut self`) borrowed. */
void tc_bind_param_frozen(tc_t *tc, const velo_ast_node_t *param, type_t ty,
                          bool mutable);

/** D1/D2 (lazy) and D4: @p s, a `mut` binding, is mutated in place at
 *  @p depth (0 = its own object) through @p base; refuse when it holds a
 *  frozen value, naming the origin. D5: refuse a mutation at depth >= 1 (or
 *  a `mut self` call, @p via) of an interior-frozen one. @p via is the `mut
 *  self` method of a receiver call, or NULL. */
void tc_check_frozen_mutation(tc_t *tc, const sym_t *s,
                              const velo_ast_node_t *base, int depth,
                              const velo_ast_node_t *at,
                              const velo_ast_node_t *via);

/** D1/D4 for a mutated object @p obj that is not reached from a name (a
 *  conditional, `d.get(k, v)`, a tensor view): refuse when it is frozen. */
void tc_check_frozen_object(tc_t *tc, const velo_ast_node_t *obj,
                            const velo_ast_node_t *at,
                            const velo_ast_node_t *via);

/** A defer body runs at its block's exits, AFTER code that may rebind a
 *  `mut` name it mutates to a frozen value: re-walk @p body's mutations, D3
 *  and D3f arguments and D6/D7 stores (of a name) under the exit state
 *  (flow_defer_check), branch arms apart and joined, a loop to a fixpoint;
 *  not a lambda or comprehension inside it. Leaves the body's end state
 *  (stores taint their holder, rebinds rebind) for flow_defer_check.
 *  @p arm_nsyms is the table size when the defer was armed: a name declared
 *  after it is not visible to the body (its `x = e` introduces a binding). */
void tc_check_defer_frozen(tc_t *tc, const velo_ast_node_t *body,
                           int arm_nsyms);

/** D3/D3f: the argument @p arg is bound to a `mut` parameter of type @p pt
 *  (@p pname of @p callee; NULL for a call through a function value);
 *  refused when frozen, or holding a frozen member at a type that has one. */
void tc_check_mut_arg(tc_t *tc, const velo_ast_node_t *arg, type_t pt,
                      const char *pname, uint32_t plen, const char *callee,
                      uint32_t clen, size_t argno);

/** Cross-call aliasing (docs/mutability-design.md 1.4, D9): a callee may
 *  store one `mut` argument into another, or into a capture of a function
 *  value whose type has a `mut` position, which no caller root records. A
 *  call's binder opens a frame (the mark returned), adds each bound
 *  argument with tc_call_alias_add (the receiver of a `mut self` method
 *  too), and closes it with tc_call_alias_end, which marks shared
 *  (DEC-802-9) the roots of every `mut` argument another one's type can
 *  hold (it or a member of it), and every `mut` argument when the call is
 *  @p through_value or binds an argument whose type reaches such a
 *  function value. A spawn binds none (its arguments are copied). Readers:
 *  check_task_sig_call, check_call_struct_method, check_func_value_call. */
size_t tc_call_alias_begin(tc_t *tc);

/* ---- the borrowing return (docs/mutability-design.md DEC-802-4 (b)) ----- */

/** Opens a callable's body (a task, a method; check_task / check_method):
 *  its return reach starts empty. Returns the enclosing one's, for
 *  tc_borrow_leave. */
tc_reach_t tc_borrow_enter(tc_t *tc);

/** Closes the body of the callable @p key: its return reach becomes (ORs
 *  into) its summary, which every CALL of it reads (tc_expr_frozen), and
 *  tc_t.borrow_changed is set when it grew; the enclosing reach @p saved is
 *  restored. */
void tc_borrow_leave(tc_t *tc, const velo_ast_node_t *key, tc_reach_t saved);

/** A `return e` / `fail e` (@p depth 0) or `yield e` (@p depth 1: an
 *  element of the result) of the current callable: fold @p e's reach. At a
 *  `yield` of the current generator (tc_t.cur_generator) it also sets the
 *  summary's D10 bit when @p e may share what an immutable local owns. */
void tc_note_return(tc_t *tc, const velo_ast_node_t *e, int depth);

/** Door D4's residue: the method being checked (tc->cur_method) mutates
 *  something BELOW its `self`. Grows its summary and sets borrow_changed,
 *  so the Pass 1.5 fixpoint settles it before any caller's body pass. */
void tc_note_mut_below(tc_t *tc);

/** Does the method @p m mutate below its `self`: its summary bit, a
 *  generic struct's method's stamp (tc_generic_mut_below), or, for a
 *  protocol slot, any satisfier's method of its name? */
bool tc_method_mut_below(const tc_t *tc, const velo_ast_node_t *m);

/** Does mutating local @p s at @p depth below it (a receiver call through
 *  `mut self` method @p via at depth 0) mutate below the `self` of the
 *  method being checked: @p s may name a member of `self` (`mut r =
 *  self.x`, or a borrowing return of one), by its reach? */
bool tc_sym_mutates_below_self(const tc_t *tc, const sym_t *s, int depth,
                               const velo_ast_node_t *via);

/** tc_sym_mutates_below_self for a place rooted in an expression that is no
 *  name (a call's result: `self.at().a = 5`), by the expression's reach. */
bool tc_expr_mutates_below_self(tc_t *tc, const velo_ast_node_t *e, int depth,
                                const velo_ast_node_t *via);

/** Is @p s the `self` of the method being checked (tc->cur_method)? */
bool tc_sym_is_cur_self(const tc_t *tc, const sym_t *s);

/** The lambda @p lam's body was checked, its parameters still bound above
 *  the table index @p floor: record its summary (the parameters' reach, and
 *  what it may return from its captures, as of its creation). */
void tc_lambda_borrow(tc_t *tc, const velo_ast_node_t *lam, int floor);

/** Does a callable returning @p ret need a summary before the body pass
 *  (Pass 1.5 checks it)? A result of a freezable type, or an error union. */
bool tc_borrow_wanted(type_t ret);

/** The Pass 1.5 fixpoint stopped at its bound with a summary still growing:
 *  every summary becomes "may borrow every root". */
void tc_borrow_saturate(tc_t *tc);

/** Frees the summaries and call records. */
void tc_borrow_free(tc_t *tc);

/** Opens the record of the CALL @p call (a task, a method, a function
 *  value; tc_callrec_arg adds its arguments): its result reads the summary
 *  of @p key, or, @p key NULL (a generic, a protocol slot, a function value
 *  whose callable is unknown), a type-directed one built from the argument
 *  and result types. @p outside: the unknown callable may return a value
 *  from outside it (a capture) at type @p ret. @p gen: the callee decl
 *  when it is a generator, or NULL: when a `yield` of it may share an
 *  object one of its immutable locals owns (its summary's D10 bit,
 *  docs/mutability-design.md), every element of the result is frozen.
 *  @p gen_generic: @p gen is a generic generator, a clone of one or a
 *  method of a generic struct or of its clone (@p gen_owner, the struct;
 *  NULL for a task), checked after its callers: its answer is the generic
 *  original's (tc_generic_gen_owns), so the loader's check and a backend's
 *  re-check of the monomorphized program agree. A front-end minted struct
 *  (a mock: a clone of no original) keeps no D10 answer. */
void tc_callrec_open(tc_t *tc, const velo_ast_node_t *call,
                     const velo_ast_node_t *key, bool outside, type_t ret,
                     const velo_ast_node_t *gen, bool gen_generic,
                     const velo_ast_node_t *gen_owner);

/* tc_generic_gen_owns's answer: always STAMPED; OWNED when a yield may
 * share what the generator owns; DEFAULT when a yield may share what a
 * defaulted parameter holds. */
#define TC_GEN_STAMPED 1u
#define TC_GEN_OWNED 2u
#define TC_GEN_DEFAULT 4u

/** (typecheck_frozen_generic.c) D10 for a generic generator @p gen (or a
 *  clone of one, or a method of @p owner, a generic struct or its clone;
 *  NULL for a task): one conservative walk over the generic original's
 *  body, which every clone reaches through mono_from, memoized on the
 *  original; a builtin's name counts only when no declaration of @p tc's
 *  program shadows it. TC_GEN_* bits. */
unsigned tc_generic_gen_owns(const tc_t *tc, const velo_ast_node_t *gen,
                             const velo_ast_node_t *owner);

/** (typecheck_frozen_generic.c) D4 for method @p m of @p owner, a generic
 *  struct or a clone of one: may its body mutate below `self` (a store or a
 *  mutator through a member or an alias of one, a `mut self` method of the
 *  owner that does, an argument rooted at `self`)? One conservative walk
 *  over the original method, memoized on it like tc_generic_gen_owns. */
bool tc_generic_mut_below(const tc_t *tc, const velo_ast_node_t *m,
                          const velo_ast_node_t *owner);

/** (typecheck_frozen.c) The operand whose members the result of call @p e
 *  shares, when @p e builds a FRESH container holding only those:
 *  `x.copy()`, `x.keys()`, `x.values()` (as written, or the checker's
 *  rewrite), `sorted(x, ...)` (or the prelude helper the checker calls it
 *  through), `set(x)`; else NULL. When the answer rests on a bare builtin
 *  name (`sorted`, `set` as written), @p *named is that callee and the
 *  caller proves no local, parameter or declaration of that name shadows
 *  it; else NULL. The one table of fresh-spine builtins: the checker's
 *  copy_shares_nothing and the generic D4 walk (mb_fresh_call) read it. */
const velo_ast_node_t *tc_fresh_spine_operand(const velo_ast_node_t *e,
                                              const velo_ast_node_t **named);

/** Adds @p arg (of type @p at; NULL: a default, fresh per call) bound to
 *  the slot @p slot of the record of @p call; @p extra: one a `*args` /
 *  `**kwargs` parameter collects (one level below its object). */
void tc_callrec_arg(tc_t *tc, const velo_ast_node_t *call,
                    const velo_ast_node_t *arg, int slot, bool extra,
                    type_t ret, type_t at);

/** The summary key of method @p m called on a receiver of type @p rt: the
 *  method itself on a non-generic struct or an enum; on a protocol, the
 *  slot @p m, whose summary is (refreshed to) what every satisfying
 *  struct's method of its name may return; NULL (type-directed) on a
 *  generic struct. */
const velo_ast_node_t *tc_method_borrow_key(tc_t *tc, type_t rt,
                                            const velo_ast_node_t *m);

/** A dunder call the provisional (quiet) pass leaves unrewritten (`-a`,
 *  `a + b`, `a[i]` on a struct): its node @p at records the call of @p m
 *  on @p recv (of type @p rt) with the argument @p arg (or NULL), so the
 *  summaries the pass computes see what the rewritten call will return. */
void tc_callrec_dunder(tc_t *tc, const velo_ast_node_t *at, type_t rt,
                       const velo_ast_node_t *m, const velo_ast_node_t *recv,
                       const velo_ast_node_t *arg, type_t ret);

/** The summary key of the callable the function value @p callee (a call's
 *  callee expression) is known to hold, or NULL. */
const velo_ast_node_t *tc_value_borrow_key(tc_t *tc,
                                           const velo_ast_node_t *callee);

/** Adds the argument @p arg of type @p ty (@p mut: bound to a `mut`
 *  position) to the frame tc_call_alias_begin opened. */
void tc_call_alias_add(tc_t *tc, const velo_ast_node_t *arg, type_t ty,
                       bool mut);

/** Closes the frame opened at @p mark: the marks above. */
void tc_call_alias_end(tc_t *tc, size_t mark, bool through_value);

/** D7: @p val (of type @p vt; with @p lt, each element of the List or Set
 *  @p val of type @p *lt) is stored into @p obj (a store's base, a mutator's
 *  receiver); refuse a frozen value (or one holding a frozen member) when
 *  @p obj is reached from a borrowed binding. D6: otherwise mark each `mut`
 *  root of @p obj interior-frozen, or refuse when another binding shares
 *  the stored-into object (DEC-802-9 (b)). */
void tc_check_store_frozen(tc_t *tc, const velo_ast_node_t *obj,
                           const velo_ast_node_t *val, type_t vt,
                           const type_t *lt, const velo_ast_node_t *at);

/* ---- Dict keys and Set elements (D11, DEC-1405 b; typecheck_frozen_borrow.c,
 *      typecheck_frozen_door.c) ------------------------------------------- */

/** Is @p t a Set, or a Dict, whose element / key type is freezable? Its
 *  elements / keys are FROZEN BY THE TYPE: a key is never changed in place,
 *  so its hash holds. Every read-out (iteration, `keys()`, `items()`,
 *  `pop()`, `popitem()`, a callee returning one) answers frozen, and an
 *  insertion must be frozen or fresh (tc_check_key_insert). */
bool tc_type_keyed(type_t t);

/** A key READ-OUT: from depth @p depth down, the value of @p n is a key of
 *  @p src (a no-op unless tc_type_keyed(@p src)). Marked where the checker
 *  knows the types (the `for` and comprehension iterables, `keys()`,
 *  `pop()` on a Set, `popitem()`); tc_expr_frozen answers frozen there,
 *  its origin @p n (tc_key_origin). A @p pair read-out (`popitem()`, a
 *  dict's `k, v` comprehension) may be one of the Dict's values instead:
 *  frozen as a restriction, never trusted as a key's freedom from change. */
void tc_key_readout(tc_t *tc, const velo_ast_node_t *n, type_t src, int depth,
                    bool pair);

/** What a key read-out is: a key alone, a Dict's (key, value) pair whose
 *  value cannot be of the key's type (a key-typed value read from it is the
 *  key), or one whose value may be (then not trusted as a key: D11). */
typedef enum { TC_KEY_PURE, TC_KEY_PAIR, TC_KEY_PAIR_VALUE } tc_key_kind_t;

/** Is the frozen origin @p o a key read-out? Its kind into @p kind (may be
 *  NULL). */
bool tc_key_origin(const tc_t *tc, const velo_ast_node_t *o,
                   tc_key_kind_t *kind);

/** Hides the key read-outs from the questions asked until tc_keys_show:
 *  a `for k, v in d` value is not a key. Returns what tc_keys_show takes. */
bool tc_keys_hide(tc_t *tc);
void tc_keys_show(tc_t *tc, bool hidden);

/** Refuses (true, diagnosed at @p at) a None literal @p key inserted as a
 *  Set element (@p set_elem) or Dict key of struct type @p kt (NULL: not
 *  one): a struct
 *  slot is nullable (`P | None` is `P`) but a None struct has no `__hash__`.
 *  A None held in a variable is the runtime method-on-None fault on both
 *  backends. */
bool tc_none_key_refused(tc_t *tc, const velo_ast_node_t *key, const type_t *kt,
                         bool set_elem, const velo_ast_node_t *at);

/** D11 (DEC-1405 b): @p key (of type @p kt; with @p k = 1, each element of
 *  the List @p key) is inserted as a Dict key (@p set_elem false) or a Set
 *  element. Refused unless every binding it may share is frozen by an owner
 *  of this task (an immutable local, a key read out; not a parameter, whose
 *  caller may hold the object in a `mut` binding, nor a pair read-out): a
 *  fresh value (a literal, a constructor, a fresh call, `.copy()`) shares
 *  none. */
void tc_check_key_insert(tc_t *tc, const velo_ast_node_t *key, type_t kt, int k,
                         bool set_elem, const velo_ast_node_t *at);

/** tc_check_store_frozen for a store of @p val as a Set element (@p lt: each
 *  element of the List @p val): the key door, then the sharing and reach
 *  bookkeeping, but not D6/D7 (the element is frozen by the Set's type). */
void tc_check_key_store(tc_t *tc, const velo_ast_node_t *obj,
                        const velo_ast_node_t *val, type_t vt, const type_t *lt,
                        const velo_ast_node_t *at);

/* Release the member walks' field-type memo (typecheck teardown). */
void tc_field_memo_free(tc_t *tc);

#endif /* VELO_LANG_TYPECHECK_FROZEN_H */
