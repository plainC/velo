/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_flow.c
 * @brief The scoped-pool escape predicate: binders, the class fixpoint and
 * iteration-freshness.
 *
 * A frame's binders (escape_collect_binders), the fixpoint that joins every
 * value written to a local binding into its class (fix_pass,
 * escape_fix_classes), and the must-assignment dataflow that decides which
 * bindings are ITERATION-FRESH (the da_* walks, escape_outside_reads), and
 * DEEP mode's class of a user task's result (escape_returns_cls).
 * escape.c's file comment has the shape of the proof; the seam is
 * escape_internal.h.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/escape_internal.h"
#include "velo/lang/token.h"

/* ---------------------------------------------- binders and fixpoint --- */

typedef struct {
    frame_t *f;
    bool local;
    bool ok;
} binders_walk_t;

static velo_ast_visit_t
collect_binders_visit(const velo_ast_node_t *n, void *ctx)
{
    binders_walk_t *w = ctx;
    frame_t *f = w->f;
    bool local = w->local;
    bool ok = true;
    switch (n->kind) {
    case VELO_AST_LET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
        ok = escape_nm_add(f, n->text, n->text_len, local, 0);
        break;
    case VELO_AST_FOR:
        ok = escape_nm_add(f, n->text, n->text_len, local, 0);
        for (size_t i = 0; ok && i < n->items.count; i++) {
            ok = escape_nm_add(f, n->items.items[i]->text,
                               n->items.items[i]->text_len, local, 0);
        }
        break;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT) {
            ok = escape_nm_add(f, n->a->text, n->a->text_len, local, 0);
        }
        break;
    case VELO_AST_PATTERN:
        if (escape_pattern_binds(n)) {
            ok = escape_nm_add(f, n->text, n->text_len, local, 0);
        }
        break;
    default:
        break;
    }
    if (!ok) {
        w->ok = false;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
escape_collect_binders(frame_t *f, const velo_ast_node_t *n, bool local)
{
    binders_walk_t w = {f, local, true};
    if (velo_ast_visit(n, collect_binders_visit, &w)) {
        w.ok = false;
    }
    return w.ok;
}

bool
escape_join_name(frame_t *f, const char *t, uint32_t l, cls_t v)
{
    nm_t *e = escape_nm_find(f, t, l);
    if (e == NULL || !(e->local || e->fut) || (e->cls | v) == e->cls) {
        return false;
    }
    e->cls |= v;
    return true;
}

/* One pass of the class fixpoint over @p n: join the class of every value
 * written to a local name. Returns true if any class grew. */
static bool
fix_pass(const ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    bool grew = false;
    cls_t saved_subject = f->subject;
    const velo_ast_node_t *saved_match = f->match;
    switch (n->kind) {
    case VELO_AST_LET:
        grew |= escape_join_name(f, n->text, n->text_len, escape_ecls(f, n->b));
        break;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT) {
            cls_t v = escape_ecls(f, n->b);
            if (n->op != VELO_TOK_ASSIGN && !escape_t_word(n->a->rtype)) {
                v |= escape_ecls(f, n->a) | CLS_FRESH;
            }
            grew |= escape_join_name(f, n->a->text, n->a->text_len, v);
        }
        break;
    case VELO_AST_FOR: {
        cls_t v = escape_loop_var_cls(c, f, n);
        grew |= escape_join_name(f, n->text, n->text_len, v);
        for (size_t i = 0; i < n->items.count; i++) {
            grew |= escape_join_name(f, n->items.items[i]->text,
                                     n->items.items[i]->text_len, v);
        }
        break;
    }
    case VELO_AST_COMPREHENSION:
        grew |= escape_join_name(f, n->text, n->text_len,
                                 escape_comp_var_cls(f, n));
        break;
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
        grew |= escape_join_name(f, n->text, n->text_len, CLS_MIXED);
        break;
    case VELO_AST_MATCH:
        f->subject = escape_ecls(f, n->a);
        f->match = n;
        break;
    case VELO_AST_PATTERN:
        if (escape_pattern_binds(n)) {
            cls_t subj = escape_arm_subject_cls(f, f->match, n, f->subject);
            grew |= escape_join_name(f, n->text, n->text_len,
                                     escape_elem_of(f, subj));
        }
        break;
    default:
        break;
    }
    /* A flat operator chain: the spine in a loop. The pass only
     * joins classes (monotone), so the visit order does not matter. n stays
     * non-NULL: velo_ast_is_chain admits only a node whose `a` is set; the
     * analyzer, past its inlining depth, treats it as opaque (hence the two
     * NOLINTs). */
    while (velo_ast_is_chain(n)) {
        // NOLINTNEXTLINE(clang-analyzer-core.NullDereference)
        grew |= fix_pass(c, f, n->b);
        grew |= fix_pass(c, f, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            grew |= fix_pass(c, f, n->items.items[i]);
        }
        n = n->a;
    }
    // NOLINTNEXTLINE(clang-analyzer-core.NullDereference)
    grew |= fix_pass(c, f, n->a);
    grew |= fix_pass(c, f, n->b);
    grew |= fix_pass(c, f, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        grew |= fix_pass(c, f, n->items.items[i]);
    }
    f->subject = saved_subject;
    f->match = saved_match;
    return grew;
}

