/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The shared fault-site plan. Design:
 * docs/convergence-root-cause-design.md §5; the rule, the rows and the
 * readers are fault_plan.h's.
 *
 * HOW IT IS BUILT. No walker of its own: velo_lang_plan_walk (cancel_plan.c,
 * plan_walk.h) walks the body exactly as the cancel and exit plans do and
 * reports every statement (before its children), every head and every
 * lambda with the statement in force as its owner. The row's answer is
 * computed right there — the only state it needs is the owner's row, which
 * was appended before it. */

#include "velo/lang/fault_plan.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/plan_walk.h"
#include "velo/lang/prelude.h" /* velo_prelude_declares */
#include "velo/lang/token.h"

static const char *const g_site_ids[VELO_LANG_FAULT_SITE_KIND_COUNT] = {
    [VELO_LANG_FAULT_SITE_STMT] = "stmt",
    [VELO_LANG_FAULT_SITE_HEAD] = "head",
    [VELO_LANG_FAULT_SITE_LAMBDA] = "lambda",
};

const char *
velo_lang_fault_site_kind_id(velo_lang_fault_site_kind_t kind)
{
    return (unsigned)kind < VELO_LANG_FAULT_SITE_KIND_COUNT ? g_site_ids[kind]
                                                            : "?";
}

/* ------------------------------------------------------- the builder --- */

typedef struct {
    velo_lang_fault_plan_t *plan;
    size_t cap;
    bool oom;
} fp_t;

/* ---- the find index: node pointer -> row, open addressing ----------- */

#define FP_EMPTY UINT32_MAX

static size_t
fp_hash(const velo_ast_node_t *node, size_t cap)
{
    uintptr_t h = (uintptr_t)node;
    h ^= h >> 17;
    h *= (uintptr_t)0x9E3779B1u;
    h ^= h >> 13;
    return (size_t)h & (cap - 1);
}

/* The row index of @p node, or FP_EMPTY. FIRST ROW WINS, and the walk
 * reports each node once (a statement once, a head node is never a
 * statement node, a defer body is walked once, an `elif` passes cp_stmt
 * once), so a node has exactly one row — the same answer the earlier
 * linear scan gave (review). */
static uint32_t
fp_index_find(const velo_lang_fault_plan_t *p, const velo_ast_node_t *node)
{
    if (p->index_cap == 0) {
        return FP_EMPTY;
    }
    for (size_t i = fp_hash(node, p->index_cap);;
         i = (i + 1) & (p->index_cap - 1)) {
        uint32_t r = p->index[i];
        if (r == FP_EMPTY) {
            return FP_EMPTY;
        }
        if (p->sites[r].node == node) {
            return r;
        }
    }
}

static void
fp_index_put(velo_lang_fault_plan_t *p, uint32_t row)
{
    for (size_t i = fp_hash(p->sites[row].node, p->index_cap);;
         i = (i + 1) & (p->index_cap - 1)) {
        if (p->index[i] == FP_EMPTY) {
            p->index[i] = row;
            return;
        }
    }
}

/* Keep the load under a half: grow (rebuilding from the rows) before the
 * row that would cross it is inserted. */
static bool
fp_index_grow(velo_lang_fault_plan_t *p, size_t rows)
{
    if (p->index_cap > 2 * rows) {
        return true;
    }
    size_t nc = p->index_cap == 0 ? 64 : p->index_cap * 2;
    while (nc <= 2 * rows) {
        nc *= 2;
    }
    uint32_t *ni = (uint32_t *)malloc(nc * sizeof *ni);
    if (ni == NULL) {
        return false;
    }
    memset(ni, 0xFF, nc * sizeof *ni); /* every slot FP_EMPTY */
    free(p->index);
    p->index = ni;
    p->index_cap = nc;
    for (uint32_t r = 0; r < p->n_sites; r++) {
        fp_index_put(p, r);
    }
    return true;
}

/* The blame of @p owner's row (the statement in force), or NULL at the
 * body's top. The owner was reported before anything it contains, so its
 * row is already indexed. */
static const velo_ast_node_t *
fp_owner_blame(const fp_t *f, const velo_ast_node_t *owner)
{
    if (owner == NULL) {
        return NULL;
    }
    uint32_t r = fp_index_find(f->plan, owner);
    return r != FP_EMPTY ? f->plan->sites[r].blame : NULL;
}

