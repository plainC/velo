/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_macro_item.c
 * @brief The `@macro` item tier: declaration macros that synthesize struct and
 * task items.
 *
 * S4: item (declaration) macros, the `@derive` generalization: template and
 * procedural expansion of a whole TASK_DECL spliced into a struct or the
 * program, and the band that synthesizes them.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h" /* the path fold, time.sleep lowering */
#include "velo/lang/list.h"       /* velo_lang_list_pool_t (macro system S3) */
#include "velo/lang/mangle.h" /* the joint a mono clone's name is built on */
#include "velo/lang/meta.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h" /* velo_lang_struct_pool_t (macro system S3) */
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h"
#include "velo/lang/vm.h" /* the sub-VM macro bodies run on (macro system S3) */

/* ===========================================================================
 * ---- MACRO SYSTEM S4 — item (declaration) macros ------------------------
 * (docs/macros-design.md DEC-MACRO-6): the `@derive` generalization. A
 * `@name` decorator above a `struct` (bare — S4's v1 surface takes no
 * bracket arguments, DEC-MACRO-6's narrowing below) that is not a known
 * `g_attrs` attribute but resolves (find_visible_macro, reused unchanged
 * from S2/S3 — DEC-MACRO-8's visibility rule is exactly the same for a
 * decl-position invocation) to a visible `@macro` task of exactly one
 * `StructDecl` parameter returning `List[TaskDecl]` INJECTS the returned
 * methods onto the decorated struct via `derive_inject` — the same primitive
 * `@derive` itself uses (synthesize_derived_methods, above), so an injected
 * method is checked, monomorphized and lowered exactly like a hand-written
 * one. Runs in the SAME pre-Pass-1 synthesis band as `@derive`/refine-ctors/
 * `@grad` (typecheck_impl), and — like `@derive` — cannot consult types:
 * `StructDecl`'s fields are the struct's SYNTACTIC annotations (astvalue.c's
 * reflect_field_list_from), never a resolved type, because this band runs
 * before Pass 1 even collects task signatures, let alone resolves one.
 *
 * SCOPE NARROWING FROM THE DESIGN DOC (both explicit, both documented here,
 * the same posture S3's own narrowing took): the design's more general
 * "`List[Decl]` that REPLACES the decorated declaration" surface (also
 * covering a `task`/`enum` position, and replacing/removing a struct
 * outright) is narrowed to METHOD INJECTION ONTO A STRUCT ONLY, for two
 * independent reasons: (1) it sidesteps the open Pass-0 table-sizing
 * question the design doc flags (§6, open question 3) — replacing or
 * removing an already-Pass-0-collected struct/enum would need either
 * growing or re-deriving `tc->structs`/`tc->enums`, where method injection
 * instead reuses `derive_inject`, which only ever appends to the struct's
 * OWN method list, a child position no Pass-0 table indexes at all; (2) enum
 * methods are not a shipped language feature yet (queued), so an
 * item macro that could decorate an enum would have nothing to inject INTO
 * today. A future widening to top-level-declaration-producing item macros
 * is real follow-up work this slice does not need to resolve, not a
 * blocker it papers over.
 * ===========================================================================
 */

/* True when (name,len) -- a name macro_collect_binders flagged as a BINDER
 * inside an item macro's reified/cloned declaration @p decl --
 * ALSO denotes something with a meaning OUTSIDE this one clone: one of @p
 * decl's OWN parameters (self included), or a top-level declaration (a
 * module-level `const`, another task, a struct, ...) VISIBLE from @p mod_id
 * (the module the clone will actually run in, the same one macro_check_
 * free_refs_decl checks against right after this runs). The hygiene-rename
 * machinery just below is borrowed from S2/S3's "a fresh template local must
 * never capture, or be captured by, a local visible at the splice site" use
 * case, where every collected binder genuinely IS fresh. An item macro's
 * reified sibling is not a template with holes, though -- it is the
 * decorated declaration's own body, reflected then reified verbatim (or a
 * struct macro's hand-quoted method) -- so a name can be a binder by shape
 * (an Assign target, a Let, ...) while ALSO being a read of something the
 * clone did not introduce: a reassigned parameter (`a = a + 1`), or a Let
 * that shadows a parameter or a module `const` read by an EARLIER statement
 * (`x: int = g + a; g: int = 10; ...`, or the self-initializing `g: int = g
 * + a`). Renaming only the BINDER occurrence (a PARAM node is already
 * excluded from macro_collect_binders' own switch) left the two
 * inconsistent: the param/const kept its real spelling while every OTHER
 * occurrence of it -- including a read that meant the outer binding -- was
 * renamed out from under it, so the clone referenced nothing
 * bound at all ("unbound name", scrubbed back to the plain spelling by
 * scrub_macro_joint before it ever reaches a diagnostic). The fix is not to
 * rename MORE (renaming the param/const too would just move the
 * inconsistency elsewhere) and not to rename every occurrence UNIFORMLY
 * either (that would silently fold the pre-shadow read into the new local's
 * value -- the exact wrong-answer shape docs/tensor-macro-design.md's D3
 * finding describes for the hand-written case). It is to rename NOTHING for
 * a spelling that has an outer meaning, leaving the clone's own ordinary
 * name resolution (sym_define's "the same name rebinds in place," read in
 * textual/statement order) to do exactly what it would do for the
 * hand-written original.
 *
 * VISIBILITY IS NOT OPTIONAL HERE (review-caught): an INVISIBLE top-level
 * name (one that merely happens to share a spelling with an unrelated
 * declaration somewhere else in the merged program -- another module's
 * private helper, an unimported `const`) is not an outer binding from this
 * clone's own perspective at all, exactly as it would not be for the
 * hand-written original. Exempting it anyway (an earlier cut of this
 * function did, on the theory that macro_check_free_refs_decl's own
 * verdict would "settle it either way") leaves the clone's own LOCAL read
 * unrenamed; macro_check_free_refs_decl then sees a bare IDENT, resolves it
 * to that unrelated top-level declaration via find_top_decl, and reports a
 * confusing "not visible from the decorated declaration's module" error for
 * a program that compiled fine before this slice -- a real regression, not
 * merely a worse message. Requiring visibility here means an invisible
 * match is renamed like any other ordinary local (correct: it never denoted
 * anything reachable), and a VISIBLE match is left alone so the clone's own
 * read resolves to it exactly as the hand-written original would. */
