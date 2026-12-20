/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_dunder.c
 * @brief The checker's "dunders are read-only" rule (ruled by
 *        the user 2026-10-10).
 *
 * A dunder the language runs IMPLICITLY (method_is_readonly_dunder: `__str__`
 * behind `print`/`str`/f-strings, `__eq__` behind `==`, `__hash__` behind a
 * set or dict key, the ordering, arithmetic, `__len__`, `__iter__`,
 * `__getitem__`, `__contains__` and `__neg__` dispatches) may not mutate
 * state reachable from its operands — `self` and every other parameter (the
 * `other` of `__eq__`, the `item` of `__contains__`). The VM runs
 * `__str__`/`__eq__`/`__hash__` in a nested sub-VM whose copy-on-write
 * privatises such a write, while native code stores it in place — a mutating
 * dunder was a SILENT backend divergence. Rejecting it in the one shared
 * checker makes the two unreachable on both backends at once; the sub-VM is
 * deliberately left as it is.
 *
 * WHAT IS A MUTATION THROUGH A ROOT — the same shapes the immutability rule
 * (check_mutation_root) gates, rooted at a ROOT parameter through any chain
 * of field and element accesses (`self.n`, `self.log.n`, `self.xs[i]`,
 * `other.d[k]`). The roots are every parameter of the dunder itself, and the
 * `self` of each method it reaches:
 *   - a field or element assignment, `=` or augmented (`+=`/`-=`);
 *   - a container mutator: `append`, `pop`, `add`, `remove`, `setdefault`
 *     (recorded as
 *     their builtin call kinds after the method rewrite);
 *   - an index assignment dispatched to a struct's `__setitem__` (DN3: the
 *     checker rewrote `self.g[i] = v` into `self.g.__setitem__(i, v)`);
 *   - a root-reached container or struct passed as the argument of a `mut`
 *     parameter (a task's or a method's) — the callee may write through it;
 *   - declaring a root `mut` (`mut self`, `mut other`);
 *   - TRANSITIVELY, a method call on a root-reached receiver (`self.bump()`,
 *     `self.log.bump()`, `other.poke()`, a protocol-typed field's method on
 *     every struct satisfying the protocol) whose callee does any of the
 *     above to ITS `self` — a call chain is plain reachability over those
 *     edges, one DFS per dunder with a visited set (the defer rule's walk,
 *     typecheck_defer.c, reasons identically about recursion).
 *     A callee's direct and `mut self`-call mutations
 *     of its `self` surface here as `'mut self'` (D4d made it declare
 *     that); the body walk still adds the `mut`-parameter argument shape
 *     (door D3, M4) and an explicit `__setitem__` call.
 *
 * WHAT IS NOT: mutating a LOCAL the dunder made (a fresh list it appends to
 * and returns — the `@derive[iter]` shape). An ALIAS of a root (a `mut` local
 * bound to a field of it, an element bound by a `for`/`match`) is not this
 * pass's: the immutability rule's frozen doors refuse a write through it,
 * since a read-only dunder's `self` holds a frozen object like every other
 * parameter (tc->cur_ro_dunder).
 *
 * RUNS ON THE RECORDING CHECK ONLY, after every body and monomorphized clone
 * has been checked: it reads the recorded call kinds, resolved callees and
 * receiver/argument types.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/set_bulk.h"
#include "velo/lang/shared_lower.h" /* velo_lang_type_is_shared */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/types.h"

/* How deep one call chain may run before the walk gives up — LOUDLY, as a
 * rejection (an unproved callee might mutate). No real chain comes close. */
#define RO_MAX_DEPTH 64

/* How many bytes of a struct, method or parameter name a message quotes, so
 * the longest message (the transitive one, a 12-byte dunder name and two
 * capped names) stays near tc_fail's 160-byte budget; a longer one is cut
 * by tc_fail, never overrun. */
