/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_rewrite.c
 * @brief Checker front end: what the recursion rewrites share.
 *
 * The accumulator (typecheck_accrec.c) and slice (typecheck_slicerec.c)
 * rewrites each move a task's body into a minted worker before any body is
 * checked; the helpers here name the worker, decide whether a self call binds
 * the task's parameters the way the checker would accept it, and ask whether
 * the program has a declaration of its own under a builtin's name.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* the joint the minted names are built on */
#include "velo/lang/typecheck_internal.h"

static bool
same_text(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, text, len) == 0;
}

const char *
tc_rewrite_mint(tc_t *tc, const char *base, uint32_t base_len,
                const char *suffix, uint32_t *out_len)
{
    size_t slen = strlen(suffix);
    size_t n = (size_t)base_len + VELO_MANGLE_JOINT_INTERNAL_LEN + slen;
    char *buf = malloc(n + 1);
    if (buf == NULL) {
        return NULL;
    }
    memcpy(buf, base, base_len);
    memcpy(buf + base_len, VELO_MANGLE_JOINT_INTERNAL,
           VELO_MANGLE_JOINT_INTERNAL_LEN);
    memcpy(buf + base_len + VELO_MANGLE_JOINT_INTERNAL_LEN, suffix, slen + 1);
    const char *owned =
        velo_ast_own_text((velo_ast_node_t *)tc->program, buf, n);
    free(buf);
    *out_len = (uint32_t)n;
    return owned;
}

bool
tc_rewrite_binds_cleanly(const velo_ast_node_t *task,
                         const velo_ast_node_t *call)
{
    /* The `filled` row bounds the arity. */
    bool filled[64] = {false};
    const size_t np = task->items.count;
    if (np > 64) {
        return false;
    }
    size_t pos = 0;
    bool seen_kw = false;
    for (size_t k = 0; k < call->items.count; k++) {
        const velo_ast_node_t *a = call->items.items[k];
        size_t j = np;
        if (a->kind == VELO_AST_KWARG) {
            seen_kw = true;
            for (size_t i = 0; i < np; i++) {
                if (same_text(task->items.items[i], a->text, a->text_len)) {
                    j = i;
                }
            }
        } else if (!seen_kw && pos < np) {
            j = pos++;
        }
        if (j == np || filled[j]) {
            return false;
        }
        filled[j] = true;
    }
    for (size_t i = 0; i < np; i++) {
        if (!filled[i] && task->items.items[i]->b == NULL) {
            return false; /* a required argument is missing */
        }
    }
    return true;
}

typedef struct {
    const char *name;
    uint32_t len;
} name_q_t;

static velo_ast_visit_t
names_visit(const velo_ast_node_t *n, void *ctx)
{
    const name_q_t *q = ctx;
    return same_text(n, q->name, q->len) ? VELO_AST_VISIT_STOP
                                         : VELO_AST_VISIT_DESCEND;
}

bool
tc_rewrite_program_declares(const velo_ast_node_t *prog, const char *name)
{
    name_q_t q = {.name = name, .len = (uint32_t)strlen(name)};
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (same_text(d, q.name, q.len) ||
            (d->kind == VELO_AST_IMPORT &&
             velo_ast_visit(d, names_visit, &q))) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------- a static method's self calls --- */

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *task;
    const char *name; /* the method's source name, after `P.` */
    uint32_t name_len;
} static_self_t;

/* A binding named like the struct would make `P.f(...)` mean something else
 * in that scope. */
static velo_ast_visit_t
shadow_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *sdecl = ctx;
    if (n->kind == VELO_AST_ASSIGN && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT &&
        same_text(n->a, sdecl->text, sdecl->text_len)) {
        return VELO_AST_VISIT_STOP;
    }
    /* Only a capture pattern binds by its text; a struct pattern names a
     * type. */
    if (n->kind != VELO_AST_IDENT && n->kind != VELO_AST_TYPE &&
        n->kind != VELO_AST_ATTR &&
        !(n->kind == VELO_AST_PATTERN && n->aux != VELO_AST_PAT_CAPTURE) &&
        same_text(n, sdecl->text, sdecl->text_len)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
static_self_visit(velo_ast_node_t **slot, void *ctx)
{
    const static_self_t *s = ctx;
    velo_ast_node_t *call = *slot;
    velo_ast_node_t *callee = call->kind == VELO_AST_CALL ? call->a : NULL;
    if (callee == NULL || callee->kind != VELO_AST_ATTR || callee->a == NULL ||
        callee->a->kind != VELO_AST_IDENT ||
        !same_text(callee->a, s->task->static_of->text,
                   s->task->static_of->text_len) ||
        !same_text(callee, s->name, s->name_len)) {
        return VELO_AST_VISIT_DESCEND;
    }
    tc_static_call_retarget(s->tc, callee, s->task);
    return VELO_AST_VISIT_DESCEND;
}

void
tc_rewrite_static_self_calls(tc_t *tc)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    for (size_t i = 0; i < prog->items.count; i++) {
        velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || d->static_of == NULL ||
            d->b == NULL || d->src_name == NULL) {
            continue;
        }
        const velo_ast_node_t *sdecl = d->static_of;
        /* src_name is `P.name`. */
        size_t skip = (size_t)sdecl->text_len + 1;
        if (d->src_name_len <= skip) {
            continue;
        }
        static_self_t s = {.tc = tc,
                           .task = d,
                           .name = d->src_name + skip,
                           .name_len = d->src_name_len - (uint32_t)skip};
        bool shadowed = velo_ast_visit(d->b, shadow_visit, (void *)sdecl);
        for (size_t p = 0; !shadowed && p < d->items.count; p++) {
            shadowed =
                same_text(d->items.items[p], sdecl->text, sdecl->text_len);
        }
        if (!shadowed) {
            (void)velo_ast_visit_slots(&d->b, static_self_visit, &s);
        }
    }
}
