/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_sig_inst.c
 * @brief Checker: generic instantiation records and type-shape comparisons.
 *
 * Type-variable and type-shape predicates, instantiation-key comparison,
 * the monomorphization growth guard, the recorded task / struct instances,
 * value type arguments and shape dims, and the extern constant narrowing
 * check.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>

#include "velo/lang/ast.h"        /* velo_ast_fold_f2i */
#include "velo/lang/dtype.h"      /* the dtype table (T2 checker half) */
#include "velo/lang/extern_ffi.h" /* the row table: constant narrowing */
#include "velo/lang/meta.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_sig_internal.h"

/* Whether @p t (deeply) carries a type variable — an unresolved binding that is
 * not a concrete instantiation (a self-recursive identity, or a nested generic
 * reached with the caller's type parameter, e.g. `inner(xs: List[U])`). Such a
 * call seeds no specialization and is skipped, matching the backends' non-
 * transitive collection. */
bool
type_has_var(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_VAR || type_has_var(t->elem) || type_has_var(t->key)) {
        return true;
    }
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_has_var(t->elems[i])) {
                return true;
            }
        }
    }
    if (t->kind == TY_FUNC && t->sig != NULL) {
        /* A function type carries its vars in its signature. */
        for (int i = 0; i < t->sig->nparams; i++) {
            if (type_has_var(&t->sig->params[i])) {
                return true;
            }
        }
        return type_has_var(&t->sig->ret);
    }
    return false;
}

/* Whether @p t carries an `any` at ANY depth (element, key, tuple position,
 * signature) -- or an UNTYPED container slot, which is what subst makes of an
 * unbound var inside one (`List[T]` -> a List with no element type). A lambda
 * parameter whose expected type holds either has no type source: since
 * `Func` is reserved and a bare `List` is no legal annotation,
 * it can only be a generic's still-unbound type variable, substituted. */
bool
type_has_any(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_ANY || type_has_any(t->elem) || type_has_any(t->key)) {
        return true;
    }
    if ((t->kind == TY_LIST || t->kind == TY_SET || t->kind == TY_CHAN ||
         t->kind == TY_DICT) &&
        t->elem == NULL) {
        return true; /* an untyped element: an unbound var, substituted */
    }
    if (t->kind == TY_DICT && t->key == NULL) {
        return true;
    }
    if (t->kind == TY_STRUCT && t->sdecl != NULL &&
        velo_ast_decl_is_generic(t->sdecl) && t->elem == NULL) {
        return true; /* a generic struct with no argument: an unbound var
                        substituted (`Box[T]` -> the bare `Box` wildcard;
                        second review) */
    }
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_has_any(t->elems[i])) {
                return true;
            }
        }
    }
    if (t->kind == TY_FUNC && t->sig != NULL) {
        for (int i = 0; i < t->sig->nparams; i++) {
            if (type_has_any(&t->sig->params[i])) {
                return true;
            }
        }
        return type_has_any(&t->sig->ret);
    }
    return false;
}

/* Whether @p t holds, at any depth, a FUNCTION type whose signature mentions
 * a type variable (`(T) -> T`, `List[(T) -> int]`). */
static bool
type_func_has_var(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_FUNC) {
        return type_has_var(t);
    }
    if (type_func_has_var(t->elem) || type_func_has_var(t->key)) {
        return true;
    }
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_func_has_var(t->elems[i])) {
                return true;
            }
        }
    }
    return false;
}

/* Whether @p t holds a FUNCTION over a type parameter at any depth, ONE OR
 * MORE generic structs down: `Inner[T]` whose fields carry `(T) -> int` or
 * `List[(T) -> int]`, reached through `i: Inner[T]`, `xs: List[Inner[T]]` and
 * the like. A generic struct type argument that still
 * mentions a var sends the walk into that struct's own field types (each read
 * in the struct's own parameter scope); @p seen / @p nseen cut a recursive
 * struct (`Node[T]: next: Node[T]`) and bound the walk. */
bool
type_holds_func_over_param(tc_t *tc, const type_t *t,
                           const velo_ast_node_t **seen, int *nseen)
{
    if (t == NULL) {
        return false;
    }
    if (type_func_has_var(t)) {
        return true;
    }
    if (t->kind == TY_STRUCT && t->sdecl != NULL &&
        velo_ast_decl_is_generic(t->sdecl) &&
        (type_has_var(t->elem) || type_has_var(t->key))) {
        for (int i = 0; i < *nseen; i++) {
            if (seen[i] == t->sdecl) {
                return false;
            }
        }
        if (*nseen >= 8) {
            return true; /* too deep to prove clean: refuse */
        }
        seen[(*nseen)++] = t->sdecl;
        const velo_ast_node_t *saved = tc->tparam_scope;
        uint16_t saved_mod = tc->cur_mod;
        tc->tparam_scope = t->sdecl->c;
        tc->cur_mod = t->sdecl->mod_id;
        bool hit = false;
        for (size_t i = 0; i < t->sdecl->items.count && !hit; i++) {
            const velo_ast_node_t *f = t->sdecl->items.items[i];
            if (f != NULL && f->kind == VELO_AST_FIELD) {
                type_t ft = tc_field_type(tc, f);
                hit = type_holds_func_over_param(tc, &ft, seen, nseen);
            }
        }
        tc->tparam_scope = saved;
        tc->cur_mod = saved_mod;
        return hit;
    }
    if (type_holds_func_over_param(tc, t->elem, seen, nseen) ||
        type_holds_func_over_param(tc, t->key, seen, nseen)) {
        return true;
    }
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_holds_func_over_param(tc, t->elems[i], seen, nseen)) {
                return true;
            }
        }
    }
    return false;
}

/* Build the tuple of concrete arguments a call bound, in the decl's `[T, …]`
 * order. Shared by the instantiation record and the call-site record, which
 * must agree exactly — they are two views of the same binding.
 *
 * THE ONLY BUILDER since T4b, for both spellings. A TYPE slot reads @p b (an
 * explicit type argument seeded it there before inference ran); a VALUE slot
 * reads @p vals / @p vset, which resolve_value_gargs has already reconciled
 * between the bracket and the argument shapes. Before symbolic dimensions the
 * explicit path copied the caller's tuple verbatim instead, which was a second
 * spelling of the same fact and could only ever have drifted from this one. */
