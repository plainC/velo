/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The `touches` effect (velo/lang/touches.h). A checker TU: the method lookup
 * and the `mut self` rule are the checker's own.
 *
 * SITES. A member is reported at a node of the ROOT's own code: a node that
 * is itself the member (`sleep`, a Chan value), or the call through which the
 * reach walk found it. The root's code is walked children first, so a call
 * nested in another's arguments keeps its own site. */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/builtin_names.h"
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/reach.h"
#include "velo/lang/touches.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h" /* method_mutates_receiver */
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/waits.h"

struct velo_lang_touches_ctx {
    velo_lang_reach_t *reach;
    velo_lang_waits_t *waits;
};

static const char *const g_names[VELO_LANG_TOUCH_COUNT] = {
    "io",    "chan",  "shared", "tls",     "extern",
    "clock", "parks", "writes", "dynamic",
};

/* The checker's own builtins that use the program's standard streams; a
 * registry row says so in its `touches` column. */
static const char *const g_stdio[] = {"print", "input"};

typedef struct {
    velo_lang_touches_ctx_t *c;
    velo_lang_touches_t *out;
    /* The node of the root's own code the reach walk started from. */
    const velo_ast_node_t *at;
} tw_t;

static void
tw_add(tw_t *w, velo_lang_touch_t m, const velo_ast_node_t *site,
       const char *label)
{
    unsigned bit = 1u << (unsigned)m;
    if ((w->out->members & bit) != 0) {
        return;
    }
    w->out->members |= bit;
    w->out->site[m] = site;
    w->out->label[m] = label;
}

/* Adds what a capability class @p classes (VELO_NAT_USES_*) is, at the
 * current site: a checker builtin's, which has no `touches` column. */
static void
tw_add_classes(tw_t *w, unsigned classes)
{
    const unsigned io = VELO_NAT_USES_FS | VELO_NAT_USES_NET |
                        VELO_NAT_USES_PROC | VELO_NAT_USES_ENV |
                        VELO_NAT_USES_ENTROPY;
    if ((classes & io) != 0) {
        tw_add(w, VELO_LANG_TOUCH_IO, w->at, NULL);
    }
    if ((classes & VELO_NAT_USES_CLOCK) != 0) {
        tw_add(w, VELO_LANG_TOUCH_CLOCK, w->at, NULL);
    }
    if ((classes & VELO_NAT_USES_EXTERN) != 0) {
        tw_add(w, VELO_LANG_TOUCH_EXTERN, w->at, NULL);
    }
}

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

static bool
is_shared_kind(velo_lang_type_kind_t k)
{
    return k == VELO_LT_SHARED_DICT || k == VELO_LT_SHARED_SET ||
           k == VELO_LT_SHARED_LIST || k == VELO_LT_SERVED_DICT;
}

/* What node @p n is by itself, reported at @p site. */
static void
tw_classify(tw_t *w, const velo_ast_node_t *n, const velo_ast_node_t *site)
{
    velo_lang_type_kind_t k = tkind(n->rtype);
    if (k == VELO_LT_CHAN) {
        tw_add(w, VELO_LANG_TOUCH_CHAN, site, site == n ? "a Chan" : NULL);
    } else if (is_shared_kind(k)) {
        tw_add(w, VELO_LANG_TOUCH_SHARED, site,
               site == n ? "a shared collection" : NULL);
    }
    const char *park = NULL;
    switch (n->kind) {
    case VELO_AST_SLEEP:
        park = "sleep";
        tw_add(w, VELO_LANG_TOUCH_CLOCK, site, site == n ? park : NULL);
        break;
    case VELO_AST_TIMEOUT:
        park = "timeout";
        tw_add(w, VELO_LANG_TOUCH_CLOCK, site, site == n ? park : NULL);
        break;
    case VELO_AST_AWAIT:
        park = "await";
        break;
    case VELO_AST_SELECT:
        park = "select";
        tw_add(w, VELO_LANG_TOUCH_CHAN, site, site == n ? park : NULL);
        break;
    case VELO_AST_SPAWN:
        park = "spawn";
        break;
    case VELO_AST_WITH:
        /* Only ever `with Domain()`: a file `with` desugars to a BLOCK. */
        park = "with Domain";
        if (n->a != NULL) { /* a deadline */
            tw_add(w, VELO_LANG_TOUCH_CLOCK, site, site == n ? park : NULL);
        }
        break;
    case VELO_AST_CANCEL:
        park = "cancel";
        break;
    case VELO_AST_FOR:
        if (n->flag) {
            park = "a coop loop";
        } else if (tkind(n->b != NULL ? n->b->rtype : NULL) == VELO_LT_CHAN) {
            park = "for over a channel";
        } else if (n->b != NULL && (tkind(n->b->rtype) == VELO_LT_FILE ||
                                    tkind(n->b->rtype) == VELO_LT_SOCKET)) {
            tw_add(w, VELO_LANG_TOUCH_IO, site,
                   site == n ? "for over a file" : NULL);
        }
        break;
    case VELO_AST_WHILE:
        if (n->flag) {
            park = "a coop loop";
        }
        break;
    case VELO_AST_CALL:
        if (velo_lang_waits_call(w->c->waits, n, VELO_LANG_WAIT_MODE_CHECK) ==
            VELO_LANG_WAIT_DIRECT) {
            tw_add(w, VELO_LANG_TOUCH_PARKS, site, NULL);
        }
        break;
    default:
        break;
    }
    if (park != NULL) {
        tw_add(w, VELO_LANG_TOUCH_PARKS, site, site == n ? park : NULL);
    }
}

