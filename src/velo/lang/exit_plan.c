/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The shared exit plan. Design: docs/convergence-root-cause-
 * design.md §2.3 (a) and §5; the contract and the readers are exit_plan.h's.
 *
 * HOW IT IS BUILT. No walker of its own: velo_lang_plan_walk (cancel_plan.c,
 * plan_walk.h) walks the body exactly as the cancel plan does and stops at
 * every escape with the obligation CHAIN in force there — the armed defers
 * and open scopes as a tree whose root-ward path from the head is the
 * cleanup order — and the floor the edge stops at. An escape's defers and
 * joins are that path, read here, errdefers filtered out of a non-error
 * edge. What the chain does not hold — the loop-structural obligations, a
 * lazy level's GEN_FREE and a scope's REWIND — comes from the enclosing
 * loops the walk also hands over, read from the LOOP TABLE:
 * each loop's verdicts (the lazy-pull shape and escape.c's predicate),
 * computed once at its entry and read by every backend's loop head too. */

#include "velo/lang/exit_plan.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h"
#include "velo/lang/escape.h"
#include "velo/lang/gen_plan.h" /* velo_lang_gen_owes_close */
#include "velo/lang/mangle.h"   /* VELO_MANGLE_ORDER_TEMP */
#include "velo/lang/plan_walk.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* ------------------------------------------------------------ the ids --- */

static const char *const g_exit_ids[VELO_LANG_EXIT_KIND_COUNT] = {
    [VELO_LANG_EXIT_RETURN] = "return",
    [VELO_LANG_EXIT_FAIL] = "fail",
    [VELO_LANG_EXIT_PROPAGATE] = "propagate",
    [VELO_LANG_EXIT_BREAK] = "break",
    [VELO_LANG_EXIT_CONTINUE] = "continue",
    [VELO_LANG_EXIT_FALL_THROUGH] = "fall-through",
};

static const char *const g_ob_ids[VELO_LANG_EXIT_OB_KIND_COUNT] = {
    [VELO_LANG_EXIT_OB_DEFER] = "defer",
    [VELO_LANG_EXIT_OB_ERRDEFER] = "errdefer",
    [VELO_LANG_EXIT_OB_JOIN] = "join",
    [VELO_LANG_EXIT_OB_GEN_FREE] = "gen-free",
    [VELO_LANG_EXIT_OB_REWIND] = "rewind",
    [VELO_LANG_EXIT_OB_GEN_CLOSE] = "gen-close",
    [VELO_LANG_EXIT_OB_TXN_ABORT] = "txn-abort",
    [VELO_LANG_EXIT_OB_TXN_COMMIT] = "txn-commit",
};

const char *
velo_lang_exit_kind_id(velo_lang_exit_kind_t kind)
{
    return (unsigned)kind < VELO_LANG_EXIT_KIND_COUNT ? g_exit_ids[kind] : "?";
}

const char *
velo_lang_exit_ob_kind_id(velo_lang_exit_ob_kind_t kind)
{
    return (unsigned)kind < VELO_LANG_EXIT_OB_KIND_COUNT ? g_ob_ids[kind] : "?";
}

/* ------------------------------------------------------- the builder --- */

typedef struct {
    const velo_ast_node_t *program;
    velo_lang_exit_plan_t *plan;
    size_t exits_cap;
    size_t obs_cap;
    size_t loops_cap;
    bool oom;
} ep_t;

static bool
ep_grow(void **arr, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) {
        return true;
    }
    size_t nc = *cap == 0 ? 16 : *cap * 2;
    while (nc < need) {
        nc *= 2;
    }
    void *na = realloc(*arr, nc * elem);
    if (na == NULL) {
        return false;
    }
    *arr = na;
    *cap = nc;
    return true;
}

static void
ep_add_ob(ep_t *e, velo_lang_exit_ob_kind_t kind, const velo_ast_node_t *node,
          uint32_t scope, const velo_ast_node_t *fault_next)
{
    velo_lang_exit_plan_t *p = e->plan;
    if (e->oom ||
        !ep_grow((void **)&p->obs, &e->obs_cap, p->n_obs + 1, sizeof *p->obs)) {
        e->oom = true;
        return;
    }
    p->obs[p->n_obs++] = (velo_lang_exit_ob_t){
        .kind = kind, .node = node, .scope = scope, .fault_next = fault_next};
}

/* The CHECKED window: a body compiled against a program the
 * recording check ran over — the only one whose loops can be lazy pulls or
 * rewind scopes, on the VM (compiler.c's lazy_window) as here. */
static bool
ep_checked(const ep_t *e)
{
    return e->program != NULL && e->plan->decl->rtype != NULL;
}

/* Is @p loop a LAZY generator pull — the instance the VM's GEN_NEXT steps
 * and a break frees? escape.c's LOWERED rule (task and method forms; a
 * `*args`/`**kwargs` or generic callee collects eagerly), inside the
 * checked window only. */
static bool
ep_loop_is_lazy(const ep_t *e, const velo_ast_node_t *loop)
{
    return ep_checked(e) && velo_lang_for_lazy_pull_lowered(loop) != NULL;
}

/* THE LOOP TABLE: entered loops' verdicts, computed ONCE
 * per loop at its entry and read by every escape that leaves it and by
 * every backend's loop head (velo_lang_exit_plan_loop). The two rewind
 * eligibilities are an ITERATION scope (a non-lazy loop whose
 * pass mints something and nothing that escapes) and an INSTANCE scope (a lazy
 * loop whose instance's values do not) — the one predicate both backends ask,
 * only for a body the checker typed. */
