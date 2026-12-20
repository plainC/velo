/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_feature_spawn.c
 * @brief C backend: the spawn graph and the task emission-shape predicates.
 *
 * The spawn graph build (cg_spawn_graph_build, with the async-effectiveness
 * closure cg_async_eff_build it runs first), the by-reference spawn-argument
 * scan, and the reachability and emission-shape predicates read off the graph
 * (task_reachable, task_emits_plain_fn, task_needs_async_lowering,
 * task_emits_async_run, task_body_emitted). The seam is
 * codegen_feature_internal.h.
 */

#include <assert.h>
#include <stdbool.h>
#include <string.h>

#include "velo/arena.h" /* the C-expression AST is bump-allocated */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_plan_internal.h" /* cg_fault_plan_frameless */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/recursion_plan.h"

/* One body walk collecting @p u's outgoing edges of both kinds. */
typedef struct {
    const cg_t *cg;
    cg_spawn_graph_t *g;
    size_t u;
} spawn_graph_scan_q_t;

static velo_ast_visit_t
spawn_graph_scan_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((spawn_graph_scan_q_t *)ctx)->cg;
    cg_spawn_graph_t *g = ((spawn_graph_scan_q_t *)ctx)->g;
    size_t u = ((spawn_graph_scan_q_t *)ctx)->u;
    if (node->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its body runs at a call through it */
    }
    if (node->kind == VELO_AST_SPAWN) {
        int vi = spawn_graph_index(g, spawn_target_decl(cg, g->mods[u], node));
        if (vi >= 0) {
            g->edge_spawn[u * g->count + (size_t)vi] = 1;
        }
    } else if (node->kind == VELO_AST_CALL) {
        const velo_ast_node_t *v =
            callee_async_target_decl(cg, g->mods[u], node);
        int vi = spawn_graph_index(g, v);
        /* async_eff[] is already fully built (cg_async_eff_build runs before
         * this pass) — a bitmap read, not a call into task_is_async_eff:
         * the two are equivalent (task_is_async_eff reads the very same
         * bitmap through the very same index), but reading it directly here
         * avoids re-deriving vi through a second spawn_graph_index lookup. */
        if (vi >= 0 && g->async_eff[(size_t)vi]) {
            g->edge_call[u * g->count + (size_t)vi] = 1;
        }
        /* A PROTOCOL-dispatched call into a parking implementation
         * is an implicit spawn edge to EVERY implementation the tag
         * switch can reach — the resolver above sees none of them, because a
         * protocol receiver names no static owner. Note the edge is recorded
         * for a NON-parking implementation too, and that is the rule, not
         * laxity: the dispatch is async-shaped as a whole, so every arm spawns
         * its implementation's state machine (proto_async_dispatch_ok's doc
         * carries the argument) — which is exactly what makes that
         * implementation CHILD-shaped and gets its `_run` machine emitted
         * beside the plain symbol a spawned-but-sync body also gets.
         * An OVER-CAP dispatch records nothing: it is not admitted either
         * (proto_async_dispatch_ok refuses the count), so no arm needs a
         * child. */
        if (node_is_proto_async_dispatch(cg, g->mods[u], node)) {
            const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
            const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
            size_t k = proto_dispatch_impls(cg, node, sds, mds,
                                            VELO_CG_MAX_PROTO_IMPLS);
            for (size_t i = 0; i < k && k <= VELO_CG_MAX_PROTO_IMPLS; i++) {
                int mi = spawn_graph_index(g, mds[i]);
                if (mi >= 0) {
                    g->edge_call[u * g->count + (size_t)mi] = 1;
                }
            }
        }
        /* A call through a function value spawns the task of each arm that
         * waits (fnval_call_arms); a value whose call does not wait runs in
         * place and is no child. */
        cg_fnval_arm_t arms[VELO_CG_MAX_FNVAL_ARMS];
        size_t fk = fnval_call_arms(cg, node, arms, VELO_CG_MAX_FNVAL_ARMS,
                                    /*candidates=*/false);
        for (size_t i = 0; i < fk && fk <= VELO_CG_MAX_FNVAL_ARMS; i++) {
            int ci = spawn_graph_index(g, arms[i].child);
            if (ci >= 0) {
                g->edge_call[u * g->count + (size_t)ci] = 1;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
spawn_graph_scan(const cg_t *cg, cg_spawn_graph_t *g, size_t u,
                 const velo_ast_node_t *node)
{
    spawn_graph_scan_q_t q = {cg, g, u};
    (void)velo_ast_visit(node, spawn_graph_scan_visit, &q);
}

/* RAW call-graph edge collector for the async-effectiveness closure below
 * (cg_async_eff_build): for decl @p u, OR into @p direct_async[u] whether
 * u's OWN body directly parks in a way task_is_async cannot see by itself
 * (a runtime="complex" `@extern` call — S7b's park point, the one other
 * syntactic trigger node_has_async_call special-cased per call site), and
 * fill @p raw_call[u][v] for every CALL u's body makes that RESOLVES to v
 * (task or method), or reaches through a PROTOCOL DISPATCH — every
 * satisfying implementation, UNCONDITIONALLY, because this pass must not
 * pre-judge which of them are themselves async: that is exactly the
 * question the closure answers once every raw edge is in.
 *
 * Mirrors spawn_graph_scan's own walk (a SPAWN node's own subtree is
 * skipped — "the spawn machinery owns it", node_has_async_call's
 * long-standing rule) but carries no depth budget and needs none: each
 * decl's body is visited exactly ONCE (the u loop in cg_async_eff_build),
 * so there is nothing here to bound — the whole point. */
typedef struct {
    const cg_t *cg;
    cg_spawn_graph_t *g;
    unsigned char *direct_async;
    unsigned char *raw_call;
    size_t u;
} async_reach_scan_q_t;

static velo_ast_visit_t
async_reach_scan_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((async_reach_scan_q_t *)ctx)->cg;
    cg_spawn_graph_t *g = ((async_reach_scan_q_t *)ctx)->g;
    unsigned char *direct_async = ((async_reach_scan_q_t *)ctx)->direct_async;
    unsigned char *raw_call = ((async_reach_scan_q_t *)ctx)->raw_call;
    size_t u = ((async_reach_scan_q_t *)ctx)->u;
    if (node->kind == VELO_AST_SPAWN || node->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind == VELO_AST_CALL) {
        if (node_is_complex_extern_call(cg, g->mods[u], node)) {
            direct_async[u] = 1;
        }
        const velo_ast_node_t *v =
            callee_async_target_decl(cg, g->mods[u], node);
        int vi = spawn_graph_index(g, v);
        if (vi >= 0) {
            raw_call[u * g->count + (size_t)vi] = 1;
        }
        const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
        const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
        size_t k =
            proto_dispatch_impls(cg, node, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
        for (size_t i = 0; i < k && k <= VELO_CG_MAX_PROTO_IMPLS; i++) {
            int mi = spawn_graph_index(g, mds[i]);
            if (mi >= 0) {
                raw_call[u * g->count + (size_t)mi] = 1;
            }
        }
        /* A call through a function value reaches the task of every value
         * of its type, whether that task waits or not (the closure decides). */
        cg_fnval_arm_t arms[VELO_CG_MAX_FNVAL_ARMS];
        size_t fk = fnval_call_arms(cg, node, arms, VELO_CG_MAX_FNVAL_ARMS,
                                    /*candidates=*/true);
        for (size_t i = 0; i < fk && fk <= VELO_CG_MAX_FNVAL_ARMS; i++) {
            int ci = spawn_graph_index(g, arms[i].child);
            if (ci >= 0) {
                raw_call[u * g->count + (size_t)ci] = 1;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
async_reach_scan(const cg_t *cg, cg_spawn_graph_t *g,
                 unsigned char *direct_async, unsigned char *raw_call, size_t u,
                 const velo_ast_node_t *node)
{
    async_reach_scan_q_t q = {cg, g, direct_async, raw_call, u};
    (void)velo_ast_visit(node, async_reach_scan_visit, &q);
}

/* Build @p g->async_eff — see task_is_async_eff's own doc
 * (codegen_classify_internal.h) for what it means and why it replaced a
 * depth-bounded call-graph walk. Whole-program reachability, not a bounded
 * walk: `u is async_eff` iff u is directly async (task_is_async, or a direct
 * runtime="complex" `@extern` call — direct_async[], seeded from the raw
 * scan above) OR the raw call graph lets u reach some decl that is. A
 * multi-source BFS from every directly-async decl, propagated BACKWARD
 * along raw_call edges (u is marked the moment ANY of its outgoing edges
 * lands on an already-marked node) — the same worklist shape the
 * reachability closure below uses, so it is one more O(count^2) pass over a
 * program already paying that for edge_spawn/edge_call, not a new
 * complexity class (MEASURED: the perf_smoke ctest case passed in 22.96s
 * against this change, its own ceilings unmoved). Every declaration is
 * visited O(1) times by
 * the worklist regardless of how deep any one call chain runs, which is
 * what lets an acyclic chain of any length lower instead of silently
 * declining, and what lets a genuine cycle in the STATIC call graph
 * terminate the classifier (the closure never revisits a marked node) while
 * the RUNTIME recursion it describes still terminates however the program
 * itself does. Called from cg_spawn_graph_build strictly BEFORE
 * spawn_graph_scan (Pass 2), whose own edge_call derivation reads this
 * bitmap directly. */
static void
cg_async_eff_build(cg_t *cg, cg_spawn_graph_t *g)
{
    if (g->count == 0) {
        return;
    }
    unsigned char *direct_async = velo_arena_alloc(&cg->cx_arena, g->count);
    unsigned char *raw_call =
        velo_arena_alloc(&cg->cx_arena, g->count * g->count);
    size_t *work = velo_arena_alloc(&cg->cx_arena, g->count * sizeof work[0]);
    if (direct_async == NULL || raw_call == NULL || work == NULL) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED, "out of memory");
        return;
    }
    memset(direct_async, 0, g->count);
    memset(raw_call, 0, g->count * g->count);
    for (size_t u = 0; u < g->count; u++) {
        direct_async[u] = task_is_async(cg, g->decls[u]) ? 1 : 0;
        if (g->decls[u]->b != NULL) {
            async_reach_scan(cg, g, direct_async, raw_call, u, g->decls[u]->b);
        }
    }
    size_t n_work = 0;
    for (size_t u = 0; u < g->count; u++) {
        g->async_eff[u] = direct_async[u];
        if (g->async_eff[u]) {
            work[n_work++] = u;
        }
    }
    while (n_work > 0) {
        size_t v = work[--n_work];
        for (size_t u = 0; u < g->count; u++) {
            if (raw_call[u * g->count + v] && !g->async_eff[u]) {
                g->async_eff[u] = 1;
                work[n_work++] = u;
            }
        }
    }
}

/* Build the graph into cx_arena (freed wholesale with it). Called once from
 * emit_program, BEFORE the gates — both the gate phase and the emitters
 * read the classification. On arena exhaustion fails the cg (an
 * unclassified program must not silently classify as all-false). */
void
cg_spawn_graph_build(cg_t *cg)
{
    tsubst_assert_unbound(); /* the graph's edges are read under EVERY later
                              * binding — see the seam's doc */
    cg_spawn_graph_t *g = velo_arena_alloc(&cg->cx_arena, sizeof *g);
    if (g == NULL) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED, "out of memory");
        return;
    }
    /* Publish the (still-empty) graph BEFORE any fill pass runs, not after:
     * Pass 2's own spawn_graph_scan calls node_is_proto_async_dispatch,
     * which calls task_is_async_eff, which asserts cg->spawn_graph != NULL
     * and reads its async_eff bitmap — a read this SAME construction causes,
     * not merely one a later gate could trigger. `g->count = 0` first makes
     * any read that lands before Pass 1 fills the table SAFE (every
     * spawn_graph_index lookup against an empty table misses, same as a
     * program with no declarations), rather than reading uninitialised
     * fields through a live pointer. */
    g->count = 0;
    cg->spawn_graph = g;
    /* Pass 1: collect the decl table — every TASK_DECL, and every entry of
     * every struct body, the same iteration domains the walks scanned. */
    size_t cap = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            cap++;
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            /* An enum's methods join the graph exactly as a
             * struct's do — see the fill pass below for the is_method entry;
             * this count MUST move in lockstep with it (the comment a few
             * lines down names the trap). */
            cap += d->b->items.count;
        }
    }
    if (cap == 0) {
        /* No declarations at all (a program that will fail the missing-main
         * check right after this). Early-out rather than allocating five
         * zero-size blocks: the arena's doc says consecutive zero-size
         * allocations RETURN THE SAME ADDRESS, and memset(NULL, 0, 0) is
         * formally UB — count == 0 already gates every read. */
        g->decls = NULL;
        g->mods = NULL;
        g->is_method = NULL;
        g->edge_spawn = g->edge_call = g->child = g->reach = NULL;
        g->async_eff = NULL;
        g->native_verdict = NULL;
        g->native_tent_epoch = NULL;
        g->native_tent_index = NULL;
        g->native_tent_ok = NULL;
        /* g->count is already 0 and cg->spawn_graph already published
         * above. */
        return;
    }
    g->decls = (const velo_ast_node_t **)velo_arena_alloc(
        &cg->cx_arena, cap * sizeof g->decls[0]);
    g->mods = velo_arena_alloc(&cg->cx_arena, cap * sizeof g->mods[0]);
    g->is_method = velo_arena_alloc(&cg->cx_arena, cap);
    unsigned char *bytes = velo_arena_alloc(&cg->cx_arena, cap * cap * 2);
    unsigned char *flags = velo_arena_alloc(&cg->cx_arena, cap * 2);
    g->async_eff = velo_arena_alloc(&cg->cx_arena, cap);
    g->native_verdict = velo_arena_alloc(&cg->cx_arena, cap);
    g->native_tent_epoch =
        velo_arena_alloc(&cg->cx_arena, cap * sizeof g->native_tent_epoch[0]);
    g->native_tent_index =
        velo_arena_alloc(&cg->cx_arena, cap * sizeof g->native_tent_index[0]);
    g->native_tent_ok = velo_arena_alloc(&cg->cx_arena, cap);
    if (g->decls == NULL || g->mods == NULL || g->is_method == NULL ||
        bytes == NULL || flags == NULL || g->async_eff == NULL ||
        g->native_verdict == NULL || g->native_tent_epoch == NULL ||
        g->native_tent_index == NULL || g->native_tent_ok == NULL) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED, "out of memory");
        return;
    }
    memset(g->async_eff, 0, cap);
    memset(g->native_verdict, 0, cap);
    memset(g->native_tent_epoch, 0, cap * sizeof g->native_tent_epoch[0]);
    memset(g->native_tent_index, 0, cap * sizeof g->native_tent_index[0]);
    memset(g->native_tent_ok, 0, cap);
    g->native_tent_live = 0;
    memset(bytes, 0, cap * cap * 2);
    memset(flags, 0, cap * 2);
    g->edge_spawn = bytes;
    g->edge_call = bytes + cap * cap;
    g->child = flags;
    g->reach = flags + cap;
    g->count = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            g->decls[g->count] = d;
            g->mods[g->count] = d->mod_id;
            g->is_method[g->count] = 0;
            g->count++;
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                g->decls[g->count] = d->b->items.items[m];
                /* The owner's module: the context method bodies resolve
                 * in (the loader stamps methods with the same
                 * module, so this is one spelling of one value) — an enum's
                 * methods are stamped identically (loader.c's ENUM_DECL
                 * arm). */
                g->mods[g->count] = d->mod_id;
                g->is_method[g->count] = 1;
                g->count++;
            }
        }
    }
    /* The count pass and the fill pass are hand-duplicated conditions, and
     * every fill write above is unbounded — the exact shape of
     * merge_program's recorded count/fill heap-corruption trap. Pin them
     * together. */
    assert(g->count == cap);
    /* async_eff MUST be built before Pass 2: spawn_graph_scan's own edge_call
     * derivation (and its protocol-dispatch arm, via node_is_proto_async_
     * dispatch) reads this bitmap directly, and node_is_proto_async_dispatch
     * is the FIRST thing in the program allowed to call task_is_async_eff at
     * all — before this, cg->spawn_graph exists but async_eff is still
     * zeroed. */
    cg_async_eff_build(cg, g);
    if (cg->failed) {
        return;
    }
    /* Pass 2: one walk per body. */
    for (size_t u = 0; u < g->count; u++) {
        if (g->decls[u]->b != NULL) {
            spawn_graph_scan(cg, g, u, g->decls[u]->b);
        }
    }
    /* Derive child-shape: any explicit spawn from EITHER caller kind (task
     * or method, see cg_spawn_graph_t's own doc for why the
     * old task-only filter here was wrong), or any implicit edge from
     * either caller kind. */
    for (size_t u = 0; u < g->count; u++) {
        for (size_t v = 0; v < g->count; v++) {
            if (g->edge_spawn[u * g->count + v] ||
                g->edge_call[u * g->count + v]) {
                g->child[v] = 1;
            }
        }
    }
    /* Derive reachability: worklist closure from main over BOTH edge kinds
     * (spawns_reach followed explicit edges from any owner kind). main
     * itself is handled by the reachability predicate, not the bitmap. */
    const velo_ast_node_t *main_task = find_main_task(cg);
    int mi = spawn_graph_index(g, main_task);
    if (mi >= 0) {
        /* Room for every root once (main, the entries) plus every decl
         * once more when the closure marks it: a root is queued without its
         * reach bit, so an edge may queue it again. */
        size_t *work =
            velo_arena_alloc(&cg->cx_arena, 2 * g->count * sizeof work[0]);
        if (g->count > 0 && work == NULL) {
            cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED, "out of memory");
            return;
        }
        size_t n_work = 0;
        work[n_work++] = (size_t)mi;
        /* Every other entry is a root too. mi was found, so a graph exists. */
        for (size_t e = 0; e < g->count; e++) {
            if ((int)e != mi && !g->is_method[e] &&
                is_entry_task(cg, g->decls[e])) {
                work[n_work++] = e;
            }
        }
        /* Every EMITTED method is a root as well: a struct's (or enum's)
         * method bodies are emitted whether or not anything calls them, so
         * a parking task one of them calls must be emitted too, or the dead
         * method's C names a task struct that does not exist. */
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if ((d->kind != VELO_AST_STRUCT_DECL &&
                 d->kind != VELO_AST_ENUM_DECL) ||
                d->b == NULL || struct_emits_nothing(cg, d)) {
                continue;
            }
            for (size_t m = 0; m < d->b->items.count; m++) {
                int e = spawn_graph_index(g, d->b->items.items[m]);
                if (e >= 0 && !g->reach[e]) {
                    g->reach[e] = 1;
                    assert(n_work < 2 * g->count);
                    work[n_work++] = (size_t)e;
                }
            }
        }
        /* main is the root, not a member: reach[] answers "is it reached
         * from main, an entry or an emitted method", and main spawning itself
         * is a cycle the closure below would find if a program really wrote it.
         */
        while (n_work > 0) {
            size_t u = work[--n_work];
            for (size_t v = 0; v < g->count; v++) {
                if ((g->edge_spawn[u * g->count + v] ||
                     g->edge_call[u * g->count + v]) &&
                    !g->reach[v]) {
                    g->reach[v] = 1;
                    assert(n_work < 2 * g->count);
                    work[n_work++] = v;
                }
            }
        }
    }
    /* cg->spawn_graph was published before Pass 1 (see above); nothing left
     * to assign here. */
}

