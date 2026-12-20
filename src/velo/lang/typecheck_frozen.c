/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_frozen.c
 * @brief Immutability on VALUE flow: the `frozen` and `interior_frozen`
 *        facts and their doors (docs/mutability-design.md sections
 *        1.2-1.7).
 *
 * A value is FROZEN when an immutable binding OWNS it (owner-rooted,
 * DEC-802-3): an immutable parameter, the `self` of a method not declared
 * `mut self`, an immutable local bound to a fresh value, and every value
 * reached from one of those through a field/element chain (`x.f`, `x[i]`,
 * `d.get(k, _)`, a tensor view, a conditional either arm of which is). A
 * fresh value (a literal, a constructor, `.copy()`) is not; a call's result
 * is what its callee may return of its arguments (the borrowing return).
 * The per-binding answer is the `frozen` row of TC_FLOW_FACTS
 * (typecheck_flow.h), with `frozen_origin` (the immutable binding the
 * diagnostic names) and `borrowed` (the binding is a `mut` parameter or `mut
 * self`: its object is the caller's).
 *
 * THE DOORS typecheck_frozen_door.c enforces, every one reading tc_expr_frozen:
 *   - D1/D2, LAZY (DEC-802-2): a `mut` binding may hold a frozen value; the
 *     refusal is at the first in-place mutation through it
 *     (tc_check_frozen_mutation, from check_mutation_root, so a receiver
 *     `mut self` call -- door D4 -- is covered too);
 *   - D3: a frozen argument to a `mut` parameter of a task, a method or a
 *     protocol slot (tc_check_mut_arg);
 *   - D3f: the same through a function value whose type carries the `mut`
 *     position (DEC-802-8 (a): tc_sig_t.mut_params);
 *   - D7: a frozen value stored into the object of a borrowed binding
 *     (tc_check_store_frozen: a field/element store, `append`, `add`).
 *   - D5: a mutation below the own object of an INTERIOR-frozen `mut`
 *     binding (one holding a frozen member: `[ys]`, `Box(ys)`, a shallow
 *     copy, or a binding a frozen value was stored into), and D3/D7 of a
 *     value holding one (interior_typed, type-directed);
 *   - D6: a frozen value stored into a `mut` local marks that local
 *     interior-frozen (sym_set_interior_frozen), unless another binding
 *     shares the stored-into object (DEC-802-9 (b): the `shared` /
 *     `members_shared` marks, share_walk), which is refused instead.
 *   - D8, the borrowing return (DEC-802-4 (b)): each task, method and
 *     lambda has a SUMMARY, the reach of what its `return` / `yield` /
 *     `fail` / `!` may hand back (which parameter, `self` or capture, at
 *     its own object or below; the `reach` flow fact composes it through
 *     the body), computed to a fixpoint in Pass 1.5; every CALL records
 *     its callee's summary and arguments (tc_callrec_*), and its result is
 *     frozen, interior-frozen or shared exactly as the arguments it may
 *     return are (call_borrow_frozen, call_share_walk). A generic, a
 *     generic struct's method or an unknown function value answers by
 *     type; an unknown function value may return a capture.
 *   - D11 (DEC-1405 b): a Dict key or Set element is frozen by its type.
 *     An insertion is frozen or fresh (tc_check_key_insert); a read-out
 *     node the checker marks (tc_key_readout) answers frozen here.
 *
 * Every message names the ORIGIN and offers `mut` there first, a copy
 * second (`.deepcopy()` when the mutation or the callee may reach a nested
 * value), within the 160-byte diagnostic cap.
 *
 * Split by concern: this file keeps the frozen and
 * interior-frozen facts and the share walk; typecheck_frozen_door.c the binding
 * doors, origin diagnostics and the defer checks; typecheck_frozen_borrow.c the
 * borrowing-return summaries and call records. What they call across is
 * declared in typecheck_frozen_internal.h.
 */

#include "velo/lang/typecheck_frozen.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h"  /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/native.h"  /* the list operators' reserved callee names */
#include "velo/lang/prelude.h" /* velo_prelude_callee_is */
#include "velo/lang/set_bulk.h"
#include "velo/lang/typecheck_frozen_internal.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* One level DOWN a field/element chain (`x.f`, `x[i]`, `get`, `pop`):
 * SATURATES at the cap rather than passing it, so a chain of any length
 * still reaches its root's answer (the cap bounds only a fresh spine's
 * member walk, where "not frozen" is the conservative-enough answer). */
static int
frozen_down(int depth)
{
    return depth < TC_FROZEN_MAX_DEPTH ? depth + 1 : depth;
}

/* Does @p proto (a PROTOCOL_DECL) have a `mut self` slot? A protocol whose
 * slots are all `self` exposes no mutation (design 1.2). */
static bool
protocol_has_mut_slot(const velo_ast_node_t *proto)
{
    if (proto == NULL || proto->kind != VELO_AST_PROTOCOL_DECL ||
        proto->b == NULL) {
        return true; /* not a declared protocol: assume the worst */
    }
    for (size_t i = 0; i < proto->b->items.count; i++) {
        const velo_ast_node_t *m = proto->b->items.items[i];
        if (m != NULL && m->items.count > 0 && m->items.items[0] != NULL &&
            m->items.items[0]->flag) {
            return true;
        }
    }
    return false;
}

/** Is @p t MUTABLE-TYPED (design 1.2): can one of the in-place mutations
 *  reach a value of it? List/Dict/Set/Array, a struct (not an `@extern`
 *  handle), a sum, a protocol with a `mut self` slot, a tuple or an error
 *  union holding one. A type variable is not (each clone is asked at its
 *  concrete type). D1 asks it; the binding sites ask tc_type_freezable. */
static bool
tc_type_mutable(type_t t)
{
    switch (t.kind) {
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_ARRAY:
    case TY_SUM:
        return true;
    case TY_STRUCT:
        /* An `@extern` handle is mutated only by foreign calls. */
        return t.sdecl == NULL || !struct_is_extern(t.sdecl);
    case TY_PROTOCOL:
        return protocol_has_mut_slot(t.sdecl);
    case TY_ERRUNION:
    case TY_OPTIONAL:
        return t.elem != NULL && tc_type_mutable(*t.elem);
    case TY_TUPLE:
        if (t.elems != NULL) {
            for (uint32_t i = 0; i < t.nelems; i++) {
                if (t.elems[i] != NULL && tc_type_mutable(*t.elems[i])) {
                    return true;
                }
            }
            return false;
        }
        return t.elem != NULL && tc_type_mutable(*t.elem);
    default:
        /* Scalars, str, bytes, char, enums, range, None, Chan, futures,
         * File/Socket, function values -- and a type variable: a generic
         * body is asked again per clone, at its concrete type. */
        return false;
    }
}

/* @ref tc_type_freezable (typecheck_internal.h). */
bool
tc_type_freezable(type_t t)
{
    switch (t.kind) {
    case TY_PROTOCOL:
        return true;
    case TY_ERRUNION:
    case TY_OPTIONAL:
        return t.elem != NULL && tc_type_freezable(*t.elem);
    case TY_TUPLE:
        if (t.elems != NULL) {
            for (uint32_t i = 0; i < t.nelems; i++) {
                if (t.elems[i] != NULL && tc_type_freezable(*t.elems[i])) {
                    return true;
                }
            }
            return false;
        }
        return t.elem != NULL && tc_type_freezable(*t.elem);
    default:
        return tc_type_mutable(t);
    }
}

/* @ref tc_type_inert (typecheck_frozen.h). */
bool
tc_type_inert(type_t t)
{
    return !tc_type_freezable(t) && t.kind != TY_FUNC && t.kind != TY_ANY &&
           t.kind != TY_VAR;
}

/* Does a value of @p t hold a mutable-typed value INSIDE it (a nested
 * container, a struct field that is one)? Then a copy that must be
 * independent at every depth is `.deepcopy()`, not `.copy()`. A Set's
 * elements and a Dict's keys do not count: they are frozen by their type. */