/* ------------------------------------------------------ the reach hooks --- */

static velo_ast_visit_t
tw_node(void *ctx, const velo_ast_node_t *n)
{
    tw_t *w = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* making one runs nothing */
    }
    tw_classify(w, n, w->at);
    return VELO_AST_VISIT_DESCEND;
}

static bool
in_list(const char *s, size_t len, const char *const *list, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (strlen(list[i]) == len && memcmp(list[i], s, len) == 0) {
            return true;
        }
    }
    return false;
}

#define IN_LIST(s, len, list)                                                  \
    in_list((s), (len), (list), sizeof(list) / sizeof((list)[0]))

/* Adds a registry row's `touches` column @p bits (VELO_NAT_TOUCHES_*) at the
 * current site. Zero is an unfilled row: it fails closed. */
static void
tw_add_row(tw_t *w, unsigned bits)
{
    if (bits == 0 || (bits & VELO_NAT_TOUCHES_STATE) != 0) {
        tw_add(w, VELO_LANG_TOUCH_DYNAMIC, w->at, NULL);
    }
    if ((bits & VELO_NAT_TOUCHES_IO) != 0) {
        tw_add(w, VELO_LANG_TOUCH_IO, w->at, NULL);
    }
    if ((bits & VELO_NAT_TOUCHES_TLS) != 0) {
        tw_add(w, VELO_LANG_TOUCH_TLS, w->at, NULL);
    }
    if ((bits & VELO_NAT_TOUCHES_CLOCK) != 0) {
        tw_add(w, VELO_LANG_TOUCH_CLOCK, w->at, NULL);
    }
}

static bool
tw_bodyless(void *ctx, const velo_ast_node_t *d, const velo_ast_node_t *call)
{
    (void)call;
    tw_t *w = ctx;
    if (!velo_lang_meta_is_native(d)) {
        tw_add(w, VELO_LANG_TOUCH_EXTERN, w->at, NULL);
        return false;
    }
    const velo_lang_native_t *row =
        velo_lang_native_at(velo_lang_meta_native_index(d));
    tw_add_row(w, row != NULL ? row->touches : 0);
    return false;
}

/* Does @p call pass the keyword @p key (@p n bytes)? */
static bool
has_kwarg(const velo_ast_node_t *call, const char *key, size_t n)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *k = call->items.items[i];
        if (k != NULL && k->kind == VELO_AST_KWARG && k->text_len == n &&
            memcmp(k->text, key, n) == 0) {
            return true;
        }
    }
    return false;
}

