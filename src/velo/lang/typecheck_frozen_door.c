/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_frozen_door.c
 * @brief Checker: frozen binding doors, origin diagnostics and defer checks.
 *
 * Binding and parameter frozen facts, the origin naming behind every
 * refusal message, the mutation / mutable-argument / store doors, capture
 * notes, the call-alias scan and the defer checks.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"   /* VELO_LANG_META_NOCOPY */
#include "velo/lang/native.h" /* the list operators' reserved callee names */
#include "velo/lang/set_bulk.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_frozen_internal.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_stmt_internal.h"
#include "velo/lang/value.h" /* VELO_LANG_EVAL_ERROR_MAX */
#include "velo/types.h" /* VELO_ERROR_LANG_TYPE, VELO_ERROR_OUT_OF_MEMORY */

static int param_slot(const tc_t *tc, const velo_ast_node_t *param);

static tc_frozen_t bind_frozen(tc_t *tc, const velo_ast_node_t *rhs, type_t ty,
                               bool mutable_binding,
                               const velo_ast_node_t *self_origin);

/* @ref tc_bind_frozen (typecheck_internal.h). */
tc_frozen_t
tc_bind_frozen(tc_t *tc, const velo_ast_node_t *rhs, type_t ty,
               bool mutable_binding, const velo_ast_node_t *self_origin)
{
    tc_frozen_t r = bind_frozen(tc, rhs, ty, mutable_binding, self_origin);
    if (ty.kind == TY_FUNC) {
        r.fn_src = fn_source(tc, rhs);
    }
    if (rhs == NULL || !tc_type_freezable(ty)) {
        return r;
    }
    if (!r.frozen) {
        interior_of(tc, rhs, ty, &r);
    } else if (tc_origin_rank(r.origin) < 2) {
        /* Frozen through a parameter, it may still HOLD what a local owns
         * (`xs if c else [p]`): kept for D10, the message names `xs`. */
        tc_frozen_t m = r;
        m.interior = false;
        interior_of(tc, rhs, ty, &m);
        if (m.interior && tc_origin_rank(m.interior_origin) == 2) {
            r.owned_below = m.interior_origin;
        }
    }
    r.key_changeable = r.frozen && key_changeable(tc, rhs, 0, ty);
    note_shares(tc, rhs, 0, &r, self_origin);
    r.reach = reach_of(tc, rhs, 0, 0);
    return r;
}

/* tc_bind_frozen's own answer (frozen, borrowed), before the members. */
static tc_frozen_t
bind_frozen(tc_t *tc, const velo_ast_node_t *rhs, type_t ty,
            bool mutable_binding, const velo_ast_node_t *self_origin)
{
    if (rhs == NULL || !tc_type_freezable(ty)) {
        return frozen_none();
    }
    if (mutable_binding) {
        tc_frozen_t r = expr_frozen(tc, rhs, 0);
        r.view = false;
        if (r.frozen && is_minted_mark(r.origin)) {
            /* A member a minted temporary owns (members_fresh) is fresh:
             * the `mut` target is its owner (`mut a; a, b = make()`) --
             * unless its member of a literal is a view (mixed_member). */
            tc_frozen_t v;
            if (mixed_member(tc, rhs, r, &v)) {
                v.view = false;
                return v;
            }
            return frozen_none();
        }
        return r;
    }
    if (self_origin != NULL &&
        name_is_minted(self_origin->text, self_origin->text_len)) {
        /* A minted temporary carries its MEMBERS' answer (`a, b = (ys, 1)`
         * names `ys`); it owns them only when they are fresh (`a, b =
         * make()`), and owned_frozen hands that ownership to each target. */
        if (is_minted_mark(rhs) &&
            (rhs->kind == VELO_AST_TUPLE || rhs->kind == VELO_AST_LIST ||
             rhs->kind == VELO_AST_COND)) {
            /* A literal, or a conditional of literals: the mark is the
             * right side itself, and each target asks about its own member
             * (mixed_member; a conditional's arms each). */
            return (tc_frozen_t){.frozen = true, .origin = rhs};
        }
        tc_frozen_t nested;
        if (nested_member_frozen(tc, rhs, self_origin, &nested)) {
            return nested;
        }
        tc_frozen_t r = expr_frozen(tc, rhs, 1);
        r.view = false;
        if (!r.frozen && members_fresh(tc, rhs)) {
            /* Fresh members, but one level deeper a member may still view
             * (`[[zs], [[1]]] if c else [[[2]]]`, no literal mark: the
             * arms differ in length): the temporary then shares that,
             * conservatively. */
            tc_frozen_t deep = members_answer(tc, rhs);
            if (deep.frozen) {
                deep.view = false;
                return deep;
            }
            r.frozen = true;
            r.origin = self_origin;
            r.borrowed = false;
        }
        return r;
    }
    return owned_frozen(tc, rhs, self_origin);
}

/* @ref tc_bind_param_frozen (typecheck_internal.h). */
void
tc_bind_param_frozen(tc_t *tc, const velo_ast_node_t *param, type_t ty,
                     bool mutable)
{
    bool mt = tc_type_freezable(ty);
    tc_frozen_t f = {
        .frozen = mt && !mutable, .origin = param, .borrowed = mt && mutable};
    /* DEC-802-4 (b): a parameter reaches its own slot, unless its type holds
     * no object a share can reach: a result never borrows through it. */
    if (!tc_type_inert(ty)) {
        f.reach.own_exact = slot_bit(param_slot(tc, param));
    }
    sym_set_frozen(tc, param->text, param->text_len, f);
}

/* The slot of the parameter @p param: its position in the lambda or the
 * task / method being checked. */
static int
param_slot(const tc_t *tc, const velo_ast_node_t *param)
{
    const velo_ast_node_t *owners[2] = {tc->cur_lambda, tc->cur_body};
    for (int o = 0; o < 2; o++) {
        for (size_t i = 0; owners[o] != NULL && i < owners[o]->items.count;
             i++) {
            if (owners[o]->items.items[i] == param) {
                return i > TC_REACH_SLOT_LAST ? TC_REACH_SLOT_LAST : (int)i;
            }
        }
    }
    return TC_REACH_OUTSIDE; /* not a callable's own: from outside it */
}

/* ---- the diagnostics ---------------------------------------------------- */

typedef enum {
    ORIGIN_LOCAL,
    ORIGIN_PARAM,
    ORIGIN_SELF,
    ORIGIN_RO_DUNDER_PARAM, /* any parameter of tc->cur_ro_dunder */
    ORIGIN_LAMBDA_PARAM,
    ORIGIN_CALL,     /* what a call may return from outside its callee */
    ORIGIN_YIELD,    /* an element a generator yields (D10): its decl */
    ORIGIN_KEY,      /* a Dict key or Set element read out (D11) */
    ORIGIN_KEY_PAIR, /* ... or a Dict's value beside it */
    ORIGIN_CAPTURE   /* a match capture owning its fresh subject */
} origin_kind_t;

static origin_kind_t
origin_kind(const tc_t *tc, const velo_ast_node_t *o)
{
    tc_key_kind_t kind = TC_KEY_PURE;
    if (tc_key_origin(tc, o, &kind)) {
        return kind == TC_KEY_PURE ? ORIGIN_KEY : ORIGIN_KEY_PAIR;
    }
    if (o != NULL && o->kind == VELO_AST_CALL) {
        return ORIGIN_CALL;
    }
    if (o != NULL && o->kind == VELO_AST_TASK_DECL) {
        return ORIGIN_YIELD;
    }
    if (o != NULL && o->kind == VELO_AST_PATTERN) {
        return ORIGIN_CAPTURE;
    }
    if (o == NULL || o->kind != VELO_AST_PARAM) {
        return ORIGIN_LOCAL;
    }
    const velo_ast_node_t *m = tc->cur_immut_self_method;
    if (m != NULL && m->items.count > 0 && m->items.items[0] == o) {
        return ORIGIN_SELF;
    }
    const velo_ast_node_t *ro = tc->cur_ro_dunder;
    for (size_t i = 0; ro != NULL && i < ro->items.count; i++) {
        if (ro->items.items[i] == o) {
            return ORIGIN_RO_DUNDER_PARAM;
        }
    }
    const velo_ast_node_t *body = tc->cur_body;
    for (size_t i = 0; body != NULL && i < body->items.count; i++) {
        if (body->items.items[i] == o) {
            return ORIGIN_PARAM;
        }
    }
    return ORIGIN_LAMBDA_PARAM;
}

/* "it shares <origin>" (@p is_origin false; "it holds" when @p holds: the
 * value's MEMBER is the origin's) or "'<o>' is <...>" (the subject IS the
 * origin's name), into @p buf. @p compact drops the line. */
static void
origin_clause(const tc_t *tc, const velo_ast_node_t *o, bool is_origin,
              bool holds, bool compact, char *buf, size_t cap)
{
    const char *v = holds ? "holds" : "shares";
    int nl = o != NULL && o->text != NULL ? (int)o->text_len : 1;
    const char *n = o != NULL && o->text != NULL ? o->text : "?";
    char line[24] = "";
    if (!compact && o != NULL) {
        snprintf(line, sizeof line, " (line %u)", (unsigned)o->line);
    }
    switch (origin_kind(tc, o)) {
    case ORIGIN_SELF: {
        const velo_ast_node_t *m = tc->cur_immut_self_method;
        if (is_origin) {
            snprintf(buf, cap, "`self` is immutable in '%.*s'",
                     (int)m->text_len, m->text);
        } else {
            snprintf(buf, cap, "it %s the immutable `self` of '%.*s'", v,
                     (int)m->text_len, m->text);
        }
        return;
    }
    case ORIGIN_RO_DUNDER_PARAM: {
        const velo_ast_node_t *m = tc->cur_ro_dunder;
        const char *fmt = compact ? "%s%s '%.*s' of read-only '%.*s'"
                                  : "%s%s '%.*s', a parameter of read-only "
                                    "dunder '%.*s'";
        snprintf(buf, cap, fmt, is_origin ? "" : "it ", is_origin ? "it is" : v,
                 nl, n, (int)m->text_len, m->text);
        return;
    }
    case ORIGIN_PARAM:
        if (is_origin) {
            snprintf(buf, cap, "'%.*s' is an immutable parameter%s", nl, n,
                     line);
        } else {
            snprintf(buf, cap, "it %s immutable parameter '%.*s'%s", v, nl, n,
                     line);
        }
        return;
    case ORIGIN_LAMBDA_PARAM:
        if (is_origin) {
            snprintf(buf, cap, "'%.*s' is an immutable lambda parameter%s", nl,
                     n, line);
        } else {
            snprintf(buf, cap, "it %s immutable lambda parameter '%.*s'%s", v,
                     nl, n, line);
        }
        return;
    case ORIGIN_LOCAL:
        if (is_origin) {
            snprintf(buf, cap, "'%.*s' is immutable%s", nl, n, line);
        } else {
            snprintf(buf, cap, "it %s immutable '%.*s'%s", v, nl, n, line);
        }
        return;
    case ORIGIN_CALL:
        snprintf(buf, cap,
                 "the call on line %u may return a value it captured or "
                 "was handed",
                 o != NULL ? (unsigned)o->line : 0u);
        return;
    case ORIGIN_YIELD: {
        /* Another module's line would read as this file's: name only. */
        uint32_t gl = 0;
        const char *g = decl_name(o, &gl);
        snprintf(buf, cap, "it %s a value '%.*s' yields%s", v, (int)gl, g,
                 o != NULL && o->mod_id == tc->cur_mod ? line : "");
        return;
    }
    case ORIGIN_KEY:
        snprintf(buf, cap, "it %s a Dict key or Set element%s", v, line);
        return;
    case ORIGIN_KEY_PAIR:
        snprintf(buf, cap, "it may %s a Dict key or Set element%s",
                 holds ? "hold" : "share", line);
        return;
    case ORIGIN_CAPTURE:
        if (is_origin) {
            snprintf(buf, cap, "'%.*s' is a match capture%s", nl, n, line);
        } else {
            snprintf(buf, cap, "it %s match capture '%.*s'%s", v, nl, n, line);
        }
        return;
    }
}

