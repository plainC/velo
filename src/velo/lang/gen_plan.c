/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The shared generator plan. Design: docs/generators-
 * design.md §4.1; the contract and the readers are gen_plan.h's.
 *
 * HOW IT IS BUILT. Three inputs, no lexical walker of its own:
 *   1. velo_lang_plan_walk (plan_walk.h) reports every YIELD with the chain
 *      armed there and the enclosing loops, and every loop it enters -- the
 *      resume points in walk order, the defers an abandonment owes, the
 *      loops a point sits in, the candidate instance sites;
 *   2. the EXIT PLAN of the same body: its loop table (which loops are lazy
 *      pulls, which rewind) and, per escape, the defers the edge runs;
 *   3. a BACKWARD LIVENESS over the checked body (gp_stmt / gp_block): not
 *      a walk restating the plans' chain, scopes or loop targets -- every
 *      edge's defers and target come from the exit plan -- but the dataflow
 *      those cannot express: which locals an edge from a resume point may
 *      still read. A local read is an IDENT the checker stamped as a value
 *      read of a local (an `rtype` and no `resolved_decl`, capture_plan.h's
 *      rule); a write is a `let` with an initialiser, a plain `x = ...`, a
 *      `for` variable or a `match` capture. Loops are iterated to a fixpoint.
 *      Every rule errs LARGE: an unknown statement kind with a body makes
 *      everything live, a comprehension variable is never a kill, a defer
 *      body's every read counts. An under-approximation is a wrong value
 *      after a resume once S2 persists only the set, so the cross-check
 *      (gen_plan_xcheck.c) compares it against the VM bytecode's own
 *      liveness at every GEN_YIELD. */

#include "velo/lang/gen_plan.h"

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
#include "velo/lang/exit_plan.h"
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/plan_walk.h"
#include "velo/lang/token.h"
#include "velo/lang/waits.h" /* the RESUME STATES row's park census */

/* ------------------------------------------------------------ the ids --- */

static const char *const g_storage_ids[VELO_LANG_GEN_STORAGE_COUNT] = {
    [VELO_LANG_GEN_STORAGE_HEAP] = "heap",
    [VELO_LANG_GEN_STORAGE_STACK] = "stack",
    [VELO_LANG_GEN_STORAGE_ARENA] = "arena",
    [VELO_LANG_GEN_STORAGE_ASYNC_FRAME] = "async-frame",
};

static const char *const g_live_ids[VELO_LANG_GEN_LIVE_KIND_COUNT] = {
    [VELO_LANG_GEN_LIVE_LOCAL] = "local",
    [VELO_LANG_GEN_LIVE_CURSOR] = "cursor",
    [VELO_LANG_GEN_LIVE_HANDLE] = "handle",
    [VELO_LANG_GEN_LIVE_GEN_SLOT] = "gen-slot",
    [VELO_LANG_GEN_LIVE_SCOPE_MARK] = "scope-mark",
};

const char *
velo_lang_gen_storage_id(velo_lang_gen_storage_t s)
{
    return (unsigned)s < VELO_LANG_GEN_STORAGE_COUNT ? g_storage_ids[s] : "?";
}

const char *
velo_lang_gen_live_kind_id(velo_lang_gen_live_kind_t k)
{
    return (unsigned)k < VELO_LANG_GEN_LIVE_KIND_COUNT ? g_live_ids[k] : "?";
}

static const char *const g_state_ids[VELO_LANG_GEN_STATE_KIND_COUNT] = {
    [VELO_LANG_GEN_STATE_PARK] = "park",
    [VELO_LANG_GEN_STATE_COOP] = "coop",
    [VELO_LANG_GEN_STATE_LABEL] = "label",
};

/** The stable id of @p k (`park`, `coop`, `label`); never NULL. */
static const char *
velo_lang_gen_state_kind_id(velo_lang_gen_state_kind_t k)
{
    return (unsigned)k < VELO_LANG_GEN_STATE_KIND_COUNT ? g_state_ids[k] : "?";
}

static const char *const g_close_ids[VELO_LANG_GEN_CLOSE_KIND_COUNT] = {
    [VELO_LANG_GEN_CLOSE_INNER] = "inner",
    [VELO_LANG_GEN_CLOSE_DEFER] = "defer",
    [VELO_LANG_GEN_CLOSE_ERRDEFER] = "errdefer",
};

/** The stable id of @p k (`inner`, `defer`, `errdefer`); never NULL. */
static const char *
velo_lang_gen_close_kind_id(velo_lang_gen_close_kind_t k)
{
    return (unsigned)k < VELO_LANG_GEN_CLOSE_KIND_COUNT ? g_close_ids[k] : "?";
}

/* ------------------------------------------------- the abandonment rule --- */

/* THE ABANDONMENT RULE as REACHABILITY: a generator owes a close when some
 * generator reachable from it through delegation edges -- a yield inside a
 * lazy `for` pulling that generator -- arms a defer or errdefer at one of
 * its yields. A worklist over a visited set: each generator is walked at
 * most once per query, so the query is linear in the delegation graph
 * (a recursive generator or a delegation DAG adds nothing), with no depth
 * cap and so no conservative answer (the soundness review's S1/S2: a path
 * cut with a cap disagreed with itself past 64 levels and was exponential
 * over a DAG). */
static bool gp_grow(void **arr, size_t *cap, size_t need, size_t elem);

typedef struct {
    const velo_ast_node_t **seen; /* every generator queued so far */
    size_t nseen;
    size_t cap;
    bool owes;
    bool oom;
} gp_owes_t;

static bool
gp_owes_eligible(const velo_ast_node_t *decl)
{
    return decl != NULL && decl->kind == VELO_AST_TASK_DECL &&
           decl->b != NULL && decl->is_generator && decl->rtype != NULL;
}

/* Queue @p decl unless it was queued before. */
static void
gp_owes_push(gp_owes_t *o, const velo_ast_node_t *decl)
{
    if (!gp_owes_eligible(decl) || o->oom) {
        return;
    }
    for (size_t i = 0; i < o->nseen; i++) {
        if (o->seen[i] == decl) {
            return;
        }
    }
    if (!gp_grow((void **)&o->seen, &o->cap, o->nseen + 1, sizeof *o->seen)) {
        o->oom = true;
        return;
    }
    o->seen[o->nseen++] = decl;
}

/* A yield of a queued generator: a defer / errdefer armed here is owed;
 * each enclosing lazy loop's generator is queued. */
static void
gp_owes_on_yield(void *ctx, const velo_lang_plan_escape_t *esc)
{
    gp_owes_t *o = (gp_owes_t *)ctx;
    if (o->owes) {
        return;
    }
    for (int32_t at = esc->head; at >= 0; at = esc->obs[at].prev) {
        if (esc->obs[at].kind == VELO_LANG_CANCEL_OB_DEFER ||
            esc->obs[at].kind == VELO_LANG_CANCEL_OB_ERRDEFER) {
            o->owes = true;
            return;
        }
    }
    for (uint32_t l = 0; l < esc->nloops; l++) {
        gp_owes_push(o, velo_lang_for_lazy_pull_lowered(esc->loops[l].node));
    }
}

bool
velo_lang_gen_owes_close(const velo_ast_node_t *decl)
{
    gp_owes_t o = {0};
    gp_owes_push(&o, decl);
    for (size_t i = 0; i < o.nseen && !o.owes && !o.oom; i++) {
        if (velo_lang_plan_walk(o.seen[i], NULL, NULL, NULL, NULL,
                                gp_owes_on_yield, &o) != VELO_SUCCESS) {
            o.oom = true;
        }
    }
    free((void *)o.seen);
    /* Out of memory: conservatively owed (a close that runs nothing is
     * harmless); the caller's own allocations fail loudly first. */
    return o.owes || o.oom;
}