static bool
macro_item_binder_is_outer_name(const tc_t *tc, const velo_ast_node_t *decl,
                                const char *name, uint32_t len, uint16_t mod_id)
{
    if (macro_node_binds_param(decl, name, len)) {
        return true;
    }
    const velo_ast_node_t *d = find_top_decl(tc, name, len);
    return d != NULL && velo_ast_visible_from(tc->program, mod_id, d);
}

/* ITEM macro TEMPLATE-tier expansion: clone the quoted TASK_DECL
 * (parse_meta_quote_block's decl shape), hygienically rename its own
 * internal binders — the SAME macro_collect_binders/macro_rename_
 * occurrences machinery S2's statement tier uses, safe unchanged here too:
 * PARAM nodes are not in macro_collect_binders' switch, so the method's own
 * parameters (`self` included) are never collected and therefore never
 * renamed — check free references (macro_check_free_refs_decl), and stamp
 * the whole clone onto @p sd's module. There is no hole-fill: S4's
 * invocation surface takes no arguments (a bare `@name` decorator), so a
 * template item macro's quoted method is necessarily FIXED content — it
 * cannot reference the decorated struct at all (a genuine, documented v1
 * boundary; the PROCEDURAL tier below is what a struct-dependent method
 * needs). Returns a fresh, ready-to-inject TASK_DECL, or NULL (tc->failed
 * already set). */
static velo_ast_node_t *
macro_item_expand_template(tc_t *tc, const velo_ast_node_t *macro_task,
                           const velo_ast_node_t *quote,
                           const velo_ast_node_t *sd)
{
    if (!macro_charge_clone(tc, sd, quote->a)) {
        return NULL;
    }
    velo_ast_node_t *clone = velo_ast_clone(quote->a);
    if (clone == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
        return NULL;
    }
    macro_name_set_t binders = {0};
    if (!macro_collect_binders(clone, &binders)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "item macro '%.*s': too many distinct locals in one "
                "expansion (max %d)",
                (int)macro_task->text_len, macro_task->text,
                VELO_LANG_MACRO_MAX_BINDERS);
        velo_ast_free(clone);
        return NULL;
    }
    unsigned id = tc->macro_expand_seq++;
    for (size_t i = 0; i < binders.count; i++) {
        const char *name = binders.names[i].text;
        uint32_t len = binders.names[i].len;
        /* a binder that ALSO denotes a parameter of this clone
         * or a top-level declaration is left exactly as written -- see
         * macro_item_binder_is_outer_name's own doc. */
        if (macro_item_binder_is_outer_name(tc, clone, name, len, sd->mod_id)) {
            continue;
        }
        char mangled[128];
        int n = snprintf(mangled, sizeof(mangled),
                         "%.*s" VELO_MANGLE_JOINT_EXPANSION "%u", (int)len,
                         name, id);
        if (n < 0 || (size_t)n >= sizeof(mangled)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                    "item macro '%.*s': local '%.*s' is too long to "
                    "hygienically rename",
                    (int)macro_task->text_len, macro_task->text, (int)len,
                    name);
            velo_ast_free(clone);
            return NULL;
        }
        const char *owned = velo_ast_own_text((velo_ast_node_t *)tc->program,
                                              mangled, (size_t)n);
        if (owned == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
            velo_ast_free(clone);
            return NULL;
        }
        macro_rename_occurrences(clone, name, len, owned, (uint32_t)n);
    }
    /* Stamp BEFORE checking free references: the check validates against
     * the module the code will actually run in (macro_check_free_refs_
     * decl's own doc explains why that must be sd's, not macro_task's). */
    item_macro_set_mod_ids(clone, sd->mod_id);
    if (!macro_check_free_refs_decl(tc, clone, macro_task, sd->mod_id)) {
        velo_ast_free(clone);
        return NULL;
    }
    return clone;
}

