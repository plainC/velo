/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The `uses` fact (velo/lang/uses.h): the reach walk's hooks read the classes
 * the registry rows and the by-name builtins carry. This file holds no class:
 * a row or a builtin entry does. */

#include "velo/lang/uses.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/builtin_names.h"
#include "velo/lang/meta.h"   /* velo_lang_meta_native_index */
#include "velo/lang/native.h" /* the VELO_NAT_USES_* classes */
#include "velo/lang/reach.h"
#include "velo/lang/type.h"

static const struct {
    unsigned bit;
    const char *name;
} g_classes[] = {
    {VELO_NAT_USES_FS, "fs"},           {VELO_NAT_USES_NET, "net"},
    {VELO_NAT_USES_PROC, "proc"},       {VELO_NAT_USES_CLOCK, "clock"},
    {VELO_NAT_USES_ENTROPY, "entropy"}, {VELO_NAT_USES_ENV, "env"},
    {VELO_NAT_USES_EXTERN, "extern"},
};
#define USES_NCLASSES (sizeof g_classes / sizeof g_classes[0])

/* A handle operation carries both handle classes until its handle's type
 * names one. */
#define USES_HANDLE (VELO_NAT_USES_FS | VELO_NAT_USES_NET)

typedef struct {
    velo_lang_uses_t *out;
} uses_walk_t;

static void
uses_add(uses_walk_t *u, unsigned classes)
{
    u->out->classes |= classes & ~(unsigned)VELO_NAT_USES_NONE;
}

static void
uses_unknown(uses_walk_t *u, const velo_ast_node_t *at)
{
    if (!u->out->incomplete) {
        u->out->incomplete = true;
        u->out->unknown = at;
    }
}

/* @p classes narrowed by the handle a value of type @p t is. */
static unsigned
uses_by_handle(unsigned classes, const velo_lang_type_t *t)
{
    if ((classes & USES_HANDLE) != USES_HANDLE || t == NULL) {
        return classes;
    }
    switch (t->kind) {
    case VELO_LT_FILE:
        return (classes & ~USES_HANDLE) | VELO_NAT_USES_FS;
    case VELO_LT_SOCKET:
        return (classes & ~USES_HANDLE) | VELO_NAT_USES_NET;
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        return classes; /* not known: both */
    default:
        return classes & ~USES_HANDLE; /* `close(ch)`: no handle */
    }
}