int
inst_tuple(const velo_ast_node_t *decl, const tvar_binding_t *b, int nb,
           const int64_t *vals, const bool *vset, tc_garg_t *tuple)
{
    int nt = 0;
    for (size_t t = 0; t < decl->c->items.count && nt < TC_MAX_PARAMS; t++) {
        const velo_ast_node_t *tv = decl->c->items.items[t];
        tc_garg_t g = {.ty = scalar(TY_ANY), .val = 0, .is_value = false};
        if (tparam_is_value(tv)) {
            /* A VALUE slot, filled from resolve_value_gargs' decision — which
             * is the same slot `f[8, 4, 2](a, b)` fills, so the explicit and
             * the inferred spelling produce one tuple, hence one mangled name,
             * hence ONE CLONE. That identity is the phase's compatibility
             * promise and it is a property of there being one builder. */
            g.ty = scalar(TY_INT);
            g.is_value = true;
            g.val = (vals != NULL && vset != NULL && vset[t]) ? vals[t] : 0;
            tuple[nt++] = g;
            continue;
        }
        for (int k = 0; k < nb; k++) {
            if (b[k].var == tv) {
                g.ty = b[k].bound;
                break;
            }
        }
        tuple[nt++] = g;
    }
    return nt;
}

/* The name to SHOW for a declaration: a monomorphized clone reports what the
 * programmer wrote (`max[int]`), never its mangled symbol (`max__int`). Every
 * diagnostic goes through here, because an internal name in an error message is
 * an error message about the wrong program. */
const char *
decl_name(const velo_ast_node_t *d, uint32_t *len)
{
    if (d != NULL && d->src_name != NULL) {
        *len = d->src_name_len;
        return d->src_name;
    }
    *len = d != NULL ? d->text_len : 0;
    return d != NULL ? d->text : "";
}

/* Type identity FOR MONOMORPHIZATION. Not the shared type_same, in BOTH
 * directions — and never loosen/tighten that one instead: the inference
 * fixpoint it serves must never MISS a change, so it must stay conservative.
 *   - a TY_FUNC compares by its SHAPE, not sig pointer: a spurious
 *     "different" here costs a DUPLICATE CLONE (two bodies, one name, the
 *     same C function emitted twice).
 *   - a TY_STRUCT instance compares its ARGUMENTS too, not just the decl:
 *     type_same is deliberately argument-blind for structs, under which
 *     Box[int] ≡ Box[str] — and a spurious "same" here COLLAPSES two
 *     instantiations onto one clone, regressing a working program (the exact
 *     B1 bug, one level down). Containers recurse for the same reason (a
 *     List[Box[int]] must not equal a List[Box[str]]). */
bool
inst_type_same(const type_t *a, const type_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->kind != b->kind) {
        return false;
    }
    if (a->kind == TY_FUNC) {
        if (a->sig == NULL || b->sig == NULL) {
            return a->sig == b->sig;
        }
        if (a->sig->nparams != b->sig->nparams) {
            return false;
        }
        for (int i = 0; i < a->sig->nparams; i++) {
            if (!inst_type_same(&a->sig->params[i], &b->sig->params[i])) {
                return false;
            }
        }
        return inst_type_same(&a->sig->ret, &b->sig->ret);
    }
    if (a->sdecl != b->sdecl) {
        return false; /* nominal (struct/enum/protocol/sum/var) identity */
    }
    if (a->kind == TY_ARRAY && !tensor_same(a, b)) {
        /* an Array/Tensor is identified by its dtype, rank,
         * extents and device, none of which ride sdecl/elem/key -- the tail
         * below would call every two arrays the same type, so sym_merge
         * let a rebind to another dtype/shape survive an if/loop join. */
        return false;
    }
    if (a->kind == TY_TUPLE) {
        /* Arity + per-position: a uniform tuple's `.elem` is arity-blind and
         * a heterogeneous one's is NULL, so the shared tail below would fold
         * Tuple[int,int] onto Tuple[int,int,int] — a spurious "same", the
         * collapse the header comment warns about. */
        if (a->nelems != b->nelems ||
            (a->elems == NULL) != (b->elems == NULL)) {
            return false;
        }
        for (uint32_t i = 0; a->elems != NULL && i < a->nelems; i++) {
            if (!inst_type_same(a->elems[i], b->elems[i])) {
                return false;
            }
        }
    }
    return inst_type_same(a->elem, b->elem) && inst_type_same(a->key, b->key);
}

/* inst_type_same PLUS the refinements: inst_type_same compares
 * the erased base, which is wrong wherever the refinement is a fact the checker
 * relies on -- a local's type a pending defer was checked against. Same
 * refinement decl (or none) at every node, including a container's element, a
 * tuple's positions and a function signature. */
bool
inst_type_same_refined(const type_t *a, const type_t *b)
{
    if (!inst_type_same(a, b)) {
        return false;
    }
    if (a == NULL || b == NULL) {
        return true;
    }
    if (a->refine != b->refine) {
        return false;
    }
    if (a->kind == TY_FUNC) {
        if (a->sig == NULL || b->sig == NULL) {
            return true; /* both NULL: inst_type_same already agreed */
        }
        for (int i = 0; i < a->sig->nparams; i++) {
            if (!inst_type_same_refined(&a->sig->params[i],
                                        &b->sig->params[i])) {
                return false;
            }
        }
        return inst_type_same_refined(&a->sig->ret, &b->sig->ret);
    }
    if (a->kind == TY_TUPLE && a->elems != NULL && b->elems != NULL) {
        for (uint32_t i = 0; i < a->nelems; i++) {
            if (!inst_type_same_refined(a->elems[i], b->elems[i])) {
                return false;
            }
        }
    }
    return inst_type_same_refined(a->elem, b->elem) &&
           inst_type_same_refined(a->key, b->key);
}

/* THE ONE COMPARATOR for a generic ARGUMENT — the monomorphization identity a
 * clone is keyed on. A type argument is inst_type_same; a VALUE argument is its
 * FOLDED int, which is what makes `f[4 + 4]` and `f[8]` one clone. A value and
 * a type never compare equal (they cannot occupy the same position anyway: the
 * decl's parameter list fixes which is which). Every dedup, every clone lookup
 * and the growth walk read this and nothing else. REFINEMENTS COUNT:
 * a clone is spelled with its argument's refinement, so `ident[int]`
 * and `ident[Pos]` are two bodies. */
static bool
garg_same(const tc_garg_t *a, const tc_garg_t *b)
{
    if (a->is_value != b->is_value) {
        return false;
    }
    return a->is_value ? a->val == b->val
                       : inst_type_same_refined(&a->ty, &b->ty);
}

/* A whole tuple, position by position. */
bool
garg_tuple_same(const tc_garg_t *a, const tc_garg_t *b, int n)
{
    for (int i = 0; i < n; i++) {
        if (!garg_same(&a[i], &b[i])) {
            return false;
        }
    }
    return true;
}

