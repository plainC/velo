/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_sym.c
 * @brief Checker: the per-task symbol table and its rules.
 *
 * The per-task symbol table with the parallel-for body, mutation-root and
 * handle-ownership rules, signature lookup and return-type inference
 * bookkeeping.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/meta.h"  /* VELO_LANG_META_NOCOPY */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"

/* ---- per-task symbol table ---------------------------------------------- */

sym_t *
sym_find(tc_t *tc, const char *name, uint32_t len)
{
    for (int i = tc->nsyms - 1; i >= tc->sym_floor; i--) {
        if (tc->syms[i].len == len &&
            memcmp(tc->syms[i].name, name, len) == 0) {
            return &tc->syms[i];
        }
    }
    return NULL;
}

int
tc_default_scope_enter(tc_t *tc)
{
    int saved = tc->sym_floor;
    tc->sym_floor = tc->nsyms;
    return saved;
}

void
tc_default_scope_leave(tc_t *tc, int saved_floor)
{
    assert(saved_floor <= tc->sym_floor);
    tc->sym_floor = saved_floor;
}

bool
tc_name_user_bound(tc_t *tc, const char *name, uint32_t len)
{
    return sym_find(tc, name, len) != NULL ||
           sig_lookup(tc, name, len) != NULL ||
           struct_lookup(tc, name, len) != NULL ||
           const_lookup(tc, name, len) != NULL;
}

/* a `parallel for` body must be SYNCHRONOUS — no `spawn`, `with Domain()`,
 * `await`, `select`, `sleep`, `cancel`, or a nested `coop`/`parallel` loop
 * inside it (DEC-79-14). Channel `send` / `recv` are allowed (DEC-79-14 as
 * amended 2026-11-12): each iteration runs as its own spawned child, and one
 * that receives is pinned to the spawner's core (typecheck_place.c). Returns
 * the first offending node (for a construct-named diagnostic), or NULL if the
 * subtree is clean. Descends through plain blocks/ifs/plain loops (a forbidden
 * construct buried there is equally out of bounds); returns immediately at a
 * construct it rejects rather than descending into it. */
static velo_ast_visit_t
parallel_body_forbidden_visit(const velo_ast_node_t *n, void *ctx)
{
    switch (n->kind) {
    case VELO_AST_SPAWN:
    case VELO_AST_WITH:
    case VELO_AST_AWAIT:
    case VELO_AST_SELECT:
    case VELO_AST_SLEEP:
    case VELO_AST_CANCEL:
        *(const velo_ast_node_t **)ctx = n;
        return VELO_AST_VISIT_STOP;
    case VELO_AST_FOR:
    case VELO_AST_WHILE:
        if (n->flag || n->is_parallel) {
            /* a coop loop, or a nested parallel loop */
            *(const velo_ast_node_t **)ctx = n;
            return VELO_AST_VISIT_STOP;
        }
        break;
    default:
        break;
    }
    return VELO_AST_VISIT_DESCEND;
}

static const velo_ast_node_t *
parallel_body_forbidden(const velo_ast_node_t *n)
{
    const velo_ast_node_t *r = NULL;
    (void)velo_ast_visit(n, parallel_body_forbidden_visit, (void *)&r);
    return r;
}

/* The construct name parallel_body_forbidden's diagnostic reports. */
static const char *
parallel_forbidden_name(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_SPAWN:
        return "'spawn'";
    case VELO_AST_WITH:
        return "'with Domain()'";
    case VELO_AST_AWAIT:
        return "'await'";
    case VELO_AST_SELECT:
        return "'select'";
    case VELO_AST_SLEEP:
        return "'sleep'";
    case VELO_AST_CANCEL:
        return "'cancel'";
    case VELO_AST_FOR:
    case VELO_AST_WHILE:
        return n->is_parallel ? "a nested 'parallel' loop" : "a 'coop' loop";
    default:
        return "an asynchronous construct";
    }
}

/* Enforce the synchronous-body fence on a `parallel for`/`parallel while`.
 * Returns true if the body is clean; on a violation it tc_fails (naming the
 * construct) and returns false, so the caller stops checking this loop. */
bool
check_parallel_body_sync(tc_t *tc, const velo_ast_node_t *loop,
                         const velo_ast_node_t *body)
{
    const velo_ast_node_t *bad = parallel_body_forbidden(body);
    if (bad != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, bad,
                "%s is not allowed in a parallel for body: the body must be "
                "synchronous — the iterations run concurrently",
                parallel_forbidden_name(bad));
        return false;
    }
    (void)loop;
    return true;
}

/* L-DEC-3 (docs/parallel-for.md §10.1): is @p it a
 * SIZED iterable — one whose element count is known before the loop runs, so
 * the parallel-for's result can be pre-allocated up front (§10.2's "allocated
 * once, up front")? Only `range(...)`, a list, an array/tensor, or a tuple
 * qualify; a dict/set (unspecified iteration order aside, still countable) and
 * a struct with `__iter__` (a possibly-lazy source with no length at all) do
 * not, per the brief's exact wording — "range or a sized collection (list/
 * array/tuple)". Tested on the RAW iterable type, before
 * iter_elem_via_dunder's struct rewrite, since a struct iterable is refused
 * outright rather than probed for laziness. */
bool
parallel_iterable_is_sized(type_t it)
{
    return it.kind == TY_RANGE || it.kind == TY_LIST || it.kind == TY_ARRAY ||
           it.kind == TY_TUPLE;
}

/* (docs/parallel-for.md §10.1, "slot value = the body
 * block's tail expression"): classify a parallel loop body's LAST statement.
 * Purely structural (AST kind only) — the tail's TYPE needs the type
 * environment and is captured later, when check_block actually reaches this
 * same node (see @c parallel_tail_marker). On success returns the tail
 * VELO_AST_EXPR_STMT node; on any other shape it tc_fails with the
 * appropriate teaching diagnostic and returns NULL, so the caller stops
 * checking this loop. This bounds slice 2a's analysis on purpose (no
 * definite-return-style path analysis over if/match arms yet — docs
 * §10.5) — a later slice may admit those tails without touching this rule's
 * two other classes. */
