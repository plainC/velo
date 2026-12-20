/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_region.c
 * @brief The LONG-LIVED region's stores (docs/memory-management-v3-design.md
 *        §2): which stores into an outer container copy what they store into
 *        the task's long-lived region, so the pass that made the value still
 *        rewinds.
 *
 * A store qualifies by its shape alone (velo_lang_store_long_lived_shape) in
 * a task with a long-lived region (velo_lang_task_ll_region: a REGION ROOT's
 * lives with its arena, a called task's is made per call and adopted by the
 * caller's arena at the call's exit, §2.2). The escape walk admits it
 * (escape.c's chk_store and builtin_call, through escape_store_long_lived),
 * and the exit plan lists the ones inside a rewinding loop, which both
 * backends lower as a copy into the long-lived region, or, for a struct,
 * sum or protocol value the pass did not mint, as a store of the value as it
 * is into a container grown there (docs/mm-v4-design.md T1). The seam is
 * escape_internal.h; the contract is escape.h's.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h" /* a called task's parks */
#include "velo/lang/escape.h"
#include "velo/lang/escape_internal.h"
#include "velo/lang/meta.h" /* velo_lang_meta_is_export, _module_task */
#include "velo/lang/slot.h" /* velo_lang_type_is_extern_handle */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */
#include "velo/types.h"  /* VELO_SUCCESS */

static bool
text_eq(const char *a, uint32_t al, const char *b, uint32_t bl)
{
    return al == bl && (al == 0 || memcmp(a, b, al) == 0);
}

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

/* ---------------------------------------------------- the region root --- */

typedef struct {
    const velo_ast_node_t *task;
    size_t calls;       /* CALLs that resolve to the task */
    size_t spawn_calls; /* ... of them, a SPAWN's own call */
    size_t refs;        /* IDENT / ATTR nodes spelling the task's name */
    size_t callee_refs; /* ... of them, a resolving CALL's callee */
} root_q_t;

static velo_ast_visit_t
root_visit(const velo_ast_node_t *n, void *ctx)
{
    root_q_t *q = ctx;
    const velo_ast_node_t *t = q->task;
    if ((n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) &&
        text_eq(n->text, n->text_len, t->text, t->text_len)) {
        q->refs++;
    }
    if (n->kind == VELO_AST_CALL && n->resolved_decl == t) {
        q->calls++;
        const velo_ast_node_t *callee = n->a;
        if (callee != NULL &&
            (callee->kind == VELO_AST_IDENT || callee->kind == VELO_AST_ATTR) &&
            text_eq(callee->text, callee->text_len, t->text, t->text_len)) {
            q->callee_refs++;
        }
    }
    if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
        n->a->kind == VELO_AST_CALL && n->a->resolved_decl == t) {
        q->spawn_calls++;
    }
    /* Pre-order: a SPAWN is counted before its CALL, a CALL's callee before
     * its IDENT, so a direct call or another reference already answers. */
    return q->calls > q->spawn_calls || q->refs > q->callee_refs
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

/* One top-level task's row of a region-root table: root_q_t's counts, for
 * every task at once, chained by name and by declaration, and
 * velo_lang_task_may_park's and velo_lang_task_may_park_beyond_coop's answers
 * once asked (0 not yet, 1 no, 2 yes): the two fields that change while the
 * table is installed. */
typedef struct {
    root_q_t q;
    int32_t next_by_name;
    int32_t next_by_decl;
    uint8_t may_park;
    uint8_t may_park_beyond_coop;
} roots_row_t;

struct velo_lang_region_roots {
    const velo_ast_node_t *program;
    roots_row_t *rows; /* the program's top-level task declarations */
    size_t nrows;
    int32_t *by_name; /* nbuckets chain heads, -1 empty */
    int32_t *by_decl;
    size_t nbuckets;                      /* a power of two */
    const velo_lang_region_roots_t *prev; /* installed before this one */
    bool installed;
};

/* The table installed on this thread (velo_lang_region_roots_install). */
static VELO_THREAD_LOCAL const velo_lang_region_roots_t *tl_region_roots;

static uint32_t
roots_name_hash(const char *s, uint32_t len)
{
    uint32_t h = 2166136261u; /* FNV-1a */
    for (uint32_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)s[i]) * 16777619u;
    }
    return h;
}

static size_t
roots_decl_slot(const velo_lang_region_roots_t *r, const velo_ast_node_t *d)
{
    uintptr_t h = (uintptr_t)d;
    h ^= h >> 17;
    h *= (uintptr_t)0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
    return (size_t)h & (r->nbuckets - 1);
}

static roots_row_t *
roots_row_of(const velo_lang_region_roots_t *r, const velo_ast_node_t *d)
{
    for (int32_t e = r->by_decl[roots_decl_slot(r, d)]; e >= 0;
         e = r->rows[e].next_by_decl) {
        if (r->rows[e].q.task == d) {
            return &r->rows[e];
        }
    }
    return NULL;
}

/* root_visit, for every row at once: an IDENT or ATTR counts for each task
 * it spells, a CALL and a SPAWN for the task they resolve to. */
static velo_ast_visit_t
roots_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_lang_region_roots_t *r = ctx;
    if (n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) {
        uint32_t h = roots_name_hash(n->text, n->text_len);
        for (int32_t e = r->by_name[h & (r->nbuckets - 1)]; e >= 0;
             e = r->rows[e].next_by_name) {
            const velo_ast_node_t *t = r->rows[e].q.task;
            if (text_eq(n->text, n->text_len, t->text, t->text_len)) {
                r->rows[e].q.refs++;
            }
        }
    }
    roots_row_t *row = n->kind == VELO_AST_CALL && n->resolved_decl != NULL
                           ? roots_row_of(r, n->resolved_decl)
                           : NULL;
    if (row != NULL) {
        const velo_ast_node_t *t = row->q.task;
        const velo_ast_node_t *callee = n->a;
        row->q.calls++;
        if (callee != NULL &&
            (callee->kind == VELO_AST_IDENT || callee->kind == VELO_AST_ATTR) &&
            text_eq(callee->text, callee->text_len, t->text, t->text_len)) {
            row->q.callee_refs++;
        }
    }
    row = n->kind == VELO_AST_SPAWN && n->a != NULL &&
                  n->a->kind == VELO_AST_CALL && n->a->resolved_decl != NULL
              ? roots_row_of(r, n->a->resolved_decl)
              : NULL;
    if (row != NULL) {
        row->q.spawn_calls++;
    }
    return VELO_AST_VISIT_DESCEND;
}

