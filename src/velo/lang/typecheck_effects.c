/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_effects.c
 * @brief FUNCTION EFFECTS: the back pass that makes every function value's
 *        effect set exact, and the settling copies it runs on
 *        (docs/function-effects-design.md).
 *
 * A function type carries an EFFECT SET (tc_sig_t.effects): `parks` (a call
 * may suspend the calling task) and `mutates` (a call may write state the
 * callee captured, which the call site cannot see). assignable() orders
 * the sets pure <= {parks} <= {parks, mutates}; an unwritten effect
 * position is PURE (DEC-FX-2), so a lambda that parks does not fit a
 * `(int) -> int` slot.
 *
 * WHERE A SET COMES FROM. A lambda's and a task's are INFERRED from the
 * body (DEC-FX-7): the checker types the value from the node's fx_stamp
 * (ast.h), and this pass, after every body and clone has been checked,
 * computes the exact set from the RECORDED bodies:
 *   - `parks`: the defer rule's walk (typecheck_defer.c tc_fx_body_parks),
 *     a call through a function value answered by the value's own type;
 *   - `mutates`, for a lambda: the read-only-dunder walk with the lambda's
 *     CAPTURES as its roots (typecheck_dunder.c tc_fx_lambda_mutates). A
 *     task captures nothing and has no receiver, so it never `mutates`
 *     (DEC-FX-6: a `mut` parameter is visible at every call site).
 *
 * WHY COPIES. A body can be read only once it is recorded, and a value
 * can be typed before the body it names is checked (a lambda calling a
 * task declared below its own). So the pass GROWS each stamp to the exact
 * set and reports whether one grew. The check also REWRITES the tree it
 * checks (generic clones, `@typeof` / `@if` folds), and a rewrite made from
 * a stale stamp would survive into a second check of the same tree. So the
 * driver (typecheck_impl) settles the stamps on throwaway copies first
 * (tc_fx_probe_copy): each copy is checked and its stamps are carried into
 * SEEDS keyed by source position (tc_fx_seeds_carry), until a copy's settle
 * grows nothing; then the real check runs once on the untouched tree, every
 * value typed from its node's stamp OR its seed (tc_fx_seed_of). Keying by
 * position (plus a lambda's structural fingerprint) folds a generic clone's
 * copy of a node into one seed (the union of the instantiations' effects,
 * conservative) and finds a task an expansion generates anew. No effect refuses
 * a copy (tc_fx_probing), so every copy reaches its settle. One settle step
 * moves an effect one hop along a chain of function values, and each seed only
 * ascends a four-element lattice, so 2 * targets + 1 copies always suffice. A
 * program with no function value takes no copy.
 *
 * RUNS ON THE RECORDING CHECK ONLY, like the rules beside it.
 */

#include "velo/lang/typecheck_effects.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/lexer.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/waits.h"
#include "velo/types.h"

typedef struct {
    const velo_ast_node_t **items;
    size_t n;
    size_t cap;
    bool oom;
} fx_targets_t;

static void
fx_push(fx_targets_t *t, const velo_ast_node_t *d)
{
    for (size_t i = 0; i < t->n; i++) {
        if (t->items[i] == d) {
            return;
        }
    }
    if (t->n == t->cap) {
        size_t nc = t->cap == 0 ? 16 : t->cap * 2;
        const velo_ast_node_t **na = (const velo_ast_node_t **)realloc(
            (void *)t->items, nc * sizeof *na);
        if (na == NULL) {
            t->oom = true;
            return;
        }
        t->items = na;
        t->cap = nc;
    }
    t->items[t->n++] = d;
}

/* Every function value of the program: each lambda, and each task named in
 * a VALUE position (an IDENT / module-member ATTR the checker stamped with
 * its TASK_DECL; a call's callee is not stamped that way). */
static velo_ast_visit_t
fx_collect_visit(const velo_ast_node_t *n, void *ctx)
{
    fx_targets_t *t = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        fx_push(t, n);
    } else if ((n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) &&
               n->resolved_decl != NULL &&
               n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        fx_push(t, n->resolved_decl);
    }
    return t->oom ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* The exact effect set of @p d (a LAMBDA or a TASK_DECL). */
static uint8_t
fx_exact(tc_t *tc, const velo_ast_node_t *program, velo_lang_waits_t *w,
         const velo_lang_capture_plan_t *plan, const velo_ast_node_t *d,
         bool *oom)
{
    uint8_t fx = 0;
    if (tc_fx_body_parks(w, d, oom)) {
        fx |= VELO_LANG_FX_PARKS;
    }
    if (*oom || d->kind != VELO_AST_LAMBDA) {
        return fx;
    }
    const velo_lang_capture_set_t *set = velo_lang_capture_plan_find(plan, d);
    if (set != NULL && set->count > 0 &&
        tc_fx_lambda_mutates(tc, program, d, set->caps, set->count, oom)) {
        fx |= VELO_LANG_FX_MUTATES;
    }
    return fx;
}

bool
tc_fx_settle(tc_t *tc, const velo_ast_node_t *program,
             const velo_ast_node_t **grown)
{
    *grown = NULL;
    if (tc->failed || tc->types == NULL) {
        return false;
    }
    fx_targets_t t = {0};
    for (size_t i = 0; i < program->items.count && !t.oom; i++) {
        (void)velo_ast_visit(program->items.items[i], fx_collect_visit, &t);
    }
    if (t.oom) {
        free((void *)t.items);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, program, "out of memory");
        return false;
    }
    if (t.n == 0) {
        return false;
    }
    velo_lang_waits_t *w = velo_lang_waits_create(program);
    /* The capture plan refuses a program a backend refuses too (a lambda
     * over VELO_LANG_MAX_CAPTURES); its lambdas then keep their stamps and
     * the backend reports it. */
    velo_lang_capture_plan_t *plan = NULL;
    bool oom =
        w == NULL || velo_lang_capture_plan_create(program, &plan, NULL) ==
                         VELO_ERROR_OUT_OF_MEMORY;
    bool grew = false;
    for (size_t i = 0; i < t.n && !oom; i++) {
        velo_ast_node_t *d = (velo_ast_node_t *)t.items[i];
        uint8_t fx = fx_exact(tc, program, w, plan, d, &oom);
        if (!oom && (fx & ~d->fx_stamp) != 0) {
            d->fx_stamp |= fx;
            if (!grew) {
                *grown = d;
            }
            grew = true;
        }
    }
    velo_lang_capture_plan_destroy(plan);
    velo_lang_waits_destroy(w);
    free((void *)t.items);
    if (oom) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, program, "out of memory");
        return false;
    }
    return grew;
}