const velo_ast_node_t *
parallel_tail_check(tc_t *tc, const velo_ast_node_t *loop,
                    const velo_ast_node_t *body)
{
    const velo_ast_node_t *tail = (body != NULL && body->items.count > 0)
                                      ? body->items.items[body->items.count - 1]
                                      : NULL;
    if (tail != NULL &&
        (tail->kind == VELO_AST_IF || tail->kind == VELO_AST_MATCH)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, loop,
                "a parallel for body must end in a value expression (if/"
                "match tails are not yet supported)");
        return NULL;
    }
    /* `_ = e` (an EXPR_STMT with `flag`) discards its value: no slot value. */
    if (tail == NULL || tail->kind != VELO_AST_EXPR_STMT || tail->flag) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, loop,
                "a parallel for body must end in a value expression that "
                "fills each slot");
        return NULL;
    }
    return tail;
}

/* Forward-declared: defined below (with sym_find's other neighbors), needed
 * here by parallel_bind_result. */

/* (docs/parallel-for.md §10.1/§10.4 L-DEC-2): resolve and
 * BIND a parallel-for's result name, once its body has been checked and
 * @c tc->parallel_tail_type holds the tail expression's checked type.
 * @p result_type is the node's optional `: T` annotation (NULL = infer).
 * Defines @p name/@p len in the CURRENT scope at the resolved Array[T] — the
 * caller runs this right after the loop's pass-1 body check, so the new
 * binding threads through the divergent back-edge re-check exactly like the
 * loop var does (sym_merge carries a name added between two snapshots
 * forward; see the WHILE/FOR cases). Does nothing (silently) if a prior
 * failure means there is nothing sound left to bind. */
void
parallel_bind_result(tc_t *tc, const velo_ast_node_t *node, const char *name,
                     uint32_t len, const velo_ast_node_t *result_type)
{
    if (tc->failed) {
        return;
    }
    type_t tail_ty = tc->parallel_tail_type;
    bool annotated = result_type != NULL;
    type_t result_ty;
    if (annotated) {
        type_t declared = ty_from_annotation(tc, result_type);
        if (tc->failed) {
            return;
        }
        if (declared.kind != TY_ARRAY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a parallel for produces an Array[T] or Tensor[T, […]], "
                    "not %s",
                    tn(declared));
            return;
        }
        if (declared.ndim == 1) {
            type_t elem_ty = array_elem_type(declared);
            if (!assignable(tail_ty, elem_ty)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "the body's tail expression is %s, which cannot fill "
                        "an Array[%s] slot",
                        tn(tail_ty), tn(elem_ty));
                return;
            }
        } else if (declared.ndim > 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a parallel for fills a Tensor of rank 2 at most; %s has "
                    "rank %d (fill an Array[T] or a rank-2 Tensor, or nest "
                    "the loops)",
                    tn(declared), (int)declared.ndim);
            return;
        } else {
            /* N-D slice (docs/parallel-for.md §10): each
             * iteration fills one ROW — @c declared's shape minus its LEADING
             * (iteration) axis. Built with tensor_of rather than compared
             * field-by-field so the one shape comparison (assignable ->
             * tensor_widens_to) decides rank, dtype AND every extent
             * together — the same rule an ordinary `t: Tensor[F32, [3]] =
             * <rank-1 value>` binding uses, so a parallel-for's row is held
             * to no looser a standard than any other tensor assignment. */
            type_t row_ty = tensor_of(declared.dtype, &declared.dims[1],
                                      (uint8_t)(declared.ndim - 1));
            if (!assignable(tail_ty, row_ty)) {
                /* The article follows tn()'s own spelling rule (array_fence's
                 * twin): rank 1 prints "Array[…]" (needs "an"), rank > 1
                 * "Tensor[…]" (needs "a"). */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "the body's tail expression is %s, which cannot fill "
                        "%s %s row of %s",
                        tn(tail_ty), row_ty.ndim > 1 ? "a" : "an", tn(row_ty),
                        tn(declared));
                return;
            }
            int64_t n_val = 0;
            int64_t d0_val = 0;
            if (pfor_nd_counts(tc, node, &n_val, &d0_val) && n_val != d0_val) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a parallel for over range(%lld) fills one row per "
                        "iteration, but %s has %lld rows",
                        (long long)n_val, tn(declared), (long long)d0_val);
                return;
            }
        }
        result_ty = declared;
    } else if (tail_ty.kind == TY_FLOAT) {
        result_ty = array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
    } else if (tail_ty.kind == TY_INT) {
        result_ty = array_of(VELO_DTYPE_I64, VELO_LT_ARRAY_DYNAMIC);
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a parallel for result element must be a number (int or "
                "float); the body's tail expression is %s",
                tn(tail_ty));
        return;
    }
    sym_define_at(tc, node, name, len, result_ty, annotated, false);
}

/* @ref tc_in_parallel_body (typecheck_seam_expr.h). */
bool
tc_in_parallel_body(const tc_t *tc)
{
    for (int i = 0; i < tc->n_loops; i++) {
        if (tc->loops[i].is_parallel) {
            return true;
        }
    }
    return false;
}

/* if @p s names a binding declared OUTSIDE the enclosing
 * `parallel for` (its symbol-table index sits below the loop's body boundary),
 * report the teaching diagnostic and return true. The outer state is shared
 * across the concurrent children with no per-child copy, so writing it is a
 * data race — rejected in the user's own words. Called from every mutation
 * path: check_mutation_root (field/element/append/receiver forms), the
 * scalar `x = e` / `x += e` assignment branch and an argument to a `mut`
 * parameter (tc_check_mut_arg). Returns false when there is no
 * violation (no enclosing parallel loop, or @p s is loop-local). At most one
 * parallel loop is ever on the stack (the synchronous-body fence forbids
 * nesting), so the first one found is the one that governs. */
bool
reject_parallel_outer_write(tc_t *tc, const sym_t *s, const velo_ast_node_t *at,
                            const char *name, uint32_t len)
{
    if (s == NULL) {
        return false;
    }
    for (int i = tc->n_loops - 1; i >= 0; i--) {
        if (tc->loops[i].is_parallel) {
            if ((int)(s - tc->syms) < tc->loops[i].boundary) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                        "in a parallel for you can only mutate what you create "
                        "inside the loop; '%.*s' is declared outside it",
                        (int)len, name);
                return true;
            }
            return false; /* the governing parallel loop; @p s is loop-local */
        }
    }
    return false;
}

