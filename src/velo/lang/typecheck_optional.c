/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* `T | None` in the checker (docs/optional-design.md DEC-OPT-5, -7, -8):
 * the `present` flow fact's edges, the narrowed read, and the equality an
 * optional takes part in. The type itself is TY_OPTIONAL (elem = T), minted
 * by ty_from_annotation_optional (typecheck_annot.c). */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* the internal joint of a minted name */
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* velo_lang_type_rides_null_niche */
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h" /* VELO_ERROR_LANG_TYPE */

bool
tc_value_present(type_t t)
{
    return t.kind != TY_OPTIONAL && t.kind != TY_NONE;
}

bool
tc_opt_rides_null_niche(type_t payload)
{
    /* the descriptor's rule, asked of the payload's projected kind (only
     * the kind and a uniform tuple's elem decide it), so the checker and
     * the backends cannot disagree on a representation */
    static const velo_lang_type_t some_elem = {0};
    velo_lang_type_t d = {0};
    d.kind = tc_project_kind(payload.kind);
    d.elem = payload.elem != NULL ? &some_elem : NULL;
    return velo_lang_type_rides_null_niche(&d);
}

void
sym_set_present(tc_t *tc, const char *name, uint32_t len, bool present)
{
    sym_t *s = sym_find(tc, name, len);
    if (s != NULL) {
        s->flow.present = present;
    }
}

bool
tc_field_root_narrows(const sym_t *s)
{
    /* Frozen means no store through any name of THIS task's while it runs;
     * a parameter (`self` included) is the caller's object, which the
     * caller may also have passed to a `mut` parameter of the same call. A
     * `yield` hands the consumer what it may still store to (the D4
     * residue): tc_unprove_fields. */
    const velo_ast_node_t *o = s->flow.frozen_origin;
    return s->flow.frozen && !s->flow.shared && o != NULL &&
           o->kind != VELO_AST_PARAM;
}

void
tc_unprove_fields(tc_t *tc)
{
    for (int i = 0; i < tc->nsyms; i++) {
        tc->syms[i].flow.present_fields = 0;
    }
}

/* What a None test `x is None` / `x == None` / `None != x` names: an
 * optional local (@p *field 0), or field bit @p *field of a struct local
 * `p.f` that tc_field_root_narrows admits (a rebind of `p` or a `yield`
 * ends the proof). NULL when @p cond is not one. @p *eq_none is true
 * for the `==` (`is`) form. */
static sym_t *
none_test_sym(tc_t *tc, const velo_ast_node_t *cond, bool *eq_none,
              uint64_t *field)
{
    if (cond->kind != VELO_AST_BINARY ||
        (cond->op != VELO_TOK_EQ && cond->op != VELO_TOK_NE) ||
        cond->a == NULL || cond->b == NULL) {
        return NULL;
    }
    const velo_ast_node_t *id = NULL;
    if (cond->b->kind == VELO_AST_NONE) {
        id = cond->a;
    } else if (cond->a->kind == VELO_AST_NONE) {
        id = cond->b;
    }
    *field = 0;
    sym_t *s = NULL;
    if (id != NULL && id->kind == VELO_AST_IDENT) {
        s = sym_find(tc, id->text, id->text_len);
        if (s == NULL || s->flow.ty.kind != TY_OPTIONAL) {
            return NULL;
        }
    } else if (id != NULL && id->kind == VELO_AST_ATTR && id->a != NULL &&
               id->a->kind == VELO_AST_IDENT) {
        s = sym_find(tc, id->a->text, id->a->text_len);
        if (s == NULL || !tc_field_root_narrows(s) ||
            s->flow.ty.kind != TY_STRUCT || s->flow.ty.sdecl == NULL) {
            return NULL;
        }
        int idx = field_index(s->flow.ty.sdecl, id->text, id->text_len);
        if (idx < 0 || idx >= 64) {
            return NULL;
        }
        *field = (uint64_t)1 << idx;
    } else {
        return NULL;
    }
    *eq_none = cond->op == VELO_TOK_EQ;
    return s;
}

/* Narrow on @p cond's @p when edge; every fact set is first recorded in
 * @p sv (when non-NULL) so tc_narrow_leave can take it back. */