void
escape_fix_classes(const ctx_t *c, frame_t *f, const velo_ast_node_t *root)
{
    /* Monotone over a finite lattice (three bits per name): it converges in
     * at most 3 * names + 1 passes; the cap is a belt. */
    for (size_t i = 0; i < 3 * f->n + 2; i++) {
        if (!fix_pass(c, f, root)) {
            return;
        }
    }
}

/* ---------------------------------- iteration-freshness (scope frame) --- */

/* Mark every candidate READ under @p n not in @p cov as not local. */
void
escape_da_reads(const frame_t *f, const velo_ast_node_t *n, const bool *cov)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_IDENT) {
        ptrdiff_t i = escape_nm_index(f, n->text, n->text_len);
        if (i >= 0 && !cov[i]) {
            f->names[i].local = false;
        }
        return;
    }
    if (n->kind == VELO_AST_COMPREHENSION) {
        escape_da_reads(f, n->c, cov);
        bool *cov2 = malloc((f->n + 1) * sizeof(bool));
        if (cov2 == NULL) {
            for (size_t i = 0; i < f->n; i++) {
                f->names[i].local = false; /* OOM: nothing is fresh */
            }
            return;
        }
        memcpy(cov2, cov, f->n * sizeof(bool));
        ptrdiff_t vi = escape_nm_index(f, n->text, n->text_len);
        if (vi >= 0) {
            cov2[vi] = true;
        }
        escape_da_reads(f, n->a, cov2);
        escape_da_reads(f, n->b, cov2);
        for (size_t i = 0; i < n->items.count; i++) {
            escape_da_reads(f, n->items.items[i], cov2);
        }
        free(cov2);
        return;
    }
    /* A flat operator chain: the spine in a loop (marking reads
     * is order-free). */
    while (velo_ast_is_chain(n)) {
        escape_da_reads(f, n->b, cov);
        escape_da_reads(f, n->c, cov);
        for (size_t i = 0; i < n->items.count; i++) {
            escape_da_reads(f, n->items.items[i], cov);
        }
        n = n->a;
    }
    escape_da_reads(f, n->a, cov);
    escape_da_reads(f, n->b, cov);
    escape_da_reads(f, n->c, cov);
    for (size_t i = 0; i < n->items.count; i++) {
        escape_da_reads(f, n->items.items[i], cov);
    }
}

void
escape_cov_set(const frame_t *f, bool *cov, const char *t, uint32_t l)
{
    ptrdiff_t i = escape_nm_index(f, t, l);
    if (i >= 0) {
        cov[i] = true;
    }
}

static void da_stmt(const frame_t *f, const velo_ast_node_t *n, bool *cov);

void
escape_da_block(const frame_t *f, const velo_ast_node_t *b, bool *cov)
{
    if (b == NULL) {
        return;
    }
    if (b->kind != VELO_AST_BLOCK) {
        da_stmt(f, b, cov);
        return;
    }
    for (size_t i = 0; i < b->items.count; i++) {
        da_stmt(f, b->items.items[i], cov);
    }
}

