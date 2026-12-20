/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive.c
 * @brief `@derive` struct-method synthesis.
 *
 * The AST-synthesis primitives `@derive` builds struct methods from
 * (derive_named / _ident / _binary / _method_call and friends), the derived
 * `__str__`, `__eq__`/`__ne__` and `__hash__` methods, the `@derive[name]` enum
 * name task and the pass that reads every `@derive` decorator
 * (synthesize_derived_methods). `@derive[iter]` is in typecheck_derive_iter.c,
 * the parallel-for desugar in typecheck_derive_pfor.c and refinement
 * constructors in typecheck_derive_refine.c (seam:
 * typecheck_derive_internal.h). See typecheck.c's own top-of-file doc for the
 * two-pass checker these files are satellites of.
 */

#include "velo/lang/typecheck_derive.h"

#include <stdbool.h>
#include <stdint.h> /* uint16_t: a module id */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_COMPREHENSION */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"  /* VELO_LANG_NATIVE_INVARIANT_FAULT */
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPER */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_effects.h" /* tc_dunder_param_must_not_be_mut */
#include "velo/lang/typecheck_internal.h"

/* ---- @derive: synthesize struct methods ---------------------------------- */

/* `@derive[str]` builds a `__str__` method and injects it into the struct's
 * method container BEFORE Pass 2, so it is checked, monomorphized and lowered
 * exactly like a hand-written one — no backend learns a thing. The nodes are
 * built here (not parsed) so every synthesized lexeme is interned on the
 * program's owned pool and every node is stamped with the STRUCT's position: an
 * error in the generated body then points at the `@derive`, not at line 1. */

velo_ast_node_t *
derive_node(velo_ast_kind_t kind, const velo_ast_node_t *at)
{
    velo_ast_node_t *n = calloc(1, sizeof(*n));
    if (n != NULL) {
        n->kind = kind;
        n->line = at->line;
        n->col = at->col;
        n->aux = -1;
        /* Synthesized code belongs to the module it is synthesized INTO, and
         * inherits it here for the same reason it inherits the position: a
         * `@derive`d `__eq__` names its own struct (`other: Point`), so checked
         * in the importer's scope it would demand the importer import a type it
         * never wrote. calloc would otherwise say module 0 — main — which is
         * right only by luck. */
        n->mod_id = at->mod_id;
    }
    return n;
}

/* A node whose `text` BORROWS an already-owned (or source) lexeme — an IDENT, a
 * TYPE, a PARAM, the method TASK_DECL. No per-node interning. */
velo_ast_node_t *
derive_named(velo_ast_kind_t kind, const velo_ast_node_t *at, const char *text,
             uint32_t text_len)
{
    velo_ast_node_t *n = derive_node(kind, at);
    if (n != NULL) {
        n->text = text;
        n->text_len = text_len;
    }
    return n;
}

/* Rewrite the binary @p node `a <op> b` into the prelude call
 * `<callee>(a, b)` (wrapped in `not` when @p negate), operands typed @p l and
 * @p r. The call evaluates its arguments left to right, once each, and takes
 * them armed (not checked again). The rewritten node is a CALL or a
 * UNARY(not), never re-entered by check_binary, so the rewrite is idempotent
 * across the recording re-check. */
static type_t
rewrite_prelude_call2(tc_t *tc, velo_ast_node_t *node, const char *callee,
                      bool negate, type_t l, type_t r)
{
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, node);
    velo_ast_node_t *fn =
        derive_named(VELO_AST_IDENT, node, callee, (uint32_t)strlen(callee));
    if (call == NULL || fn == NULL ||
        !ast_items_append(&call->items, node->a)) {
        velo_ast_free(call);
        velo_ast_free(fn);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    call->a = fn;
    node->a = NULL; /* the call owns the left operand */
    if (!ast_items_append(&call->items, node->b)) {
        velo_ast_free(call);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    node->b = NULL;
    node->aux = -1;
    if (negate) {
        node->kind = VELO_AST_UNARY;
        node->op = VELO_TOK_KW_NOT;
        node->a = call;
    } else {
        /* The node becomes the call itself: move the call's parts in. */
        node->kind = VELO_AST_CALL;
        node->op = call->op;
        node->a = call->a;
        node->items = call->items;
        call->a = NULL;
        call->items = (velo_ast_list_t){0};
        velo_ast_free(call);
        call = node;
    }
    /* Both operands are typed already: this call's check takes them armed,
     * and the mark/restore drops any it did not. */
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, call->items.items[0], l);
    tc_arm_checked_arg(tc, call->items.items[1], r);
    type_t t = check_expr(tc, node);
    tc->narmed = mark;
    return t;
}

type_t
rewrite_call_as_method(tc_t *tc, velo_ast_node_t *node, const char *name)
{
    velo_ast_node_t *attr =
        derive_named(VELO_AST_ATTR, node, name, (uint32_t)strlen(name));
    if (attr == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    attr->a = node->items.items[0];
    velo_ast_free(node->a);
    node->a = attr;
    free((void *)node->items.items);
    node->items = (velo_ast_list_t){0};
    node->aux = -1;
    /* The receiver was typed by the caller (tc_check_arg_once) and is armed:
     * this check takes it without walking it again. */
    return check_expr(tc, node);
}

type_t
rewrite_call_as_list_comp(tc_t *tc, velo_ast_node_t *node, type_t recv_type)
{
    char nm[64];
    int nlen =
        snprintf(nm, sizeof nm, "tolist" VELO_MANGLE_JOINT_COMPREHENSION "%u",
                 tc->tolist_seq++);
    const char *name = nlen > 0
                           ? velo_ast_own_text((velo_ast_node_t *)tc->program,
                                               nm, (size_t)nlen)
                           : NULL;
    velo_ast_node_t *elem =
        name != NULL ? derive_named(VELO_AST_IDENT, node, name, (uint32_t)nlen)
                     : NULL;
    if (elem == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    velo_ast_node_t *callee = node->a;
    velo_ast_node_t *recv = callee->a;
    callee->a = NULL;
    velo_ast_free(callee);
    node->kind = VELO_AST_COMPREHENSION;
    node->a = elem;
    node->b = NULL;
    node->c = recv;
    node->text = name;
    node->text_len = (uint32_t)nlen;
    node->aux = (int32_t)VELO_AST_COMP_LIST;
    node->ival = 0;
    node->op = 0;
    node->flag = 0;
    free((void *)node->items.items);
    node->items = (velo_ast_list_t){0};
    /* The receiver was typed when the method was resolved: arm it, so this
     * check does not walk it a second time. */
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, recv, recv_type);
    type_t t = check_expr(tc, node);
    tc->narmed = mark;
    return t;
}

/* Does a `mut` parameter of struct @p sd's @p dunder keep the read-only dunder
 * rule from firing? Such a dunder is left unrewritten so the rule's own
 * diagnostic (tc_check_dunder_readonly) fires, not the helper's immutable
 * parameters. */
static bool
dunder_has_mut_param(const velo_ast_node_t *sd, const char *dunder,
                     uint32_t dlen)
{
    const velo_ast_node_t *m = method_lookup(sd, dunder, dlen);
    for (size_t i = 0; m != NULL && i < m->items.count; i++) {
        if (tc_dunder_param_must_not_be_mut(m, i)) {
            return true;
        }
    }
    return false;
}

/* Rewrite `a == b` / `a != b` on a struct with `__eq__` (operands typed @p l
 * and @p r) into the prelude call `_eq_dispatch(a, b)` (`!=` wraps it in
 * `not`). Struct references are NULLABLE, so the helper calls `__eq__` only
 * when both are non-None: None equals only None. Each operand is evaluated
 * once, left to right, as Python does. No backend sees `__eq__`. */
type_t
rewrite_eq_dispatch(tc_t *tc, velo_ast_node_t *node, bool is_ne, type_t l,
                    type_t r)
{
    if (dunder_has_mut_param(l.sdecl, "__eq__", 6)) {
        return scalar(TY_BOOL);
    }
    const char *callee = prelude_helper_callee(
        tc, VELO_PRELUDE_HELPER(eq_dispatch), "_eq_dispatch");
    if (callee == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: '==' on a struct with __eq__ needs the prelude; "
                "load the program through the loader");
        return scalar(TY_BOOL);
    }
    return rewrite_prelude_call2(tc, node, callee, is_ne, l, r);
}

/* Does an operand typed @p l fit the parameter of receiver @p r's
 * `__contains__`, read as a call of it reads it (in the method's module, the
 * receiver's type arguments substituted)? The prelude helper takes its element
 * type from the operand, so a mismatch would be reported inside the helper; the
 * caller keeps the direct call instead, which reports it at the operand. Not
 * judged here, so left to the direct call: an unannotated parameter, and an
 * argument accepted only against the expected parameter type (`[f()] in obj`
 * with a List[float] parameter). */
static bool
contains_arg_fits(tc_t *tc, type_t r, type_t l)
{
    const velo_ast_node_t *m = method_lookup(r.sdecl, "__contains__", 12);
    if (m == NULL || m->items.count == 0 ||
        m->items.items[m->items.count - 1]->a == NULL) {
        return false;
    }
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        return false;
    }
    int nb = struct_instance_bindings(&r, b);
    const velo_ast_node_t *saved_scope = tc->tparam_scope;
    const uint16_t saved_mod = tc->cur_mod;
    tc->tparam_scope = r.sdecl->c;
    tc->cur_mod = m->mod_id;
    type_t pt =
        subst(tc, ty_from_annotation(tc, m->items.items[m->items.count - 1]->a),
              b, nb);
    tc->tparam_scope = saved_scope;
    tc->cur_mod = saved_mod;
    tc_bindings_pop(tc);
    return assignable(l, pt);
}