#define RO_NAME_MAX 24

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *program;
    /* The method whose body is being walked: its roots are `self` — and,
     * when all_params, every other parameter too (the dunder itself). */
    const velo_ast_node_t *roots;
    /* The current query's visited set (methods entered). */
    const velo_ast_node_t **seen;
    size_t nseen;
    size_t seen_cap;
    /* The mutation found: its node, what it is (a static label) and the
     * root it went through. */
    const velo_ast_node_t *at;
    const char *shape;
    const velo_ast_node_t *root;
    /* The first hop of the chain (the method the dunder called), its owner
     * and the call; all NULL for a mutation in the dunder's own body. */
    const velo_ast_node_t *hop;
    const velo_ast_node_t *hop_owner;
    const velo_ast_node_t *hop_call;
    /* LAMBDA MODE (tc_fx_lambda_mutates): the lambda whose body is walked
     * and its captures, which stand in for the roots while `roots` is
     * NULL (the lambda's own body; a method it reaches has its `self`). */
    const velo_ast_node_t *lambda;
    const velo_lang_capture_entry_t *caps;
    uint32_t ncaps;
    int depth;
    bool all_params;
    bool oom;
    /* TRANSACTION MODE (tc_txn_body_mutates): lambda mode's roots are the
     * bindings declared before the block, and an index write or del on a
     * shared collection is the block's own write set, not a mutation. */
    bool txn;
    /* Transaction mode: the `mut` locals the body has declared so far, so
     * a later `ys = xs` rebinding one to an outer object is seen. */
    const velo_ast_node_t *txn_muts[32];
    uint32_t ntxn_muts;
} ro_t;

/* The shapes a call through a `mutates` function value, and one handed
 * such a value, are reported as. */
static const char ro_fv_shape[] = "a call to a function value that mutates";
static const char ro_fv_passed_shape[] =
    "a function value that mutates, passed to a call";

static bool ro_walk(ro_t *w, const velo_ast_node_t *n);

static bool
ro_name_is(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, s, len) == 0;
}

/* The ROOT parameter @p n reaches — @p n itself or the base of a field /
 * element / Array row-range chain naming one — or NULL. Matched by name: a body
 * that rebinds a root is checked as if it had not (conservative). */
static const velo_ast_node_t *
ro_root_of(const ro_t *w, const velo_ast_node_t *n)
{
    while (
        n != NULL &&
        ((n->kind == VELO_AST_ATTR && n->aux != VELO_AST_ATTR_MODULE_MEMBER) ||
         n->kind == VELO_AST_INDEX || velo_ast_tensor_slice_is_rows(n))) {
        n = n->a;
    }
    if (n == NULL || n->kind != VELO_AST_IDENT) {
        return NULL;
    }
    if (w->roots == NULL) {
        /* Lambda mode: a capture is the root (the IDENT reading it). */
        for (uint32_t i = 0; i < w->ncaps; i++) {
            if (w->caps[i].name_len == n->text_len &&
                memcmp(w->caps[i].name, n->text, n->text_len) == 0) {
                return n;
            }
        }
        return NULL;
    }
    size_t count = w->all_params ? w->roots->items.count : 1;
    for (size_t i = 0; i < count && i < w->roots->items.count; i++) {
        const velo_ast_node_t *p = w->roots->items.items[i];
        if (p->text_len == n->text_len &&
            memcmp(p->text, n->text, n->text_len) == 0) {
            return p;
        }
    }
    return NULL;
}

/* Record the mutation at @p n through @p root. Always returns true (the walk
 * stops). */
static bool
ro_found(ro_t *w, const velo_ast_node_t *n, const char *shape,
         const velo_ast_node_t *root)
{
    w->at = n;
    w->shape = shape;
    w->root = root;
    return true;
}

/* Is a value of recorded type @p t SHARED with whoever passed it — a
 * container or a struct (by reference), not a scalar copied in? */
static bool
ro_is_shared(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_LIST:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
    case VELO_LT_ARRAY:
        return true;
    default:
        return false;
    }
}

