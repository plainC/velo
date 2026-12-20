/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_refine.c
 * @brief Checker: refinement-type constructors, conversions and invariant
 * checks.
 *
 * The `.of` constructor and base-to-refined conversions synthesized for a
 * refinement type, folding an invariant at a construction site, and the
 * constructor/conversion call checks.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/mangle.h" /* the joint a mono clone's name is built on */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

/* `match <arg>:` + `case <Name> as <ok>: return <ok>` — the TEST half of a
 * refinement's `.of` constructor, written as slice 2's narrowing form. NULL on
 * OOM, with nothing left linked. */
static velo_ast_node_t *
derive_refine_match(const velo_ast_node_t *ref, const char *arg_lex,
                    uint32_t arg_len, const char *ok_lex, uint32_t ok_len)
{
    velo_ast_node_t *ty =
        derive_named(VELO_AST_TYPE, ref, ref->text, ref->text_len);
    velo_ast_node_t *pat = derive_named(VELO_AST_PATTERN, ref, ok_lex, ok_len);
    velo_ast_node_t *arm_body = derive_node(VELO_AST_BLOCK, ref);
    velo_ast_node_t *ret =
        derive_return(ref, derive_ident(ref, ok_lex, ok_len));
    velo_ast_node_t *arm = derive_node(VELO_AST_MATCH_CASE, ref);
    velo_ast_node_t *mat = derive_node(VELO_AST_MATCH, ref);
    velo_ast_node_t *subj = derive_ident(ref, arg_lex, arg_len);
    if (ty == NULL || pat == NULL || arm_body == NULL || ret == NULL ||
        arm == NULL || mat == NULL || subj == NULL) {
        velo_ast_free(ty);
        velo_ast_free(pat);
        velo_ast_free(arm_body);
        velo_ast_free(ret);
        velo_ast_free(arm);
        velo_ast_free(mat);
        velo_ast_free(subj);
        return NULL;
    }
    /* THE DEEPEST APPEND FIRST, while everything else is still unlinked: its
     * failure arm then frees a flat list of roots, which is both obviously
     * correct and what the static analyzer can follow (derive_stmt frees the
     * node it could not take, so `ret` is not in that list). */
    if (!derive_stmt(arm_body, ret)) {
        velo_ast_free(ty);
        velo_ast_free(pat);
        velo_ast_free(arm_body);
        velo_ast_free(arm);
        velo_ast_free(mat);
        velo_ast_free(subj);
        return NULL;
    }
    pat->aux = VELO_AST_PAT_REFINE;
    pat->a = ty;
    arm->a = pat;
    arm->c = arm_body;
    mat->a = subj;
    /* Now one root: a failed append frees `arm` and its subtree, and `mat`
     * still owns `subj`. */
    if (!derive_stmt(mat, arm)) {
        velo_ast_free(mat);
        return NULL;
    }
    return mat;
}

/* Is @p d a constructor task a mint names: `<decl>___I___of<mod>` or
 * `<decl>___I___new<mod>` (velo_mangle_derived_task)? The joint cannot be
 * lexed from source, so only a mint writes one. */
static bool
is_minted_ctor_task(const velo_ast_node_t *d)
{
    if (d->kind != VELO_AST_TASK_DECL || d->text == NULL) {
        return false;
    }
    const char *const joint = VELO_MANGLE_JOINT_INTERNAL;
    const size_t jlen = VELO_MANGLE_JOINT_INTERNAL_LEN;
    size_t end = d->text_len;
    while (end > 0 && d->text[end - 1] >= '0' && d->text[end - 1] <= '9') {
        end--;
    }
    if (end == d->text_len) {
        return false;
    }
    static const struct {
        const char *name;
        size_t len;
    } roles[] = {{"of", 2}, {"new", 3}};
    for (size_t r = 0; r < sizeof roles / sizeof roles[0]; r++) {
        size_t rlen = roles[r].len;
        if (end >= jlen + rlen &&
            memcmp(d->text + end - rlen, roles[r].name, rlen) == 0 &&
            memcmp(d->text + end - rlen - jlen, joint, jlen) == 0) {
            return true;
        }
    }
    return false;
}

/* Record whether the first @p n items (the program as mint_ctor_pass found
 * it) hold a constructor an earlier check minted: one pass over the items,
 * so a mint asks minted_task_in_items in O(1) when none does. */
static void
mint_leftovers_scan(tc_t *tc, size_t n)
{
    tc->mint_leftovers = false;
    for (size_t i = 0; i < n && !tc->mint_leftovers; i++) {
        tc->mint_leftovers = is_minted_ctor_task(tc->program->items.items[i]);
    }
}

/* Does an item already declare the task @p minted? Only a leftover of an
 * earlier check can: this pass's own mints are found by their table row
 * first (tc_refine_ctor_find). */
static bool
minted_task_in_items(const tc_t *tc, const char *minted, uint32_t mlen)
{
    if (!tc->mint_leftovers) {
        return false;
    }
    const velo_ast_node_t *prog = tc->program;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == mlen &&
            memcmp(d->text, minted, mlen) == 0) {
            return true;
        }
    }
    return false;
}

/* Build and inject refinement @p ref's `.of` CONSTRUCTOR:
 *
 *     task <Name>___I___of<mod>(v___I___arg: <base>) -> <Name> ! RefineError:
 *         match v___I___arg:
 *             case <Name> as v___I___ok:
 *                 return v___I___ok
 *         fail RefineError("<Name>", 1700)
 *
 * WRITTEN IN THE LANGUAGE, DELIBERATELY. Its body is slice 2's narrowing form,
 * so `.of` tests the predicate through the ONE mechanism that already exists —
 * the checker's pattern splice — rather than a second copy of "how a
 * refinement is tested" that could drift from it. Nothing else learns `.of`
 * exists: the minted task is an ordinary program task, so the gate, both
 * emitters and the VM see a `match`, a `return` and a `fail` they already
 * lower (measured before a line of this was written — the hand-written
 * equivalent passes tools/parity.sh on both scalar and str bases).
 *
 * THE TWO NAMES IT BINDS ARE UNFORGEABLE, and that is not cosmetic. Slice 2
 * rejects a bound name the PREDICATE READS, because a local shadows every
 * module-level name and so a collision is a capture. With a plain `v`/`p`, a
 * user predicate mentioning a const named `p` would make the MINTED body fail
 * to compile, naming an identifier that appears in no source file. The
 * `___I___` joint cannot be lexed from source, so neither name can occur in
 * any predicate.
 *
 * IDEMPOTENT, and the TABLE SCAN below is what makes it so — two `.of` sites
 * in ONE program are the case that actually bites (planted: minting per site
 * emits two definitions of one symbol, which is C that does not compile). The
 * items lookup after it is DEFENSIVE ONLY: a reviewer instrumented it and it
 * never fires, and it cannot, because the pass is gated on `program->flag` and
 * the only run that could leave a constructor in items with an empty table is
 * a check that FAILED after minting, which no caller follows with a second
 * check. It covers that shape if a caller ever appears, and costs nothing
 * unless mint_ctor_pass found such a leftover (minted_task_in_items). */
