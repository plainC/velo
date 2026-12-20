/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck.c
 * @brief domain.velo static type checker (see typecheck.h).
 *
 * Two passes over the program: collect every task's parameter/return types into
 * a signature table (so calls resolve with forward references + recursion),
 * then check each task body against a per-task symbol table (var -> type).
 * Types are a small closed set; the one non-trivial rule is that `int` is
 * assignable to `float`. "any" (an unannotated parameter/return) is the
 * permissive top type: it is assignable to and from anything, so unchecked
 * corners never produce a false positive.
 *
 * A type is a base kind plus, for a list, its element kind (one level:
 * `List[List[int]]` degrades to a list of untyped lists). A list literal infers
 * its element type by folding the elements with int->float widening; a mismatch
 * a caller can't accept (e.g. a `List[float]` literal for a `List[int]`
 * annotation) is then just an ordinary assignability error.
 *
 * The checker is a family of translation units split by concern; this
 * file keeps the scratch pools, the program driver (typecheck_impl) and the
 * public entry points. The rest lives in typecheck_record.c (the projection
 * of a checked type onto the public velo_lang_type_t descriptor and the
 * recorded-type arena), typecheck_audit.c (the Debug stamp audit),
 * typecheck_types.c (type algebra, lookups, diagnostics), typecheck_annot.c
 * (annotations, with typecheck_annot_reach.c and typecheck_annot_subst.c),
 * typecheck_sym.c (the symbol table), typecheck_sig.c (signature-driven calls,
 * with typecheck_sig_inst.c and typecheck_sig_call.c), typecheck_call.c (method
 * and builtin calls, check_call), typecheck_expr.c (expressions),
 * typecheck_stmt.c (statements and blocks, with typecheck_stmt_assign.c,
 * typecheck_stmt_pattern.c and typecheck_stmt_flow.c), and the earlier
 * satellites typecheck_macro.c, typecheck_decl.c, typecheck_derive.c (with
 * typecheck_derive_iter.c, typecheck_derive_pfor.c and
 * typecheck_derive_refine.c), typecheck_defer.c, typecheck_dunder.c,
 * typecheck_place.c, typecheck_tlsctx.c and typecheck_flow.c (the flow facts'
 * edge operations). The cross-file seam is typecheck_internal.h.
 */

#include "velo/lang/typecheck.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast_imports.h" /* the check's import scope */
#include "velo/lang/ast_module.h"  /* velo_ast_private_reaches */
#include "velo/lang/checkstats.h"
#include "velo/lang/diag.h"
#include "velo/lang/dtype.h"          /* the dtype table (T2 checker half) */
#include "velo/lang/file_park_plan.h" /* the file latch's park sites */
#include "velo/lang/front_stack.h"
#include "velo/lang/meta.h"
#include "velo/lang/par_verdict.h" /* velo_lang_par_rewrite_on */
#include "velo/lang/param.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/vmdebug.h" /* velo_lang_debug_attached */

/* The level a pool push at @p depth hands out: calloc'd by the first push to
 * reach that depth (@p n elements of @p size bytes), then reused, NOT re-zeroed
 * — exactly what the up-front pool gave a reused level (levels are
 * lazy so a check stops paying for ~700 KiB it never touches). The level
 * TABLE (@p *levels, @p *cap entries) is allocated by the first push and
 * doubles when a push reaches its end (a fixed 64 refused a
 * 65-deep nested call as "out of memory"); a level already handed out never
 * moves. NULL only when an allocation fails; the push then refuses like any
 * other checker OOM. */
static void *
tc_scratch_level(void ***levels, int *cap, int depth, size_t n, size_t size)
{
    if (depth >= *cap) {
        int ncap = *cap > 0 ? *cap : TC_SCRATCH_INIT_DEPTH;
        while (ncap <= depth) {
            ncap *= 2;
        }
        void **grown =
            (void **)realloc((void *)*levels, (size_t)ncap * sizeof(void *));
        if (grown == NULL) {
            return NULL;
        }
        memset((void *)(grown + *cap), 0,
               (size_t)(ncap - *cap) * sizeof(void *));
        *levels = grown;
        *cap = ncap;
    }
    if ((*levels)[depth] == NULL) {
        (*levels)[depth] = calloc(n, size);
    }
    return (*levels)[depth];
}

/* Free a lazy pool's levels and its level table (NULL-safe). */
static void
tc_scratch_free(void **levels, int cap)
{
    if (levels == NULL) {
        return;
    }
    for (int i = 0; i < cap; i++) {
        free(levels[i]);
    }
    free((void *)levels);
}

/* Hand out the next TC_MAX_PARAMS-element table from tc->binding_scratch, or
 * NULL if the pool cannot grow (its table or level fails to allocate) — the
 * caller must treat that exactly like any other checker allocation failure
 * (VELO_ERROR_OUT_OF_MEMORY) and never index a NULL result. Every caller must
 * pop exactly once, on every exit path, in the reverse order it pushed (LIFO,
 * like velo_arena_mark/_rewind) — the calls this backs are themselves recursive
 * (a call's argument can itself need a binding table), so the pool is a real
 * stack, not a single scratch slot. */
tvar_binding_t *
tc_bindings_push(tc_t *tc)
{
    tvar_binding_t *slot = (tvar_binding_t *)tc_scratch_level(
        &tc->binding_scratch, &tc->binding_cap, tc->binding_depth,
        (size_t)TC_MAX_PARAMS, sizeof(tvar_binding_t));
    if (slot == NULL) {
        return NULL;
    }
    tc->binding_depth++;
    return slot;
}

/* Rewind one level of the binding-scratch pool. Must pair with exactly one
 * prior tc_bindings_push whose result is done with — never called
 * after a push that returned NULL (nothing was checked out). */
void
tc_bindings_pop(tc_t *tc)
{
    assert(tc->binding_depth > 0);
    tc->binding_depth--;
}

/* tc_gargs_push/_pop: the tc_garg_t twin of tc_bindings_push/_pop above --
 * same contract (NULL on exhaustion, LIFO, pop exactly once per successful
 * push). */
tc_garg_t *
tc_gargs_push(tc_t *tc)
{
    tc_garg_t *slot = (tc_garg_t *)tc_scratch_level(
        &tc->garg_scratch, &tc->garg_cap, tc->garg_depth, (size_t)TC_MAX_PARAMS,
        sizeof(tc_garg_t));
    if (slot == NULL) {
        return NULL;
    }
    tc->garg_depth++;
    return slot;
}

void
tc_gargs_pop(tc_t *tc)
{
    assert(tc->garg_depth > 0);
    tc->garg_depth--;
}

/* tc_dimocc_push/_pop: the tc_dimocc_t[TC_MAX_DIM_OCC] twin of
 * tc_bindings_push/_pop above -- same contract. */
tc_dimocc_t *
tc_dimocc_push(tc_t *tc)
{
    tc_dimocc_t *slot = (tc_dimocc_t *)tc_scratch_level(
        &tc->dimocc_scratch, &tc->dimocc_cap, tc->dimocc_depth,
        (size_t)TC_MAX_DIM_OCC, sizeof(tc_dimocc_t));
    if (slot == NULL) {
        return NULL;
    }
    tc->dimocc_depth++;
    return slot;
}

void
tc_dimocc_pop(tc_t *tc)
{
    assert(tc->dimocc_depth > 0);
    tc->dimocc_depth--;
}

/* tc_bindres_push/_pop: same idiom, ONE velo_bind_result_t per push (not an
 * array of them -- check_task_sig_call needs exactly one at a time). */
velo_bind_result_t *
tc_bindres_push(tc_t *tc)
{
    velo_bind_result_t *slot = (velo_bind_result_t *)tc_scratch_level(
        &tc->bindres_scratch, &tc->bindres_cap, tc->bindres_depth, 1,
        sizeof(velo_bind_result_t));
    if (slot == NULL) {
        return NULL;
    }
    tc->bindres_depth++;
    return slot;
}

void
tc_bindres_pop(tc_t *tc)
{
    assert(tc->bindres_depth > 0);
    tc->bindres_depth--;
}

/* tc_sig_push/_pop: same idiom, ONE tc_sig_t per push. */
tc_sig_t *
tc_sig_push(tc_t *tc)
{
    tc_sig_t *slot = (tc_sig_t *)tc_scratch_level(
        &tc->sig_scratch, &tc->sig_cap, tc->sig_depth, 1, sizeof(tc_sig_t));
    if (slot == NULL) {
        return NULL;
    }
    tc->sig_depth++;
    return slot;
}

void
tc_sig_pop(tc_t *tc)
{
    assert(tc->sig_depth > 0);
    tc->sig_depth--;
}

/* tc_nodeptr_push/_pop: same idiom, one TC_NODEPTR_SCRATCH_LEN-element
 * `const velo_ast_node_t *` array per push. */
const velo_ast_node_t **
tc_nodeptr_push(tc_t *tc)
{
    const velo_ast_node_t **slot = (const velo_ast_node_t **)tc_scratch_level(
        &tc->nodeptr_scratch, &tc->nodeptr_cap, tc->nodeptr_depth,
        (size_t)TC_NODEPTR_SCRATCH_LEN, sizeof(const velo_ast_node_t *));
    if (slot == NULL) {
        return NULL;
    }
    tc->nodeptr_depth++;
    return slot;
}

void
tc_nodeptr_pop(tc_t *tc)
{
    assert(tc->nodeptr_depth > 0);
    tc->nodeptr_depth--;
}

/* DEC-802-4 (b), Pass 1.5: does the ANNOTATED task @p decl join the
 * fixpoint for its borrow summary? A non-generic one whose result may
 * borrow, with a body (macros and body-less externs have none). */
static bool
borrow_prepass_task(const velo_ast_node_t *decl, const tc_sig_t *sig)
{
    return decl->b != NULL && !tc_task_is_generic(decl) &&
           !has_macro_attr(decl) && tc_borrow_wanted(sig->ret);
}

/* The same for a method @p m of the struct or enum @p sdecl: a non-generic
 * one's (a generic struct's are checked per clone) that mutates its
 * receiver, or whose ANNOTATED result may borrow. The latter's
 * return annotation resolves in the method's own module, as check_method
 * resolves it. */
static bool
borrow_prepass_method(tc_t *tc, const velo_ast_node_t *sdecl,
                      const velo_ast_node_t *m)
{
    if (m == NULL || m->b == NULL || velo_ast_decl_is_generic(sdecl)) {
        return false;
    }
    if (method_mutates_receiver(m)) {
        return true; /* its "mutates below self" summary (door D4) */
    }
    if (m->a == NULL) {
        return false;
    }
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = m->mod_id;
    bool wanted = tc_borrow_wanted(ty_from_annotation(tc, m->a));
    tc->cur_mod = saved_mod;
    return wanted;
}

/* How many callables @p decl brings to the borrow fixpoint (its bound). */
static int
borrow_prepass_count(tc_t *tc, const velo_ast_node_t *decl)
{
    if (decl->kind == VELO_AST_TASK_DECL) {
        const tc_sig_t *sig = sig_of_decl(tc, decl);
        return sig != NULL &&
                       (decl->a == NULL || borrow_prepass_task(decl, sig))
                   ? 1
                   : 0;
    }
    int n = 0;
    if ((decl->kind == VELO_AST_STRUCT_DECL ||
         decl->kind == VELO_AST_ENUM_DECL) &&
        decl->b != NULL) {
        for (size_t i = 0; i < decl->b->items.count; i++) {
            n += borrow_prepass_method(tc, decl, decl->b->items.items[i]) ? 1
                                                                          : 0;
        }
    }
    return n;
}

/* ---- program driver ----------------------------------------------------- */

/* Expression checks over the process, flushed once per run: the
 * deterministic half of the nesting-depth pin. */
static _Atomic size_t g_expr_checks;

size_t
velo_lang_typecheck_expr_checks(void)
{
    return atomic_load_explicit(&g_expr_checks, memory_order_relaxed);
}

/* Does @p t hold a function at any depth (itself, or an element, key or tuple
 * member)? A const never does: a task or lambda is not a compile-time
 * constant (docs/lang/ref-11, `const`), and a folded task name would resolve
 * at each use, where a local of the same spelling can capture it. */