/* Does the call @p call hand a root-reached shared value to a `mut`
 * parameter of @p d? @p first is the index of @p d's parameter the first
 * argument binds (1 for a method: param 0 is `self`). Keyword arguments
 * bind by name. */
static bool
ro_mut_args(ro_t *w, const velo_ast_node_t *call, const velo_ast_node_t *d,
            size_t first)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        const velo_ast_node_t *param = NULL;
        const velo_ast_node_t *val = arg;
        if (arg->kind == VELO_AST_KWARG) {
            val = arg->a;
            for (size_t k = 0; k < d->items.count; k++) {
                const velo_ast_node_t *p = d->items.items[k];
                if (p != NULL && p->kind == VELO_AST_PARAM &&
                    p->text_len == arg->text_len &&
                    memcmp(p->text, arg->text, arg->text_len) == 0) {
                    param = p;
                }
            }
        } else if (first + i < d->items.count) {
            param = d->items.items[first + i];
        }
        if (param == NULL || val == NULL || param->kind != VELO_AST_PARAM ||
            !param->flag || !ro_is_shared(val->rtype)) {
            continue;
        }
        const velo_ast_node_t *root = ro_root_of(w, val);
        if (root != NULL) {
            return ro_found(w, val, "an argument to a 'mut' parameter", root);
        }
    }
    return false;
}

/* Enter method @p m (of @p owner) reached by @p call: true if it mutates
 * its own `self`, directly or through a further call. The dunder itself is
 * entered with @p call NULL; its roots are all its parameters. */
static bool
ro_enter(ro_t *w, const velo_ast_node_t *call, const velo_ast_node_t *m,
         const velo_ast_node_t *owner)
{
    for (size_t i = 0; i < w->nseen; i++) {
        if (w->seen[i] == m) {
            return false; /* explored, or on the path */
        }
    }
    if (w->nseen == w->seen_cap) {
        size_t nc = w->seen_cap == 0 ? 32 : w->seen_cap * 2;
        const velo_ast_node_t **na =
            (const velo_ast_node_t **)realloc((void *)w->seen, nc * sizeof *na);
        if (na == NULL) {
            w->oom = true;
            return true;
        }
        w->seen = na;
        w->seen_cap = nc;
    }
    w->seen[w->nseen++] = m;
    if (w->depth == 1) { /* the dunder's body is depth 1 */
        w->hop = m;
        w->hop_owner = owner;
        w->hop_call = call;
    }
    if (w->depth >= RO_MAX_DEPTH) {
        return ro_found(w, call, "an unprovable call chain", NULL);
    }
    if (m->items.count > 0 && m->items.items[0]->flag) {
        return ro_found(w, m->items.items[0], "'mut self'", NULL);
    }
    const velo_ast_node_t *saved_roots = w->roots;
    bool saved_all = w->all_params;
    w->roots = m;
    w->all_params = w->depth == 0;
    w->depth++;
    bool r = ro_walk(w, m->b);
    w->depth--;
    w->roots = saved_roots;
    w->all_params = saved_all;
    if (!r && w->depth == 1) {
        /* A clean callee: a later find in the dunder's own body must not
         * blame it. */
        w->hop = NULL;
        w->hop_owner = NULL;
        w->hop_call = NULL;
    }
    return r;
}

/* A method call `recv.name(...)`: a root-reached argument to a `mut`
 * parameter, or a mutating callee on a root-reached @p recv. */