/* `mut b = a` inside a `parallel for`, @p init naming a binding declared
 * OUTSIDE the loop whose value ALIASES on binding (a list, dict or set; a
 * struct capture is copied and an Array one frozen): a write through `b` is a
 * write to the outer value, which reject_parallel_outer_write only sees for the
 * name `a`. Refused at the binding. Returns true when it reported. */
bool
reject_parallel_outer_alias(tc_t *tc, const velo_ast_node_t *init, type_t ty,
                            const velo_ast_node_t *at)
{
    if (init == NULL || init->kind != VELO_AST_IDENT) {
        return false;
    }
    if (ty.kind != TY_LIST && ty.kind != TY_DICT && ty.kind != TY_SET) {
        return false;
    }
    const sym_t *s = sym_find(tc, init->text, init->text_len);
    if (s == NULL) {
        return false;
    }
    for (int i = tc->n_loops - 1; i >= 0; i--) {
        if (!tc->loops[i].is_parallel) {
            continue;
        }
        if ((int)(s - tc->syms) >= tc->loops[i].boundary) {
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "in a parallel for you can only mutate what you create "
                "inside the loop; binding '%.*s', declared outside it, to "
                "another name would alias it (bind a `.copy()`)",
                (int)init->text_len, init->text);
        return true;
    }
    return false;
}

/* if @p s names a binding declared OUTSIDE the enclosing `parallel for`
 * whose type can hold a `mutates` function value, report it and return true.
 * Such a function writes through what it captured, so running it from the
 * concurrent iterations is a data race the mutation rule cannot see: any use
 * is refused, not only a call, since a task handed the value may call it. */
bool
reject_parallel_outer_mutator(tc_t *tc, const sym_t *s,
                              const velo_ast_node_t *at)
{
    for (int i = tc->n_loops - 1; i >= 0; i--) {
        if (!tc->loops[i].is_parallel) {
            continue;
        }
        if ((int)(s - tc->syms) >= tc->loops[i].boundary ||
            !tc_type_reaches_mutates(tc, s->flow.ty)) {
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "in a parallel for you cannot use '%.*s', declared outside "
                "the loop: it can hold a function that mutates, and the "
                "iterations run concurrently",
                (int)s->len, s->name);
        return true;
    }
    return false;
}

/* Is @p s the immutable `self` of the struct method being checked
 * (door D4d)? A method's parameters are its first symbols, so
 * `self` is tc->syms[0]; the name check keeps a lambda's or a nested
 * scope's own symbol 0 from ever matching. */
static bool
sym_is_immut_self(const tc_t *tc, const sym_t *s)
{
    const velo_ast_node_t *m = tc->cur_immut_self_method;
    if (m == NULL || tc->nsyms == 0 || s != &tc->syms[0] ||
        m->items.count == 0) {
        return false;
    }
    const velo_ast_node_t *self = m->items.items[0];
    return self->text_len == s->len && memcmp(self->text, s->name, s->len) == 0;
}

/* @ref tc_sym_is_ro_dunder_self (typecheck_internal.h). As
 * sym_is_immut_self: `self` is tc->syms[0], and the name check keeps a
 * nested scope's own symbol 0 from matching. */
bool
tc_sym_is_ro_dunder_self(const tc_t *tc, const sym_t *s)
{
    const velo_ast_node_t *m = tc->cur_ro_dunder;
    if (m == NULL || tc->nsyms == 0 || s != &tc->syms[0] ||
        m->items.count == 0) {
        return false;
    }
    const velo_ast_node_t *self = m->items.items[0];
    return self->text_len == s->len && memcmp(self->text, s->name, s->len) == 0;
}

/* Is @p s a parameter of the read-only dunder being checked? The parameters
 * are the first bindings of the method's scope, in declaration order. A plain
 * rebind of a parameter's name reuses its slot, so it still counts. */
static bool
sym_is_ro_dunder_param(const tc_t *tc, const sym_t *s)
{
    const velo_ast_node_t *m = tc->cur_ro_dunder;
    if (m == NULL || tc->nsyms == 0) {
        return false;
    }
    size_t i = (size_t)(s - tc->syms);
    if (i >= m->items.count) {
        return false;
    }
    const velo_ast_node_t *p = m->items.items[i];
    return p->text_len == s->len && memcmp(p->text, s->name, s->len) == 0;
}

/* check_mutation_root and check_receiver_mutation: one walk, two messages.
 * @p via is the `mut self` method a receiver call goes through, or NULL for
 * a direct mutation (a store, a container mutator). */