velo_error_code_t
velo_lang_region_roots_create(const velo_ast_node_t *program,
                              velo_lang_region_roots_t **out)
{
    *out = NULL;
    size_t n = program->items.count;
    velo_lang_region_roots_t *r = calloc(1, sizeof *r);
    if (r == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    r->program = program;
    r->nbuckets = 64;
    while (r->nbuckets < n * 2) {
        r->nbuckets *= 2;
    }
    r->rows = calloc(n > 0 ? n : 1, sizeof *r->rows);
    r->by_name = malloc(r->nbuckets * sizeof *r->by_name);
    r->by_decl = malloc(r->nbuckets * sizeof *r->by_decl);
    if (r->rows == NULL || r->by_name == NULL || r->by_decl == NULL) {
        velo_lang_region_roots_destroy(r);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    for (size_t b = 0; b < r->nbuckets; b++) {
        r->by_name[b] = -1;
        r->by_decl[b] = -1;
    }
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *t = program->items.items[i];
        if (t->kind != VELO_AST_TASK_DECL || roots_row_of(r, t) != NULL) {
            continue;
        }
        int32_t e = (int32_t)r->nrows++;
        r->rows[e].q.task = t;
        size_t hn = roots_name_hash(t->text, t->text_len) & (r->nbuckets - 1);
        r->rows[e].next_by_name = r->by_name[hn];
        r->by_name[hn] = e;
        size_t hd = roots_decl_slot(r, t);
        r->rows[e].next_by_decl = r->by_decl[hd];
        r->by_decl[hd] = e;
    }
    (void)velo_ast_visit(program, roots_visit, r);
    *out = r;
    return VELO_SUCCESS;
}

void
velo_lang_region_roots_install(velo_lang_region_roots_t *roots)
{
    if (roots != NULL && !roots->installed) {
        roots->prev = tl_region_roots;
        roots->installed = true;
        tl_region_roots = roots;
    }
}

void
velo_lang_region_roots_destroy(velo_lang_region_roots_t *roots)
{
    if (roots == NULL) {
        return;
    }
    if (roots->installed) {
        assert(tl_region_roots == roots && "installed tables nest");
        tl_region_roots = roots->prev;
    }
    free(roots->rows);
    free(roots->by_name);
    free(roots->by_decl);
    free(roots);
}

/* The largest program whose table answers a Debug build checks by a visit. */
#define ROOTS_CROSSCHECK_MAX 256

/* Is @p task one of @p program's items: the installed table's answer when
 * it is @p program's, else a scan. */
static bool
task_is_top(const velo_ast_node_t *program, const velo_ast_node_t *task)
{
    const velo_lang_region_roots_t *r = tl_region_roots;
    bool top = false;
    if (r != NULL && r->program == program &&
        task->kind == VELO_AST_TASK_DECL) {
        top = roots_row_of(r, task) != NULL;
#ifndef NDEBUG
        bool scanned = false;
        for (size_t i = 0; i < program->items.count && !scanned &&
                           program->items.count <= ROOTS_CROSSCHECK_MAX;
             i++) {
            scanned = program->items.items[i] == task;
        }
        assert(program->items.count > ROOTS_CROSSCHECK_MAX || top == scanned);
#endif
        return top;
    }
    for (size_t i = 0; i < program->items.count && !top; i++) {
        top = program->items.items[i] == task;
    }
    return top;
}

/* task_is_region_root's question, by a visit of the whole program. */
static bool
task_is_region_root_by_visit(const velo_ast_node_t *program,
                             const velo_ast_node_t *task)
{
    bool top = false;
    for (size_t i = 0; i < program->items.count && !top; i++) {
        top = program->items.items[i] == task;
    }
    if (!top) {
        return false; /* a method, or a declaration the walk cannot see */
    }
    root_q_t q = {.task = task};
    (void)velo_ast_visit(program, root_visit, &q);
    return q.calls == q.spawn_calls && q.refs == q.callee_refs;
}

/* Is @p task a REGION ROOT (escape.h's velo_lang_task_ll_region)? The
 * installed table answers for its program; any other asks by a visit. */
static bool
task_is_region_root(const velo_ast_node_t *program, const velo_ast_node_t *task)
{
    if (program == NULL || task == NULL || task->kind != VELO_AST_TASK_DECL ||
        task->b == NULL || task->is_generator ||
        velo_ast_decl_is_generic(task) || velo_lang_meta_is_export(task)) {
        return false;
    }
    const velo_lang_region_roots_t *r = tl_region_roots;
    if (r != NULL && r->program == program) {
        const roots_row_t *row = roots_row_of(r, task);
        bool root = row != NULL && row->q.calls == row->q.spawn_calls &&
                    row->q.refs == row->q.callee_refs;
#ifndef NDEBUG
        /* DEBUG CROSS-CHECK on small programs: the visit agrees, so the tree
         * did not change under the installed table. */
        if (program->items.count <= ROOTS_CROSSCHECK_MAX) {
            assert(root == task_is_region_root_by_visit(program, task));
        }
#endif
        return root;
    }
    return task_is_region_root_by_visit(program, task);
}

/* velo_lang_task_may_park's question, by building @p task's cancel plan;
 * with @p beyond_coop a coop loop's own per-pass yield is not counted. */
static bool
task_may_park_by_plan(const velo_ast_node_t *program,
                      const velo_ast_node_t *task, bool beyond_coop)
{
    velo_lang_cancel_plan_t *cp = NULL;
    if (velo_lang_cancel_plan_create(program, task, &cp) != VELO_SUCCESS) {
        return true;
    }
    bool parks = false;
    for (size_t i = 0; i < cp->n_parks && !parks; i++) {
        parks = cp->parks[i].in_lambda == NULL &&
                !(beyond_coop &&
                  cp->parks[i].kind == VELO_LANG_CANCEL_PARK_COOP_YIELD);
    }
    velo_lang_cancel_plan_destroy(cp);
    return parks;
}

/* The installed table memoizes the answer for its program's top-level
 * tasks; any other ask builds the plan. */
bool
velo_lang_task_may_park(const velo_ast_node_t *program,
                        const velo_ast_node_t *task)
{
    const velo_lang_region_roots_t *r = tl_region_roots;
    roots_row_t *row = r != NULL && r->program == program && task != NULL &&
                               task->kind == VELO_AST_TASK_DECL
                           ? roots_row_of(r, task)
                           : NULL;
    if (row == NULL) {
        return task_may_park_by_plan(program, task, false);
    }
    if (row->may_park == 0) {
        row->may_park = task_may_park_by_plan(program, task, false) ? 2 : 1;
    }
#ifndef NDEBUG
    /* DEBUG CROSS-CHECK on small programs: the plan still agrees, so the
     * tree did not change under the memo. */
    if (program->items.count <= ROOTS_CROSSCHECK_MAX) {
        assert((row->may_park == 2) ==
               task_may_park_by_plan(program, task, false));
    }
#endif
    return row->may_park == 2;
}

bool
velo_lang_task_may_park_beyond_coop(const velo_ast_node_t *program,
                                    const velo_ast_node_t *task)
{
    if (!velo_lang_task_may_park(program, task)) {
        return false;
    }
    const velo_lang_region_roots_t *r = tl_region_roots;
    roots_row_t *row = r != NULL && r->program == program && task != NULL &&
                               task->kind == VELO_AST_TASK_DECL
                           ? roots_row_of(r, task)
                           : NULL;
    if (row == NULL) {
        return task_may_park_by_plan(program, task, true);
    }
    if (row->may_park_beyond_coop == 0) {
        row->may_park_beyond_coop =
            task_may_park_by_plan(program, task, true) ? 2 : 1;
    }
#ifndef NDEBUG
    if (program->items.count <= ROOTS_CROSSCHECK_MAX) {
        assert((row->may_park_beyond_coop == 2) ==
               task_may_park_by_plan(program, task, true));
    }
#endif
    return row->may_park_beyond_coop == 2;
}

/* The method named @p name of struct or protocol @p d, or NULL. */
static const velo_ast_node_t *
decl_method_named(const velo_ast_node_t *d, const char *name, uint32_t len)
{
    for (size_t m = 0; d->b != NULL && m < d->b->items.count; m++) {
        const velo_ast_node_t *md = d->b->items.items[m];
        if (md != NULL && md->kind == VELO_AST_TASK_DECL &&
            text_eq(md->text, md->text_len, name, len)) {
            return md;
        }
    }
    return NULL;
}

/* Does a protocol slot named as @p task have an implementation that may
 * park? Natively every method an async dispatch's switch reaches then runs
 * as a task of its own, @p task included, so no C frame could wrap its
 * region. The switch takes a struct's method by its name and ctypes
 * (codegen_struct.c's struct_provides_slot), not by the protocol's
 * satisfaction, so both tests here go by name: any protocol's slot, any
 * struct's method. */
static bool
method_slot_may_park(const velo_ast_node_t *program,
                     const velo_ast_node_t *task)
{
    bool slot = false;
    for (size_t i = 0; i < program->items.count && !slot; i++) {
        const velo_ast_node_t *pd = program->items.items[i];
        slot = pd != NULL && pd->kind == VELO_AST_PROTOCOL_DECL &&
               decl_method_named(pd, task->text, task->text_len) != NULL;
    }
    for (size_t i = 0; i < program->items.count && slot; i++) {
        const velo_ast_node_t *od = program->items.items[i];
        const velo_ast_node_t *om =
            od != NULL && od->kind == VELO_AST_STRUCT_DECL
                ? decl_method_named(od, task->text, task->text_len)
                : NULL;
        if (om != NULL && om != task && om->b != NULL &&
            velo_lang_task_may_park(program, om)) {
            return true;
        }
    }
    return false;
}

/* Is @p task a method of a non-generic struct among @p program's items that
 * no parking dispatch reaches (method_slot_may_park)? A protocol dispatch or
 * a call naming no region reaches its own name, whose signature carries no
 * region; a direct call on a struct receiver may name `self`'s and its other
 * destinations through its `velo_lld_` entry (velo_lang_ll_call_args), so
 * no dispatch needs a uniform hidden parameter. */
static bool
method_has_call_region(const velo_ast_node_t *program,
                       const velo_ast_node_t *task)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *sd = program->items.items[i];
        if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || sd->b == NULL) {
            continue;
        }
        for (size_t m = 0; m < sd->b->items.count; m++) {
            if (sd->b->items.items[m] == task) {
                return !velo_ast_decl_is_generic(sd) &&
                       !method_slot_may_park(program, task);
            }
        }
    }
    return false;
}

