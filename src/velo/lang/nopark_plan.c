/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The shared no-park write plan; the contract is nopark_plan.h's. */

#include "velo/lang/nopark_plan.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/exit_plan.h"
#include "velo/lang/waits.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

/* The exit plans this build asks for walk the body with a wait context, which
 * asks for this plan back: it answers "parks" meanwhile (only the exits are
 * read). */
static VELO_THREAD_LOCAL bool tl_np_building;

bool
velo_lang_nopark_plan_building(void)
{
    return tl_np_building;
}

struct velo_lang_nopark_plan {
    const velo_ast_node_t **calls; /* sorted by address */
    size_t n;
    size_t cap;
    bool oom;
};

static int
np_cmp(const void *x, const void *y)
{
    const velo_ast_node_t *a = *(const velo_ast_node_t *const *)x;
    const velo_ast_node_t *b = *(const velo_ast_node_t *const *)y;
    return a < b ? -1 : a > b;
}

bool
velo_lang_nopark_plan_has(const velo_lang_nopark_plan_t *plan,
                          const velo_ast_node_t *call)
{
    return plan != NULL && plan->n > 0 &&
           bsearch((const void *)&call, (const void *)plan->calls, plan->n,
                   sizeof *plan->calls, np_cmp) != NULL;
}

size_t
velo_lang_nopark_plan_count(const velo_lang_nopark_plan_t *plan)
{
    return plan != NULL ? plan->n : 0;
}

void
velo_lang_nopark_plan_destroy(velo_lang_nopark_plan_t *plan)
{
    if (plan != NULL) {
        free((void *)plan->calls);
        free(plan);
    }
}

/* The builtin @p name called by @p n: not a user task, a struct constructor or
 * a function value of the same name (the checker's own resolution). */
static bool
np_builtin(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    if (n->kind != VELO_AST_CALL || n->a == NULL ||
        n->a->kind != VELO_AST_IDENT || n->a->text_len != len ||
        memcmp(n->a->text, name, len) != 0 || n->resolved_decl != NULL) {
        return false;
    }
    if (velo_ast_call_kind_applies(n) &&
        (n->aux == (int32_t)VELO_AST_CALL_USER_TASK ||
         n->aux == (int32_t)VELO_AST_CALL_STRUCT_CTOR)) {
        return false;
    }
    return n->a->rtype == NULL || n->a->rtype->kind != VELO_LT_FUNC;
}

/* A print without `flush=` (its flush is a park twin of its own), or a
 * two-argument write. */
static bool
np_site(const velo_ast_node_t *n)
{
    if (np_builtin(n, "print", 5)) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *a = n->items.items[i];
            if (a->kind == VELO_AST_KWARG && a->text_len == 5 &&
                memcmp(a->text, "flush", 5) == 0) {
                return false;
            }
        }
        return true;
    }
    return np_builtin(n, "write", 5) && n->items.count == 2;
}

static velo_ast_visit_t
np_collect_visit(const velo_ast_node_t *n, void *ctx)
{
    velo_lang_nopark_plan_t *p = ctx;
    if (n->kind == VELO_AST_TASK_DECL || n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* another frame's sites */
    }
    if (n->kind != VELO_AST_CALL || !np_site(n)) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (p->n == p->cap) {
        size_t nc = p->cap == 0 ? 8 : p->cap * 2;
        const velo_ast_node_t **g =
            (const velo_ast_node_t **)realloc((void *)p->calls, nc * sizeof *g);
        if (g == NULL) {
            p->oom = true;
            return VELO_AST_VISIT_STOP;
        }
        p->calls = g;
        p->cap = nc;
    }
    p->calls[p->n++] = n;
    return VELO_AST_VISIT_DESCEND;
}

static void
np_collect(velo_lang_nopark_plan_t *p, const velo_ast_node_t *body)
{
    if (body != NULL && !p->oom) {
        (void)velo_ast_visit(body, np_collect_visit, p);
    }
}

/* A `.__str__(...)` call anywhere. */
static velo_ast_visit_t
np_explicit_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_CALL && n->a != NULL &&
                   n->a->kind == VELO_AST_ATTR && n->a->text_len == 7 &&
                   memcmp(n->a->text, "__str__", 7) == 0
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
np_has_site_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    return n->kind == VELO_AST_CALL && np_site(n) ? VELO_AST_VISIT_STOP
                                                  : VELO_AST_VISIT_DESCEND;
}

/* `while True:` whose body holds no `break` aimed at it. */
static bool
np_endless_loop(const velo_lang_exit_plan_t *xp, const velo_ast_node_t *s)
{
    if (s->kind != VELO_AST_WHILE || s->a == NULL ||
        s->a->kind != VELO_AST_BOOL || !s->a->flag) {
        return false;
    }
    for (size_t i = 0; i < xp->n_exits; i++) {
        if (xp->exits[i].kind == VELO_LANG_EXIT_BREAK &&
            xp->exits[i].target == s) {
            return false;
        }
    }
    return true;
}