/* The `timeout` arm whose duration @p head is, when @p owner is a `select`
 * and the arm carries a position; else NULL. A timeout arm reads like a
 * statement of its own (`timeout <ms>:` on its own line, as an `elif` does),
 * so its duration's fault names that arm, not the `select` above it (DEC-546-4
 * (a): the operand's own statement). A case arm's future is a plain name (the
 * checker's select_operand_is_name) and cannot fault, so it keeps the
 * `select`'s position. */
static const velo_ast_node_t *
fp_timeout_arm_of(const velo_ast_node_t *head, const velo_ast_node_t *owner)
{
    if (owner == NULL || owner->kind != VELO_AST_SELECT) {
        return NULL;
    }
    for (size_t i = 0; i < owner->items.count; i++) {
        const velo_ast_node_t *arm = owner->items.items[i];
        if (arm != NULL && arm->kind == VELO_AST_TIMEOUT && arm->a == head &&
            arm->line > 0) {
            return arm;
        }
    }
    return NULL;
}

/* THE POSITION RULE, one row at a time (fault_plan.h). */
static void
fp_on_site(void *ctx, velo_lang_plan_site_kind_t kind,
           const velo_ast_node_t *node, const velo_ast_node_t *owner,
           const velo_ast_node_t *armed)
{
    fp_t *f = (fp_t *)ctx;
    velo_lang_fault_plan_t *p = f->plan;
    if (f->oom) {
        return;
    }
    if (!fp_index_grow(p, p->n_sites + 1)) {
        f->oom = true;
        return;
    }
    if (p->n_sites == f->cap) {
        size_t nc = f->cap == 0 ? 32 : f->cap * 2;
        velo_lang_fault_site_t *na =
            (velo_lang_fault_site_t *)realloc(p->sites, nc * sizeof *na);
        if (na == NULL) {
            f->oom = true;
            return;
        }
        p->sites = na;
        f->cap = nc;
    }
    velo_lang_fault_site_t row = {.node = node, .owner = owner, .armed = armed};
    switch (kind) {
    case VELO_LANG_PLAN_SITE_STMT:
        /* Its own start; a position-less (synthesized) statement reports
         * the statement the source shows (corollary 3). */
        row.kind = VELO_LANG_FAULT_SITE_STMT;
        row.blame = node->line > 0 ? node : fp_owner_blame(f, owner);
        break;
    case VELO_LANG_PLAN_SITE_HEAD:
        /* The statement's, never an arm's or the caller's (corollary 1) —
         * except a `select` TIMEOUT arm's duration, which blames its own
         * `timeout` arm (fp_timeout_arm_of, DEC-546-4). */
        row.kind = VELO_LANG_FAULT_SITE_HEAD;
        row.blame = fp_timeout_arm_of(node, owner);
        if (row.blame == NULL) {
            row.blame = fp_owner_blame(f, owner);
        }
        break;
    case VELO_LANG_PLAN_SITE_LAMBDA:
        /* The calling statement, at run time (corollary 2). */
        row.kind = VELO_LANG_FAULT_SITE_LAMBDA;
        row.blame = NULL;
        break;
    }
    p->sites[p->n_sites++] = row;
    /* The row number fits: UINT32_MAX is FP_EMPTY, and no body comes
     * within orders of magnitude of 4G sites. */
    fp_index_put(p, (uint32_t)(p->n_sites - 1));
}

/* The walk requires an escape sink; this plan has no use for escapes. */
static void
fp_on_escape(void *ctx, const velo_lang_plan_escape_t *esc)
{
    (void)ctx;
    (void)esc;
}

void
velo_lang_fault_plan_destroy(velo_lang_fault_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    free(plan->sites);
    free(plan->index);
    free(plan);
}