/* ------------------------------------------------------- the NAME row --- */

/* Append [s, s+len) to out at *at, reading a module joint as `.` and a
 * clone's `___G___` joints as `[` then `,`; true when a clone bracket was
 * opened (the caller closes it). */
static bool
decl_name_append(char *out, size_t cap, size_t *at, const char *s, size_t len)
{
    static const char mod_joint[] = VELO_MANGLE_SEP "M" VELO_MANGLE_SEP;
    static const char gen_joint[] = VELO_MANGLE_SEP "G" VELO_MANGLE_SEP;
    const size_t jl = sizeof mod_joint - 1;
    bool open = false;
    for (size_t i = 0; i < len && *at + 1 < cap;) {
        if (i + jl <= len && memcmp(s + i, mod_joint, jl) == 0) {
            out[(*at)++] = '.';
            i += jl;
        } else if (i + jl <= len && memcmp(s + i, gen_joint, jl) == 0) {
            if (open) {
                out[(*at)++] = ',';
            } else {
                out[(*at)++] = '[';
                open = true;
            }
            i += jl;
        } else {
            out[(*at)++] = s[i++];
        }
    }
    return open;
}

/* Append @p d's name: a monomorphized clone as its module-qualified base and
 * the bracketed arguments of its source spelling (`m.pick[Box[int]]`), since a
 * nested argument's own joints would read as extra arguments; any other
 * declaration through decl_name_append. */
static void
decl_name_put(char *out, size_t cap, size_t *at, const velo_ast_node_t *d)
{
    static const char gen_joint[] = VELO_MANGLE_SEP "G" VELO_MANGLE_SEP;
    const size_t jl = sizeof gen_joint - 1;
    const char *args = d->mono_clone && d->src_name != NULL
                           ? memchr(d->src_name, '[', d->src_name_len)
                           : NULL;
    if (args != NULL) {
        size_t base = 0;
        while (base + jl <= d->text_len &&
               memcmp(d->text + base, gen_joint, jl) != 0) {
            base++;
        }
        if (base + jl > d->text_len) {
            base = d->text_len;
        }
        (void)decl_name_append(out, cap, at, d->text, base);
        const char *end = d->src_name + d->src_name_len;
        while (args < end && *at + 1 < cap) {
            out[(*at)++] = *args++;
        }
        return;
    }
    if (decl_name_append(out, cap, at, d->text, d->text_len) && *at + 1 < cap) {
        out[(*at)++] = ']';
    }
}

void
velo_lang_gen_plan_decl_name(const velo_ast_node_t *prog,
                             const velo_ast_node_t *decl, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    size_t at = 0;
    out[0] = '\0';
    if (decl == NULL) {
        return;
    }
    const velo_ast_node_t *owner = NULL;
    for (size_t i = 0; prog != NULL && owner == NULL && i < prog->items.count;
         i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || d->b == NULL) {
            continue;
        }
        for (size_t m = 0; m < d->b->items.count; m++) {
            if (d->b->items.items[m] == decl) {
                owner = d;
                break;
            }
        }
    }
    if (owner != NULL) {
        decl_name_put(out, cap, &at, owner);
        if (at + 1 < cap) {
            out[at++] = '.';
        }
    }
    decl_name_put(out, cap, &at, decl);
    out[at] = '\0';
}

/* ------------------------------------------------------- the builder --- */

/* One local of the body: a param or a bound name. */
typedef struct {
    const char *text;
    uint32_t len;
} gp_name_t;

/* An enclosing loop of the liveness pass: where its `break` and `continue`
 * land (the live-in of the loop's exit and of its head). */
typedef struct {
    const velo_ast_node_t *loop;
    const uint64_t *brk;
    const uint64_t *cont;
    const uint64_t *reread; /* what a `for` head re-reads (empty for a
                             * `while` or a lazy `for`) */
} gp_frame_t;

/* A resume point while it is being built: the plan entry's fields plus the
 * walk's chain (copied out: its storage is the walk's) and the liveness. */
typedef struct {
    const velo_ast_node_t *node;
    uint32_t loops_first;
    uint32_t nloops;
    uint32_t armed_first; /* into gp_t.armed: the defers armed here */
    uint32_t narmed;      /* (LIFO: the order an abandonment runs them) */
    uint64_t *live;       /* the liveness's out-set at the point */
} gp_point_t;

typedef struct {
    const velo_ast_node_t *program;
    velo_lang_gen_plan_t *plan;
    velo_lang_exit_plan_t *xp;
    /* The walk's yields and entered loops. */
    gp_point_t *pts;
    size_t npts;
    size_t pts_cap;
    size_t loops_cap;
    const velo_ast_node_t **armed;
    bool *armed_err; /* parallel to armed: an errdefer */
    size_t narmed;
    size_t armed_cap;
    size_t armed_err_cap;
    size_t close_cap;
    const velo_ast_node_t **entered;
    size_t nentered;
    size_t entered_cap;
    size_t sites_cap;
    size_t states_cap;
    size_t live_cap;
    /* The liveness's universe (one bit per local) and state. */
    gp_name_t *names;
    size_t nnames;
    size_t names_cap;
    size_t nwords;
    gp_frame_t *frames;
    size_t nframes;
    size_t frames_cap;
    /* The names bound inside the expression being read (a comprehension's
     * variable, a lambda's parameters): not reads of the body's locals. */
    gp_name_t *bound;
    size_t nbound;
    size_t bound_cap;
    /* velo_lang_gen_plan_create_filtered's read filter (NULL: every local
     * read counts) and its context. */
    velo_lang_gen_read_filter_t filter;
    void *fctx;
    bool oom;
} gp_t;

static bool
gp_grow(void **arr, size_t *cap, size_t need, size_t elem)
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

/* ---- the walk's reports ---- */

static void
gp_on_loop(void *ctx, const velo_ast_node_t *loop, uint32_t level)
{
    (void)level;
    gp_t *g = (gp_t *)ctx;
    if (g->oom || !gp_grow((void **)&g->entered, &g->entered_cap,
                           g->nentered + 1, sizeof *g->entered)) {
        g->oom = true;
        return;
    }
    g->entered[g->nentered++] = loop;
}

static void
gp_on_yield(void *ctx, const velo_lang_plan_escape_t *esc)
{
    gp_t *g = (gp_t *)ctx;
    velo_lang_gen_plan_t *p = g->plan;
    if (g->oom ||
        !gp_grow((void **)&g->pts, &g->pts_cap, g->npts + 1, sizeof *g->pts) ||
        !gp_grow((void **)&p->loops, &g->loops_cap, p->n_loops + esc->nloops,
                 sizeof *p->loops)) {
        g->oom = true;
        return;
    }
    gp_point_t *pt = &g->pts[g->npts++];
    /* A yield in a defer body is a parse error, so the walk never reports one
     * there. */
    assert(esc->in_defer == NULL);
    *pt = (gp_point_t){.node = esc->node,
                       .loops_first = (uint32_t)p->n_loops,
                       .nloops = esc->nloops,
                       .armed_first = (uint32_t)g->narmed};
    for (uint32_t l = 0; l < esc->nloops; l++) {
        p->loops[p->n_loops++] = esc->loops[l].node;
    }
    /* The chain armed here, head to end: every defer and errdefer an
     * abandonment at this point owes (DEC-568-1 (b), (i)). */
    for (int32_t at = esc->head; at >= 0; at = esc->obs[at].prev) {
        const velo_lang_cancel_ob_t *ob = &esc->obs[at];
        if (ob->kind != VELO_LANG_CANCEL_OB_DEFER &&
            ob->kind != VELO_LANG_CANCEL_OB_ERRDEFER) {
            continue;
        }
        if (!gp_grow((void **)&g->armed, &g->armed_cap, g->narmed + 1,
                     sizeof *g->armed) ||
            !gp_grow((void **)&g->armed_err, &g->armed_err_cap, g->narmed + 1,
                     sizeof *g->armed_err)) {
            g->oom = true;
            return;
        }
        g->armed_err[g->narmed] = ob->kind == VELO_LANG_CANCEL_OB_ERRDEFER;
        g->armed[g->narmed++] = ob->node;
        pt->narmed++;
    }
}