static velo_error_code_t
synthesize_refine_of_task(tc_t *tc, const velo_ast_node_t *ref)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    if (!ctor_table_has_room(tc, 1, ref)) {
        return tc->error;
    }
    if (user_owns_refine_error(tc)) {
        return VELO_SUCCESS; /* reported at the call site, if there is one */
    }
    /* THIS check's mints, by declaration — the second and later `.of` sites of
     * one refinement stop here, before a lexeme is interned. */
    if (tc_refine_ctor_find(tc, ref, false) >= 0) {
        return VELO_SUCCESS;
    }
    const char *minted = refine_of_task_lex(tc, ref);
    if (minted == NULL) {
        goto oom;
    }
    uint32_t mlen = (uint32_t)strlen(minted);
    /* DEFENSIVE (see the header): an earlier check of the same tree would have
     * left its constructor in items with this check's table empty. No caller
     * produces that today. */
    if (minted_task_in_items(tc, minted, mlen)) {
        return VELO_SUCCESS;
    }
    {
        static const char arg_name[] = "v" VELO_MANGLE_JOINT_INTERNAL "arg";
        static const char ok_name[] = "v" VELO_MANGLE_JOINT_INTERNAL "ok";
        static const char err_name[] = "RefineError";
        static const char doc[] =
            "\"\"\"Derived: the `.of` constructor of a refinement type.\"\"\"";
        const uint32_t arg_len = (uint32_t)(sizeof(arg_name) - 1);
        const uint32_t ok_len = (uint32_t)(sizeof(ok_name) - 1);
        const uint32_t err_len = (uint32_t)(sizeof(err_name) - 1);
        const char *arg_lex = velo_ast_own_text(prog, arg_name, arg_len);
        const char *ok_lex = velo_ast_own_text(prog, ok_name, ok_len);
        const char *err_lex = velo_ast_own_text(prog, err_name, err_len);
        const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
        if (arg_lex == NULL || ok_lex == NULL || err_lex == NULL ||
            doc_lex == NULL) {
            goto oom;
        }
        velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, ref);
        velo_ast_node_t *mat =
            derive_refine_match(ref, arg_lex, arg_len, ok_lex, ok_len);
        if (body == NULL || mat == NULL) {
            velo_ast_free(body);
            velo_ast_free(mat);
            goto oom;
        }
        if (!derive_stmt(body, mat)) {
            velo_ast_free(body);
            goto oom;
        }
        /* The FALL-THROUGH is the error half: a scalar `match` needs no
         * catch-all (spike finding 8), so the arm above returns or control
         * arrives here — which is also why the task has no missing-return
         * hole to fall off. */
        velo_ast_node_t *nm = derive_string(tc, ref, ref->text, ref->text_len);
        velo_ast_node_t *cd = derive_int(tc, ref, VELO_ERROR_REFINE);
        velo_ast_node_t *call = derive_node(VELO_AST_CALL, ref);
        velo_ast_node_t *ctor =
            derive_named(VELO_AST_IDENT, ref, err_lex, err_len);
        velo_ast_node_t *fl = derive_node(VELO_AST_FAIL, ref);
        if (nm == NULL || cd == NULL || call == NULL || ctor == NULL ||
            fl == NULL) {
            velo_ast_free(nm);
            velo_ast_free(cd);
            velo_ast_free(call);
            velo_ast_free(ctor);
            velo_ast_free(fl);
            velo_ast_free(body);
            goto oom;
        }
        call->a = ctor;
        if (!derive_stmt(call, nm)) {
            velo_ast_free(cd);
            velo_ast_free(call);
            velo_ast_free(fl);
            velo_ast_free(body);
            goto oom;
        }
        if (!derive_stmt(call, cd)) {
            velo_ast_free(call);
            velo_ast_free(fl);
            velo_ast_free(body);
            goto oom;
        }
        fl->a = call;
        if (!derive_stmt(body, fl)) {
            velo_ast_free(body);
            goto oom;
        }
        /* `-> <Name> ! RefineError`. The ok half is the REFINEMENT, which is
         * what makes the value that comes out of a `match` on the result
         * usable where a `<Name>` is wanted — the whole point of the form. */
        velo_ast_node_t *ptype = velo_ast_clone(ref->a);
        velo_ast_node_t *param =
            derive_named(VELO_AST_PARAM, ref, arg_lex, arg_len);
        velo_ast_node_t *okty =
            derive_named(VELO_AST_TYPE, ref, ref->text, ref->text_len);
        velo_ast_node_t *errty =
            derive_named(VELO_AST_TYPE, ref, err_lex, err_len);
        velo_ast_node_t *eu = derive_node(VELO_AST_ERRUNION_TYPE, ref);
        velo_ast_node_t *task =
            derive_named(VELO_AST_TASK_DECL, ref, minted, mlen);
        if (ptype == NULL || param == NULL || okty == NULL || errty == NULL ||
            eu == NULL || task == NULL) {
            velo_ast_free(ptype);
            velo_ast_free(param);
            velo_ast_free(okty);
            velo_ast_free(errty);
            velo_ast_free(eu);
            velo_ast_free(task);
            velo_ast_free(body);
            goto oom;
        }
        param->aux = VELO_AST_PARAM_NORMAL;
        param->a = ptype;
        eu->a = okty;
        if (!derive_stmt(eu, errty)) {
            velo_ast_free(param);
            velo_ast_free(eu);
            velo_ast_free(task);
            velo_ast_free(body);
            goto oom;
        }
        task->a = eu;
        task->b = body;
        task->doc = doc_lex;
        task->doc_len = (uint32_t)(sizeof(doc) - 1);
        /* DERIVED, like the ambient error structs: reachable from every module
         * by its flat name through velo_ast_reachable_as, because a refinement
         * imported from another module must be constructible where it is used
         * and the minted name is not something an import list can carry. Its
         * module id still comes from the refinement (derive_node), so its own
         * annotations resolve in the scope that wrote them. */
        task->derived = true;
        if (!ast_items_append(&task->items, param)) {
            velo_ast_free(param);
            velo_ast_free(task); /* owns eu and body */
            goto oom;
        }
        if (!program_append(tc, prog, task)) {
            velo_ast_free(task);
            goto oom;
        }
        /* Own it in the expansion pool for the reason the enum-name task does:
         * the MERGED program is freed SHALLOWLY, so a decl only `items` can
         * reach would be walked by no free at all. An own() failure under OOM
         * leaks and continues — the task is already linked, so freeing it here
         * would dangle the program. NO build_task_sig: this pass runs BEFORE
         * Pass 1, which collects the signature with every other task's. */
        if (velo_ast_own(prog, task)) {
            task->prog_owned = true;
        }
        /* Recorded so drop_unused_refine_ctors can remove it again if no call
         * site turns out to resolve to it (see the table's declaration for why
         * a dead constructor is not merely dead code). */
        if (!tc_refine_ctor_add(tc, ref, task)) {
            goto oom;
        }
        return VELO_SUCCESS;
    }
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, ref, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Walk @p node for `<Refine>.of(...)` call sites and mint each named
 * refinement's constructor.
 *
 * `a`/`b`/`c`/`items` only — NOT `metas` or `actions`. Nothing there can hold
 * a `.of` today: a decorator's arguments are names and literals, and a checked
 * action's condition (`@compile_assert`) is evaluated by fold_meta_cond, which
 * refuses a call rather than routing it through check_expr (verified:
 * `@compile_assert(Pos.of(1) == 1, …)` is refused by the fold). If the meta
 * layer ever widens so that one of those lists can carry an ordinary
 * expression, THIS WALK is what has to grow with it — otherwise such a `.of`
 * reaches check_refine_of_call with no constructor minted, which is the
 * assert-then-fail path there. */
static velo_ast_visit_t
mint_refine_of_visit(const velo_ast_node_t *node, void *ctx)
{
    tc_t *tc = ctx;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->a->kind == VELO_AST_ATTR && node->a->a != NULL &&
        name_eq(node->a, "of")) {
        const velo_ast_node_t *b = node->a->a;
        const velo_ast_node_t *ref = NULL;
        if (b->kind == VELO_AST_IDENT) {
            ref = refine_lookup(tc, b->text, b->text_len);
        } else if (b->kind == VELO_AST_ATTR && b->a != NULL &&
                   b->a->kind == VELO_AST_IDENT) {
            int mmod = module_lookup(tc, b->a->text, b->a->text_len);
            if (mmod >= 0) {
                ref = module_member_refine(tc, mmod, b->text, b->text_len);
            }
        }
        if (ref != NULL && synthesize_refine_of_task(tc, ref) != VELO_SUCCESS) {
            return VELO_AST_VISIT_SKIP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
mint_refine_of_walk(tc_t *tc, const velo_ast_node_t *node)
{
    (void)velo_ast_visit(node, mint_refine_of_visit, tc);
}

/* Give every `struct X = Base where …` a CLONE of Base's field list, and fence
 * the shapes this slice does not yet check.
 *
 * BEFORE check_struct_fields, because from that point on X is an ordinary
 * struct declaration and every later pass — field validation, the constructor
 * mint, both backends — reads its `items`. Under the same `program->flag`
 * guard the other synthesis passes use: a re-check of the same tree finds the
 * fields already there.
 *
 * BASE'S METHODS DO NOT TRANSFER, and X is NOT a Base. Velo has no
 * inheritance, and inventing one here for a feature about invariants would be
 * a language decision smuggled in as an implementation detail. X is a
 * nominally distinct struct that happens to have Base's fields.
 *
 * SAME MODULE ONLY, for now. A cloned field annotation is resolved in the
 * DERIVED struct's module (check_struct_fields sets the cursor from `sd`), so
 * a base whose field types are private to its own module would resolve in the
 * wrong scope — reported as an unbound type name pointing at a line the user
 * did not write. Refusing the cross-module case says so instead, and the
 * restriction can be lifted later without breaking anything. */
void
expand_invariant_structs(tc_t *tc)
{
    for (int i = 0; i < tc->nstructs && !tc->failed; i++) {
        velo_ast_node_t *sd = (velo_ast_node_t *)tc->structs[i];
        if (struct_invariant(sd) == NULL) {
            continue;
        }
        /* THE `@extern` FENCE. An extern struct's storage belongs to C, which
         * constructs and mutates it through paths no check point of this
         * language sees — so an invariant on one would be a claim the compiler
         * cannot keep, and a body-less handle has no fields to claim anything
         * about at all. Refusing is the honest answer; it is also the fence
         * that keeps this slice's construction rewrite away from the extern
         * constructor path, which it has not been tried against. */
        if (sd->flag || has_extern_attr(sd)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                    "'%.*s' is an '@extern' struct; its storage belongs to C, "
                    "which can change it without passing any check point, so "
                    "it may not carry an invariant",
                    (int)sd->text_len, sd->text);
            return;
        }
        /* THE GENERICS FENCE. A generic struct is CLONED per instantiation,
         * and a clone's constructor, its predicate's field types and its
         * check points are all per-clone questions this slice has not
         * answered. Refusing is the honest answer until it has. */
        if (velo_ast_decl_is_generic(sd)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                    "'%.*s' is generic; a generic struct may not carry an "
                    "invariant yet",
                    (int)sd->text_len, sd->text);
            return;
        }
        const velo_ast_node_t *bt = sd->a->a;
        if (bt == NULL || sd->a->flag) {
            /* the DIRECT form (its fields are its own), or a clause this pass
             * has already expanded.
             *
             * MARKED ON THE CLAUSE, not left to the `program->flag` guard
             * outside, because that flag is set only after a check SUCCEEDS —
             * so a HARNESS THAT RE-CHECKS A FAILING AST gets its base's fields
             * cloned in a second time, and the real diagnostic is replaced by
             * "duplicate field 'lo' in struct 'X'". Not reachable through the
             * CLI, which stops at the first failure; measured while planting
             * teeth, where two unrelated plants both failed with that message
             * instead of the one they were testing. */
            continue;
        }
        uint16_t saved = tc->cur_mod;
        tc->cur_mod = sd->mod_id;
        const velo_ast_node_t *base = struct_lookup(tc, bt->text, bt->text_len);
        tc->cur_mod = saved;
        if (base == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, bt,
                    "'%.*s' derives from '%.*s', which is not a declared "
                    "struct",
                    (int)sd->text_len, sd->text, (int)bt->text_len, bt->text);
            return;
        }
        if (base == sd) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, bt,
                    "'%.*s' cannot derive from itself", (int)sd->text_len,
                    sd->text);
            return;
        }
        if (base->mod_id != sd->mod_id) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, bt,
                    "'%.*s' derives from '%.*s', which is declared in another "
                    "module; a derived struct must be declared beside its base",
                    (int)sd->text_len, sd->text, (int)bt->text_len, bt->text);
            return;
        }
        if (base->flag) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, bt,
                    "'%.*s' derives from '%.*s', an opaque '@extern' handle, "
                    "which has no fields to carry over",
                    (int)sd->text_len, sd->text, (int)bt->text_len, bt->text);
            return;
        }
        if (velo_ast_decl_is_generic(base)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, bt,
                    "'%.*s' derives from '%.*s', which is generic; a generic "
                    "base is not supported yet",
                    (int)sd->text_len, sd->text, (int)bt->text_len, bt->text);
            return;
        }
        /* REFINING A REFINEMENT IS REJECTED in the scalar arc, and for the
         * reason that carries over unchanged: whether the derived type should
         * widen through both levels is an open question with no precedent in
         * the language to inherit, so it is refused rather than answered by
         * omission. */
        if (struct_invariant(base) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, bt,
                    "'%.*s' derives from '%.*s', which itself carries an "
                    "invariant — derive from the base struct instead",
                    (int)sd->text_len, sd->text, (int)bt->text_len, bt->text);
            return;
        }
        for (size_t f = 0; f < base->items.count; f++) {
            velo_ast_node_t *copy = velo_ast_clone(base->items.items[f]);
            if (copy == NULL || !ast_items_append(&sd->items, copy)) {
                velo_ast_free(copy);
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
                return;
            }
        }
        sd->a->flag = true; /* expanded — see the guard above */
    }
}