velo_lang_ll_region_t
velo_lang_task_ll_region(const velo_ast_node_t *program,
                         const velo_ast_node_t *task)
{
    if (task_is_region_root(program, task)) {
        return VELO_LANG_LL_TASK;
    }
    if (program == NULL || task == NULL || task->kind != VELO_AST_TASK_DECL ||
        task->b == NULL || task->is_generator ||
        velo_ast_decl_is_generic(task) || velo_lang_meta_is_export(task) ||
        velo_lang_meta_is_module_task(task) ||
        (task->mod_id == 0 && text_eq(task->text, task->text_len, "main", 4))) {
        return VELO_LANG_LL_NONE;
    }
    /* A parking callee runs natively as a child task: its run_fn borrows the
     * region at its first entry and adopts it at its terminate
     * (docs/outer-mutation-rewind-design.md 7.5). */
    return task_is_top(program, task) || method_has_call_region(program, task)
               ? VELO_LANG_LL_CALL
               : VELO_LANG_LL_NONE;
}

/* Can a call name regions for @p task's destination parameters: a per-call
 * task, parking or not? A parking call is natively a hidden spawn, which
 * hands the child the regions its row names (design 7.11). */
static bool
task_takes_ll_dests(const velo_ast_node_t *program, const velo_ast_node_t *task)
{
    return velo_lang_task_ll_region(program, task) == VELO_LANG_LL_CALL;
}

/* ------------------------------------------------------ the store shape --- */

static bool
word_or_str(const velo_lang_type_t *t)
{
    return escape_t_word(t) || tkind(t) == VELO_LT_STRING;
}

/* A value a long-lived store keeps AS IT IS (MM v4 T1,
 * docs/mm-v4-design.md §2): a velo struct, a sum or a protocol value. Only
 * the container's growth (and, natively, a sum or protocol element's cell)
 * goes to the long-lived region. */
static bool
kept_as_is(const velo_lang_type_t *t)
{
    velo_lang_type_kind_t k = tkind(t);
    return (k == VELO_LT_STRUCT && !velo_lang_type_is_extern_handle(t)) ||
           k == VELO_LT_SUM || k == VELO_LT_PROTOCOL;
}

/* An element or value type a long-lived store may keep. */
static bool
ll_value(const velo_lang_type_t *t)
{
    return word_or_str(t) || kept_as_is(t);
}

typedef struct {
    const char *t;
    uint32_t l;
} loop_binds_q_t;