/* ---- the universe ---- */

static bool
gp_name_eq(const gp_name_t *n, const char *text, uint32_t len)
{
    return n->len == len && (len == 0 || memcmp(n->text, text, len) == 0);
}

/* The bit of local @p text, or -1 when it names none of the body's. */
static int32_t
gp_index(const gp_t *g, const char *text, uint32_t len)
{
    for (size_t i = 0; i < g->nnames; i++) {
        if (gp_name_eq(&g->names[i], text, len)) {
            return (int32_t)i;
        }
    }
    return -1;
}

static void
gp_intern(gp_t *g, const char *text, uint32_t len)
{
    if (text == NULL || len == 0 || g->oom || gp_index(g, text, len) >= 0) {
        return;
    }
    if (!gp_grow((void **)&g->names, &g->names_cap, g->nnames + 1,
                 sizeof *g->names)) {
        g->oom = true;
        return;
    }
    g->names[g->nnames++] = (gp_name_t){text, len};
}

/* THE LOCAL-READ RULE (capture_plan.h): a static type and no resolved
 * declaration -- a task used as a value carries one, a callee / type /
 * module name carries no type at all. */
static bool
gp_ident_is_local(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_IDENT && n->rtype != NULL &&
           n->resolved_decl == NULL;
}

/* The names a match pattern binds (codegen's collect_pattern_captures
 * shape): a capture, and the captures nested in a struct / sequence /
 * mapping sub-pattern or in an or-pattern's alternatives, which all bind the
 * same names. */
static void
gp_pattern_captures(gp_t *g, const velo_ast_node_t *pat, bool intern,
                    uint64_t *kill)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_CAPTURE:
        if (intern) {
            gp_intern(g, pat->text, pat->text_len);
        } else if (kill != NULL) {
            int32_t b = gp_index(g, pat->text, pat->text_len);
            if (b >= 0) {
                kill[b / 64] |= UINT64_C(1) << (b % 64);
            }
        }
        return;
    case VELO_AST_PAT_STRUCT:
    case VELO_AST_PAT_SEQUENCE:
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            gp_pattern_captures(g, pat->items.items[i], intern, kill);
        }
        /* a variant pattern's binding (NULL on every other kind) */
        gp_pattern_captures(g, pat->b, intern, kill);
        return;
    case VELO_AST_PAT_MAPPING:
        for (size_t i = 1; i < pat->items.count; i += 2) {
            gp_pattern_captures(g, pat->items.items[i], intern, kill);
        }
        return;
    default:
        return;
    }
}

/* The IDENT an assignment target @p t is rooted at (`x`, `x.f`, `xs[i].f`),
 * or NULL. */
static const velo_ast_node_t *
gp_target_root(const velo_ast_node_t *t)
{
    while (t != NULL &&
           (t->kind == VELO_AST_ATTR || t->kind == VELO_AST_INDEX)) {
        t = t->a;
    }
    return t != NULL && t->kind == VELO_AST_IDENT ? t : NULL;
}

/* Intern every name @p n's subtree binds or reads as a local, in first-
 * appearance order (after the params). */
static void
gp_scan(gp_t *g, const velo_ast_node_t *n)
{
    if (n == NULL || g->oom) {
        return;
    }
    switch (n->kind) {
    case VELO_AST_IDENT:
        if (gp_ident_is_local(n)) {
            gp_intern(g, n->text, n->text_len);
        }
        return;
    case VELO_AST_LET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
        gp_intern(g, n->text, n->text_len);
        break;
    case VELO_AST_FOR:
        gp_intern(g, n->text, n->text_len);
        for (size_t i = 0; i < n->items.count; i++) {
            gp_intern(g, n->items.items[i]->text, n->items.items[i]->text_len);
        }
        gp_scan(g, n->b);
        gp_scan(g, n->c);
        return;
    case VELO_AST_MATCH_CASE:
        gp_pattern_captures(g, n->a, true, NULL);
        break;
    case VELO_AST_ASSIGN: {
        /* A plain `x = e` binds x (a function local, codegen's
         * collect_locals rule); a compound target's root is a local the
         * statement reads. */
        const velo_ast_node_t *root = gp_target_root(n->a);
        if (root != NULL && (root == n->a || gp_ident_is_local(root))) {
            gp_intern(g, root->text, root->text_len);
        }
        break;
    }
    default:
        break;
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            g->oom = true;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            gp_scan(g, kids[i]);
        }
        free((void *)kids);
        return;
    }
    gp_scan(g, n->a);
    gp_scan(g, n->b);
    gp_scan(g, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        gp_scan(g, n->items.items[i]);
    }
}

/* ---- the bit sets ---- */

static uint64_t *
gp_set_new(gp_t *g)
{
    uint64_t *s = (uint64_t *)calloc(g->nwords, sizeof *s);
    if (s == NULL) {
        g->oom = true;
    }
    return s;
}

static void
gp_set_copy(const gp_t *g, uint64_t *dst, const uint64_t *src)
{
    if (dst != NULL && src != NULL) {
        memcpy(dst, src, g->nwords * sizeof(uint64_t));
    }
}

static void
gp_set_or(const gp_t *g, uint64_t *dst, const uint64_t *src)
{
    for (size_t w = 0; dst != NULL && src != NULL && w < g->nwords; w++) {
        dst[w] |= src[w];
    }
}

static void
gp_set_all(const gp_t *g, uint64_t *dst)
{
    for (size_t w = 0; dst != NULL && w < g->nwords; w++) {
        dst[w] = ~UINT64_C(0);
    }
}

static bool
gp_set_eq(const gp_t *g, const uint64_t *a, const uint64_t *b)
{
    return a == NULL || b == NULL ||
           memcmp(a, b, g->nwords * sizeof(uint64_t)) == 0;
}

static void
gp_bit_set(const gp_t *g, uint64_t *s, const char *text, uint32_t len)
{
    int32_t b = gp_index(g, text, len);
    if (s != NULL && b >= 0) {
        s[b / 64] |= UINT64_C(1) << (b % 64);
    }
}

static void
gp_bit_clear(const gp_t *g, uint64_t *s, const char *text, uint32_t len)
{
    int32_t b = gp_index(g, text, len);
    if (s != NULL && b >= 0) {
        s[b / 64] &= ~(UINT64_C(1) << (b % 64));
    }
}

/* ---- reads ---- */

static bool
gp_is_bound(const gp_t *g, const char *text, uint32_t len)
{
    for (size_t i = 0; i < g->nbound; i++) {
        if (gp_name_eq(&g->bound[i], text, len)) {
            return true;
        }
    }
    return false;
}