/* A plain type_t tuple as a `tc_garg_t` view. A STRUCT's arguments are types
 * and only types in T1 (DEC-49-T1-SPLIT), so its tables stay `type_t`-valued;
 * this is the ONE adapter that lets the shared walks (the growth chain, the
 * substitution) take one shape. */
void
garg_from_types(const type_t *tuple, int nt, tc_garg_t *out)
{
    for (int i = 0; i < nt; i++) {
        out[i] = (tc_garg_t){.ty = tuple[i], .val = 0, .is_value = false};
    }
}

/* How deeply a type nests: int -> 1, List[int] -> 2, List[List[int]] -> 3. */
static int
type_depth(const type_t *t)
{
    if (t == NULL) {
        return 0;
    }
    int e = type_depth(t->elem);
    int k = type_depth(t->key);
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            int p = type_depth(t->elems[i]);
            e = p > e ? p : e;
        }
    }
    return 1 + (e > k ? e : k);
}

/* Does @p outer contain @p inner as a subterm — equal (inst_type_same) at some
 * node? Recurses containers, struct arguments, AND function signatures: growth
 * can hide anywhere the mangle can reach. */
static bool
type_contains(const type_t *outer, const type_t *inner)
{
    if (outer == NULL) {
        return false;
    }
    if (inst_type_same(outer, inner)) {
        return true;
    }
    if (outer->kind == TY_FUNC && outer->sig != NULL) {
        for (int i = 0; i < outer->sig->nparams; i++) {
            if (type_contains(&outer->sig->params[i], inner)) {
                return true;
            }
        }
        return type_contains(&outer->sig->ret, inner);
    }
    if (outer->kind == TY_TUPLE && outer->elems != NULL) {
        for (uint32_t i = 0; i < outer->nelems; i++) {
            if (type_contains(outer->elems[i], inner)) {
                return true;
            }
        }
    }
    return type_contains(outer->elem, inner) ||
           type_contains(outer->key, inner);
}

/* Did tuple @p now GROW from tuple @p then — every element contains its
 * counterpart, at least one strictly? This is the shape of runaway
 * polymorphic recursion: the same decl reached again with the old type
 * arguments still inside the new ones.
 *
 * A VALUE argument never contains another, so a changed value makes the whole
 * tuple "not grown". That is the right answer, not a gap: `f[N]` calling
 * `f[N - 1]` does not nest a type inside a bigger one, it walks a finite
 * ladder of distinct instantiations — bounded by the COUNT cap, and named
 * there by value_steps below. Scoring it as growth would reject the legitimate
 * bounded unroll after TC_MAX_GROWTH_STEPS (8) rounds. */
static bool
tuple_grows(const tc_garg_t *now, const tc_garg_t *then, int nt)
{
    bool strict = false;
    for (int j = 0; j < nt; j++) {
        if (now[j].is_value || then[j].is_value) {
            if (!garg_same(&now[j], &then[j])) {
                return false;
            }
            continue;
        }
        if (!type_contains(&now[j].ty, &then[j].ty)) {
            return false;
        }
        if (!inst_type_same(&now[j].ty, &then[j].ty)) {
            strict = true;
        }
    }
    return strict;
}

/* One step of the instantiation ANCESTRY walk: the decl @p r's clone came
 * from, and its argument tuple as a `tc_garg_t` view. A STRUCT clone's tuple is
 * plain `type_t` (a struct takes no value argument in T1), so it is adapted
 * into @p buf here rather than by giving the walk two arms per reader. */
static const velo_ast_node_t *
mono_ancestor(const tc_t *tc, tc_mono_ref_t *r, tc_garg_t *buf,
              const tc_garg_t **tuple, int *ntuple)
{
    const velo_ast_node_t *from;
    if (r->is_struct) {
        const tc_struct_mono_t *m = &tc->struct_monos[r->idx];
        from = m->from;
        *ntuple = m->ntuple < 2 ? m->ntuple : 2;
        garg_from_types(m->tuple, *ntuple, buf);
        *tuple = buf;
        *r = m->parent;
    } else {
        const tc_mono_t *m = &tc->monos[r->idx];
        from = m->from;
        *ntuple = m->ntuple;
        *tuple = m->tuple;
        *r = m->parent;
    }
    return from;
}

/* The SHARP polymorphic-recursion discriminator: walking the ancestry of the
 * clone currently being checked, how many ancestors of the SAME decl did this
 * new instantiation strictly GROW from? Runaway recursion adds one every
 * round; an honest program adds none (independent call sites have no
 * ancestry) or a deliberate, `@if`-bounded handful. Parents always point at
 * earlier-created clones, so the walk terminates. */
static int
growth_steps(const tc_t *tc, const velo_ast_node_t *decl,
             const tc_garg_t *tuple, int nt)
{
    int steps = 0;
    tc_mono_ref_t r = tc->cur_mono;
    while (r.idx >= 0) {
        tc_garg_t buf[2];
        const tc_garg_t *atuple;
        int antuple;
        const velo_ast_node_t *from =
            mono_ancestor(tc, &r, buf, &atuple, &antuple);
        if (from == decl && antuple == nt && tuple_grows(tuple, atuple, nt)) {
            steps++;
        }
    }
    return steps;
}

/* THE CONST-GENERIC TWIN of growth_steps, and it exists for the DIAGNOSTIC, not
 * for the ceiling: how many ancestors of the SAME decl this instantiation
 * differs from in a VALUE argument.
 *
 * `f[N: int]` calling `f[N - 1]` mints one distinct instantiation per round and
 * terminates only if the author wrote a base case. The TYPE never grows, so
 * growth_steps scores 0 and the runaway is caught by the distinct-instantiation
 * COUNT cap (TC_MAX_TASK_INSTS) — which is the right ceiling, because a bounded
 * unroll is a legitimate use of exactly this shape and must be allowed up to
 * it. What the count cap cannot do is SAY what happened: "instantiated at more
 * than 64 distinct types" is a lie about a program that named one type and 65
 * values. A non-zero score here is what picks the const-generic message. */
static int
value_steps(const tc_t *tc, const velo_ast_node_t *decl, const tc_garg_t *tuple,
            int nt)
{
    int steps = 0;
    tc_mono_ref_t r = tc->cur_mono;
    while (r.idx >= 0) {
        tc_garg_t buf[2];
        const tc_garg_t *atuple;
        int antuple;
        const velo_ast_node_t *from =
            mono_ancestor(tc, &r, buf, &atuple, &antuple);
        if (from != decl || antuple != nt) {
            continue;
        }
        for (int j = 0; j < nt; j++) {
            if (tuple[j].is_value && !garg_same(&tuple[j], &atuple[j])) {
                steps++;
                break;
            }
        }
    }
    return steps;
}

