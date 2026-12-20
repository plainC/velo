/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_limits.c
 * @brief The checker enforces the language's fixed limits
 * (velo/lang/lang_limits.h) with a message at the source position, so a
 * program that exceeds one is refused identically on both backends instead
 * of failing in one (a VM compile error, a native decline, a C compile
 * error) and running on the other.
 *
 * The rows the checker reads here: select arms, defers armed at once in one
 * body, a method's parameters, a lambda's captures. A task's parameters
 * (check_task) and loop nesting (tc_t::loops) are enforced where the
 * checker's own tables are, and asserted equal to the same table.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_visit.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/lang_limits.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"

typedef struct {
    tc_t *tc;
    bool saw_lambda;
} lim_t;

/* The walk callback. A BLOCK's tag is the defers armed when it was entered:
 * its own defers arm one by one and a nested statement sees those before
 * it, the way both backends' block-scoped defer stacks count. */
static void
lim_walk(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag, void *ctx)
{
    lim_t *l = ctx;
    switch (n->kind) {
    case VELO_AST_SELECT: {
        int arms = 0;
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm->kind != VELO_AST_CASE && arm->kind != VELO_AST_READABLE &&
                arm->kind != VELO_AST_RECV_ARM) {
                continue;
            }
            if (++arms > VELO_LANG_LIMIT_SELECT_ARMS) {
                tc_fail(l->tc, VELO_ERROR_LANG_TYPE, arm,
                        "a select takes at most %d arms",
                        VELO_LANG_LIMIT_SELECT_ARMS);
                velo_ast_walk_stop(w);
                return;
            }
        }
        velo_ast_walk_push_children(w, n, tag);
        return;
    }
    case VELO_AST_BLOCK: {
        uintptr_t armed = tag;
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *s = n->items.items[i];
            if (s->kind == VELO_AST_DEFER) {
                if (++armed > (uintptr_t)VELO_LANG_LIMIT_DEFERS) {
                    tc_fail(l->tc, VELO_ERROR_LANG_TYPE, s,
                            "at most %d defer blocks may be armed at once "
                            "in one body",
                            VELO_LANG_LIMIT_DEFERS);
                    velo_ast_walk_stop(w);
                    return;
                }
                velo_ast_walk_push_children(w, s, 0);
            } else {
                velo_ast_walk_push(w, s, armed);
            }
        }
        return;
    }
    case VELO_AST_LAMBDA:
        l->saw_lambda = true;
        velo_ast_walk_push_children(w, n, 0);
        return;
    default:
        velo_ast_walk_push_children(w, n, tag);
        return;
    }
}

/* Whether @p n is, or holds, @p target. */
static velo_ast_visit_t
lim_find(const velo_ast_node_t *n, void *ctx)
{
    return n == (const velo_ast_node_t *)ctx ? VELO_AST_VISIT_STOP
                                             : VELO_AST_VISIT_DESCEND;
}

static void
lim_check_decl(lim_t *l, const velo_ast_node_t *d, bool method)
{
    tc_t *tc = l->tc;
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = d->mod_id;
    if (method) {
        size_t n = d->items.count;
        if (n > 0 && d->items.items[0]->text_len == 4 &&
            memcmp(d->items.items[0]->text, "self", 4) == 0) {
            n--;
        }
        if (n > (size_t)VELO_LANG_LIMIT_METHOD_PARAMS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, d,
                    "method '%.*s' has too many parameters (at most %d)",
                    (int)d->text_len, d->text, VELO_LANG_LIMIT_METHOD_PARAMS);
        }
    }
    if (!tc->failed && d->b != NULL) {
        (void)velo_ast_walk(d->b, 0, lim_walk, l);
    }
    tc->cur_mod = saved;
}

void
tc_check_language_limits(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    lim_t l = {.tc = tc};
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            lim_check_decl(&l, d, false);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                if (d->b->items.items[m]->kind == VELO_AST_TASK_DECL) {
                    lim_check_decl(&l, d->b->items.items[m], true);
                }
            }
        }
    }
    if (tc->failed || !l.saw_lambda) {
        return;
    }
    /* The capture plan reads the checker's stamps; it refuses a lambda over
     * the bound and names it. */
    velo_lang_capture_plan_t *plan = NULL;
    const velo_ast_node_t *bad = NULL;
    velo_error_code_t rc = velo_lang_capture_plan_create(program, &plan, &bad);
    velo_lang_capture_plan_destroy(plan);
    if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, program, "out of memory");
    } else if (rc == VELO_ERROR_LANG_RUNTIME && bad != NULL) {
        for (size_t i = 0; i < program->items.count; i++) {
            if (velo_ast_visit(program->items.items[i], lim_find,
                               (void *)bad)) {
                tc->cur_mod = program->items.items[i]->mod_id;
                break;
            }
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, bad,
                "a lambda captures at most %d variables",
                VELO_LANG_LIMIT_CAPTURES);
    }
}