bool
type_has_mutable_member(tc_t *tc, type_t t)
{
    switch (t.kind) {
    case TY_LIST:
        return t.elem != NULL && tc_type_freezable(*t.elem);
    case TY_SET:
        return false; /* its elements are frozen by its type (D11) */
    case TY_DICT:
        return t.elem != NULL && tc_type_freezable(*t.elem);
    case TY_TUPLE:
        return tc_type_freezable(t);
    case TY_STRUCT: {
        const velo_ast_node_t *sd = t.sdecl;
        if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL) {
            return true;
        }
        /* A generic struct's fields at this instance (the reach walk's
         * substitution, typecheck_annot_reach.c tls_reach). */
        tvar_binding_t *b = NULL;
        int nb = 0;
        if (sd->c != NULL) {
            b = tc_bindings_push(tc);
            if (b == NULL) {
                return true; /* pool exhausted: the conservative answer */
            }
            nb = struct_instance_bindings(&t, b);
        }
        uint16_t saved = tc->cur_mod;
        const velo_ast_node_t *saved_scope = tc->tparam_scope;
        tc->cur_mod = sd->mod_id;
        tc->tparam_scope = sd->c;
        bool r = false;
        for (size_t i = 0; i < sd->items.count && !r; i++) {
            const velo_ast_node_t *f = sd->items.items[i];
            if (f != NULL && f->kind == VELO_AST_FIELD) {
                type_t ft = tc_field_type(tc, f);
                if (b != NULL) {
                    ft = subst(tc, ft, b, nb);
                }
                r = tc_type_freezable(ft);
            }
        }
        tc->tparam_scope = saved_scope;
        tc->cur_mod = saved;
        if (b != NULL) {
            tc_bindings_pop(tc);
        }
        return r;
    }
    case TY_SUM:
    case TY_PROTOCOL:
        return true; /* a variant / satisfier may hold one */
    default:
        return false;
    }
}

tc_frozen_t
frozen_none(void)
{
    return (tc_frozen_t){.frozen = false};
}

/* @ref tc_origin_owned (typecheck_frozen.h). */
bool
tc_origin_owned(const velo_ast_node_t *o)
{
    /* A parameter with a default owns that default when the caller omits
     * the argument, so it counts as an owned origin too; D10 tells it from
     * a local's through tc_origin_rank. */
    return o != NULL && o->kind != VELO_AST_CALL &&
           (o->kind != VELO_AST_PARAM || o->b != NULL);
}

/* @ref tc_origin_rank (typecheck_frozen.h). */
int
tc_origin_rank(const velo_ast_node_t *o)
{
    if (o == NULL || !tc_origin_owned(o)) {
        return 0;
    }
    return o->kind == VELO_AST_PARAM ? 1 : 2;
}

/* @ref tc_origin_better (typecheck_frozen.h). */
bool
tc_origin_better(const velo_ast_node_t *cur, const velo_ast_node_t *cand)
{
    return tc_origin_rank(cand) > tc_origin_rank(cur);
}

/* OR two answers: frozen / borrowed / view on either; the first origin,
 * unless the second ranks higher (tc_origin_rank). */
tc_frozen_t
frozen_or(tc_frozen_t a, tc_frozen_t b)
{
    tc_frozen_t r = a;
    if (b.frozen && (!r.frozen || tc_origin_better(r.origin, b.origin))) {
        r.frozen = true;
        r.origin = b.origin;
        r.holds = b.holds;
    }
    r.borrowed = r.borrowed || b.borrowed;
    r.view = r.view || b.view;
    if (r.owned_below == NULL) {
        r.owned_below = b.owned_below;
    }
    return r;
}

/* A rewritten builtin METHOD call (`d.get(k, v)` -> `get(d, k, v)`): the
 * callee is a bare IDENT spelling @p name and the method rewrite set `flag`.
 * Asked by NAME, not by the call kind in `aux`: record_call_kind writes that
 * only on the recording check, and both checker entries must agree. */
static bool
is_builtin_method(const velo_ast_node_t *e, const char *name)
{
    size_t n = strlen(name);
    return e->a != NULL && e->a->kind == VELO_AST_IDENT && e->flag &&
           e->items.count > 0 && e->a->text_len == n &&
           memcmp(e->a->text, name, n) == 0;
}

/* Does the flagged call @p e name the reserved callee @p name? */
static bool
callee_named(const velo_ast_node_t *e, const char *name)
{
    size_t n = strlen(name);
    return e->a->text_len == n && memcmp(e->a->text, name, n) == 0;
}

/* @ref tc_fresh_spine_operand (typecheck_frozen.h). */
const velo_ast_node_t *
tc_fresh_spine_operand(const velo_ast_node_t *e, const velo_ast_node_t **named)
{
    static const char *const methods[] = {"copy", "keys", "values"};
    *named = NULL;
    if (e == NULL || e->kind != VELO_AST_CALL || e->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *c = e->a;
    for (size_t i = 0; i < sizeof methods / sizeof methods[0]; i++) {
        size_t n = strlen(methods[i]);
        if (c->kind == VELO_AST_ATTR && e->items.count == 0 &&
            c->text_len == n && memcmp(c->text, methods[i], n) == 0) {
            return c->a; /* `x.copy()`, unchecked */
        }
        if (is_builtin_method(e, methods[i])) {
            return e->items.items[0]; /* its checked rewrite */
        }
    }
    if (c->kind != VELO_AST_IDENT || e->items.count == 0 ||
        e->items.items[0]->kind == VELO_AST_KWARG) {
        return NULL;
    }
    if (velo_prelude_callee_is(c, "sorted") ||
        velo_prelude_callee_is(c, "sorted_lt") ||
        velo_prelude_callee_is(c, "sorted_key")) {
        return e->items.items[0]; /* `sorted(x, ...)`, checked */
    }
    if (!e->flag && (callee_named(e, "sorted") ||
                     (callee_named(e, "set") && e->items.count == 1))) {
        *named = c;
        return e->items.items[0];
    }
    return NULL;
}

/* Is @p e a fresh-spine builtin call (tc_fresh_spine_operand) whose operand
 * is a List, Set or Dict whose members are inert (chain_members_inert), so
 * the result shares nothing with it and is as fresh as a literal? Read by
 * call_frozen, the share walk, members_fresh and interior_typed; any other
 * such call (tc_fresh_spine_operand) is a fresh spine sharing its
 * operand's members. `.items()` is a prelude task, judged by its own
 * borrow summary. */
static bool
copy_shares_nothing(tc_t *tc, const velo_ast_node_t *e)
{
    const velo_ast_node_t *named = NULL;
    const velo_ast_node_t *op = tc_fresh_spine_operand(e, &named);
    if (op == NULL) {
        return false;
    }
    if (named != NULL && tc_name_user_bound(tc, named->text, named->text_len)) {
        return false; /* a user's `sorted` or `set`, not the builtin */
    }
    return chain_members_inert(tc, op);
}

/* Is @p e a new Set, Dict or List built from its two operands (`a | b`,
 * `a.union(xs)`, ...: the rewritten call of velo/lang/set_bulk.h; `xs + ys`,
 * `xs * n`, `n * xs`: tc_list_binary's)? A fresh spine that shares its
 * operands' members at every depth, as `copy` shares its receiver's. Read
 * by call_frozen, the share walk and interior_typed (each through
 * bulk_operand) and members_fresh. */
static bool
call_is_bulk_new(const velo_ast_node_t *e)
{
    if (!e->flag || e->a == NULL || e->a->kind != VELO_AST_IDENT ||
        e->items.count != 2) {
        return false;
    }
    return velo_lang_set_bulk_of(e->a->text, e->a->text_len, NULL) ==
               VELO_LANG_SET_BULK_NEW ||
           callee_named(e, VELO_NAT_LIST_CONCAT) ||
           callee_named(e, VELO_NAT_LIST_REPEAT) ||
           callee_named(e, VELO_NAT_LIST_REPEAT_LEFT);
}

/* The operand @p i (0 or 1) of the call_is_bulk_new call @p e whose members
 * the result shares: NULL for a list repeat's count. */
static const velo_ast_node_t *
bulk_operand(const velo_ast_node_t *e, size_t i)
{
    if ((i == 1 && callee_named(e, VELO_NAT_LIST_REPEAT)) ||
        (i == 0 && callee_named(e, VELO_NAT_LIST_REPEAT_LEFT))) {
        return NULL;
    }
    return e->items.items[i];
}

/* The struct a CONSTRUCTOR call builds, or NULL: a bare callee naming a struct
 * in scope from the module being checked that no local shadows (`Box(...)`;
 * another module's struct of that name is not this call's), or a dotted
 * callee on an imported module (`lib.Box(...)`, `A.Box(...)` under `import lib
 * as A`), resolved as check_call does: the module's task wins over its struct
 * of the same name. */
static const velo_ast_node_t *
ctor_struct(tc_t *tc, const velo_ast_node_t *e)
{
    const velo_ast_node_t *c = e->a;
    if (c == NULL || e->flag) {
        return NULL;
    }
    if (c->kind == VELO_AST_IDENT) {
        return sym_find(tc, c->text, c->text_len) == NULL
                   ? struct_lookup(tc, c->text, c->text_len)
                   : NULL;
    }
    if (c->kind != VELO_AST_ATTR) {
        return NULL;
    }
    int mod = tc_module_base(tc, c->a);
    if (mod < 0 || module_member_sig(tc, mod, c->text, c->text_len) != NULL) {
        return NULL;
    }
    return module_member_struct(tc, mod, c->text, c->text_len);
}

/* A struct CONSTRUCTOR call (see ctor_struct). */
static bool
is_struct_ctor(tc_t *tc, const velo_ast_node_t *e)
{
    return ctor_struct(tc, e) != NULL;
}

/* The members of a FRESH spine built from @p items (a literal, a
 * constructor's arguments): nothing at depth 0, an element's answer one
 * level down. */
static tc_frozen_t
spine_frozen(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    tc_frozen_t r = frozen_none();
    if (depth == 0) {
        return r;
    }
    for (size_t i = 0; i < e->items.count; i++) {
        const velo_ast_node_t *v = e->items.items[i];
        if (v != NULL && v->kind == VELO_AST_KWARG) {
            v = v->a;
        }
        if (chain_unfreezable(tc, v)) {
            continue; /* a scalar, a str, a handle: no object to freeze */
        }
        tc_frozen_t f = expr_frozen(tc, v, depth - 1);
        f.view = false;
        r = frozen_or(r, f);
    }
    return r;
}

static tc_frozen_t
call_frozen(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    const velo_ast_node_t *recv = e->items.count > 0 ? e->items.items[0] : NULL;
    if (is_builtin_method(e, "get") || is_builtin_method(e, "setdefault")) {
        /* An element of the receiver, or the fallback (the conditional
         * rule). */
        tc_frozen_t r = expr_frozen(tc, recv, frozen_down(depth));
        if (e->items.count > 2) {
            r = frozen_or(r, expr_frozen(tc, e->items.items[2], depth));
        }
        r.view = true;
        return r;
    }
    if (is_builtin_method(e, "pop") || is_builtin_method(e, "popitem")) {
        tc_frozen_t r = expr_frozen(tc, recv, frozen_down(depth));
        r.view = true;
        return r;
    }
    if (copy_shares_nothing(tc, e)) {
        return frozen_none();
    }
    if (is_builtin_method(e, "copy") || is_builtin_method(e, "values") ||
        is_builtin_method(e, "keys")) {
        /* A fresh spine sharing the receiver's members. */
        tc_frozen_t r =
            depth == 0 ? frozen_none() : expr_frozen(tc, recv, depth);
        r.view = false;
        return r;
    }
    if (call_is_bulk_new(e)) {
        tc_frozen_t r =
            depth == 0 ? frozen_none()
                       : frozen_or(expr_frozen(tc, bulk_operand(e, 0), depth),
                                   expr_frozen(tc, bulk_operand(e, 1), depth));
        r.view = false;
        return r;
    }
    if (is_struct_ctor(tc, e)) {
        return spine_frozen(tc, e, depth);
    }
    if (velo_ast_call_names_tensor_view(e)) {
        /* `t.reshape[...]()` / `.transpose()` / `.slice[...]()`: a view of
         * the receiver's block. A user method of one of those names is
         * judged the same way, which can only refuse more. */
        const velo_ast_node_t *vr = velo_ast_view_recv(e);
        tc_frozen_t r = vr != NULL ? expr_frozen(tc, vr, depth) : frozen_none();
        r.view = true;
        return r;
    }
    /* A builtin builds a FRESH value; a task / method / function value's
     * result borrows what its callee may return (DEC-802-4 (b)). */
    return call_borrow_frozen(tc, e, depth);
}

/* expr_frozen's BINARY arm past a quiet dunder, at @p depth >= 1:
 * `frozen_or(a, b)` down the chain's left spine, looped rather than
 * recursed; a spine node with a call record (a quiet dunder) ends the loop
 * and answers through expr_frozen. */
static tc_frozen_t
binary_frozen(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(e, &spine, &ns)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, e, "out of memory");
        return frozen_none();
    }
    size_t plain = 1; /* spine[0..plain) are plain BINARY nodes */
    while (plain < ns && rec_find(tc, spine[plain]) == NULL) {
        plain++;
    }
    const velo_ast_node_t *bottom =
        plain < ns ? spine[plain] : spine[ns - 1]->a;
    tc_frozen_t r = expr_frozen(tc, bottom, depth);
    for (size_t i = plain; i-- > 0;) {
        r = frozen_or(r, expr_frozen(tc, spine[i]->b, depth));
        r.view = false;
    }
    free((void *)spine);
    return r;
}

