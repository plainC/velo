/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The parallel verdict of a list comprehension (velo/lang/par_verdict.h). A
 * checker TU: the Array fill loop and the method lookup are the checker's. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* VELO_CONFIG_PAR_THRESHOLD_NS */
#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/par_verdict.h"
#include "velo/lang/prelude.h" /* velo_prelude_call_is_flatten */
#include "velo/lang/touches.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_derive.h" /* acomp_fill_element, par_elem_has_comprehension */
#include "velo/lang/typecheck_internal.h"

/* The longest rule and callee list a row carries. */
#define PV_TEXT_MAX 512
/* How many callees a row names before it says "...". */
#define PV_MAX_CALLS 4

/* The comprehension being judged, whichever shape it was written in. */
typedef struct {
    const velo_ast_node_t *site; /* its position */
    const velo_ast_node_t *elem;
    const velo_ast_node_t *iter;       /* NULL: sized by construction */
    const velo_lang_type_t *elem_type; /* NULL: a scalar by construction */
    int kind;                          /* velo_ast_comp_kind_t */
    bool fill;      /* an Array binding's fill (AP1's loop or AP3's call) */
    bool rewritten; /* the checker rewrote it into a par_fill call */
    bool genexp;
    bool filter;
    bool unpacks;
} pv_shape_t;

typedef struct {
    velo_lang_touches_ctx_t *tc;
    uint16_t mod; /* the module reported */
    bool json;
    FILE *out;
    size_t count;
    bool oom;
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner;
    /* The parallel body the walk is inside (its rule text), or NULL. */
    const char *nested;
    /* velo_lang_par_sites' sink (out is NULL then). */
    velo_lang_par_site_fn site_fn;
    void *site_ctx;
    uint16_t site_mod; /* the module of the declaration walked */
} pv_t;

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

static const char *
pv_kind_name(const velo_lang_type_t *t)
{
    switch (tkind(t)) {
    case VELO_LT_STRING:
        return "str";
    case VELO_LT_LIST:
        return "a List";
    case VELO_LT_DICT:
        return "a Dict";
    case VELO_LT_SET:
        return "a Set";
    case VELO_LT_TUPLE:
        return "a tuple";
    case VELO_LT_STRUCT:
        return "a struct";
    case VELO_LT_SUM:
        return "a sum type";
    case VELO_LT_PROTOCOL:
        return "a protocol value";
    case VELO_LT_CHAN:
        return "a Chan";
    case VELO_LT_FILE:
        return "a File";
    case VELO_LT_SOCKET:
        return "a Socket";
    case VELO_LT_ARRAY:
        return "an Array";
    case VELO_LT_BYTES:
        return "bytes";
    case VELO_LT_OPTIONAL:
        return "an optional";
    case VELO_LT_FUNC:
        return "a function value";
    case VELO_LT_NONE:
        return "None";
    case VELO_LT_ERRUNION:
        return "a fallible result";
    default:
        return "a non-scalar type";
    }
}

static bool
is_scalar(const velo_lang_type_t *t)
{
    switch (tkind(t)) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_CHAR:
    case VELO_LT_ENUM:
        return true;
    default:
        return false;
    }
}

static bool
callee_named(const velo_ast_node_t *call, const char *name)
{
    const velo_ast_node_t *c = call->a;
    size_t n = strlen(name);
    return c != NULL && c->kind == VELO_AST_IDENT && c->text_len == n &&
           memcmp(c->text, name, n) == 0;
}

/* The first value the element @p elem reads that a helper thread does not
 * share (only int, float, bool, a rank-1 Array and a List of int, float or
 * bool are; a callee name is not a value, and a module or type qualifier
 * carries no type): what typecheck_derive_par.c's par_type_shared admits. */
typedef struct {
    const velo_ast_node_t *bad;
} pv_reads_t;

