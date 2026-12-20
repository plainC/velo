/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_sig_call.c
 * @brief Checker: binding a call to a task signature.
 *
 * check_task_sig_call and its argument binding, the builtin str / char
 * method and dunder rewrites, refinement `.of` calls and explicit
 * generic-instantiation calls (`f[T](x)`).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"        /* velo_ast_fold_f2i */
#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h" /* macro_charge_default_check */
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/typecheck_sig_internal.h"

/* @p t with the bindings @p b substituted, a type parameter of @p sig that
 * none binds yet kept as itself (`T ! Bad`, not `any ! Bad`): for a
 * diagnostic, where plain subst's wildcard would name a type nobody wrote.
 * The table comes from tc's binding pool (TC_SCRATCH_INIT_DEPTH). */
static type_t
subst_naming_unbound(tc_t *tc, const tc_sig_t *sig, type_t t,
                     const tvar_binding_t *b, int nb)
{
    tvar_binding_t *all = tc_bindings_push(tc);
    if (all == NULL) {
        return subst(tc, t, b, nb);
    }
    int n = 0;
    for (int i = 0; i < nb && n < TC_MAX_PARAMS; i++) {
        all[n++] = b[i];
    }
    const velo_ast_node_t *tps = sig->decl != NULL ? sig->decl->c : NULL;
    for (size_t k = 0; tps != NULL && k < tps->items.count && n < TC_MAX_PARAMS;
         k++) {
        const velo_ast_node_t *v = tps->items.items[k];
        bool bound = tparam_is_value(v);
        for (int i = 0; i < nb && !bound; i++) {
            bound = b[i].var == v;
        }
        if (!bound) {
            all[n].var = v;
            all[n].bound = tvar_of(v);
            n++;
        }
    }
    type_t r = subst(tc, t, all, n);
    tc_bindings_pop(tc);
    return r;
}

/* One argument's bind+check+unify step from check_task_sig_call's fixed-
 * parameter loop (split out so the loop's per-iteration
 * locals -- pt/arg/saved_arg_mod/cn_len/cname -- do not inflate the
 * caller's own frame). `res` is the bind result the loop is iterating,
 * `i` the fixed-parameter index. `b`/`nb` are the type-variable bindings
 * (nb updated by `unify`); `occ`/`nocc` the dimension occurrences
 * (updated when `has_value_tparams`). A no-op for an `@extern` OUT slot
 * (res->fixed[i] == NULL) or a macro-syntax default argument -- exactly
 * the two `continue` cases the original loop body had. */
static void
check_task_sig_call_bind_arg(tc_t *tc, const velo_ast_node_t *node,
                             const velo_ast_node_t *callee, const tc_sig_t *sig,
                             const velo_bind_result_t *res, int i,
                             tvar_binding_t *b, int *nb, bool has_value_tparams,
                             tc_dimocc_t *occ, int *nocc)
{
    /* Substitute the type vars bound by EARLIER args, so a repeated generic
     * var is checked against its established binding rather than the raw
     * wildcard: `f[T](a: T, b: T)` must reject `f(node, 7)` (T=Node from a,
     * so b:int is a mismatch) instead of accepting the int as a Node — an
     * unsoundness the interpreters (which don't monomorphize) run into. A
     * non-generic param substitutes to itself; an as-yet-unbound var
     * substitutes to the `any`/untyped wildcard, so its first occurrence
     * still binds it (e.g. `first[T](xs: List[T])` infers T from the arg).
     */
    /* An `@extern` OUT parameter: the binder leaves its slot NULL because
     * the call site writes no argument there (the C callee writes THROUGH
     * it, and the checker returns its type in the result tuple). There is
     * no caller expression to check — and reading one SEGFAULTED here, at
     * the first consumer of the decl-indexed `fixed[]` to meet a NULL. */
    if (res->fixed[i] == NULL) {
        return;
    }
    type_t pt = subst(tc, sig->params[i], b, *nb);
    /* A bound argument is the CALLER's expression — except when the call
     * omitted it and binding supplied the parameter's DEFAULT, which is the
     * callee's expression and names the callee's types (`p: Priv =
     * Priv(41)`). Checked in the caller's scope it would demand the caller
     * import a type it never wrote, so switch modules for exactly that. */
    uint16_t saved_arg_mod = tc->cur_mod;
    /* an OMITTED argument re-checks the callee's DEFAULT
     * expression here, under the CALLER's tc state — the same
     * in_default window check_task/check_field_defaults open for a
     * default's FIRST check, and just as load-bearing here: without it,
     * a `!` inside this default would be judged against the CALLER's own
     * cur_ret (whether the caller happens to be fallible), producing the
     * old, context-dependent messages instead of the one dedicated
     * diagnostic, or — reachable when the caller is declared BEFORE the
     * callee (a forward reference) and its own check_task has not yet
     * run — passing silently here only to be caught later when the
     * callee's own defaults loop is reached. Saved/restored exactly like
     * cur_mod just below, in the same branch, for the same reason: this
     * argument is the CALLEE's expression, not the caller's. */
    bool saved_in_default = tc->in_default;
    bool saved_shared_default = tc->shared_generic_default;
    int saved_floor = tc->sym_floor;
    if ((size_t)i < sig->decl->items.count &&
        res->fixed[i] == sig->decl->items.items[i]->b) {
        /* A MACRO-SYNTAX default is not a value (DEC-MACRO-11): an omitted
         * macro argument reflects the default's own SYNTAX, so binding it here
         * as an ordinary expression would give this call a DIFFERENT value from
         * the one the same omission gives a macro invocation — silently, for
         * any default (`Ident("x")`) that happens to be a legal `Expr` value as
         * well as legal syntax. Refused by name; pass it explicitly. */
        if (macro_syntax_default_param(tc, sig->decl->items.items[i])) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "parameter '%.*s' of '%.*s' has a macro-syntax "
                    "default, which only a macro invocation can bind — "
                    "pass it explicitly in an ordinary call "
                    "(docs/macros-design.md DEC-MACRO-11)",
                    (int)sig->decl->items.items[i]->text_len,
                    sig->decl->items.items[i]->text, (int)callee->text_len,
                    callee->text);
            return;
        }
        if (!macro_charge_default_check(tc, node, res->fixed[i])) {
            return;
        }
        tc->cur_mod = sig->decl->mod_id;
        tc->in_default = true;
        tc->shared_generic_default = type_has_var(&sig->params[i]);
        saved_floor = tc_default_scope_enter(tc);
    }
    /* The parameter type flows into a lambda argument so its params infer
     * (`apply(lambda x: x * 2, 5)` where apply takes `(int) -> int`). */
    type_t arg = check_expr_expected(tc, res->fixed[i], pt);
    tc_default_scope_leave(tc, saved_floor);
    tc->cur_mod = saved_arg_mod;
    tc->in_default = saved_in_default;
    tc->shared_generic_default = saved_shared_default;
    if (!assignable(arg, pt)) {
        /* The SOURCE name: a monomorphized clone must not report itself to
         * the programmer as `max__int`. */
        uint32_t cn_len = 0;
        const char *cname = decl_name(sig->decl, &cn_len);
        char hint[256];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, res->fixed[i],
                "argument '%.*s' of '%.*s' expects %s, got %s%s",
                (int)sig->decl->items.items[i]->text_len,
                sig->decl->items.items[i]->text, (int)cn_len, cname,
                tn(subst_naming_unbound(tc, sig, sig->params[i], b, *nb)),
                tn(arg), protocol_receiver_hint(arg, pt, hint, sizeof hint));
    } else {
        mark_widen(res->fixed[i], arg, pt);
    }
    unify(sig->params[i], arg, b, nb);
    /* The shape half of the same step: `unify` solves TYPE variables, this
     * notes DIMENSION variables. Two walks rather than one because their
     * answers have different types — a type_t binding and an int64_t
     * extent — and because a dimension disagreement is an ERROR where a
     * repeated type variable is merely first-binding-wins. */
    if (has_value_tparams) {
        record_dim_occurrences(pt, arg, i, res->fixed[i], occ, nocc);
    }
}

/* Is fixed argument @p i of this call a LAMBDA bound to a function-typed
 * parameter that carries a type variable? check_task_sig_call
 * checks those after every other argument. */
static bool
generic_lambda_arg(const tc_sig_t *sig, const velo_bind_result_t *res, int i)
{
    const velo_ast_node_t *a = res->fixed[i];
    return a != NULL && a->kind == VELO_AST_LAMBDA && i < sig->nparams &&
           sig->params[i].kind == TY_FUNC && type_has_var(&sig->params[i]);
}

/* Is fixed argument @p i DEFERRED: one that awaits a binding
 * (arg_awaits_binding -- a lambda, an empty literal, a generic construction
 * holding one) against a parameter that mentions a
 * type variable? check_task_sig_call checks it after the others. */
static bool
deferred_lambda_arg(const tc_t *tc, const tc_sig_t *sig,
                    const velo_bind_result_t *res, int i)
{
    return i < sig->nparams && i < 32 && res->fixed[i] != NULL &&
           type_has_var(&sig->params[i]) &&
           arg_awaits_binding(tc, res->fixed[i], 0);
}

/* A deferred lambda argument whose PARAMETER positions are still unbound
 * once every other argument is checked has no type source for them: refuse
 * it by name (it would otherwise be typed `any`). True when it failed. */
static bool
generic_lambda_params_unbound(tc_t *tc, const tc_sig_t *sig,
                              const velo_bind_result_t *res, int i,
                              const tvar_binding_t *b, int nb)
{
    const tc_sig_t *ps = sig->params[i].sig;
    const velo_ast_node_t *lam = res->fixed[i];
    for (int k = 0; ps != NULL && k < ps->nparams; k++) {
        if (!type_has_var(&ps->params[k])) {
            continue;
        }
        type_t got = subst(tc, ps->params[k], b, nb);
        if (type_has_any(&got) || type_has_var(&got)) {
            const velo_ast_node_t *p0 =
                (size_t)k < lam->items.count ? lam->items.items[k] : lam;
            uint32_t cn_len = 0;
            const char *cname = decl_name(sig->decl, &cn_len);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, lam,
                    "cannot infer the type of lambda parameter '%.*s': its "
                    "type depends on a type parameter of '%.*s' that no "
                    "other argument fixes (pass a typed function value "
                    "instead)",
                    (int)p0->text_len, p0->text, (int)cn_len, cname);
            return true;
        }
        /* A type ARGUMENT that itself still holds a var is not this
         * refusal's business (the cross-generic check reports it). */
    }
    return false;
}