/* Can a value of @p t hold a List, Dict or Set (through a tuple, an optional
 * or an error union)? A struct or Array capture is copied or read-only. */
static bool
pf_holds(type_t t)
{
    switch (t.kind) {
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
        return true;
    case TY_OPTIONAL:
    case TY_ERRUNION:
        return t.elem != NULL && pf_holds(*t.elem);
    case TY_TUPLE:
        if (t.elems != NULL) {
            for (uint32_t i = 0; i < t.nelems; i++) {
                if (t.elems[i] != NULL && pf_holds(*t.elems[i])) {
                    return true;
                }
            }
            return false;
        }
        return t.elem != NULL && pf_holds(*t.elem);
    default:
        return false;
    }
}

tc_frozen_t
expr_frozen(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    if (e == NULL || depth > TC_FROZEN_MAX_DEPTH) {
        return frozen_none();
    }
    int kd = key_readout_depth(tc, e, NULL);
    if (kd >= 0 && depth >= kd) {
        /* A Dict key or Set element read out (D11). */
        return (tc_frozen_t){.frozen = true, .origin = e, .view = true};
    }
    switch (e->kind) {
    case VELO_AST_IDENT: {
        const sym_t *s = sym_find(tc, e->text, e->text_len);
        if (s == NULL) {
            return frozen_none(); /* a task name, a folded const: fresh */
        }
        if (borrow_ignored(tc, s) || borrow_skipped(tc, e)) {
            return frozen_none(); /* a lambda parameter (tc_lambda_borrow) */
        }
        /* Inside a parallel for a captured container is frozen: a write
         * through any alias of it is refused. Nested parallel loops are
         * refused, so the innermost one governs. */
        for (int li = tc->n_loops - 1; li >= 0; li--) {
            if (!tc->loops[li].is_parallel) {
                continue;
            }
            if ((int)(s - tc->syms) < tc->loops[li].boundary &&
                pf_holds(s->flow.ty)) {
                return (tc_frozen_t){.frozen = true, .origin = e, .view = true};
            }
            break;
        }
        /* A member of an interior-frozen name is frozen (design 1.3). */
        bool in = !s->flow.frozen && depth >= 1 && s->flow.interior_frozen;
        return (tc_frozen_t){.frozen = s->flow.frozen || in,
                             .origin = in ? s->flow.interior_origin
                                          : s->flow.frozen_origin,
                             .owned_below = s->flow.owned_below,
                             .holds = in,
                             .borrowed = s->flow.borrowed,
                             .view = true};
    }
    case VELO_AST_ATTR:
    case VELO_AST_INDEX:
        if (e->kind == VELO_AST_INDEX && rec_find(tc, e) != NULL) {
            return call_borrow_frozen(tc, e, depth); /* quiet `__getitem__` */
        }
        /* A module member `m.X` ends at the module's IDENT, which no local
         * binds, so it answers "fresh" with or without the recording-only
         * MODULE_MEMBER stamp: nothing here reads that stamp. */
        return expr_frozen(tc, e->a, frozen_down(depth));
    case VELO_AST_UNARY:
        return call_borrow_frozen(tc, e, depth); /* quiet `__neg__` */
    case VELO_AST_TRYPROP:
        return expr_frozen(tc, e->a, depth);
    case VELO_AST_COND:
        return frozen_or(expr_frozen(tc, e->b, depth),
                         expr_frozen(tc, e->c, depth));
    case VELO_AST_SLICE: {
        if (velo_ast_tensor_slice_is_rows(e)) {
            /* An Array's row range is a view of the base's block. */
            tc_frozen_t r = expr_frozen(tc, e->a, depth);
            r.view = true;
            return r;
        }
        tc_frozen_t r =
            depth == 0 ? frozen_none() : expr_frozen(tc, e->a, depth);
        r.view = false;
        return r;
    }
    case VELO_AST_LIST:
    case VELO_AST_SET:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
        return spine_frozen(tc, e, depth);
    case VELO_AST_COMPREHENSION: {
        /* A fresh spine whose elements may hold any member of the iterable
         * (an element expression over the binder, whose unwritable
         * spelling does not resolve here) or a captured name's value. */
        if (depth == 0) {
            return frozen_none();
        }
        tc_frozen_t r = expr_frozen(tc, e->c, TC_FROZEN_MAX_DEPTH);
        r = frozen_or(r, expr_frozen(tc, e->a, depth - 1));
        r = frozen_or(r, expr_frozen(tc, e->b, depth - 1));
        r.view = false;
        return r;
    }
    case VELO_AST_BINARY: {
        if (rec_find(tc, e) != NULL) {
            return call_borrow_frozen(tc, e, depth); /* a quiet dunder */
        }
        /* `xs + ys`, `[ys] * n`: a fresh spine sharing the operands'
         * members. */
        if (depth == 0) {
            return frozen_none();
        }
        return binary_frozen(tc, e, depth);
    }
    case VELO_AST_CALL:
        return call_frozen(tc, e, depth);
    default:
        return frozen_none();
    }
}