/* Statement @p s never lets the statement after it run. */
static bool
np_never_completes(const velo_lang_exit_plan_t *xp, const velo_ast_node_t *s)
{
    return velo_ast_stmt_diverts(s, VELO_AST_FAULT_FALLS_THROUGH) ||
           np_endless_loop(xp, s);
}

/* Is @p e reachable from the start of @p n: 1 live, 0 dead (an earlier
 * statement of an enclosing block never completes), -1 not under @p n. */
static int
np_live(const velo_lang_exit_plan_t *xp, const velo_ast_node_t *n,
        const velo_ast_node_t *e)
{
    if (n == NULL) {
        return -1;
    }
    if (n == e) {
        return 1;
    }
    if (n->kind == VELO_AST_BLOCK) {
        bool reach = true;
        for (size_t i = 0; i < n->items.count; i++) {
            int r = np_live(xp, n->items.items[i], e);
            if (r >= 0) {
                return r == 1 && reach ? 1 : 0;
            }
            if (np_never_completes(xp, n->items.items[i])) {
                reach = false;
            }
        }
        return -1;
    }
    const velo_ast_node_t *kids[3] = {n->a, n->b, n->c};
    for (size_t i = 0; i < 3; i++) {
        int r = np_live(xp, kids[i], e);
        if (r >= 0) {
            return r;
        }
    }
    for (size_t i = 0; i < n->items.count; i++) {
        int r = np_live(xp, n->items.items[i], e);
        if (r >= 0) {
            return r;
        }
    }
    return -1;
}

/* The top-level defers of @p decl whose every exit is dead join the plan. */
static void
np_task_defers(velo_lang_nopark_plan_t *p, const velo_ast_node_t *program,
               const velo_ast_node_t *decl)
{
    if (decl->kind != VELO_AST_TASK_DECL || decl->b == NULL ||
        decl->is_generator) {
        return;
    }
    const velo_ast_node_t *body = decl->b;
    bool any = false;
    for (size_t i = 0; i < body->items.count; i++) {
        const velo_ast_node_t *s = body->items.items[i];
        any = any || (s->kind == VELO_AST_DEFER && s->b != NULL &&
                      velo_ast_visit(s->b, np_has_site_visit, NULL));
    }
    if (!any) {
        return;
    }
    velo_lang_exit_plan_t *xp = NULL;
    if (velo_lang_exit_plan_create(program, decl, &xp) != VELO_SUCCESS) {
        p->oom = true;
        return;
    }
    /* The task may end by falling off its body: an exit the plan does not
     * list. */
    bool falls_off = true;
    for (size_t i = 0; i < body->items.count; i++) {
        if (np_never_completes(xp, body->items.items[i])) {
            falls_off = false;
        }
    }
    bool live_exit = false;
    for (size_t i = 0; i < xp->n_exits && !live_exit; i++) {
        const velo_lang_exit_t *x = &xp->exits[i];
        if (x->in_defer != NULL || x->in_lambda != NULL || x->dead) {
            continue;
        }
        live_exit = np_live(xp, body, x->node) != 0;
    }
    if (!falls_off && !live_exit) {
        for (size_t i = 0; i < body->items.count; i++) {
            const velo_ast_node_t *s = body->items.items[i];
            if (s->kind == VELO_AST_DEFER) {
                np_collect(p, s->b);
            }
        }
    }
    velo_lang_exit_plan_destroy(xp);
}

static void
np_decl(velo_lang_nopark_plan_t *p, const velo_ast_node_t *program,
        const velo_ast_node_t *decl, bool str_ok)
{
    if (decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return;
    }
    if (decl->is_generator || (str_ok && decl->text_len == 7 &&
                               memcmp(decl->text, "__str__", 7) == 0)) {
        np_collect(p, decl->b);
    }
    np_task_defers(p, program, decl);
}

velo_error_code_t
velo_lang_nopark_plan_create(const velo_ast_node_t *program, bool latched,
                             velo_lang_nopark_plan_t **out)
{
    velo_lang_nopark_plan_t *p = calloc(1, sizeof *p);
    if (p == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    *out = p;
    if (program == NULL || !latched) {
        return VELO_SUCCESS;
    }
    tl_np_building = true;
    bool str_ok = !velo_ast_visit(program, np_explicit_visit, NULL);
    for (size_t i = 0; i < program->items.count && !p->oom; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        np_decl(p, program, d, false);
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                np_decl(p, program, d->b->items.items[m], str_ok);
            }
        }
    }
    tl_np_building = false;
    if (p->oom) {
        velo_lang_nopark_plan_destroy(p);
        *out = NULL;
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (p->n > 1) {
        qsort((void *)p->calls, p->n, sizeof *p->calls, np_cmp);
    }
    return VELO_SUCCESS;
}