/* Is any argument in @p tuple still var-bearing (a type carrying a TY_VAR)? A
 * VALUE argument is a folded int and never is. */
static bool
garg_tuple_has_var(const tc_garg_t *tuple, int nt)
{
    for (int i = 0; i < nt; i++) {
        if (!tuple[i].is_value && type_has_var(&tuple[i].ty)) {
            return true;
        }
    }
    return false;
}

/* Record the CALL, so monomorphization can retarget it at the clone it binds.
 * A var-bearing tuple (the self-recursive identity) is skipped: it names no
 * concrete specialization, and inside a clone the call is already concrete. */
void
record_call_site(tc_t *tc, velo_ast_node_t *call, const velo_ast_node_t *decl,
                 const tc_garg_t *tuple, int nt)
{
    if (garg_tuple_has_var(tuple, nt)) {
        return;
    }
    if (tc->ncall_sites == tc->call_sites_cap) {
        int newcap = tc->call_sites_cap == 0 ? 16 : tc->call_sites_cap * 2;
        tc_call_site_t *grown =
            realloc(tc->call_sites, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            /* A call that is not recorded is a call that is never RETARGETED —
             * it would keep naming a generic that is about to leave the
             * program. Fail the check rather than mis-compile quietly (the
             * struct-use recorder makes the same call). */
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            return;
        }
        tc->call_sites = grown;
        tc->call_sites_cap = newcap;
    }
    assert(tc->ncall_sites >= 0 && tc->ncall_sites < tc->call_sites_cap);
    tc_call_site_t *e = &tc->call_sites[tc->ncall_sites++];
    e->call = call;
    e->decl = decl;
    e->ntuple = nt;
    for (int i = 0; i < nt; i++) {
        e->tuple[i] = tuple[i];
    }
}

/* Record a concrete instantiation of generic task @p decl at the argument
 * @p tuple a call bound (inferred types, explicit values, or both). The tuple
 * is laid out in the decl's `[T, …]` order and deduped by STRUCTURAL identity
 * (garg_same), so tc->ntask_insts entries for a decl count its DISTINCT
 * specializations exactly as the backends would. A self-recursive identity
 * binding (a tuple still carrying a var, all that reaches here — a non-identity
 * var-bearing call is already rejected at the call site) seeds no
 * specialization and is skipped. */
void
record_task_inst(tc_t *tc, const velo_ast_node_t *decl, const tc_garg_t *tuple,
                 int nt, const velo_ast_node_t *site)
{
    if (garg_tuple_has_var(tuple, nt)) {
        return; /* not a concrete instantiation */
    }
    for (int k = 0; k < tc->ntask_insts; k++) {
        if (tc->task_insts[k].decl != decl || tc->task_insts[k].ntuple != nt) {
            continue;
        }
        /* STRUCTURAL identity — see clone_for. An instantiation is now a BODY
         * (its annotations are substituted in), not a backend variant, so
         * List[int] and List[str] are two of them however the C lowers. */
        if (garg_tuple_same(tc->task_insts[k].tuple, tuple, nt)) {
            return; /* already recorded (same instantiation) */
        }
    }
    /* POLYMORPHIC RECURSION — `f(x)` calling `f([x])` — re-instantiates the
     * SAME decl at a type still containing the old one, every round, forever.
     * The sharp tell is the GROWTH CHAIN along this instantiation's ancestry
     * (growth_steps): an honest program has none, or an `@if`-bounded
     * handful. Caught here, as the instantiation is recorded — by the time
     * the clones exist the types nest dozens deep, and whatever breaks first
     * breaks incomprehensibly. */
    if (growth_steps(tc, decl, tuple, nt) >= TC_MAX_GROWTH_STEPS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "generic task '%.*s' keeps re-instantiating itself at a "
                "strictly BIGGER type (%d growth steps) — f(x) calling "
                "f([x]) never stops instantiating",
                (int)decl->text_len, decl->text, TC_MAX_GROWTH_STEPS);
        return;
    }
    /* The blunt DEPTH backstop, kept as defense in depth (growth the chain
     * walk cannot see — a dedup that lost a parent — still terminates). */
    for (int j = 0; j < nt; j++) {
        if (tuple[j].is_value) {
            continue; /* an int has no nesting to blow */
        }
        if (type_depth(&tuple[j].ty) > TC_MAX_INST_DEPTH) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, decl,
                "generic task '%.*s' is instantiated at a type nested more "
                "than %d deep; a generic that calls itself at a BIGGER type "
                "— f(x) calling f([x]) — never stops instantiating",
                (int)decl->text_len, decl->text, TC_MAX_INST_DEPTH);
            return;
        }
    }

    int n = 0;
    for (int k = 0; k < tc->ntask_insts; k++) {
        if (tc->task_insts[k].decl == decl) {
            n++;
        }
    }
    if (n >= TC_MAX_TASK_INSTS) {
        /* THE CONST-GENERIC RECURSION MESSAGE. The ceiling is the same count
         * either way (see value_steps); what changes is whether this program
         * ran out of TYPES or of VALUES, and saying "types" about `f[N - 1]`
         * sends the reader hunting for a generic that does not exist. */
        if (value_steps(tc, decl, tuple, nt) > 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                    "const-generic recursion in '%.*s' never stops: over %d "
                    "instantiations — 'f[N]' calling 'f[N - 1]' needs a base "
                    "case (an '@if' on the value)",
                    (int)decl->text_len, decl->text, TC_MAX_TASK_INSTS);
            return;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "generic task '%.*s' is instantiated at more than %d distinct "
                "types",
                (int)decl->text_len, decl->text, TC_MAX_TASK_INSTS);
        return;
    }
    if (tc->ntask_insts == tc->task_insts_cap) {
        int newcap = tc->task_insts_cap == 0 ? 16 : tc->task_insts_cap * 2;
        tc_task_inst_t *grown =
            realloc(tc->task_insts, (size_t)newcap * sizeof *grown);
        if (grown == NULL) {
            tc->task_insts_oom =
                true; /* post-pass will skip (no false reject) */
            return;
        }
        tc->task_insts = grown;
        tc->task_insts_cap = newcap;
    }
    /* Ascends from 0 and is never decremented — so it cannot index before the
     * buffer. Stated, not left to be reconstructed. */
    assert(tc->ntask_insts >= 0 && tc->ntask_insts < tc->task_insts_cap);
    tc_task_inst_t *e = &tc->task_insts[tc->ntask_insts++];
    e->decl = decl;
    e->ntuple = nt;
    e->parent = tc->cur_mono;
    e->site = (tc_site_t){.line = node_fail_line(site),
                          .col = node_fail_col(site),
                          .mod = node_fail_mod(tc, site)};
    for (int j = 0; j < nt; j++) {
        e->tuple[j] = tuple[j];
    }
}