/** THE ONE PREDICATE: is the value at @p depth below @p e
 *  (0 = @p e itself, 1 = its elements/fields, ...) owned by an immutable
 *  binding? @p e must already be checked (rewrites done). Readers: the
 *  binding sites through tc_bind_frozen (LET/ASSIGN in check_assign_target,
 *  a `for`/comprehension variable at depth 1 of its iterable, a match
 *  capture at its tc_t.match_depth below tc_t.match_subject),
 *  check_mutation_root (through the root's sym fact,
 *  tc_check_frozen_mutation: D1/D2 lazily, D4; or, for a root that is not
 *  a name, tc_check_frozen_object), the D3/D3f argument binders
 *  (tc_check_mut_arg), the D6/D7 stores (tc_check_store_frozen) and, one
 *  level below a value, the interior fact (tc_expr_frozen_member,
 *  tc_bind_frozen). A CALL's result answers for the arguments its callee
 *  may return (the borrowing return, DEC-802-4 (b): tc_callrec_open). */
static tc_frozen_t
tc_expr_frozen(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    return expr_frozen(tc, e, depth);
}

/* ---- sharing: which bindings may reach the same object (DEC-802-9) ------ */

static void
share_walk_step(velo_ast_walk_t *w, const velo_ast_node_t *e, uintptr_t tag,
                void *ctx)
{
    const share_walk_q_t *q = ctx;
    tc_t *tc = q->tc;
    int d = (int)(tag >> 16);
    int k = (int)(tag & 0xffffU);
    if (k > TC_FROZEN_MAX_DEPTH) {
        return;
    }
    if (q->keys) {
        tc_key_kind_t kind = TC_KEY_PURE;
        int kd = key_readout_depth(tc, e, &kind);
        if (kd >= 0 && k >= kd && kind != TC_KEY_PAIR_VALUE) {
            return; /* a Dict key or Set element read out: frozen */
        }
    }
    if (d > TC_FROZEN_MAX_DEPTH) {
        d = TC_FROZEN_MAX_DEPTH; /* every visitor reads only d == 0 */
    }
    /* The value depth a fresh spine's member is walked at. */
    int fd = k == 0 ? d + 1 : d;
    switch (e->kind) {
    case VELO_AST_IDENT: {
        sym_t *s =
            borrow_skipped(tc, e) ? NULL : sym_find(tc, e->text, e->text_len);
        if (s != NULL) {
            q->fn(tc, s, k, d, q->ctx);
        }
        return;
    }
    case VELO_AST_KWARG:
    case VELO_AST_TRYPROP:
        velo_ast_walk_push(w, e->a, SHARE_TAG(d, k));
        return;
    case VELO_AST_ATTR:
    case VELO_AST_INDEX:
        if (e->kind == VELO_AST_INDEX && rec_find(tc, e) != NULL) {
            call_share_walk(w, q, e, d, k); /* quiet `__getitem__` */
            return;
        }
        if (k == 0 && chain_unfreezable(tc, e)) {
            return; /* a scalar, a str, a handle: no object to share */
        }
        velo_ast_walk_push(w, e->a, SHARE_TAG(d, k + 1));
        return;
    case VELO_AST_UNARY:
        call_share_walk(w, q, e, d, k); /* quiet `__neg__` */
        return;
    case VELO_AST_COND:
        velo_ast_walk_push(w, e->b, SHARE_TAG(d, k));
        velo_ast_walk_push(w, e->c, SHARE_TAG(d, k));
        return;
    case VELO_AST_SLICE:
        if (velo_ast_tensor_slice_is_rows(e)) {
            velo_ast_walk_push(w, e->a, SHARE_TAG(d, k)); /* a view */
            return;
        }
        /* A fresh spine of the base's members. */
        velo_ast_walk_push(w, e->a, SHARE_TAG(fd, k == 0 ? 1 : k));
        return;
    case VELO_AST_BINARY:
        if (rec_find(tc, e) != NULL) {
            call_share_walk(w, q, e, d, k); /* a quiet dunder */
            return;
        }
        velo_ast_walk_push(w, e->a, SHARE_TAG(fd, k == 0 ? 1 : k));
        velo_ast_walk_push(w, e->b, SHARE_TAG(fd, k == 0 ? 1 : k));
        return;
    case VELO_AST_COMPREHENSION:
        velo_ast_walk_push(w, e->c, SHARE_TAG(fd, k == 0 ? 1 : k));
        velo_ast_walk_push(w, e->a, SHARE_TAG(fd, k == 0 ? 0 : k - 1));
        velo_ast_walk_push(w, e->b, SHARE_TAG(fd, k == 0 ? 0 : k - 1));
        return;
    case VELO_AST_LIST:
    case VELO_AST_SET:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
        break;
    case VELO_AST_CALL: {
        const velo_ast_node_t *recv =
            e->items.count > 0 ? e->items.items[0] : NULL;
        if (is_builtin_method(e, "get") ||
            (is_builtin_method(e, "pop") || is_builtin_method(e, "popitem")) ||
            is_builtin_method(e, "setdefault")) {
            velo_ast_walk_push(w, recv, SHARE_TAG(d, k + 1));
            if (e->items.count > 2) {
                velo_ast_walk_push(w, e->items.items[2], SHARE_TAG(d, k));
            }
            return;
        }
        if (copy_shares_nothing(tc, e)) {
            return;
        }
        if (is_builtin_method(e, "copy") || is_builtin_method(e, "values") ||
            is_builtin_method(e, "keys")) {
            velo_ast_walk_push(w, recv, SHARE_TAG(fd, k == 0 ? 1 : k));
            return;
        }
        if (call_is_bulk_new(e)) {
            for (size_t i = 0; i < 2; i++) {
                const velo_ast_node_t *op = bulk_operand(e, i);
                if (op != NULL) {
                    velo_ast_walk_push(w, op, SHARE_TAG(fd, k == 0 ? 1 : k));
                }
            }
            return;
        }
        if (velo_ast_call_names_tensor_view(e)) {
            velo_ast_walk_push(w, velo_ast_view_recv(e), SHARE_TAG(d, k));
            return;
        }
        if (!is_struct_ctor(tc, e)) {
            call_share_walk(w, q, e, d, k);
            return;
        }
        break;
    }
    default:
        return;
    }
    /* A literal or a constructor: a fresh spine of its items. */
    for (size_t i = 0; i < e->items.count; i++) {
        velo_ast_walk_push(w, e->items.items[i],
                           SHARE_TAG(fd, k == 0 ? 0 : k - 1));
    }
}

/* Walk @p e for the bindings whose objects its value (at depth @p d of the
 * new value, depth @p k into @p e's own chain) may share. A call's result
 * reaches what its callee may return (call_share_walk), whose arguments
 * join this walk's worklist; one outermost walk shares one call memo. */
void
share_walk(tc_t *tc, const velo_ast_node_t *e, int d, int k, share_fn_t fn,
           void *ctx)
{
    if (k > TC_FROZEN_MAX_DEPTH) {
        return;
    }
    if (d > TC_FROZEN_MAX_DEPTH) {
        d = TC_FROZEN_MAX_DEPTH;
    }
    bool counted = share_walk_enter(tc);
    share_walk_q_t q = {tc, fn, ctx, false};
    (void)velo_ast_walk(e, SHARE_TAG(d, k), share_walk_step, &q);
    share_walk_leave(tc, counted);
}

/* share_walk for a key insertion (D11): the bindings the value at
 * depth @p k into @p e (and every member of it) may share, past the Dict
 * keys and Set elements read out on the way (not a TC_KEY_PAIR_VALUE
 * read-out, which may be a Dict's value). */