/* "declare `mut ys`" -- the `mut` at the origin, worded for its kind;
 * @p compact leaves a parameter's type out. */
static void
origin_fix(tc_t *tc, const velo_ast_node_t *o, bool compact, char *buf,
           size_t cap)
{
    int nl = o != NULL && o->text != NULL ? (int)o->text_len : 1;
    const char *n = o != NULL && o->text != NULL ? o->text : "?";
    switch (origin_kind(tc, o)) {
    case ORIGIN_SELF: {
        const velo_ast_node_t *m = tc->cur_immut_self_method;
        snprintf(buf, cap, "declare `def %.*s(mut self)`", (int)m->text_len,
                 m->text);
        return;
    }
    case ORIGIN_RO_DUNDER_PARAM:
        snprintf(buf, cap, "keep %sstate outside the dunder",
                 compact ? "" : "mutable ");
        return;
    case ORIGIN_PARAM: {
        /* The type from the parameter's OWN annotation: a lookup by name
         * could find a later binding that shadows it (`for yss in yss`). */
        if (!compact && o->a != NULL) {
            type_t pt = ty_from_annotation(tc, o->a);
            snprintf(buf, cap, "declare `mut %.*s: %s`", nl, n, tn(pt));
        } else {
            snprintf(buf, cap, "declare the parameter `mut %.*s`", nl, n);
        }
        return;
    }
    case ORIGIN_LAMBDA_PARAM:
        snprintf(buf, cap, "type the lambda `(mut T) -> R`");
        return;
    case ORIGIN_LOCAL:
        snprintf(buf, cap, "declare `mut %.*s`", nl, n);
        return;
    case ORIGIN_CALL:
        snprintf(buf, cap, "call a task that returns a fresh value");
        return;
    case ORIGIN_YIELD: {
        /* Another module's generator is not this program's to edit. */
        uint32_t gl = 0;
        const char *g = decl_name(o, &gl);
        if (o != NULL && o->mod_id == tc->cur_mod) {
            snprintf(buf, cap, "mutate it in '%.*s' before the yield", (int)gl,
                     g);
        } else {
            buf[0] = '\0';
        }
        return;
    }
    case ORIGIN_KEY:
    case ORIGIN_KEY_PAIR: /* a key never changes in place: only a copy does */
    case ORIGIN_CAPTURE:  /* a capture cannot be declared `mut` */
        buf[0] = '\0';
        return;
    }
}

/* @p o when the frozen origin is a binding declared outside the innermost
 * enclosing `parallel for`, else NULL. */
static const velo_ast_node_t *
pfor_outer_origin(tc_t *tc, const velo_ast_node_t *o)
{
    const sym_t *s = o != NULL && o->text != NULL
                         ? sym_find(tc, o->text, o->text_len)
                         : NULL;
    for (int i = tc->n_loops - 1; s != NULL && i >= 0; i--) {
        if (tc->loops[i].is_parallel) {
            return (int)(s - tc->syms) < tc->loops[i].boundary ? o : NULL;
        }
    }
    return NULL;
}

/* Report "<head>: <origin clause>; <fix>, or <tail>" naming @p origin, at
 * @p at; a NULL @p tail (copy_offer: the value has no copy) offers the fix
 * alone. Composed whole and MEASURED against the diagnostic cap
 * (VELO_LANG_EVAL_ERROR_MAX): an over-long one drops the line and the
 * parameter's type first, then (when the subject is the origin, which the
 * head already names) the repeated name, so the advice (the part a reader
 * acts on) is not what the cap truncates away. */