static void
narrow_walk(tc_t *tc, const velo_ast_node_t *cond, bool when,
            tc_narrow_save_t *sv)
{
    if (cond == NULL) {
        return;
    }
    if (cond->kind == VELO_AST_UNARY && cond->op == VELO_TOK_KW_NOT) {
        narrow_walk(tc, cond->a, !when, sv);
        return;
    }
    if (cond->kind == VELO_AST_BINARY &&
        ((cond->op == VELO_TOK_KW_AND && when) ||
         (cond->op == VELO_TOK_KW_OR && !when))) {
        /* both operands took this edge's value */
        narrow_walk(tc, cond->a, when, sv);
        narrow_walk(tc, cond->b, when, sv);
        return;
    }
    bool eq_none = false;
    uint64_t field = 0;
    sym_t *s = none_test_sym(tc, cond, &eq_none, &field);
    bool proved = field != 0 ? (s != NULL && (s->flow.present_fields & field))
                             : (s != NULL && s->flow.present);
    if (s == NULL || eq_none == when || proved) {
        return; /* not a None test, its absent edge, or already proved */
    }
    if (sv != NULL) {
        if (sv->n == TC_NARROW_SAVE_MAX) {
            return; /* unproved is always sound */
        }
        sv->idx[sv->n] = (int)(s - tc->syms);
        sv->field[sv->n++] = field;
    }
    if (field != 0) {
        s->flow.present_fields |= field;
    } else {
        s->flow.present = true;
    }
}

bool
tc_cond_tests_none(const velo_ast_node_t *cond)
{
    if (cond == NULL) {
        return false;
    }
    if (cond->kind == VELO_AST_UNARY && cond->op == VELO_TOK_KW_NOT) {
        return tc_cond_tests_none(cond->a);
    }
    if (cond->kind != VELO_AST_BINARY) {
        return false;
    }
    if (cond->op == VELO_TOK_KW_AND || cond->op == VELO_TOK_KW_OR) {
        return tc_cond_tests_none(cond->a) || tc_cond_tests_none(cond->b);
    }
    return (cond->op == VELO_TOK_EQ || cond->op == VELO_TOK_NE) &&
           ((cond->a != NULL && cond->a->kind == VELO_AST_NONE) ||
            (cond->b != NULL && cond->b->kind == VELO_AST_NONE));
}

bool
tc_narrow_cond(tc_t *tc, const velo_ast_node_t *cond, bool when)
{
    tc_narrow_save_t sv;
    sv.n = 0;
    narrow_walk(tc, cond, when, &sv);
    if (sv.n == TC_NARROW_SAVE_MAX) {
        narrow_walk(tc, cond, when, NULL); /* past the record: prove the rest */
    }
    return sv.n > 0;
}

void
tc_narrow_enter(tc_t *tc, const velo_ast_node_t *cond, bool when,
                tc_narrow_save_t *sv)
{
    sv->n = 0;
    narrow_walk(tc, cond, when, sv);
}

void
tc_narrow_leave(tc_t *tc, const tc_narrow_save_t *sv)
{
    /* Each name was unproved before the region: take the proof back. A
     * write inside the region moved the fact itself, and an unproved
     * answer is the sound one for it too. */
    for (int i = 0; i < sv->n; i++) {
        if (sv->idx[i] >= tc->nsyms) {
            continue;
        }
        sym_flow_t *f = &tc->syms[sv->idx[i]].flow;
        if (sv->field[i] != 0) {
            f->present_fields &= ~sv->field[i];
        } else {
            f->present = false;
        }
    }
}

void
tc_unprove_optionals(tc_t *tc, tc_unprove_save_t *sv)
{
    sv->n = 0;
    for (int i = 0; i < tc->nsyms; i++) {
        sym_flow_t *f = &tc->syms[i].flow;
        bool name = f->ty.kind == TY_OPTIONAL && f->present;
        if (name || f->present_fields != 0) {
            if (sv->n < TC_UNPROVE_MAX) {
                sv->idx[sv->n] = i;
                sv->name[sv->n] = name;
                sv->fields[sv->n++] = f->present_fields;
            }
            /* past the record it stays unproved */
            f->present = f->present && !name;
            f->present_fields = 0;
        }
    }
}

typedef struct {
    const char *name;
    uint32_t len;
    bool hit;
} assigns_q_t;