static bool
tw_builtin_call(void *ctx, const velo_ast_node_t *n)
{
    tw_t *w = ctx;
    const velo_ast_node_t *callee = n->a;
    if (velo_ast_call_kind_applies(n) && n->aux == VELO_AST_CALL_STRUCT_CTOR) {
        return false; /* its field defaults were walked */
    }
    while (callee->kind == VELO_AST_INDEX && callee->a != NULL) {
        callee = callee->a; /* `Array[F32](n)`: the generic builtin */
    }
    if (callee->resolved_decl != NULL &&
        callee->resolved_decl->kind != VELO_AST_TASK_DECL) {
        return false; /* a type's call: a constructor, an enum's value */
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        /* A builtin method: its receiver's kind says what it touches; the
         * node hook already saw a Chan or shared receiver. */
        velo_lang_type_kind_t rk =
            tkind(callee->a != NULL ? callee->a->rtype : NULL);
        if (rk == VELO_LT_FILE || rk == VELO_LT_SOCKET) {
            tw_add(w, VELO_LANG_TOUCH_IO, w->at, NULL);
        }
        return false;
    }
    if (callee->kind != VELO_AST_IDENT && callee->kind != VELO_AST_ATTR) {
        tw_add(w, VELO_LANG_TOUCH_DYNAMIC, w->at, NULL);
        return false;
    }
    if (IN_LIST(callee->text, callee->text_len, g_stdio)) {
        /* The program's stdio: its order is what a parallel run changes. */
        tw_add(w, VELO_LANG_TOUCH_IO, w->at, NULL);
    }
    unsigned classes = velo_lang_builtin_uses(callee->text, callee->text_len);
    if (classes == 0) {
        tw_add(w, VELO_LANG_TOUCH_DYNAMIC, w->at, NULL);
        return false;
    }
    if (has_kwarg(n, "timeout", 7)) {
        tw_add(w, VELO_LANG_TOUCH_CLOCK, w->at, NULL);
    }
    const unsigned handle = VELO_NAT_USES_FS | VELO_NAT_USES_NET;
    bool no_handle = false;
    if ((classes & handle) == handle) {
        /* A handle operation (uses.c's rule): on a value that is no handle
         * (`close(ch)`) it reaches no file or socket. */
        velo_lang_type_kind_t ak =
            tkind(n->items.count > 0 ? n->items.items[0]->rtype : NULL);
        no_handle = ak != VELO_LT_FILE && ak != VELO_LT_SOCKET &&
                    ak != VELO_LT_ANY && ak != VELO_LT_VAR;
    }
    int ri = velo_lang_native_find(callee->text, callee->text_len);
    if (ri < 0) {
        tw_add_classes(w, no_handle ? classes & ~handle : classes);
        return false;
    }
    unsigned bits = velo_lang_native_at(ri)->touches;
    if (no_handle && bits == VELO_NAT_TOUCHES_IO) {
        return false; /* the handle was its only touch */
    }
    tw_add_row(w, bits);
    return false;
}

/* Does generic struct @p d's constructor run code: a field default? */
static bool
ctor_runs_defaults(const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *f = d->items.items[i];
        if (f != NULL && f->kind == VELO_AST_FIELD && f->b != NULL) {
            return true;
        }
    }
    return false;
}

static bool
tw_miss(void *ctx, velo_lang_reach_miss_t why, const velo_ast_node_t *decl,
        const velo_ast_node_t *call)
{
    (void)why;
    (void)call;
    if (decl != NULL && decl->kind == VELO_AST_STRUCT_DECL &&
        !ctor_runs_defaults(decl)) {
        return false;
    }
    tw_add(ctx, VELO_LANG_TOUCH_DYNAMIC, ((tw_t *)ctx)->at, NULL);
    return false;
}

static bool
tw_func_value(void *ctx, const velo_ast_node_t *call)
{
    (void)call;
    tw_add(ctx, VELO_LANG_TOUCH_DYNAMIC, ((tw_t *)ctx)->at, NULL);
    return false;
}

static const velo_lang_reach_ops_t g_touches_reach = {
    .node = tw_node,
    .bodyless = tw_bodyless,
    .builtin_call = tw_builtin_call,
    .miss = tw_miss,
    .func_value = tw_func_value,
};

/* ------------------------------------------------- the expression's own --- */

static bool
decl_has_mut_param(const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM && p->flag) {
            return true;
        }
    }
    return false;
}

/* Can CALL @p n, in an expression's own code, write a binding the
 * expression did not create? */
/* Can a value of type @p t be written in place by a builtin it is handed?
 * An unknown type answers yes. */
