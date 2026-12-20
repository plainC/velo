/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async.c
 * @brief C backend, async lowering: the task level.
 *
 * The C backend's ASYNC lowering: a task that parks lowers to a Velo
 * state-machine run_fn (one resume state per park point) instead of a plain C
 * function. The family is split by concern; the cross-file seam is
 * codegen_async_internal.h. THIS file holds the task's collectors (spawn
 * futures, locals, loop temps), the per-task predicates (socket / tls / recv /
 * coop), the persisted-field declarations and the task struct
 * (emit_native_async_struct). Its siblings: codegen_async_census.c (the park
 * and state census, latch guards, fault bail, naming), codegen_async_run.c (the
 * run_fn, emit_native_async_run), codegen_async_top.c (the task-top bind and
 * hoist emitters the run_fn calls), codegen_async_domain.c (the cancel chain
 * and the Domain deadline / drain-join / block emitters), codegen_async_spawn.c
 * (spawn and sync-call-to-async lowering, channel send/reply envelopes),
 * codegen_async_fulfill.c (the child's future fulfil), codegen_async_park.c
 * (select, sleep, send, ask, recv parks), codegen_async_await.c (the await
 * park), codegen_async_net.c (socket and tls parks), codegen_async_branch.c
 * (the statement walker emit_async_branch and its if / match goto machines),
 * codegen_async_loop.c (the resumable loops' goto machines) and
 * codegen_async_gen.c (native lazy generators).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (loop label suffixes) */
#include <string.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h" /* VELO_LANG_LL_DEST_MAX */
#include "velo/lang/mangle.h" /* VELO_MANGLE_FOR_TEMP_STOP */
#include "velo/lang/native.h"

/* Every `name = spawn …` binding in @p node's subtree adds `name` to @p futures
 * (held as a velo_future_t*), recursing through control flow (if/for/while) —
 * so a spawn nested inside an `if`/loop in a Domain body is typed as a future,
 * not an int. A bare `spawn` binds nothing. An INLINE `name = await (spawn X)`
 * has no source future name, so its SYNTHETIC future temp
 * (inline_spawn_future_name, from the binding name) is the future here; `name`
 * itself is the awaited RESULT, typed by its annotation, not a future. A
 * compound-assign inline await-spawn (`target += await (spawn X)`) mints the
 * same synthetic future, keyed on the TARGET name. @p body is the ENCLOSING
 * TASK's `->b`, threaded UNCHANGED through the recursion (@p node is what
 * walks) so a discard-shape match can hand it to
 * inline_discard_call_key as its occurrence-walk root — see that function's
 * doc for why a macro expansion needs an occurrence, not just (line, col). */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *body;
    local_set_t *futures;
} collect_spawn_futures_q_t;

static velo_ast_visit_t
collect_spawn_futures_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((collect_spawn_futures_q_t *)ctx)->cg;
    uint16_t mod = ((collect_spawn_futures_q_t *)ctx)->mod;
    const velo_ast_node_t *body = ((collect_spawn_futures_q_t *)ctx)->body;
    local_set_t *futures = ((collect_spawn_futures_q_t *)ctx)->futures;
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    const velo_ast_node_t *ct = NULL;
    const velo_ast_node_t *ca = NULL;
    if (async_stmt_binding(node, &nm, &nl, &rhs) && nm != NULL && rhs != NULL) {
        if (rhs->kind == VELO_AST_SPAWN) {
            local_add(futures, nm, nl);
        } else if ((rhs->kind == VELO_AST_AWAIT && rhs->a != NULL &&
                    rhs->a->kind == VELO_AST_SPAWN) ||
                   /* `v = slow(7)` — the sync-call-to-async root mints the
                    * same SYNTHETIC future temp the inline await-spawn does,
                    * keyed on the binding name. `v: T = slow(7) !` also
                    * mints the identical future — the TRYPROP wrapper
                    * changes only how the awaited result is READ, not what
                    * is spawned, so it shares this arm rather than needing
                    * its own. */
                   node_is_async_user_call(cg, mod, rhs) ||
                   (rhs->kind == VELO_AST_TRYPROP &&
                    node_is_async_user_call(cg, mod, rhs->a))) {
            char ftmp[CG_FOR_TEMP_NAME_MAX];
            int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
            if (m > 0 && (size_t)m < sizeof ftmp) {
                local_add(futures, ftmp, (uint32_t)m);
            }
        }
    } else if (stmt_is_complex_none_call(cg, mod, node)) {
        /* GIR1: the bare None-complex park's synthetic future temp, keyed
         * on the CALLEE name (sequential parks reuse the one field, like
         * any recycled future temp). */
        const velo_ast_node_t *callee = node->a->a;
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m = inline_spawn_future_name(callee->text, callee->text_len, ftmp,
                                         sizeof ftmp);
        if (m > 0 && (size_t)m < sizeof ftmp) {
            local_add(futures, ftmp, (uint32_t)m);
        }
    } else if (compound_await_decode(node, &ct, &ca) && ca->a != NULL &&
               ca->a->kind == VELO_AST_SPAWN) {
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m =
            inline_spawn_future_name(ct->text, ct->text_len, ftmp, sizeof ftmp);
        if (m > 0 && (size_t)m < sizeof ftmp) {
            local_add(futures, ftmp, (uint32_t)m);
        }
    } else if ((node->kind == VELO_AST_IF || node->kind == VELO_AST_RETURN) &&
               stmt_tryprop_park_prop(cg, mod, node) != NULL &&
               node_is_async_user_call(cg, mod, node->a->a)) {
        /* `if f(...)!:` / `return f(...)!` — the hoisted `!`
         * operand's future, keyed on the call site exactly as
         * emit_async_tryprop_hoist_open spells it. */
        const velo_ast_node_t *callee = node->a->a->a;
        char key[CG_FOR_TEMP_NAME_MAX];
        int km = inline_discard_call_key(cg, mod, body, callee, node, key,
                                         sizeof key);
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m =
            (km > 0 && (size_t)km < sizeof key)
                ? inline_spawn_future_name(key, (uint32_t)km, ftmp, sizeof ftmp)
                : -1;
        if (m > 0 && (size_t)m < sizeof ftmp) {
            local_add(futures, ftmp, (uint32_t)m);
        }
    } else if (hoisted_async_call_ok(cg, mod, node)) {
        /* a `match f(...):` SUBJECT or a bare discarded
         * `f(...)` statement mints the same synthetic future the binding
         * does — there is no binding name to key on here, which is also why
         * hoisted_async_call_ok refuses a non-IDENT callee -- see its own
         * doc for the measured reason that refusal is not a one-word
         * widening. Keyed on the CALL SITE (inline_discard_call_key's own doc
         * has the full argument for why
         * the callee's bare name alone is not enough — a free task and a
         * struct method can share a spelling), which costs the sequential-
         * reuse trick a name-only key gets for free but is never
         * wrong. */
        const velo_ast_node_t *callee = node->a->a;
        char key[CG_FOR_TEMP_NAME_MAX];
        int km = inline_discard_call_key(cg, mod, body, callee, node, key,
                                         sizeof key);
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m =
            (km > 0 && (size_t)km < sizeof key)
                ? inline_spawn_future_name(key, (uint32_t)km, ftmp, sizeof ftmp)
                : -1;
        if (m > 0 && (size_t)m < sizeof ftmp) {
            local_add(futures, ftmp, (uint32_t)m);
        }
    } else if (node->kind == VELO_AST_EXPR_STMT && node->a != NULL &&
               node->a->kind == VELO_AST_TRYPROP &&
               node_is_async_user_call(cg, mod, node->a->a)) {
        /* a bare discarded `g() !` — the TRYPROP twin of the
         * hoisted_async_call_ok arm just above, keyed the SAME way (the
         * call site plus its occurrence within the task — see
         * inline_discard_call_key's doc, and Blocker 2's own writeup: this
         * is the exact shape the review measured leaking ASan-clean; review
         * fix 2 is the occurrence half, for two such discards spliced from
         * ONE macro expansion). */
        const velo_ast_node_t *callee = node->a->a->a;
        char key[CG_FOR_TEMP_NAME_MAX];
        int km = inline_discard_call_key(cg, mod, body, callee, node, key,
                                         sizeof key);
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m =
            (km > 0 && (size_t)km < sizeof key)
                ? inline_spawn_future_name(key, (uint32_t)km, ftmp, sizeof ftmp)
                : -1;
        if (m > 0 && (size_t)m < sizeof ftmp) {
            local_add(futures, ftmp, (uint32_t)m);
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
collect_spawn_futures(const cg_t *cg, uint16_t mod, const velo_ast_node_t *body,
                      const velo_ast_node_t *node, local_set_t *futures)
{
    collect_spawn_futures_q_t q = {cg, mod, body, futures};
    (void)velo_ast_visit(node, collect_spawn_futures_visit, &q);
}

/* Every sync-call-to-async TRYPROP root (`v: T = f() ! ` / `v = f() !` where
 * f is effectively async) in @p node's subtree adds its hidden
 * UNION temp (inline_tryprop_union_name, keyed on the binding) to @p all —
 * the field native_local_type's tryprop_root_union_type fallback types by
 * re-deriving this SAME name, so the two cannot drift on which names exist.
 * NOT added to @p futures: the temp holds the raw `{is_err, ok, err}` union
 * the park settles, not a velo_future_t* — the FUTURE for this same root is
 * collect_spawn_futures's job, keyed on the binding name too. @p body is the
 * ENCLOSING TASK's `->b`, threaded UNCHANGED through the recursion the same
 * way collect_spawn_futures threads it — see inline_discard_call_key's doc.
 */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *body;
    local_set_t *all;
} collect_tryprop_root_eu_temps_q_t;

static velo_ast_visit_t
collect_tryprop_root_eu_temps_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((collect_tryprop_root_eu_temps_q_t *)ctx)->cg;
    uint16_t mod = ((collect_tryprop_root_eu_temps_q_t *)ctx)->mod;
    const velo_ast_node_t *body =
        ((collect_tryprop_root_eu_temps_q_t *)ctx)->body;
    local_set_t *all = ((collect_tryprop_root_eu_temps_q_t *)ctx)->all;
    {
        char eutmp[CG_FOR_TEMP_NAME_MAX];
        int m =
            tryprop_root_union_temp(cg, mod, body, node, eutmp, sizeof eutmp);
        if (m > 0) {
            local_add(all, eutmp, (uint32_t)m);
        }
    }
    if (node->kind == VELO_AST_EXPR_STMT && node->a != NULL &&
        node->a->kind == VELO_AST_TRYPROP &&
        node_is_async_user_call(cg, mod, node->a->a)) {
        /* a bare discarded `g() !` — the same hidden union
         * temp as the binding arm above, keyed on the CALL SITE plus its
         * occurrence within the task (no binding exists to key on, the
         * callee's bare name alone collides across two differently-shaped
         * declarations sharing a spelling — review Blocker 2 — and inside a
         * macro expansion neither does (line, col) alone — review fix 2;
         * see inline_discard_call_key's doc), matching collect_spawn_futures'
         * identical choice for this shape's future temp. */
        const velo_ast_node_t *callee = node->a->a->a;
        char key[CG_FOR_TEMP_NAME_MAX];
        int km = inline_discard_call_key(cg, mod, body, callee, node, key,
                                         sizeof key);
        char eutmp[CG_FOR_TEMP_NAME_MAX];
        int m = (km > 0 && (size_t)km < sizeof key)
                    ? inline_tryprop_union_name(key, (uint32_t)km, eutmp,
                                                sizeof eutmp)
                    : -1;
        if (m > 0 && (size_t)m < sizeof eutmp) {
            local_add(all, eutmp, (uint32_t)m);
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
collect_tryprop_root_eu_temps(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *body,
                              const velo_ast_node_t *node, local_set_t *all)
{
    collect_tryprop_root_eu_temps_q_t q = {cg, mod, body, all};
    (void)velo_ast_visit(node, collect_tryprop_root_eu_temps_visit, &q);
}

/* True if the bare-name future @p nm is consumed by an `await` or a `select:`
 * case anywhere in @p node's subtree. An `await <name>` is an AWAIT node over
 * an IDENT (plain `x = await h`, or a compound `t += await h`); a select case
 * names its future in the CASE node's `a`. An INLINE `await (spawn X)` awaits a
 * SPAWN, not an IDENT, so it never matches a source future name (its synthetic
 * temp is always consumed and stays bound regardless). Used to decide whether a
 * bound spawn's result future is live: an unawaited one is dead and must be
 * minted BARE, or its child would build a by-ref result into a region no owner
 * ever adopts (a leak). */
typedef struct {
    const char *nm;
    uint32_t nl;
} future_is_awaited_q_t;

static velo_ast_visit_t
future_is_awaited_visit(const velo_ast_node_t *node, void *ctx)
{
    const char *nm = ((future_is_awaited_q_t *)ctx)->nm;
    uint32_t nl = ((future_is_awaited_q_t *)ctx)->nl;
    if ((node->kind == VELO_AST_AWAIT || node->kind == VELO_AST_CASE) &&
        node->a != NULL && node->a->kind == VELO_AST_IDENT &&
        node->a->text_len == nl && memcmp(node->a->text, nm, nl) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
future_is_awaited(const velo_ast_node_t *node, const char *nm, uint32_t nl)
{
    future_is_awaited_q_t q = {nm, nl};
    return velo_ast_visit(node, future_is_awaited_visit, &q);
}

/* The persisted synthetic temps of every resumable `for` under @p node — the
 * K-role index of an indexed loop (list / str / set: coop_for_iter_ctype_ok)
 * and the STOP-role once-evaluated bound of a computed range
 * (range_resumable_computed_stop) — keyed on loop_lowers_resumable, the ONE
 * predicate classify_async_stmt sends a loop to emit_async_loop by: a loop
 * that parks (a coop `for` included), one a labelled jump leaves or one
 * holding a `d.cancel()`. THE ONE
 * MINTING SITE: collect_locals must not add the parking subset too, since it
 * also serves the SYNC emitters, where the loop lowers as a plain
 * C loop and the declared-but-unread temp is a fatal -Werror=unused-variable
 * (a send-only task counts as parking yet lowers sync). An async
 * task's struct field carries no such cost; over-adding for a loop the walker
 * never reaches as a statement (one nested in a sync-lowered loop, or a
 * spawned-but-sync task's body) only fields an unused member. */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    local_set_t *all;
} collect_resumable_loop_temps_q_t;

static velo_ast_visit_t
collect_resumable_loop_temps_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((collect_resumable_loop_temps_q_t *)ctx)->cg;
    uint16_t mod = ((collect_resumable_loop_temps_q_t *)ctx)->mod;
    local_set_t *all = ((collect_resumable_loop_temps_q_t *)ctx)->all;
    if (node->kind == VELO_AST_FOR && node->b != NULL &&
        loop_lowers_resumable(cg, mod, node) &&
        !for_lowers_lazy_resumable(cg, mod, node)) {
        /* (A parking lazy pull, keeps no index or stop: its
         * cursor is the instance, a field of its own.) */
        if (coop_for_iter_ctype_ok(ctype_of(node->b))) {
            char idx[CG_FOR_TEMP_NAME_MAX];
            int m = coop_for_index_name(node, idx, sizeof idx);
            if (m > 0 && (size_t)m < sizeof idx) {
                local_add(all, idx, (uint32_t)m);
            }
        }
        if (range_resumable_computed_stop(cg, mod, node) != NULL) {
            char stop[CG_FOR_TEMP_NAME_MAX];
            int m = coop_for_temp_name(node, VELO_MANGLE_FOR_TEMP_STOP, stop,
                                       sizeof stop);
            if (m > 0 && (size_t)m < sizeof stop) {
                local_add(all, stop, (uint32_t)m);
            }
        }
        if (range_resumable_computed_step(cg, mod, node) != NULL) {
            char step[CG_FOR_TEMP_NAME_MAX];
            int m = coop_for_temp_name(node, VELO_MANGLE_FOR_TEMP_STEP, step,
                                       sizeof step);
            if (m > 0 && (size_t)m < sizeof step) {
                local_add(all, step, (uint32_t)m);
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
collect_resumable_loop_temps(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *node, local_set_t *all)
{
    collect_resumable_loop_temps_q_t q = {cg, mod, all};
    (void)velo_ast_visit(node, collect_resumable_loop_temps_visit, &q);
}

/* Classify an async task's locals: @p all is every persisted local (params +
 * body binds, including a Domain body's spawn/await binds nested in if/loops),
 * @p futures the subset bound by a `spawn` (held as velo_future_t*). The walk
 * reads @p task's exit plan (loop_lowers_resumable), so it names @p task as
 * the declaration in scope: it also runs where none is (the struct, the
 * run_fn's prologue). */
void
collect_async_locals(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                     local_set_t *all, local_set_t *futures)
{
    const velo_ast_node_t *saved = cg_decline_scope_push(task);
    for (size_t i = 0; i < task->items.count; i++) {
        local_add(all, task->items.items[i]->text,
                  task->items.items[i]->text_len);
    }
    for (size_t i = 0; i < task->b->items.count; i++) {
        const velo_ast_node_t *st = task->b->items.items[i];
        if (st->kind != VELO_AST_WITH) {
            collect_locals(cg, mod, st, all);
            /* A sync-call-to-async binding lives OUTSIDE any Domain — its
             * synthetic future temp must be fielded too (dedup makes the
             * walk safe on every statement kind). @p task->b (not @p st) is
             * the occurrence-walk root threaded through, so a
             * discard's ordinal is scoped to the WHOLE task, matching what
             * every other reader of a discarded call's hidden temp uses. */
            collect_spawn_futures(cg, mod, task->b, st, futures);
            /* a TRYPROP-wrapped root's hidden union temp, same
             * dedup safety. */
            collect_tryprop_root_eu_temps(cg, mod, task->b, st, all);
            continue;
        }
        /* Domain body: collect_locals gathers every bind (recursing into
         * if/loops and select arms); collect_spawn_futures flags the
         * spawn-bound subset as futures. */
        collect_locals(cg, mod, st->b, all);
        collect_spawn_futures(cg, mod, task->b, st->b, futures);
        collect_tryprop_root_eu_temps(cg, mod, task->b, st->b, all);
    }
    /* Every future must ALSO be a field/C-local in `all` (the struct + restore
     * loops iterate `all` and consult `futures` only for the TYPE). A source
     * `f = spawn X` is already in `all` via collect_locals; an inline
     * await-spawn's SYNTHETIC future temp is not a source bind, so this merge
     * is what gives it its field. local_add dedups, so the source futures are
     * no-ops here. */
    for (size_t i = 0; i < futures->count; i++) {
        local_add(all, futures->names[i], (uint32_t)strlen(futures->names[i]));
    }
    collect_resumable_loop_temps(cg, mod, task->b, all);
    cg_decline_scope_pop(saved);
}

/* Is @p name a `spawn`-bound future (velo_future_t*) in async task @p task?
 * cg_frame_local_ok (codegen_types_frame.c) needs this: a
 * future-bound name is EXEMPT from the per-identity members (its struct member
 * is always `velo_future_t *`, and emit_native_async_struct's struct-decl loop
 * skips a future name rather than ever emitting an extra member for it), so
 * the gate must keep the OLD strict "everything must agree" rule for it or the
 * emitter could be asked for a member it will never create. Reuses
 * collect_async_locals's own futures collection rather than a second,
 * possibly-drifted walk. */
bool
async_name_is_spawn_future(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *task, const char *name,
                           uint32_t len)
{
    local_set_t all = {0};
    local_set_t futures = {0};
    collect_async_locals(cg, mod, task, &all, &futures);
    bool r = local_seen(&futures, name, len);
    local_set_free(&all);
    local_set_free(&futures);
    return r;
}

/* True if @p n's subtree holds a `select` with a `timeout` arm. */
static velo_ast_visit_t
subtree_has_select_timeout_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_SELECT) {
        for (size_t k = 0; k < n->items.count; k++) {
            if (n->items.items[k]->kind == VELO_AST_TIMEOUT) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_select_timeout(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, subtree_has_select_timeout_visit, NULL);
}

/* WHOLE-SUBTREE, for the same reason task_has_domain is: slice 4 admits a
 * `with Domain()` inside a loop, so a `select ... timeout` can sit arbitrarily
 * deep. The old top-level-WITH scan missed one there and the struct lost its
 * velo__deadline member while the emitter still wrote to it — uncompilable C,
 * the twin of the nursery-member break, and caught the same way. */
static bool
task_has_select_timeout(const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_select_timeout(task->b);
}

/* True if @p n's subtree holds a `sock_read(..., timeout=...)` call -- the
 * socket-read twin of subtree_has_select_timeout just above,
 * same shape and same reason: a 3-item sock_read (2 positional + the
 * `timeout` KWARG typecheck_call.c's own arm admits) needs the deadline struct
 * member below wherever it sits, however deep. */
static velo_ast_visit_t
subtree_has_timed_sock_read_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_sock_read_call(n) && n->items.count == 3) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_timed_sock_read(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, subtree_has_timed_sock_read_visit, NULL);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_timed_sock_read(const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_timed_sock_read(task->b);
}

/* True if @p n's subtree holds ANY `sock_read` call, timed or not -- unlike
 * subtree_has_timed_sock_read just above, this does NOT
 * check arity: it gates the `velo__read_sock`/`velo__read_max`/`velo__
 * read_armed` struct members emit_async_socket_read_park_into's capture arm
 * needs on EVERY entry into the park, whether or not a `timeout` kwarg is
 * present -- a plain 2-item `sock_read(s, max)` re-polls exactly like the
 * timed form and needs its operands persisted the same way, it just never
 * arms `velo__read_deadline` (that field stays gated on the TIMED predicate
 * alone, since only the timed form ever reads or arms it). */
static velo_ast_visit_t
subtree_has_sock_read_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_sock_read_call(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_sock_read(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, subtree_has_sock_read_visit, NULL);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_sock_read(const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_sock_read(task->b);
}

/* True if @p n's subtree holds an `accept`/`sock_recv` call --
 * gates the `velo__acc_sock`/`velo__acc_armed` struct members emit_async_
 * socket_park_into's capture arm needs; the socket-park twin of
 * subtree_has_sock_read just above, kept SEPARATE from it (rather than
 * folded into node_is_socket_park, which covers all three names) because
 * accept/sock_recv share one field pair while sock_read has its own, and
 * a task may hold either family without the other. */
static velo_ast_visit_t
subtree_has_accept_or_recv_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (socket_call_named(n, "accept", 6) ||
        socket_call_named(n, "sock_recv", 9)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_accept_or_recv(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, subtree_has_accept_or_recv_visit, NULL);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_accept_or_recv(const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_accept_or_recv(task->b);
}

/* True if @p n's subtree holds an `accept` call, timed or not: every accept
 * arms a deadline (None when the keyword is absent), so the task frame needs
 * the deadline member below wherever the call sits, however deep. */
static velo_ast_visit_t
subtree_has_accept_call_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_accept_call(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_accept_call(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, subtree_has_accept_call_visit, NULL);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_accept_call(const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_accept_call(task->b);
}

/* Does @p task hold a timed recv (its frame then carries the deadline and the
 * timeout, emit_async_recv_park_into)? Whole-subtree, as above. */
static bool
task_has_timed_recv(const velo_ast_node_t *task)
{
    return task->b != NULL && node_has_timed_recv(task->b);
}

/* True if @p n's subtree holds a `connect`: gates the velo__conn_* members. */
static velo_ast_visit_t
subtree_has_connect_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return node_is_connect_call(n) ? VELO_AST_VISIT_STOP
                                   : VELO_AST_VISIT_DESCEND;
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_connect(const velo_ast_node_t *task)
{
    return task->b != NULL &&
           velo_ast_visit(task->b, subtree_has_connect_visit, NULL);
}

/* True if @p n's subtree holds a `tls` bespoke operation of exactly @p kind
 * -- the TLS twin of subtree_has_sock_read/subtree_has_accept_
 * or_recv above, PARAMETERIZED on the kind rather than written three times:
 * the three waiting kinds (read_tls/write_tls/handshake_tls) need the
 * identical recursive shape and differ only in which tls_park_kind_of()
 * answer they are looking for, so one walker plus three one-line task_has_
 * tls_* wrappers below is the named-predicate shape instead of three copies
 * on the same axis.
 *
 * AUTHORITATIVE (tls_park_kind_of), not a bare-name test --
 * deliberately unlike subtree_has_sock_read/subtree_has_accept_or_recv just
 * above, and the reason is the struct field TYPE, not the emission: a
 * `velo_tls_conn_t *` field is only declarable where `velo/tls.h` is
 * `#include`d, which program_has_tls (codegen_eq.c) gates on a GENUINE TLS
 * error-union family actually having been baked -- itself keyed on the
 * checker's `resolved_decl` stamp
 * (tls_park_kind_of_resolved), i.e. authoritative. A syntactic over-count here
 * (the shape every OTHER over-count in this file accepts as benign) would add a
 * `velo__tlsr_ conn`/etc. field of an UNDECLARED type to a program whose only
 * `read_tls` is a user task shadowing the name
 * (native_tls_shadow_with_genuine_async's own shape) -- caught as exactly that:
 * "unknown type name 'velo_tls_conn_t'" on a program with no genuine TLS
 * anywhere. `struct velo_lang_socket *`/ `bool`/`int64_t` never have this
 * problem (always declared), which is why the plain-socket walkers above can
 * stay syntactic. accept_tls/connect_tls are deliberately NOT one of the kinds
 * this gates: neither ever parks (the emitter returns before any
 * `VELO_TASK_IO_WAIT`, so their label is never re-entered), so their operands
 * are already evaluated exactly once with no capture needed -- the same
 * reasoning for why listen never needed this treatment. */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    velo_nat_park_t kind;
} subtree_has_tls_kind_q_t;

static velo_ast_visit_t
subtree_has_tls_kind_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((subtree_has_tls_kind_q_t *)ctx)->cg;
    uint16_t mod = ((subtree_has_tls_kind_q_t *)ctx)->mod;
    velo_nat_park_t kind = ((subtree_has_tls_kind_q_t *)ctx)->kind;
    if (tls_park_kind_of(cg, mod, n) == kind) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_tls_kind(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                     velo_nat_park_t kind)
{
    subtree_has_tls_kind_q_t q = {cg, mod, kind};
    return velo_ast_visit(n, subtree_has_tls_kind_visit, &q);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_tls_read(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    return task->b != NULL &&
           subtree_has_tls_kind(cg, mod, task->b, VELO_NAT_PARK_TLS_READ);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_tls_write(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    return task->b != NULL &&
           subtree_has_tls_kind(cg, mod, task->b, VELO_NAT_PARK_TLS_WRITE);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_tls_handshake(const cg_t *cg, uint16_t mod,
                       const velo_ast_node_t *task)
{
    return task->b != NULL &&
           subtree_has_tls_kind(cg, mod, task->b, VELO_NAT_PARK_TLS_HANDSHAKE);
}

/* The number of fixed operands a waiting `tls` kind takes -- 1 for
 * handshake_tls (the session), 2 for read_tls/write_tls -- so a TIMED call of
 * that kind is exactly one item more. 0 for any other kind. */
size_t
tls_wait_base_arity(velo_nat_park_t kind)
{
    switch (kind) {
    case VELO_NAT_PARK_TLS_HANDSHAKE:
        return 1;
    case VELO_NAT_PARK_TLS_READ:
    case VELO_NAT_PARK_TLS_WRITE:
        return 2;
    default:
        return 0;
    }
}

/* Is @p call (already known to be of the waiting `tls` @p kind) the TIMED
 * form, i.e. does it carry the trailing `timeout=<duration>` KWARG? Read by
 * subtree_has_timed_tls_kind (the deadline struct member) and by
 * emit_async_tls_park_into (the deadline's arming and checks) -- the member
 * and its use must agree. */
bool
tls_call_is_timed(const velo_ast_node_t *call, velo_nat_park_t kind)
{
    size_t base = tls_wait_base_arity(kind);
    return base != 0 && call->items.count == base + 1;
}

/* Does @p call (of the waiting `tls` @p kind) run under a deadline: a timed
 * call, or ANY write (an untimed one under
 * VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS, the VM's TLS_STEP twin). Read by
 * subtree_has_timed_tls_kind (the deadline member) and
 * emit_async_tls_park_into (its arming and checks). */
bool
tls_call_has_deadline(const velo_ast_node_t *call, velo_nat_park_t kind)
{
    return kind == VELO_NAT_PARK_TLS_WRITE || tls_call_is_timed(call, kind);
}

/* True if @p n's subtree holds a TIMED `read_tls`/`write_tls`/`handshake_tls`
 * call of exactly @p kind -- i.e. @p kind's own genuine timed form,
 * `read_tls(c, max, timeout=...)` / `write_tls(c, data, timeout=...)` /
 * `handshake_tls(c, timeout=...)`. The TLS twin of subtree_has_timed_sock_read:
 * this gates the deadline struct member below, which only a TIMED call ever
 * arms or reads -- a plain 2-item read_tls/write_tls needs none, exactly as a
 * plain sock_read needs no velo__read_deadline. AUTHORITATIVE for the identical
 * reason subtree_ has_tls_kind is: the timed arity alone cannot tell a genuine
 * timed TLS call apart from a user's own differently-shaped shadow. */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    velo_nat_park_t kind;
} subtree_has_timed_tls_kind_q_t;

static velo_ast_visit_t
subtree_has_timed_tls_kind_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((subtree_has_timed_tls_kind_q_t *)ctx)->cg;
    uint16_t mod = ((subtree_has_timed_tls_kind_q_t *)ctx)->mod;
    velo_nat_park_t kind = ((subtree_has_timed_tls_kind_q_t *)ctx)->kind;
    if (tls_park_kind_of(cg, mod, n) == kind &&
        tls_call_has_deadline(n, kind)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_timed_tls_kind(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *n, velo_nat_park_t kind)
{
    subtree_has_timed_tls_kind_q_t q = {cg, mod, kind};
    return velo_ast_visit(n, subtree_has_timed_tls_kind_visit, &q);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_timed_tls_read(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *task)
{
    return task->b != NULL &&
           subtree_has_timed_tls_kind(cg, mod, task->b, VELO_NAT_PARK_TLS_READ);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_timed_tls_write(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_timed_tls_kind(
                                  cg, mod, task->b, VELO_NAT_PARK_TLS_WRITE);
}

/* WHOLE-SUBTREE, for the identical reason task_has_select_timeout is. */
static bool
task_has_timed_tls_handshake(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task)
{
    return task->b != NULL &&
           subtree_has_timed_tls_kind(cg, mod, task->b,
                                      VELO_NAT_PARK_TLS_HANDSHAKE);
}

/* True if @p n's subtree holds a `sock_write` call, timed or not: every
 * write parks, so each needs the write members below. */
static velo_ast_visit_t
subtree_has_sock_write_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_sock_write_call(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* WHOLE-SUBTREE, for the identical reason task_has_timed_sock_read is. */
static bool
task_has_sock_write(const velo_ast_node_t *task)
{
    return task->b != NULL &&
           velo_ast_visit(task->b, subtree_has_sock_write_visit, NULL);
}

/* True if @p node's subtree RECEIVES a by-reference channel element. Such a
 * receiver adopts the sender's region and must keep it alive as long as the
 * bound value is readable, so it needs a region pool — even when it is a plain
 * spawned child with no futures of its own (which is what native_has_futures,
 * the await-side gate on the same field, would not cover). Exported
 * (codegen_async_internal.h). The include latch (codegen_feature.c's
 * node_has_byref_chan_use) asks chan_payload_rides_envelope instead: an
 * optional record keeps no region but still arrives in an envelope. */
static velo_ast_visit_t
node_recvs_byref_chan_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node_is_chan_recv(node) &&
        chan_payload_keeps_region(recv_payload_ctype(node))) {
        return VELO_AST_VISIT_STOP;
    }
    if (chan_for_elem_byref(node)) {
        /* the loop var is the delivered element, adopted exactly
         * as a recv bind's is. */
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_RECV_ARM &&
        chan_payload_keeps_region(
            ctype_of_type(select_case_bound_type(node)))) {
        return VELO_AST_VISIT_STOP; /* `case v = recv(ch):`, the same */
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_recvs_byref_chan(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_recvs_byref_chan_visit, NULL);
}

/* True if @p task receives a by-reference channel element, so it adopts regions
 * and needs a region pool (independent of whether it has futures). */
static bool
task_recvs_byref_chan(const velo_ast_node_t *task)
{
    return node_recvs_byref_chan(task->b);
}

/* True if @p node's subtree contains a `coop while`/`coop for` ANYWHERE, incl.
 * nested in control flow — so the run_fn re-enters with sched_state == YIELD (a
 * plain yield does not reset it) and needs its coop state (velo__coop) + the
 * YIELD lifecycle case. Recursive, because a coop loop may sit inside an if. */
static velo_ast_visit_t
task_has_coop_loop_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if ((node->kind == VELO_AST_WHILE || node->kind == VELO_AST_FOR) &&
        node->flag) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
task_has_coop_loop(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, task_has_coop_loop_visit, NULL);
}

/* `velo__t-><name> = <name>;` for every persisted local — saving the C
 * locals back to the task struct before a park (the run_fn is about to return
 * and be re-entered). Names are arena-copied CX_IDENT nodes (keyword-suffix
 * preserved; no dependence on the local_set_t's lifetime).
 *
 * also persists each name's EXTRA identity members
 * (cg_frame_collect_idents), ordinal 2, 3, ..., unconditionally — no
 * `futures` check needed here (unlike the struct-decl/restore loops) because
 * cg_frame_local_ok (codegen_types_frame.c) keeps the strict one-identity rule
 * for a `spawn`-bound future name at the gate; cg_frame_collect_idents
 * therefore always answers count==1 for a real future name in any program that
 * reaches this emitter, so calling it here for every name is unconditionally
 * safe. cg->frame_decl/frame_mod are set for the whole run_fn build
 * (emit_native_async_run), which is the only caller of this function. */
cx_node_t *
lower_async_persist_locals(cg_t *cg, const local_set_t *all)
{
    cx_node_t *seq = cx_seq(cg);
    for (size_t j = 0; j < all->count; j++) {
        uint32_t nlen = (uint32_t)strlen(all->names[j]);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__t->"));
        cx_push(cg, seq, cx_copy_n(cg, CX_IDENT, all->names[j], nlen));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq, cx_copy_n(cg, CX_IDENT, all->names[j], nlen));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        assert(cg->frame_decl != NULL);
        const struct cg_frame_idents *idents =
            cg_frame_idents_of(cg, all->names[j], nlen);
        for (int k = 1; k < idents->count; k++) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo__t->"));
            cx_push(cg, seq,
                    cg_frame_member_spelling(cg, all->names[j], nlen, k + 1));
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq,
                    cg_frame_member_spelling(cg, all->names[j], nlen, k + 1));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    }
    return seq;
}

/* The task struct: header (messaging + nursery + future pool for a Domain
 * owner, base + optional result future for a child) + one persisted field per
 * local (a spawn-bound local is a velo_future_t*, every other is native-typed)
 * + the native-scalar result. (Resume states are plain integers — no
 * VELO_TASK_STATES_N enum accompanies the struct.) */
/* Does @p task need the velo__regions ADOPTION pool? An OWNER adopts by-ref
 * await/select results as well as by-ref channel elements; anything else — a
 * plain child, or a task that is neither — adopts only channel elements.
 *
 * The one spelling shared by the struct member and the terminate-time free.
 * They were two expressions on two different axes once, and a review caught
 * them disagreeing for a task that is NEITHER owner nor child: the member said
 * is_child, the free said !is_owner, and a `main` with no Domain that recvs a
 * by-ref element emitted a free of a member it did not declare. */
bool
velo_async_needs_regions(const cg_t *cg, const velo_ast_node_t *task,
                         bool is_owner)
{
    /* native_has_futures is a PROGRAM-WIDE latch, so the owner arm
     * over-declares: an owner in a futures-using program gets the member (and
     * its no-op guarded free) even when it adopts nothing by-ref. Wasteful,
     * never wrong, and deliberately kept — the tight term would be "this task
     * awaits/selects a by-ref result", and over-declaring is the safe direction
     * for a member whose absence is a compile error. */
    /* An owner in a frame-borrowing program also holds the pool its
     * frame-borrowing children adopt into, and a frame borrower hands a
     * copied argument's region to the frame (arg_region_joins_frame). */
    if (is_owner && cg->native_has_frame_borrow) {
        return true;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        if (arg_region_joins_frame(cg, task, task->items.items[i])) {
            return true;
        }
    }
    return is_owner ? (cg->native_has_futures || task_recvs_byref_chan(task))
                    : task_recvs_byref_chan(task);
}

unsigned
cg_recv_loop_pools(unsigned pools)
{
    return pools & CG_SCOPE_REWIND_REGIONS;
}

unsigned
cg_async_scope_pools(const cg_t *cg, const velo_ast_node_t *task, bool is_owner)
{
    unsigned pools = 0;
    if (is_owner && cg->native_has_futures) {
        pools |= CG_SCOPE_REWIND_FUTURES;
    }
    if (velo_async_needs_regions(cg, task, is_owner)) {
        pools |= CG_SCOPE_REWIND_REGIONS;
    }
    return pools;
}

/* the persisted field holding a hoisted iterable
 * (for_iter_hoists) — `velo__for<N>_iter`, N the loop's
 * cg_scope_loop_ordinal, the same stable id the loop's scope marks use, so
 * the struct emitter and emit_async_loop derive one name. The velo__ prefix
 * is the runtime's reserved one: no source name can collide. Returns the
 * length written. */
static int
for_iter_field_name(const velo_ast_node_t *task, const velo_ast_node_t *fornode,
                    char *out, size_t cap)
{
    return snprintf(out, cap, "velo__for%d_iter",
                    cg_scope_loop_ordinal(task, fornode));
}

/* @ref for_lowers_lazy_resumable (codegen_async_internal.h). */
bool
for_lowers_lazy_resumable(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_FOR && !n->flag && n->b != NULL &&
           native_gen_lazy_callee(n->b, NULL) != NULL &&
           loop_lowers_resumable(cg, mod, n);
}

/* @ref lazy_for_field_name (codegen_async_internal.h). */
int
lazy_for_field_name(const velo_ast_node_t *task, const velo_ast_node_t *fornode,
                    const char *role, char *out, size_t cap)
{
    return snprintf(out, cap, "velo__for%d_%s",
                    cg_scope_loop_ordinal(task, fornode), role);
}

/* one RE-READ of a resumable indexed `for`'s iterable — its
 * hoisted persisted field when for_iter_hoists, else the bare name lowered
 * inline (the gate proved the body never rebinds it). Every re-read in
 * emit_async_loop / emit_coop_cond goes through here, so no site can read
 * the live expression (re-evaluating a call each pass) while another reads
 * the field. */
cx_node_t *
lower_for_iter_read(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                    const velo_ast_node_t *st)
{
    if (!for_iter_hoists(st)) {
        return lower_native_expr(cg, mod, st->b);
    }
    char field[CG_FOR_TEMP_NAME_MAX];
    (void)for_iter_field_name(task, st, field, sizeof field);
    /* cx_textf copies; the field name is a stack buffer. */
    return cx_textf(cg, "velo__t->%s", field);
}

struct scope_mark_walk {
    cg_t *cg;
    cx_node_t *seq;
    uint16_t mod;
    const velo_ast_node_t *task;
    unsigned pools;
};

static velo_ast_visit_t
scope_mark_fields_visit(const velo_ast_node_t *n, void *ctx)
{
    const struct scope_mark_walk *k = ctx;
    cg_t *cg = k->cg;
    cx_node_t *seq = k->seq;
    uint16_t mod = k->mod;
    const velo_ast_node_t *task = k->task;
    unsigned pools = k->pools;
    if (for_lowers_lazy_resumable(cg, mod, n)) {
        /* A parking lazy pull's instance is held by the
         * task frame -- its handle (a `struct` pointer: the task structs
         * precede the generator machinery's typedefs; the instance itself
         * is a cell of the task's arena, the delegation site's), its
         * fallible error cell, and its instance scope's mark
         * (cg_instance_rewinds). Named by lazy_for_field_name, as
         * emit_async_lazy_for spells them. */
        const velo_ast_node_t *lgen = native_gen_lazy_callee(n->b, NULL);
        char field[CG_FOR_TEMP_NAME_MAX];
        (void)lazy_for_field_name(task, n, "gen", field, sizeof field);
        cx_push(cg, seq, cx_text(cg, "    struct "));
        cx_push(cg, seq, cg_gen_name(cg, lgen));
        cx_push(cg, seq,
                cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "t *%s;\n", field));
        if (cg_gen_is_fallible(lgen)) {
            (void)lazy_for_field_name(task, n, "gerr", field, sizeof field);
            cx_push(cg, seq, cx_textf(cg, "    velo_cgproto %s;\n", field));
        }
        if (cg_instance_rewinds(cg, task, n) != 0) {
            int ord = cg_scope_loop_ordinal(task, n);
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo_arena_mark_t velo__scope%d_amark;\n"
                             "    velo_arena_mark_t "
                             "velo__scope%d_amark" CG_CARRY_FLOOR_SFX ";\n",
                             ord, ord));
        }
    } else if (n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) {
        if (n->kind == VELO_AST_FOR &&
            cg_iter_changed_fault(ctype_of(n->b)) != NULL &&
            loop_lowers_resumable(cg, mod, n)) {
            /* a resumable Dict / Set loop's entry version (emit_async_loop),
             * declared wherever its index temp is
             * (collect_resumable_loop_temps). */
            char field[CG_FOR_TEMP_NAME_MAX];
            (void)lazy_for_field_name(task, n, "ver", field, sizeof field);
            cx_push(cg, seq, cx_textf(cg, "    uint64_t %s;\n", field));
        }
        cg_stmt_shape_t shape = classify_async_stmt(cg, mod, n);
        unsigned what =
            shape == CG_STMT_LOOP_COOP || shape == CG_STMT_LOOP_PARK
                ? cg_loop_rewinds(cg, task, n, pools)
            : shape == CG_STMT_LOOP_RECV
                ? cg_loop_rewinds(cg, task, n, cg_recv_loop_pools(pools))
                : 0;
        /* a loop emit_async_loop lowers whose iterable is not a
         * bare name keeps that iterable, evaluated once, in its own
         * persisted field (for_iter_hoists) — typed by the iterable itself,
         * so no name-keyed local lookup is involved. */
        if ((shape == CG_STMT_LOOP_COOP || shape == CG_STMT_LOOP_PARK) &&
            for_iter_hoists(n)) {
            char field[CG_FOR_TEMP_NAME_MAX];
            int m = for_iter_field_name(task, n, field, sizeof field);
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                                 tsubst_resolve(n->b->rtype),
                                 (int)ctype_of(n->b), NULL));
            cx_push(cg, seq, cx_copy_n(cg, CX_IDENT, field, (uint32_t)m));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        if (what != 0) {
            int ord = cg_scope_loop_ordinal(task, n);
            if ((what & CG_SCOPE_REWIND_ARENA) != 0) {
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "    velo_arena_mark_t velo__scope%d_amark;\n"
                                 "    velo_arena_mark_t "
                                 "velo__scope%d_amark" CG_CARRY_FLOOR_SFX ";\n",
                                 ord, ord));
            }
            if ((what & CG_SCOPE_REWIND_FUTURES) != 0) {
                cx_push(cg, seq,
                        cx_textf(cg, "    size_t velo__scope%d_fmark;\n", ord));
            }
            if ((what & CG_SCOPE_REWIND_REGIONS) != 0) {
                cx_push(cg, seq,
                        cx_textf(cg, "    size_t velo__scope%d_rmark;\n", ord));
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The persisted mark fields of every rewinding RESUMABLE loop under @p n
 * (preorder; the cg_scope_loop_ordinal numbering) — see the struct emitter's
 * call. "Resumable" is exactly what reaches emit_async_loop or
 * emit_async_recv_loop: both of their dispatchers (the run emitter's
 * top-level loop and emit_async_branch) send a loop there iff
 * classify_async_stmt calls it CG_STMT_LOOP_COOP / CG_STMT_LOOP_PARK (the
 * former, asked with the task's pools) or CG_STMT_LOOP_RECV (the latter —
 * asked with cg_recv_loop_pools of them, exactly as emit_async_recv_loop
 * asks). A park-free loop lowers as a real C loop with a C-local mark, so it
 * gets no field. Like collect_async_locals, it names @p task as the
 * declaration whose exit plan the classification reads. */
static void
emit_async_scope_mark_fields(cg_t *cg, cx_node_t *seq, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *n, unsigned pools)
{
    struct scope_mark_walk k = {cg, seq, mod, task, pools};
    const velo_ast_node_t *saved = cg_decline_scope_push(task);
    (void)velo_ast_visit(n, scope_mark_fields_visit, &k);
    cg_decline_scope_pop(saved);
}

void
emit_native_async_struct(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                         bool is_owner)
{
    if (task->lead_comment != NULL) {
        emit_source_comment(cg, task->lead_comment, task->lead_comment_len);
    }
    emit_doc_comment(cg, task->doc, task->doc_len);
    cx_node_t *seq = cx_seq(cg);
    /* OWNER and CHILD are INDEPENDENT AXES, not an XOR (owner-members ELSE
     * child-members): a task can be BOTH — a spawned
     * child with a Domain of its own, which needs the union (its own nursery
     * AND the result future its owner awaits). Getting this wrong is not
     * subtle: with the fence lifted but the struct still an XOR, the emitted C
     * referenced `velo__future` on an owner struct that had no such member —
     * measured, it does not compile. */
    bool is_child = task_is_child_shape(cg, task);
    cx_push(cg, seq, cx_text(cg, "typedef struct {\n"));
    /* The HEADER tier follows the OWNER axis alone: a Domain owner joins its
     * children over a dedicated mailbox, so it is messaging-tier. Unlike the VM
     * (which promotes a light child at DOMAIN_OPEN, because a synchronous call
     * there shares the caller's vm_state and so the tier is not statically
     * knowable), natively a sync call to an async task becomes an IMPLICIT
     * SPAWN — a task of its own — so task_is_owner_shape answers it at compile
     * time and the mailbox can be embedded eagerly. */
    cx_push(cg, seq,
            cx_text(cg, is_owner
                            ? "    velo_messaging_task_header_t velo__header;\n"
                            : "    velo_task_header_t velo__header;\n"));
    if (is_owner) {
        /* Embeds the nursery it spawns into; the future pool owns every spawn
         * result future. */
        /* ONE SLOT PER LEXICAL NESTING LEVEL, sized by task_nursery_slots —
         * always an array, even at depth 1, so there is a single shape for
         * every reader instead of a scalar/array fork to keep in step.
         *
         * The array is EMBEDDED, and that is load-bearing rather than an
         * allocation nicety: a live nursery is intrusively
         * linked into its owner's scope chain, so it needs a STABLE ADDRESS —
         * anything that moved or copied one would leave that chain naming
         * freed memory. An array inside the task struct never moves (nothing
         * copies a task struct by value), where a realloc'd vector would. */
        cx_push(cg, seq,
                cx_textf(cg, "    velo_nursery_t velo__nursery[%d];\n",
                         task_nursery_slots(cg, mod, task)));
        if (task_has_domain_deadline(cg, mod, task)) {
            /* One ABSOLUTE deadline per scope slot, 0 = that scope unbounded.
             * Parallel to the nursery array and indexed by the same
             * depth, so a wait can ask for the tightest ENCLOSING budget rather
             * than only the innermost — see cgdomain.h. Zeroed by the calloc
             * that mints the task, and cleared per scope as each expires or
             * closes. */
            cx_push(cg, seq,
                    cx_textf(cg, "    uint64_t velo__domain_deadline[%d];\n",
                             task_nursery_slots(cg, mod, task)));
        }
        /* The cleanup-wait budget's absolute expiry, stamped by
         * velo_task_unwind_park on this cleanup's FIRST suspension so the
         * budget is total rather than per-wait. Lives in the task struct, not
         * the task header, whose byte budget is asserted in limits.h. Zero
         * until then, which calloc gives us; it is never reset, because a
         * cleanup that has begun does not begin again. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__unwind_deadline;\n"));
        if (cg->native_has_futures) {
            cx_push(
                cg, seq,
                cx_text(cg, "    velo_lang_future_pool_t velo__futures;\n"));
        }
    }
    if (task_has_offload_site(cg, task)) {
        /* The task's one offload call in flight (velo/lang/cgoffload.h):
         * zeroed by the calloc that mints the task, ended by terminate. */
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_offload_slot_t velo__oslot;\n"));
    }
    if (task_has_served_site(task)) {
        /* The served Dict op in flight (cgserved.h): its future, NULL
         * between ops; released by terminate when a park is abandoned. */
        cx_push(cg, seq, cx_text(cg, "    velo_future_t *velo__sv;\n"));
    }
    if (task_has_select_timeout(task)) {
        /* A select's timeout deadline — computed once, persisted across the
         * select's re-polling parks (0 = not yet armed / resolved). NOT an
         * owner-only field since a futureless (`readable`) select
         * stands outside any Domain, so a task that never owns a nursery can
         * time one out too. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__deadline;\n"));
    }
    if (is_child) {
        if (cg->native_has_futures) {
            /* The result future the owner awaits — NULL for a bare (unbound)
             * spawn. Fulfilled with the child's result on completion. */
            cx_push(cg, seq, cx_text(cg, "    velo_future_t *velo__future;\n"));
            /* Was this child CANCELLED? Snapshotted at the top of terminate,
             * because the settle below cannot read it there: an OWNER-child's
             * cleanup SUSPENDS (velo_task_unwind_park, joining its own
             * children), and it resumes with sched_state other than TERMINATING
             * — a cancelled owner-child would fulfill a zero result where the
             * VM breaks the promise (`d.cancel()` then `await h` must fail, not
             * give 0). */
            cx_push(cg, seq, cx_text(cg, "    bool velo__cancelled;\n"));
        }
        /* A by-ref result is not copied into the owner's arena: the child
         * builds it in a REGION it owns and hands ownership over via the
         * future. */
        /* Each by-ref PARAM's snapshot region: the owner builds it (a
         * spawn-time copy of the arg) and hands ownership here; the child
         * adopts it at first entry (the param already points into it) and
         * destroys it at terminate. Zero-init'd by calloc, so a param a given
         * spawn never fills stays NULL (destroy is NULL-safe). Keyed on the
         * CHILD axis: an owner-child is spawned too, and its args are
         * snapshotted the same way. */
        for (size_t p = 0; p < task->items.count; p++) {
            const velo_ast_node_t *prm = task->items.items[p];
            if (!param_needs_arg_region(cg, prm)) {
                continue;
            }
            char rn[CG_FOR_TEMP_NAME_MAX];
            int m =
                spawn_arg_region_name(prm->text, prm->text_len, rn, sizeof rn);
            const char *rdup = cx_intern(cg, rn, (uint32_t)m);
            cx_push(cg, seq, cx_text(cg, "    velo_region_t *"));
            cx_push(cg, seq, cx_ident(cg, rdup, (uint32_t)m));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    }
    if (task_has_timed_sock_read(task)) {
        /* A timed sock_read's absolute deadline — computed
         * once, persisted across its re-polling parks (0 = not yet armed /
         * resolved), the SAME idiom velo__deadline above uses for select's
         * own timeout and the VM's io_deadline_ns field uses for this
         * identical park. UNLIKE velo__deadline, this is NOT under the
         * is_owner arm: a timed sock_read is a plain IO_WAIT, needing
         * neither a nursery nor a mailbox, so it is just as legal in a
         * plain CHILD task (`_handle_conn` in http.velo)
         * as in an owner or a task that is neither -- unlike
         * `select`, which needs the futures/mailbox machinery only an
         * owner carries. A separate member from velo__deadline: a task can
         * hold BOTH a `select … timeout` and a timed sock_read, and each is
         * armed/cleared independently. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__read_deadline;\n"));
    }
    if (task_has_sock_read(task)) {
        /* `sock`/`max` captured from source EXACTLY ONCE, on the
         * park's first entry, and read back on every later re-entry instead
         * of re-lowering the source AST (emit_async_socket_read_park_into's
         * own doc comment) -- gated on ANY sock_read (timed or not), unlike
         * velo__read_deadline just above which stays gated on the timed form
         * alone (a plain sock_read never arms or reads it).
         * `velo__read_armed` is the capture's own "have I run yet" flag,
         * separate from velo__read_deadline because the untimed form has no
         * deadline to double as one; both are cleared together wherever a
         * timed read resolves, and velo__read_armed alone wherever an
         * untimed one does. */
        cx_push(cg, seq,
                cx_text(cg, "    struct velo_lang_socket *velo__read_sock;\n"));
        cx_push(cg, seq, cx_text(cg, "    int64_t velo__read_max;\n"));
        cx_push(cg, seq, cx_text(cg, "    bool velo__read_armed;\n"));
    }
    if (task_has_sock_write(task)) {
        /* The write twin of velo__read_deadline just above --
         * a SEPARATE member for the identical reason: a task can hold BOTH
         * a timed sock_read and a sock_write, each armed/cleared
         * independently. Also NOT under the is_owner arm, same reason.
         * velo__write_off tracks bytes of the CURRENT write already sent
         * across however many not-writable re-entries it takes -- unlike a
         * timed sock_read (one read attempt, partial return, nothing to
         * resume), a write must send every byte before it may report
         * success, so a partial write on one re-entry must pick up where
         * the last one left off. Both cleared to 0 (by calloc, then by the
         * emitter itself) the moment the write resolves.
         *
         * `sock`/`data` are likewise captured from source
         * EXACTLY ONCE, reusing `velo__write_deadline == 0` as the capture's
         * own "first entry" signal -- every write arms one (UINT64_MAX for
         * `timeout=0`), so the one test already serves both
         * (emit_async_socket_write_ park_into's own doc comment). No separate
         * armed flag needed, unlike sock_read's velo__read_armed above. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__write_deadline;\n"));
        cx_push(cg, seq, cx_text(cg, "    int64_t velo__write_off;\n"));
        cx_push(
            cg, seq,
            cx_text(cg, "    struct velo_lang_socket *velo__write_sock;\n"));
        cx_push(cg, seq, cx_text(cg, "    velo_cgstr *velo__write_data;\n"));
    }
    if (task_has_accept_or_recv(task)) {
        /* `sock` captured from source EXACTLY ONCE for accept/
         * sock_recv's own poll-then-park retry, the socket-park twin of
         * velo__read_sock above (emit_async_socket_park_into's own doc
         * comment). velo__acc_armed is the "have I captured yet" signal for
         * both; an accept adds its own deadline member below, which sock_recv
         * never arms or reads. */
        cx_push(cg, seq,
                cx_text(cg, "    struct velo_lang_socket *velo__acc_sock;\n"));
        cx_push(cg, seq, cx_text(cg, "    bool velo__acc_armed;\n"));
    }
    if (task_has_connect(task)) {
        /* A connect's pending Socket and its deadline (0 = none), held across
         * the park's re-entries: emit_async_socket_connect_park_into. */
        cx_push(cg, seq,
                cx_text(cg, "    struct velo_lang_socket *velo__conn_sock;\n"));
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__conn_deadline;\n"));
        cx_push(cg, seq, cx_text(cg, "    bool velo__conn_armed;\n"));
    }
    if (task_has_accept_call(task)) {
        /* An accept's absolute deadline (UINT64_MAX = none) -- the accept
         * twin of velo__read_deadline above, same idiom and same reason: NOT
         * under the is_owner arm (an accept is a plain IO_WAIT, needing
         * neither a nursery nor a mailbox), and a SEPARATE member from
         * velo__read_deadline/velo__write_deadline since a task could in
         * principle hold more than one kind of timed socket park, each
         * armed/cleared independently. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__acc_deadline;\n"));
    }
    if (task_has_timed_recv(task)) {
        /* A timed recv's absolute deadline (0 = not armed) and its timeout
         * in ms, the TimeoutError's `waited`. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__rcv_deadline;\n"));
        cx_push(cg, seq, cx_text(cg, "    int64_t velo__rcv_waited;\n"));
    }
    if (task_has_tls_read(cg, mod, task)) {
        /* `read_tls`'s session/max captured from source EXACTLY
         * ONCE, on the park's first entry, and read back on every later
         * re-entry instead of re-lowering the source AST -- the TLS twin of
         * velo__read_sock/velo__read_max/velo__read_armed above
         * (emit_async_tls_park_into's own doc comment carries the full
         * argument). A separate field triplet from the plain-socket one:
         * a task can hold both a `sock_read` and a `read_tls`, each armed
         * and cleared independently, and `read_tls`'s session is a
         * `velo_tls_conn_t *`, not a `struct velo_lang_socket *`. */
        cx_push(cg, seq,
                cx_text(cg, "    velo_tls_conn_t *velo__tlsr_conn;\n"));
        cx_push(cg, seq, cx_text(cg, "    int64_t velo__tlsr_max;\n"));
        cx_push(cg, seq, cx_text(cg, "    bool velo__tlsr_armed;\n"));
    }
    if (task_has_tls_write(cg, mod, task)) {
        /* the write twin of velo__tlsr_* just above -- `write_
         * tls`'s session/data captured from source EXACTLY ONCE. A SEPARATE
         * triplet from velo__tlsr_*, for the identical reason: a task can
         * hold both read_tls and write_tls, each independently armed. */
        cx_push(cg, seq,
                cx_text(cg, "    velo_tls_conn_t *velo__tlsw_conn;\n"));
        cx_push(cg, seq, cx_text(cg, "    velo_cgstr *velo__tlsw_data;\n"));
        cx_push(cg, seq, cx_text(cg, "    bool velo__tlsw_armed;\n"));
    }
    if (task_has_tls_handshake(cg, mod, task)) {
        /* `handshake_tls` has no second operand besides its own
         * session -- just the one field plus the armed flag, the TLS twin of
         * velo__acc_sock/velo__acc_armed's shape (a park with nothing to
         * capture but the opaque handle itself). */
        cx_push(cg, seq,
                cx_text(cg, "    velo_tls_conn_t *velo__tlsh_conn;\n"));
        cx_push(cg, seq, cx_text(cg, "    bool velo__tlsh_armed;\n"));
    }
    if (task_has_timed_tls_read(cg, mod, task)) {
        /* A timed `read_tls`'s absolute deadline -- the TLS
         * twin of velo__read_deadline/velo__acc_deadline above, same idiom:
         * armed once (0 = not yet armed / resolved), re-checked by wall
         * clock on every re-entry. A SEPARATE member from velo__tlsw_
         * deadline below since a task could hold both a timed read_tls and a
         * timed write_tls, each armed/cleared independently -- and from
         * velo__read_deadline (the plain-socket form) for the identical
         * reason velo__tlsr_conn stays separate from velo__read_sock. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__tlsr_deadline;\n"));
    }
    if (task_has_timed_tls_write(cg, mod, task)) {
        /* The write twin of velo__tlsr_deadline just above. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__tlsw_deadline;\n"));
    }
    if (task_has_timed_tls_handshake(cg, mod, task)) {
        /* The handshake twin of velo__tlsr_deadline. */
        cx_push(cg, seq, cx_text(cg, "    uint64_t velo__tlsh_deadline;\n"));
    }
    /* Every by-ref value this task ADOPTS — an await/select result, or a
     * channel element it received — lives in a region it now owns; the pool
     * frees them all at terminate (a fan-out gather or a recv loop accumulates
     * one per iteration). Zero-init'd with the calloc'd struct; a task that
     * adopts nothing never tracks anything.
     *
     * ONE RULE, in one place, because the member and its FREE must agree and a
     * review found them disagreeing: an OWNER adopts await/select results as
     * well as recv elements, anything else adopts only recv elements. Splitting
     * this across the owner/child arms above is what broke a task that is
     * NEITHER (a `main` with no Domain that recvs a by-ref element) — the
     * member moved onto the child axis while the free stayed on `!is_owner`, so
     * the emitted C freed a member it did not declare and would not compile.
     * velo_async_needs_regions is the single spelling both sites read. */
    if (velo_async_needs_regions(cg, task, is_owner)) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_region_pool_t velo__regions;\n"));
    }
    /* One region SLOT per by-ref await/select/recv binding the escape gate
     * accepts (collect_region_slot_bindings): the adopt site destroys the
     * previous slot region and parks the new one here, bounding live regions
     * at one per BINDING instead of one per crossing. A gate-declined binding
     * keeps the velo__regions pool path above. Zero-init'd with the calloc'd
     * struct (destroy is NULL-safe); destroyed at terminate. */
    {
        local_set_t slots = {0};
        collect_region_slot_bindings(cg, mod, task, &slots);
        for (size_t i = 0; i < slots.count; i++) {
            char rn[CG_FOR_TEMP_NAME_MAX];
            int m = binding_region_name(slots.names[i],
                                        (uint32_t)strlen(slots.names[i]), rn,
                                        sizeof rn);
            const char *rdup = cx_intern(cg, rn, (uint32_t)m);
            cx_push(cg, seq, cx_text(cg, "    velo_region_t *"));
            cx_push(cg, seq, cx_ident(cg, rdup, (uint32_t)m));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        local_set_free(&slots);
    }
    /* One pool-hold index per received-channel binding the plan admits
     * (collect_chan_hold_bindings): 0 until its first adopt, then 1 + its
     * hold's index in velo__chans (velo_chan_pool_rebind). Zero-init'd with
     * the calloc'd struct; the pool free releases the last hold. */
    {
        local_set_t holds = {0};
        collect_chan_hold_bindings(cg, task, &holds);
        for (size_t i = 0; i < holds.count; i++) {
            char hn[CG_FOR_TEMP_NAME_MAX];
            int m = binding_chan_hold_name(holds.names[i],
                                           (uint32_t)strlen(holds.names[i]), hn,
                                           sizeof hn);
            const char *hdup = cx_intern(cg, hn, (uint32_t)m);
            cx_push(cg, seq, cx_text(cg, "    int64_t "));
            cx_push(cg, seq, cx_ident(cg, hdup, (uint32_t)m));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        local_set_free(&holds);
    }
    if (native_uses_arena(cg)) {
        /* The per-run arena (persists across parks). A `velo__started` flag
         * brings it up exactly once, on the first dispatch — the code after the
         * lifecycle switch re-runs on every resume. */
        cx_push(cg, seq, cx_text(cg, "    velo_arena_t velo__arena;\n"));
        if (cg_task_has_ll(cg, task) || cg_task_ll_child(cg, task)) {
            /* the LONG-LIVED arena (exit_plan.h's ll_stores), with it: a
             * region root's own, or a parking per-call task's region */
            cx_push(cg, seq, cx_text(cg, "    velo_arena_t velo__ll;\n"));
        }
        uint16_t dests =
            cg_task_ll_child(cg, task) ? cg_task_ll_dests(cg, task) : 0;
        for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
            if (((dests >> j) & 1u) != 0) {
                /* the region a hidden spawn named for parameter j (NULL:
                 * none, the child's own velo__ll), the task whose struct
                 * holds it, and the keepalive on that task (design 7.11) */
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "    velo_arena_t *velo__dst%d;\n"
                                 "    velo_task_header_t *velo__dsth%d;\n"
                                 "    velo_task_keepalive_t velo__dstka%d;\n",
                                 j, j, j));
            }
        }
        cx_push(cg, seq, cx_text(cg, "    bool velo__started;\n"));
        if (task_borrows_caller_frame(cg, task)) {
            /* The caller's arena when a hidden spawn borrowed a struct
             * this child may write; NULL otherwise (*
             * task_borrows_caller_frame). */
            cx_push(cg, seq,
                    cx_text(cg, "    velo_arena_t *velo__borrow_arena;\n"));
        }
    }
    /* every rewinding resumable loop's PERSISTED loop-entry
     * marks — asked of cg_loop_rewinds with the same pools the run
     * emitter uses (cg_async_scope_pools), so a loop emit_async_loop rewinds
     * always finds its fields. */
    emit_async_scope_mark_fields(cg, seq, mod, task, task->b,
                                 cg_async_scope_pools(cg, task, is_owner));
    if (cg->native_has_sockets) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_socket_pool_t velo__sockets;\n"));
    }
    if (cg->native_has_reqchan) {
        /* Request channels: the in-flight ask and the owed
         * replies — latch-wide like the pools, zero-initialised with the
         * calloc'd struct, settled at terminate. */
        cx_push(cg, seq, cx_text(cg, "    velo_lang_reqstate_t velo__rq;\n"));
        if (task_borrows_caller_owed(cg, task)) {
            /* The caller's owed-reply table, set by a hidden spawn, NULL
             * for a real spawn (task_borrows_caller_owed). */
            cx_push(
                cg, seq,
                cx_text(cg, "    velo_lang_reqstate_t *velo__borrow_rq;\n"));
        }
    }
    if (cg->native_has_files) {
        /* The file pool (open()/stdin() handles), threaded like the socket pool
         * so a file op in an async body reaches it; zero-init'd with the
         * calloc'd task struct, freed at terminate. */
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_file_pool_t velo__files;\n"));
    }
    if (cg->native_has_channels) {
        /* The chan pool rides the program-wide threaded pool family (like
         * velo__files): EVERY task struct in a chan-using program carries
         * one, minting or not — a non-minter's pool stays empty and its
         * frees are no-ops (calloc-zeroed; pool_free on empty = free(NULL)).
         * Cost: 24 B per task struct. Channels minted here are owned by this
         * pool, which outlives the children that borrow them. */
        cx_push(cg, seq, cx_text(cg, "    velo_chan_pool_t velo__chans;\n"));
    }
    if (task_borrows_caller_frame(cg, task)) {
        /* The caller's pools, set by a hidden spawn that borrowed a struct
         * this child may write, NULL otherwise; the run_fn aliases each pool
         * pointer to them (task_borrows_caller_frame). velo__borrow_leak is
         * where this child's give-up edge reports a live grandchild, so the
         * frame's owner leaks the frame instead of freeing it. */
        if (velo_async_needs_regions(cg, task, is_owner)) {
            cx_push(cg, seq,
                    cx_text(cg, "    velo_lang_region_pool_t "
                                "*velo__borrow_regions;\n"));
        }
        if (cg->native_has_sockets) {
            cx_push(cg, seq,
                    cx_text(cg, "    velo_lang_socket_pool_t "
                                "*velo__borrow_sockets;\n"));
        }
        if (cg->native_has_files) {
            cx_push(cg, seq,
                    cx_text(cg, "    velo_lang_file_pool_t "
                                "*velo__borrow_files;\n"));
        }
    }
    if (cg->native_has_channels && task_borrows_caller_chans(cg, task)) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_chan_pool_t *velo__borrow_chans;\n"));
    }
    if (task_borrows_caller_memory(cg, task)) {
        /* Where this child's give-up edge reports a live grandchild, so the
         * owner of the memory it borrows leaks it instead of freeing it, and
         * the keepalive on that owner (velo_task_keepalive: dropped at the
         * end of terminate, or at this child's last release on a teardown
         * that never runs it). Both stay empty under an ordinary spawn. */
        cx_push(cg, seq, cx_text(cg, "    bool *velo__borrow_leak;\n"));
        cx_push(
            cg, seq,
            cx_text(cg, "    velo_task_keepalive_t velo__frame_keepalive;\n"));
    }
    if (is_owner && cg->native_has_memory_borrow) {
        /* Set by a borrowing descendant that gave up on a live child:
         * this task's frame is still reachable, so its terminate leaks it
         * (folded into velo__joined). */
        cx_push(cg, seq, cx_text(cg, "    bool velo__frame_leak;\n"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, "    velo_error_code_t velo__status;\n"));
        /* The fault's SITE (T2b), the twin of the sync main task's field:
         * taken out of the thread-local slot at terminate. MEMBER, the
         * run_fn's entry RESET and the terminate COPY are one set, all three
         * on `native_has_fallible` — see the sync twin in codegen.c.
         *
         * On a NON-main task it is what the child's failed future CARRIES
         * (velo_cgfuture_fail): a sync-call caller adopts it so
         * the report names the callee's own statement, as the VM's does. An
         * explicit `await` still reports its own line and ignores it. */
        cx_push(cg, seq, cx_text(cg, "    int32_t velo__fault_site;\n"));
        /* The fault's MESSAGE, the async twin of the sync main
         * task's field — same grouping, same reason. */
        cx_push(cg, seq, cx_text(cg, "    const char *velo__fault_msg;\n"));
        /* The FORMATTED message's own home — see the sync
         * twin: the take copies the bytes here, never keeping a pointer
         * into the thread's reusable formatting buffer, and the settle
         * (velo_cgfuture_fail) carries those bytes, not this address. */
        cx_push(cg, seq,
                cx_text(cg, "    char "
                            "velo__fault_msgbuf[VELO_CG_FAULT_MSG_MAX];\n"));
        /* The line of the `spawn` that made this task, written
         * by the spawner beside the header init and read by a FAILING child's
         * terminate (velo_cgchild_fail_note) so its Domain's join can say
         * WHICH child failed. 0 for a task nothing spawned. */
        cx_push(cg, seq, cx_text(cg, "    uint32_t velo__spawn_line;\n"));
    }
    if (cg_task_has_fault_fields(cg, task)) {
        /* A FAULT's chain head (obligation + 1, 0 = none) and the fault it
         * restores when the chain ends (lower_fault_defers, §10). */
        cx_push(cg, seq, cx_text(cg, "    int32_t velo__fhead;\n"));
        cx_push(cg, seq, cx_text(cg, "    velo_error_code_t velo__fsave;\n"));
    }
    local_set_t all = {0};
    local_set_t futures = {0};
    collect_async_locals(cg, mod, task, &all, &futures);
    cg->locals = &all;
    for (size_t i = 0; i < all.count; i++) {
        uint32_t nlen = (uint32_t)strlen(all.names[i]);
        cx_push(cg, seq, cx_text(cg, "    "));
        if (local_seen(&futures, all.names[i], nlen)) {
            cx_push(cg, seq, cx_text(cg, "velo_future_t *"));
        } else {
            const velo_ast_node_t *sdecl = NULL;
            const struct velo_lang_type *ltype = NULL;
            cg_ctype_t lt = native_local_type(cg, mod, task, all.names[i], nlen,
                                              &sdecl, &ltype);
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, sdecl, NULL,
                                 ltype, (int)lt, NULL));
        }
        cx_push(cg, seq, cx_copy_n(cg, CX_IDENT, all.names[i], nlen));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        /* every further identity this name is bound at
         * (a retyping LET/ASSIGN/FOR, a capture) gets its OWN member here,
         * ordinal 2, 3, ... — see struct cg_frame_idents's doc
         * (codegen_types_internal.h). A future-bound name keeps one identity
         * (the gate's strict rule), so it is exempt from the walk entirely —
         * same reason the `if` above never calls native_local_type for
         * one. */
        if (!local_seen(&futures, all.names[i], nlen)) {
            struct cg_frame_idents idents;
            cg_frame_collect_idents(cg, mod, task, all.names[i], nlen, &idents);
            for (int k = 1; k < idents.count; k++) {
                cx_push(cg, seq, cx_text(cg, "    "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_type, mod,
                                     idents.idents[k].sdecl, NULL,
                                     idents.idents[k].ltype,
                                     (int)idents.idents[k].ct, NULL));
                cx_push(
                    cg, seq,
                    cg_frame_member_spelling(cg, all.names[i], nlen, k + 1));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
        }
    }
    /* The caller's argument line, the sync entry's twin (entry_args_param's
     * doc lists the set). The prologue reads it once, in the start-once block.
     */
    if (cg->module_mode && entry_args_param(cg, task) != NULL) {
        cx_push(cg, seq, cx_text(cg, "    const char *velo__args;\n"));
    }
    if (cg->module_mode && is_entry_task(cg, task)) {
        cx_push(cg, seq,
                cx_text(cg,
                        "    velo_module_result_cell_t velo__module_result;\n"
                        "    bool velo__module_cancelled;\n"));
    }
    /* A None-returning (CT_VOID) task carries no result field. */
    if (task_ret_ctype(cg, task) != CT_VOID) {
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod,
                             task_ret_struct(cg, task), NULL,
                             task_ret_type(task), (int)task_ret_ctype(cg, task),
                             NULL));
        cx_push(cg, seq, cx_text(cg, "velo__result;\n"));
    }
    if (is_entry_task(cg, task) && task_ret_ctype(cg, task) == CT_ERRUNION) {
        /* An ASYNC fallible main's rendered error text — the
         * member emit_native_main_task's struct carries for a sync one:
         * heap-owned, read and freed by the driver
         * (VELO_CG_MAIN_ERRUNION). */
        cx_push(cg, seq, cx_text(cg, "    char *velo__err_msg;\n"));
    }
    /* PERSISTED AWAIT SLOTS (the multi-await widening): a statement with N
     * awaits reads the first N-1 into these across the later parks (the
     * last needs no persistence). A union, because the gate admits any
     * scalar result: int-family rides velo__i, float velo__f — the
     * run emitter's store/restore picks the member by ctype. Emitted from
     * the SAME census the run emitter reads (task_expr_await_slots), so
     * member and writer cannot key on different axes. */
    int xaw_slots = task_expr_await_slots(task);
    if (xaw_slots > 0) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "    union { int64_t velo__i; double velo__f; } "
                         "velo__xaw_slots[%d];\n",
                         xaw_slots));
    }
    cx_push(cg, seq, cx_text(cg, "} "));
    cx_push(cg, seq, lower_async_type_name(cg, task));
    cx_push(cg, seq, cx_text(cg, ";\n\n"));
    /* No VELO_TASK_STATES_N enum: resume states are plain integers stored in
     * user_state, and the run emitter builds its own dispatch switch from the
     * body walk (see emit_native_async_run) — nothing here needs a state
     * count. */
    cx_write(cg, seq);
    cg->locals = NULL;
    local_set_free(&all);
    local_set_free(&futures);
}