/* Defined just below, with the constructor family it belongs to. */
static velo_error_code_t
synthesize_invariant_ctor_task(tc_t *tc, const velo_ast_node_t *sd);

/* The BASE a derived struct @p sd was declared from, or NULL when @p sd is not
 * the derived form.
 *
 * Resolved the way expand_invariant_structs resolves it, in @p sd's own
 * module. A row's base cannot change once classified (the struct table only
 * grows), so derived_pairs_sync is the one place that remembers it. */
static const velo_ast_node_t *
derived_base_decl(tc_t *tc, const velo_ast_node_t *sd)
{
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || sd->a == NULL ||
        sd->a->kind != VELO_AST_INVARIANT || sd->a->a == NULL) {
        return NULL;
    }
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = sd->mod_id;
    const velo_ast_node_t *b =
        struct_lookup(tc, sd->a->a->text, sd->a->a->text_len);
    tc->cur_mod = saved;
    return b;
}

/* Bring the derived-by-base chains (tc_t.derived_of / derived_prev) up to date
 * with the struct table: rows [derived_seen, nstructs) are classified, so the
 * question "which structs derive from @p base" is a chain walk, not a scan of
 * every struct per asker. The table only grows during the passes that ask
 * (monomorphization appends clones); a shrink below derived_seen rebuilds (the
 * only shrink is the out-of-memory rollback of a failed check). False = out of
 * memory (tc->failed set). */
static bool
derived_pairs_sync(tc_t *tc)
{
    if (tc->nstructs < tc->derived_seen) {
        tc_ptrmap_free(&tc->derived_of);
        tc->derived_seen = 0;
    }
    if (tc->nstructs > tc->derived_prev_cap) {
        int cap = tc->nstructs + tc->nstructs / 2 + 16;
        int *grown = realloc(tc->derived_prev, (size_t)cap * sizeof(*grown));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, tc->program, "out of memory");
            return false;
        }
        tc->derived_prev = grown;
        tc->derived_prev_cap = cap;
    }
    for (int r = tc->derived_seen; r < tc->nstructs; r++) {
        const velo_ast_node_t *b = derived_base_decl(tc, tc->structs[r]);
        tc->derived_prev[r] = -1;
        if (b == NULL) {
            continue;
        }
        tc->derived_prev[r] = tc_ptrmap_get(&tc->derived_of, b);
        if (!tc_ptrmap_put(&tc->derived_of, b, r)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, tc->program, "out of memory");
            return false;
        }
    }
    tc->derived_seen = tc->nstructs;
    return true;
}

/* The rows of `structs` derived from @p base, in ASCENDING row order (callers
 * synthesize in that order), in a malloc'ed array the caller
 * frees; @p n gets the count. NULL with n == 0 when there are none (or on
 * out of memory, tc->failed set). */
static int *
derived_rows_of(tc_t *tc, const velo_ast_node_t *base, int *n)
{
    *n = 0;
    if (!derived_pairs_sync(tc)) {
        return NULL;
    }
    int len = 0;
    for (int r = tc_ptrmap_get(&tc->derived_of, base); r >= 0;
         r = tc->derived_prev[r]) {
        len++;
    }
    if (len == 0) {
        return NULL;
    }
    int *rows = calloc((size_t)len, sizeof(*rows));
    if (rows == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, tc->program, "out of memory");
        return NULL;
    }
    int k = len;
    for (int r = tc_ptrmap_get(&tc->derived_of, base); r >= 0 && k > 0;
         r = tc->derived_prev[r]) {
        rows[--k] = r;
    }
    *n = len;
    return rows;
}

/* Would @p cand have been a legal BASE for @p sd — same fields, same names,
 * same types, in the same order?
 *
 * The guard on the direct form's hint. That hint says "a copy conversion
 * exists only for the DERIVED form", which is good advice only when the two
 * structs LOOK like a derived pair; on an honest missing-argument mistake
 * (`struct D { p: Point, n: int }` handed a `Point`) it is actively wrong,
 * telling the reader to redeclare a type when they simply forgot a field.
 * MEASURED as a regression against the shipped 4b arity message.
 *
 * A derived struct's field list is a CLONE of its base's, so "would have been
 * a base" is exactly structural field equality — no weaker test would separate
 * the two cases, and no stronger one is available. */
static bool
looks_like_a_base_of(tc_t *tc, const velo_ast_node_t *sd,
                     const velo_ast_node_t *cand)
{
    if (cand == NULL || cand == sd || cand->items.count != sd->items.count) {
        return false;
    }
    const velo_ast_node_t *saved_tp = tc->tparam_scope;
    bool same = true;
    for (size_t i = 0; same && i < sd->items.count; i++) {
        const velo_ast_node_t *a = sd->items.items[i];
        const velo_ast_node_t *b = cand->items.items[i];
        if (a->text_len != b->text_len ||
            memcmp(a->text, b->text, a->text_len) != 0) {
            same = false;
            break;
        }
        tc->tparam_scope = sd->c;
        type_t at = tc_field_type(tc, a);
        tc->tparam_scope = cand->c;
        type_t bt = tc_field_type(tc, b);
        tc->tparam_scope = saved_tp;
        same = type_same(&at, &bt);
    }
    tc->tparam_scope = saved_tp;
    return same;
}

/* `<Recv>(v___I___src.f0, v___I___src.f1, …)` — the field-by-field COPY both
 * conversions are built from. @p fn_lex names what
 * receives them — a struct (an ordinary construction) or a minted task — and
 * @p fields supplies the names (the two structs share them: a derived struct's
 * field list is a clone of its base's).
 *
 * A COPY, never an alias, and that is forced rather than chosen: `mut` is a
 * property of a BINDING, not of a value, so no "the conversion result is
 * immutable" rule could be sound — the very next binding could be `mut`. It is
 * SHALLOW, and DEC-4-OWNFIELDS is what makes that enough: an invariant may
 * read only the struct's own VALUE-TYPED fields, so nothing it observes can be
 * reached through a shared referent. A by-REFERENCE field is still shared, and
 * the docs say so. */