static void
ep_on_loop(void *ctx, const velo_ast_node_t *loop, uint32_t level)
{
    ep_t *e = (ep_t *)ctx;
    velo_lang_exit_plan_t *p = e->plan;
    if (e->oom || !ep_grow((void **)&p->loops, &e->loops_cap, p->n_loops + 1,
                           sizeof *p->loops)) {
        e->oom = true;
        return;
    }
    const velo_ast_node_t *decl = p->decl;
    bool lazy = ep_loop_is_lazy(e, loop);
    bool checked = ep_checked(e);
    velo_lang_scope_carries_t carries = {.count = 0};
    bool rewinds =
        checked && !lazy &&
        !velo_lang_loop_scope_mints_nothing(e->program, decl, loop) &&
        !velo_lang_scope_value_escapes_carrying(
            e->program, decl, loop, VELO_LANG_SCOPE_ITERATION, NULL, &carries);
    /* a lazy loop is never an ITERATION scope, so its carries are the
     * INSTANCE scope's */
    bool instance = lazy && !velo_lang_scope_value_escapes_carrying(
                                e->program, decl, loop,
                                VELO_LANG_SCOPE_INSTANCE, NULL, &carries);
    p->loops[p->n_loops++] = (velo_lang_exit_loop_t){
        .node = loop,
        .level = level,
        .lazy = lazy,
        .rewinds = rewinds,
        .carries = carries,
        .instance = instance,
        .closes = lazy && velo_lang_gen_owes_close(
                              velo_lang_for_lazy_pull_lowered(loop)),
    };
}

/* A lazy level @p lv's end on an exit edge (level @p level): its GEN_CLOSE
 * when its generator owes one, then its GEN_FREE. */
static void
ep_add_gen_free(ep_t *e, const velo_lang_exit_loop_t *lv, uint32_t level,
                const velo_ast_node_t *fault_next)
{
    if (lv->closes) {
        ep_add_ob(e, VELO_LANG_EXIT_OB_GEN_CLOSE, lv->node, level, fault_next);
    }
    ep_add_ob(e, VELO_LANG_EXIT_OB_GEN_FREE, lv->node, level, fault_next);
}

/* The node of obligation @p at of @p esc's chain, or NULL for -1. */
static const velo_ast_node_t *
ep_ob_node(const velo_lang_plan_escape_t *esc, int32_t at)
{
    return at >= 0 ? esc->obs[at].node : NULL;
}

/* The table entry of an ENTERED loop @p loop (every enclosing loop of an
 * escape was entered first), or a zero entry. */
static velo_lang_exit_loop_t
ep_loop(const ep_t *e, const velo_ast_node_t *loop)
{
    const velo_lang_exit_loop_t *l = velo_lang_exit_plan_loop(e->plan, loop);
    return l != NULL ? *l : (velo_lang_exit_loop_t){.node = loop};
}

/* The chain from @p head down to (not including) @p floor: the defers LIFO
 * and each scope's join after its own defers. */
static void
ep_add_chain(ep_t *e, const velo_lang_plan_escape_t *esc, bool error_exit)
{
    for (int32_t at = esc->head; at >= 0 && at != esc->floor;
         at = esc->obs[at].prev) {
        const velo_lang_cancel_ob_t *ob = &esc->obs[at];
        switch (ob->kind) {
        case VELO_LANG_CANCEL_OB_DEFER:
            ep_add_ob(e, VELO_LANG_EXIT_OB_DEFER, ob->node, ob->scope,
                      ep_ob_node(esc, ob->prev));
            break;
        case VELO_LANG_CANCEL_OB_ERRDEFER:
            if (error_exit) {
                ep_add_ob(e, VELO_LANG_EXIT_OB_ERRDEFER, ob->node, ob->scope,
                          ep_ob_node(esc, ob->prev));
            }
            break;
        case VELO_LANG_CANCEL_OB_SCOPE_JOIN:
            ep_add_ob(e, VELO_LANG_EXIT_OB_JOIN, ob->node, ob->scope,
                      ep_ob_node(esc, ob->prev));
            break;
        case VELO_LANG_CANCEL_OB_TXN_ABORT:
            ep_add_ob(e, VELO_LANG_EXIT_OB_TXN_ABORT, ob->node, ob->scope,
                      ep_ob_node(esc, ob->prev));
            break;
        default:
            /* A CALL_JOIN only ever HEADS a park's chain; the walk's head at
             * an escape is never one (cancel_plan.c's run_head assert). */
            break;
        }
    }
}

static velo_lang_exit_kind_t
ep_kind_of(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_RETURN:
        return VELO_LANG_EXIT_RETURN;
    case VELO_AST_FAIL:
        return VELO_LANG_EXIT_FAIL;
    case VELO_AST_TRYPROP:
        return VELO_LANG_EXIT_PROPAGATE;
    case VELO_AST_BREAK:
        return VELO_LANG_EXIT_BREAK;
    case VELO_AST_CONTINUE:
        return VELO_LANG_EXIT_CONTINUE;
    default:
        return VELO_LANG_EXIT_FALL_THROUGH;
    }
}

bool
velo_lang_exit_rewinds_loops(velo_lang_exit_kind_t kind)
{
    return kind == VELO_LANG_EXIT_BREAK || kind == VELO_LANG_EXIT_CONTINUE;
}