/* Refuse a generic call whose type parameter @p v no argument bound (an
 * empty literal, an omitted default or the like binds nothing): the position
 * would stay untyped in the call's stamp. */
static void
tc_refuse_unbound_tparam(tc_t *tc, const velo_ast_node_t *node,
                         const tc_sig_t *sig, const velo_ast_node_t *v)
{
    uint32_t cn_len = 0;
    const char *cname = decl_name(sig->decl, &cn_len);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            "cannot infer type parameter '%.*s' of '%.*s': no argument "
            "binds it (an empty literal binds nothing); annotate the "
            "argument (e.g. `xs: List[int] = []`)",
            (int)v->text_len, v->text, (int)cn_len, cname);
}

/* Check the DEFERRED arguments of a generic call (deferred_lambda_arg), then
 * re-check its empty literal arguments against the final binding.
 * A deferred argument goes when the binding so far resolves every
 * function-parameter position of its parameter type -- the earliest ready
 * one first, repeatedly, so a lambda whose RETURN binds a parameter readies
 * one listed before it (`comp(lambda n: n * 2, lambda s: len(s))` with
 * `g: (T) -> int, f: (str) -> T`). One never ready is refused by name (a
 * direct lambda) or by check_lambda_impl (one inside a literal). An empty
 * literal typed while its parameter was still unbound (`f([], 3)` for
 * `f[T](xs: List[T], x: T)`) is re-checked so its stamp names T's binding. */
static void
check_task_sig_call_deferred(tc_t *tc, const velo_ast_node_t *node,
                             const velo_ast_node_t *callee, const tc_sig_t *sig,
                             const velo_bind_result_t *res, tvar_binding_t *b,
                             int *nb, bool has_value_tparams, tc_dimocc_t *occ,
                             int *nocc)
{
    uint32_t pending = 0;
    for (int i = 0; i < res->nfixed; i++) {
        if (deferred_lambda_arg(tc, sig, res, i)) {
            pending |= 1U << i;
        }
    }
    bool progress = true;
    while (pending != 0 && progress && !tc->failed) {
        progress = false;
        for (int i = 0; i < res->nfixed && !tc->failed; i++) {
            if ((pending & (1U << i)) == 0) {
                continue;
            }
            type_t pt = subst(tc, sig->params[i], b, *nb);
            if (!deferred_arg_ready(res->fixed[i], &pt)) {
                continue;
            }
            pending &= ~(1U << i);
            check_task_sig_call_bind_arg(tc, node, callee, sig, res, i, b, nb,
                                         has_value_tparams, occ, nocc);
            progress = true;
            break; /* restart: the earliest ready argument goes first */
        }
    }
    for (int i = 0; pending != 0 && i < res->nfixed && !tc->failed; i++) {
        if ((pending & (1U << i)) == 0) {
            continue;
        }
        if (generic_lambda_arg(sig, res, i) &&
            generic_lambda_params_unbound(tc, sig, res, i, b, *nb)) {
            return;
        }
        check_task_sig_call_bind_arg(tc, node, callee, sig, res, i, b, nb,
                                     has_value_tparams, occ, nocc);
    }
    for (int i = 0; i < res->nfixed && i < sig->nparams && !tc->failed; i++) {
        /* The caller's own literal only: an omitted argument's DEFAULT is
         * the callee's expression, checked (and, for a shared generic
         * default, deliberately not rewritten) in its own window above. */
        if (!is_empty_container_literal(res->fixed[i]) ||
            !type_has_var(&sig->params[i]) ||
            ((size_t)i < sig->decl->items.count &&
             res->fixed[i] == sig->decl->items.items[i]->b)) {
            continue;
        }
        type_t pt = subst(tc, sig->params[i], b, *nb);
        if (!type_has_any(&pt) && !type_has_var(&pt)) {
            (void)check_expr_expected(tc, res->fixed[i], pt);
        }
    }
}

/* Record a generic call's concrete instantiation (split out of
 * check_task_sig_call, whose own `tc_garg_t tuple[TC_MAX_PARAMS]` -- over
 * 2 KiB, like the tvar_binding_t tables elsewhere -- put it over the
 * checker's per-frame budget). No-op outside the real body pass, on a
 * failed check, or for a non-generic sig. `b`/`nb` are the resolved type
 * bindings, `dimvals`/`dimset` the resolved const-generic value
 * arguments. */
static void
check_task_sig_call_record_inst(tc_t *tc, const velo_ast_node_t *node,
                                const tc_sig_t *sig, const tvar_binding_t *b,
                                int nb, const int64_t *dimvals,
                                const bool *dimset)
{
    if (!tc->quiet && !tc->failed && sig->decl != NULL &&
        velo_ast_decl_is_generic(sig->decl)) {
        /* ONE tuple, from ONE builder, whether or not the call spelled a
         * bracket: an explicit TYPE argument has already seeded `b` (unify's
         * first-binding-wins leaves it alone) and an explicit VALUE argument
         * has been reconciled into `dimvals` by resolve_value_gargs, so
         * rebuilding it here reads the decided binding rather than a second
         * copy of the caller's spelling. The earlier version had two branches
         * that could drift; there is nothing left for them to drift about. */
        tc_garg_t *tuple = tc_gargs_push(tc);
        if (tuple == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return;
        }
        int nt = inst_tuple(sig->decl, b, nb, dimvals, dimset, tuple);
        record_task_inst(tc, sig->decl, tuple, nt, node);
        record_call_site(tc, (velo_ast_node_t *)node, sig->decl, tuple, nt);
        tc_gargs_pop(tc);
    }
}

bool
tc_decl_is_entry_main(const velo_ast_node_t *decl)
{
    return decl != NULL && decl->kind == VELO_AST_TASK_DECL &&
           decl->mod_id == 0 && decl->text_len == 4 &&
           memcmp(decl->text, "main", 4) == 0;
}