/* Free every node in @p list and its own backing array, resetting it —
 * the one cleanup shape macro_item_expand_procedural's several failure exits
 * share (a partial/whole List[TaskDecl] reify result being discarded). */
static void
item_macro_free_decls(velo_ast_list_t *list)
{
    for (size_t i = 0; i < list->count; i++) {
        velo_ast_free(list->items[i]);
    }
    free((void *)list->items);
    *list = (velo_ast_list_t){0};
}

/* ITEM macro PROCEDURAL-tier expansion: reflect @p sd (the decorated
 * declaration — a StructDecl, or a TaskDecl,
 * DEC-TM-7 — dispatched on @p sd->kind) into its curated value, reflect
 * @p meta's bracket arguments (if any) as Expr values (macro hardening
 * MHF-S4), run the macro to completion on the fresh no-park
 * fuel-capped sub-VM (reusing macro_ensure_subprogram's sub-program exactly
 * as S3's expression/statement procedural tier does), reify its returned
 * List[TaskDecl] into zero or more fresh VELO_AST_TASK_DECL nodes, then
 * apply the SAME hygienic-rename + free-reference discipline the template
 * tier above uses to EACH one. Mirrors macro_expand_procedural's contract
 * with the two differences DEC-MACRO-6 documents: the FIRST argument is
 * REFLECTED FROM THE DECORATED DECLARATION rather than from the call's own
 * argument list, and the result is a LIST of declarations. Every argument
 * AFTER the first (macro hardening MHF-S4) IS a call argument — @p meta's
 * own `[...]` bracket list — reflected exactly as macro_expand_procedural's
 * own reflect loop reflects an Expr-typed parameter, into the SAME pools.
 * @p meta's bracket arity and per-element kind (no VELO_AST_KWARG, no
 * VELO_AST_FUNC_TYPE) are already validated by the caller
 * (synthesize_item_macros_one_struct/_one_task) before this is reached —
 * trusted as a precondition here, not re-checked. On success, @p out holds
 * the (possibly empty — `[]` legitimately adds nothing) ready-to-inject
 * declarations — methods for a struct-decorating macro, top-level sibling
 * tasks for a task-decorating one (the caller decides which); on failure it
 * is left untouched and tc->failed is set. */