static void
ep_on_escape(void *ctx, const velo_lang_plan_escape_t *esc)
{
    ep_t *e = (ep_t *)ctx;
    velo_lang_exit_plan_t *p = e->plan;
    if (e->oom || !ep_grow((void **)&p->exits, &e->exits_cap, p->n_exits + 1,
                           sizeof *p->exits)) {
        e->oom = true;
        return;
    }
    velo_lang_exit_kind_t kind = ep_kind_of(esc->node);
    /* Which exits run an errdefer: the checker restates this rule for its
     * defer exit accumulator (typecheck_flow.c flow_exit_runs);
     * change both together. */
    bool error_exit =
        kind == VELO_LANG_EXIT_FAIL || kind == VELO_LANG_EXIT_PROPAGATE;
    uint32_t first = (uint32_t)p->n_obs;
    const velo_ast_node_t *target = NULL;
    switch (kind) {
    case VELO_LANG_EXIT_RETURN:
    case VELO_LANG_EXIT_FAIL:
    case VELO_LANG_EXIT_PROPAGATE: {
        /* This arm owes no REWIND; the escape walk admits a pass value on
         * these edges on that ground (velo_lang_exit_rewinds_loops). */
        bool rewinds = velo_lang_exit_rewinds_loops(kind);
        assert(!rewinds);
        if (rewinds) {
            e->oom = true;
            return;
        }
        /* Retention class (b): a frame-ending edge frees every lazy level
         * from the innermost out to the outermost lazy one, BEFORE the
         * chain — `return` / `fail` before their value
         * (emit_return_gen_frees), a `!` after its error value is taken
         * (an instance a `!` left stayed linked until task
         * end). A fallible pull's own `!` is walked before its loop is
         * entered, so the failed instance (GEN_NEXT released it) is not
         * among its levels. */
        int32_t lowest = -1;
        for (uint32_t l = 0; l < esc->nloops; l++) {
            if (ep_loop(e, esc->loops[l].node).lazy) {
                lowest = (int32_t)l;
                break;
            }
        }
        for (int32_t l = (int32_t)esc->nloops - 1; lowest >= 0 && l >= lowest;
             l--) {
            const velo_lang_exit_loop_t lv = ep_loop(e, esc->loops[l].node);
            if (lv.lazy) {
                ep_add_gen_free(e, &lv, (uint32_t)l,
                                ep_ob_node(esc, esc->head));
            }
        }
        ep_add_chain(e, esc, error_exit);
        break;
    }
    case VELO_LANG_EXIT_BREAK:
    case VELO_LANG_EXIT_CONTINUE: {
        ep_add_chain(e, esc, false);
        if (esc->target < 0) {
            break;
        }
        /* Every level strictly inside the target is left for good. A fault
         * from here on owes what is armed outside the target: the floor. */
        const velo_ast_node_t *floor = ep_ob_node(esc, esc->floor);
        for (int32_t l = (int32_t)esc->nloops - 1; l > esc->target; l--) {
            const velo_lang_exit_loop_t lv = ep_loop(e, esc->loops[l].node);
            if (lv.lazy) {
                ep_add_gen_free(e, &lv, (uint32_t)l, floor);
            }
            if (lv.rewinds || lv.instance) {
                ep_add_ob(e, VELO_LANG_EXIT_OB_REWIND, lv.node, (uint32_t)l,
                          floor);
            }
        }
        /* The target: continue ends its pass; break also frees a lazy
         * instance (its INSTANCE rewind is the loop end's, not the edge's). */
        target = esc->loops[esc->target].node;
        const velo_lang_exit_loop_t tv = ep_loop(e, target);
        if (kind == VELO_LANG_EXIT_BREAK && tv.lazy) {
            ep_add_gen_free(e, &tv, (uint32_t)esc->target, floor);
        }
        if (tv.rewinds) {
            ep_add_ob(e, VELO_LANG_EXIT_OB_REWIND, target,
                      (uint32_t)esc->target, floor);
        }
        break;
    }
    default:
        if (esc->node->kind == VELO_AST_TRANSACTION) {
            /* The block's end: its commit (and the re-run edge), never its
             * abort. A fault in the commit owes what was armed outside. */
            ep_add_ob(e, VELO_LANG_EXIT_OB_TXN_COMMIT, esc->node, 0,
                      ep_ob_node(esc, esc->floor));
            break;
        }
        ep_add_chain(e, esc, error_exit);
        break;
    }
    if (e->oom) {
        return;
    }
    p->exits[p->n_exits++] = (velo_lang_exit_t){
        .kind = kind,
        .node = esc->node,
        .error_exit = error_exit,
        .dead =
            kind == VELO_LANG_EXIT_FALL_THROUGH &&
            velo_ast_block_diverts(esc->node->b, VELO_AST_FAULT_FALLS_THROUGH),
        .in_defer = esc->in_defer,
        .in_lambda = esc->in_lambda,
        .target = target,
        .first = first,
        .count = (uint32_t)p->n_obs - first,
    };
}

void
velo_lang_exit_plan_destroy(velo_lang_exit_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    free(plan->exits);
    free(plan->obs);
    free(plan->loops);
    free((void *)plan->ll_stores);
    free(plan->ll_keeps);
    free(plan->ll_dests);
    free((void *)plan->ll_placed);
    free(plan->ll_placed_dests);
    free((void *)plan->ll_placed_names);
    free(plan->ll_placed_name_dests);
    free(plan->ll_calls);
    free((void *)plan->ll_value_scopes);
    free(plan);
}

/* How many callees ep_ll_t's destination memo holds. */
#define EP_DESTS_MEMO 16

typedef struct {
    const velo_ast_node_t *program;
    const velo_ast_node_t *decl;
    const velo_ast_node_t **at;
    velo_lang_store_keep_t *keeps; /* ll_keeps, parallel to at */
    int16_t *dests;                /* ll_dests, parallel to at */
    size_t n;
    size_t cap;
    size_t cap_keeps;
    size_t cap_dests;
    const velo_ast_node_t **placed;
    int16_t *placed_dests; /* ll_placed_dests, parallel to placed */
    size_t n_placed;
    size_t cap_placed;
    size_t cap_placed_dests;
    const velo_ast_node_t **names; /* ll_placed_names */
    int16_t *name_dests;           /* ll_placed_name_dests */
    size_t n_names;
    size_t cap_names;
    size_t cap_name_dests;
    velo_lang_ll_call_t *calls; /* ll_calls */
    size_t n_calls;
    size_t cap_calls;
    const velo_ast_node_t *order_let; /* the last value-first LET seen */
    /* The CALL of the last SPAWN seen: a spawn names no destination (the
     * walk binds none, design 7.11). */
    const velo_ast_node_t *spawn_call;
    const velo_lang_scope_carries_t *carries; /* the visited loop's */
    bool param_receiver; /* a per-call region: a `mut` parameter too (W2) */
    /* The task's destination parameters (velo_lang_task_ll_dests). */
    uint16_t dest_params;
    /* The visit is the whole body's (destination stores and forwarding
     * calls only), not a rewinding loop's. */
    bool whole;
    /* The region of the store being recorded (its ll_dests entry). */
    int16_t cur_dest;
    /* Callees' destination parameters asked so far (round-robin): each
     * answer builds the callee's cancel plan. */
    struct {
        const velo_ast_node_t *decl;
        uint16_t dests;
    } memo[EP_DESTS_MEMO];
    unsigned n_memo;
    bool oom;
} ep_ll_t;