static void
check_mutation_root_via(tc_t *tc, const velo_ast_node_t *target,
                        const velo_ast_node_t *at, const velo_ast_node_t *via)
{
    const velo_ast_node_t *base = target;
    int hops = 0;
    while (tc_chain_link(base)) {
        hops += base->kind != VELO_AST_SLICE; /* a row range: one object */
        base = base->a;
    }
    bool store = at != NULL && at->kind == VELO_AST_ASSIGN && at->a == target;
    if (base == NULL || base->kind != VELO_AST_IDENT) {
        /* a root that is not a name (`(ys if c else zs)`,
         * `d.get(k, v)`, a tensor view) may still be a frozen value, and a
         * borrowing return may name a member of `self`. */
        if (tc_expr_mutates_below_self(tc, base, store ? hops - 1 : hops,
                                       via)) {
            tc_note_mut_below(tc);
        }
        tc_check_frozen_object(tc, store && target != NULL ? target->a : target,
                               at, via);
        return;
    }
    const sym_t *s = sym_find(tc, base->text, base->text_len);
    if (s == NULL) {
        return;
    }
    /* reject a write to state the parallel-for body did not
     * create (checked BEFORE the immutability arm, since "declare it `mut`"
     * would be misleading advice — the problem is the sharing, not the
     * mutability). */
    if (reject_parallel_outer_write(tc, s, at, base->text, base->text_len)) {
        return;
    }
    if (s->flow.mutable) {
        /* (D1/D2 lazy, D4): a `mut` binding that holds a
         * FROZEN value may not mutate it. The mutated object's depth below
         * the binding picks the copy the message offers: a store mutates
         * the place's BASE (`a.f = v` mutates `a`), a container mutator or
         * a receiver call the object it names. */
        int depth = store ? hops - 1 : hops;
        if (tc_sym_is_cur_self(tc, s)
                ? depth >= 1 || (via != NULL && tc_method_mut_below(tc, via))
                : tc_sym_mutates_below_self(tc, s, depth, via)) {
            tc_note_mut_below(tc);
        }
        tc_check_frozen_mutation(tc, s, base, depth, at, via);
        return;
    }
    if (sym_is_immut_self(tc, s)) {
        /* D4d: the method mutates its own receiver, so it says so. */
        const velo_ast_node_t *m = tc->cur_immut_self_method;
        if (via != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot call `mut self` method '%.*s' on '%.*s': "
                    "declare the method `def %.*s(mut self)`",
                    (int)via->text_len, via->text, (int)base->text_len,
                    base->text, (int)m->text_len, m->text);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot mutate '%.*s': method '%.*s' mutates its "
                    "receiver, so declare it `def %.*s(mut self)`",
                    (int)base->text_len, base->text, (int)m->text_len, m->text,
                    (int)m->text_len, m->text);
        }
        return;
    }
    if (sym_is_ro_dunder_param(tc, s)) {
        /* `mut` is refused in a read-only dunder, so do not advise it. */
        const velo_ast_node_t *m = tc->cur_ro_dunder;
        if (via != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot call `mut self` method '%.*s' on '%.*s': it is "
                    "a parameter of read-only dunder '%.*s'; keep mutable "
                    "state outside the dunder",
                    (int)via->text_len, via->text, (int)base->text_len,
                    base->text, (int)m->text_len, m->text);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot mutate '%.*s': it is a parameter of read-only "
                    "dunder '%.*s'; keep mutable state outside the dunder",
                    (int)base->text_len, base->text, (int)m->text_len, m->text);
        }
        return;
    }
    if (s->capture != TC_CAPTURE_NONE) {
        /* A capture cannot be declared `mut`: the copy first (a diagnostic
         * is capped at 160 bytes), then the `mut` place its subject's root
         * offers, if any. */
        const char *fix = s->capture == TC_CAPTURE_OF_MUT
                              ? "; or mutate the `mut` subject"
                          : s->capture == TC_CAPTURE_OF_MUT_SUM
                              ? "; or assign a rebuilt variant to the `mut` "
                                "subject"
                          : s->capture == TC_CAPTURE_OF_CALL
                              ? "; or bind the call to a `mut` local first"
                              : "";
        type_t hit;
        bool open = false;
        type_t ct = s->flow.ty;
        if (ct.kind == TY_OPTIONAL && ct.elem != NULL) {
            ct = *ct.elem;
        }
        if ((ct.kind == TY_STRUCT || ct.kind == TY_SUM ||
             ct.kind == TY_PROTOCOL) &&
            tc_type_reaches_nocopy(tc, ct, &hit, &open) && hit.kind != TY_ANY) {
            /* A `@nocopy` value has no copy to bind: only the `mut` place. */
            const char *rest = fix[0] != '\0' ? fix + strlen("; or ") : "";
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot mutate match capture '%.*s': a @%s value has no "
                    "copy%s%s",
                    (int)base->text_len, base->text, VELO_LANG_META_NOCOPY,
                    rest[0] != '\0' ? "; " : "", rest);
            return;
        }
        if (via != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot call `mut self` method '%.*s' on match capture "
                    "'%.*s': bind a copy (`mut c = %.*s.copy()`)%s",
                    (int)via->text_len, via->text, (int)base->text_len,
                    base->text, (int)base->text_len, base->text, fix);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "cannot mutate match capture '%.*s': bind a copy (`mut c "
                    "= %.*s.copy()`)%s",
                    (int)base->text_len, base->text, (int)base->text_len,
                    base->text, fix);
        }
        return;
    }
    if (via != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "cannot call `mut self` method '%.*s' on '%.*s': it is "
                "immutable (declare it `mut`)",
                (int)via->text_len, via->text, (int)base->text_len, base->text);
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "cannot mutate '%.*s': it is immutable (declare it `mut`)",
            (int)base->text_len, base->text);
}

/* Reject an in-place mutation through an IMMUTABLE binding. Walk @p target's
 * ATTR/INDEX base chain to the root IDENT; if it names an immutable
 * local/param, its value may not be mutated (immutable by default — declare it
 * `mut`). A non-local root (e.g. a temporary) is not gated. The immutable
 * `self` of a method not declared `mut self` gets the `def m(mut self)`
 * advice instead (door D4d). */
void
check_mutation_root(tc_t *tc, const velo_ast_node_t *target,
                    const velo_ast_node_t *at)
{
    check_mutation_root_via(tc, target, at, NULL);
}

/* Door D4: calling the `mut self` method @p m on @p recv is a
 * mutation of @p recv's root. Read by check_call_struct_method (a struct's
 * method and a protocol's slot alike: the slot's spelling is the contract). */
void
check_receiver_mutation(tc_t *tc, const velo_ast_node_t *recv,
                        const velo_ast_node_t *at, const velo_ast_node_t *m)
{
    check_mutation_root_via(tc, recv, at, m);
}

/* Reject an in-place mutation whose root IDENT names a CONST. Must run
 * BEFORE the receiver expression is checked: check_expr folds a const
 * reference into a clone of its literal, after which the name is gone and
 * check_mutation_root sees only an (unmutable-but-inert) literal. A const
 * use is a fresh value per use, so mutating through the name could only
 * touch that throwaway copy — reject rather than let it silently do
 * nothing. A local shadowing the const is a real binding and is left to
 * check_mutation_root's sym arm. No-op otherwise, so diagnostic order for
 * non-const programs is unchanged. */