static bool *
cov_copy(const frame_t *f, const bool *cov)
{
    bool *c2 = malloc((f->n + 1) * sizeof(bool));
    if (c2 == NULL) {
        for (size_t i = 0; i < f->n; i++) {
            f->names[i].local = false;
        }
        return NULL;
    }
    memcpy(c2, cov, f->n * sizeof(bool));
    return c2;
}

typedef struct {
    const frame_t *f;
    bool *cov;
} da_pattern_binds_q_t;

static velo_ast_visit_t
da_pattern_binds_visit(const velo_ast_node_t *p, void *ctx)
{
    const frame_t *f = ((da_pattern_binds_q_t *)ctx)->f;
    bool *cov = ((da_pattern_binds_q_t *)ctx)->cov;
    if (escape_pattern_binds(p)) {
        escape_cov_set(f, cov, p->text, p->text_len);
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
da_pattern_binds(const frame_t *f, const velo_ast_node_t *p, bool *cov)
{
    da_pattern_binds_q_t q = {f, cov};
    (void)velo_ast_visit(p, da_pattern_binds_visit, &q);
}

/* The must-assignment step for one statement: reads are checked against the
 * set on entry, then the statement's guaranteed writes are added. A branch
 * contributes only what EVERY arm writes; a loop body's writes never survive
 * the loop (it may run zero times). */
static void
da_stmt(const frame_t *f, const velo_ast_node_t *n, bool *cov)
{
    if (n == NULL) {
        return;
    }
    switch (n->kind) {
    case VELO_AST_LET:
        escape_da_reads(f, n->b, cov);
        escape_cov_set(f, cov, n->text, n->text_len);
        return;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            n->op == VELO_TOK_ASSIGN) {
            escape_da_reads(f, n->b, cov);
        } else {
            escape_da_reads(f, n->a, cov);
            escape_da_reads(f, n->b, cov);
        }
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT) {
            escape_cov_set(f, cov, n->a->text, n->a->text_len);
        }
        return;
    case VELO_AST_BLOCK:
        escape_da_block(f, n, cov);
        return;
    case VELO_AST_IF: {
        escape_da_reads(f, n->a, cov);
        const size_t nn = f->n; /* the candidate set is fixed by now */
        bool *t = cov_copy(f, cov);
        bool *e = cov_copy(f, cov);
        if (t == NULL || e == NULL) {
            free(t);
            free(e);
            return;
        }
        escape_da_block(f, n->b, t);
        escape_da_block(f, n->c, e);
        for (size_t i = 0; i < nn; i++) {
            cov[i] = t[i] && e[i];
        }
        free(t);
        free(e);
        return;
    }
    case VELO_AST_WHILE: {
        escape_da_reads(f, n->a, cov);
        bool *b = cov_copy(f, cov);
        if (b != NULL) {
            escape_da_block(f, n->b, b);
            free(b);
        }
        return;
    }
    case VELO_AST_FOR: {
        escape_da_reads(f, n->b, cov);
        bool *b = cov_copy(f, cov);
        if (b != NULL) {
            escape_cov_set(f, b, n->text, n->text_len);
            for (size_t i = 0; i < n->items.count; i++) {
                escape_cov_set(f, b, n->items.items[i]->text,
                               n->items.items[i]->text_len);
            }
            escape_da_block(f, n->c, b);
            free(b);
        }
        return;
    }
    case VELO_AST_MATCH:
        escape_da_reads(f, n->a, cov);
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            bool *b = cov_copy(f, cov);
            if (b == NULL) {
                return;
            }
            if (arm != NULL) {
                escape_da_reads(f, arm->a, b); /* a literal pattern's value */
                da_pattern_binds(f, arm->a, b);
                escape_da_reads(f, arm->b, b); /* the guard */
                escape_da_block(f, arm->c, b);
            }
            free(b);
        }
        return;
    case VELO_AST_SELECT:
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm == NULL) {
                continue;
            }
            escape_da_reads(f, arm->a, cov);
            bool *b = cov_copy(f, cov);
            if (b == NULL) {
                return;
            }
            if (arm->kind == VELO_AST_CASE || arm->kind == VELO_AST_RECV_ARM) {
                escape_cov_set(f, b, arm->text, arm->text_len);
            }
            escape_da_block(f, arm->b, b);
            free(b);
        }
        return;
    case VELO_AST_WITH:
        escape_da_reads(f, n->a, cov);
        escape_da_reads(f, n->c, cov);
        if (velo_ast_with_session(n) != NULL) {
            escape_da_reads(f, velo_ast_with_session(n)->a, cov);
        }
        escape_da_block(f, n->b, cov); /* runs once, in sequence */
        return;
    case VELO_AST_TRANSACTION:
        /* A re-run repeats the body from its start: the committed run is
         * the one that runs in sequence. */
        escape_da_reads(f, n->a, cov);
        escape_da_block(f, n->b, cov);
        return;
    case VELO_AST_DEFER: {
        /* Its reads happen at an exit AFTER this point; every write before
         * this point is still in force there, so checking here is sound. */
        bool *b = cov_copy(f, cov);
        if (b != NULL) {
            escape_da_block(f, n->b, b);
            free(b);
        }
        return;
    }
    default:
        escape_da_reads(f, n, cov);
        return;
    }
}