/* Does @p carries carry the field store @p n writes (a CARRIED FIELD keeps
 * its value in scratch, copied across the rewind, never long-lived)? The
 * field's identity is escape_carry.c's cfield_index: the binding's name,
 * the path's field indexes and the field index. */
static bool
ep_store_carried(const velo_lang_scope_carries_t *carries,
                 const velo_ast_node_t *n)
{
    const velo_ast_node_t *t = n->kind == VELO_AST_ASSIGN ? n->a : NULL;
    if (carries == NULL || t == NULL || t->kind != VELO_AST_ATTR ||
        t->a == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < carries->count; i++) {
        const velo_lang_scope_carry_t *cy = &carries->at[i];
        if (cy->field == NULL || cy->field->aux != t->aux) {
            continue;
        }
        /* the owner chain, leaf side first, against the path */
        const velo_ast_node_t *e = t->a;
        uint32_t k = cy->npath;
        while (k > 0 && e != NULL && e->kind == VELO_AST_ATTR &&
               e->aux == cy->path[k - 1]->aux) {
            e = e->a;
            k--;
        }
        if (k == 0 && e != NULL && e->kind == VELO_AST_IDENT &&
            cy->len == e->text_len && memcmp(cy->name, e->text, cy->len) == 0) {
            return true;
        }
    }
    return false;
}

/* The value long-lived store @p n builds straight in the long-lived region,
 * or NULL: its own value operand (never a Dict key or a Set element, which
 * are copied only when new) when that is a fresh str concatenation, whose
 * final allocation copies every byte it keeps. @p n is a store
 * velo_lang_store_long_lived_shape admitted (a plain `=`: an augmented
 * store's operand must never be placed, its result stays in scratch). */
static const velo_ast_node_t *
ep_ll_placed_value(const velo_ast_node_t *n, const velo_ast_node_t *val)
{
    assert(n->kind != VELO_AST_ASSIGN || n->op == VELO_TOK_ASSIGN);
    const velo_ast_node_t *v = NULL;
    if (n->kind == VELO_AST_ASSIGN) {
        v = val;
    } else if (n->kind == VELO_AST_CALL && n->items.count == 2 &&
               n->a != NULL && n->a->kind == VELO_AST_IDENT &&
               n->a->text_len == 6 && memcmp(n->a->text, "append", 6) == 0) {
        v = n->items.items[1];
    }
    if (v == NULL || v->kind != VELO_AST_BINARY || v->op != VELO_TOK_PLUS ||
        v->str_append || v->rtype == NULL || v->rtype->kind != VELO_LT_STRING) {
        return NULL;
    }
    return v;
}

/* The value store @p n writes: its own operand, or the expression the
 * checker's value-first temporary (`order___I___N`, bound by @p let just
 * before the store) holds, which is the store's value moved, not a second
 * owner. */
static const velo_ast_node_t *
ep_store_value(const velo_ast_node_t *n, const velo_ast_node_t *let)
{
    const velo_ast_node_t *v = n->b;
    if (let != NULL && v != NULL && v->kind == VELO_AST_IDENT &&
        v->text_len == let->text_len &&
        memcmp(v->text, let->text, v->text_len) == 0) {
        return let->b;
    }
    return v;
}

/* Record @p name, the store's read of a value-first temporary whose value
 * is placed, so the store does not copy it again. */
static bool
ep_ll_name(ep_ll_t *q, const velo_ast_node_t *name)
{
    if (!ep_grow((void **)&q->names, &q->cap_names, q->n_names + 1,
                 sizeof *q->names) ||
        !ep_grow((void **)&q->name_dests, &q->cap_name_dests, q->n_names + 1,
                 sizeof *q->name_dests)) {
        q->oom = true;
        return false;
    }
    q->name_dests[q->n_names] = q->cur_dest;
    q->names[q->n_names++] = name;
    return true;
}

/* Record @p v in @c ll_placed, built in the region of the store being
 * recorded. */
static bool
ep_ll_place(ep_ll_t *q, const velo_ast_node_t *v)
{
    if (!ep_grow((void **)&q->placed, &q->cap_placed, q->n_placed + 1,
                 sizeof *q->placed) ||
        !ep_grow((void **)&q->placed_dests, &q->cap_placed_dests,
                 q->n_placed + 1, sizeof *q->placed_dests)) {
        q->oom = true;
        return false;
    }
    q->placed_dests[q->n_placed] = q->cur_dest;
    q->placed[q->n_placed++] = v;
    return true;
}

/* List constructor @p v of a @c VELO_LANG_KEEP_BUILT store, and every
 * constructor nested in its arguments, in @c ll_placed: each is built in the
 * long-lived region (escape_region.c's ctor_built admitted exactly these). */
static bool
ep_ll_built(ep_ll_t *q, const velo_ast_node_t *v)
{
    if (!ep_ll_place(q, v)) {
        return false;
    }
    for (size_t i = 0; i < v->items.count; i++) {
        const velo_ast_node_t *a = v->items.items[i];
        if (velo_lang_value_built_ctor(a) && !ep_ll_built(q, a)) {
            return false;
        }
    }
    return true;
}

/* Call @p n's destinations (MM v4 slice C): for each destination parameter
 * of its callee, the caller's own destination when the argument is one of
 * the caller's (any call), or the caller's own region when the argument is
 * its root local and the call is inside a rewinding loop, unless the
 * argument is a root whose callee keeps only the loop's carried fields
 * through it (velo_lang_ll_recv_carried). Listed in @c ll_calls when it
 * names any. False only on OOM. */