void
reject_const_mutation(tc_t *tc, const velo_ast_node_t *target,
                      const velo_ast_node_t *at)
{
    const velo_ast_node_t *base = target;
    while (base != NULL &&
           (base->kind == VELO_AST_ATTR || base->kind == VELO_AST_INDEX)) {
        /* A module-qualified const `mod.CONST` roots the chain at the ATTR
         * itself — descending further would land on the module IDENT, which
         * no const_lookup knows. Same resolution the fold uses: an
         * unshadowed module name, then the member const in that module. */
        if (base->kind == VELO_AST_ATTR) {
            int mmod = tc_module_base(tc, base->a);
            if (mmod >= 0 && module_member_const(tc, mmod, base->text,
                                                 base->text_len) != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                        "cannot mutate the const '%.*s': a const use is a "
                        "fresh value, not a variable (bind it to a `mut` "
                        "local first)",
                        (int)base->text_len, base->text);
                return;
            }
        }
        base = base->a;
    }
    if (base != NULL && base->kind == VELO_AST_IDENT &&
        sym_find(tc, base->text, base->text_len) == NULL &&
        const_lookup(tc, base->text, base->text_len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "cannot mutate the const '%.*s': a const use is a fresh "
                "value, not a variable (bind it to a `mut` local first)",
                (int)base->text_len, base->text);
    }
}

/* A scalar, a str or an enum: a value no handle rides. */
static bool
handle_free_kind(ty_kind_t k)
{
    return k == TY_INT || k == TY_FLOAT || k == TY_BOOL || k == TY_STRING ||
           k == TY_ENUM || k == TY_CHAR;
}

/* A velo task may return one of its own arguments, so its handle result is
 * fresh only when no parameter can carry a handle in: every one a scalar, a
 * str, an enum, or a List / Set / Dict of those (`subprocess.start`'s
 * arguments). */
static bool
sig_handle_free(const tc_sig_t *sig)
{
    if (sig == NULL) {
        return false;
    }
    for (int i = 0; i < sig->nparams; i++) {
        const type_t *t = &sig->params[i];
        if (handle_free_kind(t->kind)) {
            continue;
        }
        bool spine =
            t->kind == TY_LIST || t->kind == TY_SET || t->kind == TY_DICT;
        if (!spine || t->elem == NULL || !handle_free_kind(t->elem->kind) ||
            (t->kind == TY_DICT &&
             (t->key == NULL || !handle_free_kind(t->key->kind)))) {
            return false;
        }
    }
    return true;
}

/* does binding a Socket/File local to @p e make the local OWN its
 * handle (sym_t.flow.owns_handle)? A spawn MOVES a
 * Socket/File argument — out of its owner's pool on native, out of the
 * binding on the VM — so the binding must be the handle's ONLY live name. A
 * builtin that mints a handle (`accept`, `connect`, `listen`, `open`, …)
 * returns a fresh one; a VELO task's result may be one of its own
 * arguments (`task ident(s: Socket) -> Socket: return s`), so it is proved
 * fresh only when no parameter can carry a handle (sig_handle_free) — and a
 * field, an element, or another local never is.
 * Measured before this rule: `x = ident(s); spawn worker(x)` and the
 * struct/list store-then-rebind forms segfaulted natively (the VM failed
 * cleanly or crashed too), because the move took the handle out from under
 * a name that still reached it. */
bool
handle_expr_owns(tc_t *tc, const velo_ast_node_t *e)
{
    if (e != NULL && e->kind == VELO_AST_TRYPROP) {
        e = e->a;
    }
    if (e != NULL && e->kind == VELO_AST_CALL && !e->flag && e->a != NULL &&
        e->a->kind == VELO_AST_ATTR) {
        /* A module task (`m.f()`), under sig_handle_free's rule. */
        int mmod = tc_module_base(tc, e->a->a);
        return mmod >= 0 && sig_handle_free(module_member_sig(
                                tc, mmod, e->a->text, e->a->text_len));
    }
    if (e == NULL || e->kind != VELO_AST_CALL || e->flag || e->a == NULL ||
        e->a->kind != VELO_AST_IDENT) {
        /* A field, an element, a local, a method call — and a method call
         * the checker rewrote to a builtin form (`d.get(k, s)`,
         * `xs.pop()`; e->flag), which hands back an EXISTING element. */
        return false;
    }
    if (sym_find(tc, e->a->text, e->a->text_len) != NULL) {
        return false; /* a local callable: may return an alias */
    }
    const tc_sig_t *sig = sig_lookup(tc, e->a->text, e->a->text_len);
    if (sig != NULL) {
        return sig_handle_free(sig);
    }
    /* An ALLOW-LIST, not "any builtin": only the builtins that return a
     * handle object no other velo name reaches. `stdin()` is on it: each
     * call returns its own File object (a reader child spawned with one is
     * a pinned shape, test_codegen_async_files); that two of them
     * share fd 0 underneath is a separate, pre-existing property of stdin,
     * not an alias this rule tracks. */
    return name_eq(e->a, "accept") || name_eq(e->a, "connect") ||
           name_eq(e->a, "listen") || name_eq(e->a, "listen_shared") ||
           name_eq(e->a, "open") || name_eq(e->a, "stdin") ||
           name_eq(e->a, "stdout") || name_eq(e->a, "stderr") ||
           name_eq(e->a, "pipe") || name_eq(e->a, "pipe_writer") ||
           name_eq(e->a, "subprocess_socket");
}

/* @ref sym_set_owns_handle (typecheck_internal.h). */
void
sym_set_owns_handle(tc_t *tc, const char *name, uint32_t len, bool owns)
{
    sym_t *s = sym_find(tc, name, len);
    if (s != NULL) {
        s->flow.owns_handle = owns;
    }
}

void
tc_conc_kill(tc_t *tc, const char *name, uint32_t len)
{
    for (int i = 0; i < tc->n_conc_dead; i++) {
        if (tc->conc_dead_len[i] == len &&
            memcmp(tc->conc_dead[i], name, len) == 0) {
            return;
        }
    }
    if (tc->n_conc_dead == 16) {
        tc->conc_dead_all = true;
        return;
    }
    tc->conc_dead[tc->n_conc_dead] = name;
    tc->conc_dead_len[tc->n_conc_dead++] = len;
}

bool
tc_conc_usable(const tc_t *tc, const sym_t *s)
{
    if (!s->flow.has_conc || tc->conc_dead_all || tc->n_loops > 0 ||
        tc->in_defer || tc->conc_off > 0) {
        return false;
    }
    for (int i = 0; i < tc->n_conc_dead; i++) {
        if (tc->conc_dead_len[i] == s->len &&
            memcmp(tc->conc_dead[i], s->name, s->len) == 0) {
            return false;
        }
    }
    return true;
}