/* Mark every candidate READ anywhere in @p n, outside @p skip / @p skip2,
 * as not local. An ASSIGN's bare-name target is a write, not a read. */
typedef struct {
    frame_t *f;
    const velo_ast_node_t *skip;
    const velo_ast_node_t *skip2;
} outside_reads_t;

static void
outside_reads_node(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag,
                   void *ctx)
{
    (void)tag;
    const outside_reads_t *o = ctx;
    if (n == o->skip || n == o->skip2) {
        return;
    }
    if (n->kind == VELO_AST_IDENT) {
        nm_t *e = escape_nm_find(o->f, n->text, n->text_len);
        if (e != NULL) {
            e->local = false;
        }
        return;
    }
    if (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
        n->a != NULL && n->a->kind == VELO_AST_IDENT) {
        velo_ast_walk_push(w, n->b, 0);
        return;
    }
    velo_ast_walk_push_children(w, n, 0);
}

void
escape_outside_reads(frame_t *f, const velo_ast_node_t *n,
                     const velo_ast_node_t *skip, const velo_ast_node_t *skip2)
{
    outside_reads_t o = {f, skip, skip2};
    (void)velo_ast_walk(n, 0, outside_reads_node, &o);
}

/* ------------------------------------------- a task's return class --- */

typedef struct {
    const frame_t *f;
    cls_t acc;
    bool any;
} ret_join_t;