static bool
ep_ll_dest_call(ep_ll_t *q, const velo_ast_node_t *n)
{
    if (q->whole && q->dest_params == 0) {
        return true;
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d = velo_lang_ll_call_args(n, args);
    if (d == NULL) {
        return true;
    }
    uint16_t dests = 0;
    bool known = false;
    for (unsigned i = 0; i < q->n_memo && i < EP_DESTS_MEMO && !known; i++) {
        known = q->memo[i].decl == d;
        dests = known ? q->memo[i].dests : 0;
    }
    if (!known) {
        dests = velo_lang_task_ll_dests(q->program, d);
        unsigned at = q->n_memo++ % EP_DESTS_MEMO;
        q->memo[at].decl = d;
        q->memo[at].dests = dests;
    }
    if (dests == 0) {
        return true;
    }
    velo_lang_ll_call_t row = {.call = n, .callee = d, .dests = dests};
    bool any = false;
    for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
        row.src[j] = VELO_LANG_LL_SRC_NONE;
        const velo_ast_node_t *a = args[j];
        if (((dests >> j) & 1u) == 0 || a == NULL) {
            continue;
        }
        if (!q->whole &&
            velo_lang_ll_recv_carried(q->program, n, j, q->carries)) {
            /* the callee keeps only the loop's carried fields through the
             * parameter: in its own region, in the pass (design 7.4) */
            continue;
        }
        row.src[j] = (int16_t)velo_lang_ll_dest_source(
            q->decl, a, q->dest_params, !q->whole, q->param_receiver);
        any = any || row.src[j] != VELO_LANG_LL_SRC_NONE;
    }
    if (!any) {
        return true;
    }
    for (size_t i = 0; i < q->n_calls; i++) {
        if (q->calls[i].call == n) {
            for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
                if (q->calls[i].src[j] == VELO_LANG_LL_SRC_NONE) {
                    q->calls[i].src[j] = row.src[j];
                }
            }
            return true;
        }
    }
    if (!ep_grow((void **)&q->calls, &q->cap_calls, q->n_calls + 1,
                 sizeof *q->calls)) {
        q->oom = true;
        return false;
    }
    q->calls[q->n_calls++] = row;
    return true;
}

static velo_ast_visit_t
ep_ll_visit(const velo_ast_node_t *n, void *ctx)
{
    ep_ll_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its own frame and its own C function */
    }
    if (n->kind == VELO_AST_LET && n->text != NULL &&
        n->text_len >= VELO_MANGLE_ORDER_TEMP_LEN &&
        memcmp(n->text, VELO_MANGLE_ORDER_TEMP, VELO_MANGLE_ORDER_TEMP_LEN) ==
            0) {
        q->order_let = n;
        return VELO_AST_VISIT_DESCEND;
    }
    if (n->kind == VELO_AST_SPAWN) {
        q->spawn_call = n->a;
    }
    if (n->kind == VELO_AST_CALL && n != q->spawn_call &&
        !ep_ll_dest_call(q, n)) {
        return VELO_AST_VISIT_STOP;
    }
    velo_lang_store_keep_t keep =
        velo_lang_store_long_lived_keep(q->decl, n, q->param_receiver);
    if (keep == VELO_LANG_KEEP_NONE || ep_store_carried(q->carries, n)) {
        return VELO_AST_VISIT_DESCEND;
    }
    /* A destination store keeps into its parameter's region wherever it
     * is; the whole body's visit lists only those. */
    int dest =
        q->dest_params != 0 ? velo_lang_store_dest_param(q->decl, n) : -1;
    if (dest >= 0 && ((q->dest_params >> dest) & 1u) == 0) {
        dest = -1;
    }
    if (q->whole && dest < 0) {
        return VELO_AST_VISIT_DESCEND;
    }
    for (size_t i = 0; i < q->n; i++) {
        if (q->at[i] == n) {
            return VELO_AST_VISIT_DESCEND; /* inside two rewinding loops */
        }
    }
    if (!ep_grow((void **)&q->at, &q->cap, q->n + 1, sizeof *q->at) ||
        !ep_grow((void **)&q->keeps, &q->cap_keeps, q->n + 1,
                 sizeof *q->keeps) ||
        !ep_grow((void **)&q->dests, &q->cap_dests, q->n + 1,
                 sizeof *q->dests)) {
        q->oom = true;
        return VELO_AST_VISIT_STOP;
    }
    q->cur_dest = (int16_t)dest;
    q->keeps[q->n] = keep;
    q->dests[q->n] = q->cur_dest;
    q->at[q->n++] = n;
    if (keep == VELO_LANG_KEEP_BUILT) {
        /* the store's own value operand, as escape_region.c's
         * store_value_node reads it */
        const velo_ast_node_t *bv =
            n->kind == VELO_AST_CALL ? n->items.items[1] : n->b;
        return ep_ll_built(q, bv) ? VELO_AST_VISIT_DESCEND
                                  : VELO_AST_VISIT_STOP;
    }
    const velo_ast_node_t *val =
        n->kind == VELO_AST_ASSIGN ? ep_store_value(n, q->order_let) : NULL;
    if (val != NULL && val != n->b && val->kind == VELO_AST_BINARY &&
        val->op == VELO_TOK_PLUS && val->rtype != NULL &&
        val->rtype->kind == VELO_LT_STRING &&
        (val->str_append || ep_ll_placed_value(n, val) != NULL) &&
        !ep_ll_name(q, n->b)) {
        return VELO_AST_VISIT_STOP;
    }
    if (val != NULL && val->kind == VELO_AST_BINARY && val->str_append &&
        val->rtype != NULL && val->rtype->kind == VELO_LT_STRING) {
        /* an append onto the stored place (an accumulator, a field, an
         * element): every `+` of its spine appends in the long-lived region */
        for (const velo_ast_node_t *v = val;
             v != NULL && v->kind == VELO_AST_BINARY && v->str_append;
             v = v->a) {
            if (!ep_ll_place(q, v)) {
                return VELO_AST_VISIT_STOP;
            }
        }
        return VELO_AST_VISIT_DESCEND;
    }
    const velo_ast_node_t *v = ep_ll_placed_value(n, val);
    if (v != NULL && !ep_ll_place(q, v)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The plan's long-lived stores: every qualifying store inside a rewinding
 * loop of a task with a long-lived region. False only on OOM. */
static bool
ep_ll_stores(const velo_ast_node_t *program, velo_lang_exit_plan_t *plan)
{
    bool any = false;
    for (size_t i = 0; i < plan->n_loops && !any; i++) {
        any = plan->loops[i].rewinds;
    }
    if (program == NULL) {
        return true;
    }
    /* Without a rewinding loop only the whole-body destination walk can find
     * anything, and velo_lang_task_ll_dests asks the region only of a task
     * with a `mut` parameter: the whole-program region ask stays off every
     * other plan. */
    velo_lang_ll_region_t kind = VELO_LANG_LL_CALL;
    uint16_t dests = 0;
    if (!any) {
        dests = velo_lang_task_ll_dests(program, plan->decl);
        if (dests == 0) {
            return true;
        }
    } else {
        kind = velo_lang_task_ll_region(program, plan->decl);
        if (kind == VELO_LANG_LL_NONE) {
            return true;
        }
        dests = kind == VELO_LANG_LL_CALL
                    ? velo_lang_task_ll_dests(program, plan->decl)
                    : 0;
    }
    ep_ll_t q = {.program = program,
                 .decl = plan->decl,
                 .param_receiver = kind == VELO_LANG_LL_CALL,
                 .dest_params = dests};
    for (size_t i = 0; i < plan->n_loops && !q.oom; i++) {
        if (plan->loops[i].rewinds) {
            q.carries = &plan->loops[i].carries;
            (void)velo_ast_visit(plan->loops[i].node, ep_ll_visit, &q);
        }
    }
    if (dests != 0 && !q.oom) {
        q.carries = NULL;
        q.whole = true;
        q.order_let = NULL;
        (void)velo_ast_visit(plan->decl->b, ep_ll_visit, &q);
    }
    plan->ll_stores = q.at;
    plan->ll_keeps = q.keeps;
    plan->ll_dests = q.dests;
    plan->n_ll_stores = q.n;
    plan->ll_placed = q.placed;
    plan->ll_placed_dests = q.placed_dests;
    plan->n_ll_placed = q.n_placed;
    plan->ll_placed_names = q.names;
    plan->ll_placed_name_dests = q.name_dests;
    plan->n_ll_placed_names = q.n_names;
    plan->ll_calls = q.calls;
    plan->n_ll_calls = q.n_calls;
    plan->ll_dest_params = dests;
    plan->ll_used = q.n > 0 || q.n_calls > 0;
    plan->ll_per_call =
        kind == VELO_LANG_LL_CALL && (plan->ll_used || dests != 0);
    plan->ll_call_borrows =
        plan->ll_per_call && (any || plan->call_rewinds || q.n_calls > 0);
    return !q.oom;
}

bool
velo_lang_exit_plan_store_long_lived(const velo_lang_exit_plan_t *plan,
                                     const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return false;
    }
    for (size_t i = 0; i < plan->n_ll_stores; i++) {
        if (plan->ll_stores[i] == node) {
            return true;
        }
    }
    return false;
}