/* True if @p task is spawned anywhere in the program — explicitly, or
 * implicitly by a sync call to it as an async callee. Such a task must be
 * lowered as a state-machine child even when it never parks (a plain
 * function has no run_fn a spawn can queue). A bitmap read of the spawn
 * graph; the edge semantics (and the lessons they encode) are
 * documented at cg_spawn_graph_build. */
bool
task_is_child_shape(const cg_t *cg, const velo_ast_node_t *task)
{
    const cg_spawn_graph_t *g = cg->spawn_graph;
    assert(g != NULL && "spawn graph read before emit_program built it");
    int i = spawn_graph_index(g, task);
    return i >= 0 && g->child[i] != 0;
}

bool
cg_spawn_graph_decl_is_method(const cg_t *cg, const velo_ast_node_t *d)
{
    const cg_spawn_graph_t *g = cg->spawn_graph;
    assert(g != NULL && "spawn graph read before emit_program built it");
    int i = spawn_graph_index(g, d);
    return i >= 0 && g->is_method[i] != 0;
}

/* True if any spawned task has a parameter whose by-reference argument is
 * snapshotted into a velo_region_t at the spawn call (param_needs_arg_region).
 * Widens the region.h include gate: such a program emits velo_region_* even for
 * a bare spawn with no future, which native_has_futures would not cover. */