static velo_ast_visit_t
reads_visit(const velo_ast_node_t *n, void *ctx)
{
    pv_reads_t *r = ctx;
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT) {
        /* skip the callee, walk the rest */
        for (size_t i = 0; i < n->items.count; i++) {
            if (velo_ast_visit(n->items.items[i], reads_visit, ctx)) {
                return VELO_AST_VISIT_STOP;
            }
        }
        if (n->b != NULL && velo_ast_visit(n->b, reads_visit, ctx)) {
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind != VELO_AST_IDENT || n->rtype == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    velo_lang_type_kind_t k = tkind(n->rtype);
    velo_lang_type_kind_t ek =
        k == VELO_LT_LIST ? tkind(n->rtype->elem) : VELO_LT_NONE;
    if (k == VELO_LT_INT || k == VELO_LT_FLOAT || k == VELO_LT_BOOL ||
        (k == VELO_LT_ARRAY && n->rtype->ndim == 1) || ek == VELO_LT_INT ||
        ek == VELO_LT_FLOAT || ek == VELO_LT_BOOL) {
        return VELO_AST_VISIT_DESCEND;
    }
    r->bad = n;
    return VELO_AST_VISIT_STOP;
}

/* Is @p decl the chunk task of a rewritten comprehension
 * (typecheck_derive_par.c mints it `__par` + the internal joint)? */
static bool
is_par_chunk(const velo_ast_node_t *decl)
{
    static const char pfx[] = "__par" VELO_MANGLE_JOINT_INTERNAL;
    return decl->derived && decl->text_len > sizeof pfx - 1 &&
           memcmp(decl->text, pfx, sizeof pfx - 1) == 0;
}

/* The element of the chunk task a par_fill @p call runs (its loop's store
 * value), or NULL. */
static const velo_ast_node_t *
par_call_element(const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = call->resolved_decl;
    if (!call->par_fill || d == NULL || d->b == NULL ||
        d->b->items.count == 0) {
        return NULL;
    }
    const velo_ast_node_t *loop = d->b->items.items[0];
    if (loop->kind != VELO_AST_FOR || loop->c == NULL ||
        loop->c->items.count < 2) {
        return NULL;
    }
    const velo_ast_node_t *store = loop->c->items.items[1];
    return store->kind == VELO_AST_ASSIGN ? store->b : NULL;
}

/* Is @p decl a `parallel for` body's chunk task (typecheck_derive_pfor.c
 * mints it `__pfor` + the internal joint)? */
static bool
is_pfor_chunk(const velo_ast_node_t *decl)
{
    static const char pfx[] = "__pfor" VELO_MANGLE_JOINT_INTERNAL;
    return decl->text_len > sizeof pfx - 1 &&
           memcmp(decl->text, pfx, sizeof pfx - 1) == 0;
}

/* Why iterable @p it is not sized, or NULL when it is. */
static const char *
unsized_reason(const velo_ast_node_t *it, char *buf, size_t cap)
{
    if (it == NULL) {
        return NULL;
    }
    if (it->kind == VELO_AST_CALL && callee_named(it, "range") &&
        (it->resolved_decl == NULL ||
         it->resolved_decl->kind != VELO_AST_TASK_DECL)) {
        return NULL;
    }
    if (it->kind == VELO_AST_CALL && it->resolved_decl != NULL &&
        it->resolved_decl->kind == VELO_AST_TASK_DECL &&
        it->resolved_decl->is_generator) {
        return "the iterable is a generator call, which has no length "
               "before it ends";
    }
    const velo_lang_type_t *t = it->rtype;
    switch (tkind(t)) {
    case VELO_LT_LIST:
    case VELO_LT_RANGE:
        return NULL;
    case VELO_LT_ARRAY:
        if (t->ndim == 1) {
            return NULL;
        }
        (void)snprintf(buf, cap,
                       "the iterable is a rank-%u Array, which yields rows",
                       (unsigned)t->ndim);
        return buf;
    default:
        (void)snprintf(buf, cap,
                       "the iterable is %s, which has no length "
                       "before it ends",
                       pv_kind_name(t));
        return buf;
    }
}

/* Does @p n, outside a lambda, hold a postfix `!`? */
static velo_ast_visit_t
tryprop_visit(const velo_ast_node_t *n, void *ctx)
{
    bool *found = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_TRYPROP) {
        *found = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The user code CALL @p n enters, or NULL: a resolved task, or a method of
 * the receiver's struct. */
static const velo_ast_node_t *
call_target(const velo_ast_node_t *n)
{
    if (n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        return n->resolved_decl;
    }
    const velo_ast_node_t *callee = n->a;
    if (callee != NULL && callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        (tkind(callee->a->rtype) == VELO_LT_STRUCT ||
         tkind(callee->a->rtype) == VELO_LT_ENUM)) {
        return method_lookup(callee->a->rtype->sdecl, callee->text,
                             callee->text_len);
    }
    return NULL;
}

/* A callee's name as the row prints it: its source spelling. */
static void
put_decl_name(char *buf, size_t cap, size_t *n, const velo_ast_node_t *d)
{
    const char *t = d->src_name != NULL ? d->src_name : d->text;
    uint32_t len = d->src_name != NULL ? d->src_name_len : d->text_len;
    int k = snprintf(buf + *n, cap - *n, "%.*s", (int)len, t);
    if (k > 0 && (size_t)k < cap - *n) {
        *n += (size_t)k;
    }
}

typedef struct {
    const velo_ast_node_t *seen[PV_MAX_CALLS + 1];
    size_t n;
    uint16_t mod; /* the module reported */
} pv_calls_t;

static velo_ast_visit_t
calls_visit(const velo_ast_node_t *n, void *ctx)
{
    pv_calls_t *c = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    const velo_ast_node_t *d = n->kind == VELO_AST_CALL ? call_target(n) : NULL;
    if (d == NULL || d->b == NULL || d->mod_id != c->mod) {
        /* a builtin, an `@native` row, or another module's (a prelude
         * helper) */
        return VELO_AST_VISIT_DESCEND;
    }
    for (size_t i = 0; i < c->n; i++) {
        if (c->seen[i] == d) {
            return VELO_AST_VISIT_DESCEND;
        }
    }
    c->seen[c->n++] = d;
    return c->n > PV_MAX_CALLS ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* `calls f, g (each touches nothing)` for the user code @p elem calls, or
 * nothing. */
static void
put_calls(const velo_ast_node_t *elem, char *buf, size_t cap, size_t *n,
          pv_calls_t *c)
{
    (void)velo_ast_visit(elem, calls_visit, c);
    if (c->n == 0) {
        return;
    }
    int k = snprintf(buf + *n, cap - *n, "; calls ");
    if (k > 0 && (size_t)k < cap - *n) {
        *n += (size_t)k;
    }
    size_t shown = c->n > PV_MAX_CALLS ? PV_MAX_CALLS : c->n;
    for (size_t i = 0; i < shown; i++) {
        if (i > 0) {
            k = snprintf(buf + *n, cap - *n, ", ");
            if (k > 0 && (size_t)k < cap - *n) {
                *n += (size_t)k;
            }
        }
        put_decl_name(buf, cap, n, c->seen[i]);
    }
    k = snprintf(buf + *n, cap - *n, "%s (%s)",
                 c->n > PV_MAX_CALLS ? ", ..." : "",
                 c->n == 1 ? "touches nothing" : "each touches nothing");
    if (k > 0 && (size_t)k < cap - *n) {
        *n += (size_t)k;
    }
}

/* The touches rule's text: the callee whose own code touches, when the
 * first member came through a call of user code, else the element's own. */
static void
put_touches(pv_t *pv, const velo_lang_touches_t *t, char *buf, size_t cap)
{
    const velo_ast_node_t *site = NULL;
    for (int m = 0; m < VELO_LANG_TOUCH_COUNT && site == NULL; m++) {
        site = t->site[m];
    }
    const velo_ast_node_t *d =
        site != NULL && site->kind == VELO_AST_CALL ? call_target(site) : NULL;
    char set[PV_TEXT_MAX];
    if (d != NULL && d->b != NULL && d->mod_id == pv->mod) {
        /* A callee of this module: its own site reads as a line here. */
        velo_lang_touches_t own;
        if (velo_lang_touches_of(pv->tc, d, &own) && own.members != 0) {
            velo_lang_touches_format(&own, set, sizeof set);
            size_t n = 0;
            put_decl_name(buf, cap, &n, d);
            (void)snprintf(buf + n, cap - n, " touches %s", set);
            return;
        }
    }
    velo_lang_touches_format(t, set, sizeof set);
    (void)snprintf(buf, cap, "touches %s", set);
}

/* Judge @p s: the first rule that fails into @p rule, or the eligible text.
 * @return eligible. */
static bool
pv_judge(pv_t *pv, const pv_shape_t *s, char *rule, size_t cap)
{
    char why[160];
    const char *r = NULL;
    if (s->genexp) {
        r = "a generator expression folded by its call (the order of the "
            "operations is the result)";
    } else if (s->kind == VELO_AST_COMP_SET) {
        r = "a set comprehension (the insertion order is observable)";
    } else if (s->kind == VELO_AST_COMP_DICT) {
        r = "a dict comprehension (the insertion order is observable)";
    } else if (s->filter) {
        r = "an `if` filter (the count is not known before the loop)";
    } else if (s->unpacks) {
        r = "more than one loop variable";
    } else if (unsized_reason(s->iter, why, sizeof why) != NULL) {
        r = unsized_reason(s->iter, why, sizeof why);
    } else if (s->elem_type != NULL && !is_scalar(s->elem_type)) {
        (void)snprintf(why, sizeof why,
                       "the element is %s, not a scalar (a chunk would "
                       "allocate it)",
                       pv_kind_name(s->elem_type));
        r = why;
    }
    if (r != NULL) {
        (void)snprintf(rule, cap, "%s", r);
        return false;
    }
    velo_lang_touches_t t;
    if (!velo_lang_touches_of_expr(pv->tc, s->elem, &t)) {
        pv->oom = true;
        (void)snprintf(rule, cap, "unknown: out of memory");
        return false;
    }
    if (t.members != 0) {
        put_touches(pv, &t, rule, cap);
        return false;
    }
    pv_reads_t reads = {NULL};
    (void)velo_ast_visit(s->elem, reads_visit, &reads);
    if (reads.bad != NULL) {
        (void)snprintf(rule, cap,
                       "the element reads %.*s, %s (a chunk shares only int, "
                       "float, bool, a rank-1 Array and a List of int, float "
                       "or bool)",
                       (int)reads.bad->text_len, reads.bad->text,
                       pv_kind_name(reads.bad->rtype));
        return false;
    }
    bool tries = false;
    (void)velo_ast_visit(s->elem, tryprop_visit, &tries);
    if (tries) {
        (void)snprintf(rule, cap,
                       "a postfix `!` in the element (an error "
                       "leaves at the first failing index)");
        return false;
    }
    if (pv->nested != NULL) {
        (void)snprintf(rule, cap, "%s (nested jobs run inline)", pv->nested);
        return false;
    }
    size_t n = 0;
    int k = snprintf(rule, cap, "touches nothing");
    n = k > 0 ? (size_t)k : 0;
    pv_calls_t calls = {.n = 0, .mod = pv->mod};
    put_calls(s->elem, rule, cap, &n, &calls);
    if (n < cap) {
        if (s->rewritten) {
            (void)snprintf(
                rule + n, cap - n,
                "; runs in parallel when the run has more than one "
                "core and the work is over %llu us",
                (unsigned long long)(VELO_CONFIG_PAR_THRESHOLD_NS / 1000u));
        } else {
            (void)snprintf(rule + n, cap - n,
                           "; runs sequentially for now (the rewrite takes an "
                           "Array binding, or a List of int, float or bool "
                           "(its element calling something not named like a "
                           "builtin) that a binding, an assignment or a "
                           "`return` takes whole, over a range or a List or "
                           "Array it shares, with no comprehension in the "
                           "element, when every instance of a generic is "
                           "eligible)");
        }
    }
    return true;
}

static void
json_str(FILE *out, const char *s)
{
    fputc('"', out);
    for (; *s != '\0'; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') {
            fputc('\\', out);
            fputc(ch, out);
        } else if (ch < 0x20) {
            fprintf(out, "\\u%04x", ch);
        } else {
            fputc(ch, out);
        }
    }
    fputc('"', out);
}

/* The row's key: `<owner.>task@line`, a rewrite's worker keyed by its source
 * task; a `parallel for` body's chunk task by the loop. */
static void
pv_site(const pv_t *pv, uint32_t line, char *buf, size_t cap)
{
    if (is_pfor_chunk(pv->decl)) {
        (void)snprintf(buf, cap, "parallel for@%u", line);
        return;
    }
    const velo_ast_node_t *src = velo_ast_source_task(pv->decl);
    (void)snprintf(buf, cap, "%.*s%s%.*s@%u",
                   pv->owner != NULL ? (int)pv->owner->text_len : 0,
                   pv->owner != NULL ? pv->owner->text : "",
                   pv->owner != NULL ? "." : "", (int)src->text_len, src->text,
                   line);
}

static void
pv_row(pv_t *pv, const pv_shape_t *s, bool *eligible)
{
    char rule[PV_TEXT_MAX];
    *eligible = pv_judge(pv, s, rule, sizeof rule);
    if (pv->out == NULL) {
        pv->site_fn(pv->site_ctx, s->site, pv->site_mod, s->fill, *eligible);
        pv->count++;
        return;
    }
    char site[160];
    pv_site(pv, s->site->line, site, sizeof site);
    const char *verdict = *eligible ? "eligible" : "sequential";
    if (pv->json) {
        fputs("{\"site\":", pv->out);
        json_str(pv->out, site);
        fprintf(pv->out,
                ",\"line\":%u,\"verdict\":\"%s\",\"rule\":", s->site->line,
                verdict);
        json_str(pv->out, rule);
        fputs(",\"calls\":[", pv->out);
        pv_calls_t calls = {.n = 0, .mod = pv->mod};
        if (*eligible) {
            (void)velo_ast_visit(s->elem, calls_visit, &calls);
        }
        for (size_t i = 0; i < calls.n && i < PV_MAX_CALLS; i++) {
            char name[96];
            size_t n = 0;
            put_decl_name(name, sizeof name, &n, calls.seen[i]);
            if (i > 0) {
                fputc(',', pv->out);
            }
            json_str(pv->out, name);
        }
        fputs("]}\n", pv->out);
    } else {
        fprintf(pv->out, "comprehension: %s: %s: %s\n", site, verdict, rule);
    }
    pv->count++;
}

static void pv_walk(pv_t *pv, const velo_ast_node_t *n);

/* Walk @p n as code running inside a parallel element when @p par. */
static void
pv_walk_in(pv_t *pv, const velo_ast_node_t *n, bool par)
{
    const char *keep = pv->nested;
    if (par) {
        pv->nested = "inside a parallel element";
    }
    pv_walk(pv, n);
    pv->nested = keep;
}

/* A multi-`for` comprehension: the parser nests one comprehension per `for`
 * and wraps each extra level in the prelude's `_flatten`. One row, then the
 * parts. */
static void
pv_multi_for(pv_t *pv, const velo_ast_node_t *call)
{
    size_t wraps = 0;
    const velo_ast_node_t *c = call;
    while (velo_prelude_call_is_flatten(c)) {
        wraps++;
        c = c->items.items[0];
    }
    if (c->kind != VELO_AST_COMPREHENSION) {
        return;
    }
    char site[160];
    pv_site(pv, c->line, site, sizeof site);
    static const char rule[] = "more than one `for` (the comprehensions nest)";
    if (pv->out == NULL) {
        pv->site_fn(pv->site_ctx, c, pv->site_mod, false, false);
    } else if (pv->json) {
        fputs("{\"site\":", pv->out);
        json_str(pv->out, site);
        fprintf(pv->out,
                ",\"line\":%u,\"verdict\":\"sequential\",\"rule\":", c->line);
        json_str(pv->out, rule);
        fputs(",\"calls\":[]}\n", pv->out);
    } else {
        fprintf(pv->out, "comprehension: %s: sequential: %s\n", site, rule);
    }
    pv->count++;
    for (size_t level = 0; level <= wraps && c != NULL; level++) {
        pv_walk(pv, c->c);
        for (size_t i = 0; i < c->items.count; i++) {
            pv_walk(pv, c->items.items[i]);
        }
        if (level == wraps || c->a == NULL ||
            c->a->kind != VELO_AST_COMPREHENSION) {
            pv_walk(pv, c->a);
            pv_walk(pv, c->b);
            break;
        }
        c = c->a;
    }
}

static void
pv_comprehension(pv_t *pv, const velo_ast_node_t *n)
{
    const velo_lang_type_t *rt = n->rtype;
    pv_shape_t s = {
        .site = n,
        .elem = n->a,
        .iter = n->c,
        .elem_type = tkind(rt) == VELO_LT_LIST ? rt->elem : NULL,
        .kind = (int)n->aux,
        .genexp = n->flag,
        .filter = n->items.count != 0,
        .unpacks = n->ival != 0,
    };
    bool eligible = false;
    pv_row(pv, &s, &eligible);
    /* A List comprehension whose element holds a comprehension is never
     * rewritten (desugar_list_comprehension), so what it holds is not
     * inside a parallel element. */
    const bool par = eligible && !par_elem_has_comprehension(n);
    pv_walk(pv, n->c); /* the iterable runs once, in the caller */
    pv_walk_in(pv, n->a, par);
    pv_walk_in(pv, n->b, par);
    for (size_t i = 0; i < n->items.count; i++) {
        pv_walk_in(pv, n->items.items[i], par);
    }
}

static void
pv_walk(pv_t *pv, const velo_ast_node_t *n)
{
    if (n == NULL || pv->oom) {
        return;
    }
    if (n->kind == VELO_AST_COMPREHENSION) {
        pv_comprehension(pv, n);
        return;
    }
    if (velo_prelude_call_is_flatten(n)) {
        pv_multi_for(pv, n);
        return;
    }
    if (n->kind == VELO_AST_CALL && n->par_fill) {
        const velo_ast_node_t *e = par_call_element(n);
        if (e != NULL) {
            pv_shape_t s = {.site = n,
                            .elem = e,
                            .kind = VELO_AST_COMP_LIST,
                            .fill = true,
                            .rewritten = true};
            bool eligible = false;
            pv_row(pv, &s, &eligible);
            pv_walk_in(pv, e, true);
            return;
        }
    }
    const velo_ast_node_t *fill = acomp_fill_element(n);
    if (fill != NULL) {
        pv_shape_t s = {
            .site = n, .elem = fill, .kind = VELO_AST_COMP_LIST, .fill = true};
        bool eligible = false;
        pv_row(pv, &s, &eligible);
        pv_walk(pv, n->b);
        pv_walk_in(pv, fill, eligible);
        return;
    }
    if (velo_ast_is_chain(n)) {
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            pv->oom = true;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            pv_walk(pv, kids[i]);
        }
        free((void *)kids);
        return;
    }
    pv_walk(pv, n->a);
    pv_walk(pv, n->b);
    pv_walk(pv, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        pv_walk(pv, n->items.items[i]);
    }
}

/* A task declaration of module @p mod_id with a body that is not a generic
 * template (placement.c's filter). */
static bool
traceable(const velo_ast_node_t *d, uint16_t mod_id, bool any_mod)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           (any_mod || d->mod_id == mod_id) && !velo_ast_decl_is_generic(d) &&
           !is_par_chunk(d);
}