static bool
gp_push_bound(gp_t *g, const char *text, uint32_t len)
{
    if (!gp_grow((void **)&g->bound, &g->bound_cap, g->nbound + 1,
                 sizeof *g->bound)) {
        g->oom = true;
        return false;
    }
    g->bound[g->nbound++] = (gp_name_t){text, len};
    return true;
}

static void gp_edge(gp_t *g, const velo_ast_node_t *node, uint64_t *set);

/* Does the read @p ident keep its name live -- every read, unless a
 * filtered plan's filter drops it (velo_lang_gen_plan_create_filtered). */
static bool
gp_read_counts(const gp_t *g, const velo_ast_node_t *ident)
{
    return g->filter == NULL || g->filter(g->fctx, ident);
}

/* Every local @p n's subtree may READ, into @p set: an expression's reads,
 * or -- for a statement subtree (a defer body, a fallback) -- all its
 * reads with no write treated as a kill. A `!` adds the defers its edge
 * runs; a comprehension's variable and a lambda's parameters are bound
 * inside them. */
static void
gp_reads(gp_t *g, const velo_ast_node_t *n, uint64_t *set)
{
    if (n == NULL || g->oom) {
        return;
    }
    switch (n->kind) {
    case VELO_AST_IDENT:
        if (gp_ident_is_local(n) && !gp_is_bound(g, n->text, n->text_len) &&
            gp_read_counts(g, n)) {
            gp_bit_set(g, set, n->text, n->text_len);
        }
        return;
    case VELO_AST_TRYPROP:
        gp_reads(g, n->a, set);
        gp_edge(g, n, set);
        return;
    case VELO_AST_COMPREHENSION: {
        gp_reads(g, n->c, set); /* the iterable sees the outer scope */
        size_t saved = g->nbound;
        if (!gp_push_bound(g, n->text, n->text_len)) {
            return;
        }
        gp_reads(g, n->a, set);
        gp_reads(g, n->b, set);
        for (size_t i = 0; i < n->items.count; i++) {
            gp_reads(g, n->items.items[i], set);
        }
        g->nbound = saved;
        return;
    }
    case VELO_AST_LAMBDA: {
        size_t saved = g->nbound;
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *prm = n->items.items[i];
            if (!gp_push_bound(g, prm->text, prm->text_len)) {
                return;
            }
        }
        gp_reads(g, n->a, set);
        g->nbound = saved;
        return;
    }
    default:
        /* A flat operator chain: the spine in a loop (the set
         * union does not depend on the visit order). */
        while (velo_ast_is_chain(n)) {
            gp_reads(g, n->b, set);
            gp_reads(g, n->c, set);
            for (size_t i = 0; i < n->items.count; i++) {
                gp_reads(g, n->items.items[i], set);
            }
            n = n->a;
        }
        gp_reads(g, n->a, set);
        gp_reads(g, n->b, set);
        gp_reads(g, n->c, set);
        for (size_t i = 0; i < n->items.count; i++) {
            gp_reads(g, n->items.items[i], set);
        }
        return;
    }
}

/* Every read of DEFER @p d's body (no kills: the body runs whole). */
static void
gp_defer_reads(gp_t *g, const velo_ast_node_t *d, uint64_t *set)
{
    if (d != NULL && d->kind == VELO_AST_DEFER) {
        gp_reads(g, d->b, set);
    }
}

/* The defers escape @p node runs (the exit plan's obligations), read into
 * @p set. An escape the plan does not know is answered with EVERYTHING. */
static void
gp_edge(gp_t *g, const velo_ast_node_t *node, uint64_t *set)
{
    const velo_lang_exit_t *x = velo_lang_exit_plan_find(g->xp, node);
    if (x == NULL) {
        gp_set_all(g, set);
        return;
    }
    for (uint32_t k = 0; k < x->count; k++) {
        const velo_lang_exit_ob_t *ob = &g->xp->obs[x->first + k];
        if (ob->kind == VELO_LANG_EXIT_OB_DEFER ||
            ob->kind == VELO_LANG_EXIT_OB_ERRDEFER) {
            gp_defer_reads(g, ob->node, set);
        }
    }
}

/* ---- the backward liveness ---- */

static void gp_stmt(gp_t *g, const velo_ast_node_t *s, const uint64_t *out,
                    uint64_t *in);

/* A BLOCK (or a lone statement in a block position): its fall-through runs
 * its own defers (never an errdefer) after its last statement. */
static void
gp_block(gp_t *g, const velo_ast_node_t *b, const uint64_t *out, uint64_t *in)
{
    if (b == NULL) {
        gp_set_copy(g, in, out);
        return;
    }
    if (b->kind != VELO_AST_BLOCK) {
        gp_stmt(g, b, out, in);
        return;
    }
    uint64_t *x = gp_set_new(g);
    uint64_t *y = gp_set_new(g);
    if (x != NULL && y != NULL) {
        gp_set_copy(g, x, out);
        for (size_t i = 0; i < b->items.count; i++) {
            const velo_ast_node_t *d = b->items.items[i];
            if (d->kind == VELO_AST_DEFER && !d->flag) {
                gp_defer_reads(g, d, x);
            }
        }
        for (size_t i = b->items.count; i > 0 && !g->oom; i--) {
            gp_stmt(g, b->items.items[i - 1], x, y);
            uint64_t *t = x;
            x = y;
            y = t;
        }
        gp_set_copy(g, in, x);
    }
    free(x);
    free(y);
}

static bool
gp_push_frame(gp_t *g, const velo_ast_node_t *loop, const uint64_t *brk,
              const uint64_t *cont, const uint64_t *reread)
{
    if (!gp_grow((void **)&g->frames, &g->frames_cap, g->nframes + 1,
                 sizeof *g->frames)) {
        g->oom = true;
        return false;
    }
    g->frames[g->nframes++] = (gp_frame_t){loop, brk, cont, reread};
    return true;
}

static void gp_head_rereads(gp_t *g, const velo_ast_node_t *s, uint64_t *set);

/* An escape (break, continue, return, fail) from inside loops: what each
 * enclosing `for` head re-reads stays live at the escape, so a resume point
 * before it keeps it (the gen plan cross-check's rule). */
static void
gp_escape_rereads(gp_t *g, uint64_t *in)
{
    for (size_t i = 0; i < g->nframes; i++) {
        if (g->frames[i].reread != NULL) {
            gp_set_or(g, in, g->frames[i].reread);
        }
    }
}

/* A loop to its fixpoint. @p head starts as the set live at the loop's head
 * WITHOUT the body; each round adds the body's live-in (minus a `for`'s
 * variables, written on the way in) until nothing changes. A `break` lands
 * on @p out, a `continue` on the head. */