bool
tc_reject_entry_main_use(tc_t *tc, const velo_ast_node_t *use,
                         const velo_ast_node_t *decl, const char *how)
{
    if (velo_lang_meta_is_module_task(decl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, use,
                "the module task '%.*s' cannot be %s; it is an entry, like "
                "'main' (move the shared work into a helper task)",
                (int)decl->text_len, decl->text, how);
        return true;
    }
    if (!tc_decl_is_entry_main(decl)) {
        return false;
    }
    /* Before this rule the VM ran a call to `main` as a nested frame and
     * recursed on `spawn main()` until the task registry was full, while the
     * C backend declined both. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, use,
            "the entry 'main' cannot be %s; it runs once, as the program's "
            "entry (move the shared work into a helper task)",
            how);
    return true;
}

bool
tc_reject_bodyless_task_value(tc_t *tc, const velo_ast_node_t *use,
                              const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b != NULL ||
        tc->meta_operand_depth > 0) {
        return false;
    }
    /* The VM's call through such a value returns a silent zero (the callee
     * has no velo body to close over) while a direct call is right, and the
     * C backend declines it by name. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, use,
            "'%.*s' is a body-less %s task and cannot be used as a function "
            "value; "
            "wrap the call in a task and use that task as the value",
            (int)use->text_len, use->text,
            velo_lang_meta_is_native(decl) ? "'@native'" : "'@extern'");
    return true;
}

bool
tc_reject_generator_value(tc_t *tc, const velo_ast_node_t *use,
                          const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL ||
        !decl->is_generator || tc->meta_operand_depth > 0) {
        return false;
    }
    /* A generator's call site picks its mode (a `for` pulls lazily, any
     * other use collects a List); a function value has no such site, so the
     * VM called the chunk as a plain frame and the C backend declined. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, use,
            "'%.*s' is a generator and cannot be used as a function value; "
            "wrap the call in a lambda or a task that returns the "
            "collected List",
            (int)(use->text_len > 32 ? 32 : use->text_len), use->text);
    return true;
}

/* Does a spawn argument @p at, bound at parameter type @p pt, meet the E1
 * member column's refusal? Fails the check at @p at when it does. For an
 * extra argument @p via names its channel (`*args`, `**kwargs`), @p pt is
 * the container the extras cross in and @p elem the argument's own type,
 * which the diagnostic names; NULL for a fixed parameter. */
static bool
spawn_arg_refused(tc_t *tc, type_t pt, const velo_ast_node_t *at,
                  const char *via, type_t elem)
{
    type_t hit;
    if (!tc_type_cross_refused(tc, pt, VELO_LANG_CROSS_SPAWN_ARG, &hit, at)) {
        return false;
    }
    if (via == NULL) {
        tc_cross_fail(tc, VELO_LANG_CROSS_SPAWN_ARG, pt, hit, at);
        return true;
    }
    const char *why = tc_cross_refuse_why(hit, VELO_LANG_CROSS_SPAWN_ARG);
    char any[256];
    if (hit.kind == TY_ANY && tc_reach_gave_up(tc, any, sizeof any)) {
        why = any;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "a spawned task cannot take %s through %s (the extras cross as "
            "one %s): %s; declare it as a named parameter, which moves",
            tn(elem), via, tn(pt), why);
    return true;
}

/* (E1 member column): a spawn argument that is COPIED (a
 * struct, container, tuple, sum, ...) may not hold a File or Socket at any
 * depth -- the member cell REFUSES (the VM would fault, native declines).
 * Asked of each parameter type AS INSTANTIATED by this call (@p b / @p nb:
 * `task use[T](a: T)` called with `H(f)` is `use(a: H)` here), through the
 * one reach walk the result edges read, so a generic callee is refused at
 * the spawn line like a concrete one -- in a front-end-only check too, not
 * only when the monomorphized clone is re-checked. A bare File / Socket
 * parameter is not COPIED (its cell MOVES), so the walk answers false for it
 * and mark_moved_spawn_args' move rule decides. A refused member behind a
 * PROTOCOL stays the VM's run-time refusal (DEC-741 (a): the implementor set
 * is open). The `*args` List and the `**kwargs` Dict are asked too, at the
 * first extra argument. Fails the check on the first refused argument. */
static void
check_spawn_arg_members(tc_t *tc, const tc_sig_t *sig,
                        const velo_bind_result_t *res, const tvar_binding_t *b,
                        int nb)
{
    for (int i = 0; i < res->nfixed && i < sig->nparams; i++) {
        if (res->fixed[i] != NULL &&
            spawn_arg_refused(tc, subst(tc, sig->params[i], b, nb),
                              res->fixed[i], NULL, (type_t){0})) {
            return;
        }
    }
    /* The extra arguments cross inside the `*args` List and the `**kwargs`
     * Dict, so the container's type is asked: a bare File there is a List
     * member, refused like any other. */
    if (res->vararg_param != NULL && res->nfixed < sig->nparams &&
        res->nextra_pos > 0 &&
        spawn_arg_refused(
            tc, subst(tc, sig->params[res->nfixed], b, nb), res->extra_pos[0],
            "*args",
            deref_or_any(subst(tc, sig->params[res->nfixed], b, nb).elem))) {
        return;
    }
    if (res->kwargs_param != NULL) {
        int ki = res->nfixed + (res->vararg_param != NULL ? 1 : 0);
        if (ki < sig->nparams && res->nextra_kw > 0 &&
            spawn_arg_refused(
                tc, subst(tc, sig->params[ki], b, nb), res->extra_kw[0]->a,
                "**kwargs",
                deref_or_any(subst(tc, sig->params[ki], b, nb).elem))) {
            return;
        }
    }
}

/* Cross-call aliasing (tc_call_alias_begin): the task may store one `mut`
 * argument into another, or hand one to a function value it was passed. An
 * omitted argument binds its default (a fresh value per call). */
static void
check_task_sig_call_alias(tc_t *tc, const tc_sig_t *sig,
                          const velo_bind_result_t *res,
                          const tvar_binding_t *b, int nb)
{
    size_t mark = tc_call_alias_begin(tc);
    for (int i = 0; i < res->nfixed; i++) {
        const velo_ast_node_t *p = sig->decl->items.items[i];
        if (res->fixed[i] != NULL && res->fixed[i] != p->b) {
            tc_call_alias_add(tc, res->fixed[i],
                              subst(tc, sig->params[i], b, nb), p->flag);
        }
    }
    if (res->vararg_param != NULL) {
        type_t velem =
            deref_or_any(subst(tc, sig->params[res->nfixed], b, nb).elem);
        for (int e = 0; e < res->nextra_pos; e++) {
            tc_call_alias_add(tc, res->extra_pos[e], velem, false);
        }
    }
    if (res->kwargs_param != NULL) {
        int ki = res->nfixed + (res->vararg_param != NULL ? 1 : 0);
        type_t vval = deref_or_any(subst(tc, sig->params[ki], b, nb).elem);
        for (int e = 0; e < res->nextra_kw; e++) {
            tc_call_alias_add(tc, res->extra_kw[e]->a, vval, false);
        }
    }
    tc_call_alias_end(tc, mark, false);
}

/* DEC-802-4 (b): the call's record (tc_callrec_open): a non-generic task's
 * result reads its summary, a generic one's a type-directed one at this
 * instance. An omitted argument binds its default, fresh per call. */
static void
check_task_sig_call_borrow(tc_t *tc, const velo_ast_node_t *node,
                           const tc_sig_t *sig, const velo_bind_result_t *res,
                           const tvar_binding_t *b, int nb)
{
    bool generic = tc_task_is_generic(sig->decl);
    type_t ret = subst(tc, sig->ret, b, nb);
    tc_callrec_open(tc, node, generic ? NULL : sig->decl, false, ret, sig->decl,
                    generic || sig->decl->mono_clone, NULL);
    for (int i = 0; i < res->nfixed && i < sig->nparams; i++) {
        const velo_ast_node_t *p = sig->decl->items.items[i];
        if (res->fixed[i] != NULL && res->fixed[i] != p->b) {
            tc_callrec_arg(tc, node, res->fixed[i], i, false, ret,
                           subst(tc, sig->params[i], b, nb));
        }
    }
    if (res->vararg_param != NULL) {
        type_t velem =
            deref_or_any(subst(tc, sig->params[res->nfixed], b, nb).elem);
        for (int e = 0; e < res->nextra_pos; e++) {
            tc_callrec_arg(tc, node, res->extra_pos[e], res->nfixed, true, ret,
                           velem);
        }
    }
    if (res->kwargs_param != NULL) {
        int ki = res->nfixed + (res->vararg_param != NULL ? 1 : 0);
        type_t vval = deref_or_any(subst(tc, sig->params[ki], b, nb).elem);
        for (int e = 0; e < res->nextra_kw; e++) {
            tc_callrec_arg(tc, node, res->extra_kw[e]->a, ki, true, ret, vval);
        }
    }
}

/* The mismatch diagnostic of one `*args` element / `**kwargs` value (@p what)
 * against parameter @p pi's element type, an unbound type parameter named
 * as itself. Its own frame: the rendering's locals would put
 * check_task_sig_call_extras over the checker's per-frame budget. */
static void
fail_variadic_mismatch(tc_t *tc, const velo_ast_node_t *at, const char *what,
                       const tc_sig_t *sig, int pi, const tvar_binding_t *b,
                       int nb, const type_t *arg)
{
    type_t named = subst_naming_unbound(tc, sig, sig->params[pi], b, nb);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s expects %s, got %s", what,
            tn(deref_or_any(named.elem)), tn(*arg));
}

/* Check the extras collected into `*args` / `**kwargs` against the element
 * type, binding the type variables it spells like a fixed argument does
 * (first binding wins). An extra that awaits a binding (an empty literal) is
 * checked after the others, so a sibling extra binds its variable first. */
static void
check_task_sig_call_extras(tc_t *tc, const tc_sig_t *sig,
                           const velo_bind_result_t *res, tvar_binding_t *b,
                           int *nb)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int e = 0;
             res->vararg_param != NULL && e < res->nextra_pos && !tc->failed;
             e++) {
            const velo_ast_node_t *x = res->extra_pos[e];
            if (arg_awaits_binding(tc, x, 0) != (pass == 1)) {
                continue;
            }
            const type_t *decl_elem = sig->params[res->nfixed].elem;
            type_t velem =
                deref_or_any(subst(tc, sig->params[res->nfixed], b, *nb).elem);
            type_t arg = check_expr_expected(tc, x, velem);
            unify(deref_or_any(decl_elem), arg, b, nb);
            velem =
                deref_or_any(subst(tc, sig->params[res->nfixed], b, *nb).elem);
            if (!assignable(arg, velem)) {
                fail_variadic_mismatch(tc, x, "*args element", sig, res->nfixed,
                                       b, *nb, &arg);
            } else {
                mark_widen(x, arg, velem); /* int -> *args:float */
            }
        }
        int ki = res->nfixed + (res->vararg_param != NULL ? 1 : 0);
        for (int e = 0;
             res->kwargs_param != NULL && e < res->nextra_kw && !tc->failed;
             e++) {
            const velo_ast_node_t *x = res->extra_kw[e]->a;
            if (arg_awaits_binding(tc, x, 0) != (pass == 1)) {
                continue;
            }
            type_t vval = deref_or_any(subst(tc, sig->params[ki], b, *nb).elem);
            type_t arg = check_expr_expected(tc, x, vval);
            unify(deref_or_any(sig->params[ki].elem), arg, b, nb);
            vval = deref_or_any(subst(tc, sig->params[ki], b, *nb).elem);
            if (!assignable(arg, vval)) {
                fail_variadic_mismatch(tc, res->extra_kw[e], "**kwargs value",
                                       sig, ki, b, *nb, &arg);
            } else {
                mark_widen(x, arg, vval); /* int -> **kw:float */
            }
        }
    }
}

/* A generic fallible task (`-> T ! E`) instantiated with its ok half able to
 * hold one of its errors (`T` bound to `E`) would build a union whose halves
 * a result cannot tell apart. Refused at the call that binds it, so the call
 * takes the blame rather than the generic's declaration. */
static void
refuse_ok_half_holding_error(tc_t *tc, const velo_ast_node_t *node,
                             const velo_ast_node_t *callee, const tc_sig_t *sig,
                             const tvar_binding_t *b, int nb)
{
    const type_t *ok = sig->ret.elem;
    const velo_ast_node_t *err = sig->ret.sdecl;
    if (sig->ret.kind != TY_ERRUNION || ok == NULL || err == NULL ||
        !type_has_var(ok)) {
        return;
    }
    type_t inst = subst(tc, *ok, b, nb);
    bool minted = err->kind == VELO_AST_SUM_DECL;
    size_t ne = minted ? err->items.count : 1;
    for (size_t i = 0; i < ne; i++) {
        const velo_ast_node_t *e =
            minted ? err->items.items[i]->resolved_decl : err;
        if (e != NULL && errunion_ok_holds_error(inst, e)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic task '%.*s' cannot be instantiated with the ok "
                    "half %s: it can hold the error '%.*s', so a result "
                    "could not tell them apart",
                    (int)callee->text_len, callee->text, tn(inst),
                    (int)e->text_len, e->text);
            return;
        }
    }
}