/* ------------------------------------------------- the settling copies --- */

/* THE PROBE SCAN: does a USER module of @p program hold a function value
 * -- a lambda, or a name in a value position (not a call's callee) that some
 * task of the program is called? Syntactic and conservative. The standard
 * library's own modules are not scanned: none of them holds a lambda or a
 * task taken as a value, which test_lang_typecheck_function_effects pins
 * (fx_stdlib_needs_no_copy), so their stamps are exact at zero without a
 * copy; a user lambda calling a stdlib task still sees that task's body
 * through the settle walk. */
typedef struct {
    const char *text;
    uint32_t len;
    uint16_t mod; /* the module that reaches the name (bare / quals only) */
} fx_name_t;

static int
fx_name_cmp(const void *a, const void *b)
{
    const fx_name_t *x = a;
    const fx_name_t *y = b;
    if (x->mod != y->mod) {
        return x->mod < y->mod ? -1 : 1;
    }
    uint32_t m = x->len < y->len ? x->len : y->len;
    int c = memcmp(x->text, y->text, m);
    if (c != 0) {
        return c;
    }
    return x->len < y->len ? -1 : (x->len > y->len ? 1 : 0);
}

typedef struct {
    fx_name_t *names; /* every task's name, sorted (fx_name_cmp) */
    size_t n;
    /* The task names a BARE identifier of a user module can reach (a user
     * module's own tasks, and what a `from X import` names or, for `*`,
     * every task of X), and the qualifiers a dotted `X.task` can (an
     * `import X` / `import X as Y`), each sorted. */
    fx_name_t *bare;
    size_t nbare;
    size_t bare_cap;
    fx_name_t *quals;
    size_t nquals;
    size_t quals_cap;
    /* The UNKNOWN-NAME mode: names a value position of a user module may
     * know -- its own declarations and bindings and what its imports bind,
     * keyed by that module, sorted. A value-position name in none may be a
     * task an item macro generates. In the YES mode: a task's parameters. */
    fx_name_t *known;
    size_t nknown;
    size_t known_cap;
    /* Every declared type's name (struct, sum, enum, protocol, refinement),
     * sorted: an `INDEX` on one is type arguments. */
    fx_name_t *types;
    size_t ntypes;
    size_t types_cap;
    uint16_t cur_mod; /* the module of the declaration being scanned */
    bool unknown_mode;
    bool oom;
    bool found;
} fx_scan_t;

static bool
fx_in_mod(const fx_name_t *set, size_t n, const char *text, uint32_t len,
          uint16_t mod)
{
    fx_name_t key = {text, len, mod};
    return text != NULL && n > 0 &&
           bsearch(&key, set, n, sizeof *set, fx_name_cmp) != NULL;
}

static bool
fx_in(const fx_name_t *set, size_t n, const char *text, uint32_t len)
{
    fx_name_t key = {text, len, 0};
    return text != NULL && n > 0 &&
           bsearch(&key, set, n, sizeof *set, fx_name_cmp) != NULL;
}

/* Does @p n -- a bare IDENT or a dotted `X.name` -- name a task a user
 * module can reach that way? */
static bool
fx_names_task(const fx_scan_t *t, const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_IDENT) {
        return fx_in_mod(t->bare, t->nbare, n->text, n->text_len, t->cur_mod);
    }
    return n->kind == VELO_AST_ATTR && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT &&
           fx_in_mod(t->quals, t->nquals, n->a->text, n->a->text_len,
                     t->cur_mod) &&
           fx_in(t->names, t->n, n->text, n->text_len);
}