static velo_ast_node_t *
derive_field_copy_call(const velo_ast_node_t *at, const char *fn_lex,
                       uint32_t fn_len, const velo_ast_node_t *fields,
                       const char *src_lex, uint32_t src_len)
{
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, at);
    if (call == NULL) {
        return NULL;
    }
    call->a = derive_named(VELO_AST_IDENT, at, fn_lex, fn_len);
    bool ok = call->a != NULL;
    for (size_t i = 0; ok && i < fields->items.count; i++) {
        const velo_ast_node_t *f = fields->items.items[i];
        velo_ast_node_t *read = derive_field_access(at, src_lex, src_len, f);
        if (read == NULL || !ast_items_append(&call->items, read)) {
            velo_ast_free(read);
            ok = false;
        }
    }
    if (!ok) {
        velo_ast_free(call);
        return NULL;
    }
    return call;
}

/* Build and inject derived pair @p sd / @p base's two CONVERSIONS:
 *
 *     task <X>___I___from<mod>(v___I___src: <Base>) -> <X> ! RefineError:
 *         return <X>(v___I___src.f0, …) !
 *
 *     task <X>___I___base<mod>(v___I___src: <X>) -> <Base>:
 *         return <Base>(v___I___src.f0, …)
 *
 * ONE COPY OF THE PREDICATE, and this is the design call the shape turns on.
 * The `from` body constructs `<X>` the ORDINARY way, so slice 4b-1's rewrite
 * turns it into a call of the CHECKED constructor and `!` propagates the
 * failure. Writing the test out here instead — a `let`, an `if`, a `fail`, the
 * shape the checked constructor itself has — would have put a second copy of
 * "how X is checked" in the tree, and a double check in the output: the
 * construction would still have been rewritten underneath it. So the exemption
 * mark is deliberately NOT used here.
 *
 * MINTED TASKS, not inline field expansions at the call site, so the argument
 * is evaluated ONCE: an inline rewrite of `X(g())` would call `g` per field.
 *
 * The `base` direction is INFALLIBLE — dropping a constraint cannot fail — and
 * needs no exemption mark either, because a base may not itself carry an
 * invariant (expand_invariant_structs refuses that), so its construction is
 * never rewritten.
 *
 * The CHECKED CONSTRUCTOR is minted here too. The mint pass reads the
 * declaration count ONCE, so a construction appearing only inside a task this
 * pass appends is never scanned — the `from` body would name a constructor
 * nobody minted, which is check_invariant_ctor_call's assert-then-fail path. */