type_t
check_task_sig_call(tc_t *tc, const velo_ast_node_t *node,
                    const velo_ast_node_t *callee, const tc_sig_t *sig,
                    const tc_garg_t *explicit_args, int nexplicit)
{
    /* A coroutine `@extern` is a spawn-service module task, spawn-ONLY: reject
     * a direct call. The spawn site sets `in_extern_spawn` for the IMMEDIATE
     * spawned callee only — CONSUME it here so the spawned call's own argument
     * sub-expressions (checked below) do not inherit spawn context and thus a
     * coroutine extern called as an argument is still rejected. */
    bool spawn_ctx = tc->in_extern_spawn;
    tc->in_extern_spawn = false;
    const bool spawn_call = tc->in_spawn_call;
    tc->in_spawn_call = false;
    tc_comp_note_call(tc, sig->decl);
    if (tc_reject_entry_main_use(tc, node, sig->decl, "called or spawned")) {
        return scalar(TY_NONE);
    }
    if (!spawn_ctx && velo_lang_meta_is_coroutine_extern(sig->decl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' is a coroutine '@extern' — spawn it "
                "(spawn %.*s(...) inside a Domain), do not call it directly",
                (int)callee->text_len, callee->text, (int)callee->text_len,
                callee->text);
        return scalar(TY_NONE);
    }
    /* R3 (scheduler-scale S7b): a runtime="complex" '@extern' PARKS its
     * caller on the job's future — and a generator body or a dunder runs
     * with no task identity to park (a nested sub-VM on the VM; a plain C
     * function natively), so the call cannot work in EITHER backend.
     * Refusing it here makes the refusal a compile error with a source
     * position; the VM's pre-dispatch no_park fence (vm.c) stays as the
     * BELT for indirect routes the checker cannot see. Same two-context
     * split as set_priority's rejection, for the same reason. */
    if (velo_lang_meta_extern_runtime(sig->decl) ==
        VELO_LANG_EXTERN_RT_COMPLEX) {
        if (tc->in_generator) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a runtime=\"complex\" '@extern' cannot be called in a "
                    "generator body: the call parks its task until the job "
                    "completes, and a generator runs inside its consumer "
                    "with no task of its own to park");
            return scalar(TY_NONE);
        }
        if (tc->cur_dunder != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a runtime=\"complex\" '@extern' cannot be called in a "
                    "'%.*s' dunder: the call parks its task until the job "
                    "completes, and a dunder runs as part of whatever task "
                    "used the value",
                    (int)tc->cur_dunder->text_len, tc->cur_dunder->text);
            return scalar(TY_NONE);
        }
    }
    record_call_kind(tc, node, VELO_AST_CALL_USER_TASK);
    /* the ONE site every flat call, dotted module call, and
     * generic-instantiation call funnels through — sig->decl is the exact
     * TASK_DECL a backend would otherwise re-derive by re-scanning the
     * program for this name (find_task_by_name), blind to the shadow check
     * that got us here. A SPAWN's callee is this same CALL node, so this
     * stamps its target too. */
    record_resolved_decl(tc, node, sig->decl);
    /* Bind the call's positional + keyword arguments against the task's
     * parameters (filling defaults, collecting *args / **kwargs). `res`
     * comes from tc's bindres-scratch pool rather than the C
     * stack: at ~800 B it is one more contributor this recursive function
     * cannot afford as a plain local. Popped before every return below. */
    velo_bind_result_t *res = tc_bindres_push(tc);
    if (res == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    char errbuf[128];
    const velo_ast_node_t *at = node;
    if (velo_ast_bind_call(node, sig->decl, 0, TC_MAX_PARAMS, res, errbuf,
                           sizeof errbuf, &at) < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s%s", errbuf,
                strncmp(errbuf, "too many positional", 19) == 0 &&
                        tc_logging_percent_args(tc, node, sig->decl)
                    ? "; format the message with an f-string, f\"x={x}\""
                    : "");
        tc_bindres_pop(tc);
        return sig->ret;
    }
    /* For a generic task, infer its type arguments from the (bound) arguments
     * (unify each var-bearing parameter type against the argument type) and
     * substitute them into the declared return type. Non-generic sigs have no
     * variables, so this is the identity. b comes from tc's binding-scratch
     * pool (TC_SCRATCH_INIT_DEPTH) rather than the C stack: this
     * table alone is over 2 KiB (type_t is ~136 B), so as a plain local it
     * put this function over the checker's per-frame budget no matter how
     * else it was split. Popped before every return below. */
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        tc_bindres_pop(tc);
        return scalar(TY_ANY);
    }
    int nb = 0;
    /* THE DIMENSION VARIABLES this call's argument SHAPES spell,
     * collected as the arguments are checked and decided in one place
     * after the loop. Only a value-generic callee can produce any. occ
     * comes from tc's dimocc-scratch pool for the same reason
     * b does -- see TC_MAX_DIM_OCC's own comment for why this buffer is
     * here at all. */
    const bool has_value_tparams = decl_has_value_tparams(sig->decl);
    tc_dimocc_t *occ = tc_dimocc_push(tc);
    if (occ == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        tc_bindings_pop(tc);
        tc_bindres_pop(tc);
        return scalar(TY_ANY);
    }
    int nocc = 0;
    int64_t dimvals[TC_MAX_PARAMS] = {0};
    bool dimset[TC_MAX_PARAMS] = {false};
    /* An EXPLICIT list decides the type arguments outright: seed them before
     * the loop below, where unify's first-binding-wins then leaves them alone
     * and the arguments are checked against the types the caller asked for. */
    for (int k = 0; explicit_args != NULL && k < nexplicit &&
                    k < (int)sig->decl->c->items.count;
         k++) {
        if (explicit_args[k].is_value || nb >= TC_MAX_PARAMS) {
            continue;
        }
        b[nb].var = sig->decl->c->items.items[k];
        b[nb].bound = explicit_args[k].ty;
        nb++;
    }
    /* A LAMBDA argument to a function-typed parameter that carries a type
     * variable (`apply[T](f: (T) -> T, x: T)`) is checked LAST:
     * its parameters have no type but the one the other arguments bind (a
     * lambda's params come only from an expected type), so checking it in
     * position would type them `any`. Its body's type then binds what the
     * return position still needs (`map[T, U](f: (T) -> U, ...)`). Only the
     * CHECK order moves; evaluation order is the backends' and unchanged. */
    for (int i = 0; i < res->nfixed && !tc->failed; i++) {
        if (deferred_lambda_arg(tc, sig, res, i)) {
            continue;
        }
        check_task_sig_call_bind_arg(tc, node, callee, sig, res, i, b, &nb,
                                     has_value_tparams, occ, &nocc);
    }
    check_task_sig_call_deferred(tc, node, callee, sig, res, b, &nb,
                                 has_value_tparams, occ, &nocc);
    /* Door D3: a `mut` parameter may mutate its argument, so
     * a frozen one is refused. Not for a spawn (the crossing COPIES every
     * argument, E1) nor for an omitted argument (the callee's own default
     * is a fresh value per call). Bound through the one binder, so keyword
     * arguments are covered. */
    for (int i = 0; i < res->nfixed && !tc->failed && !spawn_call; i++) {
        const velo_ast_node_t *p = sig->decl->items.items[i];
        if (!p->flag || res->fixed[i] == NULL || res->fixed[i] == p->b) {
            continue;
        }
        uint32_t cn_len = 0;
        const char *cname = decl_name(sig->decl, &cn_len);
        tc_check_mut_arg(tc, res->fixed[i], subst(tc, sig->params[i], b, nb),
                         p->text, p->text_len, cname, cn_len, (size_t)i + 1);
    }
    tc_check_positive_args(tc, sig->decl, res);
    check_extern_const_narrowing(tc, sig->decl, res);
    check_task_sig_call_extras(tc, sig, res, b, &nb);
    if (!spawn_call && !tc->failed) {
        check_task_sig_call_alias(tc, sig, res, b, nb);
        check_task_sig_call_borrow(tc, node, sig, res, b, nb);
    }
    /* A generic task called with a generic-TYPED argument — one whose inferred
     * binding still carries a type variable, whether the whole binding IS a var
     * (`inner(u)`) or merely CONTAINS one (`inner(xs)` with xs: List[U]) —
     * cannot be specialized: the monomorphizing backends pick an instantiation
     * from concrete argument types, and this one has none. Codegen records the
     * var-bearing binding as a non-native instantiation and fail-to-emits; the
     * VM leaves a tag-dispatched chunk — the TY_VAR residue this restriction
     * removes so the value tag can be dropped. A genuine self-recursive call
     * binding a type parameter to ITSELF (the identity) is fine — it carries
     * whatever concrete type the specialization is compiled for. So reject a
     * binding that is var-BEARING but is not that identity (a cross-generic /
     * nested call, directly or through a container). */
    for (int i = 0; i < nb && !tc->failed; i++) {
        bool identity =
            b[i].bound.kind == TY_VAR && b[i].bound.sdecl == b[i].var;
        if (!identity && type_has_var(&b[i].bound)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic task '%.*s' is called here with a generic-typed "
                    "argument, so its instantiation cannot be determined; a "
                    "generic that calls another generic must pass concrete "
                    "types, not its own type parameters",
                    (int)callee->text_len, callee->text);
        }
    }
    /* A type parameter no argument bound (`zt([], xs)`: an empty literal
     * binds nothing) would stamp an unresolved position into the call. */
    for (size_t k = 0; sig->decl->c != NULL && k < sig->decl->c->items.count &&
                       !tc->failed && !tc->quiet;
         k++) {
        const velo_ast_node_t *v = sig->decl->c->items.items[k];
        if (tparam_is_value(v)) {
            continue;
        }
        bool bound = false;
        for (int i = 0; i < nb; i++) {
            bound = bound || b[i].var == v;
        }
        if (!bound) {
            tc_refuse_unbound_tparam(tc, node, sig, v);
        }
    }
    /* A binding with an untyped hole (`Chan()`, `[]`, `{}` with no element
     * type yet) has no spelling for the clone: refuse it HERE, at the call,
     * rather than as a confusing annotation error inside the generic. The
     * real pass only: the quiet pre-pass binds mid-fixpoint types. */
    for (int i = 0; i < nb && !tc->failed && !tc->quiet; i++) {
        if (b[i].var == NULL || type_has_var(&b[i].bound)) {
            continue;
        }
        if (b[i].bound.kind == TY_ANY) {
            tc_refuse_unbound_tparam(tc, node, sig, b[i].var);
            break;
        }
        if (tc_refuse_optional_binding(tc, node, callee, sig, b[i].var,
                                       b[i].bound)) {
            break;
        }
        if (type_has_any(&b[i].bound)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic task '%.*s' would bind '%.*s' to %s, which "
                    "still has an untyped element; bind the argument to an "
                    "annotated name first (e.g. `c: Chan[int] = Chan()`)",
                    (int)callee->text_len, callee->text,
                    (int)b[i].var->text_len, b[i].var->text, tn(b[i].bound));
            break;
        }
        /* As a generic struct's (ctor_finish_binding): a type parameter
         * never names an error union, which no clone could spell. */
        if (type_holds_errunion(&b[i].bound, 0)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic task '%.*s' cannot be instantiated with "
                    "'%.*s' = %s: a type parameter cannot hold an error "
                    "union",
                    (int)callee->text_len, callee->text,
                    (int)b[i].var->text_len, b[i].var->text, tn(b[i].bound));
            break;
        }
        /* A type with no annotation spelling (a spawned task's future) cannot
         * be written into the clone either. NULL also covers OOM. */
        velo_ast_node_t *spelled =
            type_to_annotation(tc, b[i].bound, node->line, node->col);
        if (spelled == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic task '%.*s' cannot be instantiated with "
                    "'%.*s' = %s: that type has no spelling as an annotation",
                    (int)callee->text_len, callee->text,
                    (int)b[i].var->text_len, b[i].var->text, tn(b[i].bound));
            break;
        }
        /* The spelling must read back as the type the call bound (shape,
         * `shared` flag and refinements), or a clone built from it would
         * disagree with its argument. Names resolve from the call site. */
        type_t back = ty_from_annotation(tc, spelled);
        /* Orphaned into the PROGRAM's pool rather than freed here: reading a
         * generic struct back records a struct use that points into it, and
         * retarget_struct_uses writes through that use after the check. */
        if (!velo_ast_own((velo_ast_node_t *)tc->program, spelled)) {
            /* the orphan leaks under OOM; the check still stands */
        }
        if (!tc->failed && !inst_type_same_refined(&back, &b[i].bound)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic task '%.*s' cannot be instantiated with "
                    "'%.*s' = %s: its spelling as an annotation reads back "
                    "as %s",
                    (int)callee->text_len, callee->text,
                    (int)b[i].var->text_len, b[i].var->text, tn(b[i].bound),
                    tn(back));
            break;
        }
    }
    if (!tc->failed && !tc->quiet) {
        refuse_ok_half_holding_error(tc, node, callee, sig, b, nb);
    }
    if (spawn_call && !tc->failed) {
        check_spawn_arg_members(tc, sig, res, b, nb);
    }
    /* Record this call's concrete instantiation of a generic task (skipping the
     * self-recursive identity handled inside record_task_inst), so a post-pass
     * can reject a generic that ends up uninstantiated or over-instantiated.
     * Only in the real body pass (not the quiet return-inference pre-pass) and
     * only once the call bound cleanly — a failed bind or the cross-generic
     * reject above already errored. Runs in both checker entries (recording and
     * not), since it reads the inferred bindings, not node->rtype, so the
     * accept/reject decision is identical however the checker was called. */
    /* DECIDE the const-generic value arguments — explicit, inferred from the
     * argument shapes, or in conflict — in the ONE function that can see every
     * source of the same fact. Runs in the quiet pre-pass too, because the
     * RETURN type below is substituted from its answer and a pre-pass that
     * inferred a different shape would seed the fixpoint with it. */
    if (has_value_tparams &&
        !resolve_value_gargs(tc, node, sig, explicit_args, nexplicit, occ, nocc,
                             dimvals, dimset)) {
        type_t rt = subst_dims(subst(tc, sig->ret, b, nb), dimvals, dimset);
        tc_dimocc_pop(tc);
        tc_bindings_pop(tc);
        tc_bindres_pop(tc);
        return rt;
    }
    check_task_sig_call_record_inst(tc, node, sig, b, nb, dimvals, dimset);
    /* The RETURN SHAPE resolves per instantiation: `-> Tensor[F32, [M, N]]`
     * called at [8, 4] x [4, 2] is a `Tensor[F32, [8, 2]]` in the caller, and
     * flows into whatever the caller does with it. */
    type_t rt = subst_dims(subst(tc, sig->ret, b, nb), dimvals, dimset);
    tc_dimocc_pop(tc);
    tc_bindings_pop(tc);
    tc_bindres_pop(tc);
    return rt;
}