static velo_ast_visit_t
loop_binds_visit(const velo_ast_node_t *n, void *ctx)
{
    const loop_binds_q_t *q = ctx;
    if (n->kind != VELO_AST_FOR && n->kind != VELO_AST_WHILE &&
        n->kind != VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (velo_ast_subtree_writes_name(n, q->t, q->l)) {
        return VELO_AST_VISIT_STOP;
    }
    /* A lambda parameter or a pattern of the same name: velo_ast_subtree_
     * writes_name lists the pattern forms; a lambda's parameters are not a
     * write, so they are asked here. */
    if (n->kind == VELO_AST_LAMBDA) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *p = n->items.items[i];
            if (p != NULL && text_eq(p->text, p->text_len, q->t, q->l)) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Is @p e a read of a velo struct's field (`p.f`; no module member, enum
 * member or reflection, no @extern handle)? */
static bool
field_read(const velo_ast_node_t *e)
{
    return e != NULL && e->kind == VELO_AST_ATTR && e->aux >= -1 &&
           e->a != NULL && tkind(e->a->rtype) == VELO_LT_STRUCT &&
           !velo_lang_type_is_extern_handle(e->a->rtype);
}

/* The name field path @p e (`p.f1...fk`) starts at, or @p e itself when it
 * is no field read. A store through the path keeps into p's region or
 * destination (docs/outer-mutation-rewind-design.md 3.6, S2). */
static const velo_ast_node_t *
path_root(const velo_ast_node_t *e)
{
    while (field_read(e)) {
        e = e->a;
    }
    return e;
}

/* Is @p e a plain name of @p task's own body that nothing inside a loop or
 * a lambda of the body binds or rebinds? Its value then lives as long as
 * the task, and the long-lived region is freed with the task. A parameter
 * qualifies only with @p allow_param and only when it is `mut`: its value
 * is the caller's, which outlives a per-call region adopted by the caller's
 * arena at the call's exit (§2.2). */
bool
escape_root_local(const velo_ast_node_t *task, const velo_ast_node_t *e,
                  bool allow_param)
{
    if (e == NULL || e->kind != VELO_AST_IDENT) {
        return false;
    }
    bool param = false;
    for (size_t i = 0; i < task->items.count && !param; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p != NULL && text_eq(p->text, p->text_len, e->text, e->text_len)) {
            if (!allow_param || p->kind != VELO_AST_PARAM || !p->flag) {
                return false;
            }
            param = true;
        }
    }
    if (!param &&
        !velo_ast_subtree_writes_name(task->b, e->text, e->text_len)) {
        return false; /* a module global, or not a value binding */
    }
    loop_binds_q_t q = {e->text, e->text_len};
    return !velo_ast_visit(task->b, loop_binds_visit, &q);
}

/* `s = s + e` as the parser and the checker stamp it (`s += e` included):
 * the value's `+` spine carries str_append. */
static bool
is_str_self_append(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
           n->b != NULL && n->b->kind == VELO_AST_BINARY &&
           n->b->op == VELO_TOK_PLUS && n->b->str_append;
}

typedef struct {
    const char *t;
    uint32_t l;
    size_t sets; /* bindings of the name that are no self-append */
    bool bad;    /* a loop variable, a pattern, a lambda parameter */
} acc_q_t;

static velo_ast_visit_t
acc_sets_visit(const velo_ast_node_t *n, void *ctx)
{
    acc_q_t *q = ctx;
    bool let =
        n->kind == VELO_AST_LET && text_eq(n->text, n->text_len, q->t, q->l);
    bool set = n->kind == VELO_AST_ASSIGN && n->a != NULL &&
               n->a->kind == VELO_AST_IDENT &&
               text_eq(n->a->text, n->a->text_len, q->t, q->l) &&
               !is_str_self_append(n);
    if (let || set) {
        q->sets++;
    } else if (n->kind == VELO_AST_FOR || n->kind == VELO_AST_COMPREHENSION ||
               n->kind == VELO_AST_CASE || n->kind == VELO_AST_RECV_ARM) {
        q->bad = q->bad || text_eq(n->text, n->text_len, q->t, q->l);
        for (size_t i = 0; n->kind == VELO_AST_FOR && i < n->items.count; i++) {
            const velo_ast_node_t *v = n->items.items[i];
            q->bad = q->bad ||
                     (v != NULL && text_eq(v->text, v->text_len, q->t, q->l));
        }
    } else if ((escape_pattern_binds(n) &&
                text_eq(n->text, n->text_len, q->t, q->l))) {
        q->bad = true;
    } else if (n->kind == VELO_AST_LAMBDA) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *p = n->items.items[i];
            q->bad = q->bad ||
                     (p != NULL && text_eq(p->text, p->text_len, q->t, q->l));
        }
    }
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* A loop or lambda that sets the name (anything but a self-append). */
static velo_ast_visit_t
acc_loop_visit(const velo_ast_node_t *n, void *ctx)
{
    acc_q_t *q = ctx;
    if (n->kind != VELO_AST_FOR && n->kind != VELO_AST_WHILE &&
        n->kind != VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_DESCEND;
    }
    acc_q_t in = {.t = q->t, .l = q->l};
    (void)velo_ast_visit(n, acc_sets_visit, &in);
    q->bad = q->bad || in.bad || in.sets > 0;
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
}

/* Is @p n a self-append `s = s + e` of an ACCUMULATOR of @p task: a `str`
 * name of the body (no parameter) set exactly once outside every loop and
 * lambda and otherwise only appended to? Its appends can then build in the
 * long-lived region: no other write of it can strand an old buffer there. */
static bool
store_is_accumulator_append(const velo_ast_node_t *task,
                            const velo_ast_node_t *n)
{
    const velo_ast_node_t *tgt = n->a;
    if (!is_str_self_append(n) || tgt == NULL || tgt->kind != VELO_AST_IDENT ||
        tkind(tgt->rtype) != VELO_LT_STRING) {
        return false;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p != NULL &&
            text_eq(p->text, p->text_len, tgt->text, tgt->text_len)) {
            return false;
        }
    }
    acc_q_t q = {.t = tgt->text, .l = tgt->text_len};
    (void)velo_ast_visit(task->b, acc_sets_visit, &q);
    if (q.bad || q.sets != 1) {
        return false;
    }
    (void)velo_ast_visit(task->b, acc_loop_visit, &q);
    return !q.bad;
}

/* `xs.append(v)` / `s.add(v)` as the checker leaves a builtin method call:
 * the method's name as an IDENT callee, the receiver as the first item. */
static bool
builtin_method_is(const velo_ast_node_t *task, const velo_ast_node_t *n,
                  const char *name, velo_lang_type_kind_t recv, bool any_elem)
{
    const velo_ast_node_t *callee = n->a;
    if (callee == NULL || callee->kind != VELO_AST_IDENT ||
        n->resolved_decl != NULL || n->items.count != 2 ||
        !text_eq(callee->text, callee->text_len, name,
                 (uint32_t)strlen(name)) ||
        velo_ast_subtree_writes_name(task->b, callee->text, callee->text_len)) {
        return false;
    }
    const velo_ast_node_t *r = n->items.items[0];
    return r != NULL && r->kind != VELO_AST_KWARG && tkind(r->rtype) == recv &&
           (any_elem ? ll_value(r->rtype->elem) : word_or_str(r->rtype->elem));
}