static bool
macro_item_expand_procedural(tc_t *tc, const velo_ast_node_t *meta,
                             const velo_ast_node_t *macro_task,
                             const velo_bind_result_t *bound,
                             const velo_ast_node_t *sd, velo_ast_list_t *out)
{
    if (!macro_ensure_subprogram(tc, sd)) {
        return false;
    }
    if (tc->macro_expand_seq >= VELO_LANG_MACRO_MAX_EXPANSIONS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "macro expansion limit (%d) exceeded — an item macro may be "
                "expanding without terminating",
                VELO_LANG_MACRO_MAX_EXPANSIONS);
        return false;
    }
    velo_astvalue_ctx_t actx;
    velo_astvalue_ctx_init(&actx);
    actx.owner_program = tc->program;
    actx.cur_mod = tc->cur_mod;
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_lang_cell_t args[VELO_LANG_MACRO_MAX_BINDERS];
    /* reflect a TaskDecl when @p sd is the decorated TASK ); a StructDecl
     * otherwise. Which reflect function runs is decided ONLY by @p sd->kind —
     * the caller has already validated (macro_item_param_ok) that the macro's
     * own FIRST parameter type agrees with it. */
    bool ok = sd->kind == VELO_AST_TASK_DECL
                  ? velo_astvalue_reflect_taskdecl(&actx, &tc->macro_sub_decls,
                                                   &spool, &lpool, &strpool, sd,
                                                   &args[0])
                  : velo_astvalue_reflect_structdecl(
                        &actx, &tc->macro_sub_decls, &spool, &lpool, &strpool,
                        sd, &args[0]);
    if (!ok) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd,
                "out of memory reflecting item macro '%.*s's decorated-"
                "declaration argument",
                (int)macro_task->text_len, macro_task->text);
    }
    size_t nargs = 1;
    if (ok) {
        /* Slots 1.. : the BOUND bracket arguments, through the
         * same shared reflector the expression/statement tier uses — so a
         * defaulted, keyword-bound or variadic bracket parameter behaves
         * identically in both tiers by construction, not by two loops that
         * agree today. */
        ok = macro_reflect_bound_args(tc, macro_task, bound, 1, &actx, &spool,
                                      &lpool, &strpool, args, &nargs);
        if (!ok && !tc->failed) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd,
                    "out of memory reflecting item macro '%.*s's bracket "
                    "arguments",
                    (int)macro_task->text_len, macro_task->text);
        }
    }
    char namebuf[256];
    int nlen = 0;
    if (ok) {
        nlen = snprintf(namebuf, sizeof(namebuf), "%.*s",
                        (int)macro_task->text_len, macro_task->text);
        if (nlen < 0 || (size_t)nlen >= sizeof(namebuf)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sd, "macro name too long");
            ok = false;
        }
    }
    velo_lang_macro_run_t *run = NULL;
    if (ok) {
        velo_lang_eval_diag_t rdiag = {0};
        velo_error_code_t rc =
            velo_lang_macro_run(&tc->macro_sub_compiled, namebuf, args, nargs,
                                macro_fuel_for(sd, meta), &run, &rdiag);
        if (rc != VELO_SUCCESS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sd, "item macro '%.*s': %s",
                    (int)macro_task->text_len, macro_task->text, rdiag.msg);
            ok = false;
        }
    }
    velo_ast_list_t raw = {0};
    if (ok) {
        velo_lang_cell_t result = velo_lang_macro_run_result(run);
        /* MHF-S1's item-macro twin (DEC-MHF-5): same MacroError detection
         * as the expression/statement expander (macro_expand_procedural),
         * copied out BEFORE reify_decl_list and BEFORE run_free — see that
         * function's identical comment for the full UAF argument. */
        char macro_errbuf[VELO_ASTVALUE_MACRO_ERROR_MSG_MAX];
        /* Budget against THIS site's own "item macro '<name>': " prefix
         * (12 + 3 fixed bytes around the name) — see macro_error_msg_
         * budget's doc and the expression/statement twin's identical
         * comment. */
        velo_lang_type_kind_t rkind = velo_lang_macro_run_result_kind(run);
        bool is_macro_error = velo_astvalue_macro_error_msg(
            &tc->macro_sub_decls, result, rkind, macro_errbuf,
            macro_error_msg_budget(15 + macro_task->text_len));
        /* A MacroError that names a position reports there, not at the
         * decorated declaration; inside an expansion a reflected `pos` is
         * the call site, so not there. */
        velo_ast_node_t err_at = *sd;
        bool err_has_pos =
            is_macro_error && sd->expanded_from == NULL &&
            velo_astvalue_macro_error_pos(&tc->macro_sub_decls,
                                          (velo_ast_node_t *)tc->program,
                                          result, rkind, &err_at);
        if (!is_macro_error) {
            /* `List[TaskDecl]` (or its error union's ok half): the bare
             * list is the result's payload by its static kind;
             * macro_ast_decllist_type_ok admitted no other return type. */
            macro_reify_limit(tc, &actx);
            ok =
                (rkind == VELO_LT_LIST || rkind == VELO_LT_ERRUNION) &&
                velo_astvalue_reify_decl_list(
                    &actx, &tc->macro_sub_decls, (velo_ast_node_t *)tc->program,
                    velo_lang_cell_payload(result).as.list, sd, &raw);
            tc->macro_output_bytes += actx.reify_bytes;
        }
        velo_lang_macro_run_free(
            run); /* macro_errbuf/reify above already read the result */
        if (is_macro_error) {
            if (err_has_pos) {
                err_at.expanded_from = NULL;
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, err_has_pos ? &err_at : sd,
                    "item macro '%.*s': %s", (int)macro_task->text_len,
                    macro_task->text, macro_errbuf);
            ok = false;
        } else if (!ok) {
            item_macro_free_decls(&raw);
            /* a reify refusal that can name
             * itself precisely (Param.has_default/is_vararg=True with
             * nothing to reify from, TaskDecl.doc not triple-quoted) sets
             * actx.reify_err — read it here, BEFORE velo_astvalue_ctx_fini
             * below (which frees actx's heap parts but never this fixed
             * buffer; reading it after fini is still safe, since actx
             * itself stays in scope until this function returns — done
             * here anyway to keep the read next to its source). Falls back
             * to the generic message when reify failed for a reason with
             * nothing more specific to say (OOM, a malformed struct kind). */
            if (actx.reify_err[0] != '\0') {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sd, "item macro '%.*s': %s",
                        (int)macro_task->text_len, macro_task->text,
                        actx.reify_err);
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                        "item macro '%.*s' returned a value that could not "
                        "be reified into a List[TaskDecl]",
                        (int)macro_task->text_len, macro_task->text);
            }
        }
    }
    velo_astvalue_ctx_fini(&actx);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    if (!ok) {
        return false;
    }

    unsigned id = tc->macro_expand_seq++;
    for (size_t i = 0; i < raw.count; i++) {
        /* Package paths fold as in parsed source (velo_ast_fold_module_
         * paths), in the module that declares the decorated struct. */
        velo_ast_fold_module_paths(&raw.items[i], tc->program, sd->mod_id);
        velo_ast_lower_time_sleep(&raw.items[i], tc->program, sd->mod_id);
        velo_ast_node_t *m = raw.items[i];
        macro_name_set_t binders = {0};
        if (!macro_collect_binders(m, &binders)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                    "item macro '%.*s': too many distinct locals in one "
                    "expansion (max %d)",
                    (int)macro_task->text_len, macro_task->text,
                    VELO_LANG_MACRO_MAX_BINDERS);
            item_macro_free_decls(&raw);
            return false;
        }
        for (size_t b = 0; b < binders.count; b++) {
            const char *name = binders.names[b].text;
            uint32_t len = binders.names[b].len;
            /* see macro_item_binder_is_outer_name's own doc --
             * the template tier's identical skip, just above. */
            if (macro_item_binder_is_outer_name(tc, m, name, len, sd->mod_id)) {
                continue;
            }
            char mangled[128];
            int n = snprintf(mangled, sizeof(mangled),
                             "%.*s" VELO_MANGLE_JOINT_EXPANSION "%u", (int)len,
                             name, id);
            if (n < 0 || (size_t)n >= sizeof(mangled)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                        "item macro '%.*s': local '%.*s' is too long to "
                        "hygienically rename",
                        (int)macro_task->text_len, macro_task->text, (int)len,
                        name);
                item_macro_free_decls(&raw);
                return false;
            }
            const char *owned = velo_ast_own_text(
                (velo_ast_node_t *)tc->program, mangled, (size_t)n);
            if (owned == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
                item_macro_free_decls(&raw);
                return false;
            }
            macro_rename_occurrences(m, name, len, owned, (uint32_t)n);
        }
        /* Stamp BEFORE checking free references — see the template tier's
         * identical ordering comment (macro_item_expand_template) for why. */
        item_macro_set_mod_ids(m, sd->mod_id);
        if (!macro_check_free_refs_decl(tc, m, macro_task, sd->mod_id)) {
            item_macro_free_decls(&raw);
            return false;
        }
    }
    *out = raw;
    return true;
}