static velo_ast_visit_t
assigns_visit(const velo_ast_node_t *n, void *ctx)
{
    assigns_q_t *q = ctx;
    const velo_ast_node_t *t = n->kind == VELO_AST_ASSIGN ? n->a : NULL;
    bool named =
        (t != NULL && t->kind == VELO_AST_IDENT && t->text_len == q->len &&
         memcmp(t->text, q->name, q->len) == 0) ||
        (n->kind == VELO_AST_LET && n->text_len == q->len &&
         memcmp(n->text, q->name, q->len) == 0);
    if (named) {
        q->hit = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
tc_reprove_optionals(tc_t *tc, const tc_unprove_save_t *sv,
                     const velo_ast_node_t *body)
{
    /* The site's proof stands for the code that follows (the body has not
     * run yet), unless the body stores to the name: its exit state then
     * reaches the code after the block, so the name stays unproved. */
    for (int i = 0; i < sv->n; i++) {
        if (sv->idx[i] >= tc->nsyms) {
            continue;
        }
        sym_t *s = &tc->syms[sv->idx[i]];
        assigns_q_t q = {s->name, s->len, false};
        (void)velo_ast_visit(body, assigns_visit, &q);
        if (q.hit) {
            continue;
        }
        if (sv->name[i] && s->flow.ty.kind == TY_OPTIONAL) {
            s->flow.present = true;
        }
        if (tc_field_root_narrows(s)) {
            s->flow.present_fields |= sv->fields[i];
        }
    }
}

type_t
tc_read_local(const velo_ast_node_t *node, const sym_t *s)
{
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    if (s->flow.ty.kind == TY_OPTIONAL && s->flow.present &&
        s->flow.ty.elem != NULL) {
        n->unwraps_optional = true;
        return *s->flow.ty.elem;
    }
    /* Cleared as well as set: a loop's later pass may un-prove a read an
     * earlier pass proved, and the last pass is the answer. */
    n->unwraps_optional = false;
    return s->flow.ty;
}

type_t
tc_read_field(tc_t *tc, const velo_ast_node_t *node, int idx, type_t ft)
{
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    const velo_ast_node_t *root = node->a;
    const sym_t *s = root != NULL && root->kind == VELO_AST_IDENT
                         ? sym_find(tc, root->text, root->text_len)
                         : NULL;
    if (ft.kind == TY_OPTIONAL && ft.elem != NULL && s != NULL &&
        tc_field_root_narrows(s) && idx >= 0 && idx < 64 &&
        (s->flow.present_fields & ((uint64_t)1 << idx)) != 0) {
        n->unwraps_optional = true;
        return *ft.elem;
    }
    /* cleared as well as set, as tc_read_local */
    n->unwraps_optional = false;
    return ft;
}

/* @p side, an IDENT or field read the checker unwrapped, compared with None:
 * the test is about the optional itself, so the read is the optional again. */
static type_t
reread_optional(tc_t *tc, const velo_ast_node_t *side, type_t t)
{
    if (side == NULL || !velo_ast_read_unwraps(side)) {
        return t;
    }
    if (side->kind == VELO_AST_ATTR && side->a != NULL &&
        side->a->kind == VELO_AST_IDENT) {
        /* re-read the field with its proof lifted: the optional again */
        sym_t *r = sym_find(tc, side->a->text, side->a->text_len);
        if (r == NULL) {
            return t;
        }
        const uint64_t saved = r->flow.present_fields;
        r->flow.present_fields = 0;
        type_t ft = check_expr(tc, side);
        r->flow.present_fields = saved;
        return ft;
    }
    if (side->kind != VELO_AST_IDENT) {
        return t;
    }
    const sym_t *s = sym_find(tc, side->text, side->text_len);
    if (s == NULL || s->flow.ty.kind != TY_OPTIONAL) {
        return t;
    }
    ((velo_ast_node_t *)side)->unwraps_optional = false;
    record_node_type(tc, side, s->flow.ty);
    return s->flow.ty;
}

bool
tc_optional_eq(tc_t *tc, const velo_ast_node_t *node, type_t *l, type_t *r)
{
    if (r->kind == TY_NONE) {
        *l = reread_optional(tc, node->a, *l);
    }
    if (l->kind == TY_NONE) {
        *r = reread_optional(tc, node->b, *r);
    }
    if (l->kind != TY_OPTIONAL && r->kind != TY_OPTIONAL) {
        return false;
    }
    const type_t *opt = l->kind == TY_OPTIONAL ? l : r;
    const type_t *other = l->kind == TY_OPTIONAL ? r : l;
    const velo_ast_node_t *other_n = l->kind == TY_OPTIONAL ? node->b : node->a;
    bool ok;
    if (other->kind == TY_NONE && other_n != NULL &&
        other_n->kind != VELO_AST_NONE) {
        /* a None-typed call or name: nothing to compare but its absence */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%s' compares `%s` with a value that is always None; "
                "write `is None` / `is not None`",
                node->op == VELO_TOK_EQ ? "==" : "!=", tn(*opt));
        return true;
    }
    if (other->kind == TY_NONE || other->kind == TY_ANY) {
        ok = true;
    } else if (opt->elem != NULL && opt->elem->kind != TY_STRING &&
               opt->elem->kind != TY_BYTES &&
               tc_opt_rides_null_niche(*opt->elem)) {
        /* a container payload compares with None only, for now */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%s' compares `%s` only with None for now; test it "
                "(`is not None`) and compare the %s",
                node->op == VELO_TOK_EQ ? "==" : "!=", tn(*opt),
                tn(*opt->elem));
        return true;
    } else if (other->kind == TY_OPTIONAL) {
        ok = opt->elem != NULL && other->elem != NULL &&
             type_same(opt->elem, other->elem);
    } else {
        /* the same payload kind: a mixed int/float pair would compare
         * representations the two backends do not share */
        ok = opt->elem != NULL && type_same(opt->elem, other);
    }
    if (!ok) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%s' is not defined for %s and %s",
                node->op == VELO_TOK_EQ ? "==" : "!=", tn(*l), tn(*r));
    }
    return true;
}