static bool
ro_method_call(ro_t *w, const velo_ast_node_t *call,
               const velo_ast_node_t *callee)
{
    const velo_ast_node_t *recv = callee->a;
    if (recv == NULL || recv->rtype == NULL || recv->rtype->sdecl == NULL) {
        return false;
    }
    const velo_ast_node_t *root = ro_root_of(w, recv);
    if (root != NULL && ro_name_is(callee, "__setitem__")) {
        /* `self.g[i] = v`, rewritten (DN3): the write half of the index
         * protocol is a mutation by definition. */
        return ro_found(w, call, "an element assignment", root);
    }
    const velo_ast_node_t *sd = recv->rtype->sdecl;
    if (recv->rtype->kind == VELO_LT_STRUCT ||
        recv->rtype->kind == VELO_LT_ENUM) {
        const velo_ast_node_t *m =
            method_lookup(sd, callee->text, callee->text_len);
        if (m == NULL) {
            return false;
        }
        return ro_mut_args(w, call, m, 1) ||
               (root != NULL && ro_enter(w, call, m, sd));
    }
    if (recv->rtype->kind == VELO_LT_PROTOCOL) {
        /* Dynamic dispatch: the method on every struct that SATISFIES the
         * protocol is a candidate (typecheck_defer.c's dw_dispatch). */
        for (size_t i = 0; i < w->program->items.count; i++) {
            const velo_ast_node_t *d = w->program->items.items[i];
            if (d->kind != VELO_AST_STRUCT_DECL ||
                !struct_satisfies_protocol(d, sd)) {
                continue;
            }
            const velo_ast_node_t *m =
                method_lookup(d, callee->text, callee->text_len);
            if (m != NULL && (ro_mut_args(w, call, m, 1) ||
                              (root != NULL && ro_enter(w, call, m, d)))) {
                return true;
            }
        }
    }
    return false;
}

/* Write a function value as written into @p out -- `f` or `self.f` --
 * or return false for any other shape. */
static bool
ro_value_name(const velo_ast_node_t *c, char *out, size_t cap)
{
    if (c->kind == VELO_AST_IDENT) {
        (void)snprintf(
            out, cap, "%.*s",
            (int)(c->text_len > RO_NAME_MAX ? RO_NAME_MAX : c->text_len),
            c->text);
        return true;
    }
    if (c->kind == VELO_AST_ATTR && c->a != NULL &&
        c->a->kind == VELO_AST_IDENT) {
        (void)snprintf(
            out, cap, "%.*s.%.*s",
            (int)(c->a->text_len > 16 ? 16 : c->a->text_len), c->a->text,
            (int)(c->text_len > RO_NAME_MAX ? RO_NAME_MAX : c->text_len),
            c->text);
        return true;
    }
    return false;
}