/* desc_type_same (typecheck_decl.c, with the repoint pass): the instantiation
 * identity at the resolution a recorded type descriptor carries, function
 * signatures and refinements included. */

/* Record a concrete instantiation of generic struct @p sdecl. The struct-side
 * record_task_inst:
 * deduped structurally, depth-capped against polymorphic recursion through a
 * struct (a method returning `Box[List[T]]`), count-capped as a backstop.
 * Records ANY generic struct — methodful (front-end cloned) and methodless
 * (backend-monomorphized; only the count cap applies to it, see the guards
 * below). Called only in the real pass (!quiet) with a var-free tuple.
 * @p site is the constructor call or annotation that recorded it: its
 * position is where a failure inside the clone is reported. */
static void
record_struct_inst(tc_t *tc, const velo_ast_node_t *sdecl, const type_t *tuple,
                   int nt, const velo_ast_node_t *site)
{
    for (int k = tc_struct_inst_first(tc, sdecl); k >= 0;
         k = tc->struct_insts[k].next_of_decl) {
        if (tc->struct_insts[k].ntuple != nt) {
            continue;
        }
        bool same = true;
        for (int j = 0; j < nt && same; j++) {
            same = inst_type_same_refined(&tc->struct_insts[k].tuple[j],
                                          &tuple[j]);
        }
        if (same) {
            return; /* already recorded (same instantiation) */
        }
        /* Two DISTINCT instantiations that a recorded type descriptor cannot
         * tell apart. This is a CLONE-REPOINTING constraint: the rtype-repoint
         * pass could not pick the right clone for such a value, so refuse the
         * pair here, where the error can say what to do about it. Since the
         * descriptor keeps a function signature and desc_type_same
         * compares it, two function types that differ are NOT
         * such a pair; this stays the backstop for any descriptor collapse.
         * A METHODLESS generic has no clone and is never repointed. */
        bool desc_same = true;
        for (int j = 0; j < nt && desc_same; j++) {
            desc_same =
                desc_type_same(&tc->struct_insts[k].tuple[j], &tuple[j]);
        }
        if (desc_same && struct_is_monomorphized(sdecl)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                    "generic struct '%.*s' is instantiated at two types that "
                    "differ only in a function type's signature; its recorded "
                    "types cannot tell these instantiations apart — wrap the "
                    "function in a struct",
                    (int)sdecl->text_len, sdecl->text);
            return;
        }
    }
    tc_garg_t gargs[2];
    garg_from_types(tuple, nt < 2 ? nt : 2, gargs);
    if (growth_steps(tc, sdecl, gargs, nt) >= TC_MAX_GROWTH_STEPS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "generic struct '%.*s' keeps being re-instantiated at a "
                "strictly BIGGER type (%d growth steps) — a method making a "
                "Box[[T]] from a Box[T] never stops instantiating",
                (int)sdecl->text_len, sdecl->text, TC_MAX_GROWTH_STEPS);
        return;
    }
    /* The blunt DEPTH backstop, kept as defense in depth. METHODLESS
     * generics are exempt: the backstop guards against polymorphic recursion
     * through a struct's METHODS, which a methodless decl cannot have (its
     * growth_steps is provably 0 — it is never a clone's `from`), and a
     * deeply-nested honest instantiation of one was legal before it was
     * recorded here at all. */
    for (int j = 0; j < nt && struct_is_monomorphized(sdecl); j++) {
        if (type_depth(&tuple[j]) > TC_MAX_INST_DEPTH) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                    "generic struct '%.*s' is instantiated at a type nested "
                    "more than %d deep; a generic whose method uses it at a "
                    "BIGGER type — Box[T] making a Box[[T]] — never stops "
                    "instantiating",
                    (int)sdecl->text_len, sdecl->text, TC_MAX_INST_DEPTH);
            return;
        }
    }
    int n = 0;
    for (int k = tc_struct_inst_first(tc, sdecl); k >= 0;
         k = tc->struct_insts[k].next_of_decl) {
        n++;
    }
    if (n >= TC_MAX_TASK_INSTS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "generic struct '%.*s' is instantiated at more than %d "
                "distinct types",
                (int)sdecl->text_len, sdecl->text, TC_MAX_TASK_INSTS);
        return;
    }
    if (tc->nstruct_insts == tc->struct_insts_cap) {
        int newcap = tc->struct_insts_cap == 0 ? 16 : tc->struct_insts_cap * 2;
        tc_struct_inst_t *grown =
            realloc(tc->struct_insts, (size_t)newcap * sizeof *grown);
        if (grown == NULL) {
            tc->struct_insts_oom = true; /* post-pass skips (no false reject) */
            return;
        }
        tc->struct_insts = grown;
        tc->struct_insts_cap = newcap;
    }
    assert(tc->nstruct_insts >= 0 && tc->nstruct_insts < tc->struct_insts_cap);
    int row = tc->nstruct_insts;
    int last = tc_struct_inst_first(tc, sdecl) >= 0
                   ? tc_ptrmap_get(&tc->struct_inst_last, sdecl)
                   : -1;
    if ((last < 0 && !tc_ptrmap_put(&tc->struct_inst_first, sdecl, row)) ||
        !tc_ptrmap_put(&tc->struct_inst_last, sdecl, row)) {
        tc->struct_insts_oom = true; /* post-pass skips (no false reject) */
        return;
    }
    if (last >= 0) {
        tc->struct_insts[last].next_of_decl = row;
    }
    tc_struct_inst_t *e = &tc->struct_insts[tc->nstruct_insts++];
    e->next_of_decl = -1;
    e->decl = sdecl;
    e->ntuple = nt;
    e->parent = tc->cur_mono;
    e->site = (tc_site_t){.line = node_fail_line(site),
                          .col = node_fail_col(site),
                          .mod = node_fail_mod(tc, site)};
    for (int j = 0; j < nt; j++) {
        e->tuple[j] = tuple[j];
    }
}