static void
fail_frozen_holds(tc_t *tc, const velo_ast_node_t *at, const char *head,
                  const velo_ast_node_t *origin, bool is_origin, bool holds,
                  const char *tail)
{
    char msg[512];
    const velo_ast_node_t *outer = pfor_outer_origin(tc, origin);
    if (outer != NULL) {
        /* A `parallel for` freezes every outer binding holding a List, Dict or
         * Set: the loop's rule comes first and the caller's advice (`tail`)
         * still ends the message, so the cap cuts the clause before it. */
        for (int compact = 0; compact < 2; compact++) {
            char where[96];
            snprintf(where, sizeof where, "; '%.*s' is declared outside it",
                     (int)outer->text_len, outer->text);
            snprintf(msg, sizeof msg,
                     "%s: in a parallel for you can only mutate what you "
                     "create inside the loop%s; %s",
                     head, compact == 0 ? where : "",
                     tail != NULL ? tail : "create it inside the loop");
            if (strlen(msg) < VELO_LANG_EVAL_ERROR_MAX) {
                break;
            }
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s", msg);
        return;
    }
    for (int compact = 0; compact < 3; compact++) {
        char clause[160];
        char fix[160];
        if (compact == 2 && is_origin) {
            /* The subject IS the origin and the head already names it. */
            snprintf(clause, sizeof clause, "it is immutable");
            snprintf(fix, sizeof fix, "declare it `mut`");
        } else {
            origin_clause(tc, origin, is_origin, holds, compact != 0, clause,
                          sizeof clause);
            origin_fix(tc, origin, compact != 0, fix, sizeof fix);
        }
        if (tail == NULL) {
            snprintf(msg, sizeof msg, "%s: %s%s%s (a @%s value has no copy)",
                     head, clause, fix[0] == '\0' ? "" : "; ", fix,
                     VELO_LANG_META_NOCOPY);
        } else if (fix[0] == '\0') {
            snprintf(msg, sizeof msg, "%s: %s; %s", head, clause, tail);
        } else {
            snprintf(msg, sizeof msg, "%s: %s; %s, or %s", head, clause, fix,
                     tail);
        }
        if (strlen(msg) < VELO_LANG_EVAL_ERROR_MAX) {
            break;
        }
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s", msg);
}

/* The copy a diagnostic may offer for a value of @p t: @p copy, or NULL when
 * @p t (an optional's value) is a struct, sum or protocol value that is or
 * holds a `@nocopy` struct, which has none (a List of them still copies). */
static const char *
copy_offer(tc_t *tc, type_t t, const char *copy)
{
    if (t.kind == TY_OPTIONAL && t.elem != NULL) {
        t = *t.elem;
    }
    if (t.kind != TY_STRUCT && t.kind != TY_SUM && t.kind != TY_PROTOCOL) {
        return copy;
    }
    type_t hit;
    bool open = false;
    /* A walk that gave up (TY_ANY) proved no mark: keep the offer. */
    return tc_type_reaches_nocopy(tc, t, &hit, &open) && hit.kind != TY_ANY
               ? NULL
               : copy;
}

/* The copy a store's refusal offers for a value of @p vt (copy_offer). */
static const char *
store_offer(tc_t *tc, type_t vt)
{
    return copy_offer(tc, vt,
                      type_has_mutable_member(tc, vt) ? "store a `.deepcopy()`"
                                                      : "store a `.copy()`");
}

/* fail_frozen_holds for a value that IS (shares) the frozen one. */
static void
fail_frozen(tc_t *tc, const velo_ast_node_t *at, const char *head,
            const velo_ast_node_t *origin, bool is_origin, const char *tail)
{
    fail_frozen_holds(tc, at, head, origin, is_origin, false, tail);
}

/* @p e (of type @p ty) frozen itself (@p *holds false), or holding a frozen
 * member (@p *holds true). */
static tc_frozen_t
deep_frozen(tc_t *tc, const velo_ast_node_t *e, type_t ty, bool *holds)
{
    tc_frozen_t f = expr_frozen(tc, e, 0);
    *holds = f.holds;
    const velo_ast_node_t *o = NULL;
    if (!f.frozen && interior_typed(tc, e, ty, &o)) {
        *holds = true;
        f.frozen = true;
        f.origin = o;
    }
    return f;
}

/* "'ys'" for a name, else @p fallback. */
static void
value_desc(const velo_ast_node_t *v, const char *fallback, char *buf,
           size_t cap)
{
    if (v != NULL && v->kind == VELO_AST_IDENT) {
        snprintf(buf, cap, "'%.*s'", (int)v->text_len, v->text);
    } else {
        snprintf(buf, cap, "%s", fallback);
    }
}

/* Is the frozen value @p v the origin binding itself (`'ys' is ...`)? */
static bool
names_origin(const velo_ast_node_t *v, const velo_ast_node_t *origin)
{
    return v != NULL && v->kind == VELO_AST_IDENT && origin != NULL &&
           origin->text != NULL && origin->text_len == v->text_len &&
           memcmp(origin->text, v->text, v->text_len) == 0;
}

/* @ref tc_check_frozen_mutation (typecheck_internal.h). */
void
tc_check_frozen_mutation(tc_t *tc, const sym_t *s, const velo_ast_node_t *base,
                         int depth, const velo_ast_node_t *at,
                         const velo_ast_node_t *via)
{
    if (s == NULL || tc->failed || tc_sym_is_ro_dunder_self(tc, s)) {
        return;
    }
    if (!s->flow.frozen) {
        /* D4's residue: a `mut self` call whose method mutates below
         * `self`, on a binding holding a frozen member. */
        if (s->flow.interior_frozen && depth == 0 && via != NULL &&
            tc_method_mut_below(tc, via)) {
            char head[160];
            snprintf(head, sizeof head,
                     "cannot call '%.*s' on '%.*s': it mutates below `self`",
                     (int)via->text_len, via->text, (int)base->text_len,
                     base->text);
            fail_frozen_holds(
                tc, at, head, s->flow.interior_origin, false, true,
                copy_offer(tc, s->flow.ty, "hold a `.deepcopy()` of it"));
            return;
        }
        /* D5: a member of an interior-frozen binding is frozen (a `mut
         * self` call on the binding itself is not judged by what its body
         * reaches below `self`: design 1.4, D4). */
        if (s->flow.interior_frozen && depth >= 1) {
            char head[160];
            if (via != NULL) {
                snprintf(head, sizeof head,
                         "cannot call `mut self` method '%.*s' on a member of "
                         "'%.*s'",
                         (int)via->text_len, via->text, (int)base->text_len,
                         base->text);
            } else {
                snprintf(head, sizeof head, "cannot mutate a member of '%.*s'",
                         (int)base->text_len, base->text);
            }
            fail_frozen_holds(
                tc, at, head, s->flow.interior_origin, false, true,
                copy_offer(tc, s->flow.ty, "hold a `.deepcopy()` of it"));
        }
        return;
    }
    char head[128];
    if (via != NULL) {
        snprintf(
            head, sizeof head, "cannot call `mut self` method '%.*s' on '%.*s'",
            (int)via->text_len, via->text, (int)base->text_len, base->text);
    } else {
        snprintf(head, sizeof head, "cannot mutate '%.*s'", (int)base->text_len,
                 base->text);
    }
    fail_frozen(
        tc, at, head, s->flow.frozen_origin, false,
        copy_offer(tc, s->flow.ty,
                   depth >= 1 ? "bind a `.deepcopy()`" : "bind a `.copy()`"));
}

/* @ref tc_check_frozen_object (typecheck_internal.h). */
void
tc_check_frozen_object(tc_t *tc, const velo_ast_node_t *obj,
                       const velo_ast_node_t *at, const velo_ast_node_t *via)
{
    if (tc->failed || obj == NULL) {
        return;
    }
    tc_frozen_t f = expr_frozen(tc, obj, 0);
    if (!f.frozen) {
        return;
    }
    char head[128];
    if (via != NULL) {
        snprintf(head, sizeof head, "cannot call `mut self` method '%.*s' here",
                 (int)via->text_len, via->text);
    } else {
        snprintf(head, sizeof head, "cannot mutate this value");
    }
    fail_frozen(tc, at, head, f.origin, false,
                obj->rtype != NULL
                    ? copy_offer(tc, type_from_rtype(tc, obj->rtype),
                                 "mutate a `.copy()`")
                    : "mutate a `.copy()`");
}

static bool is_slice_helper(const char *callee, uint32_t clen);

/* @ref tc_check_mut_arg (typecheck_internal.h). */
void
tc_check_mut_arg(tc_t *tc, const velo_ast_node_t *arg, type_t pt,
                 const char *pname, uint32_t plen, const char *callee,
                 uint32_t clen, size_t argno)
{
    if (tc->failed || arg == NULL || !tc_type_freezable(pt) ||
        is_slice_helper(callee, clen)) {
        return;
    }
    const velo_ast_node_t *root = chain_root(arg);
    const sym_t *rs =
        root != NULL ? sym_find(tc, root->text, root->text_len) : NULL;
    if (reject_parallel_outer_write(tc, rs, arg, root != NULL ? root->text : "",
                                    root != NULL ? root->text_len : 0)) {
        return; /* the callee writes it from every iteration at once */
    }
    if (tc_sym_is_ro_dunder_self(tc, rs)) {
        return; /* tc_check_dunder_readonly names this shape */
    }
    /* The callee may mutate the argument's object or anything below it:
     * below `self` through `self`, or through a local or a call result that
     * may name a member of it (`helper(r)` with `r = self.x`), so the reach
     * is asked at a depth below every one of those. */
    if (tc_sym_is_cur_self(tc, rs) ||
        (rs != NULL
             ? tc_sym_mutates_below_self(tc, rs, TC_FROZEN_MAX_DEPTH, NULL)
             : tc_expr_mutates_below_self(tc, arg, TC_FROZEN_MAX_DEPTH,
                                          NULL))) {
        tc_note_mut_below(tc);
    }
    /* A value holding a frozen member is refused too: the callee may
     * mutate below its parameter's own object. */
    bool holds = false;
    tc_frozen_t f = type_has_mutable_member(tc, pt)
                        ? deep_frozen(tc, arg, pt, &holds)
                        : expr_frozen(tc, arg, 0);
    if (!f.frozen) {
        return;
    }
    char what[64];
    char fallback[32];
    snprintf(fallback, sizeof fallback, "argument %zu", argno);
    value_desc(arg, fallback, what, sizeof what);
    char head[160];
    if (pname != NULL) {
        snprintf(head, sizeof head,
                 "cannot pass %s to `mut` parameter '%.*s' of '%.*s'", what,
                 (int)plen, pname, (int)clen, callee);
    } else {
        snprintf(head, sizeof head,
                 "cannot pass %s to a `mut` parameter of a function value",
                 what);
    }
    fail_frozen_holds(
        tc, arg, head, f.origin, !holds && names_origin(arg, f.origin), holds,
        copy_offer(tc, pt,
                   type_has_mutable_member(tc, pt) ? "pass a `.deepcopy()`"
                                                   : "pass a `.copy()`"));
}

/* One root binding a store's object reaches, at @p k below it. */
typedef struct {
    tc_t *tc;
    const velo_ast_node_t *val;
    type_t vt;
    const velo_ast_node_t *at;
    tc_frozen_t f; /* the stored value's answer */
    bool holds;    /* ... through a member of it */
} store_ctx_t;

/* DEC-802-9 (b): a store of a frozen value into an object another binding
 * may reach is refused (the D6 mark lands on this root only); otherwise D6
 * marks this root interior-frozen. */
static void
store_root(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    (void)d;
    store_ctx_t *c = ctx;
    if (!tc->failed && s->name == NULL) {
        /* A call's stand-in for an object it returns from outside its
         * callee (a capture as of the lambda's creation): no binding names
         * it any more, and another may share it. */
        char what[64];
        value_desc(c->val, "a value", what, sizeof what);
        char head[160];
        snprintf(head, sizeof head,
                 "cannot store %s into a value a call returns from outside "
                 "its callee",
                 what);
        fail_frozen_holds(tc, c->at, head, c->f.origin,
                          !c->holds && names_origin(c->val, c->f.origin),
                          c->holds, store_offer(tc, c->vt));
        return;
    }
    if (tc->failed || !s->flow.mutable || s->flow.borrowed) {
        return; /* an immutable root is refused by its mutation; D7 */
    }
    if (s->flow.shared || (k >= 1 && s->flow.members_shared)) {
        char what[64];
        value_desc(c->val, "a value", what, sizeof what);
        char head[160];
        snprintf(head, sizeof head,
                 k >= 1 ? "cannot store %s below '%.*s', whose members "
                          "another binding may share"
                        : "cannot store %s into '%.*s', whose object "
                          "another binding shares",
                 what, (int)s->len, s->name);
        fail_frozen_holds(tc, c->at, head, c->f.origin,
                          !c->holds && names_origin(c->val, c->f.origin),
                          c->holds, store_offer(tc, c->vt));
        return;
    }
    sym_set_interior_frozen(s, c->f.origin);
}

/* D7, DEC-802-9 and D6 for a store of @p val into @p obj, or (@p lt not
 * NULL) of each element of the List or Set @p val of type @p *lt (`extend`,
 * a Set update). */
static void
store_doors(tc_t *tc, const velo_ast_node_t *obj, const velo_ast_node_t *val,
            type_t vt, const type_t *lt, const velo_ast_node_t *at)
{
    /* @c vt names the fix-it's copy: for `extend`, of the whole List. */
    store_ctx_t c = {
        .tc = tc, .val = val, .vt = lt != NULL ? *lt : vt, .at = at};
    if (lt != NULL) {
        /* @p val frozen itself (its elements are too), or an element frozen
         * or holding a frozen member: then @p val holds it. */
        const velo_ast_node_t *o = NULL;
        c.f = expr_frozen(tc, val, 0);
        c.holds = c.f.holds;
        if (!c.f.frozen) {
            c.f = expr_frozen(tc, val, 1);
            c.holds = true;
        }
        if (!c.f.frozen && interior_typed(tc, val, *lt, &o)) {
            c.f.frozen = true;
            c.f.origin = o;
        }
    } else {
        c.f = type_has_mutable_member(tc, vt)
                  ? deep_frozen(tc, val, vt, &c.holds)
                  : expr_frozen(tc, val, 0);
        if (c.f.frozen && is_minted_mark(c.f.origin)) {
            /* A destructuring member (`xs[0], b = make()`) is fresh, as for
             * a `mut` target (bind_frozen), unless it is a view of a
             * literal's member (`xs[0], b = (zs, 1)`: zs's answer) or holds
             * a frozen one (`xs[0], b = ([zs], 1)`). */
            tc_frozen_t v;
            const velo_ast_node_t *o = NULL;
            if (mixed_member(tc, val, c.f, &v)) {
                c.f = v;
                c.holds = false;
            } else {
                c.f = frozen_none();
                if (type_has_mutable_member(tc, vt) &&
                    interior_typed(tc, val, vt, &o)) {
                    c.f.frozen = true;
                    c.f.origin = o;
                    c.holds = true;
                }
            }
        }
    }
    if (!c.f.frozen) {
        return;
    }
    if (expr_frozen(tc, obj, 0).borrowed) {
        /* D7: the caller's object cannot carry the fact. */
        const velo_ast_node_t *root = chain_root(obj);
        char what[64];
        value_desc(val, "a value", what, sizeof what);
        char head[160];
        snprintf(head, sizeof head, "cannot store %s into the caller's '%.*s'",
                 what, root != NULL ? (int)root->text_len : 1,
                 root != NULL ? root->text : "?");
        fail_frozen_holds(tc, at, head, c.f.origin,
                          !c.holds && names_origin(val, c.f.origin), c.holds,
                          store_offer(tc, c.vt));
        return;
    }
    /* D6: every root the object is reached from. */
    share_walk(tc, obj, 0, 0, store_root, &c);
}

/* What store_reach_root ORs in (the stored value's reach) and whether a
 * reached binding may share its object with another one. */
typedef struct {
    tc_reach_t v;
    bool aliased;
} store_reach_ctx_t;

static void
reach_add_below(sym_t *s, tc_reach_t v)
{
    s->flow.reach.below_exact |= v.own_exact | v.below_exact;
    s->flow.reach.below_deep |= v.own_deep | v.below_deep;
}

/* share_walk's visitor for a store: the stored value sits below the
 * reached binding's own object. */
static void
store_reach_root(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    (void)tc;
    (void)k;
    (void)d;
    store_reach_ctx_t *c = ctx;
    reach_add_below(s, c->v);
    c->aliased = c->aliased || s->name == NULL || s->flow.shared ||
                 s->flow.members_shared;
}

/* @p lt: as store_doors; the stored values are then @p val's members, one
 * level into its chain. */
static void
store_frozen(tc_t *tc, const velo_ast_node_t *obj, const velo_ast_node_t *val,
             type_t vt, const type_t *lt, const velo_ast_node_t *at, bool doors)
{
    int k = lt != NULL ? 1 : 0;
    if (tc->failed || obj == NULL || val == NULL || !tc_type_freezable(vt)) {
        return;
    }
    /* A stored value that reaches a binding makes that binding's object
     * reachable from below the store's roots too, frozen or not
     * (DEC-802-9): the value's roots are marked now, the store's after its
     * doors (which read the marks as they were). */
    bool reached = false;
    share_walk(tc, val, 1, k, share_root, &reached);
    if (doors) {
        store_doors(tc, obj, val, vt, lt, at);
    }
    if (reached) {
        share_walk(tc, obj, 0, 1, share_root, NULL);
    }
    if (!tc->failed) {
        /* DEC-802-4 (b): the stored value's roots are now reached from
         * below the store's. */
        store_reach_ctx_t c = {.v = reach_of(tc, val, 0, k)};
        if (!reach_empty(c.v)) {
            share_walk(tc, obj, 0, 0, store_reach_root, &c);
        }
        /* The stored-into object may be another binding's too (`mut a =
         * box`, `mut row = box[0]`): every binding that shares an object
         * with another one may now reach the stored value. */
        for (int i = 0; c.aliased && i < tc->nsyms; i++) {
            sym_t *s = &tc->syms[i];
            if (s->flow.shared || s->flow.members_shared) {
                reach_add_below(s, c.v);
            }
        }
    }
}

/* Is @p text (a task's name or a clone's source name) the prelude helper
 * @p name, bare or as `name[...]`? */
static bool
names_helper(const char *text, size_t len, const char *name)
{
    size_t n = strlen(name);
    return len >= n && memcmp(text, name, n) == 0 &&
           (len == n || text[n] == '[');
}

/* Is the body being checked the prelude's `_set_slice` (or a clone of it)?
 * Its element stores stand for the user's `xs[a:b] = ys`, whose own site
 * already asked the doors of the real operands (check_slice_assign); inside
 * the helper they would see only `mut xs` and an immutable `ys`. */
static bool
in_set_slice_helper(const tc_t *tc)
{
    const velo_ast_node_t *b = tc->cur_body;
    uint16_t pmod = 0;
    if (b == NULL || !tc_prelude_mod(tc, &pmod) || b->mod_id != pmod) {
        return false;
    }
    const char *s =
        b->mono_clone && b->src_name != NULL ? b->src_name : b->text;
    size_t len =
        b->mono_clone && b->src_name != NULL ? b->src_name_len : b->text_len;
    return names_helper(s, len, "_set_slice");
}

/* Is @p callee one of the slice helpers a checker rewrite calls for
 * `xs[a:b] = ys`, `del xs[i]` and `del xs[a:b]`? They mutate the list object
 * itself (the depth `pop` and `extend` are judged at), and the user's own
 * statement already ran check_mutation_root there. */
static bool
is_slice_helper(const char *callee, uint32_t clen)
{
    static const char *const names[] = {"_set_slice", "_del_slice",
                                        "_del_index"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        size_t n = strlen(names[i]);
        for (size_t k = 0; callee != NULL && k + n <= clen; k++) {
            if (memcmp(callee + k, names[i], n) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* @ref tc_check_store_frozen (typecheck_internal.h). */
void
tc_check_store_frozen(tc_t *tc, const velo_ast_node_t *obj,
                      const velo_ast_node_t *val, type_t vt, const type_t *lt,
                      const velo_ast_node_t *at)
{
    if (in_set_slice_helper(tc)) {
        return;
    }
    store_frozen(tc, obj, val, vt, lt, at, true);
}

/* ---- DEC-1405 (b): a Dict key / Set element is frozen or fresh ---------- */

/* The key type and the first binding a key insertion may share that is
 * not frozen. */
typedef struct {
    type_t kt;
    const sym_t *hit;
} key_ctx_t;

/* Is @p s frozen by an owner of this task: an immutable local's own value,
 * a pure key read-out, a generator's yield? Not through a parameter (`self`
 * and a lambda's included: the caller may hold the object in a `mut`
 * binding), nor a pair read-out (it may be a Dict's value), nor a call's
 * result from outside its callee. */
static bool
key_owner_frozen(const tc_t *tc, const sym_t *s)
{
    const velo_ast_node_t *o = s->flow.frozen_origin;
    tc_key_kind_t kind = TC_KEY_PURE;
    if (!s->flow.frozen || s->flow.borrowed || s->flow.key_changeable ||
        o == NULL || o->kind == VELO_AST_PARAM) {
        return false;
    }
    if (tc_key_origin(tc, o, &kind)) {
        return kind != TC_KEY_PAIR_VALUE;
    }
    return o->kind != VELO_AST_CALL;
}

/* share_walk_keys' visitor: a binding the inserted key (its own object or a
 * member) may share. A frozen one cannot change the key, nor can one whose
 * type neither is, holds nor is held by the key's (a value beside the key
 * in a pair, a scalar). */
static void
key_root(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    (void)d;
    key_ctx_t *c = ctx;
    type_t t = s->flow.ty;
    if (c->hit != NULL || s->name == NULL || key_owner_frozen(tc, s)) {
        return;
    }
    /* At its own object (@p k 0) the binding may be the key, hold one or be
     * held by one; below it (`k.copy()` shares k's members) it may hold a
     * key, or share a mutable member with one. */
    bool may_change = k == 0 ? may_alias(t, c->kt) ||
                                   type_can_hold(tc, t, c->kt) ||
                                   type_can_hold(tc, c->kt, t)
                             : type_can_hold(tc, t, c->kt) ||
                                   (type_has_mutable_member(tc, t) &&
                                    type_has_mutable_member(tc, c->kt));
    if (may_change) {
        c->hit = s;
    }
}

/* Does the value at depth @p k into @p e (of type @p ty) share an object a
 * binding not frozen by this task can change (the `key_changeable` flow
 * fact a binding site records)? */
bool
key_changeable(tc_t *tc, const velo_ast_node_t *e, int k, type_t ty)
{
    if (e == NULL || !tc_type_freezable(ty)) {
        return false;
    }
    key_ctx_t c = {.kt = ty};
    share_walk_keys(tc, e, k, key_root, &c);
    return c.hit != NULL;
}

/* @ref tc_none_key_refused (typecheck_frozen.h). */
bool
tc_none_key_refused(tc_t *tc, const velo_ast_node_t *key, const type_t *kt,
                    bool set_elem, const velo_ast_node_t *at)
{
    if (tc->failed || key == NULL || key->kind != VELO_AST_NONE || kt == NULL ||
        kt->kind != TY_STRUCT) {
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "None cannot be a %s of type %s: a None struct has no __hash__",
            set_elem ? "Set element" : "Dict key", tn(*kt));
    return true;
}

/* @ref tc_check_key_insert (typecheck_frozen.h). */
void
tc_check_key_insert(tc_t *tc, const velo_ast_node_t *key, type_t kt, int k,
                    bool set_elem, const velo_ast_node_t *at)
{
    if (k == 0 && tc_none_key_refused(tc, key, &kt, set_elem, at)) {
        return;
    }
    if (tc->failed || tc->quiet || key == NULL || !tc_type_freezable(kt)) {
        return;
    }
    key_ctx_t c = {.kt = kt};
    share_walk_keys(tc, key, k, key_root, &c);
    const sym_t *s = c.hit;
    if (s == NULL) {
        return;
    }
    char what[64];
    value_desc(key, k >= 1 ? "an element" : "this value", what, sizeof what);
    if (k >= 1 && key->kind == VELO_AST_IDENT) {
        snprintf(what, sizeof what, "an element of '%.*s'", (int)key->text_len,
                 key->text);
    }
    const char *copy =
        type_has_mutable_member(tc, kt) ? "`.deepcopy()`" : "`.copy()`";
    const char *kind = set_elem ? "Set element" : "Dict key";
    bool owned = s->flow.mutable && !s->flow.borrowed;
    tc_key_kind_t pk = TC_KEY_PURE;
    bool pair_value = s->flow.frozen && s->flow.frozen_origin != NULL &&
                      tc_key_origin(tc, s->flow.frozen_origin, &pk) &&
                      pk == TC_KEY_PAIR_VALUE;
    const velo_ast_node_t *fo = s->flow.frozen_origin;
    const char *why =
        owned || s->flow.mutable ? "is `mut`"
        : pair_value             ? "may share a Dict value"
        : s->flow.frozen &&
                (fo == NULL || fo->kind == VELO_AST_PARAM || s->flow.borrowed)
            ? "is the caller's object"
        : s->flow.frozen && fo->kind == VELO_AST_CALL
            ? "may be shared outside this task"
        : s->flow.key_changeable
            ? "may share a value a `mut` binding can change"
            : "views a `mut` value";
    /* The subject's own name is said once: the advice must fit the cap. */
    bool self = key->kind == VELO_AST_IDENT && k == 0 &&
                key->text_len == s->len &&
                memcmp(key->text, s->name, s->len) == 0;
    char who[48];
    if (self || pair_value) {
        /* a pair's hit is the destructured tuple: the inserted value is it */
        snprintf(who, sizeof who, "it");
    } else {
        snprintf(who, sizeof who, "'%.*s'", (int)s->len, s->name);
    }
    char tail[64] = "";
    if (owned) {
        snprintf(tail, sizeof tail, ", or declare '%.*s' without `mut`",
                 (int)s->len, s->name);
    }
    if (copy_offer(tc, kt, copy) == NULL) {
        /* No copy to insert: the `mut` fix, when there is one, stands alone. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "cannot insert %s as a %s: %s %s%s%.*s%s (a @%s value has no "
                "copy)",
                what, kind, who, why, owned ? "; declare '" : "",
                owned ? (int)s->len : 0, owned ? s->name : "",
                owned ? "' without `mut`" : "", VELO_LANG_META_NOCOPY);
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "cannot insert %s as a %s: %s %s; insert a %s%s", what, kind, who,
            why, copy, tail);
}

/* @ref tc_check_key_store (typecheck_frozen.h). */
void
tc_check_key_store(tc_t *tc, const velo_ast_node_t *obj,
                   const velo_ast_node_t *val, type_t vt, const type_t *lt,
                   const velo_ast_node_t *at)
{
    tc_check_key_insert(tc, val, vt, lt != NULL ? 1 : 0, true, at);
    store_frozen(tc, obj, val, vt, lt, at, false);
}

/* @ref tc_note_captures (typecheck_internal.h). Every bare name below the
 * lambda's own scope counts (a nested binder that shadows one only costs a
 * mark). */
typedef struct {
    tc_t *tc;
    int outer;
} note_captures_q_t;

static velo_ast_visit_t
note_captures_visit(const velo_ast_node_t *n, void *ctx)
{
    const note_captures_q_t *q = ctx;
    if (n->kind == VELO_AST_IDENT) {
        sym_t *s = sym_find(q->tc, n->text, n->text_len);
        if (s != NULL && (int)(s - q->tc->syms) < q->outer) {
            s->flow.shared = true;
        }
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
tc_note_captures(tc_t *tc, const velo_ast_node_t *body, int outer)
{
    note_captures_q_t q = {tc, outer};
    (void)velo_ast_visit(body, note_captures_visit, &q);
}

/* ---- cross-call aliasing: a callee may alias its `mut` arguments -------- */

/* One argument of a call frame (tc_call_alias_begin). */
typedef struct tc_alias_pos {
    const velo_ast_node_t *arg;
    type_t ty;
    bool mut;  /* bound to a `mut` position */
    bool sink; /* type_is_sink */
} tc_alias_pos_t;

/* How deep the member walks below follow a type: past it, the answer is
 * "may alias" (the conservative one). */
#define ALIAS_MAX_DEPTH 8

/* How many member types one question visits (its nested walks share the
 * count): past it, the answer is "may alias". */
#define ALIAS_MAX_STEPS 1024

/* The struct instances a member walk is inside (a recursive type is walked
 * once per path; another instance of a generic struct is walked again). */
typedef struct alias_seen {
    type_t ty;
    const struct alias_seen *up;
} alias_seen_t;

/* Called for each member type of a walk; true stops it (the answer). */
typedef bool (*member_fn_t)(tc_t *tc, type_t m, void *ctx);

/* One member walk: the visitor, its context and the shared step count. */
typedef struct {
    member_fn_t fn;
    void *ctx;
    int *steps;
} alias_walk_t;

static bool each_member(tc_t *tc, type_t t, const alias_seen_t *seen, int depth,
                        alias_walk_t *w);

/* @p m, then its members. */
static bool
visit_member(tc_t *tc, const type_t *m, const alias_seen_t *seen, int depth,
             alias_walk_t *w)
{
    if (++*w->steps > ALIAS_MAX_STEPS) {
        return true;
    }
    type_t mt = deref_or_any(m);
    return w->fn(tc, mt, w->ctx) || each_member(tc, mt, seen, depth + 1, w);
}

/* A struct field's type as the member walks resolved it, kept for one check
 * (tc_t.field_memos). A walk revisits the same fields for every call, key
 * and frozen-member question, and each resolution allocates. */
struct tc_field_memo {
    const velo_ast_node_t *sdecl; /* the struct the walk read it from */
    /* The field annotation's rtype right after the resolution: a row is
     * reused only while the annotation still carries it. */
    const velo_lang_type_t *stamp;
    /* Resolved under tc->quiet, where a bad annotation is not reported: a
     * reporting check resolves it again rather than reuse it. */
    bool quiet;
    type_t type;
};

/* @ref tc_field_memo_free (typecheck_frozen.h). */
void
tc_field_memo_free(tc_t *tc)
{
    free(tc->field_memos);
    tc->field_memos = NULL;
    tc->nfield_memos = 0;
    tc->field_memos_cap = 0;
    tc_ptrmap_free(&tc->field_memo_by_node);
}

/* Remember @p ft as field @p f's walk type; out of memory only costs the
 * next walk a resolution. */
static void
field_memo_put(tc_t *tc, int row, const velo_ast_node_t *sd,
               const velo_ast_node_t *f, type_t ft)
{
    if (row < 0) {
        if (tc->nfield_memos == tc->field_memos_cap) {
            int cap = tc->field_memos_cap == 0 ? 32 : tc->field_memos_cap * 2;
            struct tc_field_memo *g =
                realloc(tc->field_memos, (size_t)cap * sizeof *g);
            if (g == NULL) {
                return;
            }
            tc->field_memos = g;
            tc->field_memos_cap = cap;
        }
        if (!tc_ptrmap_put(&tc->field_memo_by_node, f, tc->nfield_memos)) {
            return;
        }
        row = tc->nfield_memos++;
    }
    tc->field_memos[row] = (struct tc_field_memo){
        .sdecl = sd,
        .stamp = f->a != NULL ? f->a->rtype : NULL,
        .quiet = tc->quiet,
        .type = ft,
    };
}

/* Field @p f of struct @p sd as a member walk reads it, under the scope
 * each_field sets (the struct's module and type parameters, no task's
 * dimension variables: shape_extent is the one reader of dimvar_scope, which
 * is set only while a signature is built). So the answer depends on the
 * field alone, and one check resolves it once. A row is reused only while the
 * annotation still carries the rtype stamped when it was made: a resolution of
 * the same annotation elsewhere since then is redone here, so the last stamp is
 * the one it would have been. */
static type_t
walk_field_type(tc_t *tc, const velo_ast_node_t *sd, const velo_ast_node_t *f)
{
    int row = tc_ptrmap_get(&tc->field_memo_by_node, f);
    if (row >= 0) {
        const struct tc_field_memo *m = &tc->field_memos[row];
        if (m->sdecl == sd && (!m->quiet || tc->quiet) &&
            (f->a == NULL || f->a->rtype == m->stamp)) {
            return m->type;
        }
    }
    type_t ft = tc_field_type(tc, f);
    if (!tc->failed) {
        field_memo_put(tc, row, sd, f, ft);
    }
    return ft;
}

/* Each field of struct @p t (at its instance), and their members. */
static bool
each_field(tc_t *tc, type_t t, const alias_seen_t *seen, int depth,
           alias_walk_t *w)
{
    const velo_ast_node_t *sd = t.sdecl;
    for (const alias_seen_t *s = seen; s != NULL; s = s->up) {
        if (s->ty.sdecl == sd &&
            (sd->c == NULL || inst_type_same(&s->ty, &t))) {
            return false; /* this instance is walked on this path already */
        }
    }
    const alias_seen_t here = {.ty = t, .up = seen};
    tvar_binding_t *b = NULL;
    int nb = 0;
    if (sd->c != NULL) {
        b = tc_bindings_push(tc);
        if (b == NULL) {
            return true; /* pool exhausted: the conservative answer */
        }
        nb = struct_instance_bindings(&t, b);
    }
    bool r = false;
    for (size_t i = 0; i < sd->items.count && !r; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        if (f == NULL || f->kind != VELO_AST_FIELD) {
            continue;
        }
        uint16_t saved = tc->cur_mod;
        const velo_ast_node_t *saved_scope = tc->tparam_scope;
        const velo_ast_node_t *saved_dims = tc->dimvar_scope;
        tc->cur_mod = sd->mod_id;
        tc->tparam_scope = sd->c;
        tc->dimvar_scope = NULL;
        type_t ft = walk_field_type(tc, sd, f);
        if (b != NULL) {
            ft = subst(tc, ft, b, nb);
        }
        tc->dimvar_scope = saved_dims;
        tc->tparam_scope = saved_scope;
        tc->cur_mod = saved;
        r = visit_member(tc, &ft, &here, depth, w);
    }
    if (b != NULL) {
        tc_bindings_pop(tc);
    }
    return r;
}

/* Visit every type a value of @p t holds at depth >= 1 (an element, a key,
 * a field, a sum's variant struct, a future's result), depth first; true
 * when the visitor stopped the walk (or the walk gave up: the conservative
 * answer). A function value's captures are not walked: may_alias and
 * sink_here answer for it. */
static bool
each_member(tc_t *tc, type_t t, const alias_seen_t *seen, int depth,
            alias_walk_t *w)
{
    if (depth > ALIAS_MAX_DEPTH) {
        return true;
    }
    switch (t.kind) {
    case TY_LIST:
    case TY_SET:
    case TY_FUTURE:
        return visit_member(tc, t.elem, seen, depth, w);
    case TY_DICT:
        return visit_member(tc, t.key, seen, depth, w) ||
               visit_member(tc, t.elem, seen, depth, w);
    case TY_ERRUNION:
        return t.elem != NULL && visit_member(tc, t.elem, seen, depth, w);
    case TY_TUPLE:
        if (t.elems != NULL) {
            for (uint32_t i = 0; i < t.nelems; i++) {
                if (visit_member(tc, t.elems[i], seen, depth, w)) {
                    return true;
                }
            }
            return false;
        }
        return t.elem != NULL && visit_member(tc, t.elem, seen, depth, w);
    case TY_STRUCT:
        return t.sdecl != NULL && t.sdecl->kind == VELO_AST_STRUCT_DECL &&
               each_field(tc, t, seen, depth, w);
    case TY_SUM:
        /* A variant is a struct (its fields are the sum's members): the one
         * the variant resolved to in the sum's own module (the pass-0 stamp,
         * or the resolution a sum minted later carries). An unresolved
         * variant answers "may hold one", the conservative side. */
        for (size_t i = 0; t.sdecl != NULL && i < t.sdecl->items.count; i++) {
            const velo_ast_node_t *v = t.sdecl->items.items[i];
            const velo_ast_node_t *sd = v == NULL ? NULL
                                        : v->named_decl != NULL
                                            ? v->named_decl
                                            : v->resolved_decl;
            if (sd == NULL) {
                return true;
            }
            if (sd->kind == VELO_AST_STRUCT_DECL &&
                each_field(tc, struct_type(sd), seen, depth, w)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

/* A type whose objects are not known statically: a protocol (any
 * satisfier), a sum (any variant), a type variable, an untyped slot. */
static bool
alias_wild(type_t t)
{
    return t.kind == TY_PROTOCOL || t.kind == TY_SUM || t.kind == TY_VAR ||
           t.kind == TY_ANY;
}

/* May a member of type @p a of the holder be (or, a function value, capture)
 * the object of type @p b? */
bool
may_alias(type_t a, type_t b)
{
    bool b_obj = alias_wild(b) || tc_type_freezable(b);
    if (a.kind == TY_FUNC || alias_wild(a)) {
        return b_obj;
    }
    if (alias_wild(b)) {
        return tc_type_freezable(a);
    }
    return tc_type_freezable(a) && tc_type_freezable(b) &&
           (assignable(a, b) || assignable(b, a));
}

static bool sink_at(tc_t *tc, type_t t, int depth, int *steps);

/* member_fn_t: is the member @p m a function value (or, a protocol, any)? */
static bool
member_is_func(tc_t *tc, type_t m, void *ctx)
{
    (void)tc;
    (void)ctx;
    return m.kind == TY_FUNC || m.kind == TY_PROTOCOL;
}

/* Does a value of @p t reach a function value (one a callee may hand a
 * closure over its `mut` argument to)? */
bool
reaches_func(tc_t *tc, type_t t, int *steps)
{
    alias_walk_t w = {.fn = member_is_func, .steps = steps};
    return member_is_func(tc, t, NULL) || each_member(tc, t, NULL, 1, &w);
}

/* A sink's context for sink_at's member walk. */
typedef struct {
    int depth;
    int *steps;
} sink_ctx_t;

/* Is @p t itself a sink: a function value with a `mut` position, an opaque
 * one, one that takes a function value (a closure the callee makes over a
 * `mut` argument), one returning a sink, or a protocol one of whose slots
 * is such a signature or one of whose satisfiers reaches a sink (a `match`
 * recovers the satisfier, fields and all)? */
static bool
sink_here(tc_t *tc, type_t t, int depth, int *steps)
{
    if (depth > ALIAS_MAX_DEPTH) {
        return true;
    }
    if (t.kind == TY_FUNC) {
        const tc_sig_t *sig = t.sig;
        if (sig == NULL || sig->mut_params != 0) {
            return true;
        }
        for (int i = 0; i < sig->nparams; i++) {
            if (reaches_func(tc, sig->params[i], steps)) {
                return true;
            }
        }
        return sink_at(tc, sig->ret, depth + 1, steps);
    }
    if (t.kind != TY_PROTOCOL) {
        return false;
    }
    const velo_ast_node_t *pd = t.sdecl;
    if (pd == NULL || pd->kind != VELO_AST_PROTOCOL_DECL || pd->b == NULL) {
        return true;
    }
    bool r = false;
    uint16_t saved = tc->cur_mod;
    const velo_ast_node_t *saved_scope = tc->tparam_scope;
    tc->cur_mod = pd->mod_id;
    tc->tparam_scope = pd->c;
    for (size_t i = 0; i < pd->b->items.count && !r; i++) {
        const velo_ast_node_t *m = pd->b->items.items[i];
        for (size_t k = 1; m != NULL && k < m->items.count && !r; k++) {
            const velo_ast_node_t *p = m->items.items[k];
            r = p->flag ||
                reaches_func(tc, ty_from_annotation(tc, p->a), steps);
        }
        r = r || (m != NULL &&
                  sink_at(tc, method_ret_type(tc, m), depth + 1, steps));
    }
    tc->tparam_scope = saved_scope;
    tc->cur_mod = saved;
    const tc_satisfiers_t *sat = tc_protocol_satisfiers(tc, pd);
    for (int k = 0; k < (sat != NULL ? sat->n : tc->nstructs) && !r; k++) {
        const velo_ast_node_t *sd = tc->structs[sat != NULL ? sat->rows[k] : k];
        r = (sat != NULL || (sd != NULL && sd->kind == VELO_AST_STRUCT_DECL &&
                             struct_satisfies_protocol(sd, pd))) &&
            sink_at(tc, struct_type(sd), depth + 1, steps);
    }
    return r;
}

/* member_fn_t: sink_here for a member (@p ctx, a sink_ctx_t). */
static bool
member_is_sink(tc_t *tc, type_t m, void *ctx)
{
    const sink_ctx_t *c = ctx;
    return sink_here(tc, m, c->depth, c->steps);
}

/* Does a value of @p t reach a sink (sink_here)? */
static bool
sink_at(tc_t *tc, type_t t, int depth, int *steps)
{
    sink_ctx_t c = {.depth = depth, .steps = steps};
    alias_walk_t w = {.fn = member_is_sink, .ctx = &c, .steps = steps};
    return sink_here(tc, t, depth, steps) || each_member(tc, t, NULL, 1, &w);
}

/* Does a value of @p t reach a function value whose body may store a `mut`
 * argument into a capture? */
static bool
type_is_sink(tc_t *tc, type_t t)
{
    int steps = 0;
    return sink_at(tc, t, 0, &steps);
}

/* A holding question's context: the holder's member being asked about, or
 * the held type, and the shared step count. */
typedef struct {
    type_t ty;
    int *steps;
} holds_ctx_t;

/* member_fn_t: may the holder's member (@p ctx) be the held value's member
 * @p m? */
static bool
member_holds(tc_t *tc, type_t m, void *ctx)
{
    (void)tc;
    return may_alias(((const holds_ctx_t *)ctx)->ty, m);
}

/* member_fn_t: may the holder's member @p m be the held value's object or
 * one of its members (@p ctx, the held type)? */
static bool
member_holds_any(tc_t *tc, type_t m, void *ctx)
{
    const holds_ctx_t *c = ctx;
    holds_ctx_t inner = {.ty = m, .steps = c->steps};
    alias_walk_t w = {.fn = member_holds, .ctx = &inner, .steps = c->steps};
    return may_alias(m, c->ty) || each_member(tc, c->ty, NULL, 1, &w);
}

/* Can a value of type @p holder hold (below its own object) a value of type
 * @p held or a member of one? */
bool
type_can_hold(tc_t *tc, type_t holder, type_t held)
{
    if (holder.kind == TY_PROTOCOL || holder.kind == TY_VAR ||
        holder.kind == TY_ANY) {
        /* A satisfier's (an instance's) fields are not known here. */
        return alias_wild(held) || tc_type_freezable(held);
    }
    int steps = 0;
    holds_ctx_t c = {.ty = held, .steps = &steps};
    alias_walk_t w = {.fn = member_holds_any, .ctx = &c, .steps = &steps};
    return each_member(tc, holder, NULL, 1, &w);
}

/* Mark the roots @p arg reaches, at @p k below them. */
static void
alias_mark(tc_t *tc, const velo_ast_node_t *arg, int k)
{
    share_walk(tc, arg, 0, k, share_root, NULL);
}

/* @ref tc_call_alias_begin (typecheck_internal.h). */
size_t
tc_call_alias_begin(tc_t *tc)
{
    return tc->n_alias_pos;
}

/* @ref tc_call_alias_add (typecheck_internal.h). */
void
tc_call_alias_add(tc_t *tc, const velo_ast_node_t *arg, type_t ty, bool mut)
{
    if (tc->failed || arg == NULL) {
        return;
    }
    mut = mut && tc_type_freezable(ty);
    bool sink = type_is_sink(tc, ty);
    if (!mut && !sink) {
        return;
    }
    if (tc->n_alias_pos == tc->alias_pos_cap) {
        size_t cap = tc->alias_pos_cap == 0 ? 16 : tc->alias_pos_cap * 2;
        tc_alias_pos_t *grown = realloc(tc->alias_pos, cap * sizeof *grown);
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, arg, "out of memory");
            return;
        }
        tc->alias_pos = grown;
        tc->alias_pos_cap = cap;
    }
    tc->alias_pos[tc->n_alias_pos++] =
        (tc_alias_pos_t){.arg = arg, .ty = ty, .mut = mut, .sink = sink};
}

/* @ref tc_call_alias_end (typecheck_internal.h). */
void
tc_call_alias_end(tc_t *tc, size_t mark, bool through_value)
{
    size_t n = tc->n_alias_pos;
    tc->n_alias_pos = mark;
    if (tc->failed) {
        return;
    }
    bool sink = through_value;
    for (size_t i = mark; i < n && !sink; i++) {
        sink = tc->alias_pos[i].sink;
    }
    for (size_t i = mark; i < n; i++) {
        const tc_alias_pos_t *h = &tc->alias_pos[i];
        if (!h->mut) {
            continue;
        }
        if (sink) {
            alias_mark(tc, h->arg, 0);
        }
        /* The held argument's object is shared. The holder needs no mark of
         * its own: a frozen value reaches the held object through it only
         * at a member type the held type has too, so the pair also holds
         * the other way and that order marks the holder; a closure member
         * is never a store path (D7 refuses a store through a capture). */
        for (size_t j = mark; j < n; j++) {
            const tc_alias_pos_t *v = &tc->alias_pos[j];
            if (j != i && v->mut && type_can_hold(tc, h->ty, v->ty)) {
                alias_mark(tc, v->arg, 0);
            }
        }
    }
}

/* ---- a defer body against the state at the block's exits ---------------- */

/* The number of field/element hops from @p e down to its root name (an
 * Array's row range is the same object, no hop). */
static int
chain_hops(const velo_ast_node_t *e)
{
    int d = 0;
    while (tc_chain_link(e)) {
        d += e->kind != VELO_AST_SLICE;
        e = e->a;
    }
    return d;
}

/* One loop of a defer body being walked (@c outer: the enclosing one): the
 * joined states at the `break`s and `continue`s that target it. */
typedef struct defer_loop {
    sym_snap_t brk;
    sym_snap_t cont;
    bool have_brk;
    bool have_cont;
    const velo_ast_node_t *node; /* the FOR / WHILE, for its label */
    struct defer_loop *outer;
} defer_loop_t;

/* The defer-body walk. @c dead: the path jumped (`break` / `continue`), so
 * the rest of its block does not run on it. */
typedef struct {
    tc_t *tc;
    defer_loop_t *loop;
    bool dead;
} defer_walk_t;

/* Flag bit on a symbol's name length: set, the name matches no spelling. */
enum { DEFER_HIDDEN_LEN = 0x40000000 };

static void defer_walk(defer_walk_t *w, const velo_ast_node_t *n);

/* Join the current table into @p acc (@p *have: it holds a state). */
static void
defer_fold(tc_t *tc, sym_snap_t *acc, bool *have)
{
    if (*have) {
        (void)sym_merge(tc, acc, tc->nsyms);
        sym_snap_free(acc);
    }
    sym_snap(tc, acc);
    *have = true;
}

/* The join of a branch's arms in a defer body: each arm is walked from the
 * state before the branch (@c entry) and its end folded into @c acc, so a
 * store one arm makes is not seen by a sibling arm that cannot run after
 * it. An arm that jumps reaches its loop's edge instead (defer_loop_t). */
typedef struct {
    sym_snap_t entry;
    sym_snap_t acc;
    bool have;
} defer_join_t;

static void
defer_join_begin(defer_walk_t *w, defer_join_t *j)
{
    sym_snap(w->tc, &j->entry);
    j->acc = (sym_snap_t){0};
    j->have = false;
}

static void
defer_join_arm(defer_walk_t *w, defer_join_t *j, const velo_ast_node_t *arm)
{
    sym_restore(w->tc, &j->entry);
    w->dead = false;
    defer_walk(w, arm);
    if (!w->dead) {
        defer_fold(w->tc, &j->acc, &j->have);
    }
    w->dead = false;
}

/* Leave the join as the current table; @p may_skip: no arm need run, so the
 * entry state joins too. When every arm jumped, the path is dead. */
static void
defer_join_end(defer_walk_t *w, defer_join_t *j, bool may_skip)
{
    if (may_skip) {
        sym_restore(w->tc, &j->entry);
        defer_fold(w->tc, &j->acc, &j->have);
    }
    if (j->have) {
        sym_restore(w->tc, &j->acc);
    } else {
        sym_restore(w->tc, &j->entry);
        w->dead = true;
    }
    sym_snap_free(&j->acc);
    sym_snap_free(&j->entry);
}

/* Did a fact the walk writes (a rebind, D6, DEC-802-9, the reach) change
 * from @p snap? */
static bool
defer_state_moved(const tc_t *tc, const sym_snap_t *snap)
{
    for (int i = 0; i < tc->nsyms && i < snap->nsyms; i++) {
        const sym_flow_t *a = &tc->syms[i].flow;
        const sym_flow_t *b = &snap->syms[i].flow;
        if (a->frozen != b->frozen ||
            a->interior_frozen != b->interior_frozen ||
            a->shared != b->shared || a->members_shared != b->members_shared ||
            memcmp(&a->reach, &b->reach, sizeof a->reach) != 0) {
            return true;
        }
    }
    return false;
}

/* A loop in a defer body: a store one iteration makes is seen by the next,
 * so the body (and a `while` condition @p cond) is walked again from the
 * join of its entry, its end and its `continue`s until the state stops
 * growing; its exit joins its `break`s. */
static void
defer_walk_loop(defer_walk_t *w, const velo_ast_node_t *n,
                const velo_ast_node_t *cond, const velo_ast_node_t *body)
{
    tc_t *tc = w->tc;
    defer_loop_t loop = {.node = n, .outer = w->loop};
    w->loop = &loop;
    for (int pass = 0; pass < TC_LOOP_PASS_CAP && !tc->failed; pass++) {
        sym_snap_t head;
        sym_snap(tc, &head);
        defer_walk(w, cond);
        defer_walk(w, body);
        if (w->dead) {
            sym_restore(tc, &head);
            w->dead = false;
        }
        if (loop.have_cont) {
            (void)sym_merge(tc, &loop.cont, tc->nsyms);
        }
        (void)sym_merge(tc, &head, tc->nsyms);
        bool moved = defer_state_moved(tc, &head);
        sym_snap_free(&head);
        if (!moved) {
            break;
        }
    }
    if (loop.have_brk) {
        (void)sym_merge(tc, &loop.brk, tc->nsyms);
    }
    sym_snap_free(&loop.brk);
    sym_snap_free(&loop.cont);
    w->loop = loop.outer;
}

/* A `for` in a defer body: its loop variable(s) are bound for the body with
 * the facts the lexical check gives them (the iterable's frozen root,
 * for_var_frozen), so a store of the variable into a holder is judged like a
 * store of the iterable's element. The loop may run zero times, so the entry
 * state joins the exit (a variable that shadows a local keeps that local's
 * facts too), and the names the loop bound are popped. */
static void
defer_walk_for(defer_walk_t *w, const velo_ast_node_t *n)
{
    tc_t *tc = w->tc;
    sym_snap_t entry;
    sym_snap(tc, &entry);
    if (n->rtype != NULL) {
        type_t elem = type_from_rtype(tc, n->rtype);
        tc_frozen_t lf = for_var_frozen(tc, n, elem);
        const velo_ast_node_t *v =
            n->items.count > 0 && n->items.items[0]->rtype != NULL
                ? n->items.items[0]
                : NULL;
        type_t ve = v != NULL ? type_from_rtype(tc, v->rtype) : elem;
        tc_frozen_t lv = v != NULL ? for_pair_value_frozen(tc, n, ve) : lf;
        sym_define_at(tc, n, n->text, n->text_len, elem, false, false);
        for_var_set_frozen(tc, lf, n->text, n->text_len, elem);
        if (v != NULL) {
            sym_define_at(tc, v, v->text, v->text_len, ve, false, false);
            for_var_set_frozen(tc, lv, v->text, v->text_len, ve);
        }
    }
    defer_walk_loop(w, n, NULL, n->c);
    (void)sym_merge(tc, &entry, entry.nsyms);
    tc->nsyms = entry.nsyms;
    sym_snap_free(&entry);
}

/* The loop a `break` / `continue` @p jump targets: the one its label names,
 * else the innermost. */
static defer_loop_t *
defer_jump_target(defer_walk_t *w, const velo_ast_node_t *jump)
{
    for (defer_loop_t *l = w->loop; jump->text != NULL && l != NULL;
         l = l->outer) {
        if (l->node->label != NULL && l->node->label_len == jump->text_len &&
            memcmp(l->node->label, jump->text, jump->text_len) == 0) {
            return l;
        }
    }
    return w->loop;
}

/* `name = e` in a defer body that introduces a binding (a for-unpack target
 * is one too). It is bound with the value's frozen and interior facts, as the
 * lexical bind does, so a later store of it into a holder is judged. Without
 * a stamped type on the target or the value the name stays unbound and the
 * store goes unjudged. A join, a `for` and the end of the body pop the names
 * they bound. */
static void
defer_bind_local(tc_t *tc, const velo_ast_node_t *target,
                 const velo_ast_node_t *rhs)
{
    const velo_lang_type_t *rt =
        target->rtype != NULL ? target->rtype : rhs->rtype;
    if (rt == NULL) {
        return;
    }
    type_t ty = type_from_rtype(tc, rt);
    tc_frozen_t fz = tc_bind_frozen(tc, rhs, ty, false, target);
    sym_define_at(tc, target, target->text, target->text_len, ty, false, false);
    for_var_set_frozen(tc, fz, target->text, target->text_len, ty);
}

/* `name = e` in a defer body: the name's frozen, interior and sharing facts
 * are the new value's, as at the lexical rebind (assign_rebind). */
static void
defer_rebind(tc_t *tc, const velo_ast_node_t *target,
             const velo_ast_node_t *rhs)
{
    sym_t *s = sym_find(tc, target->text, target->text_len);
    if (s == NULL || !s->flow.mutable) {
        return;
    }
    tc_frozen_t fz = tc_bind_frozen(tc, rhs, s->flow.ty, true, target);
    tc_rebind_t r = {.how = TC_REBIND_FIXED, .owns = handle_expr_owns(tc, rhs)};
    tc_rebind_frozen(&r, fz);
    flow_rebind(&s->flow, &r);
    s->capture = TC_CAPTURE_NONE;
}

/* @p root (a chain's root name) is mutated at @p depth: the lazy door,
 * against the state the walk runs under. */
static void
defer_root(tc_t *tc, const velo_ast_node_t *root, int depth,
           const velo_ast_node_t *at, const velo_ast_node_t *via)
{
    const sym_t *s =
        root != NULL ? sym_find(tc, root->text, root->text_len) : NULL;
    if (s != NULL && s->flow.mutable) {
        tc_check_frozen_mutation(tc, s, root, depth < 0 ? 0 : depth, at, via);
    }
}

/* D6/D7 inside a defer body: @p val stored into @p obj, which taints the
 * holder for the walk's later statements. Judged only when the value is a
 * NAME, whose binding carries its type (the walk re-checks no expression,
 * so it has no other type to gate on). */
static void
defer_store(tc_t *tc, const velo_ast_node_t *obj, const velo_ast_node_t *val,
            const velo_ast_node_t *at, bool doors)
{
    if (val == NULL || val->kind != VELO_AST_IDENT) {
        return;
    }
    const sym_t *vs = sym_find(tc, val->text, val->text_len);
    if (vs != NULL) {
        store_frozen(tc, obj, val, vs->flow.ty, NULL, at, doors);
    }
}

/* Is @p obj a name bound to a Set (what lands in it is an element, frozen
 * by its type: DEC-1405)? */
static bool
defer_into_set(tc_t *tc, const velo_ast_node_t *obj)
{
    const sym_t *os = obj != NULL && obj->kind == VELO_AST_IDENT
                          ? sym_find(tc, obj->text, obj->text_len)
                          : NULL;
    return os != NULL && os->flow.ty.kind == TY_SET;
}

/* defer_store for `extend`, an in-place Set operator and a Dict merge: @p
 * val is a List, a Set or a Dict, and what lands in @p obj is each of its
 * elements (a Dict's values). */
static void
defer_store_elems(tc_t *tc, const velo_ast_node_t *obj,
                  const velo_ast_node_t *val, const velo_ast_node_t *at)
{
    if (val == NULL || val->kind != VELO_AST_IDENT) {
        return;
    }
    const sym_t *vs = sym_find(tc, val->text, val->text_len);
    if (vs != NULL &&
        (vs->flow.ty.kind == TY_LIST || vs->flow.ty.kind == TY_SET ||
         vs->flow.ty.kind == TY_DICT) &&
        vs->flow.ty.elem != NULL) {
        store_frozen(tc, obj, val, deref_or_any(vs->flow.ty.elem), &vs->flow.ty,
                     at, !defer_into_set(tc, obj));
    }
}

static bool
callee_is(const velo_ast_node_t *call, const char *name)
{
    size_t n = strlen(name);
    return call->a != NULL && call->a->kind == VELO_AST_IDENT &&
           call->a->text_len == n && memcmp(call->a->text, name, n) == 0;
}

/* D3 inside a defer body: a call of a user task by its bare name. */
static void
defer_task_args(tc_t *tc, const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    if (sym_find(tc, callee->text, callee->text_len) != NULL) {
        return; /* a local function value: defer_func_value_args */
    }
    const tc_sig_t *sig = sig_lookup(tc, callee->text, callee->text_len);
    if (sig == NULL || sig->decl == NULL) {
        return;
    }
    const velo_ast_node_t *d = sig->decl;
    for (size_t i = 0; i < call->items.count && !tc->failed; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        const velo_ast_node_t *val = arg;
        int pi = (int)i;
        if (arg->kind == VELO_AST_KWARG) {
            val = arg->a;
            pi = -1;
            for (size_t k = 0; k < d->items.count; k++) {
                const velo_ast_node_t *pp = d->items.items[k];
                if (pp->text_len == arg->text_len &&
                    memcmp(pp->text, arg->text, arg->text_len) == 0) {
                    pi = (int)k;
                }
            }
        }
        if (pi < 0 || pi >= sig->nparams || (size_t)pi >= d->items.count ||
            !d->items.items[pi]->flag) {
            continue;
        }
        const velo_ast_node_t *p = d->items.items[pi];
        uint32_t cn = 0;
        const char *cname = decl_name(d, &cn);
        tc_check_mut_arg(tc, val, sig->params[pi], p->text, p->text_len, cname,
                         cn, i + 1);
    }
}

/* D3 inside a defer body: a method call's `mut` parameters (@p m, the
 * method's declaration; its item 0 is `self`). Judged only for an argument
 * that is a NAME, whose binding carries its type (as defer_store). */
static void
defer_method_args(tc_t *tc, const velo_ast_node_t *call,
                  const velo_ast_node_t *m)
{
    for (size_t i = 0; i < call->items.count && !tc->failed; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        const velo_ast_node_t *val = arg;
        size_t pi = i + 1;
        if (arg->kind == VELO_AST_KWARG) {
            val = arg->a;
            pi = 0;
            for (size_t k = 1; k < m->items.count; k++) {
                const velo_ast_node_t *pp = m->items.items[k];
                if (pp->text_len == arg->text_len &&
                    memcmp(pp->text, arg->text, arg->text_len) == 0) {
                    pi = k;
                }
            }
        }
        if (pi == 0 || pi >= m->items.count || !m->items.items[pi]->flag ||
            val == NULL || val->kind != VELO_AST_IDENT) {
            continue;
        }
        const sym_t *vs = sym_find(tc, val->text, val->text_len);
        if (vs == NULL) {
            continue;
        }
        const velo_ast_node_t *p = m->items.items[pi];
        tc_check_mut_arg(tc, val, vs->flow.ty, p->text, p->text_len, m->text,
                         m->text_len, i + 1);
    }
}

/* D3f inside a defer body: a call through the local function value @p fs
 * whose type carries `mut` positions (tc_sig_t.mut_params). */
static void
defer_func_value_args(tc_t *tc, const velo_ast_node_t *call, const sym_t *fs)
{
    const tc_sig_t *sig = fs->flow.ty.kind == TY_FUNC ? fs->flow.ty.sig : NULL;
    if (sig == NULL || sig->mut_params == 0) {
        return;
    }
    for (size_t i = 0; i < call->items.count && !tc->failed; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (i >= 32 || (int)i >= sig->nparams || arg->kind == VELO_AST_KWARG ||
            ((sig->mut_params >> i) & 1u) == 0) {
            continue;
        }
        tc_check_mut_arg(tc, arg, sig->params[i], NULL, 0, NULL, 0, i + 1);
    }
}

static velo_ast_visit_t
defer_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    defer_walk_t *w = ctx;
    tc_t *tc = w->tc;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (w->dead) {
        return VELO_AST_VISIT_SKIP;
    }
    switch (n->kind) {
    case VELO_AST_LAMBDA:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_SPAWN:
        /* A lambda's and a comprehension's own binders shadow (their
         * mutations were judged lexically); a spawn copies its arguments. */
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_IF: {
        /* `elif` is the else arm's own IF: its arms join inside it. */
        defer_walk(w, n->a);
        defer_join_t j;
        defer_join_begin(w, &j);
        defer_join_arm(w, &j, n->b);
        if (n->c != NULL) {
            defer_join_arm(w, &j, n->c);
        }
        defer_join_end(w, &j, n->c == NULL);
        return VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_MATCH:
    case VELO_AST_SELECT: {
        /* One arm runs (a match case: its guard, then its body), or none. */
        if (n->kind == VELO_AST_MATCH) {
            defer_walk(w, n->a);
        }
        defer_join_t j;
        defer_join_begin(w, &j);
        for (size_t i = 0; i < n->items.count; i++) {
            defer_join_arm(w, &j, n->items.items[i]);
        }
        defer_join_end(w, &j, true);
        return VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_WHILE:
        defer_walk_loop(w, n, n->a, n->b);
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_FOR:
        defer_walk(w, n->b);
        defer_walk_for(w, n);
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE: {
        defer_loop_t *l = defer_jump_target(w, n);
        if (l != NULL) {
            if (n->kind == VELO_AST_BREAK) {
                defer_fold(tc, &l->brk, &l->have_brk);
            } else {
                defer_fold(tc, &l->cont, &l->have_cont);
            }
            w->dead = true;
        }
        return VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_ASSIGN:
        if (n->a != NULL &&
            (n->a->kind == VELO_AST_ATTR || n->a->kind == VELO_AST_INDEX)) {
            defer_root(tc, chain_root(n->a), chain_hops(n->a) - 1, n, NULL);
            defer_store(tc, n->a->a, n->b, n, true);
        } else if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
                   n->b != NULL) {
            defer_walk(w, n->b);
            /* An assignment to a name that is not `mut` is never a rebind:
             * it is a binding the body introduces (and may shadow). */
            const sym_t *ts = sym_find(tc, n->a->text, n->a->text_len);
            if (ts == NULL || !ts->flow.mutable) {
                defer_bind_local(tc, n->a, n->b);
            } else {
                defer_rebind(tc, n->a, n->b);
            }
            return VELO_AST_VISIT_SKIP;
        }
        break;
    case VELO_AST_DEL:
        /* `del d[k]` mutates the Dict, as a container mutator does. */
        if (n->a != NULL && n->a->kind == VELO_AST_INDEX) {
            defer_root(tc, chain_root(n->a->a), chain_hops(n->a->a), n, NULL);
        }
        break;
    case VELO_AST_CALL: {
        const velo_ast_node_t *callee = n->a;
        if (callee == NULL) {
            break;
        }
        bool set_update =
            callee->kind == VELO_AST_IDENT &&
            velo_lang_set_bulk_of(callee->text, callee->text_len, NULL) ==
                VELO_LANG_SET_BULK_UPDATE;
        if (n->flag && n->items.count > 0 &&
            (callee_is(n, "append") || callee_is(n, "pop") ||
             callee_is(n, "add") || callee_is(n, "remove") ||
             callee_is(n, "insert") || callee_is(n, "extend") ||
             callee_is(n, "reverse") || callee_is(n, "clear") ||
             callee_is(n, "sort") || callee_is(n, "discard") ||
             callee_is(n, "popitem") || callee_is(n, VELO_NAT_LIST_REPEAT_IN) ||
             set_update)) {
            const velo_ast_node_t *obj = n->items.items[0];
            defer_root(tc, chain_root(obj), chain_hops(obj), n, NULL);
            if ((callee_is(n, "append") || callee_is(n, "add")) &&
                n->items.count > 1) {
                defer_store(tc, obj, n->items.items[1], n,
                            !callee_is(n, "add"));
            } else if (callee_is(n, "insert") && n->items.count > 2) {
                defer_store(tc, obj, n->items.items[2], n, true);
            } else if ((callee_is(n, "extend") || set_update) &&
                       n->items.count > 1) {
                defer_store_elems(tc, obj, n->items.items[1], n);
            }
        } else if (callee->kind == VELO_AST_ATTR && callee->a != NULL &&
                   callee->a->kind == VELO_AST_IDENT) {
            const sym_t *rs =
                sym_find(tc, callee->a->text, callee->a->text_len);
            if (rs != NULL &&
                (rs->flow.ty.kind == TY_STRUCT ||
                 rs->flow.ty.kind == TY_PROTOCOL) &&
                rs->flow.ty.sdecl != NULL) {
                const velo_ast_node_t *m = method_lookup(
                    rs->flow.ty.sdecl, callee->text, callee->text_len);
                if (m != NULL && method_mutates_receiver(m)) {
                    defer_root(tc, callee->a, 0, n, m);
                }
                if (m != NULL) {
                    defer_method_args(tc, n, m);
                }
            }
        } else if (callee->kind == VELO_AST_IDENT && !n->flag) {
            const sym_t *fs = sym_find(tc, callee->text, callee->text_len);
            if (fs != NULL) {
                defer_func_value_args(tc, n, fs);
            } else {
                defer_task_args(tc, n);
            }
        }
        break;
    }
    default:
        break;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
defer_walk(defer_walk_t *w, const velo_ast_node_t *n)
{
    if (n != NULL && !w->tc->failed) {
        (void)velo_ast_visit(n, defer_walk_visit, w);
    }
}

/* @ref tc_check_defer_frozen (typecheck_internal.h). */
void
tc_check_defer_frozen(tc_t *tc, const velo_ast_node_t *body, int arm_nsyms)
{
    defer_walk_t w = {.tc = tc};
    int entry = tc->nsyms;
    assert(arm_nsyms >= 0);
    /* The body's names resolve against the table as it was when the defer
     * was armed: a binding declared later is hidden (its length gets a flag
     * bit no spelling matches) for the walk, so a later `mut x` is not the
     * `x` of the body's own `x = e`. Snapshots taken inside the walk copy
     * the flag, which is cleared on the way out. */
    for (int i = arm_nsyms; i < entry; i++) {
        tc->syms[i].len ^= DEFER_HIDDEN_LEN;
    }
    defer_walk(&w, body);
    assert(tc->nsyms >= entry);
    for (int i = arm_nsyms; i < entry; i++) {
        tc->syms[i].len ^= DEFER_HIDDEN_LEN;
    }
    tc->nsyms = entry; /* the names the body bound end with it */
}