bool
velo_lang_store_long_lived_shape(const velo_ast_node_t *task,
                                 const velo_ast_node_t *n, bool param_receiver)
{
    if (task == NULL || task->b == NULL || n == NULL) {
        return false;
    }
    if (n->kind == VELO_AST_CALL) {
        if (builtin_method_is(task, n, "append", VELO_LT_LIST, true) ||
            builtin_method_is(task, n, "add", VELO_LT_SET, false)) {
            return escape_root_local(task, path_root(n->items.items[0]),
                                     param_receiver);
        }
        return false;
    }
    if (n->kind != VELO_AST_ASSIGN || n->op != VELO_TOK_ASSIGN ||
        n->a == NULL || n->b == NULL) {
        return false;
    }
    const velo_ast_node_t *tgt = n->a;
    if (tgt->kind == VELO_AST_IDENT) {
        return store_is_accumulator_append(task, n);
    }
    const velo_ast_node_t *base = tgt->a;
    if (base == NULL) {
        return false;
    }
    if (tgt->kind == VELO_AST_INDEX) {
        const velo_lang_type_t *dt = base->rtype;
        if (tkind(dt) == VELO_LT_LIST) {
            /* the element only: an index store never grows the list */
            return dt->elem != NULL &&
                   (tkind(dt->elem) == VELO_LT_STRING ||
                    kept_as_is(dt->elem)) &&
                   escape_root_local(task, path_root(base), param_receiver);
        }
        return tkind(dt) == VELO_LT_DICT && word_or_str(dt->key) &&
               ll_value(dt->elem) &&
               escape_root_local(task, path_root(base), param_receiver);
    }
    if (tgt->kind == VELO_AST_ATTR) {
        return tkind(base->rtype) == VELO_LT_STRUCT &&
               !velo_lang_type_is_extern_handle(base->rtype) &&
               (tkind(tgt->rtype) == VELO_LT_STRING ||
                kept_as_is(tgt->rtype)) &&
               escape_root_local(task, path_root(base), param_receiver);
    }
    return false;
}

/* The type of what store @p n (a shape velo_lang_store_long_lived_shape
 * admitted) keeps: the element, the Dict value or the field. */
static const velo_lang_type_t *
store_kept_type(const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *r = n->items.items[0];
        return r->rtype->elem;
    }
    const velo_ast_node_t *tgt = n->a;
    if (tgt->kind == VELO_AST_INDEX) {
        return tgt->a->rtype->elem;
    }
    return tgt->rtype; /* a field, or an accumulator's str */
}

/* The value operand store @p n writes (an `append`'s element, else the
 * assignment's right side). */
static const velo_ast_node_t *
store_value_node(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_CALL ? n->items.items[1] : n->b;
}

bool
velo_lang_value_built_ctor(const velo_ast_node_t *v)
{
    if (v == NULL || v->kind != VELO_AST_CALL || v->a == NULL ||
        v->aux != (int32_t)VELO_AST_CALL_STRUCT_CTOR ||
        !(v->a->kind == VELO_AST_IDENT ||
          (v->a->kind == VELO_AST_ATTR &&
           v->a->aux == VELO_AST_ATTR_MODULE_MEMBER))) {
        return false;
    }
    const velo_ast_node_t *sd = v->resolved_decl;
    return sd != NULL && sd->kind == VELO_AST_STRUCT_DECL &&
           !velo_ast_decl_is_generic(sd) && tkind(v->rtype) == VELO_LT_STRUCT &&
           !velo_lang_type_is_extern_handle(v->rtype);
}

velo_lang_store_keep_t
velo_lang_store_long_lived_keep(const velo_ast_node_t *task,
                                const velo_ast_node_t *n, bool param_receiver)
{
    if (!velo_lang_store_long_lived_shape(task, n, param_receiver)) {
        return VELO_LANG_KEEP_NONE;
    }
    if (!kept_as_is(store_kept_type(n))) {
        return VELO_LANG_KEEP_STR;
    }
    return velo_lang_value_built_ctor(store_value_node(n))
               ? VELO_LANG_KEEP_BUILT
               : VELO_LANG_KEEP_SHARED;
}

bool
velo_lang_store_keeps_record(velo_lang_store_keep_t keep)
{
    return keep == VELO_LANG_KEEP_SHARED || keep == VELO_LANG_KEEP_BUILT;
}

/* The receiver of store @p n (a shape velo_lang_store_long_lived_shape
 * admits): the List or Set of an `append` / `add`, the base of an index or
 * field store; NULL for an accumulator's append. */
static const velo_ast_node_t *
store_receiver(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return NULL;
    }
    if (n->kind == VELO_AST_CALL) {
        return n->items.count == 2 ? n->items.items[0] : NULL;
    }
    if (n->kind != VELO_AST_ASSIGN || n->a == NULL ||
        n->a->kind == VELO_AST_IDENT) {
        return NULL; /* an accumulator's append has no receiver */
    }
    return n->a->a;
}

/* The index of @p task's `mut` parameter that IDENT @p e names, below
 * VELO_LANG_LL_DEST_MAX, else -1. */
static int
mut_param_index(const velo_ast_node_t *task, const velo_ast_node_t *e)
{
    if (task == NULL || e == NULL || e->kind != VELO_AST_IDENT) {
        return -1;
    }
    for (size_t i = 0; i < task->items.count && i < VELO_LANG_LL_DEST_MAX;
         i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM && p->flag &&
            text_eq(p->text, p->text_len, e->text, e->text_len)) {
            return (int)i;
        }
    }
    return -1;
}

int
velo_lang_store_dest_param(const velo_ast_node_t *task,
                           const velo_ast_node_t *n)
{
    if (velo_lang_store_long_lived_keep(task, n, true) == VELO_LANG_KEEP_NONE) {
        return -1;
    }
    return mut_param_index(task, path_root(store_receiver(n)));
}

typedef struct {
    const velo_ast_node_t *task;
    uint16_t dests;
} dests_q_t;

const velo_ast_node_t *
velo_lang_ll_call_args(const velo_ast_node_t *call,
                       const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX])
{
    for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
        args[j] = NULL;
    }
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *callee = call->a;
    const velo_ast_node_t *recv = NULL;
    const velo_ast_node_t *d = call->resolved_decl;
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        /* a method call names a destination only on a struct receiver: a
         * protocol or sum dispatch has one entry per satisfier */
        const velo_ast_node_t *r = callee->a;
        const velo_ast_node_t *sd =
            r != NULL && tkind(r->rtype) == VELO_LT_STRUCT &&
                    !velo_lang_type_is_extern_handle(r->rtype)
                ? r->rtype->sdecl
                : NULL;
        if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
            velo_ast_decl_is_generic(sd) ||
            velo_ast_call_is_field_value(call)) {
            return NULL;
        }
        d = decl_method_named(sd, callee->text, callee->text_len);
        recv = r;
    }
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        velo_ast_decl_is_generic(d)) {
        return NULL;
    }
    size_t off = recv != NULL ? 1u : 0u;
    velo_bind_result_t res = {0};
    char errbuf[96];
    const velo_ast_node_t *at = NULL;
    if (d->items.count < off ||
        velo_ast_bind_call(call, d, off, VELO_AST_BIND_MAX, &res, errbuf,
                           sizeof errbuf, &at) != 0) {
        return NULL;
    }
    if (recv != NULL) {
        args[0] = recv;
    }
    for (int i = 0; i < res.nfixed && (size_t)i + off < VELO_LANG_LL_DEST_MAX;
         i++) {
        const velo_ast_node_t *a = res.fixed[i];
        if (res.fixed_src[i] >= 0 && a != NULL) {
            args[(size_t)i + off] = a->kind == VELO_AST_KWARG ? a->a : a;
        }
    }
    return d;
}