/* Bind a PROCEDURAL item macro's bracket arguments at one invocation (@p
 * meta) against @p macro_task's parameters PAST the leading
 * StructDecl/TaskDecl slot (macro hardening MHF-S4), through the
 * ONE macro binding rule (macro_bind_args — positional, then keyword, then
 * defaults, then a `*rest` variadic, exactly as an ordinary call binds).
 * Shared by synthesize_item_macros_one_struct and
 * synthesize_item_macros_one_task — which kind is
 * decorated is irrelevant here, only @p macro_task's OWN parameter list is.
 *
 * Its own, on top of that rule: a VELO_AST_FUNC_TYPE bracket element is
 * refused BY NAME. The parser admits one in a `[...]` bracket (parser.c's
 * bracket-argument grammar) where a call's `(...)` cannot produce it, and it
 * has no curated `Expr` form — so it would reflect as `Opaque` and bind
 * silently. Checked through a keyword element's VALUE too, which the
 * original MHF-S4 form could not reach (it refused every keyword outright).
 *
 * Returns false with tc_fail already called on any violation. */
static bool
macro_item_bracket_args_ok(tc_t *tc, const velo_ast_node_t *meta,
                           const velo_ast_node_t *macro_task,
                           velo_bind_result_t *bound)
{
    for (size_t i = 0; i < meta->items.count; i++) {
        const velo_ast_node_t *barg = meta->items.items[i];
        const velo_ast_node_t *val =
            barg->kind == VELO_AST_KWARG ? barg->a : barg;
        if (val != NULL && val->kind == VELO_AST_FUNC_TYPE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, barg,
                    "item macro '%.*s': a function type is not a "
                    "valid bracket argument",
                    (int)macro_task->text_len, macro_task->text);
            return false;
        }
    }
    return macro_bind_args(tc, meta, macro_task, 1, "item macro", bound);
}

/* Validate a PROCEDURAL item macro's return type at one invocation (@p
 * meta): exactly `List[TaskDecl]`, optionally fallible with `! MacroError`
 * (macro_ast_decllist_type_ok). Shared by synthesize_item_macros_one_struct
 * and synthesize_item_macros_one_task — the decorated
 * kind never affects this check, only @p macro_task's OWN declared return
 * annotation does. Returns false with tc_fail already called. */