void
sym_set_concrete(tc_t *tc, const char *name, uint32_t len, type_t ty)
{
    sym_t *s = sym_find(tc, name, len);
    if (s != NULL) {
        s->flow.conc = ty;
        s->flow.has_conc = true;
    }
}

static void sym_define_impl(tc_t *tc, const char *name, uint32_t len, type_t ty,
                            bool annotated, bool mutable, bool shadow);

/* Bind @p name to @p ty. @p annotated locals are fixed to their declared type;
 * inferred (@p annotated false) locals are re-typed on each definition, so a
 * bare `x = e` reassigned at a different type — or bound differently in
 * mutually-exclusive branches — is not a false positive. */
void
sym_define(tc_t *tc, const char *name, uint32_t len, type_t ty, bool annotated,
           bool mutable)
{
    sym_define_impl(tc, name, len, ty, annotated, mutable, false);
}

/* define @p name as a NEW entry even when an outer local has the
 * name (a lambda parameter): the caller pops it by restoring nsyms, which
 * leaves the outer entry's type untouched. */
void
sym_define_shadow(tc_t *tc, const char *name, uint32_t len, type_t ty,
                  bool annotated, bool mutable)
{
    sym_define_impl(tc, name, len, ty, annotated, mutable, true);
}

static void
sym_define_impl(tc_t *tc, const char *name, uint32_t len, type_t ty,
                bool annotated, bool mutable, bool shadow)
{
    sym_t *existing = shadow ? NULL : sym_find(tc, name, len);
    if (mutable || (existing != NULL && existing->flow.mutable)) {
        /* A `mut` slot may later hold a plain Domain's future. */
        ty = type_uncontained(tc, ty);
    }
    if (existing != NULL) {
        /* Reassignment / re-inference keeps the original mutability (a `mut`
         * binding stays mutable across `x = e2`; `mut` is set once, at birth).
         * A fresh binding gives the name ONE type again, revives a moved name
         * and is definitely assigned on THIS path (the `rebind` column of
         * TC_FLOW_FACTS). */
        tc_rebind_t r = {
            .how = TC_REBIND_DEFINE, .ty = ty, .annotated = annotated};
        flow_rebind(&existing->flow, &r);
        existing->capture = TC_CAPTURE_NONE;
        tc_conc_kill(tc, name, len); /* a write */
        return;
    }
    if (tc->nsyms == tc->syms_cap) {
        int newcap = tc->syms_cap == 0 ? 16 : tc->syms_cap * 2;
        sym_t *grown = realloc(tc->syms, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        tc->syms = grown;
        tc->syms_cap = newcap;
    }
    /* nsyms is not monotonic — a scope POPS it back to a saved count (a
     * lambda's params) and each task RESETS it to 0. Still never negative:
     * every value it is restored to is one it held earlier, and the reset
     * is to zero. State it here rather than leave the next reader to
     * reconstruct it from every mutation of the field. */
    assert(tc->nsyms >= 0 && tc->nsyms < tc->syms_cap);
    tc->syms[tc->nsyms++] = (sym_t){.name = name,
                                    .len = len,
                                    .flow.ty = ty,
                                    .flow.annotated = annotated,
                                    .flow.mutable = mutable};
}

/* refuse retyping a local a declared, still-armed defer body
 * reads. The body was checked (and compiled) at the type the local has NOW;
 * a cancel or unwind after the retype would run it over the new type's bits.
 * True when it failed. */
bool
fail_defer_retype(tc_t *tc, const velo_ast_node_t *stmt, const sym_t *cur,
                  type_t now)
{
    if (cur == NULL || tc->failed ||
        inst_type_same_refined(&cur->flow.ty, &now)) {
        return false;
    }
    if (tc->in_defer && (int)(cur - tc->syms) < tc->defer_nsyms) {
        /* the body runs at scope exit, AFTER the code that
         * follows it, so a retype here would leak into that code. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot retype '%.*s' from %s to %s inside the defer at line "
                "%u (it runs at scope exit; later code still sees %s): use "
                "a new name",
                (int)cur->len, cur->name, tn(cur->flow.ty), tn(now),
                tc->defer_decl_line, tn(cur->flow.ty));
        return true;
    }
    if (cur->flow.defer_line == 0) {
        return false;
    }
    /* A pending defer was checked against the plain base; the local gaining a
     * TOP-LEVEL refinement keeps that sound (same erased representation), so
     * only the loss or change of a refinement, or any change inside a
     * container element, is a retype. */
    if (cur->flow.ty.refine == NULL && now.refine != NULL) {
        type_t widened = now;
        widened.refine = NULL;
        if (inst_type_same_refined(&cur->flow.ty, &widened)) {
            return false;
        }
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
            "cannot retype '%.*s' from %s to %s: the defer at line %u reads "
            "it and was checked as %s; annotate the type (e.g. `mut %.*s: "
            "%s = ...`)",
            (int)cur->len, cur->name, tn(cur->flow.ty), tn(now),
            cur->flow.defer_line, tn(cur->flow.ty), (int)cur->len, cur->name,
            tn(now));
    return true;
}

/* sym_define at the binding node @p at, refusing a defer-pinned retype first.
 * Every binding site that can hit an EXISTING name (a loop variable, a match
 * capture, a select binding, a declaration) goes through here. */
void
sym_define_at(tc_t *tc, const velo_ast_node_t *at, const char *name,
              uint32_t len, type_t ty, bool annotated, bool mutable)
{
    if (fail_defer_retype(tc, at, sym_find(tc, name, len), ty)) {
        return;
    }
    sym_define(tc, name, len, ty, annotated, mutable);
}

/* The node of the first field @p s lends, or NULL when its struct is
 * unknown. */
static const velo_ast_node_t *
lent_field_node(const sym_t *s)
{
    const velo_ast_node_t *sd = s->flow.ty.sdecl;
    for (uint32_t i = 0; sd != NULL && i < 32 && i < sd->items.count; i++) {
        if ((s->flow.lent & (UINT32_C(1) << i)) != 0) {
            return sd->items.items[i];
        }
    }
    return NULL;
}

bool
tc_lend_use_blocked(tc_t *tc, const sym_t *s, const velo_ast_node_t *node)
{
    if (s->flow.lent == 0 || node == tc->lend_field_read) {
        return false;
    }
    const velo_ast_node_t *f = lent_field_node(s);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            "'%.*s' lends '%.*s.%.*s' to the task spawned at line %u, so it "
            "cannot be used until that task's `with Domain()` block ends "
            "(a field it does not lend may be read)",
            (int)s->len, s->name, (int)s->len, s->name,
            f != NULL ? (int)f->text_len : 1, f != NULL ? f->text : "?",
            s->flow.lent_line);
    return true;
}

bool
tc_lend_field_blocked(tc_t *tc, const velo_ast_node_t *attr)
{
    const velo_ast_node_t *base = attr->a;
    if (base == NULL || base->kind != VELO_AST_IDENT) {
        return false;
    }
    const sym_t *s = sym_find(tc, base->text, base->text_len);
    if (s == NULL || s->flow.lent == 0) {
        return false;
    }
    const velo_ast_node_t *sd = s->flow.ty.sdecl;
    int fi = sd != NULL ? field_index(sd, attr->text, attr->text_len) : -1;
    if (fi >= 0 && fi < 32 && (s->flow.lent & (UINT32_C(1) << fi)) != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, attr,
                "'%.*s.%.*s' is lent to the task spawned at line %u, so it "
                "cannot be used until that task's `with Domain()` block ends",
                (int)base->text_len, base->text, (int)attr->text_len,
                attr->text, s->flow.lent_line);
        return true;
    }
    tc->lend_field_read = base;
    return false;
}