bool
program_spawns_byref_arg(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        /* ASYNC METHODS spawn too — the FOURTH axis walk that needed
         * the method edge (after node_calls_task_async, task_is_child_shape
         * and spawns_reach), and precisely the drift param_needs_arg_region's
         * doc warns about: the child struct carries the receiver's
         * `self___I___rgn` member, so the include latch that declares
         * velo_region_t must see the method's params like any spawned
         * task's. Keyed on task_needs_async_lowering — for a method that is
         * exactly the spawned-via-the-ruling set. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            /* An enum method is checker-refused from ever being
             * async (DEC-68-1 residue), so task_needs_async_lowering is
             * always false for one today and this loop body never runs for
             * it — widened anyway so this stays true by CONSTRUCTION rather
             * than by an unenforced assumption, the same call the
             * program_has_async residue above makes. */
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (!task_needs_async_lowering(cg, md)) {
                    continue;
                }
                for (size_t p = 0; p < md->items.count; p++) {
                    if (param_needs_arg_region(cg, md->items.items[p])) {
                        return true;
                    }
                }
            }
            continue;
        }
        if (d->kind != VELO_AST_TASK_DECL || !task_is_child_shape(cg, d)) {
            continue;
        }
        for (size_t p = 0; p < d->items.count; p++) {
            if (param_needs_arg_region(cg, d->items.items[p])) {
                return true;
            }
        }
    }
    return false;
}