/* Record a USE of a monomorphized struct so the post-fixpoint rewrite can
 * point it at the clone it binds. A use that could not be recorded would be a
 * use that is never rewritten — a constructor or annotation left naming a decl
 * that is about to leave the program — so an OOM here FAILS the check rather
 * than mis-compiling quietly. */
static void
record_struct_use(tc_t *tc, const velo_ast_node_t *node,
                  const velo_ast_node_t *sdecl, const type_t *tuple, int nt,
                  bool ctor, bool pattern)
{
    if (tc->nstruct_uses == tc->struct_uses_cap) {
        int newcap = tc->struct_uses_cap == 0 ? 16 : tc->struct_uses_cap * 2;
        tc_struct_use_t *grown =
            realloc(tc->struct_uses, (size_t)newcap * sizeof *grown);
        if (grown == NULL) {
            tc->struct_uses_oom = true;
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return;
        }
        tc->struct_uses = grown;
        tc->struct_uses_cap = newcap;
    }
    assert(tc->nstruct_uses >= 0 && tc->nstruct_uses < tc->struct_uses_cap);
    tc_struct_use_t *e = &tc->struct_uses[tc->nstruct_uses++];
    e->node = (velo_ast_node_t *)node;
    e->decl = sdecl;
    e->ntuple = nt;
    e->ctor = ctor;
    e->pattern = pattern;
    for (int j = 0; j < nt; j++) {
        e->tuple[j] = tuple[j];
    }
}

int
tc_struct_inst_first(const tc_t *tc, const velo_ast_node_t *decl)
{
    int k = tc_ptrmap_get(&tc->struct_inst_first, decl);
    /* A row a failed append named but never stored is not a row. */
    return k >= 0 && k < tc->nstruct_insts && tc->struct_insts[k].decl == decl
               ? k
               : -1;
}

/* The recorded instantiation of @p sdecl at @p tuple, or NULL. */
static tc_struct_inst_t *
struct_inst_find(tc_t *tc, const velo_ast_node_t *sdecl, const type_t *tuple,
                 int nt)
{
    for (int k = tc_struct_inst_first(tc, sdecl); k >= 0;
         k = tc->struct_insts[k].next_of_decl) {
        tc_struct_inst_t *in = &tc->struct_insts[k];
        bool same = in->ntuple == nt;
        for (int j = 0; j < nt && same; j++) {
            same = inst_type_same_refined(&in->tuple[j], &tuple[j]);
        }
        if (same) {
            return in;
        }
    }
    return NULL;
}

/* Record an instantiation + use of struct @p sdecl at the type arguments in
 * @p tuple, from a constructor call (@p ctor) or a type annotation. The single
 * gate both choke points share: only in the real pass (the quiet pre-pass sees
 * mid-fixpoint types), only var-free tuples (a var-bearing use sits in a
 * generic body that is itself cloned — its clone records the concrete use).
 * The INSTANTIATION is recorded for EVERY generic struct — a METHODLESS one is
 * not front-end cloned (the backends monomorphize it themselves), but its
 * distinct-instantiation count must still hit record_struct_inst's cap
 * (TC_MAX_TASK_INSTS, which the backends' specialization tables are sized to):
 * before this, a methodless generic at more instantiations than the backends'
 * cap type-checked and then failed to emit natively. The USE record feeds the
 * front-end retarget machinery, so it stays monomorphized-only. */
void
record_struct_binding(tc_t *tc, const velo_ast_node_t *node,
                      const velo_ast_node_t *sdecl, const type_t *tuple, int nt,
                      bool ctor)
{
    if (tc->quiet || sdecl->kind != VELO_AST_STRUCT_DECL ||
        !velo_ast_decl_is_generic(sdecl)) {
        return;
    }
    for (int j = 0; j < nt; j++) {
        if (type_has_var(&tuple[j])) {
            return;
        }
    }
    if (tc_refuse_struct_optional_binding(tc, node, sdecl, tuple, nt)) {
        return;
    }
    /* Each distinct instance's channels are walked once per check, so a
     * use costs a lookup, not a walk. */
    tc_struct_inst_t *seen = struct_inst_find(tc, sdecl, tuple, nt);
    bool walked = false;
    if ((seen == NULL || !seen->chan_checked) &&
        tc_refuse_struct_chan_binding(tc, node, sdecl, tuple, nt, &walked)) {
        return;
    }
    record_struct_inst(tc, sdecl, tuple, nt, node);
    seen = walked ? struct_inst_find(tc, sdecl, tuple, nt) : NULL;
    if (seen != NULL) {
        seen->chan_checked = true;
    }
    if (struct_is_monomorphized(sdecl)) {
        record_struct_use(tc, node, sdecl, tuple, nt, ctor, false);
    }
}

/* Resolve a struct PATTERN naming generic @p sdecl against @p subject
 * and return the decl the pattern matches.
 *
 * - The subject is a monomorphized CLONE of @p sdecl (a generic task's
 *   clone over an `MBox[T]` parameter, or `match self:` in `MBox[int]`'s
 *   method on a backend re-check): the pattern matches that clone, concrete
 *   fields and all.
 * - The subject is an INSTANCE of @p sdecl (`b: MBox[int]` before the
 *   rewrite): @p sdecl, whose fields the caller substitutes with the
 *   subject's arguments.
 *
 * Either way, a monomorphized generic's pattern is recorded as a USE the
 * post-fixpoint rewrite renames to the clone it binds -- the generic's name
 * leaves the program, so a pattern still naming it would fail the
 * backends' re-check ("unknown struct"). Same gate as record_struct_binding:
 * the real pass only, var-free arguments only (a generic body's pattern is
 * recorded by its clone's check). Anything else returns @p sdecl. */
const velo_ast_node_t *
resolve_struct_pattern(tc_t *tc, const velo_ast_node_t *pat,
                       const velo_ast_node_t *sdecl, const type_t *subject)
{
    if (subject->kind != TY_STRUCT || subject->sdecl == NULL ||
        !struct_is_monomorphized(sdecl)) {
        return sdecl;
    }
    const type_t *tuple = NULL;
    int nt = 0;
    const velo_ast_node_t *match = sdecl;
    type_t inst[2];
    if (subject->sdecl == sdecl) {
        if (subject->elem == NULL ||
            (sdecl->c->items.count == 2 && subject->key == NULL)) {
            return sdecl;
        }
        inst[nt++] = *subject->elem;
        if (sdecl->c->items.count == 2) {
            inst[nt++] = *subject->key;
        }
        tuple = inst;
    } else {
        for (int i = 0; i < tc->nstruct_monos; i++) {
            const tc_struct_mono_t *m = &tc->struct_monos[i];
            if (m->from == sdecl && m->clone == subject->sdecl) {
                tuple = m->tuple;
                nt = m->ntuple;
                match = m->clone;
                break;
            }
        }
        if (tuple == NULL) {
            return sdecl;
        }
    }
    if (tc->quiet) {
        return match;
    }
    for (int j = 0; j < nt; j++) {
        if (type_has_var(&tuple[j])) {
            return match;
        }
    }
    record_struct_use(tc, pat, sdecl, tuple, nt, false, true);
    return match;
}