static velo_error_code_t
fp_build(const velo_ast_node_t *program, const velo_ast_node_t *decl,
         velo_lang_fault_plan_t **out)
{
    velo_lang_fault_plan_t *plan =
        (velo_lang_fault_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->decl = decl;
    plan->frameless = velo_prelude_declares(program, decl);
    fp_t f = {.plan = plan};
    /* No park census and no loop table: positions depend on neither. */
    velo_error_code_t rc = velo_lang_plan_walk(decl, NULL, fp_on_escape, NULL,
                                               fp_on_site, NULL, &f);
    if (rc != VELO_SUCCESS || f.oom) {
        velo_lang_fault_plan_destroy(plan);
        return rc != VELO_SUCCESS ? rc : VELO_ERROR_OUT_OF_MEMORY;
    }
    *out = plan;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_fault_plan_create(const velo_ast_node_t *program,
                            const velo_ast_node_t *decl,
                            velo_lang_fault_plan_t **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    if (decl == NULL || out == NULL || decl->kind != VELO_AST_TASK_DECL ||
        decl->b == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    return fp_build(program, decl, out);
}

const velo_lang_fault_site_t *
velo_lang_fault_plan_find(const velo_lang_fault_plan_t *plan,
                          const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return NULL;
    }
    uint32_t r = fp_index_find(plan, node);
    return r != FP_EMPTY ? &plan->sites[r] : NULL;
}

/* --------------------------------------------------------- the trace --- */

static void
fp_print_decl_name(const velo_ast_node_t *owner, const velo_ast_node_t *decl,
                   FILE *out)
{
    if (owner != NULL) {
        fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
    }
    fprintf(out, "%.*s", (int)decl->text_len, decl->text);
}

void
velo_lang_fault_plan_print(const velo_lang_fault_plan_t *plan,
                           const velo_ast_node_t *owner, FILE *out)
{
    if (plan == NULL || out == NULL) {
        return;
    }
    const velo_ast_node_t *d = plan->decl;
    fprintf(out, "fault-plan: ");
    fp_print_decl_name(owner, d, out);
    fprintf(out, "@%u: %zu site%s\n", d->line, plan->n_sites,
            plan->n_sites == 1 ? "" : "s");
    for (size_t i = 0; i < plan->n_sites; i++) {
        const velo_lang_fault_site_t *s = &plan->sites[i];
        fprintf(out, "site: ");
        fp_print_decl_name(owner, d, out);
        fprintf(out, "@%u:%u %s", s->node->line, s->node->col,
                velo_lang_fault_site_kind_id(s->kind));
        if (s->kind == VELO_LANG_FAULT_SITE_HEAD && s->owner != NULL) {
            fprintf(out, " of %u:%u", s->owner->line, s->owner->col);
        }
        if (s->blame != NULL) {
            fprintf(out, ": %u:%u\n", s->blame->line, s->blame->col);
        } else {
            fprintf(out, ": none\n");
        }
    }
}

static bool
fp_traceable(const velo_ast_node_t *d)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           d->mod_id == 0 && !velo_ast_decl_is_generic(d);
}

static bool
fp_trace_one(const velo_ast_node_t *program, const velo_ast_node_t *owner,
             const velo_ast_node_t *d, FILE *out)
{
    velo_lang_fault_plan_t *plan = NULL;
    if (fp_build(program, d, &plan) != VELO_SUCCESS) {
        return false;
    }
    velo_lang_fault_plan_print(plan, owner, out);
    velo_lang_fault_plan_destroy(plan);
    return true;
}

size_t
velo_lang_fault_plan_trace(const velo_ast_node_t *program, FILE *out)
{
    if (program == NULL || out == NULL) {
        return 0;
    }
    size_t count = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (fp_traceable(d)) {
            ok = fp_trace_one(program, NULL, d, out);
            count++;
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->mod_id == 0 && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; ok && j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (fp_traceable(m)) {
                    ok = fp_trace_one(program, d, m, out);
                    count++;
                }
            }
        }
    }
    return ok ? count : (size_t)-1;
}

/* A BINARY operator that cannot latch on scalar operands: a comparison, a
 * logical, or wrapping + - * (int_ops.h). */
static bool
fp_binary_op_total(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_LT:
    case VELO_TOK_GT:
    case VELO_TOK_LE:
    case VELO_TOK_GE:
    case VELO_TOK_EQ:
    case VELO_TOK_NE:
    case VELO_TOK_PLUS:
    case VELO_TOK_MINUS:
    case VELO_TOK_STAR:
    case VELO_TOK_KW_AND:
    case VELO_TOK_KW_OR:
        return true;
    default:
        return false;
    }
}

