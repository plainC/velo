/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_refusal_walk.c
 * @brief C backend: which structs copy only through the run-time refusal.
 *
 * DEC-ND-6 (docs/native-declines-design.md section 9): a protocol satisfier
 * holding a File / Socket (or, on a channel element, a Chan / shared
 * collection) crosses when its copy is preceded by the per-value check. The
 * copy walk itself, with the refusal mode it reads, is
 * codegen_native_boundary.c; this file asks it under that mode.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h> /* realloc, free: the refusal memo */

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t */
#include "velo/lang/codegen_refusal_walk_internal.h"
#include "velo/lang/codegen_types_internal.h"

#include "typecheck_internal.h" /* struct_satisfies_protocol: the checker's rule */

/* The answers struct_decl_refusal_capable already gave this emit (a false
 * walks the fields again every time it is asked, and the emitter asks per
 * struct from several loops). Grown on demand; freed by cg_refusal_walk_fini.
 */
typedef struct {
    const velo_ast_node_t *sdecl;
    bool capable;
} refusal_row_t;
static refusal_row_t *g_refusal_rows;
static int g_refusal_n;
static int g_refusal_cap;

/* @ref cg_refusal_walk_fini (codegen_refusal_walk_internal.h). */
void
cg_refusal_walk_fini(void)
{
    free(g_refusal_rows);
    g_refusal_rows = NULL;
    g_refusal_n = 0;
    g_refusal_cap = 0;
}

/* How many protocols of the program struct @p s satisfies. */
static int
struct_protocol_count(const cg_t *cg, const velo_ast_node_t *s)
{
    int n = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *p = cg->prog->items.items[i];
        if (p->kind == VELO_AST_PROTOCOL_DECL &&
            struct_satisfies_protocol(s, p)) {
            n++;
        }
    }
    return n;
}

/* @ref struct_is_sum_variant (codegen_copy_internal.h). */
bool
struct_is_sum_variant(const cg_t *cg, const velo_ast_node_t *s)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_SUM_DECL) {
            continue;
        }
        for (size_t k = 0; k < d->items.count; k++) {
            const velo_ast_node_t *v = d->items.items[k];
            if (find_struct_by_name(cg, v->mod_id, v->text, v->text_len) == s) {
                return true;
            }
        }
    }
    return false;
}

/* Satisfier @p s does not copy as it is, but holds a File / Socket the copy
 * refuses at run time, per value (DEC-ND-6): admitted only where the crossing
 * edge's emitter delivers the refusal (the refusal mode's `edge`,
 * cg_refuse_edge_set), and only when the refusal text names @p s's protocol
 * unambiguously (exactly one) and @p s carries no type parameter. @p path / @p
 * depth as protocol_decl_copyable_walk.
 */
bool
satisfier_refusal_copyable(const cg_t *cg, const velo_ast_node_t *s,
                           const velo_ast_node_t **path, int depth)
{
    cg_refuse_walk_t mode = cg_refuse_walk_get();
    if (!mode.edge || struct_decl_is_generic(s) ||
        struct_protocol_count(cg, s) != 1 || struct_is_sum_variant(cg, s)) {
        return false;
    }
    cg_refuse_walk_t prev = cg_refuse_walk_set((cg_refuse_walk_t){
        .handles = true, .edge = true, .conduits = cg_refuse_edge_conduits()});
    bool ok = struct_decl_boundary_copyable_insts_rec(cg, s, path, depth);
    (void)cg_refuse_walk_set(prev);
    return ok;
}

/* Is @p target reachable from @p from through struct-typed fields (a
 * protocol-typed field is entered through its satisfiers, which are roots of
 * struct_behind_protocol's own loop)? */
static bool
struct_field_reaches(const cg_t *cg, const velo_ast_node_t *from,
                     const velo_ast_node_t *target,
                     const velo_ast_node_t **path, int depth)
{
    if (from == target) {
        return true;
    }
    if (depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH ||
        path_contains(path, depth, from) || struct_decl_is_generic(from)) {
        return false;
    }
    path[depth] = from;
    for (size_t i = 0; i < from->items.count; i++) {
        const velo_ast_node_t *f = from->items.items[i];
        if (f->kind != VELO_AST_FIELD ||
            field_ctype(cg, from, NULL, f) != CT_STRUCT) {
            continue;
        }
        const velo_ast_node_t *fs = field_struct(cg, from, NULL, f);
        if (fs != NULL &&
            struct_field_reaches(cg, fs, target, path, depth + 1)) {
            return true;
        }
    }
    return false;
}