/* The first `T | None` in @p sig's parameters or result, or NULL. */
static const type_t *
sig_optional(const tc_sig_t *sig)
{
    if (sig == NULL) {
        return NULL;
    }
    if (sig->ret.kind == TY_OPTIONAL) {
        return &sig->ret;
    }
    for (int i = 0; i < sig->nparams; i++) {
        if (sig->params[i].kind == TY_OPTIONAL) {
            return &sig->params[i];
        }
    }
    return NULL;
}

bool
tc_optional_func_refused(tc_t *tc, const velo_ast_node_t *at, type_t fn)
{
    const type_t *hit = fn.kind == TY_FUNC ? sig_optional(fn.sig) : NULL;
    if (hit == NULL || tc->failed) {
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "a function value whose signature holds `%s` is not supported "
            "yet: call the task directly",
            tn(*hit));
    return true;
}

/* Whether IDENT @p n is a name the front end minted (an unpack's
 * temporary carries the internal joint), never one the program wrote. */
static bool
ident_is_minted(const velo_ast_node_t *n)
{
    const size_t jl = sizeof VELO_MANGLE_JOINT_INTERNAL - 1;
    for (size_t i = 0; n->text != NULL && i + jl <= n->text_len; i++) {
        if (memcmp(n->text + i, VELO_MANGLE_JOINT_INTERNAL, jl) == 0) {
            return true;
        }
    }
    return false;
}

void
tc_optional_test_hint(const velo_ast_node_t *operand, char *buf, size_t cap)
{
    /* a desugar's minted temporary (an unpack's) is no name to show */
    if (operand != NULL && operand->kind == VELO_AST_IDENT &&
        !ident_is_minted(operand)) {
        snprintf(buf, cap,
                 "; '%.*s' is an optional here: test `%.*s is not "
                 "None` first",
                 (int)operand->text_len, operand->text, (int)operand->text_len,
                 operand->text);
    } else if (operand != NULL && operand->kind == VELO_AST_ATTR &&
               operand->a != NULL && operand->a->kind == VELO_AST_IDENT) {
        /* a test narrows the field only through tc_field_root_narrows */
        snprintf(buf, cap,
                 "; field '%.*s' is an optional: bind it (`v = %.*s.%.*s`) "
                 "and test `v`, or test it on a fresh immutable local",
                 (int)operand->text_len, operand->text,
                 (int)operand->a->text_len, operand->a->text,
                 (int)operand->text_len, operand->text);
    } else if (operand != NULL && operand->kind == VELO_AST_ATTR) {
        snprintf(buf, cap,
                 "; field '%.*s' is an optional: bind it to a local and "
                 "test that (`is not None`)",
                 (int)operand->text_len, operand->text);
    } else {
        snprintf(buf, cap,
                 "; an optional must be tested (`is not None`) "
                 "first");
    }
}

