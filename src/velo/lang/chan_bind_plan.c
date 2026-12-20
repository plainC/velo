/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The per-binding channel release plan (chan_bind_plan.h): a census of every
 * IDENT read of a name against the reads a position that keeps no pointer
 * claims. */

#include "velo/lang/chan_bind_plan.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_call_kind.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

typedef struct {
    const char *nm;
    uint32_t nl;
    size_t reads;   /* every IDENT spelled nm */
    size_t claimed; /* the reads (and the assignment targets) a safe position
                     * claims */
    bool in_lambda; /* nm is named inside a lambda */
} cbp_census_t;

static bool
cbp_named(const velo_ast_node_t *n, const char *nm, uint32_t nl)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text_len == nl &&
           memcmp(n->text, nm, nl) == 0;
}

static bool
cbp_is_chan(const velo_ast_node_t *n)
{
    return n != NULL && n->rtype != NULL && n->rtype->kind == VELO_LT_CHAN;
}

/* A call to the channel builtin @p name: an IDENT callee the checker did not
 * resolve to a user task, a struct or a function value. */
static bool
cbp_builtin(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT && n->a->text_len == len &&
           memcmp(n->a->text, name, len) == 0 &&
           n->aux != VELO_AST_CALL_USER_TASK &&
           n->aux != VELO_AST_CALL_STRUCT_CTOR &&
           (n->a->rtype == NULL || n->a->rtype->kind != VELO_LT_FUNC);
}

static velo_ast_visit_t
cbp_mentions_visit(const velo_ast_node_t *n, void *ctx)
{
    const cbp_census_t *c = ctx;
    bool spelled = n->text != NULL && n->text_len == c->nl &&
                   memcmp(n->text, c->nm, c->nl) == 0;
    return spelled ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
cbp_census_visit(const velo_ast_node_t *n, void *ctx)
{
    cbp_census_t *c = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        /* A lambda may keep any name it spells, read or bound. */
        if (velo_ast_visit(n, cbp_mentions_visit, c)) {
            c->in_lambda = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_SKIP;
    }
    if (cbp_named(n, c->nm, c->nl)) {
        c->reads++;
        return VELO_AST_VISIT_DESCEND;
    }
    /* A write (the old value is not read), or `for x in nm` (receives
     * from nm) whose body never rebinds nm: the loop holds the channel it
     * started on across its body, so a rebind there would release it. */
    bool write = n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
                 cbp_named(n->a, c->nm, c->nl);
    bool iterable = n->kind == VELO_AST_FOR && cbp_named(n->b, c->nm, c->nl) &&
                    cbp_is_chan(n->b) &&
                    !velo_ast_subtree_writes_name(n->c, c->nm, c->nl);
    /* `case v = recv(nm):` receives from nm as a recv call does */
    bool arm = n->kind == VELO_AST_RECV_ARM && cbp_named(n->a, c->nm, c->nl);
    if (write || iterable || arm) {
        c->claimed++;
    } else if (n->kind == VELO_AST_CALL && n->items.count >= 1) {
        bool send = cbp_builtin(n, "send", 4) && n->items.count == 2;
        if ((send || cbp_builtin(n, "recv", 4) || cbp_builtin(n, "close", 5)) &&
            cbp_named(n->items.items[0], c->nm, c->nl)) {
            c->claimed++; /* the channel operand */
        }
        if (send && cbp_named(n->items.items[1], c->nm, c->nl) &&
            cbp_is_chan(n->items.items[1])) {
            c->claimed++; /* the slot retains what it carries */
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref velo_lang_chan_binding_releases (chan_bind_plan.h). */
bool
velo_lang_chan_binding_releases(const velo_ast_node_t *decl, const char *nm,
                                uint32_t nl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL ||
        decl->is_generator || nm == NULL || nl == 0) {
        return false;
    }
    cbp_census_t c = {.nm = nm, .nl = nl};
    (void)velo_ast_visit(decl->b, cbp_census_visit, &c);
    return !c.in_lambda && c.claimed == c.reads;
}