static velo_ast_visit_t
ret_join_visit(const velo_ast_node_t *n, void *ctx)
{
    ret_join_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its returns are not the task's */
    }
    if (n->kind == VELO_AST_RETURN && n->a != NULL) {
        q->acc |= escape_ecls(q->f, n->a);
        q->any = true;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The class parameter @p i binds to in a returns frame entered with memo
 * key @p key (ret_key). */
static cls_t
key_param_cls(uint64_t key, size_t i)
{
    if (key == RET_KEY_ANY || i >= RET_KEY_PARAMS) {
        return CLS_MIXED | CLS_REACH;
    }
    return (cls_t)((key >> (3 * i)) & 7u);
}

/* The memo key of a call binding user task @p d's parameters to @p pcls:
 * three bits a parameter, RET_KEY_ANY (every parameter MIXED|REACH) for a
 * NULL @p pcls or a task with more than RET_KEY_PARAMS parameters. */
static uint64_t
ret_key(const velo_ast_node_t *d, const cls_t *pcls, size_t npcls)
{
    if (pcls == NULL || d->items.count > RET_KEY_PARAMS) {
        return RET_KEY_ANY;
    }
    uint64_t key = 0;
    for (size_t i = 0; i < d->items.count; i++) {
        cls_t v = i < npcls ? pcls[i] : CLS_MIXED | CLS_REACH;
        key |= (uint64_t)(v & 7u) << (3 * i);
    }
    return key;
}

/* One join of what user task @p d's `return`s hand back, in a frame whose
 * parameters bind the classes memo key @p key names; a recursive query reads
 * the approximation so far. */
static cls_t
returns_join(ctx_t *c, const velo_ast_node_t *d, uint64_t key)
{
    bind_memo_t memo = {0};
    frame_t nf = {.ctx = c,
                  .deep = c->deep,
                  .decl = d,
                  .memo = &memo,
                  .scope = false,
                  .seen = NULL,
                  .nseen = 0};
    bool ok = true;
    for (size_t i = 0; ok && i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        ok = escape_nm_add(&nf, p->text, p->text_len, true,
                           key_param_cls(key, i));
    }
    ok = ok && escape_collect_binders(&nf, d->b, true);
    cls_t r = CLS_MIXED;
    if (ok) {
        escape_fix_classes(c, &nf, d->b);
        ret_join_t q = {.f = &nf, .acc = 0, .any = false};
        (void)velo_ast_visit(d->b, ret_join_visit, &q);
        r = q.any ? q.acc : CLS_MIXED;
    }
    free(nf.names);
    return r;
}

/* DEEP mode: the class of a call to user task @p d binding its parameters
 * to @p pcls (MIXED|REACH each for a NULL @p pcls): the join of what its
 * `return`s hand back in a frame whose parameters carry those classes, so a
 * task handing back its own parameter keeps the argument's class, and a
 * value built from one reaches what the argument reaches. The
 * answer is memoised per (task, classes).
 *
 * A recursive group is solved from the bottom up by chaotic iteration: a
 * query into a (task, classes) being computed reads its approximation so far
 * (none at first); every answer that grows starts a new EPOCH (c->ret_gen); a
 * task joins its returns again until one round adds no bit anywhere. A task
 * that read the answer of a task further out on the stack, still being
 * computed, is left STALE; a stale answer of the current epoch is reused (its
 * reader becomes stale too), one of an older epoch is joined again from where
 * it was. Answers only grow (at most every bit of every memo slot), so the
 * joins are polynomial; each is charged to a budget of their own, and the
 * answer is everything once it runs out. A generator, a generic template or a
 * body-less task answers CLS_MIXED, as does a full memo. */
cls_t
escape_returns_cls(ctx_t *c, const velo_ast_node_t *d, const cls_t *pcls,
                   size_t npcls)
{
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        d->is_generator || velo_ast_decl_is_generic(d)) {
        return CLS_MIXED;
    }
    uint64_t key = ret_key(d, pcls, npcls);
    ret_memo_t *m = NULL;
    for (size_t i = 0; i < c->nrets && m == NULL; i++) {
        if (c->rets[i].decl == d && c->rets[i].key == key) {
            m = &c->rets[i];
        }
    }
    if (m != NULL && m->done) {
        return m->cls;
    }
    if (m != NULL && m->busy) {
        if (m->depth < c->ret_low) {
            c->ret_low = m->depth;
        }
        return m->cls;
    }
    if (m != NULL && m->gen == c->ret_gen) {
        c->ret_low = 0; /* what it read is unknown here */
        return m->cls;
    }
    if (m == NULL) {
        if (c->nrets == RET_MEMO_LEN) {
            return CLS_MIXED;
        }
        m = &c->rets[c->nrets++];
        *m = (ret_memo_t){.decl = d, .key = key, .cls = 0};
    }
    unsigned depth = ++c->ret_depth;
    unsigned outer_low = c->ret_low;
    unsigned low = UINT_MAX;
    m->busy = true;
    m->depth = depth;
    for (;;) {
        if (c->ret_budget == 0) {
            m->cls = CLS_MIXED | CLS_REACH;
            c->ret_gen++; /* it grew: a stale answer that read it is old */
            low = UINT_MAX;
            break;
        }
        c->ret_budget--;
        unsigned gen = c->ret_gen;
        c->ret_low = UINT_MAX;
        cls_t r = returns_join(c, d, key);
        if (c->ret_low < low) {
            low = c->ret_low;
        }
        if ((r & ~m->cls) != 0) {
            m->cls |= r;
            c->ret_gen++;
        } else if (gen == c->ret_gen) {
            break;
        }
    }
    m->busy = false;
    /* nothing outside the outermost query is being computed */
    m->done = low >= depth || depth == 1;
    m->gen = c->ret_gen;
    c->ret_depth--;
    c->ret_low = low < depth && low < outer_low ? low : outer_low;
    return m->cls;
}