/* Is @p n an IDENT naming one of @p lambda's own parameters? */
static bool
ro_is_lambda_param(const velo_ast_node_t *lambda, const velo_ast_node_t *n)
{
    if (lambda == NULL || n->kind != VELO_AST_IDENT) {
        return false;
    }
    for (size_t i = 0; i < lambda->items.count; i++) {
        const velo_ast_node_t *p = lambda->items.items[i];
        if (p->text_len == n->text_len &&
            memcmp(p->text, n->text, n->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* A call through a function value whose type carries `mutates`
 * (docs/function-effects-design.md): it writes what the value captured. A
 * mutation when the value is root-reached (`self.f(…)` in a dunder) -- or,
 * in a lambda's own body, unless the value is the lambda's own parameter
 * (then its caller handed it in and sees the effect in the type). */
static bool
ro_fv_call(ro_t *w, const velo_ast_node_t *call, const velo_ast_node_t *callee)
{
    const velo_lang_type_t *ft = callee->rtype;
    if (ft == NULL || ft->kind != VELO_LT_FUNC) {
        return false;
    }
    /* A root-reached shared value handed to a `mut` position of the
     * value's type: the callee may write through it. */
    for (size_t i = 0; i < call->items.count && i < 32; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (((ft->mut_params >> i) & 1u) == 0 || !ro_is_shared(arg->rtype)) {
            continue;
        }
        const velo_ast_node_t *root = ro_root_of(w, arg);
        if (root != NULL) {
            return ro_found(w, arg, "an argument to a 'mut' parameter", root);
        }
    }
    if ((ft->effects & VELO_LANG_FX_MUTATES) == 0) {
        return false;
    }
    if (w->roots == NULL) {
        return !ro_is_lambda_param(w->lambda, callee) &&
               ro_found(w, call, ro_fv_shape, NULL);
    }
    const velo_ast_node_t *root = ro_root_of(w, callee);
    return root != NULL && ro_found(w, call, ro_fv_shape, root);
}

/* Does a value of recorded type @p t carry a `mutates` function -- the
 * type itself, or an element, key or tuple position of it, any depth? */
static bool
ro_holds_mutating_fn(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 32) {
        return false;
    }
    if (t->kind == VELO_LT_FUNC) {
        return (t->effects & VELO_LANG_FX_MUTATES) != 0;
    }
    for (uint32_t i = 0; i < t->nelems && t->elems != NULL; i++) {
        if (ro_holds_mutating_fn(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return ro_holds_mutating_fn(t->elem, depth + 1) ||
           ro_holds_mutating_fn(t->key, depth + 1);
}

/* May the callee of @p call run a function value it is handed: a user task,
 * a constructor (the value lands in a field a later call can run), a method
 * on a struct / enum / protocol receiver, or a function value? A builtin
 * (`len`, `str`, `print`, a container method) never calls one. */
static bool
ro_callee_may_invoke(const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    if ((call->resolved_decl != NULL &&
         call->resolved_decl->kind == VELO_AST_TASK_DECL) ||
        (velo_ast_call_kind_applies(call) &&
         call->aux == VELO_AST_CALL_STRUCT_CTOR)) {
        return true;
    }
    if (callee->rtype != NULL && callee->rtype->kind == VELO_LT_FUNC) {
        return true;
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        callee->a->rtype != NULL) {
        velo_lang_type_kind_t k = callee->a->rtype->kind;
        return k == VELO_LT_STRUCT || k == VELO_LT_ENUM ||
               k == VELO_LT_PROTOCOL;
    }
    return false;
}

/* A call handed a `mutates` function value as an argument (or inside one):
 * a callee that may run it makes the write on this side of the call. The
 * same rule as ro_fv_call: root-reached, or -- in a lambda's own body --
 * anything but the lambda's own parameter. */
static bool
ro_passes_mutating_fn(ro_t *w, const velo_ast_node_t *call)
{
    if (!ro_callee_may_invoke(call)) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (arg != NULL && arg->kind == VELO_AST_KWARG) {
            arg = arg->a;
        }
        if (arg == NULL || !ro_holds_mutating_fn(arg->rtype, 0)) {
            continue;
        }
        if (w->roots == NULL) {
            if (!ro_is_lambda_param(w->lambda, arg)) {
                return ro_found(w, arg, ro_fv_passed_shape, NULL);
            }
            continue;
        }
        const velo_ast_node_t *root = ro_root_of(w, arg);
        if (root != NULL) {
            return ro_found(w, arg, ro_fv_passed_shape, root);
        }
    }
    return false;
}

static bool
ro_call(ro_t *w, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    if (callee == NULL) {
        return false;
    }
    if (ro_passes_mutating_fn(w, n) || ro_fv_call(w, n, callee)) {
        return true;
    }
    if (n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        return ro_mut_args(w, n, n->resolved_decl, 0);
    }
    if (callee->kind == VELO_AST_IDENT && n->items.count > 0) {
        /* The container mutators, in their rewritten free form (an IDENT
         * callee's aux is only ever a call kind). */
        const velo_ast_node_t *root = ro_root_of(w, n->items.items[0]);
        if (root != NULL) {
            switch (n->aux) {
            case VELO_AST_CALL_BUILTIN_APPEND:
                return ro_found(w, n, "append()", root);
            case VELO_AST_CALL_BUILTIN_POP:
                return ro_found(w, n, "pop()", root);
            case VELO_AST_CALL_BUILTIN_LIST_INSERT:
                return ro_found(w, n, "insert()", root);
            case VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN:
                return ro_found(w, n, "'*=' on a list", root);
            case VELO_AST_CALL_BUILTIN_LIST_REVERSE:
                return ro_found(w, n, "reverse()", root);
            case VELO_AST_CALL_BUILTIN_CLEAR:
                return ro_found(w, n, "clear()", root);
            case VELO_AST_CALL_BUILTIN_LIST_SORT:
                return ro_found(w, n, "sort()", root);
            case VELO_AST_CALL_BUILTIN_LIST_EXTEND:
                return ro_found(w, n, "extend()", root);
            case VELO_AST_CALL_BUILTIN_SET_ADD:
                return ro_found(w, n, "add()", root);
            case VELO_AST_CALL_BUILTIN_SET_REMOVE:
            case VELO_AST_CALL_BUILTIN_LIST_REMOVE:
                return ro_found(w, n, "remove()", root);
            case VELO_AST_CALL_BUILTIN_SET_DISCARD:
                return ro_found(w, n, "discard()", root);
            case VELO_AST_CALL_BUILTIN_SET_POP:
            case VELO_AST_CALL_BUILTIN_DICT_POP:
                return ro_found(w, n, "pop()", root);
            case VELO_AST_CALL_BUILTIN_DICT_POPITEM:
                return ro_found(w, n, "popitem()", root);
            case VELO_AST_CALL_BUILTIN_SET_BULK:
                if (velo_lang_set_bulk_of(callee->text, callee->text_len,
                                          NULL) == VELO_LANG_SET_BULK_UPDATE) {
                    return ro_found(w, n, "an in-place Set operator", root);
                }
                break;
            case VELO_AST_CALL_BUILTIN_DICT_BULK:
                if (velo_lang_set_bulk_of(callee->text, callee->text_len,
                                          NULL) == VELO_LANG_SET_BULK_UPDATE) {
                    return ro_found(w, n, "an in-place Dict merge", root);
                }
                break;
            case VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT:
                return ro_found(w, n, "setdefault()", root);
            default:
                break;
            }
        }
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        return ro_method_call(w, n, callee);
    }
    return false;
}

/* Is @p v a value made where it stands, reachable from nothing else: a
 * container literal, a comprehension, a constructor or a copy? */
static bool
ro_txn_fresh(const velo_ast_node_t *v)
{
    switch (v->kind) {
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_COMPREHENSION:
        return true;
    case VELO_AST_CALL:
        return velo_ast_call_kind_applies(v) &&
               (v->aux == VELO_AST_CALL_STRUCT_CTOR ||
                v->aux == VELO_AST_CALL_BUILTIN_COPY ||
                v->aux == VELO_AST_CALL_BUILTIN_DEEPCOPY);
    default:
        return false;
    }
}

/* Transaction mode: does @p n bind a MUTABLE local of a by-reference type to
 * anything but a fresh value (`mut ys = xs`, `mut ys = same(xs)`, or `ys =
 * self.items` into a `mut` local the body declared)? Writing through an
 * alias would mutate the outer object. */
static bool
ro_txn_alias(ro_t *w, const velo_ast_node_t *n)
{
    const velo_ast_node_t *val = NULL;
    if (n->kind == VELO_AST_LET && n->flag) {
        if (w->ntxn_muts < sizeof w->txn_muts / sizeof w->txn_muts[0]) {
            w->txn_muts[w->ntxn_muts++] = n;
        }
        val = n->b;
    } else if (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
               n->a != NULL && n->a->kind == VELO_AST_IDENT) {
        for (uint32_t i = 0; i < w->ntxn_muts && val == NULL; i++) {
            if (w->txn_muts[i]->text_len == n->a->text_len &&
                memcmp(w->txn_muts[i]->text, n->a->text, n->a->text_len) == 0) {
                val = n->b;
            }
        }
    }
    if (val == NULL || !ro_is_shared(val->rtype) || ro_txn_fresh(val)) {
        return false;
    }
    /* Anything but a fresh value may be an outer object (a call may hand
     * its argument back), so it is refused. */
    return ro_found(w, n,
                    "a `mut` local bound to a value that is not fresh (bind a "
                    "literal, a constructor, a comprehension or a .copy())",
                    NULL);
}

/* Walk @p n for the first mutation through a root — direct, or through a
 * call. */
static velo_ast_visit_t
ro_verdict(bool found)
{
    return found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
}

static velo_ast_visit_t
ro_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    ro_t *w = ctx;
    if ((w->lambda != NULL || w->txn) && n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* making a function value runs nothing */
    }
    if (w->txn && (n->kind == VELO_AST_ASSIGN || n->kind == VELO_AST_DEL) &&
        n->a != NULL && n->a->kind == VELO_AST_INDEX && n->a->a != NULL &&
        n->a->a->rtype != NULL && velo_lang_type_is_shared(n->a->a->rtype)) {
        return VELO_AST_VISIT_DESCEND; /* the block's write set */
    }
    if (w->txn && ro_txn_alias(w, n)) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_ASSIGN && n->a != NULL &&
        (n->a->kind == VELO_AST_ATTR || n->a->kind == VELO_AST_INDEX)) {
        const velo_ast_node_t *root = ro_root_of(w, n->a);
        if (root != NULL) {
            if (velo_token_is_augassign(n->op)) {
                return ro_verdict(
                    ro_found(w, n, "an augmented assignment", root));
            }
            return ro_verdict(ro_found(w, n,
                                       n->a->kind == VELO_AST_ATTR
                                           ? "a field assignment"
                                           : "an element assignment",
                                       root));
        }
    }
    if (n->kind == VELO_AST_DEL && n->a != NULL) {
        const velo_ast_node_t *root = ro_root_of(w, n->a);
        if (root != NULL) {
            return ro_verdict(ro_found(w, n, "a del", root));
        }
    }
    if (n->kind == VELO_AST_CALL && ro_call(w, n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
ro_walk(ro_t *w, const velo_ast_node_t *n)
{
    return velo_ast_visit(n, ro_walk_visit, w);
}

bool
tc_dunder_param_must_not_be_mut(const velo_ast_node_t *m, size_t i)
{
    const velo_ast_node_t *p = m->items.items[i];
    /* `self`, or an operand shared by reference: a `mut` SCALAR is a local
     * copy and cannot reach the caller. */
    return p->flag && (i == 0 || ro_is_shared(p->rtype));
}

/* Check one read-only dunder @p m — in its declaring module's scope, so a
 * diagnostic lands in that module's file. */
static void
ro_check_dunder(ro_t *w, const velo_ast_node_t *m)
{
    if (m == NULL || !method_is_readonly_dunder(m)) {
        return;
    }
    tc_t *tc = w->tc;
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = m->mod_id;
    for (size_t i = 0; i < m->items.count; i++) {
        const velo_ast_node_t *p = m->items.items[i];
        if (tc_dunder_param_must_not_be_mut(m, i)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "dunder '%.*s' is read-only: '%.*s' may not be 'mut'",
                    (int)m->text_len, m->text, (int)p->text_len, p->text);
            tc->cur_mod = saved;
            return;
        }
    }
    w->nseen = 0;
    w->depth = 0;
    w->hop = NULL;
    w->hop_owner = NULL;
    w->hop_call = NULL;
    /* The dunder itself is on the path: a call back into it explores
     * nothing new. */
    if (!ro_enter(w, NULL, m, NULL)) {
        tc->cur_mod = saved;
        return;
    }
    if (w->oom) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, m, "out of memory");
    } else if (w->hop == NULL &&
               (w->shape == ro_fv_shape || w->shape == ro_fv_passed_shape)) {
        /* The value as written: the callee of a call through it, or the
         * argument that hands it on. */
        bool passed = w->shape == ro_fv_passed_shape;
        char name[48];
        if (ro_value_name(passed ? w->at : w->at->a, name, sizeof name)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, w->at,
                    "dunder '%.*s' is read-only: it %s '%s', a function value "
                    "that may mutate what it captured%s",
                    (int)m->text_len, m->text, passed ? "passes" : "calls",
                    name, passed ? ", to a call" : "");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, w->at,
                    "dunder '%.*s' is read-only: it %s a function value that "
                    "may mutate what it captured",
                    (int)m->text_len, m->text,
                    passed ? "passes a call" : "calls");
        }
    } else if (w->hop == NULL) {
        /* Found in the dunder's own body: name the root it went through. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, w->at,
                "dunder '%.*s' is read-only: %s mutates '%.*s' (keep mutable "
                "state, such as a cache, outside the dunder)",
                (int)m->text_len, m->text, w->shape,
                (int)(w->root->text_len > RO_NAME_MAX ? RO_NAME_MAX
                                                      : w->root->text_len),
                w->root->text);
    } else {
        uint32_t on = 0;
        uint32_t mn = 0;
        const char *oname = decl_name(w->hop_owner, &on);
        const char *mname = decl_name(w->hop, &mn);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, w->hop_call,
                "dunder '%.*s' is read-only: it calls '%.*s.%.*s', which "
                "mutates its receiver (%s)",
                (int)m->text_len, m->text,
                (int)(on > RO_NAME_MAX ? RO_NAME_MAX : on), oname,
                (int)(mn > RO_NAME_MAX ? RO_NAME_MAX : mn), mname, w->shape);
    }
    tc->cur_mod = saved;
}

void
tc_check_dunder_readonly(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    ro_t w = {.tc = tc, .program = program};
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if ((d->kind != VELO_AST_STRUCT_DECL &&
             d->kind != VELO_AST_ENUM_DECL) ||
            d->b == NULL) {
            continue;
        }
        for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
            ro_check_dunder(&w, d->b->items.items[m]);
        }
    }
    free((void *)w.seen);
}

bool
tc_fx_lambda_mutates(tc_t *tc, const velo_ast_node_t *program,
                     const velo_ast_node_t *lambda,
                     const velo_lang_capture_entry_t *caps, uint32_t ncaps,
                     bool *oom)
{
    /* Depth 1, as a dunder's body: a method the body reaches is entered
     * with its `self` as the one root. */
    ro_t w = {.tc = tc,
              .program = program,
              .lambda = lambda,
              .caps = caps,
              .ncaps = ncaps,
              .depth = 1};
    bool r = ro_walk(&w, lambda->a);
    *oom = w.oom;
    free((void *)w.seen);
    return r;
}

bool
tc_txn_body_mutates(tc_t *tc, const velo_ast_node_t *program,
                    const velo_ast_node_t *txn,
                    const velo_lang_capture_entry_t *roots, uint32_t nroots)
{
    /* Depth 1, as a lambda's body: a method the body reaches is entered
     * with its `self` as the one root. */
    ro_t w = {.tc = tc,
              .program = program,
              .caps = roots,
              .ncaps = nroots,
              .depth = 1,
              .txn = true};
    bool r = ro_walk(&w, txn->b);
    if (w.oom) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, txn, "out of memory");
    } else if (r && w.hop != NULL) {
        uint32_t on = 0;
        uint32_t mn = 0;
        const char *oname = decl_name(w.hop_owner, &on);
        const char *mname = decl_name(w.hop, &mn);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, w.hop_call,
                "a transaction body may run more than once: it calls "
                "'%.*s.%.*s', which mutates its receiver (%s)",
                (int)(on > RO_NAME_MAX ? RO_NAME_MAX : on), oname,
                (int)(mn > RO_NAME_MAX ? RO_NAME_MAX : mn), mname, w.shape);
    } else if (r && w.root != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, w.at,
                "a transaction body may run more than once: %s mutates "
                "'%.*s', declared before the block",
                w.shape,
                (int)(w.root->text_len > RO_NAME_MAX ? RO_NAME_MAX
                                                     : w.root->text_len),
                w.root->text);
    } else if (r) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, w.at,
                "a transaction body may run more than once: %s", w.shape);
    }
    free((void *)w.seen);
    return r;
}