/* THE THREE "no valid value here" READ GUARDS a resolved local's SYMBOL must
 * pass before its recorded type may be trusted: MOVED (a
 * Socket/File spawn argument transferred to a child), POISONED (mutually-
 * exclusive paths left it at different types), and MAYBE_UNASSIGNED
 * (bound on only SOME of the paths reaching this read). ONE predicate
 * so every site that resolves a name straight to its `sym_t*` and then uses
 * it asks the SAME question, rather than three inline checks that can drift
 * out of sync with each other. Review finding: `check_call`'s local-
 * function-value dispatch (`csym != NULL`) resolves via `sym_find` directly
 * and never walked through check_expr's VELO_AST_IDENT arm at all, so before
 * this it asked none of the three — `if flag: h = g` (no `else`), then
 * `h(1)`, type-checked clean and SIGSEGV'd on the VM (a call through the
 * emitted C's zero-initialized NULL function pointer), the exact class
 * reaching past the new check through an uncovered read site.
 *
 * A LENT name (tc_lend_use_blocked) is asked first: inside its Domain block
 * it may not be read at all.
 *
 * tc_fail's a message naming @p node (its position and, for `moved`/
 * `poisoned`/`maybe_unassigned`, its text — always the same IDENT whose
 * resolved symbol is @p s) and returns true if @p s fails one of the three;
 * false (nothing reported) if it is clean to read. Every caller must check
 * ALL THREE, in this order, in ONE call — a caller cannot ask "is it
 * poisoned" without also learning "is it moved", the way sym_find alone
 * would let it. */