static velo_error_code_t
synthesize_invariant_conversions(tc_t *tc, const velo_ast_node_t *sd,
                                 const velo_ast_node_t *base)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    if (user_owns_refine_error(tc)) {
        return VELO_SUCCESS; /* reported at the conversion site, if there is one
                              */
    }
    if (tc_refine_ctor_find(tc, sd->a, false) >= 0) {
        return VELO_SUCCESS; /* already minted this check */
    }
    /* THREE, not two: the two conversions PLUS the checked constructor that
     * synthesize_invariant_ctor_task appends just below. Its own has_room(1)
     * is evaluated against the count as it stands BEFORE the conversions are
     * written, so it cannot cover them — asking for two here left the last
     * write unguarded, which a reviewer demonstrated as a heap-buffer-overflow
     * with the cap pinned low. */
    if (!ctor_table_has_room(tc, 3, sd)) {
        return tc->error;
    }
    if (synthesize_invariant_ctor_task(tc, sd) != VELO_SUCCESS) {
        return tc->error;
    }
    static const char src_name[] = "v" VELO_MANGLE_JOINT_INTERNAL "src";
    static const char err_name[] = "RefineError";
    static const char doc[] =
        "\"\"\"Derived: a copy conversion between a derived struct and its "
        "base.\"\"\"";
    const uint32_t src_len = (uint32_t)(sizeof(src_name) - 1);
    const uint32_t err_len = (uint32_t)(sizeof(err_name) - 1);
    const char *src_lex = velo_ast_own_text(prog, src_name, src_len);
    const char *err_lex = velo_ast_own_text(prog, err_name, err_len);
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    const char *from_lex = invariant_from_task_lex(tc, sd);
    const char *to_lex = invariant_to_base_task_lex(tc, sd);
    const char *ctor_lex = invariant_ctor_task_lex(tc, sd);
    if (src_lex == NULL || err_lex == NULL || doc_lex == NULL ||
        from_lex == NULL || to_lex == NULL || ctor_lex == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* Two tasks, built by the same three steps: a parameter typed as the
     * SOURCE, a body returning a field-by-field construction of the TARGET,
     * and a return annotation. Only the fallibility differs. */
    for (int dir = 0; dir < 2; dir++) {
        const bool to_derived = dir == 0;
        const velo_ast_node_t *from_sd = to_derived ? base : sd;
        const velo_ast_node_t *to_sd = to_derived ? sd : base;
        const char *minted = to_derived ? from_lex : to_lex;
        const uint32_t mlen = (uint32_t)strlen(minted);
        velo_ast_node_t *task =
            derive_named(VELO_AST_TASK_DECL, sd, minted, mlen);
        velo_ast_node_t *param =
            derive_named(VELO_AST_PARAM, sd, src_lex, src_len);
        velo_ast_node_t *ptype = derive_struct_type(sd, from_sd);
        /* THE `from` BODY CALLS THE CHECKED CONSTRUCTOR BY NAME, and both
         * halves of that are load-bearing.
         *
         * BY NAME rather than as `<X>(…)`: a construction's fallibility
         * depends on slice 4b-1's literal FOLD, and a predicate mentioning no
         * field at all — `where True` — folds TRUE whatever the arguments
         * are, leaving a plain `<X>` that a `!` then rejects ("the expression
         * is X (not 'T ! E')" — MEASURED). The minted task's signature is
         * `-> <X> ! RefineError` unconditionally, so the `!` is always valid.
         *
         * ...and `!` rather than returning the fallible value AS IS. Both
         * spellings lower on both backends (the bare one is passed
         * through by lower_eu_return_value, never wrapped as an ok value, which
         * would emit C that does not compile). For THIS body the two are
         * observationally identical — it carries no defer and no errdefer —
         * so the `!` is kept because the spelling should say what it means:
         * a minted conversion that fails its invariant is FAILING, and the
         * error exit is the edge it should leave by. */
        const char *recv_lex = to_derived ? ctor_lex : to_sd->text;
        const uint32_t recv_len =
            to_derived ? (uint32_t)strlen(ctor_lex) : to_sd->text_len;
        velo_ast_node_t *value = derive_field_copy_call(sd, recv_lex, recv_len,
                                                        sd, src_lex, src_len);
        if (to_derived && value != NULL) {
            velo_ast_node_t *tp = derive_node(VELO_AST_TRYPROP, sd);
            if (tp == NULL) {
                velo_ast_free(value);
                value = NULL;
            } else {
                tp->a = value;
                value = tp;
            }
        }
        velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, sd);
        velo_ast_node_t *ret = derive_struct_type(sd, to_sd);
        if (task == NULL || param == NULL || ptype == NULL || value == NULL ||
            body == NULL || ret == NULL) {
            velo_ast_free(task);
            velo_ast_free(param);
            velo_ast_free(ptype);
            velo_ast_free(value);
            velo_ast_free(body);
            velo_ast_free(ret);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        param->aux = VELO_AST_PARAM_NORMAL;
        param->a = ptype;
        if (to_derived) {
            /* `-> <X> ! RefineError`. Written out rather than folded into one
             * condition: the ok type's OWNERSHIP moves to the union halfway
             * through, so a single test would have had to free `ret` in some
             * arms and not others (and an assignment inside an `if` condition
             * is a tidy finding besides). */
            velo_ast_node_t *errty =
                derive_named(VELO_AST_TYPE, sd, err_lex, err_len);
            velo_ast_node_t *eu = derive_node(VELO_AST_ERRUNION_TYPE, sd);
            bool eu_ok = false;
            if (errty != NULL && eu != NULL) {
                eu->a = ret;                    /* the union owns `ret` now */
                eu_ok = derive_stmt(eu, errty); /* frees errty if it fails */
                if (!eu_ok) {
                    velo_ast_free(eu); /* and `ret` with it */
                    ret = NULL;
                }
            } else {
                velo_ast_free(errty);
                velo_ast_free(eu);
            }
            if (!eu_ok) {
                velo_ast_free(ret); /* NULL-safe: already gone above */
                velo_ast_free(task);
                velo_ast_free(param);
                velo_ast_free(value);
                velo_ast_free(body);
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            ret = eu;
        }
        /* `value` IS NOT LEAKED HERE, and the reason is worth stating because
         * it reads like it is: this arm frees param/body/ret/task and never
         * `value`. Both combinators own what they are handed —
         * `derive_return` frees its expression when its own allocation fails
         * (returning NULL), and `derive_stmt` frees the statement it could not
         * append (including a NULL one, harmlessly). So every path is covered
         * exactly once: derive_return fails, it freed `value`; it succeeds and
         * the append fails, derive_stmt freed the return and `value` with it;
         * both succeed, `body` owns them and the `body` free below takes them.
         * Adding a `velo_ast_free(value)` here would be a DOUBLE FREE on the
         * first of those, which is why this comment exists rather than the
         * free a reader (and a review) reaches for. */
        if (!derive_stmt(body, derive_return(sd, value)) ||
            !ast_items_append(&task->items, param)) {
            velo_ast_free(param);
            velo_ast_free(body);
            velo_ast_free(ret);
            velo_ast_free(task);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        task->a = ret;
        task->b = body;
        task->doc = doc_lex;
        task->doc_len = (uint32_t)(sizeof(doc) - 1);
        /* DERIVED, like every other mint: reachable from any module by its
         * flat name, because a derived pair imported from elsewhere has to be
         * convertible where it is used and no import list carries a minted
         * lexeme. */
        task->derived = true;
        if (!program_append(tc, prog, task)) {
            velo_ast_free(task);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        if (velo_ast_own(prog, task)) {
            task->prog_owned = true;
        }
        /* Recorded under the pair's INVARIANT node rather than under `sd`,
         * which the checked constructor already claims — one table, three
         * mints, three distinct keys. */
        if (!tc_refine_ctor_add(tc, sd->a, task)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    return VELO_SUCCESS;
}

/* Build and inject invariant struct @p sd's CONSTRUCTOR:
 *
 *     task <Name>___I___new<mod>(p0___I___arg: <T0>, …) -> <Name> !
 * RefineError: v___I___self: <Name> = <Name>(p0___I___arg, …)   # RAW
 * (op-marked) if not (<predicate, `self` -> v___I___self>): fail
 * RefineError("<Name>", 1700) return v___I___self
 *
 * WRITTEN IN THE LANGUAGE, for the reason the refinement's `.of` is: a `let`,
 * an `if`, a `fail` and a `return` are shapes both backends already lower, so
 * nothing outside the checker learns that an invariant exists — the expected
 * backend delta for this whole slice is ZERO, and the desugared shape was run
 * through tools/parity.sh and tools/parity-asan.sh by hand before a line of
 * this was written.
 *
 * THE NAMES IT BINDS ARE UNFORGEABLE, and that is load-bearing rather than
 * tidy. The predicate is spliced into this body, so any name this body binds
 * that a predicate could also mention would CAPTURE it — the same defect slice
 * 2 rejects outright for a pattern's `as` binding. The `___I___` joint cannot
 * be lexed from source, so `v___I___self` and every `p<i>___I___arg` are
 * closed to every predicate that will ever be written. (It is also why the
 * parameters are NOT named after the fields: `Range(lo=1)` is not a legal
 * construction — a keyword argument is task-call-only — so field-named
 * parameters would buy nothing and cost the capture.)
 *
 * A FIELD'S DEFAULT COMES ALONG, cloned onto its parameter, so the arities the
 * raw construction accepts (nreq..nf, check_struct_ctor) are exactly the ones
 * this accepts. Omitting a defaulted argument at a construction site therefore
 * keeps working, and the default is checked ONCE more here — against the same
 * type, in the same module — which is harmless. */
static velo_error_code_t
synthesize_invariant_ctor_task(tc_t *tc, const velo_ast_node_t *sd)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    if (!ctor_table_has_room(tc, 1, sd)) {
        return tc->error;
    }
    if (user_owns_refine_error(tc)) {
        return VELO_SUCCESS; /* reported at the construction site, if any */
    }
    /* THIS check's mints, by declaration — the second and later construction
     * sites of one struct stop here (planted for the refinement twin: minting
     * per site emits two definitions of one symbol, C that does not compile).
     */
    if (tc_refine_ctor_find(tc, sd, false) >= 0) {
        return VELO_SUCCESS;
    }
    const char *minted = invariant_ctor_task_lex(tc, sd);
    if (minted == NULL) {
        goto oom;
    }
    uint32_t mlen = (uint32_t)strlen(minted);
    /* DEFENSIVE, exactly as the refinement twin's is: an earlier check of this
     * same tree would have left its constructor in items with this check's
     * table empty. No caller produces that today. */
    if (minted_task_in_items(tc, minted, mlen)) {
        return VELO_SUCCESS;
    }
    {
        static const char self_name[] = "v" VELO_MANGLE_JOINT_INTERNAL "self";
        static const char err_name[] = "RefineError";
        static const char doc[] = "\"\"\"Derived: the checked constructor of a "
                                  "struct carrying an invariant.\"\"\"";
        const uint32_t self_len = (uint32_t)(sizeof(self_name) - 1);
        const uint32_t err_len = (uint32_t)(sizeof(err_name) - 1);
        const char *self_lex = velo_ast_own_text(prog, self_name, self_len);
        const char *err_lex = velo_ast_own_text(prog, err_name, err_len);
        const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
        velo_ast_node_t *task =
            derive_named(VELO_AST_TASK_DECL, sd, minted, mlen);
        if (self_lex == NULL || err_lex == NULL || doc_lex == NULL ||
            task == NULL) {
            velo_ast_free(task);
            goto oom;
        }
        /* The PARAMETERS, one per field, in declaration order. */
        bool ok = true;
        velo_ast_node_t *raw = derive_node(VELO_AST_CALL, sd);
        if (raw == NULL) {
            velo_ast_free(task);
            goto oom;
        }
        raw->a = derive_named(VELO_AST_IDENT, sd, sd->text, sd->text_len);
        /* THE EXEMPTION MARK — see check_struct_ctor. */
        raw->op = VELO_TOK_KW_STRUCT;
        ok = raw->a != NULL;
        for (size_t i = 0; ok && i < sd->items.count; i++) {
            const velo_ast_node_t *f = sd->items.items[i];
            char buf[48];
            int n = snprintf(buf, sizeof buf, "p%zu%sarg", i,
                             VELO_MANGLE_JOINT_INTERNAL);
            const char *plex = n > 0 && n < (int)sizeof buf
                                   ? velo_ast_own_text(prog, buf, (size_t)n)
                                   : NULL;
            velo_ast_node_t *param =
                plex != NULL
                    ? derive_named(VELO_AST_PARAM, sd, plex, (uint32_t)n)
                    : NULL;
            velo_ast_node_t *ptype = velo_ast_clone(f->a);
            velo_ast_node_t *pdef = f->b != NULL ? velo_ast_clone(f->b) : NULL;
            velo_ast_node_t *arg =
                plex != NULL ? derive_ident(sd, plex, (uint32_t)n) : NULL;
            if (param == NULL || ptype == NULL || arg == NULL ||
                (f->b != NULL && pdef == NULL)) {
                velo_ast_free(param);
                velo_ast_free(ptype);
                velo_ast_free(pdef);
                velo_ast_free(arg);
                ok = false;
                break;
            }
            param->aux = VELO_AST_PARAM_NORMAL;
            param->a = ptype;
            param->b = pdef;
            if (!ast_items_append(&task->items, param)) {
                velo_ast_free(param);
                velo_ast_free(arg);
                ok = false;
                break;
            }
            if (!ast_items_append(&raw->items, arg)) {
                velo_ast_free(arg);
                ok = false;
                break;
            }
        }
        /* `v___I___self: <Name> = <Name>(…)` */
        velo_ast_node_t *let =
            ok ? derive_let(sd, self_lex, self_len, derive_struct_type(sd, sd),
                            raw, false)
               : NULL;
        if (!ok || let == NULL) {
            if (!ok) {
                velo_ast_free(raw);
            }
            velo_ast_free(task);
            goto oom;
        }
        /* `if not (<pred>): fail RefineError("<Name>", 1700)`. The predicate
         * is CLONED before substitution — the declaration's own tree is read
         * by the validation pass and by every other construction site, so it
         * must not be rewritten here. */
        velo_ast_node_t *pred = velo_ast_clone(struct_invariant(sd));
        if (pred != NULL) {
            subst_self(pred, self_lex, self_len);
        }
        velo_ast_node_t *nm = derive_string(tc, sd, sd->text, sd->text_len);
        velo_ast_node_t *cd = derive_int(tc, sd, VELO_ERROR_REFINE);
        velo_ast_node_t *ctor =
            derive_named(VELO_AST_IDENT, sd, err_lex, err_len);
        velo_ast_node_t *err = derive_node(VELO_AST_CALL, sd);
        velo_ast_node_t *fl = derive_node(VELO_AST_FAIL, sd);
        velo_ast_node_t *thenb = derive_node(VELO_AST_BLOCK, sd);
        velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, sd);
        if (pred == NULL || nm == NULL || cd == NULL || ctor == NULL ||
            err == NULL || fl == NULL || thenb == NULL || body == NULL) {
            velo_ast_free(pred);
            velo_ast_free(nm);
            velo_ast_free(cd);
            velo_ast_free(ctor);
            velo_ast_free(err);
            velo_ast_free(fl);
            velo_ast_free(thenb);
            velo_ast_free(body);
            velo_ast_free(let);
            velo_ast_free(task);
            goto oom;
        }
        err->a = ctor;
        ok = ast_items_append(&err->items, nm);
        if (!ok) {
            velo_ast_free(nm);
        }
        ok = ok && ast_items_append(&err->items, cd);
        if (!ok) {
            velo_ast_free(cd);
            velo_ast_free(err);
            velo_ast_free(fl);
            velo_ast_free(thenb);
            velo_ast_free(body);
            velo_ast_free(pred);
            velo_ast_free(let);
            velo_ast_free(task);
            goto oom;
        }
        fl->a = err;
        ok = derive_stmt(thenb, fl);
        ok = ok && derive_stmt(body, let);
        ok = ok &&
             derive_stmt(body,
                         derive_if(sd, derive_unary(sd, VELO_TOK_KW_NOT, pred),
                                   thenb, NULL, false));
        ok = ok &&
             derive_stmt(
                 body, derive_return(sd, derive_ident(sd, self_lex, self_len)));
        if (!ok) {
            velo_ast_free(body);
            velo_ast_free(task);
            goto oom;
        }
        /* `-> <Name> ! RefineError` */
        velo_ast_node_t *okty = derive_struct_type(sd, sd);
        velo_ast_node_t *errty =
            derive_named(VELO_AST_TYPE, sd, err_lex, err_len);
        velo_ast_node_t *eu = derive_node(VELO_AST_ERRUNION_TYPE, sd);
        if (okty == NULL || errty == NULL || eu == NULL) {
            velo_ast_free(okty);
            velo_ast_free(errty);
            velo_ast_free(eu);
            velo_ast_free(body);
            velo_ast_free(task);
            goto oom;
        }
        eu->a = okty;
        if (!derive_stmt(eu, errty)) {
            velo_ast_free(eu);
            velo_ast_free(body);
            velo_ast_free(task);
            goto oom;
        }
        task->a = eu;
        task->b = body;
        task->doc = doc_lex;
        task->doc_len = (uint32_t)(sizeof(doc) - 1);
        /* DERIVED, like the refinement constructor and the ambient error
         * structs: reachable from every module by its flat name, because a
         * struct imported from another module must be constructible where it
         * is used and the minted name is not something an import list carries.
         */
        task->derived = true;
        if (!program_append(tc, prog, task)) {
            velo_ast_free(task);
            goto oom;
        }
        /* The MERGED program is freed shallowly, so a decl only `items` can
         * reach would be walked by no free at all. An own() failure under OOM
         * leaks and continues — the task is already linked. NO build_task_sig:
         * this runs BEFORE Pass 1, which collects the signature. */
        if (velo_ast_own(prog, task)) {
            task->prog_owned = true;
        }
        /* Recorded so drop_unused_refine_ctors can unlink it again if no
         * construction turns out to resolve to it (a literal-folded one does
         * not). */
        if (!tc_refine_ctor_add(tc, sd, task)) {
            goto oom;
        }
        return VELO_SUCCESS;
    }
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Walk @p node for constructions of an INVARIANT-carrying struct and mint each
 * named struct's constructor.
 *
 * The refinement walk's twin, and scope-blind in the same way and for the same
 * reason: it runs before Pass 1 so the signature is collected with every other
 * task's, which costs at most one dead task (dropped again by
 * drop_unused_refine_ctors) and never a wrong answer. `a`/`b`/`c`/`items`
 * only — NOT `metas` or `actions`, for the reason spelled out on
 * mint_refine_of_walk.
 *
 * A SEPARATE WALK rather than a second arm in that one: each keeps a doc that
 * is true of it, and a whole-program AST walk at check time costs nothing
 * measurable next to the checks that follow. */
static velo_ast_visit_t
mint_invariant_ctor_visit(const velo_ast_node_t *node, void *ctx)
{
    tc_t *tc = ctx;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->op != VELO_TOK_KW_STRUCT) {
        const velo_ast_node_t *c = node->a;
        const velo_ast_node_t *sd = NULL;
        if (c->kind == VELO_AST_IDENT) {
            sd = struct_lookup(tc, c->text, c->text_len);
        } else if (c->kind == VELO_AST_ATTR && c->a != NULL &&
                   c->a->kind == VELO_AST_IDENT) {
            int mmod = module_lookup(tc, c->a->text, c->a->text_len);
            if (mmod >= 0) {
                sd = module_member_struct(tc, mmod, c->text, c->text_len);
            }
        }
        if (sd != NULL && struct_invariant(sd) != NULL &&
            synthesize_invariant_ctor_task(tc, sd) != VELO_SUCCESS) {
            return VELO_AST_VISIT_SKIP;
        }
        /* A ONE-ARGUMENT call naming EITHER HALF of a derived pair may be a
         * conversion. Which half is not knowable here —
         * that needs the argument's TYPE, which is Pass 2's — so both mints
         * happen together and drop_unused_refine_ctors removes whichever the
         * program turns out not to call. Over-approximate in the same way, and
         * for the same reason, as the rest of this scope-blind pre-scan. */
        if (sd != NULL && node->items.count == 1) {
            const velo_ast_node_t *base = derived_base_decl(tc, sd);
            if (base != NULL) {
                if (synthesize_invariant_conversions(tc, sd, base) !=
                    VELO_SUCCESS) {
                    return VELO_AST_VISIT_SKIP;
                }
            } else {
                /* sd may instead be the BASE of one or more derivations. */
                int nrows = 0;
                int *rows = derived_rows_of(tc, sd, &nrows);
                for (int i = 0; i < nrows && !tc->failed; i++) {
                    if (synthesize_invariant_conversions(
                            tc, tc->structs[rows[i]], sd) != VELO_SUCCESS) {
                        free(rows);
                        return VELO_AST_VISIT_SKIP;
                    }
                }
                free(rows);
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
mint_invariant_ctor_walk(tc_t *tc, const velo_ast_node_t *node)
{
    (void)velo_ast_visit(node, mint_invariant_ctor_visit, tc);
}

/* What a construction's arguments prove about its struct's invariant. */
typedef enum { INV_UNKNOWN = 0, INV_TRUE, INV_FALSE } inv_fold_t;

/* The expression that fills field @p name at construction @p call — the
 * positional argument, or the field's own DEFAULT when a trailing argument was
 * omitted (check_struct_ctor has already validated the arity). NULL when the
 * name is not a field of @p sd. */
static const velo_ast_node_t *
ctor_arg_for_field(const velo_ast_node_t *call, const velo_ast_node_t *sd,
                   const char *name, uint32_t len)
{
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        if (f->text_len != len || memcmp(f->text, name, len) != 0) {
            continue;
        }
        return i < call->items.count ? call->items.items[i] : f->b;
    }
    return NULL;
}

/* Replace every `self.<field>` in @p slot's subtree with a CLONE of what fills
 * that field at @p call. Operates on a private clone of the predicate — never
 * on the declaration's own tree, which every other construction site and the
 * validation pass still read. false on OOM only; a field with no filling
 * expression is left alone, and the fold then declines. */
typedef struct {
    const velo_ast_node_t *sd;
    const velo_ast_node_t *call;
} self_fields_q_t;

static velo_ast_visit_t
subst_self_fields_visit(velo_ast_node_t **slot, void *ctx)
{
    const self_fields_q_t *q = ctx;
    velo_ast_node_t *n = *slot;
    if (n->kind != VELO_AST_ATTR || !node_is_self(n->a)) {
        return VELO_AST_VISIT_DESCEND;
    }
    const velo_ast_node_t *arg =
        ctor_arg_for_field(q->call, q->sd, n->text, n->text_len);
    if (arg == NULL) {
        return VELO_AST_VISIT_SKIP;
    }
    velo_ast_node_t *c = velo_ast_clone(arg);
    if (c == NULL) {
        return VELO_AST_VISIT_STOP;
    }
    velo_ast_free(n);
    *slot = c;
    return VELO_AST_VISIT_SKIP;
}

static bool
subst_self_fields(velo_ast_node_t **slot, const velo_ast_node_t *sd,
                  const velo_ast_node_t *call)
{
    self_fields_q_t q = {sd, call};
    return !velo_ast_visit_slots(slot, subst_self_fields_visit, &q);
}

static inv_fold_t fold_invariant_expr(tc_t *tc, const velo_ast_node_t *e);

/* True for an `and` / `or` node. */
static bool
fold_invariant_is_logic(const velo_ast_node_t *e)
{
    return e != NULL && e->kind == VELO_AST_BINARY &&
           (e->op == VELO_TOK_KW_AND || e->op == VELO_TOK_KW_OR);
}

/* One `and` / `or` node @p e whose left operand folded to @p l. */
static inv_fold_t
fold_invariant_logic_step(tc_t *tc, const velo_ast_node_t *e, inv_fold_t l)
{
    const bool is_and = e->op == VELO_TOK_KW_AND;
    /* SHORT-CIRCUIT, like the operators themselves: a false `and` (a true
     * `or`) is settled whatever the other side does — including when the
     * other side does not fold at all. */
    if (l == (is_and ? INV_FALSE : INV_TRUE)) {
        return l;
    }
    inv_fold_t r = fold_invariant_expr(tc, e->b);
    if (l == INV_UNKNOWN || r == INV_UNKNOWN) {
        return INV_UNKNOWN;
    }
    return r;
}

/* Decide a fully-substituted invariant predicate at compile time, or decline.
 *
 * SPECULATIVE, so it must not report — a predicate over a runtime argument is
 * not an error, it is the ordinary fallible construction. The seam is SAVING
 * AND RESTORING `tc->failed` around the trial fold, which is the one
 * try_fold_int's own header prescribes for exactly this caller; `tc->quiet` is
 * the trap it warns about (under quiet a failing fold comes back CF_OK with a
 * fabricated number).
 *
 * INTS AND BOOLS ONLY, deliberately. A float or string comparison declines to
 * INV_UNKNOWN, which costs a construction the `!` it could have avoided and
 * costs correctness nothing — where a second evaluator that answered such a
 * comparison itself would be a rival to the runtime's, which is the
 * disagreement this file's one-evaluator rule exists to prevent. */
static inv_fold_t
fold_invariant_expr(tc_t *tc, const velo_ast_node_t *e)
{
    if (e == NULL) {
        return INV_UNKNOWN;
    }
    if (e->kind == VELO_AST_BOOL) {
        return e->flag ? INV_TRUE : INV_FALSE;
    }
    if (e->kind == VELO_AST_UNARY && e->op == VELO_TOK_KW_NOT) {
        inv_fold_t v = fold_invariant_expr(tc, e->a);
        if (v == INV_TRUE) {
            return INV_FALSE;
        }
        return v == INV_FALSE ? INV_TRUE : INV_UNKNOWN;
    }
    if (fold_invariant_is_logic(e)) {
        /* A run of `and` / `or` is folded bottom-up along its left spine in a
         * loop, so a long one costs no C stack. */
        const velo_ast_node_t **spine = NULL;
        size_t ns = 0;
        if (!velo_ast_spine_collect(e, &spine, &ns)) {
            return INV_UNKNOWN;
        }
        size_t nl = 0;
        while (nl < ns && fold_invariant_is_logic(spine[nl])) {
            nl++;
        }
        inv_fold_t l = fold_invariant_expr(tc, spine[nl - 1]->a);
        for (size_t k = nl; k-- > 0;) {
            l = fold_invariant_logic_step(tc, spine[k], l);
        }
        free((void *)spine);
        return l;
    }
    if (e->kind == VELO_AST_BINARY && meta_is_cmp_op(e->op)) {
        int64_t l = 0;
        int64_t r = 0;
        const velo_ast_node_t *bad = e->a;
        const bool saved = tc->failed;
        const_fold_t lf = try_fold_int(tc, e->a, &l, &bad);
        const_fold_t rf = try_fold_int(tc, e->b, &r, &bad);
        tc->failed = saved; /* the speculation seam — see the header */
        if (lf != CF_OK || rf != CF_OK) {
            return INV_UNKNOWN;
        }
        bool v = false;
        switch (e->op) {
        case VELO_TOK_EQ:
            v = l == r;
            break;
        case VELO_TOK_NE:
            v = l != r;
            break;
        case VELO_TOK_LT:
            v = l < r;
            break;
        case VELO_TOK_LE:
            v = l <= r;
            break;
        case VELO_TOK_GT:
            v = l > r;
            break;
        default:
            v = l >= r;
            break;
        }
        return v ? INV_TRUE : INV_FALSE;
    }
    return INV_UNKNOWN;
}

/* Decide struct @p sd's invariant for construction @p call, or decline. */
static inv_fold_t
fold_invariant_at_call(tc_t *tc, const velo_ast_node_t *sd,
                       const velo_ast_node_t *call)
{
    velo_ast_node_t *pred = velo_ast_clone(struct_invariant(sd));
    if (pred == NULL) {
        return INV_UNKNOWN; /* OOM: fall back to the checked construction */
    }
    inv_fold_t r = INV_UNKNOWN;
    if (subst_self_fields(&pred, sd, call)) {
        r = fold_invariant_expr(tc, pred);
    }
    /* The clone was never linked into the program and nothing recorded a type
     * against it (it is folded, never checked), so it frees cleanly. */
    velo_ast_free(pred);
    return r;
}

/* `X(b)` where b is a Base, or `Base(x)` where x is an X — the derived pair's
 * two COPY CONVERSIONS, rewritten into calls of the tasks
 * synthesize_invariant_conversions minted.
 *
 * EXPLICIT ONLY. Neither direction is ever implicit: `x = b` and `b = x` stay
 * type errors. Velo aliases everywhere, so a conversion that fired on
 * assignment would be the language's ONE silent copy, and "I mutated it and
 * the other one did not change" the surprise that follows.
 *
 * FIELD CONSTRUCTION WINS a tie, and the rule is stated that way round because
 * the alternative changes what an existing program means. The shape is
 * reachable in BOTH directions — measured: `struct Base: v: Base` gives its
 * derivation a single `Base` field, so `X(b)` is already a legal field
 * construction; `struct Base: v: X` does the same for `Base(x)`. In those
 * programs the conversion is simply unreachable by this spelling, which the
 * docs record.
 *
 * The argument is checked HERE so the decision can key on its type, and the
 * rewritten call re-checks it — the same double check the `.of` rewrite makes,
 * harmless for the same reason (no expression-level accumulating
 * diagnostics).
 *
 * IDEMPOTENT across the check-twice path by the discipline the constructor
 * rewrite uses: afterwards the callee is an IDENT no struct answers to, so a
 * second check resolves an ordinary task call and never re-enters this. */
bool
check_invariant_conversion(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *sdecl, size_t nf, size_t nreq,
                           type_t *out)
{
    const velo_ast_node_t *base = derived_base_decl(tc, sdecl);
    /* Nothing to do unless SOME derived pair could be involved: `sdecl` is a
     * derivation, or it is the base of one. Asked before the argument is
     * checked so an ordinary construction's diagnostics are unchanged. */
    bool any = base != NULL;
    if (!any && derived_pairs_sync(tc)) {
        any = tc_ptrmap_get(&tc->derived_of, sdecl) >= 0;
    }
    if (!any) {
        /* THE DIRECT FORM HAS NO TWIN, so `D(other)` is not a conversion — and
         * the ordinary "has 2 field(s), got 1" is true but sends the reader
         * looking for a missing argument. Say what is actually wrong, but only
         * where the mistake is unambiguous: an invariant-carrying struct whose
         * ADMITTED ARITY cannot be 1 (so the spelling means nothing else),
         * handed a STRUCT. Checking the argument here costs a walk on a
         * program that is already failing. */
        if (struct_invariant(sdecl) != NULL && (nreq > 1 || nf < 1)) {
            type_t a0 = check_expr(tc, node->items.items[0]);
            if (!tc->failed && a0.kind == TY_STRUCT && a0.sdecl != NULL &&
                looks_like_a_base_of(tc, sdecl, a0.sdecl)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "cannot convert '%.*s' to '%.*s': a copy conversion "
                        "exists only for the DERIVED form ('struct %.*s = "
                        "%.*s where …'), and '%.*s' was not declared that way",
                        (int)a0.sdecl->text_len, a0.sdecl->text,
                        (int)sdecl->text_len, sdecl->text, (int)sdecl->text_len,
                        sdecl->text, (int)a0.sdecl->text_len, a0.sdecl->text,
                        (int)sdecl->text_len, sdecl->text);
            }
        }
        return false;
    }
    type_t at = check_expr(tc, node->items.items[0]);
    if (tc->failed || at.kind != TY_STRUCT || at.sdecl == NULL) {
        return false; /* not a struct argument: the ordinary path reports */
    }
    /* THE PRECEDENCE RULE, before either direction is considered.
     *
     * KEYED ON THE ADMITTED ARITY RANGE, not on the field count. A trailing
     * DEFAULTED field makes a one-argument field construction legal for a
     * struct with several fields (`Base { v: X, n: int = 7 }` takes `Base(x)`
     * and fills `n`), so `nf == 1` let the conversion hijack it — MEASURED:
     * that program answered 107 as a field construction and 3 as a conversion,
     * with no diagnostic either way, and its mirror flipped from compiling to
     * "cannot assign X ! RefineError". The rule the comment above states is
     * about whether the spelling ALREADY MEANS something, and `nreq <= 1 <= nf`
     * is that question. */
    if (nf >= 1 && nreq <= 1) {
        const velo_ast_node_t *saved_tp = tc->tparam_scope;
        tc->tparam_scope = sdecl->c;
        type_t f0 = tc_field_type(tc, sdecl->items.items[0]);
        tc->tparam_scope = saved_tp;
        if (assignable(at, f0)) {
            return false; /* a legal field construction — it keeps its meaning
                           */
        }
    }
    const velo_ast_node_t *pair = NULL; /* the DERIVED half, which names it */
    bool to_derived = false;
    if (base == at.sdecl) {
        pair = sdecl; /* X(b) */
        to_derived = true;
    } else if (derived_base_decl(tc, at.sdecl) == sdecl) {
        pair = at.sdecl; /* Base(x) */
    }
    if (pair == NULL) {
        return false; /* an unrelated struct argument: the ordinary path */
    }
    const char *minted = to_derived ? invariant_from_task_lex(tc, pair)
                                    : invariant_to_base_task_lex(tc, pair);
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    /* The one REACHABLE miss, and the reason it is reported HERE rather than
     * at the declaration: `RefineError` only has to belong to the builtin
     * surface when something actually converts. ASSERT ON THE REAL PREDICATE
     * FIRST and report after it — written the other way the assert is dead
     * under a caller that reads the failure, and under NDEBUG a missing
     * signature must still be a diagnostic rather than a NULL deref. */
    if (sig == NULL && user_owns_refine_error(tc)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "converting to '%.*s' yields '%.*s ! RefineError', but this "
                "program declares a struct named 'RefineError' — rename it",
                (int)sdecl->text_len, sdecl->text, (int)sdecl->text_len,
                sdecl->text);
        return false;
    }
    assert(sig != NULL);
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' has no conversion from '%.*s'", (int)sdecl->text_len,
                sdecl->text, (int)at.sdecl->text_len, at.sdecl->text);
        return false;
    }
    {
        int row = tc_refine_ctor_find(tc, sig->decl, true);
        if (row >= 0) {
            tc->refine_ctors[row].used = true;
        }
    }
    /* ...AND THE CHECKED CONSTRUCTOR IT CALLS. The `from` body reaches the
     * constructor by its minted NAME, which is an ordinary task call and marks
     * nothing — so without this the constructor is pruned as unused while a
     * surviving conversion still calls it, and the emitted C does not link.
     * Keyed on the pair's declaration, which is the constructor's table key. */
    if (to_derived) {
        int row = tc_refine_ctor_find(tc, pair, false);
        if (row >= 0) {
            tc->refine_ctors[row].used = true;
        }
    }
    velo_ast_node_t *callee = (velo_ast_node_t *)node->a;
    if (callee->kind == VELO_AST_ATTR) {
        /* A DOTTED conversion (`shapes.Ordered(s)`). The base subtree is
         * orphaned into the PROGRAM's expansion pool rather than freed — a
         * recorded reference may still point at it, the answer every splice in
         * this file gives.
         *
         * DEFENSIVE, and measured to be so: with this whole arm neutered the
         * cross-module case still checks, still runs, and still lowers
         * natively, because a DERIVED task is reachable by its flat name from
         * every module and the downstream call machinery does not care that
         * the callee node is still an ATTR. It stays because leaving a
         * module-member ATTR carrying a minted name is a shape no other pass
         * is written against, not because anything observable depends on it —
         * so no test pins this arm, and none pretends to. */
        if (!velo_ast_own((velo_ast_node_t *)tc->program, callee->a)) {
            /* the orphan leaks under OOM; the rewrite still stands */
        }
        callee->a = NULL;
        callee->kind = VELO_AST_IDENT;
    }
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1; /* an ATTR's module-member tag must not survive */
    *out = check_task_sig_call(tc, node, callee, sig, NULL, 0);
    return true;
}

type_t
check_invariant_ctor_call(tc_t *tc, const velo_ast_node_t *node,
                          const velo_ast_node_t *sdecl, type_t raw)
{
    /* PROVEN AT COMPILE TIME, both ways. A construction whose arguments all
     * fold is not a question the runtime has to be asked again:
     *
     *   - proven TRUE  -> leave the construction RAW and INFALLIBLE, so
     *                     `Range(3, 9)` stays a plain expression and pays no
     *                     `!` tax for a check that cannot fail; and
     *   - proven FALSE -> a compile error here, rather than a fault the
     *                     program would take on its first run.
     *
     * IDEMPOTENT with no mark needed, which is why the fold comes first: the
     * decision is a function of the declaration's predicate and the call's own
     * arguments, neither of which this changes, so the second check of the
     * same tree reaches the identical arm. */
    inv_fold_t decided = fold_invariant_at_call(tc, sdecl, node);
    if (decided == INV_TRUE) {
        return raw;
    }
    if (decided == INV_FALSE) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "this '%.*s' violates its invariant: the arguments are all "
                "compile-time constants and the 'where' clause is false for "
                "them",
                (int)sdecl->text_len, sdecl->text);
        return raw;
    }
    const char *minted = invariant_ctor_task_lex(tc, sdecl);
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return raw;
    }
    uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    /* The one REACHABLE miss, and why it is reported HERE: the name
     * `RefineError` only has to belong to the builtin surface when something
     * actually constructs a checked value. ASSERT ON THE REAL PREDICATE FIRST
     * and report after it — written the other way the assert is dead under a
     * caller that reads the failure, and under NDEBUG a missing signature must
     * still be a diagnostic rather than a NULL deref. */
    if (sig == NULL && user_owns_refine_error(tc)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "constructing '%.*s' yields '%.*s ! RefineError', but this "
                "program declares a struct named 'RefineError' — rename it",
                (int)sdecl->text_len, sdecl->text, (int)sdecl->text_len,
                sdecl->text);
        return raw;
    }
    assert(sig != NULL);
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' has no checked constructor", (int)sdecl->text_len,
                sdecl->text);
        return raw;
    }
    /* CLAIMED: this constructor is reachable, so the post-pass must keep it.
     * Marked HERE — at the one site that resolves a construction — so "used"
     * means resolved-with-full-scope rather than found-by-the-pre-scan, which
     * is the whole difference between the two. */
    {
        int row = tc_refine_ctor_find(tc, sig->decl, true);
        if (row >= 0) {
            tc->refine_ctors[row].used = true;
        }
    }
    /* THE REWRITE, in place: the callee becomes the IDENT of the minted task.
     * A dotted `m.Range` orphans its base subtree into the PROGRAM's expansion
     * pool rather than freeing it — a recorded reference may still point at
     * it, the answer every splice in this file gives.
     *
     * It is also what makes this idempotent across the check-twice path: a
     * second check sees an IDENT that no struct answers to, so this arm is
     * never re-entered and the call resolves as an ordinary task call. */
    velo_ast_node_t *callee = (velo_ast_node_t *)node->a;
    if (callee->kind == VELO_AST_ATTR) {
        if (!velo_ast_own((velo_ast_node_t *)tc->program, callee->a)) {
            /* the orphan leaks under OOM; the rewrite still stands */
        }
        callee->a = NULL;
        callee->kind = VELO_AST_IDENT;
    }
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1; /* an ATTR's module-member tag must not survive */
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}