static bool
fx_push_name_mod(fx_name_t **set, size_t *n, size_t *cap, const char *text,
                 uint32_t len, uint16_t mod)
{
    if (text == NULL || len == 0) {
        return true;
    }
    if (*n == *cap) {
        size_t nc = *cap == 0 ? 64 : *cap * 2;
        fx_name_t *na = (fx_name_t *)realloc(*set, nc * sizeof *na);
        if (na == NULL) {
            return false;
        }
        *set = na;
        *cap = nc;
    }
    (*set)[(*n)++] = (fx_name_t){text, len, mod};
    return true;
}

static bool
fx_push_name(fx_name_t **set, size_t *n, size_t *cap, const char *text,
             uint32_t len)
{
    return fx_push_name_mod(set, n, cap, text, len, 0);
}

static velo_ast_visit_t
fx_scan_visit(const velo_ast_node_t *n, void *ctx)
{
    fx_scan_t *t = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        t->found = true;
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        (n->a->kind == VELO_AST_IDENT || n->a->kind == VELO_AST_ATTR)) {
        /* The callee names what is called, not a value: walk its base (an
         * ATTR's receiver) and the arguments only. */
        if (n->a->kind == VELO_AST_ATTR) {
            (void)velo_ast_visit(n->a->a, fx_scan_visit, t);
        }
        for (size_t i = 0; i < n->items.count && !t->found; i++) {
            (void)velo_ast_visit(n->items.items[i], fx_scan_visit, t);
        }
        return t->found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    if (t->unknown_mode) {
        if (n->kind == VELO_AST_INDEX && n->a != NULL &&
            n->a->kind == VELO_AST_IDENT &&
            (is_builtin_type_name(n->a->text, n->a->text_len) ||
             fx_in(t->types, t->ntypes, n->a->text, n->a->text_len))) {
            /* `Tensor[F32, [2, 3]]`, `Box[int]`: type arguments, no value. */
            return VELO_AST_VISIT_SKIP;
        }
        if (n->kind == VELO_AST_META) {
            return VELO_AST_VISIT_SKIP; /* a macro's arguments are syntax */
        }
        if (n->kind == VELO_AST_INDEX && n->a != NULL &&
            n->a->kind == VELO_AST_IDENT &&
            fx_in_mod(t->known, t->nknown, n->a->text, n->a->text_len,
                      t->cur_mod)) {
            /* A known base (a local's `xs[...]`): its index is a value. */
            (void)velo_ast_visit(n->b, fx_scan_visit, t);
            for (size_t i = 0; i < n->items.count && !t->found; i++) {
                (void)velo_ast_visit(n->items.items[i], fx_scan_visit, t);
            }
            return t->found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
        }
        if (n->kind == VELO_AST_ATTR && n->a != NULL &&
            n->a->kind == VELO_AST_IDENT &&
            fx_in_mod(t->quals, t->nquals, n->a->text, n->a->text_len,
                      t->cur_mod) &&
            !fx_in(t->names, t->n, n->text, n->text_len)) {
            /* `X.name` of an imported module X naming no task yet. */
            t->found = true;
            return VELO_AST_VISIT_STOP;
        }
        if (n->kind == VELO_AST_IDENT && n->text != NULL &&
            !fx_names_task(t, n) &&
            !is_builtin_type_name(n->text, n->text_len) &&
            !fx_in_mod(t->known, t->nknown, n->text, n->text_len, t->cur_mod)) {
            t->found = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    }
    /* A bare name the task takes as a PARAMETER shadows a task of that name
     * across its whole body (a local does not: it binds from its statement
     * on). */
    if ((n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) &&
        fx_names_task(t, n) &&
        (n->kind != VELO_AST_IDENT ||
         !fx_in_mod(t->known, t->nknown, n->text, n->text_len, t->cur_mod))) {
        t->found = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
fx_know(fx_scan_t *t, const char *text, uint32_t len)
{
    if (!t->oom && !fx_push_name_mod(&t->known, &t->nknown, &t->known_cap, text,
                                     len, t->cur_mod)) {
        t->oom = true;
    }
}

static void
fx_know_targets(fx_scan_t *t, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_IDENT) {
        fx_know(t, n->text, n->text_len);
    }
    for (size_t i = 0; i < n->items.count; i++) {
        fx_know_targets(t, n->items.items[i]);
    }
}

/* Every name a binding introduces: a parameter, a field, a `let`, an
 * assignment's target names, a loop / comprehension / pattern / `with` /
 * `case` name. Imprecision only costs a copy, never a verdict. */
static velo_ast_visit_t
fx_bindings_visit(const velo_ast_node_t *n, void *ctx)
{
    fx_scan_t *t = ctx;
    switch (n->kind) {
    case VELO_AST_PARAM:
    case VELO_AST_FIELD:
    case VELO_AST_LET:
    case VELO_AST_FOR:
    case VELO_AST_PATTERN:
    case VELO_AST_WITH:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_COMPREHENSION:
        fx_know(t, n->text, n->text_len);
        break;
    case VELO_AST_ASSIGN:
        fx_know_targets(t, n->a);
        break;
    default:
        break;
    }
    return t->oom ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* tc_mod_is_stdlib for an IMPORTED module: the entry module (a census's
 * `stdlib:<m>.velo` included) is the program under check. */
static bool
fx_mod_is_stdlib(const velo_ast_node_t *program, uint16_t mod)
{
    return mod != 0 && tc_mod_is_stdlib(program, mod);
}

/* Does declaration @p d carry a decorator naming one of the @p nmacros
 * `@macro` tasks (an ITEM macro: it may generate a task the user then takes
 * as a value)? */
static bool
fx_invokes_item_macro(const velo_ast_node_t *d,
                      const velo_ast_node_t *const *macros, size_t nmacros)
{
    for (size_t k = 0; k < d->metas.count; k++) {
        const velo_ast_node_t *m = d->metas.items[k];
        for (size_t i = 0; m != NULL && i < nmacros; i++) {
            if (m->text_len == macros[i]->text_len &&
                memcmp(m->text, macros[i]->text, m->text_len) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* Scan user declaration @p d with @p t in its current mode: a task's body
 * and parameter defaults (its own name and parameters are no value
 * position), or the whole of any other declaration. In the YES mode a
 * task's parameters shadow a task name in its body. */
static void
fx_scan_decl(fx_scan_t *t, const velo_ast_node_t *d)
{
    t->cur_mod = d->mod_id;
    if (d->kind != VELO_AST_TASK_DECL) {
        (void)velo_ast_visit(d, fx_scan_visit, t);
        return;
    }
    if (t->unknown_mode) {
        (void)velo_ast_visit(d->b, fx_scan_visit, t);
        for (size_t k = 0; k < d->items.count && !t->found; k++) {
            (void)velo_ast_visit(d->items.items[k]->b, fx_scan_visit, t);
        }
        return;
    }
    /* A default is checked in the outer scope: no parameter shadows it. */
    t->nknown = 0;
    for (size_t k = 0; k < d->items.count && !t->found; k++) {
        (void)velo_ast_visit(d->items.items[k]->b, fx_scan_visit, t);
    }
    for (size_t k = 0; k < d->items.count; k++) {
        fx_know(t, d->items.items[k]->text, d->items.items[k]->text_len);
    }
    if (t->known != NULL) {
        qsort(t->known, t->nknown, sizeof *t->known, fx_name_cmp);
    }
    if (!t->found) {
        (void)velo_ast_visit(d->b, fx_scan_visit, t);
    }
    t->nknown = 0;
}

/* Fill @p t's reachable-name sets (bare, quals, types); false on OOM. */
static bool
fx_scan_sets(fx_scan_t *t, const velo_ast_node_t *program)
{
    bool ok = true;
    for (size_t i = 0; i < program->items.count && ok; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_SUM_DECL ||
            d->kind == VELO_AST_ENUM_DECL ||
            d->kind == VELO_AST_PROTOCOL_DECL ||
            d->kind == VELO_AST_REFINE_DECL) {
            ok = fx_push_name(&t->types, &t->ntypes, &t->types_cap, d->text,
                              d->text_len);
        }
        if (d->kind == VELO_AST_TASK_DECL &&
            !fx_mod_is_stdlib(program, d->mod_id)) {
            ok = ok && fx_push_name_mod(&t->bare, &t->nbare, &t->bare_cap,
                                        d->text, d->text_len, d->mod_id);
        }
        if (d->kind != VELO_AST_IMPORT ||
            fx_mod_is_stdlib(program, d->mod_id)) {
            continue;
        }
        if (d->flag) { /* `import X [as Y]`: reached as `X.name` only */
            const velo_ast_node_t *q = d->a != NULL ? d->a : d;
            ok = ok && fx_push_name_mod(&t->quals, &t->nquals, &t->quals_cap,
                                        q->text, q->text_len, d->mod_id);
        } else if (d->items.count == 0) { /* `from X import *` */
            for (size_t k = 0; k < program->items.count && ok; k++) {
                const velo_ast_node_t *e = program->items.items[k];
                if (e->kind == VELO_AST_TASK_DECL &&
                    e->mod_id == d->import_from) {
                    ok = fx_push_name_mod(&t->bare, &t->nbare, &t->bare_cap,
                                          e->text, e->text_len, d->mod_id);
                }
            }
        } else {
            for (size_t k = 0; k < d->items.count && ok; k++) {
                const velo_ast_node_t *it = d->items.items[k];
                const velo_ast_node_t *local = it->a != NULL ? it->a : it;
                ok = fx_push_name_mod(&t->bare, &t->nbare, &t->bare_cap,
                                      local->text, local->text_len, d->mod_id);
            }
        }
    }
    if (ok) {
        qsort(t->names, t->n, sizeof *t->names, fx_name_cmp);
        if (t->bare != NULL) {
            qsort(t->bare, t->nbare, sizeof *t->bare, fx_name_cmp);
        }
        if (t->quals != NULL) {
            qsort(t->quals, t->nquals, sizeof *t->quals, fx_name_cmp);
        }
        if (t->types != NULL) {
            qsort(t->types, t->ntypes, sizeof *t->types, fx_name_cmp);
        }
    }
    return ok;
}

/* Fill @p t's `known` set, per user module: the module's own declarations
 * and bindings and every name its imports bind (each declaration of X for a
 * `from X import *`). */
static void
fx_know_reachable(fx_scan_t *t, const velo_ast_node_t *program)
{
    t->nknown = 0;
    for (size_t i = 0; i < program->items.count && !t->oom; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (fx_mod_is_stdlib(program, d->mod_id)) {
            continue;
        }
        t->cur_mod = d->mod_id;
        fx_know(t, d->text, d->text_len);
        if (d->kind != VELO_AST_IMPORT) {
            (void)velo_ast_visit(d, fx_bindings_visit, t);
            continue;
        }
        if (d->a != NULL) {
            fx_know(t, d->a->text, d->a->text_len); /* `as Y` */
        }
        for (size_t k = 0; k < d->items.count; k++) {
            const velo_ast_node_t *it = d->items.items[k];
            fx_know(t, it->text, it->text_len);
            if (it->a != NULL) {
                fx_know(t, it->a->text, it->a->text_len);
            }
        }
        for (size_t k = 0;
             !d->flag && d->items.count == 0 && k < program->items.count; k++) {
            const velo_ast_node_t *e = program->items.items[k];
            if (e->mod_id == d->import_from && e->kind != VELO_AST_IMPORT) {
                fx_know(t, e->text, e->text_len);
            }
        }
    }
}

static void
fx_scan_free(fx_scan_t *t, const velo_ast_node_t **macros)
{
    free(t->names);
    free(t->bare);
    free(t->quals);
    free(t->types);
    free(t->known);
    free((void *)macros);
}

tc_fx_probe_t
tc_fx_needs_probe(const velo_ast_node_t *program)
{
    size_t ntasks = 0;
    size_t nmacros = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            ntasks++;
            nmacros += has_macro_attr(d) ? 1 : 0;
        }
    }
    fx_scan_t t = {0};
    t.names = (fx_name_t *)malloc((ntasks + 1) * sizeof *t.names);
    const velo_ast_node_t **macros =
        (const velo_ast_node_t **)malloc((nmacros + 1) * sizeof *macros);
    if (t.names == NULL || macros == NULL) {
        fx_scan_free(&t, macros);
        return TC_FX_PROBE_YES; /* conservative under OOM */
    }
    const size_t macro_cap = nmacros;
    nmacros = 0;
    bool user_macro = false;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && t.n < ntasks) {
            t.names[t.n++] = (fx_name_t){d->text, d->text_len};
            if (has_macro_attr(d) && nmacros < macro_cap) {
                macros[nmacros++] = d;
                /* A user's own macro may expand to a function value
                 * anywhere (an expression macro too): copies. */
                user_macro =
                    user_macro || !fx_mod_is_stdlib(program, d->mod_id);
            }
        }
    }
    if (user_macro || !fx_scan_sets(&t, program)) {
        fx_scan_free(&t, macros);
        return TC_FX_PROBE_YES;
    }
    bool item_macro = false;
    for (size_t i = 0; i < program->items.count && !t.found && !t.oom; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        /* A stdlib module is never scanned: a future stdlib macro template
         * holding a function value would be refused, never accepted. */
        if (fx_mod_is_stdlib(program, d->mod_id) ||
            d->kind == VELO_AST_IMPORT) {
            continue; /* an import names what it imports, not a value */
        }
        item_macro = item_macro || fx_invokes_item_macro(d, macros, nmacros);
        fx_scan_decl(&t, d);
    }
    if (t.found || t.oom) {
        fx_scan_free(&t, macros);
        return TC_FX_PROBE_YES;
    }
    bool unknown = false;
    if (item_macro) {
        /* An item macro may generate a task a user value names: worth a
         * synthesis-only copy only when a user value position names
         * something its module's declarations, bindings and imports do
         * not. */
        fx_know_reachable(&t, program);
        if (t.known != NULL) {
            qsort(t.known, t.nknown, sizeof *t.known, fx_name_cmp);
        }
        t.unknown_mode = true;
        for (size_t i = 0; i < program->items.count && !t.found && !t.oom;
             i++) {
            const velo_ast_node_t *d = program->items.items[i];
            if (!fx_mod_is_stdlib(program, d->mod_id) &&
                d->kind != VELO_AST_IMPORT) {
                fx_scan_decl(&t, d);
            }
        }
        unknown = t.found || t.oom;
    }
    fx_scan_free(&t, macros);
    return unknown ? TC_FX_PROBE_AFTER_SYNTH : TC_FX_PROBE_NONE;
}

/* Clone every node of @p src into @p dst; false on OOM (@p dst then holds
 * what was cloned, for tc_fx_probe_free). */
static bool
fx_clone_list(velo_ast_list_t *dst, const velo_ast_list_t *src)
{
    dst->items = NULL;
    dst->count = 0;
    dst->cap = 0;
    if (src->count == 0) {
        return true;
    }
    dst->items = (velo_ast_node_t **)calloc(src->count, sizeof *dst->items);
    if (dst->items == NULL) {
        return false;
    }
    dst->cap = src->count;
    for (size_t i = 0; i < src->count; i++) {
        velo_ast_node_t *c = velo_ast_clone(src->items[i]);
        if (c == NULL && src->items[i] != NULL) {
            return false;
        }
        dst->items[dst->count++] = c;
    }
    return true;
}

velo_ast_node_t *
tc_fx_probe_copy(const velo_ast_node_t *program)
{
    velo_ast_node_t *shell = (velo_ast_node_t *)malloc(sizeof *shell);
    if (shell == NULL) {
        return NULL;
    }
    /* The PROGRAM's scalars and borrowed slices; every list and pool it
     * owns is replaced below, so the copy shares nothing it could write. */
    *shell = *program;
    shell->aux_tokens = NULL;
    shell->naux_tokens = 0;
    shell->owned = (velo_ast_list_t){0};
    shell->owned_texts = NULL;
    shell->nowned_texts = 0;
    shell->owned_texts_cap = 0;
    shell->size_pins = NULL;
    shell->nsize_pins = 0;
    shell->size_pins_cap = 0;
    shell->frame_pool = NULL;
    shell->nframe_pool = 0;
    shell->frame_pool_cap = 0;
    shell->spelled_args = (velo_ast_list_t){0};
    bool ok = fx_clone_list(&shell->items, &program->items);
    if (ok) {
        ok = fx_clone_list(&shell->metas, &program->metas);
    } else {
        shell->metas = (velo_ast_list_t){0};
    }
    if (ok) {
        ok = fx_clone_list(&shell->actions, &program->actions);
    } else {
        shell->actions = (velo_ast_list_t){0};
    }
    if (!ok) {
        tc_fx_probe_free(shell);
        return NULL;
    }
    return shell;
}

void
tc_fx_probe_free(velo_ast_node_t *shell)
{
    if (shell == NULL) {
        return;
    }
    /* velo_ast_free's PROGRAM arm, by hand: the shell itself was malloc'd
     * here and every list it holds is its own. */
    for (size_t i = 0; i < shell->items.count; i++) {
        velo_ast_node_t *d = shell->items.items[i];
        if (d != NULL && !d->prog_owned) {
            velo_ast_free(d);
        }
    }
    free((void *)shell->items.items);
    for (size_t i = 0; i < shell->metas.count; i++) {
        velo_ast_free(shell->metas.items[i]);
    }
    free((void *)shell->metas.items);
    for (size_t i = 0; i < shell->actions.count; i++) {
        velo_ast_free(shell->actions.items[i]);
    }
    free((void *)shell->actions.items);
    free((void *)shell->spelled_args.items);
    velo_ast_free_expansions(shell);
    for (size_t i = 0; i < shell->naux_tokens; i++) {
        velo_token_list_destroy(&shell->aux_tokens[i]);
    }
    free(shell->aux_tokens);
    free(shell);
}

typedef struct {
    tc_fx_seeds_t *seeds;
    size_t ntargets;
    bool oom;
} fx_carry_t;

/* A lambda's STRUCTURAL FINGERPRINT: FNV-1a over its subtree's node kinds
 * and lexemes, in a fixed walk order. It tells apart the distinct lambdas a
 * macro template authors, which all carry the invocation's one position. */
static velo_ast_visit_t
fx_shape_visit(const velo_ast_node_t *n, void *ctx)
{
    uint32_t *h = ctx;
    *h = (*h ^ (uint32_t)n->kind) * 16777619u;
    for (uint32_t i = 0; i < n->text_len && n->text != NULL; i++) {
        *h = (*h ^ (uint8_t)n->text[i]) * 16777619u;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
tc_fx_shape_of(velo_ast_node_t *lambda)
{
    if (lambda->fx_shape != 0) {
        return; /* taken once per node: a second check of it reads that */
    }
    uint32_t h = 2166136261u;
    (void)velo_ast_visit(lambda, fx_shape_visit, &h);
    lambda->fx_shape = h;
}

static uint32_t
fx_shape(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_LAMBDA ? n->fx_shape : 0;
}

static bool
fx_seed_matches(const tc_fx_seed_t *e, const velo_ast_node_t *n, uint32_t shape)
{
    bool task = n->kind == VELO_AST_TASK_DECL;
    return e->kind_is_task == task && e->line == n->line && e->col == n->col &&
           e->mod_id == n->mod_id && e->shape == shape &&
           (!task || (e->name_len == n->text_len &&
                      memcmp(e->name, n->text, n->text_len) == 0));
}

static velo_ast_visit_t
fx_carry_visit(const velo_ast_node_t *n, void *ctx)
{
    fx_carry_t *c = ctx;
    if (n->kind != VELO_AST_LAMBDA && n->kind != VELO_AST_TASK_DECL) {
        return VELO_AST_VISIT_DESCEND;
    }
    c->ntargets++;
    if (n->fx_stamp == 0) {
        return VELO_AST_VISIT_DESCEND;
    }
    tc_fx_seeds_t *s = c->seeds;
    uint32_t shape = fx_shape(n);
    for (size_t i = 0; i < s->n; i++) {
        if (fx_seed_matches(&s->items[i], n, shape)) {
            s->items[i].stamp |= n->fx_stamp;
            return VELO_AST_VISIT_DESCEND;
        }
    }
    if (s->n == s->cap) {
        size_t nc = s->cap == 0 ? 16 : s->cap * 2;
        tc_fx_seed_t *na = (tc_fx_seed_t *)realloc(s->items, nc * sizeof *na);
        if (na == NULL) {
            c->oom = true;
            return VELO_AST_VISIT_STOP;
        }
        s->items = na;
        s->cap = nc;
    }
    bool task = n->kind == VELO_AST_TASK_DECL;
    char *name = NULL;
    if (task) {
        /* Owned: a generated task's name is a lexeme of the copy's own
         * pool, freed with the copy. */
        name = (char *)malloc(n->text_len + 1);
        if (name == NULL) {
            c->oom = true;
            return VELO_AST_VISIT_STOP;
        }
        memcpy(name, n->text, n->text_len);
        name[n->text_len] = '\0';
    }
    s->items[s->n++] = (tc_fx_seed_t){.name = name,
                                      .shape = shape,
                                      .name_len = task ? n->text_len : 0,
                                      .line = n->line,
                                      .col = n->col,
                                      .mod_id = n->mod_id,
                                      .kind_is_task = task,
                                      .stamp = n->fx_stamp};
    return VELO_AST_VISIT_DESCEND;
}

bool
tc_fx_seeds_carry(tc_fx_seeds_t *seeds, const velo_ast_node_t *shell,
                  size_t *ntargets)
{
    fx_carry_t c = {.seeds = seeds};
    for (size_t i = 0; i < shell->items.count && !c.oom; i++) {
        (void)velo_ast_visit(shell->items.items[i], fx_carry_visit, &c);
    }
    *ntargets = c.ntargets;
    return !c.oom;
}

uint8_t
tc_fx_seed_of(const tc_t *tc, const velo_ast_node_t *n)
{
    const tc_fx_seeds_t *s = tc->fx_seeds;
    if (s == NULL || s->n == 0) {
        return 0;
    }
    uint32_t shape = fx_shape(n);
    for (size_t i = 0; i < s->n; i++) {
        if (fx_seed_matches(&s->items[i], n, shape)) {
            return s->items[i].stamp;
        }
    }
    return 0;
}

void
tc_fx_seeds_destroy(tc_fx_seeds_t *seeds)
{
    for (size_t i = 0; i < seeds->n; i++) {
        free((void *)seeds->items[i].name);
    }
    free(seeds->items);
    *seeds = (tc_fx_seeds_t){0};
}

/* ---- reaching a `mutates` function value -------------------------------- */

/* The walk behind tc_ann_reaches_mutates and tc_type_reaches_mutates: may a
 * value of a type hold a `mutates` function value? Conservative: what it
 * cannot resolve counts as yes. */
typedef struct {
    const velo_ast_node_t *prog;
    const velo_ast_node_t *seen[256]; /* type declarations already walked */
    size_t nseen;
} mut_reach_t;

/* By spelling alone: the walk answers for a name, not a resolved binding. */
static bool
mr_same_text(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, text, len) == 0;
}

static bool ann_reaches_mutates(mut_reach_t *r, const velo_ast_node_t *ann,
                                const velo_ast_node_t *tparams);

static bool
decl_reaches_mutates(mut_reach_t *r, const velo_ast_node_t *d)
{
    for (size_t i = 0; i < r->nseen; i++) {
        if (r->seen[i] == d) {
            return false; /* its answer is the walk already under way */
        }
    }
    if (r->nseen == sizeof(r->seen) / sizeof(r->seen[0])) {
        return true;
    }
    r->seen[r->nseen++] = d;
    switch (d->kind) {
    case VELO_AST_STRUCT_DECL:
        for (size_t i = 0; i < d->items.count; i++) {
            const velo_ast_node_t *f = d->items.items[i];
            if (f->kind != VELO_AST_FIELD ||
                ann_reaches_mutates(r, f->a, d->c)) {
                return true;
            }
        }
        return false;
    case VELO_AST_SUM_DECL:
        for (size_t i = 0; i < d->items.count; i++) {
            if (ann_reaches_mutates(r, d->items.items[i], NULL)) {
                return true;
            }
        }
        return false;
    case VELO_AST_REFINE_DECL:
        return ann_reaches_mutates(r, d->a, NULL);
    case VELO_AST_ENUM_DECL:
        return false;
    case VELO_AST_PROTOCOL_DECL:
        /* Whatever converts to it is one of the program's structs or sums
         * that satisfies it. */
        for (size_t i = 0; i < r->prog->items.count; i++) {
            const velo_ast_node_t *o = r->prog->items.items[i];
            if (((o->kind == VELO_AST_STRUCT_DECL &&
                  struct_satisfies_protocol(o, d)) ||
                 (o->kind == VELO_AST_SUM_DECL &&
                  sum_satisfies_protocol(o, d))) &&
                decl_reaches_mutates(r, o)) {
                return true;
            }
        }
        return false;
    default:
        return true;
    }
}

static bool
name_reaches_mutates(mut_reach_t *r, const velo_ast_node_t *n,
                     const velo_ast_node_t *tparams)
{
    if (n->text == NULL || mr_same_text(n, "any", 3) ||
        mr_same_text(n, "Func", 4)) {
        return true;
    }
    for (size_t i = 0; tparams != NULL && i < tparams->items.count; i++) {
        if (mr_same_text(tparams->items.items[i], n->text, n->text_len)) {
            return false; /* its argument is walked where the type is used */
        }
    }
    if (is_builtin_type_name(n->text, n->text_len)) {
        return false;
    }
    bool found = false;
    for (size_t i = 0; i < r->prog->items.count; i++) {
        const velo_ast_node_t *d = r->prog->items.items[i];
        if ((d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_SUM_DECL ||
             d->kind == VELO_AST_REFINE_DECL || d->kind == VELO_AST_ENUM_DECL ||
             d->kind == VELO_AST_PROTOCOL_DECL) &&
            mr_same_text(d, n->text, n->text_len)) {
            found = true;
            if (decl_reaches_mutates(r, d)) {
                return true;
            }
        }
    }
    return !found; /* an alias or a qualified name: not resolved here */
}

static bool
ann_reaches_mutates(mut_reach_t *r, const velo_ast_node_t *ann,
                    const velo_ast_node_t *tparams)
{
    if (ann == NULL) {
        return false;
    }
    if (ann->kind == VELO_AST_FUNC_TYPE &&
        (ann->ival & VELO_LANG_FX_MUTATES) != 0) {
        return true;
    }
    if (ann->kind == VELO_AST_TYPE &&
        (mr_same_text(ann, "Array", 5) || mr_same_text(ann, "Tensor", 6))) {
        return false; /* numeric storage: a dtype and a shape, no value */
    }
    if ((ann->kind == VELO_AST_TYPE || ann->kind == VELO_AST_IDENT) &&
        name_reaches_mutates(r, ann, tparams)) {
        return true;
    }
    if (ann->kind != VELO_AST_TYPE && ann->kind != VELO_AST_IDENT &&
        (ann_reaches_mutates(r, ann->a, tparams) ||
         ann_reaches_mutates(r, ann->b, tparams) ||
         ann_reaches_mutates(r, ann->c, tparams))) {
        return true;
    }
    for (size_t i = 0; i < ann->items.count; i++) {
        if (ann_reaches_mutates(r, ann->items.items[i], tparams)) {
            return true;
        }
    }
    return false;
}

bool
tc_ann_reaches_mutates(const tc_t *tc, const velo_ast_node_t *ann)
{
    mut_reach_t r = {.prog = tc->program, .nseen = 0};
    return ann_reaches_mutates(&r, ann, NULL);
}

static bool
type_reaches_mutates(mut_reach_t *r, const type_t *t, int depth)
{
    if (t == NULL) {
        return false;
    }
    if (depth > 32) {
        return true;
    }
    switch (t->kind) {
    case TY_ANY:
        return true;
    case TY_FUNC:
        if (t->sig == NULL || (tc_fx_cmp(t->sig) & VELO_LANG_FX_MUTATES) != 0 ||
            type_reaches_mutates(r, &t->sig->ret, depth + 1)) {
            return true;
        }
        for (int i = 0; i < t->sig->nparams; i++) {
            if (type_reaches_mutates(r, &t->sig->params[i], depth + 1)) {
                return true;
            }
        }
        return false;
    case TY_STRUCT:
    case TY_SUM:
    case TY_PROTOCOL:
    case TY_ERRUNION:
        if (t->sdecl == NULL || decl_reaches_mutates(r, t->sdecl)) {
            return true;
        }
        break;
    default:
        break;
    }
    for (uint32_t i = 0; t->kind == TY_TUPLE && i < t->nelems; i++) {
        if (t->elems != NULL &&
            type_reaches_mutates(r, t->elems[i], depth + 1)) {
            return true;
        }
    }
    return type_reaches_mutates(r, t->elem, depth + 1) ||
           type_reaches_mutates(r, t->key, depth + 1);
}

bool
tc_type_reaches_mutates(const tc_t *tc, type_t ty)
{
    mut_reach_t r = {.prog = tc->program, .nseen = 0};
    return type_reaches_mutates(&r, &ty, 0);
}