/* Is parameter @p j of @p d a `mut` parameter? */
static bool
param_is_mut(const velo_ast_node_t *d, int j)
{
    const velo_ast_node_t *p =
        (size_t)j < d->items.count ? d->items.items[j] : NULL;
    return p != NULL && p->kind == VELO_AST_PARAM && p->flag;
}

/* Call @p n passes a `mut` parameter of the task (or a field path of one) to
 * a `mut` parameter of a task or method with a body: that callee may keep
 * into it through a destination. */
static void
dests_forwarded(dests_q_t *q, const velo_ast_node_t *n)
{
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d = velo_lang_ll_call_args(n, args);
    for (int i = 0; d != NULL && i < VELO_LANG_LL_DEST_MAX; i++) {
        if (args[i] == NULL || !param_is_mut(d, i)) {
            continue;
        }
        int j = mut_param_index(q->task, path_root(args[i]));
        if (j >= 0) {
            q->dests |= (uint16_t)(1u << j);
        }
    }
}

static velo_ast_visit_t
dests_visit(const velo_ast_node_t *n, void *ctx)
{
    dests_q_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its own C function and frame */
    }
    int i = velo_lang_store_dest_param(q->task, n);
    if (i >= 0) {
        q->dests |= (uint16_t)(1u << i);
    }
    if (n->kind == VELO_AST_CALL) {
        dests_forwarded(q, n);
    }
    return VELO_AST_VISIT_DESCEND;
}

int
velo_lang_ll_dest_source(const velo_ast_node_t *task, const velo_ast_node_t *a,
                         uint16_t dest_params, bool in_pass,
                         bool param_receiver)
{
    a = path_root(a);
    if (task == NULL || task->b == NULL || a == NULL ||
        a->kind != VELO_AST_IDENT) {
        return VELO_LANG_LL_SRC_NONE;
    }
    int q = mut_param_index(task, a);
    if (q >= 0 && ((dest_params >> q) & 1u) != 0) {
        return q;
    }
    return in_pass && escape_root_local(task, a, param_receiver)
               ? VELO_LANG_LL_SRC_OWN
               : VELO_LANG_LL_SRC_NONE;
}

/* How deep velo_lang_ll_recv_carried follows calls passing the struct on. */
#define RECV_CARRIED_DEPTH 8

/* The fields from a carry's root to the struct a parameter holds (field
 * indexes, root outward). */
typedef struct {
    int32_t aux[VELO_LANG_CARRY_PATH_MAX];
    unsigned n;
} rpath_t;

static bool
rpath_eq(const rpath_t *a, const rpath_t *b)
{
    return a->n == b->n &&
           (a->n == 0 || memcmp(a->aux, b->aux, a->n * sizeof a->aux[0]) == 0);
}

/* @p pre followed by the fields of @p e, which is the name s[0..sl) itself
 * or a chain of fields from it: false for anything else or a path past
 * VELO_LANG_CARRY_PATH_MAX. */
static bool
rpath_extend(const rpath_t *pre, const velo_ast_node_t *e, const char *s,
             uint32_t sl, rpath_t *out)
{
    int32_t rev[VELO_LANG_CARRY_PATH_MAX];
    unsigned m = 0;
    while (e != NULL && e->kind == VELO_AST_ATTR) {
        if (e->aux < 0 || pre->n + m == VELO_LANG_CARRY_PATH_MAX) {
            return false;
        }
        rev[m++] = e->aux;
        e = e->a;
    }
    if (e == NULL || e->kind != VELO_AST_IDENT ||
        !text_eq(e->text, e->text_len, s, sl)) {
        return false;
    }
    *out = *pre;
    while (m > 0) {
        out->aux[out->n++] = rev[--m];
    }
    return true;
}

/* Carry @p cy's path (empty for a plain carried field). */
static rpath_t
carry_rpath(const velo_lang_scope_carry_t *cy)
{
    rpath_t p = {.n = 0};
    for (uint32_t i = 0; i < cy->npath && i < VELO_LANG_CARRY_PATH_MAX; i++) {
        p.aux[p.n++] = cy->path[i]->aux;
    }
    return p;
}

typedef struct {
    const velo_ast_node_t *program;
    const velo_lang_scope_carries_t *carries;
    const char *root; /* the carries' struct binding */
    uint32_t root_len;
    const velo_ast_node_t *open[RECV_CARRIED_DEPTH];
    int open_param[RECV_CARRIED_DEPTH];
    rpath_t open_pre[RECV_CARRIED_DEPTH];
    unsigned nopen;
} recv_carried_t;

static bool recv_keeps_carried(recv_carried_t *q, const velo_ast_node_t *d,
                               int j, const rpath_t *pre);

typedef struct {
    recv_carried_t *q;
    const velo_ast_node_t *d;
    int j;       /* the parameter bound to the struct */
    rpath_t pre; /* the fields from the root to it */
    bool bad;
} recv_carried_visit_t;

/* Does the loop carry field @p aux of the struct the path @p p from the
 * root reaches? */
static bool
recv_field_carried(const recv_carried_t *q, const rpath_t *p, int32_t aux)
{
    for (uint32_t i = 0; i < q->carries->count; i++) {
        const velo_lang_scope_carry_t *cy = &q->carries->at[i];
        rpath_t cp = carry_rpath(cy);
        if (cy->field != NULL && cy->field->aux == aux &&
            text_eq(cy->name, cy->len, q->root, q->root_len) &&
            rpath_eq(&cp, p)) {
            return true;
        }
    }
    return false;
}

/* Does the loop carry a field through the path @p p from the root (a
 * leading part of a carried field's path, or all of it)? */
