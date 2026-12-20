/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's gates for SPAWN and the constructs around it (split
 * from codegen_gate.c; the family's overview is codegen_gate.c's header,
 * the cross-file seam codegen_gate_internal.h): the coroutine
 * and plain `spawn … inside d` gates, the per-iteration channel recycle-at-
 * close census, the post-join channel-use rule and `select:`. The Domain
 * body gates are codegen_gate_domain.c's. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h" /* case_is_fault_view */
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/exit_plan.h" /* the gate reads the plan */
#include "velo/lang/meta.h"      /* velo_lang_meta_is_coroutine_extern */
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* velo_lang_type fields (VELO_LT_*) */

/* True if `spawn <coroutine>(args) inside d` lowers natively to
 * velo_module_spawn_v: every argument is a native channel / scalar / string
 * (one per parameter, positional), matching a velo_module_arg_t kind. The
 * checker already restricted the params to Chan / int / float / bool / str.
 *
 * The `at == CT_CHAN` arm below is NOT the crossing table's CG_CROSS_CHAN
 * cell (VELO_LANG_CROSS_SYNC_ASYNC_ARG / VELO_LANG_CROSS_SPAWN_ARG,
 * codegen_cross.c) asked again: this is the @extern MODULE-COROUTINE boundary
 * (a velo_module_arg_t vector packed for velo_module_spawn_v,
 * lower_native_coroutine_spawn's VELO_MODULE_ARG_CHAN slot), a completely
 * different ABI from the ordinary task-struct param binding those cells name
 * (an implicit spawn's / a plain spawn's `velo__ch-><param> = <arg>;`). Both
 * happen to admit a channel argument unconditionally, but for unrelated reasons
 * on unrelated wire formats -- do not fold this one into that table. */
static bool
native_coroutine_spawn_ok(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *spawn,
                          const velo_ast_node_t *child)
{
    const velo_ast_node_t *call = spawn->a;
    if (call->items.count != child->items.count) {
        return false; /* defaults / varargs are not a coroutine arg shape */
    }
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        cg_ctype_t at = ctype_of(arg);
        if (arg->kind == VELO_AST_KWARG ||
            !(ct_is_scalar(at) || at == CT_STRING || at == CT_CHAN) ||
            !native_expr_ok(cg, mod, arg)) {
            return false;
        }
    }
    return true;
}

/* True if `spawn <call> inside d` lowers natively: the call names a native task
 * (not `main`, not itself a Domain owner) and every argument is a native
 * scalar/string/channel bound into the child's struct. A spawn target may be a
 * plain (non-parking) task — it lowers to a trivial one-state child. A
 * COROUTINE
 * `@extern` target lowers instead to velo_module_spawn_v (see
 * native_coroutine_spawn_ok / emit_native_coroutine_spawn). */
/* ---- Recycle-at-close (the per-iteration chan reclaim) ------------------ */

struct chan_mention_walk {
    const char *nm;
    uint32_t nl;
    int count;
    bool *in_spawn;
};

/* The walk's tag is 1 under a SPAWN. */
static void
chan_mentions_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                   uintptr_t tag, void *ctx)
{
    struct chan_mention_walk *m = ctx;
    bool here = tag != 0 || node->kind == VELO_AST_SPAWN;
    if (node->kind == VELO_AST_IDENT && node->text != NULL &&
        node->text_len == m->nl && memcmp(node->text, m->nm, m->nl) == 0) {
        m->count++;
        if (here) {
            *m->in_spawn = true;
        }
    }
    velo_ast_walk_push_children(w, node, here ? 1 : 0);
}

/* Counts IDENT mentions of (nm,nl) in @p node's subtree; sets *in_spawn when
 * any mention sits under a SPAWN (a borrower — recycling under it is a UAF).
 */
static int
chan_mentions(const velo_ast_node_t *node, const char *nm, uint32_t nl,
              bool in_spawn_now, bool *in_spawn)
{
    struct chan_mention_walk m = {nm, nl, 0, in_spawn};
    if (node != NULL) {
        (void)velo_ast_walk(node, in_spawn_now ? 1 : 0, chan_mentions_step, &m);
    }
    return m.count;
}

struct node_find {
    const velo_ast_node_t *target;
    const velo_ast_node_t *found;
};