static bool
is_mutable_container(const velo_lang_type_t *t)
{
    switch (tkind(t)) {
    case VELO_LT_LIST:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_ARRAY:
    case VELO_LT_BYTES:
    case VELO_LT_STRUCT:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        return true;
    default:
        return false;
    }
}

static bool
call_writes(const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    if (n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        return decl_has_mut_param(n->resolved_decl);
    }
    if (callee == NULL ||
        (velo_ast_call_kind_applies(n) &&
         n->aux == VELO_AST_CALL_STRUCT_CTOR) ||
        (callee->resolved_decl != NULL &&
         callee->resolved_decl->kind != VELO_AST_TASK_DECL)) {
        return false; /* a constructor builds a value of its own */
    }
    if (tkind(callee->rtype) == VELO_LT_FUNC &&
        !(callee->kind == VELO_AST_ATTR &&
          callee->aux != VELO_AST_ATTR_MODULE_MEMBER)) {
        return false; /* a function value: the walk calls it `dynamic` */
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        const velo_lang_type_t *rt =
            callee->a != NULL ? callee->a->rtype : NULL;
        switch (tkind(rt)) {
        case VELO_LT_STRUCT:
        case VELO_LT_ENUM:
        case VELO_LT_PROTOCOL: {
            const velo_ast_node_t *m =
                rt != NULL
                    ? method_lookup(rt->sdecl, callee->text, callee->text_len)
                    : NULL;
            if (m != NULL) {
                /* A protocol's slot spells the contract. */
                return method_mutates_receiver(m) || decl_has_mut_param(m);
            }
            if (tkind(callee->rtype) == VELO_LT_FUNC) {
                return false; /* a function-typed field: `dynamic` */
            }
            break;
        }
        default:
            break;
        }
        return is_mutable_container(rt) && !tc_builtin_is_pure(callee);
    }
    /* A builtin, or a method the checker turned into its builtin call form,
     * can write only its first argument: a write unless that is no container
     * or the checker knows the builtin is pure (fails closed). */
    return callee->kind == VELO_AST_IDENT && callee->resolved_decl == NULL &&
           n->items.count > 0 &&
           is_mutable_container(n->items.items[0]->rtype) &&
           !tc_builtin_is_pure(callee);
}

typedef struct {
    tw_t *w;
    bool expr_root; /* the root is an expression: its writes are its own */
} own_t;

/* The root's own code, children first. */
static void
own_walk(own_t *o, const velo_ast_node_t *n)
{
    if (n == NULL || n->kind == VELO_AST_LAMBDA) {
        return; /* making a function value runs nothing */
    }
    if (velo_ast_is_chain(n)) {
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            tw_add(o->w, VELO_LANG_TOUCH_DYNAMIC, n, "out of memory");
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            own_walk(o, kids[i]);
        }
        free((void *)kids);
    } else {
        own_walk(o, n->a);
        own_walk(o, n->b);
        own_walk(o, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            own_walk(o, n->items.items[i]);
        }
    }
    tw_classify(o->w, n, n);
    if (n->kind == VELO_AST_CALL) {
        if (o->expr_root && call_writes(n)) {
            tw_add(o->w, VELO_LANG_TOUCH_WRITES, n, NULL);
        }
        o->w->at = n;
        (void)velo_lang_reach_walk_expr(o->w->c->reach, n, &g_touches_reach,
                                        o->w);
    }
}

/* ------------------------------------------------------------- the API --- */

velo_lang_touches_ctx_t *
velo_lang_touches_create(const velo_ast_node_t *program)
{
    velo_lang_touches_ctx_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        return NULL;
    }
    c->reach = velo_lang_reach_create(program);
    c->waits = velo_lang_waits_create(program);
    if (c->reach == NULL || c->waits == NULL) {
        velo_lang_touches_destroy(c);
        return NULL;
    }
    return c;
}

void
velo_lang_touches_destroy(velo_lang_touches_ctx_t *c)
{
    if (c == NULL) {
        return;
    }
    velo_lang_reach_destroy(c->reach);
    velo_lang_waits_destroy(c->waits);
    free(c);
}