/* Rewrite a REFLECTED dunder comparison, `a > b` (`__lt__`), `a >= b`
 * (`__le__`) or `x in obj` (`__contains__`), into the prelude call
 * `_gt_dispatch(a, b)` / `_ge_dispatch(a, b)` / `_contains_dispatch(x, obj)`.
 * The dunder's receiver is the RIGHT operand, but the call's arguments run
 * left to right, so the left operand is evaluated first as in Python; the
 * helper then calls `b.__lt__(a)`, `b.__le__(a)` or `obj.__contains__(x)`.
 * False, @p node untouched, when the caller must call the dunder directly: no
 * prelude is loaded (a checker-only run), or a `mut` parameter the read-only
 * dunder rule reports through the direct call. */
bool
rewrite_reflected_dispatch(tc_t *tc, velo_ast_node_t *node,
                           velo_reflected_kind_t kind, type_t l, type_t r,
                           type_t *out)
{
    static const char *const k_dunder[] = {
        [VELO_REFLECTED_GT] = "__lt__",
        [VELO_REFLECTED_GE] = "__le__",
        [VELO_REFLECTED_IN] = "__contains__",
    };
    const char *dunder = k_dunder[kind];
    if (dunder_has_mut_param(r.sdecl, dunder, (uint32_t)strlen(dunder))) {
        return false;
    }
    if (kind == VELO_REFLECTED_IN && !contains_arg_fits(tc, r, l)) {
        return false;
    }
    const char *callee = NULL;
    switch (kind) {
    case VELO_REFLECTED_GT:
        callee = prelude_helper_callee(tc, VELO_PRELUDE_HELPER(gt_dispatch),
                                       "_gt_dispatch");
        break;
    case VELO_REFLECTED_GE:
        callee = prelude_helper_callee(tc, VELO_PRELUDE_HELPER(ge_dispatch),
                                       "_ge_dispatch");
        break;
    case VELO_REFLECTED_IN:
        callee = prelude_helper_callee(
            tc, VELO_PRELUDE_HELPER(contains_dispatch), "_contains_dispatch");
        break;
    }
    uint16_t pm = 0;
    if (callee == NULL && tc_prelude_mod(tc, &pm)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: '%s' needs the prelude's dispatch helper; the "
                "loader did not read it",
                dunder);
        *out = scalar(TY_BOOL);
        return true;
    }
    if (callee == NULL) {
        return false;
    }
    *out = rewrite_prelude_call2(tc, node, callee, false, l, r);
    return true;
}

/* A STRING literal from @p raw (the UNQUOTED content): the lexeme it stores
 * includes the surrounding quotes, like every STRING node's, and is owned by
 * the program (it exists in no source file). A struct/field name is identifiers
 * and punctuation, so nothing in it needs escaping. NULL on OOM. */
velo_ast_node_t *
derive_string(tc_t *tc, const velo_ast_node_t *at, const char *raw,
              size_t raw_len)
{
    size_t qn = raw_len + 2;
    char *q = malloc(qn + 1);
    if (q == NULL) {
        return NULL;
    }
    q[0] = '"';
    memcpy(q + 1, raw, raw_len);
    q[qn - 1] = '"';
    q[qn] = '\0';
    const char *owned =
        velo_ast_own_text((velo_ast_node_t *)tc->program, q, qn);
    free(q);
    if (owned == NULL) {
        return NULL;
    }
    velo_ast_node_t *n = derive_node(VELO_AST_STRING, at);
    if (n != NULL) {
        n->text = owned;
        n->text_len = (uint32_t)qn;
    }
    return n;
}

/* A STRING literal holding @p a, @p b and @p c joined (each UNQUOTED and
 * needing no escaping, as derive_string's). NULL on OOM. */
velo_ast_node_t *
derive_string3(tc_t *tc, const velo_ast_node_t *at, const char *a, size_t alen,
               const char *b, size_t blen, const char *c, size_t clen)
{
    size_t n = alen + blen + clen;
    char *buf = malloc(n > 0 ? n : 1);
    if (buf == NULL) {
        return NULL;
    }
    memcpy(buf, a, alen);
    memcpy(buf + alen, b, blen);
    memcpy(buf + alen + blen, c, clen);
    velo_ast_node_t *lit = derive_string(tc, at, buf, n);
    free(buf);
    return lit;
}

/* `a + b` (string concat), TAKING OWNERSHIP of both operands — freed on its own
 * OOM so the caller has a single dangling-free cleanup. */
static velo_ast_node_t *
derive_plus(const velo_ast_node_t *at, velo_ast_node_t *a, velo_ast_node_t *b)
{
    velo_ast_node_t *n = derive_node(VELO_AST_BINARY, at);
    if (n == NULL) {
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    n->op = VELO_TOK_PLUS;
    n->a = a;
    n->b = b;
    return n;
}

/* `str(self.<field>)` — the piece a `__str__` renders each field with. */
velo_ast_node_t *
derive_field_access(const velo_ast_node_t *at, const char *recv_lex,
                    uint32_t recv_len, const velo_ast_node_t *field)
{
    velo_ast_node_t *recv =
        derive_named(VELO_AST_IDENT, at, recv_lex, recv_len);
    if (recv == NULL) {
        return NULL;
    }
    velo_ast_node_t *attr = derive_node(VELO_AST_ATTR, at);
    if (attr == NULL) {
        velo_ast_free(recv);
        return NULL;
    }
    attr->a = recv;
    attr->text = field->text; /* borrow the field name (a source slice) */
    attr->text_len = field->text_len;
    return attr;
}

/* `str(self.<field>)` — the piece a `__str__` renders each field with. */
static velo_ast_node_t *
derive_str_of_field(const velo_ast_node_t *at, const char *self_lex,
                    const char *str_lex, const velo_ast_node_t *field)
{
    velo_ast_node_t *attr = derive_field_access(at, self_lex, 4, field);
    if (attr == NULL) {
        return NULL;
    }
    velo_ast_node_t *callee = derive_named(VELO_AST_IDENT, at, str_lex, 3);
    if (callee == NULL) {
        velo_ast_free(attr);
        return NULL;
    }
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, at);
    if (call == NULL) {
        velo_ast_free(attr);
        velo_ast_free(callee);
        return NULL;
    }
    call->a = callee;
    velo_ast_pin_builtin_callee(callee); /* not user-shadowable */
    if (!ast_items_append(&call->items, attr)) {
        velo_ast_free(attr);
        velo_ast_free(call); /* frees callee via `a` */
        return NULL;
    }
    return call;
}

