/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_frozen_generic.c
 * @brief Checker: D10's answer for a GENERIC generator (docs/mutability-
 * design.md section 6).
 *
 * A generic generator's clones are checked after their callers, and a
 * backend's re-check sees only the clones, whose bodies carry the checker's
 * dunder rewrites and macro expansions. So its answer is not read off a
 * checked body: it is one conservative walk over the generic ORIGINAL's body,
 * which every clone reaches through its mono_from link, so the loader's check
 * and the re-check walk the same body and agree by construction. The answer
 * is memoized on the original (no check rewrites an original's body).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/prelude.h" /* velo_prelude_declares */
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h" /* method_lookup */

/* walk_shadowed's visit: counts the nodes spelling the name (a type
 * annotation names no value), and the calls of it. */
typedef struct {
    const velo_ast_node_t *name;
    size_t spelled;
    size_t called;
} walk_shadow_t;

static velo_ast_visit_t
walk_shadow_visit(const velo_ast_node_t *n, void *ctx)
{
    walk_shadow_t *v = ctx;
    const velo_ast_node_t *nm = v->name;
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT && n->a->text_len == nm->text_len &&
        memcmp(n->a->text, nm->text, nm->text_len) == 0) {
        v->called++;
    }
    if (n->kind != VELO_AST_ATTR && n->kind != VELO_AST_STRING &&
        n->kind != VELO_AST_KWARG && n->kind != VELO_AST_TYPE &&
        n->text != NULL && n->text_len == nm->text_len &&
        memcmp(n->text, nm->text, nm->text_len) == 0) {
        v->spelled++;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* May the bare callee @p name in generic original @p decl (a task, or a
 * method of @p owner) name something other than the builtin: a parameter, a
 * local or any other use of the name in @p decl (anything but a call of it),
 * or a declaration of @p program reachable under it from the declaring
 * module, other than the prelude's (which is the builtin)? The one shadowing
 * answer of both walks, asked of the original, so every check of the tree
 * answers alike. The prelude exemption holds only while every public prelude
 * declaration under a name either walk trusts reads its arguments and yields
 * or returns only what they hold. */
static bool
walk_shadowed(const velo_ast_node_t *program, const velo_ast_node_t *decl,
              const velo_ast_node_t *owner, const velo_ast_node_t *name)
{
    if (program == NULL) {
        return true;
    }
    walk_shadow_t v = {.name = name};
    for (size_t i = 0; i < decl->items.count; i++) {
        (void)velo_ast_visit(decl->items.items[i], walk_shadow_visit, &v);
    }
    (void)velo_ast_visit(decl->b, walk_shadow_visit, &v);
    if (v.spelled != v.called) {
        return true;
    }
    uint16_t mod = owner != NULL ? owner->mod_id : decl->mod_id;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d == NULL) {
            continue;
        }
        if (d->kind == VELO_AST_IMPORT) {
            /* `from X import y as <name>`: the alias may bind the name. */
            if (d->mod_id != mod) {
                continue;
            }
            for (size_t k = 0; k < d->items.count; k++) {
                const velo_ast_node_t *al = d->items.items[k]->a;
                if (al != NULL && al->text_len == name->text_len &&
                    memcmp(al->text, name->text, name->text_len) == 0) {
                    return true;
                }
            }
            continue;
        }
        if (d->text != NULL && d->text_len == name->text_len &&
            memcmp(d->text, name->text, name->text_len) == 0 &&
            !velo_prelude_declares(program, d) &&
            velo_ast_reachable_as(program, mod, d, name->text,
                                  name->text_len)) {
            return true;
        }
    }
    return false;
}

/* What an expression's value may share, as a walk can tell without types. */
enum {
    GV_OWNED = 1u << 0, /* an object a local (or a global) of the generator
                         * owns: the yield hands it out */
    GV_DFLT = 1u << 1,  /* what a defaulted parameter holds */
    GV_FRESH = 1u << 2, /* a new object at the top, built by the expression */
};

/* The fixpoint over the locals settles in at most one round per local; the
 * cap stops a walk of a body this large, which answers owned. */
#define GV_MAX_LOCALS 256

typedef struct {
    const char *name;
    uint32_t len;
    unsigned flags;
    bool mut;
    bool scalar; /* annotated with a scalar type: holds no object */
    /* Bound to anything but a builtin container: iterating it may run an
     * `__iter__` that yields what it owns. */
    bool not_container;
} gv_local_t;

typedef struct {
    const velo_ast_node_t *program; /* the merged program (walk_shadowed) */
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner; /* a method's generic struct, or NULL */
    gv_local_t locals[GV_MAX_LOCALS];
    int nlocals;
    bool overflow;
    bool changed;
    unsigned yields;
    /* walk_shadowed's answers, one bit per gv_builtin_passes_args row. */
    uint32_t shadow_asked;
    uint32_t shadow_hit;
} gv_walk_t;