static velo_ast_visit_t
list_holding_visit(const velo_ast_node_t *node, void *ctx)
{
    struct node_find *f = ctx;
    for (size_t i = 0; i < node->items.count; i++) {
        if (node->items.items[i] == f->target) {
            f->found = node;
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Finds the ONE statement list containing @p target as a direct item; NULL if
 * it is not a direct item of any list in the subtree. */
static const velo_ast_node_t *
list_holding(const velo_ast_node_t *node, const velo_ast_node_t *target)
{
    struct node_find f = {target, NULL};
    (void)velo_ast_visit(node, list_holding_visit, &f);
    return f.found;
}

/* Counts the SAFE mentions of (nm,nl): those standing exactly as the channel
 * argument (items[0]) of a send / recv / close call, and the iterable of a
 * chan-for. Any other position -- an alias initialiser, a struct ctor
 * argument, a spawn argument, a bare read -- is unaccounted, and the census
 * declines: position-whitelisting is immune to the next carrier shape someone
 * invents (the alias/struct-carrier class UAF'd under ASan through the
 * name-only walk TWICE now -- the defects slice and this census's first
 * cut). */
struct chan_safe_walk {
    const char *nm;
    uint32_t nl;
    int count;
};

static velo_ast_visit_t
chan_safe_mentions_visit(const velo_ast_node_t *node, void *ctx)
{
    struct chan_safe_walk *m = ctx;
    const char *nm = m->nm;
    uint32_t nl = m->nl;
    int n = 0;
    /* An ask is a recv here (node_is_chan_recv) and a reply a send: both
     * name the channel as items[0] only. */
    if ((chan_call_named(node, "send", 4) || node_is_chan_recv(node) ||
         node_is_chan_reply(node) || node_is_chan_close(node)) &&
        node->items.count >= 1) {
        const velo_ast_node_t *arg = node->items.items[0];
        if (arg != NULL && arg->kind == VELO_AST_IDENT && arg->text != NULL &&
            arg->text_len == nl && memcmp(arg->text, nm, nl) == 0) {
            n = 1;
        }
    }
    /* The iterable of a chan-for (`for x in ch`) is the loop head's implicit
     * recv(ch): the channel as a bare IDENT in node->b, read and never
     * carried (chan_for_ok refuses a body that rebinds the name; the loop
     * variable only ever receives ELEMENTS). Without this arm the iterable
     * was an unaccounted mention and a natively iterated channel was never
     * recycled. The ordering rules stay
     * chan_close_recyclable's: the loop must precede the close in the
     * close's own statement list. */
    if (node_is_chan_for(node) && node->b != NULL &&
        node->b->kind == VELO_AST_IDENT && node->b->text != NULL &&
        node->b->text_len == nl && memcmp(node->b->text, nm, nl) == 0) {
        n = 1;
    }
    /* a select's `case v = recv(ch):` names the channel as a recv does */
    if (node->kind == VELO_AST_RECV_ARM && node->a != NULL &&
        node->a->kind == VELO_AST_IDENT && node->a->text_len == nl &&
        memcmp(node->a->text, nm, nl) == 0) {
        n = 1;
    }
    m->count += n;
    return VELO_AST_VISIT_DESCEND;
}

static int
chan_safe_mentions(const velo_ast_node_t *node, const char *nm, uint32_t nl)
{
    struct chan_safe_walk m = {nm, nl, 0};
    (void)velo_ast_visit(node, chan_safe_mentions_visit, &m);
    return m.count;
}

static velo_ast_visit_t
stmt_of_call_visit(const velo_ast_node_t *node, void *ctx)
{
    struct node_find *f = ctx;
    if (node->kind == VELO_AST_EXPR_STMT && node->a == f->target) {
        f->found = node;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Finds the EXPR_STMT whose expression is @p call (the close's statement),
 * or NULL when the close is not a direct statement. */
static const velo_ast_node_t *
stmt_of_call(const velo_ast_node_t *node, const velo_ast_node_t *call)
{
    struct node_find f = {call, NULL};
    (void)velo_ast_visit(node, stmt_of_call_visit, &f);
    return f.found;
}

/* Defined with the post-join gate below; the census shares its LET-trap-aware
 * mint matcher. */
static bool stmt_chan_mint_name(const velo_ast_node_t *st, const char **nm,
                                uint32_t *nl);

/* True when the close STATEMENT holding @p call may recycle its cell on the
 * spot. Since the pool joined the program-wide threaded family, velo__chans
 * exists in EVERY task of a chan-using program -- so the reason a PARAM
 * channel must not recycle is OWNERSHIP, not scope: the cell lives in the
 * PARENT's pool, and a child recycling it is a cross-task free (review
 * Blocker; originally it also emitted an undeclared identifier, before the
 * program-wide threading). Rules, all one-sided (a wrong false is a missed
 * reclaim; a wrong true is a UAF):
 *  - the channel is a bare IDENT, MINTED by a Chan() mint statement that is
 *    a direct item of the SAME statement list, before the close (the mint is
 *    a LET whose name lives in ->text — invisible to IDENT counting, the
 *    recorded trap — so it is matched structurally, not counted);
 *  - every mention of the name in the whole task body is a SAFE position
 *    (chan_safe_mentions == total IDENT mentions): the channel argument of a
 *    send/recv/close, or a chan-for's iterable — so no alias, carrier,
 *    spawn, or bare read exists;
 *  - every mention lives in the close's own statement list, and none after
 *    the close (an outer-scope or later mention may execute after the free).
 */
bool
chan_close_recyclable(const cg_t *cg, const velo_ast_node_t *task,
                      const velo_ast_node_t *call)
{
    (void)cg;
    if (task == NULL || task->b == NULL || call == NULL ||
        call->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *st = stmt_of_call(task->b, call);
    if (st == NULL) {
        return false;
    }
    const velo_ast_node_t *ch = call->items.items[0];
    if (ch->kind != VELO_AST_IDENT || ch->text == NULL) {
        return false;
    }
    const char *nm = ch->text;
    uint32_t nl = ch->text_len;
    bool in_spawn = false;
    int total = chan_mentions(task->b, nm, nl, false, &in_spawn);
    if (in_spawn || chan_safe_mentions(task->b, nm, nl) != total) {
        return false;
    }
    const velo_ast_node_t *list = list_holding(task->b, st);
    if (list == NULL) {
        return false;
    }
    int in_list = 0;
    bool minted_before = false;
    bool past_close = false;
    for (size_t i = 0; i < list->items.count; i++) {
        const velo_ast_node_t *item = list->items.items[i];
        const char *mnm = NULL;
        uint32_t mnl = 0;
        if (!past_close && item != st &&
            stmt_chan_mint_name(item, &mnm, &mnl) && mnl == nl &&
            memcmp(mnm, nm, nl) == 0) {
            minted_before = true;
        }
        bool dummy = false;
        int m = chan_mentions(item, nm, nl, false, &dummy);
        in_list += m;
        if (past_close && m > 0) {
            return false; /* a mention after the close reads freed memory */
        }
        if (item == st) {
            past_close = true;
        }
    }
    return minted_before && in_list == total;
}

/* ---- Post-join channel use ------------------------------------------------
 */

/* An owner's drain-join frees + RESETS its channel pool, so a channel minted
 * BEFORE the end of a `with Domain()` block would be freed memory afterwards.
 * A task with such a use keeps its pool to the terminate free instead
 * (chan_pool_frees_at_join). The rule is structural, per the future-recycle
 * lesson (occurrence counts are flow-insensitive): walking each statement list
 * in order, a chan-mint name joins the MINTED set; a Domain `with` (or any
 * statement whose subtree contains one — an `if` arm's join may run) RETIRES
 * every minted name; a later mention of a retired name declines. A re-mint of a
 * retired name un-retires it (a fresh cell in the reset pool — reclaimed by
 * the owner's guarded terminate free). A LOOP whose subtree contains a
 * Domain join declines any mention of a name minted OUTSIDE it: iteration
 * 2 would use a cell iteration 1's join freed. Over-answering is safe: only
 * the outermost join frees, and a pool kept costs memory until the task ends.
 *
 * A handle also reaches a name the mint census never saw: a parameter or
 * `self` a call stored it into, a `for` target, a container a sync callee
 * filled. So BY TYPE as well: after a join, a mention of any name whose type
 * may hold a pool handle (cg_type_may_hold_pool_handle) declines unless the
 * name was bound again since that join (the FRESH set); a join-bearing loop's
 * body and iterable are read as if after a join. A generator frame holds
 * handles no name shows, so a task that calls a generator keeps its pool.
 */
#define CHAN_GATE_MAX 64
typedef struct {
    const char *names[CHAN_GATE_MAX];
    uint32_t lens[CHAN_GATE_MAX];
    size_t count;
    bool overflow;
} chan_name_set_t;

static bool
chan_set_has(const chan_name_set_t *set, const char *nm, uint32_t nl)
{
    for (size_t i = 0; i < set->count; i++) {
        if (set->lens[i] == nl && memcmp(set->names[i], nm, nl) == 0) {
            return true;
        }
    }
    return false;
}

static void
chan_set_add(chan_name_set_t *set, const char *nm, uint32_t nl)
{
    if (chan_set_has(set, nm, nl)) {
        return;
    }
    if (set->count == CHAN_GATE_MAX) {
        set->overflow = true;
        return;
    }
    set->names[set->count] = nm;
    set->lens[set->count] = nl;
    set->count++;
}

static void
chan_set_remove(chan_name_set_t *set, const char *nm, uint32_t nl)
{
    for (size_t i = 0; i < set->count; i++) {
        if (set->lens[i] == nl && memcmp(set->names[i], nm, nl) == 0) {
            set->names[i] = set->names[set->count - 1];
            set->lens[i] = set->lens[set->count - 1];
            set->count--;
            return;
        }
    }
}

typedef struct {
    const chan_name_set_t *set;
} subtree_mentions_set_q_t;

static velo_ast_visit_t
subtree_mentions_set_visit(const velo_ast_node_t *node, void *ctx)
{
    const chan_name_set_t *set = ((subtree_mentions_set_q_t *)ctx)->set;
    if (set->count == 0) {
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind == VELO_AST_IDENT && node->text != NULL &&
        chan_set_has(set, node->text, node->text_len)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_mentions_set(const velo_ast_node_t *node, const chan_name_set_t *set)
{
    subtree_mentions_set_q_t q = {set};
    return velo_ast_visit(node, subtree_mentions_set_visit, &q);
}

static velo_ast_visit_t
subtree_mints_chan_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    return chan_call_named(node, "Chan", 4) ? VELO_AST_VISIT_STOP
                                            : VELO_AST_VISIT_DESCEND;
}

/* True if @p node's subtree contains a `Chan(...)` constructor call anywhere:
 * an expression that builds a channel inline (`Box(Chan(4))`) mints a cell the
 * drain-join frees just as `c = Chan(4)` does. */
static bool
subtree_mints_chan(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, subtree_mints_chan_visit, NULL);
}

/* True if @p node's subtree contains a `with Domain()`. Shared: the owner
 * classification (task_has_domain) needs the same walk. */
static velo_ast_visit_t
subtree_has_domain_with_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_WITH) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
subtree_has_domain_with(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, subtree_has_domain_with_visit, NULL);
}

/* The walk's tag is the number of `with` nodes enclosing the node,
 * itself included. */
static void
subtree_domain_depth_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                          uintptr_t tag, void *ctx)
{
    int *best = ctx;
    uintptr_t d = tag + (node->kind == VELO_AST_WITH ? 1 : 0);
    if ((int)d > *best) {
        *best = (int)d;
    }
    velo_ast_walk_push_children(w, node, d);
}

/* The DEEPEST `with Domain()` nesting in @p node's subtree: 0 for a subtree
 * with none, 1 for one that never nests, N for N lexically inside each other.
 *
 * This is what makes the native backend's job easier than the VM's — the VM
 * cannot know its scope depth (a CALLED helper opening a Domain adds DYNAMIC
 * depth, so it grows an array and caps it), while natively every nesting is
 * LEXICAL: a sync call to an async task becomes an implicit spawn, i.e. a task
 * of its own with its own struct, so a task's Domain depth is exactly what its
 * own body shows. The emitted struct sizes its nursery array from this.
 *
 * Whole-subtree and max-of-children, for the same reason task_has_domain walks
 * the whole subtree: a Domain may sit inside a loop body, a branch or a match
 * arm, and one nested two deep inside an `if` nests just as truly as one nested
 * at the top level. */
int
subtree_domain_depth(const velo_ast_node_t *node)
{
    int best = 0;
    if (node != NULL) {
        (void)velo_ast_walk(node, 0, subtree_domain_depth_step, &best);
    }
    return best;
}

/* The census state of one chan_pool_frees_at_join walk. */
typedef struct {
    const cg_t *cg;
    chan_name_set_t minted;
    chan_name_set_t retired;
    chan_name_set_t fresh; /* names bound since the last join */
    bool post_join;        /* a join may have run before this point */
} chan_join_t;

static velo_ast_visit_t
chan_stale_visit(const velo_ast_node_t *node, void *ctx)
{
    const chan_join_t *j = ctx;
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->a->kind == VELO_AST_IDENT) {
        /* A callee NAME (a task, a builtin, a constructor) is not a value. */
        for (size_t i = 0; i < node->items.count; i++) {
            if (node->items.items[i] != NULL &&
                velo_ast_visit(node->items.items[i], chan_stale_visit, ctx)) {
                return VELO_AST_VISIT_STOP;
            }
        }
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind != VELO_AST_IDENT || node->text == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (chan_set_has(&j->retired, node->text, node->text_len)) {
        return VELO_AST_VISIT_STOP;
    }
    /* An IDENT with no recorded type names no value (a module, a type). */
    if (j->post_join && node->rtype != NULL &&
        !chan_set_has(&j->fresh, node->text, node->text_len) &&
        cg_type_may_hold_pool_handle(j->cg, node->rtype)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does @p st read a name a join may have freed the handles of: a retired mint,
 * or after a join any not-fresh name whose type may hold a pool handle? A plain
 * `x = ...` target is a rebinding, not a read. The whole subtree is read with
 * the state before @p st, so a handle-typed local declared and used inside a
 * nested block after a join over-answers (the pool is kept): the safe side. */
static bool
chan_reads_stale(const chan_join_t *j, const velo_ast_node_t *st)
{
    if (st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
        st->a != NULL && st->a->kind == VELO_AST_IDENT) {
        return st->b != NULL &&
               velo_ast_visit(st->b, chan_stale_visit, (void *)j);
    }
    return velo_ast_visit(st, chan_stale_visit, (void *)j);
}

/* A join may have run: every name bound so far is stale. */
static void
chan_join_mark(chan_join_t *j)
{
    for (size_t k = 0; k < j->minted.count; k++) {
        chan_set_add(&j->retired, j->minted.names[k], j->minted.lens[k]);
    }
    j->minted.count = 0;
    j->fresh.count = 0;
    j->post_join = true;
}

/* A `x = Chan()` / `mut x: ... = Chan()` binding statement's name. NOTE the
 * recorded LET trap: VELO_AST_LET keeps its name in `text`, not in `a` — an
 * `a`-only reading makes every LET mint invisible, and here invisibility is
 * the DANGEROUS direction (an unseen mint is never retired, so its post-join
 * use is wrongly admitted; the future-recycle census could afford it only
 * because there under-counting declines). The mint test goes through
 * `chan_call_named` (not a second hand-rolled `"Chan"` byte comparison, which
 * is what it must not be — it has no `call_is_user_task` guard of
 * its own, so a program with a `task Chan(...)` in scope fed this census a
 * false mint site). */
static bool
stmt_chan_mint_name(const velo_ast_node_t *st, const char **nm, uint32_t *nl)
{
    if ((st->kind != VELO_AST_LET && st->kind != VELO_AST_ASSIGN) ||
        st->b == NULL || !chan_call_named(st->b, "Chan", 4)) {
        return false;
    }
    if (st->kind == VELO_AST_LET && st->text != NULL) {
        *nm = st->text;
        *nl = st->text_len;
        return true;
    }
    if (st->kind == VELO_AST_ASSIGN && st->a != NULL &&
        st->a->kind == VELO_AST_IDENT && st->a->text != NULL) {
        *nm = st->a->text;
        *nl = st->a->text_len;
        return true;
    }
    return false;
}

/* Can a binding of this STATIC type hold a channel pointer at all? A
 * value scalar or a string cannot (no boxing — a velo int is an int),
 * so a binding whose initialiser merely MENTIONS a minted chan is not
 * a carrier when its own type is one of these: `sid: int =
 * _timeout_add(5, (ch, 7))` (GI 7a's registration shape) carries the
 * REGISTRATION ID, not the channel — the blanket mention-walk retired
 * `sid` and refused every later use of it (probe-measured: the whole
 * async main declined with no trace). Reference-shaped types keep the
 * conservative carrier treatment; unknown stays conservative too. */
static bool
ctype_can_carry_chan(cg_ctype_t ct)
{
    switch (ct) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_ENUM:
    case CT_STRING:
        return false;
    default:
        return true;
    }
}

static bool chan_join_walk(chan_join_t *j, const velo_ast_node_t *node);

/* Record @p nm as bound here: a carrier from now on, fresh since the last
 * join. False on overflow (the caller answers conservatively). */
static bool
chan_join_bind(chan_join_t *j, const char *nm, uint32_t nl)
{
    chan_set_remove(&j->retired, nm, nl);
    chan_set_add(&j->minted, nm, nl);
    chan_set_add(&j->fresh, nm, nl);
    return !j->minted.overflow && !j->fresh.overflow;
}

/* A loop whose body holds a join: iteration 2 runs after iteration 1's join,
 * so the body is read as after a join. A `for` iterable is evaluated once,
 * before the first join, so one whose type may hold a pool handle hands
 * iteration 2 a cell iteration 1's join freed: keep the pool. Otherwise the
 * loop variable is fresh each iteration (a generator iterable never reaches
 * here: chan_pool_frees_at_join keeps the pool of a task that calls one).
 * Afterwards a join may have run and nothing is fresh. */
static bool
chan_join_loop(chan_join_t *j, const velo_ast_node_t *st)
{
    if (subtree_mentions_set(st, &j->minted)) {
        /* A join re-runs each iteration; an outside-minted cell is freed
         * by iteration 1's join and read by iteration 2. */
        return false;
    }
    chan_join_mark(j);
    if (st->kind == VELO_AST_FOR) {
        if (st->b == NULL ||
            cg_type_may_hold_pool_handle(j->cg, st->b->rtype) ||
            chan_reads_stale(j, st->b)) {
            return false;
        }
        if (st->text != NULL) {
            chan_set_add(&j->fresh, st->text, st->text_len);
            if (j->fresh.overflow) {
                return false;
            }
        }
    } else if (st->a != NULL && chan_reads_stale(j, st->a)) {
        return false; /* a while condition is read after each join */
    }
    if (!chan_join_walk(j, st)) {
        return false;
    }
    chan_join_mark(j);
    return true;
}

/* chan_join_walk's own work on @p node: its `items`, in order. */
static bool
chan_join_items(chan_join_t *j, const velo_ast_node_t *node)
{
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *st = node->items.items[i];
        if (st == NULL) {
            continue;
        }
        const char *mnm = NULL;
        uint32_t mnl = 0;
        if (stmt_chan_mint_name(st, &mnm, &mnl)) {
            if (!chan_join_bind(j, mnm, mnl)) {
                return false;
            }
            continue;
        }
        if (chan_reads_stale(j, st)) {
            return false;
        }
        /* A deferred body runs at scope exit, after any later join, so it is
         * read as after a join here. */
        if (st->kind == VELO_AST_DEFER && st->b != NULL) {
            chan_join_t late = *j;
            chan_join_mark(&late);
            if (late.retired.overflow || chan_reads_stale(&late, st->b)) {
                return false;
            }
        }
        /* A binding whose initialiser's TYPE can hold a channel may carry one
         * — an alias (`alias = ch`), a struct carrier (`b = Box(ch)`), or
         * whatever a call returned, however deep in the expression — so it
         * joins the minted set. Spawn / await / recv initialisers are NOT
         * carriers: a future or a received element does not hold the channel
         * pointer, and counting them would retire `r = await c`'s uses. A
         * received CHANNEL is the exception: its reference is adopted into
         * this pool, so it is a pool handle like a minted one (a guard over
         * chan_stale_visit's post-join rule, which already finds such a
         * binding read after a join). */
        if ((st->kind == VELO_AST_LET || st->kind == VELO_AST_ASSIGN) &&
            st->b != NULL && st->b->kind != VELO_AST_SPAWN &&
            st->b->kind != VELO_AST_AWAIT &&
            (!node_is_chan_recv(st->b) ||
             chan_payload_is_counted(recv_payload_ctype(st->b))) &&
            ctype_can_carry_chan(ctype_of(st->b))) {
            const char *cnm = NULL;
            uint32_t cnl = 0;
            if (st->kind == VELO_AST_LET && st->text != NULL) {
                cnm = st->text;
                cnl = st->text_len;
            } else {
                /* `s.out = Chan(2)` / `b[i] = c` bind into the root. */
                const velo_ast_node_t *root = st->a;
                while (root != NULL && (root->kind == VELO_AST_ATTR ||
                                        root->kind == VELO_AST_INDEX)) {
                    root = root->a;
                }
                if (root != NULL && root->kind == VELO_AST_IDENT &&
                    root->text != NULL) {
                    cnm = root->text;
                    cnl = root->text_len;
                }
            }
            if (cnm != NULL) {
                chan_set_remove(&j->retired, cnm, cnl);
                chan_set_add(&j->minted, cnm, cnl);
                if (j->minted.overflow) {
                    return false;
                }
            }
        }
        /* A plain rebinding is fresh: what it held before the join is gone. */
        if (st->kind == VELO_AST_LET && st->text != NULL) {
            chan_set_add(&j->fresh, st->text, st->text_len);
        } else if (st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
                   st->a != NULL && st->a->kind == VELO_AST_IDENT &&
                   st->a->text != NULL) {
            chan_set_add(&j->fresh, st->a->text, st->a->text_len);
        }
        if (j->fresh.overflow) {
            return false;
        }
        bool joins = subtree_has_domain_with(st);
        if (joins && (st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR)) {
            if (!chan_join_loop(j, st)) {
                return false;
            }
            continue;
        }
        if (!chan_join_walk(j, st)) {
            return false;
        }
        if (joins) {
            chan_join_mark(j);
            if (j->retired.overflow) {
                return false;
            }
        }
    }
    return true;
}

/* The recursion `items, a, b, c`, with a flat operator chain's spine looped:
 * every spine node's items top-down, the leftmost operand, then each spine
 * node's `b` and `c` bottom-up. */
static bool
chan_join_walk(chan_join_t *j, const velo_ast_node_t *node)
{
    if (node == NULL) {
        return true;
    }
    if (!velo_ast_is_chain(node)) {
        return chan_join_items(j, node) && chan_join_walk(j, node->a) &&
               chan_join_walk(j, node->b) && chan_join_walk(j, node->c);
    }
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(node, &spine, &ns)) {
        return false;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < ns; i++) {
        ok = chan_join_items(j, spine[i]);
    }
    ok = ok && chan_join_walk(j, spine[ns - 1]->a);
    for (size_t i = ns; ok && i-- > 0;) {
        ok = chan_join_walk(j, spine[i]->b) && chan_join_walk(j, spine[i]->c);
    }
    free((void *)spine);
    return ok;
}

typedef struct {
    const cg_t *cg;
    uint16_t mod;
} gen_call_q_t;

static velo_ast_visit_t
gen_call_visit(const velo_ast_node_t *node, void *ctx)
{
    const gen_call_q_t *q = ctx;
    if (node->kind == VELO_AST_CALL) {
        const velo_ast_node_t *d =
            callee_async_target_decl(q->cg, q->mod, node);
        if (d != NULL && d->is_generator) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
chan_pool_frees_at_join(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *task)
{
    if (task->b == NULL) {
        return true;
    }
    /* A frame-borrowing callee mints into this pool through a struct this
     * walk cannot see as a carrier (task_borrows_caller_frame): keep the
     * pool until terminate. */
    if (node_calls_frame_borrower(cg, mod, task->b)) {
        return false;
    }
    /* A generator's frame may hold a handle it minted into this pool. */
    gen_call_q_t gq = {cg, mod};
    if (velo_ast_visit(task->b, gen_call_visit, &gq)) {
        return false;
    }
    chan_join_t j = {.cg = cg};
    return chan_join_walk(&j, task->b);
}

bool
native_spawn_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *spawn)
{
    const velo_ast_node_t *child = spawn_target_decl(cg, mod, spawn);
    if (child == NULL) {
        return false;
    }
    if (velo_lang_meta_is_coroutine_extern(child)) {
        return native_coroutine_spawn_ok(cg, mod, spawn, child);
    }
    if (!task_is_native(cg, child)) {
        return CG_DECLINE(child, "spawn target does not lower");
    }
    /* A FALLIBLE child's RESULT crosses the boundary as a by-value union whose
     * error half (and a str, or a boundary-copyable struct, ok half) is
     * deep-copied into the child's region. The crossing
     * emitter names that union through eu_cname_buf, whose ok-half whitelist
     * is int/float/bool/str/struct — and when it cannot name one it
     * `cg_fail`s, which is an emitter ERROR (the whole program stops) rather
     * than the DECLINE that would box the task. So the SPAWN SITE has to refuse
     * first, exactly as the AWAIT site already does (the eu arm of
     * await_bind_crosses_ok) and through the same predicate.
     *
     * A `-> <struct> ! E` child crosses when eu_cname_buf's struct arm finds
     * the struct boundary-copyable (ct_token_buf ->
     * struct_decl_crosses_boundary_ok — the SAME predicate a plain (non-
     * fallible) struct spawn result is checked against) and declines
     * otherwise (a non-copyable field, or a GENERIC instantiation — no
     * bounded suffix machinery for one yet). A
     * spawned fallible GENERATOR's `List[T] ! E` result is also a native
     * ctype; a spawned generator's result is the whole
     * collected list, which is why the shape is ordinary rather than
     * exotic. */
    const struct velo_lang_type *crt = task_ret_type(child);
    if (crt != NULL && ctype_of_type(crt) == CT_ERRUNION) {
        char eun[CG_CNAME_BUF_MAX];
        if (!eu_cname_buf_moved(cg, crt, eun, sizeof eun)) {
            return CG_DECLINE(child,
                              "a spawned fallible child's union ok half does "
                              "not cross the task boundary");
        }
    }
    /* The optional `priority <expr>` band. The emitter lowers it like any
     * expression, so the gate has to admit it like any expression — without
     * this the refusal came from the emitter's catch-all, which prints no
     * `decline:` line at all and leaves --why-not-native with nothing to say.
     */
    if (spawn->b != NULL && !native_expr_ok(cg, mod, spawn->b)) {
        return CG_DECLINE(spawn,
                          "a spawn's priority expression does not lower");
    }
    const velo_ast_node_t *call = spawn->a;
    /* Bound through velo_ast_bind_call — the SAME resolver check_call itself
     * uses to accept this program (typecheck_expr.c's VELO_AST_SPAWN arm runs
     * check_call on every spawn's call, fallible or not): a
     * KEYWORD argument (in any order) and an OMITTED TRAILING DEFAULT are
     * both resolved to the parameter they fill, exactly as a plain call's
     * are. `res.fixed[i]` is either the caller's own expression or, for an
     * omitted default, the literal `param->b` node velo_ast_bind_call
     * assigns there (no copy) — the same pointer-identity `bound_arg_mod`
     * reads to pick which MODULE a default resolves its names in (reader 7,
     * codegen_types_internal.h's doc on that function).
     *
     * A bind failure here is unreachable on a checked program (the checker
     * already proved this call binds); guarded anyway, the same posture
     * codegen.c's own call-arg loop takes for the identical reason. */
    velo_bind_result_t bres;
    char binderr[128];
    const velo_ast_node_t *bind_at = call;
    if (velo_ast_bind_call(call, child, 0, VELO_AST_BIND_MAX, &bres, binderr,
                           sizeof binderr, &bind_at) < 0) {
        /* Checker twin: the spawn call's bind (typecheck_expr.c:1246,
         * velo_ast_bind_call) is a checker error first. */
        return CG_CHECKER_BELT(bind_at, "a spawn call does not bind to the "
                                        "child's parameters (checker: call "
                                        "binding)");
    }
    if (bres.vararg_param != NULL || bres.kwargs_param != NULL) {
        return CG_DECLINE(child, "a spawn target with '*args'/'**kwargs' does "
                                 "not lower natively");
    }
    for (size_t i = 0; i < (size_t)bres.nfixed; i++) {
        const velo_ast_node_t *cprm = child->items.items[i];
        const velo_ast_node_t *arg = bres.fixed[i];
        if (arg == NULL) {
            /* An Out[T] param: a spawn callee is never `@extern`, and the
             * checker refuses Out[T] anywhere else (typecheck_annot.c:1231,
             * "'Out[T]' is only valid as an '@extern' parameter type"). */
            return CG_CHECKER_BELT(cprm, "a spawn parameter bound to no "
                                         "argument (an Out[T] param on a "
                                         "non-extern callee; checker: Out[T] "
                                         "placement)");
        }
        /* An omitted DEFAULT resolves in the CHILD's own module. */
        uint16_t amod = bound_arg_mod(cprm, arg, child, mod);
        cg_ctype_t at = ctype_of(arg);
        /* A SUM (CT_SUM) or PROTOCOL (CT_PROTOCOL) parameter: the arg — a
         * sum/protocol value, or a concrete struct widened to it — is a
         * {tag, obj} velo_cgproto whose obj is in the PARENT arena; the owner
         * snapshots it via velo_cgproto_copy (tag-dispatch to the obj struct's
         * velo_cguser_<S>___I___copy) into a region at the spawn call, which
         * the child adopts. Admit iff every obj struct that could sit behind it
         * is boundary-copyable (a sum's variants; a protocol's satisfying
         * structs) — else the deep-copy could dangle a handle / a
         * by-ref-of-by-ref field. Checked on the PARAM, because a struct arg
         * passed to a sum/protocol param stays CT_STRUCT at the arg node —
         * the crossing-table cell (codegen_cross.c's cross_spawn_arg)
         * is classified from cprm->a->rtype for exactly this reason. */
        cg_ctype_t pt = param_ctype(cg, cprm);
        if (pt == CT_SUM || pt == CT_PROTOCOL) {
            cg_cross_ctx_t pctx = {.ct = pt, .t = cprm->a->rtype};
            cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_SPAWN_ARG,
                                           CG_CROSS_SUM_PROTOCOL, &pctx);
            if (cr.mode == CG_CROSS_MODE_DECLINE ||
                !native_expr_ok(cg, amod, arg)) {
                return CG_DECLINE(
                    arg,
                    cr.reason != NULL
                        ? cr.reason
                        : "a spawn argument's sum/protocol type does not "
                          "cross the task boundary (an obj struct behind it "
                          "is not boundary-copyable)");
            }
            continue;
        }
        /* A scalar, string, channel, boundary-copyable List/Set/Dict, or a
         * boundary-copyable struct argument, bound into the child's persisted
         * param field. A string/channel is owned by the parent (arena / channel
         * pool), which outlives the joined child, so the borrow is safe — a
         * channel is *meant* to cross the boundary. A List / Set / Dict /
         * struct is deep-copied into a region at the spawn call, which the
         * child adopts (a SNAPSHOT: a child mutation stays private AND a later
         * parent mutation cannot reach the child; the boundary predicates admit
         * only shapes the velo_cg*_dup deep copy can clone with no pointer left
         * dangling). A Socket/File handle is MOVED: the checker
         * (typecheck_expr.c's mark_moved_spawn_args) has already proved this
         * program never reads the arg's binding again, so the emitter
         * (emit_native_spawn_arg) transfers the handle's own pool-array slot
         * from the parent's embedded pool to the child's rather than sharing
         * the raw pointer under two independent teardowns — the double-
         * close/double-free that sharing would cause.
         *
         * This whole disjunction is the E1 column of the crossing table
         * (codegen_cross.c's cross_spawn_arg) — one admission call per
         * argument. */
        /* A `T | None` parameter takes a T or a None argument, and a struct
         * one (`P | None` is `P`) a None, so the crossing is the
         * PARAMETER's (an optional crosses as its payload does). */
        const struct velo_lang_type *atype = arg->rtype;
        if (pt == CT_OPTIONAL || node_is_nullable(cprm->a) ||
            (pt == CT_STRUCT && arg->kind == VELO_AST_NONE)) {
            at = pt;
            atype = cprm->a->rtype;
        }
        cg_cross_ctx_t actx = {.ct = at, .t = atype};
        cg_cross_class_t acls = cg_cross_classify(at, atype);
        cg_crossing_t cr =
            cg_crossing(cg, VELO_LANG_CROSS_SPAWN_ARG, acls, &actx);
        if (cr.mode == CG_CROSS_MODE_DECLINE &&
            cg_type_holds_handle(cg, atype, /*behind_protocol=*/false)) {
            /* Checker twin (tc_type_cross_refused on E1):
             * a copied argument holding a File / Socket outside any protocol
             * is a compile error at the spawn. A handle behind a PROTOCOL is
             * the VM's run-time refusal and is not asked here. */
            return CG_CHECKER_BELT(arg, "a spawn argument holds a File or "
                                        "Socket (checker: the spawn "
                                        "argument's E1 member REFUSE)");
        }
        if (cr.mode == CG_CROSS_MODE_DECLINE ||
            !native_expr_ok(cg, amod, arg)) {
            /* XG3 (the decline-funnel split): this refusal was a bare
             * false — a nested-container or closure spawn arg was
             * indistinguishable from every other Domain refusal in a
             * --why-not-native trace (the census's crossing rows). One
             * message for the whole disjunction, on the ARGUMENT node so
             * the line is the arg's: the type either has no crossing form
             * at all (closure/value-task, a handle) or its SHAPE is not
             * boundary-copyable (a nested container, an uncopyable
             * struct) — unless the cell named a more specific reason (the
             * dict-of-sum/protocol cell), which wins instead. */
            return CG_DECLINE(
                arg, cr.reason != NULL
                         ? cr.reason
                         : "this spawn argument does not cross the task "
                           "boundary natively (no crossing form for its "
                           "type, or its shape is not boundary-copyable)");
        }
    }
    return true;
}

/* True if @p node's subtree contains a `return`. */
static velo_ast_visit_t
node_has_return_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_RETURN) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_return(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_return_visit, NULL);
}

/* @ref stmt_has_joining_escape (codegen_gate_internal.h). */
typedef struct {
    const cg_t *cg;
} stmt_has_joining_escape_q_t;

static velo_ast_visit_t
stmt_has_joining_escape_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((stmt_has_joining_escape_q_t *)ctx)->cg;
    if (node->kind == VELO_AST_RETURN || node->kind == VELO_AST_FAIL ||
        node->kind == VELO_AST_TRYPROP) {
        /* No plan entry: the plan cannot vouch the escape stays in the
         * Domain, so it counts as leaving (the conservative answer). */
        const velo_lang_exit_t *x = cg_gate_plan_exit(cg, node);
        if (x == NULL || cg_exit_owes_join(cg, x)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
stmt_has_joining_escape(const cg_t *cg, const velo_ast_node_t *node)
{
    stmt_has_joining_escape_q_t q = {cg};
    return velo_ast_visit(node, stmt_has_joining_escape_visit, &q);
}

/* @p in_domain: whether the select stands inside a `with Domain()` body.
 * A FUTURELESS select may stand outside one too, and its arm
 * bodies are then judged by the no-nursery walker (async_branch_ok) — the
 * same pair an `if` branch or a park loop body picks between — because a
 * Domain body's admissions (a spawn, a sync-call-to-async root riding the
 * block's nursery) mean nothing where there is no nursery. */
static bool
native_arm_body_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *body,
                   bool in_domain)
{
    if (!in_domain) {
        return async_branch_ok(cg, mod, body);
    }
    /* THE ARM UNIFICATION: arm and timeout bodies lower through
     * emit_async_branch (lower_native_select threads it with the enclosing
     * lctx), so parks and fail/`!` escapes in an arm are walker-reachable — the
     * arm's admissibility IS the Domain branch's (domain_branch_ok: the same
     * leaf set, reporting its own refusal statement-and-line).
     *
     * `return` is admitted by both backends: the walker's return arm emits the
     * result store, the Domain joins and the goto to terminate exactly as it
     * does for an if-branch return, and the VM's RETURN lowering runs the same
     * escape-join machinery. */
    return domain_branch_ok(cg, mod, body);
}

/* True if `select:` over spawned futures lowers natively: each arm is a
 * `case name = await <future-ident>:` (a native-int result, native body), a
 * single `case readable(<Socket/TlsConn local>):` (native body), a single
 * `case name = recv(<channel local>):` (not beside a readable arm)
 * or a single `timeout <int-dur>:` (native body). Arm bodies are full Domain
 * branches (parks and escapes lower through the walker since the arm
 * unification + the return joint lift). */
bool
native_select_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *sel,
                 bool in_domain)
{
    int cases = 0;
    int timeouts = 0;
    int readables = 0;
    int recvs = 0;
    for (size_t i = 0; i < sel->items.count; i++) {
        const velo_ast_node_t *arm = sel->items.items[i];
        if (arm->kind == VELO_AST_CASE) {
            /* THE ARM BODY FIRST AND SEPARATELY — folded into the naming
             * disjunction, an arm-body refusal printed "must name a future"
             * right under the real reason, and a wrong decline name is
             * worse than none (the --why-not-native rule). arm_body_ok
             * reports its own refusal. */
            if (!native_arm_body_ok(cg, mod, arm->b, in_domain)) {
                return false;
            }
            /* The checker refuses a non-name case operand (DEC-546-1:
             * `select_operand_is_name`, typecheck_stmt_flow.c) -- the VM would
             * re-evaluate it on every wake. A belt, not a capability. */
            if (arm->a == NULL || arm->a->kind != VELO_AST_IDENT) {
                return CG_CHECKER_BELT(arm, "a `select` case must name a "
                                            "future");
            }
            /* The capture is typed by the future's element (native_local_type's
             * select_capture_ctype) and read with a size-generic
             * velo_future_get, so the case future's RESULT may be any SCALAR
             * (int/float/bool), an enum, a str, or a boundary-copyable SUM or
             * PROTOCOL — for the by-reference ones (str / sum / protocol) the
             * child's fulfill deep-copied into a region it owns (adopted by the
             * owner on the select), exactly as an await result does (a cgproto
             * via velo_cgproto_copy, read back as a 16-byte {tag,obj}). A
             * List/Set/Dict/struct future still
             * declines: its capture would need the container/struct C type +
             * the same by-ref plumbing, a wider step. (Before this was CHECKED,
             * a `case n = await <List[int] future>` was accepted and
             * mis-lowered — n used as a list is uncompilable C.) */
            const struct velo_lang_type *ft = tsubst_resolve(arm->a->rtype);
            if (ft == NULL || ft->kind != VELO_LT_FUTURE) {
                /* Checker twin: typecheck_stmt.c:3193 ("a select case
                 * requires a future with a statically known result"). */
                return CG_CHECKER_BELT(arm, "a `select` case must await a "
                                            "future (checker: select case "
                                            "operand type)");
            }
            /* the capture boundary is now the select-capture
             * column of the crossing table (codegen_cross.c's cross_select_
             * capture) — deliberately NARROWER than E5 (no struct, no
             * container; see that function's own doc), decline text
             * unchanged. */
            cg_ctype_t et = ctype_of_type(ft->elem);
            cg_cross_ctx_t ectx = {.ct = et, .t = ft->elem};
            cg_cross_class_t ecls = cg_cross_classify(et, ft->elem);
            /* A `None` child has nothing to cross: the `! TaskFault` view
             * of it reads only the fault half. */
            const bool none_view =
                case_is_fault_view(arm) &&
                fault_view_ok_is_unit(arm, select_case_bound_type(arm));
            cg_crossing_t cr =
                cg_crossing(cg, VELO_LANG_CROSS_SELECT_CAPTURE, ecls, &ectx);
            if (cr.refused) {
                /* Checker twin: typecheck_stmt.c's select CASE arm
                 * (tc_type_cross_refused on E6). */
                return CG_CHECKER_BELT(arm, "this `select` case's future "
                                            "element type does not cross the "
                                            "capture boundary (checker: the "
                                            "E6 REFUSE cell)");
            }
            if (!none_view && cr.mode == CG_CROSS_MODE_DECLINE) {
                return CG_DECLINE(arm, cr.reason);
            }
            if (case_is_fault_view(arm) && !none_view &&
                protocol_decl_of_type(ft->elem) != NULL &&
                program_has_refusal_capable(cg)) {
                return CG_DECLINE(arm, "a `case r = await h ! TaskFault` "
                                       "view of a protocol result the "
                                       "child's copy may refuse");
            }
            /* `case r = await h ! TaskFault:`: the child's element crossed
             * above; the capture is the widened union, whose C name the
             * fault arm needs (emit_await_fault_view_read). */
            char eun[CG_CNAME_BUF_MAX];
            if (case_is_fault_view(arm) &&
                (arm->c->named_decl == NULL ||
                 !eu_cname_buf_sync_moved(cg, select_case_bound_type(arm), eun,
                                          sizeof eun))) {
                return CG_DECLINE(arm, "this `case r = await h ! TaskFault` "
                                       "union does not cross the task "
                                       "boundary");
            }
            cases++;
        } else if (arm->kind == VELO_AST_TIMEOUT) {
            if (!native_arm_body_ok(cg, mod, arm->b, in_domain)) {
                return false; /* reports its own refusal — see the case arm */
            }
            if (arm->a == NULL || ctype_of(arm->a) != CT_INT) {
                /* Checker twin: typecheck_stmt.c:3243 ("timeout requires a
                 * duration"). */
                return CG_CHECKER_BELT(arm, "a `select` timeout is not an int "
                                            "duration (checker: select "
                                            "timeout type)");
            }
            if (!native_expr_ok(cg, mod, arm->a)) {
                return CG_DECLINE(arm, "a `select` timeout needs a native int "
                                       "duration");
            }
            timeouts++;
        } else if (arm->kind == VELO_AST_READABLE) {
            /* The handle is a plain NAME (the checker's rule), so
             * the emitted poll re-reads the persisted local on every wake —
             * never re-evaluates an expression — exactly as the VM re-loads
             * it; the checker's flag (1 = TlsConn) picks the readiness test,
             * and the C type is checked against it so a drifted flag
             * declines instead of handing a Socket to the TLS shim. */
            if (!native_arm_body_ok(cg, mod, arm->b, in_domain)) {
                return false; /* reports its own refusal — see the case arm */
            }
            cg_ctype_t hct = arm->a != NULL ? ctype_of(arm->a) : CT_OTHER;
            if (arm->a == NULL || arm->a->kind != VELO_AST_IDENT ||
                (arm->flag ? hct != CT_STRUCT : hct != CT_SOCKET)) {
                /* Checker twin: typecheck_stmt.c:3226 / :3231 (a Socket or
                 * TlsConn variable name), which also stamps the flag. */
                return CG_CHECKER_BELT(arm, "a `select` readable arm needs a "
                                            "Socket or TlsConn local "
                                            "(checker: select readable "
                                            "operand)");
            }
            readables++;
        } else if (arm->kind == VELO_AST_RECV_ARM) {
            /* `case v = recv(ch):` -- the channel a plain NAME the poll
             * re-reads on every wake, as the VM re-loads it; the element
             * a recv's (chan_elem_delivered_ok). */
            if (!native_arm_body_ok(cg, mod, arm->b, in_domain)) {
                return false; /* reports its own refusal — see the case arm */
            }
            const struct velo_lang_type *et = select_case_bound_type(arm);
            if (arm->a == NULL || arm->a->kind != VELO_AST_IDENT ||
                ctype_of(arm->a) != CT_CHAN || node_chan_is_request(arm->a) ||
                et == NULL || chan_payload_is_counted(ctype_of_type(et))) {
                /* Checker twin: typecheck_stmt.c's select RECV_ARM (a
                 * channel name, not a request channel, no Chan[Chan]). */
                return CG_CHECKER_BELT(arm, "a `select` recv arm needs a "
                                            "plain channel name (checker: "
                                            "select recv operand)");
            }
            if (!native_expr_ok(cg, mod, arm->a) ||
                !chan_elem_delivered_ok(cg, et)) {
                return CG_DECLINE(arm, "a `select` recv arm whose element "
                                       "type does not cross the channel "
                                       "natively");
            }
            recvs++;
        } else {
            return CG_DECLINE(arm, "only `case`, `recv`, `readable` and "
                                   "`timeout` arms lower in a `select`");
        }
    }
    /* DEFENSIVE, not diagnostic — the parser rejects every one of these shapes
     * first ("a select may have at most one timeout arm" / "... readable
     * arm", and a select with no case), so no program reaches this refusal
     * and a message here would never print. Left unannotated deliberately
     * rather than by omission. */
    return cases + readables + recvs >= 1 && timeouts <= 1 && readables <= 1 &&
           recvs <= 1 && !(recvs > 0 && readables > 0);
}

/* True if @p sel is a `select` that waits on NO future — only a `readable`
 * or `recv` arm (and maybe a `timeout`). Such a select needs no Domain (it
 * parks on the socket or the channel and its own deadline alone), so the
 * non-Domain async walker (async_branch_ok) admits it through native_select_ok,
 * while a select with a future arm keeps that walker's old refusal (a future
 * exists only inside a Domain). Read by async_branch_ok's CG_STMT_SELECT arm.
 */
bool
select_is_futureless(const velo_ast_node_t *sel)
{
    if (sel == NULL || sel->kind != VELO_AST_SELECT) {
        return false; /* not a select at all (see the async_branch_ok arm) */
    }
    for (size_t i = 0; i < sel->items.count; i++) {
        if (sel->items.items[i]->kind == VELO_AST_CASE) {
            return false;
        }
    }
    return true;
}