/* True if a PLAIN `velo_user_<task>` callable is emitted for @p task — the
 * question an ordinary call site asks, and the counterpart to
 * task_needs_async_lowering above.
 *
 * THE TWO ARE NOT OPPOSITES, and that is the whole point: the two
 * are separate: the emit dispatch wrote EITHER a state-machine run_fn OR a
 * plain function, so "needs a run_fn" implied "has no plain symbol", and a task
 * that was merely SPAWNED — needing the run_fn for that reason alone, though
 * nothing in it parks — lost its callable. `twice(1)` beside `spawn twice(10)`
 * then declined, honestly but needlessly.
 *
 * Asynchrony is what decides this, not spawning: a task with no park lowers to
 * an ordinary C function whether or not something also spawns it, and a spawned
 * one additionally gets a trivial one-state run_fn that CALLS it. So a
 * spawned-but-sync task now has both symbols, and the body exists once.
 *
 * READ BY THE GATE AND THE EMITTER (codegen_gate.c's call arm and the two
 * dispatch loops below), which is the point of naming it: a call site admitted
 * on one rule while the emitter writes symbols by another is uncompilable C,
 * and that is precisely how this backlog entry started life — a call emitted
 * against `velo_user_twice` in a program defining only `velo_user_twice_run`.
 */