/* Mint the `.of` constructor for every refinement that some `<Name>.of` NAMES.
 *
 * ON DEMAND, NOT PER DECLARATION, and that is the point: slice 1's erasure
 * property is that a program merely DECLARING a refinement emits the C it
 * would emit without it — proven byte-identical in review. A constructor per
 * declared refinement would quietly end that, so the trigger is a USE.
 *
 * SYNTACTIC, and it runs BEFORE Pass 1, so the minted signature is collected
 * with every other task's and a `.of` call resolves like any other call — no
 * injection into a pass that is already iterating, and no dependence on the
 * order Pass 2 happens to visit bodies in. The price is that a scan has no
 * scope: a LOCAL named `Pos` with a `.of` method mints a constructor nobody
 * calls, and so does a `.of` inside a dead `@if` arm (whose arm the checker
 * later drops). Both cost one dead task in the output, never a wrong answer —
 * the call SITE resolves with full scope, where the local shadows the type as
 * it does everywhere else.
 *
 * ...and the same for every INVARIANT struct some construction NAMES
 * — one pass, because the two families share the whole trade:
 * the module cursor, the before-Pass-1 placement, and the drop-if-unused table
 * they both record into. */
void
mint_ctor_pass(tc_t *tc)
{
    const velo_ast_node_t *prog = tc->program;
    /* `items` GROWS as constructors are appended; the count is read once
     * because a minted body's only construction is its own struct's, which is
     * op-marked and skipped — walking it would re-read what this pass just
     * wrote. */
    size_t n = prog->items.count;
    mint_leftovers_scan(tc, n);
    uint16_t saved = tc->cur_mod;
    for (size_t i = 0; i < n && !tc->failed; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        /* A `.of` NAMES its refinement from the module the call is written in
         * (refine_lookup is scope-aware), so the cursor follows the
         * declaration being walked — the same rule every other pass keyed on
         * module scope uses. struct_lookup is scope-aware for the same reason.
         */
        tc->cur_mod = d->mod_id;
        mint_refine_of_walk(tc, d);
        mint_enum_of_walk(tc, d);
        mint_invariant_ctor_walk(tc, d);
        mint_input_walk(tc, d);
    }
    tc->cur_mod = saved;
    tc_nameidx_free(&tc->item_idx); /* the enum mints' (tc_items_idx_sync) */
}