static gv_local_t *
gv_local(gv_walk_t *w, const char *name, uint32_t len)
{
    for (int i = 0; i < w->nlocals; i++) {
        if (w->locals[i].len == len &&
            memcmp(w->locals[i].name, name, len) == 0) {
            return &w->locals[i];
        }
    }
    return NULL;
}

static const velo_ast_node_t *
gv_param(const gv_walk_t *w, const char *name, uint32_t len)
{
    for (size_t i = 0; i < w->decl->items.count; i++) {
        const velo_ast_node_t *p = w->decl->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM && p->text_len == len &&
            memcmp(p->text, name, len) == 0) {
            return p;
        }
    }
    return NULL;
}

/* Is annotation @p t a scalar or a str, which holds no object to share? */
static bool
gv_scalar(const velo_ast_node_t *t)
{
    static const char *const names[] = {"int",  "float", "bool",
                                        "char", "str",   "bytes"};
    if (t == NULL || t->kind != VELO_AST_TYPE || t->items.count != 0) {
        return false;
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strlen(names[i]) == t->text_len &&
            memcmp(names[i], t->text, t->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* Bind @p name (a LET, an assignment, a loop variable) to a value of
 * @p flags; an immutable binding owns a FRESH value. */
static void
gv_bind(gv_walk_t *w, const char *name, uint32_t len, unsigned flags, bool mut)
{
    gv_local_t *l = gv_local(w, name, len);
    if (l == NULL) {
        if (w->nlocals >= GV_MAX_LOCALS) {
            w->overflow = true;
            return;
        }
        l = &w->locals[w->nlocals++];
        *l = (gv_local_t){.name = name, .len = len, .mut = mut};
    }
    l->mut = l->mut || mut;
    if (l->scalar) {
        return;
    }
    unsigned add = flags & (GV_OWNED | GV_DFLT);
    if ((flags & GV_FRESH) && !l->mut) {
        add |= GV_OWNED;
    }
    if ((l->flags | add) != l->flags) {
        l->flags |= add;
        w->changed = true;
    }
}

/* A builtin (a name nothing shadows: walk_shadowed) whose result holds
 * only what its arguments do. */
static bool
gv_builtin_passes_args(gv_walk_t *w, const velo_ast_node_t *callee)
{
    static const char *const names[] = {
        "enumerate", "zip", "range", "reversed", "sorted", "len",   "min",
        "max",       "sum", "abs",   "str",      "int",    "float", "bool",
    };
    _Static_assert(sizeof names / sizeof names[0] <= 32,
                   "one shadow_asked bit per row");
    if (callee == NULL || callee->kind != VELO_AST_IDENT) {
        return false;
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strlen(names[i]) == callee->text_len &&
            memcmp(names[i], callee->text, callee->text_len) == 0) {
            uint32_t bit = 1u << i;
            if ((w->shadow_asked & bit) == 0) {
                w->shadow_asked |= bit;
                if (walk_shadowed(w->program, w->decl, w->owner, callee)) {
                    w->shadow_hit |= bit;
                }
            }
            return (w->shadow_hit & bit) == 0;
        }
    }
    return false;
}

static unsigned gv_expr(gv_walk_t *w, const velo_ast_node_t *e);

/* Is annotation @p t a builtin container (its iteration runs no
 * `__iter__`)? */
static bool
gv_container(const velo_ast_node_t *t)
{
    static const char *const seqs[] = {"List", "Dict",  "Set", "Tuple",
                                       "str",  "bytes", "Chan"};
    if (t == NULL || t->kind != VELO_AST_TYPE) {
        return false;
    }
    for (size_t i = 0; i < sizeof seqs / sizeof seqs[0]; i++) {
        if (strlen(seqs[i]) == t->text_len &&
            memcmp(seqs[i], t->text, t->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* Does iterating @p it run no `__iter__` the walk cannot see: a literal, a
 * comprehension, a builtin's result, a name bound only to those or annotated
 * with a builtin container, or `self.<field>` of such a field? */
static bool
gv_iterates_builtin(gv_walk_t *w, const velo_ast_node_t *it)
{
    switch (it->kind) {
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_STRING:
    case VELO_AST_BYTES:
        return true;
    case VELO_AST_CALL:
        return gv_builtin_passes_args(w, it->a);
    case VELO_AST_IDENT: {
        const gv_local_t *l = gv_local(w, it->text, it->text_len);
        if (l != NULL) {
            return !l->not_container;
        }
        const velo_ast_node_t *p = gv_param(w, it->text, it->text_len);
        return p != NULL && gv_container(p->a);
    }
    case VELO_AST_ATTR: {
        const velo_ast_node_t *b = it->a;
        if (w->owner == NULL || b == NULL || b->kind != VELO_AST_IDENT ||
            b->text_len != 4 || memcmp(b->text, "self", 4) != 0 ||
            gv_local(w, b->text, b->text_len) != NULL) {
            return false;
        }
        for (size_t i = 0; i < w->owner->items.count; i++) {
            const velo_ast_node_t *f = w->owner->items.items[i];
            if (f != NULL && f->kind == VELO_AST_FIELD &&
                f->text_len == it->text_len &&
                memcmp(f->text, it->text, it->text_len) == 0) {
                return gv_container(f->a);
            }
        }
        return false;
    }
    default:
        return false;
    }
}

/* Name @p name was bound to @p value (NULL: an element, a capture), annotated
 * @p ann: unless both say a builtin container, iterating it is unseen. */
static void
gv_note_kind(gv_walk_t *w, const char *name, uint32_t len,
             const velo_ast_node_t *ann, const velo_ast_node_t *value)
{
    gv_local_t *l = gv_local(w, name, len);
    if (l == NULL || gv_container(ann)) {
        return;
    }
    if (!l->not_container &&
        (value == NULL || !gv_iterates_builtin(w, value))) {
        l->not_container = true;
        w->changed = true;
    }
}

/* What an iteration over @p it hands each loop variable: what @p it holds,
 * or owned when the loop may run an `__iter__`. */
static unsigned
gv_elements(gv_walk_t *w, const velo_ast_node_t *it)
{
    unsigned f = gv_expr(w, it) & (GV_OWNED | GV_DFLT);
    if (it == NULL || !gv_iterates_builtin(w, it)) {
        f |= GV_OWNED;
    }
    return f;
}

static unsigned
gv_children(gv_walk_t *w, const velo_ast_node_t *e)
{
    unsigned f = gv_expr(w, e->a) | gv_expr(w, e->b) | gv_expr(w, e->c);
    for (size_t i = 0; i < e->items.count; i++) {
        f |= gv_expr(w, e->items.items[i]);
    }
    return f & (GV_OWNED | GV_DFLT);
}

static unsigned
gv_name(gv_walk_t *w, const velo_ast_node_t *e)
{
    const gv_local_t *l = gv_local(w, e->text, e->text_len);
    unsigned f = l != NULL ? l->flags : 0;
    const velo_ast_node_t *p = gv_param(w, e->text, e->text_len);
    if (p != NULL) {
        return f | (p->b != NULL && !gv_scalar(p->a) ? GV_DFLT : 0);
    }
    /* Not a parameter nor any local: a global, a constant or a name this
     * walk does not bind (a match capture), which the generator may own. */
    return l != NULL ? f : GV_OWNED;
}

/* A store of a value of @p flags into @p target (a field, an element, or
 * through a call): the value may be read back through its root name. */
static void
gv_store_root(gv_walk_t *w, const velo_ast_node_t *target, unsigned flags)
{
    const velo_ast_node_t *root = target;
    while (root != NULL &&
           (root->kind == VELO_AST_ATTR || root->kind == VELO_AST_INDEX ||
            root->kind == VELO_AST_KWARG)) {
        root = root->a;
    }
    if (root != NULL && root->kind == VELO_AST_IDENT &&
        (flags & (GV_OWNED | GV_DFLT)) != 0) {
        gv_bind(w, root->text, root->text_len, flags & (GV_OWNED | GV_DFLT),
                false);
    }
}

static unsigned
gv_call(gv_walk_t *w, const velo_ast_node_t *e)
{
    const velo_ast_node_t *callee = e->a;
    unsigned args = 0;
    for (size_t i = 0; i < e->items.count; i++) {
        args |= gv_expr(w, e->items.items[i]);
    }
    args &= GV_OWNED | GV_DFLT;
    if (!gv_builtin_passes_args(w, callee)) {
        /* A method may store its arguments into its receiver (`a.append(c)`)
         * and a task into a `mut` argument: each may then hand them on. */
        if (callee != NULL && callee->kind == VELO_AST_ATTR) {
            gv_store_root(w, callee->a, args);
        }
        for (size_t i = 0; i < e->items.count; i++) {
            gv_store_root(w, e->items.items[i], args);
        }
    }
    if (callee != NULL && callee->kind == VELO_AST_ATTR) {
        unsigned recv = gv_expr(w, callee->a) & (GV_OWNED | GV_DFLT);
        if ((callee->text_len == 4 && memcmp(callee->text, "copy", 4) == 0) ||
            (callee->text_len == 8 &&
             memcmp(callee->text, "deepcopy", 8) == 0)) {
            return GV_FRESH | recv | args;
        }
        return GV_FRESH | GV_OWNED | recv | args;
    }
    if (gv_builtin_passes_args(w, callee)) {
        return GV_FRESH | args;
    }
    /* Any other callable: its result may be what it owns, a generator's
     * elements included. */
    return GV_FRESH | GV_OWNED | args;
}

static unsigned
gv_expr(gv_walk_t *w, const velo_ast_node_t *e)
{
    if (e == NULL) {
        return 0;
    }
    switch (e->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_FSTRING:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
        return 0;
    case VELO_AST_IDENT:
        return gv_name(w, e);
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_BINARY:
    case VELO_AST_UNARY:
    case VELO_AST_CHAIN:
    case VELO_AST_SLICE:
        /* A new value; an operator may run a dunder that returns what its
         * operands hold. */
        return GV_FRESH | gv_children(w, e);
    case VELO_AST_COMPREHENSION:
        gv_bind(w, e->text, e->text_len, gv_elements(w, e->c), false);
        gv_note_kind(w, e->text, e->text_len, NULL, NULL);
        return GV_FRESH | gv_children(w, e);
    case VELO_AST_ATTR:
    case VELO_AST_INDEX:
        /* A `@property` or a `__getitem__` may build a new value. */
        return GV_FRESH | gv_children(w, e);
    case VELO_AST_TRYPROP:
    case VELO_AST_KWARG:
        return gv_children(w, e);
    case VELO_AST_COND:
        (void)gv_expr(w, e->a); /* walked for its stores */
        return gv_expr(w, e->b) | gv_expr(w, e->c);
    case VELO_AST_CALL:
        return gv_call(w, e);
    default:
        /* A lambda (its captures), an await, anything else: owned. A meta
         * node may expand to a store the walk cannot see, so the generator
         * is owned outright. */
        if (e->kind == VELO_AST_META || e->kind == VELO_AST_META_QUOTE) {
            w->yields |= GV_OWNED;
        }
        (void)gv_children(w, e); /* walked for its stores (a lambda's body) */
        return GV_OWNED | GV_FRESH;
    }
}

static void gv_stmt(gv_walk_t *w, const velo_ast_node_t *s);

/* Bind every name pattern @p pat captures to a part of a subject of
 * @p subj. */
static void
gv_pattern(gv_walk_t *w, const velo_ast_node_t *pat, unsigned subj)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE && pat->text != NULL) {
        gv_bind(w, pat->text, pat->text_len, subj, false);
        gv_note_kind(w, pat->text, pat->text_len, NULL, NULL);
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        gv_pattern(w, pat->items.items[i], subj);
    }
    gv_pattern(w, pat->b, subj); /* a variant pattern's binding */
}

static void
gv_block(gv_walk_t *w, const velo_ast_node_t *b)
{
    if (b == NULL) {
        return;
    }
    if (b->kind != VELO_AST_BLOCK) {
        gv_stmt(w, b);
        return;
    }
    for (size_t i = 0; i < b->items.count; i++) {
        gv_stmt(w, b->items.items[i]);
    }
}

/* Every part of statement @p s: a block as statements, anything else as an
 * expression walked for its stores (a condition, a deadline). */
static void
gv_parts(gv_walk_t *w, const velo_ast_node_t *s)
{
    const velo_ast_node_t *parts[3] = {s->a, s->b, s->c};
    for (int k = 0; k < 3; k++) {
        const velo_ast_node_t *p = parts[k];
        if (p == NULL) {
            continue;
        }
        if (p->kind == VELO_AST_BLOCK || p->kind == VELO_AST_IF ||
            p->kind == VELO_AST_META_IF) {
            gv_block(w, p);
        } else {
            (void)gv_expr(w, p);
        }
    }
    for (size_t i = 0; i < s->items.count; i++) {
        gv_stmt(w, s->items.items[i]);
    }
}

static void
gv_stmt(gv_walk_t *w, const velo_ast_node_t *s)
{
    if (s == NULL) {
        return;
    }
    switch (s->kind) {
    case VELO_AST_LET:
        if (gv_scalar(s->a)) {
            (void)gv_expr(w, s->b); /* walked for its stores */
            gv_bind(w, s->text, s->text_len, 0, s->flag);
            gv_local_t *l = gv_local(w, s->text, s->text_len);
            if (l != NULL) {
                l->scalar = true;
                l->flags = 0;
            }
            return;
        }
        gv_bind(w, s->text, s->text_len, gv_expr(w, s->b), s->flag);
        gv_note_kind(w, s->text, s->text_len, s->a, s->b);
        return;
    case VELO_AST_ASSIGN:
        if (s->a != NULL && s->a->kind == VELO_AST_IDENT) {
            gv_bind(w, s->a->text, s->a->text_len, gv_expr(w, s->b), false);
            gv_note_kind(w, s->a->text, s->a->text_len, NULL, s->b);
        } else {
            gv_store_root(w, s->a, gv_expr(w, s->b));
        }
        return;
    case VELO_AST_YIELD:
        w->yields |= gv_expr(w, s->a);
        return;
    case VELO_AST_FOR: {
        /* `for k, v in it`: the further targets ride in items. */
        unsigned el = gv_elements(w, s->b);
        gv_bind(w, s->text, s->text_len, el, false);
        gv_note_kind(w, s->text, s->text_len, NULL, NULL);
        for (size_t i = 0; i < s->items.count; i++) {
            const velo_ast_node_t *t = s->items.items[i];
            if (t != NULL && t->kind == VELO_AST_IDENT) {
                gv_bind(w, t->text, t->text_len, el, false);
                gv_note_kind(w, t->text, t->text_len, NULL, NULL);
            }
        }
        gv_block(w, s->c);
        return;
    }
    case VELO_AST_EXPR_STMT:
        (void)gv_expr(w, s->a);
        return;
    case VELO_AST_META:
    case VELO_AST_META_QUOTE:
    case VELO_AST_META_FOR:
        /* A statement macro may store through a hole the walk cannot see. */
        w->yields |= GV_OWNED;
        return;
    case VELO_AST_IF:
    case VELO_AST_META_IF:
    case VELO_AST_WHILE:
    case VELO_AST_BLOCK:
    case VELO_AST_MATCH_CASE:
    case VELO_AST_DEFER:
    case VELO_AST_WITH:
    case VELO_AST_TIMEOUT:
        gv_parts(w, s);
        return;
    case VELO_AST_MATCH: {
        unsigned subj = gv_expr(w, s->a) & (GV_OWNED | GV_DFLT);
        for (size_t i = 0; i < s->items.count; i++) {
            const velo_ast_node_t *arm = s->items.items[i];
            if (arm != NULL) {
                gv_pattern(w, arm->a, subj);
                (void)gv_expr(w, arm->b); /* the guard, for its stores */
                gv_block(w, arm->c);
            }
        }
        return;
    }
    default:
        /* Any other statement (a return, a select and its arms, a
         * transaction, a sleep): every part. */
        gv_parts(w, s);
        return;
    }
}

/* @ref tc_generic_gen_owns (typecheck_frozen.h). */
unsigned
tc_generic_gen_owns(const tc_t *tc, const velo_ast_node_t *gen,
                    const velo_ast_node_t *owner)
{
    const velo_ast_node_t *o = gen;
    while (o->mono_from != NULL) {
        o = o->mono_from;
    }
    if (o->gen_owns_stamp != 0) {
        return o->gen_owns_stamp;
    }
    unsigned out = TC_GEN_STAMPED | TC_GEN_OWNED;
    gv_walk_t *w = calloc(1, sizeof *w);
    if (w != NULL) {
        w->program = tc != NULL ? tc->program : NULL;
        w->decl = o;
        while (owner != NULL && owner->mono_from != NULL) {
            owner = owner->mono_from;
        }
        w->owner = owner;
        /* Each round only grows a local's flags, so it settles. */
        for (int round = 0; round <= GV_MAX_LOCALS; round++) {
            w->changed = false;
            gv_block(w, o->b);
            if (!w->changed || w->overflow) {
                break;
            }
        }
        if (!w->overflow && !w->changed) {
            out = TC_GEN_STAMPED;
            if (w->yields & GV_OWNED) {
                out |= TC_GEN_OWNED;
            }
            if (w->yields & GV_DFLT) {
                out |= TC_GEN_DEFAULT;
            }
        }
        free(w);
    }
    /* A memo on the original, the tree's rather than one check's: the
     * original's body is the one every check of the tree walks. The node is
     * the program's, written here as a checker AST annotation is. */
    ((velo_ast_node_t *)o)->gen_owns_stamp = (uint8_t)out;
    return out;
}

/* ---- D4 for a generic struct's method (tc_generic_mut_below) ----------- */

/* A method's mut_below_stamp: not yet (0), no, yes, or its walk is running
 * (a call back into it answers yes). */
#define MB_STAMP_NO 1u
#define MB_STAMP_YES 2u
#define MB_STAMP_BUSY 3u

typedef struct {
    const tc_t *tc;
    const velo_ast_node_t *owner;  /* the generic original struct */
    const velo_ast_node_t *method; /* the original method walked */
    const char *self;
    uint32_t self_len;
    /* Locals that may name an object below `self` (`r = self.x`). */
    const char *alias[GV_MAX_LOCALS];
    uint32_t alias_len[GV_MAX_LOCALS];
    int nalias;
    bool overflow;
    bool changed;
    bool below;
    /* walk_shadowed's answers, one bit per mb_builtin_reads row. */
    uint32_t shadow_asked;
    uint32_t shadow_hit;
} mb_walk_t;

static bool
mb_is_alias(const mb_walk_t *w, const velo_ast_node_t *id)
{
    for (int i = 0; i < w->nalias; i++) {
        if (w->alias_len[i] == id->text_len &&
            memcmp(w->alias[i], id->text, id->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* The annotation of the owner's field `f` when @p recv is `self.<f>`, or
 * NULL. */
static const velo_ast_node_t *
mb_member_ann(const mb_walk_t *w, const velo_ast_node_t *recv)
{
    if (recv == NULL || recv->kind != VELO_AST_ATTR || recv->a == NULL ||
        recv->a->kind != VELO_AST_IDENT || w->owner == NULL ||
        recv->a->text_len != w->self_len ||
        memcmp(recv->a->text, w->self, w->self_len) != 0) {
        return NULL;
    }
    for (size_t i = 0; i < w->owner->items.count; i++) {
        const velo_ast_node_t *f = w->owner->items.items[i];
        if (f != NULL && f->kind == VELO_AST_FIELD &&
            f->text_len == recv->text_len &&
            memcmp(f->text, recv->text, recv->text_len) == 0) {
            return f->a;
        }
    }
    return NULL;
}

/* Is @p recv `self.<f>` where the owner's field `f` is a builtin container
 * or a str (its methods are the builtin ones, by name)? */
static bool
mb_container_member(const mb_walk_t *w, const velo_ast_node_t *recv)
{
    return gv_container(mb_member_ann(w, recv));
}

/* walk_shadowed, for the walked method. */
static bool
mb_shadowed(const mb_walk_t *w, const velo_ast_node_t *name)
{
    return walk_shadowed(w->tc != NULL ? w->tc->program : NULL, w->method,
                         w->owner, name);
}

/* Is call @p e a fresh value sharing nothing it could be mutated through: a
 * `.deepcopy()` of a builtin-container member, or a fresh-spine builtin
 * (tc_fresh_spine_operand) over one whose members are scalars or strs (the
 * spine is new, its members the member's)? */
static bool
mb_fresh_call(const mb_walk_t *w, const velo_ast_node_t *e)
{
    const velo_ast_node_t *c = e->a;
    if (c != NULL && c->kind == VELO_AST_ATTR && c->text_len == 8 &&
        memcmp(c->text, "deepcopy", 8) == 0) {
        return gv_container(mb_member_ann(w, c->a));
    }
    const velo_ast_node_t *named = NULL;
    const velo_ast_node_t *op = tc_fresh_spine_operand(e, &named);
    if (op == NULL || (named != NULL && mb_shadowed(w, named))) {
        return false;
    }
    const velo_ast_node_t *ann = mb_member_ann(w, op);
    if (!gv_container(ann)) {
        return false;
    }
    for (size_t i = 0; i < ann->items.count; i++) {
        if (!gv_scalar(ann->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* How far below `self` @p e names an object: -1 when it is not rooted at
 * `self` or an alias of a member; 0 for `self` itself; else at least 1. */
static int
mb_self_depth(const mb_walk_t *w, const velo_ast_node_t *e)
{
    int hops = 0;
    for (;;) {
        if (e != NULL &&
            (e->kind == VELO_AST_ATTR || e->kind == VELO_AST_INDEX ||
             e->kind == VELO_AST_SLICE || e->kind == VELO_AST_TRYPROP)) {
            e = e->a;
            hops++;
        } else if (e != NULL && e->kind == VELO_AST_CALL && e->a != NULL &&
                   e->a->kind == VELO_AST_ATTR && !mb_fresh_call(w, e)) {
            /* A method's result may be a borrowing return of its receiver
             * or below it (`self.at().a = 5`). */
            e = e->a->a;
            hops++;
        } else {
            break;
        }
    }
    if (e == NULL || e->kind != VELO_AST_IDENT) {
        return -1;
    }
    if (e->text_len == w->self_len &&
        memcmp(e->text, w->self, e->text_len) == 0) {
        return hops;
    }
    return mb_is_alias(w, e) ? hops + 1 : -1;
}

/* Does @p e's value name, or hold, an object below `self` (or `self`
 * itself inside a container): a member read, a call on `self` or a member or
 * with an argument rooted there (a borrowing return), a conditional, or a
 * container or comprehension holding one? */
static bool
mb_names_below(const mb_walk_t *w, const velo_ast_node_t *e)
{
    if (e == NULL) {
        return false;
    }
    switch (e->kind) {
    case VELO_AST_COND:
        return mb_names_below(w, e->b) || mb_names_below(w, e->c);
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
        for (size_t i = 0; i < e->items.count; i++) {
            if (mb_self_depth(w, e->items.items[i]) == 0 ||
                mb_names_below(w, e->items.items[i])) {
                return true;
            }
        }
        return false;
    case VELO_AST_COMPREHENSION:
        return mb_self_depth(w, e->a) == 0 || mb_names_below(w, e->a) ||
               mb_names_below(w, e->b) || mb_self_depth(w, e->c) >= 0 ||
               mb_names_below(w, e->c);
    case VELO_AST_CALL:
        if (mb_fresh_call(w, e)) {
            return false;
        }
        if (e->a != NULL && e->a->kind == VELO_AST_ATTR &&
            mb_self_depth(w, e->a->a) >= 0) {
            return true;
        }
        for (size_t i = 0; i < e->items.count; i++) {
            const velo_ast_node_t *a = e->items.items[i];
            if (a != NULL && a->kind == VELO_AST_KWARG) {
                a = a->a;
            }
            if (mb_self_depth(w, a) >= 0 || mb_names_below(w, a)) {
                return true;
            }
        }
        return false;
    default:
        return mb_self_depth(w, e) >= 1;
    }
}

static void
mb_alias(mb_walk_t *w, const char *name, uint32_t len)
{
    for (int i = 0; i < w->nalias; i++) {
        if (w->alias_len[i] == len && memcmp(w->alias[i], name, len) == 0) {
            return;
        }
    }
    if (w->nalias >= GV_MAX_LOCALS) {
        w->overflow = true;
        return;
    }
    w->alias[w->nalias] = name;
    w->alias_len[w->nalias++] = len;
    w->changed = true;
}

/* Is @p callee a builtin container's or str's method that does not mutate
 * its receiver (asked only of such a member: mb_container_member)? */
static bool
mb_reads_only(const velo_ast_node_t *callee)
{
    static const char *const names[] = {
        "copy",  "deepcopy", "get",   "keys",       "values",   "items",
        "index", "count",    "find",  "startswith", "endswith", "split",
        "strip", "join",     "lower", "upper",      "contains", "replace",
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strlen(names[i]) == callee->text_len &&
            memcmp(names[i], callee->text, callee->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* A builtin (a name nothing shadows: walk_shadowed) that only reads its
 * arguments. */
static bool
mb_builtin_reads(mb_walk_t *w, const velo_ast_node_t *callee)
{
    static const char *const names[] = {
        "print", "len",  "str",   "repr",  "int",       "float",  "bool",
        "min",   "max",  "sum",   "abs",   "hash",      "sorted", "list",
        "set",   "dict", "tuple", "range", "enumerate", "zip",    "reversed",
    };
    _Static_assert(sizeof names / sizeof names[0] <= 32,
                   "one shadow_asked bit per row");
    if (callee == NULL || callee->kind != VELO_AST_IDENT) {
        return false;
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strlen(names[i]) == callee->text_len &&
            memcmp(names[i], callee->text, callee->text_len) == 0) {
            uint32_t bit = 1u << i;
            if ((w->shadow_asked & bit) == 0) {
                w->shadow_asked |= bit;
                if (mb_shadowed(w, callee)) {
                    w->shadow_hit |= bit;
                }
            }
            return (w->shadow_hit & bit) == 0;
        }
    }
    return false;
}

static void mb_expr(mb_walk_t *w, const velo_ast_node_t *e);

/* A call: a method on a member (or an alias) may mutate it; a `mut self`
 * method of the owner on `self` may mutate below it (its own stamp); an
 * argument rooted at `self` may be a `mut` parameter's. */
static void
mb_call(mb_walk_t *w, const velo_ast_node_t *e)
{
    const velo_ast_node_t *callee = e->a;
    if (callee != NULL && callee->kind == VELO_AST_ATTR) {
        int d = mb_self_depth(w, callee->a);
        if (d >= 1 &&
            !(mb_container_member(w, callee->a) && mb_reads_only(callee))) {
            w->below = true;
        } else if (d == 0) {
            const velo_ast_node_t *m =
                w->owner != NULL
                    ? method_lookup(w->owner, callee->text, callee->text_len)
                    : NULL;
            if (m == NULL || (m->items.count > 0 && m->items.items[0]->flag &&
                              tc_generic_mut_below(w->tc, m, w->owner))) {
                w->below = true;
            }
        }
        mb_expr(w, callee->a);
    } else {
        mb_expr(w, callee);
    }
    bool builtin = mb_builtin_reads(w, callee);
    for (size_t i = 0; i < e->items.count; i++) {
        const velo_ast_node_t *a = e->items.items[i];
        if (a != NULL && a->kind == VELO_AST_KWARG) {
            a = a->a;
        }
        if (!builtin && mb_self_depth(w, a) >= 0) {
            w->below = true;
        }
        mb_expr(w, a);
    }
}

static void
mb_expr(mb_walk_t *w, const velo_ast_node_t *e)
{
    if (e == NULL || w->below) {
        return;
    }
    switch (e->kind) {
    case VELO_AST_META:
    case VELO_AST_META_QUOTE:
    case VELO_AST_LAMBDA:
        /* A macro may store through a hole; a lambda may capture `self`. */
        w->below = true;
        return;
    case VELO_AST_CALL:
        mb_call(w, e);
        return;
    case VELO_AST_COMPREHENSION:
        if (mb_self_depth(w, e->c) >= 0 || mb_names_below(w, e->c)) {
            mb_alias(w, e->text, e->text_len);
        }
        break;
    default:
        break;
    }
    mb_expr(w, e->a);
    mb_expr(w, e->b);
    mb_expr(w, e->c);
    for (size_t i = 0; i < e->items.count; i++) {
        mb_expr(w, e->items.items[i]);
    }
}

static void mb_stmt(mb_walk_t *w, const velo_ast_node_t *s);

static void
mb_block(mb_walk_t *w, const velo_ast_node_t *b)
{
    if (b == NULL) {
        return;
    }
    if (b->kind != VELO_AST_BLOCK) {
        mb_stmt(w, b);
        return;
    }
    for (size_t i = 0; i < b->items.count && !w->below; i++) {
        mb_stmt(w, b->items.items[i]);
    }
}

static void
mb_pattern(mb_walk_t *w, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE && pat->text != NULL) {
        mb_alias(w, pat->text, pat->text_len);
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        mb_pattern(w, pat->items.items[i]);
    }
    mb_pattern(w, pat->b); /* a variant pattern's binding */
}

static void
mb_stmt(mb_walk_t *w, const velo_ast_node_t *s)
{
    if (s == NULL || w->below) {
        return;
    }
    switch (s->kind) {
    case VELO_AST_LET:
        mb_expr(w, s->b);
        if (mb_names_below(w, s->b) || mb_self_depth(w, s->b) == 0) {
            mb_alias(w, s->text, s->text_len);
        }
        return;
    case VELO_AST_ASSIGN: {
        mb_expr(w, s->b);
        if (s->a != NULL && s->a->kind == VELO_AST_IDENT) {
            if (mb_names_below(w, s->b) || mb_self_depth(w, s->b) == 0) {
                mb_alias(w, s->a->text, s->a->text_len);
            }
            return;
        }
        if (s->a != NULL &&
            (s->a->kind == VELO_AST_TUPLE || s->a->kind == VELO_AST_LIST)) {
            /* `r, n = (self.x, 1)`: every target may name the value's. */
            for (size_t i = 0; i < s->a->items.count; i++) {
                const velo_ast_node_t *t = s->a->items.items[i];
                if (t != NULL && t->kind == VELO_AST_IDENT &&
                    mb_names_below(w, s->b)) {
                    mb_alias(w, t->text, t->text_len);
                }
            }
            return;
        }
        /* A store mutates the place's base: below `self` when the base is a
         * member or an alias. */
        if (s->a != NULL && mb_self_depth(w, s->a) >= 2) {
            w->below = true;
        }
        mb_expr(w, s->a);
        return;
    }
    case VELO_AST_FOR:
        mb_expr(w, s->b);
        if (mb_self_depth(w, s->b) >= 0 || mb_names_below(w, s->b)) {
            mb_alias(w, s->text, s->text_len);
            for (size_t i = 0; i < s->items.count; i++) {
                const velo_ast_node_t *t = s->items.items[i];
                if (t != NULL && t->kind == VELO_AST_IDENT) {
                    mb_alias(w, t->text, t->text_len);
                }
            }
        }
        mb_block(w, s->c);
        return;
    case VELO_AST_MATCH:
        mb_expr(w, s->a);
        for (size_t i = 0; i < s->items.count; i++) {
            const velo_ast_node_t *arm = s->items.items[i];
            if (arm == NULL) {
                continue;
            }
            if (mb_self_depth(w, s->a) >= 0 || mb_names_below(w, s->a)) {
                mb_pattern(w, arm->a);
            }
            mb_expr(w, arm->b);
            mb_block(w, arm->c);
        }
        return;
    case VELO_AST_META:
    case VELO_AST_META_QUOTE:
    case VELO_AST_META_FOR:
        w->below = true;
        return;
    case VELO_AST_DEL:
        /* `del self.x[k]`: a store into the target's base. */
        if (mb_self_depth(w, s->a) >= 2) {
            w->below = true;
        }
        mb_expr(w, s->a);
        return;
    case VELO_AST_EXPR_STMT:
    case VELO_AST_RETURN:
    case VELO_AST_YIELD:
    case VELO_AST_FAIL:
    case VELO_AST_RAISE:
        mb_expr(w, s->a);
        return;
    default:
        /* A compound statement: its condition and its blocks. */
        if (s->a != NULL && s->a->kind != VELO_AST_BLOCK) {
            mb_expr(w, s->a);
        }
        mb_block(w, s->a != NULL && s->a->kind == VELO_AST_BLOCK ? s->a : NULL);
        mb_block(w, s->b);
        mb_block(w, s->c);
        for (size_t i = 0; i < s->items.count; i++) {
            mb_stmt(w, s->items.items[i]);
        }
        return;
    }
}

/* @ref tc_generic_mut_below (typecheck_frozen.h). */
bool
tc_generic_mut_below(const tc_t *tc, const velo_ast_node_t *m,
                     const velo_ast_node_t *owner)
{
    const velo_ast_node_t *o = m;
    while (o->mono_from != NULL) {
        o = o->mono_from;
    }
    while (owner != NULL && owner->mono_from != NULL) {
        owner = owner->mono_from;
    }
    if (o->mut_below_stamp != 0) {
        return o->mut_below_stamp != MB_STAMP_NO;
    }
    ((velo_ast_node_t *)o)->mut_below_stamp = MB_STAMP_BUSY;
    bool below = true;
    mb_walk_t *w = calloc(1, sizeof *w);
    const velo_ast_node_t *self = o->items.count > 0 ? o->items.items[0] : NULL;
    if (w != NULL && self != NULL && self->kind == VELO_AST_PARAM) {
        w->tc = tc;
        w->owner = owner;
        w->method = o;
        w->self = self->text;
        w->self_len = self->text_len;
        /* Each round only adds aliases, so it settles. */
        for (int round = 0; round <= GV_MAX_LOCALS; round++) {
            w->changed = false;
            mb_block(w, o->b);
            if (!w->changed || w->overflow || w->below) {
                break;
            }
        }
        below = w->below || w->overflow || w->changed;
    }
    free(w);
    /* Memoized on the original, like the D10 answer. */
    ((velo_ast_node_t *)o)->mut_below_stamp =
        (uint8_t)(below ? MB_STAMP_YES : MB_STAMP_NO);
    return below;
}