static bool
type_holds_func(const type_t *t, int depth)
{
    if (t == NULL || depth > 32) {
        return false;
    }
    if (t->kind == TY_FUNC) {
        return true;
    }
    if (type_holds_func(t->elem, depth + 1) ||
        type_holds_func(t->key, depth + 1)) {
        return true;
    }
    for (uint32_t i = 0;
         t->kind == TY_TUPLE && t->elems != NULL && i < t->nelems; i++) {
        if (type_holds_func(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return false;
}

/* Drops the recorded type of every node under the program. */
static velo_ast_visit_t
typecheck_clear_rtype_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    ((velo_ast_node_t *)node)->rtype = NULL;
    return VELO_AST_VISIT_DESCEND;
}

/* Frees a type arena nobody keeps, clearing first every stamp that points
 * into it, so no node is left pointing into freed memory. */
static void
typecheck_drop_types(const velo_ast_node_t *program, velo_lang_typeinfo_t *ti)
{
    if (ti == NULL) {
        return;
    }
    if (program != NULL && program->kind == VELO_AST_PROGRAM) {
        (void)velo_ast_visit_ex(
            program, VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS,
            typecheck_clear_rtype_visit, NULL);
    }
    velo_lang_typeinfo_free(ti);
}

static velo_error_code_t
typecheck_run(const velo_ast_node_t *program, velo_lang_eval_diag_t *diag,
              velo_lang_diag_list_t *diags, velo_lang_typeinfo_t **out_types,
              const tc_fx_seeds_t *fx_seeds, bool fx_probe, bool fx_synth_only,
              bool *fx_grew, const tc_par_seeds_t *par_seeds)
{
    if (out_types != NULL) {
        *out_types = NULL;
    }
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }

    /* A check owns every rtype it leaves: a stamp from an earlier check
     * points into that check's (possibly freed) type arena, and a node the
     * walk reaches fewer times than before would keep it. */
    (void)velo_ast_visit_ex(program,
                            VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS,
                            typecheck_clear_rtype_visit, NULL);

    /* Normalize `@extern` handle VIEWS (a bodied struct whose `name=` ends in
     * `*`) to `flag = true` BEFORE anything classifies a struct: every site in
     * the checker and both backends that keys "opaque handle" on the flag then
     * treats a view as the pointer it is (ctor/print refusal, boundary HANDLE
     * classification, container slots) with no per-site sweep. Its fields stay
     * in `items` as read-only views; check_extern_struct validates them.
     * Idempotent, so the check-twice paths (VM-oracle-then-codegen) are safe.
     */
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL &&
            velo_lang_extern_struct_is_view(d)) {
            d->flag = true;
        }
    }

    /* Both error sources (the check itself, and the meta layer's two passes)
     * report through one sink, so the error can be mirrored into the diagnostic
     * list whether or not the caller wanted a `diag`. */
    velo_lang_eval_diag_t local = {0};
    velo_lang_eval_diag_t *sink = diag != NULL ? diag : &local;

    /* The `@` ACTIONS fire FIRST — before a single declaration is checked. An
     * action is invoked where it is written, as the compiler READS it, so a
     * module that guards itself with `@compile_error("no matrix backend here")`
     * says exactly that, instead of burying it under the type errors of the
     * stub it guards. (On the LOADER's path they have already fired, per file,
     * as each was read — the merged program carries no actions.) */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_META_ACTIONS);
    velo_error_code_t arc = velo_lang_meta_actions(program, NULL, diags, sink);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_META_ACTIONS);
    if (arc != VELO_SUCCESS) {
        velo_lang_diag_add(diags, VELO_LANG_SEVERITY_ERROR, arc, sink->line,
                           sink->col, "%s", sink->msg);
        return arc;
    }

    /* Every `@param` still standing takes its default: the driver folded the
     * `--param` values already (velo_lang_params_apply), and a re-check finds
     * nothing left to fold. */
    velo_error_code_t prc =
        velo_lang_params_apply((velo_ast_node_t *)program, NULL, sink);
    if (prc != VELO_SUCCESS) {
        velo_lang_diag_add_in(diags, sink->path, VELO_LANG_SEVERITY_ERROR, prc,
                              sink->line, sink->col, "%s", sink->msg);
        return prc;
    }

    tc_t tc = {0};
    tc.program = program;
    tc.fx_seeds = fx_seeds;
    tc.par_seeds = par_seeds;
    tc.diags = diags;
    tc.cur_mono.idx =
        -1; /* {0} would name mono 0 — no clone is being checked */
    velo_lang_typeinfo_t *ti = NULL;
    if (out_types != NULL) {
        ti = calloc(1, sizeof *ti);
        if (ti == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    size_t ndecls = program->items.count > 0 ? program->items.count : 1;

    /* Enable type recording up front (not just for Pass 2 bodies) so the
     * signature/field annotations resolved in the pre-passes also persist their
     * resolved type onto their VELO_AST_TYPE nodes. The pre-passes call no
     * check_expr, so the only thing this records early is annotation types. */
    tc.types = ti;

    /* Pass 0: collect struct declarations first, so parameter/field/return type
     * annotations can resolve struct names (including forward references). */
    /* structs is a pointer-to-pointer array; size by the element type and cast
     * both directions explicitly (clang-tidy flags void*<->T** + sizeof(*p) on
     * a pointer), matching list.c's pool. */
    tc.structs = (const velo_ast_node_t **)calloc(
        ndecls, sizeof(const velo_ast_node_t *));
    tc.structs_cap = (int)ndecls;
    tc.protocols = (const velo_ast_node_t **)calloc(
        ndecls, sizeof(const velo_ast_node_t *));
    tc.enums = (const velo_ast_node_t **)calloc(
        ndecls, sizeof(const velo_ast_node_t *));
    tc.sums = (const velo_ast_node_t **)calloc(ndecls,
                                               sizeof(const velo_ast_node_t *));
    tc.refines = (const velo_ast_node_t **)calloc(
        ndecls, sizeof(const velo_ast_node_t *));
    tc.consts = (const velo_ast_node_t **)calloc(
        ndecls, sizeof(const velo_ast_node_t *));
    /* THREE ENTRIES PER DECLARATION, not one, and the factor is the whole
     * point of stating it here. A refinement mints ONE constructor, but an
     * invariant-carrying struct mints up to THREE — the checked constructor
     * plus the derived pair's two conversions — and a
     * BASE is shared, so `struct Base` with two derivations pays three per
     * DERIVATION while contributing one declaration of its own. Sized at one
     * per declaration the table overflowed on exactly that program: an assert
     * abort in Debug, and under NDEBUG a heap-buffer-overflow WRITE one entry
     * past the end.
     *
     * The bound is REMEMBERED (refine_ctors_cap) rather than borrowed from a
     * neighbouring array: the `refines` count an earlier comment named stopped
     * covering the table when the second family joined, and `structs_cap` —
     * the obvious replacement — is not this table's size at all, since
     * monomorphization GROWS the struct array. */
    tc.refine_ctors = (struct tc_refine_ctor *)calloc(
        (size_t)VELO_TC_CTORS_PER_DECL * ndecls, sizeof(*tc.refine_ctors));
    tc.refine_ctors_cap = VELO_TC_CTORS_PER_DECL * (int)ndecls;
    tc.sigs = (tc_sig_t **)calloc(ndecls, sizeof(*tc.sigs));
    tc.sigs_cap = (int)ndecls;
    /* The six scratch pools (TC_SCRATCH_INIT_DEPTH) start empty
     * (tc is zeroed): the first push allocates a pool's level table and it
     * grows on demand; a level itself is calloc'd by the first push to reach
     * it (tc_scratch_level). */
    if (tc.structs == NULL || tc.protocols == NULL || tc.enums == NULL ||
        tc.sums == NULL || tc.refines == NULL || tc.consts == NULL ||
        tc.refine_ctors == NULL || tc.sigs == NULL) {
        free((void *)tc.structs);
        free((void *)tc.protocols);
        free((void *)tc.enums);
        free((void *)tc.sums);
        free((void *)tc.refines);
        free((void *)tc.consts);
        free(tc.refine_ctors);
        /* No per-slot frees: this exit precedes every build_task_sig, so the
         * pointer array is all-NULL. */
        free((void *)tc.sigs);
        velo_lang_typeinfo_free(ti);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_DECLS);
    if (!tc_aliases_build(&tc)) {
        tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, program, "out of memory");
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *decl = program->items.items[i];
        bool is_type_decl = decl->kind == VELO_AST_STRUCT_DECL ||
                            decl->kind == VELO_AST_PROTOCOL_DECL ||
                            decl->kind == VELO_AST_ENUM_DECL ||
                            decl->kind == VELO_AST_SUM_DECL ||
                            decl->kind == VELO_AST_REFINE_DECL;
        /* A declared TYPE named like a built-in is REJECTED (as a type
         * parameter already is, validate_type_params): `x: List` would
         * otherwise be ambiguous — the annotation resolving to the builtin, the
         * constructor `List(…)` to the declaration. Reserving the names removes
         * the collision instead of picking a winner. tc_fail is first-wins, so
         * the loop still finishes collecting; downstream passes bail on
         * tc.failed. */
        if (is_type_decl && is_builtin_type_name(decl->text, decl->text_len)) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, decl,
                    "'%.*s' shadows a built-in type name; a type cannot be "
                    "named like a built-in type",
                    (int)decl->text_len, decl->text);
        }
        if (decl->kind == VELO_AST_STRUCT_DECL) {
            if (tc_nameidx_add(&tc.struct_idx, decl->text, decl->text_len)) {
                tc.structs[tc.nstructs++] = decl;
            } else {
                tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            }
        } else if (decl->kind == VELO_AST_PROTOCOL_DECL) {
            if (tc_nameidx_add(&tc.protocol_idx, decl->text, decl->text_len)) {
                tc.protocols[tc.nprotocols++] = decl;
            } else {
                tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            }
        } else if (decl->kind == VELO_AST_ENUM_DECL) {
            if (tc_nameidx_add(&tc.enum_idx, decl->text, decl->text_len)) {
                tc.enums[tc.nenums++] = decl;
            } else {
                tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            }
        } else if (decl->kind == VELO_AST_SUM_DECL) {
            if (tc_nameidx_add(&tc.sum_idx, decl->text, decl->text_len)) {
                tc.sums[tc.nsums++] = decl;
            } else {
                tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            }
        } else if (decl->kind == VELO_AST_REFINE_DECL) {
            if (tc_nameidx_add(&tc.refine_idx, decl->text, decl->text_len)) {
                tc.refines[tc.nrefines++] = decl;
            } else {
                tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            }
        } else if (decl->kind == VELO_AST_CONST_DECL) {
            if (tc_nameidx_add(&tc.const_idx, decl->text, decl->text_len)) {
                tc.consts[tc.nconsts++] = decl;
            } else {
                tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            }
        }
    }
    /* Each protocol method signature must take `self` as its first parameter,
     * and must annotate its return: a slot has no body, so there
     * is nothing to infer the return from — an unannotated slot would give
     * a call through it no static type in a method body. `-> None` spells
     * "returns nothing". */
    for (int i = 0; i < tc.nprotocols && !tc.failed; i++) {
        const velo_ast_node_t *proto = tc.protocols[i];
        for (size_t s = 0; proto->b != NULL && s < proto->b->items.count; s++) {
            const velo_ast_node_t *sig = proto->b->items.items[s];
            check_unique_names(&tc, sig,
                               (const velo_ast_node_t *const *)sig->items.items,
                               sig->items.count, "parameter");
            if (tc.failed) {
                break;
            }
            tc_check_method_name_not_copy(&tc, sig);
            if (tc.failed) {
                break;
            }
            if (sig->items.count == 0) {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, sig,
                        "protocol method '%.*s' must take 'self' as its first "
                        "parameter",
                        (int)sig->text_len, sig->text);
                break;
            }
            if (sig->a == NULL) {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, sig,
                        "protocol method '%.*s' needs a return annotation "
                        "(write '-> None' if it returns nothing): a protocol "
                        "slot has no body to infer its return from",
                        (int)sig->text_len, sig->text);
                break;
            }
            /* DEC-2072-1 (a): a slot declares no default, so a call through
             * the protocol passes every argument; an implementation's own
             * defaults serve a direct call on it. */
            for (size_t pi = 0; pi < sig->items.count && !tc.failed; pi++) {
                const velo_ast_node_t *p = sig->items.items[pi];
                if (p->b != NULL) {
                    tc_fail(&tc, VELO_ERROR_LANG_TYPE, p,
                            "protocol method '%.*s': parameter '%.*s' cannot "
                            "have a default (a call through a protocol passes "
                            "every argument)",
                            (int)sig->text_len, sig->text, (int)p->text_len,
                            p->text);
                }
            }
            if (tc.failed) {
                break;
            }
            /* Persist each slot parameter's resolved type on its node:
             * a call THROUGH the protocol binds its arguments at
             * the slot's declared parameter kinds (compiler.c's dynamic
             * method call, one signature for every implementor), read off
             * the sig's param nodes exactly as a struct method's are
             * (record_node_type in check_method_body). `self` is the
             * protocol itself. Resolved in the protocol's own module scope,
             * as a sum's variants are below. */
            tc.cur_mod = proto->mod_id;
            for (size_t pi = 0; pi < sig->items.count && !tc.failed; pi++) {
                const velo_ast_node_t *p = sig->items.items[pi];
                record_node_type(&tc, p,
                                 pi == 0 ? protocol_type(proto)
                                         : ty_from_annotation(&tc, p->a));
            }
            /* The return, `T ! E` included, is resolved here so a bad one is
             * reported at the slot, not first met by a caller. */
            if (!tc.failed) {
                (void)ty_from_annotation(&tc, sig->a);
            }
        }
    }
    /* Each sum-type variant must name a declared struct (nominal membership),
     * and a sum needs at least two variants to be a meaningful union. */
    for (int i = 0; i < tc.nsums && !tc.failed; i++) {
        const velo_ast_node_t *sum = tc.sums[i];
        if (sum->items.count < 2) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, sum,
                    "sum type '%.*s' needs at least two variants",
                    (int)sum->text_len, sum->text);
            break;
        }
        /* A sum names its variants from where IT is written, so resolve them in
         * its own module's scope — not in whichever module was checked last. */
        tc.cur_mod = sum->mod_id;
        bool is_errunion_sum = sum->op == VELO_TOK_KW_ERROR;
        for (size_t v = 0; v < sum->items.count && !tc.failed; v++) {
            const velo_ast_node_t *var = sum->items.items[v];
            /* A synthesized error-union variant already carries a settled
             * identity (errunion_sum_decl mints it from the struct's own
             * name + mod_id) — resolve it by that identity, not by re-asking
             * a scope question an alias import would answer 'no' to.
             * A hand-written sum keeps the scope-based
             * struct_lookup, so an alias variant there still gets rejected
             * below exactly as before. */
            const velo_ast_node_t *vdecl = NULL;
            bool dotted_missing = false;
            if (!is_errunion_sum && var->a != NULL) {
                /* `mod.Name`: Name in module `mod` as the sum's module
                 * imports it, never by flat scope. */
                int qmod = module_lookup(&tc, var->a->text, var->a->text_len);
                if (qmod < 0) {
                    tc_fail(&tc, VELO_ERROR_LANG_NAME, var,
                            "unknown module '%.*s' — did you `import` it?",
                            (int)var->a->text_len, var->a->text);
                    dotted_missing = true;
                } else if (velo_ast_name_is_private(var->text, var->text_len) &&
                           !velo_ast_private_reaches(tc.program, (uint16_t)qmod,
                                                     tc.cur_mod)) {
                    tc_fail(&tc, VELO_ERROR_LANG_NAME, var,
                            "'%.*s' is private to module '%.*s'",
                            (int)var->text_len, var->text,
                            (int)var->a->text_len, var->a->text);
                    dotted_missing = true;
                } else {
                    vdecl = module_member_struct(&tc, qmod, var->text,
                                                 var->text_len);
                }
            } else if (is_errunion_sum) {
                vdecl = module_member_struct(&tc, (int)var->mod_id, var->text,
                                             var->text_len);
            } else {
                vdecl = struct_lookup(&tc, var->text, var->text_len);
            }
            if (dotted_missing) {
                break;
            }
            if (vdecl == NULL) {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, var,
                        "sum variant '%.*s' is not a declared struct",
                        (int)var->text_len, var->text);
            } else if (vdecl->flag) {
                /* An opaque `@extern` handle is a bare foreign pointer: it has
                 * no fields to match and no methods to dispatch, so it cannot
                 * be a sum variant (a `match` on it is meaningless, and the
                 * tagged {tag, obj} representation has no C type to extract it
                 * back to). */
                tc_fail(
                    &tc, VELO_ERROR_LANG_TYPE, var,
                    "sum variant '%.*s' is an opaque '@extern' handle, which "
                    "cannot be a variant (it has no fields to match on)",
                    (int)var->text_len, var->text);
            } else if (struct_is_monomorphized(vdecl)) {
                /* A variant is a NAME, and a monomorphized struct's name means
                 * no single declaration — each instantiation is its own clone
                 * and the generic original leaves the program, which would
                 * leave the variant naming nothing a backend can resolve. */
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, var,
                        "sum variant '%.*s' is a generic struct with methods; "
                        "a variant must name a concrete struct",
                        (int)var->text_len, var->text);
            } else if (var->text_len != vdecl->text_len ||
                       memcmp(var->text, vdecl->text, var->text_len) != 0) {
                /* struct_lookup resolved the variant through a `from X import
                 * Point as P` ALIAS (the spelling differs from the struct's
                 * real name). A variant is stored by its lexeme, and an
                 * alias spells no struct of that name. Reject it — name
                 * the struct by its real name (or the dotted `X.Point`)
                 * — the same clean restriction a generic/opaque variant
                 * gets. */
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, var,
                        "sum variant '%.*s' is an import alias; a variant must "
                        "name the struct directly, not an alias",
                        (int)var->text_len, var->text);
            }
            if (vdecl != NULL && !is_errunion_sum) {
                for (size_t u = 0; u < v && !tc.failed; u++) {
                    if (sum->items.items[u]->named_decl == vdecl) {
                        /* One struct, two variants: a `match` arm on the
                         * second could never be reached, and the spellings
                         * may differ (`Tri` and `m.Tri`). */
                        tc_fail(&tc, VELO_ERROR_LANG_TYPE, var,
                                "sum type '%.*s' lists struct '%.*s' twice; "
                                "name each variant once",
                                (int)sum->text_len, sum->text,
                                (int)vdecl->text_len, vdecl->text);
                    }
                }
            }
            if (vdecl != NULL) {
                /* Every check, not only the recording one: assignable()
                 * reads it (sum_satisfies_protocol). */
                ((velo_ast_node_t *)var)->named_decl = vdecl;
                if (var->a != NULL && !is_errunion_sum) {
                    /* Later readers resolve a variant as a struct NAME in
                     * `mod_id`: a qualified one names its defining module. */
                    ((velo_ast_node_t *)var)->mod_id = vdecl->mod_id;
                }
            }
        }
    }
    /* Back to no module in particular. Belt and braces as it stands — what runs
     * next (@derive synthesis, then the checked actions) now sets its own
     * cursor from the declaration it is working on, so the stale value would be
     * overwritten before it could be read. It is still wrong to leave the last
     * sum's module current: this loop is the only place that sets the cursor
     * without owning the code that follows, and the next pass added here would
     * silently inherit a scope nobody meant to give it. */
    tc.cur_mod = 0;
    /* `struct X = Base where …` gets Base's fields, and a generic struct
     * carrying an invariant is fenced. BEFORE the field
     * validation below, which is the first pass that reads a struct's fields;
     * under the same check-once guard the other synthesis passes use. */
    if (!tc.failed && !program->flag) {
        expand_invariant_structs(&tc);
    }
    /* Validate each struct's field types (now that all struct names are known)
     * and reject duplicate field names. */
    for (int i = 0; i < tc.nstructs && !tc.failed; i++) {
        check_struct_fields(&tc, tc.structs[i]);
    }

    VELO_CHECKSTATS_END(VELO_CHECKSTATS_DECLS);
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_SYNTH);
    /* Item macros (macro system S4, docs/macros-design.md DEC-MACRO-6): a
     * user-defined `@name` decorator on a struct injects methods the SAME
     * way `@derive` does, so it runs BEFORE synthesize_derived_methods — that
     * function's own velo_lang_meta_derives call validates EVERY meta on a
     * struct against g_attrs, unconditionally, and would reject an
     * item-macro invocation as an unknown attribute if it were still there.
     * Same check-once guard as the rest of this band. */
    if (!tc.failed && !program->flag) {
        synthesize_item_macros(&tc);
    }

    /* `@derive`: synthesize decorated structs' methods (e.g. `__str__`) now —
     * field types are resolved, and it is BEFORE the method-body pass and
     * monomorphization, so an injected method is checked and lowered like a
     * hand-written one. Guarded by program->flag: the same tree is type-checked
     * again by each backend's recording check, and re-injecting would duplicate
     * the method (the same guard `already_mono` uses). */
    if (!tc.failed && !program->flag) {
        synthesize_derived_methods(&tc);
    }

    /* The refinement constructors (`<Name>.of`), minted for the refinements
     * some call site names — beside @derive synthesis and under the same
     * check-once guard, and BEFORE Pass 1 so their signatures are collected
     * with every other task's. */
    if (!tc.failed && !program->flag) {
        mint_ctor_pass(&tc);
    }

    VELO_CHECKSTATS_END(VELO_CHECKSTATS_SYNTH);
    /* A synthesis-only copy (fx_presettle) stops here: what it is for is the
     * tasks the item macros just generated. Every later pass skips a failed
     * check, and the copy's verdict is thrown away. */
    if (fx_synth_only && !tc.failed) {
        tc.failed = true;
        tc.error = VELO_ERROR_LANG_TYPE;
    }
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_SIGS);
    /* Every module must document itself: a leading string literal, lifted by
     * the parser into program->doc (its provenance tags feed the tasks). */
    if (!tc.failed && program->doc == NULL) {
        tc_fail(&tc, VELO_ERROR_LANG_TYPE, program,
                "a module requires a docstring (a string literal at the top of "
                "the file)");
    }

    /* The recursion rewrites, front-end desugars run before a single body
     * is checked so both backends see their result, under the check-once
     * guard like the synthesis above (a re-check meets them as written).
     * A static method's own `P.f(...)` calls first become plain self calls
     * (typecheck_rewrite.c).
     * A str prefix built after a self call is carried first
     * (typecheck_accrec.c), then recursion over a slice reads by offset
     * (typecheck_slicerec.c), so each worker calls itself; then self tail
     * calls, the workers' included, become loops (typecheck_tailcall.c). */
    if (!tc.failed && !program->flag) {
        tc_rewrite_static_self_calls(&tc);
    }
    if (!tc.failed && !program->flag) {
        tc_rewrite_accumulator_recursion(&tc);
    }
    if (!tc.failed && !program->flag) {
        tc_rewrite_slice_recursion(&tc);
    }
    if (!tc.failed && !program->flag) {
        tc_rewrite_self_tail_calls(&tc);
    }

    /* Pass 1: collect task signatures (so calls resolve, incl. forward refs).
     */
    for (size_t i = 0; i < program->items.count && !tc.failed; i++) {
        const velo_ast_node_t *decl = program->items.items[i];
        if (decl->kind != VELO_AST_TASK_DECL) {
            continue; /* struct decls handled in pass 0 */
        }
        /* A task and a struct cannot share a name where one module sees
         * both: a bare `Foo(...)` call there would be ambiguous. Reject the
         * collision so all backends stay consistent — a `@macro` task too
         * (checked BEFORE the skip below), so the macro tier does not quietly
         * stop obeying a rule every other task follows. Two modules no
         * module sees together each keep their own `Foo`. */
        tc_name_clash_t clash = {0};
        if (struct_clashing_task(&tc, decl, &clash) != NULL) {
            if (clash.at != NULL) {
                /* Reported in the module that sees both, at the import
                 * that brings the task in: the task's own module did
                 * nothing wrong. */
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, clash.at,
                        "'%.*s' names both a struct and a task here (this "
                        "import brings in the task); rename one, or import "
                        "the task under another name",
                        (int)clash.len, clash.name);
            } else {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, decl,
                        "'%.*s' is already declared as a struct; a task "
                        "cannot share its name",
                        (int)clash.len, clash.name);
            }
            break;
        }
        /* a macro task's hole roster obeys it too (before the
         * skip below), or a duplicate hole silently drops an argument. */
        check_unique_names(&tc, decl,
                           (const velo_ast_node_t *const *)decl->items.items,
                           decl->items.count, "parameter");
        if (tc.failed) {
            break;
        }
        if (has_macro_attr(decl)) {
            /* A `@macro` task (docs/macros-design.md, macro system S2) gets
             * no ordinary signature: its "parameters" are a hole roster, not
             * runtime types, and it is never CALLED — only expanded, by name,
             * where a `@name(args)` resolves to it (find_visible_macro). It
             * is dropped from `items` once expansion is done
             * (drop_macro_decls), the same `@derive` shape. */
            continue;
        }
        if (build_task_sig(&tc, decl) < 0) {
            break;
        }
    }

    /* A const's value must match the type it declares, and be CONSTANT. Checked
     * ONCE, here, rather than at each reference: a reference is folded into a
     * copy of the value, so a mismatch reported there would fire per use and
     * point at the user's line for a mistake in the declaration.
     *
     * After Pass 1 (task signatures), NOT before: require_const_expr tells a
     * `float(...)` conversion (constant) from a same-named user task (not) by
     * the call kind check_expr records, and that resolution needs the sig table
     * — `float`/`int`/`str` are not reserved, so a user `task float` shadows
     * the builtin, and checking consts first would tag it as the builtin and
     * wave a task call into the const. build_task_sig reads only annotations,
     * no const value, so nothing here depends on the reverse order. */
    for (int i = 0; i < tc.nconsts && !tc.failed; i++) {
        const velo_ast_node_t *cd = tc.consts[i];
        tc.cur_mod = cd->mod_id; /* resolve its annotation in ITS module */
        /* A const and a task or struct of one spelling in a module mean two
         * things (the const at a bare read, the other at a call); the loader
         * refuses the same pair across a flat import. An enum of the const's
         * name is allowed: the const is what a bare read means (pinned by
         * enum_iter_const_shadows). */
        const char *clash = declared_kind_of_except(&tc, cd->text, cd->text_len,
                                                    cd, (int)cd->mod_id);
        /* An invariant-carrying struct reports its own, stricter refusal
         * (any other declaration of its name) in the invariant pass. */
        bool inv_owner = false;
        for (int si = 0; clash != NULL && si < tc.nstructs; si++) {
            const velo_ast_node_t *sd = tc.structs[si];
            inv_owner =
                inv_owner ||
                (sd->mod_id == cd->mod_id && sd->text_len == cd->text_len &&
                 memcmp(sd->text, cd->text, cd->text_len) == 0 &&
                 struct_invariant(sd) != NULL);
        }
        if (clash != NULL && !inv_owner &&
            (strcmp(clash, "a task") == 0 || strcmp(clash, "a struct") == 0)) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, cd,
                    "'%.*s' is already declared as %s; a const cannot share "
                    "its name",
                    (int)cd->text_len, cd->text, clash);
            break;
        }
        if (!require_const_expr(&tc, cd->b, "a const's value")) {
            break;
        }
        type_t want = ty_from_annotation(&tc, cd->a);
        if (!tc.failed && type_holds_func(&want, 0)) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, cd->b,
                    "a const's value must be a compile-time constant "
                    "expression: a function is not one (bind it to a local, "
                    "or call the task by its own name)");
            break;
        }
        type_t got = check_expr(&tc, cd->b);
        if (!tc.failed && !assignable(got, want)) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, cd,
                    "const '%.*s' is declared %s but its value is %s",
                    (int)cd->text_len, cd->text, tn(want), tn(got));
        }
        /* The check may have rewritten the value into a call (a list
         * comparison into the prelude's helper): the shape rule reads it
         * again. */
        if (!tc.failed && !tc.quiet &&
            !require_const_expr(&tc, cd->b, "a const's value")) {
            break;
        }
    }

    /* EVERY REFINEMENT'S PREDICATE, checked in two halves that catch different
     * things.
     *
     * HERE, beside the consts and not one line earlier, for the reason their
     * comment gives: both use require_const_expr, which tells a `float(...)`
     * CONVERSION from a same-named USER TASK only by the call kind check_expr
     * records, and that needs the sig table. MEASURED with this loop before
     * Pass 1: `task int(x: int)` plus `type Pos = int where int(self) > 0`
     * COMPILED — a call smuggled into a predicate, the one thing the
     * restriction exists to stop.
     *
     * SHAPE first, via the same require_const_expr a `const` initialiser uses:
     * that is precisely the "restricted, pure" rule this needs — no calls, so a
     * predicate cannot have side effects, cannot fail, and cannot PARK. If it
     * could, a `case Pos as p:` pattern could do any of those, which is the
     * reason the restriction exists rather than a preference.
     *
     * NAMES AND TYPE second, and it is NOT redundant: require_const_expr admits
     * any IDENT without resolving it (const names are resolved later, by the
     * fold), so on shape alone `self > nonsense_name` passes. Only checking the
     * expression catches an unbound name — and it is also what gives `self` a
     * type.
     *
     * `self` IS BOUND TO THE BASE, not to the refinement. The value under test
     * is a candidate: it is not known to satisfy the predicate — that is what
     * the predicate is deciding — so typing it as `Pos` would assume the
     * conclusion. */
    for (int i = 0; i < tc.nrefines && !tc.failed; i++) {
        const velo_ast_node_t *d = tc.refines[i];
        /* A REFINEMENT CANNOT SHARE ITS NAME with anything else declared —
         * the same rule, and the same flat symbol space, as the task-vs-struct
         * collision Pass 1 rejects (above). It was missing, and slice 3 made
         * it bite: `type Pos` beside `struct Pos` gave ONE NAME TWO MEANINGS
         * in one program (an annotation `p: Pos` resolved to the struct while
         * `Pos.of(5)` resolved to the refinement, surfacing much later as a
         * nonsense arithmetic error), and `type Pos` beside `task Pos` made
         * the refinement arm claim `Pos.__name__` — reflection that worked
         * before. EVERY KIND, not the struct/task pair this started as: a sum
         * and a refinement both spell `type X = …` and compiled together; an
         * enum and a refinement reported an `as` form written nowhere; a const
         * and a refinement each answered to `Pos` in different expressions.
         * Rejecting at the DECLARATION fixes them where they start, rather
         * than ordering arms and leaving the ambiguity in the language. */
        /* THE FLAT question, which is what this rule shipped with in slice 3
         * — neither widened nor narrowed here, since a change to it is a
         * change to a rule programs already depend on. */
        const char *clash = declared_kind_of_except(&tc, d->text, d->text_len,
                                                    d, VELO_TC_ANY_MODULE);
        if (clash != NULL) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, d,
                    "'%.*s' is already declared as %s; a refinement type "
                    "cannot share its name",
                    (int)d->text_len, d->text, clash);
            break;
        }
        /* Resolve in the DECLARING module's scope, like the sum loop below:
         * a refinement names its base from where IT is written. */
        tc.cur_mod = d->mod_id;
        type_t base = ty_from_annotation(&tc, d->a);
        if (tc.failed) {
            break;
        }
        /* AN ARRAY IS NOT A REFINABLE BASE. Refused at the
         * DECLARATION, where the refinement-of-a-refinement rule below already
         * establishes that a check firing only on use is not a check.
         *
         * The reason is not that it is unsound but that it is UNREVIEWED, and
         * the two features meet on a rule settled the hard way: a
         * BY-REFERENCE base's predicate may only test `self` against None, and
         * an Array has no None — so there is no predicate a refinement over
         * one could usefully carry, while `A.of(...)` would still mint the
         * whole `T ! RefineError` construction surface over a block whose
         * copying story is exactly what T3 fenced. Nothing is lost by saying so
         * now; the alternative is a cross-product neither phase reviewed. */
        if (base.kind == TY_ARRAY) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, d,
                    "'%.*s' refines %s, which carries no predicate a "
                    "refinement could check: a by-reference base may only test "
                    "'self' against None (gitea #44 slice 4a) and a storage "
                    "block is never None",
                    (int)d->text_len, d->text, tn(base));
            break;
        }
        /* REFINEMENT-OF-A-REFINEMENT, REJECTED AT THE DECLARATION.
         *
         * ty_from_annotation_impl's refine arm rejects this too, but only when
         * something RESOLVES the name — so `type Even = Pos where …` that
         * nobody uses slipped through entirely. Measured: it compiled. A check
         * that fires only on use is not a check on the declaration.
         *
         * (The arm there still earns its place: testing the base BEFORE
         * resolving it is what makes a cycle terminate.) */
        if (base.refine != NULL) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, d,
                    "'%.*s' refines '%.*s', which is itself a refinement — "
                    "refine the base type instead",
                    (int)d->text_len, d->text, (int)base.refine->text_len,
                    base.refine->text);
            break;
        }
        if (!require_const_expr(&tc, d->b, "a refinement predicate")) {
            break;
        }
        /* A BY-REFERENCE BASE'S PREDICATE MAY ONLY TEST THE REFERENCE
         * — the rule that makes this feature's promise true.
         *
         * SLICES 1-3 SHIPPED THIS UNSOUND, and it is not a corner: MEASURED,
         *
         *     type Good = P where self.x > 0
         *     mut p: P = P(3)
         *     match Good.of(p):
         *         case g:
         *             p.x = -5
         *             return want(g)     # want(g: Good) receives -5
         *
         * and likewise through the slice-2 pattern form, through a second
         * alias binding, through a `mut` parameter in a callee, and out of the
         * arm entirely via a struct FIELD or a `List[Good]`.
         *
         * THE EPIC'S SOUNDNESS ARGUMENT DOES NOT EXTEND TO REFERENCES. "`as p`
         * binds a NEW name, so the refinement rides a VALUE, not a flow fact,
         * and nothing can invalidate it" is exactly true of values — verified,
         * reassigning a scalar source leaves the refined binding alone — and a
         * struct is a reference: the refined binding and the source are ONE
         * object, reachable through a type that carries no predicate.
         *
         * `self != None` SURVIVES, and is why the rule is about what may be
         * READ rather than about struct bases: it tests the REFERENCE, which
         * the binding carries by value like any other. Measured sound both
         * ways — rebinding the source to None leaves the refined binding
         * intact, and slice 1's inbound rule refuses None into the refined
         * slot from either direction.
         *
         * A CONTAINER IS NOT EXEMPT, though the first version of this rule
         * said so: `7 in self` and `self != [7]` both say plenty without
         * naming a field, and `xs[0] = 1` after the check produced a
         * `HasSeven` with no 7 (measured). The gate is therefore
         * type_is_by_value, not a kind test. What survives untouched is the
         * vacuous newtype — `type Ids = List[int] where True` never mentions
         * `self`, so it claims nothing and nothing can invalidate it. */
        if (!type_is_by_value(base)) {
            const velo_ast_node_t *use = byref_predicate_illegal_self_use(d->b);
            if (use != NULL) {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, use,
                        "'%.*s' refines %s, which is carried by REFERENCE, so "
                        "its predicate may only test the reference itself "
                        "('self == None' / 'self != None'). Anything read "
                        "THROUGH it — a field, an element, 'str(self)' (which "
                        "dispatches '__str__'), or a comparison against a "
                        "literal — can be made false by a `mut` alias after "
                        "the predicate has been proved. Constrain the FIELD or "
                        "ELEMENT type instead, which is checked at every "
                        "assignment — or declare the condition ON the struct, "
                        "as a trailing 'where' clause in its body, which is "
                        "checked at the struct's own check points",
                        (int)d->text_len, d->text, tn(base));
                break;
            }
        }
        int saved = tc.nsyms;
        base.refine = NULL; /* the candidate is a BASE value — see above */
        sym_define(&tc, "self", 4, base, true, false);
        type_t pt = check_expr(&tc, d->b);
        tc.nsyms = saved;
        if (tc.failed) {
            break;
        }
        if (pt.kind != TY_BOOL) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, d->b,
                    "a refinement predicate must be a bool, got %s", tn(pt));
            break;
        }
    }
    tc.cur_mod = 0;

    /* EVERY STRUCT INVARIANT'S PREDICATE, validated
     * BESIDE the refinement predicates above and for the identical reason:
     * both use require_const_expr, which tells a `float(...)` CONVERSION from
     * a same-named USER TASK only by the call kind check_expr records, and
     * that needs Pass 1's signature table.
     *
     * THREE HALVES, each catching what the others cannot. SHAPE via
     * require_const_expr — no calls, so a predicate cannot act, fail or park;
     * the `self` WHITELIST (invariant_illegal_self_use) — what may be read,
     * stated positively so the next dunder-dispatching form cannot get past
     * it; and NAMES AND TYPE via check_expr, which resolves the free names
     * require_const_expr admits without looking at, folds the consts among
     * them, and is what makes the predicate a bool. */
    for (int i = 0; i < tc.nstructs && !tc.failed; i++) {
        const velo_ast_node_t *sd = tc.structs[i];
        const velo_ast_node_t *pred = struct_invariant(sd);
        if (pred == NULL) {
            continue;
        }
        /* A NAME WITH AN INVARIANT MEANS TWO THINGS AT ONCE unless it is the
         * only declaration of that name, and this is the same flat symbol
         * space — and the same lesson — slice 3's refinement collision rule
         * came from. It is asked only of an invariant-carrying struct because
         * that is the surface this slice adds; the plain-struct pairs are
         * pre-existing behaviour and are not this slice's to change. */
        /* THIS MODULE's namespace, not the merged program's. A name means
         * what the module that wrote it declares, so an invariant
         * `struct Range` in main and an unrelated `Range` in an import are two
         * names. MEASURED with the flat question: the enum pair was rejected
         * while the identical plain-struct program compiled, and a same-named
         * struct pair answered differently depending on IMPORT ORDER. */
        const char *clash = declared_kind_of_except(&tc, sd->text, sd->text_len,
                                                    sd, (int)sd->mod_id);
        if (clash != NULL) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, sd,
                    "'%.*s' is already declared as %s; a struct carrying an "
                    "invariant cannot share its name",
                    (int)sd->text_len, sd->text, clash);
            break;
        }
        tc.cur_mod = sd->mod_id;
        /* THE `self` WHITELIST RUNS FIRST, ahead of the shape rule, and that
         * ordering is what keeps each refusal's message its own. Both rules
         * refuse `self.xs[0]`, but require_const_expr can only say "must be a
         * compile-time constant expression" — true of the INDEX and useless
         * advice for the mistake, which is reading an ELEMENT. The specific
         * rule reporting first leaves the general one to catch exactly what it
         * is for: `len(str(self.a))`, whose `self` use is legitimate and whose
         * CALL is the fault. */
        const velo_ast_node_t *at = sd;
        const char *what = NULL;
        uint32_t what_len = 0;
        inv_use_t use =
            invariant_illegal_self_use(&tc, sd, pred, &at, &what, &what_len);
        if (use != INV_USE_OK) {
            switch (use) {
            case INV_USE_NO_SUCH_FIELD:
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, at,
                        "'%.*s' has no field '%.*s'", (int)sd->text_len,
                        sd->text, (int)what_len, what);
                break;
            case INV_USE_BYREF_FIELD:
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, at,
                        "a struct invariant may not read '%.*s.%.*s': that "
                        "field is carried by REFERENCE, so an alias holding "
                        "the same value could falsify the invariant with the "
                        "struct never touched. Constrain the ELEMENT type "
                        "instead, which is checked at every assignment",
                        (int)sd->text_len, sd->text, (int)what_len, what);
                break;
            case INV_USE_NESTED:
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, at,
                        "a struct invariant may read only '%.*s's OWN fields, "
                        "not THROUGH one — declare the condition on the struct "
                        "that owns the field it constrains",
                        (int)sd->text_len, sd->text);
                break;
            case INV_USE_INDEX:
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, at,
                        "a struct invariant may not index into 'self': an "
                        "element is reached through a reference, which an "
                        "alias could change with the struct never touched");
                break;
            default:
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, at,
                        "a struct invariant reads 'self' only through its own "
                        "fields ('self.<field>'), never as a whole value");
                break;
            }
            break;
        }
        if (!require_const_expr(&tc, pred, "a struct invariant")) {
            break;
        }
        int saved = tc.nsyms;
        /* `self` IS THE STRUCT here, unlike a refinement's candidate: the
         * value under test is a fully-formed '%.*s' whose fields are being
         * inspected, not a base value that may or may not become one. */
        sym_define(&tc, "self", 4, struct_type(sd), true, false);
        type_t pt = check_expr(&tc, pred);
        tc.nsyms = saved;
        if (tc.failed) {
            break;
        }
        if (pt.kind != TY_BOOL) {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, pred,
                    "a struct invariant must be a bool, got %s", tn(pt));
            break;
        }
    }
    tc.cur_mod = 0;

    /* STAMP EVERY PROTOCOL SIGNATURE'S ANNOTATIONS NOW, not only
     * when a call through it is checked (method_ret_type): the C backend's
     * dispatch helpers read each signature's return rtype
     * (emit_native_dispatch_helpers -> task_ret_ctype) for EVERY protocol in
     * the program, called or not. A signature only stamped by a call kept
     * the FIRST check's pointer when codegen_emit's post-prune re-check
     * (velo_lang_prune_apply) did not reach that call and freed the first
     * typeinfo — a heap-use-after-free under ASan (an http program that never
     * pulls a `ChunkSource`). QUIET: a bad annotation is reported where it
     * always was, at a use, never first here. */
    bool sig_quiet = tc.quiet;
    tc.quiet = true;
    for (int i = 0; i < tc.nprotocols; i++) {
        const velo_ast_node_t *proto = tc.protocols[i];
        tc.cur_mod = proto->mod_id;
        for (size_t s = 0; proto->b != NULL && s < proto->b->items.count; s++) {
            const velo_ast_node_t *sig = proto->b->items.items[s];
            if (sig->a != NULL) {
                (void)ty_from_annotation(&tc, sig->a);
            }
            for (size_t k = 0; k < sig->items.count; k++) {
                const velo_ast_node_t *prm = sig->items.items[k];
                if (prm != NULL && prm->a != NULL) {
                    (void)ty_from_annotation(&tc, prm->a);
                }
            }
        }
    }
    tc.quiet = sig_quiet;
    tc.cur_mod = 0;

    VELO_CHECKSTATS_END(VELO_CHECKSTATS_SIGS);
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_INFER);
    /* Pass 1.5: infer unannotated task return types to a fixpoint, so a call to
     * an unannotated task resolves to a concrete type regardless of definition
     * order — including a forward reference (callee defined after its caller)
     * and mutual recursion, which a single program-order pass cannot resolve.
     * Each round checks every unannotated task body quietly (no diagnostics),
     * letting check_task widen its inferred return into its signature (see the
     * propagation there); iterate until a round changes nothing. Convergence is
     * guaranteed because the join only ascends a finite type lattice, so each
     * round that changes anything strictly widens some signature; the numeric
     * bound is a backstop. A task left TY_ANY here is genuinely un-inferrable
     * and is reported by Pass 2. */
    /* Only when Pass 1 left the program well-formed: a Pass-1 failure can
     * `break` with a malformed signature registered (e.g. a too-many-params
     * task whose sig->nparams exceeds its populated params[]), and running
     * check_task on it would read out of bounds. Pass 2 has the same guard;
     * quiet mode never latches tc.failed, so a single entry guard covers the
     * whole pre-pass. */
    tc.quiet = true;
    /* Every struct's methods are final from here (derives and mints ran
     * above; a clone or a minted struct is built before its row exists). */
    tc.satisfiers_live = true;
    /* The convergence backstop counts every signature the fixpoint can
     * widen: the task sigs AND the inferable method entries (a program of
     * mostly methods must not exhaust the bound before its chains resolve).
     */
    int n_inferable_methods = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        /* An enum method joins the same fixpoint as a struct method's
         * — an enum is never generic, so method_ret_inferable's
         * tparam-count test is trivially true for it. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t mi = 0; mi < d->b->items.count; mi++) {
                if (method_ret_inferable(d, d->b->items.items[mi])) {
                    n_inferable_methods++;
                }
            }
        }
    }
    /* DEC-802-4 (b): a callable whose result may borrow (a freezable or
     * fallible return) joins too, annotated or not, so every summary has
     * settled before the body pass reads one; a summary only grows, at most
     * 128 bits per callable. */
    int n_borrowing = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        n_borrowing += borrow_prepass_count(&tc, program->items.items[i]);
    }
    int iter_cap = 4 * (tc.nsigs + n_inferable_methods) + 4 + 128 * n_borrowing;
    bool borrow_open = false;
    for (int iter = 0; !tc.failed && iter <= iter_cap; iter++) {
        tc.sig_changed = false;
        tc.borrow_changed = false;
        for (size_t i = 0; i < program->items.count; i++) {
            const velo_ast_node_t *decl = program->items.items[i];
            /* METHODS joined the fixpoint (the epic's point): re-check every
             * inferable method of a non-generic struct; check_method widens
             * its mrets entry and re-arms via tc.sig_changed exactly as
             * check_task widens sig->ret. A generic struct's methods are
             * checked per clone during monomorphization (after this) and
             * keep requiring an annotation. */
            if ((decl->kind == VELO_AST_STRUCT_DECL ||
                 decl->kind == VELO_AST_ENUM_DECL) &&
                decl->b != NULL) {
                for (size_t mi = 0; mi < decl->b->items.count; mi++) {
                    const velo_ast_node_t *m = decl->b->items.items[mi];
                    if (method_ret_inferable(decl, m) ||
                        borrow_prepass_method(&tc, decl, m)) {
                        check_method(&tc, decl, m);
                    }
                }
                continue;
            }
            if (decl->kind != VELO_AST_TASK_DECL) {
                continue;
            }
            tc_sig_t *sig = (tc_sig_t *)sig_of_decl(&tc, decl);
            if (sig == NULL ||
                (decl->a != NULL && !borrow_prepass_task(decl, sig))) {
                continue; /* annotated tasks already have a concrete sig->ret */
            }
            /* Re-check every unannotated task (not just still-TY_ANY ones): an
             * already-committed return may still need to WIDEN once a forward
             * reference it depends on resolves. check_task widens sig->ret and
             * sets tc.sig_changed on any change. */
            check_task(&tc, decl, sig);
        }
        borrow_open = tc.borrow_changed;
        if (!tc.sig_changed && !tc.borrow_changed) {
            break;
        }
    }
    if (borrow_open) {
        tc_borrow_saturate(&tc); /* stopped at the bound: assume the worst */
    }
    tc.quiet = false;

    /* The CHECKED actions (`@compile_assert`) fold now: after the signature
     * fixpoint, so a condition can name any declared type — and BEFORE the
     * body pass, so an assert about a broken assumption reports itself rather
     * than the body errors that assumption causes (the same ordering instinct
     * that fires `@compile_error` before the check). */
    if (!tc.failed) {
        check_assert_actions(&tc);
    }

    VELO_CHECKSTATS_END(VELO_CHECKSTATS_INFER);
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_BODIES);
    /* Pass 2: check each task body, and each struct's method bodies (recording
     * was enabled up front, before Pass 0).
     *
     * A GENERIC task's body is NOT checked here. There is nothing useful to say
     * about it in the abstract — `T` is not a type, it is a hole — and checking
     * it once, with `T` standing in for everything, is what forced every
     * compromise this pass removes: the deferred operator checks, `T` behaving
     * like `any` inside the body, and the flat refusal of `@typeof`. Its
     * INSTANTIATIONS are checked instead, below, each against its own copy of
     * the body, where `T` is an int. */
    for (size_t i = 0; i < program->items.count && !tc.failed; i++) {
        const velo_ast_node_t *decl = program->items.items[i];
        if (decl->kind == VELO_AST_TASK_DECL) {
            if (has_macro_attr(decl) && velo_lang_meta_is_module_task(decl)) {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, decl,
                        "'@module_task' on '%.*s': a macro is expanded away "
                        "and has no entry to mint",
                        (int)decl->text_len, decl->text);
                break;
            }
            if (has_macro_attr(decl)) {
                /* A `@macro` task's body is a TEMPLATE (`return @quote…`),
                 * never ordinary code — checking it here would try to type
                 * its holes against the `ast` shapes its parameters name,
                 * which is not what they mean. Never checked, never called;
                 * only expanded, then dropped (drop_macro_decls). */
                continue;
            }
            if (tc_task_is_generic(decl)) {
                /* `@export` is refused HERE, on the ORIGINAL, because this is
                 * the only pass that ever sees one: monomorphization removes
                 * the generic decl and check_task then runs on CONCRETE
                 * clones, whose `c` is empty — the refusal inside
                 * check_export_task would never fire for the shape it names.
                 * (Measured: `@export task f[T]` called at int compiled and
                 * ran clean before this line existed.) */
                check_export_task(&tc, decl);
                continue; /* checked per instantiation (monomorphize) */
            }
            const tc_sig_t *sig = sig_of_decl(&tc, decl);
            /* THE ENTRY RULE (EMB5). The module-0 top-level `main` is the
             * process entry, and its signature is closed to exactly THREE
             * forms:
             *
             *   task main() -> …                 the entry takes nothing
             *   task main(args: str) -> …        THE CALLER'S ARGUMENT LINE
             *   task main(args: List[str]) -> …  argv, one
             *                                    element per argument
             *
             * Anything else is refused here, in the shared checker, so both
             * backends accept and reject the same programs — the invariant the
             * one checker exists for. The (mod_id 0, top-level, "main")
             * predicate mirrors codegen's is_main_task and the VM's own twin;
             * the entry has a per-layer copy by design.
             *
             * WHY THE SECOND FORM IS SAFE: both backends supply the
             * value — vm.c binds the entry frame's parameter slot and
             * codegen.c emits the field and its prologue (without them the VM
             * reads garbage and SIGSEGVs, and the generated unit names an
             * undeclared `args` and fails to COMPILE while `--emit-c` still
             * exits 0). The value is one rule in all three modes: the caller's
             * argument line. For a program the caller is the command line
             * (velo_os_args_line, the recorded argv joined); for a
             * `--emit-module` command the caller is the shell, and the line is
             * its own, verbatim.
             *
             * THE THIRD FORM (List[str]) reads the SAME recorded argv a
             * second way — velo_os_argc/argv, one element per argument, the
             * program's own arguments after the program path (`velo prog.velo
             * a b` and `./prog a b` both give `["a", "b"]`) — exactly what
             * `sys.args()` already returns, so a `main` and a helper it calls
             * can never see the two disagree.
             *
             * The `sys` hint stays on the REFUSED path, where it is still the
             * right advice: a `main` that wants the ENVIRONMENT gets it from
             * the module rather than from a parameter this rule does not
             * offer. */
            if (velo_lang_meta_is_module_task(decl) &&
                !tc_check_module_task(&tc, decl, sig)) {
                break;
            }
            if (velo_lang_meta_is_test(decl) &&
                !tc_check_test_task(&tc, decl, sig)) {
                break;
            }
            bool is_entry = tc_decl_is_entry_main(decl);
            if (is_entry && sig != NULL && sig->nparams > 0 &&
                !entry_args_param_ok(decl, sig)) {
                /* WITHIN VELO_LANG_EVAL_ERROR_MAX (160) — measured, not
                 * assumed: an earlier draft of this message ran to 190 bytes
                 * and snprintf cut the sys-module half clean off, so the
                 * diagnostic still named the legal forms while silently
                 * dropping the advice for the programs it was refusing. */
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, decl,
                        "the entry 'main' takes no parameters, "
                        "`main(args: str)` (the argument line), or "
                        "`main(args: List[str])` (argv). For the "
                        "environment, use the sys module");
                break;
            }
            check_task(&tc, decl, sig);
        } else if (decl->kind == VELO_AST_STRUCT_DECL) {
            /* Field defaults are validated for EVERY struct, including a
             * method-less one (which has no body pass below) and a generic
             * one (its defaults are concrete — a `T` field cannot carry one).
             */
            check_field_defaults(&tc, decl);
            if (decl->b != NULL && !struct_is_monomorphized(decl)) {
                /* A generic struct's method body is not checked in the abstract
                 * — same single-slot reason as a generic task's. Its
                 * INSTANTIATIONS are checked instead, each against its own
                 * clone (monomorphize). */
                for (size_t m = 0; m < decl->b->items.count && !tc.failed;
                     m++) {
                    check_method(&tc, decl, decl->b->items.items[m]);
                }
            }
        } else if (decl->kind == VELO_AST_ENUM_DECL) {
            /* An enum's own body-check arm, not folded into the
             * STRUCT_DECL arm above: an enum has no field defaults to
             * validate and no monomorphization story (it is never generic),
             * so there is nothing to share beyond the check_method call
             * itself. */
            for (size_t m = 0;
                 decl->b != NULL && m < decl->b->items.count && !tc.failed;
                 m++) {
                check_method(&tc, decl, decl->b->items.items[m]);
            }
        }
    }

    VELO_CHECKSTATS_END(VELO_CHECKSTATS_BODIES);
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_MONO);
    /* Pass 2b: MONOMORPHIZE. The call sites checked above told us which
     * instantiations exist; clone each generic body once per instantiation and
     * check it CONCRETELY. A clone may call another generic — its arguments are
     * concrete now — so this iterates until nothing new appears. Then every
     * call is retargeted at the clone it binds, and the generic originals are
     * dropped: the program that reaches a backend holds only concrete tasks.
     *
     * ONCE per tree: the same AST is routinely checked twice (the driver
     * checks, then the backend's own recording check runs on what the driver
     * already rewrote). The PROGRAM's flag records the completed rewrite —
     * the second run skips the whole monomorphization complex by
     * declaration rather than by finding no generics left. */
    const bool already_mono = program->flag;
    if (!tc.failed && !already_mono) {
        monomorphize(&tc, (velo_ast_node_t *)program);
    }

    /* A dead monomorphized STRUCT (never used at a concrete instantiation) is
     * DROPPED, not an error (macro-hardening: unblocks a
     * macro that must `import` a generic struct for its own free-reference
     * hygiene (macro_check_free_refs_reified requires an invocation's spliced
     * names resolve in the macro's own module) while only ever referencing it
     * as spliced `ast` DATA, never concretely instantiating it; pinned by
     * the codegen case macro_dead_generic_never_instantiated).
     *
     * SOUNDNESS: the ORIGINAL rejection existed because a generic struct's
     * method body is never checked in the abstract (see the `!struct_is_
     * monomorphized` comment above) -- only each CONCRETE instantiation is,
     * once cloned by `monomorphize` above. At n==0 no clone was ever made, so
     * no method body of this decl was EVER type-checked by any pass -- but by
     * that same token, nothing specializes it and nothing is emitted from it:
     * `drop_generics` below removes every `struct_is_monomorphized` original
     * unconditionally (instantiated or not), so neither backend, nor the
     * `examples_lower_natively` gate, is ever handed this struct's still-`T`
     * body. An unchecked body that ships nowhere is harmless; the rejection's
     * rationale is moot for it. A struct that IS instantiated somewhere
     * (n>0) is UNAFFECTED by this change -- monomorphize already cloned and
     * checked each of its instantiations above, concretely, same as before.
     *
     * NUDGE: dropping loses the "you imported this and never used it" signal
     * a plain unused import deserves, so keep it where it is cleanly
     * separable from the macro-splice case: `generic_mentioned_outside`
     * checks whether the decl's name appears ANYWHERE in the program besides
     * its own declaration and the `import` line naming it. A macro that only
     * ever references the name as quoted `ast` DATA (e.g. an
     * `Ident("Holder")` value it constructs) never matches this BARE-lexeme
     * test, so it is silently dropped with no note either -- documented
     * tradeoff: a false "referenced" reading only costs a missing nudge, never
     * a wrong drop or a wrong error (the same over-inclusion-is-safe posture
     * `subtree_mentions` itself documents). `tc_note` is a NOTE, not an error,
     * so it never fails the sub-program's own check (macro_ensure_subprogram)
     * or the recording re-checks (vm.c/codegen.c) that pass no diag list and
     * silently drop notes -- it only ever reaches the user through the
     * driver's own top-level `velo_lang_typecheck_diags` call.
     *
     * Skipped after a recording OOM (never a false reject), and on an
     * already-monomorphized tree (no generic remains to consider). The task
     * rule below is the analogous rule for a generic TASK, and still errors
     * unconditionally -- NOT because a dead task escapes `drop_generics`
     * (review-caught: it does not; `drop_generics` drops on
     * `tc_task_is_generic(d) || struct_is_monomorphized(d)`, so a dead
     * generic task leaves the program exactly as a dead generic struct
     * does). The real reason this
     * slice narrows only the STRUCT rule: a generic task has no "imported
     * for hygiene, referenced only as spliced `ast` data, never actually
     * called" shape motivating the change -- nothing here calls a macro's
     * OWN sub-program task by literal name the way a splice references a
     * struct by literal name-as-data, so narrowing the task rule too would
     * only ever discard a genuine "never called" mistake with no compensating
     * macro use case to protect. Left as future work if one turns up, not
     * ruled out on principle. */
    if (!tc.failed && !already_mono && !tc.struct_insts_oom) {
        for (size_t i = 0; i < program->items.count && !tc.failed; i++) {
            const velo_ast_node_t *d = program->items.items[i];
            if (!struct_is_monomorphized(d)) {
                continue;
            }
            int n = 0;
            for (int k = tc_struct_inst_first(&tc, d); k >= 0;
                 k = tc.struct_insts[k].next_of_decl) {
                n++;
            }
            const velo_ast_node_t *imp =
                n == 0 ? find_import_of(program, d) : NULL;
            /* An imported module's unused generic nobody named is library
             * code, dropped silently (the task rule's posture). */
            if (n == 0 && (d->mod_id == 0 || imp != NULL) &&
                !generic_mentioned_outside(program, d)) {
                tc_note(&tc, VELO_ERROR_LANG_TYPE, imp != NULL ? imp : d,
                        "generic struct '%.*s' defines methods but is never "
                        "used at a concrete instantiation and is not "
                        "otherwise referenced; dropped as dead code",
                        (int)d->text_len, d->text);
            }
        }
    }

    /* Reject a generic TASK the monomorphizing backends cannot specialize: one
     * in the MAIN module never called at a concrete type (nothing to seed a
     * specialization — an uninstantiated generic; an imported module's unused
     * one is library code, dropped with the rest by drop_generics), or called
     * at more distinct instantiations than they cap at (TC_MAX_TASK_INSTS ==
     * codegen's VELO_CG_MAX_INSTS). Both type-check-and-run in the interpreters
     * today but fail-to-emit in codegen; rejecting them keeps the three
     * backends in agreement (and removes the last generic-task tag residue
     * before the value tag can be dropped). Recorded at each concrete
     * call/spawn site above; skipped if a recording alloc failed (never a false
     * reject). Cross-generic calls already errored, so a surviving generic here
     * was called only concretely. Runs in both checker entries; skipped on an
     * already-monomorphized tree. */
    if (!tc.failed && !already_mono && !tc.task_insts_oom) {
        for (size_t i = 0; i < program->items.count && !tc.failed; i++) {
            const velo_ast_node_t *d = program->items.items[i];
            if (d->kind != VELO_AST_TASK_DECL || !velo_ast_decl_is_generic(d)) {
                continue; /* not a generic task */
            }
            int n = 0;
            for (int k = 0; k < tc.ntask_insts; k++) {
                if (tc.task_insts[k].decl == d) {
                    n++;
                }
            }
            if (n == 0 && (program->library_check || d->mod_id != 0)) {
                continue;
            }
            if (n == 0) {
                tc_fail(
                    &tc, VELO_ERROR_LANG_TYPE, d,
                    "generic task '%.*s' is never called at a concrete type, "
                    "so it cannot be specialized; call it or remove it",
                    (int)d->text_len, d->text);
            } else if (n > TC_MAX_TASK_INSTS) {
                tc_fail(&tc, VELO_ERROR_LANG_TYPE, d,
                        "generic task '%.*s' is instantiated at %d distinct "
                        "types; at most %d are supported",
                        (int)d->text_len, d->text, n, TC_MAX_TASK_INSTS);
            }
        }
    }

    /* A reach question the first check left open on a generic implementor /
     * variant is settled over the recorded instances, while the generics are
     * still in the program. */
    if (!tc.failed) {
        tc_check_deferred_reach(&tc);
    }

    /* Monomorphization's last steps, and they run HERE — after the checks
     * above, which still need to see the generic originals (an uninstantiated
     * generic is an error, and that check looks for one in the declarations).
     * Every call is pointed at the clone it binds, every struct use is
     * rewritten at its clone, and the generics themselves leave the program:
     * what reaches a backend is concrete, all of it. The two struct sweeps run
     * on the FINAL (post-drop) tree — the recorded types the C backend
     * navigates by are repointed at the clones, and each method call's
     * receiver-struct index is recomputed against the final declaration
     * order. Both only when struct clones exist. The completed rewrite is
     * stamped on the PROGRAM (its flag), so a later check of this tree skips
     * the whole complex instead of repeating it. */
    if (!tc.failed && !already_mono) {
        retarget_calls(&tc, (velo_ast_node_t *)program);
        retarget_struct_uses(&tc, (velo_ast_node_t *)program);
    }
    if (!tc.failed && !already_mono) {
        /* Beside drop_generics and under the same guard, for the same reason:
         * both remove declarations the body pass has finished with, and both
         * must run exactly once per tree — `already_mono` IS `program->flag`,
         * the bit that also gates the mint, so a re-check neither mints nor
         * drops. After Pass 2 and after retarget_calls, so every clone of a
         * generic body carrying a `.of` has had its call site resolved. */
        drop_unused_refine_ctors(&tc);
        drop_generics((velo_ast_node_t *)program);
        drop_macro_decls((velo_ast_node_t *)program);
        if (tc.nstruct_monos > 0) {
            normalize_struct_monos(&tc);
            repoint_struct_rtypes(&tc, program);
            if (!tc.failed) {
                reannotate_method_calls(program, program);
            }
        }
        if (!tc.failed) {
            ((velo_ast_node_t *)program)->flag = true;
        }
    }

    VELO_CHECKSTATS_END(VELO_CHECKSTATS_MONO);
    /* Function effects: every lambda's and task value's effect set is made
     * exact from the recorded bodies. A settling copy (typecheck_impl)
     * reports what grew and skips the recording-only rules below (each is a
     * no-op without types): its verdicts are thrown away. The real check
     * runs from settled stamps, so a stamp that grows here is one the copies
     * could not carry back -- refused rather than accepted on a stale type. */
    const velo_ast_node_t *fx_unsettled = NULL;
    *fx_grew = tc_fx_settle(&tc, program, &fx_unsettled);
    velo_lang_typeinfo_t *fx_types = tc.types;
    if (fx_probe) {
        tc.types = NULL;
    } else if (*fx_grew) {
        if (fx_unsettled->kind == VELO_AST_TASK_DECL) {
            uint32_t nl = 0;
            const char *nm = decl_name(fx_unsettled, &nl);
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, fx_unsettled,
                    "the effects of '%.*s' were read before they settled; "
                    "give the value an annotated slot, or report this",
                    (int)nl, nm);
        } else {
            tc_fail(&tc, VELO_ERROR_LANG_TYPE, fx_unsettled,
                    "the effects of a lambda were read before they settled; "
                    "give the value an annotated slot, or report this");
        }
    }
    /* A defer body cannot WAIT: after every body
     * and clone is checked and the generics are gone, so the transitive walk
     * reads each callee's final, recorded body. Both backends, one rule. */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_DEFER_WAITS);
    tc_check_defer_waits(&tc, program);
    /* A cancel at a park runs the armed defers: each pending
     * cancel exit the bodies recorded is resolved against the shared cancel
     * plan, which reads every callee's recorded body for the same reason.
     * (Its time is booked under the defer-waits checkstats phase.) The file
     * latch's park sites are stamped first, so this plan, every later query
     * (`--facts`) and both backends read one answer. */
    if (!tc.failed) {
        size_t nsites = 0;
        if (velo_lang_file_park_sites_stamp(program, &nsites) != VELO_SUCCESS) {
            tc_fail(&tc, VELO_ERROR_OUT_OF_MEMORY, program,
                    "out of memory stamping the file park sites");
        }
    }
    tc_check_cancel_moves(&tc, program);
    tc_check_spawn_handles(&tc);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_DEFER_WAITS);
    /* A generator body cannot suspend, through a call either:
     * the transitive half of check_task's syntactic gen_body_reject_parks,
     * here for the same reason as the defer rule — it reads every callee's
     * final, recorded body. */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_GEN_WAITS);
    tc_check_generator_waits(&tc, program);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_GEN_WAITS);
    /* `__str__`/`__eq__`/`__hash__` cannot suspend either:
     * a render or a keyed set/dict operation runs them where nothing could
     * resume a park. The same walk, the same reason to run here. */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_DUNDER_WAITS);
    tc_check_dunder_waits(&tc, program);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_DUNDER_WAITS);
    /* Dunders are read-only: after every body and clone is
     * checked, so the transitive half reads each callee's recorded body. */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_DUNDER_RO);
    tc_check_dunder_readonly(&tc, program);
    /* A transaction body may re-run: it may not wait, have a side effect
     * or touch what was declared before it. The same walks, the same
     * reason to run here (booked with the read-only rule). */
    tc_check_transactions(&tc, program);
    tc_check_rmw_across_statements(&tc, program);
    /* The language's fixed limits, enforced at the source position. */
    tc_check_language_limits(&tc, program);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_DUNDER_RO);
    /* A TlsContext moved into a task that frees it is not used again (DEC-460-1
     * (b)): it reads every callee's recorded body. */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_TLS_CTX);
    tc_check_tls_ctx_moves(&tc, program);
    /* A sync call of a task that moves its Socket/File parameter into a
     * spawn, booked with the other move rules. */
    tc_check_sync_handle_moves(&tc, program);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_TLS_CTX);
    /* The spawn-site placement classification: after every
     * body and clone is checked, so the transitive walk reads each callee's
     * recorded body and types; both backends read the stamps through ONE
     * predicate (placement.h). Pins, never fails. */
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_PLACE);
    tc_mark_spawn_placement(&tc, program);
    /* The receive summary, read the same way (resolved callees, recorded
     * channel types); stamps, never fails. */
    tc_mark_rx_summary(&tc, program);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_PLACE);
    tc.types = fx_types;
    /* Re-derive each task's capability flags on the FINAL tree:
     * a `With`/`Spawn` a macro spliced in, or one an `@if` folded
     * away, is invisible to the parser's stamp. Every top-level task and
     * every struct/enum method (the set compiler.c builds task info for) is
     * re-stamped; monomorphized clones sit in `items` too. Both backends read
     * task_flags only after the check (`__flags__`, the task info), so this
     * is the value they see. Idempotent, like every check-twice pass. */
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            d->task_flags = velo_ast_task_flags_of(d->b);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                velo_ast_node_t *md = d->b->items.items[m];
                if (md->kind == VELO_AST_TASK_DECL) {
                    md->task_flags = velo_ast_task_flags_of(md->b);
                }
            }
        }
    }

    /* (No deferred generic-body operator re-validation runs here any more: a
     * generic body — a task's or a struct method's — is checked only per
     * clone, where every operand type is concrete, so `cmp[List[int]]`'s
     * `a == b` and `Box[List[int]]`'s `self.val < o.val` fail in the clone
     * exactly like a direct `list == list` / `list < list`.) */

    velo_error_code_t rc = tc.failed ? tc.error : VELO_SUCCESS;
    if (tc.failed) {
        sink->error = tc.error;
        sink->line = tc.line;
        sink->col = tc.col;
        snprintf(sink->msg, sizeof(sink->msg), "%s", tc.msg);
    }
    /* The meta layer's DECORATOR pass is the last front-end pass: it runs only
     * on a program that type-checked, so it never reports on one already known
     * to be broken. Running it from HERE (like the action pass above) is what
     * puts the `@` attributes on EVERY backend's path — a malformed attribute
     * is an error for the VM and the C backend alike, and a deprecation warning
     * is raised identically by both. */
    if (rc == VELO_SUCCESS) {
        VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_META_CHECK);
        uint16_t meta_mod = 0;
        rc = velo_lang_meta_check(program, tc.diags, sink, &meta_mod);
        if (rc != VELO_SUCCESS) {
            tc.fail_mod = meta_mod;
        }
        VELO_CHECKSTATS_END(VELO_CHECKSTATS_META_CHECK);
    }
    /* The error goes into the diagnostic list too, so a caller that collects
     * diagnostics has ONE channel to report from — errors, warnings and notes
     * together, in one pass, each with its file position. (`diag` stays the
     * error channel for a caller that passes no list.) */
    if (rc != VELO_SUCCESS) {
        /* ...attributed to the file the failing node is IN, which for an
         * imported declaration is not the file being compiled. */
        velo_lang_diag_add_in(tc.diags, module_path(&tc, tc.fail_mod),
                              VELO_LANG_SEVERITY_ERROR, rc, sink->line,
                              sink->col, "%s", sink->msg);
        if (tc.fail_generic != NULL && tc.fail_method != NULL) {
            velo_lang_diag_add_in(
                tc.diags, module_path(&tc, tc.fail_body.mod),
                VELO_LANG_SEVERITY_NOTE, rc, tc.fail_body.line,
                tc.fail_body.col,
                "in method '%.*s' of generic struct '%.*s', instantiated "
                "above",
                (int)tc.fail_method->text_len, tc.fail_method->text,
                (int)tc.fail_generic->text_len, tc.fail_generic->text);
        } else if (tc.fail_generic != NULL) {
            bool st = tc.fail_generic->kind == VELO_AST_STRUCT_DECL;
            velo_lang_diag_add_in(
                tc.diags, module_path(&tc, tc.fail_body.mod),
                VELO_LANG_SEVERITY_NOTE, rc, tc.fail_body.line,
                tc.fail_body.col, "in generic %s '%.*s', instantiated %s",
                st ? "struct" : "task", (int)tc.fail_generic->text_len,
                tc.fail_generic->text, st ? "above" : "by the call above");
        }
        /* one "in expansion of" NOTE per macro invocation the
         * failing node sat inside, innermost first (struct velo_macro_
         * expansion's own doc explains the ordering). Attached ONLY here —
         * beside an error this pass is ALREADY failing on — so a program
         * that type-checks cleanly never gains a note from this, and
         * --notes-as-errors cannot turn a clean program into a rejected one
         * over it. Bounded the same way the expander itself bounds a chain
         * of nested expansions, so a runaway self-expanding macro cannot
         * make this loop unboundedly either. */
        unsigned depth = 0;
        for (const struct velo_macro_expansion *f = tc.fail_expanded_from;
             f != NULL && depth < VELO_LANG_MACRO_MAX_DEPTH;
             f = f->parent, depth++) {
            velo_lang_diag_add_in(tc.diags, module_path(&tc, f->call_mod),
                                  VELO_LANG_SEVERITY_NOTE, rc, f->call_line,
                                  f->call_col, "in expansion of '@%.*s'",
                                  (int)f->macro_name_len, f->macro_name);
        }
    }
    free((void *)tc.structs);
    free((void *)tc.protocols);
    free((void *)tc.enums);
    free((void *)tc.sums);
    free((void *)tc.refines);
    free((void *)tc.consts);
    free(tc.refine_ctors);
    tc_nameidx_free(&tc.struct_idx);
    tc_nameidx_free(&tc.sig_idx);
    tc_nameidx_free(&tc.protocol_idx);
    tc_nameidx_free(&tc.enum_idx);
    tc_nameidx_free(&tc.sum_idx);
    tc_nameidx_free(&tc.refine_idx);
    tc_nameidx_free(&tc.const_idx);
    free(tc.aliases);
    tc_nameidx_free(&tc.alias_idx);
    tc_nameidx_free(&tc.item_idx);
    free((void *)tc.imports);
    tc_ptrmap_free(&tc.sig_by_decl);
    tc_ptrmap_free(&tc.mret_by_method);
    tc_ptrmap_free(&tc.derived_of);
    free(tc.derived_prev);
    tc_ptrmap_free(&tc.refine_by_ref);
    tc_ptrmap_free(&tc.refine_by_task);
    tc_field_memo_free(&tc);
    /* NOT freed here: the `@macro` expansion frames
     * every tagged node's `expanded_from` borrows now live on the PROGRAM
     * node's own pool (velo_ast_pool_macro_frame), not on this tc_t — their
     * lifetime must outlast this ONE typecheck_impl call, since a later,
     * separate check of the same tree (velo_lang_run_vm then
     * velo_lang_codegen_c) may still read them. Freed only by
     * velo_ast_free_expansions / velo_ast_free. */
    for (int i = 0; i < tc.nsigs; i++) {
        free(tc.sigs[i]); /* individually allocated */
    }
    free((void *)tc.sigs);
    assert(tc.binding_depth == 0); /* every push was popped */
    tc_scratch_free(tc.binding_scratch, tc.binding_cap);
    assert(tc.garg_depth == 0);
    tc_scratch_free(tc.garg_scratch, tc.garg_cap);
    assert(tc.dimocc_depth == 0);
    tc_scratch_free(tc.dimocc_scratch, tc.dimocc_cap);
    assert(tc.bindres_depth == 0);
    tc_scratch_free(tc.bindres_scratch, tc.bindres_cap);
    assert(tc.sig_depth == 0);
    tc_scratch_free(tc.sig_scratch, tc.sig_cap);
    assert(tc.nodeptr_depth == 0);
    tc_scratch_free(tc.nodeptr_scratch, tc.nodeptr_cap);
    free(tc.syms);
    free(tc.armed);
    free(tc.cancel_pending);
    free(tc.spawn_handles);
    free(tc.alias_pos);
    tc_borrow_free(&tc);
    for (size_t i = 0; i < tc.nretired; i++) {
        velo_ast_free(tc.retired[i]);
    }
    free((void *)tc.retired);
    free(tc.task_insts);
    free(tc.mrets);
    free(tc.call_sites);
    free(tc.monos);
    free(tc.struct_insts);
    tc_ptrmap_free(&tc.struct_inst_first);
    tc_ptrmap_free(&tc.struct_inst_last);
    tc_protocol_satisfiers_free(&tc);
    free(tc.deferred_reach);
    free(tc.struct_uses);
    free(tc.struct_monos);
    for (size_t i = 0; i < tc.ntypes; i++) {
        free(tc.type_pool[i]); /* pooled nested element/key types */
    }
    free((void *)tc.type_pool);
    for (size_t i = 0; i < tc.nelems_pool; i++) {
        free((void *)tc.elems_pool[i]); /* pooled tuple per-position arrays */
    }
    free((void *)tc.elems_pool);
    for (size_t i = 0; i < tc.nsig_pool; i++) {
        free(tc.sig_pool[i]); /* pooled function-type signatures */
    }
    free((void *)tc.sig_pool);
    /* Macro system S3's lazily-built sub-program (docs/macros-design.md
     * DEC-MACRO-8) — a private clone this tc built and owns outright, torn
     * down the same way any other checked-and-compiled program is (type
     * arena, then compiled program, then the AST). */
    if (tc.macro_subprogram != NULL) {
        velo_astvalue_decls_fini(&tc.macro_sub_decls);
        velo_lang_program_free(&tc.macro_sub_compiled);
        velo_lang_typeinfo_free(tc.macro_sub_types);
        velo_ast_free(tc.macro_subprogram);
    }
    atomic_fetch_add_explicit(&g_expr_checks, tc.expr_checks,
                              memory_order_relaxed);
    assert(tc.narmed == 0 && "an armed argument outlived the check it served");
    /* The recorded types (rtype pointers into ti) go to the caller on success;
     * on a failed check they are useless, so drop them. */
    if (out_types != NULL && rc == VELO_SUCCESS) {
#ifndef NDEBUG
        /* THE RULE'S BELT: a clean recording check leaves
         * no unresolved type in a stamp a backend reads. */
        assert(tc_stamp_audit(program, ti) == 0 &&
               "a recorded stamp holds an unresolved type (gitea #831)");
#endif
        *out_types = ti;
    } else {
        typecheck_drop_types(program, ti);
    }
    return rc;
}