static bool
recv_path_carried(const recv_carried_t *q, const rpath_t *p)
{
    for (uint32_t i = 0; i < q->carries->count; i++) {
        const velo_lang_scope_carry_t *cy = &q->carries->at[i];
        rpath_t cp = carry_rpath(cy);
        if (cy->field != NULL &&
            text_eq(cy->name, cy->len, q->root, q->root_len) && p->n <= cp.n &&
            (p->n == 0 ||
             memcmp(cp.aux, p->aux, p->n * sizeof p->aux[0]) == 0)) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
recv_carried_visit(const velo_ast_node_t *n, void *ctx)
{
    recv_carried_visit_t *v = ctx;
    const velo_ast_node_t *d = v->d;
    const velo_ast_node_t *self = d->items.items[v->j];
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its own frame: no destination */
    }
    if (velo_lang_store_dest_param(d, n) == v->j) {
        /* `p. ... .f = v` of a carried field, and nothing else */
        const velo_ast_node_t *t = n->kind == VELO_AST_ASSIGN ? n->a : NULL;
        rpath_t p;
        v->bad = t == NULL || t->kind != VELO_AST_ATTR || t->aux < 0 ||
                 !escape_t_text(t->rtype) ||
                 !rpath_extend(&v->pre, t->a, self->text, self->text_len, &p) ||
                 !recv_field_carried(v->q, &p, t->aux);
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d2 = !v->bad && n->kind == VELO_AST_CALL
                                    ? velo_lang_ll_call_args(n, args)
                                    : NULL;
    uint16_t dests = 0;
    for (int j = 0; d2 != NULL && j < VELO_LANG_LL_DEST_MAX && !v->bad; j++) {
        const velo_ast_node_t *a = path_root(args[j]);
        if (a == NULL || a->kind != VELO_AST_IDENT ||
            !text_eq(a->text, a->text_len, self->text, self->text_len)) {
            continue;
        }
        if (dests == 0) {
            dests = velo_lang_task_ll_dests(v->q->program, d2);
        }
        if (((dests >> j) & 1u) == 0) {
            continue;
        }
        /* only the parameter itself, or a path of it toward a carried
         * field, is passed on, to the same test */
        rpath_t p;
        v->bad =
            !rpath_extend(&v->pre, args[j], self->text, self->text_len, &p) ||
            !recv_path_carried(v->q, &p) ||
            !recv_keeps_carried(v->q, d2, j, &p);
    }
    return v->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* Is every destination store callee @p d makes through its parameter @p j
 * (the struct path @p pre from the root reaches; and through each call
 * passing it on) a store of a carried field? A call back into a callee
 * being checked is judged by that check. */
static bool
recv_keeps_carried(recv_carried_t *q, const velo_ast_node_t *d, int j,
                   const rpath_t *pre)
{
    if (d == NULL || d->b == NULL || j < 0 || (size_t)j >= d->items.count) {
        return false;
    }
    for (unsigned i = 0; i < q->nopen; i++) {
        if (q->open[i] == d && q->open_param[i] == j &&
            rpath_eq(&q->open_pre[i], pre)) {
            return true;
        }
    }
    if (q->nopen == RECV_CARRIED_DEPTH) {
        return false;
    }
    q->open_param[q->nopen] = j;
    q->open_pre[q->nopen] = *pre;
    q->open[q->nopen++] = d;
    recv_carried_visit_t v = {
        .q = q, .d = d, .j = j, .pre = *pre, .bad = false};
    (void)velo_ast_visit(d->b, recv_carried_visit, &v);
    q->nopen--;
    return !v.bad;
}

bool
velo_lang_ll_recv_carried(const velo_ast_node_t *program,
                          const velo_ast_node_t *call, int j,
                          const velo_lang_scope_carries_t *carries)
{
    if (carries == NULL || call == NULL || call->kind != VELO_AST_CALL ||
        j < 0 || j >= VELO_LANG_LL_DEST_MAX) {
        return false;
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d = velo_lang_ll_call_args(call, args);
    const velo_ast_node_t *r = path_root(args[j]);
    if (d == NULL || r == NULL || r->kind != VELO_AST_IDENT) {
        return false;
    }
    recv_carried_t q = {.program = program,
                        .carries = carries,
                        .root = r->text,
                        .root_len = r->text_len};
    const rpath_t none = {.n = 0};
    rpath_t pre;
    return rpath_extend(&none, args[j], r->text, r->text_len, &pre) &&
           recv_path_carried(&q, &pre) && recv_keeps_carried(&q, d, j, &pre);
}

uint16_t
velo_lang_task_ll_dests(const velo_ast_node_t *program,
                        const velo_ast_node_t *task)
{
    bool any_mut = false;
    for (size_t i = 0; task != NULL && i < task->items.count &&
                       i < VELO_LANG_LL_DEST_MAX && !any_mut;
         i++) {
        const velo_ast_node_t *p = task->items.items[i];
        any_mut = p != NULL && p->kind == VELO_AST_PARAM && p->flag;
    }
    if (!any_mut || !task_takes_ll_dests(program, task)) {
        return 0;
    }
    dests_q_t q = {.task = task};
    (void)velo_ast_visit(task->b, dests_visit, &q);
    return q.dests;
}

/* ------------------------------------------------------- the walk's ask --- */

/* How deep ctor_built follows constructors nested in arguments. */
#define ESCAPE_BUILT_DEPTH 8

static bool ctor_built(const frame_t *f, const velo_ast_node_t *v,
                       unsigned depth);

/* Can argument @p a of a BUILT constructor go into its field of type @p ft
 * (MM v4 T2, docs/mm-v4-design.md §2): a word is stored, a `str` field's
 * value (a nullable `str | None` too) is copied into the region, a value the
 * pass did not mint (no CLS_FRESH) is shared, and a nested constructor into a
 * struct, sum or protocol field (stored inline, no cell) is built there too?
 * Anything else the pass minted (a fresh list, a fresh optional) refuses. */
static bool
built_arg_ok(const frame_t *f, const velo_lang_type_t *ft,
             const velo_ast_node_t *a, unsigned depth)
{
    if (a == NULL || a->kind == VELO_AST_KWARG) {
        return false;
    }
    if (escape_t_word(ft) || tkind(ft) == VELO_LT_STRING) {
        return true;
    }
    if ((escape_ecls(f, a) & CLS_FRESH) == 0) {
        return true;
    }
    return kept_as_is(ft) && ctor_built(f, a, depth + 1);
}

/* Can constructor @p v be built in the region (velo_lang_value_built_ctor,
 * every supplied argument built_arg_ok, every omitted field's DEFAULT a word,
 * a `str` (copied) or `None`)? A non-leaf default (`items: List[int] = []`)
 * would be minted in scratch, so it refuses (no long-lived list pool yet). */
static bool
ctor_built(const frame_t *f, const velo_ast_node_t *v, unsigned depth)
{
    if (depth > ESCAPE_BUILT_DEPTH || !velo_lang_value_built_ctor(v)) {
        return false;
    }
    const velo_ast_node_t *sd = v->resolved_decl;
    if (v->items.count > sd->items.count) {
        return false;
    }
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *fd = sd->items.items[i];
        if (fd == NULL || fd->kind != VELO_AST_FIELD) {
            return false;
        }
        if (i < v->items.count) {
            if (!built_arg_ok(f, fd->rtype, v->items.items[i], depth)) {
                return false;
            }
        } else if (fd->b == NULL || !(escape_t_word(fd->rtype) ||
                                      tkind(fd->rtype) == VELO_LT_STRING ||
                                      fd->b->kind == VELO_AST_NONE)) {
            return false;
        }
    }
    return true;
}

/* Does store @p n's value, as frame @p f classes it, suit its keep: for
 * @c VELO_LANG_KEEP_SHARED, a value no part of which the pass minted (no
 * CLS_FRESH), so storing it as it is outlives the rewind (MM v4 T1); for
 * @c VELO_LANG_KEEP_BUILT, a constructor ctor_built admits (T2; a per-call
 * region and a destination build it in theirs, slice C)? A `str` or word
 * keep copies. */
static bool
store_value_kept(const frame_t *f, const velo_ast_node_t *n)
{
    if (!kept_as_is(store_kept_type(n))) {
        return true;
    }
    const velo_ast_node_t *v = store_value_node(n);
    if (v == NULL) {
        return false;
    }
    if (velo_lang_value_built_ctor(v)) {
        return ctor_built(f, v, 0);
    }
    return (escape_ecls(f, v) & CLS_FRESH) == 0;
}

/* The scope task's long-lived region, asked once per walk. */
static velo_lang_ll_region_t
escape_scope_region(ctx_t *c)
{
    if (c->ll_region == 0) {
        c->ll_region =
            (unsigned char)(1 + velo_lang_task_ll_region(c->prog, c->task));
    }
    return (velo_lang_ll_region_t)(c->ll_region - 1);
}

/* Is parameter @p p of @p task written anywhere in its body? A destination
 * parameter is never rebound, so what a store through it reaches is the
 * caller's argument. */
static bool
param_rebound(const velo_ast_node_t *task, const velo_ast_node_t *p)
{
    return velo_ast_subtree_writes_name(task->b, p->text, p->text_len);
}

uint16_t
escape_frame_lldest(const velo_ast_node_t *d, uint16_t lldest)
{
    for (size_t i = 0;
         lldest != 0 && i < d->items.count && i < VELO_LANG_LL_DEST_MAX; i++) {
        if (((lldest >> i) & 1u) != 0 && param_rebound(d, d->items.items[i])) {
            lldest = (uint16_t)(lldest & ~(1u << i));
        }
    }
    return lldest;
}

/* Can a call name regions for @p d's destinations (task_takes_ll_dests),
 * memoised in @p c? */
static bool
ll_call_memo(ctx_t *c, const velo_ast_node_t *d)
{
    for (unsigned i = 0; i < c->n_ll_calls && i < ESCAPE_LL_CALL_MEMO; i++) {
        if (c->ll_calls[i].decl == d) {
            return c->ll_calls[i].per_call;
        }
    }
    bool per_call = task_takes_ll_dests(c->prog, d);
    unsigned at = c->n_ll_calls++ % ESCAPE_LL_CALL_MEMO;
    c->ll_calls[at].decl = d;
    c->ll_calls[at].per_call = per_call;
    return per_call;
}

uint16_t
escape_call_lldest(ctx_t *c, const frame_t *f, const velo_ast_node_t *n,
                   const velo_ast_node_t *d)
{
    if (c->kind != VELO_LANG_SCOPE_ITERATION || d == NULL ||
        d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        (!f->scope && f->lldest == 0)) {
        return 0;
    }
    /* the same binding the exit plan reads (its ll_calls): a dispatch's
     * target is not the call's own callee, so it is named nothing */
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    if (velo_lang_ll_call_args(n, args) != d) {
        return 0;
    }
    uint16_t m = 0;
    for (int i = 0; i < VELO_LANG_LL_DEST_MAX; i++) {
        const velo_ast_node_t *arg = args[i];
        const velo_ast_node_t *a = path_root(arg);
        if (arg == NULL || !param_is_mut(d, i) || a == NULL ||
            a->kind != VELO_AST_IDENT) {
            continue;
        }
        /* a field path names its root's region only while no container on
         * it was minted in the pass (a belt, as store_path_outer's; the
         * plan names the root's region regardless, which only keeps the
         * value longer) */
        if (a != arg && (escape_ecls(f, arg) & CLS_FRESH) != 0) {
            continue;
        }
        bool dest = false;
        if (f->scope) {
            /* the scope's own root local, or its own `mut` parameter in a
             * per-call task (its destination, or its own region): the
             * region is asked only for such an argument */
            if (escape_root_local(c->task, a, true)) {
                velo_lang_ll_region_t region = escape_scope_region(c);
                dest =
                    region != VELO_LANG_LL_NONE &&
                    escape_root_local(c->task, a, region == VELO_LANG_LL_CALL);
            }
        } else {
            int j = mut_param_index(f->decl, a);
            dest = j >= 0 && ((f->lldest >> j) & 1u) != 0;
        }
        if (dest) {
            m |= (uint16_t)(1u << i);
        }
    }
    return m != 0 && ll_call_memo(c, d) ? m : 0;
}

/* Does store @p n's receiver path (the container a field path `p.f...`
 * reaches) hold nothing the pass minted? A plain name answers yes. A
 * defensive belt: a path's root is a root local or a `mut` parameter, which
 * classes OUTER, and a field read classes as its base. */
static bool
store_path_outer(const frame_t *f, const velo_ast_node_t *n)
{
    const velo_ast_node_t *r = store_receiver(n);
    return r == NULL || path_root(r) == r ||
           (escape_ecls(f, r) & CLS_FRESH) == 0;
}

bool
escape_store_long_lived(ctx_t *c, const frame_t *f, const velo_ast_node_t *n)
{
    if (c->kind != VELO_LANG_SCOPE_ITERATION) {
        return false;
    }
    if (!f->scope) {
        /* a store in a per-call callee through a destination parameter
         * keeps into the scope's region (MM v4 slice C) */
        int i = f->lldest != 0 ? velo_lang_store_dest_param(f->decl, n) : -1;
        return i >= 0 && ((f->lldest >> i) & 1u) != 0 &&
               store_path_outer(f, n) && store_value_kept(f, n);
    }
    if (!velo_lang_store_long_lived_shape(c->task, n, true)) {
        return false;
    }
    velo_lang_ll_region_t region = escape_scope_region(c);
    bool dest = region == VELO_LANG_LL_CALL /* `mut` params (W2) */
                || (region == VELO_LANG_LL_TASK &&
                    velo_lang_store_long_lived_shape(c->task, n, false));
    return dest && store_path_outer(f, n) && store_value_kept(f, n);
}