void
share_walk_keys(tc_t *tc, const velo_ast_node_t *e, int k, share_fn_t fn,
                void *ctx)
{
    if (k > TC_FROZEN_MAX_DEPTH) {
        return;
    }
    bool counted = share_walk_enter(tc);
    share_walk_q_t q = {tc, fn, ctx, true};
    (void)velo_ast_walk(e, SHARE_TAG(0, k), share_walk_step, &q);
    share_walk_leave(tc, counted);
}

/* What a binding site's share_walk marks: the new value's answer, and the
 * name being REBOUND (NULL: a fresh one), whose old value no binding holds
 * once the rebinding lands. */
typedef struct {
    tc_frozen_t *f;
    const char *self;
    uint32_t self_len;
} share_mark_ctx_t;

/* share_walk's visitor for a binding site: the reached binding is marked
 * (its own object, or an object below it), and so is the new value. A
 * name rebound to a value reaching its own old one (`body = f(body)`)
 * shares only what the old value shared. */
static void
share_mark(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    (void)tc;
    share_mark_ctx_t *c = ctx;
    bool self = c->self != NULL && s->name != NULL && s->len == c->self_len &&
                memcmp(s->name, c->self, c->self_len) == 0;
    if (self && !s->flow.shared && (k == 0 || !s->flow.members_shared)) {
        return;
    }
    if (!self) {
        if (k == 0) {
            s->flow.shared = true;
        } else {
            s->flow.members_shared = true;
        }
    }
    if (d == 0) {
        c->f->shared = true;
    } else {
        c->f->members_shared = true;
    }
}

/* share_walk's visitor for a store: mark the reached binding (and note in
 * @p ctx, a bool, when there is one). */
void
share_root(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    (void)tc;
    (void)d;
    if (ctx != NULL) {
        *(bool *)ctx = true;
    }
    if (k == 0) {
        s->flow.shared = true;
    } else {
        s->flow.members_shared = true;
    }
}

/* Mark every binding the value of @p e's depth @p k may share with, and
 * the new binding's own marks in @p f (DEC-802-9); @p self, the target a
 * rebinding overwrites, or NULL. */
void
note_shares(tc_t *tc, const velo_ast_node_t *e, int k, tc_frozen_t *f,
            const velo_ast_node_t *self)
{
    share_mark_ctx_t c = {.f = f};
    if (self != NULL && self->text != NULL &&
        (self->kind == VELO_AST_IDENT || self->kind == VELO_AST_LET)) {
        c.self = self->text;
        c.self_len = self->text_len;
    }
    share_walk(tc, e, 0, k, share_mark, &c);
}

/* The value at @p depth below @p e (of type @p ty) is not frozen itself:
 * is a member of it? Into @p f. */
static void member_interior(tc_t *tc, const velo_ast_node_t *e, int depth,
                            type_t ty, tc_frozen_t *f);

/* @ref tc_expr_frozen_member (typecheck_internal.h). */
tc_frozen_t
tc_expr_frozen_member(tc_t *tc, const velo_ast_node_t *e, int depth, type_t ty)
{
    tc_frozen_t f = expr_frozen(tc, e, depth);
    f.view = false;
    if (!f.frozen) {
        member_interior(tc, e, depth, ty, &f);
    }
    f.key_changeable = f.frozen && key_changeable(tc, e, depth, ty);
    note_shares(tc, e, depth, &f, NULL);
    f.reach = reach_of(tc, e, 0, depth);
    return f;
}

/* @ref sym_set_frozen (typecheck_internal.h). */
void
sym_set_frozen(tc_t *tc, const char *name, uint32_t len, tc_frozen_t f)
{
    sym_t *s = sym_find(tc, name, len);
    if (s != NULL) {
        bool in =
            !f.frozen && f.interior && type_has_mutable_member(tc, s->flow.ty);
        s->flow.frozen = f.frozen;
        s->flow.frozen_origin = f.frozen ? f.origin : NULL;
        s->flow.borrowed = f.borrowed;
        s->flow.interior_frozen = in;
        s->flow.interior_origin = in ? f.interior_origin : NULL;
        s->flow.shared = f.shared;
        s->flow.members_shared = f.members_shared;
        s->flow.key_changeable = f.key_changeable;
        s->flow.reach = f.reach;
        s->flow.fn_src = f.fn_src;
        s->flow.owned_below = f.owned_below;
    }
}

/* @ref tc_rebind_frozen (typecheck_internal.h). */
void
tc_rebind_frozen(tc_rebind_t *r, tc_frozen_t f)
{
    r->frozen = f.frozen;
    r->frozen_origin = f.frozen ? f.origin : NULL;
    r->borrowed = f.borrowed;
    r->interior_frozen = !f.frozen && f.interior;
    r->interior_origin = r->interior_frozen ? f.interior_origin : NULL;
    r->shared = f.shared;
    r->members_shared = f.members_shared;
    r->key_changeable = f.key_changeable;
    r->reach = f.reach;
    r->fn_src = f.fn_src;
    r->owned_below = f.owned_below;
}

/* @ref sym_set_interior_frozen (typecheck_internal.h). */
void
sym_set_interior_frozen(sym_t *s, const velo_ast_node_t *origin)
{
    if (s == NULL || s->flow.frozen) {
        return;
    }
    if (!s->flow.interior_frozen ||
        tc_origin_better(s->flow.interior_origin, origin)) {
        s->flow.interior_frozen = true;
        s->flow.interior_origin = origin;
    }
}

/* Is @p name (of @p len bytes) a name the COMPILER minted -- a desugaring's
 * temporary (`unpack___I___0` of `a, b = e`, the `parallel for` rows)? The
 * internal joint is unforgeable from source (mangle.h). Such a temporary is
 * no owner a program can name: the destructured targets are. */
bool
name_is_minted(const char *name, uint32_t len)
{
    const char *j = VELO_MANGLE_JOINT_INTERNAL;
    size_t jl = strlen(j);
    for (uint32_t i = 0; name != NULL && i + jl <= len; i++) {
        if (memcmp(name + i, j, jl) == 0) {
            return true;
        }
    }
    return false;
}

/* @ref tc_chain_link (typecheck_frozen.h). */
bool
tc_chain_link(const velo_ast_node_t *e)
{
    return e != NULL &&
           (e->kind == VELO_AST_ATTR || e->kind == VELO_AST_INDEX ||
            velo_ast_tensor_slice_is_rows(e));
}

/* The root name of @p e's field/element chain, or NULL. */
const velo_ast_node_t *
chain_root(const velo_ast_node_t *e)
{
    while (tc_chain_link(e)) {
        e = e->a;
    }
    return e != NULL && e->kind == VELO_AST_IDENT ? e : NULL;
}

/* At most this many members, over all of a conditional's arms, make a
 * literal a mark (literal_members' buffer); a longer literal is no mark and
 * takes the conservative path a name's value does. */
#define MARK_MEMBERS_MAX 32

/* The length of the literal mark @p o (every arm of a conditional has it)
 * into *@p len and its member count over all arms into *@p total; false
 * when @p o is no mark. */
static bool
literal_mark_shape(const velo_ast_node_t *o, size_t *len, size_t *total)
{
    if (o == NULL) {
        return false;
    }
    if (o->kind == VELO_AST_COND) {
        size_t lb = 0;
        size_t tb = 0;
        size_t lc = 0;
        size_t tc2 = 0;
        if (!literal_mark_shape(o->b, &lb, &tb) ||
            !literal_mark_shape(o->c, &lc, &tc2) || lb != lc) {
            return false;
        }
        *len = lb;
        *total = tb + tc2;
        return *total <= MARK_MEMBERS_MAX;
    }
    if (o->kind != VELO_AST_TUPLE && o->kind != VELO_AST_LIST) {
        return false;
    }
    *len = o->items.count;
    *total = o->items.count;
    return *total <= MARK_MEMBERS_MAX;
}

/* Is @p o a literal mark: a TUPLE/LIST literal, or a conditional whose
 * arms both are, of one length (`(..) if c else (..)`, each arm asked
 * separately; a position or a slice then names a member in every arm),
 * with at most MARK_MEMBERS_MAX members in all? */
static bool
is_literal_mark(const velo_ast_node_t *o)
{
    size_t len = 0;
    size_t total = 0;
    return literal_mark_shape(o, &len, &total);
}

/* Is @p o the MARK a compiler-minted destructuring temporary carries when
 * it owns fresh members (tc_bind_frozen): the temporary's own binding node
 * (a minted name), or -- when its right-hand side is a literal mark
 * (is_literal_mark) -- that right side, so each target can ask about ITS
 * member (mixed_member). No binding a program can name is either. */
bool
is_minted_mark(const velo_ast_node_t *o)
{
    if (o == NULL) {
        return false;
    }
    if (is_literal_mark(o)) {
        return true;
    }
    return o->text != NULL && name_is_minted(o->text, o->text_len);
}