/* A binary node `a <op> b`, TAKING OWNERSHIP of both (freed on its own OOM). */
velo_ast_node_t *
derive_binary(const velo_ast_node_t *at, velo_token_kind_t op,
              velo_ast_node_t *a, velo_ast_node_t *b)
{
    velo_ast_node_t *n = derive_node(VELO_AST_BINARY, at);
    if (n == NULL) {
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    n->op = op;
    n->a = a;
    n->b = b;
    return n;
}

/* A bool literal. */
static velo_ast_node_t *
derive_bool(const velo_ast_node_t *at, bool value)
{
    velo_ast_node_t *n = derive_node(VELO_AST_BOOL, at);
    if (n != NULL) {
        n->flag = value;
    }
    return n;
}

/* The struct's OWN type, as an annotation: `Name` for a plain struct, or
 * `Name[T, …]` for a generic one (each type arg borrows the type parameter's
 * name, so `subst_tparams` specialises it per clone — the same way `self` is
 * typed). For a method's `other` parameter. NULL on OOM. */
velo_ast_node_t *
derive_struct_type(const velo_ast_node_t *at, const velo_ast_node_t *sdecl)
{
    velo_ast_node_t *t =
        derive_named(VELO_AST_TYPE, at, sdecl->text, sdecl->text_len);
    if (t == NULL) {
        return NULL;
    }
    if (sdecl->c != NULL) {
        for (size_t i = 0; i < sdecl->c->items.count; i++) {
            const velo_ast_node_t *p = sdecl->c->items.items[i];
            velo_ast_node_t *arg =
                derive_named(VELO_AST_TYPE, at, p->text, p->text_len);
            if (arg == NULL || !ast_items_append(&t->items, arg)) {
                velo_ast_free(arg);
                velo_ast_free(t);
                return NULL;
            }
        }
    }
    return t;
}

/* Ensure @p sdecl has a method container and append @p method
 * (prog_owned=false, so it frees as an ordinary child). On failure the caller
 * frees @p method. Marks the method DERIVED — the injection survives a failed
 * check on this AST, and the mark is what lets the duplicate guards succeed
 * idempotently on the next check instead of blaming the user (see ast.h). */
bool
derive_inject(velo_ast_node_t *sdecl, velo_ast_node_t *method)
{
    method->derived = true;
    if (sdecl->b == NULL) {
        velo_ast_node_t *container = derive_node(VELO_AST_BLOCK, sdecl);
        if (container == NULL) {
            return false;
        }
        sdecl->b = container;
    }
    return ast_items_append(&sdecl->b->items, method);
}

/* ---- statement-level derive combinators (the `__iter__` body) -------------
 *
 * `__str__` / `__eq__` are each a single expression, so they are assembled with
 * a hand-written cleanup path per node. A synthesized `__iter__` is a dozen
 * STATEMENTS deep in nesting, and that style does not scale: every intermediate
 * needs its own local and its own `goto fail` arm.
 *
 * So these combinators are NULL-PROPAGATING — an operand that is NULL frees the
 * siblings and yields NULL, which the next combinator up propagates in turn.
 * That makes a whole nested statement safe to write as one expression and check
 * ONCE, at the top. Every one of them TAKES OWNERSHIP of its operands (freeing
 * them on any failure), so a NULL anywhere leaks nothing.
 */

/* An IDENT naming an already-interned lexeme. */
velo_ast_node_t *
derive_ident(const velo_ast_node_t *at, const char *lex, uint32_t len)
{
    return derive_named(VELO_AST_IDENT, at, lex, len);
}

/* An INT literal for @p value. A literal carries its
 * SOURCE LEXEME (the node has no numeric slot), so the digits are interned on
 * the program's pool — they exist in no source file. */
velo_ast_node_t *
derive_int(tc_t *tc, const velo_ast_node_t *at, long long value)
{
    char buf[32];
    int n = snprintf(buf, sizeof buf, "%lld", value);
    if (n <= 0) {
        return NULL;
    }
    const char *lex =
        velo_ast_own_text((velo_ast_node_t *)tc->program, buf, (size_t)n);
    return lex != NULL ? derive_named(VELO_AST_INT, at, lex, (uint32_t)n)
                       : NULL;
}

/* `a <op> b`. */
velo_ast_node_t *
derive_bin(const velo_ast_node_t *at, velo_token_kind_t op, velo_ast_node_t *a,
           velo_ast_node_t *b)
{
    if (a == NULL || b == NULL) {
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    return derive_binary(at, op, a, b);
}

/* `<op> a` — a prefix operator (`not a`). */
velo_ast_node_t *
derive_unary(const velo_ast_node_t *at, velo_token_kind_t op,
             velo_ast_node_t *a)
{
    velo_ast_node_t *n = a != NULL ? derive_node(VELO_AST_UNARY, at) : NULL;
    if (n == NULL) {
        velo_ast_free(a);
        return NULL;
    }
    n->op = op;
    n->a = a;
    return n;
}

/* `<base>[<idx>]`. */
velo_ast_node_t *
derive_index(const velo_ast_node_t *at, velo_ast_node_t *base,
             velo_ast_node_t *idx)
{
    velo_ast_node_t *n =
        base != NULL && idx != NULL ? derive_node(VELO_AST_INDEX, at) : NULL;
    if (n == NULL) {
        velo_ast_free(base);
        velo_ast_free(idx);
        return NULL;
    }
    n->a = base;
    n->b = idx;
    return n;
}

/* `<base>[<idx0>, <idx1>]` — the two-argument multi-index:
 * the extra axis rides `items`, per `index_arg`/`index_arity`'s own
 * convention (index 0 in `b`, the rest in `items`). */
velo_ast_node_t *
derive_index2(const velo_ast_node_t *at, velo_ast_node_t *base,
              velo_ast_node_t *idx0, velo_ast_node_t *idx1)
{
    velo_ast_node_t *n = derive_index(at, base, idx0);
    if (n == NULL || idx1 == NULL || !ast_items_append(&n->items, idx1)) {
        velo_ast_free(idx1);
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* `<target> = <value>`. */
velo_ast_node_t *
derive_assign(const velo_ast_node_t *at, velo_ast_node_t *target,
              velo_ast_node_t *value)
{
    velo_ast_node_t *n = target != NULL && value != NULL
                             ? derive_node(VELO_AST_ASSIGN, at)
                             : NULL;
    if (n == NULL) {
        velo_ast_free(target);
        velo_ast_free(value);
        return NULL;
    }
    n->op = VELO_TOK_ASSIGN;
    n->a = target;
    n->b = value;
    return n;
}

/* `<recv>.<name>(<arg>)`; @p arg NULL means a nullary call. Because NULL is the
 * failure signal, a nullary call is asked for with @p nullary. */
velo_ast_node_t *
derive_method_call(const velo_ast_node_t *at, velo_ast_node_t *recv,
                   const char *name_lex, uint32_t name_len,
                   velo_ast_node_t *arg, bool nullary)
{
    velo_ast_node_t *attr =
        recv != NULL && (nullary || arg != NULL)
            ? derive_named(VELO_AST_ATTR, at, name_lex, name_len)
            : NULL;
    velo_ast_node_t *call =
        attr != NULL ? derive_node(VELO_AST_CALL, at) : NULL;
    if (call == NULL) {
        velo_ast_free(attr);
        velo_ast_free(recv);
        velo_ast_free(arg);
        return NULL;
    }
    attr->a = recv;
    call->a = attr;
    if (!nullary && !ast_items_append(&call->items, arg)) {
        velo_ast_free(arg);
        velo_ast_free(call);
        return NULL;
    }
    return call;
}

/* `<fn>(<arg>)` — a one-argument call over a bare name (`len(xs)`). @p pin
 * marks the callee as the BUILTIN of that name; pass false only
 * for a call to a user/minted task. */
velo_ast_node_t *
derive_call1(const velo_ast_node_t *at, const char *fn_lex, uint32_t fn_len,
             velo_ast_node_t *arg, bool pin)
{
    velo_ast_node_t *callee =
        arg != NULL ? derive_named(VELO_AST_IDENT, at, fn_lex, fn_len) : NULL;
    velo_ast_node_t *call =
        callee != NULL ? derive_node(VELO_AST_CALL, at) : NULL;
    if (call == NULL) {
        velo_ast_free(callee);
        velo_ast_free(arg);
        return NULL;
    }
    call->a = callee;
    if (pin) {
        velo_ast_pin_builtin_callee(callee);
    }
    if (!ast_items_append(&call->items, arg)) {
        velo_ast_free(arg);
        velo_ast_free(call);
        return NULL;
    }
    return call;
}

/* `<fn>(<arg>)` where <fn> is a BUILTIN (`len`, `id`, `range`, the fault
 * native): pinned, so no user binding of that name can capture it. */
velo_ast_node_t *
derive_builtin_call(const velo_ast_node_t *at, const char *fn_lex,
                    uint32_t fn_len, velo_ast_node_t *arg)
{
    return derive_call1(at, fn_lex, fn_len, arg, true);
}

/* `while <cond>:` over @p body. */
velo_ast_node_t *
derive_while(const velo_ast_node_t *at, velo_ast_node_t *cond,
             velo_ast_node_t *body)
{
    velo_ast_node_t *n =
        cond != NULL && body != NULL ? derive_node(VELO_AST_WHILE, at) : NULL;
    if (n == NULL) {
        velo_ast_free(cond);
        velo_ast_free(body);
        return NULL;
    }
    n->a = cond;
    n->b = body;
    return n;
}

/* `if <cond>:` with an optional `else:` (@p else_blk may legitimately be
 * NULL, so its absence is spelled by @p has_else). */
velo_ast_node_t *
derive_if(const velo_ast_node_t *at, velo_ast_node_t *cond,
          velo_ast_node_t *then_blk, velo_ast_node_t *else_blk, bool has_else)
{
    velo_ast_node_t *n =
        cond != NULL && then_blk != NULL && (!has_else || else_blk != NULL)
            ? derive_node(VELO_AST_IF, at)
            : NULL;
    if (n == NULL) {
        velo_ast_free(cond);
        velo_ast_free(then_blk);
        velo_ast_free(else_blk);
        return NULL;
    }
    n->a = cond;
    n->b = then_blk;
    n->c = else_blk;
    return n;
}

/* `[mut ]<name>: <type> = <init>`. Locals are IMMUTABLE by default, so anything
 * the traversal reassigns must be built with @p is_mut. */
velo_ast_node_t *
derive_let(const velo_ast_node_t *at, const char *name_lex, uint32_t name_len,
           velo_ast_node_t *type, velo_ast_node_t *init, bool is_mut)
{
    velo_ast_node_t *n =
        type != NULL && init != NULL
            ? derive_named(VELO_AST_LET, at, name_lex, name_len)
            : NULL;
    if (n == NULL) {
        velo_ast_free(type);
        velo_ast_free(init);
        return NULL;
    }
    n->a = type;
    n->b = init;
    n->flag = is_mut;
    return n;
}

/* `List[<elem>]` as an annotation. */
velo_ast_node_t *
derive_list_type(const velo_ast_node_t *at, const char *list_lex,
                 velo_ast_node_t *elem)
{
    velo_ast_node_t *t =
        elem != NULL ? derive_named(VELO_AST_TYPE, at, list_lex, 4) : NULL;
    if (t == NULL || !ast_items_append(&t->items, elem)) {
        velo_ast_free(elem);
        velo_ast_free(t);
        return NULL;
    }
    return t;
}

/* An empty `[]` literal — typed by the annotation it is bound through. */
velo_ast_node_t *
derive_empty_list(const velo_ast_node_t *at)
{
    return derive_node(VELO_AST_LIST, at);
}

/* An expression in STATEMENT position (`stack.append(x)`). The wrapper is not
 * cosmetic: every backend dispatches statements on the node kind, so a bare
 * CALL spliced into a block is a node they have no statement lowering for. */
velo_ast_node_t *
derive_expr_stmt(const velo_ast_node_t *at, velo_ast_node_t *expr)
{
    velo_ast_node_t *n =
        expr != NULL ? derive_node(VELO_AST_EXPR_STMT, at) : NULL;
    if (n == NULL) {
        velo_ast_free(expr);
        return NULL;
    }
    n->a = expr;
    return n;
}

/* `return <expr>`. */
velo_ast_node_t *
derive_return(const velo_ast_node_t *at, velo_ast_node_t *expr)
{
    velo_ast_node_t *n = expr != NULL ? derive_node(VELO_AST_RETURN, at) : NULL;
    if (n == NULL) {
        velo_ast_free(expr);
        return NULL;
    }
    n->a = expr;
    return n;
}

/* Append @p stmt to @p block, taking ownership of @p stmt either way. A NULL
 * @p block or @p stmt reports false, so a whole body can be assembled with
 * `ok = ok && derive_stmt(...)` and checked once. */
bool
derive_stmt(velo_ast_node_t *block, velo_ast_node_t *stmt)
{
    if (block == NULL || stmt == NULL ||
        !ast_items_append(&block->items, stmt)) {
        velo_ast_free(stmt);
        return false;
    }
    return true;
}

/* Replace every bare `self` IDENT in @p slot's subtree with a CLONE of @p base
 * .
 * The NODE-level twin of subst_self, which rewrites a lexeme. A lexeme is
 * enough when the substitute is a NAME (the pattern form's `as p`); an
 * assignment target's base is an expression — `b.r`, `xs[0]`, `self` — so the
 * node itself has to go. Safe for the same reason subst_self is: a predicate
 * is a call-free constant expression, so `self` occurs only as a plain IDENT.
 * false on OOM. */
static velo_ast_visit_t
subst_self_expr_visit(velo_ast_node_t **slot, void *ctx)
{
    if (!node_is_self(*slot)) {
        return VELO_AST_VISIT_DESCEND;
    }
    velo_ast_node_t *c = velo_ast_clone((const velo_ast_node_t *)ctx);
    if (c == NULL) {
        return VELO_AST_VISIT_STOP;
    }
    velo_ast_free(*slot);
    *slot = c;
    return VELO_AST_VISIT_SKIP;
}

static bool
subst_self_expr(velo_ast_node_t **slot, const velo_ast_node_t *base)
{
    return !velo_ast_visit_slots(slot, subst_self_expr_visit, (void *)base);
}

/* THE MUTATION CHECK POINT. Splice
 *
 *     if not (<sd's predicate, `self` -> <base>>):
 *         <hidden fault>("<Name>")
 *
 * for a write through @p base (splice_invariant_check puts it right after
 * the assignment, append_invariant_check after a whole destructuring).
 *
 * AFTER THE WRITE, not before, and that is a deliberate semantic rather than
 * an implementation convenience: a pre-check would need the post-write value
 * the language has no way to spell, and the "would this write break it?"
 * question is not one an arbitrary `+=` can be asked. So the object HOLDS the
 * broken value at fault time — documented in docs/lang/README.md, because a
 * `defer` running on the way out can observe it.
 *
 * A FAULT, not a `! RefineError`, and this is construction can
 * fail on data the program did not choose, so it hands back a value the caller
 * must handle; a WRITE that breaks the invariant is the program contradicting
 * itself, and there is nothing for a caller to do about it.
 *
 * POSITION-STAMPED FROM THE ASSIGNMENT, so the fault and any diagnostic about
 * the spliced code point at the line the user wrote. Every node is derived
 * from @p stmt for that reason, not from the declaration the predicate came
 * from — a mistake here reports a fault against a struct declaration in
 * another file.
 *
 * ONE STATEMENT, so no scope is introduced and the splice is legal wherever an
 * assignment is: an `if` whose body is one expression statement. NULL on OOM
 * (failed). */
static velo_ast_node_t *
invariant_check_node(tc_t *tc, const velo_ast_node_t *stmt,
                     const velo_ast_node_t *sd, const velo_ast_node_t *base)
{
    static const char fault[] = VELO_LANG_NATIVE_INVARIANT_FAULT;
    const char *fault_lex = velo_ast_own_text((velo_ast_node_t *)tc->program,
                                              fault, sizeof(fault) - 1);
    velo_ast_node_t *pred = velo_ast_clone(struct_invariant(sd));
    if (pred != NULL && !subst_self_expr(&pred, base)) {
        velo_ast_free(pred);
        pred = NULL;
    }
    /* NULL-PROPAGATING throughout (the combinators' contract: each takes
     * ownership of its operands and frees them on any failure), so there is
     * one cleanup arm and no operand is freed twice. The argument is built
     * INSIDE the call for that reason — derive_builtin_call frees it. */
    velo_ast_node_t *call =
        fault_lex != NULL ? derive_builtin_call(
                                stmt, fault_lex, (uint32_t)(sizeof(fault) - 1),
                                derive_string(tc, stmt, sd->text, sd->text_len))
                          : NULL;
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, stmt);
    if (!derive_stmt(body, derive_expr_stmt(stmt, call))) {
        /* Nothing has taken `body` or `pred` yet — the ONE arm that frees
         * them itself. */
        velo_ast_free(body);
        velo_ast_free(pred);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return NULL;
    }
    velo_ast_node_t *chk = derive_if(
        stmt, derive_unary(stmt, VELO_TOK_KW_NOT, pred), body, NULL, false);
    if (chk == NULL) {
        /* derive_if freed the condition (and with it `pred`) and `body`. */
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
    }
    return chk;
}

/* Splice the re-test of @p sd's invariant into @p block right after the
 * assignment at @p at. false on OOM (failed). */
bool
splice_invariant_check(tc_t *tc, velo_ast_node_t *block, size_t at,
                       const velo_ast_node_t *sd, const velo_ast_node_t *base)
{
    velo_ast_node_t *stmt = block->items.items[at];
    velo_ast_node_t *chk = invariant_check_node(tc, stmt, sd, base);
    if (chk == NULL) {
        return false;
    }
    /* Open a one-slot hole after @p at — the same grow / memmove the `@if`
     * expansion above uses, and the void casts are explicit for the reason
     * that one's are (clang-tidy flags a multilevel void*<->T** conversion). */
    size_t need = block->items.count + 1;
    if (need > block->items.cap) {
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)block->items.items, need * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            velo_ast_free(chk);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
            return false;
        }
        block->items.items = grown;
        block->items.cap = need;
    }
    memmove((void *)&block->items.items[at + 2],
            (const void *)&block->items.items[at + 1],
            (block->items.count - at - 1) * sizeof(velo_ast_node_t *));
    block->items.items[at + 1] = chk;
    block->items.count = need;
    /* NOT handed to the program's expansion pool, unlike the constructor mints
     * of slice 4b-1: this node is an ordinary STATEMENT inside a task body,
     * which every free that reaches the body already walks. The pool exists
     * for a node the MERGED program's shallow free would otherwise miss — a
     * top-level declaration — and adding this one would need prog_owned set
     * too, or the block and the pool would each free it. */
    return true;
}

/* The re-test of @p sd's invariant through @p base, stamped from @p stamp
 * and appended as @p block's last statement: a destructuring or chained
 * store re-tests once, after all of its stores (append_unpack_invariants).
 * false on OOM (failed). */
bool
append_invariant_check(tc_t *tc, velo_ast_node_t *block,
                       const velo_ast_node_t *stamp, const velo_ast_node_t *sd,
                       const velo_ast_node_t *base)
{
    velo_ast_node_t *chk = invariant_check_node(tc, stamp, sd, base);
    if (chk == NULL) {
        return false;
    }
    if (!ast_items_append(&block->items, chk)) {
        velo_ast_free(chk);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stamp, "out of memory");
        return false;
    }
    return true;
}