velo_lang_store_keep_t
velo_lang_exit_plan_store_keep(const velo_lang_exit_plan_t *plan,
                               const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return VELO_LANG_KEEP_NONE;
    }
    for (size_t i = 0; i < plan->n_ll_stores; i++) {
        if (plan->ll_stores[i] == node) {
            return plan->ll_keeps[i];
        }
    }
    return VELO_LANG_KEEP_NONE;
}

int
velo_lang_exit_plan_store_dest(const velo_lang_exit_plan_t *plan,
                               const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return -1;
    }
    for (size_t i = 0; i < plan->n_ll_stores; i++) {
        if (plan->ll_stores[i] == node) {
            return plan->ll_dests[i];
        }
    }
    return -1;
}

int
velo_lang_exit_plan_placed_dest(const velo_lang_exit_plan_t *plan,
                                const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return -1;
    }
    for (size_t i = 0; i < plan->n_ll_placed; i++) {
        if (plan->ll_placed[i] == node) {
            return plan->ll_placed_dests[i];
        }
    }
    for (size_t i = 0; i < plan->n_ll_placed_names; i++) {
        if (plan->ll_placed_names[i] == node) {
            return plan->ll_placed_name_dests[i];
        }
    }
    return -1;
}

const velo_lang_ll_call_t *
velo_lang_exit_plan_ll_call(const velo_lang_exit_plan_t *plan,
                            const velo_ast_node_t *call)
{
    if (plan == NULL || call == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < plan->n_ll_calls; i++) {
        if (plan->ll_calls[i].call == call) {
            return &plan->ll_calls[i];
        }
    }
    return NULL;
}

bool
velo_lang_exit_plan_value_placed(const velo_lang_exit_plan_t *plan,
                                 const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return false;
    }
    for (size_t i = 0; i < plan->n_ll_placed; i++) {
        if (plan->ll_placed[i] == node) {
            return true;
        }
    }
    for (size_t i = 0; i < plan->n_ll_placed_names; i++) {
        if (plan->ll_placed_names[i] == node) {
            return true;
        }
    }
    return false;
}

/* Is long-lived store @p n of @p plan an `append` / `add` whose `str` value
 * is a call (or `!` over one) whose memory the store's statement can give
 * back once it has copied the result (the plan's @c ll_value_scopes)? */