/* Can a value of @p sdecl sit behind a protocol value: it satisfies one, or
 * a satisfier holds it in a struct field? */
static bool
struct_behind_protocol(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *s = cg->prog->items.items[i];
        if (s->kind != VELO_AST_STRUCT_DECL || struct_decl_is_generic(s) ||
            struct_protocol_count(cg, s) == 0) {
            continue;
        }
        const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
        if (struct_field_reaches(cg, s, sdecl, path, 0)) {
            return true;
        }
    }
    return false;
}

/* @ref struct_decl_refusal_capable (codegen_copy_internal.h). */
bool
struct_decl_refusal_capable(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL ||
        decl_is_extern(sdecl) || struct_decl_is_generic(sdecl)) {
        return false;
    }
    /* Cached only under the default flags, which the emitter runs with. */
    cg_refuse_walk_t mode = cg_refuse_walk_get();
    bool cacheable = cg_chan_field_shared() && !cg_chan_field_counted() &&
                     !mode.edge && !mode.handles && !cg_refuse_edge_conduits();
    for (int i = 0; cacheable && i < g_refusal_n; i++) {
        if (g_refusal_rows[i].sdecl == sdecl) {
            return g_refusal_rows[i].capable;
        }
    }
    bool ok = false;
    if (!struct_decl_boundary_copyable(cg, sdecl)) {
        cg_refuse_walk_t prev = cg_refuse_walk_set((cg_refuse_walk_t){
            .handles = true, .edge = true, .conduits = mode.conduits});
        const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
        ok = struct_decl_boundary_copyable_insts_rec(cg, sdecl, path, 0);
        (void)cg_refuse_walk_set(prev);
    }
    if (!ok && struct_behind_protocol(cg, sdecl)) {
        /* A Chan / shared collection held behind a protocol on a channel
         * element is refused per value, where as a spawn argument it is
         * shared: the struct copies with those fields rejected only once
         * they are carried inert. */
        bool share = cg_chan_field_share_set(false);
        bool counted = cg_chan_field_counted_set(false);
        if (!struct_decl_boundary_copyable(cg, sdecl)) {
            cg_refuse_walk_t prev = cg_refuse_walk_set((cg_refuse_walk_t){
                .handles = true, .edge = true, .conduits = true});
            const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
            ok = struct_decl_boundary_copyable_insts_rec(cg, sdecl, path, 0);
            (void)cg_refuse_walk_set(prev);
        }
        (void)cg_chan_field_counted_set(counted);
        (void)cg_chan_field_share_set(share);
    }
    if (!cacheable) {
        return ok;
    }
    if (g_refusal_n == g_refusal_cap) {
        int cap = g_refusal_cap > 0 ? g_refusal_cap * 2 : 32;
        refusal_row_t *grown =
            realloc(g_refusal_rows, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            return ok; /* a failed growth caches nothing */
        }
        g_refusal_rows = grown;
        g_refusal_cap = cap;
    }
    g_refusal_rows[g_refusal_n++] = (refusal_row_t){sdecl, ok};
    return ok;
}

/* True if the program has a struct that copies only through the run-time
 * refusal (struct_decl_refusal_capable): the cgproto dispatch then checks
 * each value first (DEC-ND-6). */
bool
program_has_refusal_capable(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (struct_decl_refusal_capable(cg, cg->prog->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* True if @p n's subtree contains a channel `send(...)` call. */
static velo_ast_visit_t
node_has_chan_send_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (chan_call_named(n, "send", 4)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_chan_send(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_chan_send_visit, NULL);
}

static velo_ast_visit_t
node_has_deepcopy_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_is(n, VELO_AST_CALL_BUILTIN_DEEPCOPY)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref node_has_deepcopy (codegen_copy_internal.h). */
bool
node_has_deepcopy(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_deepcopy_visit, NULL);
}

/* @ref task_ret_refused_at_await (codegen_copy_internal.h). */
bool
task_ret_refused_at_await(const cg_t *cg, const velo_ast_node_t *task)
{
    const struct velo_lang_type *rt = task_ret_type(task);
    if (protocol_decl_of_type(rt) == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(rt);
    cg_cross_ctx_t ctx = {.ct = ct, .t = rt};
    cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_AWAIT_RESULT,
                                   cg_cross_classify(ct, rt), &ctx);
    return !cr.refused && cr.mode != CG_CROSS_MODE_DECLINE;
}