/* Build and inject a `__str__` for @p sdecl:
 *   def __str__(self) -> str:
 *       return "<Name>(" + str(self.f0) + ", " + str(self.f1) + … + ")"
 * The field list is in hand, so the body is emitted unrolled — no `@for`, no
 * runtime separator flag. A field the `str` builtin cannot render fails the
 * check; for a CONCRETE struct we pre-check and name it, for a GENERIC one the
 * field type is abstract, so the per-clone check catches a non-strable
 * instantiation the same way any generic body defers. */
static velo_error_code_t
synthesize_str_method(tc_t *tc, velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *existing = method_lookup(sdecl, "__str__", 7);
    if (existing != NULL) {
        /* DERIVED = a previous check of this same AST injected it (any caller
         * may check one tree twice — the VM-oracle-then-codegen path does).
         * Succeed idempotently, or the guard reports this fake conflict
         * instead of whatever actually failed the first check. */
        if (existing->derived) {
            return VELO_SUCCESS;
        }
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, sdecl,
            "'@derive[str]' on '%.*s': it already declares __str__ — remove "
            "one",
            (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    bool generic = velo_ast_decl_is_generic(sdecl);
    if (!generic) {
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            type_t ft = tc_field_type(tc, f);
            /* type_is_strable is the str() builtin's own set (one copy,
             * typecheck_sig.c); an enum is admitted here too: every enum
             * renders through str()'s enum arm. */
            if (!type_is_strable(ft) && ft.kind != TY_ENUM) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                        "'@derive[str]' on '%.*s': field '%.*s' of type %s "
                        "cannot be rendered",
                        (int)sdecl->text_len, sdecl->text, (int)f->text_len,
                        f->text, tn(ft));
                return VELO_ERROR_LANG_TYPE;
            }
        }
    }

    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const char *self_lex = velo_ast_own_text(prog, "self", 4);
    const char *str_lex = velo_ast_own_text(prog, "str", 3);
    const char *name_lex = velo_ast_own_text(prog, "__str__", 7);
    static const char doc[] = "\"\"\"Rendered by @derive[str].\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    if (self_lex == NULL || str_lex == NULL || name_lex == NULL ||
        doc_lex == NULL) {
        goto oom;
    }

    /* The opening literal is "<Name>(". */
    velo_ast_node_t *expr = NULL;
    {
        size_t open_len = (size_t)sdecl->text_len + 1;
        char *open = malloc(open_len + 1);
        if (open == NULL) {
            goto oom;
        }
        memcpy(open, sdecl->text, sdecl->text_len);
        open[sdecl->text_len] = '(';
        open[open_len] = '\0';
        expr = derive_string(tc, sdecl, open, open_len);
        free(open);
        if (expr == NULL) {
            goto oom;
        }
    }
    for (size_t i = 0; i < sdecl->items.count; i++) {
        if (i > 0) {
            velo_ast_node_t *sep = derive_string(tc, sdecl, ", ", 2);
            if (sep == NULL) {
                velo_ast_free(expr);
                goto oom;
            }
            expr = derive_plus(sdecl, expr, sep); /* frees both on OOM */
            if (expr == NULL) {
                goto oom;
            }
        }
        velo_ast_node_t *piece = derive_str_of_field(sdecl, self_lex, str_lex,
                                                     sdecl->items.items[i]);
        if (piece == NULL) {
            velo_ast_free(expr);
            goto oom;
        }
        expr = derive_plus(sdecl, expr, piece);
        if (expr == NULL) {
            goto oom;
        }
    }
    {
        velo_ast_node_t *close = derive_string(tc, sdecl, ")", 1);
        if (close == NULL) {
            velo_ast_free(expr);
            goto oom;
        }
        expr = derive_plus(sdecl, expr, close);
        if (expr == NULL) {
            goto oom;
        }
    }

    velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, sdecl);
    if (ret == NULL) {
        velo_ast_free(expr);
        goto oom;
    }
    ret->a = expr;
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, sdecl);
    if (body == NULL) {
        velo_ast_free(ret);
        goto oom;
    }
    if (!ast_items_append(&body->items, ret)) {
        velo_ast_free(ret);
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *rettype = derive_named(VELO_AST_TYPE, sdecl, str_lex, 3);
    if (rettype == NULL) {
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *self_param =
        derive_named(VELO_AST_PARAM, sdecl, self_lex, 4);
    if (self_param == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        goto oom;
    }
    self_param->aux = VELO_AST_PARAM_NORMAL;

    velo_ast_node_t *method =
        derive_named(VELO_AST_TASK_DECL, sdecl, name_lex, 7);
    if (method == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        goto oom;
    }
    method->a = rettype;
    method->b = body;
    method->doc = doc_lex;
    method->doc_len = (uint32_t)(sizeof(doc) - 1);
    if (!ast_items_append(&method->items, self_param)) {
        velo_ast_free(self_param);
        velo_ast_free(method); /* frees rettype (a) and body (b) */
        goto oom;
    }

    if (!derive_inject(sdecl, method)) {
        velo_ast_free(method);
        goto oom;
    }
    return VELO_SUCCESS;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sdecl, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Build and inject a structural `__eq__` for @p sdecl:
 *   def __eq__(self, other: <S>) -> bool:
 *       return self.f0 == other.f0 and self.f1 == other.f1 and …
 * (zero fields -> `return true`). Each `self.fN == other.fN` is an ordinary
 * `==`; the checker later rewrites it to a nested `__eq__` call when the field
 * is itself a struct that defines one — so structural equality is recursive for
 * derived nested structs, and identity otherwise. A field with no equality
 * (list/dict/set/tuple/file/socket/chan/function) fails: named for a concrete
 * struct here, caught per-clone for a generic one. */
static velo_error_code_t
synthesize_eq_method(tc_t *tc, velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *existing = method_lookup(sdecl, "__eq__", 6);
    if (existing != NULL) {
        /* A previous check's own injection — succeed idempotently (see the
         * __str__ guard). */
        if (existing->derived) {
            return VELO_SUCCESS;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[eq]' on '%.*s': it already declares __eq__ — remove "
                "one",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    bool generic = velo_ast_decl_is_generic(sdecl);
    if (!generic) {
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            type_t ft = tc_field_type(tc, f);
            /* an optional compares like its payload (tc_optional_eq) */
            type_t held =
                ft.kind == TY_OPTIONAL && ft.elem != NULL ? *ft.elem : ft;
            if (eq_class(held) == 0 && ft.kind != TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                        "'@derive[eq]' on '%.*s': field '%.*s' of type %s has "
                        "no equality",
                        (int)sdecl->text_len, sdecl->text, (int)f->text_len,
                        f->text, tn(ft));
                return VELO_ERROR_LANG_TYPE;
            }
        }
    }

    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const char *self_lex = velo_ast_own_text(prog, "self", 4);
    const char *other_lex = velo_ast_own_text(prog, "other", 5);
    const char *name_lex = velo_ast_own_text(prog, "__eq__", 6);
    const char *bool_lex = velo_ast_own_text(prog, "bool", 4);
    static const char doc[] = "\"\"\"Rendered by @derive[eq].\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    if (self_lex == NULL || other_lex == NULL || name_lex == NULL ||
        bool_lex == NULL || doc_lex == NULL) {
        goto oom;
    }

    /* The body: fold the field comparisons with `and`, seeded with `true` so a
     * field-less struct is simply equal. */
    velo_ast_node_t *expr = derive_bool(sdecl, true);
    if (expr == NULL) {
        goto oom;
    }
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        velo_ast_node_t *ls = derive_field_access(sdecl, self_lex, 4, f);
        velo_ast_node_t *rs =
            ls != NULL ? derive_field_access(sdecl, other_lex, 5, f) : NULL;
        if (rs == NULL) {
            velo_ast_free(ls);
            velo_ast_free(expr);
            goto oom;
        }
        velo_ast_node_t *feq = derive_binary(sdecl, VELO_TOK_EQ, ls, rs);
        if (feq == NULL) {
            velo_ast_free(expr);
            goto oom;
        }
        expr = derive_binary(sdecl, VELO_TOK_KW_AND, expr, feq);
        if (expr == NULL) {
            goto oom;
        }
    }

    velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, sdecl);
    if (ret == NULL) {
        velo_ast_free(expr);
        goto oom;
    }
    ret->a = expr;
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, sdecl);
    if (body == NULL) {
        velo_ast_free(ret);
        goto oom;
    }
    if (!ast_items_append(&body->items, ret)) {
        velo_ast_free(ret);
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *rettype = derive_named(VELO_AST_TYPE, sdecl, bool_lex, 4);
    if (rettype == NULL) {
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *self_param =
        derive_named(VELO_AST_PARAM, sdecl, self_lex, 4);
    if (self_param == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        goto oom;
    }
    self_param->aux = VELO_AST_PARAM_NORMAL;
    velo_ast_node_t *other_param =
        derive_named(VELO_AST_PARAM, sdecl, other_lex, 5);
    if (other_param == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        goto oom;
    }
    other_param->aux = VELO_AST_PARAM_NORMAL;
    other_param->a = derive_struct_type(sdecl, sdecl); /* other: <S> */
    if (other_param->a == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        velo_ast_free(other_param);
        goto oom;
    }

    velo_ast_node_t *method =
        derive_named(VELO_AST_TASK_DECL, sdecl, name_lex, 6);
    if (method == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        velo_ast_free(other_param);
        goto oom;
    }
    method->a = rettype;
    method->b = body;
    method->doc = doc_lex;
    method->doc_len = (uint32_t)(sizeof(doc) - 1);
    if (!ast_items_append(&method->items, self_param)) {
        velo_ast_free(self_param);
        velo_ast_free(other_param);
        velo_ast_free(method); /* frees rettype (a) and body (b) */
        goto oom;
    }
    if (!ast_items_append(&method->items, other_param)) {
        velo_ast_free(other_param);
        velo_ast_free(method); /* frees self_param (items[0]), rettype, body */
        goto oom;
    }

    if (!derive_inject(sdecl, method)) {
        velo_ast_free(method);
        goto oom;
    }
    return VELO_SUCCESS;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sdecl, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Whether a field TYPE can be hashed by a derived `__hash__` — a hashable
 * scalar (int/bool/char/enum/str). A FLOAT is excluded (unhashable, like a set
 * element) and so is every by-reference type (struct/list/dict/set/tuple/…):
 * nesting the hash through a field's own `__hash__` is a follow-up, so those
 * need a hand-written `__hash__` for now. */
static bool
type_is_hashable_field(type_t t)
{
    return t.kind == TY_INT || t.kind == TY_BOOL || t.kind == TY_CHAR ||
           t.kind == TY_ENUM || t.kind == TY_STRING;
}

const velo_ast_node_t *
derive_hash_blocker(tc_t *tc, const velo_ast_node_t *sdecl, const type_t *args,
                    type_t *out_type)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        const velo_ast_node_t *saved_scope = tc->tparam_scope;
        tc->tparam_scope = sdecl->c; /* a template's `T` is a type variable */
        type_t ft = tc_field_type(tc, f);
        tc->tparam_scope = saved_scope;
        if (ft.kind == TY_VAR && args != NULL && sdecl->c != NULL &&
            ft.sdecl != NULL) {
            /* a bare type-parameter field takes its instantiation's type */
            for (size_t k = 0; k < sdecl->c->items.count && k < 2; k++) {
                const velo_ast_node_t *p = sdecl->c->items.items[k];
                if (p->text_len == ft.sdecl->text_len &&
                    memcmp(p->text, ft.sdecl->text, p->text_len) == 0) {
                    ft = args[k];
                    break;
                }
            }
        }
        if (!type_is_hashable_field(ft) && ft.kind != TY_ANY &&
            ft.kind != TY_VAR) {
            *out_type = ft;
            return f;
        }
    }
    return NULL;
}