/* Settle the function effects on throwaway copies of @p program into
 * @p seeds (typecheck_effects.c's file doc): check a copy, carry its settled
 * stamps into the seeds, until a copy's settle grows nothing. Each step moves
 * an effect one hop and each seed ascends a four-element lattice, so
 * 2 * targets + 1 copies always suffice. A copy's diagnostics and types are
 * dropped, and no effect refuses it (tc_fx_probing). */
static velo_error_code_t
fx_presettle(const velo_ast_node_t *program, tc_fx_seeds_t *seeds)
{
    tc_fx_probe_t need = tc_fx_needs_probe(program);
    if (need == TC_FX_PROBE_AFTER_SYNTH) {
        /* An item macro may generate a task the user takes as a value: scan a
         * copy checked through its synthesis, where those tasks exist. */
        velo_ast_node_t *copy = tc_fx_probe_copy(program);
        if (copy == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        velo_lang_diag_list_t scratch;
        velo_lang_diag_list_init(&scratch);
        velo_lang_eval_diag_t sd = {0};
        velo_lang_typeinfo_t *ti = NULL;
        bool grew = false;
        const bool outer = tc_fx_probing;
        tc_fx_probing = true;
        (void)typecheck_run(copy, &sd, &scratch, &ti, seeds, true, true, &grew,
                            NULL);
        tc_fx_probing = outer;
        need = tc_fx_needs_probe(copy) == TC_FX_PROBE_YES ? TC_FX_PROBE_YES
                                                          : TC_FX_PROBE_NONE;
        velo_lang_typeinfo_free(ti);
        tc_fx_probe_free(copy);
        velo_lang_diag_list_destroy(&scratch);
    }
    if (need == TC_FX_PROBE_NONE) {
        return VELO_SUCCESS;
    }
    size_t bound = 1;
    for (size_t run = 0; run < bound; run++) {
        velo_ast_node_t *copy = tc_fx_probe_copy(program);
        if (copy == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        velo_lang_diag_list_t scratch;
        velo_lang_diag_list_init(&scratch);
        velo_lang_eval_diag_t sd = {0};
        velo_lang_typeinfo_t *ti = NULL;
        bool grew = false;
        /* Saved and restored, not cleared: a procedural macro's own code is
         * checked by a NESTED check on this thread, which settles too. */
        const bool outer = tc_fx_probing;
        tc_fx_probing = true;
        velo_error_code_t rc = typecheck_run(copy, &sd, &scratch, &ti, seeds,
                                             true, false, &grew, NULL);
        tc_fx_probing = outer;
        size_t ntargets = 0;
        bool ok =
            rc != VELO_SUCCESS || tc_fx_seeds_carry(seeds, copy, &ntargets);
        velo_lang_typeinfo_free(ti);
        tc_fx_probe_free(copy);
        velo_lang_diag_list_destroy(&scratch);
        if (!ok) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        if (rc != VELO_SUCCESS || !grew) {
            break; /* a refused copy: the real check reports why */
        }
        if (bound < 2 * ntargets + 1) {
            bound = 2 * ntargets + 1;
        }
    }
    return VELO_SUCCESS;
}

/* Judge every Array binding's comprehension on a throwaway copy of
 * @p program checked with the settled effects @p fx (typecheck_derive_par.c's
 * file doc) and carry the verdicts into @p seeds. Only a program with such a
 * binding over a `range` pays for the copy; a refused copy leaves no seed (the
 * real check reports why). */
static velo_error_code_t
par_presettle(const velo_ast_node_t *program, const tc_fx_seeds_t *fx,
              tc_par_seeds_t *seeds)
{
    /* A debug session shows the program as written: off for the driver's
     * --debug / --dap, and for any check made while a session is attached
     * (the shell's `dbg run`). */
    if (!velo_lang_par_rewrite_on() || velo_lang_debug_attached() ||
        !tc_par_candidates(program)) {
        return VELO_SUCCESS;
    }
    velo_ast_node_t *copy = tc_fx_probe_copy(program);
    if (copy == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_lang_diag_list_t scratch;
    velo_lang_diag_list_init(&scratch);
    velo_lang_eval_diag_t sd = {0};
    velo_lang_typeinfo_t *ti = NULL;
    bool grew = false;
    velo_error_code_t rc =
        typecheck_run(copy, &sd, &scratch, &ti, fx, false, false, &grew, NULL);
    bool ok = rc != VELO_SUCCESS || tc_par_seeds_collect(seeds, copy);
    velo_lang_typeinfo_free(ti);
    tc_fx_probe_free(copy);
    velo_lang_diag_list_destroy(&scratch);
    return ok ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
}

/* typecheck_run under VELO_CHECK_STATS (checkstats.h): its passes
 * open their own phases, so CHECK is what is left (setup and teardown). */
static velo_error_code_t
typecheck_impl(const velo_ast_node_t *program, velo_lang_eval_diag_t *diag,
               velo_lang_diag_list_t *diags, velo_lang_typeinfo_t **out_types)
{
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_CHECK);
    velo_error_code_t rc = VELO_SUCCESS;
    tc_fx_seeds_t seeds = {0};
    /* Every check settles the effects first (every entry records). */
    assert(out_types != NULL);
    if (program != NULL && program->kind == VELO_AST_PROGRAM) {
        rc = fx_presettle(program, &seeds);
    }
    tc_par_seeds_t par = {0};
    if (rc == VELO_SUCCESS && program != NULL &&
        program->kind == VELO_AST_PROGRAM) {
        rc = par_presettle(program, &seeds, &par);
    }
    if (rc == VELO_SUCCESS) {
        /* A real check compares effects, even nested inside a copy's (a
         * procedural macro's code); the outer setting comes back after. */
        const bool outer = tc_fx_probing;
        tc_fx_probing = false;
        bool fx_grew = false;
        rc = typecheck_run(program, diag, diags, out_types, &seeds, false,
                           false, &fx_grew, &par);
        tc_fx_probing = outer;
    }
    tc_fx_seeds_destroy(&seeds);
    tc_par_seeds_destroy(&par);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_CHECK);
    return rc;
}

typedef struct {
    const velo_ast_node_t *program;
    velo_lang_eval_diag_t *diag;
    velo_lang_diag_list_t *diags;
    velo_lang_typeinfo_t **out_types;
    velo_error_code_t rc;
} typecheck_call_t;

static void
typecheck_call(void *arg)
{
    typecheck_call_t *c = arg;
    /* The checker adds clones and minted declarations, never an import. */
    velo_ast_import_index_t *ix = velo_ast_import_scope_begin(c->program);
    c->rc = typecheck_impl(c->program, c->diag, c->diags, c->out_types);
    velo_ast_import_scope_end(ix);
}

static velo_error_code_t
typecheck_on_front_stack(const velo_ast_node_t *program,
                         velo_lang_eval_diag_t *diag,
                         velo_lang_diag_list_t *diags,
                         velo_lang_typeinfo_t **out_types)
{
    /* Every check records: a rule keyed on a recorded type (an Array's row
     * range) answers alike whether or not the caller keeps the arena. */
    velo_lang_typeinfo_t *scratch = NULL;
    typecheck_call_t c = {program, diag, diags,
                          out_types != NULL ? out_types : &scratch,
                          VELO_SUCCESS};
    velo_lang_front_stack_call(typecheck_call, &c);
    if (out_types == NULL) {
        typecheck_drop_types(program, scratch);
    }
    return c.rc;
}

velo_error_code_t
velo_lang_typecheck(const velo_ast_node_t *program, velo_lang_eval_diag_t *diag)
{
    return typecheck_on_front_stack(program, diag, NULL, NULL);
}

velo_error_code_t
velo_lang_typecheck_types(const velo_ast_node_t *program,
                          velo_lang_eval_diag_t *diag,
                          velo_lang_typeinfo_t **out_types)
{
    return typecheck_on_front_stack(program, diag, NULL, out_types);
}

velo_error_code_t
velo_lang_typecheck_diags(const velo_ast_node_t *program,
                          velo_lang_eval_diag_t *diag,
                          velo_lang_diag_list_t *diags,
                          const velo_lang_diag_policy_t *policy,
                          velo_lang_typeinfo_t **out_types)
{
    velo_error_code_t rc =
        typecheck_on_front_stack(program, diag, diags, out_types);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    /* The check passed, but the policy may still reject the program for a
     * warning or a note it raised. The diagnostic is already in `diags` — the
     * caller reports it from there (at its promoted severity), so nothing is
     * copied into `diag`: it would only be printed twice. What comes back is
     * the promoted diagnostic's own error code. */
    velo_error_code_t promoted = velo_lang_diag_promoted_error(diags, policy);
    if (promoted == VELO_SUCCESS) {
        return VELO_SUCCESS;
    }
    /* The recorded types are useless to a rejected program (the caller will not
     * run it), so drop them — matching a failed check. */
    if (out_types != NULL) {
        typecheck_drop_types(program, *out_types);
        *out_types = NULL;
    }
    return promoted;
}

/* --- The checker-side half of the dtype table --------
 *
 * velo/lang/dtype.h owns the enum, the per-dtype row and the conversions, and
 * is a leaf the emitted C includes verbatim. These two are the operations that
 * need the compiler — a string lookup no generated program performs, and a
 * mapping onto velo_lang_type_kind_t, which no generated program knows about —
 * so they sit here and every emitted translation unit is spared both. Neither
 * keeps a second list of dtypes: both read dtype.h's one table, so there is
 * nothing to drift. */

bool
velo_lang_dtype_from_name(const char *name, velo_dtype_t *out)
{
    if (name == NULL) {
        return false;
    }
    return velo_lang_dtype_from_name_n(name, (uint32_t)strlen(name), out);
}

bool
velo_lang_dtype_from_name_n(const char *name, uint32_t len, velo_dtype_t *out)
{
    if (name == NULL) {
        return false;
    }
    for (int i = 0; i < VELO_DTYPE_LIMIT; i++) {
        const char *n = velo_dtype_name((velo_dtype_t)i);
        if (n != NULL && strlen(n) == len && memcmp(n, name, len) == 0) {
            if (out != NULL) {
                *out = (velo_dtype_t)i;
            }
            return true;
        }
    }
    return false;
}

velo_lang_type_kind_t
velo_lang_dtype_compute_kind(velo_dtype_t d)
{
    switch (velo_dtype_class(d)) {
    case VELO_DTYPE_CLASS_FLOAT:
        return VELO_LT_FLOAT;
    case VELO_DTYPE_CLASS_INT:
        return VELO_LT_INT;
    case VELO_DTYPE_CLASS_NONE:
    default:
        return VELO_LT_ANY;
    }
}