/* The native call kind for a `str` method @p name, or -1 if `str` has no such
 * method. This is the SINGLE source of the str method set: the method-call path
 * uses it to rewrite `s.upper()` into the native `upper` call, and the
 * free-call path uses it to REJECT a bare `upper(s)` — the two surfaces cannot
 * drift because both read this one table. Each name is a type-specific string
 * operation (no universal/dunder meaning); len/str/int/float/ord/chr are NOT
 * here — they stay free functions (the API-shape decision). */
int
str_method_kind(const char *name, uint32_t len)
{
    static const struct {
        const char *name;
        velo_ast_call_kind_t kind;
    } methods[] = {
        {"upper", VELO_AST_CALL_BUILTIN_UPPER},
        {"lower", VELO_AST_CALL_BUILTIN_LOWER},
        {"strip", VELO_AST_CALL_BUILTIN_STRIP},
        {"lstrip", VELO_AST_CALL_BUILTIN_LSTRIP},
        {"rstrip", VELO_AST_CALL_BUILTIN_RSTRIP},
        {"removeprefix", VELO_AST_CALL_BUILTIN_REMOVEPREFIX},
        {"removesuffix", VELO_AST_CALL_BUILTIN_REMOVESUFFIX},
        {"title", VELO_AST_CALL_BUILTIN_TITLE},
        {"capitalize", VELO_AST_CALL_BUILTIN_CAPITALIZE},
        {"swapcase", VELO_AST_CALL_BUILTIN_SWAPCASE},
        {"islower", VELO_AST_CALL_BUILTIN_ISLOWER},
        {"isupper", VELO_AST_CALL_BUILTIN_ISUPPER},
        {"ljust", VELO_AST_CALL_BUILTIN_LJUST},
        {"rjust", VELO_AST_CALL_BUILTIN_RJUST},
        {"center", VELO_AST_CALL_BUILTIN_CENTER},
        {"zfill", VELO_AST_CALL_BUILTIN_ZFILL},
        {"find", VELO_AST_CALL_BUILTIN_FIND},
        {"rfind", VELO_AST_CALL_BUILTIN_RFIND},
        {"count", VELO_AST_CALL_BUILTIN_COUNT},
        {"index", VELO_AST_CALL_BUILTIN_INDEX},
        {"rindex", VELO_AST_CALL_BUILTIN_RINDEX},
        {"replace", VELO_AST_CALL_BUILTIN_REPLACE},
        {"startswith", VELO_AST_CALL_BUILTIN_STARTSWITH},
        {"endswith", VELO_AST_CALL_BUILTIN_ENDSWITH},
        {"isdigit", VELO_AST_CALL_BUILTIN_ISDIGIT},
        {"isalpha", VELO_AST_CALL_BUILTIN_ISALPHA},
        {"isalnum", VELO_AST_CALL_BUILTIN_ISALNUM},
        {"isspace", VELO_AST_CALL_BUILTIN_ISSPACE},
        {"join", VELO_AST_CALL_BUILTIN_JOIN},
    };
    for (size_t i = 0; i < sizeof methods / sizeof methods[0]; i++) {
        if (len == strlen(methods[i].name) &&
            memcmp(name, methods[i].name, len) == 0) {
            return (int)methods[i].kind;
        }
    }
    return -1;
}

/* The native call kind for a `char` method @p name, or -1. A char carries only
 * the CLASSIFICATION methods (isdigit/…), which share their native and their
 * VELO_AST_CALL_BUILTIN_* kind with the str methods of the same name — the one
 * native dispatches on the receiver's runtime type (str bytes vs char code
 * point), and the C backend picks velo_cgchar_* vs velo_cgstr_* by the
 * receiver's static type. char has no upper()/find()/chars(), so this is a
 * strict subset of str_method_kind, kept as its own table so a char method set
 * is stated once. */
int
char_method_kind(const char *name, uint32_t len)
{
    static const struct {
        const char *name;
        velo_ast_call_kind_t kind;
    } methods[] = {
        {"isdigit", VELO_AST_CALL_BUILTIN_ISDIGIT},
        {"isalpha", VELO_AST_CALL_BUILTIN_ISALPHA},
        {"isalnum", VELO_AST_CALL_BUILTIN_ISALNUM},
        {"isspace", VELO_AST_CALL_BUILTIN_ISSPACE},
    };
    for (size_t i = 0; i < sizeof methods / sizeof methods[0]; i++) {
        if (len == strlen(methods[i].name) &&
            memcmp(name, methods[i].name, len) == 0) {
            return (int)methods[i].kind;
        }
    }
    return -1;
}

/* Rewrite a method call `recv.m(args)` in place into the free-function form
 * `m(recv, args)`: splice the receiver in as arg 0 and turn the callee ATTR
 * into an IDENT `m`. Marks the CALL (node->flag) as a rewritten method, not a
 * user free call — the AST is shared and re-checked (the front end checks it,
 * then each backend re-checks), and after this it reads as the free form the
 * free-call path rejects; the flag makes that path skip a rewritten node, so
 * the rewrite is idempotent under re-check (backends never read a CALL's flag,
 * and velo_ast_clone carries it, so an instantiated clone stays marked).
 * Returns false (and reports OOM) if the splice cannot grow the arg list. */