static void
gp_loop(gp_t *g, const velo_ast_node_t *s, const uint64_t *out,
        const uint64_t *base, uint64_t *head)
{
    const velo_ast_node_t *body = s->kind == VELO_AST_FOR ? s->c : s->b;
    uint64_t *bin = gp_set_new(g);
    uint64_t *next = gp_set_new(g);
    /* What a `for` head re-reads is live at EVERY point inside the loop,
     * one that leaves it by a jump or a return included (native keeps one
     * persisted copy of the iterable for the whole loop): each escape ORs
     * in every enclosing frame's set (gp_escape_rereads). */
    uint64_t *reread = gp_set_new(g);
    if (reread != NULL && s->kind == VELO_AST_FOR) {
        gp_head_rereads(g, s, reread);
    }
    gp_set_copy(g, head, base);
    while (bin != NULL && next != NULL && reread != NULL && !g->oom) {
        if (!gp_push_frame(g, s, out, head, reread)) {
            break;
        }
        gp_block(g, body, head, bin);
        g->nframes--;
        if (s->kind == VELO_AST_FOR) {
            gp_bit_clear(g, bin, s->text, s->text_len);
            for (size_t i = 0; i < s->items.count; i++) {
                gp_bit_clear(g, bin, s->items.items[i]->text,
                             s->items.items[i]->text_len);
            }
        }
        gp_set_copy(g, next, base);
        gp_set_or(g, next, bin);
        if (gp_set_eq(g, next, head)) {
            break;
        }
        gp_set_copy(g, head, next);
    }
    free(bin);
    free(next);
    free(reread);
}

/* What a non-lazy `for` re-reads every pass, into @p set: native's step
 * re-evaluates an indexed iterable at every head (`for x in xs`: the bare
 * name the gate admits), where the VM keeps the iterable on its operand
 * stack. A range re-reads nothing: its start, stop and step are evaluated
 * once, before (a non-literal step into its `velo__gstep<n>` field,
 * codegen_async_gen.c). Reading a whole iterable the native gate would
 * decline is forward-proofing (a superset, never wrong). */
static void
gp_head_rereads(gp_t *g, const velo_ast_node_t *s, uint64_t *set)
{
    const velo_ast_node_t *it = s->b;
    const velo_lang_exit_loop_t *lv = velo_lang_exit_plan_loop(g->xp, s);
    if (it == NULL || (lv != NULL && lv->lazy)) {
        return;
    }
    if (it->kind == VELO_AST_CALL && it->aux == VELO_AST_CALL_BUILTIN_RANGE) {
        return;
    }
    gp_reads(g, it, set);
}

/* The enclosing frame of loop @p loop, or NULL. */
static const gp_frame_t *
gp_frame_of(const gp_t *g, const velo_ast_node_t *loop)
{
    for (size_t i = g->nframes; loop != NULL && i > 0; i--) {
        if (g->frames[i - 1].loop == loop) {
            return &g->frames[i - 1];
        }
    }
    return NULL;
}

static gp_point_t *
gp_point_of(gp_t *g, const velo_ast_node_t *yield)
{
    for (size_t i = 0; i < g->npts; i++) {
        if (g->pts[i].node == yield) {
            return &g->pts[i];
        }
    }
    return NULL;
}

/* in = what statement @p s needs live before it, given @p out after it. */
static void
gp_stmt(gp_t *g, const velo_ast_node_t *s, const uint64_t *out, uint64_t *in)
{
    if (g->oom) {
        return;
    }
    switch (s->kind) {
    case VELO_AST_BLOCK:
        gp_block(g, s, out, in);
        return;
    case VELO_AST_YIELD: {
        /* What a resume at this point may still read. */
        gp_point_t *pt = gp_point_of(g, s);
        if (pt != NULL && pt->live != NULL) {
            gp_set_or(g, pt->live, out);
        }
        gp_set_copy(g, in, out);
        gp_reads(g, s->a, in);
        return;
    }
    case VELO_AST_LET:
        gp_set_copy(g, in, out);
        if (s->b != NULL) {
            gp_bit_clear(g, in, s->text, s->text_len);
        }
        gp_reads(g, s->b, in);
        return;
    case VELO_AST_ASSIGN: {
        gp_set_copy(g, in, out);
        const velo_ast_node_t *root = gp_target_root(s->a);
        if (s->a != NULL && s->a->kind == VELO_AST_IDENT &&
            s->op == VELO_TOK_ASSIGN) {
            gp_bit_clear(g, in, s->a->text, s->a->text_len);
        } else {
            /* `x += e`, `x.f = e`, `xs[i] = e`: the target's root is READ
             * (whatever the checker stamped on it), and its index /
             * operand expressions. */
            if (root != NULL && gp_read_counts(g, root)) {
                gp_bit_set(g, in, root->text, root->text_len);
            }
            gp_reads(g, s->a, in);
        }
        gp_reads(g, s->b, in);
        return;
    }
    case VELO_AST_IF: {
        uint64_t *alt = gp_set_new(g);
        if (alt == NULL) {
            return;
        }
        gp_block(g, s->b, out, in);
        if (s->c != NULL) {
            gp_stmt(g, s->c, out, alt);
        } else {
            gp_set_copy(g, alt, out);
        }
        gp_set_or(g, in, alt);
        gp_reads(g, s->a, in);
        free(alt);
        return;
    }
    case VELO_AST_WHILE: {
        uint64_t *base = gp_set_new(g);
        if (base == NULL) {
            return;
        }
        /* The condition runs before every pass and before the exit. */
        gp_set_copy(g, base, out);
        gp_reads(g, s->a, base);
        gp_loop(g, s, out, base, in);
        free(base);
        return;
    }
    case VELO_AST_FOR: {
        uint64_t *base = gp_set_new(g);
        if (base == NULL) {
            return;
        }
        /* The head steps the iteration (a lazy pull may fail there: its `!`
         * edge's defers); the iterable itself is evaluated once, before. */
        gp_set_copy(g, base, out);
        if (s->b != NULL && s->b->kind == VELO_AST_TRYPROP) {
            gp_edge(g, s->b, base);
        }
        gp_head_rereads(g, s, base);
        gp_loop(g, s, out, base, in);
        gp_reads(g, s->b, in);
        free(base);
        return;
    }
    case VELO_AST_MATCH: {
        uint64_t *arm = gp_set_new(g);
        uint64_t *kill = gp_set_new(g);
        if (arm == NULL || kill == NULL) {
            free(arm);
            free(kill);
            return;
        }
        gp_set_copy(g, in, out); /* no arm matched */
        for (size_t i = 0; i < s->items.count && !g->oom; i++) {
            const velo_ast_node_t *c = s->items.items[i];
            gp_block(g, c->c, out, arm);
            gp_reads(g, c->b, arm); /* the guard, after the captures */
            memset(kill, 0, g->nwords * sizeof(uint64_t));
            gp_pattern_captures(g, c->a, false, kill);
            for (size_t w = 0; w < g->nwords; w++) {
                arm[w] &= ~kill[w];
            }
            gp_reads(g, c->a, arm); /* a pattern's value expressions */
            gp_set_or(g, in, arm);
        }
        gp_reads(g, s->a, in);
        free(arm);
        free(kill);
        return;
    }
    case VELO_AST_RETURN:
    case VELO_AST_FAIL:
        memset(in, 0, g->nwords * sizeof(uint64_t));
        gp_edge(g, s, in);
        gp_reads(g, s->a, in);
        gp_escape_rereads(g, in);
        return;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE: {
        memset(in, 0, g->nwords * sizeof(uint64_t));
        gp_edge(g, s, in);
        const velo_lang_exit_t *x = velo_lang_exit_plan_find(g->xp, s);
        const gp_frame_t *f = gp_frame_of(g, x != NULL ? x->target : NULL);
        if (f == NULL) {
            gp_set_all(g, in); /* a target this pass cannot see */
        } else {
            gp_set_or(g, in, s->kind == VELO_AST_BREAK ? f->brk : f->cont);
        }
        gp_escape_rereads(g, in);
        return;
    }
    case VELO_AST_DEFER:
        /* Arming reads nothing: the body is read where it runs (an edge,
         * its block's fall-through) and, at a resume point, while armed. */
        gp_set_copy(g, in, out);
        return;
    case VELO_AST_WITH:
    case VELO_AST_TRANSACTION:
    case VELO_AST_SELECT:
    case VELO_AST_META_IF:
    case VELO_AST_META_FOR:
    case VELO_AST_META_QUOTE:
        /* A body this pass does not model (none but a transaction can sit
         * in a generator: the checker refuses a Domain and a park there):
         * everything. */
        gp_set_all(g, in);
        return;
    default:
        /* EXPR_STMT / RAISE / PASS / SLEEP / CANCEL ...: expressions. */
        gp_set_copy(g, in, out);
        gp_reads(g, s, in);
        return;
    }
}