/* The constant index @p n (`3`, or `-3` from the end, of a sequence of @p
 * len items) as a position into it; false when it is not one or is out of
 * range. */
static bool
const_position(const velo_ast_node_t *n, size_t len, size_t *pos)
{
    bool neg = false;
    if (n != NULL && n->kind == VELO_AST_UNARY && n->op == VELO_TOK_MINUS) {
        neg = true;
        n = n->a;
    }
    if (n == NULL || n->kind != VELO_AST_INT || n->text == NULL) {
        return false;
    }
    size_t i = 0;
    for (uint32_t k = 0; k < n->text_len; k++) {
        char c = n->text[k];
        if (c < '0' || c > '9' || i > len) {
            return false;
        }
        i = i * 10 + (size_t)(c - '0');
    }
    if (neg) {
        if (i == 0 || i > len) {
            return false;
        }
        *pos = len - i;
        return true;
    }
    *pos = i;
    return i < len;
}

/* The members of the literal mark @p lit that the target expression @p e
 * reads (the parser's desugaring: `<tmp>[i]`, `<tmp>[-i]` or a starred
 * `<tmp>[k:-j]`), into @p out (at most @p cap; a conditional mark gives
 * each arm's). The count, 0 when @p e reads none the mark can name. */
static size_t
literal_members(const velo_ast_node_t *lit, const velo_ast_node_t *e,
                const velo_ast_node_t **out, size_t cap)
{
    if (lit == NULL || e == NULL || cap == 0) {
        return 0;
    }
    if (lit->kind == VELO_AST_COND) {
        size_t n = literal_members(lit->b, e, out, cap);
        size_t m = n == 0 ? 0 : literal_members(lit->c, e, out + n, cap - n);
        return m == 0 ? 0 : n + m;
    }
    if (lit->kind != VELO_AST_TUPLE && lit->kind != VELO_AST_LIST) {
        return 0;
    }
    size_t len = lit->items.count;
    size_t i = 0;
    if (e->kind == VELO_AST_INDEX) {
        if (!const_position(e->b, len, &i)) {
            return 0;
        }
        out[0] = lit->items.items[i];
        return 1;
    }
    if (e->kind != VELO_AST_SLICE || e->items.count > 0) {
        return 0;
    }
    size_t lo = 0;
    size_t hi = len;
    if ((e->b != NULL && !const_position(e->b, len + 1, &lo)) ||
        (e->c != NULL && !const_position(e->c, len + 1, &hi))) {
        return 0;
    }
    if (e->c != NULL && e->c->kind == VELO_AST_UNARY) {
        hi = hi - 1; /* `-j` against len + 1 counted one too many */
    }
    size_t n = 0;
    for (i = lo; i < hi && n < cap; i++) {
        out[n++] = lit->items.items[i];
    }
    return i < hi ? 0 : n;
}

/* A target @p e reads members of a minted temporary that carries the mark
 * (@p r, frozen with a minted-mark origin): is one of them a VIEW of some
 * binding (true; @p out = the views' answer: `(a, b) = (zs, ys)` gives `a`
 * zs's and `b` ys's; a conditional's arms together), or are they fresh
 * (false: the target owns it, and what it holds is the interior walks'
 * question, asked per member)? Only a literal mark can tell the members
 * apart; any other mark means every member is fresh (an ordinary call's
 * result). */
bool
mixed_member(tc_t *tc, const velo_ast_node_t *e, tc_frozen_t r,
             tc_frozen_t *out)
{
    const velo_ast_node_t *m[MARK_MEMBERS_MAX];
    size_t n = literal_members(r.origin, e, m, MARK_MEMBERS_MAX);
    tc_frozen_t f = frozen_none();
    bool view = false;
    for (size_t i = 0; i < n; i++) {
        tc_frozen_t g = expr_frozen(tc, m[i], 0);
        if (g.view) {
            f = view ? frozen_or(f, g) : g;
            view = true;
        }
    }
    if (!view) {
        return false;
    }
    *out = f;
    return true;
}

/* What a value made of several members, or held by one, may share: the
 * frozen answer at any depth below @p m (a view, or a member of a fresh
 * spine that views), as a view. Conservative: a target reading it is
 * treated as sharing that origin. */
tc_frozen_t
members_answer(tc_t *tc, const velo_ast_node_t *m)
{
    tc_frozen_t f = frozen_none();
    for (int d = 0; d <= TC_FROZEN_MAX_DEPTH && !f.frozen; d++) {
        f = frozen_or(f, expr_frozen(tc, m, d));
    }
    if (f.frozen) {
        f.view = true;
    }
    return f;
}

/* A nested target list's own temporary, bound to @p rhs = `<tmp>[i]` of an
 * outer temporary that carries a literal mark (`(a, b), c = (([1], zs), 5)`
 * binds `<tmp2> = <tmp>[0]`): it takes ITS member's answer, as the flat
 * desugar's targets do (mixed_member), so the inner targets ask about
 * their own members. A literal member becomes the inner mark, a view keeps
 * what it views, a member whose own members are fresh (members_fresh) is
 * the inner temporary's own (@p self_origin), and any other member keeps
 * its members' answer; a starred slice is a fresh List. A conditional
 * mark's arms are answered together, conservatively (members_answer).
 * False when @p rhs reads no member of a literal mark. */
bool
nested_member_frozen(tc_t *tc, const velo_ast_node_t *rhs,
                     const velo_ast_node_t *self_origin, tc_frozen_t *out)
{
    bool slice = rhs->kind == VELO_AST_SLICE;
    tc_frozen_t r = expr_frozen(tc, slice ? rhs->a : rhs, 0);
    if (!r.frozen || !is_minted_mark(r.origin)) {
        return false;
    }
    const velo_ast_node_t *ms[MARK_MEMBERS_MAX];
    size_t n = literal_members(r.origin, rhs, ms, MARK_MEMBERS_MAX);
    if (n == 0) {
        return false;
    }
    if (slice) {
        /* A starred target's slice is a fresh List; what its members hold
         * is the interior walk's question (interior_typed, per member). */
        *out = frozen_none();
        return true;
    }
    if (n > 1) {
        tc_frozen_t f = frozen_none();
        for (size_t i = 0; i < n; i++) {
            f = frozen_or(f, members_answer(tc, ms[i]));
        }
        f.view = false;
        if (!f.frozen) {
            f = (tc_frozen_t){.frozen = true, .origin = self_origin};
        }
        *out = f;
        return true;
    }
    const velo_ast_node_t *m = ms[0];
    if (is_literal_mark(m)) {
        *out = (tc_frozen_t){.frozen = true, .origin = m};
        return true;
    }
    tc_frozen_t f = expr_frozen(tc, m, 0);
    if (f.view) {
        f.view = false;
        *out = f;
        return true;
    }
    f = expr_frozen(tc, m, 1);
    f.view = false;
    if (!f.frozen && members_fresh(tc, m)) {
        f = members_answer(tc, m);
        f.view = false;
        if (!f.frozen) {
            f = (tc_frozen_t){.frozen = true, .origin = self_origin};
        }
    }
    *out = f;
    return true;
}

/* What an IMMUTABLE binding of @p e takes: a view keeps its root's answer
 * (owner-rooted: an immutable view into a `mut` root stays unfrozen; its
 * `borrowed` too, which a `mut` alias of the binding reads for D7), a fresh
 * value is OWNED by the binding (frozen, origin = @p self_origin). A
 * conditional asks each arm. A view into a compiler-minted temporary that
 * owns fresh members (the mark: `a, b = make()` binds `a =
 * unpack___I___0[0]`) is owned by the binding instead -- the message names
 * the target, the name a program can make `mut` -- unless its own member of
 * a literal is a view (`(a, b) = (zs, [2])`: `a` views `zs`). */
tc_frozen_t
owned_frozen(tc_t *tc, const velo_ast_node_t *e,
             const velo_ast_node_t *self_origin)
{
    if (e != NULL && e->kind == VELO_AST_COND) {
        return frozen_or(owned_frozen(tc, e->b, self_origin),
                         owned_frozen(tc, e->c, self_origin));
    }
    tc_frozen_t r = expr_frozen(tc, e, 0);
    if (r.frozen && is_minted_mark(r.origin)) {
        tc_frozen_t v;
        if (mixed_member(tc, e, r, &v)) {
            return v;
        }
        r.view = false;
    }
    if (!r.view) {
        r.frozen = true;
        r.origin = self_origin;
        r.borrowed = false;
    }
    return r;
}