bool
splice_method_receiver(tc_t *tc, velo_ast_node_t *node, type_t recv_type)
{
    velo_ast_node_t *attr = node->a; /* ATTR(base=recv, text=method name) */
    velo_ast_node_t *recv = attr->a; /* the receiver expression */
    /* Splice BEFORE detaching, so an OOM leaves the tree intact (attr still
     * owns recv) for velo_ast_free to reclaim. */
    if (!ast_items_prepend(&node->items, recv)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    attr->a = NULL; /* recv now lives in items[0], not the ATTR */
    attr->kind =
        VELO_AST_IDENT; /* the callee is now a bare free-function name */
    velo_ast_pin_builtin_callee(attr); /* a local `split` etc. */
    node->flag = true;
    /* The caller typed the receiver: the free-form call reads it armed. */
    tc_arm_checked_arg(tc, recv, recv_type);
    return true;
}

/* Rewrite a built-in-type method call `recv.m(args)` into the free-function
 * native form the backends already lower, tag the native call kind, and check
 * it. The caller already typed the receiver as @p recv, which the native call
 * reuses (tc_arm_checked_arg). Returns the native's result type (via
 * check_native_call), or TY_ANY on OOM. */
type_t
rewrite_builtin_method(tc_t *tc, velo_ast_node_t *node, int kind, type_t recv)
{
    int nat = velo_lang_native_find(node->a->text, node->a->text_len);
    if (nat < 0) {
        /* str_method_kind and the native registry must agree; a name in one but
         * not the other is a build-time inconsistency, not a user error. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: '%.*s' has no native", (int)node->a->text_len,
                node->a->text);
        return scalar(TY_ANY);
    }
    if (!splice_method_receiver(tc, node, recv)) {
        return scalar(TY_ANY);
    }
    record_call_kind(tc, node, (velo_ast_call_kind_t)kind);
    return check_native_call(tc, node, velo_lang_native_at(nat));
}

/* Defined with the meta layer's folds below; read by the explicit
 * generic-instantiation resolver. */
/* fold_generic_value_arg is declared far above this block: `Array[F32, 8]`'s
 * length folds through the same ONE evaluator, and that arm sits earlier in
 * the file than this group does. */

/* `for x in <struct>` / `[… for x in <struct>]` — the ITERATION protocol.
 *
 * A struct with an `__iter__` (derived by `@derive[iter]`, or hand-written) is
 * iterable: reshape the iterable expression into `<expr>.__iter__()` and let
 * ordinary list iteration take over from there. No backend learns what
 * `__iter__` is — both walk a plain list, exactly as they already do for
 * `for x in obj.rows()`.
 *
 * @p slot is the iterable's OWNING pointer (a FOR's `b`, a comprehension's
 * `c`), rewritten in place. Returns the element type to bind the loop variable
 * to, and reports a non-iterable through @p what like `iter_elem_type` does.
 * @p allow_chan is threaded straight to `iter_elem_type` — see its own doc;
 * a struct's `__iter__` return is never a channel by construction (a channel
 * has no such method), so it only ever matters on the pass-through arms.
 *
 * An iterable that is itself an UNCONSTRAINED empty literal (`for v in []`,
 * `[x for x in {}]`, `set()`) is refused here, the one choke point every
 * iteration passes (DEC-753-1 (b)): its element type is the
 * bottom element, so the binder would have no type -- the same refusal
 * `xs = []` gets. The same test by TYPE then catches a non-literal with no
 * element type (`[][:]`, `{}.keys()`). An empty literal with a type from
 * context is not a literal at this point (a typed name, an annotated
 * binding).
 *
 * Idempotent across the recording re-check: afterwards the iterable is a CALL
 * yielding a list, not a struct, so the struct branch never fires twice.
 */
type_t
iter_elem_via_dunder(tc_t *tc, velo_ast_node_t **slot, type_t it,
                     const velo_ast_node_t *at, const char *what,
                     bool allow_chan)
{
    if (fail_unnamed_empty_iterable(tc, *slot)) {
        return scalar(TY_ANY);
    }
    if (it.kind == TY_SHARED_LIST) {
        /* One snapshot, iterated as the plain List copied out of it. */
        it = tc_shared_snapshot_slot(tc, slot, at, it, "iteration");
        if (it.kind == TY_ANY) {
            return it;
        }
    } else if (tc_kind_is_shared(it.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "iterating %s is not supported yet", tn(it));
        return scalar(TY_ANY);
    }
    /* The same refusal by TYPE: an iterable that is not a
     * literal but still has no element type (`[][:]`, `{}.keys()`,
     * `set([])`, a join of two empty literals). Recording pass only: mid
     * fixpoint an unknown element is stored NULL too. */
    if (tc->types != NULL && !tc->failed &&
        (((it.kind == TY_LIST || it.kind == TY_SET) && it.elem == NULL) ||
         (it.kind == TY_DICT && it.key == NULL))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "an empty %s needs a type annotation: this iterable has no "
                "element type to bind the loop variable to (name the "
                "container's type first)",
                it.kind == TY_DICT ? "dict"
                                   : (it.kind == TY_SET ? "set" : "list"));
        return scalar(TY_ANY);
    }
    if (it.kind != TY_STRUCT || it.sdecl == NULL) {
        return iter_elem_type(tc, it, at, what, allow_chan);
    }
    /* A `__next__` struct is iterated by a `for` only (check_for_stmt): its
     * call may park, which a comprehension's element walk cannot. */
    if (method_lookup(it.sdecl, "__next__", 8) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a comprehension cannot iterate '%.*s': its __next__ may "
                "park; write a for loop",
                (int)it.sdecl->text_len, it.sdecl->text);
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *m = method_lookup(it.sdecl, "__iter__", 8);
    if (m == NULL) {
        return iter_elem_type(tc, it, at, what, allow_chan);
    }
    if (tc->quiet) {
        /* The provisional pass must not mutate the tree. It still needs the
         * element type, so READ it off `__iter__`'s declared return annotation
         * — resolved in the module that declared the method, the way
         * tc_field_type resolves a field's. That is the same answer the rewrite
         * below produces, so nothing is guessed and no inference depends on
         * which pass ran first. */
        uint16_t saved_mod = tc->cur_mod;
        tc->cur_mod = m->mod_id;
        type_t rt = ty_from_annotation(tc, m->a);
        tc->cur_mod = saved_mod;
        return iter_elem_type(tc, rt, at, what, allow_chan);
    }
    const char *name =
        velo_ast_own_text((velo_ast_node_t *)tc->program, "__iter__", 8);
    velo_ast_node_t *call =
        name != NULL ? derive_method_call(at, *slot, name, 8, NULL, true)
                     : NULL;
    if (call == NULL) {
        if (name != NULL) {
            *slot = NULL; /* derive_method_call freed the receiver */
        }
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return scalar(TY_ANY);
    }
    *slot = call;
    return iter_elem_type(tc, check_expr(tc, call), at, what, allow_chan);
}

/* Rewrite `len(x)` where x is a struct with a `__len__` method into the method
 * call `x.__len__()`. The dunder protocol lets a user struct
 * back the universal `len()` — turning it into an ordinary method call both
 * backends already lower, so no backend sees the dunder (mirrors the __eq__
 * rewrite). The CALL node is reshaped in place. */
type_t
rewrite_len_dunder(tc_t *tc, velo_ast_node_t *node)
{
    velo_ast_node_t *recv = node->items.items[0];
    const char *name =
        velo_ast_own_text((velo_ast_node_t *)tc->program, "__len__", 7);
    velo_ast_node_t *attr = derive_named(VELO_AST_ATTR, node, name, 7);
    if (name == NULL || attr == NULL) {
        free(attr);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    attr->a = recv;         /* base = the arg (its sole owner now) */
    node->items.count = 0;  /* detach recv from the arg list */
    velo_ast_free(node->a); /* the old callee IDENT `len` */
    node->a = attr;         /* callee is now `recv.__len__` */
    node->aux = -1;
    return check_call(tc, node); /* resolves as a struct method call */
}

/* Reshape @p node (already stripped: its recv and args saved out and its
 * pointers to them cleared) into the method CALL `recv.<dunder>(args...)` and
 * re-check it.
 *
 * @p args / @p nargs carry ZERO, one or two arguments, which is the whole
 * arity range the dunder protocol needs and the reason this takes a list
 * rather than a single node:
 *   0 — `-x` -> `x.__neg__()`                       (UNARY, DN3)
 *   1 — `x in obj` -> `obj.__contains__(x)`         (BINARY)
 *       `obj[i]`   -> `obj.__getitem__(i)`          (INDEX)
 *   2 — `obj[i] = v` -> `obj.__setitem__(i, v)`     (ASSIGN stmt, DN3)
 * A zero-arity caller passes nargs 0 and never enters the append loop; there
 * is no NULL-slot skip, deliberately. Such a skip would turn a caller that
 * accidentally passed NULL into a SHORTER CALL rather than a diagnostic — a
 * silent arity change, which check_call would then report against the wrong
 * thing. No caller passes NULL today, so the loop simply requires non-NULL.
 *
 * OWNERSHIP on the failure paths is the sharp edge: this function owns @p recv
 * and every @p args entry the moment it is called, so each early return frees
 * them — a caller that has already cleared its own pointers cannot. */
type_t
build_dunder_call(tc_t *tc, velo_ast_node_t *node, velo_ast_node_t *recv,
                  velo_ast_node_t **args, size_t nargs, const char *dunder,
                  uint32_t dlen, const type_t *recv_t, const type_t *arg_t)
{
    assert(dunder_is_dispatched(dunder, dlen)); /* a row in g_dunders */
    const char *name =
        velo_ast_own_text((velo_ast_node_t *)tc->program, dunder, dlen);
    velo_ast_node_t *attr = derive_named(VELO_AST_ATTR, node, name, dlen);
    if (name == NULL || attr == NULL) {
        free(attr);
        velo_ast_free(recv);
        for (size_t i = 0; i < nargs; i++) {
            velo_ast_free(args[i]);
        }
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    attr->a = recv;
    node->kind = VELO_AST_CALL;
    node->op = 0;
    node->aux = -1;
    node->a = attr;
    node->items.count = 0;
    for (size_t i = 0; i < nargs; i++) {
        if (!ast_items_append(&node->items, args[i])) {
            /* The already-appended entries belong to node->items now and are
             * freed with it; only the rest are still ours. */
            for (size_t k = i; k < nargs; k++) {
                velo_ast_free(args[k]);
            }
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
    }
    /* The synthesized CALL is checked through check_call directly, never
     * through check_expr's recording wrapper, so stamp its type HERE for
     * every desugar: a single-pass consumer -- the VM
     * compiler's result-kind row and pop width for the call (an expression
     * statement's `obj[i] = v` pops the `-> None` as one slot) -- reads it;
     * a re-check re-stamps it anyway. */
    const size_t mark = tc->narmed;
    if (recv_t != NULL) {
        tc_arm_checked_arg(tc, recv, *recv_t);
    }
    if (arg_t != NULL && nargs > 0) {
        tc_arm_checked_arg(tc, node->items.items[0], *arg_t);
    }
    type_t ret = check_call(tc, node);
    tc->narmed = mark;
    record_node_type(tc, node, ret);
    return ret;
}

/* Does the program declare a struct named `RefineError` that is NOT the ambient
 * one? (The same test ambient_error_decl makes before it reserves the name.)
 *
 * A CONSTRUCTOR IS NOT MINTED WHEN IT WOULD RESERVE A NAME THE USER OWNS.
 * Resolving a minted `-> <Refine> ! RefineError` is what synthesizes the
 * ambient struct, and synthesizing it REJECTS a user struct of that name — so
 * a mint the pre-scan makes speculatively could reject a program that never
 * constructs anything. Measured: renaming one LOCAL VARIABLE (to a name that
 * shadows a refinement and carries an `of` method) flipped a compiling program
 * into a rejected one. The conflict is real when a `.of` is real, so it is
 * reported at the CALL SITE instead — where the user asked for the thing that
 * needs the name. */
bool
user_owns_refine_error(const tc_t *tc)
{
    /* The ambient decl is appended AFTER every user decl, so a user struct of
     * the name, when there is one, is the first the struct index answers. */
    const velo_ast_node_t *d = struct_lookup_any(tc, "RefineError", 11);
    return d != NULL && !(d->prog_owned && d->op == VELO_TOK_KW_ERROR);
}

/* Resolve the BASE of a dotted callee to a refinement DECLARATION, or NULL.
 * Two spellings reach here — a bare `Pos.of(v)`
 * (including a refinement imported `from m import Pos`) and a dotted
 * `m.Pos.of(v)` — and both resolve, because the constructor is one per
 * DECLARATION: two spellings of the same refinement are the same task.
 *
 * A LOCAL SHADOWS THE TYPE NAME, so a bare base that is a bound name is not a
 * refinement reference at all — the same sym_find test the module-call and
 * enum-member arms make, for the same reason. */
const velo_ast_node_t *
refine_of_target(tc_t *tc, const velo_ast_node_t *callee)
{
    const velo_ast_node_t *b = callee->a;
    if (b == NULL) {
        return NULL;
    }
    if (b->kind == VELO_AST_IDENT &&
        sym_find(tc, b->text, b->text_len) == NULL) {
        return refine_lookup(tc, b->text, b->text_len);
    }
    if (b->kind == VELO_AST_ATTR) {
        int mmod = tc_module_base(tc, b->a);
        if (mmod >= 0) {
            return module_member_refine(tc, mmod, b->text, b->text_len);
        }
    }
    return NULL;
}

/* `<Refine>.of(v)` — the refinement CONSTRUCTOR, typed
 * `<Refine> ! RefineError`: the way to make a refined value from one that is
 * not being matched, and the form that lets a caller PROPAGATE the failure
 * with `!` instead of branching on it.
 *
 * IT IS A CALL OF A SYNTHESIZED TASK, and the rewrite happens here: the callee
 * ATTR becomes a plain IDENT naming the task mint_ctor_pass injected, and
 * the ordinary call machinery does the rest. So no backend learns that `.of`
 * exists — the same expand-it-away answer slice 2 gave the pattern form, and
 * for the same reason (a type name is not a value, so every other route would
 * need a new node kind that ~33 existing switch sites would have to grow an
 * arm for, unhelped by a compiler this build runs without -Wall).
 *
 * THE ARGUMENT IS CHECKED HERE rather than left to the rewritten call, so the
 * diagnostic names `Pos.of` and the base type the user wrote. The rewritten
 * call re-checks it — the same double-check the `str(<enum>)` rewrite makes,
 * and harmless for the same reason (no expression-level accumulating
 * diagnostics) — but its message would name the MINTED lexeme, which is
 * nothing the user can see or spell. */
type_t
check_refine_of_call(tc_t *tc, const velo_ast_node_t *node,
                     velo_ast_node_t *callee, const velo_ast_node_t *ref)
{
    if (ref->mod_id != tc->cur_mod &&
        velo_ast_name_is_private(ref->text, ref->text_len) &&
        !velo_ast_private_reaches(tc->program, ref->mod_id, tc->cur_mod)) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                "'%.*s' is private to its module", (int)ref->text_len,
                ref->text);
        return scalar(TY_ANY);
    }
    if (!name_eq(callee, "of")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' is a refinement type and has no '%.*s' — its one "
                "constructor is '%.*s.of(v)'",
                (int)ref->text_len, ref->text, (int)callee->text_len,
                callee->text, (int)ref->text_len, ref->text);
        return scalar(TY_ANY);
    }
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.of' takes exactly one argument, got %zu",
                (int)ref->text_len, ref->text, node->items.count);
        return scalar(TY_ANY);
    }
    /* The base is named from the module that DECLARED the refinement, so it
     * resolves in that module's scope — the same rule the predicate pass and
     * build_task_sig apply to a declaration's own annotations. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = ref->mod_id;
    type_t base = ty_from_annotation(tc, ref->a);
    tc->cur_mod = saved_mod;
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    /* The CANDIDATE is a base value, exactly as `self` is inside the predicate
     * (slice 1): it is not known to satisfy anything yet — that is what the
     * call is about to decide. */
    base.refine = NULL;
    type_t at = check_expr(tc, node->items.items[0]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    if (!assignable(at, base)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "'%.*s.of' expects %s, got %s", (int)ref->text_len, ref->text,
                tn(base), tn(at));
        return scalar(TY_ANY);
    }
    const char *minted = refine_of_task_lex(tc, ref);
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    /* mint_ctor_pass injects one constructor per refinement any `.of`
     * NAMES, before Pass 1 collects signatures — so by the time a body is
     * checked the task exists. Assert on the real predicate FIRST and report
     * after it: written the other way the assert is dead under a caller that
     * reads the failure, and under NDEBUG a missing signature must still be a
     * diagnostic rather than a NULL deref (the park-count precedent). */
    if (sig == NULL && user_owns_refine_error(tc)) {
        /* The one REACHABLE miss, and the reason it is reported here rather
         * than at the struct: the name only has to belong to the builtin
         * surface when something actually constructs a refinement. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.of' returns '%.*s ! RefineError', but this program "
                "declares a struct named 'RefineError' — rename it",
                (int)ref->text_len, ref->text, (int)ref->text_len, ref->text);
        return scalar(TY_ANY);
    }
    assert(sig != NULL);
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.of' has no constructor task", (int)ref->text_len,
                ref->text);
        return scalar(TY_ANY);
    }
    /* CLAIMED: this constructor is reachable, so the post-pass must keep it.
     * Marking it HERE — at the one site that resolves a `.of` — is what makes
     * "used" mean resolved-with-full-scope rather than found-by-the-pre-scan,
     * which is the whole difference between the two (a local of the same name
     * shadows the type here and not there). */
    {
        int row = tc_refine_ctor_find(tc, sig->decl, true);
        if (row >= 0) {
            tc->refine_ctors[row].used = true;
        }
    }
    /* THE REWRITE, in place: the ATTR becomes the IDENT of the minted task.
     * Its base subtree (`Pos`, or `m.Pos`) is orphaned into the PROGRAM's
     * expansion pool rather than freed — a recorded reference may still point
     * at it, which is the answer every splice in this file gives; an own()
     * failure under OOM leaks it and continues, as fold_const_ref's does.
     *
     * It is also what makes this IDEMPOTENT across the check-twice path (the
     * VM-oracle-then-codegen route re-checks one AST): a second check sees an
     * IDENT callee, never re-enters this arm, and resolves the task by name.
     * The callee keeps the type it was written on (`Pos` of `Pos.of`) for the
     * compiler queries. */
    callee->named_decl = ref;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, callee->a)) {
        /* fall through: the orphan leaks under OOM, the rewrite still stands */
    }
    callee->a = NULL;
    callee->kind = VELO_AST_IDENT;
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1; /* an ATTR's tag (enum/module member) must not survive */
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}