/* ---- the rows ---- */

static void
gp_add_live(gp_t *g, velo_lang_gen_live_kind_t kind, const char *name,
            uint32_t name_len, const velo_ast_node_t *node)
{
    velo_lang_gen_plan_t *p = g->plan;
    if (g->oom || !gp_grow((void **)&p->live, &g->live_cap, p->n_live + 1,
                           sizeof *p->live)) {
        g->oom = true;
        return;
    }
    p->live[p->n_live++] = (velo_lang_gen_live_t){
        .kind = kind, .name = name, .name_len = name_len, .node = node};
}

static velo_ast_visit_t
gp_is_target(const velo_ast_node_t *n, void *ctx)
{
    return n == ctx ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* Does @p root's subtree hold @p target? (An iterative walk.) */
static bool
gp_contains(const velo_ast_node_t *root, const velo_ast_node_t *target)
{
    return velo_ast_visit(root, gp_is_target, (void *)target);
}

/* A `cancel` statement (codegen's stmt_holds_cancel; velo_ast_visit stops
 * at the first). */
static velo_ast_visit_t
gp_is_cancel(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_CANCEL ? VELO_AST_VISIT_STOP
                                      : VELO_AST_VISIT_DESCEND;
}

/* The sites: every lazy loop of the body, its storage per backend. */
static velo_error_code_t
gp_build_sites(gp_t *g)
{
    velo_lang_gen_plan_t *p = g->plan;
    velo_lang_cancel_plan_t *cplan = NULL;
    velo_error_code_t rc = VELO_SUCCESS;
    for (size_t i = 0; i < g->nentered && !g->oom; i++) {
        const velo_ast_node_t *loop = g->entered[i];
        const velo_lang_exit_loop_t *lv = velo_lang_exit_plan_loop(g->xp, loop);
        if (lv == NULL || !lv->lazy) {
            continue;
        }
        velo_lang_gen_storage_t native = VELO_LANG_GEN_STORAGE_STACK;
        bool delegation = false;
        for (size_t k = 0; k < g->npts && !delegation; k++) {
            const gp_point_t *pt = &g->pts[k];
            for (uint32_t l = 0; l < pt->nloops; l++) {
                if (p->loops[pt->loops_first + l] == loop) {
                    delegation = true;
                }
            }
        }
        if (delegation) {
            native = VELO_LANG_GEN_STORAGE_ARENA;
        } else if (!p->is_generator) {
            /* F9: a task body that parks INSIDE the consuming loop (gitea
             * emit_async_lazy_for, keyed on
             * for_lowers_lazy_resumable; the S1 recorder cross-checks the
             * two verdicts over the corpus). */
            if (cplan == NULL) {
                rc = velo_lang_cancel_plan_create(g->program, p->decl, &cplan);
                if (rc != VELO_SUCCESS) {
                    break;
                }
            }
            /* A park in the body, or the join an escape in the pull's own
             * head owes (its `!` leaving a Domain): codegen's
             * loop_lowers_resumable walks a loop holding an escape that owes
             * a join, head or body. */
            for (size_t k = 0; k < cplan->n_parks; k++) {
                const velo_lang_cancel_park_t *pk = &cplan->parks[k];
                if ((pk->backends & VELO_LANG_CANCEL_ON_NATIVE) != 0 &&
                    (gp_contains(loop->c, pk->node) ||
                     (pk->kind == VELO_LANG_CANCEL_PARK_ESCAPE_JOIN &&
                      gp_contains(loop->b, pk->node)))) {
                    native = VELO_LANG_GEN_STORAGE_ASYNC_FRAME;
                    break;
                }
            }
            /* So does one holding a `d.cancel()`: only the walker lowers the
             * cancel, so the loop takes the same arm (codegen's
             * loop_lowers_resumable). */
            if (native == VELO_LANG_GEN_STORAGE_STACK &&
                velo_ast_visit(loop->c, gp_is_cancel, NULL)) {
                native = VELO_LANG_GEN_STORAGE_ASYNC_FRAME;
            }
        }
        if (!gp_grow((void **)&p->sites, &g->sites_cap, p->n_sites + 1,
                     sizeof *p->sites)) {
            g->oom = true;
            break;
        }
        p->sites[p->n_sites++] = (velo_lang_gen_site_t){
            .node = loop,
            .callee = velo_lang_for_lazy_pull_lowered(loop),
            .vm = VELO_LANG_GEN_STORAGE_HEAP,
            .native = native,
        };
    }
    velo_lang_cancel_plan_destroy(cplan);
    return rc;
}

/* One RESUME STATES entry, numbered in report order. */
static void
gp_on_resume(void *ctx, velo_lang_plan_resume_kind_t kind,
             const velo_ast_node_t *node, int32_t joining_scope)
{
    gp_t *g = (gp_t *)ctx;
    velo_lang_gen_plan_t *p = g->plan;
    if (g->oom || !gp_grow((void **)&p->states, &g->states_cap, p->n_states + 1,
                           sizeof *p->states)) {
        g->oom = true;
        return;
    }
    velo_lang_gen_state_kind_t sk =
        kind == VELO_LANG_PLAN_RESUME_COOP    ? VELO_LANG_GEN_STATE_COOP
        : kind == VELO_LANG_PLAN_RESUME_LABEL ? VELO_LANG_GEN_STATE_LABEL
                                              : VELO_LANG_GEN_STATE_PARK;
    p->states[p->n_states] = (velo_lang_gen_state_t){
        .kind = sk,
        .node = node,
        .joining_scope = joining_scope,
        .ordinal = (uint32_t)p->n_states + 1,
    };
    p->n_states++;
}

/* THE RESUME STATES row of a task body: the walk's native
 * resume states, numbered 1..N in the order the coroutine walker takes
 * them -- the cancel plan's own park census (waits.h's NATIVE mode), so no
 * second classification of what parks exists. */
static velo_error_code_t
gp_build_states(gp_t *g)
{
    velo_lang_waits_t *waits = velo_lang_waits_create(g->program);
    if (waits == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc =
        velo_lang_plan_walk_resume(g->plan->decl, waits, gp_on_resume, g);
    velo_lang_waits_destroy(waits);
    return rc;
}

static void
gp_add_close(gp_t *g, velo_lang_gen_close_kind_t kind,
             const velo_ast_node_t *node, bool owes)
{
    velo_lang_gen_plan_t *p = g->plan;
    if (g->oom || !gp_grow((void **)&p->close, &g->close_cap, p->n_close + 1,
                           sizeof *p->close)) {
        g->oom = true;
        return;
    }
    p->close[p->n_close++] =
        (velo_lang_gen_close_t){.kind = kind, .node = node, .owes = owes};
    if (kind != VELO_LANG_GEN_CLOSE_INNER || owes) {
        p->owes_close = true;
    }
}

/* THE CLOSE ROW of point @p pt (DEC-568-1 (b) (ii)): the
 * order of a frame-ending edge at the point (exit_plan.h's `return` / `!`)
 * -- every enclosing lazy level's inner instance first, innermost out, then
 * the chain armed here, errdefers included: what the VM's gen_release and
 * native's velo_gen_<g>___I___close run when the instance is abandoned there.
 */
static void
gp_add_close_row(gp_t *g, const gp_point_t *pt)
{
    velo_lang_gen_plan_t *p = g->plan;
    for (uint32_t l = pt->nloops; l > 0; l--) {
        const velo_ast_node_t *loop = p->loops[pt->loops_first + l - 1];
        const velo_lang_exit_loop_t *lv = velo_lang_exit_plan_loop(g->xp, loop);
        if (lv != NULL && lv->lazy) {
            gp_add_close(g, VELO_LANG_GEN_CLOSE_INNER, loop, lv->closes);
        }
    }
    for (uint32_t a = 0; a < pt->narmed; a++) {
        gp_add_close(g,
                     g->armed_err[pt->armed_first + a]
                         ? VELO_LANG_GEN_CLOSE_ERRDEFER
                         : VELO_LANG_GEN_CLOSE_DEFER,
                     g->armed[pt->armed_first + a], false);
    }
}

/* The liveness and the points' rows (a generator only). */
static void
gp_build_points(gp_t *g)
{
    velo_lang_gen_plan_t *p = g->plan;
    const velo_ast_node_t *decl = p->decl;
    for (size_t i = 0; i < decl->items.count; i++) {
        gp_intern(g, decl->items.items[i]->text,
                  decl->items.items[i]->text_len);
    }
    gp_scan(g, decl->b);
    /* At least one word: every set is a real allocation. */
    g->nwords = g->nnames > 0 ? (g->nnames + 63) / 64 : 1;
    for (size_t k = 0; k < g->npts && !g->oom; k++) {
        g->pts[k].live = gp_set_new(g);
    }
    uint64_t *end = gp_set_new(g);
    uint64_t *in = gp_set_new(g);
    if (end != NULL && in != NULL) {
        gp_block(g, decl->b, end, in); /* the fall-off end reads nothing */
    }
    free(end);
    free(in);
    if (g->oom) {
        return;
    }
    p->points = (velo_lang_gen_point_t *)calloc(g->npts > 0 ? g->npts : 1,
                                                sizeof *p->points);
    if (p->points == NULL) {
        g->oom = true;
        return;
    }
    for (size_t k = 0; k < g->npts && !g->oom; k++) {
        gp_point_t *pt = &g->pts[k];
        if (decl->rtype == NULL) {
            /* A body the recording check never stamped, whose reads this
             * pass cannot tell from a task's name: every param and local. */
            gp_set_all(g, pt->live);
        }
        for (uint32_t a = 0; a < pt->narmed; a++) {
            gp_defer_reads(g, g->armed[pt->armed_first + a], pt->live);
        }
        uint32_t first = (uint32_t)p->n_live;
        for (size_t b = 0; b < g->nnames; b++) {
            if ((pt->live[b / 64] >> (b % 64)) & 1u) {
                gp_add_live(g, VELO_LANG_GEN_LIVE_LOCAL, g->names[b].text,
                            g->names[b].len, NULL);
            }
        }
        for (uint32_t l = 0; l < pt->nloops; l++) {
            const velo_ast_node_t *loop = p->loops[pt->loops_first + l];
            const velo_lang_exit_loop_t *lv =
                velo_lang_exit_plan_loop(g->xp, loop);
            bool lazy = lv != NULL && lv->lazy;
            if (lazy) {
                gp_add_live(g, VELO_LANG_GEN_LIVE_HANDLE, NULL, 0, loop);
                if (velo_lang_exit_plan_propagate_frees(g->xp, loop)) {
                    gp_add_live(g, VELO_LANG_GEN_LIVE_GEN_SLOT, NULL, 0, loop);
                }
            } else if (loop->kind == VELO_AST_FOR) {
                gp_add_live(g, VELO_LANG_GEN_LIVE_CURSOR, NULL, 0, loop);
            }
            if (lv != NULL && (lv->rewinds || lv->instance)) {
                gp_add_live(g, VELO_LANG_GEN_LIVE_SCOPE_MARK, NULL, 0, loop);
            }
        }
        uint32_t cfirst = (uint32_t)p->n_close;
        gp_add_close_row(g, pt);
        p->points[p->n_points++] = (velo_lang_gen_point_t){
            .node = pt->node,
            .ordinal = (uint32_t)k + 1,
            .loops_first = pt->loops_first,
            .nloops = pt->nloops,
            .live_first = first,
            .nlive = (uint32_t)p->n_live - first,
            .close_first = cfirst,
            .nclose = (uint32_t)p->n_close - cfirst,
        };
    }
}

void
velo_lang_gen_plan_destroy(velo_lang_gen_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    free(plan->points);
    free(plan->live);
    free((void *)plan->loops);
    free(plan->sites);
    free(plan->close);
    free(plan->states);
    free(plan);
}

velo_error_code_t
velo_lang_gen_plan_create(const velo_ast_node_t *program,
                          const velo_ast_node_t *decl,
                          velo_lang_gen_plan_t **out)
{
    return velo_lang_gen_plan_create_filtered(program, decl, NULL, NULL, out);
}

velo_error_code_t
velo_lang_gen_plan_create_filtered(const velo_ast_node_t *program,
                                   const velo_ast_node_t *decl,
                                   velo_lang_gen_read_filter_t filter,
                                   void *ctx, velo_lang_gen_plan_t **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    if (program == NULL || decl == NULL || out == NULL ||
        decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_lang_gen_plan_t *plan =
        (velo_lang_gen_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->decl = decl;
    plan->is_generator = decl->is_generator;
    velo_lang_gen_plan_decl_name(program, decl, plan->name, sizeof plan->name);
    gp_t g = {.program = program, .plan = plan, .filter = filter, .fctx = ctx};
    velo_error_code_t rc = velo_lang_exit_plan_create(program, decl, &g.xp);
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_plan_walk(decl, NULL, NULL, gp_on_loop, NULL,
                                 plan->is_generator ? gp_on_yield : NULL, &g);
    }
    if (rc == VELO_SUCCESS && !g.oom && plan->is_generator) {
        gp_build_points(&g);
    }
    if (rc == VELO_SUCCESS && !g.oom) {
        rc = gp_build_sites(&g);
    }
    if (rc == VELO_SUCCESS && !g.oom && !plan->is_generator) {
        rc = gp_build_states(&g);
    }
    /* The close rows and the rule are ONE verdict, computed twice (the rows
     * from this body's own walk, the rule by its own walk): asserted. */
    assert(rc != VELO_SUCCESS || g.oom ||
           plan->owes_close == velo_lang_gen_owes_close(decl));
    for (size_t k = 0; k < g.npts; k++) {
        free(g.pts[k].live);
    }
    free(g.pts);
    free((void *)g.armed);
    free(g.armed_err);
    free((void *)g.entered);
    free(g.names);
    free(g.frames);
    free(g.bound);
    velo_lang_exit_plan_destroy(g.xp);
    if (rc == VELO_SUCCESS && g.oom) {
        rc = VELO_ERROR_OUT_OF_MEMORY;
    }
    if (rc != VELO_SUCCESS) {
        velo_lang_gen_plan_destroy(plan);
        return rc;
    }
    *out = plan;
    return VELO_SUCCESS;
}

const velo_lang_gen_state_t *
velo_lang_gen_plan_state(const velo_lang_gen_plan_t *plan,
                         const velo_ast_node_t *node, int32_t joining_scope)
{
    /* Linear: one lookup per park makes a task's emission quadratic in its
     * parks, bounded by the C backend's VELO_CG_MAX_TASK_STATES ceiling. */
    for (size_t i = 0; plan != NULL && i < plan->n_states; i++) {
        if (plan->states[i].node == node &&
            plan->states[i].joining_scope == joining_scope) {
            return &plan->states[i];
        }
    }
    return NULL;
}

const velo_lang_gen_point_t *
velo_lang_gen_plan_point(const velo_lang_gen_plan_t *plan,
                         const velo_ast_node_t *node)
{
    for (size_t i = 0; plan != NULL && i < plan->n_points; i++) {
        if (plan->points[i].node == node) {
            return &plan->points[i];
        }
    }
    return NULL;
}

const velo_lang_gen_site_t *
velo_lang_gen_plan_site(const velo_lang_gen_plan_t *plan,
                        const velo_ast_node_t *node)
{
    for (size_t i = 0; plan != NULL && i < plan->n_sites; i++) {
        if (plan->sites[i].node == node) {
            return &plan->sites[i];
        }
    }
    return NULL;
}

/* --------------------------------------------------------- the trace --- */

/**
 * @brief Print @p plan: a header line, then one line per resume point and
 * per site --
 *
 *     gen-plan: <name>@<line>: <n> resume point(s), <m> site(s)
 *     resume: <name>@<line>:<col> #<k>: <live>
 *     site: <name>@<line>:<col> <callee>: vm heap, native <storage>
 *     close: <name>@<line>:<col> #<k>: <close row>
 *     state: <name>@<line>:<col> #<k> <kind>[ join=<scope>]
 *
 * (a `state:` line per RESUME STATES entry of a task body, after the
 * sites, <kind> is park / coop / label, the position its key
 * node's)
 * (a `close:` line only for a point whose close row is non-empty, after its
 * `resume:` line; the row is `inner@<line>` -- `inner@<line> owes` when the
 * inner instance owes its own close -- `defer@<line>`, `errdefer@<line>`,
 * comma-separated)
 * where <live> is the locals by name, then `cursor@<line>`,
 * `handle@<line>`, `gen-slot@<line>`, `scope-mark@<line>`, comma-separated,
 * or `none`.
 */
static void
velo_lang_gen_plan_print(const velo_ast_node_t *program,
                         const velo_lang_gen_plan_t *plan, FILE *out)
{
    if (plan == NULL || out == NULL) {
        return;
    }
    const velo_ast_node_t *d = plan->decl;
    fprintf(out, "gen-plan: %s@%u: %zu resume point%s, %zu site%s\n",
            plan->name, d->line, plan->n_points, plan->n_points == 1 ? "" : "s",
            plan->n_sites, plan->n_sites == 1 ? "" : "s");
    for (size_t i = 0; i < plan->n_points; i++) {
        const velo_lang_gen_point_t *pt = &plan->points[i];
        fprintf(out, "resume: %s@%u:%u #%u", plan->name, pt->node->line,
                pt->node->col, pt->ordinal);
        fprintf(out, ":");
        if (pt->nlive == 0) {
            fprintf(out, " none");
        }
        for (uint32_t k = 0; k < pt->nlive; k++) {
            const velo_lang_gen_live_t *lv = &plan->live[pt->live_first + k];
            fprintf(out, k == 0 ? " " : ", ");
            if (lv->kind == VELO_LANG_GEN_LIVE_LOCAL) {
                fprintf(out, "%.*s", (int)lv->name_len, lv->name);
            } else {
                fprintf(out, "%s@%u", velo_lang_gen_live_kind_id(lv->kind),
                        lv->node->line);
            }
        }
        fprintf(out, "\n");
        if (pt->nclose == 0) {
            continue;
        }
        fprintf(out, "close: %s@%u:%u #%u:", plan->name, pt->node->line,
                pt->node->col, pt->ordinal);
        for (uint32_t k = 0; k < pt->nclose; k++) {
            const velo_lang_gen_close_t *c = &plan->close[pt->close_first + k];
            fprintf(out, "%s%s@%u%s", k == 0 ? " " : ", ",
                    velo_lang_gen_close_kind_id(c->kind), c->node->line,
                    c->owes ? " owes" : "");
        }
        fprintf(out, "\n");
    }
    for (size_t i = 0; i < plan->n_sites; i++) {
        const velo_lang_gen_site_t *st = &plan->sites[i];
        char callee[VELO_LANG_GEN_NAME_MAX];
        velo_lang_gen_plan_decl_name(program, st->callee, callee,
                                     sizeof callee);
        fprintf(out, "site: %s@%u:%u %s: vm %s, native %s\n", plan->name,
                st->node->line, st->node->col, callee,
                velo_lang_gen_storage_id(st->vm),
                velo_lang_gen_storage_id(st->native));
    }
    for (size_t i = 0; i < plan->n_states; i++) {
        const velo_lang_gen_state_t *rs = &plan->states[i];
        fprintf(out, "state: %s@%u:%u #%u %s", plan->name, rs->node->line,
                rs->node->col, rs->ordinal,
                velo_lang_gen_state_kind_id(rs->kind));
        if (rs->joining_scope >= 0) {
            fprintf(out, " join=%d", (int)rs->joining_scope);
        }
        fprintf(out, "\n");
    }
}

static bool
gp_traceable(const velo_ast_node_t *d)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           d->mod_id == 0 && !velo_ast_decl_is_generic(d);
}

/* Print @p d's plan when it has rows (a generator, or a body pulling one
 * lazily); false on an allocation failure. */
static bool
gp_trace_one(const velo_ast_node_t *program, const velo_ast_node_t *d,
             FILE *out, size_t *count)
{
    velo_lang_gen_plan_t *plan = NULL;
    if (velo_lang_gen_plan_create(program, d, &plan) != VELO_SUCCESS) {
        return false;
    }
    if (plan->is_generator || plan->n_sites > 0) {
        velo_lang_gen_plan_print(program, plan, out);
        (*count)++;
    }
    velo_lang_gen_plan_destroy(plan);
    return true;
}

size_t
velo_lang_gen_plan_trace(const velo_ast_node_t *program, FILE *out)
{
    if (program == NULL || out == NULL) {
        return 0;
    }
    size_t count = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (gp_traceable(d)) {
            ok = gp_trace_one(program, d, out, &count);
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->mod_id == 0 && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; ok && j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (gp_traceable(m)) {
                    ok = gp_trace_one(program, m, out, &count);
                }
            }
        }
    }
    return ok ? count : (size_t)-1;
}

/* ------------------------------------------------------ the recorder --- */

/* The one installed sink (a test's): a single-threaded test instrument,
 * never installed by the product. */
static velo_lang_gen_rec_sink_t g_sink;
static bool g_sink_on;

void
velo_lang_gen_rec_install(const velo_lang_gen_rec_sink_t *sink)
{
    g_sink_on = sink != NULL;
    if (sink != NULL) {
        g_sink = *sink;
    }
}

bool
velo_lang_gen_rec_active(void)
{
    return g_sink_on;
}

void
velo_lang_gen_rec_note(const velo_lang_gen_rec_event_t *ev)
{
    if (g_sink_on && ev != NULL && g_sink.note != NULL) {
        g_sink.note(g_sink.ctx, ev);
    }
}