bool
velo_lang_fault_expr_cannot_fault(const velo_ast_node_t *e,
                                  velo_lang_fault_tclass_fn tclass)
{
    if (e == NULL) {
        return false;
    }
    switch (e->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_DURATION: /* `50ms`: a whole-ms int constant */
        return true;
    case VELO_AST_UNARY:
        return e->op == VELO_TOK_KW_NOT &&
               velo_lang_fault_expr_cannot_fault(e->a, tclass);
    case VELO_AST_BINARY:
        /* The rule is a conjunction over the nodes, so a flat chain's left
         * spine is looped rather than recursed: no C-stack frame per term. */
        for (; e != NULL && e->kind == VELO_AST_BINARY; e = e->a) {
            if (!fp_binary_op_total(e->op) ||
                tclass(e->a) != VELO_LANG_FAULT_TCLASS_SCALAR ||
                tclass(e->b) != VELO_LANG_FAULT_TCLASS_SCALAR ||
                !velo_lang_fault_expr_cannot_fault(e->b, tclass)) {
                return false;
            }
        }
        /* e is the chain's non-BINARY (or NULL) bottom. */
        return velo_lang_fault_expr_cannot_fault(e, tclass);
    default:
        return false;
    }
}

/* A scalar value that cannot fault. */
static bool
fp_scalar_cannot_fault(const velo_ast_node_t *v,
                       velo_lang_fault_tclass_fn tclass)
{
    return v != NULL && tclass(v) == VELO_LANG_FAULT_TCLASS_SCALAR &&
           velo_lang_fault_expr_cannot_fault(v, tclass);
}

/* Storing @p v into a slot of class @p target cannot fault: a scalar into a
 * scalar, or a handle NAME into a handle (a pointer copy). */
static bool
fp_store_cannot_fault(velo_lang_fault_tclass_t target, const velo_ast_node_t *v,
                      velo_lang_fault_tclass_fn tclass)
{
    switch (target) {
    case VELO_LANG_FAULT_TCLASS_SCALAR:
        return fp_scalar_cannot_fault(v, tclass);
    case VELO_LANG_FAULT_TCLASS_HANDLE:
        return v != NULL && v->kind == VELO_AST_IDENT &&
               tclass(v) == VELO_LANG_FAULT_TCLASS_HANDLE;
    default:
        return false;
    }
}

bool
velo_lang_fault_stmt_may_fault(const velo_ast_node_t *stmt,
                               velo_lang_fault_tclass_fn tclass)
{
    if (stmt == NULL) {
        return true;
    }
    switch (stmt->kind) {
    case VELO_AST_PASS:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        return false;
    case VELO_AST_DEL:
        return true; /* a missing key faults, as the read `d[k]` does */
    case VELO_AST_IF:
    case VELO_AST_WHILE:
        return !velo_lang_fault_expr_cannot_fault(stmt->a, tclass);
    case VELO_AST_RETURN:
        return stmt->a != NULL && !fp_scalar_cannot_fault(stmt->a, tclass);
    case VELO_AST_LET:
        if (stmt->b == NULL) {
            return true;
        }
        return !fp_store_cannot_fault(
            tclass(stmt->a != NULL ? stmt->a : stmt->b), stmt->b, tclass);
    case VELO_AST_ASSIGN:
        if (stmt->a == NULL || stmt->a->kind != VELO_AST_IDENT) {
            return true;
        }
        switch (stmt->op) {
        case VELO_TOK_ASSIGN:
            return !fp_store_cannot_fault(tclass(stmt->a), stmt->b, tclass);
        case VELO_TOK_PLUSEQ:
        case VELO_TOK_MINUSEQ:
        case VELO_TOK_STAREQ:
            return tclass(stmt->a) != VELO_LANG_FAULT_TCLASS_SCALAR ||
                   !fp_scalar_cannot_fault(stmt->b, tclass);
        default:
            return true;
        }
    default:
        /* a `for` too: its iterable, and each Dict / Set step
         * (velo_lang_fault_for_step_may_fault) */
        return true;
    }
}

bool
velo_lang_fault_for_step_may_fault(const velo_ast_node_t *stmt,
                                   velo_lang_fault_tclass_fn tclass)
{
    return stmt != NULL && stmt->kind == VELO_AST_FOR && stmt->b != NULL &&
           tclass(stmt->b) == VELO_LANG_FAULT_TCLASS_KEYED;
}