/* Check a resolved user-task call: bind args to the sig, infer generics,
 * record the instantiation, return the (substituted) result type. Shared by
 * a flat call (`f(x)`, sig from sig_lookup) and a dotted module call
 * (`m.f(x)`, sig from module_member_sig). @p callee names the function for
 * diagnostics — its `text` is the bare fn name in both forms (an ATTR's text
 * is the member name), so the messages read correctly either way.
 *
 * @p explicit_args is the generic-argument list the CALL SITE spelled
 * (`f[int, 8](x)`), in the decl's `[…]` order and already
 * resolved/folded by check_generic_inst_call — NULL for every ordinary call,
 * where the type arguments are inferred here instead. When it is given it is
 * the WHOLE tuple: its type arguments pre-seed the inference bindings (unify's
 * first-binding-wins keeps them), and it is what the instantiation is recorded
 * at. */
/* tc_dimocc_t and TC_MAX_DIM_OCC are defined earlier (tc_t's
 * dimocc-scratch pool needs the type by value, and tc_t is defined well
 * before this point) — right after tvar_binding_t. */

/* Note the dimension variables @p pat's shape spells, against the extents the
 * argument type @p arg actually has. NOT recursive and does not need to be:
 * `array_fence` refuses an array inside any container, so a shaped type is
 * always a whole parameter type. Records a DYNAMIC extent too (as the negative
 * it is) — the resolver reports that as its own thing rather than as "nothing
 * inferred it".
 *
 * IT RECORDS; IT DOES NOT DECIDE. The one comparison here picks WHICH two
 * occurrences of a variable are worth keeping (the first, and the first that
 * differs from it) — never what they mean. Whether a difference is an error,
 * how it reads, and how a bracket reconciles with it are resolve_value_gargs'
 * business, and keeping them there is what lets one message name both sides. */
void
record_dim_occurrences(type_t pat, type_t arg, int param,
                       const velo_ast_node_t *at, tc_dimocc_t *occ, int *nocc)
{
    if (pat.kind != TY_ARRAY || arg.kind != TY_ARRAY || pat.ndim != arg.ndim) {
        return;
    }
    for (uint8_t i = 0; i < pat.ndim && *nocc < TC_MAX_DIM_OCC; i++) {
        if (!VELO_LT_DIM_IS_VAR(pat.dims[i])) {
            continue;
        }
        int var = VELO_LT_DIM_VAR_INDEX(pat.dims[i]);
        int kept = 0;
        bool agrees = false;
        for (int k = 0; k < *nocc; k++) {
            if (occ[k].var != var) {
                continue;
            }
            kept++;
            agrees = agrees || occ[k].val == arg.dims[i];
        }
        if (kept >= 2 || (kept == 1 && agrees)) {
            continue; /* nothing a later message would say differently */
        }
        occ[(*nocc)++] = (tc_dimocc_t){
            .var = var,
            .val = arg.dims[i],
            .param = param,
            .axis = i,
            .at = at,
        };
    }
}

/* Substitute the resolved dimension values into @p t, and CLEAR its `dimvars`
 * carrier — so a substituted type cannot go on claiming to be symbolic, and
 * `type_has_dim_var` is the whole test of whether one still is. Identity for
 * every type that has no symbolic extent. */
type_t
subst_dims(type_t t, const int64_t *vals, const bool *vset)
{
    if (!type_has_dim_var(&t)) {
        return t;
    }
    for (uint8_t i = 0; i < t.ndim && i < VELO_TENSOR_MAX_RANK; i++) {
        if (!VELO_LT_DIM_IS_VAR(t.dims[i])) {
            continue;
        }
        int v = VELO_LT_DIM_VAR_INDEX(t.dims[i]);
        if (v >= 0 && v < TC_MAX_PARAMS && vset[v]) {
            t.dims[i] = vals[v];
        }
    }
    if (!type_has_dim_var(&t)) {
        t.dimvars = NULL;
    }
    return t;
}

/* THE ONE PLACE A CONST-GENERIC VALUE ARGUMENT IS DECIDED.
 *
 * Explicit, inferred, or in conflict — all three answers come out of this
 * function, and that is deliberate rather than tidy. Two sites deciding a
 * binding is the resolve-vs-bind class this project has been bitten by twice:
 * the inference would agree with the bracket everywhere the test suite looked
 * and disagree somewhere it did not, and the clone the CALL is retargeted to
 * would stop being the clone the RETURN type was computed from. So the explicit
 * list is not a short-circuit here — it is one more source of the same fact,
 * checked against the others.
 *
 * THE RULE, stated once:
 *
 *   - A value parameter is INFERRED from the extents of the arguments whose
 *     declared shapes name it. Every occurrence must agree; a disagreement is
 *     the shape error the phase exists for, and it names the variable, both
 *     extents and both arguments.
 *   - The bracket stays legal and stays ALL-OR-NOTHING (T1's rule): a partial
 *     list is refused by check_generic_inst_call before this is reached. Where
 *     both are available they must AGREE; a conflict names both values.
 *   - A value parameter no argument shape mentions must come from the bracket.
 *     Without one, the call is refused with a message naming the parameter and
 *     the explicit form.
 *
 * @param occ   the occurrences the argument loop recorded.
 * @param vals  out: the value per `[…]` position.
 * @param vset  out: which positions were decided.
 * @return false having reported (the caller stops recording an instantiation).
 */