/* Does @p rhs hand a compiler-minted temporary at least one FRESH member
 * (nothing else holds it), so the temporary owns that member? An ordinary
 * call's result (fresh until M6); a literal or a constructor with a member
 * that is not a view of a binding (or with no members). Not: a name or
 * chain (`(ys, k) = t` with `mut t` leaves `ys` a view, owner-rooted),
 * `.copy()`/`values()`/`keys()` (a fresh spine sharing the receiver's
 * members; one of inert members, copy_shares_nothing, is fresh),
 * `get`/`pop`/a tensor view. A literal's members are then told
 * apart per target (mixed_member); a constructor's are not, so its every
 * target is owned -- conservative toward REFUSING. */
bool
members_fresh(tc_t *tc, const velo_ast_node_t *rhs)
{
    if (rhs == NULL) {
        return false;
    }
    switch (rhs->kind) {
    case VELO_AST_COND:
        return members_fresh(tc, rhs->b) || members_fresh(tc, rhs->c);
    case VELO_AST_TRYPROP:
        return members_fresh(tc, rhs->a);
    case VELO_AST_LIST:
    case VELO_AST_SET:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
        break;
    case VELO_AST_CALL:
        if (copy_shares_nothing(tc, rhs)) {
            return true;
        }
        if (is_builtin_method(rhs, "get") ||
            (is_builtin_method(rhs, "pop") ||
             is_builtin_method(rhs, "popitem")) ||
            is_builtin_method(rhs, "setdefault") ||
            is_builtin_method(rhs, "copy") ||
            is_builtin_method(rhs, "values") ||
            is_builtin_method(rhs, "keys") || call_is_bulk_new(rhs) ||
            velo_ast_call_names_tensor_view(rhs)) {
            return false;
        }
        if (!is_struct_ctor(tc, rhs)) {
            /* A call whose callee returns nothing it was handed. */
            return !call_borrows(tc, rhs);
        }
        break;
    default:
        return false;
    }
    if (rhs->items.count == 0) {
        return true;
    }
    for (size_t i = 0; i < rhs->items.count; i++) {
        const velo_ast_node_t *v = rhs->items.items[i];
        if (v != NULL && v->kind == VELO_AST_KWARG) {
            v = v->a;
        }
        if (v != NULL && !expr_frozen(tc, v, 0).view) {
            return true;
        }
    }
    return false;
}

/* An unknown member type (a mismatched literal, an unsubstituted type
 * variable): asked as if it could hold a mutable value. */
static type_t
member_unknown(void)
{
    return scalar(TY_ANY);
}

static bool
member_may_freeze(type_t mt)
{
    return mt.kind == TY_ANY || mt.kind == TY_VAR || tc_type_freezable(mt);
}

/* The interior walkers' answer over several operands: hit when any is, the
 * origin the highest-ranked one (tc_origin_rank, so D10's yield summary
 * sees an owned local over a defaulted parameter), else the first. */
typedef struct {
    bool hit;
    const velo_ast_node_t *o;
} ohit_t;

/* Fold one operand's answer (@p h, the origin at @p op) into @p acc; true
 * once an owned origin is found (no later operand can change the answer).
 * @p op is read here, after the call that answered @p h wrote it. */
static bool
ohit_take(ohit_t *acc, bool h, const velo_ast_node_t *const *op)
{
    const velo_ast_node_t *o = *op;
    if (h && (!acc->hit || tc_origin_better(acc->o, o))) {
        acc->hit = true;
        acc->o = o;
    }
    return acc->hit && tc_origin_rank(acc->o) == 2;
}

static bool
ohit_out(ohit_t acc, const velo_ast_node_t **origin)
{
    if (acc.hit) {
        *origin = acc.o;
    }
    return acc.hit;
}

/* Is @p e (of type @p ty) frozen, or does it hold a frozen member? */
static bool
frozen_any(tc_t *tc, const velo_ast_node_t *e, type_t ty,
           const velo_ast_node_t **origin)
{
    if (e != NULL && e->kind == VELO_AST_KWARG) {
        e = e->a;
    }
    tc_frozen_t f = expr_frozen(tc, e, 0);
    if (f.frozen && is_minted_mark(f.origin)) {
        const velo_ast_node_t *m[MARK_MEMBERS_MAX];
        size_t n = literal_members(f.origin, e, m, MARK_MEMBERS_MAX);
        for (size_t i = 0; i < n; i++) {
            if (frozen_any(tc, m[i], ty, origin)) {
                return true;
            }
        }
        return false;
    }
    if (f.frozen && member_may_freeze(ty)) {
        *origin = f.origin;
        return true;
    }
    return interior_typed(tc, e, ty, origin);
}

/* The type of the @p i-th item of the literal or constructor @p e whose
 * type is @p ty (DICT: alternating key, value). */
static type_t
item_type(tc_t *tc, const velo_ast_node_t *e, type_t ty, size_t i)
{
    switch (e->kind) {
    case VELO_AST_LIST:
    case VELO_AST_SET:
        return (ty.kind == TY_LIST || ty.kind == TY_SET) && ty.elem != NULL
                   ? *ty.elem
                   : member_unknown();
    case VELO_AST_DICT:
        if (ty.kind != TY_DICT) {
            return member_unknown();
        }
        if (i % 2 == 0) {
            return ty.key != NULL ? *ty.key : member_unknown();
        }
        return ty.elem != NULL ? *ty.elem : member_unknown();
    case VELO_AST_TUPLE:
        if (ty.kind == TY_TUPLE && ty.elems != NULL && i < ty.nelems &&
            ty.elems[i] != NULL) {
            return *ty.elems[i];
        }
        return ty.kind == TY_TUPLE && ty.elem != NULL ? *ty.elem
                                                      : member_unknown();
    default:
        break;
    }
    /* A constructor: the field the argument binds, at @p ty's instance
     * when @p ty is that struct (a sum / protocol slot leaves a generic
     * field unsubstituted: an unknown member). */
    const velo_ast_node_t *sd = ctor_struct(tc, e);
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL) {
        return member_unknown();
    }
    const velo_ast_node_t *arg = e->items.items[i];
    const velo_ast_node_t *field = NULL;
    size_t nth = 0;
    for (size_t k = 0; k < sd->items.count && field == NULL; k++) {
        const velo_ast_node_t *f = sd->items.items[k];
        if (f == NULL || f->kind != VELO_AST_FIELD) {
            continue;
        }
        if (arg->kind == VELO_AST_KWARG
                ? f->text_len == arg->text_len &&
                      memcmp(f->text, arg->text, arg->text_len) == 0
                : nth == i) {
            field = f;
        }
        nth++;
    }
    if (field == NULL) {
        return member_unknown();
    }
    tvar_binding_t *b = NULL;
    int nb = 0;
    if (sd->c != NULL) {
        if (ty.kind != TY_STRUCT || ty.sdecl != sd) {
            return member_unknown();
        }
        b = tc_bindings_push(tc);
        if (b == NULL) {
            return member_unknown();
        }
        nb = struct_instance_bindings(&ty, b);
    }
    const velo_ast_node_t *saved_scope = tc->tparam_scope;
    tc->tparam_scope = sd->c;
    type_t ft = tc_field_type(tc, field);
    tc->tparam_scope = saved_scope;
    if (b != NULL) {
        ft = subst(tc, ft, b, nb);
        tc_bindings_pop(tc);
    }
    return ft;
}

/* interior_typed's BINARY arm, `frozen_any(a) || frozen_any(b)`, looping
 * the chain's left spine instead of recursing down it: a spine operand that
 * frozen_any would hand straight back to interior_typed is descended into,
 * and the pending right operands are asked bottom-up. */
static bool
binary_interior(tc_t *tc, const velo_ast_node_t *e, type_t ty,
                const velo_ast_node_t **origin)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(e, &spine, &ns)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, e, "out of memory");
        return false;
    }
    ohit_t acc = {0};
    bool done = false;
    size_t top = 0; /* spine[0..top] still owe their right operand */
    for (;;) {
        const velo_ast_node_t *a = spine[top]->a;
        const velo_ast_node_t *o = NULL;
        if (top + 1 >= ns) {
            done = ohit_take(&acc, frozen_any(tc, a, ty, &o), &o);
            break;
        }
        tc_frozen_t f = expr_frozen(tc, a, 0);
        if (f.frozen && is_minted_mark(f.origin)) {
            const velo_ast_node_t *m[MARK_MEMBERS_MAX];
            size_t n = literal_members(f.origin, a, m, MARK_MEMBERS_MAX);
            bool hit = false;
            for (size_t i = 0; i < n && !hit; i++) {
                hit = frozen_any(tc, m[i], ty, &o);
            }
            done = ohit_take(&acc, hit, &o);
            break;
        }
        if (f.frozen && member_may_freeze(ty)) {
            o = f.origin;
            done = ohit_take(&acc, true, &o);
            break;
        }
        top++;
    }
    for (size_t i = top + 1; !done && i-- > 0;) {
        const velo_ast_node_t *o = NULL;
        done = ohit_take(&acc, frozen_any(tc, spine[i]->b, ty, &o), &o);
    }
    free((void *)spine);
    return ohit_out(acc, origin);
}