const char *
tc_optional_hint_if(type_t t, const velo_ast_node_t *operand, char *buf,
                    size_t cap)
{
    if (t.kind != TY_OPTIONAL || cap == 0) {
        return "";
    }
    tc_optional_test_hint(operand, buf, cap);
    return buf;
}

/* Whether @p t holds, anywhere below its top level, a by-value `T | None`
 * (a TY_OPTIONAL record, not a nullable pointer payload). */
static bool
type_holds_byvalue_optional(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_OPTIONAL) {
        return t->elem != NULL && !tc_opt_rides_null_niche(*t->elem);
    }
    if (type_holds_byvalue_optional(t->elem) ||
        type_holds_byvalue_optional(t->key)) {
        return true;
    }
    for (uint32_t i = 0;
         t->kind == TY_TUPLE && t->elems != NULL && i < t->nelems; i++) {
        if (type_holds_byvalue_optional(t->elems[i])) {
            return true;
        }
    }
    return false;
}

/* Whether @p t holds a `T | None` where none may sit (DEC-OPT-4 (c)): a
 * function type's parameter or return, an
 * optional over a type variable as a generic struct's argument, or a
 * by-value optional inside a container that is itself a tuple position (the
 * tuple record's container positions copy and name leaf elements only). A
 * List element, a Set element, a Dict key or value, a tuple position, a
 * channel's element and a
 * request channel's reply, a future's, an error union's ok half and a
 * generic struct's argument hold one whole. */
static bool
type_nests_optional(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    const type_t *kids[2] = {t->elem, t->key};
    /* a future, an error union's ok half and a generic struct's type
     * argument hold an optional whole; it is nested only below them */
    bool holds_whole =
        t->kind == TY_FUTURE || t->kind == TY_ERRUNION || t->kind == TY_STRUCT;
    for (size_t i = 0; i < 2; i++) {
        /* a channel's element and a request channel's reply (its key)
         * each cross whole; a Set element and a Dict key are whole too,
         * hashable_key_ok deciding which payloads key */
        bool slot_whole =
            t->kind == TY_CHAN || t->kind == TY_SET || t->kind == TY_DICT ||
            (i == 0 && (t->kind == TY_LIST || t->kind == TY_TUPLE));
        /* `Box[T | None]` over a type variable stays nested: a constructor
         * argument is not checked invariantly against it */
        bool var_opt = t->kind == TY_STRUCT && kids[i] != NULL &&
                       kids[i]->kind == TY_OPTIONAL && kids[i]->elem != NULL &&
                       kids[i]->elem->kind == TY_VAR;
        if (kids[i] != NULL && ((kids[i]->kind == TY_OPTIONAL &&
                                 ((!holds_whole && !slot_whole) || var_opt)) ||
                                type_nests_optional(kids[i]))) {
            return true;
        }
    }
    for (uint32_t i = 0;
         t->kind == TY_TUPLE && t->elems != NULL && i < t->nelems; i++) {
        const type_t *p = t->elems[i];
        bool container =
            p != NULL &&
            (p->kind == TY_LIST || p->kind == TY_DICT || p->kind == TY_SET ||
             (p->kind == TY_TUPLE && p->elem != NULL));
        if (p != NULL && (type_nests_optional(p) ||
                          (container && type_holds_byvalue_optional(p)))) {
            return true;
        }
    }
    if (t->kind == TY_FUNC && t->sig != NULL) {
        for (int i = 0; i < t->sig->nparams; i++) {
            const type_t *p = &t->sig->params[i];
            if (p->kind == TY_OPTIONAL || type_nests_optional(p)) {
                return true;
            }
        }
        const type_t *r = &t->sig->ret;
        return r->kind == TY_OPTIONAL || type_nests_optional(r);
    }
    return false;
}

bool
tc_optional_payload_refused(type_t held, char *buf, size_t cap)
{
    switch (held.kind) {
    case TY_STRUCT:
    case TY_SUM:
    case TY_PROTOCOL:
    case TY_OPTIONAL: /* `(T | None) | None`, a generic's T bound to one */
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_CHAR:
    case TY_ENUM:
    case TY_STRING:
    case TY_BYTES:
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_VAR: /* a generic's T: each clone resolves its payload */
        return false;
    case TY_TUPLE:
        if (tc_opt_rides_null_niche(held)) {
            return false;
        }
        snprintf(buf, cap,
                 "`%s | None` is not supported yet: an optional tuple's "
                 "positions must all have one type",
                 tn(held));
        return true;
    case TY_NONE:
        snprintf(buf, cap, "`None | None` is not a type; write `None`");
        return true;
    default:
        snprintf(buf, cap,
                 "`%s | None` is not supported yet: the payload may be int, "
                 "float, bool, char, an enum, str, bytes, a List, Dict or Set, "
                 "a uniform tuple, a struct, a sum or a protocol",
                 tn(held));
        return true;
    }
}