bool
resolve_value_gargs(tc_t *tc, const velo_ast_node_t *node, const tc_sig_t *sig,
                    const tc_garg_t *explicit_args, int nexplicit,
                    const tc_dimocc_t *occ, int nocc, int64_t *vals, bool *vset)
{
    const velo_ast_node_t *params = sig->decl->c;
    uint32_t cn_len = 0;
    const char *cname = decl_name(sig->decl, &cn_len);
    int nvars = (int)params->items.count;
    if (nvars > TC_MAX_PARAMS) {
        nvars = TC_MAX_PARAMS;
    }
    /* The occurrence that FIRST bound each variable, so a disagreement can name
     * the argument it disagrees with rather than merely the value. */
    const tc_dimocc_t *first[TC_MAX_PARAMS] = {NULL};
    for (int i = 0; i < nvars; i++) {
        vals[i] = 0;
        vset[i] = false;
    }
    for (int i = 0; i < nocc; i++) {
        int v = occ[i].var;
        if (v < 0 || v >= nvars) {
            continue; /* an extent no `[…]` position backs: unreachable */
        }
        const velo_ast_node_t *p = params->items.items[v];
        if (occ[i].val == VELO_LT_ARRAY_DYNAMIC) {
            /* A DYNAMIC argument (`Array[F32]`) carries no extent to infer
             * from. Its own message: suggesting the bracket here would be
             * wrong, because a fixed parameter does not accept a dynamic
             * argument under any spelling.
             *
             * THE SENTINEL, not `< 0`: a negative extent could also be the
             * symbolic encoding, and "only known at run time" would be a false
             * sentence about it. An ARGUMENT's shape is never symbolic (the
             * caller's types are concrete), so this arm is exact. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, occ[i].at,
                    "'%.*s' cannot infer dimension '%.*s' from argument "
                    "'%.*s': its length is only known at run time",
                    (int)cn_len, cname, (int)p->text_len, p->text,
                    (int)sig->decl->items.items[occ[i].param]->text_len,
                    sig->decl->items.items[occ[i].param]->text);
            return false;
        }
        if (!vset[v]) {
            vals[v] = occ[i].val;
            vset[v] = true;
            first[v] = &occ[i];
            continue;
        }
        if (vals[v] == occ[i].val) {
            continue;
        }
        /* THE HEADLINE. Two arguments spell one dimension variable and bring
         * two different extents — the shape agreement the whole epic exists to
         * make a compile error. Reported at the SECOND argument, which is the
         * one the reader is looking at, and naming both shapes (tn renders a
         * symbolic extent by its variable's name) so the message says which
         * `K` is meant. */
        const velo_ast_node_t *ap = sig->decl->items.items[occ[i].param];
        const velo_ast_node_t *bp = sig->decl->items.items[first[v]->param];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, occ[i].at,
                "dimension '%.*s' of '%.*s' is %lld in argument '%.*s' (%s) "
                "but %lld in argument '%.*s' (%s) — one dimension variable "
                "names one extent",
                (int)p->text_len, p->text, (int)cn_len, cname,
                (long long)vals[v], (int)bp->text_len, bp->text,
                tn(sig->params[first[v]->param]), (long long)occ[i].val,
                (int)ap->text_len, ap->text, tn(sig->params[occ[i].param]));
        return false;
    }
    for (int k = 0; k < nvars; k++) {
        const velo_ast_node_t *p = params->items.items[k];
        if (!tparam_is_value(p)) {
            continue;
        }
        bool have_explicit =
            explicit_args != NULL && k < nexplicit && explicit_args[k].is_value;
        if (have_explicit && vset[k] && vals[k] != explicit_args[k].val) {
            /* The bracket and the shapes both answered, and differently. Which
             * one is "right" is not the compiler's call — saying so is. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' is instantiated at '%.*s' = %lld, but the argument "
                    "shapes say %lld; drop the '[…]' to take the shapes, or "
                    "pass arguments whose shapes match it",
                    (int)cn_len, cname, (int)p->text_len, p->text,
                    (long long)explicit_args[k].val, (long long)vals[k]);
            return false;
        }
        if (have_explicit) {
            vals[k] = explicit_args[k].val;
            vset[k] = true;
            continue;
        }
        if (!vset[k]) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' declares the const-generic value parameter '%.*s', "
                    "and no argument's shape names it — spell the whole "
                    "generic argument list at the call ('%.*s[…](…)')",
                    (int)cn_len, cname, (int)p->text_len, p->text, (int)cn_len,
                    cname);
            return false;
        }
    }
    return true;
}

/* a CONSTANT argument to a fixed-width
 * `@extern` integer parameter that the C type does not hold (`echo_i8(300)`)
 * is a WARNING, not an error -- the non-constant `x = 300; echo_i8(x)` wraps
 * on both backends and is accepted, and an error for the constant alone
 * would make the two disagree in acceptance. Both backends wrap it the same
 * way (the VM's narrowing pack, native's explicit row cast); the warning
 * names the value the callee will see. "Constant" is velo_ast_fold_int's:
 * an INT literal under `+ - * // % & | ^` and unary `-` / `~`, plus the
 * bool forms and constant conditionals of ast.h (`1 << 7`
 * is not folded and does not warn; `0xFF | 0x100` does). @p param is the
 * `@extern` parameter, @p value the expression bound to it. Two callers: each
 * call site (check_extern_const_narrowing) and, for a DEFAULT, the declaration
 * (check_extern_task), so a default warns once, not once per call. */
void
tc_extern_const_narrowing(tc_t *tc, const velo_ast_node_t *param,
                          const velo_ast_node_t *value)
{
    int64_t v = 0;
    if (tc->failed || param->a == NULL || value == NULL ||
        velo_ast_fold_int(value, NULL, &v) != VELO_AST_FOLD_OK) {
        return;
    }
    int ct = velo_lang_extern_ann_ctype(param->a, true);
    char seen[32];
    if (ct == VELO_EXTERN_NOT_SCALAR ||
        !velo_lang_extern_int_wraps((velo_extern_ctype_t)ct, v, seen,
                                    sizeof seen)) {
        return;
    }
    tc_warning(tc, VELO_ERROR_LANG_TYPE, value,
               "the constant %lld does not fit '@extern' parameter "
               "'%.*s: %.*s'; it wraps to %s",
               (long long)v, (int)param->text_len, param->text,
               (int)param->a->text_len, param->a->text, seen);
}

/* @ref tc_extern_const_narrowing at one call site: every bound argument
 * except a DEFAULT (the declaration warns for that one). A `@native` row is
 * not `@extern` (no meta) and takes velo ints, so it never narrows. */
void
check_extern_const_narrowing(tc_t *tc, const velo_ast_node_t *decl,
                             const velo_bind_result_t *res)
{
    velo_lang_meta_extern_t ext;
    if (tc->failed || decl->b != NULL ||
        velo_lang_meta_extern(decl, &ext, NULL) != VELO_SUCCESS) {
        return;
    }
    for (int i = 0; i < res->nfixed && (size_t)i < decl->items.count; i++) {
        const velo_ast_node_t *param = decl->items.items[i];
        if (res->fixed[i] != NULL && res->fixed[i] != param->b) {
            tc_extern_const_narrowing(tc, param, res->fixed[i]);
        }
    }
}