static bool
macro_item_return_type_ok(tc_t *tc, const velo_ast_node_t *meta,
                          const velo_ast_node_t *macro_task)
{
    if (macro_ast_decllist_type_ok(tc, macro_task->a)) {
        return true;
    }
    const velo_ast_node_t *ann = macro_task->a;
    const velo_ast_node_t *ok = macro_ast_result_ok_type(ann);
    if (ann != NULL && ann->kind == VELO_AST_ERRUNION_TYPE &&
        macro_ast_decllist_ok_type(tc, ok)) {
        /* Right ok-type, wrong error type — see the expression/statement
         * twin (macro_procedural_shape_ok) for why this gets its own
         * message (DEC-MHF-5). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "item macro '%.*s': a macro may fail only with "
                "'MacroError' from the 'ast' module "
                "(docs/macro-hardening-design.md DEC-MHF-5)",
                (int)macro_task->text_len, macro_task->text);
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
            "item macro '%.*s': a procedural item macro's "
            "return type must be exactly 'List[TaskDecl]' "
            "(optionally fallible with '! MacroError') from "
            "the 'ast' module (docs/macros-design.md "
            "DEC-MACRO-6)",
            (int)macro_task->text_len, macro_task->text);
    return false;
}

/* One struct's worth of the pre-Pass-1 band below — split out so
 * synthesize_item_macros can bracket the call with tc->cur_mod set to @p
 * sd's own module (the Blocker fix, review-caught: without it, this whole
 * function ran under whatever tc->cur_mod happened to be left at — module 0
 * by the time typecheck_impl reaches this band — so find_visible_macro
 * resolved a decorator against the WRONG import scope, either falsely
 * rejecting a module's own item macro as an unknown attribute (module 0 is
 * not necessarily the struct's own module) or, worse, silently accepting an
 * invocation no import anywhere actually grants — a real cross-module
 * visibility leak, not merely a false negative). Every early `return` below
 * only ever follows a `tc_fail` (tc->failed is set), so the caller's own
 * loop condition stops there regardless — this function returning does not
 * skip the cur_mod restore, which the caller performs unconditionally after
 * its own loop. */
static void
synthesize_item_macros_one_struct(tc_t *tc, velo_ast_node_t *sd)
{
    /* A snapshot count: an injected method never itself carries a
     * decorator this loop would need to revisit, and metas removed below
     * shift indices — walking a live sd->metas.count down instead of up
     * avoids re-deriving the shift arithmetic per removal. */
    for (size_t m = sd->metas.count; m-- > 0 && !tc->failed;) {
        const velo_ast_node_t *meta = sd->metas.items[m];
        if (meta->text == NULL ||
            velo_lang_meta_attr_known(meta->text, meta->text_len)) {
            continue; /* a known attribute (@derive, @align, …) — not
                       * ours; velo_lang_meta_derives validates it. */
        }
        const velo_ast_node_t *macro_task =
            find_visible_macro(tc, meta->text, meta->text_len);
        if (macro_task == NULL) {
            continue; /* genuinely unknown — velo_lang_meta_derives
                       * reports it as such, unchanged. */
        }
        if (!macro_item_param_ok(tc, meta, macro_task, VELO_AST_STRUCT_DECL)) {
            return; /* tc_fail already called */
        }
        velo_bind_result_t bound = {0};
        /* Which tier: a TEMPLATE macro's decl-shaped quote (macro_task_
         * quote/macro_quote_is_decl, the ONE test macro_task_shape and this
         * function must agree on — a THIRD
         * inline copy of the condition would drift from macro_task_shape's
         * own), or PROCEDURAL otherwise. Bracket-argument admission (macro
         * hardening MHF-S4, DEC-MHF-4) depends on the tier, so it is decided
         * only once the tier is known. */
        const velo_ast_node_t *quote = macro_task_quote(macro_task);
        bool is_template = macro_quote_is_decl(quote);
        if (is_template) {
            /* A template item macro's quoted method cannot name the
             * decorated struct (macro_item_expand_template's own doc), so it
             * could not name a bracket argument either — bracket args stay
             * refused for this tier no matter how many Expr parameters the
             * macro's own signature declares (macro_item_param_ok in
             * typecheck_macro.c validates the signature; this validates the
             * CALL site). */
            if (meta->items.count > 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                        "item macro '%.*s' is a template macro and takes no "
                        "bracket arguments — its quoted method cannot "
                        "reference the decorated struct or a bracket "
                        "argument (docs/macro-hardening-design.md "
                        "DEC-MHF-4)",
                        (int)macro_task->text_len, macro_task->text);
                return;
            }
        } else {
            /* A procedural item macro's bracket arguments bind its Expr
             * parameters one for one, after the leading StructDecl slot
             * (macro hardening MHF-S4, DEC-MHF-4) — the same posture
             * macro_call_args_ok already takes for an expression/statement
             * macro's own call arguments. */
            if (!macro_item_bracket_args_ok(tc, meta, macro_task, &bound)) {
                return; /* tc_fail already called */
            }
        }
        velo_ast_list_t methods = {0};
        if (is_template) {
            velo_ast_node_t *one =
                macro_item_expand_template(tc, macro_task, quote, sd);
            if (one == NULL) {
                return; /* tc_fail already called */
            }
            if (!ast_items_append(&methods, one)) {
                velo_ast_free(one);
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
                return;
            }
        } else {
            if (!macro_item_return_type_ok(tc, meta, macro_task)) {
                return; /* tc_fail already called */
            }
            if (!macro_item_expand_procedural(tc, meta, macro_task, &bound, sd,
                                              &methods)) {
                return; /* tc_fail already called */
            }
        }
        for (size_t k = 0; k < methods.count; k++) {
            velo_ast_node_t *one = methods.items[k];
            /* A user `@derive`-alike beside a hand-written method must
             * error like `@derive[str]` does (docs/macros-design.md
             * §7's own S4 pin) — checked via the SAME method_lookup
             * every `@derive[*]` synthesis function uses, against the
             * struct's EXISTING methods: hand-written, injected by an
             * earlier `@derive`, OR already injected earlier in THIS
             * macro's own batch (derive_inject mutates sd->b in place
             * as this loop goes, so method_lookup sees k's siblings
             * [0, k) for free — a fixed `@derive[str]` target can never
             * collide with itself, but a procedural item macro's
             * computed name could, e.g. two same-named fields). */
            const velo_ast_node_t *existing =
                method_lookup(sd, one->text, one->text_len);
            if (existing != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                        "item macro '%.*s' on '%.*s': it already "
                        "declares '%.*s' — remove the hand-written "
                        "method, or rename the macro's",
                        (int)macro_task->text_len, macro_task->text,
                        (int)sd->text_len, sd->text, (int)one->text_len,
                        one->text);
                for (size_t j = k; j < methods.count; j++) {
                    velo_ast_free(methods.items[j]);
                }
                free((void *)methods.items);
                return;
            }
            if (!derive_inject(sd, one)) {
                for (size_t j = k; j < methods.count; j++) {
                    velo_ast_free(methods.items[j]);
                }
                free((void *)methods.items);
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
                return;
            }
        }
        free((void *)methods.items);
        item_macro_meta_remove(sd, m);
    }
}