/* Whether @p t holds `V | None` for the type variable @p var anywhere. */
static bool
type_has_optional_of(const type_t *t, const velo_ast_node_t *var)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_OPTIONAL && t->elem != NULL && t->elem->kind == TY_VAR &&
        t->elem->sdecl == var) {
        return true;
    }
    if (type_has_optional_of(t->elem, var) ||
        type_has_optional_of(t->key, var)) {
        return true;
    }
    for (uint32_t i = 0;
         t->kind == TY_TUPLE && t->elems != NULL && i < t->nelems; i++) {
        if (type_has_optional_of(t->elems[i], var)) {
            return true;
        }
    }
    if (t->kind == TY_FUNC && t->sig != NULL) {
        for (int i = 0; i < t->sig->nparams; i++) {
            if (type_has_optional_of(&t->sig->params[i], var)) {
                return true;
            }
        }
        return type_has_optional_of(&t->sig->ret, var);
    }
    return false;
}

bool
tc_refuse_optional_binding(tc_t *tc, const velo_ast_node_t *call,
                           const velo_ast_node_t *callee, const tc_sig_t *sig,
                           const velo_ast_node_t *var, type_t bound)
{
    bool spelled = type_has_optional_of(&sig->ret, var);
    for (int i = 0; i < sig->nparams && !spelled; i++) {
        spelled = type_has_optional_of(&sig->params[i], var);
    }
    char why[256];
    if (!spelled || !tc_optional_payload_refused(bound, why, sizeof why)) {
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
            "generic task '%.*s' cannot be instantiated with '%.*s' = %s "
            "(its `%.*s | None`): %s",
            (int)callee->text_len, callee->text, (int)var->text_len, var->text,
            tn(bound), (int)var->text_len, var->text, why);
    return true;
}

/* Whether annotation @p ann spells `V | None` for the type parameter @p var
 * (by name, as a field annotation names it) anywhere. */
static bool
ann_has_optional_of(const velo_ast_node_t *ann, const velo_ast_node_t *var)
{
    if (ann == NULL) {
        return false;
    }
    const velo_ast_node_t *h = ann->a;
    if (ann->kind == VELO_AST_OPTIONAL_TYPE && h != NULL &&
        h->kind == VELO_AST_TYPE && h->items.count == 0 &&
        h->text_len == var->text_len &&
        memcmp(h->text, var->text, var->text_len) == 0) {
        return true;
    }
    if (ann_has_optional_of(ann->a, var) || ann_has_optional_of(ann->b, var)) {
        return true;
    }
    for (size_t i = 0; i < ann->items.count; i++) {
        if (ann_has_optional_of(ann->items.items[i], var)) {
            return true;
        }
    }
    return false;
}

bool
tc_refuse_struct_optional_binding(tc_t *tc, const velo_ast_node_t *at,
                                  const velo_ast_node_t *sdecl,
                                  const type_t *tuple, int nt)
{
    for (int j = 0; j < nt && (size_t)j < sdecl->c->items.count; j++) {
        const velo_ast_node_t *var = sdecl->c->items.items[j];
        char why[256];
        if (!tc_optional_payload_refused(tuple[j], why, sizeof why)) {
            continue;
        }
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            if (ann_has_optional_of(f->a, var)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                        "generic struct '%.*s' cannot be instantiated with "
                        "'%.*s' = %s (its field '%.*s'): %s",
                        (int)sdecl->text_len, sdecl->text, (int)var->text_len,
                        var->text, tn(tuple[j]), (int)f->text_len, f->text,
                        why);
                return true;
            }
        }
    }
    return false;
}

bool
tc_refuse_nested_optional(tc_t *tc, const velo_ast_node_t *at, const type_t *t)
{
    if (tc->failed) {
        return false;
    }
    if (!type_nests_optional(t)) {
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "`%s` is not supported yet: an optional may be a value, a "
            "field, a List or Set element, a Dict key or value, a tuple "
            "position or a Chan element, not part of a function type, or "
            "(by value) inside a container held in a tuple",
            tn(*t));
    return true;
}