bool
sym_read_blocked(tc_t *tc, const sym_t *s, const velo_ast_node_t *node)
{
    if (tc_lend_use_blocked(tc, s, node)) {
        return true;
    }
    if (s->flow.moved) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' was moved into a spawned task at line %u and "
                "cannot be used again here (bind it again before use)",
                (int)node->text_len, node->text, s->flow.moved_line);
        return true;
    }
    if (s->flow.poisoned) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' has no single type here: different paths reach "
                "this use with different types (bind it again before "
                "use)",
                (int)node->text_len, node->text);
        return true;
    }
    if (s->flow.maybe_unassigned) {
        /* DEFINITE ASSIGNMENT. `s` was bound on only some of
         * the mutually-exclusive paths that reach this read (sym_merge,
         * driven by stmt_diverts in check_stmt) -- an `if` with no `else`,
         * an `if`/`elif`/`else` where one arm never binds it, a `match`/
         * `select` arm that binds it while a sibling arm does not, or a
         * loop body that may run zero times. Both backends would
         * otherwise happily "run" the read: the VM's locals are zero-
         * initialized (garbage past a resize, not None), and the C
         * backend emits a plain uninitialized C local -- the reported
         * repro's `f"{n}x"` after an `if flag: n = f"..."` with no `else`
         * SIGSEGV'd the VM and compiled clean (and unsound) to C. */
        if (s->flow.declared_unset) {
            /* declared without an initializer, and not
             * assigned on every path since. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' may be used before it is assigned: it is "
                    "declared without a value and not assigned on every "
                    "path that reaches this point (assign it before this "
                    "use, or give the declaration a value)",
                    (int)node->text_len, node->text);
            return true;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' may be used before it is assigned: it is "
                "assigned on only some of the paths that reach this "
                "point (assign it on every path before this use)",
                (int)node->text_len, node->text);
        return true;
    }
    return false;
}

/* The signature OF a declaration — found by identity, not by name resolution.
 * The by-name variants above answer "what does this name mean here?"; this
 * answers "which sig did pass 1 build for this decl?", which no scope bears on.
 */
const tc_sig_t *
sig_of_decl(const tc_t *tc, const velo_ast_node_t *decl)
{
    int i = tc_ptrmap_get(&tc->sig_by_decl, decl);
    return i >= 0 && i < tc->nsigs && tc->sigs[i]->decl == decl ? tc->sigs[i]
                                                                : NULL;
}

/* A METHOD's return type — THE one spelling, so the call resolution and
 * check_method's own accumulator cannot drift: the annotation when there is
 * one, else the fixpoint's inferred entry, else TY_ANY ("not known YET" in
 * quiet mode / "annotate it" once the fixpoint has settled). Resolves the
 * annotation under the caller's current cur_mod/tparam_scope, exactly as
 * the sites it replaced did. */
type_t
method_ret_type(tc_t *tc, const velo_ast_node_t *m)
{
    if (m->a != NULL) {
        return ty_from_annotation(tc, m->a);
    }
    int i = tc_ptrmap_get(&tc->mret_by_method, m);
    if (i >= 0 && i < tc->nmrets && tc->mrets[i].m == m) {
        return tc->mrets[i].ret;
    }
    return scalar(TY_ANY);
}

/* Widen an unannotated method's inferred return — the method half of
 * check_task's sig->ret propagation (see that comment for the full
 * monotone-join argument): TY_ANY is never committed, a change re-arms the
 * fixpoint, and convergence holds because join only ascends the lattice. */
void
mret_widen(tc_t *tc, const velo_ast_node_t *m, type_t ret)
{
    if (ret.kind == TY_ANY || tc->failed) {
        return;
    }
    int found = tc_ptrmap_get(&tc->mret_by_method, m);
    if (found >= 0 && found < tc->nmrets && tc->mrets[found].m == m) {
        int i = found;
        /* As check_task's widen: never join FROM TY_ANY (it absorbs),
         * and never store a join that COLLAPSED to TY_ANY (int vs str
         * joins to ANY, which would make the table non-monotone) —
         * keep the partial concrete type; Pass 2 reports the
         * disagreement. */
        type_t widened = tc->mrets[i].ret.kind == TY_ANY
                             ? ret
                             : type_join(tc, tc->mrets[i].ret, ret);
        if (widened.kind != TY_ANY &&
            (!type_same(&widened, &tc->mrets[i].ret) ||
             !inst_type_same(&widened, &tc->mrets[i].ret))) {
            tc->mrets[i].ret = widened;
            tc->sig_changed = true;
        }
        return;
    }
    if (tc->nmrets >= tc->mrets_cap) {
        int cap = tc->mrets_cap == 0 ? 8 : tc->mrets_cap * 2;
        struct tc_mret *grown =
            realloc(tc->mrets, (size_t)cap * sizeof(*grown));
        if (grown == NULL) {
            return; /* stay un-inferred; Pass 2 reports "annotate" */
        }
        tc->mrets = grown;
        tc->mrets_cap = cap;
    }
    /* The record_call_site idiom: an analyzer-visible bound the code has
     * just established (grow ran or was not needed). */
    assert(tc->nmrets >= 0 && tc->nmrets < tc->mrets_cap);
    if (!tc_ptrmap_put(&tc->mret_by_method, m, tc->nmrets)) {
        return; /* stay un-inferred; Pass 2 reports "annotate" */
    }
    tc->mrets[tc->nmrets].m = m;
    tc->mrets[tc->nmrets].ret = ret;
    tc->nmrets++;
    tc->sig_changed = true;
}

/* True for a method the return-inference fixpoint covers: unannotated, on
 * a NON-generic struct (a generic's methods are checked per clone during
 * monomorphization, after Pass 1.5), and not a dunder (their contract
 * checks validate the annotation itself). */
bool
method_ret_inferable(const velo_ast_node_t *sdecl, const velo_ast_node_t *m)
{
    if (m->a != NULL || method_has_dunder_contract(m)) {
        return false;
    }
    return !velo_ast_decl_is_generic(sdecl);
}

/* What @p name is ALREADY declared as, or NULL if it is free — the collision
 * query behind the nominal-declaration rules.
 *
 * The returned string CARRIES ITS ARTICLE ("a struct", "an enum"), so a
 * caller's message reads right for every kind.
 *
 * For the refinement collision rule. It covers every
 * declaration kind rather than the struct/task pair the rule started with,
 * because the uncovered kinds were the same "one name, two meanings" defect: a
 * SUM and a refinement both spelled `type Thing = …` compiled clean, an ENUM
 * and a refinement produced a diagnostic about an `as` form in no source file,
 * and a CONST and a refinement left `Pos` meaning the const in one expression
 * and the refinement in another.
 *
 * @p except is the declaration ASKING, and every caller passes its own: the
 * question is "does this name mean something ELSE too?", so the asker must not
 * find itself. It is also what lets the REFINEMENT row exist — without an
 * exclusion, the refinement rule's own caller would collide with itself and
 * the struct-vs-refinement pair could only be caught from one side.
 *
 * @p mod IS THE SCOPE, and the two answers are genuinely different questions.
 * A module id asks what THAT module declares, which is what the module
 * namespace rule says a name means. VELO_TC_ANY_MODULE asks the whole
 * merged program — a stricter, cross-module question the refinement rule
 * shipped with, and not this check's to change.
 *
 * EVERY ROW HONOURS IT, including the two needing a hand-rolled loop
 * (`structs` and `sigs` are not `velo_ast_node_t **`). The struct row in
 * particular must ITERATE rather than call struct_lookup_any: that returns the
 * FIRST match, so when the first match IS @p except the row answered NULL and
 * a same-named struct in another module was never seen — MEASURED, two modules
 * declaring `Range` (one plain, one carrying a `where`) compiled or failed
 * DEPENDING ON IMPORT ORDER.
 *
 * The REFINEMENT row is module-scoped under BOTH answers, and that is not the
 * flag being ignored: two modules may each declare their own
 * `type Pos = int where …` (test_load_refine_of_is_per_module) and the merged
 * program holds both, so a flat refines row rejects a program the language
 * allows — measured, it did. */
const char *
declared_kind_of_except(const tc_t *tc, const char *name, uint32_t len,
                        const velo_ast_node_t *except, int mod)
{
    if (tc_nameidx_has(tc, TC_TABLE_STRUCTS, name, len, except, mod)) {
        return "a struct";
    }
    if (tc_nameidx_has(tc, TC_TABLE_SIGS, name, len, except, mod)) {
        return "a task";
    }
    if (tc_nameidx_has(tc, TC_TABLE_CONSTS, name, len, except, mod)) {
        return "a const";
    }
    if (tc_nameidx_has(tc, TC_TABLE_ENUMS, name, len, except, mod)) {
        return "an enum";
    }
    if (tc_nameidx_has(tc, TC_TABLE_SUMS, name, len, except, mod)) {
        return "a sum type";
    }
    if (tc_nameidx_has(tc, TC_TABLE_PROTOCOLS, name, len, except, mod)) {
        return "a protocol";
    }
    /* Module-scoped under either answer — see the header. */
    const int rmod = except != NULL ? (int)except->mod_id : (int)tc->cur_mod;
    if (tc_nameidx_has(tc, TC_TABLE_REFINES, name, len, except, rmod)) {
        return "a refinement type";
    }
    return NULL;
}

/* True if @p n's borrowed text lexeme equals the NUL-terminated @p s. */
bool
name_eq(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n->text_len == len && memcmp(n->text, s, len) == 0;
}