void
prune_underivable_hash(tc_t *tc, velo_ast_node_t *clone)
{
    if (clone->b == NULL) {
        return;
    }
    for (size_t m = 0; m < clone->b->items.count; m++) {
        velo_ast_node_t *cm = clone->b->items.items[m];
        type_t ft;
        if (cm->kind != VELO_AST_TASK_DECL || !cm->derived ||
            cm->text_len != 8 || memcmp(cm->text, "__hash__", 8) != 0 ||
            derive_hash_blocker(tc, clone, NULL, &ft) == NULL) {
            continue;
        }
        for (size_t k = m + 1; k < clone->b->items.count; k++) {
            clone->b->items.items[k - 1] = clone->b->items.items[k];
        }
        clone->b->items.count--;
        velo_ast_free(cm);
        return;
    }
}

/* `hash(self.<field>)` — the piece a derived `__hash__` folds each field with.
 * Like derive_str_of_field, but the callee is the 4-char `hash`. */
static velo_ast_node_t *
derive_hash_of_field(const velo_ast_node_t *at, const char *self_lex,
                     const char *hash_lex, const velo_ast_node_t *field)
{
    velo_ast_node_t *attr = derive_field_access(at, self_lex, 4, field);
    if (attr == NULL) {
        return NULL;
    }
    velo_ast_node_t *callee = derive_named(VELO_AST_IDENT, at, hash_lex, 4);
    if (callee == NULL) {
        velo_ast_free(attr);
        return NULL;
    }
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, at);
    if (call == NULL) {
        velo_ast_free(attr);
        velo_ast_free(callee);
        return NULL;
    }
    call->a = callee;
    velo_ast_pin_builtin_callee(callee); /* not user-shadowable */
    if (!ast_items_append(&call->items, attr)) {
        velo_ast_free(attr);
        velo_ast_free(call); /* frees callee via `a` */
        return NULL;
    }
    return call;
}