bool
task_emits_plain_fn(const cg_t *cg, const velo_ast_node_t *task)
{
    return !task_is_async_eff(cg, task->mod_id, task);
}

/* True when a reply in @p md's body has a payload that is one word (a reply
 * whose value rides an envelope is not lowered as a render fault). */
static velo_ast_visit_t
str_reply_word_visit(const velo_ast_node_t *n, void *ctx)
{
    if (node_is_chan_reply(n) &&
        chan_payload_rides_envelope(ctype_of_type(chan_op_payload_type(n)))) {
        *(bool *)ctx = false;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref str_render_reply_only (codegen_feature_internal.h). */
bool
str_render_reply_only(const cg_t *cg, const velo_ast_node_t *md)
{
    if (md == NULL || md->b == NULL || md->text_len != 7 ||
        memcmp(md->text, "__str__", 7) != 0 || md->is_generator ||
        !task_is_async_eff(cg, md->mod_id, md) ||
        node_has_async_but_reply(cg, md->mod_id, md->b) ||
        node_has_async_call(cg, md->mod_id, md->b)) {
        return false;
    }
    bool word = true;
    (void)velo_ast_visit(md->b, str_reply_word_visit, &word);
    return word;
}

/* @ref struct_parking_str (codegen_feature_internal.h). */
const velo_ast_node_t *
struct_parking_str(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *strm =
        sdecl != NULL ? method_of(sdecl, "__str__", 7) : NULL;
    return strm != NULL && !task_emits_plain_fn(cg, strm) &&
                   !str_render_reply_only(cg, strm)
               ? strm
               : NULL;
}

/* True if @p task lowers to a Velo state-machine run_fn: it is async —
 * syntactically or via a direct call to an async task (the sync-call-to-async
 * ruling; mod 0: the dispatch runs on the merged program where
 * callee_task_decl resolves from any module) — OR it is spawned.
 *
 * IT SAYS NOTHING ABOUT WHETHER A PLAIN SYMBOL ALSO EXISTS: "needs a run_fn"
 * does not imply "has no plain callable" (a spawned-but-sync task has both),
 * so a call site asks task_emits_plain_fn above, never this function. */
bool
task_needs_async_lowering(const cg_t *cg, const velo_ast_node_t *task)
{
    return task_is_async_eff(cg, task->mod_id, task) ||
           task_is_child_shape(cg, task);
}

/* True if @p task runs at runtime: it is `main`, or `main` (or an emitted
 * struct or enum method, called or not) transitively spawns it. An unreachable
 * state-machine task (e.g. a Domain owner whose only use is reflection on its
 * metadata) needs no emitted run_fn — skipping it keeps the generated C free of
 * unused-function warnings. A bitmap read of the spawn graph's closure (ASYNC
 * METHODS are edges too, main -> w.go() -> slow() must mark `slow` reachable,
 * or its task struct and run_fn are never emitted while the method's spawn site
 * still names them). */
bool
task_reachable(const cg_t *cg, const velo_ast_node_t *task)
{
    if (is_entry_task(cg, task)) {
        return true;
    }
    const cg_spawn_graph_t *g = cg->spawn_graph;
    assert(g != NULL && "spawn graph read before emit_program built it");
    int i = spawn_graph_index(g, task);
    return i >= 0 && g->reach[i] != 0;
}

/* True if @p d's ASYNC state machine is emitted: it lowers to a run_fn AND
 * main transitively spawns it. THE ONE SPELLING of emission arm A — read by
 * the forward-decl loop, the emission loop (emit_native_program) and
 * task_body_emitted below. The arms' conditions are a
 * DISJUNCTION of two emission sources, not the negation of one. */
bool
task_emits_async_run(const cg_t *cg, const velo_ast_node_t *d)
{
    return task_needs_async_lowering(cg, d) && task_reachable(cg, d);
}

/* True if ANY generated code from @p d reaches the C — the iteration domain
 * of the native_has_* feature latches (program_any_fn). A latch set only by
 * a decl that emits nothing threads runtime machinery (pools, includes,
 * err-threading) into a program whose emitted code never references it; a
 * latch MISSED for a decl that does emit is worse — uncompilable C behind
 * an --emit-c that exits 0 (the recorded four-instance enabling condition).
 * So this predicate must be the UNION of every per-decl emission source,
 * enumerated:
 *
 *  - the PLAIN-FN arm (task_emits_plain_fn): a sync task's body is emitted
 *    whatever the spawn graph says — it may be reached by plain calls,
 *    which are not graph edges. This includes the child-shaped-but-sync
 *    case (spawned only by a skipped task): its body is still emitted, and
 *    excluding it un-latched machinery its body references (the review's
 *    measured exit-4 reproducer).
 *  - the ASYNC arm (task_emits_async_run): struct + run_fn, only when
 *    reachable.
 *  - CLOSURE HELPERS: a lambda registered inside @p d's body emits its
 *    velo_cglambda_<i> regardless of whether the enclosing body is emitted
 *    (register_closures walks the whole program before the graph exists),
 *    so a decl holding a lambda is in the domain even when both arms above
 *    say no. (A VALUE-task thunk needs no term of its own: it only calls
 *    the referenced task's plain fn, and that task is sync — already in.)
 *
 * A future per-decl emission source (a registry populated by a
 * whole-program walk, like the closure one) needs a term here or a
 * documented reason its output cannot depend on a latch. */
bool
task_body_emitted(const cg_t *cg, const velo_ast_node_t *d)
{
    if (task_emits_plain_fn(cg, d) || task_emits_async_run(cg, d)) {
        return true;
    }
    for (int i = 0; i < cg->nlambdas; i++) {
        if (cg->lambda_tasks[i] == d) {
            return true; /* its closure helper is emitted regardless */
        }
    }
    return false;
}

/* Contract in codegen_feature_internal.h. */
bool
cg_call_needs_depth_guard(const cg_t *cg, const velo_ast_node_t *call)
{
    return !cg->lib_mode &&
           (cg->native_has_fallible || cg->native_depth_fatal) &&
           velo_lang_recursion_plan_guards(cg->recursion, call);
}

/* Contract in codegen_feature_internal.h. */
bool
cg_dunder_needs_entry_guard(const cg_t *cg, const velo_ast_node_t *decl)
{
    return !cg->lib_mode && cg->native_has_fallible &&
           velo_lang_recursion_plan_guards_dunder(cg->recursion, decl);
}

/* Contract in codegen_feature_internal.h. */
bool
program_can_recurse(const cg_t *cg)
{
    return velo_lang_recursion_plan_count(cg->recursion) > 0 ||
           velo_lang_recursion_plan_dunder_count(cg->recursion) > 0;
}

static velo_ast_visit_t
node_refuses_fatal_guard_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_SPAWN || n->kind == VELO_AST_DEFER ||
        n->kind == VELO_AST_WITH || n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_refuses_fatal_guard(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_refuses_fatal_guard_visit, NULL);
}

static velo_ast_visit_t
node_has_guard_point_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->kind == VELO_AST_CALL && velo_lang_recursion_plan_guards(ctx, n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Has the body of @p d a guard point, while its faults blame no statement of
 * their own (a prelude body is frameless)? */
static bool
decl_has_frameless_guard(cg_t *cg, const velo_ast_node_t *d)
{
    return d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           velo_ast_visit(d->b, node_has_guard_point_visit,
                          (void *)cg->recursion) &&
           cg_fault_plan_frameless(cg, d);
}

/* Contract in codegen_feature_internal.h. */
bool
program_refuses_fatal_guard(cg_t *cg)
{
    if (program_any_fn(cg, node_refuses_fatal_guard)) {
        return true;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (decl_has_frameless_guard(cg, d)) {
            return true;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                /* a guarded dunder's entry check has no statement of its
                 * own to name: it latches */
                if (decl_has_frameless_guard(cg, md) ||
                    velo_lang_recursion_plan_guards_dunder(cg->recursion, md)) {
                    return true;
                }
            }
        }
    }
    return false;
}