static velo_ast_visit_t
uses_node(void *ctx, const velo_ast_node_t *n)
{
    uses_walk_t *u = ctx;
    switch (n->kind) {
    case VELO_AST_SLEEP:
    case VELO_AST_TIMEOUT:
        uses_add(u, VELO_NAT_USES_CLOCK);
        break;
    case VELO_AST_WITH:
        if (n->a != NULL) { /* a Domain deadline */
            uses_add(u, VELO_NAT_USES_CLOCK);
        }
        break;
    case VELO_AST_FOR:
        /* `for line in f`: each pull reads the handle. */
        if (n->b != NULL && n->b->rtype != NULL &&
            (n->b->rtype->kind == VELO_LT_FILE ||
             n->b->rtype->kind == VELO_LT_SOCKET)) {
            uses_add(u, uses_by_handle(USES_HANDLE, n->b->rtype));
        }
        break;
    default:
        break;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
uses_bodyless(void *ctx, const velo_ast_node_t *d, const velo_ast_node_t *c)
{
    uses_walk_t *u = ctx;
    if (!velo_lang_meta_is_native(d)) {
        uses_add(u, VELO_NAT_USES_EXTERN);
        return false;
    }
    const velo_lang_native_t *row =
        velo_lang_native_at(velo_lang_meta_native_index(d));
    if (row == NULL || row->uses == 0) {
        uses_unknown(u, c != NULL ? c : d);
        return false;
    }
    uses_add(u, uses_by_handle(row->uses, c != NULL && c->items.count > 0
                                              ? c->items.items[0]->rtype
                                              : NULL));
    return false;
}

/* Does @p call pass the keyword @p key (@p n bytes)? `print(..., file=f)`
 * writes the File; a `timeout=` reads the clock. */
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
uses_builtin_call(void *ctx, const velo_ast_node_t *n)
{
    uses_walk_t *u = ctx;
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
        /* A builtin method: the receiver's handle, or nothing. */
        const velo_lang_type_t *rt =
            callee->a != NULL ? callee->a->rtype : NULL;
        if (rt != NULL &&
            (rt->kind == VELO_LT_FILE || rt->kind == VELO_LT_SOCKET)) {
            uses_add(u, uses_by_handle(USES_HANDLE, rt));
        }
        return false;
    }
    if (callee->kind != VELO_AST_IDENT && callee->kind != VELO_AST_ATTR) {
        uses_unknown(u, n);
        return false;
    }
    unsigned classes = velo_lang_builtin_uses(callee->text, callee->text_len);
    if (classes == 0) {
        uses_unknown(u, n);
        return false;
    }
    if (callee->text_len == 5 && memcmp(callee->text, "print", 5) == 0 &&
        has_kwarg(n, "file", 4)) {
        classes |= VELO_NAT_USES_FS;
    }
    if (has_kwarg(n, "timeout", 7)) {
        classes |= VELO_NAT_USES_CLOCK;
    }
    uses_add(u, uses_by_handle(classes, n->items.count > 0
                                            ? n->items.items[0]->rtype
                                            : NULL));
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
uses_miss(void *ctx, velo_lang_reach_miss_t why, const velo_ast_node_t *decl,
          const velo_ast_node_t *call)
{
    (void)why;
    /* A generic struct's constructor with no field default runs nothing. */
    if (decl != NULL && decl->kind == VELO_AST_STRUCT_DECL &&
        !ctor_runs_defaults(decl)) {
        return false;
    }
    uses_unknown(ctx, call);
    return false;
}

static const velo_lang_reach_ops_t g_uses_reach = {
    .node = uses_node,
    .bodyless = uses_bodyless,
    .builtin_call = uses_builtin_call,
    .miss = uses_miss,
};

bool
velo_lang_uses_of(velo_lang_reach_t *r, const velo_ast_node_t *decl,
                  velo_lang_uses_t *out)
{
    memset(out, 0, sizeof *out);
    if (r == NULL || decl == NULL) {
        return false;
    }
    uses_walk_t u = {.out = out};
    (void)velo_lang_reach_walk(r, decl, &g_uses_reach, &u);
    return true;
}

const char *
velo_lang_uses_class_name(unsigned bit)
{
    for (size_t i = 0; i < USES_NCLASSES; i++) {
        if (g_classes[i].bit == bit) {
            return g_classes[i].name;
        }
    }
    return NULL;
}

unsigned
velo_lang_uses_class_of(const char *name, size_t len)
{
    for (size_t i = 0; i < USES_NCLASSES; i++) {
        if (strlen(g_classes[i].name) == len &&
            memcmp(g_classes[i].name, name, len) == 0) {
            return g_classes[i].bit;
        }
    }
    return 0;
}

void
velo_lang_uses_names(unsigned classes, char *buf, size_t cap)
{
    if (cap == 0) {
        return;
    }
    buf[0] = '\0';
    size_t n = 0;
    for (size_t i = 0; i < USES_NCLASSES; i++) {
        if ((classes & g_classes[i].bit) == 0) {
            continue;
        }
        int w = snprintf(buf + n, cap - n, "%s%s", n != 0 ? ", " : "",
                         g_classes[i].name);
        if (w < 0 || (size_t)w >= cap - n) {
            return;
        }
        n += (size_t)w;
    }
    if (n == 0) {
        (void)snprintf(buf, cap, "none");
    }
}