/* `@derive[hash]` builds a structural `__hash__` — the hashing half of the
 * set-element contract (pair it with `eq`). The body folds each field with
 * `acc * 31 + hash(self.f)`, seeded with a constant so a field-less struct
 * hashes to a fixed value. Built (not parsed) and injected before Pass 2, so it
 * is checked, monomorphized and lowered like a hand-written one — mirrors
 * synthesize_eq_method. */
static velo_error_code_t
synthesize_hash_method(tc_t *tc, velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *existing = method_lookup(sdecl, "__hash__", 8);
    if (existing != NULL) {
        /* A previous check's own injection — succeed idempotently. */
        if (existing->derived) {
            return VELO_SUCCESS;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[hash]' on '%.*s': it already declares __hash__ — "
                "remove one",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    bool generic = velo_ast_decl_is_generic(sdecl);
    if (!generic) {
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            type_t ft = tc_field_type(tc, f);
            if (!type_is_hashable_field(ft) && ft.kind != TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                        "'@derive[hash]' on '%.*s': field '%.*s' of type %s is "
                        "not hashable — a hashable field is int/bool/char/enum/"
                        "str (a float or a by-reference field needs a "
                        "hand-written __hash__)",
                        (int)sdecl->text_len, sdecl->text, (int)f->text_len,
                        f->text, tn(ft));
                return VELO_ERROR_LANG_TYPE;
            }
        }
    }

    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const char *self_lex = velo_ast_own_text(prog, "self", 4);
    const char *hash_lex = velo_ast_own_text(prog, "hash", 4);
    const char *name_lex = velo_ast_own_text(prog, "__hash__", 8);
    const char *int_lex = velo_ast_own_text(prog, "int", 3);
    static const char doc[] = "\"\"\"Rendered by @derive[hash].\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    if (self_lex == NULL || hash_lex == NULL || name_lex == NULL ||
        int_lex == NULL || doc_lex == NULL) {
        goto oom;
    }

    /* acc * 31 + hash(self.f) folded left to right, seeded with a constant. */
    velo_ast_node_t *expr = derive_int(tc, sdecl, 17);
    if (expr == NULL) {
        goto oom;
    }
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        velo_ast_node_t *hf =
            derive_hash_of_field(sdecl, self_lex, hash_lex, f);
        velo_ast_node_t *k = hf != NULL ? derive_int(tc, sdecl, 31) : NULL;
        if (k == NULL) {
            velo_ast_free(hf);
            velo_ast_free(expr);
            goto oom;
        }
        /* derive_binary takes ownership of both operands (freeing them on its
         * own OOM), so expr/k are dead after each call — null-safe on the next
         * line's failure. */
        velo_ast_node_t *mul = derive_binary(sdecl, VELO_TOK_STAR, expr, k);
        if (mul == NULL) {
            velo_ast_free(hf); /* derive_binary already freed expr and k */
            goto oom;
        }
        expr = derive_binary(sdecl, VELO_TOK_PLUS, mul, hf);
        if (expr == NULL) {
            goto oom;
        }
    }

    velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, sdecl);
    if (ret == NULL) {
        velo_ast_free(expr);
        goto oom;
    }
    ret->a = expr;
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, sdecl);
    if (body == NULL) {
        velo_ast_free(ret);
        goto oom;
    }
    if (!ast_items_append(&body->items, ret)) {
        velo_ast_free(ret);
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *rettype = derive_named(VELO_AST_TYPE, sdecl, int_lex, 3);
    if (rettype == NULL) {
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *self_param =
        derive_named(VELO_AST_PARAM, sdecl, self_lex, 4);
    if (self_param == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        goto oom;
    }
    self_param->aux = VELO_AST_PARAM_NORMAL;
    velo_ast_node_t *method =
        derive_named(VELO_AST_TASK_DECL, sdecl, name_lex, 8);
    if (method == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        goto oom;
    }
    method->a = rettype;
    method->b = body;
    method->doc = doc_lex;
    method->doc_len = (uint32_t)(sizeof(doc) - 1);
    if (!ast_items_append(&method->items, self_param)) {
        velo_ast_free(self_param);
        velo_ast_free(method); /* frees rettype (a) and body (b) */
        goto oom;
    }
    if (!derive_inject(sdecl, method)) {
        velo_ast_free(method);
        goto oom;
    }
    return VELO_SUCCESS;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sdecl, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Whether another type declaration of @p ed's module spells @p ed's name
 * (the loader refuses a second declaration of the same KIND only, so a
 * struct or protocol may share an enum's name). The minted task's
 * `v: <Enum>` could then name the other declaration, so the default text is
 * not minted. */
static bool
enum_name_shared(tc_t *tc, const velo_ast_node_t *ed)
{
    if (!tc_items_idx_sync(tc)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, ed, "out of memory");
        return true; /* mint nothing more on a failed check */
    }
    for (int e = tc_items_idx_next(tc, -1, ed->text, ed->text_len); e >= 0;
         e = tc_items_idx_next(tc, e, ed->text, ed->text_len)) {
        const velo_ast_node_t *d = tc->program->items.items[e];
        if (d != ed && d->mod_id == ed->mod_id &&
            (d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_PROTOCOL_DECL ||
             d->kind == VELO_AST_ENUM_DECL || d->kind == VELO_AST_SUM_DECL ||
             d->kind == VELO_AST_REFINE_DECL)) {
            return true;
        }
    }
    return false;
}

/* The `@derive[name]` / `@derive[str]` task's minted lexeme for @p edecl —
 * `<Enum>___I___name<module id>`, program-owned. Holds the reserved run, so no
 * user name can collide; it never re-lexes. NULL on OOM.
 *
 * The module id (and the reason it is not optional) belongs to
 * derived_task_lex; this is the enum family's one spelling of its role, for
 * the reason the refinement wrapper gives. */
const char *
enum_name_task_lex(tc_t *tc, const velo_ast_node_t *edecl)
{
    return derived_task_lex(tc, edecl, "name");
}

/* Which minted enum task synthesize_enum_name_task builds. */
typedef enum {
    ENAME_DERIVE, /* `@derive[name]` / `@derive[str]`: the text str() renders */
    ENAME_PLAIN,  /* an enum with no text of its own: `Color.GREEN` */
    ENAME_IDENT,  /* `.name`: the member's identifier, every enum */
} ename_t;

/* Build and inject a hidden member-name task for enum @p edecl:
 *   task <Enum>___I___name<mod>(v: <Enum>) -> str:   (ENAME_IDENT: ident)
 *       if v == <Enum>.M0: return "M0"   (PLAIN: "<Enum>.M0"; a str enum's
 *       …                                 DERIVE task: the declared text)
 *       return ""                        (PLAIN, IDENT: enum_default_text_tail)
 * An ordinary program task — appended to the PROGRAM (not the enum) and
 * given a signature, so the `str(v)` rewrite resolves it like any user
 * task; the if-chain and the string literals lower natively on both
 * backends. Re-checks re-sig it from the program items (Pass 1), and the
 * whole pass is skipped by program->flag, so no duplicate is injected. */
static velo_error_code_t
synthesize_enum_name_task(tc_t *tc, velo_ast_node_t *edecl, ename_t mode)
{
    const char *minted = mode == ENAME_IDENT
                             ? derived_task_lex(tc, edecl, "ident")
                             : enum_name_task_lex(tc, edecl);
    if (minted == NULL) {
        goto oom;
    }
    if (sig_lookup_any(tc, minted, (uint32_t)strlen(minted)) != NULL) {
        return VELO_SUCCESS; /* a previous check's injection */
    }
    {
        velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
        const char *v_lex = velo_ast_own_text(prog, "v", 1);
        const char *str_lex = velo_ast_own_text(prog, "str", 3);
        static const char doc[] =
            "\"\"\"A derived text of an enum value.\"\"\"";
        const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
        if (v_lex == NULL || str_lex == NULL || doc_lex == NULL) {
            goto oom;
        }
        velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, edecl);
        if (body == NULL) {
            goto oom;
        }
        for (size_t i = 0; i < edecl->items.count; i++) {
            const velo_ast_node_t *mem = edecl->items.items[i];
            velo_ast_node_t *vref = derive_ident(edecl, v_lex, 1);
            velo_ast_node_t *base =
                derive_ident(edecl, edecl->text, edecl->text_len);
            velo_ast_node_t *memref =
                derive_named(VELO_AST_ATTR, edecl, mem->text, mem->text_len);
            /* `@derive[str]` gives each member its OWN string; `@derive[name]`
             * renders the identifier. One synthesis, one literal that differs —
             * which is why a str enum needed no new rendering path, no new
             * rewrite of str(), and no change on either backend. */
            /* The member's declared string, or its identifier. derive_string
             * quotes what it is given and a STRING lexeme already carries its
             * quotes, so the declared one is passed with them stripped —
             * escapes inside survive untouched, since both sides are source
             * lexemes. */
            const velo_ast_node_t *sv =
                mode == ENAME_IDENT ? NULL : enum_member_string(mem);
            velo_ast_node_t *lit = NULL;
            if (sv != NULL) {
                lit = derive_string(tc, edecl, sv->text + 1, sv->text_len - 2);
            } else if (mode == ENAME_PLAIN) {
                lit = derive_string3(tc, edecl, edecl->text, edecl->text_len,
                                     ".", 1, mem->text, mem->text_len);
            } else {
                lit = derive_string(tc, edecl, mem->text, mem->text_len);
            }
            velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, edecl);
            velo_ast_node_t *then = derive_node(VELO_AST_BLOCK, edecl);
            velo_ast_node_t *arm = derive_node(VELO_AST_IF, edecl);
            if (vref == NULL || base == NULL || memref == NULL || lit == NULL ||
                ret == NULL || then == NULL || arm == NULL) {
                velo_ast_free(vref);
                velo_ast_free(base);
                velo_ast_free(memref);
                velo_ast_free(lit);
                velo_ast_free(ret);
                velo_ast_free(then);
                velo_ast_free(arm);
                velo_ast_free(body);
                goto oom;
            }
            memref->a = base;
            velo_ast_node_t *cond =
                derive_binary(edecl, VELO_TOK_EQ, vref, memref);
            if (cond == NULL) { /* derive_binary freed both on OOM */
                velo_ast_free(lit);
                velo_ast_free(ret);
                velo_ast_free(then);
                velo_ast_free(arm);
                velo_ast_free(body);
                goto oom;
            }
            ret->a = lit;
            if (!ast_items_append(&then->items, ret)) {
                velo_ast_free(ret);
                velo_ast_free(cond);
                velo_ast_free(then);
                velo_ast_free(arm);
                velo_ast_free(body);
                goto oom;
            }
            arm->a = cond;
            arm->b = then;
            if (!ast_items_append(&body->items, arm)) {
                velo_ast_free(arm);
                velo_ast_free(body);
                goto oom;
            }
        }
        if (mode != ENAME_DERIVE) {
            if (!enum_default_text_tail(tc, edecl, body, v_lex,
                                        mode == ENAME_IDENT)) {
                velo_ast_free(body);
                goto oom;
            }
        } else {
            velo_ast_node_t *fallback = derive_string(tc, edecl, "", 0);
            velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, edecl);
            if (fallback == NULL || ret == NULL) {
                velo_ast_free(fallback);
                velo_ast_free(ret);
                velo_ast_free(body);
                goto oom;
            }
            ret->a = fallback;
            if (!ast_items_append(&body->items, ret)) {
                velo_ast_free(ret);
                velo_ast_free(body);
                goto oom;
            }
        }
        velo_ast_node_t *rettype =
            derive_named(VELO_AST_TYPE, edecl, str_lex, 3);
        velo_ast_node_t *ptype =
            derive_named(VELO_AST_TYPE, edecl, edecl->text, edecl->text_len);
        velo_ast_node_t *param = derive_named(VELO_AST_PARAM, edecl, v_lex, 1);
        velo_ast_node_t *task = derive_named(VELO_AST_TASK_DECL, edecl, minted,
                                             (uint32_t)strlen(minted));
        if (rettype == NULL || ptype == NULL || param == NULL || task == NULL) {
            velo_ast_free(rettype);
            velo_ast_free(ptype);
            velo_ast_free(param);
            velo_ast_free(task);
            velo_ast_free(body);
            goto oom;
        }
        param->aux = VELO_AST_PARAM_NORMAL;
        param->a = ptype;
        task->a = rettype;
        task->b = body;
        task->doc = doc_lex;
        task->doc_len = (uint32_t)(sizeof(doc) - 1);
        task->derived = true;
        if (!ast_items_append(&task->items, param)) {
            velo_ast_free(param);
            velo_ast_free(task);
            goto oom;
        }
        if (!program_append(tc, prog, task)) {
            velo_ast_free(task);
            goto oom;
        }
        /* OWN THE SYNTHESIZED TASK IN THE EXPANSION POOL, exactly as a
         * monomorphized clone is owned (the two clone appenders both
         * velo_ast_own before program_append; this was the one appender that
         * did not). The MERGED program is freed SHALLOWLY on the loader path
         * — which every `velo prog.velo` run now takes — so a decl that only
         * items can reach is walked by no free at all: every `@derive`d
         * enum-name task LEAKED its whole subtree (45 allocations for one
         * enum, LSan on a fresh instrumented build — the reason
         * codegen_parity_asan looked green only on incrementally-built
         * trees). prog_owned keeps the deep-free path from freeing it twice.
         * An own() failure under OOM is deliberately not fatal — the
         * drop_generics arm, and for the same reason the clone appenders'
         * fatal arm does not apply: the task is already IN items (freeing it
         * here would dangle the program, where an unlinked clone can be
         * freed), the deep path still frees it, and the shallow path's
         * leak-under-OOM is the acceptable arm. */
        if (velo_ast_own(prog, task)) {
            task->prog_owned = true;
        }
        if (build_task_sig(tc, task) < 0) {
            return VELO_ERROR_LANG_TYPE; /* diag already set */
        }
        return VELO_SUCCESS;
    }
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, edecl, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