static bool
ep_ll_value_scope(const velo_ast_node_t *program,
                  const velo_lang_exit_plan_t *plan, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_CALL || n->items.count != 2 ||
        velo_lang_exit_plan_store_keep(plan, n) != VELO_LANG_KEEP_STR) {
        return false;
    }
    const velo_ast_node_t *v = n->items.items[1];
    if (v == NULL || v->rtype == NULL || v->rtype->kind != VELO_LT_STRING ||
        velo_lang_exit_plan_value_placed(plan, v)) {
        return false;
    }
    if (v->kind == VELO_AST_TRYPROP) {
        v = v->a;
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d = velo_lang_ll_call_args(v, args);
    if (d == NULL || d->is_generator ||
        d->items.count > VELO_LANG_LL_DEST_MAX) {
        return false;
    }
    /* every parameter written (a default is evaluated after the mark) and
     * nothing an argument mints lies above it */
    for (size_t j = 0; j < d->items.count; j++) {
        if (args[j] == NULL || !velo_lang_scope_mints_nothing(args[j], NULL)) {
            return false;
        }
    }
    return !velo_lang_task_may_park(program, d) &&
           !velo_lang_call_result_scope_escapes(program, d);
}

/* The plan's @c ll_value_scopes: only where what a store copies lands in
 * memory no such rewind gives back (a region root's long-lived pool, or a
 * borrowed per-call region). False only on OOM. */
static bool
ep_ll_value_scopes(const velo_ast_node_t *program, velo_lang_exit_plan_t *plan)
{
    if (program == NULL || (plan->ll_per_call && !plan->ll_call_borrows)) {
        return true;
    }
    size_t cap = 0;
    for (size_t i = 0; i < plan->n_ll_stores; i++) {
        const velo_ast_node_t *n = plan->ll_stores[i];
        if (!ep_ll_value_scope(program, plan, n)) {
            continue;
        }
        if (!ep_grow((void **)&plan->ll_value_scopes, &cap,
                     plan->n_ll_value_scopes + 1,
                     sizeof *plan->ll_value_scopes)) {
            return false;
        }
        plan->ll_value_scopes[plan->n_ll_value_scopes++] = n;
    }
    return true;
}

bool
velo_lang_exit_plan_store_rewinds_value(const velo_lang_exit_plan_t *plan,
                                        const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return false;
    }
    for (size_t i = 0; i < plan->n_ll_value_scopes; i++) {
        if (plan->ll_value_scopes[i] == node) {
            return true;
        }
    }
    return false;
}