/* The first top-level declaration named @p name (length @p len) in module
 * @p mod_id — a hand-rolled scan because this runs BEFORE Pass 1 builds the
 * signature table (sig_lookup_any would find nothing yet for a task, though
 * it does for a struct). Only kinds that occupy the flat declaration
 * namespace are candidates. Used by synthesize_item_macros_one_task/
 * _one_struct below for the top-level name-collision check an injected
 * sibling/method needs, for every item macro. */
static const velo_ast_node_t *
macro_item_find_decl_named(const velo_ast_node_t *program, const char *name,
                           uint32_t len, uint16_t mod_id)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->mod_id == mod_id && d->text_len == len &&
            memcmp(d->text, name, len) == 0 &&
            (d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL || d->kind == VELO_AST_SUM_DECL ||
             d->kind == VELO_AST_REFINE_DECL ||
             d->kind == VELO_AST_CONST_DECL)) {
            return d;
        }
    }
    return NULL;
}

/* One top-level task's worth of the pre-Pass-1 band below (*
 * docs/tensor-macro-design.md DEC-TM-7) — the TASK-decorating twin of
 * synthesize_item_macros_one_struct above, sharing its param/bracket-arg/
 * return-type validation (macro_item_param_ok/macro_item_bracket_args_ok/
 * macro_item_return_type_ok) and its expansion (macro_item_expand_
 * procedural), but differing in what happens to the result: a struct
 * item macro's List[TaskDecl] is injected as METHODS (derive_inject); a
 * task item macro's is APPENDED as fresh TOP-LEVEL siblings — never
 * replacing @p d — via the SAME program_append + `derived` marker every
 * item macro's own sibling uses (DEC-TM-7's own idempotence argument: no
 * separate bookkeeping beyond the outer `!program->flag` guard and this
 * function's own meta removal, mirroring
 * synthesize_item_macros_one_struct's identical claim).
 *
 * REFUSALS unique to a task (checked before the macro ever runs):
 * a GENERIC task (`d->c` — its own type parameters have no way to reach the
 * macro's pre-Pass-1 sub-VM), and the TEMPLATE tier (its single quoted decl
 * cannot express `List[TaskDecl]`'s "zero or more siblings" contract, so
 * only a PROCEDURAL item macro may decorate a task). (`@grad` is an ORDINARY
 * item macro to this function; a task carrying it is not refused here —
 * whatever general rule governs two item macros on one task,
 * if any is ever needed, governs `@grad` too, with no special
 * case.) A macro above a METHOD needs no check HERE: this function only
 * ever iterates top-level program->items, and a struct's body grammar
 * recognises only `def` for a method (parse_struct's own field/method
 * loop) — a `@` decorator above one is a PARSE error before this band ever
 * runs, so a method's TASK_DECL (living in a struct's own `b->items`) is
 * structurally unreachable here regardless of what this function checks. */