static void
pv_decl(pv_t *pv, const velo_ast_node_t *d, const velo_ast_node_t *owner)
{
    pv->decl = d;
    pv->owner = owner;
    pv->site_mod = d->mod_id;
    pv->nested = is_pfor_chunk(d) ? "inside a parallel for body" : NULL;
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p != NULL) {
            pv_walk(pv, p->b);
        }
    }
    pv_walk(pv, d->b);
}

/* Walk every traceable declaration of module @p mod_id (any module when
 * @p any_mod) of @p program into @p pv. */
static void
pv_program(pv_t *pv, const velo_ast_node_t *program, uint16_t mod_id,
           bool any_mod)
{
    for (size_t i = 0; i < program->items.count && !pv->oom; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (traceable(d, mod_id, any_mod)) {
            pv_decl(pv, d, NULL);
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   (any_mod || d->mod_id == mod_id) && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; j < d->b->items.count && !pv->oom; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (traceable(m, mod_id, any_mod)) {
                    pv_decl(pv, m, d);
                }
            }
        }
    }
}

size_t
velo_lang_par_trace(const velo_ast_node_t *program, uint16_t mod_id, bool json,
                    FILE *out)
{
    if (program == NULL || out == NULL) {
        return 0;
    }
    pv_t pv = {.mod = mod_id, .json = json, .out = out};
    pv.tc = velo_lang_touches_create(program);
    if (pv.tc == NULL) {
        return (size_t)-1;
    }
    pv_program(&pv, program, mod_id, false);
    velo_lang_touches_destroy(pv.tc);
    return pv.oom ? (size_t)-1 : pv.count;
}

bool
velo_lang_par_sites(const velo_ast_node_t *program, velo_lang_par_site_fn fn,
                    void *ctx)
{
    if (program == NULL || fn == NULL) {
        return false;
    }
    pv_t pv = {.site_fn = fn, .site_ctx = ctx};
    pv.tc = velo_lang_touches_create(program);
    if (pv.tc == NULL) {
        return false;
    }
    pv_program(&pv, program, 0, true);
    velo_lang_touches_destroy(pv.tc);
    return !pv.oom;
}

/* Set once by the driver before any check (a debug session), read by every
 * check after. */
static bool g_par_rewrite = true;

void
velo_lang_par_rewrite_set(bool on)
{
    g_par_rewrite = on;
}

bool
velo_lang_par_rewrite_on(void)
{
    return g_par_rewrite;
}