/* Does the value of @p e (of type @p ty) hold a frozen MEMBER at some depth
 * below its own object (the interior fact, design 1.3)? Type-directed: a
 * fresh spine asks each item at its own member type, so a scalar member
 * below a frozen value never counts (`Box(ys.copy())` of a `List[int]`
 * holds nothing frozen). A chain into a binding reads the binding's facts. */
bool
interior_typed(tc_t *tc, const velo_ast_node_t *e, type_t ty,
               const velo_ast_node_t **origin)
{
    if (e == NULL || (ty.kind != TY_ANY && !type_has_mutable_member(tc, ty))) {
        return false;
    }
    if (key_readout_depth(tc, e, NULL) >= 1) {
        *origin = e; /* keys read out into a List (D11) */
        return true;
    }
    switch (e->kind) {
    case VELO_AST_TRYPROP:
        return interior_typed(tc, e->a, ty, origin);
    case VELO_AST_COND: {
        ohit_t acc = {0};
        const velo_ast_node_t *o = NULL;
        if (!ohit_take(&acc, interior_typed(tc, e->b, ty, &o), &o)) {
            o = NULL;
            (void)ohit_take(&acc, interior_typed(tc, e->c, ty, &o), &o);
        }
        return ohit_out(acc, origin);
    }
    case VELO_AST_SLICE: {
        /* A starred target's slice of a literal-marked temporary holds
         * exactly the members it covers. */
        tc_frozen_t r = expr_frozen(tc, e->a, 0);
        if (r.frozen && is_minted_mark(r.origin)) {
            const velo_ast_node_t *m[MARK_MEMBERS_MAX];
            size_t n = literal_members(r.origin, e, m, MARK_MEMBERS_MAX);
            type_t et = ty.kind == TY_LIST && ty.elem != NULL
                            ? *ty.elem
                            : member_unknown();
            for (size_t i = 0; i < n; i++) {
                if (frozen_any(tc, m[i], et, origin)) {
                    return true;
                }
            }
            return n == 0 && frozen_any(tc, e->a, ty, origin);
        }
        return frozen_any(tc, e->a, ty, origin);
    }
    case VELO_AST_BINARY:
        return binary_interior(tc, e, ty, origin);
    case VELO_AST_COMPREHENSION: {
        /* The binder's spelling does not resolve here, so an element may
         * hold whatever any depth of the iterable views. */
        tc_frozen_t it = members_answer(tc, e->c);
        if (it.frozen) {
            *origin = it.origin;
            return true;
        }
        type_t et =
            ty.kind == TY_DICT && ty.key != NULL ? *ty.key
            : (ty.kind == TY_LIST || ty.kind == TY_SET) && ty.elem != NULL
                ? *ty.elem
                : member_unknown();
        type_t vt =
            ty.kind == TY_DICT && ty.elem != NULL ? *ty.elem : member_unknown();
        ohit_t acc = {0};
        const velo_ast_node_t *o = NULL;
        if (!ohit_take(&acc, frozen_any(tc, e->a, et, &o), &o) &&
            e->b != NULL) {
            o = NULL;
            (void)ohit_take(&acc, frozen_any(tc, e->b, vt, &o), &o);
        }
        return ohit_out(acc, origin);
    }
    case VELO_AST_LIST:
    case VELO_AST_SET:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
        break;
    case VELO_AST_CALL:
        if (copy_shares_nothing(tc, e)) {
            return false;
        }
        if (is_builtin_method(e, "copy")) {
            return frozen_any(tc, e->items.items[0], ty, origin);
        }
        if (call_is_bulk_new(e)) {
            ohit_t acc = {0};
            const velo_ast_node_t *o = NULL;
            if (!ohit_take(&acc, frozen_any(tc, bulk_operand(e, 0), ty, &o),
                           &o)) {
                o = NULL;
                (void)ohit_take(&acc,
                                frozen_any(tc, bulk_operand(e, 1), ty, &o), &o);
            }
            return ohit_out(acc, origin);
        }
        if (is_builtin_method(e, "values") || is_builtin_method(e, "keys")) {
            tc_frozen_t r = expr_frozen(tc, e->items.items[0], 1);
            *origin = r.origin;
            return r.frozen;
        }
        if (is_struct_ctor(tc, e)) {
            break;
        }
        if (!is_builtin_method(e, "get") &&
            !(is_builtin_method(e, "pop") || is_builtin_method(e, "popitem")) &&
            !is_builtin_method(e, "setdefault") &&
            !velo_ast_call_names_tensor_view(e) && !call_borrows(tc, e)) {
            return false; /* a fresh result */
        }
        /* fall through: a view into the receiver, or what a callee may
         * return of its arguments (DEC-802-4 (b)) */
    default: {
        /* A name or a chain into one: the binding's facts one level down
         * (a member of a frozen or interior-frozen name is frozen). */
        tc_frozen_t r = expr_frozen(tc, e, 1);
        if (r.frozen && is_minted_mark(r.origin)) {
            const velo_ast_node_t *m[MARK_MEMBERS_MAX];
            size_t n = literal_members(r.origin, e, m, MARK_MEMBERS_MAX);
            for (size_t i = 0; i < n; i++) {
                if (interior_typed(tc, m[i], ty, origin)) {
                    return true;
                }
            }
            return false;
        }
        *origin = r.origin;
        return r.frozen;
    }
    }
    ohit_t acc = {0};
    for (size_t i = 0; i < e->items.count; i++) {
        const velo_ast_node_t *o = NULL;
        if (ohit_take(
                &acc,
                frozen_any(tc, e->items.items[i], item_type(tc, e, ty, i), &o),
                &o)) {
            break;
        }
    }
    return ohit_out(acc, origin);
}

/* @ref member_interior: a fresh spine is descended item by item (each item
 * is the value's member one level down), anything else is a binding's
 * fact one level below the value asked about. */
static bool
member_interior_at(tc_t *tc, const velo_ast_node_t *e, int depth, type_t ty,
                   const velo_ast_node_t **origin)
{
    if (e == NULL) {
        return false;
    }
    if (depth == 0) {
        return interior_typed(tc, e, ty, origin);
    }
    switch (e->kind) {
    case VELO_AST_KWARG:
    case VELO_AST_TRYPROP:
        return member_interior_at(tc, e->a, depth, ty, origin);
    case VELO_AST_COND: {
        ohit_t acc = {0};
        const velo_ast_node_t *o = NULL;
        if (!ohit_take(&acc, member_interior_at(tc, e->b, depth, ty, &o), &o)) {
            o = NULL;
            (void)ohit_take(&acc, member_interior_at(tc, e->c, depth, ty, &o),
                            &o);
        }
        return ohit_out(acc, origin);
    }
    case VELO_AST_LIST:
    case VELO_AST_SET:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
        break;
    case VELO_AST_CALL:
        if (is_struct_ctor(tc, e)) {
            break;
        }
        /* fall through */
    default: {
        if (!type_has_mutable_member(tc, ty)) {
            return false;
        }
        tc_frozen_t r = expr_frozen(tc, e, depth + 1);
        *origin = r.origin;
        return r.frozen;
    }
    }
    ohit_t acc = {0};
    for (size_t i = 0; i < e->items.count; i++) {
        const velo_ast_node_t *o = NULL;
        if (ohit_take(
                &acc,
                member_interior_at(tc, e->items.items[i], depth - 1, ty, &o),
                &o)) {
            break;
        }
    }
    return ohit_out(acc, origin);
}

static void
member_interior(tc_t *tc, const velo_ast_node_t *e, int depth, type_t ty,
                tc_frozen_t *f)
{
    const velo_ast_node_t *o = NULL;
    if (member_interior_at(tc, e, depth, ty, &o)) {
        f->interior = true;
        f->interior_origin = o;
    }
}

/* The interior answer for a binding of @p e at type @p ty, into @p f. */
void
interior_of(tc_t *tc, const velo_ast_node_t *e, type_t ty, tc_frozen_t *f)
{
    const velo_ast_node_t *o = NULL;
    if (interior_typed(tc, e, ty, &o)) {
        f->interior = true;
        f->interior_origin = o;
    }
}