static void
synthesize_item_macros_one_task(tc_t *tc, velo_ast_node_t *d)
{
    for (size_t m = d->metas.count; m-- > 0 && !tc->failed;) {
        const velo_ast_node_t *meta = d->metas.items[m];
        if (meta->text == NULL ||
            velo_lang_meta_attr_known(meta->text, meta->text_len)) {
            continue; /* a known attribute (@priority, @derive, …) — not
                       * ours; velo_lang_meta_derives validates/handles it.
                       * `@grad` is NOT in this table (it is an ordinary macro):
                       * it falls
                       * through to find_visible_macro below like any other
                       * item macro name, resolved by import. */
        }
        const velo_ast_node_t *macro_task =
            find_visible_macro(tc, meta->text, meta->text_len);
        if (macro_task == NULL) {
            continue; /* genuinely unknown — velo_lang_meta_derives
                       * reports it as such, unchanged. */
        }
        if (velo_ast_decl_is_generic(d)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "item macro '%.*s' cannot decorate a generic task; "
                    "'%.*s' declares type parameters "
                    "(docs/tensor-macro-design.md DEC-TM-7)",
                    (int)macro_task->text_len, macro_task->text,
                    (int)d->text_len, d->text);
            return;
        }
        if (!macro_item_param_ok(tc, meta, macro_task, VELO_AST_TASK_DECL)) {
            return; /* tc_fail already called */
        }
        velo_bind_result_t bound = {0};
        const velo_ast_node_t *quote = macro_task_quote(macro_task);
        if (macro_quote_is_decl(quote)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "item macro '%.*s' is a template macro; only a "
                    "procedural item macro may decorate a task "
                    "(docs/tensor-macro-design.md DEC-TM-7)",
                    (int)macro_task->text_len, macro_task->text);
            return;
        }
        if (!macro_item_bracket_args_ok(tc, meta, macro_task, &bound) ||
            !macro_item_return_type_ok(tc, meta, macro_task)) {
            return; /* tc_fail already called */
        }
        velo_ast_list_t tasks = {0};
        if (!macro_item_expand_procedural(tc, meta, macro_task, &bound, d,
                                          &tasks)) {
            return; /* tc_fail already called */
        }
        for (size_t k = 0; k < tasks.count; k++) {
            velo_ast_node_t *one = tasks.items[k];
            /* A top-level name-collision check against EVERY existing
             * top-level declaration (hand-written, an earlier item macro's
             * sibling, OR already appended earlier in THIS macro's own
             * batch — program_append mutates tc->program->items in place as
             * this loop goes, and macro_item_find_decl_named scans the live
             * array, so it sees k's siblings [0, k) for free, the same
             * "computed name could collide with itself" case
             * synthesize_item_macros_one_struct's own comment names for
             * methods). */
            const velo_ast_node_t *existing = macro_item_find_decl_named(
                tc->program, one->text, one->text_len, d->mod_id);
            if (existing != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, d,
                        "item macro '%.*s' on '%.*s' would declare '%.*s', "
                        "but that name is already declared",
                        (int)macro_task->text_len, macro_task->text,
                        (int)d->text_len, d->text, (int)one->text_len,
                        one->text);
                for (size_t j = k; j < tasks.count; j++) {
                    velo_ast_free(tasks.items[j]);
                }
                free((void *)tasks.items);
                return;
            }
            one->derived = true;
            if (!program_append(tc, (velo_ast_node_t *)tc->program, one)) {
                for (size_t j = k; j < tasks.count; j++) {
                    velo_ast_free(tasks.items[j]);
                }
                free((void *)tasks.items);
                return; /* tc_fail already called by program_append */
            }
            if (velo_ast_own((velo_ast_node_t *)tc->program, one)) {
                one->prog_owned = true;
            }
        }
        free((void *)tasks.items);
        item_macro_meta_remove(d, m);
    }
}

/* The pre-Pass-1 band (docs/macros-design.md DEC-MACRO-6, ;
 * widened to tasks by docs/tensor-macro-design.md
 * DEC-TM-7): for every struct Pass 0 already collected (tc->structs — so
 * this runs AFTER that collection, exactly where synthesize_derived_
 * methods/mint_ctor_pass already sit) AND every top-level task, find each
 * decorator not known to g_attrs that resolves to
 * a visible `@macro` task, validate its item-macro signature, expand it
 * (template or procedural tier for a struct; procedural only for a task —
 * DEC-TM-7), inject the resulting declarations (methods via derive_inject
 * for a struct; fresh top-level siblings via program_append for a task),
 * and remove the triggering meta — BEFORE synthesize_derived_methods's own
 * velo_lang_meta_derives scan would otherwise reject it as unknown. Guarded
 * by the same `!program->flag` check-once posture as every other pass in
 * this band (typecheck_impl): once the meta is removed, a second check of
 * the same tree finds nothing left to expand, so no separate idempotence
 * bookkeeping (a `derived`-mask re-detection dance) is needed here the way
 * @derive's own mask-based re-scan would need it — true for the task half
 * exactly as it already was for the struct half.
 *
 * tc->cur_mod is set to EACH struct/task's own module around its call
 * (restored once at the end) — find_visible_macro resolves by tc->cur_mod,
 * so an item-macro decorator must resolve in the DECORATED DECLARATION's
 * own import scope, exactly like any other name it could have written
 * there, never in whatever scope the band happened to inherit.
 *
 * The task loop iterates a SNAPSHOT of `program->items.count` taken before
 * it runs, the same "don't re-visit a freshly appended sibling" guard every
 * pre-Pass-1 synthesis loop in this band uses: a successful task-macro
 * expansion appends its siblings to that SAME list
 * (program_append reallocs it in place, so `program->items.items[i]` below
 * always reads the current array), and none of them may be re-visited as
 * though it were a decorated task of its own — a synthesized sibling is
 * never itself decorated (it is built by the macro, not written by the
 * user), so this is a safety net rather than a live possibility today. */
void
synthesize_item_macros(tc_t *tc)
{
    uint16_t saved_mod = tc->cur_mod;
    for (int i = 0; i < tc->nstructs && !tc->failed; i++) {
        velo_ast_node_t *sd = (velo_ast_node_t *)tc->structs[i];
        if (sd->flag) {
            continue; /* an opaque @extern struct: see synthesize_derived_
                       * methods' identical skip. */
        }
        tc->cur_mod = sd->mod_id;
        synthesize_item_macros_one_struct(tc, sd);
    }
    size_t norig = tc->program->items.count;
    for (size_t i = 0; i < norig && !tc->failed; i++) {
        velo_ast_node_t *d = tc->program->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        tc->cur_mod = d->mod_id;
        synthesize_item_macros_one_task(tc, d);
    }
    tc->cur_mod = saved_mod;
}