/* `f[8](a)` / `fill[int, 8](x)` — an EXPLICIT generic instantiation at a call
 * site. @p idx is the INDEX node standing in the callee slot;
 * its base names generic task @p sig.
 *
 * THE LIST IS FULL AND POSITIONAL: one argument per `[…]` parameter, in
 * declaration order, a TYPE at each type-parameter position and a constant int
 * expression at each value-parameter position. That is the strict rule, chosen
 * because it can be loosened later and a looser one cannot be tightened: a
 * values-only list (`fill[8]` for `fill[T, N: int]`) is refused today and could
 * become legal without breaking anything written against this. It also means
 * the bracket is never AMBIGUOUS — the declaration says which position is
 * which, so a type and an expression never have to be told apart by shape.
 *
 * A task with only TYPE parameters is refused outright: those are inferred, and
 * inference stays their only mechanism in T1.
 *
 * Each value argument folds through the ONE constant evaluator (try_fold_int,
 * reached after check_expr has folded any `const` reference into its literal),
 * so `f[4 + 4]` and `f[8]` are the same instantiation — clone identity keys on
 * the folded value (garg_same). */
type_t
check_generic_inst_call(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *idx, const tc_sig_t *sig)
{
    const velo_ast_node_t *callee = idx->a;
    const velo_ast_node_t *decl = sig->decl;
    const velo_ast_node_t *params = decl->c;
    uint32_t cn_len = 0;
    const char *cname = decl_name(decl, &cn_len);
    if (!decl_has_value_tparams(decl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, idx,
                "generic task '%.*s' takes only TYPE parameters, and those are "
                "inferred from the call's arguments — write '%.*s(…)' without "
                "the '[…]'",
                (int)cn_len, cname, (int)cn_len, cname);
        return scalar(TY_ANY);
    }
    size_t nargs = 1 + idx->items.count;
    if (nargs != params->items.count) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, idx,
                "'%.*s' takes %zu generic argument%s, got %zu — a "
                "const-generic task takes its WHOLE '[…]' list, in "
                "declaration order",
                (int)cn_len, cname, params->items.count,
                params->items.count == 1 ? "" : "s", nargs);
        return scalar(TY_ANY);
    }
    if (nargs > TC_MAX_PARAMS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, idx,
                "'%.*s' has too many generic parameters (at most %d)",
                (int)cn_len, cname, TC_MAX_PARAMS);
        return scalar(TY_ANY);
    }
    /* args comes from tc's garg-scratch pool. */
    tc_garg_t *args = tc_gargs_push(tc);
    if (args == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    for (size_t k = 0; k < nargs; k++) {
        const velo_ast_node_t *p = params->items.items[k];
        const velo_ast_node_t *a = k == 0 ? idx->b : idx->items.items[k - 1];
        if (a == NULL) {
            tc_gargs_pop(tc);
            return scalar(TY_ANY); /* a parse failure already reported */
        }
        if (tparam_is_value(p)) {
            /* A TYPE written where a VALUE belongs. Told by SHAPE before
             * anything is resolved, because check_expr on `int` reports
             * "unbound name 'int'" — true, and useless. */
            if (a->kind == VELO_AST_IDENT &&
                sym_find(tc, a->text, a->text_len) == NULL &&
                const_lookup(tc, a->text, a->text_len) == NULL &&
                (is_builtin_type_name(a->text, a->text_len) ||
                 struct_lookup(tc, a->text, a->text_len) != NULL ||
                 enum_lookup(tc, a->text, a->text_len) != NULL)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "'%.*s' of '%.*s' is a const-generic VALUE parameter "
                        "('%.*s: int'), so its argument is a constant int — "
                        "'%.*s' is a type",
                        (int)p->text_len, p->text, (int)cn_len, cname,
                        (int)p->text_len, p->text, (int)a->text_len, a->text);
                tc_gargs_pop(tc);
                return scalar(TY_ANY);
            }
            type_t at = check_expr(tc, a);
            if (tc->failed) {
                tc_gargs_pop(tc);
                return scalar(TY_ANY);
            }
            if (at.kind != TY_INT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "the value argument for '%.*s' of '%.*s' must be an "
                        "int, got %s",
                        (int)p->text_len, p->text, (int)cn_len, cname, tn(at));
                tc_gargs_pop(tc);
                return scalar(TY_ANY);
            }
            int64_t v = 0;
            /* check_expr above has already folded a `const` reference into its
             * literal, so the ONE evaluator sees a constant expression here or
             * the argument genuinely is not one. */
            if (!fold_generic_value_arg(tc, a, &v)) {
                if (!tc->failed) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                            "the value argument for '%.*s' of '%.*s' must fold "
                            "to a compile-time int constant (a literal, a "
                            "`const`, or arithmetic over them)",
                            (int)p->text_len, p->text, (int)cn_len, cname);
                }
                tc_gargs_pop(tc);
                return scalar(TY_ANY);
            }
            args[k] =
                (tc_garg_t){.ty = scalar(TY_INT), .val = v, .is_value = true};
            continue;
        }
        /* A TYPE parameter's argument. A literal is the value-where-type
         * mistake, and it is worth its own message for the same reason as its
         * mirror above. */
        if (a->kind == VELO_AST_INT || a->kind == VELO_AST_FLOAT ||
            a->kind == VELO_AST_STRING || a->kind == VELO_AST_CHAR ||
            a->kind == VELO_AST_BYTES || a->kind == VELO_AST_BOOL ||
            (a->kind == VELO_AST_UNARY && a->op == VELO_TOK_MINUS)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "'%.*s' of '%.*s' is a TYPE parameter, so its argument is "
                    "a type; declare it '%.*s: int' if a const-generic value "
                    "is what was meant",
                    (int)p->text_len, p->text, (int)cn_len, cname,
                    (int)p->text_len, p->text);
            tc_gargs_pop(tc);
            return scalar(TY_ANY);
        }
        type_t t;
        if (!fold_type_expr(tc, a, &t,
                            "an explicit generic argument must name a type")) {
            tc_gargs_pop(tc);
            return scalar(TY_ANY);
        }
        /* CONCRETE ONLY in T1 — the BELT. The sharp refusal is
         * check_generic_args_concrete, on the declaration, which is where a
         * TASK's body can be reached before it is cloned; this catches a
         * var-bearing spelling resolved under any other tparam_scope (a struct
         * method's, say) and keeps the rule stated where it is applied. */
        if (type_has_var(&t)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "an explicit generic argument must be a CONCRETE type: "
                    "'%s' names a type parameter of the enclosing generic",
                    tn(t));
            tc_gargs_pop(tc);
            return scalar(TY_ANY);
        }
        args[k] = (tc_garg_t){.ty = t, .val = 0, .is_value = false};
    }
    tc_gargs_pop(tc);
    return check_task_sig_call(tc, node, callee, sig, args, (int)nargs);
}

