/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_opaque_census_pass.c
 * @brief THE AGREEMENT GATE for the first compiler pass written in velo
 *        (gitea #351, docs/lang/passes.md): the Opaque census computed by
 *        src/velo/lang/passes/opaque_census.velo — compiled with `--emit-lib`,
 *        checked in, linked into velo_lang — equals the census the
 *        hand-written C original (astvalue.c's `opaque_census` hook) computes,
 *        over the WHOLE corpus.
 *
 * WHAT IS PINNED, and how each pin fails:
 *  - Every program under examples/, apps-velo/, modules/<name>/,
 *    bench/ and src/velo/lang/stdlib/, and every `# @case` block of every
 *    tests/lang_cases/<group>.velo, that LOADS and TYPE-CHECKS is swept
 *    through ast_roundtrip.c twice — VELO_AST_ROUNDTRIP_CENSUS_C and
 *    VELO_AST_ROUNDTRIP_CENSUS_VELO — into two fresh reports, and the two
 *    per-kind census arrays must be IDENTICAL (same kinds, same counts),
 *    as must every outcome counter (a pass failure is the velo side's ERROR,
 *    so it shows here as a counter mismatch naming the program). The bar is
 *    #324 S1's: identical output, per program, not a matching total that two
 *    compensating errors could satisfy.
 *  - The sweep is not allowed to be vacuous: floors on programs swept,
 *    lang_cases blocks swept and Opaque nodes counted, so a corpus that
 *    stopped loading — or a pass that agrees because both sides see nothing —
 *    fails here instead of passing.
 *  - A THIRD reader, independent of both: a hand-written C walk over the SAME
 *    mirror the velo pass receives (`hand_walk_*` below) must find exactly
 *    the handles `opaque_census_collect` returns, in the same order. It is
 *    also the cost baseline the design note records — the velo pass's walk
 *    against hand-written C over the same input.
 *
 *  - EVERY SLOT, synthetically: the corpus never puts an Opaque in about
 *    half of the slots the pass walks (nested Types, KwArg values, Unary,
 *    Attr, Index, …), so the corpus case alone cannot see a pass that skips
 *    one of them. `test_the_velo_pass_walks_every_slot` builds a mirror with
 *    an Opaque in every walked slot, numbered in walk order, and requires
 *    exactly 0..N-1 back.
 *
 * Teeth (docs/lang/passes.md records the runs): a velo pass that skips one
 * slot fails the synthetic case for every slot, and the corpus case too —
 * naming every program whose census diverges — wherever the corpus reaches
 * that slot with an Opaque.
 *
 * The COST numbers this binary prints are informational, never gated — inside
 * a parallel ctest they are contended (CLAUDE.md's bench rule); the recorded
 * figures come from a by-hand run on an idle box.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <dirent.h> /* the corpus listing */
#endif

#include "velo/lang/ast.h"
#include "velo/lang/ast_roundtrip.h"
#include "velo/lang/astvalue.h"
#include "velo/lang/cgexport.h"
#include "velo/lang/exportvalue.h"
#include "velo/lang/list.h"
#include "velo/lang/loader.h"
#include "velo/lang/passes/opaque_census.gen.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/scheduler.h"

#include "test_helpers.h" /* velo_get_monotonic_time */
#include "unity.h"

void
setUp(void)
{
    velo_scheduler_reset_ids(); /* the loader spins an engine per file read */
}

void
tearDown(void)
{
}

/* ---- the harness: the curated decls, through the real loader ------------ */

static const char *const k_harness_src =
    "\"\"\"harness: import ast so its struct decls exist in the merged "
    "program.\"\"\"\n"
    "from ast import *\n"
    "\n"
    "task main() -> int:\n"
    "    \"\"\"unused; the harness exists only to merge ast's decls in.\"\"\"\n"
    "    return 0\n";

static void
load_decls(velo_lang_loaded_t *loaded, velo_astvalue_decls_t *decls)
{
    const char *path = "velo_case_opaque_census_harness.velo";
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    size_t len = strlen(k_harness_src);
    TEST_ASSERT_EQUAL_size_t(len, fwrite(k_harness_src, 1, len, fp));
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e = velo_lang_load_file(path, loaded, &diag);
    (void)remove(path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    TEST_ASSERT_TRUE(velo_astvalue_decls_collect(loaded->merged, decls));
}

/* ---- the independent reader: a hand-written walk over the mirror -------- */

typedef struct hand_out {
    int64_t *items;
    size_t len;
    size_t cap;
} hand_out_t;

static void
hand_push(hand_out_t *o, int64_t h)
{
    if (o->len == o->cap) {
        size_t ncap = o->cap == 0 ? 16 : o->cap * 2;
        int64_t *grown = (int64_t *)realloc(o->items, ncap * sizeof(*grown));
        TEST_ASSERT_NOT_NULL(grown);
        o->items = grown;
        o->cap = ncap;
    }
    o->items[o->len++] = h;
}

static void hand_expr(const struct opaque_census_ast_Expr *e, hand_out_t *o);
static void hand_stmts(const struct opaque_census_List_ast_Stmt *ss,
                       hand_out_t *o);

static void
hand_exprs(const struct opaque_census_List_ast_Expr *es, hand_out_t *o)
{
    for (int64_t i = 0; i < es->len; i++) {
        hand_expr(&es->items[i], o);
    }
}

static void
hand_kwargs(const struct opaque_census_List_ast_KwArg *ks, hand_out_t *o)
{
    for (int64_t i = 0; i < ks->len; i++) {
        if (ks->items[i] != NULL) {
            hand_expr(&ks->items[i]->value, o);
        }
    }
}

static void hand_type(const struct opaque_census_ast_Type *t, hand_out_t *o);

static void
hand_types(const struct opaque_census_List_ast_Type *ts, hand_out_t *o)
{
    for (int64_t i = 0; i < ts->len; i++) {
        hand_type(ts->items[i], o);
    }
}

static void
hand_type(const struct opaque_census_ast_Type *t, hand_out_t *o)
{
    if (t == NULL) {
        return;
    }
    hand_types(&t->args, o);
    hand_exprs(&t->extents, o);
    hand_types(&t->errors, o);
    hand_types(&t->qualifier, o);
    hand_types(&t->func_ret, o);
}

static void
hand_expr(const struct opaque_census_ast_Expr *e, hand_out_t *o)
{
    switch (e->tag) {
    case opaque_census_ast_Expr_Opaque:
        if (e->as.Opaque != NULL) {
            hand_push(o, e->as.Opaque->handle);
        }
        break;
    case opaque_census_ast_Expr_Binary:
        hand_expr(&e->as.Binary->lhs, o);
        hand_expr(&e->as.Binary->rhs, o);
        break;
    case opaque_census_ast_Expr_Unary:
        hand_expr(&e->as.Unary->operand, o);
        break;
    case opaque_census_ast_Expr_Call:
        hand_expr(&e->as.Call->callee, o);
        hand_exprs(&e->as.Call->args, o);
        hand_kwargs(&e->as.Call->kwargs, o);
        break;
    case opaque_census_ast_Expr_Attr:
        hand_expr(&e->as.Attr->base, o);
        break;
    case opaque_census_ast_Expr_Index:
        hand_expr(&e->as.Index->base, o);
        hand_expr(&e->as.Index->index, o);
        break;
    case opaque_census_ast_Expr_MultiIndex:
        hand_expr(&e->as.MultiIndex->base, o);
        hand_exprs(&e->as.MultiIndex->indices, o);
        break;
    case opaque_census_ast_Expr_Propagate:
        hand_expr(&e->as.Propagate->value, o);
        break;
    case opaque_census_ast_Expr_ListLit:
        hand_exprs(&e->as.ListLit->elements, o);
        break;
    case opaque_census_ast_Expr_TupleLit:
        hand_exprs(&e->as.TupleLit->elements, o);
        break;
    case opaque_census_ast_Expr_SetLit:
        hand_exprs(&e->as.SetLit->elements, o);
        break;
    case opaque_census_ast_Expr_DictLit:
        hand_exprs(&e->as.DictLit->keys, o);
        hand_exprs(&e->as.DictLit->values, o);
        break;
    case opaque_census_ast_Expr_Cond:
        hand_expr(&e->as.Cond->cond, o);
        hand_expr(&e->as.Cond->then_expr, o);
        hand_expr(&e->as.Cond->else_expr, o);
        break;
    case opaque_census_ast_Expr_Slice:
        hand_expr(&e->as.Slice->base, o);
        hand_expr(&e->as.Slice->start, o);
        hand_expr(&e->as.Slice->stop, o);
        hand_expr(&e->as.Slice->step, o);
        break;
    default:
        break; /* None and the leaves hold no Opaque */
    }
}

static void
hand_pattern(const struct opaque_census_ast_Pattern *p, hand_out_t *o)
{
    if (p == NULL) {
        return;
    }
    hand_exprs(&p->literal, o);
    for (int64_t i = 0; i < p->subpatterns.len; i++) {
        hand_pattern(p->subpatterns.items[i], o);
    }
}

static void
hand_stmt(const struct opaque_census_ast_Stmt *s, hand_out_t *o)
{
    switch (s->tag) {
    case opaque_census_ast_Stmt_Opaque:
        if (s->as.Opaque != NULL) {
            hand_push(o, s->as.Opaque->handle);
        }
        break;
    case opaque_census_ast_Stmt_Let:
        hand_type(s->as.Let->type_ann, o);
        hand_expr(&s->as.Let->init, o);
        break;
    case opaque_census_ast_Stmt_Assign:
        hand_expr(&s->as.Assign->target, o);
        hand_expr(&s->as.Assign->value, o);
        break;
    case opaque_census_ast_Stmt_ExprStmt:
        hand_expr(&s->as.ExprStmt->value, o);
        break;
    case opaque_census_ast_Stmt_Return:
        hand_expr(&s->as.Return->value, o);
        break;
    case opaque_census_ast_Stmt_Fail:
        hand_expr(&s->as.Fail->value, o);
        break;
    case opaque_census_ast_Stmt_If:
        hand_expr(&s->as.If->cond, o);
        hand_stmts(&s->as.If->then_body, o);
        hand_stmts(&s->as.If->else_body, o);
        break;
    case opaque_census_ast_Stmt_While:
        hand_expr(&s->as.While->cond, o);
        hand_stmts(&s->as.While->body, o);
        break;
    case opaque_census_ast_Stmt_For:
        hand_type(s->as.For->var_type, o);
        hand_expr(&s->as.For->iterable, o);
        hand_stmts(&s->as.For->body, o);
        break;
    case opaque_census_ast_Stmt_Block:
        hand_stmts(&s->as.Block->body, o);
        break;
    case opaque_census_ast_Stmt_Sleep:
        hand_expr(&s->as.Sleep->duration, o);
        break;
    case opaque_census_ast_Stmt_Defer:
        hand_stmts(&s->as.Defer->body, o);
        break;
    case opaque_census_ast_Stmt_With:
        hand_expr(&s->as.With->deadline, o);
        hand_expr(&s->as.With->isolate, o);
        hand_stmts(&s->as.With->body, o);
        break;
    case opaque_census_ast_Stmt_Match:
        hand_expr(&s->as.Match->subject, o);
        for (int64_t i = 0; i < s->as.Match->arms.len; i++) {
            const struct opaque_census_ast_MatchArm *arm =
                s->as.Match->arms.items[i];
            hand_pattern(arm->pattern, o);
            hand_expr(&arm->guard, o);
            hand_stmts(&arm->body, o);
        }
        break;
    default:
        break; /* None, Pass, Break, Continue */
    }
}

static void
hand_stmts(const struct opaque_census_List_ast_Stmt *ss, hand_out_t *o)
{
    for (int64_t i = 0; i < ss->len; i++) {
        hand_stmt(&ss->items[i], o);
    }
}

/* The hand-written twin of opaque_census.velo's `collect`, field for field. */
static void
hand_collect(const struct opaque_census_ast_TaskDecl *t, hand_out_t *o)
{
    for (int64_t i = 0; i < t->params.len; i++) {
        if (t->params.items[i] != NULL) {
            hand_type(t->params.items[i]->type_ann, o);
        }
    }
    hand_type(t->ret_type, o);
    for (int64_t i = 0; i < t->metas.len; i++) {
        if (t->metas.items[i] != NULL) {
            hand_exprs(&t->metas.items[i]->args, o);
            hand_kwargs(&t->metas.items[i]->kwargs, o);
        }
    }
    hand_stmts(&t->body, o);
}

/* ---- every slot, synthetically ------------------------------------------
 *
 * The corpus proves agreement only where Opaques actually OCCUR — and a
 * review's drop-one-slot sweep found 23 of the pass's 51 walk calls the
 * corpus never reaches with an Opaque (nested Types, KwArg values, Unary,
 * Attr, Index, Meta args, …), so skipping any one of them left the corpus
 * gate green. This case closes that: a TaskDecl mirror built here with an
 * Opaque in EVERY slot the pass walks, each handle numbered in walk order,
 * so `collect` must return exactly 0..N-1 — a skipped slot loses a number,
 * a reordered walk permutes them. Built in DECLARATION/walk order with
 * sequential statements (never as call arguments, whose evaluation order C
 * leaves unspecified). */

static int64_t g_next_handle;
static void *g_allocs[1024];
static size_t g_nallocs;

static void *
syn_alloc(size_t n)
{
    TEST_ASSERT_TRUE(g_nallocs < sizeof g_allocs / sizeof g_allocs[0]);
    void *p = calloc(1, n);
    TEST_ASSERT_NOT_NULL(p);
    g_allocs[g_nallocs++] = p;
    return p;
}

static const velo_export_str_t k_empty = {"", 0};

static struct opaque_census_ast_Opaque *
syn_opaque(void)
{
    struct opaque_census_ast_Opaque *o =
        (struct opaque_census_ast_Opaque *)syn_alloc(sizeof *o);
    o->handle = g_next_handle++;
    return o;
}

static struct opaque_census_ast_Expr
ox(void)
{
    struct opaque_census_ast_Expr e = {.tag = opaque_census_ast_Expr_Opaque};
    e.as.Opaque = syn_opaque();
    return e;
}

static struct opaque_census_List_ast_Expr
oxs(void)
{
    struct opaque_census_List_ast_Expr l = {NULL, 1};
    l.items = (struct opaque_census_ast_Expr *)syn_alloc(sizeof *l.items);
    l.items[0] = ox();
    return l;
}

static struct opaque_census_List_ast_KwArg
okws(void)
{
    struct opaque_census_List_ast_KwArg l = {NULL, 1};
    l.items = (struct opaque_census_ast_KwArg **)syn_alloc(sizeof *l.items);
    l.items[0] = (struct opaque_census_ast_KwArg *)syn_alloc(sizeof **l.items);
    l.items[0]->name = k_empty;
    l.items[0]->value = ox();
    return l;
}

static struct opaque_census_ast_Type *otype(int depth);

/* A one-element List[Type] whose Type holds Opaques of its own. */
static struct opaque_census_List_ast_Type
otypes(int depth)
{
    struct opaque_census_List_ast_Type l = {NULL, 1};
    l.items = (struct opaque_census_ast_Type **)syn_alloc(sizeof *l.items);
    l.items[0] = otype(depth);
    return l;
}

/* A Type with an Opaque in every slot; at depth 0 its five nested-Type lists
 * each hold a Type that carries one (in its extents), so a skipped nested
 * walk loses a handle too. */
static struct opaque_census_ast_Type *
otype(int depth)
{
    struct opaque_census_ast_Type *t =
        (struct opaque_census_ast_Type *)syn_alloc(sizeof *t);
    t->name = k_empty;
    if (depth == 0) {
        t->args = otypes(1);
    }
    t->extents = oxs();
    if (depth == 0) {
        t->errors = otypes(1);
        t->qualifier = otypes(1);
        t->func_ret = otypes(1);
    }
    return t;
}

#define SYN_NEW(T)                                                             \
    ((struct opaque_census_ast_##T *)syn_alloc(                                \
        sizeof(struct opaque_census_ast_##T)))

/* Every Expr variant that has a sub-expression slot, each slot an Opaque —
 * in the walk order `_expr` uses. */
static struct opaque_census_List_ast_Expr
every_expr(void)
{
    enum { N = 13 };
    struct opaque_census_List_ast_Expr l = {NULL, N};
    l.items = (struct opaque_census_ast_Expr *)syn_alloc(N * sizeof *l.items);
    int i = 0;
    struct opaque_census_ast_Binary *bin = SYN_NEW(Binary);
    bin->lhs = ox();
    bin->rhs = ox();
    l.items[i].tag = opaque_census_ast_Expr_Binary;
    l.items[i++].as.Binary = bin;
    struct opaque_census_ast_Unary *un = SYN_NEW(Unary);
    un->operand = ox();
    l.items[i].tag = opaque_census_ast_Expr_Unary;
    l.items[i++].as.Unary = un;
    struct opaque_census_ast_Call *call = SYN_NEW(Call);
    call->callee = ox();
    call->args = oxs();
    call->kwargs = okws();
    l.items[i].tag = opaque_census_ast_Expr_Call;
    l.items[i++].as.Call = call;
    struct opaque_census_ast_Attr *attr = SYN_NEW(Attr);
    attr->base = ox();
    attr->name = k_empty;
    l.items[i].tag = opaque_census_ast_Expr_Attr;
    l.items[i++].as.Attr = attr;
    struct opaque_census_ast_Index *idx = SYN_NEW(Index);
    idx->base = ox();
    idx->index = ox();
    l.items[i].tag = opaque_census_ast_Expr_Index;
    l.items[i++].as.Index = idx;
    struct opaque_census_ast_MultiIndex *mi = SYN_NEW(MultiIndex);
    mi->base = ox();
    mi->indices = oxs();
    l.items[i].tag = opaque_census_ast_Expr_MultiIndex;
    l.items[i++].as.MultiIndex = mi;
    struct opaque_census_ast_Propagate *pr = SYN_NEW(Propagate);
    pr->value = ox();
    l.items[i].tag = opaque_census_ast_Expr_Propagate;
    l.items[i++].as.Propagate = pr;
    struct opaque_census_ast_ListLit *ll = SYN_NEW(ListLit);
    ll->elements = oxs();
    l.items[i].tag = opaque_census_ast_Expr_ListLit;
    l.items[i++].as.ListLit = ll;
    struct opaque_census_ast_TupleLit *tl = SYN_NEW(TupleLit);
    tl->elements = oxs();
    l.items[i].tag = opaque_census_ast_Expr_TupleLit;
    l.items[i++].as.TupleLit = tl;
    struct opaque_census_ast_SetLit *sl = SYN_NEW(SetLit);
    sl->elements = oxs();
    l.items[i].tag = opaque_census_ast_Expr_SetLit;
    l.items[i++].as.SetLit = sl;
    struct opaque_census_ast_DictLit *dl = SYN_NEW(DictLit);
    dl->keys = oxs();
    dl->values = oxs();
    l.items[i].tag = opaque_census_ast_Expr_DictLit;
    l.items[i++].as.DictLit = dl;
    struct opaque_census_ast_Cond *cd = SYN_NEW(Cond);
    cd->cond = ox();
    cd->then_expr = ox();
    cd->else_expr = ox();
    l.items[i].tag = opaque_census_ast_Expr_Cond;
    l.items[i++].as.Cond = cd;
    struct opaque_census_ast_Slice *sc = SYN_NEW(Slice);
    sc->base = ox();
    sc->start = ox();
    sc->stop = ox();
    sc->step = ox();
    l.items[i].tag = opaque_census_ast_Expr_Slice;
    l.items[i++].as.Slice = sc;
    TEST_ASSERT_EQUAL_INT(N, i);
    return l;
}

static struct opaque_census_List_ast_Stmt
ostmts(void)
{
    struct opaque_census_List_ast_Stmt l = {NULL, 1};
    l.items = (struct opaque_census_ast_Stmt *)syn_alloc(sizeof *l.items);
    l.items[0].tag = opaque_census_ast_Stmt_Opaque;
    l.items[0].as.Opaque = syn_opaque();
    return l;
}

/* Every Stmt variant with a slot, each slot an Opaque (`_stmt`'s order); the
 * first statement wraps every_expr() in an ExprStmt-per-element block. */
static struct opaque_census_List_ast_Stmt
every_stmt(void)
{
    enum { N = 15 };
    struct opaque_census_List_ast_Stmt l = {NULL, N};
    l.items = (struct opaque_census_ast_Stmt *)syn_alloc(N * sizeof *l.items);
    int i = 0;
    /* ExprStmt over each Expr variant: one statement per variant. */
    struct opaque_census_List_ast_Expr es = every_expr();
    struct opaque_census_ast_Block *blk = SYN_NEW(Block);
    blk->body.len = es.len;
    blk->body.items = (struct opaque_census_ast_Stmt *)syn_alloc(
        (size_t)es.len * sizeof *blk->body.items);
    for (int64_t k = 0; k < es.len; k++) {
        struct opaque_census_ast_ExprStmt *xs = SYN_NEW(ExprStmt);
        xs->value = es.items[k];
        blk->body.items[k].tag = opaque_census_ast_Stmt_ExprStmt;
        blk->body.items[k].as.ExprStmt = xs;
    }
    l.items[i].tag = opaque_census_ast_Stmt_Block;
    l.items[i++].as.Block = blk;
    l.items[i++] = ostmts().items[0]; /* a bare Opaque statement */
    struct opaque_census_ast_Let *let = SYN_NEW(Let);
    let->name = k_empty;
    let->type_ann = otype(0);
    let->init = ox();
    l.items[i].tag = opaque_census_ast_Stmt_Let;
    l.items[i++].as.Let = let;
    struct opaque_census_ast_Assign *as = SYN_NEW(Assign);
    as->target = ox();
    as->value = ox();
    l.items[i].tag = opaque_census_ast_Stmt_Assign;
    l.items[i++].as.Assign = as;
    struct opaque_census_ast_Return *ret = SYN_NEW(Return);
    ret->value = ox();
    l.items[i].tag = opaque_census_ast_Stmt_Return;
    l.items[i++].as.Return = ret;
    struct opaque_census_ast_Fail *fl = SYN_NEW(Fail);
    fl->value = ox();
    l.items[i].tag = opaque_census_ast_Stmt_Fail;
    l.items[i++].as.Fail = fl;
    struct opaque_census_ast_If *iff = SYN_NEW(If);
    iff->cond = ox();
    iff->then_body = ostmts();
    iff->else_body = ostmts();
    l.items[i].tag = opaque_census_ast_Stmt_If;
    l.items[i++].as.If = iff;
    struct opaque_census_ast_While *wh = SYN_NEW(While);
    wh->cond = ox();
    wh->body = ostmts();
    wh->label = k_empty;
    l.items[i].tag = opaque_census_ast_Stmt_While;
    l.items[i++].as.While = wh;
    struct opaque_census_ast_For *fr = SYN_NEW(For);
    fr->var_name = k_empty;
    fr->var_type = otype(0);
    fr->iterable = ox();
    fr->body = ostmts();
    fr->label = k_empty;
    l.items[i].tag = opaque_census_ast_Stmt_For;
    l.items[i++].as.For = fr;
    struct opaque_census_ast_Block *bl2 = SYN_NEW(Block);
    bl2->body = ostmts();
    l.items[i].tag = opaque_census_ast_Stmt_Block;
    l.items[i++].as.Block = bl2;
    struct opaque_census_ast_Sleep *slp = SYN_NEW(Sleep);
    slp->duration = ox();
    l.items[i].tag = opaque_census_ast_Stmt_Sleep;
    l.items[i++].as.Sleep = slp;
    struct opaque_census_ast_Defer *df = SYN_NEW(Defer);
    df->body = ostmts();
    l.items[i].tag = opaque_census_ast_Stmt_Defer;
    l.items[i++].as.Defer = df;
    struct opaque_census_ast_With *wi = SYN_NEW(With);
    wi->name = k_empty;
    wi->deadline = ox();
    wi->isolate = ox();
    wi->body = ostmts();
    l.items[i].tag = opaque_census_ast_Stmt_With;
    l.items[i++].as.With = wi;
    /* One arm whose OR pattern holds a literal sub-pattern: the walk order
     * is subject, then per arm pattern (literal, sub-patterns), guard,
     * body. */
    struct opaque_census_ast_Match *ma = SYN_NEW(Match);
    ma->subject = ox();
    struct opaque_census_ast_MatchArm *arm = SYN_NEW(MatchArm);
    struct opaque_census_ast_Pattern *por = SYN_NEW(Pattern);
    por->name = k_empty;
    por->literal = oxs();
    struct opaque_census_ast_Pattern *plit = SYN_NEW(Pattern);
    plit->name = k_empty;
    plit->literal = oxs();
    por->subpatterns.len = 1;
    por->subpatterns.items = (struct opaque_census_ast_Pattern **)syn_alloc(
        sizeof *por->subpatterns.items);
    por->subpatterns.items[0] = plit;
    arm->pattern = por;
    arm->guard = ox();
    arm->body = ostmts();
    ma->arms.len = 1;
    ma->arms.items =
        (struct opaque_census_ast_MatchArm **)syn_alloc(sizeof *ma->arms.items);
    ma->arms.items[0] = arm;
    l.items[i].tag = opaque_census_ast_Stmt_Match;
    l.items[i++].as.Match = ma;
    struct opaque_census_ast_ExprStmt *ex = SYN_NEW(ExprStmt);
    ex->value = ox();
    l.items[i].tag = opaque_census_ast_Stmt_ExprStmt;
    l.items[i++].as.ExprStmt = ex;
    TEST_ASSERT_EQUAL_INT(N, i);
    return l;
}

void
test_the_velo_pass_walks_every_slot(void)
{
    g_next_handle = 0;
    g_nallocs = 0;
    struct opaque_census_ast_TaskDecl *t =
        (struct opaque_census_ast_TaskDecl *)syn_alloc(sizeof *t);
    t->name = k_empty;
    t->doc = k_empty;
    /* collect's own order: params' annotations, the return type, the
     * decorators (args, then kwargs), the body. */
    t->params.len = 1;
    t->params.items =
        (struct opaque_census_ast_Param **)syn_alloc(sizeof *t->params.items);
    t->params.items[0] =
        (struct opaque_census_ast_Param *)syn_alloc(sizeof **t->params.items);
    t->params.items[0]->name = k_empty;
    t->params.items[0]->type_ann = otype(0);
    t->has_ret = 1;
    t->ret_type = otype(0);
    t->metas.len = 1;
    t->metas.items =
        (struct opaque_census_ast_Meta **)syn_alloc(sizeof *t->metas.items);
    t->metas.items[0] =
        (struct opaque_census_ast_Meta *)syn_alloc(sizeof **t->metas.items);
    t->metas.items[0]->name = k_empty;
    t->metas.items[0]->args = oxs();
    t->metas.items[0]->kwargs = okws();
    t->body = every_stmt();
    t->has_body = 1;
    int64_t n = g_next_handle;
    /* 5 + 5 (two Types) + 2 (Meta) + 24 (every Expr) + 35 (every Stmt). */
    TEST_ASSERT_EQUAL_INT64(71, n);

    TEST_ASSERT_TRUE(opaque_census_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    velo_export_err_t err;
    struct opaque_census_List_int hs = opaque_census_collect(arena, t, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(n, hs.len,
                                    "the pass skipped (or doubled) a slot");
    for (int64_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT64_MESSAGE(i, hs.items[i],
                                        "the pass walked a slot out of order "
                                        "or skipped one");
    }
    hand_out_t hand = {0};
    hand_collect(t, &hand);
    TEST_ASSERT_EQUAL_size_t((size_t)n, hand.len);
    free(hand.items);
    velo_export_arena_destroy(arena);
    opaque_census_fini();
    for (size_t i = 0; i < g_nallocs; i++) {
        free(g_allocs[i]);
    }
}

/* ---- the sweep ---------------------------------------------------------- */

typedef struct sweep {
    const velo_astvalue_decls_t *decls;
    size_t programs;      /**< loaded, checked and compared */
    size_t skipped;       /**< failed to load or to check */
    size_t disagreements; /**< programs whose two reports differ */
    size_t misrouted;     /**< programs where a census_impl ran the wrong one */
    size_t routed_tasks;  /**< tasks the velo arm's pass witness counted */
    size_t case_blocks;   /**< lang_cases blocks among `programs` */
    size_t tasks;         /**< tasks the C report saw (ok + declined + …) */
    size_t opaques;       /**< Opaque nodes the C census counted */
    double secs[2];       /**< check_program wall clock: [C, velo] */
    /* the per-task breakdown (cost_one_program) */
    size_t cost_tasks;
    double reflect_hook_secs;  /**< reflect WITH the C hook tallying */
    double reflect_plain_secs; /**< reflect with no hook */
    double to_mirror_secs;     /**< VM value -> the pass's C mirror */
    double collect_secs;       /**< opaque_census_collect (in-copy + walk) */
    double hand_secs;          /**< the hand-written walk, same mirror */
    size_t hand_disagreements; /**< tasks where hand != collect */
} sweep_t;

static bool
reports_agree(const velo_ast_roundtrip_report_t *a,
              const velo_ast_roundtrip_report_t *b, const char *label)
{
    bool same = a->ok == b->ok && a->mismatch == b->mismatch &&
                a->declined == b->declined && a->error == b->error &&
                a->tolerated == b->tolerated &&
                a->census_count == b->census_count;
    /* Both arrays are first-seen ordered; compare as sets of (kind, count). */
    for (size_t i = 0; same && i < a->census_count; i++) {
        bool found = false;
        for (size_t j = 0; j < b->census_count; j++) {
            if (b->census[j].ast_kind == a->census[i].ast_kind) {
                found = b->census[j].count == a->census[i].count;
                break;
            }
        }
        same = found;
    }
    if (!same) {
        fprintf(
            stderr,
            "opaque_census: DISAGREE on %s: C ok/mm/decl/err %zu/%zu/%zu/%zu"
            " velo %zu/%zu/%zu/%zu\n",
            label, a->ok, a->mismatch, a->declined, a->error, b->ok,
            b->mismatch, b->declined, b->error);
        for (size_t i = 0; i < a->census_count; i++) {
            fprintf(stderr, "  C    %s %zu\n",
                    velo_ast_kind_name(a->census[i].ast_kind),
                    a->census[i].count);
        }
        for (size_t i = 0; i < b->census_count; i++) {
            fprintf(stderr, "  velo %s %zu\n",
                    velo_ast_kind_name(b->census[i].ast_kind),
                    b->census[i].count);
        }
    }
    return same;
}

/* The cost baseline's stand-in for ast_roundtrip.c's census hook: the same
 * work per Opaque (bump the kind's count), so "reflect with the hook" minus
 * "reflect without" is what tallying during reflect costs. */
#define TALLY_SLOTS 256 /* > every velo_ast_kind_t; ast.h has no _COUNT */

static void
tally_hook(void *user, velo_ast_kind_t kind)
{
    size_t *counts = (size_t *)user;
    if ((size_t)kind < TALLY_SLOTS) {
        counts[kind]++;
    }
}

/* Time the three stages of the velo path for every top-level TASK_DECL of
 * @p program against the C hook, and check the hand-written walk finds the
 * pass's own handles. Informational numbers; only the hand/pass agreement is
 * an assertion. */
static void
cost_one_program(sweep_t *sw, const velo_ast_node_t *program)
{
    /* check_program inits and finis the library per call; this leg calls
     * the export directly, so it brings its own context up (idempotent). */
    TEST_ASSERT_TRUE(opaque_census_init());
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *task = program->items.items[i];
        if (task->kind != VELO_AST_TASK_DECL || task->mono_clone ||
            task->derived) {
            continue;
        }
        size_t counts[TALLY_SLOTS] = {0};
        for (int hook = 1; hook >= 0; hook--) {
            velo_astvalue_ctx_t ctx;
            velo_astvalue_ctx_init(&ctx);
            ctx.owner_program = program;
            ctx.cur_mod = task->mod_id;
            velo_lang_struct_pool_t spool = {0};
            velo_lang_list_pool_t lpool = {0};
            velo_lang_string_pool_t strpool = {0};
            if (hook) {
                ctx.opaque_census = tally_hook;
                ctx.opaque_census_user = counts;
            }
            velo_lang_cell_t v;
            double t0 = velo_get_monotonic_time();
            bool ok = velo_astvalue_reflect_taskdecl(
                &ctx, sw->decls, &spool, &lpool, &strpool, task, &v);
            double t1 = velo_get_monotonic_time();
            TEST_ASSERT_TRUE(ok);
            if (hook) {
                sw->reflect_hook_secs += t1 - t0;
            } else {
                sw->reflect_plain_secs += t1 - t0;
                velo_export_arena_t *arena = velo_export_arena_create();
                TEST_ASSERT_NOT_NULL(arena);
                velo_exportvalue_ctx_t ev;
                velo_exportvalue_ctx_init(&ev, sw->decls->decl,
                                          VELO_ASTVAL_COUNT, NULL, NULL, NULL,
                                          NULL);
                void *mirror = NULL;
                double t2 = velo_get_monotonic_time();
                TEST_ASSERT_TRUE_MESSAGE(velo_exportvalue_to_mirror(
                                             &ev,
                                             &opaque_census_shape_ast_TaskDecl,
                                             v, arena, &mirror),
                                         ev.err);
                double t3 = velo_get_monotonic_time();
                velo_export_err_t err;
                struct opaque_census_List_int hs = opaque_census_collect(
                    arena, (const struct opaque_census_ast_TaskDecl *)mirror,
                    &err);
                double t4 = velo_get_monotonic_time();
                TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
                hand_out_t hand = {0};
                hand_collect((const struct opaque_census_ast_TaskDecl *)mirror,
                             &hand);
                double t5 = velo_get_monotonic_time();
                sw->to_mirror_secs += t3 - t2;
                sw->collect_secs += t4 - t3;
                sw->hand_secs += t5 - t4;
                sw->cost_tasks++;
                bool same =
                    (size_t)hs.len == hand.len &&
                    (hand.len == 0 || memcmp(hs.items, hand.items,
                                             hand.len * sizeof(int64_t)) == 0);
                if (!same) {
                    sw->hand_disagreements++;
                    fprintf(stderr,
                            "opaque_census: the hand walk found %zu handles, "
                            "the pass %lld, in '%.*s'\n",
                            hand.len, (long long)hs.len, (int)task->text_len,
                            task->text);
                }
                free(hand.items);
                velo_exportvalue_ctx_fini(&ev);
                velo_export_arena_destroy(arena);
            }
            velo_lang_struct_pool_free(&spool);
            velo_lang_list_pool_free(&lpool);
            velo_lang_string_pool_free(&strpool);
            velo_astvalue_ctx_fini(&ctx);
        }
    }
}

/* Load @p file, check it, and compare the two census implementations on it.
 * @p label names it in a disagreement. */
static void
sweep_file(sweep_t *sw, const char *file, const char *label, bool is_case)
{
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (velo_lang_load_file(file, &loaded, &diag) != VELO_SUCCESS) {
        sw->skipped++;
        return;
    }
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        sw->skipped++;
        return;
    }
    velo_ast_roundtrip_report_t rep[2] = {{0}, {0}};
    const velo_ast_roundtrip_census_impl_t impl[2] = {
        VELO_AST_ROUNDTRIP_CENSUS_C, VELO_AST_ROUNDTRIP_CENSUS_VELO};
    for (int k = 0; k < 2; k++) {
        double t0 = velo_get_monotonic_time();
        (void)velo_ast_roundtrip_check_program(loaded.merged, sw->decls, NULL,
                                               NULL, NULL, impl[k], &rep[k]);
        sw->secs[k] += velo_get_monotonic_time() - t0;
    }
    /* ROUTING (gitea #375): the two arms agree on every answer, so only
     * the witnesses can show that each census_impl ran its OWN
     * implementation. rep[0] is the C hook, rep[1] the velo pass. */
    if (rep[0].census_tasks_by_pass != 0 || rep[1].census_tasks_by_hook != 0 ||
        rep[0].census_tasks_by_hook != rep[1].census_tasks_by_pass) {
        fprintf(stderr,
                "opaque_census: MISROUTED on %s: C arm pass/hook %zu/%zu, "
                "velo arm pass/hook %zu/%zu\n",
                label, rep[0].census_tasks_by_pass, rep[0].census_tasks_by_hook,
                rep[1].census_tasks_by_pass, rep[1].census_tasks_by_hook);
        sw->misrouted++;
    }
    sw->routed_tasks += rep[1].census_tasks_by_pass;
    if (!reports_agree(&rep[0], &rep[1], label)) {
        sw->disagreements++;
    }
    sw->programs++;
    if (is_case) {
        sw->case_blocks++;
    } else {
        cost_one_program(sw, loaded.merged);
    }
    sw->tasks += rep[0].ok + rep[0].mismatch + rep[0].declined + rep[0].error;
    for (size_t i = 0; i < rep[0].census_count; i++) {
        sw->opaques += rep[0].census[i].count;
    }
    velo_ast_roundtrip_report_destroy(&rep[0]);
    velo_ast_roundtrip_report_destroy(&rep[1]);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

#if !defined(_WIN32)
static bool
has_velo_suffix(const char *name)
{
    size_t n = strlen(name);
    return n >= 6 && strcmp(name + n - 5, ".velo") == 0;
}

/* Every `<dir>/<name>.velo` (relative to the repo root); with @p recurse,
 * its subdirectories' too (the stdlib: a package is a subdirectory). */
static void
sweep_dir_ex(sweep_t *sw, const char *dir, bool recurse)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", VELO_REPO_ROOT, dir);
    DIR *d = opendir(path);
    if (d == NULL) {
        return; /* bench/ may be absent in a trimmed tree */
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char file[1280];
        char label[1280];
        snprintf(file, sizeof file, "%s/%s", path, ent->d_name);
        snprintf(label, sizeof label, "%s/%s", dir, ent->d_name);
        if (!has_velo_suffix(ent->d_name)) {
            DIR *sub = recurse ? opendir(file) : NULL;
            if (sub != NULL) {
                closedir(sub);
                sweep_dir_ex(sw, label, true);
            }
            continue;
        }
        sweep_file(sw, file, label, false);
    }
    closedir(d);
}

static void
sweep_dir(sweep_t *sw, const char *dir)
{
    sweep_dir_ex(sw, dir, false);
}

/* Every `modules/<name>/<file>.velo`. */
static void
sweep_modules(sweep_t *sw)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/modules", VELO_REPO_ROOT);
    DIR *d = opendir(path);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, path);
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char sub[1280];
        snprintf(sub, sizeof sub, "modules/%s", ent->d_name);
        sweep_dir(sw, sub);
    }
    closedir(d);
}

/* Every `# @case` block of ONE group file @p file (@p shown names it in a
 * label, relative to tests/lang_cases), each written to the cwd as @p tmp —
 * a standalone program (the velo_case_* naming rule of tests/test_velo_load.h,
 * under a name no other binary uses). A block that does not load or check on
 * its own — a rejection case, one that imports a fixture beside it — is
 * skipped, exactly as the sweep skips any program. */
static void
sweep_case_file(sweep_t *sw, const char *file, const char *shown,
                const char *tmp)
{
    FILE *fp = fopen(file, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, file);
    TEST_ASSERT_EQUAL_INT(0, fseek(fp, 0, SEEK_END));
    long size = ftell(fp);
    TEST_ASSERT_TRUE(size >= 0);
    TEST_ASSERT_EQUAL_INT(0, fseek(fp, 0, SEEK_SET));
    char *buf = (char *)calloc((size_t)size + 1, 1);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_size_t((size_t)size, fread(buf, 1, (size_t)size, fp));
    (void)fclose(fp);
    static const char marker[] = "# @case ";
    char *cur = strstr(buf, marker);
    while (cur != NULL) {
        char *name = cur + sizeof marker - 1;
        char *eol = strchr(name, '\n');
        if (eol == NULL) {
            break;
        }
        char *next = strstr(eol, marker);
        /* Only a marker at a LINE HEAD delimits a case. */
        while (next != NULL && next[-1] != '\n') {
            next = strstr(next + 1, marker);
        }
        char *end = next != NULL ? next : eol + strlen(eol);
        char label[512];
        snprintf(label, sizeof label, "lang_cases/%s:%.*s", shown,
                 (int)(eol - name), name);
        FILE *out = fopen(tmp, "wb");
        TEST_ASSERT_NOT_NULL(out);
        size_t blen = (size_t)(end - (eol + 1));
        TEST_ASSERT_EQUAL_size_t(blen, fwrite(eol + 1, 1, blen, out));
        TEST_ASSERT_EQUAL_INT(0, fclose(out));
        sweep_file(sw, tmp, label, true);
        cur = next;
    }
    free(buf);
}

/* Every tests/lang_cases/<group>.velo and every
 * tests/lang_cases/<group>/<name>.velo (a group split by concern into a
 * directory, e.g. codegen/), through sweep_case_file. */
static void
sweep_lang_cases(sweep_t *sw)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/lang_cases", VELO_REPO_ROOT);
    DIR *d = opendir(path);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, path);
    struct dirent *ent;
    const char *tmp = "velo_case_opaque_census_block.velo";
    while ((ent = readdir(d)) != NULL) {
        char file[1280];
        snprintf(file, sizeof file, "%s/%s", path, ent->d_name);
        if (has_velo_suffix(ent->d_name)) {
            sweep_case_file(sw, file, ent->d_name, tmp);
            continue;
        }
        if (ent->d_name[0] == '.') {
            continue;
        }
        DIR *sub = opendir(file);
        if (sub == NULL) {
            continue; /* not a directory group */
        }
        struct dirent *member;
        while ((member = readdir(sub)) != NULL) {
            if (!has_velo_suffix(member->d_name)) {
                continue;
            }
            char mfile[1536];
            char shown[640];
            snprintf(mfile, sizeof mfile, "%s/%s", file, member->d_name);
            snprintf(shown, sizeof shown, "%s/%s", ent->d_name, member->d_name);
            sweep_case_file(sw, mfile, shown, tmp);
        }
        closedir(sub);
    }
    (void)remove(tmp);
    closedir(d);
}
#endif

void
test_the_velo_pass_agrees_with_the_c_census_over_the_corpus(void)
{
#if defined(_WIN32)
    TEST_IGNORE_MESSAGE("the corpus listing uses dirent.h (POSIX)");
#else
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t harness;
    load_decls(&harness, &decls);
    sweep_t sw = {0};
    sw.decls = &decls;
    sweep_dir(&sw, "examples");
    sweep_dir(&sw, "apps-velo");
    sweep_modules(&sw);
    sweep_dir(&sw, "bench");
    sweep_dir_ex(&sw, "src/velo/lang/stdlib", true);
    size_t file_programs = sw.programs;
    sweep_lang_cases(&sw);
    opaque_census_fini();
    fprintf(stderr,
            "opaque_census: %zu programs agree of %zu swept (%zu files + %zu "
            "lang_cases blocks; %zu skipped the front end); %zu tasks, %zu "
            "Opaque nodes\n",
            sw.programs - sw.disagreements, sw.programs, file_programs,
            sw.case_blocks, sw.skipped, sw.tasks, sw.opaques);
    fprintf(stderr,
            "opaque_census: COST (informational) whole round-trip sweep: C "
            "%.3fs, velo %.3fs\n",
            sw.secs[0], sw.secs[1]);
    fprintf(stderr,
            "opaque_census: COST per stage over %zu file tasks: reflect with "
            "the C hook %.4fs vs without %.4fs; velo path: to_mirror %.4fs + "
            "collect %.4fs; hand-written C walk of the same mirror %.4fs\n",
            sw.cost_tasks, sw.reflect_hook_secs, sw.reflect_plain_secs,
            sw.to_mirror_secs, sw.collect_secs, sw.hand_secs);
    TEST_ASSERT_EQUAL_size_t(0, sw.disagreements);
    TEST_ASSERT_EQUAL_size_t(0, sw.hand_disagreements);
    TEST_ASSERT_EQUAL_size_t(0, sw.misrouted);
    TEST_ASSERT_TRUE_MESSAGE(sw.routed_tasks >= 300,
                             "the routing witnesses counted too few tasks");
    /* Not vacuous: the corpus reached the sweep, and both sides counted. */
    TEST_ASSERT_TRUE_MESSAGE(file_programs >= 200,
                             "fewer than 200 corpus files reached the sweep");
    TEST_ASSERT_TRUE_MESSAGE(sw.case_blocks >= 1000,
                             "fewer than 1000 lang_cases blocks reached the "
                             "sweep");
    TEST_ASSERT_TRUE_MESSAGE(sw.opaques >= 400,
                             "fewer than 400 Opaque nodes in the whole corpus");
    TEST_ASSERT_TRUE(sw.cost_tasks >= 300);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&harness);
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_velo_pass_walks_every_slot);
    RUN_TEST(test_the_velo_pass_agrees_with_the_c_census_over_the_corpus);
    return UNITY_END();
}