static velo_error_code_t
ep_build(const velo_ast_node_t *program, const velo_ast_node_t *decl,
         velo_lang_exit_plan_t **out)
{
    velo_lang_exit_plan_t *plan =
        (velo_lang_exit_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->decl = decl;
    ep_t e = {.program = program, .plan = plan};
    velo_error_code_t rc = velo_lang_plan_walk(decl, NULL, ep_on_escape,
                                               ep_on_loop, NULL, NULL, &e);
    if (rc != VELO_SUCCESS || e.oom) {
        velo_lang_exit_plan_destroy(plan);
        return rc != VELO_SUCCESS ? rc : VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->call_rewinds = ep_checked(&e) &&
                         !velo_lang_call_scope_mints_nothing(program, decl) &&
                         !velo_lang_call_scope_escapes(program, decl, NULL);
    plan->call_carries =
        plan->call_rewinds && velo_lang_call_scope_carries_result(decl);
    if (!ep_ll_stores(program, plan) || !ep_ll_value_scopes(program, plan)) {
        velo_lang_exit_plan_destroy(plan);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    *out = plan;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_exit_plan_create(const velo_ast_node_t *program,
                           const velo_ast_node_t *decl,
                           velo_lang_exit_plan_t **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    if (decl == NULL || out == NULL || decl->kind != VELO_AST_TASK_DECL ||
        decl->b == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* No park census (plan_walk.h: the escapes do not depend on one), so
     * no waits context either. */
    return ep_build(program, decl, out);
}

const velo_lang_exit_t *
velo_lang_exit_plan_find(const velo_lang_exit_plan_t *plan,
                         const velo_ast_node_t *node)
{
    if (plan == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < plan->n_exits; i++) {
        if (plan->exits[i].node == node) {
            return &plan->exits[i];
        }
    }
    return NULL;
}

const velo_lang_exit_loop_t *
velo_lang_exit_plan_loop(const velo_lang_exit_plan_t *plan,
                         const velo_ast_node_t *loop)
{
    if (plan == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < plan->n_loops; i++) {
        if (plan->loops[i].node == loop) {
            return &plan->loops[i];
        }
    }
    return NULL;
}

bool
velo_lang_exit_plan_runs_code(const velo_lang_exit_plan_t *plan,
                              const velo_ast_node_t *node)
{
    if (node == NULL ||
        (node->kind != VELO_AST_RETURN && node->kind != VELO_AST_BREAK &&
         node->kind != VELO_AST_CONTINUE)) {
        return false;
    }
    const velo_lang_exit_t *x = velo_lang_exit_plan_find(plan, node);
    if (x == NULL) {
        return true;
    }
    for (uint32_t i = 0; i < x->count; i++) {
        switch (plan->obs[x->first + i].kind) {
        case VELO_LANG_EXIT_OB_DEFER:
        case VELO_LANG_EXIT_OB_ERRDEFER:
        case VELO_LANG_EXIT_OB_GEN_CLOSE:
        case VELO_LANG_EXIT_OB_TXN_ABORT:
        case VELO_LANG_EXIT_OB_TXN_COMMIT:
        case VELO_LANG_EXIT_OB_KIND_COUNT:
            return true;
        case VELO_LANG_EXIT_OB_JOIN:
        case VELO_LANG_EXIT_OB_GEN_FREE:
        case VELO_LANG_EXIT_OB_REWIND:
            break;
        }
    }
    return false;
}

bool
velo_lang_exit_plan_propagate_frees(const velo_lang_exit_plan_t *plan,
                                    const velo_ast_node_t *loop)
{
    for (size_t e = 0; plan != NULL && e < plan->n_exits; e++) {
        const velo_lang_exit_t *x = &plan->exits[e];
        for (uint32_t k = 0;
             x->kind == VELO_LANG_EXIT_PROPAGATE && k < x->count; k++) {
            const velo_lang_exit_ob_t *ob = &plan->obs[x->first + k];
            if (ob->kind == VELO_LANG_EXIT_OB_GEN_FREE && ob->node == loop) {
                return true;
            }
        }
    }
    return false;
}

/* --------------------------------------------------------- the trace --- */

static void
ep_print_decl_name(const velo_ast_node_t *owner, const velo_ast_node_t *decl,
                   FILE *out)
{
    if (owner != NULL) {
        fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
    }
    fprintf(out, "%.*s", (int)decl->text_len, decl->text);
}

static void
ep_print_ob(const velo_lang_exit_ob_t *ob, FILE *out)
{
    const velo_ast_node_t *n = ob->node;
    if (ob->kind == VELO_LANG_EXIT_OB_JOIN && n->text != NULL &&
        n->text_len > 0) {
        fprintf(out, "join %.*s@%u", (int)n->text_len, n->text, n->line);
        return;
    }
    fprintf(out, "%s@%u", velo_lang_exit_ob_kind_id(ob->kind), n->line);
}

void
velo_lang_exit_plan_print(const velo_lang_exit_plan_t *plan,
                          const velo_ast_node_t *owner, FILE *out)
{
    if (plan == NULL || out == NULL) {
        return;
    }
    const velo_ast_node_t *d = plan->decl;
    fprintf(out, "exit-plan: ");
    ep_print_decl_name(owner, d, out);
    fprintf(out, "@%u: %zu exit%s\n", d->line, plan->n_exits,
            plan->n_exits == 1 ? "" : "s");
    for (size_t i = 0; i < plan->n_exits; i++) {
        const velo_lang_exit_t *x = &plan->exits[i];
        fprintf(out, "exit: ");
        ep_print_decl_name(owner, d, out);
        fprintf(out, "@%u:%u %s", x->node->line, x->node->col,
                velo_lang_exit_kind_id(x->kind));
        if (x->kind == VELO_LANG_EXIT_CONTINUE &&
            velo_ast_is_tail_call_site(velo_ast_tail_loop(d), x->node)) {
            fprintf(out, " (self tail call)");
        } else if (x->kind == VELO_LANG_EXIT_BREAK &&
                   velo_ast_tail_loop(d) != NULL && x->node->text != NULL &&
                   x->node->text_len == velo_ast_tail_loop(d)->label_len &&
                   memcmp(x->node->text, velo_ast_tail_loop(d)->label,
                          x->node->text_len) == 0) {
            fprintf(out, " (end of the body)");
        } else if ((x->kind == VELO_LANG_EXIT_BREAK ||
                    x->kind == VELO_LANG_EXIT_CONTINUE) &&
                   x->node->text != NULL) {
            fprintf(out, " '%.*s'", (int)x->node->text_len, x->node->text);
        }
        if (x->error_exit) {
            fprintf(out, " error");
        }
        if (x->dead) {
            fprintf(out, " dead");
        }
        if (x->in_defer != NULL) {
            fprintf(out, " in-defer@%u", x->in_defer->line);
        }
        if (x->in_lambda != NULL) {
            fprintf(out, " in-lambda@%u", x->in_lambda->line);
        }
        fprintf(out, ":");
        if (x->count == 0) {
            fprintf(out, " none");
        }
        for (uint32_t k = 0; k < x->count; k++) {
            fprintf(out, k == 0 ? " " : ", ");
            ep_print_ob(&plan->obs[x->first + k], out);
        }
        fprintf(out, "\n");
    }
}

static bool
ep_traceable(const velo_ast_node_t *d, uint16_t mod_id)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           d->mod_id == mod_id && !velo_ast_decl_is_generic(d);
}

static bool
ep_trace_one(const velo_ast_node_t *program, const velo_ast_node_t *owner,
             const velo_ast_node_t *d, FILE *out)
{
    velo_lang_exit_plan_t *plan = NULL;
    if (ep_build(program, d, &plan) != VELO_SUCCESS) {
        return false;
    }
    velo_lang_exit_plan_print(plan, owner, out);
    velo_lang_exit_plan_destroy(plan);
    return true;
}

size_t
velo_lang_exit_plan_trace(const velo_ast_node_t *program, uint16_t mod_id,
                          FILE *out)
{
    if (program == NULL || out == NULL) {
        return 0;
    }
    size_t count = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (ep_traceable(d, mod_id)) {
            ok = ep_trace_one(program, NULL, d, out);
            count++;
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->mod_id == mod_id && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; ok && j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (ep_traceable(m, mod_id)) {
                    ok = ep_trace_one(program, d, m, out);
                    count++;
                }
            }
        }
    }
    return ok ? count : (size_t)-1;
}

/* ------------------------------------------------------ the recorder --- */

/* The one installed sink (a test's). A plain static: the recorder is a
 * single-threaded test instrument, never installed by the product. */
static velo_lang_exit_rec_sink_t g_sink;
static bool g_sink_on;

void
velo_lang_exit_rec_install(const velo_lang_exit_rec_sink_t *sink)
{
    g_sink_on = sink != NULL;
    if (sink != NULL) {
        g_sink = *sink;
    }
}

void
velo_lang_exit_rec_begin(unsigned backend, const velo_ast_node_t *key)
{
    if (g_sink_on && key != NULL && g_sink.begin != NULL) {
        g_sink.begin(g_sink.ctx, backend, key);
    }
}

void
velo_lang_exit_rec_note(unsigned backend, const velo_ast_node_t *key,
                        velo_lang_exit_ob_kind_t kind,
                        const velo_ast_node_t *node, uint32_t scope)
{
    if (g_sink_on && key != NULL && g_sink.note != NULL) {
        g_sink.note(g_sink.ctx, backend, key, kind, node, scope);
    }
}