static void
synthesize_derived_methods_in(tc_t *tc)
{
    for (int i = 0; i < tc->nstructs && !tc->failed; i++) {
        velo_ast_node_t *sdecl = (velo_ast_node_t *)tc->structs[i];
        if (sdecl->flag) {
            continue; /* an opaque @extern struct: no fields, no derive (a bad
                         @derive on it is rejected in check_extern_struct) */
        }
        uint32_t mask = 0;
        velo_lang_eval_diag_t d = {0};
        if (velo_lang_meta_derives(sdecl, &mask, &d) != VELO_SUCCESS) {
            tc_fail(tc, d.error, sdecl, "%s", d.msg);
            return;
        }
        check_struct_method_attrs(tc, sdecl);
        hoist_static_methods(tc, sdecl);
        if (tc->failed) {
            return;
        }
        /* Validate `@edges` for ANY struct carrying it, not just one deriving a
         * traversal. The decorator is legitimately inert without
         * `@derive[iter]` — it declares a property of the TYPE, which
         * makes it meaningful on its own — but inert must not mean unchecked:
         * `@edges[typo]` would otherwise report nothing at all, which is the
         * silence this whole change exists to remove. */
        const velo_ast_node_t *edge_sel = velo_lang_meta_edges(sdecl);
        if (edge_sel != NULL && !iter_edges_ok(tc, sdecl, edge_sel)) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_STR) != 0) {
            if (synthesize_str_method(tc, sdecl) != VELO_SUCCESS) {
                return;
            }
        }
        if ((mask & VELO_LANG_META_DERIVE_EQ) != 0) {
            if (synthesize_eq_method(tc, sdecl) != VELO_SUCCESS) {
                return;
            }
        }
        if ((mask & VELO_LANG_META_DERIVE_HASH) != 0) {
            if (synthesize_hash_method(tc, sdecl) != VELO_SUCCESS) {
                return;
            }
        }
        /* The eq/hash consistency contract: a struct with BOTH __eq__ and
         * __hash__ must source them the SAME way — both @derive'd or both
         * hand-written. A derived half assumes field-wise structural semantics
         * a hand-written half needn't share, so mixing silently breaks `a == b
         * => hash(a) == hash(b)`. Both-derived is safe by construction;
         * both-hand-written is the programmer's own (unverifiable) contract.
         * The `derived` flag distinguishes the two sources. Checked here (after
         * synthesis) for EVERY struct, so a hand-written pair is covered too.
         */
        const velo_ast_node_t *eqm = method_lookup(sdecl, "__eq__", 6);
        const velo_ast_node_t *hashm = method_lookup(sdecl, "__hash__", 8);
        if (eqm != NULL && hashm != NULL && eqm->derived != hashm->derived) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'%.*s' mixes a derived and a hand-written __eq__/__hash__ — "
                "derive both (@derive[eq, hash]) or write both, so equal "
                "values hash equal",
                (int)sdecl->text_len, sdecl->text);
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_JSON) != 0 &&
            synthesize_json_struct(tc, sdecl) != VELO_SUCCESS) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_TOML) != 0 &&
            synthesize_toml_struct(tc, sdecl) != VELO_SUCCESS) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_CSV) != 0 &&
            synthesize_csv_struct(tc, sdecl) != VELO_SUCCESS) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_ITER) != 0) {
            bool post = (mask & VELO_LANG_META_DERIVE_POSTORDER) != 0;
            /* GRAPH (cycle-safe) is the DEFAULT; `tree` opts out of the
             * visited set for data known to be acyclic. */
            bool graph = (mask & VELO_LANG_META_DERIVE_TREE) == 0;
            /* Depth-first is the default; `bfs` selects level order. */
            bool bfs = (mask & VELO_LANG_META_DERIVE_BFS) != 0;
            if (synthesize_iter_method(tc, sdecl, post, graph, bfs) !=
                VELO_SUCCESS) {
                return;
            }
        }
    }
    /* `@derive[name]` on enums: a hidden member-name task per decorated
     * enum (see synthesize_enum_name_task). Validated here even when the
     * mask is empty, so a bad decorator on an enum is reported. */
    for (int i = 0; i < tc->nenums && !tc->failed; i++) {
        velo_ast_node_t *ed = (velo_ast_node_t *)tc->enums[i];
        uint32_t mask = 0;
        velo_lang_eval_diag_t d = {0};
        if (velo_lang_meta_enum_derives(ed, &mask, &d) != VELO_SUCCESS) {
            tc_fail(tc, d.error, ed, "%s", d.msg);
            return;
        }
        /* A STR ENUM's rules. All three are about keeping one enum one thing:
         * a member's string is what str() renders, so a member without one has
         * no answer, a string without the decorator has no consumer, and the
         * two rendering targets together would each claim the same str(). */
        {
            const bool want_str = (mask & VELO_LANG_META_DERIVE_STR) != 0;
            if (want_str && (mask & VELO_LANG_META_DERIVE_NAME) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, ed,
                        "'@derive[str, name]' on enum '%.*s': both render "
                        "str(v) — 'name' gives the member's identifier, 'str' "
                        "the string it declares; pick one",
                        (int)ed->text_len, ed->text);
                return;
            }
            for (size_t k = 0; k < ed->items.count; k++) {
                const velo_ast_node_t *mem = ed->items.items[k];
                const bool has_str = enum_member_string(mem) != NULL;
                if (has_str && !want_str) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, mem,
                            "enum member '%.*s' declares a string, which only "
                            "a str enum renders — add '@derive[str]' to '%.*s' "
                            "(an ordinary member's value is an int)",
                            (int)mem->text_len, mem->text, (int)ed->text_len,
                            ed->text);
                    return;
                }
                if (want_str && !has_str) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, mem,
                            "enum member '%.*s' of str enum '%.*s' declares no "
                            "string: every member of a '@derive[str]' enum "
                            "gives the text str(v) renders",
                            (int)mem->text_len, mem->text, (int)ed->text_len,
                            ed->text);
                    return;
                }
            }
        }
        if ((mask & VELO_LANG_META_ENUM_UNIQUE) != 0 &&
            (mask & VELO_LANG_META_DERIVE_STR) != 0) {
            /* On a STR ENUM, `@unique` constrains the STRINGS. Its ordinary
             * meaning — no two members share a VALUE — cannot fire here at
             * all: every member of a str enum declares a string, so none
             * carries an explicit `= N` and the ordinals are always 0..n-1.
             * An attribute that can never fire is worse than absent, and what
             * an author writing it here means is "no two members render the
             * same text". */
            for (size_t k = 0; k < ed->items.count && !tc->failed; k++) {
                const velo_ast_node_t *a =
                    enum_member_string(ed->items.items[k]);
                for (size_t j = 0; j < k && a != NULL; j++) {
                    const velo_ast_node_t *b =
                        enum_member_string(ed->items.items[j]);
                    if (b != NULL && a->text_len == b->text_len &&
                        memcmp(a->text, b->text, a->text_len) == 0) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, ed->items.items[k],
                                "'@unique' on str enum '%.*s': members '%.*s' "
                                "and '%.*s' render the same text %.*s",
                                (int)ed->text_len, ed->text,
                                (int)ed->items.items[j]->text_len,
                                ed->items.items[j]->text,
                                (int)ed->items.items[k]->text_len,
                                ed->items.items[k]->text, (int)a->text_len,
                                a->text);
                        return;
                    }
                }
            }
        }
        if ((mask & VELO_LANG_META_ENUM_FLAGS) != 0) {
            /* `@flags`: no negative member values — a negative bit pattern
             * would poison the `~` mask (velo_ast_enum_mask) and means
             * nothing as a bit set. Zero (an empty NONE) and composite
             * aliases (`ALL = 7`) are fine. */
            for (size_t a = 0; a < ed->items.count; a++) {
                const velo_ast_node_t *ma = ed->items.items[a];
                if (ma->ival < 0) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, ma,
                            "'@flags' enum '%.*s': member '%.*s' has a "
                            "negative value (%lld) — a flag is a bit set",
                            (int)ed->text_len, ed->text, (int)ma->text_len,
                            ma->text, (long long)ma->ival);
                    return;
                }
            }
        }
        if ((mask & VELO_LANG_META_ENUM_UNIQUE) != 0) {
            /* `@unique`: no two members share a value. Pairwise over the
             * member list — enums are small, and the first collision names
             * BOTH members so the alias is findable from the message. */
            for (size_t a = 0; a < ed->items.count; a++) {
                const velo_ast_node_t *ma = ed->items.items[a];
                for (size_t b = a + 1; b < ed->items.count; b++) {
                    const velo_ast_node_t *mb = ed->items.items[b];
                    if (ma->ival == mb->ival) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, mb,
                                "'@unique' enum '%.*s': member '%.*s' has "
                                "the same value (%lld) as '%.*s'",
                                (int)ed->text_len, ed->text, (int)mb->text_len,
                                mb->text, (long long)mb->ival,
                                (int)ma->text_len, ma->text);
                        return;
                    }
                }
            }
        }
        const bool plain =
            velo_lang_enum_str_form(ed) == VELO_ENUM_STR_NAME_TASK &&
            (mask & (VELO_LANG_META_DERIVE_NAME | VELO_LANG_META_DERIVE_STR)) ==
                0 &&
            !enum_name_shared(tc, ed);
        if (plain &&
            synthesize_enum_name_task(tc, ed, ENAME_PLAIN) != VELO_SUCCESS) {
            return;
        }
        /* `.name` reads it: every enum's, whatever renders its text. */
        if (!enum_name_shared(tc, ed) &&
            synthesize_enum_name_task(tc, ed, ENAME_IDENT) != VELO_SUCCESS) {
            return;
        }
        if ((mask & (VELO_LANG_META_DERIVE_NAME | VELO_LANG_META_DERIVE_STR)) !=
            0) {
            /* an enum's `@derive[str]`/`@derive[name]` and a
             * hand-written `__str__` METHOD both claim the same
             * rendering slot — reject the combination naming the conflict,
             * mirroring synthesize_str_method's identical struct-side rule
             * (method_lookup reads ed->b exactly as it reads a struct's).
             * Unlike the struct case, the enum's own synthesis
             * (synthesize_enum_name_task) never calls derive_inject, so
             * there is no `->derived` mark to make a second check of this
             * same AST idempotent — harmless here, since a `__str__` a
             * user wrote is never itself re-synthesized on a later check. */
            const velo_ast_node_t *existing = method_lookup(ed, "__str__", 7);
            if (existing != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, ed,
                        "'@derive[str]'/'@derive[name]' on '%.*s': it already "
                        "declares __str__ — remove one",
                        (int)ed->text_len, ed->text);
                return;
            }
            /* One synthesized task serves both targets — `name` renders the
             * identifier, `str` the member's declared string. */
            if (synthesize_enum_name_task(tc, ed, ENAME_DERIVE) !=
                VELO_SUCCESS) {
                return;
            }
        }
        if ((mask & VELO_LANG_META_DERIVE_JSON) != 0 &&
            synthesize_json_enum(tc, ed, mask) != VELO_SUCCESS) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_TOML) != 0 &&
            synthesize_toml_enum(tc, ed, mask) != VELO_SUCCESS) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_CSV) != 0 &&
            synthesize_csv_enum(tc, ed, mask) != VELO_SUCCESS) {
            return;
        }
    }
    /* A refinement takes no decorator: the parser hands it any it was
     * written with, to be refused here. */
    for (int i = 0; i < tc->nrefines && !tc->failed; i++) {
        const velo_ast_node_t *rd = tc->refines[i];
        if (rd->metas.count > 0) {
            const velo_ast_node_t *m = rd->metas.items[0];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "'@%.*s' cannot decorate refinement type '%.*s': only a "
                    "sum type (`type S = A | B`) takes a decorator",
                    (int)m->text_len, m->text, (int)rd->text_len, rd->text);
            return;
        }
    }
    /* `@derive[json]` and `@derive[toml]` on a sum type. */
    for (int i = 0; i < tc->nsums && !tc->failed; i++) {
        velo_ast_node_t *sd = (velo_ast_node_t *)tc->sums[i];
        uint32_t mask = 0;
        velo_lang_eval_diag_t d = {0};
        if (velo_lang_meta_sum_derives(sd, &mask, &d) != VELO_SUCCESS) {
            tc_fail(tc, d.error, sd, "%s", d.msg);
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_JSON) != 0 &&
            synthesize_json_sum(tc, sd) != VELO_SUCCESS) {
            return;
        }
        if ((mask & VELO_LANG_META_DERIVE_TOML) != 0 &&
            synthesize_toml_sum(tc, sd) != VELO_SUCCESS) {
            return;
        }
    }
}

/* Read every struct's `@derive` decorator and synthesize the methods it asks
 * for. Runs once, before Pass 2, on the pre-monomorphization tree. */
void
synthesize_derived_methods(tc_t *tc)
{
    synthesize_derived_methods_in(tc);
    tc_nameidx_free(&tc->item_idx); /* enum_name_shared's */
}