bool
velo_lang_touches_of(velo_lang_touches_ctx_t *c, const velo_ast_node_t *decl,
                     velo_lang_touches_t *out)
{
    if (c == NULL || decl == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    tw_t w = {.c = c, .out = out, .at = decl};
    if (decl->kind == VELO_AST_TASK_DECL && decl->b == NULL) {
        /* An `@native` or `@extern` declaration. */
        (void)tw_bodyless(&w, decl, NULL);
        return true;
    }
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM && p->flag) {
            tw_add(&w, VELO_LANG_TOUCH_WRITES, p, NULL);
        }
    }
    own_t o = {.w = &w, .expr_root = false};
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p != NULL) {
            own_walk(&o, p->b); /* a default runs on a call that omits it */
        }
    }
    own_walk(&o, decl->b);
    /* The backstop: what the walk reaches without a CALL node of the root's
     * own (an implicit dunder), reported at the declaration. */
    w.at = decl;
    (void)velo_lang_reach_walk(c->reach, decl, &g_touches_reach, &w);
    return true;
}

bool
velo_lang_touches_of_expr(velo_lang_touches_ctx_t *c,
                          const velo_ast_node_t *expr, velo_lang_touches_t *out)
{
    if (c == NULL || expr == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    tw_t w = {.c = c, .out = out, .at = expr};
    own_t o = {.w = &w, .expr_root = true};
    own_walk(&o, expr);
    w.at = expr;
    (void)velo_lang_reach_walk_expr(c->reach, expr, &g_touches_reach, &w);
    return true;
}

/* The label of a CALL site: its callee as written, `mod.name` for a module
 * member. */
static int
put_call_label(char *buf, size_t cap, const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    while (callee != NULL && callee->kind == VELO_AST_INDEX) {
        callee = callee->a;
    }
    if (callee == NULL || callee->text == NULL) {
        return snprintf(buf, cap, "a call");
    }
    const velo_ast_node_t *d = call->resolved_decl;
    if (d != NULL && d->src_name != NULL) {
        /* A clone or a prelude helper: the name its source wrote. */
        return snprintf(buf, cap, "%.*s", (int)d->src_name_len, d->src_name);
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux == VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        callee->a->text != NULL) {
        return snprintf(buf, cap, "%.*s.%.*s", (int)callee->a->text_len,
                        callee->a->text, (int)callee->text_len, callee->text);
    }
    return snprintf(buf, cap, "%.*s", (int)callee->text_len, callee->text);
}

static int
put_site(char *buf, size_t cap, const velo_lang_touches_t *t,
         velo_lang_touch_t m)
{
    const velo_ast_node_t *s = t->site[m];
    char what[96];
    if (t->label[m] != NULL) {
        (void)snprintf(what, sizeof what, "%s", t->label[m]);
    } else if (s->kind == VELO_AST_CALL) {
        (void)put_call_label(what, sizeof what, s);
    } else if (s->kind == VELO_AST_PARAM) {
        (void)snprintf(what, sizeof what, "mut %.*s", (int)s->text_len,
                       s->text);
    } else if (s->kind == VELO_AST_TASK_DECL) {
        (void)snprintf(what, sizeof what, "%.*s", (int)s->text_len, s->text);
    } else {
        (void)snprintf(what, sizeof what, "this expression");
    }
    if (s->kind == VELO_AST_TASK_DECL) {
        return snprintf(buf, cap, "%s (declared %s at %u:%u)", g_names[m], what,
                        s->line, s->col);
    }
    return snprintf(buf, cap, "%s (%s at %u:%u)", g_names[m], what, s->line,
                    s->col);
}

void
velo_lang_touches_format(const velo_lang_touches_t *t, char *buf, size_t cap)
{
    if (cap == 0) {
        return;
    }
    buf[0] = '\0';
    size_t n = 0;
    for (int m = 0; m < VELO_LANG_TOUCH_COUNT; m++) {
        if ((t->members & (1u << (unsigned)m)) == 0) {
            continue;
        }
        char one[192];
        int w = put_site(one, sizeof one, t, (velo_lang_touch_t)m);
        if (w < 0) {
            continue;
        }
        int k = snprintf(buf + n, cap - n, "%s%s", n != 0 ? ", " : "", one);
        if (k < 0 || (size_t)k >= cap - n) {
            buf[n] = '\0';
            return;
        }
        n += (size_t)k;
    }
    if (n == 0) {
        (void)snprintf(buf, cap, "none");
    }
}