/* Move the type-argument expressions of INDEX callee @p idx into @p node's
 * `spelled_args` and make the callee the plain name, so every later reader
 * (the second check, both backends) sees `Box(3)` and the checker reads the
 * spelled arguments back as the expectation. The detached nodes belong to the
 * program's pool from here on. False under OOM, tree and pool untouched. */
static bool
ctor_callee_to_plain(tc_t *tc, const velo_ast_node_t *node,
                     const velo_ast_node_t *idx)
{
    velo_ast_node_t *call = (velo_ast_node_t *)node;
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    velo_ast_node_t *iv = (velo_ast_node_t *)idx;
    velo_ast_list_t args = {0};
    if (!ast_items_append(&args, iv->b)) {
        return false;
    }
    for (size_t k = 0; k < idx->items.count; k++) {
        if (!ast_items_append(&args, idx->items.items[k])) {
            free((void *)args.items);
            return false;
        }
    }
    size_t pooled = prog->owned.count;
    bool owned = true;
    for (size_t k = 0; k < args.count && owned; k++) {
        owned = velo_ast_own(prog, args.items[k]);
    }
    owned = owned && velo_ast_own(prog, iv);
    if (!owned) {
        prog->owned.count = pooled; /* nothing of ours stays in the pool */
        free((void *)args.items);
        return false;
    }
    for (size_t k = 0; k < args.count; k++) {
        args.items[k]->prog_owned = true;
    }
    free((void *)call->spelled_args.items);
    call->spelled_args = args;
    call->a = iv->a;
    iv->prog_owned = true;
    iv->a = NULL;
    iv->b = NULL;
    free((void *)iv->items.items);
    iv->items = (velo_ast_list_t){0};
    return true;
}

/* `Box[int](3)` / `Pair[int, str](1, "x")` -- a generic struct constructed
 * with its type arguments spelled; @p node's callee is either the INDEX, or
 * (re-check, after ctor_callee_to_plain) the name with the arguments in
 * `spelled_args`.
 *
 * The bracket resolves as the annotation `Box[int]` does, and that type is
 * the constructor's EXPECTED type (the one `b: Box[int] = Box(3)` supplies):
 * it binds a parameter no argument fixes, and a construction that infers a
 * different instantiation is refused as the annotated binding refuses it. */
type_t
check_generic_struct_ctor_call(tc_t *tc, const velo_ast_node_t *node,
                               const velo_ast_node_t *sdecl)
{
    velo_ast_node_t view = {0};
    const velo_ast_node_t *idx = node->a;
    if (idx->kind != VELO_AST_INDEX) {
        view.kind = VELO_AST_INDEX;
        view.line = node->line;
        view.col = node->col;
        view.a = node->a;
        view.b = node->spelled_args.items[0];
        view.items.items = node->spelled_args.items + 1;
        view.items.count = node->spelled_args.count - 1;
        idx = &view;
    }
    size_t nargs = 1 + idx->items.count;
    if (nargs != sdecl->c->items.count) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, idx,
                "generic struct '%.*s' takes %zu type argument%s, got %zu",
                (int)sdecl->text_len, sdecl->text, sdecl->c->items.count,
                sdecl->c->items.count == 1 ? "" : "s", nargs);
        return scalar(TY_ANY);
    }
    type_t want;
    if (!fold_type_expr(tc, idx, &want,
                        "an explicit generic argument must name a type")) {
        return scalar(TY_ANY);
    }
    if (want.kind != TY_STRUCT || want.sdecl != sdecl) {
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, idx,
                    "'%.*s' with these arguments is not a struct type",
                    (int)sdecl->text_len, sdecl->text);
        }
        return scalar(TY_ANY);
    }
    if (idx == node->a && !type_has_var(&want) &&
        !ctor_callee_to_plain(tc, node, idx)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    record_call_kind(tc, node, VELO_AST_CALL_STRUCT_CTOR);
    record_resolved_decl(tc, node, sdecl);
    const velo_ast_node_t *saved_node = tc->ctor_expect_node;
    type_t saved_t = tc->ctor_expect;
    tc->ctor_expect_node = node;
    tc->ctor_expect = want;
    type_t got = check_struct_ctor(tc, node, sdecl);
    tc->ctor_expect_node = saved_node;
    tc->ctor_expect = saved_t;
    if (!tc->failed && !type_has_var(&want) && !assignable(got, want)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "cannot construct %s from these arguments: they make %s",
                tn(want), tc_a(tn(got)));
        return want;
    }
    return got;
}
